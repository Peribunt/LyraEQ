// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

struct Levels {
    float left = 0, right = 0, bass = 0;
};

// Meter worker only. Measure energy before combining channels so opposite-phase
// bass still drives the animation. Preserve filter history across WASAPI packets.
class OutputEnergy {
public:
    void setRate(unsigned rate) { alpha = 1-std::exp(-6.28318531f*150/rate); }
    void add(float left, float right)
    {
        const float input[] = {left,right};
        for (int i=0;i<2;++i) {
            first[i] += alpha*(input[i]-first[i]);
            low[i] += alpha*(first[i]-low[i]);
            power[i] += input[i]*input[i];
            bass += low[i]*low[i];
        }
        ++frames;
    }
    Levels take()
    {
        if (!frames) return {};
        const float scale = 1.f/frames;
        Levels levels{std::sqrt(power[0]*scale),std::sqrt(power[1]*scale),std::sqrt(.5f*bass*scale)};
        frames = 0;
        power = {};
        bass = 0;
        return levels;
    }
private:
    float alpha = 0, bass = 0;
    unsigned frames = 0;
    std::array<float,2> first{}, low{}, power{};
};

// Use elapsed milliseconds rather than counting paints: capture and UI timers
// are independent, and an empty meter tick is not a new attack.
class BeatClock {
public:
    int bpm() const { return period ? int(std::round(60000/period)) : 0; }
    bool halfTime() const { return period && slow; }
    float spacing() const { return halfTime() ? 2*period : period; }
    bool sounding() const { return active; }
    std::array<float,2> strength{};

    bool update(uint64_t now, Levels input)
    {
        constexpr float floor = .00003f;
        const float level = std::sqrt(.5f*(input.left*input.left+input.right*input.right));
        if (average && now-lastSound>1300) *this = {};
        if (level<floor) {
            // Only measured quiet re-arms a steady signal, not a late paint.
            if (now-lastSound>70) envelope = bassEnvelope = 0;
            if (now-lastSound>160) active = false;
            return false;
        }
        const float dt = average ? float(now-lastSound) : 0;
        active = true;
        lastSound = now;
        const float follow = average ? 1-std::exp(-dt/1100) : 1;
        average += (level-average)*follow;
        bassAverage += (input.bass-bassAverage)*follow;
        const float norm = std::max({average, input.left, input.right});
        strength = {input.left/norm,input.right/norm};

        // A sustained tone, a pan, and one missed meter sample are not beats.
        // Bass wins over hats and vocals when the low band carries a rhythm.
        const float release = std::exp(-dt/100);
        const float rise = (level-envelope)/average;
        const float kick = (input.bass-bassEnvelope)/std::max(bassAverage,average*.18f);
        envelope = std::max(level,envelope*release);
        bassEnvelope = std::max(input.bass,bassEnvelope*release);
        if (input.bass>average*.3f && kick>.25f) lastKick = now;
        const bool bassLed = bassAverage>average*.16f || (lastKick && now-lastKick<1250);
        const float attack = bassLed ? kick : std::max(rise,kick);
        const bool onset = attack>.18f && (!used || now-events[0].time>=145);
        if (onset) {
            const float oldSpacing = spacing();
            observe(now,std::min(attack,1.5f));
            if (period && (!oldSpacing || std::abs(oldSpacing-spacing())>80)) {
                next = now;
                if (halfTime() && launched && now-lastPulse<365) next += period;
            }
        }
        // Bridge a weak or missing downbeat, but never free-run over a pause
        // or an unmetered passage. Re-anchor on nearby attacks to avoid drift.
        if (period && now-events[0].time>period*2.3f) period = 0;
        if (period) {
            const double error = double(now)-next;
            if (onset && std::abs(error)<80) next += error*.45;
            if (double(now)<next && !(onset && error>=-45)) return false;
            next += spacing();
        } else if (!onset) return false;
        if (launched && now-lastPulse<365) return false;
        launched = true;
        lastPulse = now;
        return true;
    }

private:
    struct Event { uint64_t time; float weight; };
    std::array<Event,24> events{};
    unsigned used = 0;
    uint64_t lastSound = 0, lastPulse = 0, lastKick = 0;
    double next = 0;
    float average = 0, bassAverage = 0, envelope = 0, bassEnvelope = 0, period = 0;
    bool active = false, launched = false, slow = false;

    void observe(uint64_t now,float weight)
    {
        while (used && now-events[used-1].time>5500) --used;
        used = std::min(used+1,unsigned(events.size()));
        for (unsigned i=used-1;i>0;--i) events[i] = events[i-1];
        events[0] = {now,weight};
        if (used<4) return;

        // Vote for repeated inter-onset intervals (55–240 BPM). Allow extra
        // subdivisions in between kicks; favour adjacent, recent, strong hits.
        float best = 0, candidate = 0, total = 0;
        for (unsigned i=0;i+1<used;++i) total += events[i].weight/(1+i*.16f);
        for (int ms=250;ms<=1100;ms+=5) {
            float score = 0, weighted = 0;
            int matches = 0;
            for (unsigned i=0;i+1<used;++i) {
                for (unsigned j=i+1;j<used;++j) {
                    const float gap = float(events[i].time-events[j].time);
                    if (gap>ms+50) break;
                    if (gap<ms-50) continue;
                    const float delta = (gap-ms)/50;
                    const float vote = std::min(events[i].weight,events[j].weight)*(1-delta*delta)/
                                       ((1+i*.16f)*(1+.25f*(j-i-1)));
                    score += vote;
                    weighted += vote*gap;
                    ++matches;
                }
            }
            if (matches>=3 && score>best) { best = score; candidate = weighted/score; }
        }
        if (best<total*.32f) { period = 0; return; }
        period = std::abs(period-candidate)<55 ? .7f*period+.3f*candidate : candidate;
        // A few milliseconds of capture jitter near 150 BPM must not flip
        // between a full beat and a half-time animation on every attack.
        slow = period<(slow ? 410 : 400);
    }
};
