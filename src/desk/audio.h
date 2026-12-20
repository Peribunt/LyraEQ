// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "lyra_engine.h"
#include "endpoints.h"
#include <memory>

struct Equalizer;

struct SoundRoom : LyraRoom {
    LyraAim3D aim{{162,-162},{},{}};
    bool original = false;
    float originalDb = -6;
    float preampDb = 0;
    bool bypassEq = false;
};

// The audio service owns the running DSP. Desk publishes changes off the UI
// thread and meters one output without replaying its samples.
class Audio : public Meter {
public:
    Audio();
    ~Audio();
    void apply(const Equalizer& eq, bool bypass, const SoundRoom* room,
               const std::wstring& mediaGuid = {}, const Equalizer* mediaEq = nullptr,
               const SoundRoom* mediaRoom = nullptr, bool musicCorrection = true, bool mediaCorrection = true);
    void setOutputs(std::vector<std::wstring> guids);
    void scan();
    void watch(int index);
    void select(int index);
    void disconnect();
    void setup(int index,bool attach);
    void setupInput(const std::wstring& guid,bool attach);
    void updateRoomDriver();
    void reloadCorrection();
    bool noSync = false;
    bool needsRoomUpdate = false;
    bool tick(bool trackBeats);
    bool chosen(const Endpoint& output) const;
    bool installing() const;
    bool updating() const;
    const Endpoint* current() const { return monitored>=0 ? &devices[monitored] : nullptr; }
    std::vector<Endpoint> devices, inputs;
    InputMonitor monitorInput;
    unsigned inputRevision = 0;
    bool canListen() const;
    std::vector<std::wstring> selected;
    int monitored = -1, rate = 48000;
    bool connected = false;
    std::wstring message, failure;
private:
    struct State;
    void runHelper(const std::wstring& args);
    std::unique_ptr<State> state;
};
