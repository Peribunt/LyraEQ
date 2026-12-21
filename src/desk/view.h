// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "desk.h"
#include "style.h"
#include <algorithm>
#include <cwchar>

namespace view {
struct SettingsLayout {
    float left = 28, right, split, top, middle, bottom;

    SettingsLayout(float width,float height,float start)
        : right(width-28), split(left+(right-left)*.6f),
          top(start), bottom(height-78)
    {
        middle = top+(bottom-top)*.52f;
    }
};

inline constexpr const wchar_t* surfaces[] = {L"Left wall", L"Right wall", L"Front wall", L"Back wall", L"Floor", L"Ceiling"};
inline std::wstring number(const wchar_t* format, double value)
{
    wchar_t buffer[64];
    swprintf_s(buffer, format, value);
    return buffer;
}
}
