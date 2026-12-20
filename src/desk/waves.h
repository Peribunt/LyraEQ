// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "beats.h"

class Waves {
public:
    struct Pulse {
        uint64_t start;
        std::array<float,2> strength;
        float distance, fade, crossing;
        float source(int index,int count) const {
            return count==1 || index>=count ? .5f*(strength[0]+strength[1]) : strength[index%2];
        }
    };
    const Pulse* begin() const { return pulses.data(); }
    const Pulse* end() const { return begin()+count; }
    bool empty() const { return count==0; }
    void clear() { count = 0; beat = {}; }
    int bpm() const { return beat.bpm(); }
    bool halfTime() const { return beat.halfTime(); }
    bool sounding() const { return beat.sounding(); }

    void advance(uint64_t now, Levels levels, float speed, float diagonal)
    {
        if (beat.update(now,levels)) {
            if (count) pulses[1] = pulses[0];
            count = count ? 2 : 1;
            // Once locked, reach the far wall before the next crossfade ends.
            const float crossing = bpm() ? beat.spacing()*1.55f : 1450.f;
            pulses[0] = {now,beat.strength,0,1,crossing};
        } else if (count && now-pulses[0].start<60 && (levels.left || levels.right)) {
            for (int i=0;i<2;++i) pulses[0].strength[i] = std::max(pulses[0].strength[i],beat.strength[i]);
        }
        // At most two wavefronts, regardless of the number of subdivisions.
        for (unsigned i=0;i<count;++i) {
            auto& p = pulses[i];
            const float progress = float(now-p.start)/p.crossing;
            p.distance = diagonal*progress*(speed/343.f);
            p.fade = fadeOut((progress-.4f)/.92f);
            if (i) p.fade *= fadeOut(float(now-pulses[0].start)/std::min(440.f,p.crossing*.63f));
            if (p.fade<=0) { count = i; break; }
        }
    }
private:
    static float fadeOut(float t) {
        t = std::clamp(t,0.f,1.f);
        return 1-t*t*(3-2*t);
    }
    std::array<Pulse,2> pulses{};
    unsigned count = 0;
    BeatClock beat;
};
