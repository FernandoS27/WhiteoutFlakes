#pragma once

// ============================================================================
// Numbers that follow the model (EDIT_MODE_REFINEMENT_PLAN.md §4.2). A tool
// that keeps a mesh's, a clip's, a slot's, a texture's or a node's number
// across frames holds one of these beside it: it remembers each one's handle
// (handle_table.h), which outlives removals, reorderings, merges, renames and
// the undo of any, and finds the number again when the model's numbering moves.
//
// It is a value: a history step keeps its own, taken when the step was, and
// finds its numbers when it comes back, however far the model went meanwhile.
// ============================================================================

#include "edit/handle_kind.h"
#include "whiteout/flakes/types.h"

#include <array>
#include <span>
#include <string>
#include <vector>

namespace whiteout::flakes::edit {

class EditSession;

/// A number a tool holds, and what it numbers.
struct IndexRef {
    HandleKind kind = HandleKind::Mesh;
    u32* index = nullptr;
};

class IndexFollower {
public:
    /// Brings @p refs to the model's numbering as it stands: those the tool
    /// has set since the last call are taken as they are, the rest are found
    /// again. One whose object is gone is set to `kInvalidIndex` and its name
    /// is in the answer. Cheap while nothing moved: call it every frame.
    std::vector<std::string> Follow(const EditSession& session, std::span<const IndexRef> refs);
    /// Takes @p refs as they stand, whatever moved: they are of the model as
    /// it is now.
    void Anchor(const EditSession& session, std::span<const IndexRef> refs);

private:
    struct Held {
        HandleKind kind = HandleKind::Mesh;
        u32 index = 0;
        std::string handle;
    };
    std::vector<Held> held_;
    /// The session, and its numberings of each kind.
    u64 session_ = 0;
    std::array<u32, static_cast<usize>(HandleKind::Count)> numbering_{};
};

/// The common case, a list of @p kind's numbers: followed, and those whose
/// object is gone taken out of it. Their names.
std::vector<std::string> FollowList(IndexFollower& follower, const EditSession& session, HandleKind kind,
                                    std::vector<u32>& list);

} // namespace whiteout::flakes::edit
