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
namespace shots {
struct NormalsShots;
}

class NormalsWheel {
public:
    NormalsWheel(UiContext& ctx, NormalsOverlay& overlay, MeshOverlay& meshes);

    /// One frame, after the overlay: the ring is the last claim on the button.
    void Build();
    /// Down, with the tab it opened on forgotten: every frame it is not up.
    void StandDown();
    bool IsOpen() const {
        return popup_.IsOpen();
    }

private:
    friend struct shots::NormalsShots;

    edit::NormalsWheelState State(edit::EditSession& session) const;
    void Run(edit::EditSession& session, u32 id);

    UiContext& ctx_;
    NormalsOverlay& overlay_;
    MeshOverlay& meshes_;
    WheelPopup popup_{"##normalswheel"};
    /// The buffer it opened on: a ring opened on one tab never fires on the next.
    const edit::EditSession* session_ = nullptr;
    /// Held open by a shot (harness/shots/shots_normals.cpp) at `shotAt_`,
    /// with `shotSubmenu_` over it, until it stands down.
    bool shotHold_ = false;
    edit::NormalsSubmenu shotSubmenu_ = edit::NormalsSubmenu::None;
    ImVec2 shotAt_{-1.0f, -1.0f};
};

} // namespace whiteout::flakes
