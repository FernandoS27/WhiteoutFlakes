#pragma once

// ============================================================================
// M2SurfaceTable — one entry per `.skin` batch, every combo index resolved.
//
// The format's material binding is five parallel lookup tables reached through
// four *base* indices on the batch: unit `i` reads `combo[base + i]`, not
// `combo[base]`. Chasing that per draw would be four indirections per texture
// unit per frame for data that never changes, so it is resolved once, here.
//
// Nothing animated lives in this table (core/surface_table.h states the split).
// `elementAlpha` and `elementColor` are the load-time constants of a static
// pose; when the animation phase lands they become per-frame values arriving
// through FrameState and this table keeps only their track indices.
// ============================================================================

#include "core/surface_table.h"
#include "core/surface_vocabulary.h"
#include "m2_decal.h"
#include "m2_lighting.h"
#include "m2_material.h"
#include "m2_shader_select.h"
#include "whiteout/flakes/types.h"

#include <memory>
#include <optional>
#include <vector>

namespace whiteout {
namespace m2 {
struct Model;
struct SkinProfile;
} // namespace m2
} // namespace whiteout

namespace whiteout::flakes::renderer::profiles::wow {

/// @brief The most texture units one batch can name.
inline constexpr u32 kM2MaxTextureUnits = 4;

/// @brief `M2Batch.flags` bit 0x04: the batch is a projected texture.
inline constexpr u8 kM2BatchProjected = 0x04;

/// @brief How 12.1 draws a batch that is not plain geometry.
enum class M2Projection : u8 {
    None = 0,
    /// `flags2 & 2` (version 0x112): a deferred box decal.
    Decal,
    /// `M2Batch.flags & 4`: handed to the scene's projector.
    Projected,
};

/// @brief The skins 12.1 switches between (M2_FLAGS_RE.md §3.18a): profile
///        @p profileIndex at LOD 0 and, when LDV1 declares more levels, the
///        `_lod0i` skins after it. Any other profile is a material variation,
///        never a LOD.
std::vector<const ::whiteout::m2::SkinProfile*> M2LodSkins(const ::whiteout::m2::Model& model,
                                                           usize profileIndex);

/// @brief Geoset ids of LOD `L` start at `L · kM2LodGeosetStride`, so LOD 0
///        keeps the section index.
inline constexpr i32 kM2LodGeosetStride = 0x1000;

/// `M2Batch.flags2 & 8`: the batch takes its material's EDGF entry.
inline constexpr u16 kM2BatchFlags2EdgeFade = 0x0008;

/// The edge fade without an EDGF entry (`SetMaterialConstants`, 0x1418FFA7E).
inline constexpr Vector3f kM2DefaultEdgeFade = {0.72f, 0.385f, 1.22f};

/// @brief One `M2Batch`, flattened for the submission path.
struct M2Surface {
    u16 shaderId = 0;      ///< Raw; drives M2PixelShaderFor / M2VertexShaderFor.
    u8 textureCount = 1;   ///< 1..4.
    M2Blend blend = M2Blend::Opaque;
    u16 materialFlags = 0;
    /// The base layer's blend, `materials[materialIndex - materialLayer]`,
    /// which is what picks the pass (M2ClassifySurface).
    M2Blend baseBlend = M2Blend::Opaque;
    i32 priorityPlane = 0;
    u16 materialLayer = 0; ///< Capped at 7, as the opaque sort key packs it.
    u16 skinSectionIndex = 0;
    u8 lod = 0; ///< the LOD skin it is in; its geoset is `lod · kM2LodGeosetStride + section`

    // 12.1's transparent sort (M2BatchSortKeys).
    u16 batchLayer = 0; ///< The raw materialLayer the transparent comparator reads.
    u8 sortPush = 0;    ///< `batch.flags & 3`: 1 pulls the centre toward the camera, 2 pushes it.
    u16 centerBone = 0; ///< The section's; a bone index, not a lookup.
    u16 boneCombo = 0;  ///< The section's boneComboIndex.
    Vector3f sortCenter = {0.0f, 0.0f, 0.0f};
    f32 sortRadius = 0.0f;
    M2Projection projection = M2Projection::None;
    /// A projected batch's first four vertices, which is all 12.1 builds its
    /// box and planes from; false when the section has fewer.
    bool projectorValid = false;
    std::array<M2DecalVertex, 4> projector{};
    /// A `flags & 4` batch's whole section, whose bounds are its projector's.
    std::vector<M2DecalVertex> projectorHull;
    /// Bone wind (global 0x40000): 0 skinned as usual; 1 a wind model's section
    /// with no bone influences, drawn unskinned and still; 2 unskinned and
    /// swayed. 12.1's wind permutation never reads a bone matrix.
    u8 windMode = 0;

    /// Renderer texture ids — which are the M2 texture-list indices, because
    /// the adapter emits one TextureData per M2 texture keyed by its index.
    i32 textureId[kM2MaxTextureUnits] = {-1, -1, -1, -1};
    i32 transformId[kM2MaxTextureUnits] = {-1, -1, -1, -1};
    i32 weightId[kM2MaxTextureUnits] = {-1, -1, -1, -1};
    i32 colorIndex = -1;

    /// `batch.color.alpha * batch.textureWeight * model.alpha`, evaluated at
    /// the bind pose.
    f32 elementAlpha = 1.0f;
    Vector3f elementColor = {1.0f, 1.0f, 1.0f};
    /// Per-unit weights, uploaded as one float4.
    f32 unitWeights[kM2MaxTextureUnits] = {1.0f, 1.0f, 1.0f, 1.0f};

    /// `batch.flags & 0x40` — BeginDraw then leaves the texture weight out of
    /// whole-element alpha entirely, and only the shader sees it
    /// (M2ShaderWeights).
    bool ignoreWeights = false;

    /// Material 0x1000 (M2_FLAGS_RE.md §3.9b): alpha fades against the depth
    /// copy by `saturate(Δ · softScale)^softExponent`, Δ in yards, with the
    /// batch material's DBOC entry, else (2/3, 1.5).
    bool softEdge = false;
    f32 softScale = 2.0f / 3.0f;
    f32 softExponent = 1.5f;

    /// The EdgeFade vertex shaders' (end, start, exponent) (vertex cb1,
    /// `SetMaterialConstants`): the batch material's EDGF entry under flags2 0x8,
    /// else 12.1's constant.
    Vector3f edgeFade = kM2DefaultEdgeFade;

    M2PixelShader pixelShader = M2PixelShader::Combiners_Opaque;
    M2VertexShader vertexShader = M2VertexShader::Diffuse_T1;
};

/// @brief One entry of a skin's shadow-batch list (M2_FLAGS_RE.md §5.1h).
struct M2ShadowCaster {
    u8 lod = 0;
    u16 section = 0;    ///< the skin section it draws (`submeshId`)
    i32 textureId = -1; ///< the model's texture, already looked up
    u8 flags = 0;
    u8 flags2 = 0;
    u8 windMode = 0; ///< its section's M2Surface::windMode
    /// The colour batch it was made from: same section, colour and weight at
    /// layer 0. Its animated alpha is the caster's; -1 when none matches.
    i32 surface = -1;
};

class M2SurfaceTable final : public core::ISurfaceTable {
public:
    static constexpr core::ProductId kProduct = core::ProductId::Wow;

    core::ProductId Product() const override {
        return kProduct;
    }
    usize Count() const override {
        return surfaces_.size();
    }

    /// @brief Surface @p index, or null when out of range — which a draw can
    ///        legitimately hit for an actor mid-reload.
    const M2Surface* Surface(u32 index) const {
        return index < surfaces_.size() ? &surfaces_[index] : nullptr;
    }

    std::vector<M2Surface>& Surfaces() {
        return surfaces_;
    }
    const std::vector<M2Surface>& Surfaces() const {
        return surfaces_;
    }

    /// Global flag 0x20000000: its decals paint M2s as well as the terrain.
    bool DecalsPaintModels() const noexcept {
        return decalsPaintModels_;
    }
    /// The stencil mark its opaque batches write (M2StencilMark).
    u8 StencilMark() const noexcept {
        return stencilMark_;
    }
    void SetDecalFlags(bool paintsModels, u8 stencilMark) noexcept {
        decalsPaintModels_ = paintsModels;
        stencilMark_ = stencilMark;
    }

    /// The AFRA chunk's first float, the model's fog scale (WowFogStrength).
    std::optional<f32> AfraFogScale() const noexcept {
        return afraFogScale_;
    }
    void SetAfraFogScale(std::optional<f32> scale) noexcept {
        afraFogScale_ = scale;
    }

    /// Global flag 0x10: every batch sorts inside its model's distance.
    bool SortsAsOneUnit() const noexcept {
        return sortsAsOneUnit_;
    }
    void SetSortsAsOneUnit(bool on) noexcept {
        sortsAsOneUnit_ = on;
    }

    /// Every skin's shadow batches. A unit casts only under global 0x80
    /// (`CastsShadows`) and from a skin whose list is not empty.
    std::vector<M2ShadowCaster>& ShadowCasters() {
        return shadowCasters_;
    }
    const std::vector<M2ShadowCaster>& ShadowCasters() const {
        return shadowCasters_;
    }
    bool CastsShadows() const noexcept {
        return castsShadows_;
    }
    void SetCastsShadows(bool on) noexcept {
        castsShadows_ = on;
    }

    /// An interior WMO doodad's own light, in place of the zone's
    /// (`CMapDoodadDef_SelectLights` 0x141AFF200). Its direction is in the
    /// model's space; a draw turns it into the world's.
    const std::optional<M2LightInfo>& DoodadLight() const noexcept {
        return doodadLight_;
    }
    void SetDoodadLight(const M2LightInfo& light) {
        doodadLight_ = light;
    }

    /// A WMO doodad whose first group is interior takes fog id 0, the interior
    /// record alone (`CMapDoodadDef_UpdateInteriorGroupFlag` 0x141B0FA10).
    bool InteriorFog() const noexcept {
        return interiorFog_;
    }
    void SetInteriorFog(bool on) noexcept {
        interiorFog_ = on;
    }

private:
    std::vector<M2Surface> surfaces_;
    std::vector<M2ShadowCaster> shadowCasters_;
    bool castsShadows_ = false;
    bool interiorFog_ = false;
    bool sortsAsOneUnit_ = false;
    bool decalsPaintModels_ = false;
    u8 stencilMark_ = M2StencilMark(false);
    std::optional<f32> afraFogScale_;
    std::optional<M2LightInfo> doodadLight_;
};

/// @brief Build the table for skin profile @p profileIndex of @p model.
///        Returns an empty table rather than null when the profile is missing,
///        so callers never branch on a null table.
std::unique_ptr<M2SurfaceTable> BuildM2SurfaceTable(const ::whiteout::m2::Model& model,
                                                    usize profileIndex);

/// @brief BeginDraw's two model-alpha thresholds. Below the first a batch is
///        culled outright; only at or above the second can it take the opaque
///        pass. Between them everything is transparent.
inline constexpr f32 kM2CullModelAlpha = 0.0001f;
inline constexpr f32 kM2OpaqueModelAlpha = 0.99999f;

/// @brief Which bucket a batch draws in, this frame (12.1 BeginDraw).
///
/// The *base layer's* blend picks it, and only at full alpha: a fading
/// creature's Opaque and AlphaKey batches join the sorted transparent set on
/// the way out, and an additive layer over an opaque base draws in the opaque
/// pass, after every base layer.
///
/// @param modelAlpha  the model's own alpha — actor visibility times geoset
///                    alpha, NOT the batch's element alpha. The client keeps
///                    the two apart and only this one gates the pass.
/// @param fade        the model's fade, which the cull reads and the opaque
///                    test does not.
core::SurfaceClass M2ClassifySurface(const M2Surface& surface, f32 modelAlpha, f32 elementAlpha,
                                     f32 fade = 1.0f);

/// @brief The weights 12.1 hands the combiner, `cb0[22]` (`sub_1418FCFC0`):
///        @p weights, the tracks' current values, under batch flag 0x40, else
///        1 — without the flag the first went into the element's alpha instead.
Vector4f M2ShaderWeights(const M2Surface& surface, const f32* weights);

} // namespace whiteout::flakes::renderer::profiles::wow
