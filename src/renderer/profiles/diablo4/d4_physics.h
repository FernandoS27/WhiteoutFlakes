#pragma once

// ============================================================================
// Diablo IV rigid bodies: the ragdoll controller's rigs on Snowball, which is
// Domino, D4's engine (D4_PHYSICS_PLAN.md §3).
//
// Two of the controller's four kinds, picked by `tStructure.dwFlags`:
//
//   - **4, the live rig** (kind 3): built at spawn and run for good. Anchor
//     shapes (`dwFlags` bit 0) make kinematic bodies that chase the
//     animation; a constrained chain below a dynamic body, or with
//     constraint flag 0x10, hangs off them. D3's anchored rig, same rule.
//   - **2, the death ragdoll** (kind 1): the host's switch, since a gameplay
//     event starts it. Every shaped bone gets a body, all dynamic unless no
//     shape weighs anything; the motors go limp at once; bones without a body
//     fall back to the reference pose under their parent.
//
// Breakables (0x10, kind 4) and explosions are not built (§5).
// Compiled only under WDX_ENABLE_PHYSICS.
// ============================================================================

#include "whiteout/flakes/pose_stage.h"

#include <memory>
#include <vector>

namespace whiteout::sno::d4 {
struct Appearance;
struct Physics;
} // namespace whiteout::sno::d4

namespace whiteout::flakes::renderer::profiles::diablo4 {

/// @brief The host's death switch, per actor.
struct D4PhysicsControl {
    bool simulating = false;
};

/// @brief What a rig is built from, resolved at load.
struct D4RigSource {
    /// The adapter's (the merged skeleton for a dressed player): it outlives
    /// every stage built from it.
    const sno::d4::Appearance* appearance = nullptr;
    /// The live rig's definition (`snoPartialRagdollPhysics`, else
    /// `snoPhysics`) and the death ragdoll's (`snoPhysics`); null for none.
    std::shared_ptr<const sno::d4::Physics> live;
    std::shared_ptr<const sno::d4::Physics> death;
    std::vector<i32> nodes; ///< The node of each of the appearance's bones, -1 none
    i32 material = 0; ///< `ActorPhysicsData.eMaterial`: a shape's when it names none
    /// The least an anchor closes on the animation each frame:
    /// `clamp(1 - flPartialRagdollResponsiveness, 0, 1)`, 0.5 without the data.
    f32 follow = 0.5f;
};

/// @brief Whether a live rig would have something to move.
bool D4HasLiveRig(const D4RigSource& source);
/// @brief Whether the death switch would have something to drop.
bool D4HasDeathRagdoll(const D4RigSource& source);

/// @brief The stage; null when neither rig exists.
std::unique_ptr<animation::IPoseStage> CreateD4PhysicsStage(D4RigSource source,
                                                            std::shared_ptr<D4PhysicsControl> control);

/// @brief The death switch of an actor's stages, null without one.
D4PhysicsControl* D4PhysicsControlOf(const animation::PoseStageList& stages);

} // namespace whiteout::flakes::renderer::profiles::diablo4
