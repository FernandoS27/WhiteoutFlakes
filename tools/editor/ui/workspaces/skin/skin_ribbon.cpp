// The Skin workspace's ribbon groups (EDIT_MODE_SKIN_UX_DESIGN.md §3): Tool,
// Selection, Weights and Generate, and the menus their arrows open.

#include "ui/workspaces/skin/skin_workspace.h"

#include "app/viewer_app.h"
#include "imgui_palette.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/select_combine.h"
#include "imgui_ribbon.h"
#include "localization.h"
#include "number_fields.h"
#include "ui/hotkeys.h"
#include "ui/ribbon_kit.h"
#include "ui/select_glyphs.h"
#include "ui/ui_context.h"
#include "ui/ui_frame.h"

#include <imgui.h>

#include <algorithm>
#include <array>
#include <cstdio>
#include <optional>
#include <span>
#include <string>
#include <vector>
#include "edit/skin_edits.h"
#include "edit/skin_state.h"
#include "ui/workspaces/skin/skin_overlay.h"

namespace whiteout::flakes {

namespace {

namespace wem = ::whiteout::models::wem;
namespace skinning = ::whiteout::models::wem::skinning;

using hotkeys::Hotkey;
using ribbon_kit::TipText;

} // namespace

void SkinWorkspace::Ribbon(UiFrame&) {
    // Tool, Selection, Weights, Generate: most used first, so what a narrow
    // window collapses is what is used least (EDIT_MODE_SKIN_UX_DESIGN.md
    // §3.1). No Transform: the Pose tool's gizmo writes a preview, not the
    // document.
    BuildSkinToolGroup();
    BuildSkinSelectionGroup();
    BuildSkinWeightsGroup();
    BuildSkinGenerateGroup();
}

// ---------------------------------------------------------------------------
// The Skin workspace (EDIT_MODE_SKIN_DESIGN.md §2.3)
//
// Every group is built here from the start and every command is disabled until
// the phase that gives it something to do: a workspace whose ribbon grows a
// button at a time is one nobody can learn, and a disabled button with its
// reason in the tooltip says what the workspace will do.
// ---------------------------------------------------------------------------

namespace {

/// One glyph of a grid row, beside the one before it unless it starts the row
/// (EDIT_MODE_SKIN_UX_DESIGN.md §3.2). @p tipKey is the name, with @p hotkey's
/// keys under it; null leaves the tooltip to the caller. @p whyKey says why it
/// is dim while it is.
ui::RibbonPress Glyph(bool first, const char* id, ui::Icon icon, const char* tipKey, bool enabled = true,
                      bool active = false, bool menu = false, Hotkey hotkey = Hotkey::Count,
                      const char* whyKey = nullptr) {
    if (!first)
        ImGui::SameLine(0.0f, ui::RibbonIconGap());
    std::string tip;
    if (tipKey) {
        tip = i18n::tr(tipKey);
        if (!enabled && whyKey)
            tip = tip + "\n" + i18n::tr(whyKey);
        tip = TipText(tip.c_str(), hotkey);
    }
    return ui::RibbonIconButton(id, icon, tipKey ? tip.c_str() : nullptr, enabled, active, menu);
}

/// A glyph that runs one weight operation, asked of `CanRun` for its enabled
/// state and for the reason its tooltip gives. A command that would change
/// nothing is disabled WITH the reason, never greyed in silence
/// (EDIT_MODE_SKIN_DESIGN.md §2.3).
void SkinOpGlyph(bool first, const char* id, ui::Icon icon, const char* tipKey,
                 const edit::SkinOpRequest& request, SkinOverlay& overlay, Hotkey hotkey = Hotkey::Count) {
    const edit::SkinCommandCheck check = overlay.CanRun(request);
    if (Glyph(first, id, icon, nullptr, check.ok()) == ui::RibbonPress::Main)
        overlay.RunCommand(request);
    if (!ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        return;
    char second[160];
    if (check.ok())
        std::snprintf(second, sizeof(second), i18n::tr("skin.assign.scope"), check.points);
    else
        std::snprintf(second, sizeof(second), "%s", i18n::tr(edit::SkinRefusalKey(check.refusal)));
    ui::Tooltip(TipText((std::string(i18n::tr(tipKey)) + "\n" + second).c_str(), hotkey).c_str());
}

} // namespace

void SkinWorkspace::BuildSkinToolGroup() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    ui::RibbonGroup(i18n::tr("ribbon.group.skin.tool"), ui::Icon::Skin, [&] {
        struct Tool {
            const char* id;
            ui::Icon icon;
            const char* key;
            const char* tip;
            edit::SkinTool tool;
            Hotkey hotkey;
        };
        static constexpr std::array<Tool, 4> kTools = {{
            {"##skin.tool.select", ui::Icon::Pointer, "skin.tool.select", "skin.tool.select.tip",
             edit::SkinTool::Select, Hotkey::SkinSelectTool},
            {"##skin.tool.paint", ui::Icon::Paint, "skin.tool.paint", "skin.tool.paint.tip",
             edit::SkinTool::Paint, Hotkey::SkinPaintTool},
            {"##skin.tool.envelope", ui::Icon::Envelope, "skin.tool.envelopes",
             "skin.tool.envelopes.tip", edit::SkinTool::Envelopes, Hotkey::SkinEnvelopesTool},
            {"##skin.tool.pose", ui::Icon::Pose, "skin.tool.pose", "skin.tool.pose.tip",
             edit::SkinTool::Pose, Hotkey::SkinPoseTool},
        }};
        // Two by two, a glyph and a word each: four full-height buttons took a
        // quarter of the strip, and in German that was the room Weights needed
        // to stay open at 1280 (UX §3.1). Read across: Select, Paint, then
        // Envelopes, Pose.
        std::array<const char*, kTools.size()> labels{};
        for (usize i = 0; i < kTools.size(); ++i)
            labels[i] = i18n::tr(kTools[i].key);
        const f32 width = ui::RibbonSmallButtonWidth(labels.data(), static_cast<i32>(labels.size()));
        for (usize column = 0; column < 2; ++column) {
            ui::BeginRibbonRows(2, 0.0f);
            for (usize row = 0; row < 2; ++row) {
                const usize i = row * 2 + column;
                const Tool& tool = kTools[i];
                const bool lit = session && session->SkinTools().tool == tool.tool;
                if (ui::RibbonSmallButton(tool.id, tool.icon, labels[i], session != nullptr, lit, width) && session) {
                    // Pose is Test Pose's way in, and pressed while up, its way out.
                    if (lit && tool.tool == edit::SkinTool::Pose)
                        overlay_.SetTestPose(false);
                    else
                        session->SkinTools().tool = tool.tool;
                }
                if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                    ui::Tooltip(TipText(i18n::tr(tool.tip), tool.hotkey).c_str());
            }
            ui::EndRibbonRows();
        }
    });
}

// What a click picks and how a drag picks, as lit glyphs, then the commands
// over points (EDIT_MODE_SKIN_UX_DESIGN.md §3.3), all of them the glyphs every
// workspace's Selection group wears (select_glyphs.h). The drag's row sits
// under the pick modes rather than last: glyphs alone, the group is the same
// width in every language, and at 1280 it must not collapse — the pick mode
// is state the user has to be able to see.
void SkinWorkspace::BuildSkinSelectionGroup() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    ui::RibbonGroup(i18n::tr("ribbon.group.selection"), ui::Icon::Pointer, [&] {
        edit::SkinViewOptions fallbackView;
        edit::SkinToolState fallbackTools;
        edit::SkinViewOptions& view = session ? session->SkinView() : fallbackView;
        edit::SkinToolState& tools = session ? session->SkinTools() : fallbackTools;
        const bool live = session != nullptr;
        const bool any = session && !session->SkinPicks().Empty();
        const bool bone = session && session->PrimaryBone() != wem::kInvalidNode;
        // Why the ones that need points are dim.
        const char* why = any ? nullptr : "skin.refuse.selection";
        using Press = ui::RibbonPress;
        using V = ui::SelectVerb;

        ui::BeginRibbonRows(3, 0.0f);
        struct Pick {
            const char* id;
            ui::Icon icon;
            const char* tip;
        };
        // The Mesh workspace's level glyphs: a point is a vertex, a face a polygon.
        static constexpr std::array<Pick, 4> kPicks = {{
            {"##skin.pick.point", ui::Icon::Vertex, "skin.tip.pick.point"},
            {"##skin.pick.face", ui::Icon::Polygon, "skin.tip.pick.face"},
            {"##skin.pick.island", ui::Icon::PickIsland, "skin.tip.pick.island"},
            {"##skin.pick.mesh", ui::Icon::MeshLevel, "skin.tip.pick.mesh"},
        }};
        constexpr Hotkey kPickKeys[] = {Hotkey::Level1, Hotkey::Level2, Hotkey::Level3, Hotkey::Level4};
        for (u8 m = 0; m < kPicks.size(); ++m)
            if (Glyph(m == 0, kPicks[m].id, kPicks[m].icon, kPicks[m].tip, live, view.mode == m, false, kPickKeys[m]) ==
                Press::Main)
                view.mode = m;
        // Skin keeps its own shape, for the brush beside the two, and Visible
        // Only is Select Through the other way round.
        using R = edit::SkinRegion;
        if (ui::SelectGlyph(true, V::Box, live, tools.region == R::Box) == Press::Main)
            tools.region = R::Box;
        if (ui::SelectGlyphWith(false, V::Lasso, ui::SelectTip(V::Lasso, nullptr, nullptr, Hotkey::SkinLasso), live,
                                tools.region == R::Lasso) == Press::Main)
            tools.region = R::Lasso;
        if (Glyph(false, "##skin.region.brush", ui::Icon::RegionBrush, "skin.tip.region.brush", live,
                  tools.region == R::Brush) == Press::Main)
            tools.region = R::Brush;
        if (ui::SelectGlyph(false, V::Through, live, !view.visibleOnly) == Press::Main)
            view.visibleOnly = !view.visibleOnly;
        // Hide ▾: the glyph hides, the arrow offers the other two.
        const Press hide =
            Glyph(true, "##skin.hide", ui::Icon::Hidden, "skin.tip.hide", live, false, true, Hotkey::Hide);
        const ui::PopupAnchor hideAnchor = ui::RibbonIconAnchor();
        if (hide == Press::Main)
            overlay_.HideSelected();
        if (hide == Press::Menu)
            ImGui::OpenPopup("##skin.hidemenu");
        ui::SetNextPopupUnder(hideAnchor);
        if (ImGui::BeginPopup("##skin.hidemenu")) {
            if (ImGui::MenuItem(i18n::tr("edit.wheel.hide"), hotkeys::Label(Hotkey::Hide).c_str(), false, any))
                overlay_.HideSelected();
            if (ImGui::MenuItem(i18n::tr("edit.wheel.isolate"), hotkeys::Label(Hotkey::Isolate).c_str(), false, any))
                overlay_.IsolateSelected();
            if (ImGui::MenuItem(i18n::tr("edit.wheel.unhide_all"), hotkeys::Label(Hotkey::ShowAll).c_str()))
                overlay_.ShowAll();
            ImGui::EndPopup();
        }
        if (Glyph(false, "##skin.frame", ui::Icon::Extents, "skin.tip.frame", live, false, false, Hotkey::Frame) ==
            Press::Main)
            overlay_.FrameSelection();
        ui::EndRibbonRows();

        // The commands, a column apart from the state they sit beside.
        ImGui::SameLine(0.0f, ui::RibbonIconGap() * 4.0f);
        ui::BeginRibbonRows(3, 0.0f);
        if (ui::SelectGlyph(true, V::All, live) == Press::Main)
            overlay_.SelectAll();
        if (ui::SelectGlyphWith(false, V::None, ui::SelectTip(V::None, nullptr, why), any) == Press::Main)
            overlay_.SelectNone();
        if (ui::SelectGlyph(false, V::Invert, live) == Press::Main)
            overlay_.SelectInvert();
        if (ui::SelectGlyphWith(true, V::Grow, ui::SelectTip(V::Grow, nullptr, why), any) == Press::Main)
            overlay_.Grow();
        if (ui::SelectGlyphWith(false, V::Shrink, ui::SelectTip(V::Shrink, nullptr, why), any) == Press::Main)
            overlay_.Shrink();
        // Linked is whole islands here; L is the lasso's, so it names no key.
        if (ui::SelectGlyphWith(false, V::Linked, ui::SelectTip(V::Linked, "skin.tip.islands", why, Hotkey::Count),
                                any) == Press::Main)
            overlay_.GrowToIslands();
        if (ui::SelectGlyphWith(false, V::Loop, ui::SelectTip(V::Loop, "skin.tip.loop", why, Hotkey::SkinSelectLoop),
                                any) == Press::Main)
            overlay_.SelectLoops(false);
        if (ui::SelectGlyphWith(false, V::Ring, ui::SelectTip(V::Ring, "skin.tip.ring", why, Hotkey::SkinSelectRing),
                                any) == Press::Main)
            overlay_.SelectLoops(true);
        // By Bone ▾: the glyph selects, the arrow holds the least weight that
        // counts, which had no control at all before.
        const Press byBone = Glyph(true, "##skin.bybone", ui::Icon::ByBone, "skin.tip.bybone", bone, false, true,
                                   Hotkey::Count, "skin.refuse.bone");
        const ui::PopupAnchor byBoneAnchor = ui::RibbonIconAnchor();
        if (byBone == Press::Main)
            overlay_.SelectByBone();
        if (byBone == Press::Menu)
            ImGui::OpenPopup("##skin.bybonemenu");
        ui::SetNextPopupUnder(byBoneAnchor);
        if (ImGui::BeginPopup("##skin.bybonemenu")) {
            ImGui::SetNextItemWidth(ImGui::GetFontSize() * 8.0f);
            ui::SliderFloat(i18n::tr("skin.select.bybone.threshold"), &view.byBoneThreshold, 0.0f, 0.99f, "%.2f");
            if (ImGui::Button(i18n::tr("skin.select.bybone"))) {
                overlay_.SelectByBone();
                ImGui::CloseCurrentPopup();
            }
            ImGui::EndPopup();
        }
        if (Glyph(false, "##skin.mirrorselect", ui::Icon::MirrorSelect, "skin.tip.mirrorselect", any, false, false,
                  Hotkey::SkinSelectMirror, why) == Press::Main)
            overlay_.SelectMirror();
        const Press sets = Glyph(false, "##skin.sets", ui::Icon::Sets, "skin.tip.sets", live);
        const ui::PopupAnchor setsAnchor = ui::RibbonIconAnchor();
        if (sets != Press::None)
            ImGui::OpenPopup("##skin.sets");
        BuildSkinSets(setsAnchor);
        ui::EndRibbonRows();
    });
}

// Rigid, then the weight commands in the order they are reached for (UX §3.4):
// the refinements of a band first, then the ones that move weight between
// bones, then the cleanups.
void SkinWorkspace::BuildSkinWeightsGroup() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    const u32 primary = session ? session->PrimaryBone() : wem::kInvalidNode;
    ui::RibbonGroup(i18n::tr("ribbon.group.skin.assign"), ui::Icon::Rigid, [&] {
        // With the amounts the panel sets.
        const edit::SkinAmounts amounts = session ? session->SkinTools().amounts : edit::SkinAmounts{};
        const auto of = [&](edit::SkinOp op) { return edit::SkinRequest(op, primary, amounts); };
        using Press = ui::RibbonPress;

        const edit::SkinOpRequest rigid = of(edit::SkinOp::Rigid);
        const edit::SkinCommandCheck can = overlay_.CanRun(rigid);
        if (ui::RibbonButton("##skin.rigid", ui::Icon::Rigid, i18n::tr("skin.assign.rigid"), can.ok(), false))
            overlay_.RunCommand(rigid);
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ui::Tooltip(TipText(can.ok() ? i18n::tr("skin.assign.rigid.tip")
                                         : i18n::tr(edit::SkinRefusalKey(can.refusal)),
                                Hotkey::SkinRigid)
                            .c_str());

        ui::BeginRibbonRows(3, 0.0f);
        // Row 1: Smooth, Remove, Mirror.
        SkinOpGlyph(true, "##skin.smooth", ui::Icon::Smooth, "skin.tip.smooth", of(edit::SkinOp::Smooth),
                    overlay_, Hotkey::SkinSmooth);
        SkinOpGlyph(false, "##skin.remove", ui::Icon::RemoveBone, "skin.tip.remove", of(edit::SkinOp::Remove),
                    overlay_);
        const Press mirror = Glyph(false, "##skin.mirror", ui::Icon::MirrorWeights, "skin.tip.mirror",
                                   session != nullptr, false, true, Hotkey::SkinMirror);
        const ui::PopupAnchor mirrorAnchor = ui::RibbonIconAnchor();
        if (mirror == Press::Main)
            overlay_.MirrorWeights();
        if (mirror == Press::Menu)
            ImGui::OpenPopup("##skin.mirrormenu");
        if (ShotHolds("##skin.mirrormenu"))
            ImGui::OpenPopup("##skin.mirrormenu", ImGuiPopupFlags_NoReopen);
        ui::SetNextPopupUnder(mirrorAnchor);
        if (ImGui::BeginPopup("##skin.mirrormenu")) {
            BuildSkinMirrorMenu();
            ImGui::EndPopup();
        }

        // Row 2: Normalize, Replace, Soften.
        SkinOpGlyph(true, "##skin.normalize", ui::Icon::Normalize, "skin.tip.normalize",
                    of(edit::SkinOp::Normalize), overlay_, Hotkey::SkinNormalize);
        BuildSkinReplace();
        // Soften finds the bone that holds the far side of the band itself
        // (§9.4), and is refused rather than guessing when it cannot.
        const u32 partner = overlay_.SoftenPartner();
        if (Glyph(false, "##skin.soften", ui::Icon::Soften, nullptr, partner != wem::kInvalidNode) == Press::Main)
            overlay_.SoftenJoint();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
            char text[256];
            if (partner != wem::kInvalidNode && session && partner < session->Document().models[session->ModelIndex()].nodes.size())
                std::snprintf(text, sizeof(text), i18n::tr("skin.assign.soften.tip"),
                              session->Document().models[session->ModelIndex()].nodes.nodes[partner].name.c_str());
            else
                std::snprintf(text, sizeof(text), "%s", i18n::tr("skin.assign.soften.none"));
            ui::Tooltip(TipText(text, Hotkey::SkinSoften).c_str());
        }

        // Row 3: Prune, Limit, Unify.
        SkinOpGlyph(true, "##skin.prune", ui::Icon::Prune, "skin.tip.prune", of(edit::SkinOp::Prune),
                    overlay_, Hotkey::SkinPrune);
        SkinOpGlyph(false, "##skin.limit", ui::Icon::Limit, "skin.tip.limit", of(edit::SkinOp::Limit),
                    overlay_);
        SkinOpGlyph(false, "##skin.unify", ui::Icon::Unify, "skin.tip.unify", of(edit::SkinOp::Unify),
                    overlay_);
        ui::EndRibbonRows();
    });
}

/// Mirror ▾ (UX §3.4): the axis, the direction a whole-model or two-sided
/// mirror writes, the topology walk, Select Mirror, and how many bones have no
/// twin — the Mirror section the panel used to keep open all the time.
void SkinWorkspace::BuildSkinMirrorMenu() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return;
    edit::SkinToolState& tools = session->SkinTools();
    const f32 field = ImGui::GetFontSize() * 6.0f;
    const char* axes[] = {i18n::tr("skin.mirror.axis.x"), i18n::tr("skin.mirror.axis.y"),
                          i18n::tr("skin.mirror.axis.z")};
    i32 axis = static_cast<i32>(tools.mirrorAxis);
    ImGui::SetNextItemWidth(field);
    if (ImGui::Combo(i18n::tr("skin.mirror.axis"), &axis, axes, IM_ARRAYSIZE(axes)))
        tools.mirrorAxis = static_cast<u8>(axis);
    const char* directions[] = {i18n::tr("skin.mirror.negative"), i18n::tr("skin.mirror.positive")};
    i32 direction = tools.mirrorPositive ? 1 : 0;
    ImGui::SetNextItemWidth(field);
    if (ImGui::Combo(i18n::tr("skin.mirror.direction"), &direction, directions, IM_ARRAYSIZE(directions)))
        tools.mirrorPositive = direction == 1;
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("%s", i18n::tr("skin.mirror.direction.tip"));
    ImGui::Checkbox(i18n::tr("skin.mirror.topology"), &tools.mirrorTopology);
    if (ImGui::MenuItem(i18n::tr("skin.mirror.select"), hotkeys::Label(Hotkey::SkinSelectMirror).c_str(), false,
                        !session->SkinPicks().Empty()))
        overlay_.SelectMirror();
    if (overlay_.LastUnmapped() != 0)
        ImGui::TextColored(ui::ChromeInk(ImVec4(1.0f, 0.75f, 0.35f, 1.0f)), i18n::tr("skin.mirror.unmapped"),
                           overlay_.LastUnmapped());
    // The bones the map found no twin for, which a wrong mirror always starts
    // from. Walked only while this menu is open.
    const wem::Model& mdl = session->Document().models[session->ModelIndex()];
    const std::vector<skinning::BoneMirror> mirrors = overlay_.BoneMirrors();
    u32 unpaired = 0;
    for (u32 node = 0; node < mirrors.size() && node < mdl.nodes.size(); ++node)
        if (mdl.nodes.nodes[node].kind == wem::NodeKind::Bone && mirrors[node].node == wem::kInvalidNode)
            ++unpaired;
    ImGui::Separator();
    if (unpaired == 0) {
        ImGui::TextDisabled("%s", i18n::tr("skin.mirror.allpaired"));
    } else {
        char line[128];
        std::snprintf(line, sizeof(line), i18n::tr("skin.mirror.unpaired"), unpaired);
        if (ImGui::MenuItem(line))
            overlay_.ShowUnpairedBones(true);
    }
}

/// Replace ▾: the bone the primary bone's weight goes to, from the model's
/// Bones (§6.4), which is what new weight may land on.
void SkinWorkspace::BuildSkinReplace() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    const bool enabled = session && session->PrimaryBone() != wem::kInvalidNode && !session->SkinPicks().Empty();
    const ui::RibbonPress press =
        Glyph(false, "##skin.replace", ui::Icon::ReplaceBone, "skin.tip.replace", enabled, false, true, Hotkey::Count,
              session && session->PrimaryBone() == wem::kInvalidNode ? "skin.refuse.bone" : "skin.refuse.selection");
    const ui::PopupAnchor anchor = ui::RibbonIconAnchor();
    if (press != ui::RibbonPress::None)
        ImGui::OpenPopup("##skin.replace.to");
    if (!session)
        return;
    ui::SetNextPopupUnder(anchor);
    if (!ImGui::BeginPopup("##skin.replace.to"))
        return;
    ImGui::TextDisabled("%s", i18n::tr("skin.assign.replace.to"));
    ImGui::Separator();
    const u32 target = bonePicker_.Build(*session, session->PrimaryBone());
    if (target != wem::kInvalidNode) {
        edit::SkinOpRequest request;
        request.op = edit::SkinOp::Replace;
        request.bone = session->PrimaryBone();
        request.target = target;
        overlay_.RunCommand(request);
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
}

/// Sets ▾: the saved selections (§3.7). A click selects one, and the one
/// selection rule says what Shift, Ctrl and both do (UX §5.1); Save As,
/// Rename and Delete sit at the foot.
void SkinWorkspace::BuildSkinSets(const ui::PopupAnchor& anchor) {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return;
    ui::SetNextPopupUnder(anchor);
    if (!ImGui::BeginPopup("##skin.sets"))
        return;
    const f32 width = ImGui::GetFontSize() * 4.0f;
    const std::vector<std::string> sets = overlay_.SelectionSets();
    if (sets.empty())
        ImGui::TextDisabled("%s", i18n::tr("skin.sets.none"));
    for (const std::string& name : sets) {
        if (ImGui::MenuItem(name.c_str())) {
            const ImGuiIO& io = ImGui::GetIO();
            const edit::SelectCombine combine =
                edit::CombineOf(io.KeyCtrl, io.KeyShift, edit::SelectGesture::Command);
            overlay_.RecallSet(name, combine == edit::SelectCombine::Remove ? SkinOverlay::SetAction::Subtract
                                         : combine == edit::SelectCombine::Add ? SkinOverlay::SetAction::Add
                                                                               : SkinOverlay::SetAction::Replace);
            ImGui::CloseCurrentPopup();
        }
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("%s", i18n::tr("skin.sets.recall.tip"));
    }
    ImGui::Separator();

    ImGui::BeginDisabled(session->SkinPicks().Empty());
    ImGui::SetNextItemWidth(width * 3.0f);
    ImGui::InputTextWithHint("##skin.sets.name", i18n::tr("skin.sets.name"), skinSetName_, sizeof(skinSetName_));
    ImGui::SameLine();
    if (ImGui::Button(i18n::tr("skin.sets.save")) && skinSetName_[0] != '\0') {
        overlay_.SaveSet(skinSetName_);
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndDisabled();

    // A rename onto a name another set has would make the two one.
    const bool nameTaken = std::find(sets.begin(), sets.end(), std::string(skinSetName_)) != sets.end();
    for (const std::string& name : sets) {
        ImGui::PushID(name.c_str());
        ImGui::BeginDisabled(nameTaken);
        if (ImGui::SmallButton(i18n::tr("skin.sets.rename")) && skinSetName_[0] != '\0') {
            overlay_.RenameSet(name, skinSetName_);
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndDisabled();
        if (nameTaken && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip("%s", i18n::tr("skin.sets.taken"));
        ImGui::SameLine();
        if (ImGui::SmallButton(i18n::tr("skin.sets.delete"))) {
            overlay_.DeleteSet(name);
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        ImGui::TextUnformatted(name.c_str());
        ImGui::PopID();
    }
    ImGui::EndPopup();
}

// Auto as a split button — one click runs the default, Heat (Q11), and the
// arrow picks another method — then what copies weights from somewhere else
// (UX §3.5). The group used least, so it is the one that collapses first.
void SkinWorkspace::BuildSkinGenerateGroup() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    ui::RibbonGroup(i18n::tr("ribbon.group.skin.generate"), ui::Icon::Auto, [&] {
        using Press = ui::RibbonPress;
        const Press autoPress = ui::RibbonSplitButton("##skin.auto", ui::Icon::Auto, i18n::tr("skin.generate.auto"),
                                                      session != nullptr && !overlay_.Generating());
        const ui::PopupAnchor autoAnchor = ui::ItemPopupAnchor();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip("%s", i18n::tr("skin.generate.auto.tip"));
        if (autoPress == Press::Main)
            overlay_.Generate(edit::SkinGenerator::Heat);
        if (autoPress == Press::Menu)
            ImGui::OpenPopup("##skin.auto.method");
        if (ShotHolds("##skin.auto.method"))
            ImGui::OpenPopup("##skin.auto.method", ImGuiPopupFlags_NoReopen);
        ui::SetNextPopupUnder(autoAnchor);
        if (ImGui::BeginPopup("##skin.auto.method")) {
            // Heat leads, and says it is the default (Q11): S7 found it the
            // closest to the shipped weights on characters and on buildings
            // and vehicles alike, and Envelopes second on both (§8.5).
            ImGui::BeginDisabled(overlay_.Generating());
            if (ImGui::MenuItem(i18n::tr("skin.generate.heat"), i18n::tr("skin.generate.default")))
                overlay_.Generate(edit::SkinGenerator::Heat);
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                ImGui::SetTooltip("%s", i18n::tr("skin.generate.heat.tip"));
            if (ImGui::MenuItem(i18n::tr("skin.generate.geodesic")))
                overlay_.Generate(edit::SkinGenerator::Geodesic);
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                ImGui::SetTooltip("%s", i18n::tr("skin.generate.geodesic.tip"));
            ImGui::EndDisabled();
            if (ImGui::MenuItem(i18n::tr("skin.generate.envelopes")))
                overlay_.GenerateEnvelopes();
            if (ImGui::MenuItem(i18n::tr("skin.generate.rigidisland")))
                overlay_.RigidPerIsland(skinSplitIslands_);
            ImGui::Checkbox(i18n::tr("skin.generate.splitislands"), &skinSplitIslands_);
            ImGui::EndPopup();
        }

        const bool picked = session && !session->SkinPicks().Empty();
        const bool copied = overlay_.HasClipboard();
        const char* noPaste = copied ? "skin.refuse.selection" : "skin.refuse.nothing_copied";
        ui::BeginRibbonRows(3, 0.0f);
        if (Glyph(true, "##skin.copy", ui::Icon::Copy, "skin.tip.copy", picked, false, false, Hotkey::SkinCopy,
                  "skin.refuse.selection") ==
            Press::Main)
            overlay_.CopyWeights();
        const Press transfer =
            Glyph(false, "##skin.transfer", ui::Icon::Transfer, "skin.tip.transfer", session != nullptr, false, true);
        const ui::PopupAnchor transferAnchor = ui::RibbonIconAnchor();
        if (transfer == Press::Main && session)
            overlay_.TransferWeights(TransferSources(*session));
        if (transfer == Press::Menu)
            ImGui::OpenPopup("##skin.transfermenu");
        if (ShotHolds("##skin.transfermenu"))
            ImGui::OpenPopup("##skin.transfermenu", ImGuiPopupFlags_NoReopen);
        ui::SetNextPopupUnder(transferAnchor);
        if (ImGui::BeginPopup("##skin.transfermenu")) {
            BuildSkinTransferMenu();
            ImGui::EndPopup();
        }
        if (Glyph(true, "##skin.paste", ui::Icon::Paste, "skin.tip.paste", picked && copied, false, false,
                  Hotkey::SkinPaste, noPaste) == Press::Main)
            overlay_.PasteWeights();
        if (Glyph(true, "##skin.pastenearest", ui::Icon::PasteNearest, "skin.tip.pastenearest", picked && copied,
                  false, false, Hotkey::Count, noPaste) == Press::Main)
            overlay_.PasteNearestWeights();
        // New Part makes a bone and binds the selection to it. It arms the next
        // click rather than running now, and stays lit while it waits (§9.2).
        const bool armed = overlay_.NewPartArmed();
        if (Glyph(false, "##skin.newpart", ui::Icon::NewPart, nullptr, picked, armed) == Press::Main) {
            if (armed)
                overlay_.CancelNewPart();
            else
                overlay_.ArmNewPart();
        }
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip("%s",
                              TipText(i18n::tr(armed    ? "skin.generate.newpart.armed"
                                               : picked ? "skin.generate.newpart.tip"
                                                        : "skin.refuse.selection"))
                                  .c_str());
        ui::EndRibbonRows();
    });
}

/// The meshes Transfer reads, as Transfer ▾ has them set: every mesh outside
/// the selection until the user changes it (§7.6), and again whenever the
/// meshes or the document change.
std::vector<u32> SkinWorkspace::TransferSources(const edit::EditSession& session) {
    const wem::Model& mdl = session.Document().models[session.ModelIndex()];
    if (transferFor_ != session.MeshNumbering() || transferSession_ != session.Serial() ||
        transferSources_.size() != mdl.meshes.size()) {
        transferSources_.assign(mdl.meshes.size(), 0);
        for (const u32 mesh : edit::DefaultTransferSources(mdl, session.SkinPicks()))
            if (mesh < transferSources_.size())
                transferSources_[mesh] = 1;
        transferFor_ = session.MeshNumbering();
        transferSession_ = session.Serial();
    }
    std::vector<u32> sources;
    for (u32 mesh = 0; mesh < transferSources_.size(); ++mesh)
        if (transferSources_[mesh] != 0)
            sources.push_back(mesh);
    return sources;
}

/// Transfer ▾ (UX §3.5): the source meshes, the reach, and Transfer — the
/// section the panel used to keep open.
void SkinWorkspace::BuildSkinTransferMenu() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return;
    const wem::Model& mdl = session->Document().models[session->ModelIndex()];
    const std::vector<u32> sources = TransferSources(*session);
    ImGui::TextUnformatted(i18n::tr("skin.transfer.sources"));
    const f32 rowHeight = ImGui::GetTextLineHeightWithSpacing();
    if (ImGui::BeginChild("##skin.transfer.sources", ImVec2(ImGui::GetFontSize() * 18.0f, rowHeight * 6.0f),
                          ImGuiChildFlags_Borders)) {
        for (u32 mesh = 0; mesh < mdl.meshes.size() && mesh < transferSources_.size(); ++mesh) {
            ImGui::PushID(static_cast<i32>(mesh));
            bool on = transferSources_[mesh] != 0;
            if (ImGui::Checkbox(mdl.meshes[mesh].name.c_str(), &on))
                transferSources_[mesh] = on ? 1 : 0;
            ImGui::PopID();
        }
    }
    ImGui::EndChild();
    if (ImGui::Button(i18n::tr("skin.transfer.reset")))
        transferFor_ = ~0u;
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 6.0f);
    ui::DragFloat(i18n::tr("skin.transfer.distance"), &session->SkinTools().transferDistance, 0.01f, 0.0f,
                  0.0f, "%.3f");
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("%s", i18n::tr("skin.transfer.distance.tip"));
    ImGui::BeginDisabled(sources.empty());
    if (ImGui::Button(i18n::tr("skin.transfer.run"))) {
        overlay_.TransferWeights(sources);
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndDisabled();
    if (overlay_.LastTransferred() != 0 || overlay_.LastUnreached() != 0)
        ImGui::TextUnformatted(i18n::Formatted("skin.transfer.result", overlay_.LastTransferred(),
                                               overlay_.LastUnreached())
                                   .c_str());
}

} // namespace whiteout::flakes
