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

constexpr Color colors[] = {0x797874,0x9a958b,0x8f755c,0x566366,0x74726e,0x484746,
                                0x917359,0x858681,0x444443,0x926351,0x997b5c,0x676265,
                                0x525c64,0x986a47,0x884d44,0x416461,0x373942,0xab825b,
                                0x72503b,0xb8976b,0xc29c62,0xbcb09c,0xaba297,0x8b9aa6};
static_assert(std::size(colors)==LYRA_MATERIAL_COUNT);

// Keep pigment separate from height: dark markings need not be indentations.
// Heights are measured in texels, at 96 texels per metre.
struct Sample { float shade, height; };

Sample texel(int id, int x, int y)
{
    const float u = x/float(tile), v = y/float(tile), speck = grain(x,y);
    float shade = 0, height = 0;
    switch (id) {
    case LYRA_DRYWALL:
        shade = speck*13 + noise(u,v,4,4)*9 + (x%96==0 ? -17 : x%96==1 ? 9 : 0);
        height = .15f*speck - (x%96==0 ? .35f : 0);
        break;
    case LYRA_PLASTER:
        shade = 32*noise(u,v,6,5)+24*noise(u,v,22,18)+speck*26;
        height = .025f*shade;
        break;
    case LYRA_WOOD: case LYRA_HARDWOOD: {
        if (id==LYRA_HARDWOOD) std::swap(x,y);
        const int board = x/16, along = (y+board*37)%tile;
        const float bend = noise(x/float(tile),v,8,3);
        shade = grain(board,along/96)*36 + 8*std::sin(x*1.9f+5*bend+1.5f*std::sin(tau*along/tile)) + speck*11;
        height = .13f*std::sin(x*1.9f+5*bend)+.1f*speck;
        if (!(x%16) || (id==LYRA_HARDWOOD && !(along%96))) { shade -= 37; height -= .95f; }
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
        height = speck*.36f;
        if (!a || !b) { shade -= 22; height -= .85f; }
        const int dx = std::min(a,96-a)-10, dy = std::min(b,64-b)-10;
        if (dx*dx+dy*dy<=5) { shade = -46; height = -1.5f; }
        break;
    }
    case LYRA_CARPET:
        shade = 43*speck+25*noise(u,v,64,64)+((x/3+y/3)%2?8:-8);
        height = shade*.026f;
        break;
    case LYRA_TILE: {
        const int edge = std::min(x%32,y%32);
        shade = grain(x/32,y/32)*20 + 8*std::sin(tau*(u+v)) - (edge<2 ? 38 : 0);
        height = edge<2 ? -1.5f : 0;
        break;
    }
    case LYRA_ACOUSTIC_PANEL:
        height = (x%8<3 || y%96<2 ? -2.2f : 0) + speck*.22f;
        shade = speck*24 + (height<-.5f ? -19 : 10);
        break;
    case LYRA_BRICK: {
        const int a = (x+(y/12%2)*16)%tile;
        shade = grain(a/32,y/12)*40+speck*32 + noise(u,v,24,16)*22;
        height = .013f*shade + speck*.43f;
        if (a%32<2 || y%12<2) { shade = 53+speck*14; height = -1.65f; }
        break;
    }
    case LYRA_CORK:
        shade = noise(u,v,38,46)*75 + 35*noise(u,v,11,14) + speck*49;
        if (shade < -23) shade -= 25;
        height = shade*.02f;
        break;
    case LYRA_CURTAIN: {
        const float fold = tau*(u*7+.18f*std::sin(tau*u)+.045f*std::sin(tau*(v+u)));
        height = 4.5f*std::sin(fold)+.9f*std::sin(2*fold);
        shade = 5*height+speck*16;
        break;
    }
    case LYRA_SLATE: {
        const int a = (x+23*(y/16))%tile;
        shade = 45*grain(a/64,y/16)+39*noise(u,v,7,39)+speck*28;
        height = 1.4f*grain(a/64,y/16)+.025f*shade;
        if (!(y%16) || !(a%64)) { shade -= 32; height = -2; }
        break;
    }
    case LYRA_PARQUET: {
        const bool cross = (x/32+y/32)%2;
        if (cross) std::swap(x,y);
        shade = 46*grain(x/8,y/32)+25*noise(x/float(tile),y/float(tile),64,5)+speck*14;
        height = .009f*shade;
        if (!(x%8) || !(y%32)) { shade -= 28; height -= 1; }
        break;
    }
    case LYRA_WOOL_RUG: {
        const int diamond = std::abs(x%48-24)+std::abs(y%48-24);
        shade = speck*53 + (y%2?7:-7) + (diamond<8 || std::abs(diamond-24)<3 ? 63 : 0);
        height = .75f*speck + (shade>30 ? .55f : 0);
        break;
    }
    case LYRA_FELT:
        shade = speck*41 + 14*noise(u,v,20,20) + 32*grain(x/48,y/48);
        height = speck*.45f;
        if (!(x%48) || !(y%48)) { shade -= 24; height -= 1.85f; }
        break;
    case LYRA_FOAM: {
        const int dx = x%16-8, dy = y%16-8;
        height = 8.f-std::max(std::abs(dx),std::abs(dy));
        shade = 20*speck + 4*height;
        break;
    }
    case LYRA_SLATS:
        shade = 24*grain(x/12,0)+speck*14+12*noise(u,v,72,3);
        if (x%12<4) { shade = -85+speck*12; height = -3; }
        else height = x%12==4 || x%12==11 ? -.6f : .12f*speck;
        break;
    case LYRA_BOOKSHELF: {
        const int a = (x+7*(y/32))%tile, b = y%32;
        const float book = grain(a/6,y/32);
        shade = 91*book+speck*11;
        height = 1.4f+book*2-.12f*(a%6-3)*(a%6-3);
        if (b>=29) { shade = 18; height = 3; }
        else if (b<6+book*9 || !(a%6)) { shade = -51; height = -1; }
        else if (b==23 || b==12) shade += 40;
        break;
    }
    case LYRA_DIFFUSER: {
        const int a = x/12, b = y/12, depth = (a*a+b*b)%7;
        height = 1.25f*(6-depth);
        shade = 33-11.f*depth+speck*10;
        if (!(x%12) || !(y%12)) { height = -1; shade -= 29; }
        break;
    }
    case LYRA_BAMBOO:
        shade = 36*grain(x/8,1)+24*noise(u,v,80,4)+speck*11;
        if ((y+37*(x/8))%96<3) shade -= 38;
        height = -.08f*(x%8-4)*(x%8-4);
        if (!(x%8)) shade -= 23;
        break;
    case LYRA_LINEN:
        shade = 28*noise(u,v,14,3)+speck*22+(x%3?6:-12)+(y%3?4:-8);
        height = .012f*shade;
        break;
    case LYRA_TERRAZZO: {
        const float chip = noise(u,v,37,42);
        shade = speck*19 + (chip<-.26f ? -76 : chip>.22f ? 51 : 0);
        if (!(x%96) || !(y%96)) { shade -= 26; height = -.8f; }
        break;
    }
    case LYRA_METAL_ROOF: {
        // Sinusoidal ribs: a narrow highlight rolls into a broad shaded trough.
        const float angle = tau*u*12;
        height = 2.7f*std::cos(angle);
        shade = 10*height+speck*8;
        if (x%48==0 && y%96==48) { shade = -55; height += .7f; }
        break;
    }
    }
    return {shade,height};
}

// Bake the normal response once. Periodic differences and short-range
// occlusion keep highlights and shadows seamless across tile boundaries.
void relief(int id, std::vector<unsigned>& pixels, int lights)
{
    std::vector<Sample> samples(tile*tile);
    for (int y=0;y<tile;++y) for (int x=0;x<tile;++x) samples[y*tile+x] = texel(id,x,y);
    for (int y=0;y<tile;++y) for (int x=0;x<tile;++x) {
        const int p = y*tile+x;
        auto z = [&](int dx,int dy) { return samples[((y+tile+dy)%tile)*tile+(x+tile+dx)%tile].height; };
        const float dx = .5f*(z(1,0)-z(-1,0)), dy = .5f*(z(0,1)-z(0,-1));
        const float nz = 1/std::sqrt(1+dx*dx+dy*dy);
        const float slope[] = {dx,-dx,dy,-dy};
        const float recessed = .25f*(z(-3,0)+z(3,0)+z(0,-3)+z(0,3))-samples[p].height;
        const float base = samples[p].shade - std::clamp(recessed*16,0.f,56.f) + 26*(nz-1);
        for (int i=0;i<lights;++i) {
            float shade = base+65*slope[i]*nz;
            if (id==LYRA_METAL_ROOF || id==LYRA_TILE) {
                const float half = std::max(0.f,(.8f+.6f*slope[i])*nz);
                const float fourth = half*half*half*half;
                shade += 89*fourth*fourth*fourth*fourth;
            }
            auto channel = [&](int shift) { return unsigned(std::clamp(int((colors[id]>>shift)&255)+int(shade),0,255)); };
            pixels[i*tile*tile+p] = 0xff000000u | (channel(16)<<16) | (channel(8)<<8) | channel(0);
        }
    }
}
}

void Canvas::material(int id, Point origin, Point across, Point down, float width, float height, float light)
{
    if (finishes.empty()) finishes.resize(LYRA_MATERIAL_COUNT);
    auto& finish = finishes[id];
    if (!finish[0]) {
        const int lights = id==LYRA_GLASS ? 1 : 4;
        std::vector<unsigned> pixels(lights*tile*tile);
        relief(id,pixels,lights);
        const auto format = D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_NONE,
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM,D2D1_ALPHA_MODE_IGNORE));
        const auto wrap = D2D1::BitmapBrushProperties1(D2D1_EXTEND_MODE_WRAP,D2D1_EXTEND_MODE_WRAP,
                                                        D2D1_INTERPOLATION_MODE_ANISOTROPIC);
        for (int i=0;i<lights;++i) {
            Ptr<ID2D1Bitmap1> bitmap;
            if (FAILED(context->CreateBitmap({tile,tile},pixels.data()+i*tile*tile,tile*4,&format,bitmap.GetAddressOf())) ||
                FAILED(context->CreateBitmapBrush(bitmap.Get(),&wrap,nullptr,finish[i].GetAddressOf()))) {
                finish = {};
                frameFailed = true;
                return;
            }
        }
    }
    // One brush coordinate system for both the samples and projected walls.
    const float w = width*(tile/2), h = height*(tile/2);
    context->SetTransform(D2D1::Matrix3x2F((across.x-origin.x)/w,(across.y-origin.y)/w,
        (down.x-origin.x)/h,(down.y-origin.y)/h,origin.x,origin.y));
    auto layer = [&](int i,float opacity) {
        finish[i]->SetOpacity(opacity);
        context->FillRectangle(D2D1::RectF(0,0,w,h),finish[i].Get());
    };
    if (id==LYRA_GLASS) layer(0,light*.22f);
    else {
        // Project an upper-left key onto the two surface tangents as the
        // camera orbits. Compensate source-over so ghost walls stay translucent.
        const float x = (.8f*(across.x-origin.x)+across.y-origin.y)/w;
        const float y = (.8f*(down.x-origin.x)+down.y-origin.y)/h;
        const float blend = std::abs(y)/(std::abs(x)+std::abs(y));
        const float top = light*blend;
        if (blend<1) layer(x<0?1:0,light*(1-blend)/(1-top));
        if (top>0) layer(y<0?3:2,top);
    }
    context->SetTransform(D2D1::Matrix3x2F::Identity());
}
