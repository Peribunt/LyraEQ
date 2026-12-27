// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <windows.h>
#include <d2d1_1.h>
#include <d3d11.h>
#include <dwrite.h>
#include <dxgi1_2.h>
#include <wrl/client.h>

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace ui {

using Point = D2D1_POINT_2F;
using Rect = D2D1_RECT_F;
using Color = unsigned; // 0xRRGGBB

// Top-down BGRA8 rows. Stride is in bytes, including any padding. Alpha is
// ignored unless the caller supplies premultiplied pixels.
struct Bgra {
    const void* pixels;
    UINT width, height, stride;
    float dpi = 96;
    bool premultiplied = false;
};

enum class ImageFit { Contain, Stretch, Cover };

class Canvas;

// Caller-owned GPU cache. Device loss empties it; upload again on the next
// frame. Like its canvas, use and destroy it on the rendering thread.
class Image {
public:
    Image() = default;
    ~Image() { reset(); }
    Image(const Image&) = delete;
    Image& operator=(const Image&) = delete;
    Image(Image&& other) noexcept;
    Image& operator=(Image&& other) noexcept;

    void reset() noexcept;
    explicit operator bool() const noexcept { return owner != nullptr; }
    D2D1_SIZE_F size() const noexcept { return bitmap ? bitmap->GetSize() : D2D1_SIZE_F{}; }

private:
    friend class Canvas;
    Canvas* owner = nullptr;
    size_t slot = 0;
    Microsoft::WRL::ComPtr<ID2D1Bitmap1> bitmap;
};

class Canvas {
public:
    Canvas() = default;
    virtual ~Canvas();
    Canvas(const Canvas&) = delete;
    Canvas& operator=(const Canvas&) = delete;

    // Defaults: textured matte and Segoe UI. Pass nullopt or an empty family
    // to restore the defaults. Changes affect subsequent frames.
    void setBackground(std::optional<Color> color) { background = color; }
    void setFontFamily(std::wstring_view family);

    // Draw in DIPs between a successful begin and its matching end.
    bool begin(HWND window, float dpi);
    bool end();
    // Also called automatically on window changes and device loss. Overrides
    // release their device-bound resources before calling Canvas::releaseDevice.
    virtual void releaseDevice();

    void line(Point a, Point b, Color color, float width = 1, float opacity = 1);
    void fill(Rect bounds, Color color, float radius = 0, float opacity = 1);
    void outline(Rect bounds, Color color, float radius = 0, float width = 1, float opacity = 1);
    void circle(Point center, float radius, Color color, float opacity = 1);
    void ring(Point center, float radius, Color color, float width = 1, float opacity = 1);
    void text(std::wstring_view value, Rect bounds, float size, Color color,
              int weight = 400, int align = 0, float opacity = 1);
    float caretX(std::wstring_view value, float size, size_t position);
    size_t textPosition(std::wstring_view value, float size, float x);
    void path(const std::vector<Point>& points, Color color, float width = 1, float opacity = 1);
    void area(const std::vector<Point>& polygon, Color color, float topY, float bottomY,
              float topAlpha, float bottomAlpha);
    void clip(Rect bounds);
    void unclip();

    // Upload only when pixels change. The source buffer may be reused as soon
    // as update returns. Contain and Cover center the image; flip mirrors X.
    bool update(Image& cache, Bgra data);
    bool image(const Image& cache, Rect bounds, bool flip = false, float opacity = 1,
               ImageFit fit = ImageFit::Contain);

protected:
    template<class T> using Ptr = Microsoft::WRL::ComPtr<T>;
    ID2D1SolidColorBrush* solid(Color color, float opacity);
    Ptr<ID2D1PathGeometry> geometry(const std::vector<Point>& points, bool closed);
    Ptr<ID2D1StrokeStyle> stroke;
    Ptr<ID2D1DeviceContext> context;
    bool frameFailed = false;

private:
    friend class Image;
    struct Font {
        float size;
        int weight, align;
        Ptr<IDWriteTextFormat> format;
    };
    struct Gradient {
        Color color;
        float topAlpha, bottomAlpha;
        Ptr<ID2D1LinearGradientBrush> brush;
    };

    bool prepareFactories();
    bool createDevice(HWND window, UINT width, UINT height, D3D_DRIVER_TYPE driver);
    bool bindTarget(float dpi);
    bool createShaders(ID3D11Device* device);
    bool drawMatte();
    IDWriteTextFormat* textFormat(float size, int weight, int align);
    Ptr<IDWriteTextLayout> hitLayout(std::wstring_view value, float size);
    ID2D1LinearGradientBrush* gradient(Color color, float topAlpha, float bottomAlpha);

    Ptr<ID2D1Factory1> factory;
    Ptr<IDWriteFactory> writer;
    std::wstring fontFamily;
    std::vector<Font> fonts;
    std::optional<Color> background;

    HWND targetWindow = nullptr;
    UINT pixelWidth = 0, pixelHeight = 0;
    Ptr<ID3D11DeviceContext> immediate;
    Ptr<ID3D11VertexShader> cover;
    Ptr<ID3D11PixelShader> matte;
    Ptr<ID3D11Buffer> matteParams;
    Ptr<ID3D11RenderTargetView> target;
    Ptr<IDXGISwapChain1> swapChain;
    Ptr<ID2D1SolidColorBrush> brush;
    std::vector<Gradient> gradients;
    std::vector<Image*> images;
};

} // namespace ui
