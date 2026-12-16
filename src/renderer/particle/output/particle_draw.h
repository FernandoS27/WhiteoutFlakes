#pragma once

// ============================================================================
// What one frame's particle build hands the render pipeline: the draw lists,
// and the side streams the dialects whose vertices the shared `Vertex` cannot
// hold write alongside it.
//
// Split out of `particle_service.h` so the pipeline and the shading programs
// name the stream types without seeing the emitter map.
// ============================================================================

#include "renderer/particle/output/particle_material.h"
#include "renderer/particle/output/particle_output.h"
#include "renderer/sc2/sc2_screen_particles.h"
#include "types.h"
#include "whiteout/flakes/model_types.h"
#include "whiteout/flakes/types.h"

#include <functional>
#include <vector>

namespace whiteout::flakes::renderer::sc2 {
struct M3WorldVertex;
}

namespace whiteout::flakes::renderer::particle {

struct EmitterDrawList {
    ModelId model;
    i32 emitterId;
    i32 vertexOffset;
    i32 vertexCount;
    i32 priorityPlane;
    ParticleMaterialDesc material;
    // Emitter origin in world space — sort key for the back-to-front
    // transparent pass (interleaves with geosets/ribbons/corn).
    Vector3f worldOrigin = {0, 0, 0};
    model::M2ParticleSort m2Sort; // WoW's keys read this instead
    /// A StarCraft II screen-space emitter (`PAR_` bits 29/30): the off-screen
    /// list it draws into instead of this pass, and its composite's inputs
    /// (the texture is the pipeline's to fill).
    ::whiteout::flakes::renderer::sc2::Sc2ScreenLayer sc2ScreenLayer =
        ::whiteout::flakes::renderer::sc2::Sc2ScreenLayer::None;
    ::whiteout::flakes::renderer::sc2::Sc2ScreenItem sc2Screen;
};

// One frame's geometry for `CMultiTexParticle` emitters (refraction and
// multi-texture, one instance each). `extraUV` is index-parallel with `vertices`
// and holds the two scrolling layers no shared vertex has room for. Refraction
// leaves the transparent pass; multi-texture only changes shader (see
// `EmitterDesc::refraction`, M2_REFRACTION_DESIGN.md, M2_MULTITEX_DESIGN.md).
struct MultiTexGeometry {
    std::vector<Vertex> vertices;
    std::vector<Vector4f> extraUV;
    /// Multi-texture only: each vertex's alpha cutoff, index-parallel.
    std::vector<f32> cutoff;
    /// Multi-texture only: each vertex's 12.1 `p.w` in renderer units, one
    /// over the distance its alpha fades in against the depth copy.
    std::vector<f32> softScale;
    std::vector<EmitterDrawList> draws;

    void Clear() {
        vertices.clear();
        extraUV.clear();
        cutoff.clear();
        softScale.clear();
        draws.clear();
    }
};

/// The stream interleaved into a consumer's vertex @p V, which names its fields
/// `position`, `color`, `uv0`, `uv1` and `uv2`. The caller checks that the two
/// arrays agree in length.
template <typename V>
void InterleaveMultiTex(const MultiTexGeometry& geo, V* dst) {
    for (usize i = 0; i < geo.vertices.size(); ++i) {
        const Vertex& v = geo.vertices[i];
        const Vector4f& extra = geo.extraUV[i];
        dst[i].position = v.position;
        dst[i].color = v.color;
        dst[i].uv0 = v.uv;
        dst[i].uv1 = {extra.x, extra.y};
        dst[i].uv2 = {extra.z, extra.w};
    }
}

/// @brief Retail's own Diablo III particle vertex (`Particle_WriteQuadVertices`),
///        56 bytes, which the reconstructed `vs_legacy` particle programs read
///        element for element: the corner in the quad's own frame, the two
///        colours, a packed uv per set, the packed orientation, and the centre.
struct D3RetailParticleVertex {
    Vector3f corner;
    u8 color0[4];      ///< rgb, and the opacity byte
    u8 color1[4];      ///< ch6 in every lane
    u8 uv[4][4];       ///< per uv set: u then v, 8.8 fixed point over [-64, 64)
    u8 orientation[4]; ///< the quaternion as `(q * 0.5 + 0.5) * 255.99`
    Vector4f centre;   ///< .xyz the particle (with its sway on the far corners), .w its spin
};
static_assert(sizeof(D3RetailParticleVertex) == 56, "the retail particle vertex is 56 bytes");

/// @brief What a Diablo III particle vertex carries that the shared one cannot:
///        four baked per-stage texcoords and a second colour (channel 6,
///        `arAlphaPath`, read only by the erosion tail).
///
/// Index-parallel with the ORDINARY vertex stream, every array kept its length,
/// so a draw's `vertexOffset` indexes all of them. Baked per vertex because the
/// stage transforms are per particle. M2_PARTICLE_DESIGN.md §11.11.
struct D3VertexStream {
    std::vector<Vector4f> uv01; ///< uv set 0 in .xy, set 1 in .zw
    std::vector<Vector4f> uv23;
    std::vector<f32> color1; ///< ch6, the erosion tail's exponent scale
    /// The same vertices in retail's own form, for the retail programs.
    std::vector<D3RetailParticleVertex> retail;

    bool Empty() const {
        return uv01.empty();
    }
    void Clear() {
        uv01.clear();
        uv23.clear();
        color1.clear();
        retail.clear();
    }
    /// Every array to @p n entries — the one place they are levelled, so no
    /// caller can level some and forget the rest. A vertex no D3 emitter wrote
    /// samples its layers at the raw quad uv, erodes nothing, and in retail
    /// form is a zero-area corner.
    void LevelTo(usize n) {
        uv01.resize(n);
        uv23.resize(n);
        color1.resize(n, 1.0f);
        retail.resize(n, D3RetailParticleVertex{});
    }
};

/// @brief A Diablo IV particle's vertex for its own program
///        (d4_vfx_particle.slang): the game's 116-byte vertex
///        (`sParticleBillboardGenerateVertexData`) with its quad expanded,
///        which the game's vertex program does and the build does here.
struct D4ParticleVertex {
    Vector3f position; ///< world, in renderer units
    Vector3f normal;   ///< the quad's
    Vector4f color;    ///< COLOR0: the colour's bytes and the alpha's, over 255
    /// One UV set a map, as the vertex's halves read: (distortion, noise 1),
    /// (noise 2, colour), (shape, dissolve).
    Vector4f uv[3];
    /// TEXCOORD10: intensity, distortion, the gradient's V source, the birth random.
    Vector4f extra;
    f32 dissolve; ///< COLOR1.w: the auxiliary alpha's byte over 255
};

/// @brief Where one frame's particle build writes: the shared vertex stream and
///        its draws, and the side streams a dialect needs.
///
/// A null side stream is a pass or program the frame does not have. An emitter
/// that would have written to one still draws, through the shared stream.
struct ParticleStreams {
    std::vector<Vertex>& vertices;
    std::vector<EmitterDrawList>& draws;
    /// M2 `Refraction`: its vertices AND its draws, which leave the scene pass.
    MultiTexGeometry* refraction = nullptr;
    /// M2 `MultiTexture`: its vertices; its draws join @ref draws.
    MultiTexGeometry* multiTex = nullptr;
    /// Diablo III: index-parallel with @ref vertices.
    D3VertexStream* d3 = nullptr;
    /// A model whose emitters the viewport does not draw (a profile's cull).
    std::function<bool(ModelId)> hidden;
    /// StarCraft II: an emitter with an M3 surface writes its quads here, the
    /// M3 material's own vertex, and its draw indexes this stream. Null keeps
    /// them in @ref vertices.
    std::vector<::whiteout::flakes::renderer::sc2::M3WorldVertex>* sc2 = nullptr;
    /// Diablo IV: an emitter with its particle program writes its quads here,
    /// as an SC2 one with a surface does. Null keeps them in @ref vertices.
    std::vector<D4ParticleVertex>* d4 = nullptr;
    /// The frame's projection and target size in pixels, which a Diablo IV
    /// system with a pixel size range measures its quads by. Null skips it.
    const Matrix44f* viewToClip = nullptr;
    i32 targetWidth = 0, targetHeight = 0;
};

} // namespace whiteout::flakes::renderer::particle
