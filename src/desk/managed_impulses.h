// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <vector>

namespace desk_ir {
inline constexpr std::string_view prefix = "LyraDesk-BRIR-";

template<class Char>
bool guid(std::basic_string_view<Char> text)
{
    if (text.size() != 38 || text.front() != '{' || text.back() != '}') return false;
    for (size_t i = 1; i < 37; ++i) {
        const auto c = text[i];
        if (i == 9 || i == 14 || i == 19 || i == 24) {
            if (c != '-') return false;
        } else if (!(('0' <= c && c <= '9') || ('a' <= c && c <= 'f') || ('A' <= c && c <= 'F'))) {
            return false;
        }
    }
    return true;
}
} // namespace desk_ir

// Take the snapshot before restoring config.txt. Never follow an Include or
// interpret a general convolution path as a file that Desk owns.
inline std::vector<std::filesystem::path> managedImpulses(const std::filesystem::path& dir)
{
    std::vector<std::filesystem::path> paths;
    std::ifstream file(dir / L"config.txt");
    std::string line;
    if (!std::getline(file, line) || line != "# Lyra Desk live routing v1") return paths;
    constexpr std::string_view command = "Convolution: ";
    while (std::getline(file, line)) {
        std::string_view name(line);
        if (name.substr(0, command.size()) != command) continue;
        name.remove_prefix(command.size());
        constexpr auto start = desk_ir::prefix.size();
        if (name.size() == start + 38 + 4 && name.substr(0, start) == desk_ir::prefix &&
            desk_ir::guid(name.substr(start, 38)) && name.substr(start + 38) == ".wav")
            paths.push_back(dir / name);
    }
    return paths;
}
