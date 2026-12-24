// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include "hearing.h"
#include "equalizer.h"
#include <memory>
#include <string>

namespace hearing {
namespace detail {
using Stimuli = std::array<std::vector<float>,frequencies.size()>;
bool prepare(Stimuli& stimuli,const Equalizer& headphones);
}

class Playback {
public:
    Playback();
    ~Playback();
    void reference(const std::wstring& endpointId, Equalizer headphones);
    void playBand(const std::wstring& endpointId, int band, int ear);
    void setLevel(int db);
    bool running() const;
    void stop();
    bool busy() const { return stream != nullptr; }
    std::wstring poll();
private:
    void start(const std::wstring& endpointId, int band, int ear, Equalizer headphones);
    detail::Stimuli stimuli;
    struct Stream;
    std::unique_ptr<Stream> stream;
};

namespace detail {
constexpr int burstRate = 48000;
constexpr int burstFrames = burstRate*650/1000;
struct BandLoop {
    int position = 0, level = silenceDb;
    float gain = 0;
    void write(float* dst,const float* burst,int frames,int ear,int db);
};
}
}
