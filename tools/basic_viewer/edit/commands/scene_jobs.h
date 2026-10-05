#pragma once

// ============================================================================
// scene_edit's three that the MCP tool runs its own way (MCP_NEXT_PLAN.md
// 5.8): a merge, whose donor the tool reads inside the roots and rebases
// beside the edited model, and a retopology and a fracture, which it solves on
// a task. The plan and the finish are here, so the registry command and the
// tool run one path.
// ============================================================================

#include "edit/commands/command_registry.h"
#include "edit/fracture_draft.h"
#include "edit/retopo_edits.h"
#include "edit/workshop_donor.h"

#include <functional>
#include <memory>
#include <optional>
#include <string>

namespace whiteout::flakes::edit::commands {

/// `scene_merge` on a donor already read: the plan the intent opens on, the
/// call's choices patched over it, and its review. A dry run answers with the
/// plan and the review and changes nothing; otherwise the merge is one entry.
CommandResult MergeDonor(EditSession& session, const DonorModel& donor, const json::Value& args);

struct RetopoPrepared {
    RetopoJob job;
    /// What the finish checks: the session, and its generation at the prepare.
    u64 serial = 0;
    u32 generation = 0;
};

/// `mesh_retopo`'s prepare: the meshes copied with the call's settings over
/// the tool's. @p solver empty is the library's own quantizer.
std::optional<RetopoPrepared> PrepareRetopoCommand(CommandContext& context, const json::Value& args,
                                                   retopo::QuantizeSolver solver, std::string& error);

/// The finish, on the thread that owns the session: one geometry entry, or a
/// failure when the model moved while it solved or nothing came out.
CommandResult FinishRetopoCommand(EditSession& session, const RetopoPrepared& prepared);

/// `scene_fracture` (EDIT_MODE_FRACTURE_DESIGN.md §16): the call read against
/// the session's model, and what the solve made of it.
struct FracturePrepared {
    wem::Document document; ///< The session's, which the draft breaks.
    u32 model = 0;
    FractureSettings settings;
    /// The static rules (§7.2) in this order, then the pieces named.
    bool below = false;
    f32 belowHeight = -1.0f; ///< Model space; negative, 15 % up the targets.
    bool outsideBlast = false;
    bool touchingGround = false;
    std::vector<u32> staticPieces;
    /// The blast's reach without its place: placed by default, then reached.
    f32 radius = 0.0f;
    bool bake = false;
    bool dry = false;
    u64 serial = 0;
    u32 revision = 0;
    std::shared_ptr<FractureDraft> draft;
    std::string error;
};

std::optional<FracturePrepared> PrepareFractureCommand(CommandContext& context, const json::Value& args,
                                                       std::string& error);
/// The break, its statics and its bake, on any thread; @p cancelled stops the bake.
void SolveFracture(FracturePrepared& prepared, const std::function<bool()>& cancelled);
/// The finish: one entry, or the dry run's answer, or a failure when the
/// model moved while it broke.
CommandResult FinishFractureCommand(EditSession& session, const FracturePrepared& prepared);

} // namespace whiteout::flakes::edit::commands
