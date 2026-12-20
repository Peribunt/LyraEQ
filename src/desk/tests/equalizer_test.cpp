// SPDX-License-Identifier: GPL-2.0-or-later
// Standalone: compile with ../equalizer.cpp, C++17, NOMINMAX and the EqualizerAPO include path.
#include "../equalizer.h"
#include <cassert>
#include <stdexcept>

int main()
{
    auto eq = Equalizer::parse(
        "\xef\xbb\xbfPreamp: -3,5 dB\r\nPreamp: -1\nDevice: all\nInclude: external.txt\n"
        "Channel: L\nFilter 1: OFF NO Fc 100 Hz Q 8\nChannel: R\n"
        "Filter 2: ON AP Fc 1.234 Hz BW Oct 1\nVSTPlugin: ignored.dll\n");
    assert(eq.output == -4.5f && eq.bands.size() == 2);
    assert(!eq.bands[0].on && eq.bands[0].channel == "L");
    assert(eq.bands[1].hz == 1234 && std::abs(eq.bands[1].q - std::sqrt(2.f)) < .0001f);
    const auto live = eq.config();
    assert(live.find("Channel: R\nFilter 1: ON AP Fc 1234 Hz Q ") == 0);
    assert(live.find("Channel: all\n") != std::string::npos);
    for (const char* command : {"Device", "Include", "VSTPlugin", "Preamp", "OFF", "Channel: L"})
        assert(live.find(command) == std::string::npos);

    // Three-decimal Fc values must survive the APO thousands-separator convention.
    eq.bands[1].hz = 123.456f;
    assert(Equalizer::parse(eq.config()).bands[0].hz == eq.bands[1].hz);
    eq.range = 48;
    eq.clamped = true;
    eq.bands[1].db = 3;
    eq.bands.push_back({123.456f, 4, 1});
    const auto restored = Equalizer::parse(eq.presetText());
    assert(restored.clamped && restored.range == 48 && restored.output == -4.5f);
    assert(restored.bands.size() == 3 && !restored.bands[0].on && restored.bands[0].channel == "L");
    assert(restored.bands[1].channel == "R" && restored.bands[1].shape == eq.bands[1].shape);
    const auto merged = restored.graphicNodes();
    assert(merged.size()==3 && merged[1].hz==123.456f && merged[1].db==7);
    assert(restored.config()==eq.config());

    const auto graphic = Equalizer::parse("GraphicEQ: 1000 6; 100 5; 100 2\n");
    assert(graphic.clamped && graphic.bands.size() == 2);
    const auto points = graphic.graphicNodes();
    assert(points.size()==4 && points.front().db==0 && points.back().db==0);
    assert(points[1].hz==100 && points[1].db==2 && points[2].hz==1000 && points[2].db==6);
    auto edges = Equalizer::parse("GraphicEQ: 1 5; 500 -2; 20000 6");
    edges.bands[1].on = false;
    assert(edges.config()=="GraphicEQ: 1 5; 20000 6\n");
    for (auto& b : edges.bands) b.on = false;
    assert(edges.graphicNodes().empty() && edges.config().empty());
    assert(graphic.config() == "GraphicEQ: 1 0; 100 2; 1000 6; 20000 0\n");
    eq.qMode = "asymmetric";
    const auto asymmetric = Equalizer::parse(eq.presetText());
    assert(asymmetric.effectiveQ({80,-6,2})==4 && asymmetric.effectiveQ({80,6,2})==2);
    Equalizer modes;
    modes.bands = {{1,-3.125f,3},{300,6,2,0,false}};
    modes.qMode = "asymmetric";
    assert(modes.config().find("Fc 1 Hz Gain -3.125 dB Q 3.125")!=std::string::npos);
    modes.qMode = "proportional";
    const auto exported = modes.presetText();
    assert(exported.find("\nFilter 1: ON PK Fc 1 Hz Gain -3.125 dB Q 1.5625")!=std::string::npos);
    const auto reopened = Equalizer::parse(exported);
    assert(reopened.bands.size()==2 && !reopened.bands[1].on && reopened.bands[0].q==3);
    assert(reopened.config()==modes.config());

    const auto peace = Equalizer::parse(
        "[General]\nPreAmp=-2,5\n[Frequencies2]\nFrequency3=360\nFrequency7=440\n"
        "[Gains2]\nGain3=99\n[Qualities2]\nQuality3=0\n[Filters2]\nFilter3=5\n[Disabled2]\nDisabled7=yes\n");
    assert(peace.output == -2.5f && peace.bands.size() == 2 && !peace.bands[1].on);
    assert(peace.bands[0].db == 60 && peace.bands[0].q == .01f);
    assert(shapes[peace.bands[0].shape].type == BiQuad::HIGH_SHELF);
    assert(Equalizer::parse("Preamp: 99 dB\nFilter: ON PK Fc 100 Hz Gain 3 dB Q 1\n").output == 30.f);
    assert(Equalizer::parse("Preamp: -99 dB\nFilter: ON PK Fc 100 Hz Gain 3 dB Q 1\n").output == -30.f);
    assert(Equalizer::parse("[General]\nPreAmp=99\n[Frequencies2]\nFrequency3=360\n").output == 30.f);

    bool rejected = false;
    try { Equalizer::parse("Channel: L `expression`\nFilter: ON PK Fc 120 Hz Gain 3 dB Q 1\n"); }
    catch (const std::runtime_error&) { rejected = true; }
    assert(rejected);
}
