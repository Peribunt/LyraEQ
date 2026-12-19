// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "desk.h"
#include "style.h"
#include <cwchar>

namespace view {
inline constexpr const wchar_t* surfaces[] = {L"Left wall", L"Right wall", L"Front wall", L"Back wall", L"Floor", L"Ceiling"};
inline std::wstring number(const wchar_t* format, double value)
{
    wchar_t buffer[64];
    swprintf_s(buffer, format, value);
    return buffer;
}
}
