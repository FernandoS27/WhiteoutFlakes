#pragma once

// ============================================================================
// The Physics workspace's Problems (EDIT_MODE_PHYSICS_REDESIGN.md §15): what
// makes a ragdoll misbehave, found once per edit generation, each row naming
// the records it is about and the command that fixes it, where there is one.
// The library's own physics checks and each target's are rows too.
//
// Device-free: the Edit tab lists them, the list window filters by them.
// ============================================================================

#include "edit/anim_edits.h"
#include "edit/physics_edits.h"
#include "edit/physics_select.h"
#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/diagnostics.h>

#include <span>
#include <string>
#include <vector>

namespace whiteout::flakes::edit {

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
};

/// Every row for model @p model, errors first. @p recording, Simulate's run
/// of a clip, adds what only a run tells: a fracture still moving at its end.
std::vector<PhysicsProblem> FindProblems(const wem::Document& document, u32 model,
                                         const wem::BakeRun* recording = nullptr);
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

/// A kind's title, for the Edit tab's header over its rows when there are
/// several; null for the library's rows, each its own sentence.
const char* ProblemKindKey(ProblemKind kind);
/// Whether rows with @p fix can be fixed as one over all their picks. Join's
/// cannot: *Join the N selected* over bodies from all over the figure would
/// chain them to each other.
bool FixesTogether(ProblemFix fix);
/// @p rows (one kind) as one row: every pick once, the first row's Fix.
PhysicsProblem MergedProblem(std::span<const PhysicsProblem> rows);

} // namespace whiteout::flakes::edit
