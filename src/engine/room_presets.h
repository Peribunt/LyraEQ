// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "lyra_engine.h"

namespace acoustics {
struct RoomPreset {
    const wchar_t* name;
    LyraRoom room;
    const LyraAim3D* aim = nullptr; // Otherwise point each source at the listener.
};

// Metres from the front wall, with a centred listener and a mirrored stereo pair.
constexpr LyraRoom layout(float w, float d, float h, int side, int front, int back, int floor, int ceiling,
                          float leftX, float speakerY, float listenerY, int order, float limit, float z = 1.2f)
{
    return {w,d,h,20,{side,side,front,back,floor,ceiling},order,limit,0,w/2,listenerY,
            {{leftX,speakerY,z,0,1},{w-leftX,speakerY,z,0,1}},1};
}

// The two rear woofers share a mono low-pass. Keep the cabinets' toe-in
// and tilt independent of the listener's slightly off-center position.
inline constexpr LyraRoom glassRoom{
    4,4,3,20,{LYRA_GLASS,LYRA_GLASS,LYRA_GLASS,LYRA_GLASS,LYRA_ACOUSTIC_PANEL,LYRA_ACOUSTIC_PANEL},
    5,180,0,2,2.13f,
    {{1,1,1.2f,0,1},{3,1,1.2f,0,1},{1,3,.5f,0,1},{3,3,.5f,0,1}},
    1,4,2,80
};
inline constexpr LyraAim3D glassAim{
    {150.124f,-150.124f,56.22738f,-56.22738f},{},{0,0,25.05977f,25.05977f}
};

inline constexpr RoomPreset rooms[] = {
    {L"Listening room", layout(5,4,2.7f, LYRA_DRYWALL,LYRA_DRYWALL,LYRA_DRYWALL,LYRA_CARPET,LYRA_PLASTER,
                               1.25f,1,2,4,250)},
    {L"Vocal booth", layout(2.4f,2,2.3f, LYRA_ACOUSTIC_PANEL,LYRA_ACOUSTIC_PANEL,LYRA_ACOUSTIC_PANEL,LYRA_CARPET,LYRA_ACOUSTIC_PANEL,
                            .6f,.5f,1,2,250)},
    {L"Wood studio", layout(7,5.8f,3.2f, LYRA_WOOD,LYRA_WOOD,LYRA_WOOD,LYRA_HARDWOOD,LYRA_ACOUSTIC_PANEL,
                            1.75f,1.45f,2.9f,4,250)},
    {L"Concert hall", layout(14,19,6, LYRA_PLASTER,LYRA_PLASTER,LYRA_PLASTER,LYRA_HARDWOOD,LYRA_WOOD,
                             3.5f,4.75f,12.92f,6,250)},
    {L"Nearfield desk", layout(3.2f,3.8f,2.45f, LYRA_DRYWALL,LYRA_FOAM,LYRA_BOOKSHELF,LYRA_WOOL_RUG,LYRA_PLASTER,
                               1,.55f,1.59f,2,65,1.1f)},
    {L"Cozy den", layout(4.2f,5.4f,2.6f, LYRA_DRYWALL,LYRA_WOOD,LYRA_CURTAIN,LYRA_WOOL_RUG,LYRA_PLASTER,
                         .9f,.8f,3,3,110)},
    {L"Mix room", layout(4.8f,6.2f,2.9f, LYRA_FELT,LYRA_ACOUSTIC_PANEL,LYRA_DIFFUSER,LYRA_PARQUET,LYRA_SLATS,
                         1.4f,.65f,2.38f,4,125)},
    {L"Vinyl lounge", layout(5.6f,7.2f,3, LYRA_BOOKSHELF,LYRA_WOOD,LYRA_CORK,LYRA_PARQUET,LYRA_PLASTER,
                             1.15f,1,4,4,160,1)},
    {L"Brick loft", layout(8.4f,10.5f,4.4f, LYRA_BRICK,LYRA_GLASS,LYRA_BOOKSHELF,LYRA_HARDWOOD,LYRA_METAL_ROOF,
                           1.9f,1.45f,5.6f,5,220)},
    {L"Home cinema", layout(6.4f,9,3.3f, LYRA_SLATS,LYRA_CURTAIN,LYRA_FELT,LYRA_CARPET,LYRA_ACOUSTIC_PANEL,
                            .95f,.85f,5.4f,4,155,1.45f)},
    {L"Jazz club", layout(9,12,3.8f, LYRA_BRICK,LYRA_CURTAIN,LYRA_SLATS,LYRA_PARQUET,LYRA_WOOD,
                          1.8f,1.7f,7,5,235,1.65f)},
    {L"Recital hall", layout(12,16,5.6f, LYRA_DIFFUSER,LYRA_SLATE,LYRA_CURTAIN,LYRA_PARQUET,LYRA_SLATS,
                             2.4f,2.5f,9.6f,6,320,1.8f)},
    {L"Glass room", glassRoom, &glassAim}
};
}
