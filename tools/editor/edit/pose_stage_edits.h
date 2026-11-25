#pragma once

// ============================================================================
// The Workshop's Pose Stages tool's edits (WEM_ANIMATION_RUNTIME_DESIGN.md
// §5.1, §7.6): a stage added, changed or removed, each one journal entry and
// its exact inverse. A stage's weight channel is declared with it, so the
// curve editor can key it, and goes with it, keys and all.
//
// Device-free and UI-free, as track_set_edits.h is.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/anim/channel.h>
#include <whiteout/models/wem/anim/clip.h>
#include <whiteout/models/wem/anim/pose_stage.h>
#include <whiteout/models/wem/document.h>

#include <vector>

namespace whiteout::flakes::edit {

namespace wem = ::whiteout::models::wem;

/// What a stage edit writes, per model: the stages and the channel table, and
/// every clip when it took a weight's keys away.
struct StageState {
    std::vector<wem::PoseStage> stages;
    wem::AnimChannelTable channels;
    bool keepsClips = false;
    std::vector<wem::Clip> clips;
    /// The tree too, when the edit adds nodes (*Add IK from rig*'s goals). They
    /// go on the end, so no index moves.
    bool keepsNodes = false;
    wem::NodeTree nodes;
};

/// The journal's entry.
struct StageEdit {
    StageState before;
    StageState after;
    /// Set by `FinishStages`, which compares; nothing else can.
    bool changed = false;

    bool empty() const {
        return !changed;
    }
};

/// @p model's stages as they stand; with @p clips, every clip too, and with
/// @p nodes the node tree.
StageState CaptureStages(const wem::Document& document, u32 model, bool clips, bool nodes = false);

/// The edit from @p before to what the document holds now.
StageEdit FinishStages(const wem::Document& document, u32 model, StageState before);

// Inline, so every target that links the journal need not link the edits.
inline void WriteStages(wem::Document& document, const StageState& state, u32 model) {
    if (model >= document.models.size())
        return;
    document.models[model].poseStages = state.stages;
    document.models[model].animChannels = state.channels;
    if (state.keepsClips)
        document.clips = state.clips;
    if (state.keepsNodes)
        document.models[model].nodes = state.nodes;
}
inline void Undo(wem::Document& document, const StageEdit& edit, u32 model) {
    WriteStages(document, edit.before, model);
}
inline void Redo(wem::Document& document, const StageEdit& edit, u32 model) {
    WriteStages(document, edit.after, model);
}

/// Whether a stage of @p kind may be added to a document edited as @p profile:
/// a game's own stage (StarCraft II's leg IK and turrets) only where that game
/// runs it, every other kind anywhere (EDIT_MODE_SC2_PROFILE_PLAN.md S1.4).
bool StageKindOffered(wem::ProfileId profile, wem::StageKind kind);

/// A new stage of @p kind driving @p driven and reading @p nodes, named after
/// its kind, with its weight channel declared: a constraint drives the first
/// of @p driven from @p nodes as its sources, each at full weight (a Link's
/// all off); an IK stage takes them as its goal and pole. A kept offset is where the node stands
/// (`wem::CaptureStageOffset`).
StageEdit AddStage(wem::Document& document, u32 model, wem::StageKind kind, std::vector<u32> driven,
                   std::vector<u32> nodes, const char* name);

/// Stage @p index as @p value: its weight channel follows its first driven
/// node.
StageEdit SetStage(wem::Document& document, u32 model, u32 index, const wem::PoseStage& value);

/// Stage @p index's offset taken again from where its node stands at rest.
StageEdit CaptureOffset(wem::Document& document, u32 model, u32 index);

/// Stage @p index gone, with its own channels and their keys.
StageEdit RemoveStage(wem::Document& document, u32 model, u32 index);

/// Constraint @p index reading @p node too, at full weight — or, on a Link,
/// off; the world, for a Link, as
/// `wem::kInvalidNode`. Empty for a node it already reads.
StageEdit AddSource(wem::Document& document, u32 model, u32 index, u32 node);

/// Constraint @p index's source @p id gone, with its channel and keys.
StageEdit RemoveSource(wem::Document& document, u32 model, u32 index, u32 id);

/// *Add IK from rig* (§5.1): a limb stage for every Upper-Lower-End chain the
/// rig names that has no stage yet, each reading a new goal helper placed at
/// its end, as Auto IK finds the limbs.
StageEdit AddIkFromRig(wem::Document& document, u32 model, const char* goalName);

/// The same for the one limb @p node is a joint of (EDIT_MODE_ANIMATION_NEXT_PLAN.md
/// K3): a goal at its End, and with @p pole a pole beside its Lower, out the
/// way it bends at rest by half the limb's length. Both are helpers the rig
/// calls Goal and Pole. Empty when the record names no limb there, or a stage
/// drives it already.
StageEdit AddIkForLimb(wem::Document& document, u32 model, u32 node, bool pole, const char* goalName,
                       const char* poleName);

} // namespace whiteout::flakes::edit
