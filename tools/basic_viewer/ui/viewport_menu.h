#pragma once

// ============================================================================
// The viewport's menu: a label in the 3D view's top-left corner, where 3ds Max
// puts its viewport labels, that opens every display option in one place — how
// the geometry is drawn, the debug views, what else the scene shows, and in the
// Nodes workspace which nodes it marks. The label names the geometry mode, so
// the view says how it is drawn without being opened.
//
// Everything here writes the setting it names; the renderer draws what the
// settings say (DEBUG_VIEW_DESIGN.md §9 for the geometry modes).
// ============================================================================

namespace whiteout::flakes {

struct UiContext;

class ViewportMenu {
public:
    explicit ViewportMenu(UiContext& ctx);

    /// The label and, once it is clicked, its menu. Before the node overlay, so
    /// the overlay sees the label's claim on the mouse.
    void Build();

    /// Show ▸ View Cube.
    bool ShowViewCube() const {
        return showViewCube_;
    }

    /// The `--ui-shot` harness: hold the menu open — re-requested every frame,
    /// because a window appearing takes focus and closes popups.
    void HoldOpenForShot() {
        shotHold_ = true;
    }

private:
    /// What the label says: the geometry mode, or the debug view in its place.
    const char* LabelText() const;
    void BuildItems();
    void BuildGeometry();
    void BuildDebugViews();
    void BuildLod();
    void BuildShow();
    void BuildPhysics();
    /// The Nodes workspace's marker filters, which gate picking as well.
    void BuildNodes();
    void BuildGraphics();

    UiContext& ctx_;
    bool showViewCube_ = true;
    bool shotHold_ = false;
};

} // namespace whiteout::flakes
