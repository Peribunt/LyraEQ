// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <filesystem>
#include <string>
#include <vector>

namespace live {
namespace fs = std::filesystem;
// WM_CLOSE normally hides Desk. Setup and the tray's Quit command pass
// this wParam to request a full shutdown (older builds always quit).
inline constexpr unsigned quitDesk = 1;
inline fs::path dataOverride, configOverride;
fs::path dataFolder();
fs::path configDirectory();
bool roomCapable(const fs::path& driver);
enum class EngineStatus { Missing, Update, Current };
EngineStatus engineStatus();
bool roomUpdateRequired();
void writeAtomic(const fs::path& path, const std::string& text);
bool owned(const std::wstring& guid = {});
void configure(const fs::path& dir, const std::vector<std::wstring>& devices, const std::string& processing, bool claim);
void restore(const fs::path& dir);
void setupEngine(const fs::path& folder, bool removing);
}
