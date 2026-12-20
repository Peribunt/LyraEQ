// SPDX-License-Identifier: GPL-2.0-or-later
#include <ui/workspace.h>
#include <cassert>
#include <climits>

using namespace ui;

static constexpr bool strips()
{
    Layout layout(box(10, 15, 12, 8));
    if (layout.top(3).bottom != 18 || layout.right(4).left != 18) return false;
    if (widthOf(layout.left(-1)) != 0 || layout.bottom(20).top != 18) return false;
    return widthOf(layout.rest()) == 8 && heightOf(layout.rest()) == 0;
}
static_assert(strips());
static_assert(contains(around({3, 3}, 2), {1, 1}));
static_assert(!contains(around({3, 3}, 2), {5, 1}));
static_assert(inset(box(1, 2, 4, 8), 20).left == 3);
static_assert(cell(box(11, 12, 62, 24), 3, 2, 2, 2, 4).left == 43);
static_assert(cell(box(11, 12, 62, 24), 3, 2, 2, 2, 4).top == 26);
static_assert(widthOf(cell(box(0, 0, 60, 10), 6, 3, 2)) == 0);
static_assert(widthOf(cell(box(0, 0, 3, 4), 0, 2, 1, 20)) == 0);

static void responsive()
{
    constexpr auto tracks = std::array{fixed(30), weight(1, 10), weight(2)};
    constexpr auto row = stack(box(10, 5, 140, 20), Axis::Horizontal, tracks, 5);
    static_assert(widthOf(row[0]) == 30 && widthOf(row[1]) == 40 && widthOf(row[2]) == 60);
    static_assert(row[2].right == 150);
    constexpr auto column = stack(box(10, 5, 140, 20), Axis::Vertical, tracks, 5);
    static_assert(column[0].bottom == 20 && column[1].top == 20 && column[1].bottom == 25);
    static_assert(column[2].top == column[2].bottom);

    const Rect view = box(30, 40, 80, 50);
    auto rows = visibleRows(view, 100, 10, 15);
    assert(rows.first == 1 && rows.last == 7);
    assert(rows.row(1).top == 35 && rows.row(6).bottom == 95);
    rows = visibleRows(view, 100, 10, 20, 2);
    assert(rows.first == 0 && rows.last == 9);
    rows = visibleRows(view, 100, 10, 999);
    assert(rows.offset == 950 && rows.first == 95 && rows.last == 100);
    rows = visibleRows(view, 2, 10, -1, INT_MAX);
    assert(rows.first == 0 && rows.last == 2 && rows.maxOffset == 0);
    rows = visibleRows(view, INT_MAX, 10, 1e12f);
    assert(rows.first == INT_MAX-5 && rows.last == INT_MAX && rows.row(INT_MAX-1).bottom == 90);
    assert(visibleRows(view, 10, 0, 1).last == 0);
    assert(visibleRows(box(0, 0, 10, 0), 10, 10, 1).last == 0);
}

static void tabs()
{
    Workspace w;
    assert(!w.dock(0) && !w.dock(1, 99));
    assert(w.dock(1) && w.dock(2) && w.dock(3, 1));
    assert(w.pane(1) == w.pane(2) && w.pane(2)->active == 3);
    assert(w.close(3) && w.pane(1)->active == 2);
    assert(!w.dock(2, 2, Dock::Left) && !w.dock(2, 99, Dock::Right));
    assert(!w.dock(2, 1, Dock::Right, 1));
    assert(w.pane(1)->tabs.size() == 2 && w.pane(1)->active == 2);
    assert(w.dock(1, 2) && w.pane(2)->tabs.front() == 2);
    assert(w.dock(1, 2, Dock::Bottom, .25f));
    w.layout(box(5, 10, 90, 110), 10, 20, 10);
    assert(w.pane(2)->bounds.bottom == 85 && w.pane(1)->bounds.top == 95);
    assert(w.dock(2, 1) && w.activate(1) && w.close(2));
    assert(w.pane(1)->active == 1 && !w.pane(2));
    assert(w.close(1) && !w.close(1) && !w.activate(1));
    assert(w.dock(3) && !w.pane(1));
}

static void splits()
{
    Workspace w;
    assert(w.dock(1) && w.dock(2, 1, Dock::Right, .25f) && w.dock(3, 1, Dock::Left));
    const Rect area = box(10, 20, 330, 200);
    w.layout(area, 10, 80, 40);
    SplitId outer = 0, inner = 0;
    w.visit([](const DockPane& pane) { assert(pane.tabs.size() == 1); },
            [&](const DockSplit& split) {
                if (widthOf(split.bounds) == 330) outer = split.id;
                else inner = split.id;
            });
    assert(outer && inner && inner != outer);
    assert(widthOf(w.pane(2)->bounds) == 80);
    assert(w.resize(outer, {-1000, 0}));
    assert(widthOf(w.pane(3)->bounds) == 80 && widthOf(w.pane(1)->bounds) == 80);
    assert(w.pane(2)->bounds.left == 190 && !w.resize(inner, {80, 0}));

    // All three panes and both dividers share even a sub-minimum allocation.
    w.layout(box(10, 20, 26, 1), 10, 80, 40);
    for (auto id : {1, 2, 3}) assert(widthOf(w.pane(id)->bounds) == 8);
    assert(!w.resize(outer, {20, 0}));
    w.layout(area, 10, 80, 40);
    assert(w.pane(2)->bounds.left == 190);

    // Moving a sole tab into its sibling's subtree promotes the sibling and
    // retires only the parent handle, not the surviving divider or panels.
    assert(w.dock(2, 1));
    w.layout(area, 10, 80, 40);
    assert(!w.resize(outer, {80, 0}) && w.resize(inner, {200, 0}));
    assert(w.pane(2) == w.pane(1) && w.pane(3)->bounds.right == 195);
    assert(w.close(3));
    w.layout(area);
    assert(!w.resize(inner, {100, 0}) && widthOf(w.pane(2)->bounds) == 330);
}

int main()
{
    responsive();
    tabs();
    splits();
}
