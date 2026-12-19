// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "canvas.h"

namespace view {
inline constexpr Color background = 0x151514, panel = 0x20201f, raised = 0x30302e, border = 0x333331;
inline constexpr Color white = 0xf7f6f2, soft = 0xc5c4c0, muted = 0x989894, faint = 0x61615e;
inline Rect box(float x, float y, float w, float h) { return {x, y, x+w, y+h}; }
inline Rect around(Point p, float radius) { return {p.x-radius, p.y-radius, p.x+radius, p.y+radius}; }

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
