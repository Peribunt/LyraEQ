// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "endpoints.h"

namespace lyra::routing {
// Borrowed only until the next scan. Never silently substitute the Windows
// default for an explicitly selected physical output.
struct Path {
    const Endpoint *music = nullptr, *capture = nullptr, *output = nullptr;
    bool ambiguous = false;

    Path(const std::vector<Endpoint>& playback,const std::vector<Endpoint>& inputs,std::wstring_view outputId)
    {
        auto add = [&](const Endpoint*& slot,const Endpoint& device) {
            if (slot) ambiguous = true;
            slot = &device;
        };
        for (const auto& d : playback) {
            if (d.vb==VbRole::CableInput) add(music,d);
            if (d.physical() && d.id==outputId) output = &d;
        }
        for (const auto& d : inputs) if (d.vb==VbRole::CableOutput) add(capture,d);
    }

    bool attached() const
    {
        return music && output && music->attached && !music->needsCableRepair && output->attached;
    }

    std::wstring problem() const
    {
        if (ambiguous) return L"More than one matching VB-CABLE device is active. Disable duplicate endpoints in Windows Sound settings.";
        if (!music || !capture) return L"Enable both VB-CABLE devices: CABLE Input under Playback and CABLE Output under Recording.";
        if (!output) return L"Choose an available physical playback output in Lyra.";
        for (auto d : {music,output})
            if (d->effectsOff) return L"Enable Device Default Effects for "+d->name+L" in Windows Sound settings.";
        if (capture->attached || capture->effectsOff)
            return L"Remove Equalizer APO from "+capture->name+L" in Equalizer APO Device Selector to avoid processing Music twice.";
        if (!music->supportsRoom())
            return L"Set CABLE Input to stereo at 48 kHz in Windows Sound settings to enable Room.";
        return {};
    }
};
} // namespace lyra::routing
