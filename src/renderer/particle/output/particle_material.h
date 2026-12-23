#pragma once

#include "types.h"
#include "whiteout/flakes/types.h"

#include <memory>

namespace whiteout::flakes::renderer::particle::d3 {
struct MaterialDesc;
}
namespace whiteout::flakes::renderer::profiles::diablo4 {
struct D4ParticleMaterial;
}

namespace whiteout::flakes::renderer::particle {

// 8-bit ARGB colour. The vertex stream and the fog combine both work in bytes,
// so lifetime curves evaluate in float and quantise here at the boundary.
struct ImVector {
    u8 a = 0, r = 0, g = 0, b = 0;

    // 0..1 floats, rounded to nearest byte.
    static ImVector FromUnitFloat(f32 rf, f32 gf, f32 bf, f32 af) {
        auto q = [](f32 v) -> u8 {
            f32 x = v * 255.0f + 0.5f;
            if (x <= 0.0f)
                return 0;
            if (x >= 255.0f)
                return 255;
            return static_cast<u8>(x);
        };
        return {q(af), q(rf), q(gf), q(bf)};
    }

    Vector4f ToVec4() const {
        return {r / 255.0f, g / 255.0f, b / 255.0f, a / 255.0f};
    }
};

/// The first five are every game's; the last two are World of Warcraft's M2
/// blends 3 (NoAlphaAdd, One/One) and 7 (BlendAdd, One/InvSrcAlpha), which a
/// WoW particle draws with as its geosets do.
enum class FilterMode : u8 {
    Blend = 0,
    Additive = 1,
    Modulate = 2,
    Modulate2X = 3,
    AlphaKey = 4,
    AddNoAlpha = 5,
    PremulBlend = 6,
};

/// Which material program shades a particle draw.
/// The stages of a Diablo IV frame an emitter may draw in: with the
/// transparents; into the G-buffer, before the lights; and the decals its
/// layer 3 lays over the lit scene, before the transparents.
enum class D4Stage : u8 { Transparent, GBuffer, SceneDecals };

enum class ParticleShading : u8 {
    Bls,          ///< The BLS SD program, off `textureId` and `filterMode`.
    MultiTexture, ///< The three-texture combiner; its offsets index its own stream.
    M3Surface,    ///< A prebuilt SC2 surface, out of the shared particle VB.
    D3,           ///< The Diablo III stage chain.
    D4,           ///< The Diablo IV particle program; its offsets index its own stream.
};

struct ParticleMaterialDesc {
    i32 textureId = -1;
    FilterMode filterMode = FilterMode::Blend;
    bool unshaded = false;
    bool unfogged = false;
    i32 replaceableId = 0;

    /// @brief Shade through the three-texture combiner (M2 `MultiTexture`).
    ///
    /// Set on the DRAW as well as the desc, because it is what tells the
    /// dispatcher that this draw's vertex offsets index the multi-texture
    /// stream rather than the ordinary particle one — the two carry different
    /// vertices and live in different buffers. The two flags below pick among
    /// the client's four shared effects; see M2_MULTITEX_DESIGN.md.
    bool multiTexture = false;
    bool multiTexUse3Colors = false;
    bool multiTexModx4 = false;
    /// The combiner's colour gain: EXPT/EXP2 `colorMult` (the client's PS c7.x).
    f32 multiTexColorMult = 1.0f;
    /// Layers 1 and 2, read only when @ref multiTexture is set.
    i32 textureId2 = -1;
    i32 textureId3 = -1;

    /// @brief World of Warcraft's soft fade (model global 0x1000, emitter not
    ///        exempt): alpha fades where the particle meets the scene depth copy
    ///        (M2_FLAGS_RE.md §3.9a). Inert in a frame without the copy.
    bool softEdge = false;
    /// @brief World of Warcraft 12.1's particle programs shade this emitter:
    ///        the three-layer combiner, or `particle_mod` for one texture.
    bool m2Program = false;
    /// @brief Set on the DRAW of a single-texture @ref m2Program emitter, which
    ///        goes through the multi-texture program and stream: one layer, no
    ///        combiner.
    bool singleLayer = false;

    /// @brief The Diablo III stage chain (four textures by stage type, a UV
    ///        transform each), or null — which shades off @ref textureId and
    ///        @ref filterMode alone. An ALIASING pointer into the emitter's own
    ///        `d3::EmitterDesc`: a refcount, never a copy. See d3_particle_material.h.
    std::shared_ptr<const d3::MaterialDesc> d3;
    /// @brief The Diablo IV particle program's material, or null (the BLS
    ///        fallback, off @ref textureId). Shared by every draw of the emitter.
    std::shared_ptr<const profiles::diablo4::D4ParticleMaterial> d4;
    /// @brief A Diablo IV emitter whose material runs no program here (a
    ///        decal, a distortion, a G-buffer particle the module lacks, one
    ///        with no map): it simulates and draws nothing, rather than a
    ///        tinted square.
    bool d4Unresolved = false;
    /// @brief The stage of a Diablo IV frame the emitter draws in.
    D4Stage d4Stage = D4Stage::Transparent;
    /// @brief A Diablo IV system each of whose particles is a decal: a box
    ///        its material is projected through, not a billboard.
    bool d4Decal = false;
    /// @brief What draws a Diablo IV emitter where the module does not: route
    ///        A's program for its family, or for a family whose programs only
    ///        the module carries, its colour map or nothing.
    enum class D4Fallback : u8 { RouteA, ColorMap, Nothing };
    D4Fallback d4Fallback = D4Fallback::RouteA;
    /// @brief A Diablo IV emitter's place in the transparent queue
    ///        (D4TransparentPlane of its material).
    i32 d4Plane = 0;

    /// @brief The prebuilt SC2 surface this draw shades through, or −1 (the BLS
    ///        fallback). Stamped by the loader before the desc is frozen, as the
    ///        ribbon's `m3Surface` is. M2_PARTICLE_DESIGN.md §11.14. A
    ///        composite material is `m3SurfaceCount` rows, one pass each.
    i32 m3Surface = -1;
    i32 m3SurfaceCount = 1;
    /// @brief An SC2 emitter whose material has no standard form (a DIS_, VOL_
    ///        or TER_): it simulates and draws nothing, rather than falling to
    ///        the BLS approximation.
    bool sc2Unresolved = false;
    /// @brief An SC2 emitter whose surface is a DIS_: it draws into the
    ///        distortion buffer, in the Distortion pass, and nowhere else.
    bool m3Distortion = false;

    /// @brief The program this draw asks for, derived and never stored, in the
    ///        dispatcher's precedence: multi-texture, SC2 surface, D3 chain, D4
    ///        program, BLS.
    ///        A program the renderer cannot run still falls back to BLS at the
    ///        call site. M2_PARTICLE_DESIGN.md §11.14.
    ParticleShading Shading() const {
        if (multiTexture || singleLayer)
            return ParticleShading::MultiTexture;
        if (m3Surface >= 0)
            return ParticleShading::M3Surface;
        if (d3)
            return ParticleShading::D3;
        if (d4)
            return ParticleShading::D4;
        return ParticleShading::Bls;
    }
};

} // namespace whiteout::flakes::renderer::particle
