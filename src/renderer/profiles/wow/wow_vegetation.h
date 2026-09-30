#pragma once

// ============================================================================
// World of Warcraft 12.1's vegetation phantom (PHYT 2, bone 0x200000): the
// plant's bones pushed aside by units walking through it, then relaxing with an
// overshoot. `PhysicsPhantom_Update` (0x14197C6C0), M2_FLAGS_RE.md §4.8a.
//
// The viewer's pushers are its other WoW actors, standing in for 12.1's unit
// character phantoms. Every bone ≥ 1 is claimed with a translation-only offset,
// and the adapter composes `palette = local + offset` with the parent discarded.
// ============================================================================

#include "whiteout/flakes/pose_stage.h"
#include "whiteout/flakes/types.h"

#include <memory>
#include <vector>

namespace whiteout {
namespace m2 {
struct Model;
}
} // namespace whiteout

namespace whiteout::flakes::renderer::profiles::wow {

/// `PHYV`: the six `physVeg*` values, in 12.1's registration order.
struct VegetationTuning {
    f32 posMaxPush = 1.25f;
    f32 posPushAmt = 0.25f; ///< a fraction of the target, per FRAME
    f32 posRelaxSpeed = 8.0f;
    f32 velMaxPush = 0.1f;
    f32 velSpeed = 20.0f;
    f32 minPushDist = 8.0f; ///< yd², horizontal, to the model origin
};

/// One bone's 44-byte interaction record.
struct VegetationBone {
    Vector3f dir{0.0f, 0.0f, 0.0f};
    f32 relaxPhase = 0.0f;
    f32 swayPhase = 0.0f;
    Vector3f swayDir{0.0f, 0.0f, 0.0f};
    f32 amount = 0.0f;
    u32 state = 0; ///< 0 idle, 1 push, 2 relax
    Vector3f offset{0.0f, 0.0f, 0.0f};
};

/// What one frame's pushers add up to, in yards: their mean position, how many
/// there are, and the velocity of the first one moving.
struct VegetationPush {
    Vector3f meanPosition{0.0f, 0.0f, 0.0f};
    u32 count = 0;
    Vector3f velocity{0.0f, 0.0f, 0.0f};
};

/// @brief One bone, one frame. @p boneWorld is the bone's world matrix in yards
///        with row 3 at its animated pivot; @p origin the model's.
void StepVegetationBone(VegetationBone& bone, const VegetationTuning& t,
                        const VegetationPush& push, const Matrix44f& boneWorld,
                        const Vector3f& origin, f32 dtSeconds);

class WowVegetationStage final : public animation::IPoseStage {
public:
    WowVegetationStage(const ::whiteout::m2::Model& model, const VegetationTuning& tuning);

    void Run(model::FrameState& fs, const animation::PoseStageContext& ctx) override;
    std::vector<animation::BoneClaim> Claims() const override;
    bool NeedsHostInputs() const override {
        return false;
    }

    const std::vector<VegetationBone>& Bones() const noexcept {
        return bones_;
    }

private:
    VegetationTuning tuning_;
    Vector3f halfExtents_{0.0f, 0.0f, 0.0f};
    std::vector<Vector3f> pivots_;
    std::vector<VegetationBone> bones_; ///< index 0 is the root and never pushed
};

/// @brief The stage 12.1's `CM2Model_CreatePhysicsObject` builds for PHYT 2: it
///        needs global 0x20 and a PHYV block. Null otherwise.
std::unique_ptr<animation::IPoseStage> CreateWowVegetationStage(const ::whiteout::m2::Model& model);

} // namespace whiteout::flakes::renderer::profiles::wow
