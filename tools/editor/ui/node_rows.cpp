#include "ui/node_rows.h"

#include "edit/edit_session.h"
#include "ui/widgets.h"

#include <imgui.h>

#include <algorithm>

namespace whiteout::flakes::ui {

namespace wem = ::whiteout::models::wem;

void NodeRows::Begin(const edit::EditSession& session, const wem::NodeTree* tree) {
    rows_.clear();
    above_.clear();
    clicked_ = wem::kInvalidNode;
    const u32 primary = session.Selection().Primary();
    reveal_ = primary != seen_ ? primary : wem::kInvalidNode;
    // Picked elsewhere, the next Shift runs from there.
    if (primary != seen_)
        anchor_ = primary;
    seen_ = primary;
    if (!tree || reveal_ >= tree->size())
        return;
    for (u32 at = tree->nodes[reveal_].parent; at < tree->size() && above_.size() < tree->size();
         at = tree->nodes[at].parent) {
        if (std::find(above_.begin(), above_.end(), at) != above_.end())
            break;
        above_.push_back(at);
    }
}

bool NodeRows::Opens(u32 node) const {
    return std::find(above_.begin(), above_.end(), node) != above_.end();
}

bool NodeRows::Row(const edit::EditSession& session, const char* name, u32 node, int selectableFlags, f32 width,
                   f32 height) {
    rows_.push_back(node);
    const bool clicked =
        PickRow(name, session.Selection().Contains(node), selectableFlags, ImVec2(width, height));
    if (clicked)
        clicked_ = node;
    if (node == reveal_ && !ImGui::IsItemVisible())
        ImGui::SetScrollHereY(0.5f);
    return clicked;
}

void NodeRows::Menu(edit::EditSession& session, u32 node) {
    if (session.Selection().Contains(node))
        session.Selection().Add(node);
    else
        session.Selection().Set(node);
}

void NodeRows::End(edit::EditSession& session) {
    if (clicked_ == wem::kInvalidNode)
        return;
    const ImGuiIO& io = ImGui::GetIO();
    anchor_ = edit::ListClick(session.Selection(), anchor_, clicked_, io.KeyCtrl, io.KeyShift, rows_);
    seen_ = session.Selection().Primary();
}

} // namespace whiteout::flakes::ui
