#include "ui/scene_merge_editor.h"

#include "app/storage_explorer_host.h"
#include "app/viewer_app.h"
#include "documents/workshop_state.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/mesh_pick.h"
#include "edit/transform_options.h"
#include "imgui_ribbon.h"
#include "localization.h"
#include "storage_explorer.h"
#include "ui/file_dialogs.h"
#include "ui/hotkeys.h"
#include "ui/merge_window_common.h"
#include "ui/scene_merge_overlay.h"
#include "ui/ui_context.h"

#include <imgui.h>

#include <algorithm>
#include <cstdio>
#include <limits>
#include <string>

namespace whiteout::flakes {

namespace {

namespace wem = ::whiteout::models::wem;

constexpr f32 kDegrees = 3.14159265f / 180.0f;

const char* T(const char* key) {
    return i18n::tr(key);
}

void Tip(const char* key) {
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("%s", T(key));
}

/// @p key's tip with the keys @p hotkey is on, as the registry spells them.
void KeyTip(const char* key, hotkeys::Hotkey hotkey) {
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ui::Tooltip(hotkeys::WithKeys(T(key), hotkey).c_str());
}

void Note(const char* key) {
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
    ImGui::TextWrapped("%s", T(key));
    ImGui::PopStyleColor();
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

void SceneMergeEditor::Build(edit::EditSession& session) {
    Note("merge.intro");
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
    if (ImGui::Button(T("merge.pick")))
        PickModel(app, quick);
    Tip("merge.pick.tip");
    ImGui::SameLine();
    const bool picking = app.Explorer().PickingModel();
    if (ImGui::Button(T("merge.storage"))) {
        if (picking)
            app.Explorer().CancelPick();
        else
            PickModelFromStorage(app, quick);
    }
    Tip(picking ? "workshop.donor.storage.cancel" : "merge.storage.tip");
    ImGui::SameLine();
    if (const i32 tab = merge_ui::OpenTabPicker("##mergetab", app.Documents()); tab >= 0)
        app.Edit().MergeSceneTab(tab, quick);
    if (app.Edit().CanReopenMergeOptions()) {
        if (ImGui::Button(T("merge.reopen")))
            app.Edit().ReopenMergeOptions();
        Tip("merge.reopen.tip");
    }
    ImGui::Checkbox(T("merge.match_units"), &ws.mergeMatchUnits);
    Tip("merge.match_units.tip");
    if (picking) {
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_CheckMark));
        ImGui::TextWrapped("%s", T("merge.storage.waiting"));
        ImGui::PopStyleColor();
    }
    if (!ws.mergeStatus.empty()) {
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
        ImGui::TextWrapped("%s", ws.mergeStatus.c_str());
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
    for (u32 g = 0; g < groups.size(); ++g)
        shown += groups[g].root != wem::kInvalidNode ? 1u : 0u;
    if (shown == 0) {
        Note("merge.groups.none");
    } else {
        const f32 rows = static_cast<f32>(std::clamp<u32>(shown, 2, 6));
        if (ImGui::BeginChild("##groups", ImVec2(0.0f, rows * ImGui::GetFrameHeightWithSpacing()),
                              ImGuiChildFlags_Borders)) {
            for (u32 g = 0; g < groups.size(); ++g) {
                const edit::SceneGroup& group = groups[g];
                if (group.root == wem::kInvalidNode)
                    continue;
                ImGui::PushID(static_cast<int>(g));
                char counts[96];
                std::snprintf(counts, sizeof(counts), T("merge.group.counts"),
                              static_cast<unsigned>(group.nodes.size()), static_cast<unsigned>(group.meshes.size()));
                const f32 countsWidth = ImGui::CalcTextSize(counts).x;
                const bool on = ws.groups[g] == ws.group;
                if (ImGui::Selectable(ws.groups[g].c_str(), on, ImGuiSelectableFlags_None,
                                      ImVec2(ImGui::GetContentRegionAvail().x - countsWidth - 8.0f, 0.0f)))
                    ws.group = on ? std::string() : ws.groups[g];
                if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
                    ws.group = ws.groups[g];
                    SceneMergeOverlay::FrameGroup(app);
                }
                ImGui::SameLine();
                ImGui::TextDisabled("%s", counts);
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
    if (ImGui::Button(T("merge.group.from_node")) && node) {
        const std::string& name = model.nodes.nodes[primary].name;
        if (std::find(ws.groups.begin(), ws.groups.end(), name) == ws.groups.end())
            ws.groups.push_back(name);
        ws.group = name;
    }
    ImGui::EndDisabled();
    Tip("merge.group.from_node.tip");
    ImGui::SameLine();
    ImGui::BeginDisabled(selected == nullptr);
    if (ImGui::Button(T("merge.group.forget")) && selected) {
        std::erase(ws.groups, ws.group);
        ws.group.clear();
        selected = nullptr;
    }
    ImGui::EndDisabled();
    Tip("merge.group.forget.tip");

    if (selected)
        BuildPlace(session, *selected);
}

void SceneMergeEditor::BuildPlace(edit::EditSession& session, const edit::SceneGroup& group) {
    ViewerApp& app = ctx_.app;
    WorkshopState& ws = app.Edit().Workshop();
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    const Vector3f pivot = edit::GroupOrigin(model.nodes, group.root);

    ImGui::SeparatorText(T("merge.place"));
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
    ImGui::InputFloat3(T("merge.position"), position_, "%.2f");
    positionActive_ = ImGui::IsItemActive();
    if (ImGui::IsItemDeactivatedAfterEdit()) {
        const Vector3f move{position_[0] - pivot.x, position_[1] - pivot.y, position_[2] - pivot.z};
        app.Edit().PlaceSceneGroup(edit::PlacementAbout(pivot, move, Quaternion{0, 0, 0, 1}, 1.0f));
    }
    Tip("merge.position.tip");

    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.62f);
    ImGui::InputFloat3("##turn", turn_, "%.1f");
    Tip("merge.turn.tip");
    ImGui::SameLine();
    if (ImGui::Button(T("merge.turn"), ImVec2(ImGui::GetContentRegionAvail().x, 0.0f))) {
        const Quaternion q =
            Quaternion::from_euler_angles(Vector3f{turn_[0] * kDegrees, turn_[1] * kDegrees, turn_[2] * kDegrees});
        app.Edit().PlaceSceneGroup(edit::PlacementAbout(pivot, Vector3f{0, 0, 0}, q.normalized(), 1.0f));
    }
    Tip("merge.turn.tip");

    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.62f);
    if (ImGui::InputFloat("##scale", &scaleBy_, 0.0f, 0.0f, "%.4g") && !(scaleBy_ > 0.0f))
        scaleBy_ = 1.0f;
    Tip("merge.scale_by.tip");
    ImGui::SameLine();
    ImGui::BeginDisabled(scaleBy_ == 1.0f);
    if (ImGui::Button(T("merge.scale_by"), ImVec2(ImGui::GetContentRegionAvail().x, 0.0f)))
        app.Edit().PlaceSceneGroup(edit::PlacementAbout(pivot, Vector3f{0, 0, 0}, Quaternion{0, 0, 0, 1}, scaleBy_));
    ImGui::EndDisabled();
    Tip("merge.scale_by.tip");

    if (ImGui::Button(T("merge.frame")))
        SceneMergeOverlay::FrameGroup(app);
    KeyTip("merge.frame.tip", hotkeys::Hotkey::Frame);
    ImGui::SameLine();
    // The lowest rest vertex of the group onto the ground plane.
    f32 lowest = std::numeric_limits<f32>::max();
    for (const u32 m : group.meshes) {
        const wem::Extent box = edit::MeshRestBox(model, m);
        if (box.minimum.z <= box.maximum.z)
            lowest = std::min(lowest, box.minimum.z);
    }
    const bool grounded = lowest == std::numeric_limits<f32>::max() || lowest == 0.0f;
    ImGui::BeginDisabled(grounded);
    if (ImGui::Button(T("merge.ground")) && !grounded)
        app.Edit().PlaceSceneGroup(
            edit::PlacementAbout(pivot, Vector3f{0, 0, -lowest}, Quaternion{0, 0, 0, 1}, 1.0f));
    ImGui::EndDisabled();
    Tip("merge.ground.tip");
}

} // namespace whiteout::flakes
