// SPDX-License-Identifier: GPL-2.0-or-later
#include "canvas.h"
#include "finishes.h"
#include <algorithm>
#include <cmath>

namespace {
constexpr int tileSize(int id)
{
    return id==LYRA_BOOKSHELF || id==LYRA_METAL_ROOF || id==LYRA_LINEN || id==LYRA_WOOD ||
           id==LYRA_SLATS || id==LYRA_HARDWOOD || id==LYRA_TERRAZZO ? 384 : 192;
}
constexpr float tau = 6.28318531f;

float grain(unsigned x, unsigned y)
{
    unsigned n = x*0x1f123bb5u + y*0x5f356495u;
    n = (n^(n>>16))*0x7feb352du;
    n = (n^(n>>15))*0x846ca68bu;
    return (n>>16)/65535.f-.5f;
}

// Periodic noise at different scales so the repeat has no visible join.
float noise(float u, float v, int nx, int ny)
{
    const float x = u*nx, y = v*ny;
    const int i = int(x), j = int(y), a = (i+1)%nx, b = (j+1)%ny;
    auto smooth = [](float t) { return t*t*(3-2*t); };
    const float s = smooth(x-i), t = smooth(y-j);
    return (grain(i,j)*(1-s)+grain(a,j)*s)*(1-t)+(grain(i,b)*(1-s)+grain(a,b)*s)*t;
}

// Keep pigment separate from relief. Heights are in local texture texels.
struct Sample { float shade, height; unsigned pigment = 0; };

Sample bookshelf(int x,int y,float speck)
{
    // Two bays. Each shelf is made of short runs with different widths,
    // bindings and top edges, occasionally interrupted by a horizontal pile.
    constexpr unsigned cloth[] = {0x3d535b,0x995148,0xc1a37b,0x47594b,0x734338,0x394151,
                                  0xc8bba5,0x94673f,0x596d6e,0x673643,0x383335,0xa5806c};
    const int bay = x/192, shelf = y/64, a = x%192, b = y%64;
    const int seed = 13*shelf+7*bay;
    if (a<6 || b>=59) {
        const float grainLine = a<6 ? grain(a,y/19) : grain(x/25,b);
        return {18*grainLine+speck*8+(a==0 || b==59 ? 21 : 0),1.4f};
    }
    const Sample recess{speck*5-std::max(0,9-b)*1.6f,-1.5f,0x382a23};
    const int start = 6+int((grain(seed,3)+.5f)*3)*56;
    if (grain(seed,27)>-.04f && a>=start && a<start+56) {
        const int thickness = 7+seed%3, row = (58-b)/thickness;
        if (row>2+int((grain(seed,41)+.5f)*3)) return recess;
        const int edge = std::abs(a-start-27-int(grain(row,seed)*6));
        if (edge>22+int(grain(seed,row)*5)) return recess;
        const int t = (58-b)%thickness;
        if (!t) return {-9,-.4f,0x352823};
        if (t>1 && t<thickness-1 && edge<19) return {speck*16,.15f,0xbda988};
        return {speck*12,.4f,cloth[(row+seed)%std::size(cloth)]};
    }
    const int group = (a-6)/56, offset = (a-6)%56;
    const int run = group+seed*5;
    // Unequal spine widths with boundaries shared by adjacent volumes.
    const int count = 5+(run*7+3)%4;
    auto boundary = [&](int i) { return i*56/count+(i && i<count ? int(grain(run,i)*4) : 0); };
    int i = offset*count/56;
    if (offset<boundary(i)) --i;
    else if (offset>=boundary(i+1)) ++i;
    const int l = boundary(i), r = boundary(i+1), edge = std::min(offset-l,r-offset-1);
    const int id = run*11+i;
    const int top = 12+int(grain(run,31)*9+grain(id,23)*15);
    if (b<top) return recess;
    const auto color = cloth[int((grain(id,11)+.5f)*std::size(cloth))%std::size(cloth)];
    const float curve = (2.f*offset+1-l-r)/(r-l);
    float shade = speck*8-curve*curve*20;
    if (edge>0 && (b==top+4 || b==54) && id%3==1) shade += 56;
    if (edge>1 && b>top+7 && b<top+17 && id%4!=1 && b%3==0)
        shade += color>=0xa00000 ? -55 : 69;
    return {shade,.75f+.6f*grain(id,2)-curve*curve*.8f,color};
}

Sample timber(int id,int x,int y,float speck)
{
    const bool slat = id==LYRA_SLATS, floor = id==LYRA_HARDWOOD;
    if (floor) std::swap(x,y);
    const int width = slat || floor ? 24 : 32;
    const int course = x/width, a = x%width;
    if (slat && a<6) return {speck*18,-3,0x35302c};

    // Stagger two different lengths in each course, with the same board
    // continuing across the repeat boundary. Wall boards have no end joints.
    const int along = (y+course*79+int(grain(course,13)*64)+384)%384;
    const int joint = 192+int(grain(course,31)*132);
    const int seed = 2*course+int(floor && along>=joint);
    const float u = x/384.f, v = along/384.f;
    const float fibre = noise(u,v,241,13);
    float tone, depth;
    if (floor) {
        // Long, open oak pores and occasional short medullary rays.
        const float streak = noise(u,v,94,5);
        const float pores = std::max(0.f,fibre-.18f);
        const float flecks = std::max(0.f,noise(u,v,58,57)-.29f);
        tone = grain(seed,12)*49+streak*39+speck*13+flecks*94-pores*106;
        depth = .07f*streak-.32f*pores;
    } else {
        // Growth rings curve around an off-centre heart. Flattening the
        // annual bands into narrow latewood lines avoids printed stripes.
        const float bend = noise(u,v,23,4)*4+noise(u,v,49,9);
        const float cross = a+width*(grain(seed,17)*.84f-.5f)+bend;
        const float heart = 13*std::sin(tau*v);
        const float ring = std::sqrt(cross*cross+heart*heart)+noise(u,v,117,7)*1.6f;
        const float edge = .5f+.5f*std::sin(ring*1.36f);
        const float late = edge*edge*edge;
        tone = grain(seed,9)*35+noise(u,v,37,4)*31+fibre*27+speck*11+8-26*late;
        depth = .08f*fibre-.09f*late;
        if (ring<2.6f && !slat) tone -= (2.6f-ring)*19;
    }
    if (slat) {
        if (a==6 || a==23) depth -= .75f;
    } else if (!a || (floor && (!along || along==joint))) {
        tone -= 29;
        depth -= .43f;
    }
    return {tone,depth};
}

Sample terrazzo(int x,int y,float speck)
{
    // Two sizes of clipped stone fragments, flush with the cement matrix.
    // Offset the finer scatter so it also fills gaps between larger pieces.
    constexpr unsigned stone[] = {0xece0ce,0x987458,0x605d58,0xe5d4b6,0xb67259,0x898a7b,0xf6ebda,0x947f70};
    for (int size : {16,8}) {
        const int a = x+(size==8?3:0), b = y+(size==8?5:0);
        const int cells = 384/size, seed = (a/size)%cells+cells*((b/size)%cells)+size*193;
        const float radius = .29f+.26f*grain(seed,17);
        const float u = (a%size+.5f)/size-.5f-.29f*grain(seed,3);
        const float v = (b%size+.5f)/size-.5f-.29f*grain(seed,5);
        const float dx = u+grain(seed,7)*v, dy = v+grain(seed,11)*u;
        if (std::abs(dx)>.92f*radius || std::abs(dy)>.78f*radius ||
            std::abs(dx+dy)>radius || dx-dy>radius*.8f) continue;
        const auto n = unsigned((grain(seed,23)+.5f)*std::size(stone))%std::size(stone);
        return {speck*13+grain(seed,2)*15,.035f,stone[n]};
    }
    return {speck*18+noise(x/384.f,y/384.f,7,9)*9,speck*.08f};
}

Sample texel(int id, int x, int y)
{
    const int tile = tileSize(id);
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
    case LYRA_WOOD: case LYRA_HARDWOOD: case LYRA_SLATS: return timber(id,x,y,speck);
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
        const int edge = std::min({x%32,31-x%32,y%32,31-y%32});
        shade = grain(x/32,y/32)*20 + 8*std::sin(tau*(u+v)) - (edge==0 ? 24 : 0);
        height = edge==0 ? -1.25f : edge==1 ? -.25f : 0;
        break;
    }
    case LYRA_ACOUSTIC_PANEL: {
        // Four small cushions on each square foot of wrapped backing.
        const int side = tile/8;
        const float a = (x%side+.5f)*2/side-1, b = (y%side+.5f)*2/side-1;
        const float crown = (1-a*a*a*a)*(1-b*b*b*b);
        const float seam = (!(x%(2*side)) || !(y%(2*side))) ? 1.f : 0.f;
        height = 2.25f*crown-.7f*seam+.16f*speck;
        shade = 12*grain(x/side,y/side)+speck*23+noise(u,v,66,58)*12+14*(crown-1)-9*seam;
        break;
    }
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
        const int block = tile/2, pitch = block/4;
        if ((x/block+y/block)%2) std::swap(x,y);
        const float ridge = pitch*.5f-std::abs(x%pitch+.5f-pitch*.5f);
        const float end = std::min(y%block,block-1-y%block);
        height = std::min(ridge,1.5f*end)*.86f+speck*.32f;
        shade = 23*speck+height*3.6f-9;
        break;
    }
    case LYRA_BOOKSHELF: return bookshelf(x,y,speck);
    case LYRA_DIFFUSER: {
        const int a = x/12, b = y/12, depth = (a*a+b*b)%7;
        height = 1.25f*(6-depth);
        shade = 33-11.f*depth+speck*10;
        if (!(x%12) || !(y%12)) { height = -1; shade -= 29; }
        break;
    }
    case LYRA_BAMBOO: {
        const int stem = x/8, joint = (y+int((grain(stem,7)+.5f)*96))%96;
        const float radial = x%8-3.5f;
        shade = 34*grain(stem,1)+20*noise(u,v,80,4)+speck*10;
        height = -.095f*radial*radial;
        if (joint<4) { shade -= joint<2 ? 30.f : 7.f; height += .6f; }
        if (!(x%8)) shade -= 20;
        break;
    }
    case LYRA_LINEN: {
        // Loose warp, fine weft, scattered thicker yarns. Low-contrast
        // variation over a full drop prevents a repeating printed motif.
        const float warp = noise(u,v,152,7), weft = noise(u,v,6,176);
        const float slub = std::max(0.f,noise(u,v,120,28)-.34f);
        shade = 14*warp+11*weft+speck*20+58*slub+8*noise(u,v,11,4);
        height = .16f*(warp+weft)+.14f*speck+.7f*slub;
        break;
    }
    case LYRA_TERRAZZO: return terrazzo(x,y,speck);
    case LYRA_METAL_ROOF: {
        const int sheet = x/128, a = x%128, along = (y+sheet*64)%tile, b = along%192;
        const float finish = grain(sheet,along/192);
        const float rib = std::cos(tau*(a+.5f)*12/128);
        height = 1.28f*rib;
        shade = finish*38+rib*11+speck*10+17*noise(u,v,8,12)+11*noise(u,v,72,4);
        // Lapped edges, staggered end joints and pairs of capped fasteners.
        if (a<4) { height += 1.7f-.44f*a; shade += 14; }
        if (a>=126) shade -= 38;
        if (b<3) { height += 1.35f-.4f*b; shade += 16; }
        if (b>188) shade -= 38;
        const int dx = a%32-10, dy = b%96-9;
        if (dx*dx+dy*dy<=3) { shade -= 43; height += 1.1f; }
        break;
    }
    }
    return {shade,height};
}

// Bake the normal response once. Periodic differences and short-range
// occlusion keep highlights and shadows seamless across tile boundaries.
void relief(int id, std::vector<unsigned>& pixels, int lights)
{
    const auto& finish = roomFinishes[id];
    const int tile = tileSize(id);
    std::vector<Sample> samples(tile*tile);
    for (int y=0;y<tile;++y) for (int x=0;x<tile;++x) samples[y*tile+x] = texel(id,x,y);
    for (int y=0;y<tile;++y) for (int x=0;x<tile;++x) {
        const int p = y*tile+x;
        auto z = [&](int dx,int dy) { return samples[((y+tile+dy)%tile)*tile+(x+tile+dx)%tile].height; };
        const float dx = .5f*(z(1,0)-z(-1,0)), dy = .5f*(z(0,1)-z(0,-1));
        const float nz = 1/std::sqrt(1+dx*dx+dy*dy);
        const float slope[] = {dx,-dx,dy,-dy};
        const float horizon[] = {z(-3,0),z(3,0),z(0,-3),z(0,3)};
        const float recessed = .25f*(horizon[0]+horizon[1]+horizon[2]+horizon[3])-samples[p].height;
        const float base = samples[p].shade - std::clamp(recessed*19,0.f,62.f) + 32*(nz-1);
        const unsigned pigment = samples[p].pigment ? samples[p].pigment : finish.color;
        for (int i=0;i<lights;++i) {
            const float shadow = std::clamp((horizon[i]-samples[p].height-1.2f)*.38f,0.f,1.f);
            float shade = base+78*slope[i]*nz-38*shadow;
            if (finish.gloss>0 && id!=LYRA_GLASS) {
                const float half = std::max(0.f,(.8f+.6f*slope[i])*nz);
                const float fourth = half*half*half*half;
                shade += 115*finish.gloss*(1-shadow)*fourth*fourth*fourth*fourth;
            }
            auto channel = [&](int shift) { return unsigned(std::clamp(int((pigment>>shift)&255)+int(shade),0,255)); };
            pixels[i*tile*tile+p] = 0xff000000u | (channel(16)<<16) | (channel(8)<<8) | channel(0);
        }
    }
}
}

void Canvas::material(int id, Point origin, Point across, Point down, float width, float height, float light)
{
    const unsigned tile = tileSize(id);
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
    const auto& surface = roomFinishes[id];
    float w = width*tile/surface.width, h = height*tile/surface.height;
    if (id==LYRA_BOOKSHELF && height>=1.f) {
        // Built-in units meet the floor and wall edges with complete bays.
        w = std::max(1.f,std::round(2*width/surface.width))*(tile/2);
        h = std::round(6*height/surface.height)*(tile/6);
    }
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
        const float x = (.8f*(across.x-origin.x)+across.y-origin.y)/width;
        const float y = (.8f*(down.x-origin.x)+down.y-origin.y)/height;
        const float blend = std::abs(y)/(std::abs(x)+std::abs(y));
        const float top = light*blend;
        if (blend<1) layer(x<0?1:0,light*(1-blend)/(1-top));
        if (top>0) layer(y<0?3:2,top);
    }
    context->SetTransform(D2D1::Matrix3x2F::Identity());
}
