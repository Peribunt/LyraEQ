// SPDX-License-Identifier: GPL-2.0-or-later
#include "canvas.h"
#include "cover.h"
#include "matte.h"

#include <algorithm>
#include <cmath>
#include <utility>

Canvas::~Canvas()
{
    releaseDevice();
}

bool Canvas::prepareFactories()
{
    if (!factory && FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, factory.GetAddressOf())))
        return false;
    if (!stroke) {
        const auto style = D2D1::StrokeStyleProperties(D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND,
                                                       D2D1_CAP_STYLE_ROUND, D2D1_LINE_JOIN_ROUND);
        if (FAILED(factory->CreateStrokeStyle(style, nullptr, 0, stroke.GetAddressOf())))
            return false;
    }
    return writer || SUCCEEDED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                                                   reinterpret_cast<IUnknown**>(writer.GetAddressOf())));
}

bool Canvas::createDevice(HWND window, UINT width, UINT height, D3D_DRIVER_TYPE driver)
{
    Ptr<ID3D11Device> device;
    Ptr<IDXGIDevice1> dxgi;
    Ptr<ID2D1Device> drawing;
    if (FAILED(D3D11CreateDevice(nullptr, driver, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT,
                                 nullptr, 0, D3D11_SDK_VERSION, device.GetAddressOf(), nullptr,
                                 immediate.GetAddressOf())) ||
        FAILED(device->CreateVertexShader(coverShader, sizeof coverShader, nullptr, cover.GetAddressOf())) ||
        FAILED(device->CreatePixelShader(matteShader, sizeof matteShader, nullptr, matte.GetAddressOf())) ||
        FAILED(device.As(&dxgi)) ||
        FAILED(factory->CreateDevice(dxgi.Get(), drawing.GetAddressOf())) ||
        FAILED(drawing->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, context.GetAddressOf())) ||
        FAILED(context->CreateSolidColorBrush(D2D1::ColorF(0u), brush.GetAddressOf())))
        return false;

    Ptr<IDXGIAdapter> adapter;
    Ptr<IDXGIFactory2> display;
    if (FAILED(dxgi->GetAdapter(adapter.GetAddressOf())) ||
        FAILED(adapter->GetParent(IID_PPV_ARGS(display.GetAddressOf()))))
        return false;

    DXGI_SWAP_CHAIN_DESC1 desc{};
    desc.Width = width;
    desc.Height = height;
    desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    desc.BufferCount = 2;
    desc.Scaling = DXGI_SCALING_STRETCH;
    desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    desc.AlphaMode = DXGI_ALPHA_MODE_IGNORE;
    if (FAILED(display->CreateSwapChainForHwnd(device.Get(), window, &desc, nullptr, nullptr,
                                               swapChain.GetAddressOf())))
        return false;

    display->MakeWindowAssociation(window, DXGI_MWA_NO_ALT_ENTER);
    dxgi->SetMaximumFrameLatency(1);
    context->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    targetWindow = window;
    return true;
}

bool Canvas::bindTarget(float dpi)
{
    Ptr<IDXGISurface> surface;
    Ptr<ID3D11Texture2D> texture;
    Ptr<ID3D11Device> device;
    immediate->GetDevice(device.GetAddressOf());
    Ptr<ID2D1Bitmap1> bitmap;
    const auto properties = D2D1::BitmapProperties1(
        D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE), dpi, dpi);
    if (FAILED(swapChain->GetBuffer(0, IID_PPV_ARGS(surface.GetAddressOf()))) ||
        FAILED(surface.As(&texture)) ||
        FAILED(device->CreateRenderTargetView(texture.Get(), nullptr, target.GetAddressOf())) ||
        FAILED(context->CreateBitmapFromDxgiSurface(surface.Get(), &properties, bitmap.GetAddressOf())))
        return false;
    context->SetTarget(bitmap.Get());
    return true;
}

void Canvas::releaseDevice()
{
    screen.Reset();
    scene.Reset();
    clearCamera();
    gradients.clear();
    finishes.clear();
    for (auto& view : models) for (auto& model : view) model.image.Reset();
    radiance.Reset();
    brush.Reset();
    context.Reset();
    target.Reset();
    matte.Reset();
    cover.Reset();
    swapChain.Reset();
    if (immediate) {
        // Retire deferred references before another flip chain can use the same HWND.
        immediate->ClearState();
        immediate->Flush();
        immediate.Reset();
    }
    targetWindow = nullptr;
    pixelWidth = pixelHeight = 0;
}

bool Canvas::begin(HWND window, float dpi)
{
    RECT client;
    if (!GetClientRect(window, &client) || client.right <= 0 || client.bottom <= 0)
        return false;
    const auto width = static_cast<UINT>(client.right);
    const auto height = static_cast<UINT>(client.bottom);
    if (window != targetWindow) {
        releaseDevice();
        if (!prepareFactories())
            return false;
        if (!createDevice(window, width, height, D3D_DRIVER_TYPE_HARDWARE)) {
            releaseDevice();
            if (!createDevice(window, width, height, D3D_DRIVER_TYPE_WARP)) {
                releaseDevice();
                return false;
            }
        }
    }
    if (pixelWidth != width || pixelHeight != height) {
        if (pixelWidth) {
            context->SetTarget(nullptr);
            target.Reset();
            if (FAILED(swapChain->ResizeBuffers(0, width, height, DXGI_FORMAT_UNKNOWN, 0))) {
                releaseDevice();
                return false;
            }
        }
        if (!bindTarget(dpi)) {
            releaseDevice();
            return false;
        }
        pixelWidth = width;
        pixelHeight = height;
    }

    // Full-screen triangle paints the material before D2D: text and strokes
    // stay sharp, and no texture, time uniform, or postprocess copy is needed.
    const D3D11_VIEWPORT viewport{0, 0, float(width), float(height), 0, 1};
    immediate->RSSetViewports(1, &viewport);
    immediate->OMSetRenderTargets(1, target.GetAddressOf(), nullptr);
    immediate->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    immediate->VSSetShader(cover.Get(), nullptr, 0);
    immediate->PSSetShader(matte.Get(), nullptr, 0);
    immediate->Draw(3, 0);
    immediate->OMSetRenderTargets(0, nullptr, nullptr);

    frameFailed = false;
    context->SetDpi(dpi, dpi);
    context->BeginDraw();
    return true;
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

bool Canvas::end()
{
    if (FAILED(context->EndDraw()) || frameFailed || FAILED(swapChain->Present(1, 0))) {
        // Rebuild lazily on the next paint, keeping factory resources and fonts.
        releaseDevice();
        return false;
    }
    return true;
}

ID2D1SolidColorBrush* Canvas::solid(Color color, float opacity)
{
    brush->SetColor(D2D1::ColorF(color, opacity));
    return brush.Get();
}

void Canvas::line(Point a, Point b, Color color, float width, float opacity)
{
    context->DrawLine(a, b, solid(color, opacity), width);
}

void Canvas::fill(Rect bounds, Color color, float radius, float opacity)
{
    if (radius > 0)
        context->FillRoundedRectangle(D2D1::RoundedRect(bounds, radius, radius), solid(color, opacity));
    else
        context->FillRectangle(bounds, solid(color, opacity));
}

void Canvas::outline(Rect bounds, Color color, float radius, float width, float opacity)
{
    if (radius > 0)
        context->DrawRoundedRectangle(D2D1::RoundedRect(bounds, radius, radius), solid(color, opacity), width);
    else
        context->DrawRectangle(bounds, solid(color, opacity), width);
}

void Canvas::circle(Point center, float radius, Color color, float opacity)
{
    context->FillEllipse(D2D1::Ellipse(center, radius, radius), solid(color, opacity));
}

void Canvas::ring(Point center, float radius, Color color, float width, float opacity)
{
    context->DrawEllipse(D2D1::Ellipse(center, radius, radius), solid(color, opacity), width);
}

IDWriteTextFormat* Canvas::textFormat(float size, int weight, int align)
{
    for (const auto& font : fonts)
        if (font.size == size && font.weight == weight && font.align == align)
            return font.format.Get();

    const auto alignment = align == 1 ? DWRITE_TEXT_ALIGNMENT_CENTER :
                           align == 2 ? DWRITE_TEXT_ALIGNMENT_TRAILING : DWRITE_TEXT_ALIGNMENT_LEADING;
    const DWRITE_TRIMMING trimming{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
    Ptr<IDWriteTextFormat> format;
    Ptr<IDWriteInlineObject> ellipsis;
    if (FAILED(writer->CreateTextFormat(L"Segoe UI", nullptr, static_cast<DWRITE_FONT_WEIGHT>(weight),
                                        DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                                        size, L"en-us", format.GetAddressOf())) ||
        FAILED(format->SetTextAlignment(alignment)) ||
        FAILED(format->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER)) ||
        FAILED(format->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP)) ||
        FAILED(writer->CreateEllipsisTrimmingSign(format.Get(), ellipsis.GetAddressOf())) ||
        FAILED(format->SetTrimming(&trimming, ellipsis.Get())))
        return nullptr;

    fonts.push_back({size, weight, align, std::move(format)});
    return fonts.back().format.Get();
}

void Canvas::text(std::wstring_view value, Rect bounds, float size, Color color,
                  int weight, int align, float opacity)
{
    if (value.empty() || bounds.right <= bounds.left || bounds.bottom <= bounds.top)
        return;
    auto* format = textFormat(size, weight, align);
    if (!format) {
        frameFailed = true;
        return;
    }
    context->DrawText(value.data(), static_cast<UINT32>(value.size()), format, bounds,
                      solid(color, opacity), D2D1_DRAW_TEXT_OPTIONS_CLIP);
}

float Canvas::caretX(std::wstring_view value, float size, size_t position)
{
    Ptr<IDWriteTextLayout> layout;
    if (!position || FAILED(writer->CreateTextLayout(value.data(),UINT32(value.size()),textFormat(size,400,0),
                                                      4096,32,&layout))) return 0;
    float x=0,y=0;
    DWRITE_HIT_TEST_METRICS hit{};
    layout->HitTestTextPosition(UINT32(position-1),TRUE,&x,&y,&hit);
    return x;
}

size_t Canvas::textPosition(std::wstring_view value, float size, float x)
{
    Ptr<IDWriteTextLayout> layout;
    if (value.empty() || FAILED(writer->CreateTextLayout(value.data(),UINT32(value.size()),textFormat(size,400,0),
                                                         4096,32,&layout))) return 0;
    BOOL trailing=FALSE,inside=FALSE;
    DWRITE_HIT_TEST_METRICS hit{};
    layout->HitTestPoint(x,16,&trailing,&inside,&hit);
    return hit.textPosition+(trailing ? hit.length : 0);
}

bool Canvas::cameraFrame(Rect bounds, const unsigned char* data, UINT w, UINT h, UINT stride, bool flip)
{
    if (data) {
        if (preview && (preview->GetPixelSize().width!=w || preview->GetPixelSize().height!=h)) clearCamera();
        if (!preview) {
            const auto props=D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_NONE,
                D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM,D2D1_ALPHA_MODE_IGNORE),96,96);
            if (FAILED(context->CreateBitmap({w,h},data,stride,props,&preview))) return false;
        } else if (FAILED(preview->CopyFromMemory(nullptr,data,stride))) {
            clearCamera();
            return false;
        }
    }
    if (!preview) return false;
    const auto size=preview->GetSize();
    const float scale=std::min((bounds.right-bounds.left)/size.width,(bounds.bottom-bounds.top)/size.height);
    const float x=(bounds.left+bounds.right)/2,y=(bounds.top+bounds.bottom)/2;
    const float dx=size.width*scale/2,dy=size.height*scale/2;
    const Rect dest{x-dx,y-dy,x+dx,y+dy};
    D2D1::Matrix3x2F previous;
    if (flip) {
        context->GetTransform(&previous);
        context->SetTransform(D2D1::Matrix3x2F(-1,0,0,1,2*x,0)*previous);
    }
    context->DrawBitmap(preview.Get(),&dest,1,D2D1_INTERPOLATION_MODE_LINEAR);
    if (flip) context->SetTransform(previous);
    return true;
}

Canvas::Ptr<ID2D1PathGeometry> Canvas::geometry(const std::vector<Point>& points, bool closed)
{
    Ptr<ID2D1PathGeometry> shape;
    Ptr<ID2D1GeometrySink> sink;
    if (FAILED(factory->CreatePathGeometry(shape.GetAddressOf())) || FAILED(shape->Open(sink.GetAddressOf())))
        return {};
    sink->BeginFigure(points.front(), closed ? D2D1_FIGURE_BEGIN_FILLED : D2D1_FIGURE_BEGIN_HOLLOW);
    sink->AddLines(points.data() + 1, static_cast<UINT32>(points.size() - 1));
    sink->EndFigure(closed ? D2D1_FIGURE_END_CLOSED : D2D1_FIGURE_END_OPEN);
    if (FAILED(sink->Close()))
        return {};
    return shape;
}

void Canvas::path(const std::vector<Point>& points, Color color, float width, float opacity)
{
    if (points.size() < 2)
        return;
    auto shape = geometry(points, false);
    if (!shape) {
        frameFailed = true;
        return;
    }
    context->DrawGeometry(shape.Get(), solid(color, opacity), width, stroke.Get());
}

void Canvas::wave(const std::vector<Point>& points, float opacity)
{
    auto shape = geometry(points, false);
    if (!shape) { frameFailed = true; return; }
    if (opacity>.1f) {
        context->DrawGeometry(shape.Get(),solid(0xfffbef,(opacity-.1f)*.095f),9,stroke.Get());
        context->DrawGeometry(shape.Get(),solid(0xfffbef,(opacity-.1f)*.24f),4,stroke.Get());
    }
    context->DrawGeometry(shape.Get(),solid(0xfffbef,opacity),std::min(1.45f,.8f+opacity*3),stroke.Get());
}

ID2D1LinearGradientBrush* Canvas::gradient(Color color, float topAlpha, float bottomAlpha)
{
    for (const auto& entry : gradients)
        if (entry.color == color && entry.topAlpha == topAlpha && entry.bottomAlpha == bottomAlpha)
            return entry.brush.Get();

    const D2D1_GRADIENT_STOP stops[] = {{0, D2D1::ColorF(color, topAlpha)},
                                        {1, D2D1::ColorF(color, bottomAlpha)}};
    Ptr<ID2D1GradientStopCollection> collection;
    Ptr<ID2D1LinearGradientBrush> paint;
    const auto axis = D2D1::LinearGradientBrushProperties({0, 0}, {0, 1});
    if (FAILED(context->CreateGradientStopCollection(stops, 2, collection.GetAddressOf())) ||
        FAILED(context->CreateLinearGradientBrush(axis, collection.Get(), paint.GetAddressOf())))
        return nullptr;

    gradients.push_back({color, topAlpha, bottomAlpha, std::move(paint)});
    return gradients.back().brush.Get();
}

void Canvas::area(const std::vector<Point>& polygon, Color color, float topY, float bottomY,
                  float topAlpha, float bottomAlpha)
{
    if (polygon.size() < 3)
        return;
    auto shape = geometry(polygon, true);
    auto* paint = gradient(color, topAlpha, bottomAlpha);
    if (!shape || !paint) {
        frameFailed = true;
        return;
    }
    paint->SetStartPoint({0, topY});
    paint->SetEndPoint({0, bottomY});
    context->FillGeometry(shape.Get(), paint);
}

bool Canvas::beginMirror(const std::vector<Point>& pane, float opacity)
{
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

void Canvas::clip(Rect bounds)
{
    context->PushAxisAlignedClip(bounds, D2D1_ANTIALIAS_MODE_ALIASED);
}

void Canvas::unclip()
{
    context->PopAxisAlignedClip();
}
