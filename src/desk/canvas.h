// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <windows.h>
#include <d2d1_1.h>
#include <d3d11.h>
#include <dwrite.h>
#include <dxgi1_2.h>
#include <wrl/client.h>

#include <string_view>
#include <vector>

using Point = D2D1_POINT_2F;
using Rect = D2D1_RECT_F;
using Color = unsigned; // 0xRRGGBB

class Canvas {
public:
    Canvas() = default;
    ~Canvas();
    Canvas(const Canvas&) = delete;
    Canvas& operator=(const Canvas&) = delete;

    // Draw in DIPs between a successful begin and its matching end.
    bool begin(HWND window, float dpi);
    bool end();
    void line(Point a, Point b, Color color, float width = 1, float opacity = 1);
    void fill(Rect bounds, Color color, float radius = 0, float opacity = 1);
    void outline(Rect bounds, Color color, float radius = 0, float width = 1, float opacity = 1);
    void circle(Point center, float radius, Color color, float opacity = 1);
    void ring(Point center, float radius, Color color, float width = 1, float opacity = 1);
    void text(std::wstring_view value, Rect bounds, float size, Color color,
              int weight = 400, int align = 0, float opacity = 1);
    void path(const std::vector<Point>& points, Color color, float width = 1, float opacity = 1);
    void wave(const std::vector<Point>& points, float opacity);
    void roomModel(Point center, int index, float angle, float tilt, float scale,
                   D2D1_VECTOR_3F light, float pitch, int mirror);
    bool beginMirror(const std::vector<Point>& pane, float opacity);
    void endMirror();
    void illuminate(Point center, Point u, Point v, float radius, float intensity);
    void area(const std::vector<Point>& polygon, Color color, float topY, float bottomY,
              float topAlpha, float bottomAlpha);
    void material(int id, Point origin, Point across, Point down, float width, float height, float light);
    void clip(Rect bounds);
    void unclip();

private:
    template<class T> using Ptr = Microsoft::WRL::ComPtr<T>;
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
    void releaseDevice();
    ID2D1SolidColorBrush* solid(Color color, float opacity);
    IDWriteTextFormat* textFormat(float size, int weight, int align);
    Ptr<ID2D1PathGeometry> geometry(const std::vector<Point>& points, bool closed);
    ID2D1LinearGradientBrush* gradient(Color color, float topAlpha, float bottomAlpha);

    Ptr<ID2D1Factory1> factory;
    Ptr<ID2D1StrokeStyle> stroke;
    Ptr<IDWriteFactory> writer;
    std::vector<Font> fonts;

    HWND targetWindow = nullptr;
    UINT pixelWidth = 0, pixelHeight = 0;
    Ptr<ID3D11DeviceContext> immediate;
    Ptr<ID3D11VertexShader> cover;
    Ptr<ID3D11PixelShader> matte;
    Ptr<ID3D11RenderTargetView> target;
    Ptr<IDXGISwapChain1> swapChain;
    Ptr<ID2D1DeviceContext> context;
    Ptr<ID2D1SolidColorBrush> brush;
    Ptr<ID2D1RadialGradientBrush> radiance;
    std::vector<Gradient> gradients;
    std::vector<Ptr<ID2D1BitmapBrush1>> finishes;
    struct Model {
        Ptr<ID2D1Bitmap1> image;
        float angle = 0, tilt = 0, pitch = 0;
        D2D1_VECTOR_3F light{};
    } models[4][3];
    bool frameFailed = false;
};
