// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "canvas.h"
#include "lyra_engine.h"
#include <algorithm>
#include <array>

// Parallelograms retain their own surface coordinates in the axonometric view.
struct Quad {
    Point a, b, c, d;
    Point at(float u, float v) const
    {
        return {a.x+u*(b.x-a.x)+v*(d.x-a.x),a.y+u*(b.y-a.y)+v*(d.y-a.y)};
    }
    bool contains(Point p) const;
};

struct BeamAxes {
    Point forward, side; // Orthonormal screen basis.
    float projection;    // Projected length of a unit acoustic axis.
    Point edge(float half, float sign) const;
    float width(Point offset) const;
};

struct RoomCamera {
    static constexpr float overhead = 1.57079633f;
    float yaw = .56f, tilt = .46f, zoom = 1;
    float scale = 1;
    Rect viewport{};
    Point origin{}, axis[3]{};
    int side = LYRA_LEFT, end = LYRA_FRONT;
    std::array<Quad,LYRA_SURFACES> faces{};

    void fit(const LyraRoom& room, Rect bounds);
    bool topDown() const { return tilt == overhead; }
    int hiddenFace(int row) const { return row==0 ? LYRA_CEILING : (row==1 ? side : end)^1; }
    Rect surfaceTarget(int row) const
    {
        const float y = viewport.top+6+row*44;
        return {viewport.right-144,y,viewport.right-8,y+44};
    }
    Point project(float x, float y, float z) const;
    Point floorDelta(Point delta) const;
    float listenerDepth() const;
    BeamAxes beamAxes(float degrees, float pitch) const;
    float beamSpan() const { return (std::max)(1.45f*scale,64.f); }
    int pick(Point p) const;
};
