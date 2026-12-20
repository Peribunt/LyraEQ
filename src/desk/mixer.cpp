// SPDX-License-Identifier: GPL-2.0-or-later
#include "mixer.h"
#include "endpoints.h"
#include "live_config.h"

#include <windows.h>
#include <appmodel.h>
#include <mmreg.h>
#include <audioclient.h>
#include <audiopolicy.h>
#include <mmdeviceapi.h>
#include <roapi.h>
#include <wrl/implements.h>
#include <wrl/wrappers/corewrappers.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <condition_variable>
#include <fstream>
#include <iomanip>
#include <list>
#include <mutex>
#include <sstream>
#include <thread>
#include <utility>

namespace {
namespace fs = std::filesystem;
using namespace Microsoft::WRL;
using namespace Microsoft::WRL::Wrappers;
using Text = std::wstring;
using View = std::wstring_view;

bool equal(View a, View b)
{
    return a.size()==b.size() && (a.empty() || CompareStringOrdinal(a.data(),int(a.size()),b.data(),int(b.size()),TRUE)==CSTR_EQUAL);
}

bool oneOf(View name, std::initializer_list<View> names)
{
    for (auto candidate : names) if (equal(name,candidate)) return true;
    return false;
}

// UTF-8 quoted fields preserve non-ASCII Windows paths, spaces and backslashes.
// Never overwrite a file that couldn't be read completely, especially the journal.
template<class Parse>
bool readFile(const fs::path& file, const char* header, Parse parse)
{
    std::error_code ec;
    if (!fs::exists(file,ec)) return !ec;
    std::ifstream input(file,std::ios::binary);
    std::string line;
    if (!std::getline(input,line) || line!=header) return false;
    while (std::getline(input,line)) {
        std::istringstream row(line);
        if (!parse(row) || !(row>>std::ws).eof()) return false;
    }
    return input.eof() && !input.bad();
}

bool readText(std::istream& input, Text& value)
{
    std::string bytes;
    if ((input>>std::ws).peek()!='"' || !(input>>std::quoted(bytes)) || bytes.find('\0')!=std::string::npos) return false;
    if (bytes.empty()) { value.clear(); return true; }
    const int n = MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,bytes.data(),int(bytes.size()),nullptr,0);
    if (!n) return false;
    value.resize(n);
    return MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,bytes.data(),int(bytes.size()),value.data(),n)==n;
}

template<class Write>
bool saveFile(const fs::path& file, const char* header, Write write)
{
    try {
        std::ostringstream out;
        out << header << '\n';
        write(out);
        if (!out) return false;
        fs::create_directories(file.parent_path());
        live::writeAtomic(file,out.str());
        return true;
    } catch (const std::exception&) { return false; }
}
}

Profile mixer::automatic(View executable, View family)
{
    const View exe = executable.substr(executable.find_last_of(L"\\/")+1);
    // Match the complete Store identity, including its publisher, not a title.
    if (oneOf(family,{
        L"SpotifyAB.SpotifyMusic_zpdnekdrzrea0",L"AppleInc.AppleMusicWin_nzyj5cx40ttqa",L"AppleInc.iTunes_nzyj5cx40ttqa",
        L"AmazonMobileLLC.AmazonMusic_kc6t79cpj4tp0",L"WiMPMusic.27241E05630EA_kn85bz84x7te4",
        L"Deezer.62021768415AF_q7m17pa7q8kj0",L"Resolute.foobar2000modern_cg7j1awqsza28",
        L"50072StevenMayall.MusicBee_kcr266et74avj",L"25018ArtemIzmaylov.AIMP_4hdg3aaevdv22",
        L"Microsoft.ZuneMusic_8wekyb3d8bbwe"})) return Profile::Music;
    if (oneOf(exe,{
        L"Spotify.exe",L"SpotifyWebHelper.exe",L"SpotifyHelper.exe",L"AppleMusic.exe",L"AppleMusicHelper.exe",
        L"TIDAL.exe",L"TIDALPlayer.exe",L"Amazon Music.exe",L"AmazonMusic.exe",L"Amazon Music Helper.exe",
        L"Deezer.exe",L"Qobuz.exe",L"QobuzDesktop.exe",L"foobar2000.exe",L"foobar2000-64.exe",
        L"MusicBee.exe",L"AIMP.exe",L"AIMP3.exe",L"AIMP4.exe",L"Winamp.exe",L"iTunes.exe",L"iTunesHelper.exe",
        L"Audirvana.exe",L"Audirvana Studio.exe",L"AudirvanaStudio.exe",L"Audirvana Origin.exe",L"AudirvanaOrigin.exe",
        L"Roon.exe",L"RoonServer.exe",L"RoonAppliance.exe",L"RoonBridge.exe",L"RAATServer.exe",L"Plexamp.exe",
        L"Dopamine.exe",L"Strawberry.exe",L"Clementine.exe",L"JRiver Media Center.exe",L"JRiver.exe",
        L"YouTube Music Desktop App.exe",L"YouTube Music Desktop.exe",L"YouTube Music.exe",L"YouTube-Music.exe",
        L"YouTubeMusic.exe",L"YTMD.exe",L"YTMDesktop.exe",L"Pear Desktop.exe",L"Music.UI.exe",
        L"MediaMonkey.exe",L"MediaMonkey64.exe",L"mpd.exe",L"foobar2000-x64.exe",L"foobar2000-arm64.exe",
        L"AIMP5.exe",L"Cider.exe",L"Feishin.exe",L"Tauon.exe",L"Audacious.exe",L"DeadBeef.exe"})) return Profile::Music;
    for (View prefix : {L"Media Center ",L"JRiver Media Center ",L"MediaCenter"}) {
        if (exe.size()<=prefix.size()+4 || !equal(exe.substr(0,prefix.size()),prefix) || !equal(exe.substr(exe.size()-4),L".exe")) continue;
        auto version = exe.substr(prefix.size(),exe.size()-prefix.size()-4);
        if (version.size()<=3 && version.find_first_not_of(L"0123456789")==View::npos) return Profile::Music;
    }
    return Profile::Media;
}

bool mixer::Rules::load(const fs::path& data, bool preview)
{
    choices.clear();
    file = data/L"mixer.state";
    readable = readFile(file,"LyraMixer 1",[&](std::istream& row) {
        Text key;
        char code;
        return row>>code && (code=='M' || code=='V') && readText(row,key) && !key.empty() &&
            choices.emplace(std::move(key),code=='M' ? Profile::Music : Profile::Media).second;
    });
    if (!readable) choices.clear();
    if (preview) file.clear();
    return readable;
}

std::optional<Profile> mixer::Rules::find(const Text& key) const
{
    const auto it = choices.find(key);
    if (it==choices.end()) return {};
    return it->second;
}

bool mixer::Rules::assign(const Text& key, std::optional<Profile> profile)
{
    if (!readable || key.empty()) return false;
    auto prior = find(key);
    if (profile==prior) return true;
    if (profile) choices[key] = *profile;
    else choices.erase(key);
    if (file.empty() || saveFile(file,"LyraMixer 1",[&](std::ostream& out) {
        for (const auto& item : choices)
            out << (item.second==Profile::Music ? 'M' : 'V') << ' ' << std::quoted(fs::path(item.first).u8string()) << '\n';
    })) return true;
    if (prior) choices[key] = *prior;
    else choices.erase(key);
    return false;
}

namespace {
struct Config {
    std::vector<Text> devices;
    Text normal, music, media, cable16;
    bool visible = false;

    bool disabled() const { return music.empty() && media.empty(); }
    bool contains(const Text& id) const { return std::find(devices.begin(),devices.end(),id)!=devices.end(); }
    bool enabled() const { return !equal(music,media) && contains(music) && contains(media); }
    // The alternate VB-CABLE pin feeds the same capture but skips the Music
    // room. Move its sessions to their assigned channel, never target it.
    bool inScope(const Text& id) const { return id==normal || id==music || id==media || id==cable16; }
};

// Internal Windows.Media.Internal.AudioPolicyConfig ABI. Both IIDs have 19
// methods after IInspectable before the two persisted-endpoint methods (25/26).
// Never request the factory-wide reset or change a global or communication device.
struct AudioPolicy : IInspectable {
    virtual void STDMETHODCALLTYPE slot06() = 0; virtual void STDMETHODCALLTYPE slot07() = 0;
    virtual void STDMETHODCALLTYPE slot08() = 0; virtual void STDMETHODCALLTYPE slot09() = 0;
    virtual void STDMETHODCALLTYPE slot10() = 0; virtual void STDMETHODCALLTYPE slot11() = 0;
    virtual void STDMETHODCALLTYPE slot12() = 0; virtual void STDMETHODCALLTYPE slot13() = 0;
    virtual void STDMETHODCALLTYPE slot14() = 0; virtual void STDMETHODCALLTYPE slot15() = 0;
    virtual void STDMETHODCALLTYPE slot16() = 0; virtual void STDMETHODCALLTYPE slot17() = 0;
    virtual void STDMETHODCALLTYPE slot18() = 0; virtual void STDMETHODCALLTYPE slot19() = 0;
    virtual void STDMETHODCALLTYPE slot20() = 0; virtual void STDMETHODCALLTYPE slot21() = 0;
    virtual void STDMETHODCALLTYPE slot22() = 0; virtual void STDMETHODCALLTYPE slot23() = 0;
    virtual void STDMETHODCALLTYPE slot24() = 0;
    virtual HRESULT STDMETHODCALLTYPE SetPersistedDefaultAudioEndpoint(DWORD,EDataFlow,ERole,HSTRING) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetPersistedDefaultAudioEndpoint(DWORD,EDataFlow,ERole,HSTRING*) = 0;
};

ComPtr<AudioPolicy> activatePolicy()
{
    static constexpr IID ids[] = {
        {0xab3d4648,0xe242,0x459f,{0xb0,0x2f,0x54,0x1c,0x70,0x30,0x63,0x24}},
        {0x2a59116d,0x6c4f,0x45e0,{0xa7,0x4f,0x70,0x7e,0x3f,0xef,0x92,0x58}}
    };
    ComPtr<AudioPolicy> policy;
    HStringReference name(L"Windows.Media.Internal.AudioPolicyConfig");
    for (const auto& id : ids)
        if (SUCCEEDED(RoGetActivationFactory(name.Get(),id,reinterpret_cast<void**>(policy.GetAddressOf())))) break;
    return policy;
}

Text endpoint(const Text& id)
{
    if (id.empty()) return {};
    return L"\\\\?\\SWD#MMDEVAPI#"+id+L"#{e6327cad-dcec-4949-ae8a-991e976a79d2}";
}

// Persist intent BEFORE setting a policy. On retarget there are two possible
// owned values until commit: a crash during Set may leave Windows on either.
// An app that's closed on disable keeps its record until a new session supplies
// a live PID. A different Windows choice always wins over automatic restoration.
class Routes {
    struct Record { Text prior, owned, pending; };
    using Key = std::pair<Text,ERole>;
    fs::path file;
    std::map<Key,Record> entries;
    ComPtr<AudioPolicy> policy;
    bool readable = false;

    bool save()
    {
        return saveFile(file,"LyraRoutes 1",[&](std::ostream& out) {
            for (const auto& item : entries) {
                const auto& r = item.second;
                out << int(item.first.second) << ' ' << std::quoted(fs::path(item.first.first).u8string())
                    << ' ' << std::quoted(fs::path(r.prior).u8string()) << ' ' << std::quoted(fs::path(r.owned).u8string())
                    << ' ' << std::quoted(fs::path(r.pending).u8string()) << '\n';
            }
        });
    }

public:
    bool load(const fs::path& data)
    {
        file = data/L"mixer.routes";
        readable = readFile(file,"LyraRoutes 1",[&](std::istream& row) {
            int role;
            Text key;
            Record r;
            return row>>role && (role==eConsole || role==eMultimedia) && readText(row,key) && !key.empty() &&
                readText(row,r.prior) && readText(row,r.owned) && !r.owned.empty() && readText(row,r.pending) &&
                entries.emplace(Key{std::move(key),ERole(role)},std::move(r)).second;
        });
        if (!readable) entries.clear();
        return readable;
    }
    bool empty() const { return entries.empty(); }

    const wchar_t* apply(const Text& app, DWORD pid, HANDLE process, ERole role, const Config& config,
                         const Text& target, const Text& output, bool manualChange)
    {
        if (!readable) return L"Check route file";
        const Key key{app,role};
        auto it = entries.find(key);
        const bool tracked = it!=entries.end();
        const bool scoped = config.inScope(output);
        if (!tracked && config.disabled()) return nullptr;
        if (!tracked && !scoped) return L"Other output";
        if (!policy) policy = activatePolicy();
        HString value;
        if (!policy || WaitForSingleObject(process,0)!=WAIT_TIMEOUT ||
            policy->GetPersistedDefaultAudioEndpoint(pid,eRender,role,value.GetAddressOf())!=S_OK) return L"Route unavailable";
        const Text current = value.GetRawBuffer(nullptr);
        const bool owned = tracked && (equal(current,it->second.owned) ||
                           (!it->second.pending.empty() && equal(current,it->second.pending)));
        if (config.disabled()) {
            if (owned && !equal(current,it->second.prior)) {
                HString original;
                if (FAILED(original.Set(it->second.prior.c_str(),UINT32(it->second.prior.size()))) || WaitForSingleObject(process,0)!=WAIT_TIMEOUT ||
                    FAILED(policy->SetPersistedDefaultAudioEndpoint(pid,eRender,role,original.Get()))) return L"Restore failed";
            }
            auto released = entries.extract(it);
            if (save()) return nullptr;
            entries.insert(std::move(released));
            return L"Check route file";
        }
        if (!scoped && (!owned || !equal(current,endpoint(output)))) return L"Other output";
        if (!owned) {
            if (tracked && !manualChange) return L"Windows override";
            if (!current.empty() && !equal(current,endpoint(config.normal)) && !equal(current,endpoint(config.music)) &&
                !equal(current,endpoint(config.media)) && !equal(current,endpoint(config.cable16))) return L"Other output";
        }
        const Text desired = endpoint(target);
        if (equal(current,desired) || (current.empty() && target==config.normal)) return nullptr;
        Record prior = tracked ? it->second : Record{};
        auto& row = entries[key];
        row = owned ? Record{prior.prior,current,desired} : Record{current,desired,{}};
        const bool prepared = save();
        HString next;
        if (!prepared || FAILED(next.Set(desired.c_str(),UINT32(desired.size()))) || WaitForSingleObject(process,0)!=WAIT_TIMEOUT ||
            FAILED(policy->SetPersistedDefaultAudioEndpoint(pid,eRender,role,next.Get()))) {
            if (tracked) row = std::move(prior);
            else entries.erase(key);
            if (!prepared || !save()) return L"Check route file";
            return L"Route failed";
        }
        if (owned) {
            row.owned = std::move(row.pending);
            row.pending.clear();
            if (equal(row.owned,row.prior)) entries.erase(key);
            if (!save()) return L"Check route file";
        }
        return nullptr;
    }
};

// Sinks retain only the wake event, never the worker. Unregister and release
// Core Audio objects on the MTA, not in an audio service callback or on the STA.
struct Wake {
    HANDLE event = CreateEventW(nullptr,FALSE,FALSE,nullptr);
    std::atomic<bool> reconnect{false};
    ~Wake() { if (event) CloseHandle(event); }
    void signal() const { SetEvent(event); }
};

struct Created final : RuntimeClass<RuntimeClassFlags<ClassicCom>,IAudioSessionNotification> {
    std::shared_ptr<Wake> wake;
    std::mutex mutex;
    std::vector<ComPtr<IAudioSessionControl>> added;
    HRESULT STDMETHODCALLTYPE OnSessionCreated(IAudioSessionControl* c) override
    {
        // The enumerator can miss a session received here. Retain the control.
        { std::lock_guard guard(mutex); added.emplace_back(c); }
        wake->signal();
        return S_OK;
    }
};

struct Changed final : RuntimeClass<RuntimeClassFlags<ClassicCom>,IAudioSessionEvents> {
    std::shared_ptr<Wake> wake;
    std::atomic<bool> dirty{true}, disconnected{false};
    HRESULT notify() { dirty = true; wake->signal(); return S_OK; }
    HRESULT STDMETHODCALLTYPE OnSimpleVolumeChanged(float,BOOL,LPCGUID) override { return notify(); }
    HRESULT STDMETHODCALLTYPE OnStateChanged(AudioSessionState) override { return notify(); }
    HRESULT STDMETHODCALLTYPE OnSessionDisconnected(AudioSessionDisconnectReason reason) override
    {
        disconnected = true;
        if (reason==DisconnectReasonDeviceRemoval || reason==DisconnectReasonServerShutdown ||
            reason==DisconnectReasonFormatChanged) wake->reconnect = true;
        return notify();
    }
    HRESULT STDMETHODCALLTYPE OnDisplayNameChanged(LPCWSTR,LPCGUID) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE OnIconPathChanged(LPCWSTR,LPCGUID) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE OnChannelVolumeChanged(DWORD,float[],DWORD,LPCGUID) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE OnGroupingParamChanged(LPCGUID,LPCGUID) override { return S_OK; }
};

bool sameUser(HANDLE process)
{
    HANDLE token;
    if (!OpenProcessToken(process,TOKEN_QUERY,&token)) return false;
    alignas(TOKEN_USER) BYTE first[sizeof(TOKEN_USER)+SECURITY_MAX_SID_SIZE], second[sizeof first];
    auto a = reinterpret_cast<TOKEN_USER*>(first);
    auto b = reinterpret_cast<TOKEN_USER*>(second);
    DWORD bytes;
    const bool match = GetTokenInformation(token,TokenUser,a,sizeof first,&bytes) &&
        GetTokenInformation(GetCurrentProcessToken(),TokenUser,b,sizeof second,&bytes) && EqualSid(a->User.Sid,b->User.Sid);
    CloseHandle(token);
    return match;
}

struct Session {
    Text instance, key, name;
    DWORD pid = 0;
    HANDLE process = nullptr;
    ComPtr<IAudioSessionControl2> control;
    ComPtr<ISimpleAudioVolume> level;
    ComPtr<Changed> events;
    Profile automatic = Profile::Media;
    bool active = false, muted = false;
    float volume = 1;

    ~Session()
    {
        if (events) control->UnregisterAudioSessionNotification(events.Get());
        if (process) CloseHandle(process);
    }

    bool identify()
    {
        if (control->IsSystemSoundsSession()==S_OK) {
            key = L"@system";
            name = L"System sounds";
            return true;
        }
        // S_NO_SINGLE_PROCESS is not sufficient authority to move an executable.
        if (control->GetProcessId(&pid)!=S_OK || !pid || pid==GetCurrentProcessId()) return false;
        process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION|SYNCHRONIZE,FALSE,pid);
        if (!process || !sameUser(process)) return false;
        wchar_t image[32768], windows[MAX_PATH], family[PACKAGE_FAMILY_NAME_MAX_LENGTH]{};
        DWORD length = DWORD(std::size(image));
        const UINT win = GetWindowsDirectoryW(windows,MAX_PATH);
        if (!win || win>=MAX_PATH || !QueryFullProcessImageNameW(process,0,image,&length)) return false;
        View path(image,length);
        if (length>win && path[win]==L'\\' && equal(path.substr(0,win),View(windows,win))) return false;
        const auto exe = path.substr(path.find_last_of(L'\\')+1);
        // Never route another virtual mixer's render session back into CABLE Input.
        if (oneOf(exe,{L"msedgewebview2.exe",L"svchost.exe",L"audiodg.exe",L"dllhost.exe",
                       L"voicemeeter.exe",L"voicemeeter_x64.exe",L"voicemeeter8.exe",L"voicemeeter8x64.exe",
                       L"voicemeeterpro.exe",L"voicemeeterpro_x64.exe",L"voicemeeter8x64_arm64.exe"})) return false;
        UINT32 size = UINT32(std::size(family));
        const auto status = GetPackageFamilyName(process,&size,family);
        if (status!=ERROR_SUCCESS && status!=APPMODEL_ERROR_NO_PACKAGE) return false;
        // Win32 policy follows an executable, not a PID. Store paths include
        // versions, so use the stable package family plus executable instead.
        key = status==ERROR_SUCCESS ? Text(family)+L"!"+Text(exe) : Text(path);
        CharLowerBuffW(key.data(),DWORD(key.size()));
        name = exe.substr(0,exe.find_last_of(L'.'));
        automatic = mixer::automatic(exe,family);
        return true;
    }

    bool update()
    {
        AudioSessionState state;
        BOOL mute;
        DWORD owner;
        if (events->disconnected || FAILED(control->GetState(&state)) || state==AudioSessionStateExpired ||
            (process && (WaitForSingleObject(process,0)!=WAIT_TIMEOUT || control->GetProcessId(&owner)!=S_OK || owner!=pid)) ||
            FAILED(level->GetMasterVolume(&volume)) || FAILED(level->GetMute(&mute))) return false;
        muted = !!mute;
        active = state==AudioSessionStateActive;
        return true;
    }
};

struct Output {
    ComPtr<IAudioSessionManager2> manager;
    ComPtr<Created> created;
    std::list<Session> sessions;
    ~Output() { if (created) manager->UnregisterSessionNotification(created.Get()); }

    bool start(IMMDeviceEnumerator* devices, const Text& id, const std::shared_ptr<Wake>& wake)
    {
        ComPtr<IMMDevice> device;
        DWORD state;
        if (FAILED(devices->GetDevice(id.c_str(),&device)) || FAILED(device->GetState(&state)) || state!=DEVICE_STATE_ACTIVE ||
            FAILED(device->Activate(__uuidof(IAudioSessionManager2),CLSCTX_ALL,nullptr,&manager))) return false;
        created = Make<Created>();
        created->wake = wake;
        ComPtr<IAudioSessionEnumerator> enumerator;
        int count;
        // Register first, then GetCount to enable future notifications.
        if (FAILED(manager->RegisterSessionNotification(created.Get())) ||
            FAILED(manager->GetSessionEnumerator(&enumerator)) || FAILED(enumerator->GetCount(&count))) return false;
        for (int i=0;i<count;++i) {
            ComPtr<IAudioSessionControl> c;
            if (SUCCEEDED(enumerator->GetSession(i,&c))) add(c);
        }
        return true;
    }

    bool add(const ComPtr<IAudioSessionControl>& c)
    {
        ComPtr<IAudioSessionControl2> control;
        LPWSTR raw;
        if (FAILED(c.As(&control)) || FAILED(control->GetSessionInstanceIdentifier(&raw))) return false;
        Text id(raw);
        CoTaskMemFree(raw);
        for (const auto& item : sessions) if (item.instance==id) return false;
        auto& s = sessions.emplace_back();
        s.control = std::move(control);
        s.instance = std::move(id);
        if (s.identify() && SUCCEEDED(c.As(&s.level))) {
            s.events = Make<Changed>();
            s.events->wake = created->wake;
            if (SUCCEEDED(c->RegisterAudioSessionNotification(s.events.Get()))) return true;
        }
        sessions.pop_back();
        return false;
    }

    bool refresh()
    {
        std::vector<ComPtr<IAudioSessionControl>> pending;
        { std::lock_guard guard(created->mutex); pending.swap(created->added); }
        bool routesChanged = false;
        for (auto& c : pending) routesChanged |= add(c);
        sessions.remove_if([&](Session& s) {
            if (!s.events->dirty.exchange(false)) return false;
            const bool active = s.active;
            bool removed = !s.update();
            routesChanged |= removed || s.active!=active;
            return removed;
        });
        return routesChanged;
    }
};

struct Command {
    MixerApp& app;
    std::optional<Profile> profile;
    std::optional<float> volume;
    bool toggle;
    Text error;
    bool assignment() const { return !volume && !toggle; }
};

struct Catalog {
    Config config;
    ComPtr<IMMDeviceEnumerator> devices;
    std::map<Text,Output> outputs;
    std::vector<MixerApp> rows;
    mixer::Rules rules;
    Routes routes;
    bool preview = false, valid = true, retry = false;

    void configure(const std::shared_ptr<Wake>& wake)
    {
        retry = false;
        if (!config.visible && (preview || (config.disabled() && routes.empty()))) {
            outputs.clear();
            return;
        }
        for (auto it=outputs.begin();it!=outputs.end();) {
            if (!config.contains(it->first)) it = outputs.erase(it);
            else ++it;
        }
        if (!devices && FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator),nullptr,CLSCTX_ALL,IID_PPV_ARGS(&devices)))) {
            retry = true;
            return;
        }
        for (const auto& id : config.devices) {
            auto item = outputs.try_emplace(id);
            if (item.second && !item.first->second.start(devices.Get(),id,wake)) {
                outputs.erase(item.first);
                retry = true;
            }
        }
    }

    void command(Command& cmd)
    {
        if (cmd.assignment()) {
            if (!rules.assign(cmd.app.key,cmd.profile)) cmd.error = L"Could not save mixer assignments.";
            return;
        }
        bool found = false;
        for (auto& device : outputs) for (auto& s : device.second.sessions) {
            if (s.key!=cmd.app.key || (!s.process && device.first!=config.normal)) continue;
            found = true;
            const HRESULT hr = cmd.toggle ? s.level->SetMute(!cmd.app.muted,nullptr) : s.level->SetMasterVolume(*cmd.volume,nullptr);
            if (FAILED(hr) || !s.update()) cmd.error = L"Could not change the Windows session volume.";
        }
        if (!found) cmd.error = L"This audio session ended.";
    }

    void refresh(Command* cmd, bool reroute)
    {
        for (auto& device : outputs) reroute |= device.second.refresh();
        struct Group {
            Session* first = nullptr;
            const Text* output = nullptr;
            bool mixed = false;
        };
        if (cmd) command(*cmd);
        std::map<Text,Group> groups;
        for (auto& device : outputs) for (auto& s : device.second.sessions) {
            if (!s.process && device.first!=config.normal) continue;
            auto& group = groups[s.key];
            auto first = group.first;
            if (first && (s.volume!=first->volume || s.muted!=first->muted)) group.mixed = true;
            if (!first || (s.active && !first->active) || (s.active==first->active && !config.inScope(*group.output) && config.inScope(device.first))) {
                group.first = &s;
                group.output = &device.first;
            }
        }
        rows.erase(std::remove_if(rows.begin(),rows.end(),[&](const MixerApp& row) { return !groups.count(row.key); }),rows.end());
        const bool canRoute = !preview && (config.disabled() || (valid && config.enabled() &&
            outputs.count(config.music) && outputs.count(config.media)));
        for (const auto& item : groups) {
            const auto& group = item.second;
            const auto& s = *group.first;
            auto existing = std::find_if(rows.begin(),rows.end(),[&](const MixerApp& row){ return row.key==s.key; });
            auto& app = existing!=rows.end() ? *existing : rows.emplace_back();
            app.key = s.key;
            app.name = s.name;
            app.active = s.active;
            app.volume = s.volume;
            app.muted = s.muted;
            app.routable = s.process!=nullptr;
            app.adjustable = !preview;
            const auto profile = rules.find(s.key);
            app.manual = profile.has_value();
            app.profile = profile.value_or(s.automatic);
            const bool editing = cmd && cmd->app.key==s.key;
            const bool changed = editing && cmd->assignment() && cmd->error.empty();
            if (reroute || changed) {
                app.status.clear();
                const auto& target = app.profile==Profile::Music ? config.music : config.media;
                if (!s.process) app.status = L"Windows default";
                else if (canRoute && (!config.disabled() || !routes.empty())) {
                    for (auto role : {eConsole,eMultimedia}) {
                        const auto issue = routes.apply(s.key,s.pid,s.process,role,config,target,*group.output,changed);
                        if (issue) app.status = issue;
                    }
                    if (changed && !app.status.empty()) cmd->error = L"Assignment saved; Windows could not switch this app.";
                    if (app.status.empty() && s.active && !config.disabled() && !equal(*group.output,target)) app.status = L"Reopen app";
                }
            }
            if (app.status==L"Mixed levels") app.status.clear();
            if (group.mixed && app.status.empty()) app.status = L"Mixed levels";
            if (editing) cmd->app = app;
        }
        if (!config.visible && config.disabled() && routes.empty()) outputs.clear();
    }
};

bool same(const MixerApp& a, const MixerApp& b)
{
    return a.key==b.key && a.name==b.name && a.profile==b.profile && a.manual==b.manual && a.muted==b.muted &&
        a.active==b.active && a.routable==b.routable && a.adjustable==b.adjustable && a.volume==b.volume && a.status==b.status;
}
}

bool mixer::restoreOutputs(const fs::path& data)
{
    Catalog catalog;
    if (!catalog.routes.load(data)) return false;
    if (catalog.routes.empty()) return true;
    auto wake = std::make_shared<Wake>();
    ComPtr<IMMDeviceCollection> devices;
    UINT count;
    if (!wake->event || FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator),nullptr,CLSCTX_ALL,IID_PPV_ARGS(&catalog.devices))) ||
        FAILED(catalog.devices->EnumAudioEndpoints(eRender,DEVICE_STATE_ACTIVE,&devices)) || FAILED(devices->GetCount(&count))) return false;
    for (UINT i=0;i<count;++i) {
        ComPtr<IMMDevice> device;
        LPWSTR id;
        if (FAILED(devices->Item(i,&device)) || FAILED(device->GetId(&id))) continue;
        catalog.config.devices.emplace_back(id);
        CoTaskMemFree(id);
    }
    catalog.configure(wake);
    catalog.refresh(nullptr,true);
    return catalog.routes.empty();
}

struct AppMixer::State {
    std::shared_ptr<Wake> wake = std::make_shared<Wake>();
    std::mutex mutex;
    std::condition_variable done;
    bool stopping = false, configured = false, pending = false, published = false;
    Config request;
    Command* command = nullptr;
    std::vector<MixerApp> latest;
    Text error;
    bool preview = false;
    std::thread thread;

    ~State()
    {
        if (!thread.joinable()) return;
        { std::lock_guard guard(mutex); stopping = true; }
        wake->signal();
        thread.join();
    }

    void run(Catalog& catalog)
    {
        bool failed = false;
        for (;;) {
            const bool retry = WaitForSingleObject(wake->event,catalog.retry ? 3000 : INFINITE)==WAIT_TIMEOUT;
            bool configure;
            Command* cmd;
            {
                std::lock_guard guard(mutex);
                if (stopping && !pending) return;
                configure = pending || retry;
                if (pending) catalog.config = request;
                pending = false;
                cmd = command;
            }
            if (wake->reconnect.exchange(false)) {
                catalog.outputs.clear();
                catalog.devices.Reset();
                configure = true;
            }
            if (configure) catalog.configure(wake);
            catalog.refresh(cmd,configure);
            {
                std::lock_guard guard(mutex);
                if (catalog.retry && !failed) error = L"Could not monitor an audio output. Retrying.";
                failed = catalog.retry;
                latest = catalog.rows;
                published = true;
                if (cmd) {
                    command = nullptr;
                    done.notify_one();
                }
                if (stopping && !pending) return;
            }
        }
    }
};

AppMixer::AppMixer() = default;
AppMixer::~AppMixer() = default;

void AppMixer::load(const fs::path& data, bool preview)
{
    apps.clear();
    error.clear();
    state = std::make_unique<State>();
    state->preview = preview;
    if (!state->wake->event) { error = L"Cannot start the Windows mixer."; return; }
    state->thread = std::thread([s=state.get(),data,preview] {
        if (FAILED(RoInitialize(RO_INIT_MULTITHREADED))) {
            std::lock_guard guard(s->mutex);
            s->error = L"Cannot start the Windows mixer.";
            return;
        }
        {
            Catalog catalog;
            catalog.preview = preview;
            // Damaged preferences must not prevent the independent journal
            // from restoring still-owned choices when routing is disabled.
            const bool rules = catalog.rules.load(data,preview);
            const bool routes = preview || catalog.routes.load(data);
            catalog.valid = rules && routes;
            if (!catalog.valid) {
                std::lock_guard guard(s->mutex);
                s->error = L"Cannot read mixer assignments or routes. Routing is paused.";
            }
            s->run(catalog);
        }
        RoUninitialize();
    });
}

bool AppMixer::tick(const std::vector<Endpoint>& devices, const Text& musicId, const Text& mediaId, bool visible)
{
    if (!state) return false;
    auto& s = *state;
    std::lock_guard guard(s.mutex);
    auto& c = s.request;
    const auto normal = std::find_if(devices.begin(),devices.end(),[](const Endpoint& e){ return e.normal; });
    if (!s.configured || visible!=c.visible || musicId!=c.music || mediaId!=c.media ||
        (normal==devices.end() ? !c.normal.empty() : normal->id!=c.normal) ||
        !std::equal(devices.begin(),devices.end(),c.devices.begin(),c.devices.end(),[](const Endpoint& e,const Text& id){ return e.id==id; })) {
        c.devices.clear();
        c.cable16.clear();
        for (const auto& device : devices) {
            c.devices.push_back(device.id);
            if (device.vb==VbRole::Cable16) c.cable16 = device.id;
        }
        if (normal!=devices.end()) c.normal = normal->id;
        else c.normal.clear();
        c.visible = visible;
        c.music = musicId;
        c.media = mediaId;
        s.configured = s.pending = true;
        s.wake->signal();
    }
    if (!s.error.empty()) { error = std::move(s.error); s.error.clear(); }
    if (!s.published) return false;
    s.published = false;
    if (std::equal(apps.begin(),apps.end(),s.latest.begin(),s.latest.end(),same)) return false;
    apps.swap(s.latest);
    return visible;
}

void AppMixer::releaseRoutes(const std::vector<Endpoint>& devices)
{
    tick(devices,{},{},false);
    // State drains its pending configuration before joining the MTA.
    state.reset();
    apps.clear();
}

bool AppMixer::change(int index, std::optional<Profile> profile, std::optional<float> linear, bool toggle)
{
    if (!state || index<0 || size_t(index)>=apps.size()) { error = L"This audio session ended."; return false; }
    Command cmd{apps[index],profile,linear,toggle,{}};
    if (cmd.assignment() && !cmd.app.routable) { error = L"Windows routes system sounds."; return false; }
    if (!cmd.assignment() && (!cmd.app.adjustable || state->preview)) { error = L"Windows volume is read-only in preview."; return false; }
    std::unique_lock guard(state->mutex);
    state->command = &cmd;
    state->wake->signal();
    state->done.wait(guard,[&]{ return !state->command; });
    if (cmd.error.empty()) return true;
    error = std::move(cmd.error);
    return false;
}

bool AppMixer::assign(int index, std::optional<Profile> profile) { return change(index,profile,{},false); }
bool AppMixer::mute(int index) { return change(index,{},{},true); }
bool AppMixer::volume(int index, float linear)
{
    if (!std::isfinite(linear)) { error = L"Invalid volume."; return false; }
    return change(index,{},std::clamp(linear,0.f,1.f),false);
}
