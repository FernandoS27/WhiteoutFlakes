#include "ui/node_list_window.h"

#include "app/viewer_app.h"
#include "documents/document_manager.h"
#include "edit/edit_document.h"
#include "edit/node_shapes.h"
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
    ImGui::PopID();

    if (open && !children.empty()) {
        for (const u32 child : children)
            BuildRow(tree, child);
        ImGui::TreePop();
    }
}

} // namespace whiteout::flakes
