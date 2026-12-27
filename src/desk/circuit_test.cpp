// SPDX-License-Identifier: GPL-2.0-or-later
#include "audio.h"
#include "circuit.h"
#include "equalizer.h"
#include "hearing_profile.h"
#include "filters/DynamicConvolutionFilterFactory.h"
#include "filters/ReflectionDiffuser.h"
#include "room_materials.h"
#include "room_presets.h"
#include <algorithm>
#include <array>
#include "endpoints.h"
#include "managed_impulses.h"
#include "live_config.h"

#include <windows.h>
#include <objbase.h>
#include <roapi.h>
#include <cmath>
#include <cstdio>
#include <memory>
#include <stdexcept>

namespace fs = std::filesystem;

namespace {
void require(bool ok, const char* message)
{
    if (!ok) throw std::runtime_error(message);
}

struct Folder {
    fs::path path;
    Folder()
    {
        GUID id;
        wchar_t text[39];
        require(SUCCEEDED(CoCreateGuid(&id)) && StringFromGUID2(id, text, 39), "Cannot name test directory");
        path = fs::temp_directory_path() / (std::wstring(L"Lyra \u03a9 ") + text);
        require(fs::create_directory(path), "Cannot create test directory");
    }
    ~Folder() { std::error_code ec; fs::remove_all(path, ec); }
};

// Exercise the actual filter linked into the packaged APO. A valid config
// and a populated map alone do not mean that Room processes any audio.
auto roomFilter(const std::string& config)
{
    const auto pos = config.find("DynamicConvolution: ");
    const auto line = config.substr(pos,config.find('\r',pos)-pos);
    std::wstring command(line.begin(),line.begin()+line.find(':'));
    std::wstring parameters(line.begin()+command.size()+2,line.end());
    DynamicConvolutionFilterFactory factory;
    auto filters = factory.createFilter(L"",command,parameters);
    require(filters.size()==1,"Driver ignored the live room command");
    auto cleanup = [](IFilter* f){ f->~IFilter(); MemoryHelper::free(f); };
    return std::unique_ptr<IFilter,decltype(cleanup)>(filters.front(),cleanup);
}

int arrival(IFilter& filter)
{
    constexpr int block = 256;
    std::array<float,block> left{},right{};
    float* channels[]{left.data(),right.data()};
    double energy = 0;
    int first = -1;
    for (int i=-120;i<16;++i) {
        left.fill(0);
        right.fill(0);
        if (!i) left[0] = .25f;
        filter.process(channels,channels,block);
        if (i<0) continue;
        for (int k=0;k<block;++k) {
            if (first<0 && std::abs(right[k])>.0001f) first = i*block+k;
            energy += right[k]*right[k];
        }
    }
    require(std::isfinite(energy) && energy>1e-7 && first>0,"Left impulse never reached the opposite ear");
    return first;
}

void checkRoomAudio(const std::string& config, Circuit& circuit, const fs::path& data,
                    const Endpoint& output, const Equalizer& eq, SoundRoom room)
{
    auto filter = roomFilter(config);
    filter->initialize(48000,256,{L"L",L"R"});
    const int initial = arrival(*filter);
    room.listener_x = 6;
    circuit.build(data,{output},eq,false,&room);
    require(arrival(*filter)>initial+150,"Moving the listener did not change the live acoustic delay");
}

std::string playback(const std::string& config,const Endpoint& output)
{
    const std::string id(output.guid.begin(),output.guid.end());
    std::string chain;
    for (auto pos=config.find("Device: ");pos!=std::string::npos;) {
        const auto end = config.find("\r\n",pos);
        const auto devices = config.substr(pos+8,end-pos-8);
        const auto next = config.find("Device: ",end);
        if (devices=="all" || devices.find(id)!=std::string::npos)
            chain.append(config,end+2,next-end-2);
        pos = next;
    }
    return chain;
}

bool once(const std::string& text,const char* token)
{
    const auto pos = text.find(token);
    return pos!=std::string::npos && text.rfind(token)==pos;
}

void checkRouted(Circuit& circuit,const fs::path& dir,const Endpoint& cable,const Endpoint& output,
                 const Equalizer& eq,SoundRoom room)
{
    room.original = true;
    room.originalDb = -7.5f;
    room.bypassEq = true;
    const auto routed = [&](const SoundRoom* active,bool correction = true) {
        return circuit.buildRouted(dir,cable,output,eq,false,active,correction);
    };
    require(circuit.buildRouted(dir,cable,output,eq,true,&room,true).empty(),"Routed bypass leaked filters");
    const auto config = routed(&room);
    const auto music = playback(config,cable), physical = playback(config,output);
    const auto none = std::string::npos;
    require(once(music,"DynamicConvolution:") && music.find("LyraEQRoom\r\n")!=none &&
            music.find("Copy: LROOM=L RROOM=R")!=none && music.find("Channel: LROOM RROOM")!=none &&
            music.find("Fc 1300 Hz")!=none && music.find("Copy: L=LROOM+")!=none &&
            music.find("Fc 1300 Hz")<music.find("Delay: ") &&
            music.find("Preamp: -11")>music.find("Copy: L=LROOM+") &&
            once(music,"Headphone correction"),
            "Routed bypass must keep Room wet un-EQed and equalize, delay and correct the dry channels");
    require(once(physical,"Preamp: -6") && once(physical,"Fc 1300 Hz") && once(physical,"Preamp: -11") &&
            physical.find("Fc 1300 Hz")<physical.find("Preamp: -11") && physical.find("DynamicConvolution:")==none,
            "Shared output must apply EQ then correction exactly once");
    const auto physicalDevice = config.find("Device: "+std::string(output.guid.begin(),output.guid.end()));
    const auto premix = config.find("Stage: pre-mix\r\n");
    require(premix!=none && physicalDevice!=none && premix<physicalDevice,
            "Routed bypass did not move Media processing to the pre-mix stage");
    const auto normal = circuit.build(dir,{output},eq,false,nullptr);
    require(physical==playback(normal,output) && routed(nullptr)==normal,
            "Disabling Room changed shared EQ or left processing on Music");
    room.bypassEq = false;
    const auto shared = routed(&room);
    const auto sharedMusic = playback(shared,cable);
    require(sharedMusic.find("LyraEQRoom -7.5\r\n")!=none &&
            sharedMusic.find("Preamp:")==none && sharedMusic.find("Fc 1300 Hz")==none &&
            sharedMusic.find("Copy:")==none && sharedMusic.find("Headphone correction")==none &&
            shared!=config,
            "Disabling room EQ bypass changed the shared routed Music path");
    auto filter = roomFilter(music);
    filter->initialize(48000,256,{L"L",L"R"});
    const auto initial = arrival(*filter);
    room.listener_x = 6;
    const auto uncorrected = routed(&room,false);
    require(playback(uncorrected,cable)==sharedMusic && arrival(*filter)>initial+150,
            "Routed Room did not follow the live Music mapping");
    require(playback(uncorrected,output)==playback(circuit.build(dir,{output},eq,false,nullptr,{},nullptr,nullptr,false),output),
            "Disabling correction changed shared EQ or retained correction");
    room.original = false;
    room.bypassEq = true;
    room.mix = .5f;
    const auto mix = routed(&room);
    float trim;
    std::ifstream params(dir/L"LyraEQ"/L"room-params-v2.bin",std::ios::binary);
    require(params.seekg(12).read(reinterpret_cast<char*>(&trim),sizeof trim) &&
            std::abs(trim-room.preampDb+6.0206f)<.001f &&
            playback(mix,cable).find("DynamicConvolution: LyraEQRoom\r\n")!=none &&
            playback(mix,cable).find("Copy: L=LROOM+0.500000*L R=RROOM+0.500000*R")!=none &&
            playback(mix,output)==physical,
            "Routed crossfade lost Room trim, dry gain or shared EQ");
    room.mix = 0;
    require(routed(&room)==normal,"Zero Room mix did not leave only the shared output chain");
    room.original = false;
    room.bypassEq = true;
    room.mix = 1;
    const auto wetOnly = routed(&room);
    const auto wetMusic = playback(wetOnly,cable);
    require(wetMusic.find("DynamicConvolution:")!=none && wetMusic.find("Fc 1300 Hz")==none &&
            wetMusic.find("Copy:")==none && once(wetMusic,"Headphone correction") &&
            playback(wetOnly,output)==physical,
            "Routed room-only bypass without original channels must omit main EQ");
    room.original = true;
    room.mix = 1;
    const auto noCorrection = routed(&room,false);
    require(playback(noCorrection,cable).find("Headphone correction")==none &&
            playback(noCorrection,output).find("Headphone correction")==none,
            "Disabling correction leaked into routed room bypass");
    room.listener_x = 2;
    room.listener_y = 1;
    room.speakers[0] = {2,1,1.2f,-3,1};
    room.autoGain[0] = true;
    auto publishedGain = [&] {
        routed(&room);
        float gain;
        std::ifstream file(dir/L"LyraEQ"/L"room-params-v2.bin",std::ios::binary);
        require(bool(file.seekg(64).read(reinterpret_cast<char*>(&gain),sizeof gain)),"Missing speaker gain");
        return gain;
    };
    const float close = publishedGain();
    require(std::abs(close+19.902f)<.01f,"Coincident speaker did not use the near-field limit");
    room.speakers[0].z = 2.2f;
    const float raised = publishedGain();
    require(std::abs(raised-close-6.0206f)<.001f,"Height did not compensate the doubled distance");
    room.listener_x = 4;
    require(publishedGain()>raised+6,"Moving the listener did not recompute speaker gain");
    room.autoGain[0] = false;
    require(publishedGain()==-3,"Distance compensation overwrote manual trim");
}

void checkHearing(const fs::path& dir,const Endpoint& output,const Endpoint& other,const Equalizer& eq,SoundRoom room)
{
    Circuit circuit;
    live::writeAtomic(dir/L"headphone-correction.json",
        R"({"preampDb":-11,"name":"Headphones","bands":[{"id":"1","type":"PK","frequency":600,"gain":3,"q":1,"enabled":true}]})");
    const auto curve = readHeadphoneCorrection(dir);
    require(curve.output==-11 && curve.bands.size()==1 && curve.bands[0].hz==600 && curve.bands[0].db==3,
            "Test stimulus did not load the active headphone curve");
    hearing::Profile profile{};
    profile.enabled = true;
    for (auto& ear : profile.thresholds) ear.fill(-30);
    profile.thresholds[0][0] = -60;
    profile.thresholds[1][6] = -13;
    profile.thresholds[1][1] = hearing::missing;
    hearing::save(dir,output,profile);
    const auto saved = hearing::load(dir,output);
    require(saved && saved->enabled && saved->thresholds==profile.thresholds,"Hearing results lost on reload");
    const auto config = circuit.build(dir,{output,other},eq,false,&room);
    const auto personal = playback(config,output), shared = playback(config,other);
    const auto none = std::string::npos;
    require(once(personal,"Channel: L\r\nGraphicEQ: 62 0; 125 -6; 250 0") &&
            once(personal,"Channel: R\r\nGraphicEQ: 62 0; 125 0; 250 0") &&
            once(personal,"8000 4.25; 16000 0\r\nChannel: all") &&
            once(personal,"Preamp: -11") && once(personal,"Preamp: -4.25 dB") &&
            personal.find("DynamicConvolution:")<personal.find("Preamp: -11") &&
            personal.find("Preamp: -11")<personal.find("Fc 600 Hz") &&
            personal.find("Fc 600 Hz")<personal.find("Preamp: -4.25 dB") &&
            personal.find("Preamp: -4.25 dB")<personal.find("GraphicEQ:") &&
            once(shared,"Preamp: -11") && shared.find("GraphicEQ:")==none,
            "Hearing EQ must follow model EQ only on its output with shared headroom and missing bands flat");
    require(circuit.build(dir,{output},eq,true,&room).empty(),"Bypass retained hearing EQ");
    room.bypassEq = true;
    const auto routed = circuit.buildRouted(dir,other,output,eq,false,&room,true);
    for (const auto* device : {&other,&output}) {
        const auto chain = playback(routed,*device);
        require(once(chain,"Fc 600 Hz") && once(chain,"125 -6") && chain.find("Fc 600 Hz")<chain.find("125 -6"),
                "Raw relay and physical output must each carry model then hearing EQ exactly once");
    }
    require(circuit.buildRouted(dir,other,output,eq,false,&room,false).find("GraphicEQ:")==none,
            "Routed correction switch retained hearing EQ");
    room.bypassEq = false;
    const auto normal = circuit.buildRouted(dir,other,output,eq,false,&room,true);
    require(once(normal,"125 -6") && playback(normal,other).find("GraphicEQ:")==none,
            "Shared relay applied hearing correction twice");
    live::writeAtomic(dir/L"headphone-correction.json","null");
    circuit.reloadCorrection(dir);
    const auto personalOnly = circuit.build(dir,{output},eq,false,nullptr);
    require(once(personalOnly,"8000 4.25") && personalOnly.find("Fc 600 Hz")==none,
            "Clearing the model also cleared hearing EQ or left stale headphone filters");
    live::writeAtomic(dir/L"headphone-correction.json",R"({"preampDb":-11,"bands":[]})");
    profile.enabled = false;
    hearing::save(dir,output,profile);
    circuit.reloadCorrection(dir);
    const auto off = circuit.build(dir,{output},eq,false,nullptr);
    require(off.find("GraphicEQ:")==none && once(off,"Preamp: -11"),"Turning off personal EQ did not restore model EQ");
    profile.enabled = true;
    profile.thresholds[0][0] = 60;
    hearing::save(dir,output,profile);
    require(!hearing::load(dir,output),"Invalid threshold accepted");
    hearing::save(dir,output,std::nullopt);
    require(!hearing::load(dir,output),"Removed hearing profile returned");
}

void checkProfiles(const fs::path& dir,const Endpoint& a,const Endpoint& b,const Endpoint& noFront,
                   const Equalizer& eq,SoundRoom room)
{
    const auto musicFile = dir/L"LyraEQ"/L"room-params-v2.bin";
    const auto mediaFile = dir/L"LyraEQ-Media"/L"LyraEQ"/L"room-params-v2.bin";
    const std::vector<Endpoint> selected{a,b,noFront};
    Circuit circuit;
    Equalizer mediaEq;
    mediaEq.output = -4;
    mediaEq.bands = {{3200,3,1}};
    room.order = 0;
    SoundRoom media = room;
    media.listener_x = 6;
    media.speakerCount = 1;
    media.material[LYRA_LEFT] = LYRA_CORK;
    media.original = true;
    media.originalDb = -8;
    media.preampDb = -5;
    live::writeAtomic(dir/L"headphone-correction.json",
        R"({"id":"one","name":"Test","source":"Local","preampDb":-11,"bands":[]})");
    const auto none = std::string::npos;
    require(circuit.build(dir,selected,eq,true,&room,b.guid,&mediaEq,&media).empty(),"Split bypass leaked filters");
    const auto fallback = circuit.build(dir,{a},eq,false,nullptr,b.guid,&mediaEq,&media);
    require(fallback==circuit.build(dir,{a},eq,false,nullptr,a.guid,nullptr,&media) &&
            fallback.find("Fc 1300 Hz")!=none && fallback.find("Fc 3200 Hz")==none,
            "Unselected or incomplete Media profile changed Music");
    const auto dry = circuit.build(dir,{noFront},eq,false,&room,noFront.guid,&mediaEq,&media);
    require(dry.find("Fc 3200 Hz")!=none && dry.find("Fc 1300 Hz")==none && dry.find("DynamicConvolution:")==none,
            "Media without front channels did not keep its own EQ");
    require(!fs::exists(musicFile) && !fs::exists(mediaFile),"EQ-only playback published a live room");

    const auto alone = circuit.build(dir,{b},eq,false,&room,b.guid,&mediaEq,&media);
    require(!fs::exists(musicFile) && fs::exists(mediaFile) && alone.find("Fc 1300 Hz")==none &&
            alone.find("Fc 3200 Hz")!=none,"Media alone activated Music");
    checkRouted(circuit,dir,a,b,eq,room);
    const auto both = [&] { return circuit.build(dir,selected,eq,false,&room,b.guid,&mediaEq,&media,true,false); };
    const auto config = both();
    const auto musicChain = playback(config,a), mediaChain = playback(config,b), plain = playback(config,noFront);
    require(once(musicChain,"Fc 1300 Hz") && once(musicChain,"DynamicConvolution: LyraEQRoom\r\n") &&
            musicChain.find("Fc 3200 Hz")==none && once(musicChain,"Preamp: -11") &&
            musicChain.find("Preamp: -11")>musicChain.find("DynamicConvolution:"),"Music received the wrong chain");
    require(once(mediaChain,"Fc 3200 Hz") && once(mediaChain,"DynamicConvolution:") &&
            mediaChain.find("LyraEQRoom -8.0 speakers=1 surfaces=")!=none && mediaChain.find(" profile=media\r\n")!=none &&
            mediaChain.find("Fc 1300 Hz")==none && mediaChain.find("Preamp: -11")==none,"Media received the wrong chain");
    require(once(plain,"Fc 1300 Hz") && once(plain,"Preamp: -11") && plain.find("DynamicConvolution:")==none,
            "Room or correction leaked across output layouts");

    // Keep both real processors alive. Geometry changes must propagate through
    // the correct mapping without changing the circuit or the other ear delay.
    auto musicFilter = roomFilter(musicChain), mediaFilter = roomFilter(mediaChain);
    musicFilter->initialize(48000,256,{L"L",L"R"});
    mediaFilter->initialize(48000,256,{L"L",L"R"});
    const auto nearMusic = arrival(*musicFilter), farMedia = arrival(*mediaFilter);
    require(farMedia>nearMusic+150,"Music and Media shared one room impulse");
    media.listener_x = room.listener_x;
    require(both()==config && arrival(*mediaFilter)<farMedia-150 && arrival(*musicFilter)==nearMusic,
            "Moving the Media listener changed Music or failed to update Media");
    room.listener_x = 6;
    require(both()==config && arrival(*musicFilter)>nearMusic+150 && arrival(*mediaFilter)<farMedia-150,
            "Moving the Music listener changed Media or failed to update Music");

    const auto swapped = circuit.build(dir,selected,eq,false,nullptr,b.guid,&mediaEq,&media,false,true);
    require(playback(swapped,a).find("Preamp: -11")==none && playback(swapped,a).find("DynamicConvolution:")==none &&
            once(playback(swapped,b),"Preamp: -11"),"Profile correction toggles were coupled");
    const auto first = circuit.buildRouted(dir,a,b,eq,false,&room,true);
    const auto second = circuit.buildRouted(dir,a,noFront,eq,false,&room,true);
    require(playback(second,b).empty() && playback(second,noFront)==playback(first,b) &&
            once(playback(second,noFront),"Preamp: -11") && playback(second,a)==playback(first,a),
            "Switching physical outputs lost the shared correction or changed the Music path");
    live::writeAtomic(dir/L"headphone-correction.json","null");
    circuit.reloadCorrection(dir);
    const auto off = circuit.buildRouted(dir,a,noFront,eq,false,&room,true);
    require(off.find("Preamp: -11")==none && once(playback(off,noFront),"Fc 1300 Hz") &&
            playback(off,a)==playback(second,a),"None must clear only the shared headphone correction");
    require(circuit.build(dir,selected,eq,false,&room,b.guid,&mediaEq,&media).find("Preamp: -11")==none,
            "Cleared correction remained active on a profile");
}

void checkSoundAdjustments(Circuit& circuit,const fs::path& data,const Endpoint& output,const Equalizer& eq)
{
    SoundRoom room{};
    lyra_room_defaults(&room);
    room.order = 1;
    room.max_time_ms = 500;
    room.mix = 1;
    room.original = false;
    room.preampDb = 0;
    room.speakerCount = 1;
    room.speakers[0] = {2,2,1.2f,0,1};
    room.listener_x = 1;
    room.listener_y = 2;
    for (int face=0;face<LYRA_SURFACES;++face) room.material[face] = LYRA_CONCRETE;
    const auto build = [&] { return circuit.build(data,{output},eq,false,&room); };
    auto earlyEnergy = [&](const std::string& config) {
        auto filter = roomFilter(config);
        filter->initialize(48000,256,{L"L",L"R"});
        std::array<float,256> left{},right{};
        float* channels[]{left.data(),right.data()};
        double energy = 0.0;
        for (int block=0;block<4;++block) {
            left.fill(0);
            right.fill(0);
            if (!block) left[0] = right[0] = .1f;
            filter->process(channels,channels,256);
            for (int i=0;i<256;++i)
                if (block*256+i >= 300) energy += left[i]*left[i] + right[i]*right[i];
        }
        return energy;
    };
    auto lateEnergy = [&](const std::string& config) {
        auto filter = roomFilter(config);
        filter->initialize(48000,256,{L"L",L"R"});
        std::array<float,256> left{},right{};
        float* channels[]{left.data(),right.data()};
        double energy = 0.0;
        for (int block=0;block<8;++block) {
            left.fill(0);
            right.fill(0);
            if (!block) left[0] = right[0] = .1f;
            filter->process(channels,channels,256);
            for (int i=0;i<256;++i)
                if (block*256+i >= 700) energy += left[i]*left[i] + right[i]*right[i];
        }
        return energy;
    };
    const double immediate = earlyEnergy(build());
    room.preDelayMs = 40;
    const double delayed = earlyEnergy(build());
    require(delayed < immediate*.7, "Pre-delay did not move reflections behind the direct sound");
    room.preDelayMs = 0;
    const double unfiltered = earlyEnergy(build());
    room.reflectionFilters[0] = {1000,0.5f,0,true,0};
    room.reflectionFilterCount = 1;
    const double filtered = earlyEnergy(build());
    require(filtered < unfiltered*.9, "Reflection-rate filter did not attenuate wet reflections");
    room.reflectionFilters[0] = {200,1.f,100,true,4};
    const double lowPass = earlyEnergy(build());
    require(lowPass < unfiltered*.9, "Reflection filter shape did not attenuate wet reflections");
    room.reflectionFilterCount = 0;
    const double unfilteredLate = lateEnergy(build());
    room.reflectionFilters[0] = {20000,1.f,0,true,1};
    room.reflectionFilters[1] = {20,1.f,0,true,2};
    room.reflectionFilterCount = 2;
    const double mutedLate = lateEnergy(build());
    require(unfilteredLate > 0.0 && mutedLate < unfilteredLate*.02,
            "Zero reflection rate shelves did not mute wet reflections and tail");
    room.reflectionFilterCount = 0;
    room.order = 0;
    room.limiter = true;
    auto limited = roomFilter(build());
    limited->initialize(48000,256,{L"L",L"R"});
    float peak = 0.0f;
    for (int block=0;block<40;++block) {
        std::array<float,256> left{},right{};
        for (int i=0;i<256;++i) {
            const float sample = 1.5f*std::sin(2.0f*3.14159265f*1000.0f*(block*256+i)/48000.0f);
            left[i] = right[i] = sample;
        }
        float* channels[]{left.data(),right.data()};
        limited->process(channels,channels,256);
        if (block >= 30)
            for (int i=0;i<256;++i) peak = std::max(peak,std::max(std::abs(left[i]),std::abs(right[i])));
    }
    require(peak < 1.05f, "Wet limiter did not bound the room output");

    SoundRoom dryRoom{};
    lyra_room_defaults(&dryRoom);
    dryRoom.order = 0;
    dryRoom.speakerCount = 1;
    dryRoom.speakers[0] = {2,2,1.2f,0,1};
    dryRoom.listener_x = 1;
    dryRoom.listener_y = 2;
    dryRoom.original = true;
    dryRoom.originalDb = 0;
    dryRoom.preampDb = -60;
    dryRoom.mix = 1;
    for (int face=0;face<LYRA_SURFACES;++face) dryRoom.material[face] = LYRA_CONCRETE;
    Equalizer flat;
    auto dryFilter = roomFilter(circuit.build(data,{output},flat,false,&dryRoom));
    dryFilter->initialize(48000,256,{L"L",L"R"});
    double inputEnergy = 0.0, outputEnergy = 0.0;
    for (int block=0;block<64;++block) {
        std::array<float,256> left{},right{};
        for (int i=0;i<256;++i) {
            const float sample = .25f*std::sin(2.0f*3.14159265f*18000.0f*(block*256+i)/48000.0f);
            left[i] = right[i] = sample;
        }
        float* channels[]{left.data(),right.data()};
        dryFilter->process(channels,channels,256);
        if (block >= 32)
            for (int i=0;i<256;++i) {
                const float expected = .25f*std::sin(2.0f*3.14159265f*18000.0f*(block*256+i)/48000.0f);
                inputEnergy += 2.0*expected*expected;
                outputEnergy += left[i]*left[i] + right[i]*right[i];
            }
    }
    require(outputEnergy > inputEnergy*.9, "Original-channel dry path lost high-frequency quality");

    auto directEnergy = [&](float amount, float hz) {
        SoundRoom room{};
        lyra_room_defaults(&room);
        room.order = 0;
        room.speakerCount = 1;
        room.speakers[0] = {2,2,1.2f,0,1};
        room.listener_x = 1;
        room.listener_y = 2;
        room.original = false;
        room.preampDb = 0;
        room.mix = 1;
        room.tailGainDb = -12;
        room.clarity = 100;
        room.max_time_ms = 20;
        room.binauralAmount = amount;
        for (int face=0;face<LYRA_SURFACES;++face) room.material[face] = LYRA_CONCRETE;
        auto filter = roomFilter(circuit.build(data,{output},flat,false,&room));
        filter->initialize(48000,256,{L"L",L"R"});
        double energy = 0.0;
        for (int block=0;block<48;++block) {
            std::array<float,256> left{},right{};
            for (int i=0;i<256;++i) {
                const float sample = .25f*std::sin(2.0f*3.14159265f*hz*(block*256+i)/48000.0f);
                left[i] = right[i] = sample;
            }
            float* channels[]{left.data(),right.data()};
            filter->process(channels,channels,256);
            if (block >= 24)
                for (int i=0;i<256;++i) energy += left[i]*left[i] + right[i]*right[i];
        }
        return energy;
    };
    const double flatLow = directEnergy(0.0f,1000.0f), flatHigh = directEnergy(0.0f,18000.0f);
    const double fullLow = directEnergy(1.0f,1000.0f), fullMid = directEnergy(1.0f,4000.0f);
    const double fullHigh = directEnergy(1.0f,18000.0f);
    require(flatHigh/flatLow > .8 && flatHigh/flatLow < 1.25,
            "Zero binaural amount did not make the direct path flat");
    require(fullHigh/fullLow < flatHigh/flatLow*.8,
            "Binaural amount did not reduce head/pinna/ear coloration");
    require(fullMid/fullLow < 1.6,
            "Binaural direct path has a cup-like 4 kHz resonance");

    // Head source mode: normal headphone channels pass through unchanged while
    // room echoes radiate from the listener's head and ignore speaker placement.
    SoundRoom headRoom{};
    lyra_room_defaults(&headRoom);
    headRoom.order = 2;
    headRoom.max_time_ms = 250;
    headRoom.sourceMode = 1;
    headRoom.speakerCount = 1;
    headRoom.speakers[0] = {0.2f,0.2f,0.3f,0,1};
    headRoom.original = false;
    headRoom.preampDb = 0;
    headRoom.mix = 1;
    headRoom.limiter = false;
    for (int face=0;face<LYRA_SURFACES;++face) headRoom.material[face] = LYRA_CONCRETE;
    auto headResponse = [&](const SoundRoom& configured) {
        auto filter = roomFilter(circuit.build(data,{output},eq,false,&configured));
        filter->initialize(48000,256,{L"L",L"R"});
        std::vector<float> left(2048,0),right(2048,0);
        for (int block=0;block<8;++block) {
            float* channels[]{left.data()+block*256,right.data()+block*256};
            if (block==0) { channels[0][0] = .25f; channels[1][0] = -.125f; }
            filter->process(channels,channels,256);
        }
        return std::pair{left,right};
    };
    auto head = headResponse(headRoom);
    require(std::abs(head.first[0]-.25f)<1e-4f && std::abs(head.second[0]+.125f)<1e-4f,
            "Head source did not pass normal headphone direct channels");
    double headEcho = 0.0;
    for (int i=128;i<2048;++i) headEcho += head.first[i]*head.first[i] + head.second[i]*head.second[i];
    require(headEcho > 1e-7, "Head source did not produce room echoes");
    SoundRoom moved = headRoom;
    moved.speakerCount = 2;
    moved.speakers[0] = {4.8f,3.8f,2.5f,0,1};
    moved.speakers[1] = {0.1f,0.1f,0.1f,0,1};
    auto movedHead = headResponse(moved);
    for (int i=0;i<2048;++i)
        require(std::abs(movedHead.first[i]-head.first[i])<1e-6f &&
                std::abs(movedHead.second[i]-head.second[i])<1e-6f,
                "Head source still depended on speaker placement");
}

// Keep one processor running: a listener move must update the existing map,
// not just change the impulse produced after reloading the filter.
void checkListenerMotion(Circuit& circuit,const fs::path& data,const Endpoint& output,const Equalizer& eq)
{
    SoundRoom room{};
    lyra_room_defaults(&room);
    room.order = 0;
    room.speakerCount = 1;
    room.speakers[0] = {2,2,1.2f,0,1};
    room.listener_x = 1;
    room.listener_y = 2;
    auto publish = [&] { return circuit.build(data,{output},eq,false,&room); };
    const auto config = publish();
    auto filter = roomFilter(config);
    filter->initialize(48000,256,{L"L",L"R"});
    auto response = [&] {
        require(publish()==config,"Listener movement reloaded the filter");
        std::array<double,2> energy{};
        std::array<float,256> left{},right{};
        float* channels[]{left.data(),right.data()};
        for (int i=-70;i<4;++i) {
            left.fill(0);
            right.fill(0);
            if (!i) left[0] = right[0] = .1f;
            filter->process(channels,channels,256);
            if (i>=0) for (int ear=0;ear<2;++ear)
                for (int k=0;k<256;++k) energy[ear] += channels[ear][k]*channels[ear][k];
        }
        return energy;
    };
    const auto fromRight = response();
    room.listener_x = 3;
    const auto fromLeft = response();
    require(fromRight[1]>fromRight[0]*1.1 && fromLeft[0]>fromLeft[1]*1.1,
            "Walking across a fixed speaker did not reverse the louder ear");
    room.listener_x = 2;
    room.speakers[0].x = 1;
    const auto inverse = response();
    for (int ear=0;ear<2;++ear)
        require(std::abs(inverse[ear]-fromLeft[ear])<.01*fromLeft[ear],"Equivalent source and listener moves disagree");
    room.speakers[0].x = 2;
    room.aim.degrees[0] = 90;
    room.aim.width_deg[0] = 90;
    room.listener_x = 3;
    const auto onAxis = response();
    room.listener_x = 1;
    const auto behind = response();
    require(onAxis[0]>behind[1]*30,"Walking behind a directional speaker did not attenuate the source");
}

void checkLayout(Circuit& circuit, const fs::path& data, const Endpoint& output, const Equalizer& eq)
{
    SoundRoom room{};
    lyra_room_defaults(&room);
    room.order = 0;
    room.material[LYRA_CEILING] = LYRA_METAL_ROOF;
    room.speakerCount = 1;
    room.speakers[0] = {2.5f,1.4f,1.2f,0,1};
    auto early = [&](float l,float r) {
        auto filter = roomFilter(circuit.build(data,{output},eq,false,&room));
        filter->initialize(48000,256,{L"L",L"R"});
        std::array<float,256> left{},right{};
        float* samples[]{left.data(),right.data()};
        for (int i=0;i<24;++i) filter->process(samples,samples,256);
        left[0] = l;
        right[0] = r;
        filter->process(samples,samples,256);
        double sum = 0;
        for (int i=0;i<200;++i) sum += left[i]*left[i]+right[i]*right[i];
        return sum;
    };
    const auto mono = early(0,.25f);
    require(mono>1e-6 && early(.25f,-.25f)<mono*1e-6,"Single speaker did not sum L/R");
    room.speakerCount = LYRA_MAX_SPEAKERS;
    // Only the last speaker is close enough to arrive within 200 samples.
    std::fill_n(room.speakers,room.speakerCount-1,LyraSpeaker{0,0,1.2f,0,1});
    room.speakers[5] = {2.5f,1.4f,1.2f,0,1};
    const auto extra = early(0,.25f);
    require(extra>mono && early(.25f,0)<extra*1e-6,"R3 is missing, low-passed or on the wrong channel");
    room.speakerCount = 5;
    require(early(0,.25f)<extra*1e-6,"Removed speaker still plays");
    room.speakers[4] = {2.5f,1.4f,1.2f,-6,1};
    const auto left = early(.25f,0);
    require(left>extra*.2 && left<extra*.3,"L3 position or gain was lost");
    room.speakerCount = 6;
    room.wooferCount = 1;
    room.speakers[4] = room.speakers[0];
    room.wooferLowpassHz = 200;
    const auto bass = early(0,.25f);
    require(bass>1e-12 && bass<extra*.1 && early(.25f,-.25f)<bass*.01,
            "Mixed layout woofer did not receive low-passed mono");
    room.wooferLowpassHz = 40;
    require(early(0,.25f)<bass*.2,"Woofer cutoff does not affect playback");
    room.speakerCount = 2;
    room.speakers[1] = room.speakers[5];
    room.wooferLowpassHz = 200;
    require(early(0,.25f)>bass*.5,"Mono layout lost the woofer");
}

void checkSurfaces(Circuit& circuit, const fs::path& data, const Endpoint& output, const Equalizer& eq)
{
    for (const auto& preset : acoustics::rooms) {
        const auto& room = preset.room;
        require(std::isfinite(lyra_room_rt60(&room)) && lyra_room_rt60(&room)>0,"Invalid preset decay");
        for (int speaker=0;speaker<room.speakerCount;++speaker) {
            LyraReflection paths[LYRA_SURFACES];
            require(lyra_room_reflections_3d(&room,preset.aim,speaker,paths)==LYRA_OK,"Unusable preset geometry");
            for (const auto& path : paths) require(path.weight>0,"Preset lost a first reflection");
        }
    }

    // The two channels must spread an impulse differently without absorbing power,
    // even when callback boundaries cut through both delay lines.
    for (int id : {LYRA_DIFFUSER,LYRA_METAL_ROOF,LYRA_BOOKSHELF,LYRA_SLATE,LYRA_SLATS}) {
        const double scatter = acoustics::scattering(id);
        for (float rate : {8000.f,48000.f,192000.f}) {
            std::vector<float> impulse[2];
            for (int ear=0;ear<2;++ear) {
                ReflectionDiffuser diffuser;
                diffuser.initialize(1-scatter,rate,3,ear);
                auto& samples = impulse[ear];
                samples.resize(unsigned(rate*.6f));
                samples[0] = 1;
                for (unsigned i=0;i<samples.size();i+=63)
                    diffuser.process(samples.data()+i,std::min(63u,unsigned(samples.size())-i));
                double late = 0;
                for (size_t i=1;i<samples.size();++i) late += samples[i]*samples[i];
                require(std::abs(late-scatter)<1e-5 && std::abs(late+samples[0]*samples[0]-1)<1e-5,
                        "Scattering changed reflection energy");
            }
            require(impulse[0]!=impulse[1],"Scattered returns are identical at both ears");
        }
    }

    SoundRoom room{};
    lyra_room_defaults(&room);
    std::fill_n(room.material,LYRA_SURFACES,LYRA_DIFFUSER);
    require(std::isinf(lyra_room_rt60(&room)),"Scattering counted as absorption");
    lyra_room_defaults(&room);
    room.height = 1.95f;
    room.order = 1;
    room.speakers[0].x = room.listener_x;
    room.speakers[0].y = room.listener_y-.8f;
    // At 48 kHz the ceiling arrives near sample 282, before the floor (~398)
    // and the late tail (480). Isolate this bounce through the real processor.
    auto ceiling = [&](int id) {
        room.material[LYRA_CEILING] = id;
        auto filter = roomFilter(circuit.build(data,{output},eq,false,&room));
        filter->initialize(48000,512,{L"L",L"R"});
        std::array<float,512> left{},right{};
        float* channels[]{left.data(),right.data()};
        for (int i=0;i<12;++i) filter->process(channels,channels,512);
        left[0] = .25f;
        filter->process(channels,channels,512);
        auto energy = [&](int from,int to) {
            double sum = 0;
            for (int i=from;i<to;++i) sum += left[i]*left[i];
            return sum;
        };
        return std::array<double,3>{energy(0,210),energy(265,302),energy(312,365)};
    };
    const auto tile = ceiling(LYRA_TILE), roof = ceiling(LYRA_METAL_ROOF), diffuser = ceiling(LYRA_DIFFUSER);
    // FFT convolution can leave round-off ahead of the tail onset.
    require(tile[0]>0 && std::abs(tile[0]-roof[0])<tile[0]*1e-6 && std::abs(tile[0]-diffuser[0])<tile[0]*1e-6,
            "Surface changed the direct sound");
    require(tile[1]>roof[1] && roof[1]>diffuser[1] && diffuser[1]>0,"Lost specular ceiling split");
    require(diffuser[2]>tile[2]+1e-6 && roof[2]>tile[2]+1e-6,"Missing scattered ceiling returns");
}

void checkReconnect(const fs::path& dir,const Endpoint& music,const Endpoint& output,
                    const Equalizer& eq,const SoundRoom& room)
{
    const auto config = dir/L"config.txt", backup = dir/L"config.txt.lyra-desk-original";
    const auto snapshot = dir/L"before-update.txt";
    for (bool routed : {false,true}) for (bool bypass : {false,true}) for (bool enabled : {false,true}) {
        const std::vector<std::wstring> ids = routed ? std::vector{music.guid,output.guid} : std::vector{music.guid};
        auto build = [&] {
            Circuit circuit;
            const auto* active = enabled ? &room : nullptr;
            return routed ? circuit.buildRouted(dir,music,output,eq,bypass,active,false)
                          : circuit.build(dir,{music},eq,bypass,active);
        };
        const auto initial = build();
        live::Publisher{}.configure(dir,ids,initial,true);
        // Keep the pre-update file alive so a real atomic replacement can be
        // distinguished from a skipped write without relying on timestamps.
        fs::create_hard_link(config,snapshot);
        live::Publisher resumed;
        resumed.configure(dir,ids,build(),false);
        require(!fs::equivalent(config,snapshot),"Restart did not signal the APO to reload the saved circuit");
        fs::remove(snapshot);
        std::ifstream in(config,std::ios::binary);
        const std::string text(std::istreambuf_iterator<char>{in},{});
        in.close();
        require((text.find("Fc 1300 Hz")!=std::string::npos)==!bypass &&
                (text.find("DynamicConvolution:")!=std::string::npos)==(!bypass && enabled),
                "Reconnect changed the saved Room or EQ switch");
        fs::create_hard_link(config,snapshot);
        resumed.configure(dir,ids,initial,false);
        require(fs::equivalent(config,snapshot),"Unchanged circuit was republished during normal playback");
        fs::remove(snapshot);
        live::restore(dir);
        require(!fs::exists(backup),"Reconnect replaced the original configuration backup");
    }
}

void checkEffects(Circuit& circuit,const fs::path& dir,const Endpoint& output,const Equalizer& eq)
{
    const auto chain = [&](const Effects& effects) {
        return playback(circuit.build(dir,{output},eq,false,nullptr,{},nullptr,nullptr,true,true,effects),output);
    };
    const auto plain = chain({});
    require(plain.find("Copy: L=R R=L")==std::string::npos && plain.find("Copy: L2=")==std::string::npos,
            "Default effects changed the playback chain");

    Effects effects;
    effects.reverse = ReverseChannels::Before;
    auto text = chain(effects);
    const auto copy = text.find("Copy: L=R R=L\r\n");
    const auto eqPosition = text.find("Fc 1300 Hz");
    require(copy!=std::string::npos && eqPosition!=std::string::npos && copy<eqPosition,
            "Reverse channels before EQ was not applied before the equalizer");
    effects.reverse = ReverseChannels::After;
    text = chain(effects);
    require(text.find("Copy: L=R R=L\r\n")>text.find("Fc 1300 Hz"),
            "Reverse channels after EQ was not applied after the equalizer");

    effects = {};
    effects.crossfeed = CrossfeedFilter::ChuMoy;
    effects.crossfeedChannels = 0;
    text = chain(effects);
    require(text.find("Copy: L=0.5*L+0.5*R R=0.5*L+0.5*R\r\n")!=std::string::npos &&
            text.find("Copy: L2=")==std::string::npos && text.find("Filter: ON LP")==std::string::npos,
            "Mono crossfeed channels did not produce true mono");

    effects.crossfeedChannels = 50;
    text = chain(effects);
    const auto crossStart = text.find("Channel: L R\r\n");
    require(crossStart!=std::string::npos &&
            text.find("Copy: L2=L R2=R\r\n")!=std::string::npos &&
            text.find("Filter: ON LP Fc 700 Hz\r\n")!=std::string::npos &&
            text.find("Delay: 0.26 ms\r\n")!=std::string::npos &&
            text.find("Copy: L=0.625*L+0.125*R+0.125297*R2 R=0.625*R+0.125*L+0.125297*L2\r\n")!=std::string::npos &&
            crossStart<text.find("Fc 1300 Hz"), "Chu Moy crossfeed before EQ was not generated");

    effects.order = EffectOrder::After;
    effects.crossfeed = CrossfeedFilter::JanMeier;
    text = chain(effects);
    require(text.find("Copy: L2=L R2=R\r\n")!=std::string::npos &&
            text.find("Filter: ON LP Fc 650 Hz\r\n")!=std::string::npos &&
            text.find("Delay: 0.32 ms\r\n")!=std::string::npos &&
            text.find("Copy: L2=L R2=R\r\n")>text.find("Fc 1300 Hz"), "Jan Meier crossfeed after EQ was not generated");

    effects.crossfeedChannels = 100;
    text = chain(effects);
    require(text.find("Copy: L2=")==std::string::npos &&
            text.find("Copy: L=0.5*L+0.5*R R=0.5*L+0.5*R\r\n")==std::string::npos,
            "Stereo crossfeed channels still generated a crossfeed path");
    effects.crossfeed = CrossfeedFilter::Off;
    effects.crossfeedChannels = 0;
    text = chain(effects);
    require(text.find("Copy: L2=")==std::string::npos &&
            text.find("Copy: L=0.5*L+0.5*R R=0.5*L+0.5*R\r\n")==std::string::npos,
            "Disabled crossfeed still generated a crossfeed path");

    Effects saved;
    saved.order = EffectOrder::After;
    saved.reverse = ReverseChannels::Before;
    saved.crossfeed = CrossfeedFilter::JanMeier;
    saved.crossfeedChannels = 37;
    const auto parsed = Effects::parse(saved.presetText());
    require(parsed.order==saved.order && parsed.reverse==saved.reverse &&
            parsed.crossfeed==saved.crossfeed && std::abs(parsed.crossfeedChannels-saved.crossfeedChannels)<.001f,
            "Effects settings did not round-trip");
}

void run()
{
    const Folder folder;
    const auto& dir = folder.path;
    Endpoint a, b, noFront;
    a.guid = L"{00000000-0000-0000-0000-000000000001}";
    b.guid = L"{00000000-0000-0000-0000-000000000002}";
    noFront.guid = L"{00000000-0000-0000-0000-000000000003}";
    a.rate = noFront.rate = 48000;
    b.rate = 44100;
    a.channels = noFront.channels = 2;
    b.channels = 6;
    noFront.frontLR = false;
    const std::vector<Endpoint> selected{a, b, noFront};
    SoundRoom room{};
    lyra_room_defaults(&room);
    require(SetEnvironmentVariableW(L"PUBLIC",dir.c_str()), "Cannot isolate Studio publisher");
    live::writeAtomic(dir/L"room-applied.json",R"({"applied":true,"roomPreampDb":-3})");
    room.width = 8;
    room.preampDb = -3;
    room.order = 6;
    room.material[LYRA_RIGHT] = LYRA_GLASS;
    room.speakers[1].polarity = -1;
    Equalizer eq;
    eq.output = -6;
    eq.bands = {{1300,-3,1.2f},{70,2,1,0,false}};
    {
        const Folder hearingDir;
        require(SetEnvironmentVariableW(L"PUBLIC",hearingDir.path.c_str()),"Cannot isolate hearing test");
        checkHearing(hearingDir.path,a,b,eq,room);
        require(SetEnvironmentVariableW(L"PUBLIC",dir.c_str()),"Cannot restore isolated publisher");
    }
    checkProfiles(dir,a,b,noFront,eq,room);
    {
        Circuit adjustmentCircuit;
        checkSoundAdjustments(adjustmentCircuit,dir,a,eq);
    }
    const std::string legacy = "Preamp: -12 dB\r\n";
    const auto file = dir/L"config.txt";
    live::writeAtomic(file,legacy);
    const auto readConfig = [&] {
        std::ifstream stream(file,std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(stream),{});
    };
    checkReconnect(dir,a,b,eq,room);
    Circuit circuit;
    checkEffects(circuit,dir,a,eq);
    const auto text = circuit.build(dir,selected,eq,false,&room);
    require(text.find("Preamp: -6")!=std::string::npos &&
            text.find("ON PK Fc 1300 Hz Gain -3 dB Q 1.2")!=std::string::npos &&
            text.find("Fc 70 Hz")==std::string::npos,"Studio EQ changed");
    const auto command = text.find("DynamicConvolution: LyraEQRoom\r\n");
    require(command!=std::string::npos && text.rfind("DynamicConvolution:")==command,
            "Expected one unmodified Studio room circuit");
    require(text.find("000000000002}\r\nIf: stage != \"capture\"")<command &&
            text.rfind("Device: all\r\n")>command,"Room device scope lost");
    live::Publisher publisher;
    publisher.configure(dir,{a.guid,b.guid,noFront.guid},text,true);
    require(readConfig().find("Include: config.txt.lyra-desk-original")!=std::string::npos,"Other outputs lost legacy EQ");
    const auto params = dir/L"LyraEQ"/L"room-params-v2.bin";
    auto read = [&](int offset,auto& value) {
        std::ifstream stream(params,std::ios::binary);
        require(bool(stream.seekg(offset).read(reinterpret_cast<char*>(&value),sizeof value)),"Missing room mapping");
    };
    auto field = [&](int offset) { float value; read(offset,value); return value; };
    int32_t polarity;
    read(88,polarity);
    require(field(12)==-3 && field(16)==8,"Room trim or geometry lost");
    require(polarity==-1,"Speaker polarity lost");
    require(field(92)!=field(176),"Per-wall materials lost");
    checkRoomAudio(text,circuit,dir,a,eq,room);
    room.width = 9;
    require(circuit.build(dir,selected,eq,false,&room)==text && field(16)==9,"Geometry must update in place");
    require(circuit.build(dir,{noFront},eq,false,&room).find("DynamicConvolution:")==std::string::npos,
            "Room applied without front channels");
    require(circuit.build(dir,selected,eq,true,&room).empty(),"Bypass not transparent");
    room.original = true;
    room.originalDb = -7.5f;
    const auto dry = circuit.build(dir,selected,eq,false,&room);
    require(dry.find("DynamicConvolution: LyraEQRoom -7.5\r\n")!=std::string::npos,"Lost original mix");
    room.original = false;
    room.mix = .5f;
    const auto mix = circuit.build(dir,selected,eq,false,&room);
    require(mix.find("DynamicConvolution: LyraEQRoom -6.0")!=std::string::npos &&
            std::abs(field(12)+9.0206f)<.001f,"Room crossfade lost trim");
    room.aim.width_deg[0] = 60;
    room.aim.degrees[0] = 0;
    require(circuit.build(dir,selected,eq,false,&room)==mix,"Preview geometry changed the dry mix command");
    checkSurfaces(circuit,dir,a,eq);
    checkLayout(circuit,dir,a,eq);
    checkListenerMotion(circuit,dir,a,eq);
    room.material[LYRA_LEFT] = LYRA_CORK;
    const auto cork = circuit.build(dir,selected,eq,false,&room);
    require(cork.find("DynamicConvolution: LyraEQRoom -6.0 ")!=std::string::npos,"Material lost dry mix");
    room.material[LYRA_LEFT] = LYRA_DRYWALL;
    eq.qMode = "proportional";
    require(circuit.build(dir,{a},eq,false,nullptr).find(" Q 0.6")!=std::string::npos,"Studio Q mode lost");
    eq.clamped = true;
    const auto graphic = circuit.build(dir,{a},eq,false,nullptr);
    require(graphic.find("GraphicEQ: 1 0; 1300 -3; 20000 0")!=std::string::npos &&
            graphic.find("DynamicConvolution:")==std::string::npos,"Graphic EQ or room off failed");
    circuit.disconnect();

    const std::string applied = R"({"applied":true,"bypassEq":true})";
    live::writeAtomic(dir/L"room-applied.json",applied);
    live::writeAtomic(dir/L"room-state.json",R"({"woofers":[{"x":2,"y":2,"z":0.3}],"wooferLowpassHz":105})");
    room.bypassEq = true;
    room.wooferCount = 1;
    room.speakerCount = 3;
    room.speakers[2] = {2,2,.3f,0,1};
    room.wooferLowpassHz = 105;
    SoundRoom expanded = room;
    expanded.wooferCount = 0;
    expanded.speakers[2] = {3,1,1.2f,-6,1};
    circuit.build(dir,selected,eq,false,&expanded);
    const auto split = circuit.build(dir,selected,eq,false,&room);
    int32_t woofers;
    read(340,woofers);
    require(woofers==1 && field(344)==105 && field(260)==2,"Desk dropped the backend's woofer or cutoff");
    room.bypassEq = false;
    const auto normal = circuit.build(dir,selected,eq,false,&room);
    require(normal.find("LROOM")==std::string::npos && normal.find("GraphicEQ:")<normal.find("DynamicConvolution:"),
            "Room bypass did not turn off");
    room.bypassEq = true;
    const auto wet = split.find("DynamicConvolution: LyraEQRoom\r\n");
    const auto dryEq = split.find("GraphicEQ:");
    const auto dryDelay = split.find("Delay: ",dryEq);
    require(wet!=std::string::npos && split.rfind("DynamicConvolution:")==wet &&
            split.find("Copy: LROOM=L RROOM=R")<wet && wet<dryEq && dryEq<dryDelay &&
            dryDelay<split.find("Copy: L=LROOM+"),
            "Room EQ bypass did not keep the original channels equalized and time-aligned");
    const auto other = split.find("Device: {00000000-0000-0000-0000-000000000003}");
    require(other!=std::string::npos && split.find("GraphicEQ:",other)!=std::string::npos &&
            split.find("DynamicConvolution:",other)==std::string::npos,"Non-room output lost its independent EQ");
    room.mix = 1;
    const auto wetOnly = circuit.build(dir,{a},eq,false,&room);
    require(wetOnly.find("DynamicConvolution:")!=std::string::npos && wetOnly.find("GraphicEQ:")==std::string::npos &&
            wetOnly.find("Delay:")==std::string::npos,
            "Room-only bypass unexpectedly applied the main curve or delayed a dry path");
    const auto off = circuit.build(dir,{a},eq,false,nullptr);
    require(off.find("GraphicEQ:")!=std::string::npos && off.find("DynamicConvolution:")==std::string::npos,
            "Room bypass leaked into EQ-only playback");
    circuit.disconnect();
    live::configOverride = dir/L"Alternate EQ.txt";
    live::writeAtomic(live::configOverride,legacy);
    const auto originalConfig = readConfig();
    publisher.configure(dir,{a.guid},off,true);
    require(readConfig()==originalConfig && fs::exists(dir/L"Alternate EQ.txt.lyra-desk-original"),
            "Target override wrote to the default configuration");
    live::restore(dir);
    std::ifstream restored(live::configOverride,std::ios::binary);
    require(std::string(std::istreambuf_iterator<char>{restored},{})==legacy && readConfig()==originalConfig,
            "Target override restored the wrong backup");
    live::configOverride.clear();
    const auto userFile = dir / L"studio.wav";
    std::ofstream(userFile) << "preserve";
    std::ofstream(dir / L"config.txt", std::ios::app) << "Convolution: studio.wav\n";
    live::restore(dir);
    require(readConfig()==legacy,"Disconnect did not restore original bytes");
    bool refused = false;
    try { live::Publisher{}.configure(dir,{a.guid},"",false); } catch (const std::runtime_error&) { refused = true; }
    require(refused && readConfig()==legacy,"Overwrote externally changed config without explicit selection");
    require(fs::exists(userFile), "Removed a user response");
    for (const auto& entry : fs::directory_iterator(dir))
        require(entry.path().extension() != L".wav" || entry.path() == userFile, "Stale response after disconnect");
}
} // namespace

int wmain(int argc,wchar_t** argv)
{
    try {
        require(SUCCEEDED(RoInitialize(RO_INIT_MULTITHREADED)),"Cannot initialize WinRT");
        struct Apartment { ~Apartment(){ RoUninitialize(); } } apartment;
        require(argc==2 && live::roomCapable(argv[1]) && !live::roomCapable(argv[0]),
                "Cannot distinguish the packaged room driver from a non-room build");
        run();
        return 0;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "Circuit test: %s\n", error.what());
        return 1;
    }
}
