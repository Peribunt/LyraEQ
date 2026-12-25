// SPDX-License-Identifier: GPL-2.0-or-later
#include <ui/canvas.h>
#include "cover.h"
#include "matte.h"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <utility>

namespace ui {

Canvas::~Canvas()
{
    Canvas::releaseDevice();
}

void Canvas::setFontFamily(std::wstring_view family)
{
    if (fontFamily != family) {
        fontFamily.assign(family);
        fonts.clear();
    }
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
        !createShaders(device.Get()) ||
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
    D3D11_BUFFER_DESC params{};
    params.ByteWidth = 16;
    params.Usage = D3D11_USAGE_DYNAMIC;
    params.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    params.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    if (FAILED(device->CreateBuffer(&params, nullptr, matteParams.GetAddressOf())))
        return false;
    context->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    targetWindow = window;
    return true;
}

bool Canvas::bindTarget(float dpi)
{
    Ptr<IDXGISurface> surface;
    Ptr<ID2D1Bitmap1> bitmap;
    const auto properties = D2D1::BitmapProperties1(
        D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE), dpi, dpi);
    if (FAILED(swapChain->GetBuffer(0, IID_PPV_ARGS(surface.GetAddressOf()))) ||
        FAILED(context->CreateBitmapFromDxgiSurface(surface.Get(), &properties, bitmap.GetAddressOf())))
        return false;
    context->SetTarget(bitmap.Get());
    return true;
}

void Canvas::releaseDevice()
{
    while (!images.empty())
        images.back()->reset();
    gradients.clear();
    brush.Reset();
    context.Reset();
    target.Reset();
    matte.Reset();
    cover.Reset();
    matteParams.Reset();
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
    if (targetWindow && targetWindow != window)
        releaseDevice();
    RECT client;
    if (!GetClientRect(window, &client)) {
        if (targetWindow)
            releaseDevice();
        return false;
    }
    if (client.right <= 0 || client.bottom <= 0)
        return false;
    const auto width = static_cast<UINT>(client.right);
    const auto height = static_cast<UINT>(client.bottom);
    if (!targetWindow) {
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

    if (!drawMatte()) {
        releaseDevice();
        return false;
    }
    frameFailed = false;
    context->SetDpi(dpi, dpi);
    context->BeginDraw();
    return true;
}

bool Canvas::createShaders(ID3D11Device* device)
{
    return SUCCEEDED(device->CreateVertexShader(coverShader, sizeof coverShader, nullptr, cover.GetAddressOf())) &&
           SUCCEEDED(device->CreatePixelShader(matteShader, sizeof matteShader, nullptr, matte.GetAddressOf()));
}

bool Canvas::drawMatte()
{
    if (!target) {
        Ptr<ID3D11Device> device;
        Ptr<ID3D11Texture2D> texture;
        immediate->GetDevice(device.GetAddressOf());
        if ((!cover && !createShaders(device.Get())) ||
            FAILED(swapChain->GetBuffer(0, IID_PPV_ARGS(texture.GetAddressOf()))) ||
            FAILED(device->CreateRenderTargetView(texture.Get(), nullptr, target.GetAddressOf())))
            return false;
    }

    // Full-screen triangle paints the material before D2D: text and strokes
    // stay sharp, and no texture, time uniform or postprocess copy is needed.
    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (FAILED(immediate->Map(matteParams.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped)))
        return false;
    const Color ink = background.value_or(0x151514);
    float* values = static_cast<float*>(mapped.pData);
    values[0] = float((ink >> 16) & 0xFF) / 255.0f;
    values[1] = float((ink >> 8) & 0xFF) / 255.0f;
    values[2] = float(ink & 0xFF) / 255.0f;
    values[3] = 1.0f;
    immediate->Unmap(matteParams.Get(), 0);
    const D3D11_VIEWPORT viewport{0, 0, float(pixelWidth), float(pixelHeight)};
    immediate->RSSetViewports(1, &viewport);
    immediate->OMSetRenderTargets(1, target.GetAddressOf(), nullptr);
    immediate->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    immediate->VSSetShader(cover.Get(), nullptr, 0);
    immediate->PSSetShader(matte.Get(), nullptr, 0);
    immediate->PSSetConstantBuffers(0, 1, matteParams.GetAddressOf());
    immediate->Draw(3, 0);
    immediate->OMSetRenderTargets(0, nullptr, nullptr);
    return true;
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

    if (!writer && !prepareFactories())
        return nullptr;
    const auto* family = fontFamily.empty() ? L"Segoe UI" : fontFamily.c_str();
    const auto alignment = align == 1 ? DWRITE_TEXT_ALIGNMENT_CENTER :
                           align == 2 ? DWRITE_TEXT_ALIGNMENT_TRAILING : DWRITE_TEXT_ALIGNMENT_LEADING;
    const DWRITE_TRIMMING trimming{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
    Ptr<IDWriteTextFormat> format;
    Ptr<IDWriteInlineObject> ellipsis;
    if (FAILED(writer->CreateTextFormat(family, nullptr, static_cast<DWRITE_FONT_WEIGHT>(weight),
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

Canvas::Ptr<IDWriteTextLayout> Canvas::hitLayout(std::wstring_view value, float size)
{
    if (value.empty())
        return {};
    auto* format = textFormat(size, 400, 0);
    Ptr<IDWriteTextLayout> layout;
    if (!format || FAILED(writer->CreateTextLayout(value.data(), UINT32(value.size()), format,
                                                    FLT_MAX, 2 * size, layout.GetAddressOf())))
        return {};
    return layout;
}

float Canvas::caretX(std::wstring_view value, float size, size_t position)
{
    if (!position)
        return 0;
    auto layout = hitLayout(value, size);
    if (!layout)
        return 0;
    float x = 0, y = 0;
    DWRITE_HIT_TEST_METRICS hit{};
    layout->HitTestTextPosition(UINT32(std::min(position, value.size()) - 1), TRUE, &x, &y, &hit);
    return x;
}

size_t Canvas::textPosition(std::wstring_view value, float size, float x)
{
    auto layout = hitLayout(value, size);
    if (!layout)
        return 0;
    BOOL trailing = FALSE, inside = FALSE;
    DWRITE_HIT_TEST_METRICS hit{};
    layout->HitTestPoint(x, size, &trailing, &inside, &hit);
    return hit.textPosition + (trailing ? hit.length : 0);
}

Image::Image(Image&& other) noexcept
{
    *this = std::move(other);
}

Image& Image::operator=(Image&& other) noexcept
{
    if (this != &other) {
        reset();
        bitmap = std::move(other.bitmap);
        owner = std::exchange(other.owner, nullptr);
        slot = other.slot;
        if (owner)
            owner->images[slot] = this;
    }
    return *this;
}

void Image::reset() noexcept
{
    if (!owner)
        return;
    // The registry is non-owning. Fill the hole with its last entry so both
    // destruction and moving an image between canvases stay constant time.
    auto& images = owner->images;
    images[slot] = images.back();
    images[slot]->slot = slot;
    images.pop_back();
    owner = nullptr;
    bitmap.Reset();
}

bool Canvas::update(Image& cache, Bgra data)
{
    if (!context || !data.pixels || !data.width || !data.height || data.width > data.stride / 4 ||
        !std::isfinite(data.dpi) || data.dpi <= 0)
        return false;
    const auto alpha = data.premultiplied ? D2D1_ALPHA_MODE_PREMULTIPLIED : D2D1_ALPHA_MODE_IGNORE;
    if (cache.owner == this) {
        const auto pixels = cache.bitmap->GetPixelSize();
        float dpiX, dpiY;
        cache.bitmap->GetDpi(&dpiX, &dpiY);
        if (pixels.width == data.width && pixels.height == data.height && dpiX == data.dpi &&
            dpiY == data.dpi && cache.bitmap->GetPixelFormat().alphaMode == alpha) {
            if (SUCCEEDED(cache.bitmap->CopyFromMemory(nullptr, data.pixels, data.stride)))
                return true;
            cache.reset();
            return false;
        }
    }

    const auto props = D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_NONE,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, alpha), data.dpi, data.dpi);
    Ptr<ID2D1Bitmap1> bitmap;
    if (FAILED(context->CreateBitmap({data.width, data.height}, data.pixels, data.stride,
                                     props, bitmap.GetAddressOf())))
        return false;

    cache.reset();
    images.push_back(&cache);
    cache.owner = this;
    cache.slot = images.size() - 1;
    cache.bitmap = std::move(bitmap);
    return true;
}

bool Canvas::image(const Image& cache, Rect bounds, bool flip, float opacity, ImageFit fit)
{
    const float width = bounds.right - bounds.left, height = bounds.bottom - bounds.top;
    if (cache.owner != this || width <= 0 || height <= 0)
        return false;

    const float x = (bounds.left + bounds.right) / 2, y = (bounds.top + bounds.bottom) / 2;
    const auto size = cache.size();
    Rect source{0, 0, size.width, size.height};
    if (fit == ImageFit::Contain) {
        const float scale = std::min(width / size.width, height / size.height);
        const float dx = size.width * scale / 2, dy = size.height * scale / 2;
        bounds = {x - dx, y - dy, x + dx, y + dy};
    } else if (fit == ImageFit::Cover) {
        const float scale = std::max(width / size.width, height / size.height);
        const float dx = (size.width - width / scale) / 2, dy = (size.height - height / scale) / 2;
        source = {dx, dy, size.width - dx, size.height - dy};
    }

    D2D1::Matrix3x2F previous;
    if (flip) {
        context->GetTransform(&previous);
        context->SetTransform(D2D1::Matrix3x2F(-1, 0, 0, 1, 2 * x, 0) * previous);
    }
    context->DrawBitmap(cache.bitmap.Get(), &bounds, opacity, D2D1_INTERPOLATION_MODE_LINEAR, &source);
    if (flip)
        context->SetTransform(previous);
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

void Canvas::clip(Rect bounds)
{
    context->PushAxisAlignedClip(bounds, D2D1_ANTIALIAS_MODE_ALIASED);
}

void Canvas::unclip()
{
    context->PopAxisAlignedClip();
}

} // namespace ui
