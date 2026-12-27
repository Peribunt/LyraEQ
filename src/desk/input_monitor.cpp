// SPDX-License-Identifier: GPL-2.0-or-later
#include "endpoints.h"
#include <windows.h>
#include <audioclient.h>
#include <mmdeviceapi.h>
#include <wrl/client.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <functional>
#include <future>

namespace {
using Microsoft::WRL::ComPtr;
struct Event {
    HANDLE value = CreateEventW(nullptr,FALSE,FALSE,nullptr);
    ~Event() { if (value) CloseHandle(value); }
};

// Use normal shared playback so Windows runs the selected output's APO once.
// A raw stream is used only for routed Music when the room bypasses EQ: the
// cable already carries the complete Music chain, and the routed config moves
// the physical output's chain to Stage: pre-mix so the relay skips it.
HRESULT open(IMMDeviceEnumerator* devices, const std::wstring& id, ComPtr<IAudioClient>& client, bool raw)
{
    ComPtr<IMMDevice> device;
    HRESULT hr = devices->GetDevice(id.c_str(),&device);
    if (FAILED(hr)) return hr;
    hr = device->Activate(__uuidof(IAudioClient),CLSCTX_ALL,nullptr,&client);
    if (FAILED(hr) || !raw) return hr;
    ComPtr<IAudioClient2> client2;
    hr = client.As(&client2);
    if (FAILED(hr)) return hr;
    AudioClientProperties properties{};
    properties.cbSize = sizeof properties;
    properties.bIsOffload = FALSE;
    properties.eCategory = AudioCategory_Other;
    properties.Options = AUDCLNT_STREAMOPTIONS_RAW;
    return client2->SetClientProperties(&properties);
}

float amplitude(float db) { return std::pow(10.f,db/20.f); }

void monitorSamples(float* dst, const float* src, UINT32 frames, UINT32 channels, float start, float target)
{
    // Ramp changes across one capture packet, using identical gain on L and R.
    const float step=(target-start)/frames;
    auto sample = [](float v,float gain) { return std::isfinite(v) ? std::clamp(v*gain,-1.f,1.f) : 0.f; };
    for (UINT32 i=0;i<frames;++i,src+=channels) {
        const float gain=start+step*(i+1);
        const float left=sample(src[0],gain);
        *dst++ = left;
        *dst++ = channels>1 ? sample(src[1],gain) : left;
    }
}

HRESULT listen(HANDLE stop, const std::wstring& input, const std::wstring& output, bool rawOutput,
               const std::atomic<float>& gain, std::atomic<bool>& running)
{
    const HRESULT init = CoInitializeEx(nullptr,COINIT_MULTITHREADED);
    if (FAILED(init)) return init;
    struct Apartment { ~Apartment() { CoUninitialize(); } } apartment;
    ComPtr<IMMDeviceEnumerator> devices;
    HRESULT hr = CoCreateInstance(__uuidof(MMDeviceEnumerator),nullptr,CLSCTX_ALL,IID_PPV_ARGS(&devices));
    if (FAILED(hr)) return hr;
    Event ready;
    if (!ready.value) return HRESULT_FROM_WIN32(GetLastError());
    ComPtr<IAudioClient> mic,sink;
    if (FAILED(hr=open(devices.Get(),input,mic,false)) || FAILED(hr=open(devices.Get(),output,sink,rawOutput))) return hr;
    WAVEFORMATEX* native = nullptr;
    if (FAILED(hr=mic->GetMixFormat(&native))) return hr;
    const UINT32 rate = native->nSamplesPerSec;
    const WORD channels = native->nChannels==1 ? 1 : 2;
    CoTaskMemFree(native);
    WAVEFORMATEX source{WAVE_FORMAT_IEEE_FLOAT,channels,rate,rate*channels*4,WORD(channels*4),32,0};
    WAVEFORMATEX stereo{WAVE_FORMAT_IEEE_FLOAT,2,rate,rate*8,8,32,0};
    constexpr DWORD convert=AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM;
    constexpr REFERENCE_TIME buffer=600000; // 60 ms maximum, not a target delay.
    if (FAILED(hr=mic->Initialize(AUDCLNT_SHAREMODE_SHARED,convert|AUDCLNT_STREAMFLAGS_EVENTCALLBACK,buffer,0,&source,nullptr)) ||
        FAILED(hr=mic->SetEventHandle(ready.value)) ||
        FAILED(hr=sink->Initialize(AUDCLNT_SHAREMODE_SHARED,convert,buffer,0,&stereo,nullptr))) return hr;
    ComPtr<IAudioCaptureClient> capture;
    ComPtr<IAudioRenderClient> render;
    UINT32 capacity=0;
    if (FAILED(hr=mic->GetService(IID_PPV_ARGS(&capture))) || FAILED(hr=sink->GetService(IID_PPV_ARGS(&render))) ||
        FAILED(hr=sink->GetBufferSize(&capacity))) return hr;
    HANDLE events[] = {stop,ready.value};
    if (WaitForSingleObject(stop,0)==WAIT_OBJECT_0) return S_OK;
    if (FAILED(hr=mic->Start())) return hr;
    running = true;
    bool started=false;
    float current=gain.load(std::memory_order_relaxed);
    for (;;) {
        const DWORD wait=WaitForMultipleObjects(2,events,FALSE,2500);
        if (wait==WAIT_OBJECT_0) break;
        // A virtual cable can be silent for minutes while no music is playing.
        if (wait==WAIT_TIMEOUT) continue;
        if (wait!=WAIT_OBJECT_0+1) return HRESULT_FROM_WIN32(GetLastError());
        for (;;) {
            BYTE* src=nullptr;
            UINT32 frames=0,queued=0;
            DWORD flags=0;
            hr=capture->GetBuffer(&src,&frames,&flags,nullptr,nullptr);
            if (hr==AUDCLNT_S_BUFFER_EMPTY) break;
            if (FAILED(hr)) return hr;
            // Never queue up a backlog when independent device clocks drift.
            hr=sink->GetCurrentPadding(&queued);
            const UINT32 count=std::min(frames,capacity-std::min(queued,capacity));
            BYTE* dst=nullptr;
            if (SUCCEEDED(hr) && count && SUCCEEDED(hr=render->GetBuffer(count,&dst))) {
                const bool silent=(flags&AUDCLNT_BUFFERFLAGS_SILENT)!=0;
                const float target=gain.load(std::memory_order_relaxed);
                if (!silent) monitorSamples(reinterpret_cast<float*>(dst),reinterpret_cast<const float*>(src),count,channels,current,target);
                current=target;
                hr=render->ReleaseBuffer(count,silent ? AUDCLNT_BUFFERFLAGS_SILENT : 0);
            }
            const auto released=capture->ReleaseBuffer(frames);
            if (FAILED(hr)) return hr;
            if (FAILED(released)) return released;
            if (!started && queued+count>=std::min(capacity,rate/50)) {
                if (FAILED(hr=sink->Start())) return hr;
                started=true;
            }
        }
    }
    mic->Stop();
    if (started) sink->Stop();
    return S_OK;
}
}

struct InputMonitor::Stream {
    Event stop;
    std::atomic<float> level;
    std::atomic<bool> running{false};
    std::future<HRESULT> result;
    explicit Stream(float db) : level(amplitude(db)) {}
    ~Stream() { if (stop.value) SetEvent(stop.value); } // Future joins before the event closes.
};

InputMonitor::InputMonitor() = default;
InputMonitor::~InputMonitor() = default;

void InputMonitor::start(const Endpoint& input, const Endpoint& output, bool rawOutput)
{
    stop();
    stream = std::make_unique<Stream>(gain);
    inputId=input.id;
    outputId=output.id;
    raw=rawOutput;
    if (!stream->stop.value) return;
    stream->result = std::async(std::launch::async,[s=stream.get(),in=inputId,out=outputId,rawOutput,cable=input.vb==VbRole::CableOutput] {
        // A newly attached APO can invalidate the first WASAPI clients while
        // Windows Audio finishes restarting. Reopen only the same cable pair.
        const auto deadline = GetTickCount64()+5000;
        for (;;) {
            const auto hr = listen(s->stop.value,in,out,rawOutput,s->level,s->running);
            s->running = false;
            if (!cable || hr!=AUDCLNT_E_DEVICE_INVALIDATED || GetTickCount64()>=deadline) return hr;
            if (WaitForSingleObject(s->stop.value,250)!=WAIT_TIMEOUT) return S_OK;
        }
    });
}

bool InputMonitor::running() const
{
    return stream && stream->running;
}

void InputMonitor::setGainDb(float db)
{
    gain=db;
    if (stream) stream->level.store(amplitude(db),std::memory_order_relaxed);
}

void InputMonitor::stop()
{
    stream.reset();
    inputId.clear();
    outputId.clear();
    raw=false;
}

std::wstring InputMonitor::poll()
{
    if (!stream) return {};
    if (stream->result.valid() && stream->result.wait_for(std::chrono::seconds(0))!=std::future_status::ready) return {};
    const HRESULT hr=stream->result.valid() ? stream->result.get() : E_OUTOFMEMORY;
    stop();
    if (hr==E_ACCESSDENIED) return L"Allow microphone access for desktop apps in Windows privacy settings.";
    if (hr==AUDCLNT_E_DEVICE_INVALIDATED) return L"Listening stopped. Check both audio devices.";
    wchar_t error[96];
    swprintf_s(error,L"Listening stopped. Check input and playback availability (0x%08lX).",hr);
    return error;
}
