// SPDX-License-Identifier: GPL-2.0-or-later
#include "desk.h"
#include <utility>

using C = Control;

int Desk::routeIndex(bool media) const
{
    const auto& guid = media ? mediaGuid : musicGuid;
    if (!guid.empty()) for (int i=0;i<int(audio.devices.size());++i)
        if (audio.devices[i].guid==guid) return i;
    return -1;
}

void Desk::monitorProfile()
{
    if (!routing || !audio.monitorInput.source().empty()) return;
    const int next = routeIndex(editingMedia);
    if (next>=0 && next!=audio.monitored) {
        audio.watch(next);
        updateHeadset();
        waves.clear();
        dirty = true;
    }
}

void Desk::switchProfile(bool media)
{
    if (editingMedia==media) return;
    std::swap(eq,otherEq);
    std::swap(room,otherRoom);
    undo.swap(otherUndo);
    redo.swap(otherRedo);
    editingMedia = media;
    inspector = 0;
    lastWheel = {};
    waves.clear();
    dirty = modified = true;
    monitorProfile();
}

void Desk::setRoute(Profile profile,int index)
{
    const auto& device = audio.devices[index];
    if (!device.attached) {
        if (routing) notify(L"Turn routing off before setting up another output.");
        else {
            menu = C::Outputs;
            scroll = index;
            notify(L"Choose Set up for this output, then return to Mixer.");
        }
        return;
    }
    auto& target = profile==Profile::Media ? mediaGuid : musicGuid;
    auto& other = profile==Profile::Media ? musicGuid : mediaGuid;
    if (device.guid==target) return;
    if (device.guid==other) std::swap(target,other);
    else target = device.guid;
    modified = true;
    if (routing) {
        audio.setOutputs({musicGuid,mediaGuid});
        monitorProfile();
        apply();
    }
}

void Desk::setRouting(bool enable)
{
    if (enable==routing || audio.noSync || audio.installing()) return;
    if (enable) {
        const int music = routeIndex(false), media = routeIndex(true);
        if (music<0 || media<0 || music==media || !audio.devices[music].attached || !audio.devices[media].attached) {
            notify(L"Set up and choose two separate playback outputs first.");
            return;
        }
        simpleOutputs = audio.selected;
        audio.setOutputs({musicGuid,mediaGuid});
    } else {
        audio.setOutputs(std::move(simpleOutputs));
    }
    routing = enable;
    if (enable) monitorProfile();
    else {
        switchProfile(false);
        mixerTick(false);
    }
    modified = true;
    apply();
}

void Desk::mixerTick(bool devicesChanged)
{
    if (devicesChanged) {
        if (menu==C::RouteMusic || menu==C::RouteMedia) menu = C::None;
        if (mediaGuid.empty()) {
            for (const auto& d : audio.devices) if (d.normal && d.guid!=musicGuid) {
                mediaGuid = d.guid;
                break;
            }
        }
        monitorProfile();
    }
    // A row's session must remain stable from pointer-down through pointer-up.
    if (pressed.id>=C::AppRoute && pressed.id<=C::AppMute) return;
    const bool visible = mixerView && !IsIconic(window);
    static const std::wstring none;
    const int music = routing ? routeIndex(false) : -1;
    const int media = routing ? routeIndex(true) : -1;
    const bool ready = routing && music>=0 && media>=0 && audio.devices[music].attached && audio.devices[media].attached &&
                       audio.connected && audio.failure.empty() && !audio.installing();
    // A missing partner suspends routing. Only an explicit off releases owned Windows defaults.
    const auto& first = ready ? audio.devices[music].id : routing ? musicGuid : none;
    const auto& second = ready ? audio.devices[media].id : none;
    const bool appFocus = keyboard && focus.id>=C::AppRoute && focus.id<=C::AppMute;
    if (appFocus && size_t(focus.index)<mixer.apps.size()) focusedApp = mixer.apps[focus.index].key;
    if (mixer.tick(audio.devices,first,second,visible) && visible) {
        // A closing session must not move arrow-key volume changes to its neighbour.
        if (appFocus && (size_t(focus.index)>=mixer.apps.size() || mixer.apps[focus.index].key!=focusedApp))
            focus = {};
        refresh();
    }
    if (!mixer.error.empty()) notify(std::exchange(mixer.error,{}));
}
