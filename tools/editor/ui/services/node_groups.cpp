// The Selection and Transform groups Nodes and Animations both draw
// (ui/services/node_groups.h).

#include "ui/services/node_groups.h"

#include "app/viewer_app.h"
#include "edit/anim_key_write.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/element_selection.h"
#include "edit/node_commands.h"
#include "edit/node_edits.h"
#include "edit/rig_repose.h"
#include "edit/transform_options.h"
#include "imgui_ribbon.h"
#include "localization.h"
#include "number_fields.h"
#include "ui/hotkeys.h"
#include "ui/ribbon_kit.h"
#include "ui/select_glyphs.h"
#include "ui/services/node_list_window.h"
#include "ui/ui_context.h"
#include "ui/ui_frame.h"
#include "ui/ui_metrics.h"
#include "ui/widgets.h"

#include <imgui.h>

#include <algorithm>
#include <array>
#include <initializer_list>
#include <span>
#include <string>
#include <vector>

namespace whiteout::flakes::node_groups {

namespace {

namespace wem = ::whiteout::models::wem;

using hotkeys::Hotkey;
using ribbon_kit::RowLabelWidth;
using ribbon_kit::Tip;

} // namespace

// The rows every workspace's Selection group has (select_glyphs.h): All, None
// and Invert, then Subtree, then the drag's Box and Lasso. List and Delete are
// the large ones beside them.
void BuildSelectionGroup(UiContext& ctx, NodeListWindow& nodeList, bool withDelete) {
    edit::EditSession* session = ctx.app.Edit().Session();
    ui::RibbonGroup(i18n::tr("ribbon.group.selection"), ui::Icon::Pointer, [&] {
        wem::NodeTree* tree = session ? session->Nodes() : nullptr;
        const bool live = tree != nullptr;
        using Press = ui::RibbonPress;
        using V = ui::SelectVerb;
        ui::BeginRibbonRows(3, 0.0f);
        // Through edit::node_commands, which the wheel, the keys and the
        // viewport menu also run: "All" has to mean the same selectable set in
        // all four once a node can be hidden or frozen
        // (EDIT_MODE_WHEEL_PLAN.md §5).
        if (ui::SelectGlyph(true, V::All, live) == Press::Main && tree)
            edit::SelectAll(*tree, session->View(), session->Selection());
        if (ui::SelectGlyph(false, V::None, live) == Press::Main && tree)
            edit::SelectNone(session->Selection());
        if (ui::SelectGlyph(false, V::Invert, live) == Press::Main && tree)
            edit::SelectInverse(*tree, session->View(), session->Selection());
        if (ui::SelectGlyph(true, V::Subtree, live) == Press::Main && tree)
            edit::SelectSubtree(*tree, session->View(), session->Selection());
        edit::ElementTools fallback;
        ui::DragGlyphs(true, session ? session->ElementToolState().lasso : fallback.lasso, nullptr, live);
        ui::EndRibbonRows();

        // Every node by name, for the ones a click cannot reach: inside the
        // mesh, behind another, or one of a dozen on the same joint.
        if (ui::RibbonButton("##selectlist", ui::Icon::List, i18n::tr("edit.select_list"),
                             tree != nullptr, nodeList.IsOpen())) {
            if (nodeList.IsOpen())
                nodeList.Close();
            else
                nodeList.Open();
        }
        Tip("edit.select_list.tip", Hotkey::SelectList);

        // Beside the commands that make a selection, because it acts on all of
        // it; the Del key does the same through ViewerUI::HandleShortcuts.
        if (withDelete) {
            if (ui::RibbonButton("##delete", ui::Icon::Delete, i18n::tr("edit.delete"),
                                 session && !session->Selection().Empty(), false))
                session->RemoveSelected();
            Tip("edit.delete.tip", Hotkey::Delete);
        }
    });
}

void BuildTransformGroup(UiContext& ctx, Workspace shown) {
    edit::EditSession* session = ctx.app.Edit().Session();
    // Scale belongs to Animations and Physics, where a shape has a size, and
    // to Nodes under StarCraft alone: a Warcraft III rest has no scale to write
    // (EDIT_MODE_ANIMATIONS_DESIGN.md §2.3), a StarCraft bind does, and Reposing
    // poses with Move and Rotate. Out here, because a folded group runs its
    // body only while its drop-down is open.
    const bool animating = shown == Workspace::Animations;
    const bool scalesRests = shown == Workspace::Nodes && session && session->Nodes() &&
                             !ctx.app.Edit().ReposeOpen() && edit::ScalesRests(session->Profile(), *session->Nodes());
    const bool scales = animating || shown == Workspace::Physics || scalesRests;
    if (session && !scales && session->Gizmo().tool == edit::TransformTool::Scale)
        session->Gizmo().tool = edit::TransformTool::Move;
    ui::RibbonGroup(i18n::tr("ribbon.group.transform"), ui::Icon::Move, [&] {
        ImGui::BeginDisabled(session == nullptr);
        edit::TransformOptions fallback;
        edit::TransformOptions& opts = session ? session->Gizmo() : fallback;

        if (ui::RibbonButton("##move", ui::Icon::Move, i18n::tr("edit.move"), true,
                             opts.tool == edit::TransformTool::Move))
            opts.tool = edit::TransformTool::Move;
        Tip("edit.move", Hotkey::Move);
        if (ui::RibbonButton("##rotate", ui::Icon::Rotate, i18n::tr("edit.rotate"), true,
                             opts.tool == edit::TransformTool::Rotate))
            opts.tool = edit::TransformTool::Rotate;
        Tip("edit.rotate", Hotkey::Rotate);
        if (scales) {
            if (ui::RibbonButton("##scale", ui::Icon::Scale, i18n::tr("edit.scale"), true,
                                 opts.tool == edit::TransformTool::Scale))
                opts.tool = edit::TransformTool::Scale;
            Tip("edit.scale", Hotkey::Scale);
        }
        // Reposing arms a mode (EDIT_MODE_REPOSING_DESIGN.md §2): the panel's
        // tab opens, the mesh wears the pending pose, and Move and Rotate write
        // it; Space held shows the rest. Nodes only: the pose becomes the REST,
        // which Nodes edits.
        const bool inNodes = shown == Workspace::Nodes;
        if (inNodes) {
            const edit::EditSession* edited = ctx.app.Edit().Session();
            const bool tposes = edited && edited->ModelIndex() < edited->Document().models.size() &&
                                !edit::TPoseRigRefusal(edited->Document().models[edited->ModelIndex()]);
            if (ui::RibbonButton("##repose", ui::Icon::TPose, i18n::tr("edit.repose"), true,
                                 ctx.app.Edit().ReposeOpen()))
                ctx.app.Edit().SetReposeOpen(!ctx.app.Edit().ReposeOpen());
            Tip(tposes ? "edit.repose.tip" : "edit.repose.tip.no_tpose");
        }
        // Auto IK (EDIT_MODE_AUTO_IK_DESIGN.md §4): a switch on Move and Rotate,
        // in Animations and while Reposing is armed, each its own — on in
        // Reposing, off in Animations. In Nodes it is a small button under the
        // rows: any wider folds this group at 1280.
        const bool reposing = inNodes && ctx.app.Edit().ReposeOpen();
        if (animating) {
            if (ui::RibbonButton("##autoik", ui::Icon::Link, i18n::tr("edit.auto_ik"), true,
                                 opts.autoIk))
                opts.autoIk = !opts.autoIk;
            Tip("edit.auto_ik.tip", Hotkey::AutoIk);
        }

        // A third row where one is needed: Blend in Animations, where every
        // drag writes keys; Auto IK while Reposing.
        static constexpr std::array<const char*, 3> kSpaceRowKeys = {"edit.space", "edit.snap",
                                                                     "edit.blend"};
        ui::BeginRibbonRows(animating || reposing ? 3 : 2,
                            RowLabelWidth(kSpaceRowKeys.data(), animating ? 3 : 2));
        static constexpr std::array<const char*, 4> kSpaceKeys = {
            "edit.space.local", "edit.space.parent", "edit.space.world", "edit.space.view"};
        // Scale is always along the node's own axes: a scale along any others
        // is a shear the format cannot hold (§5.2), so Space stands down.
        const bool scaling = opts.tool == edit::TransformTool::Scale;
        i32 space = scaling ? static_cast<i32>(edit::TransformSpace::Local) : static_cast<i32>(opts.space);
        ui::RibbonRow(i18n::tr("edit.space"));
        ImGui::SetNextItemWidth(ui::kEditSpaceComboWidth);
        ImGui::BeginDisabled(scaling);
        if (ui::KeyCombo("##editspace", space, kSpaceKeys) && !scaling)
            opts.space = static_cast<edit::TransformSpace>(space);
        ImGui::EndDisabled();
        if (scaling && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip("%s", i18n::tr("edit.space.scale_local"));

        // One row for every snap: which one is live follows the tool, so more
        // rows would sit disabled most of the time for no information.
        const bool rotating = opts.tool == edit::TransformTool::Rotate;
        bool& snapOn = scaling ? opts.snapScale : rotating ? opts.snapRotate : opts.snapTranslate;
        f32& stepValue = scaling ? opts.scaleStepPct : rotating ? opts.rotateStepDeg : opts.translateStep;
        ui::RibbonRow(i18n::tr("edit.snap"));
        ImGui::Checkbox("##editsnap", &snapOn);
        ImGui::SameLine();
        ImGui::SetNextItemWidth(ui::kEditSnapStepWidth);
        f32 step = stepValue;
        if (ui::DragFloat("##editsnapstep", &step, rotating || scaling ? 1.0f : 0.25f, 0.0f, 0.0f,
                          scaling ? "%.0f %%" : rotating ? "%.0f deg" : "%.2f"))
            stepValue = std::max(step, rotating || scaling ? 1.0f : 0.01f);
        if (animating) {
            // Blend ± ms (§7): how far either side of the playhead a key drag
            // fades across the keys already there. One value for the viewer,
            // kept until it closes (the plan's P8).
            ui::RibbonRow(i18n::tr("edit.blend"));
            ImGui::SetNextItemWidth(ui::kEditSnapStepWidth);
            // Dragged past its top, the field reads All: every key of the
            // animation takes the drag whole (EDIT_MODE_ANIMATION_NEXT_PLAN.md P4).
            constexpr i32 kAll = static_cast<i32>(EditService::kBlendMsMax) + 10;
            const bool whole = ctx.app.Edit().BlendMs() == edit::kBlendWhole;
            i32 blend = whole ? kAll : static_cast<i32>(ctx.app.Edit().BlendMs());
            if (ui::DragInt("##editblend", &blend, 10.0f, 0, kAll, whole ? i18n::tr("edit.blend.whole") : "%d ms",
                            ImGuiSliderFlags_NoInput))
                ctx.app.Edit().SetBlendMs(blend >= kAll ? edit::kBlendWhole
                                                         : static_cast<u32>(std::clamp(blend, 0, 1000) / 10 * 10));
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("%s", i18n::tr(whole ? "edit.blend.whole.tip" : "edit.blend.tip"));
            if (ImGui::BeginPopupContextItem("##editblendmenu")) {
                for (const u32 ms : {0u, 100u, 200u, 500u})
                    if (ImGui::MenuItem((std::to_string(ms) + " ms").c_str(), nullptr, !whole && ctx.app.Edit().BlendMs() == ms))
                        ctx.app.Edit().SetBlendMs(ms);
                if (ImGui::MenuItem(i18n::tr("edit.blend.whole_animation"), nullptr, whole))
                    ctx.app.Edit().SetBlendMs(edit::kBlendWhole);
                ImGui::EndPopup();
            }
            // A drag on one side keys the other too (K7), off by default. At
            // the end of this row: a button of its own folds the ribbon's last
            // group at 1280.
            ImGui::SameLine();
            const std::string mirror =
                std::string(i18n::tr("edit.wheel.animate.mirror")) + "\n" + i18n::tr("edit.mirror_drag.tip");
            if (ui::RibbonIconButton("##mirrordrag", ui::Icon::Symmetry,
                                     hotkeys::WithKeys(mirror.c_str(), Hotkey::MirrorDrag).c_str(), true,
                                     opts.mirrorDrag) == ui::RibbonPress::Main)
                opts.mirrorDrag = !opts.mirrorDrag;
        }
        if (reposing) {
            if (ui::RibbonSmallButton("##autoik", ui::Icon::Link, i18n::tr("edit.auto_ik"), true,
                                      opts.reposeAutoIk))
                opts.reposeAutoIk = !opts.reposeAutoIk;
            Tip("edit.auto_ik.repose.tip", Hotkey::AutoIk);
        }
        ui::EndRibbonRows();
        ImGui::EndDisabled();
    });
}

} // namespace whiteout::flakes::node_groups
