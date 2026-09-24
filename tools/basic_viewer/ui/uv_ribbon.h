#pragma once

// The UV workspace's ribbon groups (EDIT_MODE_UV_DESIGN.md §10.5): Level,
// Tool, Selection, Seams, Unwrap, Layout, Sets, between the ribbon's own
// Document, Edit and Tools. Each button runs the command its key and its wheel
// sector run, through the overlay, and its tooltip names the key.

namespace whiteout::flakes {

struct UiContext;
class UvOverlay;
class UvPanel;
class UvWindow;

class UvRibbon {
public:
    UvRibbon(UiContext& ctx, UvOverlay& overlay, UvPanel& panel, UvWindow& window);

    /// Every group, in the design's order.
    void Build();

private:
    void BuildLevel();
    void BuildTool();
    void BuildSelection();
    void BuildSeams();
    void BuildUnwrap();
    void BuildLayout();
    void BuildSets();

    UiContext& ctx_;
    UvOverlay& overlay_;
    UvPanel& panel_;
    UvWindow& window_;
};

} // namespace whiteout::flakes
