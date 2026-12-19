// SPDX-License-Identifier: GPL-2.0-or-later
#include "desk.h"
#include "room_geometry.h"
#include <fstream>
#include <iomanip>
#include <sstream>
#include <utility>

using C = Control;

Room Room::preset(int index)
{
    Room r{};
    lyra_room_defaults(&r);
    r.name = rooms[index];
    switch (index) {
    case 1:
        r.width = 2.4f; r.depth = 2; r.height = 2.3f;
        std::fill_n(r.material,4,LYRA_ACOUSTIC_PANEL);
        r.material[LYRA_CEILING] = LYRA_ACOUSTIC_PANEL;
        r.order = 2;
        break;
    case 2:
        r.width = 7; r.depth = 5.8f; r.height = 3.2f;
        std::fill_n(r.material,4,LYRA_WOOD);
        r.material[LYRA_FLOOR] = LYRA_HARDWOOD;
        r.material[LYRA_CEILING] = LYRA_ACOUSTIC_PANEL;
        break;
    case 3:
        r.width = 14; r.depth = 19; r.height = 6;
        std::fill_n(r.material,4,LYRA_PLASTER);
        r.material[LYRA_FLOOR] = LYRA_HARDWOOD;
        r.material[LYRA_CEILING] = LYRA_WOOD;
        r.order = 6;
        break;
    }
    r.listener_x = r.width / 2;
    r.listener_y = r.depth * (index == 3 ? .68f : .5f);
    for (int i = 0; i < 2; ++i) {
        r.speakers[i].x = r.width * (i ? .75f : .25f);
        r.speakers[i].y = r.depth * .25f;
    }
    return r;
}

fs::path Room::save(const fs::path& folder) const
{
    return savePreset(folder,L"Room ",L".lyraroom",presetText());
}

std::string Room::presetText() const
{
    std::ostringstream out;
    out << "LyraRoom 5\n" << std::setprecision(9) << width << ' ' << depth << ' ' << height << ' ' << temperature_c << '\n';
    for (int id : material) out << id << ' ';
    out << order << ' ' << max_time_ms
        << '\n' << facing_deg << ' ' << listener_x << ' ' << listener_y << ' ' << mix << '\n';
    for (const auto& s : speakers)
        out << s.x << ' ' << s.y << ' ' << s.z << ' ' << s.gain_db << ' ' << s.polarity << '\n';
    for (int i=0;i<2;++i) out << aim.degrees[i] << ' ' << aim.width_deg[i] << ' ' << lastWidth[i] << '\n';
    out << original << ' ' << originalDb << '\n';
    out << aim.pitch_deg[0] << ' ' << aim.pitch_deg[1] << '\n';
    return out.str();
}

Room Room::load(const fs::path& file)
{
    std::ifstream in(file);
    auto r = parse(in);
    r.name = file.stem().wstring();
    return r;
}

Room Room::parse(std::istream& in)
{
    Room r{};
    std::string header;
    std::getline(in,header);
    in >> r.width >> r.depth >> r.height >> r.temperature_c;
    for (int& id : r.material) in >> id;
    in >> r.order >> r.max_time_ms >> r.facing_deg >> r.listener_x >> r.listener_y >> r.mix;
    for (auto& s : r.speakers) in >> s.x >> s.y >> s.z >> s.gain_db >> s.polarity;
    if (header == "LyraRoom 2") {
        r.aim.width_deg[0] = r.aim.width_deg[1] = 0;
    } else if (header == "LyraRoom 3" || header == "LyraRoom 4" || header == "LyraRoom 5") {
        for (int i=0;i<2;++i) {
            in >> r.aim.degrees[i] >> r.aim.width_deg[i] >> r.lastWidth[i];
            if (!(r.lastWidth[i]>=30 && r.lastWidth[i]<=160)) throw std::runtime_error("Invalid beam width");
        }
    } else throw std::runtime_error("Invalid room preset");
    if (header=="LyraRoom 4" || header=="LyraRoom 5") {
        in >> r.original >> r.originalDb;
        if (!(r.originalDb>=-60 && r.originalDb<=6)) throw std::runtime_error("Invalid original channel level");
    }
    if (header=="LyraRoom 5") in >> r.aim.pitch_deg[0] >> r.aim.pitch_deg[1];
    LyraReflection paths[LYRA_SURFACES];
    if (!in || lyra_room_reflections_3d(&r,&r.aim,0,paths)!=LYRA_OK) throw std::runtime_error("Invalid room preset");
    for (float& angle : r.aim.degrees) angle = std::remainder(angle,360.f);
    r.facing_deg = std::remainder(r.facing_deg,360.f);
    return r;
}

void Desk::switchRoom(Room next)
{
    next.enabled = room.enabled;
    remember();
    room = std::move(next);
    if (room.enabled) apply();
    roomView = true;
    inspector = 0;
    pending = false;
    refresh();
}

// Plan indices match the inspector tabs: listener, left speaker, right speaker.
Point Desk::location(int point) const
{
    if (point == 1) return {room.listener_x,room.listener_y};
    const auto& s = room.speakers[point-2];
    return {s.x,s.y};
}

float Room::listenerBearing(int speaker) const
{
    const auto& s = speakers[speaker];
    const float dx = listener_x-s.x, dy = s.y-listener_y;
    return dx || dy ? std::atan2(dx,dy)*57.29577951f : 0;
}

float Room::aimOffset(int speaker) const
{
    return std::remainder(aim.degrees[speaker]-listenerBearing(speaker),360.f);
}

float Room::listenerPitch(int speaker) const
{
    const auto& s = speakers[speaker];
    const float dz = float(acoustics::earHeight)-s.z;
    return dz ? std::atan2(dz,std::hypot(listener_x-s.x,listener_y-s.y))*57.29577951f : 0;
}

void Room::setPitchOffset(int speaker, float degrees)
{
    aim.pitch_deg[speaker] = std::clamp(listenerPitch(speaker)+degrees,-90.f,90.f);
}

void Desk::place(int point, Point p)
{
    p.x = std::clamp(std::round(p.x*100)/100,0.f,room.width);
    p.y = std::clamp(std::round(p.y*100)/100,0.f,room.depth);
    const float offset[] = {room.aimOffset(0),room.aimOffset(1)};
    const float pitch[] = {room.pitchOffset(0),room.pitchOffset(1)};
    if (point == 1) { room.listener_x = p.x; room.listener_y = p.y; }
    else { room.speakers[point-2].x = p.x; room.speakers[point-2].y = p.y; }
    for (int i=0;i<2;++i)
        if (room.aim.width_deg[i] && (point==1 || point==i+2)) {
            room.aim.degrees[i] = std::remainder(room.listenerBearing(i)+offset[i],360.f);
            room.setPitchOffset(i,pitch[i]);
        }
}

Range Desk::range(C id) const
{
    switch (id) {
    case C::Frequency: return {1,maxHz(),1,L"%.0f Hz",true};
    case C::Quality: return {.01f,100,.01f,L"%.2f",true};
    case C::Gain: case C::Output: return {-60,60,.1f,L"%+.1f dB"};
    case C::OriginalDb: return {-60,6,.1f,L"%+.1f dB"};
    case C::Width: case C::Depth: return {1.5f,20,.01f,L"%.2f m"};
    case C::Height: return {1.5f,6,.01f,L"%.2f m"};
    case C::Wet: return {0,100,1,L"%.0f%%"};
    case C::Order: return {0,6,1,L"%.0f"};
    case C::Time: return {20,1000,5,L"%.0f ms",true};
    case C::Temperature: return {0,40,1,L"%.0f °C"};
    case C::Facing: return {-180,180,1,L"%.0f°"};
    case C::Pitch: {
        const float center = room.listenerPitch(inspector-2);
        return {-90-center,90-center,1,L"%+.0f°"};
    }
    case C::BeamWidth: return {30,160,1,L"%.0f°"};
    case C::PosX: return {0,room.width,.01f,L"%.2f m"};
    case C::PosY: return {0,room.depth,.01f,L"%.2f m"};
    case C::Elevation: return {0,room.height,.01f,L"%.2f m"};
    default: return {-24,24,.1f,L"%+.1f dB"};
    }
}

float Desk::value(C id) const
{
    switch (id) {
    case C::Frequency: return eq.bands[eq.selected].hz;
    case C::Quality: return eq.bands[eq.selected].q;
    case C::Gain: return eq.bands[eq.selected].db;
    case C::Output: return eq.output;
    case C::Width: return room.width;
    case C::Depth: return room.depth;
    case C::Height: return room.height;
    case C::Wet: return room.mix*100;
    case C::OriginalDb: return room.originalDb;
    case C::Order: return static_cast<float>(room.order);
    case C::Time: return room.max_time_ms;
    case C::Temperature: return room.temperature_c;
    case C::Facing: return inspector==1 ? room.facing_deg : room.aimOffset(inspector-2);
    case C::Pitch: return room.pitchOffset(inspector-2);
    case C::BeamWidth: return room.aim.width_deg[inspector-2];
    case C::PosX: return location(inspector).x;
    case C::PosY: return location(inspector).y;
    case C::Elevation: return room.speakers[inspector-2].z;
    default: return room.speakers[inspector-2].gain_db;
    }
}

void Desk::setValue(C id, float v)
{
    const auto r = range(id);
    v = std::clamp(std::round(v/r.step)*r.step,r.low,r.high);
    switch (id) {
    case C::Frequency: eq.current()->hz = v; break;
    case C::Gain: if (eq.clamped || shapes[eq.current()->shape].gain) eq.current()->db = v; break;
    case C::OriginalDb: room.originalDb = v; break;
    case C::Quality: eq.current()->q = v; break;
    case C::Output: eq.output = v; break;
    case C::Width: case C::Depth: {
        const float w = id == C::Width ? v : room.width, d = id == C::Depth ? v : room.depth;
        const auto& base = (pressed.id==C::Dimension || pressed.id==id) ? undo.back().room : room;
        const float sx = w/base.width, sy = d/base.depth;
        room.width = w;
        room.depth = d;
        place(1,{base.listener_x*sx,base.listener_y*sy});
        for (int i=0; i<2; ++i) place(i+2,{base.speakers[i].x*sx,base.speakers[i].y*sy});
        break;
    }
    case C::Height:
        room.height = v;
        for (int i=0; i<2; ++i) {
            const auto& base = (pressed.id==C::Dimension || pressed.id==id) ? undo.back().room : room;
            const float offset = base.pitchOffset(i);
            room.speakers[i].z = std::min(v,base.speakers[i].z);
            if (room.aim.width_deg[i]) room.setPitchOffset(i,offset);
        }
        break;
    case C::Wet: room.mix = v/100; break;
    case C::Order: room.order = static_cast<int>(v); break;
    case C::Time: room.max_time_ms = v; break;
    case C::Temperature: room.temperature_c = v; break;
    case C::Facing:
        if (inspector==1) room.facing_deg = v;
        else room.aim.degrees[inspector-2] = std::remainder(room.listenerBearing(inspector-2)+v,360.f);
        break;
    case C::Pitch: room.setPitchOffset(inspector-2,v); break;
    case C::BeamWidth: room.aim.width_deg[inspector-2] = v; break;
    case C::PosX: place(inspector,{v,location(inspector).y}); break;
    case C::PosY: place(inspector,{location(inspector).x,v}); break;
    case C::Elevation: {
        const int i = inspector-2;
        const float offset = room.pitchOffset(i);
        room.speakers[i].z = v;
        if (room.aim.width_deg[i]) room.setPitchOffset(i,offset);
        break;
    }
    case C::SpeakerGain: room.speakers[inspector-2].gain_db = v; break;
    default: break;
    }
}
