#include "ui/pick_lists.h"
#include "ui/text_layout.h"
#include "ui/workspaces/workshop/scene_merge/scene_merge_editor.h"
#include "ui/workspaces/workshop/tool_foot.h"

#include "app/storage_explorer_host.h"
#include "app/viewer_app.h"
#include "documents/workshop_state.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/mesh_pick.h"
#include "edit/node_edits.h"
#include "edit/transform_options.h"
#include "imgui_ribbon.h"
#include "localization.h"
#include "number_fields.h"
#include "storage_explorer.h"
#include "ui/button_grid.h"
#include "ui/file_dialogs.h"
#include "ui/form_kit.h"
#include "ui/hotkeys.h"
#include "ui/ui_context.h"
#include "ui/widgets.h"
#include "ui/workspaces/workshop/merge_window_common.h"
#include "ui/workspaces/workshop/scene_merge/scene_merge_overlay.h"

#include <imgui.h>

#include <algorithm>
#include <cstdio>
#include <limits>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace whiteout::flakes {

namespace {

namespace wem = ::whiteout::models::wem;

constexpr f32 kDegrees = 3.14159265f / 180.0f;

using form_kit::T;
using form_kit::Note;
using form_kit::Tip;

/// @p key's tip with the keys @p hotkey is on, as the registry spells them.
void KeyTip(const char* key, hotkeys::Hotkey hotkey) {
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ui::Tooltip(hotkeys::WithKeys(T(key), hotkey).c_str());
}

} // namespace

SceneMergeEditor::SceneMergeEditor(UiContext& ctx) : ctx_(ctx) {}

void SceneMergeEditor::PickModel(ViewerApp& app, bool quick) {
    if (const std::optional<std::filesystem::path> file = PickModelToOpen())
        app.Edit().MergeSceneModel(*file, quick);
}

void SceneMergeEditor::PickModelFromStorage(ViewerApp& app, bool quick) {
    app.Explorer().BeginModelPick([&app, quick](const tools::ActivatedFile& file) {
        app.Edit().MergeSceneModelFromStorage(file.path, file.provider, quick);
    });
}

void SceneMergeEditor::Build(edit::EditSession& session, ToolFoot& foot) {
    foot.message = &ctx_.app.Edit().Workshop().mergeStatus;
    BuildModel(session);
    BuildGroups(session);
}

void SceneMergeEditor::BuildModel(edit::EditSession& session) {
    (void)session;
    ViewerApp& app = ctx_.app;
    WorkshopState& ws = app.Edit().Workshop();
    ImGui::SeparatorText(T("merge.model"));
    // Shift at the press merges at once, on the window's defaults.
    const bool quick = ImGui::GetIO().KeyShift;
    if (ui::KeyButton("merge.pick", ui::Icon::Open))
        PickModel(app, quick);
    Tip("merge.pick.tip");
    const bool picking = app.Explorer().PickingModel();
    if (ui::FlowButton("merge.storage", ui::Icon::Storage, picking)) {
        if (picking)
            app.Explorer().CancelPick();
        else
            PickModelFromStorage(app, quick);
    }
    Tip(picking ? "workshop.donor.storage.cancel" : "merge.storage.tip");
    ImGui::SameLine();
    if (const i32 tab = merge_ui::OpenTabPicker("##mergetab", app.Documents()); tab >= 0)
        app.Edit().MergeSceneTab(tab, quick);
    // The options closed last: without merging, or by the merge itself.
    const bool kept = app.Edit().CanResumeMergeOptions();
    if (kept || app.Edit().CanReopenMergeOptions()) {
        if (ui::KeyButton("merge.reopen", ui::Icon::Settings)) {
            if (kept)
                app.Edit().ResumeMergeOptions();
            else
                app.Edit().ReopenMergeOptions();
        }
        if (kept && ImGui::IsItemHovered()) {
            char line[320];
            std::snprintf(line, sizeof(line), T("merge.reopen.kept.tip"), ws.mergeOptions.keptDonor.name.c_str());
            ui::Tooltip(line);
        } else if (!kept) {
            Tip("merge.reopen.tip");
        }
    }
    ImGui::Checkbox(T("merge.match_units"), &ws.mergeMatchUnits);
    Tip("merge.match_units.tip");
    if (picking) {
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_CheckMark));
        ui::WrappedText(T("merge.storage.waiting"));
        ImGui::PopStyleColor();
    }
}

void SceneMergeEditor::BuildGroups(edit::EditSession& session) {
    ViewerApp& app = ctx_.app;
    WorkshopState& ws = app.Edit().Workshop();
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    const std::vector<edit::SceneGroup>& groups =
        groups_.Of(model, session.Serial(), session.Generation(), ws.groups);

    ImGui::SeparatorText(T("merge.groups"));
    Tip("merge.groups.tip");
    u32 shown = 0;
    const edit::SceneGroup* selected = nullptr;
    u32 placed = wem::kInvalidIndex;
    std::vector<u32> rowsShown;
    for (u32 g = 0; g < groups.size(); ++g) {
        if (groups[g].root == wem::kInvalidNode)
            continue;
        ++shown;
        rowsShown.push_back(g);
        if (ws.groups[g] == ws.group)
            placed = g;
    }
    picks_.Follow(placed, ws.groups.size(), session.Serial());
    names_.Begin();
    bool forget = false;
    if (shown == 0) {
        Note("merge.groups.none");
        Note("merge.intro");
    } else {
        const f32 rows = static_cast<f32>(std::clamp<u32>(shown, 2, 6));
        if (ImGui::BeginChild("##groups", ImVec2(0.0f, rows * ImGui::GetFrameHeightWithSpacing()),
                              ImGuiChildFlags_Borders)) {
            for (u32 g = 0; g < groups.size(); ++g) {
                const edit::SceneGroup& group = groups[g];
                if (group.root == wem::kInvalidNode)
                    continue;
                ImGui::PushID(static_cast<int>(g));
                if (names_.Renaming(g)) {
                    wem::NodeTree& tree = session.Document().models[session.ModelIndex()].nodes;
                    const auto why = [&](const std::string& typed) -> const char* {
                        return typed.size() > edit::kMaxNodeNameBytes ? "field.name.long"
                               : typed != ws.groups[g] && edit::NodeNameTaken(tree, typed) ? "field.name.taken"
                                                                                           : nullptr;
                    };
                    // The group is its helper, and goes by its name.
                    if (const std::optional<std::string> name = names_.Field(0.0f, why)) {
                        edit::NodeProps props = edit::CaptureNodeProps(tree, group.root);
                        props.name = *name;
                        if (session.Commit(edit::SetNodeProps(tree, group.root, std::move(props)))) {
                            if (ws.group == ws.groups[g])
                                ws.group = *name;
                            ws.groups[g] = *name;
                        }
                    }
                    ImGui::PopID();
                    if (ws.groups[g] == ws.group)
                        selected = &group;
                    continue;
                }
                char counts[96];
                i18n::Format(counts, sizeof(counts), "merge.group.counts",
                             static_cast<unsigned>(group.nodes.size()),
                             static_cast<unsigned>(group.meshes.size()));
                const f32 countsWidth = ImGui::CalcTextSize(counts).x;
                const bool on = picks_.Has(g);
                if (ui::PickRow(ws.groups[g].c_str(), on, ImGuiSelectableFlags_None,
                                ImVec2(ImGui::GetContentRegionAvail().x - countsWidth - 8.0f, 0.0f))) {
                    const ImGuiIO& io = ImGui::GetIO();
                    // The one picked, clicked again, is let go.
                    if (!io.KeyCtrl && !io.KeyShift && on && picks_.Count() == 1) {
                        ws.group.clear();
                    } else {
                        picks_.Click(g, io.KeyCtrl, io.KeyShift, rowsShown);
                        ws.group = ws.groups[picks_.Primary()];
                    }
                    names_.Pick();
                }
                if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
                    ws.group = ws.groups[g];
                    SceneMergeOverlay::FrameGroup(app);
                }
                if (const ui::RowNames::Asked asked = names_.Menu("merge.group.forget"); asked.open) {
                    picks_.Menu(g);
                    ws.group = ws.groups[g];
                    if (asked.rename)
                        names_.Rename(g, ws.groups[g]);
                    forget = forget || asked.remove;
                    ui::RowNames::EndMenu();
                }
                ImGui::SameLine();
                ui::RowQuiet(on, counts);
                ImGui::PopID();
                if (ws.groups[g] == ws.group)
                    selected = &group;
            }
        }
        ImGui::EndChild();
    }

    // Any node and what hangs from it can be placed as a group: one merged
    // before this tab, or a part of the model's own.
    const u32 primary = session.Selection().Primary();
    const bool node = primary < model.nodes.size();
    ImGui::BeginDisabled(!node);
    if (ui::KeyButton("merge.group.from_node", ui::Icon::Nodes) && node) {
        const std::string& name = model.nodes.nodes[primary].name;
        if (std::find(ws.groups.begin(), ws.groups.end(), name) == ws.groups.end())
            ws.groups.push_back(name);
        ws.group = name;
    }
    ImGui::EndDisabled();
    Tip("merge.group.from_node.tip");
    ImGui::BeginDisabled(selected == nullptr);
    if (ui::FlowButton("merge.group.forget", ui::Icon::Cross) && selected)
        forget = true;
    ImGui::EndDisabled();
    Tip("merge.group.forget.tip");
    if (forget) {
        names_.Pick();
        Erase();
        return;
    }
    ui::SeveralPicked(picks_.Count(), ws.group.c_str());

    if (selected)
        BuildPlace(session, *selected);
}

bool SceneMergeEditor::Erase() {
    WorkshopState& ws = ctx_.app.Edit().Workshop();
    if (!names_.Held() || ws.group.empty())
        return false;
    const std::vector<u32>& rows = picks_.Rows();
    for (auto g = rows.rbegin(); g != rows.rend(); ++g)
        if (*g < ws.groups.size())
            ws.groups.erase(ws.groups.begin() + *g);
    ws.group.clear();
    names_.Stop();
    return true;
}

void SceneMergeEditor::BeginRename(edit::EditSession&) {
    const WorkshopState& ws = ctx_.app.Edit().Workshop();
    if (const auto at = std::find(ws.groups.begin(), ws.groups.end(), ws.group); at != ws.groups.end())
        names_.Rename(static_cast<u32>(at - ws.groups.begin()), ws.group);
}

void SceneMergeEditor::BuildPlace(edit::EditSession& session, const edit::SceneGroup& group) {
    ViewerApp& app = ctx_.app;
    WorkshopState& ws = app.Edit().Workshop();
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    const Vector3f pivot = edit::GroupOrigin(model.nodes, group.root);

    ImGui::SeparatorText(T("merge.place"));
    // Its meshes went onto this model's own bones: the group is empty, and
    // moving it alone would show nothing.
    const bool still = !edit::GroupPlacesAnything(model, group);
    if (still) {
        ui::Warn(ui::kWarnAmber, T("merge.place.no_meshes"));
        if (app.Edit().CanReopenMergeOptions()) {
            // The same button as the one over the groups, in its own scope.
            ImGui::PushID("place");
            const bool reopen = ui::KeyButton("merge.reopen", ui::Icon::Settings);
            ImGui::PopID();
            Tip("merge.reopen.tip");
            if (reopen) {
                app.Edit().ReopenMergeOptions();
                return;
            }
        }
    }
    ImGui::BeginDisabled(still);
    // A scope of their own: Rotate and Scale read as the Turn and Scale
    // buttons below do, in most languages.
    ImGui::PushID("tool");
    const auto tool = [&](edit::TransformTool which, const char* key, const char* tip, hotkeys::Hotkey hotkey) {
        if (ImGui::RadioButton(T(key), ws.mergeTool == which))
            ws.mergeTool = which;
        KeyTip(tip, hotkey);
    };
    tool(edit::TransformTool::Move, "edit.move", "merge.tool.move.tip", hotkeys::Hotkey::Move);
    ImGui::SameLine();
    tool(edit::TransformTool::Rotate, "edit.rotate", "merge.tool.rotate.tip", hotkeys::Hotkey::Rotate);
    ImGui::SameLine();
    tool(edit::TransformTool::Scale, "edit.scale", "merge.tool.scale.tip", hotkeys::Hotkey::Scale);
    ImGui::PopID();

    // The helper's origin is where the group stands; typing it moves the group.
    if (!positionActive_) {
        position_[0] = pivot.x;
        position_[1] = pivot.y;
        position_[2] = pivot.z;
    }
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.62f);
    ui::InputFloat3(T("merge.position"), position_, "%.2f");
    positionActive_ = ImGui::IsItemActive();
    if (ImGui::IsItemDeactivatedAfterEdit()) {
        const Vector3f move{position_[0] - pivot.x, position_[1] - pivot.y, position_[2] - pivot.z};
        app.Edit().PlaceSceneGroup(edit::PlacementAbout(pivot, move, Quaternion{0, 0, 0, 1}, 1.0f));
    }
    Tip("merge.position.tip");

    // Typed, these two place it as the position does, and are back at nothing:
    // a group has no angle or size of its own to show.
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.62f);
    ui::InputFloat3(T("merge.turn"), turn_, "%.1f");
    if (ImGui::IsItemDeactivatedAfterEdit()) {
        const Quaternion q =
            Quaternion::from_euler_angles(Vector3f{turn_[0] * kDegrees, turn_[1] * kDegrees, turn_[2] * kDegrees});
        if (turn_[0] != 0.0f || turn_[1] != 0.0f || turn_[2] != 0.0f)
            app.Edit().PlaceSceneGroup(edit::PlacementAbout(pivot, Vector3f{0, 0, 0}, q.normalized(), 1.0f));
        turn_[0] = turn_[1] = turn_[2] = 0.0f;
    }
    Tip("merge.turn.tip");

    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.62f);
    ui::InputFloat(T("merge.scale_by"), &scaleBy_, 0.0f, 0.0f, "%.4g");
    if (ImGui::IsItemDeactivatedAfterEdit()) {
        if (scaleBy_ > 0.0f && scaleBy_ != 1.0f)
            app.Edit().PlaceSceneGroup(
                edit::PlacementAbout(pivot, Vector3f{0, 0, 0}, Quaternion{0, 0, 0, 1}, scaleBy_));
        scaleBy_ = 1.0f;
    }
    Tip("merge.scale_by.tip");

    if (ui::KeyButton("merge.frame", ui::Icon::FrameSelected))
        SceneMergeOverlay::FrameGroup(app);
    KeyTip("merge.frame.tip", hotkeys::Hotkey::Frame);
    // The lowest rest vertex of the group onto the ground plane.
    f32 lowest = std::numeric_limits<f32>::max();
    for (const u32 m : group.meshes) {
        const wem::Extent box = edit::MeshRestBox(model, m);
        if (box.minimum.z <= box.maximum.z)
            lowest = std::min(lowest, box.minimum.z);
    }
    const bool grounded = lowest == std::numeric_limits<f32>::max() || lowest == 0.0f;
    ImGui::BeginDisabled(grounded);
    if (ui::FlowButton("merge.ground", ui::Icon::Drop) && !grounded)
        app.Edit().PlaceSceneGroup(
            edit::PlacementAbout(pivot, Vector3f{0, 0, -lowest}, Quaternion{0, 0, 0, 1}, 1.0f));
    ImGui::EndDisabled();
    Tip("merge.ground.tip");
    ImGui::EndDisabled();
}

} // namespace whiteout::flakes
