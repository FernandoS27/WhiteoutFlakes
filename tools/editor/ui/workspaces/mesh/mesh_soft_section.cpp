// The Mesh panel's Soft Selection section (EDIT_MODE_MODELLING_DESIGN.md §5.8).

#include "ui/workspaces/mesh/mesh_soft_section.h"

#include "edit/edit_session.h"
#include "edit/element_selection.h"
#include "imgui_palette.h"
#include "imgui_ribbon.h"
#include "localization.h"
#include "number_fields.h"
#include "ui/color_theme.h"
#include "ui/form_kit.h"
#include "ui/hotkeys.h"
#include "ui/services/element_overlay.h"
#include "ui/text_layout.h"
#include "ui/theme_ink.h"
#include "ui/widgets.h"
#include "ui/workspaces/mesh/mesh_panel.h"

#include <imgui.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <string>

namespace whiteout::flakes {

namespace {

using edit::SoftDistance;
using edit::SoftFalloff;
using edit::SoftSelection;
using form_kit::T;
using hotkeys::Hotkey;

/// The tooltip of the item just drawn: @p key's words, and @p hotkey's keys.
void Tip(const char* key, Hotkey hotkey = Hotkey::Count) {
    if (!ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        return;
    const std::string text = hotkeys::Expand(T(key));
    ui::Tooltip((hotkey == Hotkey::Count ? text : hotkeys::WithKeys(text.c_str(), hotkey)).c_str());
}

/// A weight's colour on the mesh: `MeshOverlaySoftRamp` (mesh_overlay.slang),
/// from the theme's selection down.
ImU32 RampColour(f32 weight) {
    const ImU32 stops[] = {IM_COL32(38, 89, 242, 255), IM_COL32(26, 204, 242, 255),
                           IM_COL32(51, 217, 64, 255), IM_COL32(242, 230, 51, 255),
                           ui::Ink(ui::Colors().selected)};
    if (weight < 0.0f)
        return IM_COL32(153, 64, 242, 255);
    const f32 at = std::min(weight, 1.0f) * 4.0f;
    const i32 stop = std::min(static_cast<i32>(at), 3);
    return ui::Toward(stops[stop], stops[stop + 1], at - static_cast<f32>(stop));
}

/// @p settings' curve over a box, the selection at its left and the end of the
/// reach at its right.
struct CurveBox {
    ImVec2 lo;
    ImVec2 hi;
    f32 low = 0.0f;  ///< The weight at the bottom.
    f32 high = 1.0f; ///< And at the top.

    f32 X(f32 t) const {
        return lo.x + (hi.x - lo.x) * t;
    }
    f32 Y(f32 weight) const {
        return hi.y - (hi.y - lo.y) * (weight - low) / (high - low);
    }
};

void DrawCurve(ImDrawList& draw, const CurveBox& box, const SoftSelection& settings, i32 steps, ImU32 ink,
               f32 thickness) {
    for (i32 i = 0; i <= steps; ++i) {
        const f32 t = static_cast<f32>(i) / static_cast<f32>(steps);
        draw.PathLineTo(ImVec2(box.X(t), box.Y(edit::SoftWeight(settings, t, static_cast<u32>(i)))));
    }
    draw.PathStroke(ink, 0, thickness);
}

/// The curve in full, in the colours the mesh wears.
void CurveWell(const SoftSelection& settings, const char* reach) {
    ImDrawList& draw = *ImGui::GetWindowDrawList();
    const f32 line = ImGui::GetTextLineHeight();
    const ImVec2 at = ImGui::GetCursorScreenPos();
    const ImVec2 size(ImGui::GetContentRegionAvail().x, line * 4.5f);
    ImGui::Dummy(size);
    const ImVec2 end(at.x + size.x, at.y + size.y);
    draw.AddRectFilled(at, end, ui::WellColor(), ImGui::GetStyle().FrameRounding);
    const f32 pad = line * 0.4f;
    CurveBox box{ImVec2(at.x + pad, at.y + pad), ImVec2(end.x - pad, end.y - pad)};
    // Random is a share a point, so it is drawn as separate points would take it.
    const bool scattered = settings.falloff == SoftFalloff::Random;
    const i32 columns = scattered ? 40 : std::max(static_cast<i32>(box.hi.x - box.lo.x) / 2, 1);
    const auto weightAt = [&](i32 column) {
        return edit::SoftWeight(settings, (static_cast<f32>(column) + 0.5f) / static_cast<f32>(columns),
                                static_cast<u32>(column));
    };
    // A bubble leaves 0 to 1: the well then shows all of it.
    for (i32 i = 0; i < columns; ++i) {
        const f32 weight = weightAt(i);
        box.low = std::min(box.low, weight);
        box.high = std::max(box.high, weight);
    }
    const f32 floor = box.Y(0.0f);
    const f32 gap = scattered ? 1.0f : 0.0f;
    for (i32 i = 0; i < columns; ++i) {
        const f32 weight = weightAt(i);
        const f32 y = box.Y(weight);
        draw.AddRectFilled(ImVec2(box.X(static_cast<f32>(i) / static_cast<f32>(columns)), std::min(y, floor)),
                           ImVec2(box.X(static_cast<f32>(i + 1) / static_cast<f32>(columns)) - gap,
                                  std::max(y, floor)),
                           ui::Toward(ui::WellColor(), RampColour(weight), 0.8f));
    }
    draw.AddLine(ImVec2(box.lo.x, floor), ImVec2(box.hi.x, floor), ui::WellInkQuiet());
    if (!scattered)
        DrawCurve(draw, box, settings, columns, ui::WellInk(), 1.5f);
    const ImVec2 words = ImGui::CalcTextSize(reach);
    draw.AddText(ImVec2(box.hi.x - words.x, box.lo.y), ui::WellInk(), reach);
}

/// What counts as far, and what is said of each.
bool DistanceRows(SoftDistance& distance) {
    bool picked = false;
    for (u32 i = 0; i < static_cast<u32>(SoftDistance::Count); ++i) {
        const SoftDistance row = static_cast<SoftDistance>(i);
        const char* key = edit::SoftDistanceKey(row);
        if (ImGui::Selectable(form_kit::Id(key).c_str(), row == distance)) {
            distance = row;
            picked = true;
        }
        Tip((std::string(key) + ".tip").c_str());
    }
    return picked;
}

} // namespace

namespace mesh_soft {

bool FalloffRows(SoftFalloff& falloff) {
    constexpr u32 kCount = static_cast<u32>(SoftFalloff::Count);
    const ImGuiStyle& style = ImGui::GetStyle();
    const f32 line = ImGui::GetTextLineHeight();
    const f32 glyph = line * 1.8f;
    f32 words = 0.0f;
    for (u32 i = 0; i < kCount; ++i)
        words = std::max(words, ImGui::CalcTextSize(T(edit::SoftFalloffKey(static_cast<SoftFalloff>(i)))).x);
    const f32 width = std::max(glyph + style.ItemInnerSpacing.x * 2.0f + words, ImGui::GetContentRegionAvail().x);
    ImDrawList& draw = *ImGui::GetWindowDrawList();
    bool picked = false;
    for (u32 i = 0; i < kCount; ++i) {
        const SoftFalloff row = static_cast<SoftFalloff>(i);
        const char* key = edit::SoftFalloffKey(row);
        const ImVec2 at = ImGui::GetCursorScreenPos();
        if (ImGui::Selectable((std::string("##") + key).c_str(), row == falloff, 0, ImVec2(width, line))) {
            falloff = row;
            picked = true;
        }
        Tip((std::string(key) + ".tip").c_str());
        SoftSelection shown;
        shown.falloff = row;
        // Custom is its own shape only once it is given one.
        if (row == SoftFalloff::Custom)
            shown.pinch = 0.9f;
        const ImU32 ink = ImGui::GetColorU32(ImGuiCol_Text);
        const f32 inset = std::round(line * 0.14f);
        DrawCurve(draw, CurveBox{ImVec2(at.x, at.y + inset), ImVec2(at.x + glyph, at.y + line - inset)}, shown,
                  row == SoftFalloff::Random ? 7 : 18, ink, 1.5f);
        draw.AddText(ImVec2(at.x + glyph + style.ItemInnerSpacing.x * 2.0f, at.y), ink, T(key));
    }
    return picked;
}

} // namespace mesh_soft

void MeshPanel::BuildSoftSection(edit::EditSession& session) {
    SoftSelection& soft = session.State<SoftSelection>();
    // Turned on by its key or the ribbon, it opens to be set.
    if (soft.on && !softOpened_)
        ImGui::SetNextItemOpen(true);
    softOpened_ = soft.on;
    const bool open = ui::Section("edit.mesh.section.soft", ui::Icon::SoftSelection, false);
    Tip("edit.mesh.section.soft.tip", Hotkey::MeshSoftSelection);
    if (!open)
        return;
    ImGui::PushID("Soft");
    if (bool on = soft.on; ImGui::Checkbox(T("edit.mesh.soft.on"), &on))
        elements_.SwitchSoft();
    Tip("edit.mesh.soft.on.tip", Hotkey::MeshSoftSelection);
    // The reach it will first be turned on with.
    if (soft.radius <= 0.0f)
        soft.radius = edit::SoftRadiusFor(session);

    ImGui::BeginDisabled(!soft.on);
    const bool counted = soft.distance == SoftDistance::Edges;
    char reach[32];
    if (counted)
        std::snprintf(reach, sizeof(reach), "%d", soft.edges);
    else
        std::snprintf(reach, sizeof(reach), "%.4g", soft.radius);
    CurveWell(soft, reach);
    Tip("edit.mesh.soft.curve.tip");

    if (ImGui::BeginCombo(T("edit.mesh.soft.falloff"), T(edit::SoftFalloffKey(soft.falloff)),
                          ImGuiComboFlags_HeightLargest)) {
        mesh_soft::FalloffRows(soft.falloff);
        ImGui::EndCombo();
    }
    Tip("edit.mesh.soft.falloff.tip", Hotkey::MeshSoftFalloff);
    if (soft.falloff == SoftFalloff::Custom) {
        ui::SliderFloat(T("edit.mesh.soft.pinch"), &soft.pinch, -edit::kSoftShapeLimit, edit::kSoftShapeLimit,
                        "%.2f", ImGuiSliderFlags_AlwaysClamp);
        Tip("edit.mesh.soft.pinch.tip");
        ui::SliderFloat(T("edit.mesh.soft.bubble"), &soft.bubble, -edit::kSoftShapeLimit, edit::kSoftShapeLimit,
                        "%.2f", ImGuiSliderFlags_AlwaysClamp);
        Tip("edit.mesh.soft.bubble.tip");
    }
    if (counted) {
        ui::DragInt(T("edit.mesh.soft.edges"), &soft.edges, 0.05f, 1, edit::kSoftMostEdges, "%d",
                    ImGuiSliderFlags_AlwaysClamp);
        Tip("edit.mesh.soft.edges.tip");
    } else {
        // A pixel is a hundredth of it, at any model's size.
        ui::DragFloat(T("edit.mesh.soft.radius"), &soft.radius, std::max(soft.radius * 0.01f, 0.0001f), 0.001f,
                      100000.0f, "%.3f", ImGuiSliderFlags_AlwaysClamp);
        Tip("edit.mesh.soft.radius.tip");
    }
    if (ImGui::BeginCombo(T("edit.mesh.soft.distance"), T(edit::SoftDistanceKey(soft.distance)))) {
        DistanceRows(soft.distance);
        ImGui::EndCombo();
    }
    Tip("edit.mesh.soft.distance.tip");
    // Along the edges nothing apart is reached to begin with.
    if (soft.distance == SoftDistance::Straight || soft.distance == SoftDistance::View) {
        ImGui::Checkbox(T("edit.mesh.soft.connected"), &soft.connected);
        Tip("edit.mesh.soft.connected.tip");
    }
    ImGui::Checkbox(T("edit.mesh.soft.across"), &soft.acrossMeshes);
    Tip("edit.mesh.soft.across.tip");
    ImGui::Checkbox(T("edit.mesh.soft.backfacing"), &soft.backfacing);
    Tip("edit.mesh.soft.backfacing.tip");
    ImGui::EndDisabled();

    if (soft.on) {
        if (session.ElementPicks().EmptyAt(session.Level()))
            ui::WrappedTextDisabled(T("edit.mesh.soft.nothing"));
        else
            ui::WrappedTextDisabled(i18n::Formatted("app.label_value", T("edit.mesh.soft.reached"),
                                                    std::to_string(elements_.Soft().Reached()).c_str())
                                        .c_str());
    }
    ImGui::PopID();
}

} // namespace whiteout::flakes
