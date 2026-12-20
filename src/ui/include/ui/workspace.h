// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <ui/layout.h>
#include <cstdint>
#include <memory>
#include <variant>
#include <vector>

namespace ui {
using PanelId = std::uint64_t; // application-owned, nonzero
using SplitId = std::uint64_t; // valid until one side of this split disappears

enum class Dock { Tab, Left, Right, Top, Bottom };

struct DockPane {
    Rect bounds{};
    std::vector<PanelId> tabs;
    PanelId active = 0;
};

struct DockSplit {
    SplitId id;
    Axis axis; // Horizontal divides left/right; Vertical divides top/bottom.
    float ratio; // preferred first-child share, independent of temporary constraints
    Rect bounds{}, divider{};
};

class Workspace {
public:
    // Add or move panel, making it active. A tab follows target; a side takes
    // share of the target pane. With no target, activate or append at the first pane.
    bool dock(PanelId panel, PanelId target = 0, Dock where = Dock::Tab, float share = .5f);
    bool activate(PanelId panel);
    bool close(PanelId panel);
    const DockPane* pane(PanelId panel) const;

    // Lay out after docking, closing or changing bounds. Resize a divider in
    // these same coordinates. Minimum dimensions include any tab strip.
    void layout(Rect area, float gap = 6, float minWidth = 80, float minHeight = 48);
    bool resize(SplitId id, Point dividerCenter);

    // Visit the read-only tree in layout order. Keep IDs, not references,
    // across mutations and defer structural edits until traversal is finished.
    template<class OnPane, class OnSplit>
    void visit(OnPane&& onPane, OnSplit&& onSplit) const
    {
        if (root) root->visit(onPane, onSplit);
    }

private:
    struct Node;
    struct Branch {
        DockSplit split;
        std::unique_ptr<Node> first, second;
    };
    struct Node {
        std::variant<DockPane, Branch> value;
        Point minimum{};

        Node* find(PanelId panel);
        static bool erase(std::unique_ptr<Node>& node, PanelId panel);
        Point measure(Point paneSize, float gap);
        void arrange(Rect area, float gap);
        bool resize(SplitId id, Point center);

        template<class OnPane, class OnSplit>
        void visit(OnPane& onPane, OnSplit& onSplit) const
        {
            if (auto pane = std::get_if<DockPane>(&value)) {
                onPane(*pane);
            } else {
                const auto& branch = std::get<Branch>(value);
                onSplit(branch.split);
                branch.first->visit(onPane, onSplit);
                branch.second->visit(onPane, onSplit);
            }
        }
    };
    std::unique_ptr<Node> root;
    SplitId nextSplit = 1;
    bool arranged = false;
};
} // namespace ui
