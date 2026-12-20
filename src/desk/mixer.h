// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

struct Endpoint;
enum class Profile { Music, Media };

struct MixerApp {
    std::wstring key, name;
    Profile profile = Profile::Media;
    bool manual = false, muted = false, active = false, routable = false, adjustable = false;
    float volume = 1;
    std::wstring status;
};

namespace mixer {
Profile automatic(std::wstring_view executable, std::wstring_view packageFamily = {});

// Uninstall after Desk exits. Caller initializes a WinRT MTA. False means
// Windows still needs manual attention (e.g. the app has no active session).
bool restoreOutputs(const std::filesystem::path& data);

// Only overrides go on disk. A reset always re-evaluates the current allowlist.
class Rules {
public:
    bool load(const std::filesystem::path& data, bool preview);
    std::optional<Profile> find(const std::wstring& key) const;
    bool assign(const std::wstring& key, std::optional<Profile> profile);
private:
    std::filesystem::path file;
    std::map<std::wstring, Profile> choices;
    bool readable = false;
};
}

// UI thread. Indices are stable until tick. The MTA keeps listening while split
// routing is active, even with the panel closed. Closing Desk leaves routes in
// force. Pass two empty IDs to restore owned choices (including on later session
// creation); a missing member of a configured pair just suspends routing.
class AppMixer {
public:
    AppMixer();
    ~AppMixer();
    void load(const std::filesystem::path& data, bool preview);
    bool tick(const std::vector<Endpoint>& devices, const std::wstring& musicId,
              const std::wstring& mediaId, bool visible);
    bool assign(int index, std::optional<Profile> profile);
    bool volume(int index, float linear);
    bool mute(int index);

    std::vector<MixerApp> apps;
    std::wstring error;
private:
    struct State;
    std::unique_ptr<State> state;
    bool change(int index, std::optional<Profile> profile, std::optional<float> linear, bool toggle);
};
