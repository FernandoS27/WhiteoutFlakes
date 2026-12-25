#pragma once

#include "renderer/particle/base/particle2_emitter.h"
#include "renderer/particle/output/particle_material.h"
#include "types.h"
#include "whiteout/flakes/types.h"

#include <vector>

namespace whiteout::flakes::renderer::sc2 {
struct M3WorldVertex;
}

namespace whiteout::flakes::renderer::particle {

struct D3VertexStream;
struct D4ParticleVertex;
struct D4GameParticleVertex;
struct D4GameTrailVertex;
struct D4GameDecal;

/// What a builder needs besides the emitter. Particles take their fog in the
/// shader (`bls::DrawFogMode`), never here.
struct BuildGeometryInput {
    const Matrix44f* worldToView = nullptr;
    /// @brief See @ref ParticleStreams::parallelView.
    bool parallelView = false;

    /// @brief Where a refraction or multi-texture emitter's two extra UV sets go:
    ///        `(uv1.xy, uv2.xy)` per vertex, in lockstep with @p out. Null for an
    ///        ordinary emitter; a layered one built with it null still makes its
    ///        quads, just not shadeable as layers. See M2_REFRACTION_DESIGN.md
    ///        and M2_MULTITEX_DESIGN.md.
    std::vector<Vector4f>* extraUV = nullptr;
    /// @brief Beside @ref extraUV, a multi-texture emitter's alpha cutoff per
    ///        vertex (EXPT/EXP2, per particle over its life; the client's
    ///        TEXCOORD1.x). Null leaves it out.
    std::vector<f32>* cutoff = nullptr;
    /// @brief Beside @ref extraUV, each vertex's soft-fade scale (12.1's `p.w`,
    ///        in renderer units). Null leaves it out.
    std::vector<f32>* softScale = nullptr;

    /// @brief Where a Diablo III particle's baked texcoords and second colour
    ///        go, index-parallel with @p out — the caller keeps them level (see
    ///        `D3VertexStream`).
    ///
    /// Null for every other dialect, and a D3 emitter built with it null still
    /// produces its quads; they just sample every layer at the raw quad uv.
    D3VertexStream* d3 = nullptr;

    /// @brief Where a StarCraft II emitter writes its quads INSTEAD of @p out:
    ///        the M3 material's own vertex, shading frame and all
    ///        (SC2_RENDER_PLAN.md D1). Null builds `renderer::Vertex` quads,
    ///        which is what the BLS fallback draws.
    std::vector<::whiteout::flakes::renderer::sc2::M3WorldVertex>* sc2 = nullptr;

    /// @brief Where a Diablo IV emitter with its particle program writes its
    ///        quads INSTEAD of @p out (d4_vfx_particle.slang's vertex). Null
    ///        builds `renderer::Vertex` quads for the shared program.
    std::vector<D4ParticleVertex>* d4 = nullptr;
    /// @brief Where it writes the game's own vertex instead, five a quad and
    ///        expanded by the fan, for the module's particle program.
    std::vector<D4GameParticleVertex>* d4Game = nullptr;
    /// @brief A trail's or rope's game vertex, its triangles expanded.
    std::vector<D4GameTrailVertex>* d4GameTrail = nullptr;
    /// @brief Where a decal's material has it write a record a particle
    ///        instead, in place of its quads.
    std::vector<D4GameDecal>* d4GameDecals = nullptr;
    /// See @ref ParticleStreams::viewToClip.
    const Matrix44f* viewToClip = nullptr;
    i32 targetWidth = 0, targetHeight = 0;
};

/// Where the Warcraft III build draws @p p: a model-space emitter's particle
/// moved into the world, then out of the emitter's coordinate space.
void ResolveParticleWorld(const Emitter2& emitter, const Particle2& p, Vector3f& outPos, Vector3f& outVel);

i32 BuildEmitterGeometry(const Emitter2& emitter, const BuildGeometryInput& in,
                         std::vector<Vertex>& out);

/// @brief The 128-entry twinkle table, one copy for the whole process.
///
/// Exposed because model particles twinkle too, and they are placed by the
/// emitter rather than built here — two tables would blink out of step.
const f32* TwinkleTable();

/// @brief Twinkle index for one particle: `(seed + age*speed) & 0x7F`.
u32 TwinkleIndex(u16 seed, f32 age, f32 twinkleSpeed);

} // namespace whiteout::flakes::renderer::particle
