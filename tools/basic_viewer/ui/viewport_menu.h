#pragma once

// ============================================================================
// The viewport's menu: a label in the 3D view's top-left corner, where 3ds Max
// puts its viewport labels, that opens every display option in one place — the
// camera the view is seen through, how the geometry is drawn and which geosets,
// the debug views, what else the scene shows, and in the Nodes and Animations
// workspaces which nodes it marks.
// The label names the camera and the geometry mode, so the view says what it is
// without being opened.
//
// Everything here writes the setting it names; the renderer draws what the
// settings say (DEBUG_VIEW_DESIGN.md §9 for the geometry modes).
// ============================================================================

#include <string>

namespace whiteout::flakes {

class MeshOverlay;
class SkinOverlay;
struct UiContext;
namespace edit {
class EditSession;
}

class ViewportMenu {
public:
    ViewportMenu(UiContext& ctx, MeshOverlay& meshOverlay, SkinOverlay& skinOverlay);

    /// The label and, once it is clicked, its menu. Before the node overlay, so
    /// the overlay sees the label's claim on the mouse.
    void Build();

    /// Show ▸ View Cube.
    bool ShowViewCube() const {
        return showViewCube_;
    }

    /// A submenu the `--ui-shot` harness holds open under the menu.
    enum class ShotSubmenu { None, Nodes, Geosets, Weights, Stage };

    /// The `--ui-shot` harness: hold the menu open — re-requested every frame,
    /// because a window appearing takes focus and closes popups — and
    /// @p submenu under it.
    void HoldOpenForShot(ShotSubmenu submenu = ShotSubmenu::None) {
        shotHold_ = true;
        shotSubmenu_ = submenu;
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
    /// Geosets ▸: a checkbox per geoset of the focus actor, which hides it from
    /// view without touching the model (DocumentState::hiddenGeosets); in the
    /// Mesh workspace, the selection's Hide and Isolate above them.
    void BuildGeosets();
    void BuildShow();
    void BuildPhysics();
    /// The node markers' filters, which gate picking as well.
    void BuildNodes();
    /// Weights ▸ (EDIT_MODE_SKIN_DESIGN.md §2.5): the view, its contours and
    /// opacity, the dots, and what a click selects.
    void BuildWeights();
    void BuildGraphics();
    /// The session whose node bodies the view draws: the Nodes or Animations
    /// workspace's, or null anywhere else.
    edit::EditSession* NodesShown();
    /// The session while the Effects workspace is up: Stage ▸ shows, and what
    /// the stage does not draw hides (EDIT_MODE_EFFECTS_DESIGN.md §2.5).
    edit::EditSession* EffectsShown();
    void BuildStage(edit::EditSession& session);
    /// The session while the Skin workspace is up, which is the only place
    /// Weights ▸ appears; null otherwise.
    edit::EditSession* WeightsShown();

    UiContext& ctx_;
    MeshOverlay& meshOverlay_;
    SkinOverlay& skinOverlay_;
    std::string label_;
    bool showViewCube_ = true;
    bool shotHold_ = false;
    ShotSubmenu shotSubmenu_ = ShotSubmenu::None;
    /// The hidden-and-frozen note was clicked: open the menu on `Nodes ▸`,
    /// once, next frame (EDIT_MODE_READABILITY_DESIGN.md §8.4).
    bool openNodes_ = false;
};

} // namespace whiteout::flakes
