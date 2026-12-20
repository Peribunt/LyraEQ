// SPDX-License-Identifier: GPL-2.0-or-later
#include "listener.h"
#include <algorithm>
#include <cmath>

namespace {
// Model coordinates in DIPs: right, forward, up. Only a change of viewing
// angle requires another projection; moving a source just moves its bitmap.
using portrait::Vec;

unsigned shade(float value)
{
    const unsigned n = unsigned(std::clamp(value,0.f,255.f));
    return 0xff000000u | n<<16 | unsigned(n*.985f)<<8 | unsigned(n*.945f);
}

struct Ray {
    Vec origin, eye, light;

    unsigned monitor() const
    {
        // Nearest cabinet face, followed by a recessed two-way baffle.
        float front = 32;
        float value = 0;
        bool baffle = false;
        auto plane = [&](float x,float dir,float size,float lit,bool face) {
            if (std::abs(dir)<.00001f) return;
            const float t = (std::copysign(size,dir)-x)/dir;
            if (t<front) {
                front = t;
                value = 204+58*(dir<0?-lit:lit);
                baffle = face;
            }
        };
        plane(origin.x,eye.x,11,light.x,false);
        plane(origin.y,eye.y,8,light.y,true);
        plane(origin.z,eye.z,16,light.z,false);
        const Vec p = origin+eye*front;
        const float x = std::abs(p.x), z = std::abs(p.z);
        if (x>11.001f || z>16.001f || std::abs(p.y)>8.001f || x+z>26) return 0;
        if (!baffle) return shade(value);
        if (eye.y<0) {
            if (x<6 && z<10) return shade(std::hypot(x,p.z-5)<3.6f ? 16 : 52);
            return shade(value);
        }
        if (x>10 || z>15 || x+z>24) return shade(value);
        float ink = 38+.75f*p.z;
        const float bass = std::hypot(x,p.z+5.2f), treble = std::hypot(x,p.z-8);
        if (bass<8.5f) ink = 9;
        if (bass<7.5f) ink = 107;
        if (bass<6.7f) ink = 165-10*(p.z+5.2f)+4*p.x;
        if (bass<2.9f) ink = 36+7*(p.z+5.2f);
        if (treble<4.1f) ink = 99;
        if (treble<3.4f) ink = 13;
        if (treble<1.9f) ink = 182+25*(p.z-8);
        return shade(ink);
    }
};
}

void Canvas::roomModel(Point center, int index, float angle, float tilt, float scale,
                       D2D1_VECTOR_3F source, float pitch, int mirror, Headphones style)
{
    // The inspector portrait has its own orientation and bitmap (index -1).
    auto& model = models[mirror+1][index+1];
    constexpr int size = 48, pixels = portrait::pixels, samples = pixels/size;
    if (!model.image || model.style!=style || model.angle!=angle || model.tilt!=tilt || model.pitch!=pitch ||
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
                data[y][x] = ray.monitor();
            }
        }
        const auto props = D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_NONE,
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM,D2D1_ALPHA_MODE_PREMULTIPLIED));
        const HRESULT hr = model.image ? model.image->CopyFromMemory(nullptr,data,sizeof data[0]) :
            context->CreateBitmap({pixels,pixels},data,sizeof data[0],props,model.image.GetAddressOf());
        if (FAILED(hr)) { frameFailed = true; return; }
        model.style = style;
        model.angle = angle;
        model.tilt = tilt;
        model.pitch = pitch;
        model.light = source;
    }
    const float half = size*scale/2;
    const Rect bounds{center.x-half,center.y-half,center.x+half,center.y+half};
    context->DrawBitmap(model.image.Get(),bounds,1,D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC);
}
