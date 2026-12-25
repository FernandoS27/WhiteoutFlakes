#include "ui/text_layout.h"
#include "ui/workspaces/workshop/scene_merge/scene_merge_window.h"

#include "app/viewer_app.h"
#include "documents/document_manager.h"
#include "documents/workshop_state.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "imgui_ribbon.h"
#include "imgui_theme.h"
#include "imgui_saved_sizes.h"
#include "imgui_window_chrome.h"
#include "imgui_zoom_wheel.h"
#include "localization.h"
#include "renderer/render_service.h"
#include "ui/button_grid.h"
#include "ui/hotkeys.h"
#include "ui/ui_context.h"
#include "ui/ui_metrics.h"
#include "ui/widgets.h"
#include "ui/workspaces/workshop/merge_window_common.h"

#include <imgui.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <optional>
#include <string>

namespace whiteout::flakes {

using namespace merge_ui;

namespace {

/// How long the plan stands still before the Result preview merges it again.
constexpr f64 kResultSettleSeconds = 0.15;

f64 Now() {
    return std::chrono::duration<f64>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

/// A warning in a sentence.
std::string Said(const edit::MergeWarning& warning) {
    char line[320];
    switch (warning.kind) {
    case edit::MergeWarningKind::Stale:
        std::snprintf(line, sizeof(line), T("merge.warn.stale"), warning.name.c_str());
        break;
    case edit::MergeWarningKind::PairBind:
        std::snprintf(line, sizeof(line), T("merge.warn.pair_bind"), warning.name.c_str());
        break;
    case edit::MergeWarningKind::Overwrites:
        i18n::Format(line, sizeof(line), "merge.warn.overwrites", warning.name.c_str(),
                     static_cast<unsigned>(warning.amount));
        break;
    case edit::MergeWarningKind::Conflict:
        std::snprintf(line, sizeof(line), T("merge.warn.conflict"), warning.name.c_str());
        break;
    case edit::MergeWarningKind::Cut:
        i18n::Format(line, sizeof(line), "merge.warn.cut", warning.name.c_str(),
                     static_cast<double>(warning.amount));
        break;
    case edit::MergeWarningKind::LoopDriven:
        std::snprintf(line, sizeof(line), T("merge.warn.loop_driven"), warning.name.c_str());
        break;
    case edit::MergeWarningKind::ByName:
        std::snprintf(line, sizeof(line), T("merge.warn.by_name"), warning.name.c_str());
        break;
    case edit::MergeWarningKind::Portrait:
        std::snprintf(line, sizeof(line), "%s", T("merge.warn.portrait"));
        break;
    case edit::MergeWarningKind::Refused:
        std::snprintf(line, sizeof(line), "%s", T("merge.warn.refused"));
        break;
    case edit::MergeWarningKind::EmittersAsHelpers:
        std::snprintf(line, sizeof(line), T("merge.warn.emitters_as_helpers"), static_cast<unsigned>(warning.amount));
        break;
    case edit::MergeWarningKind::MaddConverted:
        std::snprintf(line, sizeof(line), T("merge.warn.madd_converted"), static_cast<unsigned>(warning.amount));
        break;
    case edit::MergeWarningKind::PhysicsCarried:
        std::snprintf(line, sizeof(line), "%s", T("merge.warn.physics_carried"));
        break;
    case edit::MergeWarningKind::PhysicsLeft:
        std::snprintf(line, sizeof(line), "%s", T("merge.warn.physics_left"));
        break;
    case edit::MergeWarningKind::RigMismatch:
        std::snprintf(line, sizeof(line), "%s", T("merge.warn.rig"));
        break;
    }
    return line;
}

/// Which tab a warning's row is on.
SceneMergeWindow::Tab TabOf(const edit::MergeWarning& warning) {
    switch (warning.kind) {
    case edit::MergeWarningKind::Overwrites:
    case edit::MergeWarningKind::Conflict:
    case edit::MergeWarningKind::Cut:
        return SceneMergeWindow::Tab::Animations;
    case edit::MergeWarningKind::Stale:
        return warning.use ? SceneMergeWindow::Tab::Animations : SceneMergeWindow::Tab::Objects;
    case edit::MergeWarningKind::LoopDriven:
        return SceneMergeWindow::Tab::Visibility;
    case edit::MergeWarningKind::Refused:
    case edit::MergeWarningKind::MaddConverted:
    case edit::MergeWarningKind::PhysicsCarried:
    case edit::MergeWarningKind::PhysicsLeft:
    case edit::MergeWarningKind::RigMismatch:
        return SceneMergeWindow::Tab::Summary;
    default:
        return SceneMergeWindow::Tab::Objects;
    }
}

} // namespace

// ---- Picks --------------------------------------------------------------------------

void SceneMergeWindow::Picks::Set(const ObjectRow& row) {
    rows = {row};
    primary = row;
}
void SceneMergeWindow::Picks::Toggle(const ObjectRow& row) {
    if (!rows.erase(row)) {
        rows.insert(row);
        primary = row;
    }
}
void SceneMergeWindow::Picks::Add(const ObjectRow& row) {
    rows.insert(row);
    primary = row;
}
void SceneMergeWindow::Picks::AddAll(const std::vector<ObjectRow>& run) {
    rows.insert(run.begin(), run.end());
}
void SceneMergeWindow::Picks::SetAll(const std::vector<ObjectRow>& run) {
    rows = std::set<ObjectRow>(run.begin(), run.end());
}

// ---- The window ---------------------------------------------------------------------

SceneMergeWindow::SceneMergeWindow(UiContext& ctx) : ctx_(ctx), preview_(ctx.app.Service()) {}

bool SceneMergeWindow::RenderOffscreen(f32 dt) {
    return preview_.Render(dt);
}

void SceneMergeWindow::Shutdown() {
    preview_.Clear();
}

void SceneMergeWindow::ShowForShot(Tab tab, i32 row, bool mesh) {
    tab_ = tab;
    forceTab_ = true;
    if (row >= 0) {
        if (tab == Tab::Animations)
            use_ = row;
        else if (tab == Tab::Visibility)
            cells_ = {Cell{static_cast<u32>(row), 0}};
        else
            picks_.Set(ObjectRow{mesh, static_cast<u32>(row)});
    }
}

void SceneMergeWindow::Touched(WorkshopState& ws) {
    (void)ws;
    ctx_.app.Edit().TouchMergeOptions();
}

void SceneMergeWindow::Refresh(const edit::EditSession& session, const WorkshopState& ws) {
    const WorkshopState::MergeOptions& options = ws.mergeOptions;
    if (cachedSession_ == session.Serial() && cachedGeneration_ == session.Generation() &&
        cachedRevision_ == options.revision)
        return;
    cachedSession_ = session.Serial();
    cachedGeneration_ = session.Generation();
    cachedRevision_ = options.revision;
    review_ = edit::ReviewMergePlan(session.Document(), session.ModelIndex(), options.donor, options.plan);
    grid_ = edit::ResolveVisibility(session.Document(), session.ModelIndex(), options.donor, options.plan);
    for (edit::VisRow& row : grid_.rows)
        if (row.key.mesh && row.name.empty())
            row.name = ui::MeshLabel(row.key.donor ? options.donor.document->models[options.donor.model]
                                                   : session.Document().models[session.ModelIndex()],
                                     row.key.index);
    // The meshes each donor node carries: a section's rigid node, else the
    // node most of its vertices ride.
    meshesOf_.clear();
    looseMeshes_.clear();
    if (!options.donor.ok())
        return;
    const wem::Model& their = options.donor.document->models[options.donor.model];
    meshesOf_.assign(their.nodes.size(), {});
    for (u32 m = 0; m < their.meshes.size(); ++m) {
        const std::vector<u32> owners = wem::VertexOwners(their.meshes[m]);
        std::vector<u32> votes(their.nodes.size(), 0);
        for (const u32 owner : owners)
            if (owner < votes.size())
                ++votes[owner];
        const auto most = std::max_element(votes.begin(), votes.end());
        if (most == votes.end() || *most == 0)
            looseMeshes_.push_back(m);
        else
            meshesOf_[static_cast<u32>(most - votes.begin())].push_back(m);
    }
}

void SceneMergeWindow::Build() {
    ViewerApp& app = ctx_.app;
    edit::EditSession* session = app.Edit().Session();
    WorkshopState& ws = app.Edit().Workshop();
    if (!session || !ws.mergeOptions.open || !ws.mergeOptions.donor.ok()) {
        wasOpen_ = false;
        return;
    }
    if (!wasOpen_) {
        // Fresh, unless a shot has just said what it shows.
        if (!forceTab_) {
            tab_ = Tab::Objects;
            picks_ = {};
            use_ = -1;
            cells_.clear();
            visRow_ = -1;
            reveal_ = false;
        }
        preview_.Reframe();
        resultKey_ = 0;
        wasOpen_ = true;
    }
    Refresh(*session, ws);

    const f32 dpi = ImGuiDpiScale();
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(viewport->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    ui::SetNextWindowSavedSize("mergeoptions", ImVec2(1100.0f * dpi, 700.0f * dpi), ImGuiCond_Appearing);
    char title[320];
    const wem::Model& ours = session->Document().models[session->ModelIndex()];
    (void)ours;
    i18n::Format(title, sizeof(title), "merge.options.title", ws.mergeOptions.donor.name.c_str(),
                 app.Documents().Active() ? app.Documents().Active()->title.c_str() : "");
    std::string label = title;
    label += "###mergeoptions";
    bool open = true;
    if (ui::BeginToolWindow(label.c_str(), &open, ImGuiWindowFlags_NoSavedSettings)) {
        ui::KeepWindowSize("mergeoptions");
        BuildHeader(*session, ws);
        if (ImGui::BeginTabBar("##mergetabs")) {
            const auto tab = [&](Tab which, const char* key, u32 count) {
                char text[96];
                if (count == ~0u)
                    std::snprintf(text, sizeof(text), "%s###%s", T(key), key);
                else
                    std::snprintf(text, sizeof(text), "%s (%u)###%s", T(key), count, key);
                const ImGuiTabItemFlags flags = forceTab_ && tab_ == which ? ImGuiTabItemFlags_SetSelected : 0;
                if (ImGui::BeginTabItem(text, nullptr, flags)) {
                    if (!forceTab_)
                        tab_ = which;
                    ImGui::EndTabItem();
                }
            };
            const edit::MergeReview& r = review_;
            tab(Tab::Objects, "merge.options.tab.objects", r.nodesAdded + r.nodesInto + r.meshes);
            tab(Tab::Animations, "merge.options.tab.animations", r.clipsNew + r.clipsInto);
            tab(Tab::Visibility, "merge.options.tab.visibility", r.overrides);
            tab(Tab::Summary, "merge.options.tab.summary", static_cast<u32>(review_.warnings.size()));
            ImGui::EndTabBar();
        }
        forceTab_ = false;

        const f32 footer = ImGui::GetFrameHeightWithSpacing() * 2.0f + ImGui::GetStyle().ItemSpacing.y;
        const ImVec2 room = ImGui::GetContentRegionAvail();
        const f32 height = std::max(room.y - footer, 120.0f * dpi);
        const f32 pane = std::clamp(room.x * 0.34f, 220.0f * dpi, 420.0f * dpi);
        if (ImGui::BeginChild("##body", ImVec2(room.x - pane - ImGui::GetStyle().ItemSpacing.x, height))) {
            switch (tab_) {
            case Tab::Objects:
                BuildObjects(*session, ws);
                break;
            case Tab::Animations:
                BuildAnimations(*session, ws);
                break;
            case Tab::Visibility:
                BuildVisibility(*session, ws);
                break;
            case Tab::Summary:
                BuildSummary(*session, ws);
                break;
            }
        }
        ImGui::EndChild();
        ImGui::SameLine();
        if (ImGui::BeginChild("##preview", ImVec2(0.0f, height), ImGuiChildFlags_Borders))
            BuildPreview(*session, ws, ImGui::GetContentRegionAvail());
        ImGui::EndChild();
        BuildFooter(*session, ws);
        // Enter merges and Esc cancels while the window has the keyboard and
        // nothing in it is being typed into.
        const bool keys = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) && !ImGui::IsAnyItemActive() &&
                          !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId);
        if (keys && hotkeys::Pressed(hotkeys::Hotkey::Apply) && !review_.refused)
            app.Edit().ApplyMergeOptions();
        else if (keys && hotkeys::Pressed(hotkeys::Hotkey::Cancel))
            app.Edit().CancelMergeOptions();
        // After the keys: the Esc that answers it is not the window's too.
        BuildNextDonor(ws);
    }
    ImGui::End();
    if (!open)
        app.Edit().CancelMergeOptions();
}

void SceneMergeWindow::BuildHeader(edit::EditSession& session, WorkshopState& ws) {
    edit::MergePlan& plan = ws.mergeOptions.plan;
    const f32 dpi = ImGuiDpiScale();
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(T("merge.options.bring"));
    ImGui::SameLine();
    static const char* const kIntents[] = {"merge.options.intent.everything", "merge.options.intent.animations",
                                           "merge.options.intent.parts"};
    ImGui::SetNextItemWidth(170.0f * dpi);
    if (ImGui::BeginCombo("##intent", T(kIntents[static_cast<u32>(plan.intent)]))) {
        for (u32 i = 0; i < 3; ++i)
            if (ImGui::Selectable(T(kIntents[i]), static_cast<u32>(plan.intent) == i) &&
                static_cast<u32>(plan.intent) != i) {
                const edit::MergePlan kept = plan;
                plan = edit::DefaultMergePlan(session.Document(), session.ModelIndex(), ws.mergeOptions.donor,
                                              static_cast<edit::MergeIntent>(i), &kept);
                Touched(ws);
            }
        ImGui::EndCombo();
    }
    Tip("merge.options.bring.tip");
    ImGui::SameLine();
    ImGui::TextUnformatted(T("merge.options.attach"));
    ImGui::SameLine();
    ImGui::SetNextItemWidth(220.0f * dpi);
    if (OurNodeCombo("##attach", session, plan.attachTo, false, "merge.options.attach.origin"))
        Touched(ws);
    Tip("merge.options.attach.tip");
    ImGui::SameLine();
    ImGui::TextUnformatted(T("merge.options.group"));
    ImGui::SameLine();
    char group[80];
    std::snprintf(group, sizeof(group), "%s", plan.group.c_str());
    ImGui::SetNextItemWidth(160.0f * dpi);
    if (ImGui::InputText("##group", group, sizeof(group))) {
        plan.group = group;
        Touched(ws);
    }
    Tip("merge.options.group.tip");
    ImGui::SameLine();
    if (ImGui::Checkbox(T("merge.match_units"), &plan.matchUnits))
        Touched(ws);
    Tip("merge.match_units.tip");
}

void SceneMergeWindow::BuildFooter(edit::EditSession& session, WorkshopState& ws) {
    ViewerApp& app = ctx_.app;
    const edit::MergeReview& r = review_;
    char line[320];
    i18n::Format(line, sizeof(line), "merge.options.counts", r.meshes, r.nodesAdded, r.nodesInto,
                 r.clipsNew, r.clipsInto, r.hiddenByPolicy, r.overrides);
    ImGui::Separator();
    ImGui::TextDisabled("%s", line);
    if (!r.warnings.empty()) {
        ImGui::SameLine();
        std::snprintf(line, sizeof(line), T("merge.options.warnings"), static_cast<u32>(r.warnings.size()));
        ImGui::TextColored(ui::CautionInk(),
                           "%s", line);
        if (ImGui::IsItemClicked())
            ShowForShot(Tab::Summary, -1);
    }
    const f32 dpi = ImGuiDpiScale();
    const f32 merge = ui::kDialogButtonWidth;
    const f32 cancel = ui::kDialogCancelWidth;
    const f32 defaults = ui::kDialogButtonWidth;
    const f32 spacing = ImGui::GetStyle().ItemSpacing.x;
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x - merge - cancel - defaults -
                         2.0f * spacing);
    if (ImGui::Button(T("merge.options.defaults"), ImVec2(defaults, 0.0f))) {
        edit::MergePlan& plan = ws.mergeOptions.plan;
        edit::MergePlan fresh = edit::DefaultMergePlan(session.Document(), session.ModelIndex(), ws.mergeOptions.donor,
                                                       plan.intent);
        // The marked preset is a default too.
        edit::ApplyClipPreset(session.Document(), session.ModelIndex(), ws.mergeOptions.donor, fresh, plan.clipPreset);
        fresh.matchUnits = plan.matchUnits;
        fresh.profile = plan.profile;
        fresh.transfer = plan.transfer;
        plan = std::move(fresh);
        Touched(ws);
    }
    Tip("merge.options.defaults.tip");
    ImGui::SameLine();
    if (ImGui::Button(T("merge.options.cancel"), ImVec2(cancel, 0.0f)))
        app.Edit().CancelMergeOptions();
    if (ImGui::IsItemHovered())
        ui::Tooltip(hotkeys::WithKeys(T("merge.options.cancel.tip"), hotkeys::Hotkey::Cancel).c_str());
    ImGui::SameLine();
    ImGui::BeginDisabled(r.refused);
    if (ImGui::Button(T("merge.options.merge"), ImVec2(merge, 0.0f)))
        app.Edit().ApplyMergeOptions();
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ui::Tooltip(r.refused ? T("merge.warn.refused")
                              : hotkeys::WithKeys(T("merge.options.merge.tip"), hotkeys::Hotkey::Apply).c_str());
}

void SceneMergeWindow::BuildNextDonor(WorkshopState& ws) {
    WorkshopState::MergeOptions& options = ws.mergeOptions;
    if (!options.nextDonor.ok())
        return;
    if (!ImGui::IsPopupOpen("###nextdonor"))
        ImGui::OpenPopup("###nextdonor");
    if (!ui::BeginModal(T("merge.next.take"), "###nextdonor"))
        return;
    char line[512];
    i18n::Format(line, sizeof(line), "merge.next.prompt", options.nextDonor.name.c_str(), options.donor.name.c_str());
    ui::WrappedText(line, 420.0f * ImGuiDpiScale());
    ImGui::Separator();
    const char* take = T("merge.next.take");
    const char* keep = T("merge.next.keep");
    const f32 width = std::max({f32{ui::kDialogButtonWidth}, ImGui::CalcTextSize(take).x + ui::Dp(24.0f),
                                ImGui::CalcTextSize(keep).x + ui::Dp(24.0f)});
    std::optional<bool> answer;
    if (ImGui::Button(take, ImVec2(width, 0.0f)))
        answer = true;
    ImGui::SameLine();
    if (ImGui::Button(keep, ImVec2(width, 0.0f)) || hotkeys::Pressed(hotkeys::Hotkey::Cancel))
        answer = false;
    if (answer)
        ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
    if (!answer)
        return;
    ctx_.app.Edit().AnswerNextMergeDonor(*answer);
    if (*answer)
        wasOpen_ = false; // Another donor's rows: the window starts over.
}

void SceneMergeWindow::GoTo(const edit::MergeWarning& warning) {
    tab_ = TabOf(warning);
    forceTab_ = true;
    reveal_ = true;
    // Nothing the tab is filtered by may hide the row.
    if (tab_ == Tab::Animations) {
        use_ = static_cast<i32>(warning.row);
        useFind_[0] = '\0';
    } else if (tab_ == Tab::Objects) {
        picks_.Set(ObjectRow{false, warning.row});
        anchor_ = picks_.primary;
        filter_ = {};
        changedOnly_ = false;
    } else if (warning.row < grid_.rows.size()) {
        cells_.clear();
        visRow_ = static_cast<i32>(warning.row);
        visFind_[0] = '\0';
        overridesOnly_ = false;
        (grid_.rows[warning.row].key.donor ? showDonor_ : showOurs_) = true;
    }
}

// ---- Summary (§9.6) -------------------------------------------------------------------

void SceneMergeWindow::BuildSummary(edit::EditSession& session, WorkshopState& ws) {
    (void)session;
    const edit::MergeReview& r = review_;
    const edit::MergePlan& plan = ws.mergeOptions.plan;
    const wem::Document& donor = *ws.mergeOptions.donor.document;
    char line[320];
    i18n::Format(line, sizeof(line), "merge.summary.nodes", r.nodesAdded, r.nodesInto,
                 r.nodesSkipped);
    ui::WrappedText(line);
    std::snprintf(line, sizeof(line), T("merge.summary.meshes"), r.meshes);
    ui::WrappedText(line);
    i18n::Format(line, sizeof(line), "merge.summary.clips", r.clipsNew, r.clipsInto, r.clipsSkipped,
                 r.loops);
    ui::WrappedText(line);
    for (u32 u = 0; u < plan.clips.size(); ++u) {
        const edit::MergeClipUse& use = plan.clips[u];
        if (use.becomes == edit::ClipBecomes::Skip || use.donorClip >= donor.clips.size())
            continue;
        ImGui::Bullet();
        ImGui::SameLine();
        ImGui::TextUnformatted(UseSentence(use, donor).c_str());
    }
    i18n::Format(line, sizeof(line), "merge.summary.visibility", r.hiddenByPolicy, r.overrides);
    ui::WrappedText(line);

    ImGui::SeparatorText(T("merge.summary.warnings"));
    if (r.warnings.empty()) {
        Note("merge.summary.none");
        return;
    }
    for (u32 w = 0; w < r.warnings.size(); ++w) {
        const edit::MergeWarning& warning = r.warnings[w];
        ImGui::PushID(static_cast<int>(w));
        const bool refusal = warning.kind == edit::MergeWarningKind::Refused ||
                             warning.kind == edit::MergeWarningKind::RigMismatch;
        ImGui::PushStyleColor(ImGuiCol_Text, refusal ? ui::ErrorInk() : ui::CautionInk());
        // A click goes to the row it is about; one about no row is only said.
        const bool leads = TabOf(warning) != Tab::Summary && warning.row != wem::kInvalidIndex;
        if (!leads)
            ui::WrappedText(Said(warning).c_str());
        else if (ImGui::Selectable(Said(warning).c_str()))
            GoTo(warning);
        ImGui::PopStyleColor();
        if (leads)
            Tip("merge.summary.go.tip");
        ImGui::PopID();
    }
}

// ---- The preview pane (§4, §9.7) ----------------------------------------------------

void SceneMergeWindow::BuildPreview(edit::EditSession& session, WorkshopState& ws, ImVec2 size) {
    ViewerApp& app = ctx_.app;
    const WorkshopState::MergeOptions& options = ws.mergeOptions;
    const wem::Document& donor = *options.donor.document;
    const u32 from = options.donor.model;

    // Donor ⇄ Result; the default follows the tab.
    const bool resultTab = tab_ == Tab::Animations || tab_ == Tab::Visibility;
    if (tab_ != lastPreviewTab_) {
        previewResult_ = resultTab;
        lastPreviewTab_ = tab_;
    }
    if (ImGui::RadioButton(T("merge.preview.donor"), !previewResult_))
        previewResult_ = false;
    Tip("merge.preview.donor.tip");
    ImGui::SameLine();
    if (ImGui::RadioButton(T("merge.preview.result"), previewResult_))
        previewResult_ = true;
    Tip("merge.preview.result.tip");
    if (preview_.playing ? ui::FlowButton("merge.preview.pause", ui::Icon::Pause)
                         : ui::FlowButton("merge.preview.play", ui::Icon::Play))
        preview_.playing = !preview_.playing;
    if (ui::FlowButton("merge.preview.reframe", ui::Icon::Extents))
        preview_.Reframe();
    Tip("merge.preview.reframe.tip");

    // What the row is about: donor meshes and a node, and a clip.
    std::vector<u32> meshes;
    u32 node = wem::kInvalidNode;
    u32 clip = wem::kInvalidIndex;
    i32 use = -1;
    if (tab_ == Tab::Objects && !picks_.rows.empty()) {
        for (const ObjectRow& row : picks_.rows) {
            if (row.mesh) {
                meshes.push_back(row.index);
            } else {
                if (row == picks_.primary)
                    node = row.index;
                if (row.index < meshesOf_.size())
                    meshes.insert(meshes.end(), meshesOf_[row.index].begin(), meshesOf_[row.index].end());
            }
        }
        if (node == wem::kInvalidNode && !picks_.primary.mesh)
            node = picks_.primary.index;
    }
    if (tab_ == Tab::Animations && use_ >= 0 && static_cast<u32>(use_) < options.plan.clips.size()) {
        use = use_;
        clip = options.plan.clips[static_cast<u32>(use_)].donorClip;
    }
    if (tab_ == Tab::Visibility && !cells_.empty()) {
        const Cell& cell = *cells_.begin();
        if (cell.row < grid_.rows.size() && cell.column < grid_.columns.size()) {
            const edit::VisRow& row = grid_.rows[cell.row];
            const edit::VisColumn& column = grid_.columns[cell.column];
            if (row.key.donor && row.key.mesh)
                meshes.push_back(row.key.index);
            else if (row.key.donor)
                node = row.key.index;
            if (column.isNew)
                use = static_cast<i32>(column.index);
            else
                clip = column.index; // Ours: only the Result plays it.
        }
    }

    MergePreview::Request request;
    request.documentScene = app.Documents().ActiveScene();
    request.provider = app.Documents().Active() ? app.Documents().Active()->provider : nullptr;
    request.profile = session.DrawnProfile();
    if (!previewResult_) {
        // The donor as it is, an emitter alone when the row is one.
        const bool emitter = node < donor.models[from].nodes.size() &&
                             edit::FamilyOf(donor.models[from].nodes.nodes[node].kind) == edit::NodeFamily::Particles;
        u64 key = reinterpret_cast<u64>(options.donor.document.get());
        if (emitter) {
            if (soloKey_ != key + node) {
                soloKey_ = key + node;
                solo_ = std::make_shared<const wem::Document>(SoloEmitter(donor, from, node));
            }
            request.document = solo_;
            request.key = soloKey_ * 2 + 1;
        } else {
            request.document = options.donor.document;
            request.key = key * 2;
        }
        request.model = from;
        request.meshes = meshes;
        request.node = node;
        // The donor plays its own clip; on the Visibility tab, ours is not its.
        if (tab_ == Tab::Visibility && use >= 0)
            clip = options.plan.clips[static_cast<u32>(use)].donorClip;
        else if (tab_ == Tab::Visibility)
            clip = wem::kInvalidIndex;
        if (clip == wem::kInvalidIndex && emitter)
            clip = ClipShowing(donor, from, node);
        request.clip = clip;
    } else {
        // The merge on a copy, the one use the row is about, once the plan has
        // stood still a moment.
        const u64 key = (static_cast<u64>(options.revision) << 32) ^ (static_cast<u64>(use + 1) << 1) ^
                        static_cast<u64>(session.Generation()) << 12;
        if (key != resultKey_) {
            if (resultWanted_ != key) {
                resultWanted_ = key;
                resultSince_ = Now();
            }
            if (Now() - resultSince_ >= kResultSettleSeconds) {
                auto merged = std::make_shared<wem::Document>(session.Document());
                const std::optional<u32> only = use >= 0 ? std::optional<u32>(static_cast<u32>(use)) : std::nullopt;
                resultOutcome_ = edit::ApplyMergePlanTo(*merged, session.ModelIndex(), options.donor, options.plan, only);
                result_ = std::move(merged);
                resultKey_ = key;
            }
        }
        if (result_ && resultOutcome_.ok) {
            request.document = result_;
            request.key = resultKey_ | 1ull << 63;
            request.model = session.ModelIndex();
            for (const u32 mesh : meshes)
                if (mesh < resultOutcome_.parts.meshOf.size() && resultOutcome_.parts.meshOf[mesh] != wem::kInvalidIndex)
                    request.meshes.push_back(resultOutcome_.parts.meshOf[mesh]);
            if (node < resultOutcome_.parts.nodeOf.size())
                request.node = resultOutcome_.parts.nodeOf[node];
            if (use >= 0 && static_cast<u32>(use) < resultOutcome_.landed.size())
                request.clip = resultOutcome_.landed[static_cast<u32>(use)];
            else if (tab_ == Tab::Visibility)
                request.clip = clip;
        }
    }

    const f32 side = std::max(std::min(size.x, size.y - ImGui::GetFrameHeightWithSpacing() * 2.0f), 64.0f);
    const gfx::TextureHandle image =
        request.document ? preview_.Want(std::move(request), static_cast<int>(side)) : gfx::TextureHandle::Invalid;
    const ImVec2 at = ImGui::GetCursorScreenPos();
    ImGui::InvisibleButton("##view", ImVec2(side, side), ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    if (image != gfx::TextureHandle::Invalid)
        dl->AddImage(static_cast<ImTextureID>(static_cast<u64>(image)), at, ImVec2(at.x + side, at.y + side));
    else
        dl->AddRectFilled(at, ImVec2(at.x + side, at.y + side), ImGui::GetColorU32(ImGuiCol_FrameBg));
    if (ImGui::IsItemHovered()) {
        const ImGuiIO& io = ImGui::GetIO();
        if (io.MouseWheel != 0.0f)
            preview_.Zoom(ui::ZoomWheel());
        if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
            preview_.Reframe();
    }
    if (ImGui::IsItemActive() &&
        (ImGui::IsMouseDragging(ImGuiMouseButton_Right) || ImGui::IsMouseDragging(ImGuiMouseButton_Left))) {
        const ImVec2 delta = ImGui::GetIO().MouseDelta;
        preview_.Orbit(delta.x, delta.y);
    }
    // The caption: what is marked.
    std::string caption;
    if (previewResult_ && !resultOutcome_.ok && result_)
        caption = T("merge.preview.waiting");
    else if (node < donor.models[from].nodes.size())
        caption = donor.models[from].nodes.nodes[node].name;
    else if (!meshes.empty() && meshes.front() < donor.models[from].meshes.size())
        caption = ui::MeshLabel(donor.models[from], meshes.front());
    else if (use >= 0 && previewResult_)
        caption = options.plan.clips[static_cast<u32>(use)].becomes == edit::ClipBecomes::Into
                      ? options.plan.clips[static_cast<u32>(use)].into
                      : options.plan.clips[static_cast<u32>(use)].name;
    else if (clip < donor.clips.size() && !previewResult_)
        caption = donor.clips[clip].name;
    else
        caption = T("merge.preview.nothing");
    ImGui::TextDisabled("%s", caption.c_str());
}

} // namespace whiteout::flakes
