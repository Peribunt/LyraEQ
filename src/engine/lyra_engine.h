// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <cstdint>

// Geometry for the Desk canvas and preset editor. No audio processing here.
enum { LYRA_OK, LYRA_INVALID_ARGUMENT };
enum {
    LYRA_DRYWALL, LYRA_PLASTER, LYRA_WOOD, LYRA_GLASS, LYRA_CONCRETE,
    LYRA_CARPET, LYRA_HARDWOOD, LYRA_TILE, LYRA_ACOUSTIC_PANEL,
    LYRA_BRICK, LYRA_CORK, LYRA_CURTAIN, LYRA_MATERIAL_COUNT
};
enum { LYRA_LEFT, LYRA_RIGHT, LYRA_FRONT, LYRA_BACK, LYRA_FLOOR, LYRA_CEILING, LYRA_SURFACES };
struct LyraSpeaker {
    float x, y, z, gain_db;
    int32_t polarity;
};
struct LyraRoom {
    float width, depth, height, temperature_c;
    int32_t material[LYRA_SURFACES], order;
    float max_time_ms, facing_deg, listener_x, listener_y;
    LyraSpeaker speakers[2];
    float mix;
};
struct LyraAim3D { float degrees[2], width_deg[2], pitch_deg[2]; };
struct LyraReflection { float x, y, z, delay_ms, weight; };
void lyra_room_defaults(LyraRoom* room);
float lyra_room_rt60(const LyraRoom* room);
int32_t lyra_room_reflections_3d(const LyraRoom* room, const LyraAim3D* aim,
                                 uint32_t speaker, LyraReflection paths[LYRA_SURFACES]);
