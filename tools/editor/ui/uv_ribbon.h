#pragma once

// The UV workspace's ribbon groups (EDIT_MODE_UV_REDESIGN.md §6.1), ordered by
// use -- Select, Cut, Unwrap, Pack, Check, Straighten, Arrange -- between the
// ribbon's own Document, Edit and Tools. Each step's main command is its large
// button. Each button runs the command its key and its wheel sector run,
// through the overlay, and its tooltip names the key.

#include "edit/uv_edits.h"

#include <functional>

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
    void BuildSelect();
    void BuildCut();
    void BuildUnwrap();
    void BuildPack();
    void BuildCheck();
    void BuildStraighten();
    void BuildArrange();
    /// A named command, which the wheel's centre can then repeat.
    void Run(const std::function<edit::UvRefusal(const edit::ElementScope&)>& command, const char* key,
             bool needsSelection);

    UiContext& ctx_;
    UvOverlay& overlay_;
    UvPanel& panel_;
    UvWindow& window_;
};

} // namespace whiteout::flakes
