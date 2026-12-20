// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include "../engine/lyra_engine.h"
#include <windows.h>
#include <d2d1_1.h>
#include <d3d11.h>
#include <dwrite.h>
#include <dxgi1_2.h>
#include <wrl/client.h>

#include <array>
#include <string_view>
#include <vector>

using Point = D2D1_POINT_2F;
using Rect = D2D1_RECT_F;
using Color = unsigned; // 0xRRGGBB

enum class Headphones { Auto, OverEar, Open, OnEar, InEar, Buds, None };
inline constexpr const wchar_t* headphoneNames[] = {
    L"Automatic", L"Over-ear", L"Open-back", L"On-ear", L"In-ear", L"Earbuds", L"No headphones"
};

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
    float caretX(std::wstring_view value, float size, size_t position);
    size_t textPosition(std::wstring_view value, float size, float x);
    bool cameraFrame(Rect bounds, const unsigned char* data, UINT width, UINT height, UINT stride, bool flip);
    void clearCamera() { preview.Reset(); }
    void path(const std::vector<Point>& points, Color color, float width = 1, float opacity = 1);
    void wave(const std::vector<Point>& points, float opacity);
    void roomModel(Point center, int index, float angle, float tilt, float scale,
                   D2D1_VECTOR_3F light, float pitch, int mirror, Headphones style);
    void beginScene(float right,float bottom);
    void endScene();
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
    Ptr<ID2D1Bitmap1> scene;
    Ptr<ID2D1Bitmap1> preview;
    Ptr<ID2D1Image> screen;
    float screenDpi = 96;
    Ptr<ID2D1SolidColorBrush> brush;
    Ptr<ID2D1RadialGradientBrush> radiance;
    std::vector<Gradient> gradients;
    // Tangent-space light from left, right, top and bottom.
    std::vector<std::array<Ptr<ID2D1BitmapBrush1>,4>> finishes;
    struct Model {
        Ptr<ID2D1Bitmap1> image;
        float angle = 0, tilt = 0, pitch = 0;
        D2D1_VECTOR_3F light{};
        Headphones style{};
    } models[4][2+LYRA_MAX_SPEAKERS];
    bool frameFailed = false;
};
