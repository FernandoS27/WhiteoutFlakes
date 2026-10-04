#pragma once

// ============================================================================
// What every panel of the viewer's UI is handed: the app whose subsystems it
// drives, the frame's settings-changed flag, and the state the Animations
// workspace's panels share.
//
// A widget that changes a persisted setting marks the flag; ViewerUI writes the
// settings file once at the end of the frame when it is set, rather than every
// widget saving on its own.
// ============================================================================

#include "ui/live_tint.h"
#include "whiteout/flakes/types.h"

namespace whiteout::flakes {

namespace edit {
struct NodePose;
struct WheelPreview;
}
class ViewerApp;

struct UiContext {
    ViewerApp& app;
    bool settingsDirty = false;
    /// File ▸ Close Editor was picked. Raised inside the ribbon's own popup and
    /// consumed by ViewerUI after the ribbon is built, because discarding the
    /// buffer reloads the document and a menu cannot do that from inside itself.
    bool closeEditorRequested = false;
    /// The same for a tab's close button (the tab's index) and for File ▸
    /// Exit and the window's own close: each goes through the prompt that asks
    /// to save unsaved edits first.
    i32 closeTabRequested = -1;
    bool quitRequested = false;
    /// File ▸ New (EDIT_MODE_DESIGN.md §1.3) was picked, or Ctrl+N pressed.
    /// Raised by the menu and by the ribbon, consumed by ViewerUI, so neither
    /// has to hold the prompt — `createKeyRequested`'s arrangement.
    bool newModelRequested = false;
    /// The live tint the Mesh workspace's colour and alpha drags hand their
    /// meshes to.
    LiveTint liveTint;
    /// The node wheel's hovered item, as the frame it would make
    /// (EDIT_MODE_READABILITY_DESIGN.md §11.4), or null. Written by the wheel,
    /// read by the node overlay a frame later — the overlay draws first.
    const edit::WheelPreview* wheelPreview = nullptr;
    /// Create Key is wanted open (EDIT_MODE_READABILITY_DESIGN.md §10.7): raised
    /// by the timeline's context menu and by the wheel's `Pose ▸`, consumed by
    /// ViewerUI, so neither has to hold the dialog.
    bool createKeyRequested = false;
    /// The MCP indicator was clicked: ViewerUI opens the MCP log.
    bool mcpLogRequested = false;
    /// While Create Key is up, the pose it would paste. The node overlay draws
    /// it as a ghost of the selection's subtree, a frame later.
    const edit::NodePose* createKeySource = nullptr;
    /// A go-to button (ui::GoToButton) was pressed: the object to open in its
    /// own workspace. Raised by any panel and carried out by ViewerUI as the
    /// next frame starts, so a panel is never torn down under its own click.
    struct GoToRequest {
        enum class Kind : u8 { None, Node, Mesh, Material, Texture };
        Kind kind = Kind::None;
        u32 index = ~0u;
    };
    GoToRequest goTo;

    void MarkSettingsDirty() {
        settingsDirty = true;
    }
    void GoTo(GoToRequest::Kind kind, u32 index) {
        goTo = {kind, index};
    }
};

} // namespace whiteout::flakes
