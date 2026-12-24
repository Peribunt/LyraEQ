// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <array>

namespace hearing {
inline constexpr std::array<int, 7> frequencies{125, 250, 500, 1000, 2000, 4000, 8000};
inline constexpr int missing = 1; // Untested, skipped, or unheard even at the reference level.
inline constexpr int floorDb = -90;
inline constexpr int silenceDb = floorDb - 1; // Slider's muted left stop, never a threshold.
using Thresholds = std::array<std::array<int, 7>, 2>;
using Gains = std::array<std::array<float, 7>, 2>;

class Test {
public:
    Test();

    // Ascending bands, left (0) then right (1), dB relative to reference.
    int ear() const { return finished / bands; }
    int band() const { return finished % bands; }
    int completed() const { return finished; }
    bool done() const { return finished == 2 * bands; }
    const Thresholds& thresholds() const { return results; }
    void heard(int db);
    void skip();

private:
    static constexpr int bands = static_cast<int>(frequencies.size());
    Thresholds results;
    int finished = 0;
};

Gains correction(const Thresholds& thresholds);
float headroom(const Gains& gains);
} // namespace hearing
