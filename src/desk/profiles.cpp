// SPDX-License-Identifier: GPL-2.0-or-later
#include "desk.h"
#include <utility>

using C = Control;

void Desk::mixerTick()
{
    // A row's session must remain stable from pointer-down through pointer-up.
    if (pressed.id>=C::AppRoute && pressed.id<=C::AppMute) return;
    const bool visible = mixerView && visibleDesk();
    static const std::wstring none;
    // Keep the pair suspended until the shared EQ and Music room have been published.
    const bool ready = routingActive() && audio.connected && audio.failure.empty() && !audio.installing();
    const auto& first = hasRoutingPair() ? routeMusic : none;
    const auto& second = ready ? routeOutput : none;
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
