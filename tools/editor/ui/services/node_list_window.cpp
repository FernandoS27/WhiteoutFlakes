#include "ui/services/node_list_window.h"

#include "app/viewer_app.h"
#include "documents/document_manager.h"
#include "edit/edit_document.h"
#include "edit/event_objects.h"
#include "edit/node_commands.h"
#include "edit/node_shapes.h"
#include "edit/node_view.h"
#include "edit/profile_edits.h"
#include "edit/profile_mask.h"
#include "edit/sc2_events.h"
#include "imgui_ribbon.h"
#include "imgui_saved_sizes.h"
#include "imgui_window_chrome.h"
#include "localization.h"
#include "ui/node_filter_bar.h"
#include "ui/node_glyphs.h"
#include "ui/select_glyphs.h"
#include "ui/services/node_overlay.h"
#include "ui/ui_context.h"
#include "ui/ui_metrics.h"

#include <imgui.h>

#include <algorithm>
#include <cstdio>
#include <string>
#include <variant>

namespace whiteout::flakes {

namespace wem = ::whiteout::models::wem;

namespace {

/// The bits that bring a node into what the view draws: the edited profile's,
/// and the drawn one's, which is the bit the view reads.
wem::ProfileMask ViewBits(const edit::EditSession& session) {
    return edit::ProfileMaskBits(session.Document(), session.Profile()) | wem::ProfileBit(session.DrawnProfile());
}

/// A camera's target as a row: the camera's index with a bit no node index
/// reaches, so the rows and the picks keep the one type a click runs over.
constexpr u32 kTargetRow = 1u << 30;

u32 TargetRow(u32 camera) {
    return camera | kTargetRow;
}

bool IsTargetRow(u32 row) {
    return row != wem::kInvalidNode && (row & kTargetRow) != 0;
}

/// The node a row is of: itself, or the camera whose target it is.
u32 RowNode(u32 row) {
    return IsTargetRow(row) ? row & ~kTargetRow : row;
}

/// Whether @p node is a camera the drawn profile aims at a target it lists.
bool ListsTarget(const edit::EditSession& session, const wem::NodeTree& tree, u32 node) {
    return node < tree.size() && tree.nodes[node].kind == wem::NodeKind::Camera &&
           std::holds_alternative<wem::CameraPayload>(tree.nodes[node].payload) &&
           edit::CameraConventionOf(session.DrawnProfile()).aimsAtTarget;
}

/// The session's selection as rows: a camera picked by its target is its
/// target's row, and picked by both, both rows.
edit::NodeSelection RowsOf(const edit::EditSession& session) {
    const wem::NodeTree& tree = *session.Nodes();
    const edit::NodeSelection& selection = session.Selection();
    const edit::CameraPart part = session.View().cameraPart;
    const auto rowOf = [&](u32 node) {
        return part == edit::CameraPart::Target && ListsTarget(session, tree, node) ? TargetRow(node) : node;
    };
    edit::NodeSelection rows;
    for (const u32 node : selection.Nodes()) {
        rows.Add(rowOf(node));
        if (part == edit::CameraPart::Both && ListsTarget(session, tree, node))
            rows.Add(TargetRow(node));
    }
    // The primary last, so it is the primary again.
    if (const u32 primary = selection.Primary(); primary != wem::kInvalidNode)
        rows.Add(rowOf(primary));
    return rows;
}

} // namespace

NodeListWindow::NodeListWindow(UiContext& ctx, NodeOverlay& overlay) : ctx_(ctx), overlay_(overlay) {}

void NodeListWindow::Open() {
    const edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session || !session->Nodes())
        return;
    open_ = true;
    session_ = session;
    numbering_ = session->Numbering();
    picks_ = RowsOf(*session);
    anchor_ = picks_.Primary();
    revealPrimary_ = true;
    focusFilter_ = true;
    openMatches_ = filter_.Active();
}

void NodeListWindow::Build() {
    if (!open_)
        return;
    ViewerApp& app = ctx_.app;
    const DocumentState& state = app.Documents().ActiveState();
    edit::EditSession* session = app.Edit().Session();
    const wem::NodeTree* tree = session ? session->Nodes() : nullptr;
    // Animations shares the node selection, and the Selection group's List is
    // there too (EDIT_MODE_ANIMATIONS_DESIGN.md §2.3).
    const bool listed = state.workspace == Workspace::Nodes || state.workspace == Workspace::Animations;
    if (state.mode != ViewerMode::Edit || !listed || !tree || session != session_) {
        open_ = false;
        return;
    }
    // A Delete, a reordering link or the undo of either behind the window moves
    // nodes to other indices, and the picks are indices: they start over from
    // the scene's selection, which the session renumbered with the nodes.
    if (session->Numbering() != numbering_) {
        numbering_ = session->Numbering();
        picks_ = RowsOf(*session);
        anchor_ = picks_.Primary();
    }
    // Undoing a Create drops the last node without renumbering the rest, and
    // a target goes with a camera that no longer aims at one.
    for (const u32 row : std::vector<u32>(picks_.Nodes()))
        if (RowNode(row) >= tree->size() || (IsTargetRow(row) && !ListsTarget(*session, *tree, RowNode(row))))
            picks_.Remove(row);

    // What the drawn profile holds: a node outside it is no pick, and listed
    // only on request; one standing in for nodes under it is its helper.
    const u32 count = tree->size();
    listed_.assign(count, 1);
    kinds_.resize(count);
    // An event is found by what it plays as well as by its name.
    plays_.assign(count, {});
    alsoNamed_.assign(count, 0);
    targetNames_.assign(count, {});
    targetOnly_.assign(count, 0);
    u32 outside = 0;
    for (u32 n = 0; n < count; ++n) {
        const wem::NodePresence presence = session->PresenceOf(n);
        kinds_[n] = edit::ShownKind(tree->nodes[n], presence == wem::NodePresence::Placement);
        if (kinds_[n] == wem::NodeKind::Event) {
            plays_[n] = wem::IsStarCraft(session->DrawnProfile()) ? edit::Sc2EventBrief(tree->nodes[n])
                                                                 : edit::EventBrief(tree->nodes[n]);
            alsoNamed_[n] = !filter_.text.empty() && !plays_[n].empty() &&
                            edit::FindName(plays_[n], filter_.text) != std::string_view::npos;
        }
        // A camera is found by its target's name too, which then lists it.
        if (presence != wem::NodePresence::Absent && ListsTarget(*session, *tree, n)) {
            const std::string_view own = edit::RowName(tree->nodes[n]);
            targetNames_[n] = std::string(own) + "." + i18n::tr("edit.panel.target");
            targetOnly_[n] = !filter_.text.empty() &&
                             edit::FindName(targetNames_[n], filter_.text) != std::string_view::npos &&
                             edit::FindName(own, filter_.text) == std::string_view::npos;
            alsoNamed_[n] = alsoNamed_[n] || targetOnly_[n];
        }
        if (presence != wem::NodePresence::Absent)
            continue;
        ++outside;
        listed_[n] = showOutside_ ? 1 : 0;
        picks_.Remove(n);
        picks_.Remove(TargetRow(n));
    }
    const edit::NodeFilterInput input{listed_, kinds_, alsoNamed_};

    const ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(vp->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    ui::SetNextWindowSavedSize("nodelist", ImVec2(ui::kNodeListWidth, ui::kNodeListHeight), ImGuiCond_Appearing);
    // "###" keeps the window's identity when the language changes its title.
    const std::string title = std::string(i18n::tr("edit.list.title")) + "###nodelist";
    if (!ui::BeginToolWindow(title.c_str(), &open_, ImGuiWindowFlags_NoSavedSettings)) {
        ImGui::End();
        return;
    }
    ui::KeepWindowSize("nodelist");

    if (ui::NodeFilterBar("##filter", filter_, edit::FamilyCounts(*tree, input), focusFilter_))
        openMatches_ = true;
    focusFilter_ = false;
    filtered_ = edit::FilterNodeTree(*tree, filter_, input);

    // What the filter found, picked at once: every match the view holds.
    // A camera the filter found by its target's name alone is that target.
    std::vector<u32> matches;
    for (u32 n = 0; n < count; ++n)
        if (filtered_[n] == edit::FilterRow::Match && session->PresenceOf(n) != wem::NodePresence::Absent)
            matches.push_back(targetOnly_[n] ? TargetRow(n) : n);
    // The selection's own glyphs (select_glyphs.h), in the list's words.
    if (ui::SelectButton(ui::SelectVerb::All, {.label = i18n::tr("edit.list.pick_shown"),
                                               .tipKey = "edit.list.pick_shown.tip",
                                               .keys = hotkeys::Hotkey::Count,
                                               .enabled = !matches.empty(),
                                               .compact = true})) {
        picks_.AddAll(matches);
        anchor_ = picks_.Primary();
    }
    ImGui::SameLine();
    if (ui::SelectButton(ui::SelectVerb::None, {.label = i18n::tr("edit.list.pick_none"),
                                                .keys = hotkeys::Hotkey::Count,
                                                .enabled = !picks_.Empty(),
                                                .compact = true})) {
        picks_.Clear();
        anchor_ = wem::kInvalidNode;
    }
    ImGui::SameLine();
    char line[96];
    std::snprintf(line, sizeof(line), i18n::tr("edit.list.counts"), static_cast<unsigned>(picks_.Nodes().size()),
                  static_cast<unsigned>(matches.size()));
    ImGui::TextDisabled("%s", line);
    if (outside != 0) {
        char label[128];
        std::snprintf(label, sizeof(label), i18n::tr("edit.list.outside"), static_cast<unsigned>(outside));
        ImGui::Checkbox(label, &showOutside_);
        if (ImGui::IsItemHovered()) {
            char tip[256];
            std::snprintf(tip, sizeof(tip), i18n::tr("edit.list.outside.tip"),
                          i18n::tr(edit::ProfileNameKey(session->Profile())));
            ImGui::SetTooltip("%s", tip);
        }
    }

    // The tree takes what the button row below it leaves.
    const f32 footer = ImGui::GetFrameHeightWithSpacing() + ImGui::GetStyle().ItemSpacing.y;
    rows_.clear();
    clicked_ = wem::kInvalidNode;
    // The theme's selected-row grey is a shade off the list behind it, which is
    // fine for one choice in a combo and not for a dozen picks to count: the
    // accent the hover already wears, at half strength.
    ImVec4 picked = ImGui::GetStyleColorVec4(ImGuiCol_HeaderActive);
    picked.w = 0.45f;
    ImGui::PushStyleColor(ImGuiCol_Header, picked);
    // A Warcraft III skeleton runs fifteen levels deep, and at the default
    // indent its hands start past the window's edge: a tighter step, and a
    // horizontal scroll for what still does not fit.
    ImGui::PushStyleVar(ImGuiStyleVar_IndentSpacing, ImGui::GetFontSize() * 0.8f);
    if (ImGui::BeginChild("##nodes", ImVec2(0.0f, -footer), ImGuiChildFlags_Borders,
                          ImGuiWindowFlags_HorizontalScrollbar)) {
        for (const u32 root : tree->roots())
            BuildRow(*tree, root);
        if (std::none_of(filtered_.begin(), filtered_.end(),
                         [](edit::FilterRow row) { return row != edit::FilterRow::Hidden; }))
            ImGui::TextDisabled("%s", i18n::tr("edit.list.none_found"));
    }
    ImGui::EndChild();
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();
    revealPrimary_ = false;
    openMatches_ = false;
    if (clicked_ != wem::kInvalidNode) {
        const ImGuiIO& io = ImGui::GetIO();
        anchor_ = edit::ListClick(picks_, anchor_, clicked_, io.KeyCtrl, io.KeyShift, rows_);
    }

    ImGui::Spacing();
    if (ImGui::Button(i18n::tr("edit.list.select"), ImVec2(ui::kDialogButtonWidth, 0.0f))) {
        edit::NodeSelection& selection = session->Selection();
        // One part for the whole selection, as the view keeps it: a target
        // picked without its camera picks the cameras by their targets, and
        // one picked with it, by both.
        std::vector<u32> nodes;
        bool alone = false;
        bool with = false;
        for (const u32 row : picks_.Nodes()) {
            nodes.push_back(RowNode(row));
            if (IsTargetRow(row))
                (picks_.Contains(RowNode(row)) ? with : alone) = true;
        }
        selection.SetAll(nodes);
        // The row clicked last is where the gizmo lands, as a click in the
        // viewport would have put it.
        if (picks_.Primary() != wem::kInvalidNode)
            selection.Add(RowNode(picks_.Primary()));
        overlay_.PickCameraPart(*session, with    ? edit::CameraPart::Both
                                          : alone ? edit::CameraPart::Target
                                                  : edit::CameraPart::Body);
        open_ = false;
    }
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("%s", i18n::tr("edit.list.select.tip"));
    ImGui::SameLine();
    if (ImGui::Button(i18n::tr("app.cancel"), ImVec2(ui::kDialogCancelWidth, 0.0f)))
        open_ = false;
    ImGui::End();
}

void NodeListWindow::BuildRow(const wem::NodeTree& tree, u32 node) {
    if (node >= filtered_.size() || filtered_[node] == edit::FilterRow::Hidden)
        return;
    const wem::Node& self = tree.nodes[node];
    const wem::NodeRange children = tree.children(node);
    // A camera's target is listed under it, as a child is.
    const bool aimed = node < targetNames_.size() && !targetNames_[node].empty();
    const bool branch = aimed || std::any_of(children.begin(), children.end(), [&](u32 child) {
        return child < filtered_.size() && filtered_[child] != edit::FilterRow::Hidden;
    });
    edit::EditSession* session = ctx_.app.Edit().Session();
    const wem::NodePresence presence = session->PresenceOf(node);
    const bool outside = presence == wem::NodePresence::Absent;
    ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_OpenOnArrow | ImGuiTreeNodeFlags_SpanAvailWidth |
                               ImGuiTreeNodeFlags_DefaultOpen;
    if (!branch)
        flags |= ImGuiTreeNodeFlags_Leaf | ImGuiTreeNodeFlags_NoTreePushOnOpen;
    if (picks_.Contains(node))
        flags |= ImGuiTreeNodeFlags_Selected;

    ImGui::PushID(static_cast<int>(node));
    // A row collapsed on an earlier visit stays collapsed (ImGui keeps it), so
    // the reveal opens the ones the primary is under, and a new filter the
    // ones its matches are under.
    if (branch && openMatches_ && filter_.Active())
        ImGui::SetNextItemOpen(true);
    if (revealPrimary_ && branch && node != picks_.Primary()) {
        const wem::NodeRange under = tree.subtree(node);
        if (std::find(under.begin(), under.end(), RowNode(picks_.Primary())) != under.end())
            ImGui::SetNextItemOpen(true);
    }
    // No label of its own: the row is the icon and the name drawn after it, and
    // the node's whole width is what takes the click.
    const bool open = ImGui::TreeNodeEx("##node", flags);
    if (!outside && ImGui::IsItemClicked(ImGuiMouseButton_Left) && !ImGui::IsItemToggledOpen())
        clicked_ = node;
    if (outside)
        BuildOutside(tree, node);
    else if (presence == wem::NodePresence::Placement && ImGui::IsItemHovered()) {
        char tip[256];
        std::snprintf(tip, sizeof(tip), i18n::tr("edit.list.placement.tip"),
                      i18n::tr(edit::ProfileNameKey(session->Profile())));
        ImGui::SetTooltip("%s", tip);
    }
    if (revealPrimary_ && node == picks_.Primary())
        ImGui::SetScrollHereY(0.3f);
    if (!outside)
        rows_.push_back(node);

    ImGui::SameLine();
    const bool context = filtered_[node] == edit::FilterRow::Context;
    ui::NodeRowLabel(kinds_[node],
                     edit::NodeStateColorRgba(self, edit::NodeEmphasis::Near, false, false, false,
                                              presence == wem::NodePresence::Placement),
                     edit::RowName(self), context ? std::string_view() : std::string_view(filter_.text),
                     context || outside);
    if (node < plays_.size() && !plays_[node].empty()) {
        ImGui::SameLine();
        ImGui::TextDisabled("%s", plays_[node].c_str());
    }
    if (!outside)
        BuildStateMarks(node);
    ImGui::PopID();

    if (open && branch) {
        if (aimed)
            BuildTargetRow(tree, node);
        for (const u32 child : children)
            BuildRow(tree, child);
        ImGui::TreePop();
    }
}

void NodeListWindow::BuildTargetRow(const wem::NodeTree& tree, u32 camera) {
    const u32 row = TargetRow(camera);
    ImGuiTreeNodeFlags flags =
        ImGuiTreeNodeFlags_Leaf | ImGuiTreeNodeFlags_NoTreePushOnOpen | ImGuiTreeNodeFlags_SpanAvailWidth;
    if (picks_.Contains(row))
        flags |= ImGuiTreeNodeFlags_Selected;
    ImGui::PushID(static_cast<int>(row));
    ImGui::TreeNodeEx("##target", flags);
    if (ImGui::IsItemClicked(ImGuiMouseButton_Left))
        clicked_ = row;
    if (revealPrimary_ && row == picks_.Primary())
        ImGui::SetScrollHereY(0.3f);
    rows_.push_back(row);
    ImGui::SameLine();
    // In the camera's ink, as the box the view draws it as; dim where the
    // filter's text is not in it, as a row listed for another's sake is.
    const std::string& name = targetNames_[camera];
    const bool found = filter_.text.empty() || edit::FindName(name, filter_.text) != std::string_view::npos;
    ui::PartRowLabel(ui::Icon::Cube,
                     edit::NodeStateColorRgba(tree.nodes[camera], edit::NodeEmphasis::Near, false, false, false, false),
                     name, filter_.text, !found);
    ImGui::PopID();
}

// A node outside the drawn profile: no pick, a tooltip that says why, and a
// right-click menu that brings it back in — alone, or with what hangs under it.
void NodeListWindow::BuildOutside(const wem::NodeTree& tree, u32 node) {
    edit::EditSession* session = ctx_.app.Edit().Session();
    const char* profile = i18n::tr(edit::ProfileNameKey(session->Profile()));
    if (ImGui::IsItemHovered()) {
        char tip[256];
        std::snprintf(tip, sizeof(tip), i18n::tr("edit.list.outside.row.tip"), profile);
        ImGui::SetTooltip("%s", tip);
    }
    if (!ImGui::BeginPopupContextItem("##outside"))
        return;
    char label[160];
    std::vector<u32> nodes;
    std::snprintf(label, sizeof(label), i18n::tr("edit.list.hold"), profile);
    if (ImGui::MenuItem(label))
        nodes = {node};
    std::snprintf(label, sizeof(label), i18n::tr("edit.list.hold_subtree"), profile);
    if (ImGui::MenuItem(label)) {
        const wem::NodeRange under = tree.subtree(node);
        nodes.assign(under.begin(), under.end());
    }
    ImGui::EndPopup();
    if (nodes.empty())
        return;
    session->Commit(edit::SetNodeProfiles(session->Document(), session->ModelIndex(), nodes, ViewBits(*session), true));
}

// The eye, the padlock and the pane, right-aligned on the row: a node the wheel
// hid, froze or sees through says so where the user looks it up, and clicking the mark is the way
// back for that one node (EDIT_MODE_WHEEL_PLAN.md §3). Drawn only when the
// state is set — a column of empty boxes down a fifteen-deep skeleton is noise.
void NodeListWindow::BuildStateMarks(u32 node) {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return;
    edit::NodeViewOptions& view = session->View();
    const bool hidden = view.hidden.Contains(node);
    const bool frozen = view.frozen.Contains(node);
    const bool seeThrough = view.seeThrough.Contains(node);
    if (!hidden && !frozen && !seeThrough)
        return;
    // On the row the name is on, not under it.
    ImGui::SameLine();
    const f32 side = ImGui::GetTextLineHeight();
    const f32 marks = side * (static_cast<f32>(hidden) + static_cast<f32>(frozen) + static_cast<f32>(seeThrough));
    const f32 right = ImGui::GetWindowContentRegionMax().x - marks;
    if (right > ImGui::GetCursorPosX())
        ImGui::SetCursorPosX(right);
    // Brighter than `TextDisabled`, and drawn past the row's own height: the
    // ribbon's glyphs put their ink in the middle 60 % of the box they are
    // given, which at one text line is a smudge.
    const ImU32 col = ImGui::GetColorU32(ImGuiCol_Text, 0.75f);
    // `SameLine` BEFORE each mark but never after the last: a row left open
    // would take the next node onto it, off the right of the list.
    bool first = true;
    const auto mark = [&](const char* id, ui::Icon icon, const char* tip, bool& on) {
        if (!first)
            ImGui::SameLine(0.0f, 0.0f);
        first = false;
        const ImVec2 at = ImGui::GetCursorScreenPos();
        if (ImGui::InvisibleButton(id, ImVec2(side, side)))
            on = true;
        ui::DrawIcon(ImGui::GetWindowDrawList(), icon,
                     ImVec2(at.x + side * 0.5f, at.y + side * 0.5f), side * 1.6f, col);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("%s", i18n::tr(tip));
    };
    bool unhide = false;
    bool unfreeze = false;
    bool opaque = false;
    if (hidden)
        mark("##hidden", ui::Icon::Hidden, "edit.node.hidden", unhide);
    if (frozen)
        mark("##frozen", ui::Icon::Frozen, "edit.node.frozen", unfreeze);
    if (seeThrough)
        mark("##seethrough", ui::Icon::SeeThrough, "edit.node.see_through", opaque);
    if (unhide)
        view.hidden.Remove(node);
    if (unfreeze)
        view.frozen.Remove(node);
    if (opaque)
        view.seeThrough.Remove(node);
}

} // namespace whiteout::flakes
