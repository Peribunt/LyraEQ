// SPDX-License-Identifier: GPL-2.0-or-later
#include "../waves.h"
#include <cassert>

int main()
{
    Waves waves;
    auto tick = [&](unsigned ms,float l=0,float r=0){ waves.advance(ms,{l,r},343,7); };
    tick(0,.004f,.003f);
    assert(waves.empty());
    tick(20,.4f);
    tick(55,0,.75f);
    tick(150,1);
    assert(waves.end()-waves.begin()==1);
    assert(waves.begin()->strength[0]==.4f && waves.begin()->strength[1]==.75f);
    tick(400);
    tick(499);
    tick(500,1);
    assert(waves.end()-waves.begin()==2 && waves.begin()->start==500);
    tick(720);
    const auto& previous = waves.begin()[1];
    assert(previous.fade>0 && previous.fade<.5f && previous.distance>waves.begin()->distance);
    tick(940);
    assert(waves.end()-waves.begin()==1);
    tick(1950);
    assert(std::abs(waves.begin()->distance-7)<.001f && waves.begin()->fade<.3f);
    tick(2400);
    assert(waves.empty());

    // Sustained audio, even switching channels, is not a new accent.
    for (unsigned t=2600;t<5200;t+=16) tick(t,t%32?.6f:0,t%32?0:.6f);
    assert(waves.empty());
    waves.clear();
    unsigned last = 0;
    for (unsigned t=5400;t<10500;t+=90) {
        tick(t,.8f,.9f);
        if (!waves.empty()) {
            const auto start = waves.begin()->start;
            if (start!=last) assert(start-last>=480);
            last = unsigned(start);
        }
        tick(t+80);
    }
    assert(last==5400); // short meter dropouts do not produce a train of rings
    waves.clear();
    waves.advance(11000,{1,1},343,28);
    waves.advance(11725,{},343,28);
    assert(std::abs(waves.begin()->distance-14)<.001f);
    waves.clear();
    assert(waves.empty());
}
