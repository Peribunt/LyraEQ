// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "equalizer.h"
#include <string_view>

// Offline DSP shared by Room analysis and raw headphone test playback.
class EqFilter {
public:
    EqFilter(const Equalizer& curve,unsigned rate) : preamp(std::pow(10.,curve.output/20.)) {
        for (const auto& band : curve.bands) if (band.on) {
            for (int ch=0;ch<2;++ch) {
                if (!appliesTo(band.channel,ch)) continue;
                sections[ch].emplace_back(shapes[band.shape].type,band.gain(),band.hz,rate,curve.effectiveQ(band),false);
            }
        }
    }
    double apply(double value,int channel) {
        value *= preamp;
        for (auto& filter : sections[channel]) value = filter.process(value);
        return value;
    }
private:
    double preamp;
    std::vector<BiQuad> sections[2];
    static bool appliesTo(std::string_view channels,int ear) {
        if (channels.empty()) return true;
        for (;;) {
            const auto end = channels.find(' ');
            const auto token = channels.substr(0,end);
            if (token=="ALL" || token=="all" || token==(ear?"R":"L") || token==(ear?"2":"1")) return true;
            if (end==channels.npos) return false;
            channels.remove_prefix(end+1);
        }
    }
};
