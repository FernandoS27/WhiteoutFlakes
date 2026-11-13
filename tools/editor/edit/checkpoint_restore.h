#pragma once

// ============================================================================
// What `history checkpoint` keeps and what a scoped `history restore` puts
// back (MCP_NEXT_PLAN.md 7.4, 7.5): the model's clips and its nodes' rest pose
// and properties, keyed by handle so a restore finds them after an edit
// renumbered them. A restore is new edits in the caller's group, never an
// undo, so the user's work since stays.
// ============================================================================

#include "edit/node_edits.h"
#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/document.h>

#include <memory>
#include <string>
#include <vector>

namespace whiteout::flakes::edit {

class EditSession;

struct CheckpointData {
    struct ClipState {
        std::string handle;
        wem::Clip clip;
    };
    struct NodeState {
        std::string handle;
        NodeRestState rest;
        NodeProps props;
    };
    std::vector<ClipState> clips;
    std::vector<NodeState> nodes;
    /// Every node's handle, by its index then: what a clip's events name.
    std::vector<std::string> nodeHandles;
    u32 numbering = 0;
    u32 clipNumbering = 0;
    /// The whole document, when asked for (`snapshot: "document"`).
    std::shared_ptr<const wem::Document> document;
};

CheckpointData TakeCheckpoint(const EditSession& session, bool wholeDocument);

struct RestoreReport {
    u32 clips = 0;
    u32 nodes = 0;
    /// Set when nothing was restored, and why.
    std::string error;
    std::vector<std::string> notes;
};

/// Each of @p clips and @p nodes (handles as they are now) put back as @p data
/// holds it, as edits committed into @p session: a clip keeps its name, loses
/// the keys of channels gone since, and has its events' nodes found again by
/// handle -- or is refused when one cannot be.
RestoreReport RestoreCheckpoint(EditSession& session, const CheckpointData& data, const std::vector<std::string>& clips,
                                const std::vector<std::string>& nodes);

} // namespace whiteout::flakes::edit
