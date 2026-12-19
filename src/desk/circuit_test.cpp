// SPDX-License-Identifier: GPL-2.0-or-later
#include "audio.h"
#include "circuit.h"
#include "equalizer.h"
#include "filters/DynamicConvolutionFilterFactory.h"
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
void checkRoomAudio(const std::string& config, Circuit& circuit, const fs::path& data,
                    const Endpoint& output, const Equalizer& eq, SoundRoom room)
{
    const auto pos = config.find("DynamicConvolution: ");
    const auto line = config.substr(pos,config.find('\r',pos)-pos);
    std::wstring command(line.begin(),line.begin()+line.find(':'));
    std::wstring parameters(line.begin()+command.size()+2,line.end());
    DynamicConvolutionFilterFactory factory;
    auto filters = factory.createFilter(L"",command,parameters);
    require(filters.size()==1,"Driver ignored the live room command");
    auto cleanup = [](IFilter* f){ f->~IFilter(); MemoryHelper::free(f); };
    std::unique_ptr<IFilter,decltype(cleanup)> filter(filters.front(),cleanup);
    constexpr int block = 256;
    filter->initialize(48000,block,{L"L",L"R"});
    auto arrival = [&]() {
        std::array<float,block> left{},right{};
        float* channels[]{left.data(),right.data()};
        double energy = 0;
        int first = -1;
        for (int i=-120;i<16;++i) {
            left.fill(0);
            right.fill(0);
            if (!i) left[0] = .25f;
            filter->process(channels,channels,block);
            if (i<0) continue;
            for (int k=0;k<block;++k) {
                if (first<0 && std::abs(right[k])>.0001f) first = i*block+k;
                energy += right[k]*right[k];
            }
        }
        require(std::isfinite(energy) && energy>1e-7 && first>0,"Left impulse never reached the opposite ear");
        return first;
    };
    const int initial = arrival();
    room.listener_x = 6;
    circuit.build(data,{output},eq,false,&room);
    require(arrival()>initial+150,"Moving the listener did not change the live acoustic delay");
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
    room.order = 6;
    room.material[LYRA_RIGHT] = LYRA_GLASS;
    room.speakers[1].polarity = -1;
    Equalizer eq;
    eq.output = -6;
    eq.bands = {{1300,-3,1.2f},{70,2,1,0,false}};
    const std::string legacy = "Preamp: -12 dB\r\n";
    const auto file = dir/L"config.txt";
    live::writeAtomic(file,legacy);
    const auto readConfig = [&] {
        std::ifstream stream(file,std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(stream),{});
    };
    Circuit circuit;
    const auto text = circuit.build(dir,selected,eq,false,&room);
    require(text.find("Preamp: -6")!=std::string::npos &&
            text.find("ON PK Fc 1300 Hz Gain -3 dB Q 1.2")!=std::string::npos &&
            text.find("Fc 70 Hz")==std::string::npos,"Studio EQ changed");
    const auto command = text.find("DynamicConvolution: LyraEQRoom\r\n");
    require(command!=std::string::npos && text.rfind("DynamicConvolution:")==command,
            "Expected one unmodified Studio room circuit");
    require(text.find("000000000002}\r\nIf: stage != \"capture\"")<command &&
            text.rfind("Device: all\r\n")>command,"Room device scope lost");
    live::configure(dir,{a.guid,b.guid,noFront.guid},text,true);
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
    room.material[LYRA_LEFT] = LYRA_CORK;
    const auto aimed = circuit.build(dir,selected,eq,false,&room);
    require(aimed==mix,"Preview geometry changed the backend's dry mix command");
    require(field(92)!=field(176),"Preview material did not map to a supported surface");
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
    const auto split = circuit.build(dir,selected,eq,false,&room);
    int32_t woofers;
    read(340,woofers);
    require(woofers==1 && field(344)==105,"Desk dropped the backend's woofer or cutoff");
    const auto wet = split.find("DynamicConvolution: LyraEQRoom\r\n");
    const auto dryEq = split.find("GraphicEQ:");
    require(wet!=std::string::npos && split.rfind("DynamicConvolution:")==wet &&
            split.find("Copy: LROOM=L RROOM=R")<wet && wet<dryEq && dryEq<split.find("Copy: L=LROOM+"),
            "Room EQ bypass did not keep the original channels equalized");
    const auto other = split.find("Device: {00000000-0000-0000-0000-000000000003}");
    require(other!=std::string::npos && split.find("GraphicEQ:",other)!=std::string::npos &&
            split.find("DynamicConvolution:",other)==std::string::npos,"Non-room output lost its independent EQ");
    room.mix = 1;
    const auto wetOnly = circuit.build(dir,{a},eq,false,&room);
    require(wetOnly.find("DynamicConvolution:")!=std::string::npos && wetOnly.find("GraphicEQ:")==std::string::npos,
            "Room-only bypass unexpectedly applied the main curve");
    const auto off = circuit.build(dir,{a},eq,false,nullptr);
    require(off.find("GraphicEQ:")!=std::string::npos && off.find("DynamicConvolution:")==std::string::npos,
            "Room bypass leaked into EQ-only playback");
    circuit.disconnect();
    const auto userFile = dir / L"studio.wav";
    std::ofstream(userFile) << "preserve";
    std::ofstream(dir / L"config.txt", std::ios::app) << "Convolution: studio.wav\n";
    live::restore(dir);
    require(readConfig()==legacy,"Disconnect did not restore original bytes");
    bool refused = false;
    try { live::configure(dir,{a.guid},"",false); } catch (const std::runtime_error&) { refused = true; }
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
