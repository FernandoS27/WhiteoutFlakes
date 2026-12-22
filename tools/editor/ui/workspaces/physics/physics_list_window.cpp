#include "ui/workspaces/physics/physics_list_window.h"

#include "app/viewer_app.h"
#include "documents/document_manager.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/list_click.h"
#include "edit/physics_edits.h"
#include "edit/physics_tune.h"
#include "imgui_palette.h"
#include "imgui_ribbon.h"
#include "imgui_saved_sizes.h"
#include "imgui_window_chrome.h"
#include "localization.h"
#include "ui/form_kit.h"
#include "ui/ui_context.h"
#include "ui/ui_metrics.h"
#include "ui/workspaces/physics/physics_create_tool.h"
#include "ui/workspaces/physics/physics_overlay.h"

#include <whiteout/models/wem/physics/materials.h>

#include <imgui.h>
#include <imgui_stdlib.h>

#include <algorithm>
#include <cstdio>
#include <string>

namespace whiteout::flakes {

namespace {

namespace wem = ::whiteout::models::wem;
using Kind = edit::PhysicsPick::Kind;
using Row = edit::PhysicsListRow;

using form_kit::T;
using form_kit::Id;

const char* ViewKey(edit::PhysicsListView view) {
    switch (view) {
    case edit::PhysicsListView::Bones:
        return "physics.list.view.bones";
    case edit::PhysicsListView::Flat:
        return "physics.list.view.flat";
    default:
        return "physics.list.view.ragdoll";
    }
}

} // namespace

PhysicsListWindow::PhysicsListWindow(UiContext& ctx, PhysicsOverlay& overlay) : ctx_(ctx), overlay_(overlay) {}

void PhysicsListWindow::Open() {
    const edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return;
    open_ = true;
    focusSearch_ = true;
    session_ = session;
    numbering_ = session->Numbering();
    staged_ = session->PhysicsPicks();
    anchor_ = staged_.Primary() ? *staged_.Primary() : edit::PhysicsPick{};
}

edit::PhysicsSelection& PhysicsListWindow::Picks(edit::EditSession& session) {
    return session.PhysicsView().listLive ? session.PhysicsPicks() : staged_;
}

void PhysicsListWindow::Build() {
    if (!open_)
        return;
    ViewerApp& app = ctx_.app;
    const DocumentState& state = app.Documents().ActiveState();
    edit::EditSession* session = app.Edit().Session();
    if (state.mode != ViewerMode::Edit || state.workspace != Workspace::Physics || !session || session != session_ ||
        session->ModelIndex() >= session->Document().models.size()) {
        open_ = false;
        return;
    }
    // A renumbering behind the window moves bone picks: start over from the
    // view's, which the session renumbered with the nodes.
    if (session->Numbering() != numbering_) {
        numbering_ = session->Numbering();
        staged_ = session->PhysicsPicks();
    }
    const wem::Model& model = session->Document().models[session->ModelIndex()];
    edit::PhysicsViewOptions& view = session->PhysicsView();

    const ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(vp->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    ui::SetNextWindowSavedSize("physicslist", ImVec2(ui::kPhysicsListWidth, ui::kPhysicsListHeight),
                               ImGuiCond_Appearing);
    // "###" keeps the window's identity when the language changes its title.
    const std::string title = std::string(T("edit.list.title")) + "###physicslist";
    if (!ui::BeginToolWindow(title.c_str(), &open_, ImGuiWindowFlags_NoSavedSettings)) {
        ImGui::End();
        return;
    }
    ui::KeepWindowSize("physicslist");

    // The search takes the keyboard on opening, as the bone picker's does.
    if (focusSearch_) {
        ImGui::SetKeyboardFocusHere();
        focusSearch_ = false;
    }
    const f32 combo = ImGui::CalcTextSize(T("physics.list.view.ragdoll")).x + ImGui::GetFrameHeight() * 2.0f;
    ImGui::SetNextItemWidth(std::max(ImGui::GetContentRegionAvail().x - combo - ImGui::GetStyle().ItemSpacing.x, 80.0f));
    const bool enter = ImGui::InputTextWithHint("##search", T("physics.list.search"), &search_,
                                                ImGuiInputTextFlags_EnterReturnsTrue);
    ImGui::SameLine();
    ImGui::SetNextItemWidth(combo);
    if (ImGui::BeginCombo("##view", T(ViewKey(view.listView)))) {
        for (u32 k = 0; k < static_cast<u32>(edit::PhysicsListView::Count); ++k) {
            const auto option = static_cast<edit::PhysicsListView>(k);
            if (ImGui::Selectable(Id(ViewKey(option)).c_str(), option == view.listView))
                view.listView = option;
        }
        ImGui::EndCombo();
    }
    ImGui::Checkbox(Id("physics.list.show_bodies").c_str(), &view.listBodies);
    ImGui::SameLine();
    ImGui::Checkbox(Id("physics.list.show_joints").c_str(), &view.listJoints);
    ImGui::SameLine();
    ImGui::Checkbox(Id("physics.list.show_bones").c_str(), &view.listBones);
    ImGui::SameLine();
    ImGui::Checkbox(Id("physics.list.selected_only").c_str(), &selectedOnly_);
    ImGui::SameLine();
    ImGui::Checkbox(Id("physics.list.problems_only").c_str(), &problemsOnly_);
    ImGui::SameLine();
    ImGui::Checkbox(Id("physics.list.live").c_str(), &view.listLive);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("%s", T("physics.list.live.tip"));

    edit::PhysicsListFilter filter;
    filter.search = search_;
    filter.plain = &i18n::Unshape;
    filter.bodies = view.listBodies;
    filter.joints = view.listJoints;
    filter.bones = view.listBones;
    filter.selectedOnly = selectedOnly_;
    filter.problemsOnly = problemsOnly_;
    filter.format = &i18n::FormatArgs;
    problemPicks_ = edit::ProblemPicks(PhysicsProblemsOf(*session, ctx_.app.Edit().SimulateRecording()));
    const std::vector<Row> rows =
        edit::BuildPhysicsRows(model, view.listView, filter, session->PhysicsPicks(), &i18n::tr, problemPicks_,
                               wem::GameOf(session->Document().defaultProfile));
    // Enter in the search picks every row it kept.
    if (enter) {
        std::vector<edit::PhysicsPick> kept;
        for (const Row& row : rows)
            if (row.kind != Row::Kind::Heading && row.pick)
                kept.push_back(*row.pick);
        Picks(*session).SetAll(kept);
    }

    const f32 footer = ImGui::GetFrameHeightWithSpacing() + ImGui::GetStyle().ItemSpacing.y;
    clicked_.reset();
    doubleClicked_ = false;
    rowPicks_.clear();
    jointPicks_.clear();
    constexpr ImGuiTableFlags kTable = ImGuiTableFlags_ScrollY | ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersOuter |
                                       ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_Resizable |
                                       ImGuiTableFlags_SizingStretchProp;
    if (ImGui::BeginTable("##rows", 6, kTable, ImVec2(0.0f, -footer))) {
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableSetupColumn(T("physics.list.col.name"), ImGuiTableColumnFlags_WidthStretch, 2.2f);
        ImGui::TableSetupColumn(T("physics.list.col.joint"), ImGuiTableColumnFlags_WidthStretch, 1.6f);
        ImGui::TableSetupColumn(T("physics.list.col.shape"), ImGuiTableColumnFlags_WidthStretch, 1.0f);
        ImGui::TableSetupColumn(T("physics.list.col.state"), ImGuiTableColumnFlags_WidthStretch, 1.0f);
        ImGui::TableSetupColumn(T("physics.list.col.mass"), ImGuiTableColumnFlags_WidthStretch, 0.7f);
        ImGui::TableSetupColumn("##lock", ImGuiTableColumnFlags_WidthFixed, ImGui::GetTextLineHeight());
        ImGui::TableHeadersRow();
        BuildRows(*session, rows);
        ImGui::EndTable();
    }
    BuildMenu(*session);

    if (clicked_) {
        const ImGuiIO& io = ImGui::GetIO();
        edit::PhysicsSelection& picks = Picks(*session);
        anchor_ = edit::ListClick(picks, anchor_, clicked_->pick, io.KeyCtrl, io.KeyShift,
                                  clicked_->joint ? jointPicks_ : rowPicks_);
        // A double-click takes that row alone, into the view, and frames it.
        if (doubleClicked_) {
            session->PhysicsPicks().Set(clicked_->pick);
            overlay_.FrameSelection();
            open_ = false;
        }
    }

    ImGui::Spacing();
    if (view.listLive) {
        if (ImGui::Button(Id("app.close").c_str(), ImVec2(ui::kDialogButtonWidth, 0.0f)))
            open_ = false;
    } else {
        if (ImGui::Button(Id("edit.list.select").c_str(), ImVec2(ui::kDialogButtonWidth, 0.0f))) {
            session->PhysicsPicks() = staged_;
            open_ = false;
        }
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("%s", T("edit.list.select.tip"));
        ImGui::SameLine();
        if (ImGui::Button(Id("app.cancel").c_str(), ImVec2(ui::kDialogCancelWidth, 0.0f)))
            open_ = false;
    }
    if (ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) && !ImGui::IsPopupOpen("##physicsrow") &&
        ImGui::IsKeyPressed(ImGuiKey_Escape))
        open_ = false;
    ImGui::End();
}

void PhysicsListWindow::BuildRows(edit::EditSession& session, const std::vector<Row>& rows) {
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    const edit::PhysicsSelection& picks = Picks(session);
    // The theme's selected-row grey is a shade off the list behind it: the
    // accent the hover wears, at half strength, as the Nodes list does.
    ImVec4 picked = ImGui::GetStyleColorVec4(ImGuiCol_HeaderActive);
    picked.w = 0.45f;
    ImGui::PushStyleColor(ImGuiCol_Header, picked);
    const f32 indent = ImGui::GetFontSize() * 0.8f;
    // Out of the header's scope, which pushes each column's index: row 5's
    // lock would be the lock column's header.
    ImGui::PushID("rows");
    for (usize i = 0; i < rows.size(); ++i) {
        const Row& row = rows[i];
        ImGui::TableNextRow();
        ImGui::TableSetColumnIndex(0);
        ImGui::PushID(static_cast<int>(i));
        if (row.kind == Row::Kind::Heading) {
            const std::string label = row.detail.empty() ? row.name : row.name + "    " + row.detail;
            ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
            const bool chosen = row.pick && picks.Contains(*row.pick);
            if (ImGui::Selectable(label.c_str(), chosen, ImGuiSelectableFlags_SpanAllColumns) && row.pick)
                clicked_ = Click{*row.pick, false};
            ImGui::PopStyleColor();
            ImGui::PopID();
            continue;
        }
        const edit::PhysicsPick target = *row.pick;
        rowPicks_.push_back(target);
        // A row a problem names, in the warning ink (§6.4, §15).
        const bool trouble = std::find(problemPicks_.begin(), problemPicks_.end(), target) != problemPicks_.end();
        if (trouble)
            ImGui::PushStyleColor(ImGuiCol_Text, ui::ChromeInk(IM_COL32(235, 110, 90, 255)));
        if (row.jointPick)
            jointPicks_.push_back(*row.jointPick);
        // The row's own target, the whole width, under the joint column's.
        const f32 depth = indent * static_cast<f32>(row.depth);
        if (depth > 0.0f)
            ImGui::Indent(depth);
        ImGui::Selectable(row.name.c_str(), picks.Contains(target),
                          ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowOverlap);
        const auto clicks = [&](const edit::PhysicsPick& pick, bool joint) {
            if (ImGui::IsItemHovered())
                overlay_.SetListHover(pick);
            if (ImGui::IsItemClicked(ImGuiMouseButton_Left)) {
                clicked_ = Click{pick, joint};
                doubleClicked_ = ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left);
            }
            if (ImGui::IsItemClicked(ImGuiMouseButton_Right)) {
                // The staged rows when this is one of them, else this row alone.
                menuTargets_ = Picks(session).Contains(pick) ? Picks(session).items
                                                             : std::vector<edit::PhysicsPick>{pick};
                openMenu_ = true;
            }
        };
        clicks(target, false);
        if (depth > 0.0f)
            ImGui::Unindent(depth);
        if (ImGui::TableSetColumnIndex(1) && row.jointPick) {
            ImGui::Selectable((row.joint + "##joint").c_str(), picks.Contains(*row.jointPick));
            clicks(*row.jointPick, true);
        }
        if (ImGui::TableSetColumnIndex(2))
            ImGui::TextUnformatted(row.shape.c_str());
        if (ImGui::TableSetColumnIndex(3))
            ImGui::TextUnformatted(row.state.c_str());
        if (ImGui::TableSetColumnIndex(4) && row.weighed)
            ImGui::TextUnformatted(edit::MassWords(row.mass).c_str());
        // The lock, drawn where it is set and toggled by a click, as the
        // Nodes list's eye and padlock are.
        if (ImGui::TableSetColumnIndex(5) && row.lockable) {
            const f32 side = ImGui::GetTextLineHeight();
            const ImVec2 at = ImGui::GetCursorScreenPos();
            const bool toggle = ImGui::InvisibleButton("##lock", ImVec2(side, side));
            const bool hovered = ImGui::IsItemHovered();
            if (row.locked || hovered)
                ui::DrawIcon(ImGui::GetWindowDrawList(), ui::Icon::Padlock, ImVec2(at.x + side * 0.5f, at.y + side * 0.5f),
                             ui::IconSmall(), ImGui::GetColorU32(ImGuiCol_Text, row.locked ? 0.85f : 0.35f));
            if (hovered)
                ImGui::SetTooltip("%s", T(row.locked ? "physics.list.unlock.tip" : "physics.list.lock.tip"));
            if (toggle) {
                const edit::PhysicsPick& owner = row.kind == Row::Kind::Joint ? *row.jointPick : target;
                const u32 ids[] = {owner.id};
                session.Commit(edit::SetLocked(session.Document(), session.ModelIndex(), ids, !row.locked));
            }
        }
        if (trouble)
            ImGui::PopStyleColor();
        ImGui::PopID();
    }
    ImGui::PopID();
    ImGui::PopStyleColor();
}

void PhysicsListWindow::BuildMenu(edit::EditSession& session) {
    // Opened here, out of the table's id scope, where it is begun.
    if (openMenu_)
        ImGui::OpenPopup("##physicsrow");
    openMenu_ = false;
    if (!ImGui::BeginPopup("##physicsrow"))
        return;
    wem::Document& document = session.Document();
    const u32 m = session.ModelIndex();
    const wem::Model& model = document.models[m];
    edit::PhysicsSelection targets;
    targets.SetAll(menuTargets_);
    const std::vector<u32> joints = edit::Resolve(model, targets, edit::PhysicsNeed::Joints).ids;
    const std::vector<u32> bodies = edit::Resolve(model, targets, edit::PhysicsNeed::Bodies).ids;
    const std::vector<u32> records = edit::Resolve(model, targets, edit::PhysicsNeed::Records).ids;

    if (ImGui::MenuItem(Id("physics.menu.select_chain").c_str())) {
        std::vector<edit::PhysicsPick> chain;
        for (const edit::PhysicsPick& pick : targets.items)
            for (const edit::PhysicsPick& link : edit::ChainOf(model, pick))
                if (std::find(chain.begin(), chain.end(), link) == chain.end())
                    chain.push_back(link);
        Picks(session).SetAll(chain);
    }
    if (ImGui::MenuItem(Id("physics.menu.frame").c_str()))
        overlay_.FramePicks(targets);
    if (!joints.empty() && ImGui::BeginMenu(Id("physics.menu.kind").c_str())) {
        // The kinds the profile carries, as the inspector's Kind row lists them.
        const edit::PhysicsOffers offers = edit::OffersFor(session.Profile());
        for (u32 k = 0; k < static_cast<u32>(wem::JointKind::Count); ++k) {
            const auto kind = static_cast<wem::JointKind>(k);
            if (offers.Joint(kind) && ImGui::MenuItem(Id(edit::JointKindKey(kind)).c_str()))
                session.Commit(edit::RetypeJoints(document, m, joints, kind));
        }
        ImGui::EndMenu();
    }
    if (!bodies.empty() && ImGui::BeginMenu(Id("physics.menu.state").c_str())) {
        for (const auto state : {edit::BodyState::Dynamic, edit::BodyState::Follows, edit::BodyState::Static,
                                 edit::BodyState::Inherit}) {
            if (ImGui::MenuItem(Id(edit::BodyStateKey(state)).c_str()))
                session.Commit(edit::SetBodiesState(document, m, bodies, state));
        }
        ImGui::EndMenu();
    }
    if (!bodies.empty() && ImGui::BeginMenu(Id("physics.menu.material").c_str())) {
        for (const wem::PhysicsMaterialPreset& preset : wem::Sc2PhysicsMaterials()) {
            if (ImGui::MenuItem(Id(edit::MaterialKey(preset.id).c_str()).c_str()))
                session.Commit(edit::SetBodiesMaterial(document, m, bodies, preset.id));
        }
        ImGui::EndMenu();
    }
    ImGui::Separator();
    // Lock them all unless every one is locked; then unlock them.
    const bool allLocked = edit::AllLocked(model.physics, records);
    if (ImGui::MenuItem(Id(allLocked ? "physics.menu.unlock" : "physics.menu.lock").c_str()))
        session.Commit(edit::SetLocked(document, m, records, !allLocked));
    if (ImGui::MenuItem(Id("physics.menu.mirror").c_str())) {
        // Warcraft III's +Y is the figure's left: a character mirrors across XZ.
        std::vector<u32> made;
        session.Commit(edit::MirrorRecords(document, m, records, wem::skinning::MirrorAxis::Y, &made));
    }
    if (ImGui::MenuItem(Id("physics.menu.delete").c_str()) &&
        session.Commit(edit::RemoveRecords(document, m, records))) {
        for (const edit::PhysicsPick& pick : targets.items) {
            staged_.Remove(pick);
            session.PhysicsPicks().Remove(pick);
        }
    }
    ImGui::EndPopup();
}

} // namespace whiteout::flakes
