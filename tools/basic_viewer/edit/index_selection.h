#pragma once

// ============================================================================
// A set of indices and a primary, header-only, so the headers that need a
// selection type (the session's, the element levels', EDIT_MODE_MODELLING_PLAN.md
// C44) include this rather than one another.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/profile.h>

#include <algorithm>
#include <vector>

namespace whiteout::flakes::edit {

/// A set of indices and a primary: which document nodes are selected and which
/// one the gizmo stands on, or which meshes and which one a merge keeps. It
/// holds nothing of either kind, so both are this one type.
///
/// Not part of the document. The session journals its changes beside the
/// edits (`EditSession::RecordSelection`), so a click is undone like a drag.
class IndexSelection {
public:
    bool Empty() const {
        return nodes_.empty();
    }
    usize Count() const {
        return nodes_.size();
    }
    bool Contains(u32 node) const;
    /// Ascending, deduplicated.
    const std::vector<u32>& Items() const {
        return nodes_;
    }
    /// The same, under the name the node selection's callers use.
    const std::vector<u32>& Nodes() const {
        return nodes_;
    }
    /// The node the gizmo is anchored at, or `kInvalidNode`.
    u32 Primary() const {
        return primary_;
    }

    void Clear();
    /// Replace the selection with one node, which becomes the primary.
    void Set(u32 node);
    /// Add one node; it becomes the primary.
    void Add(u32 node);
    /// In or out, whichever it is not.
    void Toggle(u32 node);
    void Remove(u32 node);
    /// Add several at once — a subtree, a marquee. The last one added that was
    /// not already in becomes the primary, so a shift-click still moves it.
    void AddAll(const std::vector<u32>& nodes);
    void SetAll(const std::vector<u32>& nodes);
    /// Every index below @p count that is not currently selected.
    void Invert(u32 count);
    /// Drop every index at or above @p count. What undoing a node's creation
    /// leaves behind: the node it selected is not there any more.
    void Prune(u32 count);
    /// Renumber through @p remap (old index -> new, `kInvalidNode` for gone):
    /// what a removal does to every index above the first node it takes, and a
    /// link that reorders the tree to the nodes it moves.
    void Remap(const std::vector<u32>& remap);

private:
    std::vector<u32> nodes_;
    u32 primary_ = ::whiteout::models::wem::kInvalidNode;
};

// ---- Bodies ------------------------------------------------------------------

inline bool IndexSelection::Contains(u32 node) const {
    return std::binary_search(nodes_.begin(), nodes_.end(), node);
}

inline void IndexSelection::Clear() {
    nodes_.clear();
    primary_ = ::whiteout::models::wem::kInvalidNode;
}

inline void IndexSelection::Set(u32 node) {
    nodes_.assign(1, node);
    primary_ = node;
}

inline void IndexSelection::Add(u32 node) {
    const auto at = std::lower_bound(nodes_.begin(), nodes_.end(), node);
    if (at == nodes_.end() || *at != node)
        nodes_.insert(at, node);
    primary_ = node;
}

inline void IndexSelection::Toggle(u32 node) {
    const auto at = std::lower_bound(nodes_.begin(), nodes_.end(), node);
    if (at != nodes_.end() && *at == node) {
        nodes_.erase(at);
        if (primary_ == node)
            primary_ = nodes_.empty() ? ::whiteout::models::wem::kInvalidNode : nodes_.front();
        return;
    }
    nodes_.insert(at, node);
    primary_ = node;
}

inline void IndexSelection::Remove(u32 node) {
    const auto at = std::lower_bound(nodes_.begin(), nodes_.end(), node);
    if (at == nodes_.end() || *at != node)
        return;
    nodes_.erase(at);
    if (primary_ == node)
        primary_ = nodes_.empty() ? ::whiteout::models::wem::kInvalidNode : nodes_.front();
}

inline void IndexSelection::AddAll(const std::vector<u32>& nodes) {
    for (const u32 node : nodes)
        Add(node);
}

inline void IndexSelection::SetAll(const std::vector<u32>& nodes) {
    Clear();
    AddAll(nodes);
}

inline void IndexSelection::Prune(u32 count) {
    const auto at = std::lower_bound(nodes_.begin(), nodes_.end(), count);
    if (at != nodes_.end())
        nodes_.erase(at, nodes_.end());
    if (primary_ != ::whiteout::models::wem::kInvalidNode && primary_ >= count)
        primary_ = nodes_.empty() ? ::whiteout::models::wem::kInvalidNode : nodes_.front();
}

inline void IndexSelection::Remap(const std::vector<u32>& remap) {
    const auto through = [&](u32 node) {
        return node < remap.size() ? remap[node] : ::whiteout::models::wem::kInvalidNode;
    };
    std::vector<u32> kept;
    kept.reserve(nodes_.size());
    for (const u32 node : nodes_)
        if (through(node) != ::whiteout::models::wem::kInvalidNode)
            kept.push_back(through(node));
    // A removal keeps the order and a link's reorder does not.
    std::sort(kept.begin(), kept.end());
    nodes_ = std::move(kept);
    primary_ = primary_ == ::whiteout::models::wem::kInvalidNode ? ::whiteout::models::wem::kInvalidNode : through(primary_);
    if (primary_ == ::whiteout::models::wem::kInvalidNode && !nodes_.empty())
        primary_ = nodes_.front();
}

inline void IndexSelection::Invert(u32 count) {
    std::vector<u32> flipped;
    flipped.reserve(count);
    for (u32 i = 0; i < count; ++i)
        if (!Contains(i))
            flipped.push_back(i);
    nodes_ = std::move(flipped);
    primary_ = nodes_.empty() ? ::whiteout::models::wem::kInvalidNode : nodes_.front();
}

} // namespace whiteout::flakes::edit
