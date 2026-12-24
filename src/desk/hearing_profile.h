// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "hearing.h"
#include <filesystem>
#include <optional>
#include <string>

struct Endpoint;

namespace hearing {
struct Profile {
    Thresholds thresholds;
    bool enabled;
};

bool supported(const Endpoint& output);
std::optional<Profile> load(const std::filesystem::path& data,const Endpoint& output);
void save(const std::filesystem::path& data,const Endpoint& output,const std::optional<Profile>& profile);
std::string filters(const Gains& gains);
}
