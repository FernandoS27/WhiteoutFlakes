#pragma once

// D4MaterialBlock — what route A draws one Diablo IV material with (P5.3).
//
// The family, the textures in d4_standard.slang's 16 bindings, the UV
// transform the game applies to each map, and the named values its pass-0
// program reads, in the layout of the shader's D4MaterialData. Free of the
// device and the adapter: tools/d4_oracle/gbuffer builds the same block to run
// route A beside the game's own program.

#include "whiteout/flakes/types.h"

#include <array>
#include <functional>
#include <optional>
#include <span>
#include <string_view>

namespace whiteout::sno {
class SnoReader;
}
namespace whiteout::sno::d4 {
struct BlendTarget;
struct Material;
struct Shader;
struct ShaderPass;
struct ShaderPerm;
} // namespace whiteout::sno::d4
namespace whiteout::textures {
struct Texture;
}

namespace whiteout::flakes::renderer::particle {
enum class FilterMode : u8;
}

namespace whiteout::flakes::renderer::particle::d4 {
struct MaterialMotion;
}

namespace whiteout::flakes::renderer::profiles::diablo4 {

enum class D4Family : u8 {
    /// Shadow proxies, `fxMesh`, and a pass 0 in a layer no family draws.
    NotDrawn,
    /// `hero_opaque`'s program: everything else in layer 14.
    Actor,
    /// `scene_*`, `prop_*`, `Remesh*`, `speed_tree*`: `prop_def_gbuff_basic`'s program.
    Environment,
    /// Slots 47 and 48, or 13 and 108.
    Layered,
    /// A model surface's pass 0 in layer 0, 1 (transparent), 2 (the sky), 27, or
    /// a vector layer (D4VectorLayer).
    Vfx,
    /// Pass 0 of `vfx_particle_blend_uber_unlit`, `_lit` or a variant that
    /// runs their programs: d4_vfx_particle.slang. A particle's alone; its
    /// vertex is the game's particle vertex, so no mesh draws it.
    VfxParticle,
    /// Pass 0 of `vfx_ropeOrTrail_blend_uber_unlit`: d4_vfx_particle.slang's
    /// trail program, drawn off the particle vertex as a particle is.
    VfxTrail,
    /// Pass 0 of a particle shader in layer 14: drawn into the G-buffer off
    /// the game's particle vertex, by the module alone (route A has no
    /// program for it).
    GBufferParticle,
    /// Pass 0 of a rope or trail shader in layer 14, off the game's trail
    /// vertex as GBufferParticle is off the particle's.
    GBufferTrail,
    /// Pass 0 of a forward particle shader that only the module carries (the
    /// `_polar` ones, the water's ripple): drawn off the game's particle vertex
    /// by the module, or not at all.
    ModuleParticle,
    /// Pass 0 of a forward rope or trail shader that only the module carries
    /// (the lit ones), as ModuleParticle is.
    ModuleTrail,
    /// Pass 0 in layer 22 (`*_gsoft_*`), 18 (the water) or 17 (the velocity
    /// alone), or a mesh laid on the ground in 15: laid over the G-buffer after
    /// its meshes, each target by the pass's own blend, by the module or the
    /// game's programs alone.
    GBufferBlend,
    /// Pass 0 of a particle's decal, a box its maps are projected through onto
    /// the scenery: over the G-buffer in layer 15, over the lit scene in 3. The
    /// module's alone, off the box and the record of D4GameDecal.
    Decal,
    /// Pass 0 of a trail or rope laid on the ground in those layers, off the
    /// trail's vertex. The module's alone.
    DecalTrail,
};

/// The rings on the water, drawn into the field the water reads (D4GameRipples).
inline constexpr i32 kD4RippleLayer = 5;

/// The layers that move the finished scene instead of covering it, each drawn
/// into a target of its own (D4GameScreenVectors).
enum class D4VectorLayer : u8 {
    None,
    MotionBlur, ///< layer 23: the scene smeared along the surface's motion
    Distortion, ///< layer 4: the scene read where the surface points
};
D4VectorLayer D4VectorLayerOf(i32 layer);

/// @brief Whether @p family's vertex is the record the CPU builds for a
///        particle, trail, rope or decal, which no mesh has.
inline bool D4ReadsEffectRecord(D4Family family) {
    return family == D4Family::VfxParticle || family == D4Family::VfxTrail || family == D4Family::GBufferParticle ||
           family == D4Family::GBufferTrail || family == D4Family::ModuleParticle || family == D4Family::ModuleTrail ||
           family == D4Family::Decal || family == D4Family::DecalTrail;
}

/// d4_standard.slang's logical maps. The environment family puts its world
/// dye's blend mask (109) and the world dye (17) where an actor has its
/// fresnel mask and emissive colour. The layered family numbers its own
/// (d4_layered.slang).
enum D4Map : u8 {
    kD4Albedo,
    kD4Normal,
    kD4Roughness,
    kD4Metal,
    kD4Ao,
    kD4EmissiveMask,
    kD4FresnelMask,
    kD4EmissiveColor,
    kD4DyeMask,
    kD4DyeRamp,
    kD4DetailNormal1,
    kD4DetailNormal2,
    kD4DetailNormal3,
    kD4DetailRough1,
    kD4DetailRough2,
    kD4DetailRough3,
    kD4CharFresnel,
    kD4Blood,
    kD4MapCount,
};

/// The shader's texture bindings, which the maps a material needs share.
inline constexpr u32 kD4Bindings = 16;

/// The slot each map reads, by family; -1 for none.
i32 D4MapSlot(D4Family family, u32 map);

/// Mirror of d4_standard.slang's D4MaterialData.
struct alignas(16) D4MaterialData {
    /// Map k's UV transform, rows 2k and 2k + 1: `uv' = (dot(r0.xyz, (uv, 1)),
    /// dot(r1.xyz, (uv, 1)))`, the vertex program's (`ShaderPerm::uvSlots`),
    /// identity for a slot it does not transform.
    Vector4f uv[kD4MapCount * 2];
    /// Slot 11's transform again: the actor program applies it a second time.
    Vector4f emissiveUvPs[2];
    /// .x family, .y alpha reference (< 0 for no test), .z back faces flip
    /// their normal, .w unused.
    Vector4f family;
    /// The named values; their meaning is the family's (d4_material_block.cpp).
    /// The layered family's are its program's CBMaterial rows 10..28 and 36..40;
    /// the VFX family's rows 10..29 and 36, then its permutation's noise-2 and
    /// distortion bits. The particle family's rows 10..24, 36 and 37, then its
    /// permutation's distortion, noise method and dissolve, and whether it is lit;
    /// row 18 is the system's (kD4ParticleDrawRow). The trail family's rows 10..25, then its permutation's colour,
    /// distortion and noise methods.
    Vector4f v[24];
    /// Actor: "emissive color". Environment: "color tint".
    Vector4f color;
    /// Actor: "Blood Color".
    Vector4f blood;
    /// Actor: the detail map (1..3, 0 none) of dye regions 1..8.
    Vector4f detail[2];
    /// The appearance's box: blood and cylindrical emissive UVs.
    Vector4f boundsMin;
    Vector4f boundsMax;
    /// Map k's binding, 0..15, or -1 for its constant.
    std::array<i32, 4> binding[5];
    /// Map k's constant, read where it has no binding: the engine's default
    /// texture for the slot, all of which are solid.
    Vector4f absent[kD4MapCount];
};

/// Pass 0's first blend target in the game's enums (D4_SUPPORT_DESIGN.md
/// §3.7): factors 0 and 1 ZERO, 2 ONE, 3/4 (INV_)SRC_COLOR, 5/6 (INV_)SRC_ALPHA,
/// 7/8 (INV_)DEST_COLOR, 9/10 (INV_)DEST_ALPHA, 11/12 (INV_)BLEND_FACTOR; ops
/// D3D12's.
struct D4Blend {
    bool enable = false;
    u8 op = 1, src = 2, dst = 1;
    u8 opAlpha = 1, srcAlpha = 2, dstAlpha = 1; ///< the colour's own without separate alpha
    u8 writeMask = 0xF;                          ///< R, G, B, A in bits 0..3

    auto operator<=>(const D4Blend&) const = default;
};

/// @brief A pass's blend target @p t as D4Blend, its alpha the colour's own
///        without separate alpha blending.
D4Blend D4BlendOf(const sno::d4::BlendTarget& t);

struct D4MaterialBlock {
    D4Family family = D4Family::NotDrawn;
    D4MaterialData data{};
    /// The slot whose transform each map's UV rows hold, then emissiveUvPs';
    /// -1 for the identity.
    std::array<i32, kD4MapCount + 1> uvSlots{};
    /// The texture (an SNO id) in each binding, -1 for none.
    std::array<i32, kD4Bindings> textures{};
    /// Maps the material's values need that found no binding (they read their
    /// constant).
    u32 dropped = 0;
    i32 layer = 0;
    /// The material's `nSortPri` plus the pass's `nSortPriorityOffset`, as the
    /// draw item keeps it (25 bits, read back signed).
    i32 sortPriority = 0;
    /// The pass sorts from its actor's place, not its sub-object's (dwFlags
    /// 0x800, `sub_140C87E50`): a ghost's depth, every piece of it, then its colour.
    bool fromActor = false;
    i32 cull = 0;        ///< `eCullMode`: 1 none
    bool depthWrite = true;
    /// The shader has a pass on layer 34, the shadow maps' [inferred: every
    /// opaque G-buffer shader has one, the water none].
    bool castsShadow = false;
    D4Blend blend;
};

/// @brief @p data's UV rows where @p motion has them, by @p uvSlots
///        (D4MaterialBlock::uvSlots). Null @p motion leaves them at rest.
void MoveD4Maps(D4MaterialData& data, std::span<const i32, kD4MapCount + 1> uvSlots,
                const particle::d4::MaterialMotion* motion);

/// @brief The transparent queue's plane of a draw with @p block. The game draws
///        layer 0 (Opaque) before layer 1 (Transparent) and layer 27
///        (Transparent No DoF) after it, each by sort priority first, then far
///        to near (`sub_140C97940`); layer 2, the sky, between 0 and 1
///        [inferred: its place].
i32 D4TransparentPlane(const D4MaterialBlock& block);

/// @brief The family a material draws as: by its medium shader's name and pass 0,
///        on an actor in druid form @p druidForm (0 human, 1 bear, 2 wolf).
D4Family D4FamilyOf(std::string_view shaderName, const sno::d4::ShaderPass& pass,
                    const sno::d4::Material& material, u8 druidForm = 0);

/// A texture's colour when it is one colour throughout, else nullopt.
using D4SolidFn = std::function<std::optional<Vector4f>(i32 texture)>;

/// @brief The block for @p material under @p pass (one of the medium shader's)
///        and @p perm (its permutation; null reads no UV transforms and binds
///        every map). @p boundsMin / @p boundsMax: the appearance's box.
///        @p solid is asked only when the material needs more textures than
///        there are bindings: a texture of one colour then reads as that
///        constant. In 3.3.0, 32 actor materials need 17 textures, and every
///        one fits once its solid ones are (most bind `solid_black`).
///        @p depthPass: the pre-pass whose depth @p pass draws at
///        (D4DepthPassOf); the cut is then that pass's.
D4MaterialBlock BuildD4MaterialBlock(D4Family family, const sno::d4::Material& material,
                                     const sno::d4::ShaderPass& pass, const sno::d4::ShaderPerm* perm,
                                     const Vector3f& boundsMin, const Vector3f& boundsMax,
                                     const D4SolidFn& solid = {},
                                     const sno::d4::ShaderPass* depthPass = nullptr);

/// @brief Whether @p pass draws into the G-buffer at the depth the shader's
///        pre-pass wrote: it tests EQUAL and writes none (SpeedTree 8's leaves).
///        A ghost's colour does so too, in layer 1, where its depth is a pass
///        that draws before it.
bool D4DrawsAtPrePassDepth(const sno::d4::ShaderPass& pass);
/// @brief The pass of @p shader (layer 20) that lays the depth pass @p pass
///        draws at; -1 where it draws at none, or the shader has no pre-pass.
i32 D4DepthPassOf(const sno::d4::Shader& shader, u32 pass);

/// @brief The particle filter closest to @p blend, for a particle drawn
///        through the shared billboard program.
particle::FilterMode D4ParticleFilter(const D4Blend& blend);

/// @brief Whether a texture is small enough to test for one colour (at most
///        64 x 64), by its meta file alone.
bool D4SolidCandidate(const sno::SnoReader& reader, std::span<const u8> meta);
/// @brief @p texture's colour as the shader samples it (sRGB decoded), when
///        every texel of every mip is that colour.
std::optional<Vector4f> D4SolidColor(const textures::Texture& texture);

} // namespace whiteout::flakes::renderer::profiles::diablo4
