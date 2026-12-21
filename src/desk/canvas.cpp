// SPDX-License-Identifier: GPL-2.0-or-later
#include "canvas.h"

#include <algorithm>
#include <cmath>
#include <cstdint>

void Canvas::releaseDevice()
{
    screen.Reset();
    scene.Reset();
    clearCamera();
    finishes.clear();
    for (auto& view : models) for (auto& model : view) model.image.Reset();
    for (auto& shadow : shadows) shadow.image.Reset();
    radiance.Reset();
    occlusion.Reset();
    coverage.Reset();
    ui::Canvas::releaseDevice();
}

// Supersample only the 3D viewport. At 200% scaling the display already
// supplies two physical pixels per DIP. Leave text and the rest of Desk native.
void Canvas::beginScene(float right,float bottom)
{
    float dpiY;
    context->GetDpi(&screenDpi,&dpiY);
    const auto w=UINT(std::ceil(right*screenDpi/96)), h=UINT(std::ceil(bottom*dpiY/96));
    if (screenDpi>=192 || uint64_t(w)*h>4000000) { scene.Reset(); return; }
    if (!scene || scene->GetPixelSize().width!=2*w || scene->GetPixelSize().height!=2*h) {
        scene.Reset();
        const auto props=D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_TARGET,
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM,D2D1_ALPHA_MODE_PREMULTIPLIED),2*screenDpi,2*dpiY);
        if (FAILED(context->CreateBitmap({2*w,2*h},nullptr,0,props,scene.GetAddressOf()))) return;
    }
    context->GetTarget(screen.GetAddressOf());
    context->SetTarget(scene.Get());
    context->SetDpi(2*screenDpi,2*dpiY);
    context->Clear(D2D1::ColorF(0u,0.f));
}

void Canvas::endScene()
{
    if (!screen) return;
    context->SetTarget(screen.Get());
    screen.Reset();
    context->SetDpi(screenDpi,screenDpi);
    // Each destination pixel samples the centre of its 2x2 source footprint.
    context->DrawBitmap(scene.Get(),nullptr,1,D2D1_INTERPOLATION_MODE_LINEAR);
}

bool Canvas::cameraFrame(Rect bounds, const unsigned char* data, UINT w, UINT h, UINT stride, bool flip)
{
    if (data && !update(preview, {data, w, h, stride})) return false;
    return image(preview, bounds, flip);
}

void Canvas::wave(const std::vector<Point>& points, Color color, float opacity, float softness)
{
    if (points.size() < 2) return;
    auto shape = geometry(points, false);
    if (!shape) { frameFailed = true; return; }
    if (opacity>.1f) {
        context->DrawGeometry(shape.Get(),solid(color,(opacity-.1f)*.095f),9+6*softness,stroke.Get());
        context->DrawGeometry(shape.Get(),solid(color,(opacity-.1f)*.24f),4+3*softness,stroke.Get());
    }
    context->DrawGeometry(shape.Get(),solid(color,opacity*(1-.45f*softness)),
                          std::min(1.45f,.8f+opacity*3)+1.4f*softness,stroke.Get());
}

void Canvas::cone(const std::vector<Point>& outline, Point source, float radius, float opacity)
{
    if (!coverage) {
        const D2D1_GRADIENT_STOP stops[] = {
            {0,D2D1::ColorF(0xe3f4ffu,.42f)}, {.5f,D2D1::ColorF(0xe3f4ffu,.23f)},
            {1,D2D1::ColorF(0xe3f4ffu,.035f)}
        };
        Ptr<ID2D1GradientStopCollection> collection;
        if (FAILED(context->CreateGradientStopCollection(stops,3,collection.GetAddressOf())) ||
            FAILED(context->CreateRadialGradientBrush(D2D1::RadialGradientBrushProperties({0,0},{0,0},1,1),
                collection.Get(),coverage.GetAddressOf()))) {
            frameFailed = true;
            return;
        }
    }
    auto shape = geometry(outline,true);
    if (!shape) { frameFailed = true; return; }
    coverage->SetCenter(source);
    coverage->SetRadiusX(radius);
    coverage->SetRadiusY(radius);
    coverage->SetOpacity(opacity);
    context->FillGeometry(shape.Get(),coverage.Get());
    context->DrawGeometry(shape.Get(),solid(0xe3f4ff,.58f*opacity),1.15f,stroke.Get());
}

bool Canvas::beginMirror(const std::vector<Point>& pane, float opacity)
{
    if (pane.size() < 3) return false;
    auto mask = geometry(pane,true);
    if (!mask) { frameFailed = true; return false; }
    auto layer = D2D1::LayerParameters1();
    layer.geometricMask = mask.Get();
    layer.opacity = opacity;
    context->PushLayer(layer,nullptr);
    return true;
}

void Canvas::endMirror()
{
    context->PopLayer();
}

// Project the falloff with the plane so shadow width stays in room units.
void Canvas::contactShadow(Point a, Point b, Point inward)
{
    if (!occlusion) {
        const D2D1_GRADIENT_STOP stops[] = {
            {0,D2D1::ColorF(0u,.43f)}, {.2f,D2D1::ColorF(0u,.18f)},
            {.55f,D2D1::ColorF(0u,.05f)}, {1,D2D1::ColorF(0u,0.f)}
        };
        Ptr<ID2D1GradientStopCollection> collection;
        if (FAILED(context->CreateGradientStopCollection(stops,4,collection.GetAddressOf())) ||
            FAILED(context->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties({0,0},{0,1}),
                collection.Get(),occlusion.GetAddressOf()))) {
            frameFailed = true;
            return;
        }
    }
    context->SetTransform(D2D1::Matrix3x2F(b.x-a.x,b.y-a.y,inward.x,inward.y,a.x,a.y));
    context->FillRectangle(D2D1::RectF(0,0,1,1),occlusion.Get());
    context->SetTransform(D2D1::Matrix3x2F::Identity());
}

void Canvas::stand(Point base, Point center, float tilt, float scale, bool woofer)
{
    // A turned foot and column for the monitors, a broad isolation plinth
    // under bass cabinets. In floor reflections the foot is above the column.
    const float rise = (base.y-center.y)/scale;
    if (std::abs(rise)<(woofer?10:15)) return;
    const float dir = std::copysign(1.f,rise);
    const float radius = woofer?10.8f:12.f;
    const float depth = radius*std::abs(std::sin(tilt));
    const float shaft = woofer?8.5f:2.25f;
    context->SetTransform(D2D1::Matrix3x2F(scale,0,0,dir*scale,base.x,base.y));
    auto disk = [&](float y,float r,Color color) {
        context->FillEllipse(D2D1::Ellipse({0,y},r,depth*r/radius),solid(color,1));
    };
    disk(0,radius,0x111113);
    disk(-1.2f,radius,0x888681);
    disk(-1.9f,radius-.2f,0x38383a);
    disk(-2.2f,shaft+1,0x161618);
    const float top = -std::abs(rise);
    fill({-shaft,top,shaft,-2},0x1b1b1e);
    fill({-shaft+.45f,top,0,-2},0x3b3b3d);
    fill({-shaft+.9f,top,1.6f-shaft,-2},0x797978);
    if (!woofer) {
        fill({-3,-8,3,-2},0x242426,1);
        fill({-3,-8,3,-7},0xb3a993);
    }
    context->SetTransform(D2D1::Matrix3x2F::Identity());
}

void Canvas::standShadow(Point base, Point u, Point v, Point tip, bool woofer)
{
    context->SetTransform(D2D1::Matrix3x2F(u.x,u.y,v.x,v.y,base.x,base.y));
    // Contact is darkest under the foot. The pole's shadow spreads as
    // the separation from the floor increases.
    for (int i=1;i<=6;++i) {
        const float r = (woofer?.18f:.12f)+.034f*i;
        context->FillEllipse(D2D1::Ellipse({0,0},r,r*.78f),solid(0,.102f-.012f*i));
    }
    const float distance = std::hypot(tip.x,tip.y);
    if (distance>.02f) {
        const Point side{-.012f*tip.y/distance,.012f*tip.x/distance};
        for (int i=-4;i<=4;++i)
            line({0,0},{tip.x+side.x*i,tip.y+side.y*i},0,woofer?.29f:.058f,.045f-.007f*std::abs(i));
    }
    context->SetTransform(D2D1::Matrix3x2F::Identity());
}

void Canvas::illuminate(Point center, Point u, Point v, float radius, float intensity)
{
    if (!radiance) {
        D2D1_GRADIENT_STOP stops[17];
        for (int i=0;i<=16;++i) {
            const float t = i/16.f;
            // Inverse square times the cosine of the incidence angle.
            const float d = 1+16*t*t;
            stops[i] = {t,D2D1::ColorF(0xfff2d9u,(1-t*t)/(d*std::sqrt(d)))};
        }
        Ptr<ID2D1GradientStopCollection> collection;
        if (FAILED(context->CreateGradientStopCollection(stops,17,collection.GetAddressOf())) ||
            FAILED(context->CreateRadialGradientBrush(D2D1::RadialGradientBrushProperties({0,0},{0,0},1,1),
                collection.Get(),radiance.GetAddressOf()))) {
            frameFailed = true;
            return;
        }
    }
    radiance->SetOpacity(intensity);
    context->SetTransform(D2D1::Matrix3x2F(u.x,u.y,v.x,v.y,center.x,center.y));
    radiance->SetRadiusX(radius);
    radiance->SetRadiusY(radius);
    context->FillEllipse(D2D1::Ellipse({0,0},radius,radius),radiance.Get());
    context->SetTransform(D2D1::Matrix3x2F::Identity());
}
