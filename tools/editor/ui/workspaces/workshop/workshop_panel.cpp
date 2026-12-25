#include "ui/text_layout.h"
#include "ui/widgets.h"
#include "ui/workspaces/workshop/workshop_panel.h"

#include "app/storage_explorer_host.h"
#include "app/viewer_app.h"
#include "documents/document_manager.h"
#include "edit/anim_transfer.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/node_shapes.h"
#include "imgui_palette.h"
#include "localization.h"
#include "storage_explorer.h"
#include "ui/button_grid.h"
#include "ui/file_dialogs.h"
#include "ui/form_kit.h"
#include "ui/node_filter_bar.h"
#include "ui/node_glyphs.h"
#include "ui/ui_context.h"
#include "ui/ui_layout.h"
#include "ui/ui_metrics.h"
#include "ui/workspace_layout.h"
#include "ui/workspaces/workshop/merge_window_common.h"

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

using form_kit::T;
using form_kit::Note;
using form_kit::Tip;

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
    {WorkshopState::Tool::AnimTransfer, "workshop.category.animation", "workshop.tool.anim_transfer", ui::Icon::Transfer,
     "workshop.panel.intro"},
    {WorkshopState::Tool::TrackSets, "workshop.category.animation", "workshop.tool.track_sets", ui::Icon::Tracks,
     "trackset.intro"},
    {WorkshopState::Tool::PoseStages, "workshop.category.animation", "workshop.tool.pose_stages", ui::Icon::Pose,
     "stages.intro"},
    {WorkshopState::Tool::AnimLayers, "workshop.category.animation", "workshop.tool.anim_layers", ui::Icon::Profiles,
     "layers.intro"},
    {WorkshopState::Tool::ReduceKeys, "workshop.category.animation", "workshop.tool.reduce_keys", ui::Icon::Prune,
     "keyreduce.intro"},
    {WorkshopState::Tool::FitCurves, "workshop.category.animation", "workshop.tool.fit_curves", ui::Icon::TangentSmooth,
     "curvefit.intro"},
    {WorkshopState::Tool::SoftBody, "workshop.category.animation", "workshop.tool.soft_body", ui::Icon::SoftBody,
     "soft.intro"},
    {WorkshopState::Tool::SceneRescale, "workshop.category.scene", "workshop.tool.scene_rescale", ui::Icon::Scale,
     "rescale.intro"},
    {WorkshopState::Tool::SceneMerge, "workshop.category.scene", "workshop.tool.scene_merge", ui::Icon::Merge,
     "merge.intro"},
    {WorkshopState::Tool::Fracture, "workshop.category.scene", "workshop.tool.fracture", ui::Icon::Fracture,
     "fracture.intro"},
    {WorkshopState::Tool::Extents, "workshop.category.scene", "workshop.tool.extents", ui::Icon::Extents,
     "extents.intro"},
    {WorkshopState::Tool::ReduceBones, "workshop.category.scene", "workshop.tool.reduce_bones", ui::Icon::RemoveBone,
     "bonereduce.intro"},
    {WorkshopState::Tool::Portrait, "workshop.category.camera", "workshop.tool.portrait", ui::Icon::Person,
     "portrait.intro"},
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

void WorkshopPanel::BuildToolList(ViewerApp& app) {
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
        const bool picked = ImGui::MenuItem(T(info.key), nullptr, info.tool == current);
        ImGui::PopID();
        if (picked)
            PickTool(app, info.tool);
    }
}

WorkshopPanel::WorkshopPanel(UiContext& ctx, SoftOverlay& soft)
    : ctx_(ctx), trackSets_(ctx), stages_(ctx), layers_(ctx), reduce_(ctx), fit_(ctx), bones_(ctx), rescale_(ctx), merge_(ctx),
      portrait_(ctx), fracture_(ctx), extents_(ctx), soft_(ctx, soft) {}

bool WorkshopPanel::EraseSelected() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return false;
    switch (ctx_.app.Edit().Workshop().tool) {
    case WorkshopState::Tool::AnimLayers:
        return layers_.Erase();
    case WorkshopState::Tool::TrackSets:
        return trackSets_.Erase(*session);
    case WorkshopState::Tool::PoseStages:
        return stages_.Erase(*session);
    case WorkshopState::Tool::SceneMerge:
        return merge_.Erase();
    case WorkshopState::Tool::Fracture:
        return fracture_.Erase();
    case WorkshopState::Tool::SoftBody:
        return soft_.Erase(*session);
    default:
        return false;
    }
}

void WorkshopPanel::BeginRename() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return;
    switch (ctx_.app.Edit().Workshop().tool) {
    case WorkshopState::Tool::TrackSets:
        trackSets_.BeginRename(*session);
        break;
    case WorkshopState::Tool::PoseStages:
        stages_.BeginRename(*session);
        break;
    case WorkshopState::Tool::SceneMerge:
        merge_.BeginRename(*session);
        break;
    case WorkshopState::Tool::SoftBody:
        soft_.BeginRename(*session);
        break;
    case WorkshopState::Tool::Fracture:
        fracture_.BeginRename();
        break;
    case WorkshopState::Tool::Portrait:
        portrait_.BeginRename();
        break;
    default:
        break;
    }
}

void WorkshopPanel::StepBack() {
    if (ctx_.app.Edit().Workshop().tool == WorkshopState::Tool::AnimLayers)
        layers_.StepBack();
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

    // The other panels' frame, wider by default: the equivalence is two names a
    // row. The picker and the foot stay put; the tool scrolls between them.
    if (ui::BeginSidePanel(app, Workspace::Workshop, T("ribbon.mode.workshop"),
                           ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse)) {
        // Before anything below reads a number the model may have moved.
        app.Edit().FollowWorkshop();
        BuildPicker(app, *session);
        ToolFoot foot;
        const f32 spacing = ImGui::GetStyle().ItemSpacing.y;
        const f32 left = ImGui::GetContentRegionAvail().y - (foot_.Height() > 0.0f ? foot_.Height() + spacing : 0.0f);
        ImGui::PushStyleColor(ImGuiCol_ChildBg, IM_COL32_BLACK_TRANS);
        const bool shown =
            ImGui::BeginChild("##tool", ImVec2(0.0f, std::max(left, ImGui::GetFrameHeightWithSpacing() * 4.0f)));
        ImGui::PopStyleColor();
        // Built even when none of it shows: it follows the model as it draws.
        (void)shown;
        ImGui::PushID(static_cast<int>(app.Edit().Workshop().tool));
        BuildTool(*session, foot);
        ImGui::PopID();
        ImGui::EndChild();
        foot_.Build(foot, *session);
    }
    ImGui::End();
}

void WorkshopPanel::BuildPicker(ViewerApp& app, const edit::EditSession& session) {
    const WorkshopState::Tool current = app.Edit().Workshop().tool;
    const ImGuiStyle& style = ImGui::GetStyle();
    const f32 side = ImGui::GetFrameHeight() * 1.2f;
    const f32 gap = style.ItemInnerSpacing.x;
    const f32 right = ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x;
    const std::span<const WorkshopToolInfo> tools = WorkshopTools();
    bool first = true;
    for (usize i = 0; i < tools.size();) {
        // A category's run: its name, then its tools, on the row it fits on.
        const char* category = tools[i].category;
        std::vector<const WorkshopToolInfo*> run;
        for (; i < tools.size() && std::string_view(tools[i].category) == category; ++i)
            if (WorkshopToolOffered(session.Profile(), tools[i].tool))
                run.push_back(&tools[i]);
        if (run.empty())
            continue;
        const f32 wide = ImGui::CalcTextSize(T(category)).x + static_cast<f32>(run.size()) * (side + gap);
        if (!first && ImGui::GetItemRectMax().x + style.ItemSpacing.x * 2.0f + wide <= right)
            ImGui::SameLine(0.0f, style.ItemSpacing.x * 2.0f);
        first = false;
        // In the middle of the buttons' height.
        const ImVec2 at = ImGui::GetCursorScreenPos();
        ImGui::GetWindowDrawList()->AddText(ImVec2(at.x, at.y + (side - ImGui::GetTextLineHeight()) * 0.5f),
                                            ImGui::GetColorU32(ImGuiCol_TextDisabled), T(category));
        ImGui::Dummy(ImVec2(ImGui::CalcTextSize(T(category)).x, side));
        for (const WorkshopToolInfo* info : run) {
            ImGui::SameLine(0.0f, gap);
            // The panel is narrower than the run: the rest of it goes under.
            if (ImGui::GetCursorScreenPos().x + side > right)
                ImGui::NewLine();
            const bool on = info->tool == current;
            ImGui::PushID(static_cast<int>(info->tool));
            if (ui::SoftButton("##tool", ImVec2(side, side), on))
                PickTool(app, info->tool);
            const ui::IconPaint paint = ui::SoftButtonPaint(on);
            const ImVec2 lo = ImGui::GetItemRectMin();
            const ImVec2 hi = ImGui::GetItemRectMax();
            ui::DrawIcon(ImGui::GetWindowDrawList(), info->icon, ImVec2((lo.x + hi.x) * 0.5f, (lo.y + hi.y) * 0.5f),
                         ui::IconSmall(), paint);
            ImGui::PopID();
            Tip(info->key);
        }
    }
    // The picked one's name, and what it is for behind its "?".
    const WorkshopToolInfo& picked = WorkshopToolOf(current);
    ImGui::Separator();
    ImGui::TextUnformatted(T(picked.key));
    // A StarCraft II model has no PopcornFX emitter; it has records that rescale.
    const bool sc2 = current == WorkshopState::Tool::SceneRescale && wem::IsStarCraft(session.DrawnProfile());
    ui::HelpMarker(T(sc2 ? "rescale.intro.sc2" : picked.intro));
}

void WorkshopPanel::BuildTool(edit::EditSession& session, ToolFoot& foot) {
    using Tool = WorkshopState::Tool;
    switch (ctx_.app.Edit().Workshop().tool) {
    case Tool::TrackSets: return trackSets_.Build(session, foot);
    case Tool::PoseStages: return stages_.Build(session, foot);
    case Tool::AnimLayers: return layers_.Build(session, foot);
    case Tool::ReduceKeys: return reduce_.Build(session, foot);
    case Tool::FitCurves: return fit_.Build(session, foot);
    case Tool::SceneRescale: return rescale_.Build(session, foot);
    case Tool::SceneMerge: return merge_.Build(session, foot);
    case Tool::Portrait: return portrait_.Build(session, foot);
    case Tool::Fracture: return fracture_.Build(session, foot);
    case Tool::Extents: return extents_.Build(session, foot);
    case Tool::SoftBody: return soft_.Build(session, foot);
    case Tool::ReduceBones: return bones_.Build(session, foot);
    case Tool::AnimTransfer:
    case Tool::Count: return BuildTransfer(session, foot);
    }
}

void WorkshopPanel::BuildTransfer(edit::EditSession& session, ToolFoot& foot) {
    ViewerApp& app = ctx_.app;
    WorkshopState& ws = app.Edit().Workshop();
    foot.message = &ws.status;
    foot.main = {"workshop.transfer", ui::Icon::Transfer, "workshop.transfer.tip",
                 !ws.donor                               ? "workshop.refused.no_donor"
                 : !ws.allClips && ws.picked.empty() ? "workshop.refused.no_clips"
                                                         : nullptr,
                 false, [&app] { app.Edit().RunWorkshopTransfer(); }};
    // Said until there is a donor; after that the tree wants the room.
    if (!ws.donor)
        Note("workshop.panel.intro");
    BuildDonor(session);
    if (!ws.donor)
        return;
    BuildClips(session);
    BuildOptions(session);
    BuildEquivalence(session);
}

void WorkshopPanel::BuildDonor(edit::EditSession& session) {
    (void)session;
    ViewerApp& app = ctx_.app;
    WorkshopState& ws = app.Edit().Workshop();
    ImGui::SeparatorText(T("workshop.donor"));
    if (ui::KeyButton("workshop.donor.pick", ui::Icon::Open))
        PickDonor(app);
    Tip("workshop.donor.pick.tip");
    const bool picking = app.Explorer().PickingModel();
    if (ui::FlowButton("workshop.donor.storage", ui::Icon::Storage, picking)) {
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
        ui::WrappedText(T("workshop.donor.storage.waiting"));
        ImGui::PopStyleColor();
    }
    if (!ws.donor) {
        Note("workshop.donor.none");
        return;
    }
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(ws.donorName.c_str());
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("%s", ws.donorPath.c_str());
    ImGui::SameLine(ImGui::GetContentRegionMax().x - ui::IconButtonWidth(T("workshop.donor.clear")));
    if (ui::KeyButton("workshop.donor.clear", ui::Icon::Cross)) {
        app.Edit().ClearWorkshopDonor();
        return;
    }
    const wem::Model& donor = ws.donor->models[ws.donorModel];
    char line[160];
    i18n::Format(line, sizeof(line), "workshop.donor.summary",
                 static_cast<unsigned>(donor.nodes.size()),
                 static_cast<unsigned>(edit::TransferableClips(*ws.donor, ws.donorModel).size()));
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
    ImGui::TextUnformatted(line);
    ImGui::PopStyleColor();
}

void WorkshopPanel::BuildClips(edit::EditSession& session) {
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
    std::vector<ui::AnimationRow> rows;
    for (const u32 c : clips)
        rows.push_back({c, ws.donor->clips[c].name, ws.donor->clips[c].duration});
    // Every row it has room for: two fifths of the panel, whatever is scrolled.
    const auto tall = [](usize count) {
        return static_cast<f32>(count) * ImGui::GetFrameHeightWithSpacing() + ImGui::GetStyle().WindowPadding.y * 2.0f;
    };
    const f32 height = std::clamp(tall(rows.size()), tall(3), std::max(tall(3), ImGui::GetWindowHeight() * 0.4f));
    // The box says whether it goes over; its name previews it.
    const ui::AnimationChecklist::Result did =
        clipList_.Build("##donor", rows, ws.picked, &ws.allClips, ws.previewClip, height, "workshop.preview.clip.tip");
    if (did.clicked) {
        ws.previewClip = *did.clicked;
        ws.preview = true;
    }
    if (did.changed || did.clicked)
        app.Edit().TouchWorkshop();
    if (ws.options.mode != edit::TransferMode::Add)
        return;
    const u32 twice = edit::AlreadyNamed(session.Document(), session.ModelIndex(), *ws.donor,
                                         ws.allClips ? clips : ws.picked);
    if (twice == 0)
        return;
    char line[256];
    std::snprintf(line, sizeof(line), T("workshop.clips.twice"), static_cast<unsigned>(twice));
    ui::Warn(ui::kWarnAmber, line);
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
}

void WorkshopPanel::BuildEquivalence(edit::EditSession& session) {
    ViewerApp& app = ctx_.app;
    const edit::NodeEquivalence& map = app.Edit().WorkshopMap();
    const wem::NodeTree& tree = session.Document().models[session.ModelIndex()].nodes;

    ImGui::SeparatorText(T("workshop.equivalence"));
    Tip("workshop.equivalence.tip");
    if (ui::KeyButton("workshop.equivalence.auto", ui::Icon::Auto))
        app.Edit().RematchWorkshop();
    Tip("workshop.equivalence.auto.tip");
    if (ui::FlowButton("workshop.equivalence.clear", ui::Icon::Unlink))
        app.Edit().ClearWorkshopMatch();
    Tip("workshop.equivalence.clear.tip");
    ui::SameLineForCheckbox(T("workshop.equivalence.all_nodes"));
    ImGui::Checkbox(T("workshop.equivalence.all_nodes"), &allNodes_);
    Tip("workshop.equivalence.all_nodes.tip");
    u32 driven = 0;
    for (u32 n = 0; n < tree.size(); ++n)
        driven += edit::TransfersNode(tree.nodes[n]) ? 1u : 0u;
    char line[96];
    i18n::Format(line, sizeof(line), "workshop.equivalence.matched", map.matched(), driven);
    ImGui::AlignTextToFramePadding();
    ImGui::TextDisabled("%s", line);
    ui::SameLineForCheckbox(T("workshop.equivalence.unmatched"));
    ImGui::Checkbox(T("workshop.equivalence.unmatched"), &unmatched_);
    Tip("workshop.equivalence.unmatched.tip");

    // The node trees' filter: a row is found by our name or the donor's.
    const WorkshopState& ws = app.Edit().Workshop();
    listed_.assign(tree.size(), 0);
    std::vector<u8> donorNamed(tree.size(), 0);
    const wem::NodeTree* theirs = ws.donor ? &ws.donor->models[ws.donorModel].nodes : nullptr;
    for (u32 n = 0; n < tree.size(); ++n) {
        const u32 source = n < ws.map.source.size() ? ws.map.source[n] : wem::kInvalidNode;
        const bool lacks = edit::TransfersNode(tree.nodes[n]) && source == wem::kInvalidNode;
        listed_[n] = Listed(tree.nodes[n], allNodes_) && (!unmatched_ || lacks) ? 1 : 0;
        if (!filter_.text.empty() && theirs && source < theirs->size())
            donorNamed[n] = Contains(theirs->nodes[source].name, filter_.text) ? 1 : 0;
    }
    const edit::NodeFilterInput input{listed_, {}, donorNamed};
    if (ui::NodeFilterBar("##filter", filter_, edit::FamilyCounts(tree, input)))
        openMatches_ = true;
    filtered_ = edit::FilterNodeTree(tree, filter_, input);

    constexpr ImGuiTableFlags kTable = ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV |
                                       ImGuiTableFlags_ScrollY | ImGuiTableFlags_Resizable;
    if (ImGui::BeginTable("##equivalence", 2, kTable, ImVec2(0.0f, std::max(ImGui::GetContentRegionAvail().y,
                                               ImGui::GetTextLineHeightWithSpacing() * 10.0f)))) {
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableSetupColumn(T("workshop.col.ours"), ImGuiTableColumnFlags_WidthStretch, 1.1f);
        ImGui::TableSetupColumn(T("workshop.col.donor"), ImGuiTableColumnFlags_WidthStretch, 1.0f);
        ImGui::TableHeadersRow();
        for (u32 n = 0; n < tree.size(); ++n) {
            const u32 parent = tree.nodes[n].parent;
            if (parent >= tree.size() || parent == n)
                BuildRow(session, n);
        }
        if (unmatched_ && std::find(listed_.begin(), listed_.end(), u8{1}) == listed_.end()) {
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::TextDisabled("%s", T("workshop.equivalence.unmatched.none"));
        }
        ImGui::EndTable();
    }
    openMatches_ = false;
}

void WorkshopPanel::BuildRow(edit::EditSession& session, u32 node) {
    const wem::NodeTree& tree = session.Document().models[session.ModelIndex()].nodes;
    const wem::Node& self = tree.nodes[node];
    const wem::NodeRange children = tree.children(node);
    if (listed_[node] == 0) {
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
