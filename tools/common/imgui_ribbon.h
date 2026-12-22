#pragma once

// ============================================================================
// A ribbon for Dear ImGui: the Office-style top strip — a slim menu row, a body
// of captioned groups of large icon buttons, and a rail of mode tabs down the
// left edge with the application button at its head.
//
// ImGui ships no such widget and no third-party one is maintained (the wiki's
// extension list has toolbars, not ribbons), so this is the extension: plain
// ImGui calls plus a draw list, no new render state, nothing the hosts do not
// already link.
//
// Every size derives from ImGui::GetFrameHeight(), so the ribbon follows the
// host's DPI scale the way the rest of the UI does. The icons are drawn rather
// than typed for the same reason WhiteoutFlakes' old toolbar drew its transport
// glyphs: the hosts bake ONE static font atlas, so an icon font would be a
// second TTF merged into it and still missing on the Roboto fallback.
//
// One ribbon per frame: the group/caption geometry lives in file-static state
// that BeginRibbon resets.
//
// Shape of a frame:
//
//     if (ui::BeginRibbonRail()) {                  // the left column
//         ui::RailTile("##file");
//         ui::RailTab("##preview", Icon::Cube, "Preview", true);
//     }
//     ui::EndRibbonRail();
//
//     if (ui::BeginRibbon()) {                      // the strip to its right
//         if (ui::BeginRibbonMenus()) { ...menus...; ui::EndRibbonMenus(); }
//         ui::BeginRibbonGroup("Document");
//         ui::RibbonButton("##open", Icon::Open, "Open");
//         ui::EndRibbonGroup();
//     }
//     ui::EndRibbon();
// ============================================================================

#include "icon_paint.h"
#include "whiteout/flakes/types.h"

#include <imgui.h>

#include <functional>

namespace whiteout::flakes::ui {

// ---- Icons ----

// DrawIcon itself, and what an icon is drawn in, are icon_paint.h's.

/// How many `Icon` values there are, and each one's enumerator as text — for
/// the `icons` capture, which draws every glyph under its name so the set is
/// reviewed as one picture. Debug text: ASCII, and never translated.
i32 IconCount();
const char* IconDebugName(Icon icon);

// ---- A button's face ----

/// The face of the button just submitted, for one drawn by hand: @p rest, or
/// the accent whole while @p on. Under the pointer it takes a part of the accent
/// and an edge of more, faded in, where Dear ImGui's own hover is a slab of the
/// accent at full strength, on which an icon's colour would be lost. @p bare
/// draws nothing at rest, for a button standing on the very ground it would
/// paint. Returns how far the pointer has lit it, 0-1.
f32 ButtonFace(ImU32 rest, bool on = false, bool bare = false);

/// ImGui::Button with that face: for a panel's button that wears an icon.
bool SoftButton(const char* label, ImVec2 size = ImVec2(0.0f, 0.0f), bool on = false);
/// What the icon on the SoftButton just submitted is drawn in: ink alone while
/// it is @p on or disabled. Asked for before anything else is submitted.
IconPaint SoftButtonPaint(bool on = false);

// ---- Popups hung off a ribbon item ----

/// Where a popup opened from a ribbon button goes. The default — at the pointer
/// — puts it nowhere near the button that owns it, and a headless UI capture has
/// no pointer at all.
///
/// Read with ItemPopupAnchor right after the button, applied with
/// SetNextPopupUnder right before BeginPopup, and never in between: a tooltip
/// submitted between the two would both overwrite the last item and eat the
/// pending window position.
struct PopupAnchor {
    ImVec2 min;
    ImVec2 max;
};
PopupAnchor ItemPopupAnchor();
/// Under the anchor, or hung from its right edge when there is no room to its
/// right — SetNextWindowPos opts out of ImGui's own clamping, so the flip is
/// this function's job.
void SetNextPopupUnder(const PopupAnchor& anchor);

// ---- Layout ----

/// Where the ribbon puts things, in pixels at the current frame height. A host
/// needs these to place whatever it draws under or beside the ribbon.
struct RibbonLayout {
    f32 menuH;    ///< The slim menu row at the top of the ribbon.
    f32 contentH; ///< A group's controls: three small rows, or one large button.
    f32 captionH; ///< The group caption under them.
    f32 bodyH;    ///< The ribbon body: contentH + captionH + padding.
    f32 topH;     ///< menuH + bodyH — where the content area starts.
    f32 railW;    ///< The mode rail down the left edge.
    f32 tileH;    ///< The application tile at the head of that rail.
    f32 tabH;     ///< One mode tab on that rail.
};
RibbonLayout RibbonMetrics();

/// Whether the chrome eases: a hover fading in, the tile's mark turning, the
/// rail's accent bar sliding, a wheel opening (imgui_wheel.h asks @ref Motion).
/// On by default. Off, each is drawn where it would come to rest, which is what
/// a capture wants: a still has no "partway".
void SetMotion(bool on);
bool Motion();

// ---- The rail: the application button, then the mode tabs ----

/// The left column, from the top of the viewport to its bottom. False when the
/// window is clipped; call EndRibbonRail either way. EndRibbonRail also rounds
/// the corner the rail and the ribbon make, so it wants the ribbon in the frame.
bool BeginRibbonRail();
void EndRibbonRail();

/// The application button at the head of the rail, railW by tileH: the host's
/// mark, a snowflake cut as ice, in a hexagonal medallion. Clicked opens the
/// host's file menu. It wears no word, so the host owes it a tooltip.
///
/// @p open holds it lit, for as long as that menu is up. @p busy keeps the mark
/// turning: the host is loading something.
bool RailTile(const char* id, bool open = false, bool busy = false);

/// One mode tab. @p selected wears the accent bar and the lit background.
bool RailTab(const char* id, Icon icon, const char* label, bool selected);

// ---- The ribbon: the menu row, then the groups ----

/// The strip right of the rail. False when clipped; call EndRibbon either way.
bool BeginRibbon();
void EndRibbon();

/// The slim menu row along the top of the ribbon. ImGui::BeginMenu inside it
/// lays out horizontally, exactly as in a main menu bar.
bool BeginRibbonMenus();
void EndRibbonMenus();
/// Right-aligned in the menu row, in the disabled colour: what the window is
/// showing. Call last, inside the menu row.
void RibbonMenuStatus(const char* text);

/// A captioned run of controls on a card of its own. The caption is centred
/// under whatever @p body drew, so a group is as wide as its contents.
///
/// @p body is a callback rather than a Begin/End pair because the ribbon may
/// draw it somewhere else: when the row runs out of width the group collapses
/// to a drop-down wearing @p icon, and the body is called inside that instead.
/// Everything from the first group that does not fit collapses, so the row
/// never re-flows into a different order.
///
/// Width is measured as the group draws, so a group the ribbon has not seen
/// before is laid out inline and can overflow for exactly one frame.
void RibbonGroup(const char* caption, Icon icon, const std::function<void()>& body);
/// RibbonGroup always drawn as its drop-down: for a group whose commands are
/// seldom used, so it never takes the room of the ones before it. It is not
/// what RibbonCollapsedFrom reports, which is about width.
void RibbonFoldedGroup(const char* caption, Icon icon, const std::function<void()>& body);
/// Two RibbonGroups at the end of the row that take one drop-down's room from
/// the groups before them: with room for both they are two groups, and with
/// room for one they share the last one's drop-down, side by side over their
/// captions. For a workspace's own tools beside the ones every workspace has,
/// so that adding the first folds nothing before it.
void RibbonGroupPair(const char* caption, Icon icon, const std::function<void()>& body,
                     const char* lastCaption, Icon lastIcon, const std::function<void()>& lastBody);

/// Hold the collapsed group whose caption is @p caption open, or nothing with
/// nullptr. For `--ui-shot`, which has no pointer to click a group's caret
/// with: a group the ribbon collapsed is otherwise a group no shot can show.
/// Re-requested every frame, as the ribbon's other held popups are.
void HoldGroupOpen(const char* caption);

/// The caption of the first group the last frame's ribbon collapsed, or empty
/// when every group was drawn open. What `--ui-shot` logs, so "which groups fit
/// at 1280" is an assertion rather than a look.
const char* RibbonCollapsedFrom();

/// A large button: the icon over the label, the group's full height. @p active
/// holds it in its pressed colour (a button that toggles a window). @p marks
/// false draws the icon in ink alone: the button names a place, not a command.
bool RibbonButton(const char* id, Icon icon, const char* label, bool enabled = true, bool active = false,
                  bool marks = true);

/// A one-row button: the glyph, then the label beside it. What a group is built
/// from when its commands are worth a word each but not a third of the strip —
/// three of these stack into the height of one RibbonButton.
///
/// Inside BeginRibbonRows/EndRibbonRows, and without RibbonRow: each call takes
/// its own line. @p width 0 measures the label; pass the column's widest so a
/// stack of them lines up.
bool RibbonSmallButton(const char* id, Icon icon, const char* label, bool enabled = true,
                       bool active = false, f32 width = 0.0f);
/// The width a column of RibbonSmallButtons needs for @p labels.
f32 RibbonSmallButtonWidth(const char* const* labels, i32 count);

/// What a button that also has a menu reports this frame.
enum class RibbonPress : u8 { None, Main, Menu };

/// A frame-height square wearing one glyph and no word: for a group dense
/// enough that a label per command would not fit the strip, and in every
/// language the same width. Lined up three to a column inside
/// BeginRibbonRows, with `ImGui::SameLine(0, RibbonIconGap())` between cells.
///
/// @p tip is the command's name and key. It is drawn as the tooltip whether or
/// not the button is enabled — a glyph is only a command when its words are a
/// hover away — and null leaves the tooltip to the caller (a refusal, say).
///
/// @p menu widens the button by a ▾ zone that opens the command's options: a
/// click there, or a right click anywhere on it, answers Menu, and a click on
/// the glyph answers Main. The anchor for the menu is ItemPopupAnchor(), as for
/// every ribbon button.
RibbonPress RibbonIconButton(const char* id, Icon icon, const char* tip, bool enabled = true,
                             bool active = false, bool menu = false);

/// Opens a tooltip line that names a command's keys: TooltipText draws the rest
/// of that line in the key colour, so the shortcut stands out from the prose.
inline constexpr char kTooltipKeysMark = '\x1f';
/// That colour: light blue, apart from the prose and from the disabled grey
/// a refusal wears.
inline constexpr ImU32 kTooltipKeysColour = IM_COL32(125, 195, 255, 255);
/// @p text inside an open tooltip, its kTooltipKeysMark lines in the key colour.
void TooltipText(const char* text);
/// @p text as the hovered item's tooltip, as ImGui::SetTooltip("%s") would.
void Tooltip(const char* text);
/// Where the last RibbonIconButton was, for the popup its ▾ opens. Read this
/// rather than ItemPopupAnchor: the button draws its own tooltip after itself,
/// and ImGui's last item is then the tooltip's.
PopupAnchor RibbonIconAnchor();
/// The gap between two RibbonIconButtons in a row: tighter than ItemSpacing,
/// which is sized for words.
f32 RibbonIconGap();
/// A large button whose upper part runs the command and whose label band,
/// carrying a ▾, opens its variants — Office's split button, for a command
/// with one obvious default and a few alternatives.
RibbonPress RibbonSplitButton(const char* id, Icon icon, const char* label, bool enabled = true);

/// A stack of @p rows small controls inside a group, centred against the large
/// buttons beside them. @p labelWidth is the column the controls start at, so
/// they line up under each other. Three rows is what the body is sized for; a
/// fourth would run into the captions.
void BeginRibbonRows(i32 rows, f32 labelWidth);
/// Opens one such row: the caption, then the caller's widget on the same line.
void RibbonRow(const char* label);
void EndRibbonRows();

} // namespace whiteout::flakes::ui
