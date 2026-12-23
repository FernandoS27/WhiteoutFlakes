#include "ui/node_filter_bar.h"

#include "edit/node_shapes.h"
#include "imgui_palette.h"
#include "imgui_ribbon.h"
#include "localization.h"
#include "ui/node_glyphs.h"
#include "ui/widgets.h"

#include <imgui_stdlib.h>

#include <cfloat>
#include <cstdio>
#include <string>

namespace whiteout::flakes::ui {

namespace {

ImU32 Faded(ImU32 c, f32 scale) {
    const ImU32 a = static_cast<ImU32>(((c >> IM_COL32_A_SHIFT) & 0xFF) * scale);
    return (c & ~(0xFFu << IM_COL32_A_SHIFT)) | (a << IM_COL32_A_SHIFT);
}

/// A row's label, its icon drawn by @p icon (draw list, centre, size, ink).
template <class DrawRowIcon>
void RowLabel(const DrawRowIcon& icon, ImU32 ink, std::string_view name, std::string_view found, bool dim) {
    // A kind's ink is picked for the view; a row is on the panel.
    ink = ChromeInk(ink);
    const f32 side = ImGui::GetTextLineHeight();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 at = ImGui::GetCursorScreenPos();
    ImGui::Dummy(ImVec2(side, side));
    icon(dl, ImVec2(at.x + side * 0.5f, at.y + side * 0.5f), side, dim ? Faded(ink, 0.45f) : ink);
    ImGui::SameLine();
    const ImVec2 text = ImGui::GetCursorScreenPos();
    // Cut to the room it has, but for a search's row, whose letters are marked.
    const std::string fitted = found.empty() ? FitName(name, ImGui::GetContentRegionAvail().x) : std::string(name);
    // What the search found, under the letters that found it.
    if (const usize hit = edit::FindName(name, found); !found.empty() && hit != std::string_view::npos) {
        const f32 x0 = ImGui::CalcTextSize(name.data(), name.data() + hit).x;
        const f32 x1 = ImGui::CalcTextSize(name.data(), name.data() + hit + found.size()).x;
        dl->AddRectFilled(ImVec2(text.x + x0 - 1.0f, text.y), ImVec2(text.x + x1 + 1.0f, text.y + side),
                          ImGui::GetColorU32(ImGuiCol_TextSelectedBg), 2.0f);
    }
    if (dim)
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
    ImGui::TextUnformatted(fitted.c_str(), fitted.c_str() + fitted.size());
    if (dim)
        ImGui::PopStyleColor();
    if (fitted.size() != name.size() && ImGui::IsItemHovered())
        ImGui::SetTooltip("%.*s", static_cast<int>(name.size()), name.data());
}

} // namespace

ImU32 FamilyInk(edit::NodeFamily family) {
    wem::Node node;
    node.kind = edit::FamilyIconKind(family);
    return edit::NodeKindColorRgba(node);
}

bool NodeFilterBar(const char* id, edit::NodeFilter& filter, std::span<const u32> counts, bool focus) {
    ImGui::PushID(id);
    bool changed = false;
    if (focus)
        ImGui::SetKeyboardFocusHere();
    ImGui::SetNextItemWidth(-FLT_MIN);
    changed |= ImGui::InputTextWithHint("##text", i18n::tr("edit.nodefilter.search"), &filter.text);
    changed |= NodeFamilyChips("##chips", filter.families, counts);
    ImGui::PopID();
    return changed;
}

bool NodeFamilyChips(const char* id, u32& families, std::span<const u32> counts) {
    ImGui::PushID(id);
    bool changed = false;
    // The chips: one per family the tree holds, the family's own icon in its
    // own ink, faded when it is left out.
    const f32 side = ImGui::GetFrameHeight();
    const ImGuiStyle& style = ImGui::GetStyle();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    // A narrow window takes the rest on the next line.
    const f32 right = ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x;
    const auto beside = [&](f32 spacing, f32 width) {
        if (ImGui::GetItemRectMax().x + spacing + width <= right)
            ImGui::SameLine(0.0f, spacing);
    };
    bool first = true;
    for (u32 f = 0; f < static_cast<u32>(edit::NodeFamily::Count) && f < counts.size(); ++f) {
        if (counts[f] == 0)
            continue;
        const auto family = static_cast<edit::NodeFamily>(f);
        if (!first)
            beside(style.ItemSpacing.x * 0.5f, side);
        first = false;
        ImGui::PushID(static_cast<int>(f));
        const ImVec2 at = ImGui::GetCursorScreenPos();
        const bool clicked = ImGui::InvisibleButton("##chip", ImVec2(side, side));
        const bool hovered = ImGui::IsItemHovered();
        const bool on = (families & edit::NodeFamilyBit(family)) != 0;
        const ImU32 back = ImGui::GetColorU32(hovered ? ImGuiCol_ButtonHovered
                                              : on    ? ImGuiCol_ButtonActive
                                                      : ImGuiCol_FrameBg,
                                              on ? 0.55f : 1.0f);
        dl->AddRectFilled(at, ImVec2(at.x + side, at.y + side), back, style.FrameRounding);
        const ImU32 ink = ChromeInk(FamilyInk(family));
        DrawNodeIcon(dl, edit::FamilyIconKind(family), ImVec2(at.x + side * 0.5f, at.y + side * 0.5f), side,
                     on ? ink : Faded(ink, 0.35f));
        if (clicked) {
            families ^= edit::NodeFamilyBit(family);
            changed = true;
        }
        if (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
            families = edit::NodeFamilyBit(family);
            changed = true;
        }
        if (hovered) {
            char tip[256];
            i18n::Format(tip, sizeof(tip), "edit.nodefilter.chip.tip", i18n::tr(edit::NodeFamilyKey(family)),
                         static_cast<unsigned>(counts[f]));
            ImGui::SetTooltip("%s", tip);
        }
        ImGui::PopID();
    }
    if (families != edit::kAllNodeFamilies) {
        beside(style.ItemSpacing.x,
               ImGui::CalcTextSize(i18n::tr("edit.nodefilter.all")).x + style.FramePadding.x * 2.0f);
        if (ImGui::Button(i18n::tr("edit.nodefilter.all"), ImVec2(0.0f, side))) {
            families = edit::kAllNodeFamilies;
            changed = true;
        }
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("%s", i18n::tr("edit.nodefilter.all.tip"));
    }
    ImGui::PopID();
    return changed;
}

void NodeRowLabel(wem::NodeKind kind, ImU32 ink, std::string_view name, std::string_view found, bool dim) {
    RowLabel([kind](ImDrawList* dl, ImVec2 centre, f32 side, ImU32 col) { DrawNodeIcon(dl, kind, centre, side, col); },
             ink, name, found, dim);
}

void PartRowLabel(Icon icon, ImU32 ink, std::string_view name, std::string_view found, bool dim) {
    const auto draw = [icon](ImDrawList* dl, ImVec2 centre, f32, ImU32 col) {
        DrawIcon(dl, icon, centre, IconSmall(), col);
    };
    RowLabel(draw, ink, name, found, dim);
}

} // namespace whiteout::flakes::ui
