// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <vector>
#include "LyraEQBackend.h"
#include "effects.h"

struct Endpoint;
struct SoundRoom;
struct Equalizer;
Equalizer readHeadphoneCorrection(const std::filesystem::path& data);

// One Studio publisher per active room. The two snapshots must stay mapped
// independently, even while Desk is updating only one of them.
class Circuit {
public:
    Circuit() = default;
    Circuit(const Circuit&) = delete;
    Circuit& operator=(const Circuit&) = delete;
    ~Circuit();
    std::string build(const std::filesystem::path& data, const std::vector<Endpoint>& selected,
                      const Equalizer& eq, bool bypass, const SoundRoom* room,
                      const std::wstring& mediaGuid = {}, const Equalizer* mediaEq = nullptr,
                      const SoundRoom* mediaRoom = nullptr, bool musicCorrection = true, bool mediaCorrection = true,
                      const Effects& effects = {});
    std::string buildRouted(const std::filesystem::path& data, const Endpoint& music, const Endpoint& output,
                            const Equalizer& eq, bool bypass, const SoundRoom* room, bool correctionEnabled,
                            const Effects& effects = {});
    void reloadCorrection(const std::filesystem::path& data);
    void disconnect() noexcept;
private:
    LyraStudio* music = nullptr;
    LyraStudio* media = nullptr;
    std::optional<std::string> correction;
    std::map<std::wstring,std::string> hearingFilters;
    const std::string& correctionFor(const std::filesystem::path& data,const Endpoint& output);
};
