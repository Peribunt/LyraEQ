// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

// Visual time only. A stereo accent launches one wave, not one per meter tick.
class Waves {
public:
    using Stereo = std::array<float,2>;
    struct Pulse {
        uint64_t start;
        Stereo strength;
        float distance, fade;
    };
    const Pulse* begin() const { return pulses.data(); }
    const Pulse* end() const { return begin()+count; }
    bool empty() const { return count==0; }
    void clear() { count = 0; envelope = 0; }

    void advance(uint64_t now, Stereo peaks, float speed, float diagonal)
    {
        constexpr float floor = .005f; // -46 dBFS
        for (auto& p : peaks) p = p>=floor ? std::min(p,1.f) : 0;
        const float level = std::max(peaks[0],peaks[1]);
        // Compare against the previous peak before releasing it. Sustained
        // playback and simple pans must not retrigger, even at low frame rates.
        const bool accent = level > envelope*1.65f+floor;
        envelope = std::max(level,envelope*std::exp(-float(now-lastTick)/260.f));
        lastTick = now;
        if (count && now-pulses[0].start>=lifetime) count = 0;
        const auto age = count ? now-pulses[0].start : lifetime;
        if (accent && age>=separation) {
            if (count) pulses[1] = pulses[0];
            count = count ? 2 : 1;
            pulses[0] = {now,peaks,0,1};
        } else if (age<60) {
            for (int i=0;i<2;++i) pulses[0].strength[i] = std::max(pulses[0].strength[i],peaks[i]);
        }
        if (count==2 && (now-pulses[0].start>=crossfade || now-pulses[1].start>=lifetime)) count = 1;
        for (unsigned i=0;i<count;++i) {
            auto& p = pulses[i];
            const float elapsed = float(now-p.start);
            // A floor diagonal takes about 1.45 seconds in any room.
            p.distance = diagonal*elapsed*(speed/(343.f*1450));
            p.fade = fadeOut((elapsed-500)/(lifetime-500));
            if (i) p.fade *= fadeOut(float(now-pulses[0].start)/crossfade);
        }
    }
private:
    static float fadeOut(float t) {
        t = std::clamp(t,0.f,1.f);
        return 1-t*t*(3-2*t);
    }
    static constexpr unsigned lifetime = 1900, separation = 480, crossfade = 440;
    std::array<Pulse,2> pulses{};
    unsigned count = 0;
    uint64_t lastTick = 0;
    float envelope = 0;
};
