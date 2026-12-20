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
    radiance.Reset();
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
