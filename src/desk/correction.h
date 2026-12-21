// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <memory>

struct CorrectionState;
struct Correction {
    static constexpr auto libraryFile = L"desk-corrections.json";
    Correction();
    ~Correction();
    void start();
    std::unique_ptr<CorrectionState> state;
};
