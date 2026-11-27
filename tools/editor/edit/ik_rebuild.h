#pragma once

// Rebuilding the limbs a 3ds Max IK chain held (EDIT_MODE_SC2_RIG_REBUILD_PLAN.md
// R2-R4): what `wem::FindIkJoints` finds meeting a shin's or forearm's tip -- a
// foot hung from the root, or Max's goal dummy with the foot under it -- is
// given that bone as parent, every frame of every clip drawn as before; the
// limb is named, its End the node whose pivot is the joint; and a limb stage
// reads a new goal fitted to the clips that held it, off in the ones that let
// it go. Explicit-bind rigs only (StarCraft II, Heroes): a pivot rig composes
// through pivots, and none ships this way.

#include <whiteout/common_types.h>

#include <functional>
#include <span>
#include <string>
#include <vector>

namespace whiteout::models::wem {
struct Document;
struct IkJoint;
} // namespace whiteout::models::wem

namespace whiteout::flakes::edit {

namespace wem = ::whiteout::models::wem;

struct EditStep; // edit_step.h
class EditSession; // edit_session.h

/// Where each step of a rebuild goes: committed to a session's journal, or,
/// unset, nowhere (entering Edit Mode, before there is a journal).
using StepSink = std::function<void(EditStep&&)>;
/// A sink committing to @p session, so that a caller need not see every kind
/// of edit a step holds.
StepSink CommitTo(EditSession& session);

/// What a relink keeping the motion did.
struct RelinkResult {
    bool ok = false;
    std::string refusal;          ///< Why not, when not.
    u32 node = 0xFFFFFFFFu;       ///< The node's index afterwards.
    u32 parent = 0xFFFFFFFFu;     ///< The parent's index afterwards.
    /// Old index -> new, when the link renumbered the nodes; empty otherwise.
    std::vector<u32> remap;
    /// The farthest the node stands from where it stood, in model units: at
    /// the times it was keyed at, and halfway between them.
    f32 driftAtKeys = 0.0f;
    f32 driftBetween = 0.0f;
    /// The farthest a local transform it needed is from the nearest one keys
    /// can hold (translation, rotation, scale): a parent scaled unevenly
    /// leaves a shear no key states.
    f32 shear = 0.0f;
    u32 keys = 0; ///< Transform keys written, every clip.
};

/// R2: @p node given @p parent, its world bind kept (`LinkNodes`) and every
/// clip of the model keyed so that it stands where it stood at each time the
/// node, its old line or its new one keys a transform. Refused on a pivot rig,
/// on a node a pose stage or a global loop moves or that does not inherit its
/// parent's transform, and where the link itself is refused. Two entries: the
/// link, then the keys.
RelinkResult RelinkKeepingMotion(wem::Document& document, u32 model, u32 node, u32 parent,
                                 const StepSink& commit = {});

struct IkRebuildOptions {
    /// R4: a limb stage on each rebuilt limb, its goal fitted to the clips.
    bool fitGoals = true;
    /// The fit's tolerance, a share of the rig's height (K3).
    f32 tolerance = 0.001f;
};

/// One limb of a rebuild.
struct IkRebuiltLimb {
    std::string name;            ///< The End's name.
    u32 end = 0xFFFFFFFFu;       ///< Indices after the rebuild.
    u32 upper = 0xFFFFFFFFu;
    u32 lower = 0xFFFFFFFFu;
    u32 goal = 0xFFFFFFFFu;      ///< None without a stage.
    /// The End is Max's goal dummy, the ankle the skinned part turns about;
    /// the part is named a Toe under it.
    bool dummyEnd = false;
    u32 stage = 0xFFFFFFFFu;
    u32 heldClips = 0;           ///< Clips the stage plays in.
    u32 letGoClips = 0;          ///< Clips its weight is keyed 0 in (Q5).
    f32 driftAtKeys = 0.0f;      ///< `RelinkResult`'s.
    f32 shear = 0.0f;            ///< `RelinkResult::shear`.
    f32 drift = 0.0f;            ///< `RelinkResult::driftBetween`.
    f32 endMiss = 0.0f;          ///< The fit's worst End miss, model units.
    f32 lowerMiss = 0.0f;
    /// Per held clip: the clip and the fit's worst End miss there.
    std::vector<std::pair<u32, f32>> fitted;
    /// Per held clip no fit plays within the bar (0.2 % of the height at the
    /// End, 0.5 % at the Lower), held all the same: the clip and its misses.
    struct Missed {
        u32 clip = 0;
        f32 end = 0.0f;
        f32 lower = 0.0f;
    };
    std::vector<Missed> missed;
    std::string skipped;         ///< Why it was left, when it was.
};

struct IkRebuildReport {
    std::vector<IkRebuiltLimb> limbs;
    u32 rebuilt = 0;
    /// How long each step took, in milliseconds: relinks, naming, stages and fits.
    f64 relinkMs = 0.0, nameMs = 0.0, fitMs = 0.0;
};

/// R3 and R4 over @p joints (`wem::FindIkJoints`' entries, by the indices the
/// document has now): each joint's node relinked under its host, the limbs
/// named (detected again, then written where detection leaves one unnamed),
/// and with `fitGoals` a stage per limb. A joint with no skinned part (a goal
/// over a chain already whole), or one a pose stage reads, is reported and
/// left.
IkRebuildReport RebuildIkLimbs(wem::Document& document, u32 model, std::span<const wem::IkJoint> joints,
                               const IkRebuildOptions& options = {}, const StepSink& commit = {});

/// The joints a rebuild offers for @p model: `wem::FindIkJoints`' entries
/// with a skinned part and half the moments held, the limbs first.
std::vector<wem::IkJoint> OfferedIkJoints(const wem::Document& document, u32 model);

} // namespace whiteout::flakes::edit
