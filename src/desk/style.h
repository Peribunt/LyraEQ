// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <ui/widgets.h>

namespace view {
using ui::Point;
using ui::Rect;
using ui::Color;
using ui::around;
using ui::box;
using ui::Indicator;
using ui::Tween;
using ui::Motion;
inline constexpr ui::Theme defaults{};
inline constexpr Color background=defaults.background, panel=defaults.panel, raised=defaults.raised, border=defaults.border;
inline constexpr Color white=defaults.white, soft=defaults.soft, muted=defaults.muted, faint=defaults.faint;

inline void brand(ui::Canvas& canvas, float width, const ui::Theme& theme = ui::Theme{})
{
    canvas.fill(box(0,0,width,62), theme.panel,0,.22f);
    canvas.line({0,61.5f},{width,61.5f},theme.border);
    constexpr float bars[] = {9,21,29,16,7}, offsets[] = {1,2,-1,-3,-1};
    for (int i = 0; i < 5; ++i) canvas.fill(box(25+i*6.f,31+offsets[i]-bars[i]/2,3.8f,bars[i]), theme.white, 2);
    canvas.text(L"Lyra", box(64,0,48,60), 22, theme.white, 650);
    canvas.text(L"EQ", box(112,1,40,60), 21, theme.soft, 350);
    canvas.line({164,19},{164,43},theme.border);
}
}
