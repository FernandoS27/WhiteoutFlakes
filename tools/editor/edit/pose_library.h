#pragma once

// ============================================================================
// The pose library (EDIT_MODE_ANIMATION_NEXT_PLAN.md P3): poses saved by name in
// the model (`Model::poses`, `MODL` v10), and keyed back anywhere, whole or in
// part, at an amount, mirrored. The list is one edit kind with its own undo;
// applying a pose is an `AnimEdit`, as Create Key's paste is.
// ============================================================================

#include "edit/anim_entries.h"
#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/anim/saved_pose.h>

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace whiteout::models::wem::skinning {
enum class MirrorAxis : std::uint8_t;
}

namespace whiteout::flakes::edit {

using MirrorAxis = wem::skinning::MirrorAxis;
struct NodePose; // anim_sample.h

/// The model's saved poses before and after one change.
struct PoseLibraryEdit {
    std::vector<wem::SavedPose> before;
    std::vector<wem::SavedPose> after;
    bool changed = false;

    bool empty() const {
        return !changed;
    }
};

void Undo(wem::Document& document, const PoseLibraryEdit& edit, u32 model);
void Redo(wem::Document& document, const PoseLibraryEdit& edit, u32 model);

/// @p nodes' track values in @p pose saved as @p name; a pose of that name
/// already there is replaced in its place. Empty with no name or no node.
PoseLibraryEdit SavePose(wem::Document& document, u32 model, const std::string& name, std::span<const u32> nodes,
                         const NodePose& pose);
/// Empty when @p name is empty or another pose has it.
PoseLibraryEdit RenamePose(wem::Document& document, u32 model, u32 index, const std::string& name);
PoseLibraryEdit DeletePose(wem::Document& document, u32 model, u32 index);

/// The pose named @p name in @p model, or none.
std::optional<u32> FindPose(const wem::Document& document, u32 model, const std::string& name);

/// The nodes @p pose writes, ascending: its own, or with @p mirror the nodes
/// they pair with (the Skin workspace's pairing, as Copy Key's), leaving out a
/// node with no pair. Narrowed to @p only when it is not empty.
std::vector<u32> PoseTargets(const wem::Model& model, const wem::SavedPose& pose, std::span<const u32> only,
                             std::optional<MirrorAxis> mirror);

/// What @p pose looks like keyed at @p ms of @p clip: what the clip shows
/// there, each target node moved @p amount of the way to the pose (0 is what
/// it shows, 1 the pose, past 1 beyond it), the frames of what moved composed
/// again (constraints aside) and `skin` left as the clip has it. The ghost a
/// hovered row draws, and what `ApplyPose` keys.
NodePose PoseAppliedAt(const wem::Document& document, u32 model, u32 clip, u32 ms, const wem::SavedPose& pose,
                       std::span<const u32> only, f32 amount, std::optional<MirrorAxis> mirror);

/// That pose keyed: one entry. Only channels a node has are written, so a pose
/// never appends one.
AnimEdit ApplyPose(wem::Document& document, u32 model, u32 clip, u32 ms, const wem::SavedPose& pose,
                   std::span<const u32> only, f32 amount, std::optional<MirrorAxis> mirror);

} // namespace whiteout::flakes::edit
