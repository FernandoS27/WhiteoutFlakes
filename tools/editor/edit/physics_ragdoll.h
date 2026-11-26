#pragma once

// ============================================================================
// The Ragdoll tab's builder (EDIT_MODE_PHYSICS_REDESIGN.md §8): a ragdoll made
// from the bones picked, and adapted when they change.
//
//  - *Select figure* picks the bones *Ragdoll from rig* has always used, so
//    Build on them makes that ragdoll again (§8.2; the parity gate G-R2);
//  - Build makes a rig of them, as the recipe says (§8.3);
//  - Update compares a rig's members with the points and changes only what
//    changed, leaving locked records alone (§8.4, §8.7);
//  - *Planned* is Update's or Build's dry run, with the shapes it would make
//    or remove (§8.1).
//
// Each reads the model's nodes and skin and writes only its physics, so the
// dry run runs the same code on a copy of the physics alone. Device-free.
// ============================================================================

#include "edit/physics_edits.h"
#include "edit/physics_select.h"
#include "whiteout/flakes/types.h"

#include <span>
#include <vector>

namespace whiteout::flakes::edit {

/// §8.2: the figure's links -- less the clavicles, and a torso bone shorter
/// than 12% of the figure when the recipe folds short links -- and the props
/// the figure carries, when it welds them.
std::vector<u32> SelectFigure(const wem::Model& model, const wem::RagdollRecipe& recipe);

/// A shape a plan would make, or remove, on @p node: what the view draws dim.
struct PlannedShape {
    wem::PhysicsShape shape;
    u32 node = wem::kInvalidNode;
    bool removal = false;
};

/// What Apply would do, and did (§8.1's *Planned*).
struct RagdollPlan {
    u32 added = 0;
    u32 removed = 0;
    u32 refitted = 0;
    u32 rejoined = 0;
    /// Locked records a whole-ragdoll change left alone (§8.7).
    u32 lockedKept = 0;
    /// Locked joints rebuilt anyway, their holder gone (§8.4).
    u32 lockedRebuilt = 0;
    /// Props whose holder is not a point (§8.3, step 6).
    u32 propsLeftOut = 0;
    /// The model's own bodies, held by no ragdoll, it would take in: under
    /// StarCraft II they stop switching themselves
    /// (EDIT_MODE_PHYSICS_MODES_REDESIGN.md §5.6).
    u32 adopted = 0;
    std::vector<PlannedShape> shapes;

    bool Empty() const {
        return added == 0 && removed == 0 && refitted == 0 && rejoined == 0;
    }
};

/// Build's dry run into a new rig when @p rig is 0, else Update's of @p rig.
RagdollPlan PlanRagdoll(const wem::Document& document, u32 model, u32 rig, std::span<const u32> bones,
                        const wem::RagdollRecipe& recipe);

/// §8.3: a rig named @p rigName starting @p start, a body on each of
/// @p bones, each joined to its nearest ancestor among them; a prop welded to
/// what holds it. @p made receives the new records' ids.
PhysicsEdit BuildRagdoll(wem::Document& document, u32 model, std::span<const u32> bones,
                         const wem::RagdollRecipe& recipe, wem::RigStart start, const char* rigName,
                         std::vector<u32>* made, RagdollPlan* summary = nullptr);
/// §8.4: rig @p rig made to match @p bones and @p recipe. Nothing changed is
/// an empty edit.
PhysicsEdit UpdateRagdoll(wem::Document& document, u32 model, u32 rig, std::span<const u32> bones,
                          const wem::RagdollRecipe& recipe, RagdollPlan* summary = nullptr);

/// §8.5's commands. *Add* and *Remove* are Update over the rig's bones with
/// @p bones added or taken away; *Refit all* refits every unlocked member in
/// its own kind.
PhysicsEdit AddToRagdoll(wem::Document& document, u32 model, u32 rig, std::span<const u32> bones);
PhysicsEdit RemoveFromRagdoll(wem::Document& document, u32 model, u32 rig, std::span<const u32> bones);
PhysicsEdit RefitAll(wem::Document& document, u32 model, u32 rig);
/// The rig, its bodies and every joint on them.
PhysicsEdit DeleteRagdoll(wem::Document& document, u32 model, u32 rig);
/// Shift+B, which only ever adds (§8.5): with no ragdoll, Build from
/// @p bones, or from *Select figure* when there are none; else *Add to
/// ragdoll*. A rig with no members is no ragdoll yet: it is filled as a new
/// one would be.
PhysicsEdit GrowRagdoll(wem::Document& document, u32 model, u32 rig, std::span<const u32> bones,
                        const char* rigName, std::vector<u32>* made);

/// §8.5's commands, as the ribbon, the wheel and Shift+B name them.
enum class RagdollCommand : u8 {
    Grow,         ///< Shift+B: only ever adds.
    SelectFigure, ///< The figure's bones, as the points.
    FromFigure,   ///< The ragdoll made from the figure: Build, or Update.
    New,          ///< Build into a new rig, even when one exists.
    RefitAll,
    Add,
    Remove,
    FromPicks,    ///< The ragdoll made from the picked bones: Build, or Update.
    Delete,       ///< The rig, its bodies and every joint on them.
};

/// *Ragdoll from rig*: Build over *Select figure*, on death, with the default
/// recipe.
PhysicsEdit RagdollFromRig(wem::Document& document, u32 model, const char* rigName, std::vector<u32>* made);

/// The bones of rig @p rig's members, in its order.
std::vector<u32> RagdollBones(const wem::Model& model, u32 rig);
/// "The ragdoll" when none is chosen (§8.5): the On-death rig, else the first;
/// 0 when there is none.
u32 DefaultRagdoll(const wem::PhysicsSet& physics);
/// The ragdoll the Ragdoll tab's @p chosen names (`PhysicsViewOptions::ragdoll`):
/// that rig while it is one, 0 for *New*, else `DefaultRagdoll`.
u32 ChosenRagdoll(const wem::PhysicsSet& physics, u32 chosen);
/// @p bones as bone picks: the points (§8.1).
std::vector<PhysicsPick> PointPicks(std::span<const u32> bones);

} // namespace whiteout::flakes::edit
