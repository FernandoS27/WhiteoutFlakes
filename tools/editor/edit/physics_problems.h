#pragma once

// ============================================================================
// The Physics workspace's Problems (EDIT_MODE_PHYSICS_REDESIGN.md §15): what
// makes a ragdoll misbehave, found once per edit generation, each row naming
// the records it is about and the command that fixes it, where there is one.
// The library's own physics checks and each target's are rows too.
//
// Device-free: the Edit tab lists them, the list window filters by them.
// ============================================================================

#include "edit/anim_entries.h"
#include "edit/physics_edits.h"
#include "edit/physics_select.h"
#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/diagnostics.h>

#include <span>
#include <string>
#include <vector>

namespace whiteout::flakes::edit {

struct StageEdit;

/// §15's checks, in its order.
enum class ProblemKind : u8 {
    FramesDisagree,
    PivotOutside,
    MassRatio,
    Overlap,
    Unjoined,
    DeathPastLimit,
    NoMass,
    Needle,
    HingeFree,
    NotFirstBody,
    TwoHolders,
    NoSc2Material,
    // The bake's (EDIT_MODE_PHYSICS_BAKE_DESIGN.md §12).
    MixedDeathRig,
    LooseDynamic,
    StartsInside,
    CarriedUndone,
    ChainBroken,
    NotBaked,
    OutOfDate,
    BakedEdited,
    GlobalLoopNode,
    ConstraintNode,
    StageNamesRig,
    TargetSwitches,
    GoesToUnbaked,
    NotSettled,
    // The cloths' (EDIT_MODE_PHYSICS_CLOTH_DESIGN.md §13).
    ClothUnpinned,
    ClothOutOfReach,
    ColliderInCage,
    ColliderShrinks,
    ClothOverParticles,
    ClothPalette,
    ClothFitsWorse,
    ClothBoneOutside,
    ClothFloorSc2,
    // The Fracture's (EDIT_MODE_FRACTURE_DESIGN.md §15).
    FractureUnbaked,
    FractureMovingAtEnd,
    FractureTooManyBones,
    FractureWowLive,
    // The soft bodies' (EDIT_MODE_SOFTBODY_DESIGN.md §16).
    SoftAllOrNone,
    SoftReach,
    SoftLanesProfile,
    SoftClassicShares,
    SoftPalette,
    SoftClassicGroups,
    SoftTooManyBones,
    SoftFlat,
    SoftThinPlace,
    SoftWaveDetail,
    SoftUnbaked,
    SoftKeysChanged,
    SoftFollows,
    SoftPushLimited,
    SoftMovingAtEnd,
    SoftAndSpring,
    SoftParentless,
    SoftContactNone,
    SoftContactDetail,
    SoftPlaceShared,
    SoftLumpOnBone, ///< A lump of the surface on a bone used as it is: a bone deleted under it left it there.
    SoftBoneStaged, ///< A bone used as it is that a stage places or reads: a stage made since the body was.
    Target,   ///< A target lacks what a record uses (`CheckPhysicsForProfile`).
    Validate, ///< The library's own structural and warning rows (`CheckPhysics`).
    Count,
};

/// The command a row's Fix runs, on its picks.
enum class ProblemFix : u8 {
    None,
    Snap,
    PivotOnChild,
    Balance,
    ClearOverlaps,
    Join,
    LimitsFromAnimation,
    Fit,
    RangeNormal,
    Material,
    // A clip's (`PhysicsProblem::clip`): the host bakes and rebakes on its
    // worker; the rest are `FixClipProblem`'s.
    Bake,
    Rebake,
    ClearClipKeys,
    PreheatUp,
    // A cloth's (§13).
    PinTopRow,
    RaiseReach,
    RemakeAt256,
    RemakeFewer,
    FullDetail,
    RemoveClothBone,
    // A soft body's (§16): its lumps and lanes made again for the row's
    // profile, or with the row's detail; or the place of the row's effect
    // shrunk to the row's radius.
    SoftRemake,
    SoftDetail,
    SoftRadius,
    SoftCopyAll, ///< Remade with *Copy every bone*: a bake then keys none in place.
    /// The body's bones with no parent linked, each to the bone it shares the
    /// most skin with (§6.2): Link stages, so `FixStageProblem`'s.
    SoftLink,
    SoftSplit, ///< *Split the region into its own section* (§6.6).
};

struct PhysicsProblem {
    wem::Severity severity = wem::Severity::Warning;
    ProblemKind kind = ProblemKind::Validate;
    /// The sentence's catalog key, with one %s for @ref subject; empty for a
    /// library row, whose @ref subject is its own sentence.
    std::string key;
    std::string subject;
    std::vector<PhysicsPick> picks;
    wem::ProfileId profile = wem::ProfileId::Count;
    ProblemFix fix = ProblemFix::None;
    /// The clip a bake row is about; its rig for Clear this clip's keys.
    u32 clip = wem::kInvalidIndex;
    u32 rig = 0;
    /// A cloth row's cloth, and the cloth bone *Remove it from the cloth bones*
    /// takes out.
    u32 cloth = 0;
    u32 node = wem::kInvalidNode;
    /// A soft row's body, and the *Detail* its Fix remakes it with; or the
    /// effect whose place its Fix shrinks, and the radius it shrinks it to.
    u32 soft = 0;
    u32 detail = 0;
    u32 effect = 0;
    f32 radius = 0.0f;
};

/// Every row for model @p model, errors first. @p recording, Simulate's run
/// of a clip, adds what only a run tells: a fracture still moving at its end.
/// Whether a target of @p profile reads a bake's rows (Not baked, Out of
/// date): one whose format has no physics, so its export bakes it into keys.
/// The panel and `physics_validate` both ask this.
bool BakeRowsFor(wem::ProfileId profile);

std::vector<PhysicsProblem> FindProblems(const wem::Document& document, u32 model,
                                         const wem::BakeRun* recording = nullptr);
/// The soft bodies' rows of model @p model as @p profile holds it, which is
/// what their lanes are solved for: `FindProblems` lists them for the
/// document's own profile, the Soft Body tool for the one it is edited as.
std::vector<PhysicsProblem> FindSoftProblems(const wem::Document& document, u32 model, wem::ProfileId profile);

/// The most a geoset names with a soft body's lumps in it (§6.6): palette
/// slots, and the distinct sets of them a classic file calls matrix groups,
/// over the sections that draw a point of it. `split` is the same with each
/// such section's faces that have a point of the body counted apart from its
/// faces with none: what *Split the region into its own section* leaves.
struct SoftCrowding {
    u32 slots = 0;
    u32 groups = 0;
    u32 splitSlots = 0;
    u32 splitGroups = 0;
};
/// @p byGroups counts for a classic file's equal shares, else for bytes.
SoftCrowding SoftCrowdingOf(const wem::Document& document, u32 model, u32 body, bool byGroups);
/// Every pick the rows name, once each: *Select ▸ With problems* and the
/// list's *Problems only*.
std::vector<PhysicsPick> ProblemPicks(std::span<const PhysicsProblem> problems);
/// @p problem's Fix, one entry; empty when it has none.
PhysicsEdit FixProblem(wem::Document& document, u32 model, const PhysicsProblem& problem);
/// A clip row's Fix, one entry: its rig's keys cleared, or its preheat
/// raised by two loops.
AnimEdit FixClipProblem(wem::Document& document, u32 model, const PhysicsProblem& problem);
/// Whether @p fix is a clip's.
constexpr bool ClipFix(ProblemFix fix) {
    return fix == ProblemFix::Bake || fix == ProblemFix::Rebake || fix == ProblemFix::ClearClipKeys ||
           fix == ProblemFix::PreheatUp;
}
/// Whether @p fix adds pose stages, and so is `FixStageProblem`'s.
constexpr bool StageFix(ProblemFix fix) {
    return fix == ProblemFix::SoftLink;
}
/// A row's Fix that adds pose stages, one entry: @p name is what a stage it
/// adds is called, before its number.
StageEdit FixStageProblem(wem::Document& document, u32 model, const PhysicsProblem& problem, const char* name);

/// A kind's title, for the Edit tab's header over its rows when there are
/// several; null for the library's rows, each its own sentence.
const char* ProblemKindKey(ProblemKind kind);

/// Which mode's button counts a kind's rows (EDIT_MODE_PHYSICS_MODES_REDESIGN.md
/// §4): Rig the rigid rows, Cloth the cloth rows, Simulate the bake's, the
/// fracture's and the soft bodies'. `Count` for a kind no area names, which the
/// gate refuses.
enum class ProblemArea : u8 { Rigid, Cloth, Bake, Count };
ProblemArea AreaOf(ProblemKind kind);
/// How many of @p problems are in @p area.
u32 CountIn(std::span<const PhysicsProblem> problems, ProblemArea area);
/// Whether rows with @p fix can be fixed as one over all their picks. Join's
/// cannot: *Join the N selected* over bodies from all over the figure would
/// chain them to each other.
bool FixesTogether(ProblemFix fix);
/// @p rows (one kind) as one row: every pick once, the first row's Fix.
PhysicsProblem MergedProblem(std::span<const PhysicsProblem> rows);

} // namespace whiteout::flakes::edit
