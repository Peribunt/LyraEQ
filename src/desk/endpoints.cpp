// SPDX-License-Identifier: GPL-2.0-or-later
#include "endpoints.h"

#include <windows.h>
#include <cfgmgr32.h>
#include <objbase.h>
#include <mmreg.h>
#include <ks.h>
#include <ksmedia.h>
#include <initguid.h>
#include <devpkey.h>
#include <mmdeviceapi.h>
#include <devicetopology.h>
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
using Name = std::wstring_view;

bool same(Name a, Name b)
{
    return a.size() == b.size() && !_wcsnicmp(a.data(), b.data(), a.size());
}

bool starts(Name text, Name prefix)
{
    return same(text.substr(0, prefix.size()), prefix);
}

Name unnumbered(Name adapter)
{
    // Windows can prefix another installation of the same adapter with "2- ".
    const auto end = adapter.find_first_not_of(L"0123456789");
    if (end && end != Name::npos && starts(adapter.substr(end), L"- ")) adapter.remove_prefix(end + 2);
    return adapter;
}
}

bool lyra::detail::legacyLyra(Name instance, Name product)
{
    constexpr Name music = L"USB\\VID_1209&PID_1E71\\", media = L"USB\\VID_1209&PID_1E72\\";
    if (instance.size() <= music.size()) return false;
    const auto serial = instance.substr(music.size());
    return (starts(instance, music) && (same(serial, L"LyraMusic01") || same(product, L"Lyra Music"))) ||
           (starts(instance, media) && (same(serial, L"LyraMedia01") || same(product, L"Lyra Media")));
}

VbRole lyra::detail::vbRole(bool capture, Name adapter, Name description, Name friendly, Name pin)
{
    // The configured friendly name is normally "endpoint (adapter)". Never
    // let an edited label override an available adapter or driver pin name.
    const auto split = friendly.rfind(L" (");
    if (split != Name::npos && friendly.back() == L')') {
        if (adapter.empty()) adapter = friendly.substr(split + 2, friendly.size() - split - 3);
        friendly = friendly.substr(0, split);
    }
    adapter = unnumbered(adapter);
    if (!starts(adapter, L"VB-Audio ")) return VbRole::Other;
    Name label = description.empty() ? friendly : description;
    // Some topologies only provide a generic connector name (e.g. "Line").
    if (starts(pin, L"CABLE ") || starts(pin, L"Voicemeeter ")) label = pin;
    if (same(adapter, L"VB-Audio Virtual Cable")) {
        // One capture, but recent drivers expose a second "CABLE In 16 Ch" render.
        if (capture) return VbRole::CableOutput;
        if (same(label, L"CABLE In 16 Ch") || same(label, L"CABLE In 16ch")) return VbRole::Cable16;
        if (same(label, L"CABLE Input") || same(label, L"Lyra Music")) return VbRole::CableInput;
    }
    if (!capture && (same(adapter, L"VB-Audio Voicemeeter AUX VAIO") ||
        (same(adapter, L"VB-Audio Voicemeeter VAIO") && same(label, L"Voicemeeter AUX Input"))))
        return VbRole::AuxInput;
    return VbRole::Virtual;
}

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
        if (store) store->GetValue(key, this);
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
bool needsCableRepair(const std::wstring& guid);
bool ownsMediaLabel(const std::wstring& guid);
bool hasMusicIcon(const std::wstring& guid);

VbRole adapterRole(IMMDevice* device, bool capture, Name card, Name label, Name friendly)
{
    const auto role = lyra::detail::vbRole(capture, card, label, friendly);
    if (capture || role == VbRole::Other) return role;

    // Get the adapter-side bridge pin, not the renameable MMDevice connector.
    // This reads topology only, without starting an audio stream.
    ComPtr<IDeviceTopology> topology;
    ComPtr<IConnector> connector, bridge;
    ComPtr<IPart> part;
    wchar_t* pin = nullptr;
    if (FAILED(device->Activate(__uuidof(IDeviceTopology), CLSCTX_ALL, nullptr, &topology)) ||
        FAILED(topology->GetConnector(0, &connector)) || FAILED(connector->GetConnectedTo(&bridge)) ||
        FAILED(bridge.As(&part)) || FAILED(part->GetName(&pin)) || !pin) return role;
    const auto fromPin = lyra::detail::vbRole(false, card, label, friendly, pin);
    CoTaskMemFree(pin);
    return fromPin;
}

Name nodeProperty(DEVINST node, const DEVPROPKEY& key, wchar_t (&buffer)[256])
{
    ULONG bytes = sizeof buffer;
    DEVPROPTYPE type;
    if (CM_Get_DevNode_PropertyW(node, &key, &type, reinterpret_cast<PBYTE>(buffer), &bytes, 0) != CR_SUCCESS ||
        type != DEVPROP_TYPE_STRING) return {};
    return buffer;
}

VbRole deviceRole(IMMDevice* device, IPropertyStore* store, const Endpoint& endpoint, bool capture, Name label)
{
    Property adapter(store, PKEY_DeviceInterface_FriendlyName);
    Name card = adapter.vt == VT_LPWSTR ? adapter.pwszVal : L"";
    if (starts(unnumbered(card), L"VB-Audio ")) return adapterRole(device, capture, card, label, endpoint.name);

    // Recover missing MMDevice adapter names and walk past composite USB
    // interfaces to exclude legacy Lyra devices from the physical A1 list.
    std::wstring instance = L"SWD\\MMDEVAPI\\" + endpoint.id;
    DEVINST node;
    wchar_t parentName[256];
    if (CM_Locate_DevNodeW(&node, instance.data(), CM_LOCATE_DEVNODE_NORMAL) == CR_SUCCESS) {
        for (int level = 0; level < 5; ++level) {
            DEVINST parent;
            wchar_t path[MAX_DEVICE_ID_LEN];
            if (CM_Get_Parent(&parent, node, 0) != CR_SUCCESS ||
                CM_Get_Device_IDW(parent, path, MAX_DEVICE_ID_LEN, 0) != CR_SUCCESS) break;
            node = parent;
            if (!level) {
                const auto name = nodeProperty(node, DEVPKEY_Device_DeviceDesc, parentName);
                if (card.empty() || starts(name, L"VB-Audio ")) card = name;
            }
            if (!starts(path, L"USB\\VID_1209&PID_")) continue;
            wchar_t product[256];
            if (lyra::detail::legacyLyra(path, nodeProperty(node, DEVPKEY_Device_BusReportedDeviceDesc, product)))
                return VbRole::Virtual;
        }
    }
    return adapterRole(device, capture, card, label, endpoint.name);
}

ComPtr<IPropertyStore> identify(IMMDevice* device, Endpoint& endpoint, bool installed, bool capture)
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
    Property connection(store.Get(), PKEY_Device_DeviceDesc);
    const Name label = connection.vt==VT_LPWSTR ? connection.pwszVal : L"";
    endpoint.vb = deviceRole(device, store.Get(), endpoint, capture, label);
    if (!capture)
        endpoint.needsNameUpdate = (endpoint.vb==VbRole::CableInput && (!same(label,L"Lyra Music") || !hasMusicIcon(endpoint.guid))) ||
                                   (endpoint.physical() && label==L"Lyra Media" && ownsMediaLabel(endpoint.guid));
    return store;
}

void describe(IMMDevice* device, Endpoint& endpoint, bool installed, bool capture)
{
    const auto store = identify(device, endpoint, installed, capture);
    if (capture) return; // Don't activate the microphone until Listen is selected.
    if (endpoint.attached && endpoint.vb==VbRole::CableInput)
        endpoint.needsCableRepair = needsCableRepair(endpoint.guid);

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
    wchar_t install[32768]{};
    DWORD bytes = sizeof install;
    if (RegGetValueW(HKEY_LOCAL_MACHINE,L"SOFTWARE\\EqualizerAPO",L"InstallPath",
                     RRF_RT_REG_SZ|RRF_RT_REG_EXPAND_SZ,nullptr,install,&bytes)!=ERROR_SUCCESS) return false;
    const std::wstring dll = std::wstring(install)+L"\\EqualizerAPO.dll";
    const DWORD dllAttributes = GetFileAttributesW(dll.c_str());
    if (dllAttributes==INVALID_FILE_ATTRIBUTES || (dllAttributes&FILE_ATTRIBUTE_DIRECTORY)) return false;

    wchar_t config[32768]{};
    bytes = sizeof config;
    if (RegGetValueW(HKEY_LOCAL_MACHINE,L"SOFTWARE\\EqualizerAPO",L"ConfigPath",
                     RRF_RT_REG_SZ|RRF_RT_REG_EXPAND_SZ,nullptr,config,&bytes)!=ERROR_SUCCESS) return false;
    const DWORD configAttributes = GetFileAttributesW(config);
    if (configAttributes==INVALID_FILE_ATTRIBUTES || !(configAttributes&FILE_ATTRIBUTE_DIRECTORY)) return false;

    DWORD protection = 0;
    bytes = sizeof protection;
    if (RegGetValueW(HKEY_LOCAL_MACHINE,L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Audio",
                     L"DisableProtectedAudioDG",RRF_RT_REG_DWORD,nullptr,&protection,&bytes)!=ERROR_SUCCESS ||
        protection!=1) return false;

    for (const auto* clsid : {preMix, postMix}) {
        if (!Key(std::wstring(L"SOFTWARE\\Classes\\AudioEngine\\AudioProcessingObjects\\") + clsid).handle) return false;
        const std::wstring serverPath = std::wstring(L"SOFTWARE\\Classes\\CLSID\\")+clsid+L"\\InprocServer32";
        wchar_t server[32768]{};
        bytes = sizeof server;
        if (RegGetValueW(HKEY_LOCAL_MACHINE,serverPath.c_str(),nullptr,RRF_RT_REG_SZ|RRF_RT_REG_EXPAND_SZ,
                         nullptr,server,&bytes)!=ERROR_SUCCESS || _wcsicmp(server,dll.c_str())) return false;
    }
    return true;
}

bool hasMusicIcon(const std::wstring& guid)
{
    // Upgrade old cable setups when routing is explicitly enabled. A later
    // manual icon choice in Windows must not cause repeated setup prompts.
    Key backup(L"SOFTWARE\\LyraDeskAudio\\"+guid);
    return backup.handle && RegQueryValueExW(backup.handle,L"After:IconPath",nullptr,nullptr,nullptr,nullptr)==ERROR_SUCCESS;
}

bool ownsMediaLabel(const std::wstring& guid)
{
    Key backup(L"SOFTWARE\\LyraDeskAudio\\"+guid);
    wchar_t label[32];
    DWORD size = sizeof label;
    return backup.handle && RegGetValueW(backup.handle,nullptr,L"After:ConnectionName",RRF_RT_REG_SZ,
                                        nullptr,label,&size)==ERROR_SUCCESS && !wcscmp(label,L"Lyra Media");
}

// Match the old Desk-owned cable layout only. Device Selector installations
// and pre-existing driver effects do not belong to Desk.
bool needsCableRepair(const std::wstring& guid)
{
    Key backup(L"SOFTWARE\\LyraDeskAudio\\"+guid);
    if (!backup.handle) return false;
    constexpr wchar_t after[] = L"After:{d04e05a6-594b-4fb6-a80d-01af5eed7d1d},7";
    wchar_t value[64];
    DWORD size = sizeof value;
    if (RegGetValueW(backup.handle,nullptr,after,RRF_RT_REG_SZ,nullptr,value,&size)!=ERROR_SUCCESS ||
        _wcsicmp(value,postMix)) return false;
    wchar_t before[] = L"Before:{d04e05a6-594b-4fb6-a80d-01af5eed7d1d},0";
    for (auto slot : {L'1',L'2',L'5',L'6',L'7'}) {
        before[std::size(before)-2] = slot;
        if (RegQueryValueExW(backup.handle,before,nullptr,nullptr,nullptr,nullptr)!=ERROR_FILE_NOT_FOUND) return false;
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
    // Device Selector can also put APOs in a composite effects list. A
    // registration anywhere in that chain must not be replaced by Setup.
    for (auto name : {L"{d04e05a6-594b-4fb6-a80d-01af5eed7d1d},13", L"{d04e05a6-594b-4fb6-a80d-01af5eed7d1d},14",
                      L"{d04e05a6-594b-4fb6-a80d-01af5eed7d1d},15"}) {
        if (RegGetValueW(fx.handle,nullptr,name,RRF_RT_REG_MULTI_SZ,nullptr,nullptr,&size)!=ERROR_SUCCESS) continue;
        std::vector<wchar_t> list(size/sizeof(wchar_t)+2);
        if (RegGetValueW(fx.handle,nullptr,name,RRF_RT_REG_MULTI_SZ,nullptr,list.data(),&size)!=ERROR_SUCCESS) continue;
        for (auto value = list.data(); *value; value += wcslen(value)+1)
            if (!_wcsicmp(value,preMix) || !_wcsicmp(value,postMix)) return true;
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

constexpr int SPECTRUM_FFT_SIZE = 4096;
constexpr float SPECTRUM_PI = 3.14159265358979323846f;

void analyzeSpectrum(const std::array<float,SPECTRUM_FFT_SIZE>& history,size_t write,int rate,
                     std::array<float,LYRA_SPECTRUM_BANDS>& bands)
{
    constexpr int N = SPECTRUM_FFT_SIZE;
    std::array<float,N> re{}, im{};
    for (int i=0;i<N;++i) {
        const float window = .5f-.5f*std::cos(2.f*SPECTRUM_PI*i/(N-1));
        re[i] = history[(write+i)%N]*window;
    }
    for (int i=1,j=0;i<N;++i) {
        int bit = N>>1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i<j) {
            std::swap(re[i],re[j]);
            std::swap(im[i],im[j]);
        }
    }
    for (int len=2;len<=N;len<<=1) {
        const float angle = -2.f*SPECTRUM_PI/len;
        const float stepR = std::cos(angle), stepI = std::sin(angle);
        for (int i=0;i<N;i+=len) {
            float wR = 1, wI = 0;
            for (int j=0;j<len/2;++j) {
                const int a = i+j, b = a+len/2;
                const float vR = re[b]*wR-im[b]*wI;
                const float vI = re[b]*wI+im[b]*wR;
                re[b] = re[a]-vR;
                im[b] = im[a]-vI;
                re[a] += vR;
                im[a] += vI;
                const float nextR = wR*stepR-wI*stepI;
                wI = wR*stepI+wI*stepR;
                wR = nextR;
            }
        }
    }
    const float safeRate = rate>0 ? float(rate) : 48000.f;
    const float scale = 4.f/float(N);
    for (int band=0;band<LYRA_SPECTRUM_BANDS;++band) {
        const float f0 = 20.f*std::pow(1000.f,float(band)/LYRA_SPECTRUM_BANDS);
        const float f1 = 20.f*std::pow(1000.f,float(band+1)/LYRA_SPECTRUM_BANDS);
        const int lo = std::clamp(int(std::lround(f0*N/safeRate)),1,N/2-1);
        const int hi = std::clamp(int(std::lround(f1*N/safeRate)),lo,N/2-1);
        float magnitude = 0;
        for (int bin=lo;bin<=hi;++bin)
            magnitude = std::max(magnitude,std::hypot(re[bin],im[bin]));
        const float amplitude = std::clamp(magnitude*scale,0.f,1.f);
        const float db = 20.f*std::log10(std::max(amplitude,1e-5f));
        bands[band] = std::clamp((db+60.f)/60.f,0.f,1.f);
    }
}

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
    int channels = 0, rate = 48000;
    std::array<float,SPECTRUM_FFT_SIZE> history{};
    size_t historyWrite = 0;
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
        rate = format->nSamplesPerSec>0 ? int(format->nSamplesPerSec) : 48000;
        history.fill(0);
        historyWrite = 0;
        const DWORD flags = AUDCLNT_STREAMFLAGS_LOOPBACK | (native ? 0 : AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM);
        hr = client->Initialize(AUDCLNT_SHAREMODE_SHARED, flags, 1000000, 0, format, nullptr);
        CoTaskMemFree(mix);
        if (FAILED(hr)) return hr;
        hr = client->GetService(IID_PPV_ARGS(&capture));
        return FAILED(hr) ? hr : client->Start();
    }

    HRESULT read(Peaks& peaks,std::array<float,LYRA_SPECTRUM_BANDS>& bands,bool& updated)
    {
        updated = false;
        bool received = false;
        for (;;) {
            BYTE* data;
            UINT32 frames;
            DWORD flags;
            HRESULT hr = capture->GetBuffer(&data, &frames, &flags, nullptr, nullptr);
            if (hr == AUDCLNT_S_BUFFER_EMPTY) break;
            if (FAILED(hr)) return hr;
            if (!(flags & AUDCLNT_BUFFERFLAGS_SILENT)) {
                const auto* sample = reinterpret_cast<const float*>(data);
                for (UINT32 i = 0; i < frames; ++i, sample += channels) {
                    const float rawL = sample[0], rawR = sample[channels > 1 ? 1 : 0];
                    const float l = std::abs(rawL), r = std::abs(rawR);
                    if (std::isfinite(l)) peaks.left = std::max(peaks.left, l);
                    if (std::isfinite(r)) peaks.right = std::max(peaks.right, r);
                    const float mono = std::isfinite(rawL) && std::isfinite(rawR) ? .5f*(rawL+rawR) : 0.f;
                    history[historyWrite++] = mono;
                    if (historyWrite == history.size()) historyWrite = 0;
                }
            } else {
                for (UINT32 i = 0; i < frames; ++i) {
                    history[historyWrite++] = 0.f;
                    if (historyWrite == history.size()) historyWrite = 0;
                }
            }
            received = true;
            hr = capture->ReleaseBuffer(frames);
            if (FAILED(hr)) return hr;
        }
        if (received) {
            analyzeSpectrum(history,historyWrite,rate,bands);
            updated = true;
        }
        return S_OK;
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

bool AudioDefaults::capture()
{
    Apartment com;
    ComPtr<IMMDeviceEnumerator> devices;
    if (FAILED(com.hr) || FAILED(enumerate(devices))) return false;
    for (auto flow : {eRender,eCapture}) {
        for (auto role : {eConsole,eMultimedia,eCommunications}) {
            ComPtr<IMMDevice> device;
            const auto hr = devices->GetDefaultAudioEndpoint(flow,role,&device);
            if (hr==E_NOTFOUND) continue;
            if (FAILED(hr)) return false;
            ids[flow][role] = deviceId(device.Get());
            if (ids[flow][role].empty()) return false;
        }
    }
    return true;
}

bool AudioDefaults::restoreAfterCableInstall(const Endpoints& active) const
{
    // IPolicyConfig has ten methods after IUnknown before SetDefaultEndpoint.
    struct __declspec(uuid("F8679F50-850A-41CF-9C72-430F290290C8")) Policy : IUnknown {
        virtual void STDMETHODCALLTYPE slot03() = 0; virtual void STDMETHODCALLTYPE slot04() = 0;
        virtual void STDMETHODCALLTYPE slot05() = 0; virtual void STDMETHODCALLTYPE slot06() = 0;
        virtual void STDMETHODCALLTYPE slot07() = 0; virtual void STDMETHODCALLTYPE slot08() = 0;
        virtual void STDMETHODCALLTYPE slot09() = 0; virtual void STDMETHODCALLTYPE slot10() = 0;
        virtual void STDMETHODCALLTYPE slot11() = 0; virtual void STDMETHODCALLTYPE slot12() = 0;
        virtual HRESULT STDMETHODCALLTYPE SetDefaultEndpoint(LPCWSTR,ERole) = 0;
    };
    constexpr CLSID client{0x870af99c,0x171d,0x4f9e,{0xaf,0x0d,0xe6,0x3d,0xf4,0x0c,0x2b,0xc9}};
    // Read all roles before writing any: Windows can couple console and media.
    Apartment com;
    AudioDefaults current;
    if (FAILED(com.hr) || !current.capture()) return false;
    ComPtr<Policy> policy;
    bool restored = true;
    for (auto flow : {eRender,eCapture}) {
        const auto& list = flow==eRender ? active.playback : active.inputs;
        for (auto role : {eConsole,eMultimedia,eCommunications}) {
            const auto& previous = ids[flow][role];
            const auto& now = current.ids[flow][role];
            if (previous.empty() || same(previous,now)) continue;
            const auto cable = std::find_if(list.begin(),list.end(),[&](const Endpoint& d){ return same(d.id,now); });
            if (cable==list.end() || (cable->vb!=VbRole::CableInput && cable->vb!=VbRole::Cable16 &&
                                      cable->vb!=VbRole::CableOutput)) continue;
            if (std::none_of(list.begin(),list.end(),[&](const Endpoint& d){ return same(d.id,previous); })) {
                restored = false;
                continue;
            }
            if (!policy && FAILED(CoCreateInstance(client,nullptr,CLSCTX_ALL,IID_PPV_ARGS(&policy)))) return false;
            if (FAILED(policy->SetDefaultEndpoint(previous.c_str(),role))) restored = false;
        }
    }
    return restored;
}

Endpoint defaultPlayback()
{
    ComPtr<IMMDeviceEnumerator> devices;
    ComPtr<IMMDevice> device;
    DWORD state;
    if (FAILED(enumerate(devices)) || FAILED(devices->GetDefaultAudioEndpoint(eRender,eConsole,&device)) ||
        FAILED(device->GetState(&state)) || state!=DEVICE_STATE_ACTIVE) return {};

    Endpoint output;
    output.id = deviceId(device.Get());
    // Check device assignments independently of engine version/registration.
    // The helper may need to repair the engine without touching this output.
    if (output.id.empty() || !identify(device.Get(),output,true,false)) return {};
    output.normal = true;
    return output;
}

int installedPlaybackIndex(const std::vector<Endpoint>& playback, std::wstring_view guid)
{
    for (int i=0;i<int(playback.size());++i) {
        const auto& d = playback[i];
        if (d.physical() && d.attached && !d.effectsOff && same(d.guid,guid)) return i;
    }
    return -1;
}

// A saved selection survives uninstall; the live config does not. Renew
// consent for that same device without toggling it off or adding duplicates.
bool acceptInstalledPlayback(std::vector<std::wstring>& selected, const Endpoint& target)
{
    if (selected.empty()) selected.push_back(target.guid);
    else {
        const auto saved = std::find_if(selected.begin(),selected.end(),[&](const auto& id){ return same(id,target.guid); });
        if (saved==selected.end()) return false;
        *saved = target.guid;
    }
    return true;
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
    std::array<float,LYRA_SPECTRUM_BANDS> pendingSpectrum{};
    bool spectrumPending = false;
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
            lock.unlock();

            // Only this thread opens, drains, stops and releases the stream.
            // Changing devices never waits on WASAPI from the window thread.
            Tap tap;
            std::optional<Loopback> stream;
            ULONGLONG retry = 0;
            HRESULT hr = com.hr;
            for (;;) {
                Peaks peaks;
                std::array<float,LYRA_SPECTRUM_BANDS> bands{};
                bool haveSpectrum = false;
                const bool matched = key.size() == 38 && tap.poll(key, peaks);
                if (SUCCEEDED(com.hr)) {
                    if (!stream && GetTickCount64() >= retry) hr = stream.emplace().start(device);
                    if (stream) {
                        if (SUCCEEDED(hr)) {
                            bool updated = false;
                            hr = stream->read(peaks,bands,updated);
                            haveSpectrum = SUCCEEDED(hr) && updated;
                        }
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
                if (!clearing) {
                    pending.merge(peaks);
                    if (haveSpectrum) {
                        pendingSpectrum = bands;
                        spectrumPending = true;
                    }
                } else {
                    spectrumPending = false;
                }
                clearing = false;
                if (changed.wait_for(publish, FAILED(result) ? 100ms : 16ms, obsolete)) break;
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
        state->pendingSpectrum = {};
        state->spectrumPending = false;
        state->clearing = state->tapping = false;
        state->displayed = state->result = E_PENDING;
    }
    state->changed.notify_one();
    left = right = holdL = holdR = 0;
    spectrum.fill(0);
    clipL = clipR = tap = available = false;
    status = endpoint ? L"Connecting" : L"No output";
    state->last = GetTickCount64();
}

void Meter::reset()
{
    holdL = holdR = 0;
    clipL = clipR = false;
    spectrum.fill(0);
    if (!state) return;
    std::lock_guard lock(state->mutex);
    state->pending = {};
    state->pendingSpectrum = {};
    state->spectrumPending = false;
    state->clearing = true;
}

void Meter::tick()
{
    if (!state) return;
    Peaks peaks;
    std::array<float,LYRA_SPECTRUM_BANDS> pendingSpectrum{};
    HRESULT hr;
    bool matched, hasSpectrum;
    {
        std::lock_guard lock(state->mutex);
        if (state->id.empty()) return;
        peaks = std::exchange(state->pending, {});
        pendingSpectrum = state->pendingSpectrum;
        hasSpectrum = std::exchange(state->spectrumPending, false);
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
    const float spectrumDecay = std::exp(-1.5f * static_cast<float>(elapsed) / 1000.f);
    bool spectrumActive = false;
    for (int i=0;i<LYRA_SPECTRUM_BANDS;++i) {
        float next = spectrum[i]*spectrumDecay;
        if (hasSpectrum) next = std::max(next, pendingSpectrum[i]);
        spectrum[i] = next;
        if (next > .001f) spectrumActive = true;
    }
    constexpr float warning = .89125094f; // −1 dBFS
    clipL |= peaks.clipL || peaks.left >= warning;
    clipR |= peaks.clipR || peaks.right >= warning;
    if (left == 0 && right == 0 && holdL == 0 && holdR == 0 && peaks.left == 0 && peaks.right == 0 &&
        !spectrumActive) return;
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
