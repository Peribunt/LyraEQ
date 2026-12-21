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
                   D2D1_VECTOR_3F light, float pitch, int mirror, Headphones style, bool woofer);
    void stand(Point base, Point center, float tilt, float scale, bool woofer);
    void beginScene(float right,float bottom);
    void endScene();
    bool beginMirror(const std::vector<Point>& pane, float opacity);
    void endMirror();
    void illuminate(Point center, Point u, Point v, float radius, float intensity);
    void contactShadow(Point a, Point b, Point inward);
    void modelShadow(Point center, Point across, Point down, int index, float yaw, float tilt,
                     float pitch, Headphones style, bool woofer, float opacity);
    void standShadow(Point base, Point across, Point down, Point tip, bool woofer);
    void material(int id, Point origin, Point across, Point down, float width, float height, float light);

private:
    Ptr<ID2D1Bitmap1> scene;
    ui::Image preview;
    Ptr<ID2D1Image> screen;
    float screenDpi = 96;
    Ptr<ID2D1RadialGradientBrush> radiance, coverage;
    Ptr<ID2D1LinearGradientBrush> occlusion;
    // Tangent-space light from left, right, top and bottom.
    std::vector<std::array<Ptr<ID2D1BitmapBrush1>,4>> finishes;
    struct Model {
        Ptr<ID2D1Bitmap1> image;
        float angle = 0, tilt = 0, pitch = 0;
        D2D1_VECTOR_3F light{};
        Headphones style{};
        bool woofer = false;
    };
    Model models[4][2+LYRA_MAX_SPEAKERS], shadows[1+LYRA_MAX_SPEAKERS];
    bool projectModel(Model& model,int index,float angle,float tilt,D2D1_VECTOR_3F source,
                      float pitch,int mirror,Headphones style,bool woofer,bool shadow);
};
