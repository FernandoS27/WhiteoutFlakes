#pragma once

// ============================================================================
// Look (EDIT_MODE_SC2_EFFECTS_PLAN.md X5, D§6-§7): a StarCraft II particle at
// three moments of its base flight -- birth, the size's mid time, death --
// built as the runtime builds it: the element `InitSpawned` makes of the record
// (its randoms off), through `CpuVertexBody` and the shader's `ExpandQuad` for
// the view; and a model particle placed by `ModelParticlePose`.
// ============================================================================

#include "edit/effect_gizmo_math.h"
#include "whiteout/flakes/types.h"

#include <array>

namespace whiteout::flakes::edit {

struct Sc2LookSample {
    /// A fraction of the life, and its seconds.
    f32 age = 0.0f;
    f32 time = 0.0f;
    /// Render space: the centre, the quad's four corners as the shader lays
    /// them, its colour, its angle (radians, as the shader turns it) and its
    /// half extent.
    Vector3f centre{0, 0, 0};
    std::array<Vector3f, 4> corners{};
    Vector4f colour{1, 1, 1, 1};
    f32 angle = 0.0f;
    f32 size = 0.0f;
    /// A model particle's placement: its axes, scaled, and its position.
    Matrix44f model = Matrix44f::identity();
};

/// What Look is drawn against: the matrix the runtime gave the emitter, render
/// units per SC2 unit, the view, and the base flight in render space with the
/// frame it was drawn in.
struct Sc2LookView {
    Matrix44f frame = Matrix44f::identity();
    f32 hostUnit = 1.0f;
    Matrix44f worldToView = Matrix44f::identity();
    Basis basis;
    Sc2Flight flight;
};

/// Birth, the size's mid time, death.
std::array<Sc2LookSample, 3> Sc2LookSamples(const wem::Sc2ParticleEmitterPayload& p, const Sc2LookView& view);

/// The keys one particle carries as the runtime stores them (X5, X6): the
/// element `InitSpawned` makes of @p p at a fixed seed with its randoms off,
/// a Bezier channel's keys converted first as the tick converts them (against
/// the size's mid time, all three channels), decoded from its 16-bit lanes:
/// half sizes in 256ths, turns in 32nds, colours in bytes. @p randomEnds: the
/// random keys in their place, the far end of each range.
struct Sc2ElementKeys {
    std::array<f32, 3> halfSize{};
    std::array<f32, 3> turn{};
    std::array<Vector4f, 3> colour{};
    /// A key past what its 16 bits hold, which the element wraps.
    bool sizeWraps = false;
    bool turnWraps = false;
};
Sc2ElementKeys Sc2ElementKeysOf(const wem::Sc2ParticleEmitterPayload& p, bool randomEnds = false);

/// A model particle's element in SC2 units, as E-S1 hands it back.
struct Sc2ModelState {
    Vector3f position{0, 0, 0};
    Vector3f velocity{0, 0, 0};
    Vector3f orientVec{0, 0, 0};
    Vector3f spawnOrigin{0, 0, 0};
    Vector3f spinAxis{0, 0, 0};
    f32 birthTime = 0.0f;
    f32 deathTime = 1.0f;
    f32 emitterTime = 0.0f;
};
/// Its child's placement in render space, by the runtime's pose: what Look
/// draws a model sample with, and what G-X5's gate holds it to.
Matrix44f Sc2ModelPlacement(const wem::Sc2ParticleEmitterPayload& p, const Matrix44f& frame, f32 hostUnit,
                            const Sc2ModelState& state);

} // namespace whiteout::flakes::edit
