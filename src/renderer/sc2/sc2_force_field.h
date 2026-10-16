#pragma once

// ============================================================================
// StarCraft II force fields (`FOR_`) on particles and ribbons: the per-tick
// collection `CElementBased::Tick` makes and the kernel `SimulateParticles`,
// `Simulate_Type4` and `Simulate_Spline` run per element (SC2_RENDER_PLAN.md
// Phase 12, D4). Gated by OP16 (the kernel) and OP16b (the collection).
//
// Everything is in SC2 units, as the emitter's own runtime is. The arithmetic
// is the binary's, operation for operation, including its quirks: a local
// emitter's records move into emitter space while the kernel keeps reading the
// field's WORLD axes, a cylinder's top never moves at all, and a box vortex
// pushes as a radial field does.
// ============================================================================

#include "renderer/sc2/sc2_constants.h"
#include "renderer/sc2/sc2_newton.h"
#include "whiteout/flakes/types.h"

#include <array>
#include <map>
#include <span>
#include <vector>

namespace whiteout::flakes::renderer::sc2 {

using whiteout::Vector3f;

/// `FOR_+0`, `+4` and `+16`, as the kernel switches on them.
enum class ForceKind : u32 { Directional = 0, Radial = 1, Drag = 2, Vortex = 3 };
enum class ForceVolume : u32 { Sphere = 0, Cylinder = 1, Box = 2, Hemisphere = 3, Cone = 4 };
enum ForceFieldFlag : u32 {
    kForceFalloff = 0x1,
    kForceHeightGradient = 0x2,
    kForceUnbounded = 0x4,
    /// `ApplyForceFieldIfEnabled`'s gate: without it a collected field takes a
    /// place and pushes nothing.
    kForceAffectsParticles = 0x8,
};

/// A world field must lie within its width plus this of the emitter (`nearZ`).
inline constexpr f32 kWorldFieldReach = 10.0f;
/// `|strength|` at or below this keeps a field out of the local list.
inline constexpr f32 kForceStrengthEpsilon = 1.1920929e-7f;
inline constexpr u32 kMaxCollectedFields = 8;

/// One `CForceField` this frame: its record's words and its sampled channels.
struct ForceFieldInstance {
    u32 type = 0;     ///< @ref ForceKind (raw, as `FOR_+0`).
    u32 shape = 0;    ///< @ref ForceVolume.
    u32 flags = 0;    ///< @ref ForceFieldFlag.
    u32 channels = 0; ///< Matched against an emitter's mask.
    /// `CForceField+96..+108`. Width, height and length read zero while the
    /// strength is within @ref kForceStrengthEpsilon of zero, as the field's
    /// own update leaves them.
    f32 strength = 0.0f, width = 0.0f, height = 0.0f, length = 0.0f;
    /// The field's bone, row-major, in SC2 units.
    std::array<f32, 16> world = kIdentityMat16;
};

/// One 40-byte record of the collected list: what the collection derived
/// from the field's frame, read by the kernel beside the field itself.
struct CollectedField {
    const ForceFieldInstance* field = nullptr;
    /// The unit axis; for a Directional sphere and for any box, times the
    /// strength. A sphere of another kind is not written.
    Vector3f direction{0, 0, 0};
    /// The field's origin; a cylinder's base, a height below it.
    Vector3f position{0, 0, 0};
    /// A cylinder's top, a height above the origin.
    Vector3f top{0, 0, 0};
    f32 widthSq = 0.0f;
};

struct CollectedFields {
    u32 count = 0;
    std::array<CollectedField, kMaxCollectedFields> fields{};

    std::span<const CollectedField> Active() const {
        return {fields.data(), count};
    }
};

/// `CElementBased_CollectForceFields` (`0x1028113A0`) and the move `Tick`
/// makes after it. @p local is the emitter's own model's list, @p world what
/// the scene search returns (every field, the emitter's own included; the
/// search's own 10-unit query is not modelled, only its distance test).
/// @p mask is the fallback channel pair (`+0x128`), @p worldSearch
/// `stateFlags & 2`, @p pos the emitter's world position. A local emitter
/// passes its world matrix as @p targetMatrix: every record's position, and a
/// Directional field's direction, go through its inverse. Up to eight fields,
/// the local ones first.
void CollectForceFields(std::span<const ForceFieldInstance* const> local,
                        std::span<const ForceFieldInstance* const> world, u32 mask,
                        bool worldSearch, const Vector3f& pos,
                        const std::array<f32, 16>* targetMatrix, CollectedFields& out,
                        RsqrtSeedFn seed = HardwareRsqrtSeed);

/// `Tick`'s move of the collected records into a local emitter's space.
void MoveFieldsToEmitterSpace(CollectedFields& fields, const std::array<f32, 16>& emitterWorld);

/// `ApplyForceFieldIfEnabled` (`0x1028022C0`) into the kernel at
/// `0x102811A20`, for one element at @p pos. Directional and Radial add to
/// @p accum; Drag scales @p vel; Vortex replaces @p vel, and inside a sphere
/// also zeroes @p accum, gravity included.
void ApplyForceField(const CollectedField& field, const Vector3f& pos, Vector3f& vel,
                     Vector3f& accum, f32 dt, f32 invMass, RsqrtSeedFn seed = HardwareRsqrtSeed);

/// Every collected field on one element, in list order.
inline void ApplyForceFields(std::span<const CollectedField> fields, const Vector3f& pos,
                             Vector3f& vel, Vector3f& accum, f32 dt, f32 invMass,
                             RsqrtSeedFn seed = HardwareRsqrtSeed) {
    for (const CollectedField& f : fields)
        ApplyForceField(f, pos, vel, accum, dt, invMass, seed);
}

/// The frame's fields by the model that owns them, and the one list the world
/// search walks: every model's, its own included, which is what the game's
/// scene query hands back. An emitter's local list points into its own model's
/// fields, so the search's duplicate test sees the same objects.
class ForceFieldScene {
public:
    /// Replace @p owner's fields. The world list is stale until @ref Rebuild.
    void Set(u32 owner, std::span<const ForceFieldInstance> fields);
    void Remove(u32 owner);
    void Clear();
    /// The world list, in owner order. Pointers into @ref Owned stay valid
    /// until the next @ref Set, @ref Remove or @ref Clear.
    void Rebuild();

    std::span<const ForceFieldInstance> Owned(u32 owner) const;
    std::span<const ForceFieldInstance* const> World() const {
        return world_;
    }

private:
    std::map<u32, std::vector<ForceFieldInstance>> owned_;
    std::vector<const ForceFieldInstance*> world_;
};

} // namespace whiteout::flakes::renderer::sc2
