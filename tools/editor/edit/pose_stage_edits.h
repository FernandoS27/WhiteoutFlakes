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

#include <optional>
#include <span>
#include <vector>

namespace whiteout::flakes::edit {

namespace wem = ::whiteout::models::wem;

struct NodeRestEdit; // node_edits.h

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
/// rig names that has no stage yet, each reading a new goal and pole, as
/// `AddIkForLimb` makes them.
StageEdit AddIkFromRig(wem::Document& document, u32 model, const char* goalName, const char* poleName);

/// The same for the one limb @p node is a joint of (EDIT_MODE_ANIMATION_NEXT_PLAN.md
/// K3): a goal at its End and a pole off its knee
/// (EDIT_MODE_LIMB_IK_DESIGN.md §5.1), helpers the rig calls Goal and Pole,
/// under the figure's root when it has one (`IkControlParent`). IK starts off
/// (`restWeight` 0, §3.1). Where the record names no limb, @p node is an End
/// (EDIT_MODE_IK_SOLVERS_DESIGN.md §4.5, §14.4): with a run of five joints or
/// more ending at it, up to where the skeleton branches, a Spline stage over
/// the run, laid along the curve through its controls, which are numbered from
/// the top (`wem::SplineControlsFor` says how many); with a run of four, a
/// Chain stage with a second control, named after the joint it holds; else
/// its chain is the two joints above it (§5.3), a Limb stage when the joints
/// `IkChainTops` would offer lie in one plane at rest, else a Chain stage, its
/// goal alone and no pole. Empty when none of those, or a stage drives it
/// already.
StageEdit AddIkForLimb(wem::Document& document, u32 model, u32 node, const char* goalName, const char* poleName);

/// Whether `AddIkForLimb` makes a stage for @p node.
bool CanAddIk(const wem::Document& document, u32 model, u32 node);

/// *Add Aim* (EDIT_MODE_IK_SOLVERS_DESIGN.md §6.3): an Aim stage ending at
/// @p node, its line of sight the figure's forward, its target a new helper
/// the rig calls Goal a quarter of the rig's height out along it. A Head takes
/// the Neck joints above it and the Spine joint they hang from; any other joint
/// turns alone. Each joint above the End starts half stiff, and IK starts off.
/// Empty where an IK stage drives @p node already.
StageEdit AddAim(wem::Document& document, u32 model, u32 node, const char* targetName);

/// Whether `AddAim` makes a stage for @p node.
bool CanAddAim(const wem::Document& document, u32 model, u32 node);

// ---- *Add IK*'s window (EDIT_MODE_IK_SOLVERS_DESIGN.md §18) ------------------

/// An IK stage as it is set up before it is made: its kind, its chain and its
/// controls, and what the kind reads of the rest.
struct IkSetup {
    wem::StageKind kind = wem::StageKind::LimbIk;
    /// Top first, the End last.
    std::vector<u32> chain;
    /// The controls between the top and the goal, top first: where the kind's
    /// hold joints, each one's joint as an index into `chain`, rising, never
    /// the top or the End; where they are a curve's points, only how many.
    std::vector<u32> holds;
    /// A pole off the knee, where the kind reads one.
    bool pole = false;
    bool orient = false;
    bool alongCurve = false;
    /// As `wem::PoseStage::jointStiffness`; empty for the kind's own.
    std::vector<f32> jointStiffness;
    f32 aimLimit = 80.0f;
    wem::IkPhysics give;
};

/// @p kind set up for @p node as it starts in the window: ending at the End of
/// the limb the record names @p node a joint of, else at @p node; over the
/// chain `AddIkForLimb` makes where that is the kind's, an Aim over the one
/// `AddAim` makes, else over the chain of the nearest length the kind takes;
/// its controls and settings as `AddIkForLimb` gives them. None where the kind
/// takes no chain there, or the End is no bone or helper or an IK stage drives
/// it already.
std::optional<IkSetup> IkSetupFor(const wem::Document& document, u32 model, u32 node, wem::StageKind kind);

/// The one the window starts on, the best match: an Aim for a Head, else what
/// `AddIkForLimb` makes, else an Aim. None where no kind can be made.
std::optional<IkSetup> BestIkSetup(const wem::Document& document, u32 model, u32 node);

/// The joints a @p kind chain ending at @p end may run from, nearest the End
/// first, as `IkChainTops` lists them for a stage.
std::vector<u32> IkTopsFor(const wem::Document& document, u32 model, u32 end, wem::StageKind kind);

/// @p setup run from @p top instead: its chain, controls and each joint's
/// stiffness made again for the new chain, the rest kept. As it was for a top
/// `IkTopsFor` does not list.
IkSetup IkSetupFrom(const wem::Document& document, u32 model, IkSetup setup, u32 top);

/// *Add IK* (§18): the stage @p setup describes, with a goal at its End and,
/// as it asks, a pole and the controls between, named as `AddIkForLimb` names
/// them (an Aim's target as `AddAim` places it, named with @p goalName). IK
/// starts off. Empty where the End is no bone or helper or an IK stage drives
/// it, or the chain, the controls or the stiffnesses are none its kind takes
/// there.
StageEdit AddIk(wem::Document& document, u32 model, const IkSetup& setup, const char* goalName,
                const char* poleName);

/// IK stage @p index's controls that hold a joint made one per entry of
/// @p holds, each holding that joint of its chain (an index into `driven`,
/// rising, never the top or the End; §4.2). The controls it has are kept, top
/// first, one the editor made taking the name of a new joint; more are made as
/// *Add IK* makes them; those over leave the stage, the editor's into
/// @p dropped for the caller to remove. For a kind whose controls are a
/// curve's points and hold no joint (a Spline), @p holds says only how many
/// there are. Empty for a kind that reads none, or holds it cannot take. The
/// caller fits them.
StageEdit SetIkHolds(wem::Document& document, u32 model, u32 index, std::span<const u32> holds, const char* goalName,
                     std::vector<u32>* dropped = nullptr);

/// The joints IK stage @p index's chain may run from (§6.1), nearest its End
/// first: those `wem::ChainAbove` finds, as many as its kind takes. Empty for
/// no IK stage.
std::vector<u32> IkChainTops(const wem::Document& document, u32 model, u32 index);

/// The chain IK stage @p index runs from @p top down to its End, top first. A
/// Limb stage from the Upper of a limb the record names is that limb, its Hock
/// riding (§6.2). Empty for a top `IkChainTops` does not list.
std::vector<u32> IkChainFrom(const wem::Document& document, u32 model, u32 index, u32 top);

/// *Add pole* (§5.1): a pole off the knee for IK stage @p index, whose kind
/// takes one and which has none. Empty otherwise. The caller fits it.
StageEdit AddIkPole(wem::Document& document, u32 model, u32 index, const char* poleName);

// ---- Where the controls stand (EDIT_MODE_LIMB_IK_DESIGN.md §5.2) -------------

/// What a new goal or pole hangs under: the figure's root above its Body (an
/// HD `root_bind_jnt`), or none when the Body is the top.
u32 IkControlParent(const wem::NodeTree& tree);

/// Whether @p node is a control the editor made for an IK stage of @p owner:
/// its rest follows the chain's, so Nodes moves it no other way.
bool IsIkControl(const wem::Model& owner, u32 node);

/// Every IK stage's controls put back on its chain where @p edit moved a joint
/// of the chain or a node above it: the goal's rest on the End's, the pole's
/// off the knee, a control that holds a joint on it. Their states join
/// @p edit, so undo is one step. The session calls it on every rest edit it
/// commits.
void FollowIkControlRests(wem::Document& document, u32 model, NodeRestEdit& edit);

/// IK stage @p index's controls put where they rest with its chain as it is
/// now, their states joining @p edit: after its chain changed.
void PlaceIkControls(wem::Document& document, u32 model, u32 index, NodeRestEdit& edit);

/// The same over a re-bind's @p rest (one model-space transform per node): each
/// control's place there set to its limb's in @p rest, turning nothing.
void IkControlRestsAt(const wem::Model& owner, std::vector<wem::Transform>& rest);

} // namespace whiteout::flakes::edit
