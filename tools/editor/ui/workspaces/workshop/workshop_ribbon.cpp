// The Workshop workspace's ribbon group: the tool, under its category, and
// what the tool in hand takes in or does from here.

#include "ui/workspaces/workshop/workshop_workspace.h"

#include "app/storage_explorer_host.h"
#include "app/viewer_app.h"
#include "documents/workshop_state.h"
#include "edit/anim_clip_read.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/soft_edits.h"
#include "imgui_ribbon.h"
#include "localization.h"
#include "ui/hotkeys.h"
#include "ui/workspaces/workshop/fracture/fracture_overlay.h"
#include "ui/workspaces/workshop/portrait/portrait_overlay.h"
#include "ui/workspaces/workshop/scene_merge/scene_merge_editor.h"
#include "ui/workspaces/workshop/workshop_panel.h"

#include <imgui.h>

namespace whiteout::flakes {

void WorkshopWorkspace::Ribbon(UiFrame&) {
    ViewerApp& app = ctx_.app;
    const WorkshopState::Tool tool = app.Edit().Workshop().tool;
    const bool merging = tool == WorkshopState::Tool::SceneMerge;
    const bool portrait = tool == WorkshopState::Tool::Portrait;
    ui::RibbonGroup(i18n::tr("ribbon.group.workshop"), ui::Icon::Merge, [&] {
        // Which tool, by category, as the panel's picker lists them.
        const WorkshopToolInfo& current = WorkshopToolOf(tool);
        // Ink alone: the button names the tool that is open, and runs nothing.
        const bool openTools =
            ui::RibbonButton("##workshop.tool", current.icon, i18n::tr(current.key), true, false, false);
        const ui::PopupAnchor toolsAnchor = ui::ItemPopupAnchor();
        if (openTools)
            ImGui::OpenPopup("##workshoptools");
        if (ShotHolds("##workshoptools"))
            ImGui::OpenPopup("##workshoptools", ImGuiPopupFlags_NoReopen);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("%s", i18n::tr("workshop.tool.tip"));
        ui::SetNextPopupUnder(toolsAnchor);
        if (ImGui::BeginPopup("##workshoptools")) {
            WorkshopPanel::BuildToolList(app);
            ImGui::EndPopup();
        }
        // The Portrait Maker takes nothing in: its camera is the model's own.
        if (portrait) {
            if (ui::RibbonButton("##workshop.portrait.new", ui::Icon::Nodes, i18n::tr("portrait.camera.new"), true,
                                 false))
                PortraitOverlay::NewCamera(app);
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("%s", i18n::tr("portrait.camera.new.tip"));
            const bool camera = PortraitOverlay::HasCamera(app);
            if (ui::RibbonButton("##workshop.portrait.frame", ui::Icon::FrameSelected, i18n::tr("portrait.frame"),
                                 camera, false))
                PortraitOverlay::FrameSubject(app);
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                ui::Tooltip(hotkeys::WithKeys(i18n::tr(camera ? "portrait.frame.tip" : "portrait.frame.none"),
                                              hotkeys::Hotkey::Frame)
                                .c_str());
            return;
        }
        // The Fracture's view picks meshes, or the draft's pieces.
        if (tool == WorkshopState::Tool::Fracture) {
            WorkshopState::Fracture& fracture = app.Edit().Workshop().fracture;
            if (ui::RibbonButton("##workshop.fracture.meshes", ui::Icon::MeshLevel, i18n::tr("fracture.pick.meshes"),
                                 true, fracture.picking))
                fracture.picking = true;
            if (ImGui::IsItemHovered())
                ui::Tooltip(hotkeys::WithKeys(i18n::tr("fracture.pick.meshes.tip"), hotkeys::Hotkey::FracturePickMeshes)
                                .c_str());
            if (ui::RibbonButton("##workshop.fracture.pieces", ui::Icon::Fracture, i18n::tr("fracture.pick.pieces"),
                                 true, !fracture.picking))
                fracture.picking = false;
            if (ImGui::IsItemHovered())
                ui::Tooltip(hotkeys::WithKeys(i18n::tr("fracture.pick.pieces.tip"), hotkeys::Hotkey::FracturePickPieces)
                                .c_str());
            if (ui::RibbonButton("##workshop.fracture.frame", ui::Icon::FrameSelected, i18n::tr("fracture.frame"),
                                 !fracture.settings.targets.empty(), false))
                FractureOverlay::FrameTargets(app);
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                ui::Tooltip(hotkeys::WithKeys(i18n::tr("fracture.frame.tip"), hotkeys::Hotkey::Frame).c_str());
            const bool drafted = fracture.draft != nullptr;
            if (ui::RibbonButton("##workshop.fracture.simulate", ui::Icon::Play, i18n::tr("fracture.simulate"), drafted,
                                 fracture.simulate)) {
                fracture.simulate = !fracture.simulate;
                fracture.playing = fracture.simulate;
            }
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                ImGui::SetTooltip("%s", i18n::tr("fracture.simulate.tip"));
            return;
        }
        // Soft Body: its points chosen and its softness painted in the view.
        // Effects, playing and the bake come with their phases.
        if (tool == WorkshopState::Tool::SoftBody) {
            WorkshopState::Soft& soft = app.Edit().Workshop().soft;
            if (ui::RibbonButton("##workshop.soft.choose", ui::Icon::PickFace, i18n::tr("soft.choose"),
                                 soft.body == 0, soft.choosing))
                soft.choosing = !soft.choosing;
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                ui::Tooltip(hotkeys::WithKeys(i18n::tr("soft.choose.tip"), hotkeys::Hotkey::SoftChoose).c_str());
            if (ui::RibbonButton("##workshop.soft.paint", ui::Icon::Paint, i18n::tr("soft.paint"), soft.body != 0,
                                 soft.painting))
                soft.TogglePaint();
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                ui::Tooltip(hotkeys::WithKeys(i18n::tr("soft.paint.tip"), hotkeys::Hotkey::SoftPaint).c_str());
            // The panel's *Add*, from here: its menu opens there.
            if (ui::RibbonButton("##workshop.soft.effect", ui::Icon::Effects, i18n::tr("soft.effect.add"),
                                 soft.body != 0, false))
                soft.adding = true;
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                ImGui::SetTooltip("%s", i18n::tr("soft.effect.add.tip"));
            const edit::EditSession* softSession = app.Edit().Session();
            const bool clipped = softSession != nullptr && soft.body != 0 &&
                                 edit::IsModelClip(softSession->Document(), softSession->ModelIndex(), soft.clip);
            if (ui::RibbonButton("##workshop.soft.play", soft.playing ? ui::Icon::Pause : ui::Icon::Play,
                                 i18n::tr(soft.playing ? "soft.pause" : "soft.play"), clipped, soft.playing))
                soft.TogglePlay(edit::ClipMs(softSession->Document().clips[soft.clip]));
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                ui::Tooltip(hotkeys::WithKeys(i18n::tr(clipped ? "soft.play.tip" : "soft.play.rest"),
                                              hotkeys::Hotkey::PlayPause)
                                .c_str());
            // The strip's animation, baked: the clip's one bake, on the worker.
            const bool bakes = clipped && !app.Edit().Baking() &&
                               edit::SoftActsIn(softSession->Document(), softSession->ModelIndex(), soft.clip);
            if (ui::RibbonButton("##workshop.soft.bake", ui::Icon::Animation, i18n::tr("soft.bake"), bakes, false))
                app.Edit().StartBake({soft.clip});
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                ImGui::SetTooltip("%s", i18n::tr("soft.bake.tip"));
            return;
        }
        // The Scene Merger takes a model in; every other tool, a donor.
        if (merging) {
            if (ui::RibbonButton("##workshop.merge", ui::Icon::Open, i18n::tr("merge.pick"), true, false))
                SceneMergeEditor::PickModel(app, ImGui::GetIO().KeyShift);
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("%s", i18n::tr("merge.pick.tip"));
            if (ui::RibbonButton("##workshop.merge.storage", ui::Icon::Storage, i18n::tr("merge.storage"), true,
                                 app.Explorer().PickingModel()))
                SceneMergeEditor::PickModelFromStorage(app, ImGui::GetIO().KeyShift);
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("%s", i18n::tr("merge.storage.tip"));
            return;
        }
        // The rest take nothing in but Anim Transfer, whose donor this is.
        if (tool != WorkshopState::Tool::AnimTransfer)
            return;
        if (ui::RibbonButton("##workshop.pick", ui::Icon::Open, i18n::tr("workshop.donor.pick"), true, false))
            WorkshopPanel::PickDonor(app);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("%s", i18n::tr("workshop.donor.pick.tip"));
        if (ui::RibbonButton("##workshop.storage", ui::Icon::Storage, i18n::tr("workshop.donor.storage"), true,
                             app.Explorer().PickingModel()))
            WorkshopPanel::PickDonorFromStorage(app);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("%s", i18n::tr("workshop.donor.storage.tip"));
        const bool ready = app.Edit().Workshop().donor != nullptr;
        if (ui::RibbonButton("##workshop.transfer", ui::Icon::Animation, i18n::tr("workshop.transfer"), ready,
                             false))
            app.Edit().RunWorkshopTransfer();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip("%s", i18n::tr(ready ? "workshop.transfer.tip" : "workshop.refused.no_donor"));
    });
}

} // namespace whiteout::flakes
