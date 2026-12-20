// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <future>
#include <memory>
#include <string>
#include <vector>

namespace webcam {
struct Device {
    std::wstring id, name;
};

// Call from an MTA. Positions match the tracker's Media Foundation indices.
std::vector<Device> enumerate();

struct Frame {
    unsigned width = 0, height = 0, stride = 0;
    std::vector<unsigned char> pixels; // Top-down BGRA, ignore alpha. Stride is in bytes.
};

class Preview {
public:
    Preview();
    ~Preview();
    Preview(const Preview&) = delete;
    Preview& operator=(const Preview&) = delete;

    void start(const std::wstring& id);
    std::shared_future<void> stop();
    bool idle() const;
    // Consumes the most recent frame; null until a new one arrives.
    std::shared_ptr<const Frame> latest() const;
    std::wstring error() const;

private:
    struct State;
    std::shared_ptr<State> state;
    std::shared_future<void> worker;
};
}
