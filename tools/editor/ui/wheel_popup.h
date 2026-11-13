#pragma once

// ============================================================================
// A wheel's popup (EDIT_MODE_WHEEL_PLAN.md §1, §6; EDIT_MODE_SKIN_UX_DESIGN.md
// §4.5): everything a marking menu does that is not what its sectors mean.
//
//  - it opens on a quick right click, which a right drag (the orbit camera)
//    never is;
//  - it is clamped into the viewport, and the ring is drawn where the window
//    landed, so a ring opened at the screen's edge slides away from it;
//  - a sector can open a second ring, concentric and outside the first, which
//    stays drawn dimmed behind it; Esc steps back one ring;
//  - a right click, or a left click past the live ring, dismisses it;
//  - a sticky entry fires without closing the ring;
//  - the `--ui-shot` harness can hold it open.
//
// The host decides WHEN it opens and WHICH ring, builds the entries every frame
// and runs whatever fires. The node wheel and the Skin wheel are both hosts, so
// there is one set of wheel behaviour (the single-chokepoint rule).
// ============================================================================

#include "imgui_wheel.h"
#include "whiteout/flakes/types.h"

#include <imgui.h>

#include <span>

namespace whiteout::flakes {

/// One sector or list row, and what the host does with it.
struct WheelEntry {
    tools::WheelItem item;
    /// Not 0: opens that second ring, in the host's own numbering, rather than
    /// firing.
    u8 opens = 0;
    /// What the host runs when it fires.
    u32 id = 0;
    /// Fires without closing the ring, so three steps cost one right click
    /// rather than three.
    bool sticky = false;
};

class WheelPopup {
public:
    /// @p popupId is the ImGui popup's id, and must outlive the popup.
    explicit WheelPopup(const char* popupId) : id_(popupId) {}

    /// A right click released this frame without the pointer ever moving past
    /// `ui::kMarqueeThreshold` over the press: every wheel's trigger. A right
    /// DRAG is the orbit camera's and must not cost a menu.
    static bool QuickRightClick();
    /// This frame's right click was acted on already -- a preview it cancelled,
    /// a step it took back: `QuickRightClick` is false for the rest of the
    /// frame, so no wheel opens for the same click (DRF-4).
    static void TakeRightClick();

    /// Open the first ring at @p centre, with no second ring. @p harness is the
    /// `--ui-shot` hold, which asks every frame: the popup is then opened
    /// without reopening one already up, and neither click dismisses it.
    void Open(ImVec2 centre, bool harness);
    /// Forget it without drawing: another workspace, another document.
    void Close() {
        open_ = false;
    }
    bool IsOpen() const {
        return open_;
    }
    /// The second ring open over the first, in the host's numbering; 0 for none.
    u8 Submenu() const {
        return submenu_;
    }
    /// Open a second ring directly: the harness's way to show one.
    void OpenSubmenu(u8 submenu) {
        submenu_ = submenu;
    }

    struct Outcome {
        /// The entry that fired this frame, as an index into the ring it came
        /// from, or `tools::kNoSector`.
        i32 fired = tools::kNoSector;
        /// The live ring's entry under the pointer, choosable or not, while
        /// the wheel stays up and nothing was chosen; else `kNoSector`.
        i32 hovered = tools::kNoSector;
        /// Which ring `fired` or `hovered` indexes: 0 the first, else the
        /// second ring's number.
        u8 ring = 0;
    };

    /// One frame of the open wheel. @p first is the first ring's sectors and
    /// then its list rows, @p child the open second ring's (ignored when none
    /// is open). Nothing is drawn, and nothing returned, while it is closed.
    ///
    /// @p centreEntry, when given, is the first ring's centre: a click in the
    /// dead zone fires it as `tools::kCentre`. Null leaves the dead zone as it
    /// always was, so a host without one is untouched.
    Outcome Build(std::span<const WheelEntry> first, i32 firstSectors,
                  std::span<const WheelEntry> child, i32 childSectors, const tools::WheelStyle& style,
                  const WheelEntry* centreEntry = nullptr);

private:
    const char* id_;
    bool open_ = false;
    bool harness_ = false;
    u8 submenu_ = 0;
    ImVec2 centre_{0, 0};
};

} // namespace whiteout::flakes
