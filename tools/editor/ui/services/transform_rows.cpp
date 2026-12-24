#include "ui/services/transform_rows.h"

#include "edit/edit_session.h"
#include "edit/transform_options.h"
#include "imgui_ribbon.h"
#include "localization.h"
#include "number_fields.h"
#include "ui/ribbon_kit.h"
#include "ui/ui_metrics.h"
#include "ui/widgets.h"

#include <imgui.h>

#include <algorithm>
#include <array>

namespace whiteout::flakes::transform_rows {

using hotkeys::Hotkey;
using ribbon_kit::LevelCommand;
using ribbon_kit::Live;
using ribbon_kit::RowLabelWidth;
using ribbon_kit::Tip;

// The Space and Snap rows of the Nodes workspace's Transform group, for the
// Mesh workspace's gizmos: the same four spaces and one snap whose step follows
// the tool. Local is the selection's own frame (§5.3), Parent the bind frame of
// the bone the selection is bound to (`AlignToBone`).
void BuildMeshSpaceRows(edit::TransformOptions& gizmo, bool live, const char* spaceTip) {
    static constexpr std::array<const char*, 2> kRowKeys = {"edit.space", "edit.snap"};
    static constexpr std::array<const char*, 4> kSpaceKeys = {"edit.space.local", "edit.space.parent",
                                                              "edit.space.world", "edit.space.view"};
    ImGui::BeginDisabled(!live);
    ui::BeginRibbonRows(2, RowLabelWidth(kRowKeys.data(), static_cast<i32>(kRowKeys.size())));
    ui::RibbonRow(i18n::tr("edit.space"));
    i32 space = static_cast<i32>(gizmo.space);
    ImGui::SetNextItemWidth(ui::kEditSpaceComboWidth);
    if (ui::KeyCombo("##meshspace", space, kSpaceKeys))
        gizmo.space = static_cast<edit::TransformSpace>(space);
    if (spaceTip)
        Tip(spaceTip);
    const bool scaling = gizmo.tool == edit::TransformTool::Scale;
    const bool rotating = gizmo.tool == edit::TransformTool::Rotate;
    bool& snapOn = scaling ? gizmo.snapScale : rotating ? gizmo.snapRotate : gizmo.snapTranslate;
    f32& stepValue = scaling ? gizmo.scaleStepPct : rotating ? gizmo.rotateStepDeg : gizmo.translateStep;
    ui::RibbonRow(i18n::tr("edit.snap"));
    ImGui::Checkbox("##meshsnap", &snapOn);
    ImGui::SameLine();
    ImGui::SetNextItemWidth(ui::kEditSnapStepWidth);
    f32 step = stepValue;
    if (ui::DragFloat("##meshsnapstep", &step, rotating || scaling ? 1.0f : 0.25f, 0.0f, 0.0f,
                      scaling ? "%.0f %%" : rotating ? "%.0f deg" : "%.2f"))
        stepValue = std::max(step, rotating || scaling ? 1.0f : 0.01f);
    ui::EndRibbonRows();
    ImGui::EndDisabled();
}

void BuildCompactTransformGroup(edit::EditSession* session) {
    static constexpr LevelCommand kTools[] = {
        {"##pxf.move", ui::Icon::Move, "edit.move", nullptr, false, Hotkey::Move},
        {"##pxf.rotate", ui::Icon::Rotate, "edit.rotate", nullptr, false, Hotkey::Rotate},
        {"##pxf.scale", ui::Icon::Scale, "edit.scale", nullptr, false, Hotkey::Scale},
    };
    constexpr edit::TransformTool kTool[] = {edit::TransformTool::Move, edit::TransformTool::Rotate,
                                             edit::TransformTool::Scale};
    ui::RibbonGroup(i18n::tr("ribbon.group.transform"), ui::Icon::Move, [&] {
        const bool live = session != nullptr;
        edit::TransformOptions fallback;
        edit::TransformOptions& gizmo = session ? session->Gizmo() : fallback;
        ui::BeginRibbonRows(3, 0.0f);
        for (usize i = 0; i < 3; ++i)
            if (Live(true, kTools[i], live, gizmo.tool == kTool[i]) == ui::RibbonPress::Main)
                gizmo.tool = kTool[i];
        ui::EndRibbonRows();
        ImGui::SameLine();
        BuildMeshSpaceRows(gizmo, live, nullptr);
    });
}

} // namespace whiteout::flakes::transform_rows
