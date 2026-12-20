// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <ui/layout.h>
#include <ui/theme.h>
#include <algorithm>
#include <optional>
#include <vector>

namespace ui {
// Zero is reserved for empty space. Use a stable index for repeated controls.
template<class Id> struct Hit {
    Id id{};
    int index = 0;
    constexpr explicit operator bool() const { return id!=Id{}; }
    constexpr bool operator==(Hit b) const { return id==b.id && index==b.index; }
    constexpr bool operator!=(Hit b) const { return !(*this==b); }
};

template<class Id> class Input {
public:
    using Target = Hit<Id>;
    struct Region { Target hit; Rect rect; bool focusable; };
    Motion motion;
    Point mouse{-1,-1}, origin{};
    Target hover{}, pressed{}, focus{};
    bool keyboard = false;

    void beginInput(ULONGLONG time = GetTickCount64())
    {
        motion.begin(time);
        if (current!=hover) {
            previous = current;
            previousAmount = progress;
            current = hover;
            hoverAt = motion.now;
        }
        progress = motion.enabled ? std::min(1.f,float(motion.now-hoverAt)/100.f) : 1.f;
        if (progress<1) motion.active = true;
        regions.clear();
        first = 0;
        overlay = false;
    }
    float highlight(Target hit) const
    {
        if (hit==current) return progress;
        return hit==previous ? previousAmount*(1-progress) : 0.f;
    }
    // Call after drawing the underlying layer. Only the uppermost layer can receive input.
    void beginOverlay() { first = regions.size(); overlay = true; }
    bool overlayOpen() const { return overlay; }
    bool zone(Rect r, Id id, int index = 0, bool focusable = true)
    {
        if (clip) r = intersect(*clip,r);
        if (id==Id{} || r.left>=r.right || r.top>=r.bottom) return false;
        regions.push_back({{id,index},r,focusable});
        return hover==Target{id,index};
    }
    Target pick(Point p) const
    {
        for (auto i=regions.size(); i>first; --i)
            if (contains(regions[i-1].rect,p)) return regions[i-1].hit;
        return {};
    }
    const Region* findRegion(Target hit) const
    {
        if (hit) for (auto i=regions.size(); i>first; --i)
            if (regions[i-1].hit==hit) return &regions[i-1];
        return nullptr;
    }
    const Region* finishInput()
    {
        const auto* r = findRegion(focus);
        if (!r || !r->focusable) { focus = {}; keyboard = false; return nullptr; }
        return keyboard ? r : nullptr;
    }
    void traverse(bool reverse)
    {
        const size_t count = regions.size()-first;
        auto currentRegion = findRegion(focus);
        size_t pos = currentRegion ? size_t(currentRegion-regions.data())-first : reverse ? 0 : count;
        for (size_t n=0;n<count;++n) {
            pos = reverse ? (pos==0 ? count-1 : pos-1) : (pos+1>=count ? 0 : pos+1);
            const auto& next = regions[first+pos];
            // A compound control can expose several mouse regions for one
            // action. Only its topmost region participates in the tab order.
            if (next.focusable && findRegion(next.hit)==&next) {
                keyboard = true;
                focus = next.hit;
                return;
            }
        }
        focus = {};
        keyboard = false;
    }
    void press(Target hit)
    {
        pressed = hit;
        origin = mouse;
        keyboard = false;
        const auto* region = findRegion(hit);
        focus = region && region->focusable ? hit : Target{};
    }
    Target release(Target over)
    {
        const auto result = pressed==over ? pressed : Target{};
        pressed = {};
        return result;
    }
    bool dragged(float threshold) const
    {
        const float dx = mouse.x-origin.x, dy = mouse.y-origin.y;
        return pressed && dx*dx+dy*dy>=threshold*threshold;
    }
protected:
    std::optional<Rect> clipRegions(Rect r)
    {
        const auto old=clip;
        clip = old ? intersect(*old,r) : r;
        return old;
    }
    void restoreRegions(std::optional<Rect> old) { clip=old; }
private:
    static Rect intersect(Rect a,Rect b)
    {
        return {std::max(a.left,b.left),std::max(a.top,b.top),std::min(a.right,b.right),std::min(a.bottom,b.bottom)};
    }
    std::optional<Rect> clip;
    bool overlay = false;
    std::vector<Region> regions;
    size_t first = 0;
    Target previous{}, current{};
    ULONGLONG hoverAt = 0;
    float progress = 1, previousAmount = 0;
};
}
