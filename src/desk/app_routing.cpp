// SPDX-License-Identifier: GPL-2.0-or-later
#include "desk.h"
#include "app_routing.h"
#include "live_config.h"
#include "routing_setup.h"
#include "setup/diagnostics.h"
#include <algorithm>
#include <shellapi.h>
#include <utility>

using Phase = RoutePhase;
using lyra::routing::Path;

namespace {
bool installPrompt(HWND window)
{
    const auto text =
        L"App routing needs VB-Audio’s virtual cable driver. If VB-CABLE is already installed, Lyra uses it. Otherwise setup requires administrator approval and may need a restart.\n\n"
        L"Lyra restores your default devices. Donationware: www.vb-cable.com.";
    return lyraDialog(window,L"Install VB-CABLE?",text,L"Install VB-CABLE");
}
}

void Desk::startRouting(std::wstring_view outputId)
{
    if (audio.noSync || audio.installing() || routingAfterInstall) return;
    if (routePhase!=Phase::Off && (!routingActive() || outputId==routeOutput)) return;
    const Path path(audio.devices,audio.inputs,outputId);
    if (!path.output) { notify(L"Choose an available physical playback output."); return; }
    resumeOutput.clear();
    if (!path.music || !path.capture) {
        if (!lyra::routing::installed()) {
            if (routingActive() || !installPrompt(window)) return;
            routeTarget = path.output->id;
            routePhase = Phase::Installing;
            routeCheck = 0;
            routingSetup = std::async(std::launch::async, [] { return lyra::routing::install(); });
            refresh();
            return;
        }
        audio.scan();
        setup::showError(window,
            L"VB-CABLE is installed, but CABLE Input and CABLE Output are not available.\n\n"
            L"Restart Windows if you just installed it. Otherwise enable both devices in Windows Sound settings and retry.");
        return;
    }
    if (auto problem = path.problem(); !problem.empty()) { setup::showError(window,problem); return; }
    const bool needsSetup = !path.attached() || path.music->needsNameUpdate ||
                            path.output->needsNameUpdate || audio.needsRoomUpdate;
    if (needsSetup) {
        if (audio.updating()) { notify(L"Wait for the current output change to finish."); return; }
        audio.setupRouting(*path.music,*path.output);
        if (!audio.installing()) return;
    }
    // Keep the committed output and pre-routing selection until the new
    // relay is ready. A cancelled setup can then return to the same pair.
    routeTarget = path.output->id;
    routeCapture = path.capture->id;
    routeMusic = path.music->id;
    routePhase = needsSetup ? Phase::Effects : Phase::Verify;
    routeDeadline = GetTickCount64()+20000;
    routeCheck = 0;
    refresh();
}

void Desk::syncRoutingRelay()
{
    if (!routingActive()) return;
    const bool raw = !bypass && room.enabled && room.bypassEq;
    if (routingRelay.rawOutput()==raw) return;
    const auto input = std::find_if(audio.inputs.begin(),audio.inputs.end(),
        [&](const Endpoint& endpoint){ return endpoint.id==routeCapture; });
    const auto output = std::find_if(audio.devices.begin(),audio.devices.end(),
        [&](const Endpoint& endpoint){ return endpoint.id==routeOutput; });
    if (input==audio.inputs.end() || output==audio.devices.end()) return;
    routingRelay.start(*input,*output,raw);
}

void Desk::stopRouting(bool closing)
{
    if (hasRoutingPair()) {
        // Let apps leave the cable before taking its relay down.
        mixer.releaseRoutes(audio.devices);
        if (!closing) mixer.load(live::dataFolder(),false);
        audio.setOutputs(std::move(simpleOutputs));
        apply();
    }
    routingRelay.stop();
    routePhase = Phase::Off;
    routeMusic.clear();
    routeOutput.clear();
    resumeOutput.clear();
    routeTarget.clear();
    routeCapture.clear();
    routingAfterInstall = false;
    modified = true;
    if (!closing) { audio.scan(); refresh(); }
}

void Desk::routingTick(bool devicesChanged)
{
    if (audio.noSync || audio.installing()) return;
    const auto now = GetTickCount64();
    if (routePhase==Phase::Installing) {
        if (!routingSetup.valid()) { routePhase = Phase::Off; return; }
        if (routingSetup.wait_for(std::chrono::seconds(0))!=std::future_status::ready) return;
        lyra::routing::InstallResult result;
        try { result = routingSetup.get(); }
        catch (const std::exception&) { result.error = L"VB-CABLE setup failed."; }
        routePhase = Phase::Off;
        if (!result.error.empty()) { setup::showError(window,result.error); refresh(); return; }
        if (result.reboot) {
            notify(L"VB-CABLE installed. Restart Windows, then turn on App routing again.");
            refresh();
            return;
        }
        audio.scan();
        routingAfterInstall = true;
        routeCheck = now+250;
        routeDeadline = now+10000;
        notify(L"VB-CABLE installed. Checking audio devices…");
        refresh();
        return;
    }
    if (routingAfterInstall) {
        if (now<routeCheck) return;
        const Path path(audio.devices,audio.inputs,routeTarget);
        // Wait for the selected hardware to reappear after the driver restart.
        if (path.music && path.capture && (path.output || now>=routeDeadline)) {
            routingAfterInstall = false;
            startRouting(routeTarget);
            return;
        }
        if (now>=routeDeadline) {
            routingAfterInstall = false;
            notify(L"VB-CABLE isn’t ready. Restart Windows, then turn on App routing again.");
            return;
        }
        audio.scan();
        routeCheck = now+250;
        return;
    }
    if (routePhase==Phase::Off) {
        if (resumeOutput.empty() || audio.needsRoomUpdate || (!devicesChanged && now<routeCheck)) return;
        const Path resume(audio.devices,audio.inputs,resumeOutput);
        // Windows can enumerate the physical output before the cable or
        // its effects after an update. Don't discard the saved pair on the
        // first partial scan. Never fall back to a different output.
        if (!resume.music || !resume.capture || !resume.output || !resume.attached()) {
            if (!routeDeadline) routeDeadline = now+20000;
            if (now<routeDeadline) {
                audio.scan();
                routeCheck = now+500;
                return;
            }
        }
        if (!resume.problem().empty() || !resume.attached()) {
            resumeOutput.clear();
            modified = true;
            notify(resume.music && resume.music->needsCableRepair
                ? L"Turn on App routing in Mixer to repair Room on Lyra Music."
                : L"App routing paused. Check your devices and turn it on in Mixer.");
            return;
        }
        routeTarget = resumeOutput;
        routeCapture = resume.capture->id;
        routeMusic = resume.music->id;
        routePhase = Phase::Verify;
        routeDeadline = now+20000;
        routeCheck = 0;
    }
    auto fail = [&](const std::wstring& error) {
        if (hasRoutingPair() && !routingActive() && routeTarget!=routeOutput) {
            // Setup may have restarted Windows Audio, invalidating even
            // the old stream. Reopen it once before giving up the routes.
            routingRelay.stop();
            routeTarget = routeOutput;
            routePhase = Phase::Verify;
            routeDeadline = now+20000;
            routeCheck = 0;
            refresh();
        } else stopRouting(false);
        if (!error.empty()) setup::showError(window,error);
    };
    if (routePhase==Phase::Effects) {
        if (audio.setupExit!=ERROR_SUCCESS) {
            fail({});
            if (audio.setupExit==ERROR_SUCCESS_REBOOT_REQUIRED) notify(L"Restart Windows, then enable App routing again.");
            return;
        }
        routePhase = Phase::Verify;
        routeDeadline = now+20000;
        routeCheck = 0;
    }
    if (routePhase==Phase::Active || routePhase==Phase::Starting) {
        if (auto relayError = routingRelay.poll(); !relayError.empty()) { fail(relayError); return; }
    }
    if (routePhase==Phase::Active && !devicesChanged && now<routeCheck) return;
    const Path path(audio.devices,audio.inputs,routingActive() ? routeOutput : routeTarget);
    const auto error = path.problem();
    const bool ready = error.empty() && path.capture->id==routeCapture &&
                       path.music->id==routeMusic && path.attached() && !audio.needsRoomUpdate;
    if (routePhase==Phase::Verify) {
        if (!ready || audio.updating()) {
            if (now>=routeDeadline) fail(error.empty() ? L"Check that Lyra Music and the selected playback output both have active Equalizer APO effects." : error);
            else if (now>=routeCheck) { audio.scan(); routeCheck=now+500; }
            return;
        }
        routingRelay.setGainDb(0.f);
        routingRelay.start(*path.capture,*path.output,!bypass && room.enabled && room.bypassEq);
        routePhase = Phase::Starting;
        routeCheck = 0;
        refresh();
        return;
    }
    if (!ready) { fail(error.empty() ? L"Playback devices changed. Turn on App routing again." : error); return; }
    if (routePhase==Phase::Starting) {
        if (!routingRelay.running()) {
            routeCheck = 0;
            if (now>=routeDeadline) fail(L"Lyra Music could not start. Check both audio devices.");
            return;
        }
        if (!routeCheck) routeCheck = now+250;
        if (now<routeCheck) return;
        // Managers acquired while the audio service was restarting can still
        // enumerate successfully but never deliver new-session notifications.
        mixer.load(live::dataFolder(),false);
        if (!hasRoutingPair()) simpleOutputs = std::move(audio.selected);
        routeOutput = std::exchange(routeTarget,{});
        resumeOutput.clear();
        audio.setOutputs({path.music->guid,path.output->guid},true);
        audio.connected = false;
        routePhase = Phase::Active;
        routeCheck = now+1000;
        menu = Control::None;
        audio.watch(int(path.output-audio.devices.data()));
        updateHeadset();
        waves.clear();
        modified = true;
        apply();
        refresh();
        return;
    }
    routeCheck = now+1000;
    if (!audio.failure.empty() && !audio.updating()) { fail(audio.failure); return; }
}
