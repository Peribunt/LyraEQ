// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <array>
#include <cmath>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

inline constexpr int LYRA_SPECTRUM_BANDS = 32;
inline float spectrumBandHz(int index)
{
    return 20.f*std::pow(1000.f,(index+.5f)/LYRA_SPECTRUM_BANDS);
}

enum class VbRole { Other, CableInput, CableOutput, Cable16, AuxInput, Virtual };

struct Endpoint {
    std::wstring id, guid, name;
    int rate = 0, channels = 0;
    bool normal = false, attached = false, frontLR = true, effectsOff = false;
    bool needsNameUpdate = false, needsCableRepair = false;
    VbRole vb = VbRole::Other; // Only Other is a candidate for physical output.
    bool physical() const { return vb==VbRole::Other; }
    bool supportsRoom() const { return frontLR && channels>=2 && rate>=8000 && rate<=192000; }
};

// Active endpoints, with the Windows default first in each list.
struct Endpoints { std::vector<Endpoint> playback, inputs; };
Endpoints scanEndpoints();

// The caller has initialized COM. Query only the current user's active Windows
// default, without opening a stream or falling back to another playback device.
Endpoint defaultPlayback();
int installedPlaybackIndex(const std::vector<Endpoint>& playback, std::wstring_view guid);
bool acceptInstalledPlayback(std::vector<std::wstring>& selected, const Endpoint& target);

// VB-CABLE setup can promote its new endpoints for every Windows role.
class AudioDefaults {
    std::wstring ids[2][3];
public:
    bool capture();
    bool restoreAfterCableInstall(const Endpoints& active) const;
};

namespace lyra::detail {
VbRole vbRole(bool capture, std::wstring_view adapter, std::wstring_view description,
              std::wstring_view friendly, std::wstring_view pin = {});
bool legacyLyra(std::wstring_view instance, std::wstring_view product);
}

class InputMonitor {
public:
    InputMonitor();
    ~InputMonitor();
    void start(const Endpoint& input, const Endpoint& output, bool rawOutput = false);
    void stop();
    std::wstring poll();
    bool running() const;
    static constexpr float defaultGainDb = -12.f;
    float gainDb() const { return gain; }
    void setGainDb(float db);
    const std::wstring& source() const { return inputId; }
    const std::wstring& destination() const { return outputId; }
    bool rawOutput() const { return raw; }
private:
    struct Stream;
    std::unique_ptr<Stream> stream;
    std::wstring inputId, outputId;
    float gain = defaultGainDb;
    bool raw = false;
};

// UI thread. Levels and peak holds are linear (1 = 0 dBFS).
class Meter {
public:
    Meter();
    ~Meter();
    void monitor(const Endpoint* endpoint);
    void tick();
    void reset();

    float left = 0, right = 0, holdL = 0, holdR = 0;
    std::array<float,LYRA_SPECTRUM_BANDS> spectrum{};
    bool clipL = false, clipR = false, tap = false, available = false;
    std::wstring status = L"No output";

private:
    struct State;
    std::unique_ptr<State> state;
};
