#pragma once

// ============================================================================
// The two bars the mouse's side buttons open (Preferences ▸ Mouse): a row of
// squares in the middle of the view, Forward's the workspace's tools and Back's
// its levels -- or, in Nodes and Animations, which have none, the gizmo's space.
//
// Held, the wheel or the pointer walks the row and letting go takes the square
// that is lit. Pressed and let go at once, the bar stays up for a click, and a
// second press steps one along and takes it. A square runs its command as its
// key would (`hotkeys::Trigger`), so the bar and the key never disagree about
// what a tool or a level does; the bar is built before
// ViewerUI::HandleShortcuts, which runs it that frame. A space has no command,
// and is set as the ribbon's Space box sets it.
// ============================================================================

#include "edit/transform_options.h"
#include "imgui_ribbon.h"
#include "ui/hotkeys.h"
#include "whiteout/flakes/types.h"

#include <optional>
#include <vector>

namespace whiteout::flakes {

namespace edit {
class EditSession;
}
struct UiContext;
struct UiFrame;
class WorkspaceUi;

/// One square of a bar, as the bar or a workspace's module makes it.
struct SwitchSquare {
    ui::Icon icon;
    const char* name; ///< A catalog key.
    hotkeys::Hotkey runs;
    /// Set in place of running `runs`, which is then `Count`.
    std::optional<edit::TransformSpace> space;
};

class SwitchBar {
public:
    explicit SwitchBar(UiContext& ctx) : ctx_(ctx) {}

    /// One frame, before the shortcuts run.
    void Build(UiFrame& frame);

    /// Hold a bar open for `--ui-shot`, the levels' or the tools'. The request
    /// stays set, for `MeshWheel::HoldOpenForShot`'s reason.
    void HoldOpenForShot(bool levels) {
        shotHold_ = true;
        shotLevels_ = levels;
    }

private:
    enum class Bar : u8 { None, Tools, Levels };
    using Square = SwitchSquare;

    /// What @p bar offers where the session stands, and which square is in
    /// use in @p current (-1 for none). Empty where the workspace has nothing
    /// to switch. @p shown is the workspace's module, which may answer for it.
    std::vector<Square> SquaresOf(Bar bar, edit::EditSession& session, i32* current, WorkspaceUi& shown) const;
    /// One square along, @p by either way, round the ends.
    void Step(i32 by, i32 count);
    /// Down, with nothing taken. The popup itself closes on the next Build.
    void Close() {
        bar_ = Bar::None;
    }

    UiContext& ctx_;
    Bar bar_ = Bar::None;
    /// The buffer it opened on: a bar opened on one tab never runs on the next.
    const edit::EditSession* session_ = nullptr;
    i32 lit_ = 0;
    /// Where the light is drawn, easing after `lit_`.
    f32 shown_ = 0.0f;
    f32 opened_ = 0.0f;
    /// The button or key that opened it is still down.
    bool held_ = false;
    /// The light has moved since then: letting go takes it.
    bool moved_ = false;
    /// A trackpad's part of a notch, kept until it makes one.
    f32 wheel_ = 0.0f;
    bool shotHold_ = false;
    bool shotLevels_ = false;
};

} // namespace whiteout::flakes
