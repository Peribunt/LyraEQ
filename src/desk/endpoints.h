// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include "beats.h"
#include <memory>
#include <string>
#include <vector>

struct Endpoint {
    std::wstring id, guid, name;
    int rate = 0, channels = 0;
    bool normal = false, attached = false, frontLR = true, effectsOff = false;
    bool supportsRoom() const { return frontLR && channels>=2 && rate>=8000 && rate<=192000; }
};

// Active endpoints, with the Windows default first in each list.
struct Endpoints { std::vector<Endpoint> playback, inputs; };
Endpoints scanEndpoints();

class InputMonitor {
public:
    InputMonitor();
    ~InputMonitor();
    void start(const Endpoint& input, const Endpoint& output);
    void stop();
    std::wstring poll();
    static constexpr float defaultGainDb = -12.f;
    float gainDb() const { return gain; }
    void setGainDb(float db);
    const std::wstring& source() const { return inputId; }
    const std::wstring& destination() const { return outputId; }
private:
    struct Stream;
    std::unique_ptr<Stream> stream;
    std::wstring inputId, outputId;
    float gain = defaultGainDb;
};

// UI thread. Levels and peak holds are linear (1 = 0 dBFS).
class Meter {
public:
    Meter();
    ~Meter();
    void monitor(const Endpoint* endpoint);
    void tick(bool trackBeats);
    void reset();

    float left = 0, right = 0, holdL = 0, holdR = 0;
    Levels levels;
    bool clipL = false, clipR = false, tap = false, available = false;
    std::wstring status = L"No output";

private:
    struct State;
    std::unique_ptr<State> state;
};
