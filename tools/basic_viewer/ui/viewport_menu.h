#pragma once

// ============================================================================
// The viewport's menu: a label in the 3D view's top-left corner, where 3ds Max
// puts its viewport labels, that opens every display option in one place — the
// camera the view is seen through, how the geometry is drawn, the debug views,
// what else the scene shows, and in the Nodes workspace which nodes it marks.
// The label names the camera and the geometry mode, so the view says what it is
// without being opened.
//
// Everything here writes the setting it names; the renderer draws what the
// settings say (DEBUG_VIEW_DESIGN.md §9 for the geometry modes).
// ============================================================================

#include <string>

namespace whiteout::flakes {

struct UiContext;
namespace edit {
class EditSession;
}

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
    /// because a window appearing takes focus and closes popups — and, with
    /// @p nodes, its Nodes submenu.
    void HoldOpenForShot(bool nodes = false) {
        shotHold_ = true;
        shotNodes_ = nodes;
    }

    /// 3ds Max's "Create Camera From View": a camera node where the view stands,
    /// looking where it looks, and the view then looking through it. View ▸
    /// Create Camera From View, and the harness.
    void CreateCameraFromView();

private:
    /// What the label says: the camera, then the geometry mode or the debug
    /// view in its place.
    const char* LabelText();
    void BuildItems();
    /// Perspective or, under Camera, one of the model's cameras; and a camera
    /// made from the view.
    void BuildView();
    void BuildGeometry();
    void BuildDebugViews();
    void BuildLod();
    void BuildShow();
    void BuildPhysics();
    /// The Nodes workspace's marker filters, which gate picking as well.
    void BuildNodes();
    void BuildGraphics();
    /// The session whose node bodies the view draws: the Nodes workspace's, or
    /// null anywhere else.
    edit::EditSession* NodesShown();

    UiContext& ctx_;
    std::string label_;
    bool showViewCube_ = true;
    bool shotHold_ = false;
    bool shotNodes_ = false;
};

} // namespace whiteout::flakes
