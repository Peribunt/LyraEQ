// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>

namespace correction_probe {
using Paths = std::unordered_set<std::wstring>;
using Sources = std::unordered_map<std::wstring, std::wstring>;

// Absence is evidence only within a complete listing. Unknown sources stay
// selectable, as do measurements with a local curve, independent of the web.
struct Availability {
    std::unordered_map<std::wstring, std::optional<Paths>> headphones;
    Paths api, compact, archives, cached;
    bool demo = true;

    bool headphone(const std::wstring& id) const;
    bool speaker(const std::wstring& name, const std::wstring& measurement, bool measuredByAsr) const;
};

Sources headphoneSources(std::wstring_view listing);
std::optional<Paths> headphoneFolders(std::wstring_view listing);
Paths mirrorFiles(std::wstring_view listing, std::wstring_view suffix);
Availability check(const std::filesystem::path& data, bool speaker);
} // namespace correction_probe
