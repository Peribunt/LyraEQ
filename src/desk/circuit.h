// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <filesystem>
#include <string>
#include <vector>
#include "LyraEQBackend.h"

struct Endpoint;
struct SoundRoom;
struct Equalizer;

// One serialized Studio publisher per live connection. Desk owns only the
// device scope and backup; the original backend owns EQ and room processing.
class Circuit {
public:
    Circuit() = default;
    Circuit(const Circuit&) = delete;
    Circuit& operator=(const Circuit&) = delete;
    ~Circuit();
    std::string build(const std::filesystem::path& data, const std::vector<Endpoint>& selected,
                      const Equalizer& eq, bool bypass, const SoundRoom* room);
    void reloadCorrection(const std::filesystem::path& data);
    void disconnect() noexcept;
private:
    LyraStudio* studio = nullptr;
};
