#pragma once

// ============================================================================
// Overwatch's partial ragdoll on Snowball, which is Domino, the game's engine:
// hair, straps and coat tails that swing on a body its clips move.
//
// Each bone the model has a shape for is one body. A kinematic one goes where
// the clip has its bone; a dynamic one hangs from it by the model's joints,
// whose angles are from the bind pose. Every entity has a world of its own with
// nothing else in it, so a strap meets the body's own shapes and no ground.
//
// A shape may belong to a part of the model, and is there while that is shown. A
// clip may pose what else swings: FrameState::heldNodes are such bones, whose
// bodies follow it until it lets go of them.
//
// Read in the game's client (2026-12): the body's drive at 0x142C92670, the
// joints at 0x1420BD28D, the step at 0x1420BFFC0, what the bones take from it at
// 0x142C953A0.
//
// Not here: the whole ragdoll, which a death starts, and the entity's scale.
// Compiled only under WDX_ENABLE_PHYSICS.
// ============================================================================

#include "whiteout/flakes/pose_stage.h"
#include "whiteout/flakes/types.h"

#include <functional>
#include <memory>
#include <span>
#include <vector>

namespace whiteout::models::ow {
struct Ragdoll;
struct Skeleton;
} // namespace whiteout::models::ow

namespace whiteout::flakes::renderer::profiles::overwatch {

/// @brief One entity's rig, all of which outlives the stage. Bone b of @ref skeleton is
///        node @ref firstNode + b, and is at @ref binds[b] at rest, in the renderer's space.
struct OwRigSource {
    const models::ow::Ragdoll* ragdoll = nullptr;
    const models::ow::Skeleton* skeleton = nullptr;
    std::span<const Matrix44f> binds;
    i32 firstNode = 0;
    f32 inheritedMotion = 0.0f; ///< Of models::ow::RagdollSettings,
    f32 settleSeconds = 0.0f;   ///< and this.
    /// Which of the model's parts are shown now, as RagdollShape::parts has them; null: all.
    std::function<u64()> shownParts;
};

/// @brief The stage that swings the partial rigs of @p sources; null when none has one.
std::unique_ptr<animation::IPoseStage> CreateOwPhysicsStage(std::vector<OwRigSource> sources);

} // namespace whiteout::flakes::renderer::profiles::overwatch
