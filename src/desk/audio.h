// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "room_geometry.h"
#include <array>
#include "endpoints.h"
#include <memory>

struct Equalizer;
struct Effects;

inline constexpr int LYRA_MAX_REFLECTION_FILTERS = 6;
struct ReflectionFilter {
    float hz = 2000;
    float q = 1;
    float rate = 70;
    bool on = true;
    int shape = 0;
};

struct SoundRoom : LyraRoom {
    LyraAim3D aim{{162,-162},{},{}};
    bool original = false;
    float originalDb = -6;
    float preampDb = 0;
    bool bypassEq = false;
    float preDelayMs = 0;
    float earlyGainDb = 0;
    float tailGainDb = 0;
    float clarity = 0;
    float hfDampingDb = 0;
    float tailDecayScale = 1;
    float wetWidth = 1;
    float bassMonoHz = 0;
    float duckingDb = 0;
    float presenceDuckDb = 0;
    float binauralAmount = 1;
    bool limiter = false;
    std::array<ReflectionFilter,LYRA_MAX_REFLECTION_FILTERS> reflectionFilters{};
    int reflectionFilterCount = 0;
    int reflectionSelected = 0;
    std::array<bool,LYRA_MAX_SPEAKERS> autoGain{};

    void copySource(int dest,const SoundRoom& from,int src)
    {
        speakers[dest] = from.speakers[src];
        autoGain[dest] = from.autoGain[src];
        aim.degrees[dest] = from.aim.degrees[src];
        aim.pitch_deg[dest] = from.aim.pitch_deg[src];
        aim.width_deg[dest] = from.aim.width_deg[src];
    }
    float distance(int i) const
    {
        const auto& s = speakers[i];
        return std::hypot(s.x-listener_x,s.y-listener_y,s.z-float(acoustics::earHeight));
    }
    float speakerGain(int i) const
    {
        const float trim = speakers[i].gain_db;
        if (!autoGain[i]) return trim;
        // Invert head-centre spreading, not the difference between the ears.
        return std::clamp(trim-20.f*float(std::log10(acoustics::directGain(distance(i)))),-24.f,24.f);
    }
    // The live and analysis publishers accept a level per source. Apply the
    // beam at the listener after distance compensation, without changing trim.
    float listenerGain(int i) const
    {
        const float gain = speakerGain(i);
        if (!aim.width_deg[i] || woofer(i)) return gain;
        const auto& s = speakers[i];
        const double pressure = acoustics::Beam(aim,i).gain(listener_x-s.x,listener_y-s.y,
            float(acoustics::earHeight)-s.z,distance(i));
        return std::max(-24.f,gain+20.f*float(std::log10(pressure)));
    }
    bool allAutoGain() const
    {
        return std::all_of(autoGain.begin(),autoGain.begin()+speakerCount,[](bool on){ return on; });
    }
};

// The audio service owns the running DSP. Desk publishes changes off the UI
// thread and meters one output without replaying its samples.
class Audio : public Meter {
public:
    Audio();
    ~Audio();
    void apply(const Equalizer& eq, bool bypass, const SoundRoom* room, const Effects& effects);
    void setOutputs(std::vector<std::wstring> guids, bool appRouting = false);
    void scan();
    void watch(int index);
    void select(int index);
    void disconnect();
    void setup(int index,bool attach);
    void setupRouting(const Endpoint& music,const Endpoint& output);
    unsigned setupExit = 0;
    void setupInput(const std::wstring& guid,bool attach);
    void updateRoomDriver();
    void reloadCorrection();
    bool noSync = false;
    bool needsRoomUpdate = false;
    bool tick();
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
