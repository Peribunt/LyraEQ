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
inline constexpr wchar_t uninstallKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\LyraDesk";
inline constexpr wchar_t firstPlayback[] = L"FirstPlayback";
inline fs::path dataOverride, configOverride;
fs::path dataFolder();
fs::path configDirectory();
bool roomCapable(const fs::path& driver);
enum class EngineStatus { Missing, Update, Current };
EngineStatus engineStatus();
bool roomUpdateRequired();
void writeAtomic(const fs::path& path, const std::string& text);
bool owned(const std::wstring& guid = {});
// Identical config bytes are reusable only within a live audio session.
class Publisher {
    bool published = false;
public:
    void configure(const fs::path& dir, const std::vector<std::wstring>& devices, const std::string& processing, bool claim);
};
void restore(const fs::path& dir);
struct UninstallOptions {
    bool keepCable = true, keepApo = false;
};
// --attach also provisions the engine, in the same elevated transaction.
// Returns true when Windows needs a restart to complete the change.
bool setupEngine(const fs::path& folder, const UninstallOptions* removal, const std::wstring& playback = {});
}
