// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <memory>
#include <string>
#include <vector>

struct Endpoint {
    std::wstring id, guid, name;
    int rate = 0, channels = 0;
    bool normal = false, attached = false, frontLR = true, effectsOff = false;
    bool supportsRoom() const { return frontLR && channels>=2 && rate>=8000 && rate<=192000; }
};

// Active render endpoints, with the Windows default first.
std::vector<Endpoint> outputs();

// UI thread. Levels and peak holds are linear (1 = 0 dBFS).
class Meter {
public:
    Meter();
    ~Meter();
    void monitor(const Endpoint* endpoint);
    void tick();
    void reset();

    float left = 0, right = 0, holdL = 0, holdR = 0;
    float freshL = 0, freshR = 0;
    bool clipL = false, clipR = false, tap = false, available = false;
    std::wstring status = L"No output";

private:
    struct State;
    std::unique_ptr<State> state;
};
