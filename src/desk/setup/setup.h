// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <windows.h>
#include <objbase.h>
#include <atomic>
#include <filesystem>
#include <string>
#include "diagnostics.h"
#include "endpoints.h"
#include "live_config.h"
#include "releases.h"

namespace setup {
namespace fs = std::filesystem;
inline constexpr wchar_t title[] = L"Lyra Desk";

struct Failure : std::exception {
    std::wstring reason;
    explicit Failure(std::wstring text) : reason(std::move(text)) {}
};
std::wstring describe(const wchar_t* operation,const std::exception& error);
inline void require(HRESULT result,const wchar_t* action)
{
    if (FAILED(result)) throw Failure(windowsError(action,result));
}
enum class Playback { Skip, Unavailable, Existing, Disabled, Attach, Reconnect };

// Only a missing assignment needs --attach. A previous Desk attachment
// can still need first-launch configuration after a reinstall.
struct PlaybackPlan {
    Playback status = Playback::Skip;
    std::wstring guid;

    static PlaybackPlan forDefault(Endpoint output, bool deskAttachment)
    {
        GUID parsed;
        if (!output.normal || !output.physical() || output.guid.size()!=38 || output.guid.front()!=L'{' ||
            FAILED(CLSIDFromString(output.guid.c_str(),&parsed)) || IsEqualGUID(parsed,GUID_NULL))
            return {Playback::Unavailable};
        if (output.effectsOff) return {Playback::Disabled};
        if (output.attached && !deskAttachment) return {Playback::Existing};
        return {output.attached ? Playback::Reconnect : Playback::Attach,std::move(output.guid)};
    }
};
struct InstallOptions {
    bool shortcut, attachDefault;

    PlaybackPlan playback(bool installed) const
    {
        if (installed || !attachDefault) return {};
        auto output = defaultPlayback();
        const bool reconnect = output.attached && !output.guid.empty() && live::owned(output.guid);
        return PlaybackPlan::forDefault(std::move(output),reconnect);
    }
};

struct Package {
    fs::path directory, start, desktop;
    bool installed = false, shortcut = false;
    unsigned bytes = 0;
    explicit Package(bool removing);
    Playback deploy(const InstallOptions& options, const live::UninstallOptions* removal,
                    std::atomic<unsigned>& progress, bool& restartRequired) const;
    void launch() const;
};
inline bool automaticUpdate(bool installed, bool removing, std::wstring_view arguments)
{
    return installed && !removing && arguments==L"--silent-update --relaunch";
}
int showWizard(HINSTANCE instance, int show, const Package& package, bool removing, bool update);
}
