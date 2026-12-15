// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026 Fernando Sahmkow

#pragma once

// ============================================================================
// Wrapped text (LANGUAGE_PACKS_DESIGN.md D20). ImGui breaks a line from the
// left of the string; in a right-to-left value's drawn order that is the end
// of its sentence, so the lines would come out bottom to top. Every wrapped
// text of the viewer goes through here: i18n_source_check_test holds
// ImGui's TextWrapped and PushTextWrapPos to this file. Text with no
// right-to-left glyph, or in a left-to-right language, goes to ImGui as before
// and draws the same pixels.
// ============================================================================

#include <imgui.h>

#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace whiteout::flakes::shaping {
class Shaper;
}

namespace whiteout::flakes::ui {

/// @p text wrapped at @p wrapPosX, a window-local x as ImGui::PushTextWrapPos
/// takes it: 0 is the right edge of the content region, and a negative x does
/// not wrap. A right-to-left text
/// is broken by D20's rule, each line set against the right of the widest,
/// and reports its size as one item, as ImGui's wrapped text does.
void WrappedText(std::string_view text, float wrapPosX = 0.0f);
/// The same in ImGuiCol_TextDisabled, as ImGui::TextDisabled draws.
void WrappedTextDisabled(std::string_view text, float wrapPosX = 0.0f);
/// The same in @p colour, as ImGui::TextColored draws.
void WrappedTextColored(const ImVec4& colour, std::string_view text, float wrapPosX = 0.0f);
/// ui::TooltipText wrapped: each line its own, a key line in the key colour.
void WrappedTooltipText(const char* text, float wrapPosX);

/// The size WrappedText gives @p text in @p width pixels, in the current font.
ImVec2 MeasureWrapped(std::string_view text, float width);
/// @p text into @p dl at @p pos, wrapped at @p width pixels as
/// ImDrawList::AddText wraps it, in the current font: the block
/// MeasureWrapped measures.
void AddWrappedText(ImDrawList* dl, ImVec2 pos, ImU32 colour, std::string_view text, float width);

/// One line of BreakLines: in drawn order, and as wide as measured.
struct BrokenLine {
    std::string text;
    float width = 0.0f;
};
/// @p text, drawn text at a right-to-left base, broken into lines at most
/// @p width wide by @p measure: each paragraph (at '\n') read in order by
/// @p shaper (Shaper::Read), filled a word at a time, words being what
/// spaces part, and each line written back in drawn order. A word wider than
/// @p width has a line to itself. The top line first.
std::vector<BrokenLine> BreakLines(const shaping::Shaper& shaper, std::string_view text,
                                   float width,
                                   const std::function<float(std::string_view)>& measure);

} // namespace whiteout::flakes::ui
