// SPDX-License-Identifier: GPL-2.0-or-later
#include "hearing_playback.h"
#include "eq_filter.h"
#include <windows.h>
#include <audioclient.h>
#include <mmdeviceapi.h>
#include <wrl/client.h>
#include <algorithm>
#include <atomic>
#include <vector>
#include <chrono>
#include <cmath>
#include <cwchar>
#include <utility>
#include <future>
#include <random>
#include <system_error>

namespace hearing {
namespace detail {
static void fillBurst(float* samples, int hz)
{
    // Repeat the same excitation for every comparison. Four cascaded bandpasses
    // (Q = 3.5 each) keep noise concentrated around the requested center.
    std::minstd_rand noise(4);
    constexpr double pi = 3.141592653589793;
    const double w = 2*pi*hz/burstRate;
    const double alpha = std::sin(w)/7;
    const double b = alpha/(1+alpha), c = 2*std::cos(w)/(1+alpha), d = (1-alpha)/(1+alpha);
    struct Stage { double s1 = 0, s2 = 0; } stages[4];
    constexpr int fade = burstRate*40/1000;
    double energy = 0, peak = 0;
    for (int i=0;i<burstFrames;++i) {
        double x = double(noise())/noise.max() - 0.5;
        for (auto& stage : stages) {
            const double y = b*x + stage.s1;
            stage.s1 = c*y + stage.s2;
            stage.s2 = -b*x - d*y;
            x = y;
        }
        const int edge = std::min(i,burstFrames-1-i);
        if (edge<fade) x *= 0.5-0.5*std::cos(pi*edge/fade);
        samples[2*i] = static_cast<float>(x);
        energy += x*x;
        peak = std::max(peak,std::abs(x));
    }

    // Match RMS after fading, per active ear. The seed gives the 1 kHz burst
    // the highest crest factor; also enforce a hard ceiling below -24 dBFS.
    const double gain = std::min(0.014/std::sqrt(energy/burstFrames),0.063/peak);
    for (int i=0;i<burstFrames;++i) {
        const float sample = static_cast<float>(samples[2*i]*gain);
        samples[2*i] = samples[2*i+1] = sample;
    }
}

bool prepare(Stimuli& stimuli,const Equalizer& headphones)
{
    // Use the same headphone curve for the reference and every trial, never
    // the previous hearing profile. One safety trim preserves the model's
    // frequency response and L/R balance even for a curve with large boosts.
    float peak = 0;
    for (size_t band=0;band<stimuli.size();++band) {
        auto& burst = stimuli[band];
        burst.resize(2*burstFrames);
        fillBurst(burst.data(),frequencies[band]);
        if (headphones.bands.empty() && !headphones.output) continue;
        EqFilter filter(headphones,burstRate);
        for (int i=0;i<2*burstFrames;++i) {
            const float sample = float(filter.apply(burst[i],i%2));
            if (!std::isfinite(sample)) return false;
            burst[i] = sample;
            peak = std::max(peak,std::abs(sample));
        }
    }
    if (peak>0.063f) {
        const float trim = 0.063f/peak;
        for (auto& burst : stimuli) for (auto& sample : burst) sample *= trim;
    }
    return true;
}

void BandLoop::write(float* dst,const float* burst,int frames,int ear,int db)
{
    // Blend slider moves over one short render packet, never above reference.
    const float target = db==level ? gain : db<floorDb ? 0.f : std::pow(10.f,std::min(db,0)/20.f);
    const float delta = (target-gain)/frames;
    for (int i=0;i<frames;++i) {
        const float level = gain+delta*(i+1);
        dst[2*i+ear] = burst[2*position+ear]*level;
        dst[2*i+1-ear] = 0;
        if (++position==burstFrames) position = 0;
    }
    gain = target;
    level = db;
}
} // namespace detail

namespace {
using Microsoft::WRL::ComPtr;
using detail::burstFrames;
using detail::burstRate;

HRESULT render(HANDLE cancel, const std::wstring& endpointId, const float* burst, int ear,
               const std::atomic<int>& requested,std::atomic<bool>& running)
{
    HRESULT hr = CoInitializeEx(nullptr,COINIT_MULTITHREADED);
    if (FAILED(hr)) return hr;
    struct Apartment { ~Apartment() { CoUninitialize(); } } apartment;
    ComPtr<IMMDeviceEnumerator> devices;
    ComPtr<IMMDevice> device;
    ComPtr<IAudioClient> client;
    ComPtr<IAudioClient2> client2;
    if (FAILED(hr=CoCreateInstance(__uuidof(MMDeviceEnumerator),nullptr,CLSCTX_ALL,IID_PPV_ARGS(&devices))) ||
        FAILED(hr=devices->GetDevice(endpointId.c_str(),&device)) ||
        FAILED(hr=device->Activate(__uuidof(IAudioClient),CLSCTX_ALL,nullptr,&client)) ||
        FAILED(hr=client.As(&client2))) return hr;
    AudioClientProperties properties{};
    properties.cbSize = sizeof properties;
    properties.eCategory = AudioCategory_Other;
    properties.Options = AUDCLNT_STREAMOPTIONS_RAW;
    if (FAILED(hr=client2->SetClientProperties(&properties))) return hr;

    // Don't let automatic conversion fold both ears into mono or remove the top band.
    WAVEFORMATEX* mix = nullptr;
    if (FAILED(hr=client->GetMixFormat(&mix))) return hr;
    const bool usable = mix->nChannels>=2 && mix->nSamplesPerSec>=22050;
    CoTaskMemFree(mix);
    if (!usable) return AUDCLNT_E_UNSUPPORTED_FORMAT;
    if (WaitForSingleObject(cancel,0)==WAIT_OBJECT_0) return S_OK;

    // The reference is a single burst. Keep only 40 ms queued for the
    // adjustable loop so dragging doesn't have to wait for a whole burst.
    const bool reference = ear==2;
    constexpr UINT32 bufferFrames = burstRate*40/1000;
    const UINT32 capacity = reference ? burstFrames : bufferFrames;
    WAVEFORMATEX stereo{WAVE_FORMAT_IEEE_FLOAT,2,burstRate,burstRate*8,8,32,0};
    ComPtr<IAudioRenderClient> sink;
    BYTE* data = nullptr;
    if (FAILED(hr=client->Initialize(AUDCLNT_SHAREMODE_SHARED,AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM,
                                    10000000LL*capacity/burstRate,0,&stereo,nullptr)) ||
        FAILED(hr=client->GetService(IID_PPV_ARGS(&sink))) ||
        FAILED(hr=sink->GetBuffer(capacity,&data))) return hr;
    if (reference) std::copy_n(burst,2*burstFrames,reinterpret_cast<float*>(data));
    if (FAILED(hr=sink->ReleaseBuffer(capacity,reference ? 0 : AUDCLNT_BUFFERFLAGS_SILENT))) return hr;
    if (WaitForSingleObject(cancel,0)==WAIT_OBJECT_0) return S_OK;
    if (FAILED(hr=client->Start())) return hr;

    running = true;
    detail::BandLoop loop;
    auto deadline = GetTickCount64()+2000;
    for (;;) {
        const DWORD wait = WaitForSingleObject(cancel,reference ? 15 : 8);
        if (wait==WAIT_OBJECT_0) break;
        if (wait==WAIT_FAILED) { hr=HRESULT_FROM_WIN32(GetLastError()); break; }
        UINT32 queued = 0;
        if (FAILED(hr=client->GetCurrentPadding(&queued))) break;
        if (GetTickCount64()>=deadline) { hr=HRESULT_FROM_WIN32(ERROR_TIMEOUT); break; }
        if (reference) {
            if (!queued) break;
            continue;
        }
        if (queued>=capacity) continue;
        deadline = GetTickCount64()+2000;
        const UINT32 frames = capacity-queued;
        const int db = requested.load();
        if (FAILED(hr=sink->GetBuffer(frames,&data))) break;
        const bool silent = db==silenceDb && loop.gain==0;
        if (!silent) loop.write(reinterpret_cast<float*>(data),burst,frames,ear,db);
        if (FAILED(hr=sink->ReleaseBuffer(frames,silent ? AUDCLNT_BUFFERFLAGS_SILENT : 0))) break;
    }
    running = false;
    const HRESULT stopped = client->Stop();
    return FAILED(hr) ? hr : stopped;
}
}

struct Playback::Stream {
    HANDLE cancel = CreateEventW(nullptr,TRUE,FALSE,nullptr);
    std::atomic<int> requested{silenceDb};
    std::atomic<bool> running{false};
    std::future<HRESULT> result;
    ~Stream() {
        if (cancel) {
            SetEvent(cancel);
            if (result.valid()) result.wait();
            CloseHandle(cancel);
        }
    }
};

Playback::Playback() = default;
Playback::~Playback() = default;

void Playback::setLevel(int db)
{
    if (stream) stream->requested = std::clamp(db,silenceDb,0);
}

bool Playback::running() const
{
    return stream && stream->running.load();
}

void Playback::reference(const std::wstring& endpointId, Equalizer headphones)
{
    constexpr int referenceBand = 3;
    static_assert(frequencies[referenceBand]==1000);
    start(endpointId,referenceBand,2,std::move(headphones));
}

void Playback::playBand(const std::wstring& endpointId, int band, int ear)
{
    start(endpointId,band,ear,{});
}

void Playback::start(const std::wstring& endpointId, int band, int ear, Equalizer headphones)
{
    stop();
    stream = std::make_unique<Stream>();
    if (!stream->cancel || endpointId.empty() || ear<0 || ear>2 || size_t(band)>=stimuli.size()) return;
    try {
        stream->result = std::async(std::launch::async,[this,s=stream.get(),endpointId,band,ear,curve=std::move(headphones)] {
            if (ear==2 && !detail::prepare(stimuli,curve)) return E_INVALIDARG;
            if (stimuli[band].empty()) return E_UNEXPECTED;
            return render(s->cancel,endpointId,stimuli[band].data(),ear,s->requested,s->running);
        });
    } catch (const std::system_error&) {
        // A missing future is reported by poll, just like a failed event creation.
    }
}

void Playback::stop()
{
    stream.reset();
}

std::wstring Playback::poll()
{
    if (!stream) return {};
    if (!stream->result.valid()) {
        stop();
        return L"Could not start the hearing test. Select a headphone output and try again.";
    }
    if (stream->result.wait_for(std::chrono::seconds(0))!=std::future_status::ready) return {};
    const HRESULT hr = stream->result.get();
    stop();
    if (SUCCEEDED(hr)) return {};
    if (hr==AUDCLNT_E_RAW_MODE_UNSUPPORTED)
        return L"Select a headphone output that supports raw audio in Windows.";
    if (hr==AUDCLNT_E_UNSUPPORTED_FORMAT)
        return L"Set the headphone output to stereo at 44.1 or 48 kHz in Windows and retry.";
    if (hr==AUDCLNT_E_DEVICE_IN_USE)
        return L"Close apps using the headphones in exclusive mode and retry.";
    wchar_t message[128];
    swprintf_s(message,L"Raw playback failed (0x%08lX). Reconnect the headphones or select another output.",static_cast<unsigned long>(hr));
    return message;
}
}
