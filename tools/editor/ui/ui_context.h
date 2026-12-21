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

#include "ui/live_layer_uv.h"
#include "ui/live_tint.h"
#include "whiteout/flakes/types.h"

#include <vector>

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
    /// The live layer UV the TVAnim Editor's drags hand their layer to.
    LiveLayerUv liveLayerUv;
    /// The node wheel's hovered item, as the frame it would make
    /// (EDIT_MODE_READABILITY_DESIGN.md §11.4), or null. Written by the wheel,
    /// read by the node overlay a frame later — the overlay draws first.
    const edit::WheelPreview* wheelPreview = nullptr;
    /// Create Key is wanted open (EDIT_MODE_READABILITY_DESIGN.md §10.7): raised
    /// by the timeline's context menu and by the wheel's `Pose ▸`, consumed by
    /// ViewerUI, so neither has to hold the dialog.
    bool createKeyRequested = false;
    /// The same window wanted open as Multicopy Keys, by the timeline or its menu.
    bool multicopyKeysRequested = false;
    /// A held Tween wanted (EDIT_MODE_ANIMATION_NEXT_PLAN.md P1): raised by its
    /// key and the wheel's `Pose ▸`, consumed by the node overlay, which runs it.
    bool tweenRequested = false;
    /// Hold in Place's window wanted (K4): raised by the wheel's `Pose ▸` and
    /// the keys' menu, opened by the Animations panel.
    bool holdRequested = false;
    /// Copy and Paste in Nodes and in Mesh, by their keys or the wheel:
    /// ViewerUI copies and pastes, asking first when what comes from another
    /// model brings materials or bones, and says what it did.
    bool clipCopyRequested = false;
    bool clipPasteRequested = false;
    /// The MCP indicator was clicked: ViewerUI opens the MCP log.
    bool mcpLogRequested = false;
    /// Show ▸ References ▸ Set Up: ViewerUI opens the reference planes' window.
    bool referencesRequested = false;
    /// UV's link to Re-bake (EDIT_MODE_UV_REDESIGN.md §12) wants the Materials
    /// panel on its Textures tab: raised by UV's panel, consumed by the
    /// Materials panel the next frame it is up, so UV does not hold it.
    bool texturesTabRequested = false;
    /// Edit Mode's Save is wanted, through its picker when the model has no
    /// `.wem` yet: raised by a panel that needs the model's folder, consumed
    /// by ViewerUI, which holds the dialogs.
    bool saveRequested = false;
    /// While Create Key is up, the pose it would paste. The node overlay draws
    /// it as a ghost of the selection's subtree, a frame later.
    const edit::NodePose* createKeySource = nullptr;
    /// The nodes that ghost stands for when not the selection: a saved pose's,
    /// while its row in the Animations panel is hovered
    /// (EDIT_MODE_ANIMATION_NEXT_PLAN.md P3). Their subtrees are drawn.
    const std::vector<u32>* createKeyNodes = nullptr;
    /// A dope sheet row asked for the Curve Editor on its channel
    /// (EDIT_MODE_ANIMATION_NEXT_PLAN.md T3); ~0 for none. Consumed by ViewerUI,
    /// which holds the editor.
    u32 curveChannelRequested = ~0u;
    /// A go-to button (ui::GoToButton) was pressed: the object to open in its
    /// own workspace. Raised by any panel and carried out by ViewerUI as the
    /// next frame starts, so a panel is never torn down under its own click.
    struct GoToRequest {
        enum class Kind : u8 { None, Node, Mesh, Material, Texture };
        Kind kind = Kind::None;
        u32 index = ~0u;
    };
    GoToRequest goTo;
    /// The TVAnim Editor is wanted (EDIT_MODE_TVANIM_DESIGN.md §2.1): open, on
    /// a layer when one is named, or toggled by the ribbon's button. Raised by
    /// the ribbon, the Tools menu, the Materials form and the Curve Editor's
    /// tree, consumed by the window, so none of them has to hold it.
    struct TvAnimRequest {
        bool raised = false;
        bool toggle = false;
        u32 slot = ~0u;
        u32 ordinal = ~0u;
        /// Opened to remove the layer's texture animation: the window asks.
        bool remove = false;
    };
    TvAnimRequest tvAnim;
    void OpenTvAnim(u32 slot = ~0u, u32 ordinal = ~0u, bool remove = false) {
        tvAnim = {true, false, slot, ordinal, remove};
    }
    void ToggleTvAnim() {
        tvAnim = {true, true, ~0u, ~0u, false};
    }

    void MarkSettingsDirty() {
        settingsDirty = true;
    }
    void GoTo(GoToRequest::Kind kind, u32 index) {
        goTo = {kind, index};
    }
};

} // namespace whiteout::flakes
