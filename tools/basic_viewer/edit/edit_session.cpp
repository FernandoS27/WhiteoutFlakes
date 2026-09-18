#include "edit/edit_session.h"

#include <algorithm>
#include <utility>

namespace whiteout::flakes::edit {

// ---- NodeSelection ----------------------------------------------------------

bool NodeSelection::Contains(u32 node) const {
    return std::binary_search(nodes_.begin(), nodes_.end(), node);
}

void NodeSelection::Clear() {
    nodes_.clear();
    primary_ = wem::kInvalidNode;
}

void NodeSelection::Set(u32 node) {
    nodes_.assign(1, node);
    primary_ = node;
}

void NodeSelection::Add(u32 node) {
    const auto at = std::lower_bound(nodes_.begin(), nodes_.end(), node);
    if (at == nodes_.end() || *at != node)
        nodes_.insert(at, node);
    primary_ = node;
}

void NodeSelection::Toggle(u32 node) {
    const auto at = std::lower_bound(nodes_.begin(), nodes_.end(), node);
    if (at != nodes_.end() && *at == node) {
        nodes_.erase(at);
        if (primary_ == node)
            primary_ = nodes_.empty() ? wem::kInvalidNode : nodes_.front();
        return;
    }
    nodes_.insert(at, node);
    primary_ = node;
}

void NodeSelection::Remove(u32 node) {
    const auto at = std::lower_bound(nodes_.begin(), nodes_.end(), node);
    if (at == nodes_.end() || *at != node)
        return;
    nodes_.erase(at);
    if (primary_ == node)
        primary_ = nodes_.empty() ? wem::kInvalidNode : nodes_.front();
}

void NodeSelection::AddAll(const std::vector<u32>& nodes) {
    for (const u32 node : nodes)
        Add(node);
}

void NodeSelection::SetAll(const std::vector<u32>& nodes) {
    Clear();
    AddAll(nodes);
}

void NodeSelection::Prune(u32 count) {
    const auto at = std::lower_bound(nodes_.begin(), nodes_.end(), count);
    if (at != nodes_.end())
        nodes_.erase(at, nodes_.end());
    if (primary_ != wem::kInvalidNode && primary_ >= count)
        primary_ = nodes_.empty() ? wem::kInvalidNode : nodes_.front();
}

void NodeSelection::Invert(u32 count) {
    std::vector<u32> flipped;
    flipped.reserve(count);
    for (u32 i = 0; i < count; ++i)
        if (!Contains(i))
            flipped.push_back(i);
    nodes_ = std::move(flipped);
    primary_ = nodes_.empty() ? wem::kInvalidNode : nodes_.front();
}

// ---- EditJournal ------------------------------------------------------------

void EditJournal::Clear() {
    entries_.clear();
    cursor_ = 0;
}

void EditJournal::Push(NodeEdit edit) {
    entries_.resize(cursor_);
    entries_.push_back(std::move(edit));
    cursor_ = entries_.size();
}

bool EditJournal::Undo(wem::NodeTree& tree) {
    if (!CanUndo())
        return false;
    --cursor_;
    UndoEdit(tree, entries_[cursor_]);
    return true;
}

bool EditJournal::Redo(wem::NodeTree& tree) {
    if (!CanRedo())
        return false;
    RedoEdit(tree, entries_[cursor_]);
    ++cursor_;
    return true;
}

// ---- EditSession ------------------------------------------------------------

EditSession::EditSession(wem::Document document, wem::ProfileId profile)
    : document_(std::move(document)), profile_(profile) {}

wem::NodeTree* EditSession::Nodes() {
    if (model_ >= document_.models.size())
        return nullptr;
    return &document_.models[model_].nodes;
}

const wem::NodeTree* EditSession::Nodes() const {
    if (model_ >= document_.models.size())
        return nullptr;
    return &document_.models[model_].nodes;
}

bool EditSession::Commit(NodeEdit edit) {
    if (Empty(edit))
        return false;
    journal_.Push(std::move(edit));
    ++revision_;
    return true;
}

bool EditSession::Undo() {
    wem::NodeTree* tree = Nodes();
    if (!tree || !journal_.Undo(*tree))
        return false;
    // Undoing a creation drops the node the Create button had just selected.
    selection_.Prune(tree->size());
    ++revision_;
    return true;
}

bool EditSession::Redo() {
    wem::NodeTree* tree = Nodes();
    if (!tree || !journal_.Redo(*tree))
        return false;
    selection_.Prune(tree->size());
    ++revision_;
    return true;
}

} // namespace whiteout::flakes::edit
