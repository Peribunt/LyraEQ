// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <windows.h>

enum class DialogTone : int { Info, Warning, Error };

// Also linked into the standalone Rust audio helper. A null action is a
// notice. Confirmations return 1 only for an explicit affirmative action.
extern "C" int lyraDialog(HWND owner, const wchar_t* heading, const wchar_t* text,
                          const wchar_t* action = nullptr, DialogTone tone = DialogTone::Info);
