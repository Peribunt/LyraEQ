// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <string>

enum class EffectOrder { Before, After };
enum class ReverseChannels { Off, Before, After };
enum class CrossfeedFilter { Off, ChuMoy, JanMeier };

struct Effects {
    EffectOrder order = EffectOrder::Before;
    ReverseChannels reverse = ReverseChannels::Off;
    CrossfeedFilter crossfeed = CrossfeedFilter::ChuMoy;
    // 0 = Mono (maximum crossfeed), 100 = Stereo (no crossfeed).
    float crossfeedChannels = 100.f;

    bool active() const
    {
        return reverse!=ReverseChannels::Off ||
               (crossfeed!=CrossfeedFilter::Off && crossfeedChannels<99.999f);
    }
    std::string presetText() const;
    static Effects parse(const std::string& text);
};
