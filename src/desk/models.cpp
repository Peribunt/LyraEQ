// SPDX-License-Identifier: GPL-2.0-or-later
#include "listener.h"
#include <algorithm>
#include <cmath>

namespace {
// Model coordinates in DIPs: right, forward, up. Only a change of viewing
// angle requires another projection; moving a source just moves its bitmap.
using portrait::Vec;

unsigned tint(unsigned color,float value)
{
    auto channel = [&](int shift) { return unsigned(std::clamp(int((color>>shift)&255)+int(value),0,255)); };
    return 0xff000000u | (channel(16)<<16) | (channel(8)<<8) | channel(0);
}

// Sample the coating in cabinet space so reflections and orbiting views
// see the same stipple. Offset cell boundaries from the flat faces.
float grain(Vec p,float frequency)
{
    auto cell = [frequency](float x) { return unsigned(64.5f+x*frequency); };
    unsigned n = cell(p.x)*0x1f123bb5u + cell(p.y)*0x5f356495u + cell(p.z)*0x9e3779b9u;
    n = (n^(n>>16))*0x7feb352du;
    n = (n^(n>>15))*0x846ca68bu;
    return (n>>16)/65535.f-.5f;
}

// The surround turns outward, the cone inward, and the dust cap outward
// again. Light each profile with the radial component of the local lamp.
unsigned driver(float x,float z,float r,Vec light,float texture)
{
    const float radial = (x*light.x+z*light.z)/std::max(.01f,r);
    if (r>.93f) return tint(0xa6a49d,texture-42*radial);
    if (r>.74f) {
        const float roll = (r-.835f)*10;
        return tint(0x232427,texture*.5f+13*roll*radial+9*(1-roll*roll));
    }
    if (r>.31f) return tint(0xbebbb1,texture+15*light.y-54*radial-32*(.74f-r));
    return tint(0x232428,texture*.5f+20*radial*r/.31f+17*(1-r*r/.0961f));
}

struct Ray {
    Vec origin, eye, light;

    unsigned cabinet(bool woofer,bool silhouette) const
    {
        // Intersect a rounded rectangular extrusion, including its curved
        // shoulders. The same intersection supplies the lamp silhouette.
        const float w = woofer?12.f:10.5f, d = woofer?11.f:9.5f, h = woofer?12.f:16.f;
        const float radius = woofer?1.8f:3.6f;
        float front = 32;
        Vec normal{};
        auto plane = [&](float x,float dir,float size,Vec axis) {
            if (std::abs(dir)<.00001f) return;
            const float t = (std::copysign(size,dir)-x)/dir;
            if (t<front) {
                front = t;
                normal = axis*std::copysign(1.f,dir);
            }
        };
        plane(origin.x,eye.x,w,{1,0,0});
        plane(origin.y,eye.y,d,{0,1,0});
        plane(origin.z,eye.z,h,{0,0,1});
        Vec p = origin+eye*front;
        if (std::abs(p.x)>w+.001f || std::abs(p.z)>h+.001f || std::abs(p.y)>d+.001f) return 0;
        const float dx = std::abs(p.x)-w+radius, dz = std::abs(p.z)-h+radius;
        if (dx>0 && dz>0 && dx*dx+dz*dz>radius*radius) {
            const float a = eye.x*eye.x+eye.z*eye.z;
            const float nx = std::copysign(dx,p.x), nz = std::copysign(dz,p.z);
            const float b = nx*eye.x+nz*eye.z;
            const float disc = b*b-a*(dx*dx+dz*dz-radius*radius);
            if (b<=0 || disc<0) return 0;
            const float t = (b-std::sqrt(disc))/a;
            p = p+eye*(-t);
            if (std::abs(p.y)>d+.001f || std::abs(p.x)>w+.001f || std::abs(p.z)>h+.001f) return 0;
            normal = {(nx-eye.x*t)/radius,0,(nz-eye.z*t)/radius};
        }
        if (silhouette) return 0xff000000u;
        const float x = std::abs(p.x), z = std::abs(p.z);
        const float lit = dot(normal,light);
        const float texture = 8*grain(p,2.f)+3*grain(p,.68f);
        const float paint = texture+41*lit+.75f*p.z;
        if (!normal.y) {
            // Wrap the contrasting front lip onto the sides. Keep a thin
            // reveal at the join so the baffle reads even in profile.
            if (p.y>d-1.4f) return tint(0x252629,20*lit+texture*.5f);
            if (p.y>d-1.9f) return tint(0xa99b85,25*lit+texture*.5f);
            return tint(0xc2bfb7,paint);
        }
        if (normal.y<0) {
            if (x<7 && z<9) {
                if (p.z>3 && p.z<7 && x<5.5f) return tint(0x09090a,3*(p.z-4));
                if (p.z<-3 && p.z>-6 && std::abs(x-3)<1.3f) return tint(0xb99362,32*lit);
                return tint(0x262729,14*lit+texture*.5f);
            }
            return tint(0xc2bfb7,paint);
        }
        const float edge = dx>0 && dz>0 ? radius-std::sqrt(dx*dx+dz*dz) : std::min(w-x,h-z);
        if (edge<.65f) return tint(0x85847e,paint);
        const float size = woofer?10.6f:8.7f;
        const float u = p.x/size, v = (p.z+(woofer?0.f:5.6f))/size;
        const float bass = std::sqrt(u*u+v*v);
        if (bass<1) return driver(u,v,bass,light,texture*.8f);
        if (!woofer) {
            const float treble = std::hypot(x,p.z-8);
            if (treble<2.1f) return tint(0xc8ae85,texture*.6f+20*lit+15*(p.z-8));
            if (treble<5.5f) return tint(0x191a1c,texture*.4f+5*(treble-3)-5*(p.z-8));
            if (x<1.8f && p.z>13 && p.z<14) return 0xffc5bca9u;
        }
        return tint(0x303136,texture*.6f+16*lit+.65f*p.z);
    }
};

// Blur the alpha of the light's view, not the composited room. Two
// separable box passes give a soft edge with a small, fixed working set.
void penumbra(portrait::Bitmap& image)
{
    constexpr int n = portrait::pixels, r = 8;
    unsigned char row[n];
    for (int pass=0;pass<4;++pass) for (int i=0;i<n;++i) {
        auto pixel = [&](int j) -> unsigned& { return pass%2 ? image[j][i] : image[i][j]; };
        for (int j=0;j<n;++j) row[j] = static_cast<unsigned char>(pixel(j)>>24);
        unsigned sum = 0;
        for (int j=-r;j<n;++j) {
            if (j+r<n) sum += row[j+r];
            if (j>r) sum -= row[j-r-1];
            if (j>=0) pixel(j) = (sum/(2*r+1))<<24;
        }
    }
}
}

bool Canvas::projectModel(Model& model,int index,float angle,float tilt,D2D1_VECTOR_3F source,
                          float pitch,int mirror,Headphones style,bool woofer,bool shadow)
{
    constexpr int size = 48, pixels = portrait::pixels, samples = pixels/size;
    if (!model.image || model.style!=style || model.woofer!=woofer ||
        model.angle!=angle || model.tilt!=tilt || model.pitch!=pitch ||
        source.x!=model.light.x || source.y!=model.light.y || source.z!=model.light.z) {
        const float c = std::cos(angle), s = std::sin(angle), t = std::sin(tilt), v = std::cos(tilt);
        const float cp = std::cos(pitch), sp = std::sin(pitch);
        // Rotate the camera and light into cabinet space around its right axis.
        auto local = [=](float x,float y,float z) { return Vec{x,y*cp+z*sp,z*cp-y*sp}; };
        Vec right = local(c,s,0), down = local(s*t,-c*t,-v);
        const Vec eye = local(s*v,-c*v,t);
        if (mirror==2) down = down*(-1);
        else if (mirror>=0) right = right*(-1);
        Vec light = local(source.x,source.y,source.z);
        light = light*(.74f/std::sqrt(.04f+dot(light,light))) + eye*.26f;
        portrait::Bitmap data;
        if (index<=0) portrait::render(data,right,down,eye,light,style);
        else for (int y=0; y<pixels; ++y) {
            const Vec row = down*((y+.5f)/samples-size/2);
            for (int x=0; x<pixels; ++x) {
                Ray ray{row+right*((x+.5f)/samples-size/2),eye,light};
                data[y][x] = ray.cabinet(woofer,shadow);
            }
        }
        if (shadow) penumbra(data);
        const auto props = D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_NONE,
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM,D2D1_ALPHA_MODE_PREMULTIPLIED));
        const HRESULT hr = model.image ? model.image->CopyFromMemory(nullptr,data,sizeof data[0]) :
            context->CreateBitmap({pixels,pixels},data,sizeof data[0],props,model.image.GetAddressOf());
        if (FAILED(hr)) { frameFailed = true; return false; }
        model.style = style;
        model.woofer = woofer;
        model.angle = angle;
        model.tilt = tilt;
        model.pitch = pitch;
        model.light = source;
    }
    return true;
}

void Canvas::modelShadow(Point center,Point across,Point down,int index,float yaw,float tilt,
                         float pitch,Headphones style,bool woofer,float opacity)
{
    auto& model = shadows[index];
    if (!projectModel(model,index,yaw,tilt,{},pitch,-1,style,woofer,true)) return;
    context->SetTransform(D2D1::Matrix3x2F(across.x,across.y,down.x,down.y,center.x,center.y));
    context->DrawBitmap(model.image.Get(),D2D1::RectF(-.5f,-.5f,.5f,.5f),opacity,D2D1_INTERPOLATION_MODE_LINEAR);
    context->SetTransform(D2D1::Matrix3x2F::Identity());
}

void Canvas::roomModel(Point center, int index, float angle, float tilt, float scale,
                       D2D1_VECTOR_3F source, float pitch, int mirror, Headphones style, bool woofer)
{
    // The inspector portrait has its own orientation and bitmap (index -1).
    auto& model = models[mirror+1][index+1];
    if (!projectModel(model,index,angle,tilt,source,pitch,mirror,style,woofer,false)) return;
    const float half = 24*scale;
    const Rect bounds{center.x-half,center.y-half,center.x+half,center.y+half};
    context->DrawBitmap(model.image.Get(),bounds,1,D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC);
}
