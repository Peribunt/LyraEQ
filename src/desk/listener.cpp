// SPDX-License-Identifier: GPL-2.0-or-later
#include "listener.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <stdexcept>

namespace portrait {
namespace {
constexpr float pi = 3.14159265f;
constexpr int side = 2*pixels;
Vec operator-(Vec a,Vec b) { return {a.x-b.x,a.y-b.y,a.z-b.z}; }
Vec unit(Vec v) { return v*(1/std::sqrt(std::max(.0000001f,dot(v,v)))); }
Vec cross(Vec a,Vec b) { return {a.y*b.z-a.z*b.y,a.z*b.x-a.x*b.z,a.x*b.y-a.y*b.x}; }
float sq(float x) { return x*x; }
constexpr Vec ivory{238,235,223}, leather{47,48,52}, alloy{207,204,193};
struct Vertex { Vec p, color, normal{}; };
struct Surface {
    int columns;
    std::vector<Vertex> points;
    template<typename F> Surface(int around,int rows,F make) : columns(around+1) {
        points.reserve(columns*(rows+1));
        for (int i=0;i<=rows;++i) for (int j=0;j<=around;++j)
            points.push_back(make(j*2*pi/around,float(i)/rows));
        for (int i=0;i<=rows;++i) for (int j=0;j<=around;++j) {
            const int k = i*columns+j;
            const Vec dx = points[k+(j==around?1-around:1)].p-points[k-(j?1:1-around)].p;
            const Vec dy = points[k+(i<rows?columns:0)].p-points[k-(i?columns:0)].p;
            points[k].normal = unit(cross(dy,dx));
        }
    }
};
using Mesh = std::vector<Surface>;

// One contact model for the hardware and the part of the scan it presses on.
// Coordinates run across the ears (x), toward the face (y) and up (z).
struct Fit {
    bool onEar;
    float span = onEar ? 11.55f : 11.95f;
    float hinge = onEar ? 3.05f : 4.65f;
    float rise = 14.1f-hinge;
    float height = onEar ? 4.2f : 6.1f;
    float width = onEar ? 3.9f : 4.95f;
    float cap = onEar ? 12.75f : 13.7f;

    static float center(float z) { return -.75f+.09f*z; }
    static float padding(float c) { return .74f+.36f*c; }
    static float strap(float c) { return 1.25f+1.28f*c; }
    static float tilt(float y,float z) { return .24f*(z+.55f)-.12f*(y+.75f); }
    static float ease(float t) {
        t=std::clamp(t,0.f,1.f);
        return t*t*(3-2*t);
    }

    Vec compress(Vec p) const {
        const float y=p.y-center(p.z);
        if (std::abs(y)>width*1.25f) return p;
        // The ear pads hold back the lower curls. Ease out beyond the seam
        // instead of cutting a cylindrical hole around each ear.
        const float pad=sq(y/width)+sq((p.z+.55f)/height);
        if (pad<1.5f) {
            const float depth=std::abs(p.x)-(9.15f+tilt(p.y,p.z));
            if (depth>0) p.x-=std::copysign(depth*ease((1.5f-pad)/.78f),p.x);
        }
        const float dz=p.z-hinge;
        if (dz<=0) return p;
        // Project radially onto the inside of the same elliptical arch used
        // below. Retain a little relief and feather into the uncovered hair.
        const float r=std::sqrt(sq(p.x/span)+sq(dz/rise));
        if (r<.8f) return p;
        const float c=dz/(rise*r);
        const float weight=ease((strap(c)+1.85f-std::abs(y))/2.25f);
        const float distance=std::sqrt(sq(p.x)+sq(dz));
        const float depth=distance*(1-1/r)+padding(c);
        if (depth>0 && weight>0) {
            const float scale=1-.89f*weight*depth/distance;
            p.x*=scale;
            p.z=hinge+dz*scale;
        }
        return p;
    }
};

// SMK KAS2232, cropped at the jaw, aligned to the ears and simplified.
// The embedded mesh starts with a 16-bit vertex count, followed by packed
// vertices and 16-bit triangle indices. Keep indices in the resource itself.
struct Sculpture {
    struct Packed { int16_t x,y,z; int8_t nx,ny,nz; uint8_t occlusion; };
    const Packed* vertices;
    std::vector<Vertex> points;
    const uint16_t* indices;
    size_t count;

    Sculpture() {
        static_assert(sizeof(Packed)==10);
        const auto resource=FindResourceW(nullptr,L"DAVID",RT_RCDATA);
        const auto size=SizeofResource(nullptr,resource);
        const auto data=static_cast<const uint16_t*>(LockResource(LoadResource(nullptr,resource)));
        if (!data || size<sizeof(uint16_t)) throw std::runtime_error("Missing listener mesh");
        const auto n=data[0];
        const size_t offset=sizeof(uint16_t)+n*sizeof(Packed);
        if (size<=offset || (size-offset)%6) throw std::runtime_error("Invalid listener mesh");
        vertices=reinterpret_cast<const Packed*>(data+1);
        indices=data+offset/sizeof(uint16_t);
        count=(size-offset)/sizeof(uint16_t);
        if (*std::max_element(indices,indices+count)>=n) throw std::runtime_error("Invalid listener index");
        points.resize(n);
        for (int i=0;i<n;++i) points[i].color=ivory*(vertices[i].occlusion/255.f);
    }

    void fit(const Fit* band) {
        // Always start with the original scan, including when taking them off.
        for (size_t i=0;i<points.size();++i) {
            const auto& v=vertices[i];
            const Vec p{v.x/1024.f,v.y/1024.f,v.z/1024.f};
            const Vec n{v.nx/127.f,v.ny/127.f,v.nz/127.f};
            auto& out=points[i];
            out.p=band ? band->compress(p) : p;
            out.normal=n;
            const Vec shift=out.p-p;
            if (dot(shift,shift)<.00001f) continue;
            // Transform the scan's smooth tangent plane with the curls.
            const Vec u=unit(cross(n,std::abs(n.z)<.9f ? Vec{0,0,1} : Vec{0,1,0}))*.04f;
            const Vec w=cross(n,u);
            out.normal=unit(cross(band->compress(p+u)-out.p,band->compress(p+w)-out.p));
        }
    }
};

void oval(Mesh& mesh,Vec center,Vec radius,Vec color,float slope=0)
{
    mesh.emplace_back(28,14,[=](float a,float t) {
        const float b = pi*(t-.5f);
        const Vec d{radius.x*std::sin(a)*std::cos(b),radius.y*std::cos(a)*std::cos(b),radius.z*std::sin(b)};
        return Vertex{center+d+Vec{slope*(.24f*d.z-.12f*d.y),0,0},color};
    });
}
Mesh headset(Headphones style, Sculpture& head)
{
    Mesh mesh;
    const bool onEar = style==Headphones::OnEar, open = style==Headphones::Open;
    const bool buds = style==Headphones::Buds, inEar = style==Headphones::InEar;
    const Fit fit{onEar};
    head.fit(buds || inEar || style==Headphones::None ? nullptr : &fit);
    if (style==Headphones::None) return mesh;
    for (float s : {-1.f,1.f}) {
        if (buds || inEar) {
            const float x=s>0?8.55f:-9.8f;
            oval(mesh,{x,-.35f,-.65f},{1.6f,1.55f,1.95f},buds?ivory:Vec{90,160,175});
            if (buds) oval(mesh,{x+1.1f*s,.05f,-2.7f},{.65f,.72f,2.65f},ivory);
            oval(mesh,{x+1.5f*s,-.35f,-.3f},{.22f,.75f,.48f},leather);
            continue;
        }
        // Concentric cushion, bezel and cap. Open cups expose a vented grille.
        mesh.emplace_back(64,32,[=](float a,float t) {
            static constexpr float profile[] = {0,.84f,.95f,.99f,1,1,1,.98f,.91f,.94f,.94f,.94f,.89f,.87f,.81f,.68f,0};
            const int i=std::min(int(t*16),15);
            const float r=profile[i]+(profile[i+1]-profile[i])*(t*16-i);
            const float z=fit.height*r*std::sin(a)-.55f, y=Fit::center(z)+fit.width*r*std::cos(a);
            // David's right jaw recedes further below the ear. Only the soft
            // inner pad follows it; the bezel and grille stay in one plane.
            const float inset=s>0 ? 1.25f*Fit::ease(-z/5.f) : 0.f;
            const float x=7.05f+t*(fit.cap-7.05f)+Fit::tilt(y,z)-inset*Fit::ease(1-2*t);
            Vec color = t<.54f ? leather : t<.71f ? alloy : open ? Vec{112,113,116} : leather*1.34f;
            if (std::abs(t-.42f)<.02f) color=leather*.55f;
            return Vertex{{s*x,y,z},color};
        });
        if (open) for (int j=-4;j<=4;++j) {
            const float y=j*.67f-.75f;
            oval(mesh,{s*(fit.cap+Fit::tilt(y,-.55f)),y,-.55f},
                 {.15f,.2f,.86f*std::sqrt(18.f-j*j)},leather*.6f,s);
        } else oval(mesh,{(fit.cap+.08f)*s,-.75f,-.55f},{.19f,.95f,.95f},alloy,s);
        oval(mesh,{s*fit.span,Fit::center(fit.hinge),fit.hinge},{1.03f,1.35f,1.63f},leather);
    }
    if (!buds && !inEar) mesh.emplace_back(24,72,[=](float a,float t) {
        const float arc = (t-.5f)*pi, c=std::cos(arc), s=std::sin(arc);
        const float d=std::cos(a)*Fit::padding(c);
        const float z=fit.hinge+(fit.rise+d)*c;
        const auto color = c<.36f || std::abs(std::sin(a))>.96f ? alloy : leather;
        return Vertex{{s*(fit.span+d),Fit::center(z)+std::sin(a)*Fit::strap(c),z},color};
    });
    return mesh;
}

struct Pixel { float depth; unsigned color; };
struct Projected { Vec p,color; };
struct Raster {
    Vec right,down,eye,light,half;
    std::vector<Pixel> buffer = std::vector<Pixel>(side*side,{-32,0});
    std::vector<Projected> projected;
    Projected project(const Vertex& v) const {
        const Vec normal=dot(v.normal,eye)<0 ? v.normal*(-1) : v.normal;
        const float rim=sq(1-dot(normal,eye));
        const float glint=sq(sq(sq(sq(std::max(0.f,dot(normal,half))))));
        const float brightness=.62f+.38f*dot(normal,light)+.09f*normal.z;
        const Vec rgb=v.color*brightness+Vec{1,1,1}*(rim*31+glint*26);
        const Vec p{dot(v.p,right)*6+side*.5f-.5f,dot(v.p,down)*6+side*.5f-.5f,dot(v.p,eye)};
        return {p,rgb};
    }
    void triangle(const Projected& a,const Projected& b,const Projected& c) {
        const Vec u=b.p-a.p,v=c.p-a.p;
        const float det=u.x*v.y-u.y*v.x;
        if (std::abs(det)<.0001f) return;
        const int x0=std::max(0,int(std::ceil(std::min({a.p.x,b.p.x,c.p.x})))), x1=std::min(side-1,int(std::max({a.p.x,b.p.x,c.p.x})));
        const int y0=std::max(0,int(std::ceil(std::min({a.p.y,b.p.y,c.p.y})))), y1=std::min(side-1,int(std::max({a.p.y,b.p.y,c.p.y})));
        const float inv=1/det;
        for (int y=y0;y<=y1;++y) for (int x=x0;x<=x1;++x) {
            const float dx=x-a.p.x, dy=y-a.p.y;
            const float s=(dx*v.y-dy*v.x)*inv, t=(dy*u.x-dx*u.y)*inv;
            if (s<-.00001f || t<-.00001f || s+t>1.00001f) continue;
            auto& pixel=buffer[y*side+x];
            const float z=a.p.z+u.z*s+v.z*t;
            if (z<=pixel.depth) continue;
            const auto rgb=a.color*(1-s-t)+b.color*s+c.color*t;
            auto byte=[](float v){return unsigned(std::clamp(v,0.f,255.f));};
            pixel={z,0xff000000u | byte(rgb.x)<<16 | byte(rgb.y)<<8 | byte(rgb.z)};
        }
    }
    void draw(const Sculpture& head) {
        projected.resize(head.points.size());
        for (size_t i=0;i<head.points.size();++i) projected[i]=project(head.points[i]);
        for (size_t i=0;i<head.count;i+=3) {
            const auto* tri=head.indices+i;
            triangle(projected[tri[0]],projected[tri[1]],projected[tri[2]]);
        }
    }
    void draw(const Mesh& mesh) {
        // Reuse the projection buffer for two adjacent rows of each accessory.
        for (const auto& surface : mesh) {
            const int n=surface.columns;
            if (projected.size()<size_t(n)*2) projected.resize(n*2);
            auto* row=projected.data();
            int i=0;
            for (const auto& v : surface.points) {
                const int k=i%(n*2), prev=(k+n)%(n*2);
                row[k]=project(v);
                if (i>=n && i%n) {
                    triangle(row[prev-1],row[prev],row[k]);
                    triangle(row[prev-1],row[k],row[k-1]);
                }
                ++i;
            }
        }
    }
};
}

void render(Bitmap& image,Vec right,Vec down,Vec eye,Vec light,Headphones style)
{
    // Cache both sides of the fit across camera moves and mirror passes.
    static thread_local Sculpture head;
    static thread_local Mesh phones=headset(style,head);
    static thread_local Headphones last=style;
    if (style!=last) { phones=headset(style,head); last=style; }
    static thread_local Raster raster;
    raster.right=right; raster.down=down; raster.eye=eye; raster.light=light;
    raster.half=unit(light+eye);
    std::fill(raster.buffer.begin(),raster.buffer.end(),Pixel{-32,0});
    raster.draw(head);
    raster.draw(phones);
    // Resolve coverage in premultiplied BGRA, including transparent edge samples.
    for (int y=0;y<pixels;++y) for (int x=0;x<pixels;++x) {
        const auto* p=&raster.buffer[2*(y*side+x)];
        auto average=[&](int shift) {
            constexpr unsigned mask=0xff00ff;
            auto pair=[&](int i){return (p[i].color>>shift)&mask;};
            return ((pair(0)+pair(1)+pair(side)+pair(side+1)+0x20002)>>2)&mask;
        };
        image[y][x]=average(0)|(average(8)<<8);
    }
}
}
