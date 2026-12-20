// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <algorithm>
#include <cmath>
#include <vector>

// Two Schroeder all-passes per reflection bus. Each has unity magnitude;
// the first arrival retains g^4 of the power, the rest arrives later. Unequal
// delays decorrelate the ears without changing the direct path or decay model.
class ReflectionDiffuser
{
public:
    void initialize(double specularFraction, float sampleRate, unsigned bus, unsigned ear)
    {
        if (specularFraction == 1) return;
        gain = float(std::sqrt(std::sqrt(specularFraction)));
        const unsigned first = unsigned(std::lround(sampleRate * (31 + (bus*17 + ear*11)%37) / 48000.0));
        const unsigned second = unsigned(std::lround(sampleRate * (89 + (bus*23 + ear*19)%61) / 48000.0));
        split = first;
        delay.resize(first + second);
        secondPos = split;
    }

    void clear()
    {
        std::fill(delay.begin(), delay.end(), 0.f);
    }

    void process(float* samples, unsigned count)
    {
        if (delay.empty()) return;
        for (unsigned i = 0; i < count; ++i)
        {
            const float x = samples[i];
            const float y = gain*x + delay[firstPos];
            delay[firstPos] = x - gain*y;
            if (++firstPos == split) firstPos = 0;
            samples[i] = gain*y + delay[secondPos];
            delay[secondPos] = y - gain*samples[i];
            if (++secondPos == delay.size()) secondPos = split;
        }
    }

private:
    std::vector<float> delay;
    unsigned split = 0, firstPos = 0, secondPos = 0;
    float gain = 1;
};
