// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "lyra_engine.h"

namespace acoustics {
struct RoomPreset {
    const wchar_t* name;
    LyraRoom room;
    float beamWidth, trimDb;
    const LyraAim3D* aim = nullptr; // Fixed cabinet angles instead of listener tracking.
};

// Metres from the front wall, with a centred listener and a mirrored stereo pair.
constexpr LyraRoom layout(float w, float d, float h, int side, int front, int back, int floor, int ceiling,
                          float leftX, float speakerY, float listenerY, int order, float limit, float z = 1.2f)
{
    return {w,d,h,20,{side,side,front,back,floor,ceiling},order,limit,0,w/2,listenerY,
            {{leftX,speakerY,z,0,1},{w-leftX,speakerY,z,0,1}},1};
}

// Extra mains repeat the stereo channels at a lower level. Woofers must
// follow all mains in the live room mapping.
constexpr LyraRoom fills(LyraRoom r,float x,float y,float z,float db)
{
    r.speakers[r.speakerCount++] = {x,y,z,db,1};
    r.speakers[r.speakerCount++] = {r.width-x,y,z,db,1};
    return r;
}

constexpr LyraRoom bass(LyraRoom r,float x,float y,float hz,float db)
{
    r.wooferLowpassHz = hz;
    r.speakers[r.speakerCount++] = {x,y,.35f,db,1};
    r.wooferCount = 1;
    if (x!=r.width/2) {
        r.speakers[r.speakerCount++] = {r.width-x,y,.35f,db,1};
        ++r.wooferCount;
    }
    return r;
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
    {L"Listening room", layout(5,4,2.7f, LYRA_DRYWALL,LYRA_WOOD,LYRA_PLASTER,LYRA_CARPET,LYRA_PLASTER,
                               1.25f,1,2,4,145), 90,-3},
    {L"Vocal booth", layout(2.4f,2,2.3f, LYRA_ACOUSTIC_PANEL,LYRA_FOAM,LYRA_FELT,LYRA_CARPET,LYRA_ACOUSTIC_PANEL,
                            .74f,.36f,1.14f,2,45,1.28f), 65,-2},
    {L"Wood studio", bass(layout(7,5.8f,3.2f, LYRA_WOOD,LYRA_BAMBOO,LYRA_SLATS,LYRA_HARDWOOD,LYRA_ACOUSTIC_PANEL,
                                 1.88f,1,3.5f,4,165,1.3f),3.5f,.65f,72,-8), 85,-5},
    {L"Concert hall", fills(layout(14,19,6, LYRA_PLASTER,LYRA_WOOD,LYRA_DIFFUSER,LYRA_HARDWOOD,LYRA_SLATS,
                                   3.5f,3.2f,12.92f,6,300,2.4f),1.4f,9.6f,3.2f,-11), 105,-12},
    {L"Nearfield desk", layout(3.2f,3.8f,2.45f, LYRA_DRYWALL,LYRA_FOAM,LYRA_BOOKSHELF,LYRA_WOOL_RUG,LYRA_PLASTER,
                               1,.55f,1.59f,2,65,1.1f), 70,-2},
    {L"Cozy den", bass(layout(4.2f,5.4f,2.6f, LYRA_LINEN,LYRA_WOOD,LYRA_CURTAIN,LYRA_WOOL_RUG,LYRA_PLASTER,
                              .9f,.8f,3,3,110,1.05f),2.1f,.48f,75,-9), 100,-4},
    {L"Mix room", bass(layout(4.8f,6.2f,2.9f, LYRA_FELT,LYRA_ACOUSTIC_PANEL,LYRA_DIFFUSER,LYRA_PARQUET,LYRA_SLATS,
                              1.4f,.65f,2.38f,4,125),1.2f,4.95f,80,-12), 75,-5},
    {L"Vinyl lounge", layout(5.6f,7.2f,3, LYRA_BOOKSHELF,LYRA_WOOD,LYRA_CORK,LYRA_PARQUET,LYRA_PLASTER,
                             1.15f,1,4,4,160,1), 110,-4},
    {L"Brick loft", bass(layout(8.4f,10.5f,4.4f, LYRA_BRICK,LYRA_GLASS,LYRA_BOOKSHELF,LYRA_HARDWOOD,LYRA_METAL_ROOF,
                                1.9f,1.45f,5.6f,5,220,1.55f),1.35f,1,68,-11), 95,-8},
    {L"Home cinema", bass(fills(layout(6.4f,9,3.3f, LYRA_SLATS,LYRA_CURTAIN,LYRA_FELT,LYRA_CARPET,LYRA_ACOUSTIC_PANEL,
                                       .95f,.85f,5.4f,4,155,1.45f),.65f,7.25f,1.85f,-9),2.1f,.48f,80,-10), 80,-9},
    {L"Jazz club", bass(layout(9,12,3.8f, LYRA_BRICK,LYRA_CURTAIN,LYRA_SLATS,LYRA_PARQUET,LYRA_WOOD,
                               1.8f,1.7f,7,5,235,1.65f),4.5f,1.3f,90,-7), 100,-9},
    {L"Recital hall", layout(12,16,5.6f, LYRA_DIFFUSER,LYRA_SLATE,LYRA_CURTAIN,LYRA_PARQUET,LYRA_SLATS,
                             2.4f,2.5f,9.6f,6,320,1.8f), 120,-11},
    {L"Glass room", glassRoom, 0,0,&glassAim}
};
}
