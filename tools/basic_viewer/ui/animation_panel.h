#pragma once

// ============================================================================
// The Animations workspace's right-edge panel (EDIT_MODE_ANIMATIONS_DESIGN.md
// §2.5): the frame the Nodes inspector and the Materials panel share, up and
// holding nothing but its title. It is there now so that the 3D view, the view
// cube and the timeline are laid out against their final rectangle; attribute
// animation fills it later (§13).
// ============================================================================

namespace whiteout::flakes {

struct UiContext;

class AnimationPanel {
public:
    explicit AnimationPanel(UiContext& ctx);

    /// Pinned to the right edge while the active document is in the Animations
    /// workspace, and nothing otherwise.
    void Build();

private:
    UiContext& ctx_;
};

} // namespace whiteout::flakes
