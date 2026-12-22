#pragma once

// ============================================================================
// The small widgets the viewer's panels share. Each wraps the ImGui calls a
// panel used to spell out by hand, in the same order, so moving a panel onto
// one draws the same pixels.
// ============================================================================

#include "color_pack.h"
#include "imgui_palette.h"
#include "ui/theme_ink.h"
#include "ui/ui_context.h"
#include "ui/ui_metrics.h"
#include "whiteout/flakes/types.h"

#include <imgui.h>

#include <span>
#include <string>

namespace whiteout::flakes::ui {

enum class Icon;

// ---- Forms ----

/// ImGui::Combo over localisation keys, translated each frame.
bool KeyCombo(const char* label, i32& index, std::span<const char* const> keys);

/// An RGB colour edit over 8-bit channels. @p round rounds back to 8 bits
/// rather than truncating — each caller keeps the conversion its setting
/// was saved with.
bool ColorEditRgb8(const char* label, tools::Rgb8& color, ImGuiColorEditFlags flags = 0, bool round = false);

/// One path setting: the text field, a browse button, a reset (or clear)
/// button and a label. True when the path was committed: edited and left,
/// browsed to, or reset to @p resetTo.
struct PathRowSpec {
    const char* inputId;
    /// Folder picker when empty; otherwise a file picker with this filter,
    /// e.g. {"Listfile", "csv,txt"}.
    const char* filterName = nullptr;
    const char* filterSpec = nullptr;
    const char* browseKey;
    const char* resetKey;
    /// Already translated, or a game name.
    const char* label;
    /// Room left for the buttons and the label.
    f32 reserve;
};
bool PathRow(const PathRowSpec& spec, std::string& path, const std::string& resetTo);

/// A panel's button for a tool: @p icon, then @p label, cut short with an
/// ellipsis where @p width has no room for it (@p cut then set, so the tooltip
/// can say it whole). @p width 0 is as wide as the two need. @p active: lit.
bool IconButton(const char* id, Icon icon, const char* label, f32 width = 0.0f, bool active = false,
                bool* cut = nullptr);

/// "(?)" after the previous item, its tooltip wrapped.
void HelpMarker(const char* text);
/// A wrapped line in @p colour: a warning the user can act on.
void Warn(ImU32 colour, const char* text);
inline constexpr ImU32 kWarnAmber = IM_COL32(230, 170, 60, 255);
inline constexpr ImU32 kWarnRed = IM_COL32(230, 90, 80, 255);
/// `kErrorText` and `kCautionText` (ui_metrics.h) as the interface in use
/// needs them: themselves under the dark one, darkened under the light.
inline ImVec4 ErrorInk() {
    return ChromeInk(ImVec4(kErrorText.r, kErrorText.g, kErrorText.b, kErrorText.a));
}
inline ImVec4 CautionInk() {
    return ChromeInk(ImVec4(kCautionText.r, kCautionText.g, kCautionText.b, kCautionText.a));
}

/// "<caption>: <detail>" in the error colour: a failed save or attach, said in
/// the dialog that caused it.
void ErrorText(const char* caption, const char* detail);

/// The small arrow beside a field that names another object -- a material, a
/// texture, a mesh, a node -- which opens object @p index in its
/// own workspace (`UiContext::GoTo`), saying where in its tooltip. Disabled
/// while the field names nothing.
bool GoToButton(UiContext& ctx, const char* id, UiContext::GoToRequest::Kind kind, u32 index, bool enabled = true);
/// The same between a field's frame and its label, the frame having been
/// drawn `GoToFieldWidth()` wide with a hidden label: `[frame] > Label`, the
/// label where it would have been without the arrow.
void GoToThenLabel(UiContext& ctx, const char* label, UiContext::GoToRequest::Kind kind, u32 index, bool enabled);
f32 GoToFieldWidth();

// ---- The pointer's own words ----

/// The vocabulary a tool uses beside the pointer. `PointerWaiting` is the
/// colour a hovered element wears, which is not a coincidence: both mean "this
/// is what you are pointing at".
inline ImU32 PointerWaiting() {
    return Ink(Colors().nodes.hovered);
}
inline constexpr ImU32 kPointerQuiet = IM_COL32(226, 228, 236, 235);
inline constexpr ImU32 kPointerRefused = IM_COL32(255, 115, 90, 255);
inline constexpr ImU32 kPointerPlate = IM_COL32(18, 22, 28, 215);

/// Words on a plate beside the pointer: what the tool in hand is waiting for.
/// @p second, when given, is a quieter line under the first — what a right
/// click would do.
///
/// Both workspaces draw it, because a tool that cannot say what the next click
/// does is a tool nobody finds (EDIT_MODE_MODELLING_UX_DESIGN.md §7.7).
void DrawPointerHint(ImDrawList* dl, const char* text, ImU32 colour, const char* second = nullptr);
/// A size the tool in hand is setting -- Create's width, radius or height --
/// on a plate just above the pointer, where the eye already is. Nothing for
/// empty @p text.
void DrawPointerReadout(ImDrawList* dl, const char* text);
/// The words the last `DrawPointerHint` of this frame drew, keys named; null
/// when none was drawn: a status line's, which says the same where the
/// pointer is not.
const char* PointerHintThisFrame();

} // namespace whiteout::flakes::ui
