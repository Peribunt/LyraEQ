// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <ui/canvas.h>
#include <algorithm>
#include <array>
#include <cmath>

namespace ui {
constexpr Rect box(float x, float y, float w, float h) { return {x, y, x+w, y+h}; }
constexpr Rect around(Point p, float r) { return {p.x-r, p.y-r, p.x+r, p.y+r}; }
constexpr float widthOf(Rect r) { return std::max(0.f, r.right-r.left); }
constexpr float heightOf(Rect r) { return std::max(0.f, r.bottom-r.top); }
constexpr bool contains(Rect r, Point p)
{
    return p.x >= r.left && p.x < r.right && p.y >= r.top && p.y < r.bottom;
}

// Negative padding expands. Excess padding collapses each axis at its center.
constexpr Rect inset(Rect r, float padding)
{
    const float x = std::min(padding, widthOf(r)*.5f);
    const float y = std::min(padding, heightOf(r)*.5f);
    return {r.left+x, r.top+y, std::max(r.left+x, r.right-x), std::max(r.top+y, r.bottom-y)};
}

class Layout {
public:
    constexpr explicit Layout(Rect area) : bounds(inset(area, 0)) {}
    constexpr Rect rest() const { return bounds; }

    constexpr Rect top(float size)
    {
        Rect strip = bounds;
        strip.bottom = bounds.top = std::clamp(bounds.top+size, bounds.top, bounds.bottom);
        return strip;
    }
    constexpr Rect bottom(float size)
    {
        Rect strip = bounds;
        strip.top = bounds.bottom = std::clamp(bounds.bottom-size, bounds.top, bounds.bottom);
        return strip;
    }
    constexpr Rect left(float size)
    {
        Rect strip = bounds;
        strip.right = bounds.left = std::clamp(bounds.left+size, bounds.left, bounds.right);
        return strip;
    }
    constexpr Rect right(float size)
    {
        Rect strip = bounds;
        strip.left = bounds.right = std::clamp(bounds.right-size, bounds.left, bounds.right);
        return strip;
    }

private:
    Rect bounds;
};

// Row-major. Out-of-range indices return an empty cell at the origin of area.
constexpr Rect cell(Rect area, int index, int columns, int rows = 1, float gapX = 0, float gapY = 0)
{
    if (index < 0 || columns <= 0 || index/columns >= rows) return box(area.left, area.top, 0, 0);
    const auto span = [](float start, float end, int i, int count, float gap) {
        const double length = std::max(0., double(end)-start);
        const double space = count == 1 ? 0. : std::clamp(double(gap), 0., length/(count-1));
        const double step = (length+space)/count;
        const float a = float(start+i*step);
        const float b = i == count-1 ? end : float(start+(i+1)*step-space);
        return std::array<float, 2>{a, std::max(a, b)};
    };
    const auto x = span(area.left, area.right, index%columns, columns, gapX);
    const auto y = span(area.top, area.bottom, index/columns, rows, gapY);
    return {x[0], y[0], x[1], y[1]};
}

enum class Axis { Horizontal, Vertical };
struct Track {
    float minimum, weight;
};
constexpr Track fixed(float size) { return {size, 0}; }
constexpr Track weight(float amount = 1, float minimum = 0) { return {minimum, amount}; }

// Divide spare space by weight after reserving fixed sizes and flexible minima.
// When constrained, remove gaps first, then shrink the reserved sizes together.
template<std::size_t N>
constexpr std::array<Rect, N> stack(Rect area, Axis axis, const std::array<Track, N>& tracks, float gap = 0)
{
    area = inset(area, 0);
    const bool across = axis == Axis::Horizontal;
    const double start = across ? area.left : area.top;
    const double length = (across ? area.right : area.bottom)-start;
    double reserved = 0, weights = 0;
    for (auto track : tracks) {
        reserved += std::max(0.f, track.minimum);
        weights += std::max(0.f, track.weight);
    }
    const double spare = std::max(0., length-reserved);
    constexpr auto gaps = N > 0 ? N-1 : 0;
    const double spacing = std::min(spare, double(std::max(0.f, gap))*gaps);
    const double space = gaps ? spacing/gaps : 0;
    const double scale = reserved > length ? length/reserved : 1;
    const double unit = weights > 0 ? (spare-spacing)/weights : 0;
    std::array<Rect, N> result{};
    double cursor = start;
    for (std::size_t i = 0; i < N; ++i) {
        const auto track = tracks[i];
        const float a = float(cursor);
        cursor += std::max(0.f, track.minimum)*scale + std::max(0.f, track.weight)*unit;
        result[i] = across ? Rect{a, area.top, float(cursor), area.bottom}
                           : Rect{area.left, a, area.right, float(cursor)};
        cursor += space;
    }
    return result;
}

struct ScrollRange {
    int first, last; // [first, last), including overscan
    float offset, maxOffset;
    float left, right, rowHeight;
    double origin;

    // Full bounds; clip to viewport when drawing partially visible rows.
    Rect row(int index) const
    {
        const double y = origin + double(index)*rowHeight;
        return {left, float(y), right, float(y+rowHeight)};
    }
};

inline ScrollRange visibleRows(Rect viewport, int count, float rowHeight, float offset, int overscan = 0)
{
    const float height = heightOf(viewport);
    if (count <= 0 || rowHeight <= 0 || height <= 0 || widthOf(viewport) <= 0) return {};
    // Keep the final row reachable when the DIP offset rounds by multiple rows.
    const double limit = std::max(0., double(count)*rowHeight-height);
    const double scroll = offset >= float(limit) ? limit : std::max(0.f, offset);
    overscan = std::max(0, overscan);
    const double first = std::floor(scroll/rowHeight);
    const double last = std::ceil((scroll+height)/rowHeight);
    return {int(std::max(0., first-overscan)), int(std::min(double(count), last+overscan)),
            float(scroll), float(limit), viewport.left, viewport.right, rowHeight, viewport.top-scroll};
}
} // namespace ui
