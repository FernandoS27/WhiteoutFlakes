#pragma once

// ============================================================================
// The Skin wheel (EDIT_MODE_SKIN_UX_DESIGN.md §4): a quick right click over the
// view in the Skin workspace opens a ring of the commands skinning reaches for
// most, with Bones Here ▸ -- the bones under the pointer -- one direction away.
//
// The rings are `edit/skin_wheel_commands`', the popup `ui/wheel_popup`'s, and
// every command the overlay's own, so a ring asks UX §9's question exactly
// where the ribbon would. This file is the wiring: when it opens, what it
// reads, and what a chosen entry runs.
//
// A right click never changes the point selection here: a Skin selection is
// often hundreds of points picked by hand. The point under the pointer feeds
// Bones Here ▸ only.
// ============================================================================

#include "edit/skin_wheel_commands.h"
#include "ui/wheel_popup.h"
#include "whiteout/flakes/types.h"

#include <imgui.h>

#include <vector>

namespace whiteout::flakes {

class SkinOverlay;
struct UiContext;

namespace edit {
class EditSession;
}

class SkinWheel {
public:
    SkinWheel(UiContext& ctx, SkinOverlay& overlay);

    /// One frame, after the skin overlay: it reads the overlay's claims on the
    /// right button (a stroke, the radial control, New Part) this frame.
    void Build();
    /// Whether the ring was up at the end of the last frame: the overlay reads
    /// it a frame late, as the node overlay reads the node wheel's.
    bool IsOpen() const {
        return popup_.IsOpen();
    }

    /// Open the wheel for `--ui-shot`, at @p at -- when negative, at the
    /// harness's pointer, or the view's middle without one -- with @p submenu
    /// open over it. Which ring follows the tool
    /// and the selection, as a right click's does. The request stays set, for
    /// `NodeWheel::HoldOpenForShot`'s reason.
    void HoldOpenForShot(edit::SkinSubmenu submenu = edit::SkinSubmenu::None, ImVec2 at = ImVec2(-1.0f, -1.0f)) {
        shotHold_ = true;
        shotSubmenu_ = submenu;
        shotAt_ = at;
    }

private:
    edit::SkinWheelState State(const edit::EditSession& session, edit::SkinSubmenu open) const;
    /// Bones Here ▸ from what is under @ref at_ now (§4.3).
    void FindBonesHere(const edit::EditSession& session);
    /// Run the entry @p id: one of the overlay's commands, or a change to the
    /// session's tool, brush or view.
    void Run(edit::EditSession& session, u32 id);

    UiContext& ctx_;
    SkinOverlay& overlay_;
    WheelPopup popup_{"##skinwheel"};
    edit::SkinRing ring_ = edit::SkinRing::Empty;
    /// The buffer it opened on: a ring opened on one tab never fires on the next.
    const edit::EditSession* session_ = nullptr;
    /// Where the ring opened, and Bones Here ▸, found once as it did (§4.3).
    ImVec2 at_{0.0f, 0.0f};
    std::vector<edit::SkinWheelBone> here_;
    bool shotHold_ = false;
    edit::SkinSubmenu shotSubmenu_ = edit::SkinSubmenu::None;
    ImVec2 shotAt_{-1.0f, -1.0f};
};

} // namespace whiteout::flakes
