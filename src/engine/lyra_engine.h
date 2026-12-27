// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <cstdint>

// Geometry for the Desk canvas and preset editor. No audio processing here.
enum { LYRA_OK, LYRA_INVALID_ARGUMENT };
enum {
    LYRA_DRYWALL, LYRA_PLASTER, LYRA_WOOD, LYRA_GLASS, LYRA_CONCRETE,
    LYRA_CARPET, LYRA_HARDWOOD, LYRA_TILE, LYRA_ACOUSTIC_PANEL,
    LYRA_BRICK, LYRA_CORK, LYRA_CURTAIN, LYRA_SLATE, LYRA_PARQUET, LYRA_WOOL_RUG,
    LYRA_FELT, LYRA_FOAM, LYRA_SLATS, LYRA_BOOKSHELF, LYRA_DIFFUSER,
    LYRA_BAMBOO, LYRA_LINEN, LYRA_TERRAZZO, LYRA_METAL_ROOF, LYRA_MATERIAL_COUNT
};
enum { LYRA_LEFT, LYRA_RIGHT, LYRA_FRONT, LYRA_BACK, LYRA_FLOOR, LYRA_CEILING, LYRA_SURFACES };
inline constexpr int LYRA_MAX_SPEAKERS = 6;
struct LyraSpeaker {
    float x, y, z, gain_db;
    int32_t polarity;
};
struct LyraRoom {
    float width, depth, height, temperature_c;
    int32_t material[LYRA_SURFACES], order;
    float max_time_ms, facing_deg, listener_x, listener_y;
    LyraSpeaker speakers[LYRA_MAX_SPEAKERS];
    float mix;
    int speakerCount = 2;
    int wooferCount = 0;
    float wooferLowpassHz = 80;
    // 0 = placed speakers, 1 = listener head / normal headphone channels.
    int sourceMode = 0;
    int mains() const { return speakerCount-wooferCount; }
    bool woofer(int index) const { return index>=mains(); }
};
struct LyraAim3D { float degrees[LYRA_MAX_SPEAKERS], width_deg[LYRA_MAX_SPEAKERS], pitch_deg[LYRA_MAX_SPEAKERS]; };
struct LyraReflection { float x, y, z, delay_ms, weight; };
void lyra_room_defaults(LyraRoom* room);
float lyra_room_rt60(const LyraRoom* room);
int32_t lyra_room_reflections_3d(const LyraRoom* room, const LyraAim3D* aim,
                                 uint32_t speaker, LyraReflection paths[LYRA_SURFACES]);
