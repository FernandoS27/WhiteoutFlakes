#include "ui/node_list_window.h"

#include "app/viewer_app.h"
#include "documents/document_manager.h"
#include "edit/edit_document.h"
#include "edit/node_commands.h"
#include "edit/node_shapes.h"
#include "imgui_ribbon.h"
#include "localization.h"
#include "ui/node_glyphs.h"
#include "ui/ui_context.h"
#include "ui/ui_metrics.h"

#include <imgui.h>

#include <algorithm>
#include <string>

namespace whiteout::flakes {

namespace wem = ::whiteout::models::wem;

NodeListWindow::NodeListWindow(UiContext& ctx) : ctx_(ctx) {}

void NodeListWindow::Open() {
    const edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session || !session->Nodes())
        return;
    open_ = true;
    session_ = session;
    numbering_ = session->Numbering();
    picks_ = session->Selection();
    anchor_ = picks_.Primary();
    revealPrimary_ = true;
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
        picks_ = session->Selection();
        anchor_ = picks_.Primary();
    }
    // Undoing a Create drops the last node without renumbering the rest.
    picks_.Prune(tree->size());

    const ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(vp->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(ui::kNodeListWidth, ui::kNodeListHeight), ImGuiCond_Appearing);
    // "###" keeps the window's identity when the language changes its title.
    const std::string title = std::string(i18n::tr("edit.list.title")) + "###nodelist";
    if (!ImGui::Begin(title.c_str(), &open_,
                      ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings)) {
        ImGui::End();
        return;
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
    }
    ImGui::EndChild();
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();
    revealPrimary_ = false;
    if (clicked_ != wem::kInvalidNode) {
        const ImGuiIO& io = ImGui::GetIO();
        anchor_ = edit::ListClick(picks_, anchor_, clicked_, io.KeyCtrl, io.KeyShift, rows_);
    }

    ImGui::Spacing();
    if (ImGui::Button(i18n::tr("edit.list.select"), ImVec2(ui::kDialogButtonWidth, 0.0f))) {
        edit::NodeSelection& selection = session->Selection();
        selection.SetAll(picks_.Nodes());
        // The row clicked last is where the gizmo lands, as a click in the
        // viewport would have put it.
        if (picks_.Primary() != wem::kInvalidNode)
            selection.Add(picks_.Primary());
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
    const wem::Node& self = tree.nodes[node];
    const wem::NodeRange children = tree.children(node);
    ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_OpenOnArrow | ImGuiTreeNodeFlags_SpanAvailWidth |
                               ImGuiTreeNodeFlags_DefaultOpen;
    if (children.empty())
        flags |= ImGuiTreeNodeFlags_Leaf | ImGuiTreeNodeFlags_NoTreePushOnOpen;
    if (picks_.Contains(node))
        flags |= ImGuiTreeNodeFlags_Selected;

    ImGui::PushID(static_cast<int>(node));
    // A row collapsed on an earlier visit stays collapsed (ImGui keeps it), so
    // the reveal opens the ones the primary is under.
    if (revealPrimary_ && !children.empty() && node != picks_.Primary()) {
        const wem::NodeRange under = tree.subtree(node);
        if (std::find(under.begin(), under.end(), picks_.Primary()) != under.end())
            ImGui::SetNextItemOpen(true);
    }
    // No label of its own: the row is the icon and the name drawn after it, and
    // the node's whole width is what takes the click.
    const bool open = ImGui::TreeNodeEx("##node", flags);
    if (ImGui::IsItemClicked(ImGuiMouseButton_Left) && !ImGui::IsItemToggledOpen())
        clicked_ = node;
    if (revealPrimary_ && node == picks_.Primary())
        ImGui::SetScrollHereY(0.3f);
    rows_.push_back(node);

    ImGui::SameLine();
    const f32 side = ImGui::GetTextLineHeight();
    const ImVec2 at = ImGui::GetCursorScreenPos();
    ImGui::Dummy(ImVec2(side, side));
    ui::DrawNodeIcon(ImGui::GetWindowDrawList(), self.kind,
                     ImVec2(at.x + side * 0.5f, at.y + side * 0.5f), side,
                     edit::NodeKindColorRgba(self));
    ImGui::SameLine();
    ImGui::TextUnformatted(self.name.empty() ? wem::ToString(self.kind) : self.name.c_str());
    BuildStateMarks(node);
    ImGui::PopID();

    if (open && !children.empty()) {
        for (const u32 child : children)
            BuildRow(tree, child);
        ImGui::TreePop();
    }
}

// The eye and the padlock, right-aligned on the row: a node the wheel hid or
// froze says so where the user looks it up, and clicking the mark is the way
// back for that one node (EDIT_MODE_WHEEL_PLAN.md §3). Drawn only when the
// state is set — a column of empty boxes down a fifteen-deep skeleton is noise.
void NodeListWindow::BuildStateMarks(u32 node) {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return;
    edit::NodeViewOptions& view = session->View();
    const bool hidden = view.hidden.Contains(node);
    const bool frozen = view.frozen.Contains(node);
    if (!hidden && !frozen)
        return;
    // On the row the name is on, not under it.
    ImGui::SameLine();
    const f32 side = ImGui::GetTextLineHeight();
    const f32 marks = side * (static_cast<f32>(hidden) + static_cast<f32>(frozen));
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
    if (hidden)
        mark("##hidden", ui::Icon::Hidden, "edit.node.hidden", unhide);
    if (frozen)
        mark("##frozen", ui::Icon::Frozen, "edit.node.frozen", unfreeze);
    if (unhide)
        view.hidden.Remove(node);
    if (unfreeze)
        view.frozen.Remove(node);
}

} // namespace whiteout::flakes
