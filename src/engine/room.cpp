// SPDX-License-Identifier: GPL-2.0-or-later
#include "room_geometry.h"
#include "room_presets.h"
#include <limits>

namespace {
using namespace acoustics;

struct Acoustics {
    double speed, decayFactor;
    Bands meanAbsorption;

    explicit Acoustics(const LyraRoom& room)
    {
        speed = soundSpeed(room);
        const double floorArea = double(room.width) * room.depth;
        const double areas[] = {room.depth * double(room.height), room.width * double(room.height), floorArea};
        const double surface = 2 * (areas[0] + areas[1] + areas[2]);
        decayFactor = 24 * std::log(10.0) * floorArea * room.height / (speed * surface);
        meanAbsorption.fill(0);
        for (int face = 0; face < LYRA_SURFACES; ++face) {
            const auto& loss = absorption[room.material[face]];
            for (size_t i = 0; i < loss.size(); ++i)
                meanAbsorption[i] += loss[i] * areas[face/2] / surface;
        }
    }
};

double square(double x) { return x * x; }
} // namespace

void lyra_room_defaults(LyraRoom* room)
{
    if (!room) return;
    *room = acoustics::rooms[0].room;
}

bool validRoom(const LyraRoom& room)
{
    auto within = [](float x, float low, float high) { return x >= low && x <= high; };
    auto material = [](int id) { return id >= LYRA_DRYWALL && id < LYRA_MATERIAL_COUNT; };
    if (room.speakerCount<1 || room.speakerCount>LYRA_MAX_SPEAKERS || room.wooferCount<0 ||
        room.wooferCount>4 || room.mains()<1 || !within(room.wooferLowpassHz,40,200)) return false;
    for (int i=0;i<room.speakerCount;++i) {
        const auto& speaker = room.speakers[i];
        if (!within(speaker.x, 0, room.width) || !within(speaker.y, 0, room.depth) ||
            !within(speaker.z, 0, room.height) || !within(speaker.gain_db, -24, 24) ||
            (speaker.polarity != 1 && speaker.polarity != -1)) return false;
    }
    return within(room.width, 1.5f, 50) && within(room.depth, 1.5f, 50) && within(room.height, 1.5f, 25) &&
           within(room.temperature_c, 0, 40) && within(room.facing_deg, -360, 360) &&
           within(room.listener_x, 0, room.width) && within(room.listener_y, 0, room.depth) &&
           std::all_of(std::begin(room.material), std::end(room.material), material) &&
           room.order >= 0 && room.order <= maxOrder && within(room.max_time_ms, 20, 1000) &&
           within(room.mix, 0, 1);
}

bool validAim(const LyraAim3D& aim,int count)
{
    for (int i=0;i<count;++i) {
        const float width = aim.width_deg[i];
        if (!(std::abs(aim.degrees[i])<=360 && std::abs(aim.pitch_deg[i])<=90 &&
              (width==0 || (width>=30 && width<=160)))) return false;
    }
    return true;
}

float lyra_room_rt60(const LyraRoom* room)
{
    if (!room || !validRoom(*room)) return 0;
    const Acoustics metrics(*room);
    if (metrics.meanAbsorption[3] == 0) return std::numeric_limits<float>::infinity();
    return float(metrics.decayFactor / -std::log1p(-metrics.meanAbsorption[3]));
}

int32_t lyra_room_reflections_3d(const LyraRoom* room, const LyraAim3D* aim, uint32_t speaker, LyraReflection* paths)
{
    if (!room || !paths || !validRoom(*room) || speaker>=unsigned(room->speakerCount) ||
        (aim && !validAim(*aim,room->speakerCount))) return LYRA_INVALID_ARGUMENT;
    const Beam beam(aim ? *aim : LyraAim3D{},speaker);
    const auto& s = room->speakers[speaker];
    const double source[] = {s.x, s.y, s.z};
    const double ear[] = {room->listener_x, room->listener_y, earHeight};
    const double lengths[] = {room->width, room->depth, room->height};
    const double direct2 = square(s.x-ear[0]) + square(s.y-ear[1]) + square(s.z-ear[2]);
    const double speed = soundSpeed(*room);
    const double direct = beam.gain(ear[0]-s.x,ear[1]-s.y,ear[2]-s.z,std::sqrt(direct2));
    for (int face = 0; face < LYRA_SURFACES; ++face) {
        const int axis = face / 2;
        const double plane = face % 2 ? lengths[axis] : 0;
        const double a = std::abs(source[axis]-plane), b = std::abs(ear[axis]-plane);
        const double t = a+b > 0 ? a/(a+b) : 0;
        double point[3];
        for (int i=0; i<3; ++i) point[i] = i == axis ? plane : source[i] + t*(ear[i]-source[i]);
        const double path2 = direct2 + 4*a*b;
        const double delay = 1000 * std::sqrt(path2) / speed;
        const double reflected = specularPower(room->material[face]);
        const double dx = axis==0 ? 2*plane-ear[0]-s.x : ear[0]-s.x;
        const double dy = axis==1 ? 2*plane-ear[1]-s.y : ear[1]-s.y;
        const double dz = axis==2 ? 2*plane-ear[2]-s.z : ear[2]-s.z;
        const double weight = room->order && a > 0 && delay <= room->max_time_ms ?
            .5 * std::sqrt(reflected * (std::max)(.0025,direct2) / (std::max)(.0025,path2))
            * beam.gain(dx,dy,dz,std::sqrt(path2)) / (std::max)(1.e-6,direct) : 0;
        paths[face] = {float(point[0]),float(point[1]),float(point[2]),float(delay),float(weight)};
    }
    return LYRA_OK;
}
