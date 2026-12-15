// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026 Fernando Sahmkow

#include "ui/text_layout.h"

#include "imgui_palette.h"
#include "imgui_ribbon.h"
#include "localization.h"
#include "text_shaping.h"

#include <imgui_internal.h>

#include <algorithm>
#include <cfloat>
#include <cstring>

namespace whiteout::flakes::ui {

namespace {

/// Whether @p text is broken by D20's rule: a right-to-left language's text
/// that holds a right-to-left glyph.
bool RightToLeft(std::string_view text) {
    return i18n::Localizer::instance().rtl() && shaping::Viewer().HasRtlGlyph(text);
}

/// @p text's width in the current font. ImGui adds each glyph's advance, with
/// no kerning, so pieces measured alone add up to the line.
float Measure(std::string_view text) {
    const ImGuiContext& g = *GImGui;
    return g.Font->CalcTextSizeA(g.FontSize, FLT_MAX, 0.0f, text.data(), text.data() + text.size())
        .x;
}

/// A right-to-left text's lines at @p width, and the size of them as one
/// item, rounded up as ImGui::CalcTextSize rounds.
struct Layout {
    std::vector<BrokenLine> lines;
    ImVec2 size;
};
Layout Lay(std::string_view text, float width) {
    Layout l;
    l.lines = BreakLines(shaping::Viewer(), text, width, Measure);
    float widest = 0.0f;
    for (const BrokenLine& line : l.lines)
        widest = std::max(widest, line.width);
    l.size =
        ImVec2(IM_TRUNC(widest + 0.99999f), static_cast<float>(l.lines.size()) * GImGui->FontSize);
    return l;
}

bool Blank(std::string_view piece) {
    return piece == " " || piece == "\t";
}

} // namespace

std::vector<BrokenLine> BreakLines(const shaping::Shaper& shaper, std::string_view text,
                                   float width,
                                   const std::function<float(std::string_view)>& measure) {
    std::vector<BrokenLine> out;
    std::vector<float> widths;
    for (std::size_t start = 0;;) {
        const std::size_t eol = text.find('\n', start);
        const std::vector<shaping::Shaper::Piece> pieces = shaper.Read(text.substr(
            start, eol == std::string_view::npos ? std::string_view::npos : eol - start));
        const std::size_t n = pieces.size();
        widths.resize(n);
        for (std::size_t i = 0; i < n; ++i)
            widths[i] = measure(pieces[i].text);
        // [begin, end) in reading order, written back from the end: each
        // stretch kept whole, the rest one piece at a time.
        const auto line = [&](std::size_t begin, std::size_t end, float used) {
            BrokenLine& l = out.emplace_back();
            l.width = used;
            for (std::size_t j = end; j > begin;) {
                std::size_t k = j - 1;
                if (const auto stretch = pieces[k].stretch; stretch != 0)
                    while (k > begin && pieces[k - 1].stretch == stretch)
                        --k;
                for (std::size_t m = k; m < j; ++m)
                    l.text += pieces[m].text;
                j = k;
            }
        };
        // The blanks a line breaks at are dropped; those that open the
        // paragraph or close it are kept, as ImGui keeps them.
        std::size_t begin = 0;
        float used = 0.0f;
        bool words = false;
        for (std::size_t i = 0; i < n;) {
            std::size_t w = i;
            float gap = 0.0f;
            for (; w < n && Blank(pieces[w].text); ++w)
                gap += widths[w];
            std::size_t e = w;
            float word = 0.0f;
            for (; e < n && !Blank(pieces[e].text); ++e)
                word += widths[e];
            if (words && e > w && used + gap + word > width) {
                line(begin, i, used);
                begin = w;
                used = word;
            } else {
                used += gap + word;
            }
            words = words || e > w;
            i = e;
        }
        line(begin, n, used);
        if (eol == std::string_view::npos)
            break;
        start = eol + 1;
    }
    return out;
}

void WrappedText(std::string_view text, float wrapPosX) {
    ImGuiWindow* window = ImGui::GetCurrentWindow();
    if (window->SkipItems)
        return;
    if (!RightToLeft(text)) {
        ImGui::PushTextWrapPos(wrapPosX);
        ImGui::TextUnformatted(text.data(), text.data() + text.size());
        ImGui::PopTextWrapPos();
        return;
    }
    // As ImGui::TextEx places and sizes wrapped text.
    const Layout l =
        Lay(text,
            wrapPosX < 0.0f ? FLT_MAX : ImGui::CalcWrapWidthForPos(window->DC.CursorPos, wrapPosX));
    const ImVec2 pos(window->DC.CursorPos.x,
                     window->DC.CursorPos.y + window->DC.CurrLineTextBaseOffset);
    const ImRect bb(pos, ImVec2(pos.x + l.size.x, pos.y + l.size.y));
    ImGui::ItemSize(l.size, 0.0f);
    if (!ImGui::ItemAdd(bb, 0))
        return;
    float y = pos.y;
    for (const BrokenLine& line : l.lines) {
        ImGui::RenderText(ImVec2(bb.Max.x - line.width, y), line.text.data(),
                          line.text.data() + line.text.size(), false);
        y += GImGui->FontSize;
    }
}

void WrappedTextDisabled(std::string_view text, float wrapPosX) {
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyle().Colors[ImGuiCol_TextDisabled]);
    WrappedText(text, wrapPosX);
    ImGui::PopStyleColor();
}

void WrappedTextColored(const ImVec4& colour, std::string_view text, float wrapPosX) {
    ImGui::PushStyleColor(ImGuiCol_Text, colour);
    WrappedText(text, wrapPosX);
    ImGui::PopStyleColor();
}

void WrappedTooltipText(const char* text, float wrapPosX) {
    // As ui::TooltipText draws it, each line wrapped.
    for (const char* line = text; line;) {
        const char* end = std::strchr(line, '\n');
        const bool keys = *line == kTooltipKeysMark;
        const std::string_view said(line + (keys ? 1 : 0), end ? end : line + std::strlen(line));
        if (keys)
            WrappedTextColored(ImGui::ColorConvertU32ToFloat4(ChromeInk(kTooltipKeysColour)), said,
                               wrapPosX);
        else
            WrappedText(said, wrapPosX);
        line = end ? end + 1 : nullptr;
    }
}

ImVec2 MeasureWrapped(std::string_view text, float width) {
    if (!RightToLeft(text))
        return ImGui::CalcTextSize(text.data(), text.data() + text.size(), false, width);
    return Lay(text, width).size;
}

void AddWrappedText(ImDrawList* dl, ImVec2 pos, ImU32 colour, std::string_view text, float width) {
    if (!RightToLeft(text)) {
        dl->AddText(nullptr, 0.0f, pos, colour, text.data(), text.data() + text.size(), width);
        return;
    }
    const Layout l = Lay(text, width);
    for (const BrokenLine& line : l.lines) {
        dl->AddText(ImVec2(pos.x + l.size.x - line.width, pos.y), colour, line.text.data(),
                    line.text.data() + line.text.size());
        pos.y += GImGui->FontSize;
    }
}

} // namespace whiteout::flakes::ui
