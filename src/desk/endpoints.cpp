// SPDX-License-Identifier: GPL-2.0-or-later
#include "endpoints.h"

#include <windows.h>
#include <objbase.h>
#include <mmreg.h>
#include <ks.h>
#include <ksmedia.h>
#include <initguid.h>
#include <mmdeviceapi.h>
#include <functiondiscoverykeys_devpkey.h>
#include <audioclient.h>
#include <wrl/client.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstring>
#include <cwchar>
#include <iterator>
#include <mutex>
#include <optional>
#include <thread>
#include <utility>

namespace {
using Microsoft::WRL::ComPtr;
using namespace std::chrono_literals;

struct Apartment {
    HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    ~Apartment() { if (SUCCEEDED(hr)) CoUninitialize(); }
};

HRESULT enumerate(ComPtr<IMMDeviceEnumerator>& devices)
{
    return CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&devices));
}

std::wstring deviceId(IMMDevice* device)
{
    wchar_t* raw = nullptr;
    if (FAILED(device->GetId(&raw))) return {};
    std::wstring id(raw);
    CoTaskMemFree(raw);
    return id;
}

struct Property : PROPVARIANT {
    Property(IPropertyStore* store, REFPROPERTYKEY key) : PROPVARIANT{}
    {
        store->GetValue(key, this);
    }
    ~Property() { PropVariantClear(this); }
};

void describeFormat(Endpoint& endpoint, const WAVEFORMATEX& format)
{
    endpoint.rate = static_cast<int>(format.nSamplesPerSec);
    const int channels = endpoint.channels = format.nChannels;
    DWORD mask = 0;
    if (format.wFormatTag == WAVE_FORMAT_EXTENSIBLE && format.cbSize >= sizeof(WAVEFORMATEXTENSIBLE) - sizeof(WAVEFORMATEX))
        mask = reinterpret_cast<const WAVEFORMATEXTENSIBLE&>(format).dwChannelMask;
    endpoint.frontLR = channels >= 2 && (mask ? (mask & 3) == 3 : channels <= 8 && channels % 2 == 0);
}

bool assigned(const std::wstring& guid, bool& disabled, bool capture);

void describe(IMMDevice* device, Endpoint& endpoint, bool installed, bool capture)
{
    ComPtr<IPropertyStore> store;
    if (SUCCEEDED(device->OpenPropertyStore(STGM_READ, &store))) {
        Property name(store.Get(), PKEY_Device_FriendlyName);
        Property guid(store.Get(), PKEY_AudioEndpoint_GUID);
        if (name.vt == VT_LPWSTR) endpoint.name = name.pwszVal;
        if (guid.vt == VT_LPWSTR) endpoint.guid = guid.pwszVal;
        if (installed) {
            Property disabled(store.Get(), PKEY_AudioEndpoint_Disable_SysFx);
            if (disabled.vt == VT_UI4 && disabled.ulVal) endpoint.effectsOff = true;
        }
    }
    if (endpoint.guid.empty()) {
        const auto brace = endpoint.id.rfind(L'{');
        if (brace != std::wstring::npos) endpoint.guid = endpoint.id.substr(brace);
    } else if (endpoint.guid.front() != L'{') {
        endpoint.guid = L"{" + endpoint.guid + L"}";
    }
    if (endpoint.name.empty()) endpoint.name = endpoint.id;
    const bool configured = installed && assigned(endpoint.guid,endpoint.effectsOff,capture);
    endpoint.effectsOff &= configured;
    endpoint.attached = configured && !endpoint.effectsOff;
    if (capture) return; // Don't activate the microphone until Listen is selected.

    ComPtr<IAudioClient> client;
    WAVEFORMATEX* format = nullptr;
    endpoint.frontLR = false;
    if (SUCCEEDED(device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, &client)) &&
        SUCCEEDED(client->GetMixFormat(&format))) {
        describeFormat(endpoint, *format);
        CoTaskMemFree(format);
    } else if (store) {
        Property saved(store.Get(), PKEY_AudioEngine_DeviceFormat);
        if (saved.vt == VT_BLOB && saved.blob.cbSize >= sizeof(WAVEFORMATEX)) {
            const auto* wave = reinterpret_cast<const WAVEFORMATEX*>(saved.blob.pBlobData);
            if (saved.blob.cbSize >= sizeof(WAVEFORMATEX) + wave->cbSize) describeFormat(endpoint, *wave);
        }
    }
}

// The installer registers both classes, then assigns pre/post processing in
// LFX/GFX, SFX/MFX or SFX/EFX. Child APO backup keys are not active routes.
constexpr wchar_t preMix[] = L"{EACD2258-FCAC-4FF4-B36D-419E924A6D79}";
constexpr wchar_t postMix[] = L"{EC1CC9CE-FAED-4822-828A-82A81A6F018F}";

struct Key {
    HKEY handle = nullptr;
    explicit Key(const std::wstring& path)
    {
        RegOpenKeyExW(HKEY_LOCAL_MACHINE, path.c_str(), 0, KEY_QUERY_VALUE | KEY_WOW64_64KEY, &handle);
    }
    ~Key() { if (handle) RegCloseKey(handle); }
};

bool registered()
{
    for (const auto* clsid : {preMix, postMix}) {
        if (!Key(std::wstring(L"SOFTWARE\\Classes\\AudioEngine\\AudioProcessingObjects\\") + clsid).handle ||
            !Key(std::wstring(L"SOFTWARE\\Classes\\CLSID\\") + clsid).handle) return false;
    }
    return true;
}

bool assigned(const std::wstring& guid, bool& effectsOff, bool capture)
{
    Key fx(std::wstring(L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\MMDevices\\Audio\\")+
           (capture ? L"Capture\\" : L"Render\\")+guid+L"\\FxProperties");
    if (!fx.handle) return false;
    DWORD disabled = 0, size = sizeof disabled;
    if (RegGetValueW(fx.handle, nullptr, L"{1da5d803-d492-4edd-8c23-e0c0ffee7f0e},5", RRF_RT_REG_DWORD,
                     nullptr, &disabled, &size) == ERROR_SUCCESS && disabled) effectsOff = true;

    constexpr const wchar_t* slots[] = {
        L"{d04e05a6-594b-4fb6-a80d-01af5eed7d1d},1", L"{d04e05a6-594b-4fb6-a80d-01af5eed7d1d},2",
        L"{d04e05a6-594b-4fb6-a80d-01af5eed7d1d},5", L"{d04e05a6-594b-4fb6-a80d-01af5eed7d1d},6",
        L"{d04e05a6-594b-4fb6-a80d-01af5eed7d1d},7"
    };
    for (auto name : slots) {
        wchar_t value[64];
        size = sizeof value;
        if (RegGetValueW(fx.handle, nullptr, name, RRF_RT_REG_SZ, nullptr, value, &size) == ERROR_SUCCESS &&
            (!_wcsicmp(value, preMix) || !_wcsicmp(value, postMix))) return true;
    }
    return false;
}

struct Peaks {
    float left = 0, right = 0;
    bool clipL = false, clipR = false;

    void merge(const Peaks& other)
    {
        left = std::max(left, other.left);
        right = std::max(right, other.right);
        clipL |= other.clipL;
        clipR |= other.clipR;
    }
};

// Binary contract with EqualizerAPO::publishPeakMeter (Lyra 0.0.7).
struct Slot {
    volatile LONG claimed, left, right, clipL, clipR;
    wchar_t guid[64];
};
struct Shared {
    volatile LONG version, reserved[3];
    Slot slots[16];
};
static_assert(sizeof(Slot) == 148 && sizeof(Shared) == 2384);

float takePeak(volatile LONG& field)
{
    // The writer only raises a maximum. Drain it atomically each interval so
    // quieter subsequent blocks still register; keep the display hold locally.
    const LONG bits = InterlockedExchange(&field, 0);
    float value;
    std::memcpy(&value, &bits, sizeof value);
    return std::isfinite(value) ? value : 0.f;
}

struct Tap {
    Shared* view = nullptr;
    ULONGLONG retry = 0;
    ~Tap() { if (view) UnmapViewOfFile(view); }

    bool poll(const std::wstring& guid, Peaks& peaks)
    {
        if (!view) {
            const auto now = GetTickCount64();
            if (now < retry) return false;
            retry = now + 100;
            constexpr DWORD access = FILE_MAP_READ | FILE_MAP_WRITE;
            HANDLE mapping = OpenFileMappingW(access, FALSE, L"Global\\LyraEQPeakMeter_v1");
            if (!mapping) return false;
            view = static_cast<Shared*>(MapViewOfFile(mapping, access, 0, 0, sizeof(Shared)));
            CloseHandle(mapping);
            if (!view) return false;
        }
        if (view->version != 1) {
            UnmapViewOfFile(view);
            view = nullptr;
            return false;
        }
        bool matched = false;
        for (auto& slot : view->slots) {
            if (slot.claimed != 1) continue;
            MemoryBarrier(); // The writer publishes the GUID before setting claimed.
            const bool braced = slot.guid[0] == L'{';
            const auto length = braced ? 38 : 36;
            const auto* target = braced ? guid.c_str() : guid.c_str() + 1;
            if (slot.guid[length] != 0 || _wcsnicmp(slot.guid, target, length)) continue;
            const Peaks block{takePeak(slot.left), takePeak(slot.right),
                              InterlockedExchange(&slot.clipL, 0) != 0, InterlockedExchange(&slot.clipR, 0) != 0};
            peaks.merge(block);
            matched = true;
        }
        return matched;
    }
};

struct Loopback {
    ComPtr<IAudioClient> client;
    ComPtr<IAudioCaptureClient> capture;
    int channels = 0;
    OutputEnergy energy;
    ~Loopback() { if (capture) client->Stop(); }

    HRESULT start(const std::wstring& id)
    {
        ComPtr<IMMDeviceEnumerator> devices;
        ComPtr<IMMDevice> device;
        HRESULT hr = enumerate(devices);
        if (FAILED(hr)) return hr;
        hr = devices->GetDevice(id.c_str(), &device);
        if (FAILED(hr)) return hr;
        hr = device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, &client);
        if (FAILED(hr)) return hr;
        WAVEFORMATEX* mix = nullptr;
        hr = client->GetMixFormat(&mix);
        if (FAILED(hr)) return hr;
        // Prefer the native float stream (including multichannel front L/R).
        // For integer mixes request stereo float conversion from the engine.
        const bool native = mix->wBitsPerSample == 32 && (mix->wFormatTag == WAVE_FORMAT_IEEE_FLOAT ||
            (mix->wFormatTag == WAVE_FORMAT_EXTENSIBLE &&
             reinterpret_cast<WAVEFORMATEXTENSIBLE*>(mix)->SubFormat == KSDATAFORMAT_SUBTYPE_IEEE_FLOAT));
        WAVEFORMATEX stereo{WAVE_FORMAT_IEEE_FLOAT, 2, mix->nSamplesPerSec, mix->nSamplesPerSec * 8, 8, 32, 0};
        auto* format = native ? mix : &stereo;
        channels = format->nChannels;
        energy.setRate(format->nSamplesPerSec);
        const DWORD flags = AUDCLNT_STREAMFLAGS_LOOPBACK | (native ? 0 : AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM);
        hr = client->Initialize(AUDCLNT_SHAREMODE_SHARED, flags, 1000000, 0, format, nullptr);
        CoTaskMemFree(mix);
        if (FAILED(hr)) return hr;
        hr = client->GetService(IID_PPV_ARGS(&capture));
        return FAILED(hr) ? hr : client->Start();
    }

    HRESULT read(Peaks& peaks, bool track)
    {
        for (;;) {
            BYTE* data;
            UINT32 frames;
            DWORD flags;
            HRESULT hr = capture->GetBuffer(&data, &frames, &flags, nullptr, nullptr);
            if (hr == AUDCLNT_S_BUFFER_EMPTY) return S_OK;
            if (FAILED(hr)) return hr;
            if (!(flags & AUDCLNT_BUFFERFLAGS_SILENT)) {
                const auto* sample = reinterpret_cast<const float*>(data);
                for (UINT32 i = 0; i < frames; ++i, sample += channels) {
                    const float l = std::abs(sample[0]), r = std::abs(sample[channels > 1 ? 1 : 0]);
                    if (std::isfinite(l)) peaks.left = std::max(peaks.left, l);
                    if (std::isfinite(r)) peaks.right = std::max(peaks.right, r);
                    if (track && std::isfinite(l) && std::isfinite(r))
                        energy.add(sample[0],sample[channels > 1 ? 1 : 0]);
                }
            }
            hr = capture->ReleaseBuffer(frames);
            if (FAILED(hr)) return hr;
        }
    }
};

std::vector<Endpoint> endpoints(IMMDeviceEnumerator* devices, EDataFlow flow, bool installed)
{
    ComPtr<IMMDeviceCollection> list;
    UINT count = 0;
    if (FAILED(devices->EnumAudioEndpoints(flow, DEVICE_STATE_ACTIVE, &list)) || FAILED(list->GetCount(&count))) return {};

    ComPtr<IMMDevice> primary;
    std::wstring normal;
    if (SUCCEEDED(devices->GetDefaultAudioEndpoint(flow, eConsole, &primary))) normal = deviceId(primary.Get());
    std::vector<Endpoint> result;
    result.reserve(count);
    for (UINT i = 0; i < count; ++i) {
        ComPtr<IMMDevice> device;
        if (FAILED(list->Item(i, &device))) continue;
        Endpoint endpoint;
        endpoint.id = deviceId(device.Get());
        if (endpoint.id.empty()) continue;
        describe(device.Get(), endpoint, installed,flow==eCapture);
        endpoint.normal = !_wcsicmp(normal.c_str(), endpoint.id.c_str());
        result.push_back(std::move(endpoint));
    }
    std::sort(result.begin(), result.end(), [](const Endpoint& a, const Endpoint& b) {
        if (a.normal != b.normal) return a.normal;
        const int byName = _wcsicmp(a.name.c_str(), b.name.c_str());
        return byName ? byName < 0 : a.id < b.id;
    });
    return result;
}

}

Endpoints scanEndpoints()
{
    Apartment com;
    ComPtr<IMMDeviceEnumerator> devices;
    if (FAILED(com.hr) || FAILED(enumerate(devices))) return {};
    const bool installed = registered();
    return {endpoints(devices.Get(),eRender,installed),endpoints(devices.Get(),eCapture,installed)};
}

struct Meter::State {
    std::mutex mutex;
    std::condition_variable changed;
    std::wstring id, guid;
    unsigned request = 0;
    bool quit = false, clearing = false, tapping = false;
    Peaks pending;
    bool tracking = false;
    Levels levels;
    HRESULT result = E_PENDING;

    // UI thread only.
    HRESULT displayed = E_PENDING;
    ULONGLONG last = 0, untilL = 0, untilR = 0;

    std::thread worker{[this] { run(); }};
    ~State()
    {
        {
            std::lock_guard lock(mutex);
            quit = true;
        }
        changed.notify_one();
        worker.join();
    }

    void run()
    {
        Apartment com;
        for (;;) {
            std::unique_lock lock(mutex);
            changed.wait(lock, [&] { return quit || !id.empty(); });
            if (quit) return;
            const auto current = request;
            const auto device = id, key = guid;
            bool track = tracking;
            lock.unlock();

            // Only this thread opens, drains, stops and releases the stream.
            // Changing devices never waits on WASAPI from the window thread.
            Tap tap;
            std::optional<Loopback> stream;
            ULONGLONG retry = 0;
            HRESULT hr = com.hr;
            for (;;) {
                Peaks peaks;
                const bool matched = key.size() == 38 && tap.poll(key, peaks);
                Levels block;
                if (matched && !track) {
                    stream.reset();
                    retry = 0;
                } else if (SUCCEEDED(com.hr)) {
                    if (!stream && GetTickCount64() >= retry) hr = stream.emplace().start(device);
                    if (stream) {
                        // Keep post-APO peaks intact. Only Real needs PCM for the bass band.
                        Peaks loop;
                        if (SUCCEEDED(hr)) hr = stream->read(matched ? loop : peaks,track);
                        if (track) block = stream->energy.take();
                        if (FAILED(hr)) {
                            stream.reset();
                            retry = GetTickCount64() + 1000;
                        }
                    }
                }
                std::unique_lock publish(mutex);
                auto obsolete = [&] { return quit || current != request; };
                if (obsolete()) break;
                tapping = matched;
                result = matched ? S_OK : hr;
                if (!clearing) pending.merge(peaks);
                if (track && tracking) {
                    if (!stream && matched) block = {peaks.left,peaks.right,0};
                    levels.left = std::max(levels.left,block.left);
                    levels.right = std::max(levels.right,block.right);
                    levels.bass = std::max(levels.bass,block.bass);
                }
                clearing = false;
                if (changed.wait_for(publish, FAILED(result) ? 100ms : 16ms, obsolete)) break;
                track = tracking;
            }
        }
    }
};

Meter::Meter() = default;
Meter::~Meter() = default;

void Meter::monitor(const Endpoint* endpoint)
{
    if (!state) {
        if (!endpoint) return;
        state = std::make_unique<State>();
    }
    {
        std::lock_guard lock(state->mutex);
        if (endpoint && state->id == endpoint->id && state->guid == endpoint->guid) return;
        state->id = endpoint ? endpoint->id.c_str() : L"";
        state->guid = endpoint ? endpoint->guid.c_str() : L"";
        ++state->request;
        state->pending = {};
        state->levels = {};
        state->clearing = state->tapping = false;
        state->displayed = state->result = E_PENDING;
    }
    state->changed.notify_one();
    left = right = holdL = holdR = 0;
    levels = {};
    clipL = clipR = tap = available = false;
    status = endpoint ? L"Connecting" : L"No output";
    state->last = GetTickCount64();
}

void Meter::reset()
{
    holdL = holdR = 0;
    clipL = clipR = false;
    if (!state) return;
    std::lock_guard lock(state->mutex);
    state->pending = {};
    state->clearing = true;
}

void Meter::tick(bool trackBeats)
{
    if (!state) return;
    Peaks peaks;
    HRESULT hr;
    bool matched;
    {
        std::lock_guard lock(state->mutex);
        if (state->id.empty()) return;
        peaks = std::exchange(state->pending, {});
        state->tracking = trackBeats;
        levels = std::exchange(state->levels,{});
        hr = state->result;
        matched = state->tapping;
    }
    if (state->displayed != hr || tap != matched) {
        state->displayed = hr;
        tap = matched;
        available = SUCCEEDED(hr);
        if (available) status = tap ? L"Post-APO" : L"Loopback";
        else {
            wchar_t error[48];
            std::swprintf(error, std::size(error), L"Meter unavailable (0x%08lX)", static_cast<unsigned long>(hr));
            status = error;
        }
    }
    const auto now = GetTickCount64();
    const auto elapsed = now - std::exchange(state->last, now);
    constexpr float warning = .89125094f; // −1 dBFS
    clipL |= peaks.clipL || peaks.left >= warning;
    clipR |= peaks.clipR || peaks.right >= warning;
    if (left == 0 && right == 0 && holdL == 0 && holdR == 0 && peaks.left == 0 && peaks.right == 0) return;
    const float decay = std::pow(10.f, -24.f * static_cast<float>(elapsed) / 20000.f);
    auto update = [&](float peak, float& level, float& hold, ULONGLONG& until) {
        level = std::max(peak, level > .001f ? level * decay : 0.f);
        if (now >= until) hold = hold > .001f ? hold * decay : 0.f;
        if (peak > 0 && peak >= hold) {
            hold = peak;
            until = now + 500;
        }
    };
    update(peaks.left, left, holdL, state->untilL);
    update(peaks.right, right, holdR, state->untilR);
}
