// SPDX-License-Identifier: GPL-2.0-or-later
#include "../waves.h"
#include <cassert>
#include <vector>

// Constant-volume midrange and fast treble bursts over a quieter kick. The
// kick is opposite-phase to catch accidental cancellation before bass analysis.
static Levels music(OutputEnergy& meter, int t, int period, float volume)
{
    for (int i=0;i<480;++i) {
        const int n = t*48+i;
        const float phase = 6.28318531f*(n%48000)/48000;
        const float kick = t%period<80 ? .39f*std::sin(100*phase) : 0;
        const float upper = .48f*std::sin(1100*phase)+(t%100<20 ? .64f*std::sin(5000*phase) : 0);
        meter.add(volume*(upper+kick),volume*(upper-kick));
    }
    return meter.take();
}

static void rhythm(int period,float volume)
{
    Waves waves;
    OutputEnergy meter;
    meter.setRate(48000);
    std::vector<uint64_t> starts;
    for (int t=0;t<period*15;t+=10) {
        waves.advance(t,music(meter,t,period,volume),343,6);
        assert(waves.end()-waves.begin()<=2);
        if (t>=period*6 && !waves.empty() && waves.begin()->start==unsigned(t)) {
            starts.push_back(t);
            assert(waves.begin()->strength[0]>.75f);
            assert(waves.begin()->strength[1]>.75f);
            assert(t%period<=20 || period-t%period<=20);
        }
    }
    assert(std::abs(waves.bpm()-60000.f/period)<2);
    assert(waves.halfTime()==(period<400));
    const int step = period<400 ? period*2 : period;
    assert(starts.size()>=(period<400?4:8));
    for (size_t i=1;i<starts.size();++i) assert(std::abs(int(starts[i]-starts[i-1])-step)<=20);
    const auto last = waves.begin()->start;
    for (int t=period*15;t<period*15+2600;t+=20) {
        waves.advance(t,{},343,6);
        assert(waves.empty() || waves.begin()->start==last);
    }
    assert(waves.empty() && !waves.sounding() && !waves.bpm());
}

int main()
{
    for (int period : {1000,670,500,430,330,250}) {
        rhythm(period,.8f);
        rhythm(period,.0004f);
    }
    Waves w;
    w.advance(0,{.0002f,.0001f},343,7);
    assert(!w.empty() && w.begin()->source(0,2)==1 && w.begin()->source(5,6)==.5f);
    assert(w.begin()->source(0,1)==.75f);
    w.advance(725,{.0002f,.0001f},343,7);
    assert(std::abs(w.begin()->distance-3.5f)<.01f);
    w.advance(725,{.0002f,.0001f},350,7);
    assert(w.begin()->distance>3.5f);
    w.clear();
    assert(!w.bpm() && w.empty());
    // Moving a steady signal across the stereo field and missing an occasional
    // meter update must not generate a sequence of attacks.
    for (int t=0;t<5000;t+=16) {
        const float angle = t*.001f;
        const Levels pan{std::abs(std::sin(angle)),std::abs(std::cos(angle))};
        w.advance(t,t%320==16 ? Levels{} : pan,343,6);
    }
    assert(!w.bpm() && w.empty());
    w.clear();
    for (int t=0;t<5000;t+=10) {
        const float level = t%500<50 ? 1.f : 0.f;
        w.advance(t,{level,0},343,6);
    }
    assert(w.bpm()==120);
    // Tempo switch with gain change and jitter. A missing kick should not
    // interrupt the beat grid while a continuous backing track is present.
    for (int t=5000;t<13000;t+=16) {
        const float level = (t-5000)%600<55 ? .04f : .01f;
        w.advance(t,{level,level},343,6);
    }
    assert(std::abs(w.bpm()-100)<=2);
    for (int t=13000;t<13500;t+=16) w.advance(t,{.01f,.01f},343,6);
    assert(!w.empty() && std::abs(int(w.begin()->start)-13400)<60);
    w.clear();
    assert(!w.bpm() && !w.sounding() && w.empty());
}
