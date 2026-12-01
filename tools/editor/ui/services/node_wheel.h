#pragma once

// ============================================================================
// The node wheel (EDIT_MODE_WHEEL_PLAN.md): a Maya-style marking menu over the
// 3D view, opened by a quick RIGHT CLICK — press and release without moving.
// A right DRAG is still the orbit camera and never opens it.
//
// Which ring the user gets is decided the moment it opens, from whether
// anything is selected, and does not change while it is up (§2): a ring that
// rearranged itself under the pointer because a command emptied the selection
// would be a menu nobody can aim at.
//
// The drawing is `tools::imgui_wheel`'s, the popup's mechanics
// `ui/wheel_popup`'s (shared with the Skin wheel) and the commands are
// `edit::node_commands`' — this file is the wiring: when it opens, what goes in
// each sector for this workspace, and what a chosen sector runs.
//
// It is an undecorated ImGui popup, which is not decoration-avoidance for its
// own sake: a popup closes on Esc and on a click outside, takes
// `WantCaptureMouse` — which stands the orbit camera down AND is what the node
// overlay reads as `blocked`, so the click that fires a sector cannot also land
// on a marker behind it — and can be held open by the `--ui-shot` harness the
// way `ViewportMenu` already is.
// ============================================================================

#include "edit/anim_pose.h"
#include "edit/node_commands.h"
#include "edit/node_edits.h"
#include "edit/wheel_commands.h"
#include "imgui_wheel.h"
#include "ui/wheel_popup.h"
#include "whiteout/flakes/types.h"

#include <array>
#include <optional>
#include <string>
#include <vector>

namespace whiteout::flakes {

class AnimationTimeline;
class NodeOverlay;
class NodeListWindow;
struct UiContext;

class NodeWheel {
public:
    NodeWheel(UiContext& ctx, NodeOverlay& overlay, NodeListWindow& list);
    /// Set Key's timeline, the Animations workspace's, which hands it over when
    /// it is made: after this wheel, which ViewerUI makes with the services.
    void SetTimeline(AnimationTimeline& timeline) {
        timeline_ = &timeline;
    }

    /// One frame, after the node overlay: it reads the overlay's own claim on
    /// the right button (Create's cancel, Link's pick) and is last in that
    /// queue (§1). Draws nothing outside the Nodes and Animations workspaces.
    void Build();

    /// Whether the ring was up at the end of the last frame. The overlay is
    /// built BEFORE the wheel and reads this: the popup's own
    /// `WantCaptureMouse` covers the ring, but a click OUTSIDE it dismisses the
    /// wheel, and that click must not also pick whatever marker it landed on.
    /// One frame late, which is the lag the whole arbitration already has
    /// (EDIT_MODE_DESIGN.md §7.1) and is what makes the dismissing click land
    /// on nothing.
    bool IsOpen() const {
        return popup_.IsOpen();
    }

    /// What the frame would look like if the hovered item fired (§11.4), or
    /// null. Also published on `UiContext::wheelPreview`, which is how the
    /// overlay reads it without knowing the wheel.
    const edit::WheelPreview* Preview() const {
        return preview_ ? &*preview_ : nullptr;
    }

    /// Open the wheel at the middle of the view for `--ui-shot`, with @p
    /// submenu open under it. The request STAYS set, because a window
    /// appearing takes focus and closes popups and the harness asks once
    /// (`ViewportMenu::HoldOpenForShot`).
    ///
    /// WHICH ring it gets is not a parameter: the harness arranges the
    /// selection and the ring follows it, exactly as a right click's does. A
    /// shot that was told its own answer could not show §11.5 happening.
    enum class ShotSubmenu { None, Copy, Show, Pose };
    void HoldOpenForShot(ShotSubmenu submenu = ShotSubmenu::None) {
        shotHold_ = true;
        shotSubmenu_ = submenu;
    }

    /// Which ring is up, and which second ring is open over it.
    enum class Ring : u8 { Selection, Empty };
    /// A sector that opens another ring rather than firing. One per submenu the
    /// two rings offer, so a chosen index is a command or one of these and
    /// never both.
    /// Pose and Animate are the Animations workspace's, in the two slots Copy
    /// and Create leave empty there (EDIT_MODE_READABILITY_DESIGN.md §11.2).
    enum class Submenu : u8 { None, Copy, SelectByKind, Create, Show, Pose, Animate, Rig, Repose };

    /// What one sector or row does when it fires. Public because the drawing
    /// takes the items alone and the ids stay here beside them.
    struct Command {
        tools::WheelItem item;
        /// `Submenu::None` runs @ref Run with this id; anything else opens that
        /// second ring.
        Submenu opens = Submenu::None;
        u32 id = 0;
        /// Fires without closing the ring, so three filters cost one right
        /// click rather than three. The WIDGET is not told: it already hands
        /// back an index and this side already decides whether to close.
        bool sticky = false;
    };

private:
    void BuildRing(Ring ring, std::vector<Command>& out, i32& sectors) const;
    /// Not `const`: `Show ▸`'s rows are formatted, and `WheelItem::label` is a
    /// `const char*` the widget never looks up, so the text has to live
    /// somewhere that outlives the draw (@ref showLabels_).
    void BuildSubmenu(Submenu submenu, std::vector<Command>& out, i32& sectors);
    /// @p rows as sticky, pipped list rows, their words in @ref showLabels_
    /// (Show ▸ and Animate ▸, never both open at once).
    void AddListRows(const std::vector<edit::ShowListRow>& rows, std::vector<Command>& out);
    /// Run @p id of the ring or submenu it came from. Closes the wheel.
    void Run(Submenu from, u32 id);

    /// Whether a structural edit is offered here at all: Copy, Delete and Link
    /// are Nodes-only, because Animations already gets the ribbon's Selection
    /// group without Delete (C4). Absent rather than dimmed — a sector that can
    /// never fire in this workspace is noise.
    bool StructuralEdits() const;

    UiContext& ctx_;
    NodeOverlay& overlay_;
    NodeListWindow& list_;
    /// Set Key is the timeline's, so `Pose ▸` and K are the same command.
    AnimationTimeline* timeline_ = nullptr;
    /// Copy Pose's clipboard. The wheel's own: the one place that copies and
    /// the one place that pastes.
    edit::PoseCopy poseCopy_;
    /// What the clipboard's node indices mean: the buffer, the model and the
    /// numbering they were taken under. A pose is nodes BY INDEX, so pasted
    /// into another tab, or after a delete renumbered the tree, it would key
    /// whatever nodes now hold those numbers.
    const edit::EditSession* poseSession_ = nullptr;
    u32 poseModel_ = 0;
    u32 poseNumbering_ = 0;
    /// The copied nodes' names, so a paste into another tab or model pairs by
    /// name (EDIT_MODE_ANIMATION_NEXT_PLAN.md P3).
    std::vector<std::string> poseNames_;
    /// Whether the clipboard still names the nodes it was copied from.
    bool SameRigCopy(const edit::EditSession& session) const;
    /// That, or a node of it pairs by name here.
    bool CanPastePose(const edit::EditSession& session) const;
    /// Paste's note when it pairs by name: how many nodes match.
    std::string pasteNote_;
    /// Set Key's refusal, worded as the gizmo words it. A string the item's
    /// `note` can point into for the length of the draw.
    std::string setKeyNote_;
    WheelPopup popup_{"##nodewheel"};
    Ring ring_ = Ring::Selection;
    /// The buffer the wheel was opened on, so one opened on one document tab
    /// cannot fire on the next one's tree.
    const edit::EditSession* session_ = nullptr;
    bool shotHold_ = false;
    ShotSubmenu shotSubmenu_ = ShotSubmenu::None;
    /// `Show ▸`'s formatted rows (§11.3), refilled every frame and reserved
    /// before the first is made: the items point INTO these strings, and a
    /// vector that grew would move short ones out from under the pointers.
    std::vector<std::string> showLabels_;
    /// `Rig ▸`'s rows, "Role: Body" and the like, for the same reason.
    std::vector<std::string> rigLabels_;
    std::optional<edit::WheelPreview> preview_;
};

} // namespace whiteout::flakes
