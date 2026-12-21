// SPDX-License-Identifier: GPL-2.0-or-later
#include "setup.h"
#include <cassert>

// Shadow HKLM only in this process. Device ownership must come from the
// exact restore record, not from the engine or a presentation-only backup.
static void checkOwnership(const std::wstring& guid)
{
    const auto path = L"Software\\LyraPlaybackTest-"+std::to_wstring(GetCurrentProcessId());
    HKEY root, device;
    DWORD created;
    assert(RegCreateKeyExW(HKEY_CURRENT_USER,path.c_str(),0,nullptr,REG_OPTION_VOLATILE,
                           KEY_ALL_ACCESS,nullptr,&root,&created)==ERROR_SUCCESS && created==REG_CREATED_NEW_KEY);
    assert(RegOverridePredefKey(HKEY_LOCAL_MACHINE,root)==ERROR_SUCCESS);
    assert(!live::owned(guid));
    const auto key = L"SOFTWARE\\LyraDeskAudio\\"+guid;
    assert(RegCreateKeyExW(root,key.c_str(),0,nullptr,REG_OPTION_VOLATILE,KEY_ALL_ACCESS,
                           nullptr,&device,nullptr)==ERROR_SUCCESS);
    for (DWORD version : {2u,1u}) {
        assert(RegSetValueExW(device,L"Version",0,REG_DWORD,reinterpret_cast<const BYTE*>(&version),
                              sizeof version)==ERROR_SUCCESS);
        assert(live::owned(guid)==(version==1));
    }
    RegCloseKey(device);
    assert(RegOverridePredefKey(HKEY_LOCAL_MACHINE,nullptr)==ERROR_SUCCESS);
    RegCloseKey(root);
    assert(RegDeleteTreeW(HKEY_CURRENT_USER,path.c_str())==ERROR_SUCCESS);
}

int main()
{
    using setup::Playback;
    using setup::PlaybackPlan;
    const auto skip = [](const Endpoint& output, Playback reason) {
        const auto plan = PlaybackPlan::forDefault(output,false);
        assert(plan.status==reason && plan.guid.empty());
    };

    constexpr auto update = L"--silent-update --relaunch";
    assert(setup::automaticUpdate(true,false,update));
    assert(!setup::automaticUpdate(false,false,update));
    assert(!setup::automaticUpdate(true,true,update));
    assert(!setup::automaticUpdate(true,false,L""));

    const setup::InstallOptions recommended{false,true}, optOut{false,false};
    assert(recommended.playback(true).status==Playback::Skip);
    assert(optOut.playback(false).status==Playback::Skip);

    // A missing default is not permission to substitute the first output.
    skip({},Playback::Unavailable);
    Endpoint device;
    device.guid = L"{ABCDEF01-2345-6789-abcd-ef0123456789}";
    checkOwnership(device.guid);
    skip(device,Playback::Unavailable);
    device.normal = true;
    const auto plan = PlaybackPlan::forDefault(device,false);
    assert(plan.status==Playback::Attach && plan.guid==device.guid);

    // Never attach twice or take over someone else's installation.
    device.attached = true;
    skip(device,Playback::Existing);
    const auto reconnect = PlaybackPlan::forDefault(device,true);
    assert(reconnect.status==Playback::Reconnect && reconnect.guid==device.guid);

    // The default can change while Windows Audio restarts. Wait for the
    // device approved in Setup, even when it isn't first on the next scan.
    Endpoint other = device;
    other.guid = L"{FEDCBA98-2345-6789-abcd-ef0123456789}";
    assert(installedPlaybackIndex({other},plan.guid)==-1);
    device.normal = false;
    device.guid = L"{abcdef01-2345-6789-abcd-ef0123456789}";
    assert(installedPlaybackIndex({other,device},plan.guid)==1);
    std::vector<std::wstring> selected;
    assert(acceptInstalledPlayback(selected,device) && selected.size()==1 && selected.front()==device.guid);
    selected = {other.guid,reconnect.guid};
    assert(acceptInstalledPlayback(selected,device) && selected.size()==2 &&
           selected.front()==other.guid && selected.back()==device.guid);
    selected = {other.guid};
    assert(!acceptInstalledPlayback(selected,device) && selected.size()==1 && selected.front()==other.guid);
    device.effectsOff = true;
    assert(installedPlaybackIndex({other,device},plan.guid)==-1);
    device.normal = true;
    device.attached = false;
    skip(device,Playback::Disabled);
    device.effectsOff = false;
    for (auto role : {VbRole::CableInput,VbRole::Cable16,VbRole::AuxInput,VbRole::Virtual}) {
        device.vb = role;
        skip(device,Playback::Unavailable);
    }
    device.vb = VbRole::Other;
    for (auto guid : {L"",L"{00000000-0000-0000-0000-000000000000}",L"{ABCDEF01-2345-6789-abcd-ef012345678x}",
                      L"{ABCDEF01-2345-6789-abcd-ef0123456789} --detach-all"}) {
        device.guid = guid;
        skip(device,Playback::Unavailable);
    }
}
