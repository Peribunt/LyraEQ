// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <filesystem>
#include <future>
#include <string>
#include <string_view>

namespace releases {
inline constexpr wchar_t version[] = L"1.1.0b";

struct Release {
    std::wstring tag;
    std::string digest;
    unsigned bytes = 0;
};
struct Result {
    Release available;
    std::wstring message;
};

Release parse(std::wstring_view metadata, std::wstring_view current);
bool verified(const std::filesystem::path& file, const Release& release);
std::future<Result> check();
std::future<Result> install(Release release, bool installed);
}
