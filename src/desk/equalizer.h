// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <string>
#include <vector>

#include "filters/BiQuad.h"

struct Shape {
    const wchar_t* label;
    const char* code;
    BiQuad::Type type;
    bool gain;
};
inline constexpr Shape shapes[] = {
    {L"Bell", "PK", BiQuad::PEAKING, true},
    {L"Low shelf", "LSC", BiQuad::LOW_SHELF, true},
    {L"High shelf", "HSC", BiQuad::HIGH_SHELF, true},
    {L"Low cut", "HPQ", BiQuad::HIGH_PASS, false},
    {L"High cut", "LPQ", BiQuad::LOW_PASS, false},
    {L"Notch", "NO", BiQuad::NOTCH, false},
    {L"Band pass", "BP", BiQuad::BAND_PASS, false},
    {L"All pass", "AP", BiQuad::ALL_PASS, false},
};

struct Band {
    float hz, db, q;
    int shape = 0;
    bool on = true;
    std::string channel{};
    float gain() const { return shapes[shape].gain ? db : 0; }
};

inline constexpr const wchar_t* presets[] = {
    L"Contour", L"Warmth", L"Presence", L"Bass lift", L"Flat",
    L"Bass Boost", L"Vocal Presence", L"Loudness", L"Large Room EQ"
};

std::filesystem::path savePreset(const std::filesystem::path& folder, const wchar_t* prefix,
                                 const wchar_t* extension, const std::string& text);

struct GraphicNode { float hz, db; };

struct Equalizer {
    std::vector<Band> bands;
    int selected = 0;
    float output = 0;
    std::wstring name;
    bool clamped = false;
    std::string qMode = "constant";
    float effectiveQ(const Band& b) const {
        const float magnitude = std::abs(b.gain());
        if (magnitude<.001f || qMode=="constant" || (qMode=="asymmetric" && b.db>0)) return b.q;
        return std::clamp(b.q*std::max(.25f,magnitude/(qMode=="proportional"?6.f:3.f)),.01f,100.f);
    }
    int range = 12;
    bool edited = false;

    static Equalizer preset(int index);
    Band* current() { return bands.empty() ? nullptr : &bands[selected]; }
    void limit(float maxHz);
    std::vector<GraphicNode> graphicNodes() const;
    std::string config() const;
    std::string presetText() const;
    static Equalizer parse(const std::string& text);
    static Equalizer load(const std::filesystem::path& path);
    std::filesystem::path save(const std::filesystem::path& folder) const;
};

inline float normalized(float value, float lo, float hi) { return std::log(value / lo) / std::log(hi / lo); }
inline float logarithmic(float t, float lo, float hi) { return lo * std::pow(hi / lo, t); }
