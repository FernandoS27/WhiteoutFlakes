#pragma once

// The Normals wheel (EDIT_MODE_NORMALS_DESIGN.md §12): `edit/normals_wheel_commands`'
// rings in a `WheelPopup`, opened by a quick right click over the view. Every
// entry is the overlay's own verb -- the call the ribbon button and the key of
// that name make -- so a ring can never mean something they do not.

#include "edit/normals_wheel_commands.h"
#include "ui/wheel_popup.h"

#include <imgui.h>

namespace whiteout::flakes {

struct UiContext;
class MeshOverlay;
class NormalsOverlay;

namespace edit {
class EditSession;
}

class NormalsWheel {
public:
    NormalsWheel(UiContext& ctx, NormalsOverlay& overlay, MeshOverlay& meshes);

    /// One frame, after the overlay: the ring is the last claim on the button.
    void Build();
    bool IsOpen() const {
        return popup_.IsOpen();
    }

    /// Held open for `--ui-shot` at @p at, with @p submenu over it; the request
    /// stays set, as `MeshWheel::HoldOpenForShot`'s does.
    void HoldOpenForShot(edit::NormalsSubmenu submenu, ImVec2 at) {
        shotHold_ = true;
        shotSubmenu_ = submenu;
        shotAt_ = at;
    }

private:
    edit::NormalsWheelState State(edit::EditSession& session) const;
    void Run(edit::EditSession& session, u32 id);

    UiContext& ctx_;
    NormalsOverlay& overlay_;
    MeshOverlay& meshes_;
    WheelPopup popup_{"##normalswheel"};
    /// The buffer it opened on: a ring opened on one tab never fires on the next.
    const edit::EditSession* session_ = nullptr;
    bool shotHold_ = false;
    edit::NormalsSubmenu shotSubmenu_ = edit::NormalsSubmenu::None;
    ImVec2 shotAt_{-1.0f, -1.0f};
};

} // namespace whiteout::flakes
