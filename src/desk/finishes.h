// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "lyra_engine.h"
#include <iterator>

// One repeat of the procedural texture, in metres. Optical response is
// independent of the sound absorption and scattering in room_materials.h.
struct Finish {
    unsigned color;
    float width, height;
    float diffuse, gloss, mirror;
};

inline constexpr float panelSide = .3048f;
inline constexpr Finish roomFinishes[] = {
    // pigment     repeat (m)     diffuse  gloss  mirror
    {0x797874, 2.44f, 2.44f,       .78f, .03f, 0},     // Drywall, 1.22 m sheets
    {0x9a958b, 1.20f, 1.20f,       .86f, .04f, 0},     // Plaster
    {0x996842, 1.44f, 2.80f,       .52f, .05f, 0},     // Wood, 120 mm boards
    {0x566366, 2.00f, 2.00f,       .18f, .96f, .32f}, // Glass
    {0x74726e, 1.20f, 1.20f,       .62f, .04f, 0},     // Concrete
    {0x484746,  .48f,  .48f,       .19f, 0,    0},     // Carpet
    {0xb18a60, 3.20f, 1.92f,       .50f, .16f, .018f}, // Hardwood, 120 mm courses
    {0x858681, 1.80f, 1.80f,       .62f, .78f, .17f}, // Glazed tile, 300 mm
    {0x555555, 4*panelSide, 4*panelSide, .14f, 0, 0}, // Four upholstered faces per 12-inch backing
    {0x926351, 1.22f, 1.08f,       .48f, .02f, 0},     // Brick including mortar, 203 × 67.5 mm
    {0x997b5c,  .60f,  .60f,       .39f, .02f, 0},     // Cork
    {0x676265,  .98f, 2.40f,       .24f, 0,    0},     // Curtain
    {0x525c64, 1.20f, 1.20f,       .36f, .14f, 0},     // Slate, 400 × 100 mm
    {0x986a47, 1.20f, 1.20f,       .49f, .36f, .05f}, // Parquet
    {0x884d44,  .80f,  .80f,       .22f, 0,    0},     // Wool
    {0x416461, 1.20f, 1.20f,       .16f, 0,    0},     // Felt
    {0x393b44, 1.00f, 1.00f,       .09f, 0,    0},     // Foam, 125 mm wedges
    {0xb68658, 1.28f, 2.80f,       .43f, .08f, 0},     // 60 mm oak slats, 20 mm felt gaps
    {0x815a3e, 1.60f, 1.92f,       .37f, .08f, 0},     // Two 800 mm bookcases, 320 mm shelves
    {0xb8976b,  .96f,  .96f,       .54f, .12f, 0},     // Diffuser, 60 mm wells
    {0xc29c62, 1.20f,  .88f,       .56f, .26f, 0},     // Bamboo, 50 mm culms
    {0xbcb09c, 1.60f, 2.40f,       .53f, 0,    0},     // Linen
    {0xcfc0ab, 1.92f, 1.92f,       .65f, .34f, .05f}, // Honed terrazzo
    {0x82939d, 2.7432f, 3.00f,     .31f, .70f, 0},     // Three 36-inch sheets, 3-inch pitch
};
static_assert(std::size(roomFinishes)==LYRA_MATERIAL_COUNT);
