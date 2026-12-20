// SPDX-License-Identifier: GPL-2.0-or-later
#include <ui/workspace.h>
#include <iterator>
#include <utility>

namespace ui {
Workspace::Node* Workspace::Node::find(PanelId panel)
{
    if (auto pane = std::get_if<DockPane>(&value)) {
        const auto& tabs = pane->tabs;
        return !panel || std::find(tabs.begin(), tabs.end(), panel) != tabs.end() ? this : nullptr;
    }
    auto& branch = std::get<Branch>(value);
    if (auto found = branch.first->find(panel)) return found;
    return branch.second->find(panel);
}

const DockPane* Workspace::pane(PanelId panel) const
{
    auto node = root && panel ? root->find(panel) : nullptr;
    return node ? &std::get<DockPane>(node->value) : nullptr;
}

bool Workspace::activate(PanelId panel)
{
    auto node = root && panel ? root->find(panel) : nullptr;
    if (!node) return false;
    std::get<DockPane>(node->value).active = panel;
    return true;
}

bool Workspace::Node::erase(std::unique_ptr<Node>& node, PanelId panel)
{
    if (auto pane = std::get_if<DockPane>(&node->value)) {
        auto& tabs = pane->tabs;
        auto it = std::find(tabs.begin(), tabs.end(), panel);
        if (it == tabs.end()) return false;
        it = tabs.erase(it);
        if (tabs.empty()) node.reset();
        else if (pane->active == panel) pane->active = it == tabs.end() ? tabs.back() : *it;
        return true;
    }
    auto& branch = std::get<Branch>(node->value);
    if (!erase(branch.first, panel) && !erase(branch.second, panel)) return false;
    if (!branch.first || !branch.second) {
        // Detach the surviving subtree before deleting its parent.
        auto survivor = std::move(branch.first ? branch.first : branch.second);
        node = std::move(survivor);
    }
    return true;
}

bool Workspace::close(PanelId panel)
{
    if (!root || !panel || !Node::erase(root, panel)) return false;
    arranged = false;
    return true;
}

bool Workspace::dock(PanelId panel, PanelId target, Dock where, float share)
{
    if (!panel || (!target && where != Dock::Tab)) return false;
    if (!root) {
        if (target) return false;
        root = std::make_unique<Node>(Node{DockPane{{}, {panel}, panel}});
        return true;
    }
    if (target == panel) return where == Dock::Tab && activate(panel);
    if (!target && activate(panel)) return true;
    auto destination = root->find(target);
    if (!destination) return false;

    // The target survives detaching the source, even when the source's
    // parent collapses: only ownership moves, never the surviving nodes.
    if (where == Dock::Tab) {
        if (target) close(panel);
        auto& pane = std::get<DockPane>(destination->value);
        auto& tabs = pane.tabs;
        auto pos = target ? std::next(std::find(tabs.begin(), tabs.end(), target)) : tabs.end();
        tabs.insert(pos, panel);
        pane.active = panel;
        return true;
    }
    if (!(share > 0 && share < 1)) return false;
    const bool across = where == Dock::Left || where == Dock::Right;
    const bool before = where == Dock::Left || where == Dock::Top;
    auto incoming = std::make_unique<Node>(Node{DockPane{{}, {panel}, panel}});
    auto existing = std::make_unique<Node>();
    close(panel);
    *existing = std::move(*destination);
    if (!before) std::swap(incoming, existing);
    DockSplit split{nextSplit++, across ? Axis::Horizontal : Axis::Vertical, before ? share : 1-share};
    destination->value = Branch{split, std::move(incoming), std::move(existing)};
    arranged = false;
    return true;
}

// Propagate minima up the tree first: a divider must reserve space for all
// descendants, including any dividers parallel to it.
Point Workspace::Node::measure(Point paneSize, float gap)
{
    auto branch = std::get_if<Branch>(&value);
    if (!branch) return minimum = paneSize;
    const auto a = branch->first->measure(paneSize, gap);
    const auto b = branch->second->measure(paneSize, gap);
    if (branch->split.axis == Axis::Horizontal)
        return minimum = {a.x+gap+b.x, std::max(a.y, b.y)};
    return minimum = {std::max(a.x, b.x), a.y+gap+b.y};
}

void Workspace::Node::arrange(Rect area, float gap)
{
    if (auto pane = std::get_if<DockPane>(&value)) {
        pane->bounds = area;
        return;
    }
    auto& branch = std::get<Branch>(value);
    auto& split = branch.split;
    split.bounds = area;
    const bool across = split.axis == Axis::Horizontal;
    const auto extent = [across](Point p) { return across ? p.x : p.y; };
    const float length = across ? widthOf(area) : heightOf(area);
    const float a = extent(branch.first->minimum), b = extent(branch.second->minimum);
    // Below the minimum, scale both children and the divider together.
    const float scale = std::min(1.f, length/extent(minimum));
    const float divider = gap*scale;
    const float space = length-divider;
    const float size = scale < 1 ? a*scale : std::clamp(space*split.ratio, a, std::max(a, space-b));
    Layout layout(area);
    branch.first->arrange(across ? layout.left(size) : layout.top(size), gap);
    split.divider = across ? layout.left(divider) : layout.top(divider);
    branch.second->arrange(layout.rest(), gap);
}

void Workspace::layout(Rect area, float gap, float minWidth, float minHeight)
{
    if (!root) return;
    gap = std::max(0.f, gap);
    root->measure({std::max(1.f, minWidth), std::max(1.f, minHeight)}, gap);
    root->arrange(inset(area, 0), gap);
    arranged = true;
}

bool Workspace::Node::resize(SplitId id, Point center)
{
    auto branch = std::get_if<Branch>(&value);
    if (!branch) return false;
    auto& split = branch->split;
    if (split.id != id) return branch->first->resize(id, center) || branch->second->resize(id, center);
    const bool across = split.axis == Axis::Horizontal;
    const auto extent = [across](Point p) { return across ? p.x : p.y; };
    const Rect r = split.bounds;
    const float length = across ? widthOf(r) : heightOf(r);
    if (length <= extent(minimum)) return false;
    const float gap = across ? widthOf(split.divider) : heightOf(split.divider);
    const float space = length-gap;
    const float position = across ? center.x-r.left : center.y-r.top;
    const float a = extent(branch->first->minimum), b = extent(branch->second->minimum);
    split.ratio = std::clamp(position-gap*.5f, a, std::max(a, space-b))/space;
    arrange(r, gap);
    return true;
}

bool Workspace::resize(SplitId id, Point dividerCenter)
{
    return root && arranged && root->resize(id, dividerCenter);
}
} // namespace ui
