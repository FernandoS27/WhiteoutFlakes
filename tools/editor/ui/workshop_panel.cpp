#include "ui/workshop_panel.h"

#include "app/storage_explorer_host.h"
#include "app/viewer_app.h"
#include "documents/document_manager.h"
#include "edit/anim_edits.h"
#include "edit/anim_transfer.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/node_shapes.h"
#include "imgui_palette.h"
#include "localization.h"
#include "storage_explorer.h"
#include "ui/file_dialogs.h"
#include "ui/merge_window_common.h"
#include "ui/node_filter_bar.h"
#include "ui/node_glyphs.h"
#include "ui/ui_context.h"
#include "ui/ui_layout.h"
#include "ui/ui_metrics.h"
#include "ui/workspace_layout.h"

#include <imgui.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <string>
#include <string_view>
#include <vector>

namespace whiteout::flakes {

namespace {

namespace wem = ::whiteout::models::wem;

const char* T(const char* key) {
    return i18n::tr(key);
}

void Note(const char* key) {
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
    ImGui::TextWrapped("%s", T(key));
    ImGui::PopStyleColor();
}

void Tip(const char* key) {
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("%s", T(key));
}

/// What each way of matching is drawn in, so a column of donors reads at a
/// glance: the sure ones green, the inferred ones blue, the hand's amber.
ImVec4 MatchColour(edit::NodeMatch how) {
    switch (how) {
    case edit::NodeMatch::Name:
        return ImVec4(0.50f, 0.85f, 0.50f, 1.0f);
    case edit::NodeMatch::Semantic:
        return ImVec4(0.50f, 0.72f, 1.00f, 1.0f);
    case edit::NodeMatch::Chain:
        return ImVec4(0.45f, 0.85f, 0.80f, 1.0f);
    case edit::NodeMatch::Manual:
        return ImVec4(1.00f, 0.78f, 0.35f, 1.0f);
    case edit::NodeMatch::None:
        break;
    }
    return ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled);
}

const char* MatchKey(edit::NodeMatch how) {
    switch (how) {
    case edit::NodeMatch::Name:
        return "workshop.match.name";
    case edit::NodeMatch::Semantic:
        return "workshop.match.semantic";
    case edit::NodeMatch::Chain:
        return "workshop.match.chain";
    case edit::NodeMatch::Manual:
        return "workshop.match.manual";
    case edit::NodeMatch::None:
        break;
    }
    return "workshop.match.none";
}

bool Contains(std::string_view text, std::string_view needle) {
    return edit::FindName(text, needle) != std::string_view::npos;
}

const char* NameOf(const wem::Node& node) {
    return node.name.empty() ? wem::ToString(node.kind) : node.name.c_str();
}

bool Listed(const wem::Node& node, bool all) {
    return !node.removed && (all || edit::TransfersNode(node));
}

constexpr WorkshopToolInfo kTools[] = {
    {WorkshopState::Tool::AnimTransfer, "workshop.category.animation", "workshop.tool.anim_transfer", ui::Icon::Transfer},
    {WorkshopState::Tool::TrackSets, "workshop.category.animation", "workshop.tool.track_sets", ui::Icon::Tracks},
    {WorkshopState::Tool::PoseStages, "workshop.category.animation", "workshop.tool.pose_stages", ui::Icon::Pose},
    {WorkshopState::Tool::AnimLayers, "workshop.category.animation", "workshop.tool.anim_layers", ui::Icon::Profiles},
    {WorkshopState::Tool::ReduceKeys, "workshop.category.animation", "workshop.tool.reduce_keys", ui::Icon::Prune},
    {WorkshopState::Tool::SoftBody, "workshop.category.animation", "workshop.tool.soft_body", ui::Icon::SoftBody},
    {WorkshopState::Tool::SceneRescale, "workshop.category.scene", "workshop.tool.scene_rescale", ui::Icon::Scale},
    {WorkshopState::Tool::SceneMerge, "workshop.category.scene", "workshop.tool.scene_merge", ui::Icon::Merge},
    {WorkshopState::Tool::Fracture, "workshop.category.scene", "workshop.tool.fracture", ui::Icon::Fracture},
    {WorkshopState::Tool::Extents, "workshop.category.scene", "workshop.tool.extents", ui::Icon::Extents},
    {WorkshopState::Tool::ReduceBones, "workshop.category.scene", "workshop.tool.reduce_bones", ui::Icon::RemoveBone},
    {WorkshopState::Tool::Portrait, "workshop.category.camera", "workshop.tool.portrait", ui::Icon::Person},
};

} // namespace

std::span<const WorkshopToolInfo> WorkshopTools() {
    return kTools;
}

const WorkshopToolInfo& WorkshopToolOf(WorkshopState::Tool tool) {
    for (const WorkshopToolInfo& info : kTools)
        if (info.tool == tool)
            return info;
    return kTools[0];
}

void WorkshopPanel::PickTool(ViewerApp& app, WorkshopState::Tool tool) {
    WorkshopState& ws = app.Edit().Workshop();
    if (ws.tool == tool)
        return;
    if (const edit::EditSession* session = app.Edit().Session(); session && !WorkshopToolOffered(session->Profile(), tool))
        return;
    ws.tool = tool;
    // The donor preview is the transfer's alone.
    app.Edit().TouchWorkshop();
}

void WorkshopPanel::BuildToolList(ViewerApp& app, bool menu) {
    const WorkshopState::Tool current = app.Edit().Workshop().tool;
    const edit::EditSession* session = app.Edit().Session();
    const char* category = nullptr;
    for (const WorkshopToolInfo& info : kTools) {
        if (session && !WorkshopToolOffered(session->Profile(), info.tool))
            continue;
        if (category == nullptr || std::string_view(category) != info.category) {
            category = info.category;
            ImGui::SeparatorText(T(category));
        }
        ImGui::PushID(static_cast<int>(info.tool));
        const bool picked = menu ? ImGui::MenuItem(T(info.key), nullptr, info.tool == current)
                                 : ImGui::Selectable(T(info.key), info.tool == current);
        ImGui::PopID();
        if (picked)
            PickTool(app, info.tool);
    }
}

WorkshopPanel::WorkshopPanel(UiContext& ctx, SoftOverlay& soft)
    : ctx_(ctx), trackSets_(ctx), stages_(ctx), layers_(ctx), reduce_(ctx), bones_(ctx), rescale_(ctx), merge_(ctx),
      portrait_(ctx), fracture_(ctx), extents_(ctx), soft_(ctx, soft) {}

bool WorkshopPanel::EraseSelected() {
    return ctx_.app.Edit().Workshop().tool == WorkshopState::Tool::AnimLayers && layers_.EraseSelectedKeys();
}

void WorkshopPanel::PickDonor(ViewerApp& app) {
    if (const std::optional<std::filesystem::path> file = PickModelToOpen())
        app.Edit().PickWorkshopDonor(*file);
}

void WorkshopPanel::PickDonorFromStorage(ViewerApp& app) {
    app.Explorer().BeginModelPick([&app](const tools::ActivatedFile& file) {
        app.Edit().PickWorkshopDonorFromStorage(file.path, file.provider);
    });
}

void WorkshopPanel::Build() {
    ViewerApp& app = ctx_.app;
    const DocumentState& state = app.Documents().ActiveState();
    edit::EditSession* session = app.Edit().Session();
    if (state.mode != ViewerMode::Edit || state.workspace != Workspace::Workshop || !session)
        return;

    // The other panels' frame, wider by default: the equivalence is two names a row.
    if (ui::BeginSidePanel(app, Workspace::Workshop, T("ribbon.mode.workshop"))) {
        WorkshopState& ws = app.Edit().Workshop();
        // "Animation: Anim Transfer": the tool, under its category.
        const WorkshopToolInfo& shown = WorkshopToolOf(ws.tool);
        char preview[160];
        std::snprintf(preview, sizeof(preview), "%s: %s", T(shown.category), T(shown.key));
        ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.6f);
        if (ImGui::BeginCombo(T("workshop.tool"), preview, ImGuiComboFlags_HeightLarge)) {
            BuildToolList(app, false);
            ImGui::EndCombo();
        }
        if (ws.tool == WorkshopState::Tool::TrackSets) {
            trackSets_.Build(*session);
        } else if (ws.tool == WorkshopState::Tool::PoseStages) {
            stages_.Build(*session);
        } else if (ws.tool == WorkshopState::Tool::AnimLayers) {
            layers_.Build(*session);
        } else if (ws.tool == WorkshopState::Tool::ReduceKeys) {
            reduce_.Build(*session);
        } else if (ws.tool == WorkshopState::Tool::SceneRescale) {
            rescale_.Build(*session);
        } else if (ws.tool == WorkshopState::Tool::SceneMerge) {
            merge_.Build(*session);
        } else if (ws.tool == WorkshopState::Tool::Portrait) {
            portrait_.Build(*session);
        } else if (ws.tool == WorkshopState::Tool::Fracture) {
            fracture_.Build(*session);
        } else if (ws.tool == WorkshopState::Tool::Extents) {
            extents_.Build(*session);
        } else if (ws.tool == WorkshopState::Tool::SoftBody) {
            soft_.Build(*session);
        } else if (ws.tool == WorkshopState::Tool::ReduceBones) {
            bones_.Build(*session);
        } else {
            // Said until there is a donor; after that the tree wants the room.
            if (!ws.donor)
                Note("workshop.panel.intro");
            BuildDonor(*session);
            if (ws.donor) {
                BuildClips(*session);
                BuildOptions(*session);
                BuildEquivalence(*session);
            }
        }
    }
    ImGui::End();
}

void WorkshopPanel::BuildDonor(edit::EditSession& session) {
    (void)session;
    ViewerApp& app = ctx_.app;
    WorkshopState& ws = app.Edit().Workshop();
    ImGui::SeparatorText(T("workshop.donor"));
    if (ImGui::Button(T("workshop.donor.pick")))
        PickDonor(app);
    Tip("workshop.donor.pick.tip");
    ImGui::SameLine();
    const bool picking = app.Explorer().PickingModel();
    if (ImGui::Button(T("workshop.donor.storage"))) {
        if (picking)
            app.Explorer().CancelPick();
        else
            PickDonorFromStorage(app);
    }
    Tip(picking ? "workshop.donor.storage.cancel" : "workshop.donor.storage.tip");
    ImGui::SameLine();
    if (const i32 tab = merge_ui::OpenTabPicker("##donortab", app.Documents()); tab >= 0)
        app.Edit().PickWorkshopDonorFromTab(tab);
    if (picking) {
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_CheckMark));
        ImGui::TextWrapped("%s", T("workshop.donor.storage.waiting"));
        ImGui::PopStyleColor();
    }
    if (!ws.donor) {
        Note("workshop.donor.none");
        if (!ws.status.empty())
            ImGui::TextColored(ui::ChromeInk(ImVec4(0.95f, 0.6f, 0.35f, 1.0f)), "%s", ws.status.c_str());
        return;
    }
    ImGui::TextUnformatted(ws.donorName.c_str());
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("%s", ws.donorPath.c_str());
    ImGui::SameLine(ImGui::GetContentRegionMax().x - ImGui::CalcTextSize(T("workshop.donor.clear")).x -
                    ImGui::GetStyle().FramePadding.x * 2.0f);
    if (ImGui::SmallButton(T("workshop.donor.clear"))) {
        app.Edit().ClearWorkshopDonor();
        return;
    }
    const wem::Model& donor = ws.donor->models[ws.donorModel];
    char line[160];
    std::snprintf(line, sizeof(line), T("workshop.donor.summary"), static_cast<unsigned>(donor.nodes.size()),
                  static_cast<unsigned>(edit::TransferableClips(*ws.donor, ws.donorModel).size()));
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
    ImGui::TextUnformatted(line);
    ImGui::PopStyleColor();
}

void WorkshopPanel::BuildClips(edit::EditSession& session) {
    (void)session;
    ViewerApp& app = ctx_.app;
    WorkshopState& ws = app.Edit().Workshop();
    ImGui::SeparatorText(T("workshop.clips"));
    if (ImGui::RadioButton(T("workshop.clips.all"), ws.allClips)) {
        ws.allClips = true;
        app.Edit().TouchWorkshop();
    }
    Tip("workshop.clips.all.tip");
    ImGui::SameLine();
    if (ImGui::RadioButton(T("workshop.clips.selected"), !ws.allClips)) {
        ws.allClips = false;
        app.Edit().TouchWorkshop();
    }
    Tip("workshop.clips.selected.tip");

    const std::vector<u32> clips = edit::TransferableClips(*ws.donor, ws.donorModel);
    const f32 rows = static_cast<f32>(std::clamp<usize>(clips.size(), 3, 5));
    if (ImGui::BeginChild("##clips", ImVec2(0.0f, rows * ImGui::GetFrameHeightWithSpacing()),
                          ImGuiChildFlags_Borders)) {
        for (const u32 c : clips) {
            const wem::Clip& clip = ws.donor->clips[c];
            ImGui::PushID(static_cast<int>(c));
            const auto at = std::find(ws.picked.begin(), ws.picked.end(), c);
            bool on = ws.allClips || at != ws.picked.end();
            ImGui::BeginDisabled(ws.allClips);
            if (ImGui::Checkbox("##pick", &on)) {
                if (on)
                    ws.picked.push_back(c);
                else
                    ws.picked.erase(at);
            }
            ImGui::EndDisabled();
            ImGui::SameLine();
            // Picking a row previews it; the check says whether it goes over.
            char seconds[32];
            std::snprintf(seconds, sizeof(seconds), "%.2fs", static_cast<double>(clip.duration));
            const f32 secondsWidth = ImGui::CalcTextSize(seconds).x;
            if (ImGui::Selectable(clip.name.empty() ? "-" : clip.name.c_str(), ws.previewClip == c,
                                  ImGuiSelectableFlags_None,
                                  ImVec2(ImGui::GetContentRegionAvail().x - secondsWidth - 8.0f, 0.0f))) {
                ws.previewClip = c;
                ws.preview = true;
                app.Edit().TouchWorkshop();
            }
            Tip("workshop.preview.clip.tip");
            ImGui::SameLine();
            ImGui::TextDisabled("%s", seconds);
            ImGui::PopID();
        }
    }
    ImGui::EndChild();
}

void WorkshopPanel::BuildOptions(edit::EditSession& session) {
    (void)session;
    ViewerApp& app = ctx_.app;
    WorkshopState& ws = app.Edit().Workshop();
    edit::AnimTransferOptions& options = ws.options;
    if (ImGui::RadioButton(T("workshop.mode.add"), options.mode == edit::TransferMode::Add))
        options.mode = edit::TransferMode::Add;
    Tip("workshop.mode.add.tip");
    ImGui::SameLine();
    if (ImGui::RadioButton(T("workshop.mode.union"), options.mode == edit::TransferMode::Union))
        options.mode = edit::TransferMode::Union;
    Tip("workshop.mode.union.tip");
    ImGui::SameLine();
    if (ImGui::RadioButton(T("workshop.mode.replace"), options.mode == edit::TransferMode::Replace))
        options.mode = edit::TransferMode::Replace;
    Tip("workshop.mode.replace.tip");

    bool touched = false;
    touched |= ImGui::Checkbox(T("workshop.root_motion"), &options.rootMotion);
    Tip("workshop.root_motion.tip");
    ImGui::SameLine();
    touched |= ImGui::Checkbox(T("workshop.match_bind"), &options.matchBind);
    Tip("workshop.match_bind.tip");
    ImGui::SameLine();
    touched |= ImGui::Checkbox(T("workshop.scale_keys"), &options.scale);
    Tip("workshop.scale_keys.tip");
    touched |= ImGui::Checkbox(T("workshop.from_stand"), &options.fromStand);
    Tip("workshop.from_stand.tip");
    ImGui::SameLine();
    touched |= ImGui::Checkbox(T("workshop.preview"), &ws.preview);
    Tip("workshop.preview.tip");
    if (touched)
        app.Edit().TouchWorkshop();

    ImGui::SameLine();
    const f32 width = ImGui::GetContentRegionAvail().x;
    ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
    if (ImGui::Button(T("workshop.transfer"), ImVec2(width, 0.0f)))
        app.Edit().RunWorkshopTransfer();
    ImGui::PopStyleColor();
    Tip("workshop.transfer.tip");
    if (!ws.status.empty()) {
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
        ImGui::TextWrapped("%s", ws.status.c_str());
        ImGui::PopStyleColor();
    }
}

void WorkshopPanel::BuildEquivalence(edit::EditSession& session) {
    ViewerApp& app = ctx_.app;
    const edit::NodeEquivalence& map = app.Edit().WorkshopMap();
    const wem::NodeTree& tree = session.Document().models[session.ModelIndex()].nodes;

    ImGui::SeparatorText(T("workshop.equivalence"));
    Tip("workshop.equivalence.tip");
    if (ImGui::SmallButton(T("workshop.equivalence.auto")))
        app.Edit().RematchWorkshop();
    Tip("workshop.equivalence.auto.tip");
    ImGui::SameLine();
    if (ImGui::SmallButton(T("workshop.equivalence.clear")))
        app.Edit().ClearWorkshopMatch();
    Tip("workshop.equivalence.clear.tip");
    ImGui::SameLine();
    ImGui::Checkbox(T("workshop.equivalence.all_nodes"), &allNodes_);
    Tip("workshop.equivalence.all_nodes.tip");
    u32 driven = 0;
    for (u32 n = 0; n < tree.size(); ++n)
        driven += edit::TransfersNode(tree.nodes[n]) ? 1u : 0u;
    char line[96];
    std::snprintf(line, sizeof(line), T("workshop.equivalence.matched"), map.matched(), driven);
    ImGui::TextDisabled("%s", line);

    // The node trees' filter: a row is found by our name or the donor's.
    const WorkshopState& ws = app.Edit().Workshop();
    std::vector<u8> listed(tree.size(), 0);
    std::vector<u8> donorNamed(tree.size(), 0);
    const wem::NodeTree* theirs = ws.donor ? &ws.donor->models[ws.donorModel].nodes : nullptr;
    for (u32 n = 0; n < tree.size(); ++n) {
        listed[n] = Listed(tree.nodes[n], allNodes_) ? 1 : 0;
        const u32 source = n < ws.map.source.size() ? ws.map.source[n] : wem::kInvalidNode;
        if (!filter_.text.empty() && theirs && source < theirs->size())
            donorNamed[n] = Contains(theirs->nodes[source].name, filter_.text) ? 1 : 0;
    }
    const edit::NodeFilterInput input{listed, {}, donorNamed};
    if (ui::NodeFilterBar("##filter", filter_, edit::FamilyCounts(tree, input)))
        openMatches_ = true;
    filtered_ = edit::FilterNodeTree(tree, filter_, input);

    constexpr ImGuiTableFlags kTable = ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV |
                                       ImGuiTableFlags_ScrollY | ImGuiTableFlags_Resizable;
    if (ImGui::BeginTable("##equivalence", 2, kTable, ImVec2(0.0f, ImGui::GetContentRegionAvail().y))) {
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableSetupColumn(T("workshop.col.ours"), ImGuiTableColumnFlags_WidthStretch, 1.1f);
        ImGui::TableSetupColumn(T("workshop.col.donor"), ImGuiTableColumnFlags_WidthStretch, 1.0f);
        ImGui::TableHeadersRow();
        for (u32 n = 0; n < tree.size(); ++n) {
            const u32 parent = tree.nodes[n].parent;
            if (parent >= tree.size() || parent == n)
                BuildRow(session, n);
        }
        ImGui::EndTable();
    }
    openMatches_ = false;
}

void WorkshopPanel::BuildRow(edit::EditSession& session, u32 node) {
    const wem::NodeTree& tree = session.Document().models[session.ModelIndex()].nodes;
    const wem::Node& self = tree.nodes[node];
    const wem::NodeRange children = tree.children(node);
    if (!Listed(self, allNodes_)) {
        // An unlisted node's children hang from the row above it.
        for (const u32 child : children)
            BuildRow(session, child);
        return;
    }
    const auto shown = [&](u32 n) { return n < filtered_.size() && filtered_[n] != edit::FilterRow::Hidden; };
    if (!shown(node))
        return;
    // Whether any row will hang under this one: a child shown, or one under
    // an unlisted child.
    bool branch = false;
    for (const u32 under : tree.subtree(node))
        branch = branch || (under != node && shown(under));

    ImGui::TableNextRow();
    ImGui::TableNextColumn();
    ImGui::PushID(static_cast<int>(node));
    ImGuiTreeNodeFlags flags =
        ImGuiTreeNodeFlags_OpenOnArrow | ImGuiTreeNodeFlags_SpanAvailWidth | ImGuiTreeNodeFlags_DefaultOpen;
    if (!branch)
        flags |= ImGuiTreeNodeFlags_Leaf | ImGuiTreeNodeFlags_NoTreePushOnOpen;
    if (branch && openMatches_ && filter_.Active())
        ImGui::SetNextItemOpen(true);
    const bool open = ImGui::TreeNodeEx("##node", flags);
    ImGui::SameLine();
    const bool context = filtered_[node] == edit::FilterRow::Context;
    ui::NodeRowLabel(self.kind, edit::NodeKindColorRgba(self), edit::RowName(self),
                     context ? std::string_view() : std::string_view(filter_.text), context);
    ImGui::TableNextColumn();
    BuildDonorCell(session, node);
    ImGui::PopID();
    if (open && branch) {
        for (const u32 child : children)
            BuildRow(session, child);
        ImGui::TreePop();
    }
}

void WorkshopPanel::BuildDonorCell(edit::EditSession& session, u32 node) {
    (void)session;
    ViewerApp& app = ctx_.app;
    const WorkshopState& ws = app.Edit().Workshop();
    const wem::Model& ours = session.Document().models[session.ModelIndex()];
    if (!edit::TransfersNode(ours.nodes.nodes[node])) {
        ImGui::TextDisabled("-");
        return;
    }
    const wem::NodeTree& theirs = ws.donor->models[ws.donorModel].nodes;
    const u32 source = node < ws.map.source.size() ? ws.map.source[node] : wem::kInvalidNode;
    const edit::NodeMatch how = node < ws.map.how.size() ? ws.map.how[node] : edit::NodeMatch::None;
    const char* label = source < theirs.size() ? NameOf(theirs.nodes[source]) : T("workshop.match.none");

    // A dot in the match's colour, then the donor's name as the button that
    // opens the picker.
    const f32 side = ImGui::GetTextLineHeight();
    const ImVec2 at = ImGui::GetCursorScreenPos();
    ImGui::GetWindowDrawList()->AddCircleFilled(ImVec2(at.x + side * 0.35f, at.y + side * 0.55f), side * 0.22f,
                                                ImGui::ColorConvertFloat4ToU32(ui::ChromeInk(MatchColour(how))));
    ImGui::Dummy(ImVec2(side * 0.7f, side));
    ImGui::SameLine();
    ImGui::PushStyleColor(ImGuiCol_Text, source < theirs.size() ? ImGui::GetStyleColorVec4(ImGuiCol_Text)
                                                                : MatchColour(edit::NodeMatch::None));
    if (ImGui::Selectable(label, pickFor_ == node && ImGui::IsPopupOpen("##donorpick"))) {
        pickFor_ = node;
        pickFilter_[0] = '\0';
        ImGui::OpenPopup("##donorpick", ImGuiPopupFlags_NoReopen);
    }
    ImGui::PopStyleColor();
    if (ImGui::IsItemClicked(ImGuiMouseButton_Right))
        app.Edit().SetWorkshopSource(node, wem::kInvalidNode);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("%s\n%s", T(MatchKey(how)), T("workshop.equivalence.tip"));
    // Begun where it was opened, under the same id stack.
    if (pickFor_ == node)
        BuildDonorPicker(session);
}

void WorkshopPanel::BuildDonorPicker(edit::EditSession& session) {
    ViewerApp& app = ctx_.app;
    const WorkshopState& ws = app.Edit().Workshop();
    if (!ImGui::BeginPopup("##donorpick"))
        return;
    const wem::NodeTree& theirs = ws.donor->models[ws.donorModel].nodes;
    const u32 node = pickFor_;
    const u32 current = node < ws.map.source.size() ? ws.map.source[node] : wem::kInvalidNode;
    u32 chosen = ~0u;
    if (ImGui::IsWindowAppearing())
        ImGui::SetKeyboardFocusHere();
    ImGui::SetNextItemWidth(ui::kWorkshopPickerWidth);
    const bool enter = ImGui::InputTextWithHint("##find", T("workshop.equivalence.filter"), pickFilter_,
                                                sizeof(pickFilter_), ImGuiInputTextFlags_EnterReturnsTrue);
    if (ImGui::Selectable(T("workshop.match.none"), current == wem::kInvalidNode))
        chosen = wem::kInvalidNode;

    // The donor's bones and helpers in tree order, indented by depth.
    std::vector<std::pair<u32, u32>> order;
    std::vector<std::pair<u32, u32>> stack;
    for (u32 n = theirs.size(); n-- > 0;) {
        const u32 parent = theirs.nodes[n].parent;
        if (parent >= theirs.size() || parent == n)
            stack.emplace_back(n, 0u);
    }
    while (!stack.empty() && order.size() <= theirs.size()) {
        const auto [n, depth] = stack.back();
        stack.pop_back();
        order.emplace_back(n, depth);
        const wem::NodeRange children = theirs.children(n);
        std::vector<u32> list(children.begin(), children.end());
        for (auto it = list.rbegin(); it != list.rend(); ++it)
            stack.emplace_back(*it, depth + 1);
    }
    const f32 rows = static_cast<f32>(std::min<usize>(order.size(), 14));
    if (ImGui::BeginChild("##donors", ImVec2(ui::kWorkshopPickerWidth, rows * ImGui::GetTextLineHeightWithSpacing()))) {
        u32 first = ~0u;
        for (const auto& [n, depth] : order) {
            const wem::Node& donor = theirs.nodes[n];
            if (!edit::TransfersNode(donor) || !Contains(donor.name, pickFilter_))
                continue;
            if (first == ~0u)
                first = n;
            ImGui::PushID(static_cast<int>(n));
            if (pickFilter_[0] == '\0')
                ImGui::SetCursorPosX(ImGui::GetCursorPosX() + static_cast<f32>(depth) * ImGui::GetStyle().IndentSpacing * 0.5f);
            if (ImGui::Selectable(NameOf(donor), n == current))
                chosen = n;
            if (n == current && ImGui::IsWindowAppearing())
                ImGui::SetScrollHereY(0.4f);
            ImGui::PopID();
        }
        if (enter && first != ~0u)
            chosen = first;
    }
    ImGui::EndChild();
    if (chosen != ~0u) {
        app.Edit().SetWorkshopSource(node, chosen);
        ImGui::CloseCurrentPopup();
    }
    (void)session;
    ImGui::EndPopup();
}

} // namespace whiteout::flakes
