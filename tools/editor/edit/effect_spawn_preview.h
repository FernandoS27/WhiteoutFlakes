#pragma once

// ============================================================================
// Where a StarCraft II mesh emitter's particles land (EDIT_MODE_SC2_EFFECTS_PLAN.md
// X3, D§3.5): each source triangle's share of them by the runtime's own rule
// (`SampleMeshSurface`). A triangle is picked by index, a point on it, and the
// point kept against its red; the 32nd try is kept whatever its red. Shape's
// Density view draws it, and G-X9 holds it to the runtime's histogram.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <span>
#include <vector>

namespace whiteout::models::wem {
struct Sc2ParticleEmitterPayload;
}

namespace whiteout::flakes::edit {

namespace wem = ::whiteout::models::wem;

/// One source triangle: its corners anywhere, and each corner's red (255 where
/// the mesh has no colour, as the runtime reads it).
struct SpawnTriangle {
    Vector3f p[3];
    u8 red[3] = {255, 255, 255};
};

struct SpawnDensity {
    /// Of all particles, each triangle's.
    std::vector<f32> share;
    /// Its share per unit of area over the source's (all of them over all
    /// the area): 1 is average.
    std::vector<f32> density;
    f32 densest = 0.0f;
    u32 densestTriangle = 0;
};
SpawnDensity SpawnDensityOf(std::span<const SpawnTriangle> triangles);

/// A source whose densest triangle takes more than this is warned (D§3.5).
inline constexpr f32 kDenseWarning = 4.0f;

/// One launch as the runtime makes it (X4, D§4.3): `InitSpawned` on the
/// record at a fixed seed, so Direction's arrows hold still while the user
/// works and change only when the record does. In the emitter's frame and the
/// record's units; a Mesh shape's where its triangles are.
struct SpawnSample {
    Vector3f position{0, 0, 0};
    Vector3f velocity{0, 0, 0};
    f32 life = 0.0f;
    f32 mass = 1.0f;
};
inline constexpr u32 kSpawnSamples = 24;
inline constexpr u32 kMeshSpawnSamples = 64;
/// @p p's launches at rest, its waves unarmed; @p mesh is a Mesh shape's
/// triangles. @p count 0 takes 24, or 64 for a mesh.
std::vector<SpawnSample> SpawnSamplesOf(const wem::Sc2ParticleEmitterPayload& p,
                                        std::span<const SpawnTriangle> mesh = {}, u32 count = 0);

} // namespace whiteout::flakes::edit
