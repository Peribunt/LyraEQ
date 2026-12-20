// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <windows.h>
#include <atomic>
#include <filesystem>
#include <string>
#include "diagnostics.h"
#include "live_config.h"

namespace setup {
namespace fs = std::filesystem;
inline constexpr wchar_t title[] = L"Lyra Desk";
inline constexpr wchar_t version[] = L"1.0.0b";

struct Failure : std::exception {
    std::wstring reason;
    explicit Failure(std::wstring text) : reason(std::move(text)) {}
};
std::wstring describe(const wchar_t* operation,const std::exception& error);
inline void require(HRESULT result,const wchar_t* action)
{
    if (FAILED(result)) throw Failure(windowsError(action,result));
}
struct Package {
    fs::path directory, start, desktop;
    bool installed = false, shortcut = false;
    unsigned bytes = 0;
    explicit Package(bool removing);
    void deploy(bool createDesktop, const live::UninstallOptions* removal,
                std::atomic<unsigned>& progress, bool& restartRequired) const;
    void launch() const;
};
int showWizard(HINSTANCE instance, int show, const Package& package, bool removing);
}
