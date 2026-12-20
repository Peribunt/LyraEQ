// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <memory>

struct RoomAnalysis {
    RoomAnalysis();
    ~RoomAnalysis();
    struct State;
    std::unique_ptr<State> state;
};
