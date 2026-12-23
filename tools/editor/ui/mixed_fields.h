#pragma once

// Fields over several things at once (EDIT_MODE_REFINEMENT_PLAN.md §11.2):
// each shows a dash while the things picked do not share its value, and what
// is set on it goes to them all. Not mixed, each is ImGui's own widget, under
// the same ID, so a drag or a word being typed goes on as the mark goes.

#include "whiteout/flakes/types.h"

#include <imgui.h>

#include <span>
#include <string>

namespace whiteout::flakes::ui {

/// What a field shows while the things it edits differ on it.
inline constexpr const char* kMixed = "\xE2\x80\x94";
inline const char* ShownAs(const char* format, bool mixed) {
    return mixed ? kMixed : format;
}

/// A checkbox, marked neither way while @p mixed: a click then turns it on.
bool MixedCheckbox(const char* label, bool& value, bool mixed);

/// `KeyCombo`; while @p mixed none of @p keys is the one in it, so any is a pick.
bool MixedKeyCombo(const char* label, i32& index, std::span<const char* const> keys, bool mixed);

/// `DragFloat` to `DragFloat4` over @p parts numbers, those of the mask
/// @p mixed marked. @p written, or-ed with the ones the widget wrote: one typed
/// over its mark may be what this one held.
bool MixedDrag(const char* label, f32* v, i32 parts, f32 speed, f32 lo, f32 hi, const char* format,
               ImGuiSliderFlags flags, u32 mixed, u32* written = nullptr);

/// The same over whole numbers: u8, u16, u32 or i32.
template <class I>
bool MixedDragInt(const char* label, I* v, i32 parts, f32 speed, I lo, I hi, u32 mixed, u32* written = nullptr);

/// `SliderFloat` and `SliderInt`, marked while @p mixed.
bool MixedSlider(const char* label, f32* v, f32 lo, f32 hi, const char* format, bool mixed);
bool MixedSliderInt(const char* label, i32* v, i32 lo, i32 hi, bool mixed);

/// A number typed as @p format has it, no steppers: a flag word in hex, an id.
template <class I>
bool MixedInput(const char* label, I& v, const char* format, ImGuiInputTextFlags flags, bool mixed);

bool MixedText(const char* label, std::string& text, bool mixed);

/// `ColorEdit3` or, over 4 @p parts, `ColorEdit4`, its numbers marked while
/// @p mixed. The swatch keeps the shown one's colour.
bool MixedColor(const char* label, f32* colour, i32 parts, ImGuiColorEditFlags flags, bool mixed);

} // namespace whiteout::flakes::ui
