#pragma once

// ============================================================================
// A set of indices and a primary, header-only, so the headers that need a
// selection type (the session's, the element levels', EDIT_MODE_MODELLING_PLAN.md
// C44) include this rather than one another.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/profile.h>
#include <whiteout/utils/shared_array.h>

#include <algorithm>
#include <iterator>
#include <vector>

namespace whiteout::flakes::edit {

/// A set of indices and a primary: which document nodes are selected and which
/// one the gizmo stands on, or which meshes and which one a merge keeps. It
/// holds nothing of either kind, so both are this one type.
///
/// Not part of the document. The session journals its changes beside the
/// edits (`EditSession::RecordSelection`), so a click is undone like a drag.
/// Copies share the indices until one changes, so an entry that kept a level's
/// selection costs nothing for it.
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
        return nodes_.vector();
    }
    /// The same, under the name the node selection's callers use.
    const std::vector<u32>& Nodes() const {
        return nodes_.vector();
    }
    /// The array itself: what copies of it share.
    const ::whiteout::utils::SharedArray<u32>& Held() const {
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

    bool operator==(const IndexSelection&) const = default;

private:
    ::whiteout::utils::SharedArray<u32> nodes_;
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
    nodes_ = {node};
    primary_ = node;
}

inline void IndexSelection::Add(u32 node) {
    const auto at = std::lower_bound(nodes_.begin(), nodes_.end(), node) - nodes_.begin();
    if (static_cast<usize>(at) == nodes_.size() || nodes_[at] != node) {
        const auto nodes = nodes_.write();
        nodes->insert(nodes->begin() + at, node);
    }
    primary_ = node;
}

inline void IndexSelection::Toggle(u32 node) {
    if (Contains(node))
        Remove(node);
    else
        Add(node);
}

inline void IndexSelection::Remove(u32 node) {
    const auto at = std::lower_bound(nodes_.begin(), nodes_.end(), node) - nodes_.begin();
    if (static_cast<usize>(at) == nodes_.size() || nodes_[at] != node)
        return;
    const auto nodes = nodes_.write();
    nodes->erase(nodes->begin() + at);
    if (primary_ == node)
        primary_ = nodes.empty() ? ::whiteout::models::wem::kInvalidNode : nodes[0];
}

inline void IndexSelection::AddAll(const std::vector<u32>& nodes) {
    if (nodes.empty())
        return;
    std::vector<u32> added = nodes;
    if (!std::is_sorted(added.begin(), added.end()))
        std::sort(added.begin(), added.end());
    added.erase(std::unique(added.begin(), added.end()), added.end());
    if (!nodes_.empty()) {
        std::vector<u32> joined;
        joined.reserve(nodes_.size() + added.size());
        std::set_union(nodes_.begin(), nodes_.end(), added.begin(), added.end(), std::back_inserter(joined));
        added = std::move(joined);
    }
    if (nodes_.vector() != added)
        nodes_ = std::move(added);
    primary_ = nodes.back();
}

inline void IndexSelection::SetAll(const std::vector<u32>& nodes) {
    Clear();
    AddAll(nodes);
}

inline void IndexSelection::Prune(u32 count) {
    nodes_.resize(static_cast<usize>(std::lower_bound(nodes_.begin(), nodes_.end(), count) - nodes_.begin()));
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
