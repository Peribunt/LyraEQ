// SPDX-License-Identifier: GPL-2.0-or-later
#include "effects.h"
#include <algorithm>
#include <cmath>
#include <iomanip>
#include <sstream>
#include <stdexcept>

std::string Effects::presetText() const
{
    std::ostringstream out;
    out << "LyraEffects 1\n" << int(order) << ' ' << int(reverse) << ' ' << int(crossfeed) << ' '
        << std::setprecision(6) << crossfeedChannels << '\n';
    return out.str();
}

Effects Effects::parse(const std::string& text)
{
    std::istringstream in(text);
    std::string header;
    int orderValue = -1, reverseValue = -1, crossfeedValue = -1;
    float channels = 100.f;
    if (!std::getline(in,header)) throw std::runtime_error("Invalid effects settings");
    if (!header.empty() && header.back()=='\r') header.pop_back();
    if (header!="LyraEffects 1" ||
        !(in>>orderValue>>reverseValue>>crossfeedValue>>channels) ||
        orderValue<0 || orderValue>1 || reverseValue<0 || reverseValue>2 ||
        crossfeedValue<0 || crossfeedValue>2 || !std::isfinite(channels))
        throw std::runtime_error("Invalid effects settings");
    Effects effects;
    effects.order = static_cast<EffectOrder>(orderValue);
    effects.reverse = static_cast<ReverseChannels>(reverseValue);
    effects.crossfeed = static_cast<CrossfeedFilter>(crossfeedValue);
    effects.crossfeedChannels = std::clamp(channels,0.f,100.f);
    return effects;
}
