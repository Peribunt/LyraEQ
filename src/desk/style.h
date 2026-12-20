// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "canvas.h"

namespace view {
inline constexpr Color background = 0x151514, panel = 0x20201f, raised = 0x30302e, border = 0x333331;
inline constexpr Color white = 0xf7f6f2, soft = 0xc5c4c0, muted = 0x989894, faint = 0x61615e;
inline Color accent = white;
inline Rect box(float x, float y, float w, float h) { return {x, y, x+w, y+h}; }
inline Rect around(Point p, float radius) { return {p.x-radius, p.y-radius, p.x+radius, p.y+radius}; }

// Sample from the last painted position so reversing a control never jumps.
struct Tween {
    float from = 0, value = 0, target = 0;
    ULONGLONG started = 0;
    bool initialized = false;
};
struct Indicator { Tween left, right; };

struct Motion {
    BOOL enabled = TRUE;
    bool active = false;
    ULONGLONG now = 0;

    void preferences() { SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION,0,&enabled,0); }
    void begin() { now = GetTickCount64(); active = false; }

    float sample(Tween& t, float target)
    {
        if (!enabled || !t.initialized) {
            t = {target,target,target,now,true};
        } else if (target!=t.target) {
            t.from = t.value;
            t.target = target;
            t.started = now;
        }
        if (t.value!=target) {
            const float remaining = 1.f-float(now-t.started)/165.f;
            if (remaining<=0) t.value = target;
            else {
                active = true;
                t.value = target+(t.from-target)*remaining*remaining*remaining;
            }
        }
        return t.value;
    }

    void underline(Canvas& canvas, Indicator& line, float left, float right, float y)
    {
        canvas.fill({sample(line.left,left),y,sample(line.right,right),y+2.5f},accent,1);
    }

    void toggle(Canvas& canvas, Tween& knob, Point origin, bool on, bool hot)
    {
        const float amount = sample(knob,on ? 1.f : 0.f);
        const Rect r = box(origin.x,origin.y,40,22);
        if (amount<1) canvas.fill(r,hot ? muted : faint,11);
        if (amount>0) canvas.fill(r,accent,11,amount);
        canvas.circle({origin.x+11+18*amount,origin.y+11},8,amount<.5f ? white : background);
    }
};

inline void brand(Canvas& canvas, float width)
{
    canvas.fill(box(0,0,width,62), panel,0,.22f);
    canvas.line({0,61.5f},{width,61.5f},border);
    constexpr float bars[] = {9,21,29,16,7}, offsets[] = {1,2,-1,-3,-1};
    for (int i = 0; i < 5; ++i) canvas.fill(box(25+i*6.f,31+offsets[i]-bars[i]/2,3.8f,bars[i]), white, 2);
    canvas.text(L"Lyra", box(64,0,48,60), 22, white, 650);
    canvas.text(L"EQ", box(112,1,40,60), 21, soft, 350);
    canvas.line({164,19},{164,43},border);
}
}
