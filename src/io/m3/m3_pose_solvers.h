#pragma once

/// @file m3_pose_solvers.h
/// @brief StarCraft II's live post-skeleton solvers: terrain foot IK
///        (`IKJT`), the turret (`PATU`), and the billboards it runs after both.
///
/// Both **compose a delta onto the animated pose** rather than replacing it —
/// that is the whole point of running after the sampler, and it is why neither
/// claims its bones. SC2 marks an IK chain with runtime-bone bit 5, which
/// explicitly does not suppress sampling; only look-at, actor-side turrets and
/// ragdoll use the bit-0 claim (SC2_ANIM_RE §4c).
///
/// What is faithful here and what is not:
///
/// - The IK goal follows `CJTIKSolver_ComputeGroundGoal` as decompiled
///   (SC2 `0x10281C230`): the signed search window, the second probe at the
///   effector mirrored through its parent, `fmaxf` of the two, the goal's
///   height kept relative to the model node, the midpoint slide, the
///   rate limit and the tolerance skip.
/// - The CCD loop keeps `CJTIKSolver_IterateCCD`'s shape — bounded iterations,
///   a damped angular step, an early-out on squared error — and solves in the
///   plane through effector/mid/root as the binary does. It does *not* keep the
///   binary's gain constant; see `kStepDamping` for why that is a deliberate
///   deviation rather than an oversight.
/// - The turret follows `CTurretSolver_ComputeAimRotation` (SC2 4.8
///   `0x102A310E0`) and its two helpers, read 2026-10-15
///   (EDIT_MODE_SC2_PROFILE_PLAN.md S7.6). The record's matrix rows are the
///   turret's forward, side and up, in the bone's frame; the target is taken
///   into that frame; the yaw and pitch weights blend how much of each turn
///   is taken; the limits clip the aim against four planes where
///   `yawLimited` / `pitchLimited` set bit 1, a pair at 0 holding that axis
///   still. The aim is turned onto the animated rotation as yaw then pitch,
///   the roll the binary corrects away never made. Not reproduced:
///   `PreSolve`'s re-expression of the rows through the record's two
///   quaternions (exact while the bone holds its rest rotation), the turn
///   rate, which is the actor's game data (`kViewerTurnRate` stands in), and
///   the 1024-entry easing table, for which a smoothstep stands in.
/// - A stage that moves a bone carries the bones below it (pose_stage.h),
///   as StarCraft II's node walk re-composes them from their locals.
///
/// Neither runs unless the host supplies its input — no ground query means no
/// IK, no aim target means the turret converges back to its animation. That is
/// also SC2's behaviour: IK is gated on a world flag, not on the model.

#include "whiteout/flakes/pose_stage.h"
#include "whiteout/flakes/types.h"

#include <whiteout/models/m3/structures.h>

#include <span>
#include <utility>
#include <vector>

namespace whiteout::flakes::io {

/// @brief `IKJT` — plants a chain's effector on the ground.
class M3JtIkStage final : public renderer::animation::IPoseStage {
public:
    /// @param chain Bone indices from root to effector, in that order.
    /// @param searchUp   IKJT raycastUp: how far above a probe a surface may be.
    /// @param searchDown IKJT raycastDown, the chunk's SIGNED offset (shipped
    ///                   content stores -4 or -3): the window is
    ///                   `[ref + searchDown, ref + searchUp]`, and a miss falls
    ///                   back to `ref + searchDown`.
    M3JtIkStage(std::vector<i32> chain, f32 searchUp, f32 searchDown, f32 maxSpeedPerFrame30,
                f32 tolerance)
        : chain_(std::move(chain)), searchUp_(searchUp), searchDown_(searchDown),
          maxSpeedPerFrame30_(maxSpeedPerFrame30), tolerance_(tolerance) {}

    void Run(renderer::model::FrameState& fs,
             const renderer::animation::PoseStageContext& ctx) override;

    /// @brief Iteration cap, matching `solver+144`'s default of 100.
    static constexpr i32 kMaxIterations = 100;

    /// @brief How much of each pass's angular error a joint takes.
    ///
    /// **Not** the binary's `solver+148` gain of 0.01. That constant scales an
    /// error term whose units were never read — `CJTIKSolver_IterateCCD`'s body
    /// is listed as skimmed in SC2_ANIM_RE §11 — and taking it as a fraction of
    /// the joint angle does not converge inside 100 iterations, which shows up
    /// as feet hovering short of the ground. So the damping is ours: enough to
    /// spread the correction along the chain rather than folding it at one
    /// joint, and enough to converge well inside the cap.
    ///
    /// The converged pose is the goal either way; what differs from SC2 is the
    /// path taken to it, and how the bend is distributed. Reproducing that
    /// exactly needs the error metric read properly, not a tuned guess.
    static constexpr f32 kStepDamping = 0.5f;

private:
    std::vector<i32> chain_;
    f32 searchUp_ = 0.0f;
    f32 searchDown_ = 0.0f;
    f32 maxSpeedPerFrame30_ = 0.0f;
    f32 tolerance_ = 0.0f;

    /// @brief Last frame's goal Z, which the rate limit is measured from.
    ///        Unset until the first solve, so the first frame snaps.
    bool haveGoal_ = false;
    f32 goalZ_ = 0.0f;
};

/// @brief `PATU` — aims one bone at the host's target, in yaw and pitch.
class M3TurretStage final : public renderer::animation::IPoseStage {
public:
    /// @brief How fast the viewer swings a turret, radians a second. The game
    ///        takes it from the actor's data, which no model holds.
    static constexpr f32 kViewerTurnRate = 3.14159265f;

    M3TurretStage(i32 bone, const ::whiteout::m3::TurretBehavior& record, f32 turnRatePerSec = kViewerTurnRate);

    void Run(renderer::model::FrameState& fs,
             const renderer::animation::PoseStageContext& ctx) override;

    /// @brief The aim @p direction (the bone's frame, unit) weighed and
    ///        clipped as the binary does, as yaw and pitch in the turret's
    ///        frame. Exposed for the tests.
    std::pair<f32, f32> Demand(const Vector3f& direction) const;

private:
    i32 bone_ = -1;
    /// The record's rows, orthonormal: forward, side, up.
    Vector3f forward_{1.0f, 0.0f, 0.0f};
    Vector3f side_{0.0f, 1.0f, 0.0f};
    Vector3f up_{0.0f, 0.0f, 1.0f};
    bool yawLimited_ = false;
    f32 yawMin_ = 0.0f;
    f32 yawMax_ = 0.0f;
    f32 yawWeight_ = 1.0f;
    bool pitchLimited_ = false;
    f32 pitchMin_ = 0.0f;
    f32 pitchMax_ = 0.0f;
    f32 pitchWeight_ = 1.0f;
    f32 turnRate_ = kViewerTurnRate;

    /// @brief Where the turret points now, yaw and pitch in its frame.
    ///        Swung toward the demand so it turns rather than snapping, and
    ///        toward zero when nothing is aiming — which is what makes a turret
    ///        drift back into its animation.
    f32 yaw_ = 0.0f;
    f32 pitch_ = 0.0f;
    bool haveAngle_ = false;
};

/// @brief `BBSC` again after the solvers, the order StarCraft II draws in
///        (`CBBSolver::Solve` is a stub; the draw-prep pass faces them): a
///        billboarded bone under one a solver turned faces the camera again,
///        and its subtree follows. A child bone's only — a root-level one has
///        no parent a solver moves, and `Evaluate` already faced it.
class M3BillboardStage final : public renderer::animation::IPoseStage {
public:
    struct Entry {
        i32 bone = -1;
        i32 parent = -1;
        ::whiteout::m3::BillboardBehavior record;
    };
    explicit M3BillboardStage(std::vector<Entry> entries) : entries_(std::move(entries)) {}

    void Run(renderer::model::FrameState& fs,
             const renderer::animation::PoseStageContext& ctx) override;

private:
    std::vector<Entry> entries_;
};

/// @brief Every bone below one in @p moved carried with it: a bone takes its
///        nearest moved ancestor's change, from the world @p moved holds for
///        it to the one @p fs holds now. Bones in @p moved are left as they
///        are.
void M3CarryDescendants(renderer::model::FrameState& fs, std::span<const i32> parents,
                        std::span<const std::pair<i32, Matrix44f>> moved);

/// @brief Smoothstep in place of the binary's 1024-entry easing table.
f32 M3TurretEase(f32 t);

/// @brief Rotate @p v about @p axis (unit) by @p radians. Rodrigues.
Vector3f M3RotateAboutAxis(const Vector3f& v, const Vector3f& axis, f32 radians);

} // namespace whiteout::flakes::io
