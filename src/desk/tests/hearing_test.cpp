// SPDX-License-Identifier: GPL-2.0-or-later
#include "../hearing.h"
#include <cassert>

using namespace hearing;

int main()
{
    Test test;
    for (const auto& row : test.thresholds())
        for (int db : row) assert(db == missing);

    const Thresholds expected{{{floorDb, -31, -38, -42, -48, -39, -27},
                               {-15, -27, -33, -36, -42, -30, 0}}};
    for (int ear = 0; ear < 2; ++ear) {
        for (int band = 0; band < 7; ++band) {
            assert(!test.done() && test.ear() == ear && test.band() == band);
            test.heard(expected[ear][band]);
            assert(test.completed()==ear*7+band+1);
            assert(test.thresholds()[ear][band] == expected[ear][band]);
        }
    }
    assert(test.done() && test.completed() == 14);
    test.heard(-30);
    test.skip();
    assert(test.done() && test.thresholds() == expected);

    // Muting the slider is not a threshold. Only a deliberate skip moves on.
    Test partial;
    partial.heard(missing);
    partial.heard(silenceDb);
    assert(partial.completed()==0);
    partial.skip();
    partial.skip();
    partial.heard(0);
    assert(partial.thresholds()[0][0] == missing);
    assert(partial.thresholds()[0][1] == missing);
    assert(partial.thresholds()[0][2] == 0);
    assert(correction(partial.thresholds()) == Gains{});

    Thresholds values;
    for (auto& row : values) row.fill(-30);
    assert(correction(values) == Gains{});
    values[0] = {floorDb, -42, -33, -30, -30, -30, missing};
    values[1][4] = -12;
    const auto gains = correction(values);
    for (const auto& row : gains)
        for (float gain : row) assert(gain >= -6.0f && gain <= 6.0f);
    assert(gains[0][0] == -6.0f);
    assert(gains[0][1] == -3.0f);
    assert(gains[0][2] == -0.75f && gains[0][3] == 0.0f);
    assert(gains[0][4] == 0.0f && gains[1][4] == 4.5f);
    assert(gains[0][6] == 0.0f && gains[1][6] == 0.0f);

    // A common shift in the reference level must not change the correction.
    for (auto& row : values)
        for (int& db : row) if (db != missing) db += 6;
    assert(correction(values) == gains);
    values[0].fill(-30);
    values[1].fill(-42);
    const auto asymmetric = correction(values);
    for (int band = 0; band < 7; ++band) {
        assert(asymmetric[0][band] == 1.5f);
        assert(asymmetric[1][band] == -1.5f);
    }

    // A mix of bass and treble thresholds must not collapse the lower four
    // bands to zero. Both ears use the same -34.5 dB median and preamp.
    const Thresholds measured{{{-30,-36,-27,-30,-39,-54,-45},
                               {-27,-30,-33,-30,-45,-54,-45}}};
    const Gains expectedEq{{{1.125f,-.375f,1.875f,1.125f,-1.125f,-4.875f,-2.625f},
                            {1.875f,1.125f,.375f,1.125f,-2.625f,-4.875f,-2.625f}}};
    const auto eq = correction(measured);
    assert(eq==expectedEq && headroom(eq)==1.875f);
    values[1].fill(floorDb);
    values[0].fill(0);
    const auto extreme = correction(values);
    assert(extreme[0][0]==6 && extreme[1][0]==-6 && headroom(extreme)==6);
}
