// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include "../engine/lyra_engine.h"
#include <ui/canvas.h>

#include <array>

using ui::Point;
using ui::Rect;
using ui::Color;

enum class Headphones { Auto, OverEar, Open, OnEar, InEar, Buds, None };
inline constexpr const wchar_t* headphoneNames[] = {
    L"Automatic", L"Over-ear", L"Open-back", L"On-ear", L"In-ear", L"Earbuds", L"No headphones"
};

class Canvas : public ui::Canvas {
public:
    void releaseDevice() override;
    bool cameraFrame(Rect bounds, const unsigned char* data, UINT width, UINT height, UINT stride, bool flip);
    void clearCamera() { preview.reset(); }
    void wave(const std::vector<Point>& points, Color color, float opacity, float softness);
    void cone(const std::vector<Point>& outline, Point source, float radius, float opacity);
    void roomModel(Point center, int index, float angle, float tilt, float scale,
                   D2D1_VECTOR_3F light, float pitch, int mirror, Headphones style);
    void beginScene(float right,float bottom);
    void endScene();
    bool beginMirror(const std::vector<Point>& pane, float opacity);
    void endMirror();
    void illuminate(Point center, Point u, Point v, float radius, float intensity);
    void material(int id, Point origin, Point across, Point down, float width, float height, float light);

private:
    Ptr<ID2D1Bitmap1> scene;
    ui::Image preview;
    Ptr<ID2D1Image> screen;
    float screenDpi = 96;
    Ptr<ID2D1RadialGradientBrush> radiance, coverage;
    // Tangent-space light from left, right, top and bottom.
    std::vector<std::array<Ptr<ID2D1BitmapBrush1>,4>> finishes;
    struct Model {
        Ptr<ID2D1Bitmap1> image;
        float angle = 0, tilt = 0, pitch = 0;
        D2D1_VECTOR_3F light{};
        Headphones style{};
    } models[4][2+LYRA_MAX_SPEAKERS];
};
