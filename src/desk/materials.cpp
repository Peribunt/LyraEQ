// SPDX-License-Identifier: GPL-2.0-or-later
#include "canvas.h"
#include "lyra_engine.h"
#include <algorithm>
#include <cmath>

namespace {
constexpr int tile = 192;
constexpr float tau = 6.28318531f;

float grain(unsigned x, unsigned y)
{
    unsigned n = x*0x1f123bb5u + y*0x5f356495u;
    n = (n^(n>>16))*0x7feb352du;
    n = (n^(n>>15))*0x846ca68bu;
    return (n>>16)/65535.f-.5f;
}

// Periodic noise at different scales, so a two-metre tile has no visible join.
float noise(float u, float v, int nx, int ny)
{
    const float x = u*nx, y = v*ny;
    const int i = int(x), j = int(y), a = (i+1)%nx, b = (j+1)%ny;
    auto smooth = [](float t) { return t*t*(3-2*t); };
    const float s = smooth(x-i), t = smooth(y-j);
    return (grain(i,j)*(1-s)+grain(a,j)*s)*(1-t)+(grain(i,b)*(1-s)+grain(a,b)*s)*t;
}

unsigned texel(int id, int x, int y)
{
    constexpr Color colors[] = {0x797874,0x9a958b,0x8f755c,0x566366,0x74726e,0x484746,
                                0x917359,0x858681,0x444443,0x926351,0x997b5c,0x676265};
    static_assert(std::size(colors)==LYRA_MATERIAL_COUNT);
    const float u = x/float(tile), v = y/float(tile), speck = grain(x,y);
    float shade = 0;
    switch (id) {
    case LYRA_DRYWALL:
        shade = speck*13 + noise(u,v,4,4)*9 + (x%96==0 ? -17 : x%96==1 ? 9 : 0);
        break;
    case LYRA_PLASTER:
        shade = 32*noise(u,v,6,5)+24*noise(u,v,22,18)+speck*26;
        break;
    case LYRA_WOOD: case LYRA_HARDWOOD: {
        if (id==LYRA_HARDWOOD) std::swap(x,y);
        const int board = x/16, along = (y+board*37)%tile;
        const float bend = noise(x/float(tile),v,8,3);
        shade = grain(board,along/96)*36 + 8*std::sin(x*1.9f+5*bend+1.5f*std::sin(tau*along/tile)) + speck*11;
        if (!(x%16) || (id==LYRA_HARDWOOD && !(along%96))) shade -= 58;
        else if (x%16==1) shade += 21;
        break;
    }
    case LYRA_GLASS: {
        shade = 67+speck*3;
        if (x%96==0) shade = -60;
        if (x%96==1) shade = 149;
        break;
    }
    case LYRA_CONCRETE: {
        const int a = x%96, b = y%64;
        shade = 29*noise(u,v,7,9)+speck*34+grain(x/96,y/64)*17;
        if (!a || !b) shade -= 33;
        const int dx = std::min(a,96-a)-10, dy = std::min(b,64-b)-10;
        if (dx*dx+dy*dy<=5) shade = dy==2 ? 28 : -69;
        break;
    }
    case LYRA_CARPET:
        shade = 43*speck+25*noise(u,v,64,64)+((x/3+y/3)%2?8:-8);
        break;
    case LYRA_TILE: {
        const int edge = std::min(x%32,y%32);
        shade = grain(x/32,y/32)*20 + 8*std::sin(tau*(u+v)) + (edge<2 ? -65 : edge==2 ? 40 : 0);
        break;
    }
    case LYRA_ACOUSTIC_PANEL:
        shade = speck*24 + (x%8<3 ? -43 : x%8==3 ? 40 : 5) + (y%96<2 ? -25 : 0);
        break;
    case LYRA_BRICK: {
        const int a = (x+(y/12%2)*16)%tile;
        shade = grain(a/32,y/12)*40+speck*32 + noise(u,v,24,16)*22;
        if (a%32<2 || y%12<2) shade = 48+speck*14;
        else if (a%32==2 || y%12==2) shade -= 31;
        break;
    }
    case LYRA_CORK:
        shade = noise(u,v,38,46)*75 + 35*noise(u,v,11,14) + speck*49;
        if (shade < -23) shade -= 25;
        break;
    case LYRA_CURTAIN: {
        const float fold = tau*(u*7+.18f*std::sin(tau*u)+.045f*std::sin(tau*(v+u)));
        shade = 34*std::sin(fold)+16*std::sin(2*fold)+speck*16;
        break;
    }
    }
    const auto channel = [&](int shift) { return unsigned(std::clamp(int((colors[id]>>shift)&255)+int(shade),0,255)); };
    return 0xff000000u | (channel(16)<<16) | (channel(8)<<8) | channel(0);
}
}

void Canvas::material(int id, Point origin, Point across, Point down, float width, float height, float light)
{
    if (finishes.empty()) finishes.resize(LYRA_MATERIAL_COUNT);
    auto& finish = finishes[id];
    if (!finish) {
        std::vector<unsigned> pixels(tile*tile);
        for (int y=0; y<tile; ++y) for (int x=0; x<tile; ++x) pixels[y*tile+x] = texel(id,x,y);
        Ptr<ID2D1Bitmap1> bitmap;
        const auto format = D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_NONE,
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM,D2D1_ALPHA_MODE_IGNORE));
        const auto wrap = D2D1::BitmapBrushProperties1(D2D1_EXTEND_MODE_WRAP,D2D1_EXTEND_MODE_WRAP,
                                                        D2D1_INTERPOLATION_MODE_ANISOTROPIC);
        if (FAILED(context->CreateBitmap({tile,tile},pixels.data(),tile*4,&format,bitmap.GetAddressOf())) ||
            FAILED(context->CreateBitmapBrush(bitmap.Get(),&wrap,nullptr,finish.GetAddressOf()))) {
            frameFailed = true;
            return;
        }
    }
    // One brush coordinate system for both the samples and projected walls.
    const float w = width*(tile/2), h = height*(tile/2);
    context->SetTransform(D2D1::Matrix3x2F((across.x-origin.x)/w,(across.y-origin.y)/w,
        (down.x-origin.x)/h,(down.y-origin.y)/h,origin.x,origin.y));
    finish->SetOpacity(id==LYRA_GLASS ? light*.22f : light);
    context->FillRectangle(D2D1::RectF(0,0,w,h),finish.Get());
    context->SetTransform(D2D1::Matrix3x2F::Identity());
}
