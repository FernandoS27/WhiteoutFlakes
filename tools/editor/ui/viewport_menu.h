#pragma once

// ============================================================================
// The viewport bar (VIEWPORT_MENU_REDESIGN.md): three plates in the 3D view's
// top-left corner, where 3ds Max puts its viewport labels, one for each thing
// a view is asked -- through what it looks (View), how it draws the model
// (Shading), and what else it shows (Show). The first two say their answer, so
// the view reads without being opened.
//
// Which rows each menu holds is the active workspace's, from one table
// (edit/viewport_profile.h): a row a workspace has no use for is absent. A row
// writes the workspace's view state or the session's view options and nothing
// else; the app tells the renderer (ViewerApp::ApplyViewport).
// ============================================================================

#include "edit/viewport_profile.h"

#include <string>

namespace whiteout::flakes {

class WorkspaceUi;
struct UiContext;
struct UiFrame;
namespace edit {
class EditSession;
}

class ViewportMenu {
public:
    explicit ViewportMenu(UiContext& ctx);

    /// The plates and, once one is clicked, its menu. Before the node overlay,
    /// so the overlay sees the bar's claim on the mouse.
    void Build(UiFrame& ui);

    /// View ▸ View Cube.
    bool ShowViewCube() const {
        return showViewCube_;
    }

    enum class Plate : u8 { None, View, Shading, Show };
    /// A submenu the `--ui-shot` harness holds open under its plate's menu.
    enum class ShotSubmenu : u8 { None, DebugViews, Geosets, Sensitivity, Lighting };

    /// The `--ui-shot` harness: hold @p plate's menu open -- re-requested every
    /// frame, because a window appearing takes focus and closes popups -- and
    /// @p submenu under it.
    void HoldOpenForShot(Plate plate, ShotSubmenu submenu = ShotSubmenu::None) {
        shotPlate_ = plate;
        shotSubmenu_ = submenu;
    }

    /// Shading ▸ Edges, and its key: where the workspace has them.
    void ToggleEdges();
    /// See-Through with Edges, and back to what was up: the wireframe's key.
    void ToggleWireframe();
    /// The eye: every Show row off and back on, no tick changed.
    void ToggleOverlays();

private:
    /// What a menu's rows read and write this frame.
    struct Frame {
        Workspace workspace = Workspace::Preview;
        edit::EditSession* session = nullptr;
        /// The shown workspace's module, which Show All asks first; null
        /// outside `Build`.
        WorkspaceUi* module = nullptr;
        /// What the app will tell the renderer: the plates and the greyed rows
        /// speak of what is drawn, which a workspace's own surface decides.
        edit::ViewportFrame resolved;
    };
    Frame FrameNow() const;

    /// One plate: its glyph, its words if it has any, and a caret.
    bool PlateButton(const char* id, int icon, const char* text, bool open, bool struck = false);
    /// The plate's menu, hung under it: every row of @p menu the workspace has.
    void BuildMenu(edit::ViewMenu menu, const Frame& frame);
    /// One row, whichever menu it is in. The one place a row is drawn.
    void BuildRow(edit::ViewRow row, const Frame& frame);
    void BuildCameras();
    /// Camera Sensitivity ▸: a slider for each gesture, applied as it moves and
    /// saved when it is let go.
    void BuildSensitivity();
    /// The surface radio's row for one of the four.
    void BuildSurface(edit::ViewRow row, DebugView view, const Frame& frame);
    void BuildDebugViews(const Frame& frame);
    /// The exposure and its Reset, greyed where the picture is not tone mapped.
    void BuildExposure(const Frame& frame);
    /// Lighting ▸: the settings the game in view is lit by, its Settings
    /// page's own rows (ui/lighting_rows.h).
    void BuildLighting();
    /// The level drawn: a parsed file's own, or the one an edited document's
    /// export will write.
    void BuildLod(const Frame& frame);
    /// Geosets ▸: a checkbox per geoset of the focus actor, which hides it from
    /// view without touching the model (DocumentState::hiddenGeosets).
    void BuildGeosets();
    /// References ▸: the planes' tick, each plane's own, and Set Up.
    void BuildReferences(const Frame& frame);
    void BuildWrittenAs(edit::EditSession& session);
    /// What the Shading plate reads: the surface, the workspace's own, or the
    /// debug view picked in its place, and Edges and Vertices when they are on.
    std::string ShadingText(const Frame& frame);
    std::string ViewText();
    /// A surface's or a debug view's name, as its row has it.
    const char* ViewName(DebugView view) const;
    /// The chip: what is hidden, and the way back.
    void BuildHiddenChip(const Frame& frame);
    void ShowAllHidden(const Frame& frame);
    /// A renderer flag's tick, as a row that keeps its menu open.
    void FlagRow(edit::ViewRow row, const Frame& frame, const char* disabledTip = nullptr);

    UiContext& ctx_;
    std::string viewText_;
    std::string shadingText_;
    bool showViewCube_ = true;
    Plate shotPlate_ = Plate::None;
    ShotSubmenu shotSubmenu_ = ShotSubmenu::None;
    /// What each workspace had up before the wireframe's key, to go back to.
    edit::ViewportState beforeWire_[kWorkspaceCount];
    bool wired_[kWorkspaceCount] = {};
};

} // namespace whiteout::flakes
