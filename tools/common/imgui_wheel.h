#pragma once

// ============================================================================
// A Maya-style marking menu for Dear ImGui: a ring of sectors under the
// pointer, plus an overflow list under the ring for what does not earn a
// direction (EDIT_MODE_WHEEL_PLAN.md §6).
//
// The ring is a solid band round a dead zone left half clear, so its labels
// are read against the band and what was clicked still shows through the
// middle. A ring opens out of its centre, the sector the pointer is in lights
// and swells past the rim, and a mark on the hub turns to face the pointer:
// all of it eased, and all of it settled at once when `ui::Motion()` is off.
//
// A sibling of imgui_gizmo.h and imgui_viewcube.h, and the same shape of thing:
// plain ImGui plus a draw list, no new render state, nothing the hosts do not
// already link. Host-agnostic — it is handed a list of {icon, label, enabled}
// and hands back the index the user chose; it knows nothing of WEM, documents
// or the scene.
//
// The geometry is a free function (@ref SectorAt) so the gate can drive the ring
// without an ImGui context, which is where wheel_geometry_test aims.
//
// **No flick.** Maya fires a marking menu on a drag-and-release in a direction
// without ever drawing it. Here the drag is already the orbit camera's, so the
// wheel opens on a RELEASE and fires on the next click. Stated so the next
// reader does not add it.
// ============================================================================

#include "imgui_ribbon.h"
#include "whiteout/flakes/types.h"

#include <imgui.h>

#include <span>

namespace whiteout::flakes::tools {

/// Whether an item is a toggle, and if so which way it is thrown. `None` draws
/// nothing at all, so a ring of plain commands is untouched by this existing.
enum class WheelCheck : u8 { None, Off, On };

/// One sector of the ring, or one row of the list under it.
struct WheelItem {
    ui::Icon icon = ui::Icon::None;
    /// Already translated: the widget never looks a string up.
    const char* label = "";
    bool enabled = true;
    /// Opens another ring rather than firing. Drawn with a chevron, and the
    /// host decides what the second ring holds.
    bool submenu = false;
    /// One line said beside the pointer while this item is hovered: why a
    /// refused item is refused, or what an enabled one will and will not do.
    /// Already translated; null when there is nothing worth saying.
    const char* note = nullptr;
    /// A toggle's state, drawn as a pip on the label's leading edge. Last in
    /// the struct so every existing `WheelItem{…}` still means what it did.
    WheelCheck check = WheelCheck::None;
    /// A colour the item stands for -- a bone's, in the Skin wheel -- drawn as
    /// a dot on the label's trailing edge. Zero draws none. Last for the same
    /// reason as `check`.
    ImU32 swatch = 0;
};

/// No sector: the pointer is in the dead zone at the centre, or nothing was
/// chosen this frame.
inline constexpr i32 kNoSector = -1;
/// The ring's centre, on a wheel that has a centre entry (the UV wheel's
/// repeat, EDIT_MODE_UV_REDESIGN.md §14.8): the dead zone takes a click.
inline constexpr i32 kCentre = -2;

struct WheelStyle {
    /// Where a sector's label is centred, in pixels from the ring's centre.
    f32 radius = 92.0f;
    /// The pointer resting where the click happened chooses nothing.
    f32 deadZone = 26.0f;
    /// How far past @p radius the hovered wedge is filled.
    f32 reach = 44.0f;
    /// One row of the overflow list.
    f32 rowHeight = 0.0f; ///< Zero takes `ImGui::GetFrameHeight()`.
    f32 rowWidth = 150.0f;
    /// Taking no input and standing back: the ring a second ring was opened
    /// from. Its sectors keep their pictures and lose their words, and it draws
    /// no list.
    bool dimmed = false;
    /// On a dimmed ring, the sector the second ring was opened from: it stays
    /// lit, with its label, so the two rings read as one path.
    i32 held = kNoSector;
    /// A second ring, outside another. Its dead zone is that ring, so it draws
    /// nothing there.
    bool nested = false;
    /// What a lit sector, a thrown pip and the aim on the hub are drawn in.
    /// Zero takes the chrome's own, `ImGuiCol_ButtonActive`.
    ImU32 accent = 0;
};

/// Which sector of a @p count-sector ring @p pointer is in — sector 0 centred
/// on North and the rest clockwise — or @ref kNoSector inside @p deadZone.
///
/// The direction alone, however far out the pointer is. What the ring lights
/// and fires is @ref SectorInReach.
i32 SectorAt(ImVec2 centre, ImVec2 pointer, i32 count, f32 deadZone);

/// @ref SectorAt, bounded by the ring: also @ref kNoSector past its outer edge,
/// `radius + reach`. A click out there is a click AWAY from the wheel, and
/// closes it with nothing chosen (EDIT_MODE_WHEEL_PLAN.md §6). Answering with
/// the direction instead fired Hide on the selection whenever the ring was
/// dismissed with a click below it — on the timeline, say.
i32 SectorInReach(ImVec2 centre, ImVec2 pointer, i32 count, const WheelStyle& style);

/// What a click at @p pointer lands on: @ref SectorInReach's sector, or
/// @ref kCentre inside the dead zone when @p hasCentre, which is otherwise the
/// place that chooses nothing.
i32 WheelHit(ImVec2 centre, ImVec2 pointer, i32 count, const WheelStyle& style, bool hasCentre);

/// What a wheel of this shape needs, so the host can size its popup and put the
/// ring's centre on the click.
struct WheelLayout {
    ImVec2 size{0, 0};   ///< The popup's content size.
    ImVec2 centre{0, 0}; ///< The ring's centre, from the content's top-left.
};
WheelLayout LayoutWheel(i32 sectorCount, i32 listRows, const WheelStyle& style);

/// Draw the ring at @p centre (screen space) and the list under it, hit-test
/// both, and return the index a left click chose this frame — or @ref kNoSector.
///
/// @p items is the ring's sectors first, then the list's rows, in one index
/// space: `items[0 .. sectorCount)` is the ring and the rest is the list. A
/// disabled item cannot be chosen; hovering either kind shows its `note`.
///
/// @p hovered, when given, receives the index under the pointer whether it can
/// be chosen or not, so the host can light its own chrome with it.
///
/// @p centreItem, when given, is drawn in the dead zone and answers a click
/// there with @ref kCentre. Without it the dead zone draws and does what it
/// always did, so a wheel that has none is untouched by this existing.
i32 DrawWheel(ImDrawList* dl, ImVec2 centre, std::span<const WheelItem> items, i32 sectorCount,
              const WheelStyle& style, i32* hovered = nullptr, const WheelItem* centreItem = nullptr);

} // namespace whiteout::flakes::tools
