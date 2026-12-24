// SPDX-License-Identifier: GPL-2.0-or-later
#include "hearing.h"
#include <algorithm>

namespace hearing {
Test::Test()
{
    for (auto& row : results) row.fill(missing);
}

void Test::heard(int db)
{
    if (done() || db<floorDb || db>0) return;
    results[ear()][band()] = db;
    ++finished;
}

void Test::skip()
{
    if (!done()) ++finished;
}

Gains correction(const Thresholds& thresholds)
{
    // Pool ears so a consistent left/right difference survives. A median
    // needs at least three readings to resist a single extreme threshold.
    const auto valid = [](int db) { return db >= floorDb && db <= 0; };
    std::array<int, 2 * frequencies.size()> readings;
    int count = 0;
    for (const auto& row : thresholds)
        for (int db : row)
            if (valid(db)) readings[count++] = db;

    Gains gains{};
    if (count < 3) return gains;
    std::sort(readings.begin(), readings.begin() + count);
    const float median = (readings[(count - 1) / 2] + readings[count / 2]) * 0.5f;

    for (int ear = 0; ear < 2; ++ear) {
        for (std::size_t band = 0; band < frequencies.size(); ++band) {
            const int db = thresholds[ear][band];
            if (!valid(db)) continue;
            // Audibility isn't loudness. Correct a quarter of each deviation
            // in either direction; the shared preamp reserves boost headroom.
            gains[ear][band] = std::clamp((db - median) * 0.25f, -6.0f, 6.0f);
        }
    }
    return gains;
}

float headroom(const Gains& gains)
{
    float peak = 0;
    for (const auto& ear : gains) peak = std::max(peak,*std::max_element(ear.begin(),ear.end()));
    return peak;
}
} // namespace hearing
