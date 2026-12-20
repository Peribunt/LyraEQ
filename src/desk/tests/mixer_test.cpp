// SPDX-License-Identifier: GPL-2.0-or-later
#include "../mixer.h"
#include "../endpoints.h"

#include <windows.h>
#include <mmreg.h>
#include <audioclient.h>
#include <mmdeviceapi.h>
#include <roapi.h>
#include <wrl/client.h>

#include <cassert>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <limits>

namespace {
namespace fs = std::filesystem;
using Microsoft::WRL::ComPtr;

void classification()
{
    for (auto name : {L"C:\\Program Files\\Spotify\\sPoTiFy.EXE",L"AppleMusic.exe",L"Tidal.exe",L"Amazon Music.exe",
        L"Deezer.exe",L"Qobuz.exe",L"foobar2000.exe",L"MusicBee.exe",L"AIMP.exe",L"Winamp.exe",L"iTunes.exe",
        L"Audirvana Studio.exe",L"Roon.exe",L"RAATServer.exe",L"Plexamp.exe",L"Dopamine.exe",L"Strawberry.exe",
        L"Clementine.exe",L"Media Center 29.exe",L"JRiver Media Center 32.EXE",L"YouTube Music Desktop App.exe",
        L"YouTube-Music.exe",L"YTMDesktop.exe",L"SpotifyWebHelper.exe",L"AppleMusicHelper.exe",
        L"MediaMonkey.exe",L"Audacious.exe",L"Cider.exe",L"Feishin.exe",L"Music.UI.exe"})
        assert(mixer::automatic(name)==Profile::Music);
    for (auto family : {L"spotifyab.spotifymusic_ZPDNEKDRZREA0",L"AppleInc.AppleMusicWin_nzyj5cx40ttqa",
                        L"WiMPMusic.27241E05630EA_kn85bz84x7te4",L"Deezer.62021768415AF_q7m17pa7q8kj0",
                        L"Microsoft.ZuneMusic_8wekyb3d8bbwe"})
        assert(mixer::automatic(L"audio.exe",family)==Profile::Music);
    for (auto name : {L"",L"Chrome.exe",L"msedge.exe",L"YouTube.exe",L"vlc.exe",L"wmplayer.exe",L"Discord.exe",
        L"unknown.exe",L"NotSpotify.exe",L"Spotify.exe.bak",L"D:/MusicBee.exe/browser.exe",L"Media Center 2x.exe",
        L"Media Center .exe",L"YouTube Music - Chrome",L"msedgewebview2.exe",L"helper.exe"})
        assert(mixer::automatic(name)==Profile::Media);
    assert(mixer::automatic(L"helper.exe",L"SpotifyAB.SpotifyMusic_unrelated")==Profile::Media);
}

void preferences(const fs::path& dir)
{
    const std::wstring player = L"c:\\users\\\u041c\u0443\u0437\u044b\u043a\u0430 1\\spotify.exe", browser = L"c:\\browser\\chrome.exe";
    mixer::Rules rules;
    assert(rules.load(dir,false));
    assert(rules.assign(player,Profile::Media));
    assert(rules.assign(browser,Profile::Music));
    mixer::Rules reopened;
    assert(reopened.load(dir,false));
    assert(reopened.find(player).value_or(mixer::automatic(player))==Profile::Media);
    assert(reopened.find(browser).value_or(mixer::automatic(browser))==Profile::Music);
    assert(!reopened.find(L"c:\\elsewhere\\chrome.exe"));
    assert(reopened.assign(player,std::nullopt));
    assert(rules.load(dir,true));
    assert(!rules.find(player) && rules.find(player).value_or(mixer::automatic(player))==Profile::Music);
    assert(rules.assign(browser,Profile::Media) && rules.find(browser)==Profile::Media);
    assert(reopened.load(dir,false) && reopened.find(browser)==Profile::Music);
    const auto file = dir/L"mixer.state";
    std::ofstream(file,std::ios::binary) << "LyraMixer 1\nM \"partial\"\nV \"truncated";
    assert(!rules.load(dir,false) && !rules.find(L"partial"));
    assert(!rules.assign(browser,Profile::Media));
    assert(!reopened.load(dir,false));
    assert(mixer::restoreOutputs(dir)); // No route file, even with malformed rules.
    std::ofstream(dir/L"mixer.routes",std::ios::binary) << "LyraRoutes 1\n0 \"truncated";
    assert(!mixer::restoreOutputs(dir));
}

ComPtr<IMMDevice> defaultDevice()
{
    ComPtr<IMMDeviceEnumerator> devices;
    ComPtr<IMMDevice> device;
    if (SUCCEEDED(CoCreateInstance(__uuidof(MMDeviceEnumerator),nullptr,CLSCTX_ALL,IID_PPV_ARGS(&devices))))
        devices->GetDefaultAudioEndpoint(eRender,eConsole,&device);
    return device;
}

// The child has a unique executable path and session GUID. Its only stream is
// non-persistent and silent. Never address a user's session, endpoint volume,
// or persisted audio policy. The native mixer must discover and control us.
constexpr DWORD unavailable = 77;
int silentSession()
{
    auto device = defaultDevice();
    ComPtr<IAudioClient> client;
    WAVEFORMATEX* format = nullptr;
    GUID session;
    assert(SUCCEEDED(CoCreateGuid(&session)));
    if (!device || FAILED(device->Activate(__uuidof(IAudioClient),CLSCTX_ALL,nullptr,&client)) ||
        FAILED(client->GetMixFormat(&format))) return unavailable;
    auto hr = client->Initialize(AUDCLNT_SHAREMODE_SHARED,AUDCLNT_STREAMFLAGS_NOPERSIST,1000000,0,format,&session);
    CoTaskMemFree(format);
    if (FAILED(hr)) return unavailable;
    ComPtr<IAudioRenderClient> render;
    ComPtr<ISimpleAudioVolume> level;
    UINT32 frames;
    BYTE* buffer;
    assert(SUCCEEDED(client->GetService(IID_PPV_ARGS(&level))));
    assert(SUCCEEDED(client->GetService(IID_PPV_ARGS(&render))));
    assert(SUCCEEDED(client->GetBufferSize(&frames)));
    assert(SUCCEEDED(render->GetBuffer(frames,&buffer)));
    assert(SUCCEEDED(render->ReleaseBuffer(frames,AUDCLNT_BUFFERFLAGS_SILENT)));
    assert(SUCCEEDED(level->SetMasterVolume(.75f,nullptr)) && SUCCEEDED(level->SetMute(FALSE,nullptr)));
    if (FAILED(client->Start())) return unavailable;
    const auto deadline = GetTickCount64()+8000;
    bool observed = false;
    do {
        float volume;
        BOOL muted;
        assert(SUCCEEDED(level->GetMasterVolume(&volume)) && SUCCEEDED(level->GetMute(&muted)));
        if (!observed && muted && volume==.25f) {
            observed = true;
            assert(SUCCEEDED(level->SetMasterVolume(.625f,nullptr)) && SUCCEEDED(level->SetMute(FALSE,nullptr)));
        } else if (observed && !muted && volume==.375f) {
            client->Stop();
            return 0;
        }
        Sleep(10);
    } while (GetTickCount64()<deadline);
    return 1;
}

void nativeSession(const fs::path& dir)
{
    auto device = defaultDevice();
    if (!device) { std::puts("No default render endpoint; skipping session controls."); return; }
    LPWSTR id;
    assert(SUCCEEDED(device->GetId(&id)));
    std::vector<Endpoint> devices(1);
    devices.front().id = id;
    devices.front().normal = true;
    CoTaskMemFree(id);
    wchar_t path[32768];
    assert(GetModuleFileNameW(nullptr,path,DWORD(std::size(path))));
    const auto helper = dir/L"isolated-player.exe";
    assert(CopyFileW(path,helper.c_str(),TRUE));
    AppMixer preview, live;
    preview.load(dir,true);
    live.load(dir,false);
    preview.tick(devices,{},{},true);
    live.tick(devices,{},{},true);
    STARTUPINFOW startup{sizeof startup};
    PROCESS_INFORMATION child{};
    wchar_t args[] = L"isolated-player.exe --session";
    assert(CreateProcessW(helper.c_str(),args,nullptr,nullptr,FALSE,CREATE_NO_WINDOW,nullptr,nullptr,&startup,&child));
    CloseHandle(child.hThread);
    auto find = [&](AppMixer& mixer) {
        mixer.tick(devices,{},{},true);
        for (int i=0;i<int(mixer.apps.size());++i) {
            const auto& app = mixer.apps[i];
            if (app.active && !_wcsicmp(app.key.c_str(),helper.c_str())) return i;
        }
        return -1;
    };
    bool issued = false, external = false;
    const auto deadline = GetTickCount64()+6000;
    while (WaitForSingleObject(child.hProcess,10)==WAIT_TIMEOUT && GetTickCount64()<deadline) {
        const int i = find(live), j = find(preview);
        if (!issued && i>=0 && j>=0 && live.apps[i].volume==.75f && !live.apps[i].muted) {
            assert(!preview.apps[j].adjustable && !preview.volume(j,.5f) && !preview.mute(j));
            assert(preview.assign(j,Profile::Music) && preview.apps[j].manual && preview.apps[j].profile==Profile::Music);
            assert(!fs::exists(dir/L"mixer.state"));
            assert(live.apps[i].adjustable && !live.apps[i].manual);
            assert(!live.volume(i,std::numeric_limits<float>::quiet_NaN()));
            assert(live.volume(i,.25f) && live.apps[i].volume==.25f && live.mute(i));
            issued = true;
        } else if (issued && i>=0 && live.apps[i].volume==.625f && !live.apps[i].muted) {
            external = true;
            assert(live.volume(i,.375f));
            break;
        }
    }
    assert(WaitForSingleObject(child.hProcess,3000)==WAIT_OBJECT_0);
    DWORD result;
    assert(GetExitCodeProcess(child.hProcess,&result));
    CloseHandle(child.hProcess);
    if (result==unavailable) { std::puts("Cannot open a silent session; skipping session controls."); return; }
    assert(result==0 && issued && external && !fs::exists(dir/L"mixer.routes"));
}
}

int main(int argc, char** argv)
{
    assert(SUCCEEDED(RoInitialize(RO_INIT_MULTITHREADED)));
    struct Apartment { ~Apartment() { RoUninitialize(); } } apartment;
    if (argc==2 && std::string_view(argv[1])=="--session") return silentSession();
    classification();
    GUID id;
    wchar_t name[40];
    assert(SUCCEEDED(CoCreateGuid(&id)) && StringFromGUID2(id,name,int(std::size(name))));
    const auto dir = fs::temp_directory_path()/name;
    assert(fs::create_directory(dir));
    preferences(dir/L"rules");
    nativeSession(dir);
    fs::remove_all(dir);
}
