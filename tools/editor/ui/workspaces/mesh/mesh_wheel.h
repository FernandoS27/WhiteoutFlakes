#pragma once

// ============================================================================
// The Mesh wheel (EDIT_MODE_MODELLING_DESIGN.md §5.7): a quick right click over
// the view in the Mesh workspace opens the level's own tools in a ring, with
// Level ▸ one direction away.
//
// The rings are `edit/mesh_wheel_commands`', the popup `ui/wheel_popup`'s, and
// every command the overlay's own -- the same call the ribbon button of that
// name makes -- so a ring can never mean something the ribbon does not.
//
// A right click never changes the element selection here, and the wheel stands
// down whenever the overlay has already claimed the button: over an open
// preview a right click cancels it, and in a click mode it ends or commits it
// (§5.4). The ring is the last claim on the button, as the Skin wheel is on its
// own.
// ============================================================================

#include "edit/mesh_wheel_commands.h"
#include "ui/wheel_popup.h"
#include "whiteout/flakes/types.h"

#include <imgui.h>

namespace whiteout::flakes {

class ElementOverlay;
class MeshOverlay;
class MeshPanel;
struct UiContext;

namespace edit {
class EditSession;
}

class MeshWheel {
public:
    MeshWheel(UiContext& ctx, ElementOverlay& elements, MeshOverlay& meshes, MeshPanel& panel);

    /// One frame, after the element overlay: it reads what the overlay has
    /// claimed on the right button this frame.
    void Build();
    /// Every frame the Mesh workspace is not shown: the ring closes.
    void StandDown();
    /// Whether the ring was up at the end of the last frame.
    bool IsOpen() const {
        return popup_.IsOpen();
    }

    /// Open the wheel for `--ui-shot`, at @p at -- when negative, at the
    /// harness's pointer, or the view's middle without one -- with @p submenu
    /// open over it. Which ring follows the level, as a right click's does. The
    /// request stays set, for `SkinWheel::HoldOpenForShot`'s reason: a window
    /// appearing takes focus and closes popups.
    void HoldOpenForShot(edit::MeshSubmenu submenu = edit::MeshSubmenu::None,
                         ImVec2 at = ImVec2(-1.0f, -1.0f)) {
        shotHold_ = true;
        shotSubmenu_ = submenu;
        shotAt_ = at;
    }

private:
    edit::MeshWheelState State(const edit::EditSession& session) const;
    /// Run the entry @p id: one of the overlay's commands, the view's, or a
    /// level change.
    void Run(edit::EditSession& session, u32 id);

    UiContext& ctx_;
    ElementOverlay& elements_;
    MeshOverlay& meshes_;
    MeshPanel& panel_;
    WheelPopup popup_{"##meshwheel"};
    /// The buffer it opened on: a ring opened on one tab never fires on the next.
    const edit::EditSession* session_ = nullptr;
    ImVec2 at_{0.0f, 0.0f};
    bool shotHold_ = false;
    edit::MeshSubmenu shotSubmenu_ = edit::MeshSubmenu::None;
    ImVec2 shotAt_{-1.0f, -1.0f};
};

} // namespace whiteout::flakes
