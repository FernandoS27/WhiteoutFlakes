#pragma once

// ============================================================================
// M3SurfaceTable — one entry per emitted region, six layers resolved.
//
// The simple material system's table (M3_SIMPLE_MATERIAL_DESIGN.md §3): the
// region's first batch names a MATM entry, MATM dispatches to a typed material
// array, and the six supported StandardMaterial layers land here with their
// texture ids, channel selects and bind-pose tints resolved. Composite
// materials resolve to their highest-weight standard section — HotS uses them
// heavily and drawing the dominant section beats drawing white. Everything
// else stays `valid = false` and keeps the unlit fallback.
//
// Indexed by GEOSET id, not MATM id, because the per-region UV transform
// (REGN v5+ uvScale/uvOffset) has to live somewhere material-keyed entries
// cannot carry. The emitted-region list comes from the adapter so the skip
// filter is never derived twice.
//
// Nothing animated lives here (core/surface_table.h states the split): tints
// are the bind-pose values, and a layer's UV transform is named — not stored —
// by `M3Layer::uvTransformId`, which indexes the per-frame
// `FrameState::texAnimMatrices` palette the source fills.
// ============================================================================

#include "core/surface_table.h"
#include "core/surface_vocabulary.h"
#include "renderer/sc2/sc2_lens_flare.h"
#include "whiteout/flakes/types.h"

#include <whiteout/models/m3/m3.h>

#include <memory>
#include <span>
#include <vector>

namespace whiteout::flakes::renderer::profiles::sc2_heroes {

/// @brief Layer slots, matching io::M3LayerSlot and the shader's layerCtl.
inline constexpr u32 kM3LayerCount = 18;
/// The pixel shader's 2D layer pool (D2): t0-t11 and t14. t12 is the screen
/// mask, t13 the environment cube, t15 the scene depth.
inline constexpr u32 kM3RegisterPoolSize = 13;
inline constexpr u8 kM3RegisterPool[kM3RegisterPoolSize] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 14};
inline constexpr u8 kM3NoRegister = 0xFF;
/// The ordinals the renderer treats specially — the normal layer switches
/// itself off until its texture lands, the environment layer is the one cube,
/// the ambient occlusion layer gives way to the dynamic AO,
/// a VON_'s noise maps ride the two alpha masks, and the height map has the
/// first register. Mirrors of io::M3LayerSlot, which m3_model_adapter.h owns; pinned
/// against it by static_assert in m3_surface_table.cpp.
inline constexpr u32 kM3LayerSpecular = 2;
inline constexpr u32 kM3LayerNormal = 5;
inline constexpr u32 kM3LayerAlphaMask = 6;
inline constexpr u32 kM3LayerAlphaMask2 = 8;
inline constexpr u32 kM3LayerEnvironment = 9;
inline constexpr u32 kM3LayerAmbientOcclusion = 11;
inline constexpr u32 kM3LayerNormalBlendNormal = 15;
inline constexpr u32 kM3LayerHeight = 17;
/// A channel select past ColorChannelSelect's 0-5, the renderer's own: the
/// texel's luminance on all four, which is how terrainblend.fx reads an STBM's
/// specular map.
inline constexpr u8 kM3ChannelsLuminance = 6;

/// Where a layer's UV comes from, as the shader's `M3LayerUV` reads it (the
/// layerCtl.x low nibble). Which code a mapping becomes depends on the producer
/// the row draws: see @ref M3UvSourceFor.
enum class M3UvSource : u8 {
    Uv01Xy = 0,       ///< uv01.xy
    Uv01Zw = 1,       ///< uv01.zw
    Uv23Xy = 2,       ///< uv23.xy (a geoset's UV set 2; a world vertex's uv.xz)
    Uv23Zw = 3,       ///< uv23.zw (UV set 3; a world vertex's uv.xw)
    RandomOffset = 4, ///< uv01.zw plus the particle's random offset (LAYR 0x2000)
    Screen = 5,       ///< the screen position, per vertex (vsuvmapping.fx GenUV)
    PlanarLocalX = 6, ///< PlanarLocalX/Y/Z: 6-8, from the bind-pose local position (a
                      ///< world vertex's: its world position in game units)
    PlanarWorldX = 9, ///< PlanarWorldX/Y/Z: 9-11, from the world position
    Zero = 12,        ///< envio and triplanar mappings on a particle
    /// A geoset's triplanar mappings (16-18): three planar samples blended by
    /// the normal, from the bind-pose position, the world one, or the world
    /// one with the bind-pose height.
    TriPlanarLocal = 13,
    TriPlanarWorld = 14,
    TriPlanarWorldLocalZ = 15,
};

/// The draws a surface row serves: a row's layers take their UV sources from
/// what that producer's vertex carries.
enum class M3Producer : u8 { Geoset, Particle, Ribbon, HeroesRibbon };

/// @brief The UV source of a layer with @p mapping, drawn by @p producer.
///        Geosets: the four UV sets, planar local and world, screen,
///        triplanar. Particles: the flipbook
///        cell or the plain corner UV, the random offset, screen, and planar
///        mappings off the particle's world position (`particle.fx:170`), each
///        at its own rate.
///        Ribbons: UV 0/1 the strip's (ringU, V), UV 2/3 its (V, ringU) swizzle;
///        in Heroes UV 2 runs by the trail's length and UV 3 by the distance
///        the emitter went (`ribbon::RibbonDesc::Sc2::heroesUv`).
M3UvSource M3UvSourceFor(::whiteout::m3::UVMappingMode mapping, bool randomOffset,
                         M3Producer producer);

struct M3Layer {
    i32 textureId = -1; ///< Index into the adapter's CollectM3Textures order.
    /// The layer's place in kM3RegisterPool, for a textured 2D layer; an
    /// environment cube has its own register.
    u8 reg = kM3NoRegister;
    /// The raw `UVMappingMode`, 0-18.
    u8 uvMapping = 0;
    /// LAYR 0x2000 (`b_UVRandomOffsetEnable`): the particle's per-particle tile
    /// offset is added. Such a layer never shares a UV slot (`0x102B56EC0`).
    bool uvRandomOffset = false;
    /// Where the shader reads the UV from (@ref M3UvSource).
    u8 uvSource = 0;
    /// `b_iUVMapping[slot] == UVMAP_PARTICLE_FLIPBOOK` (`Particle.fx:131`): a
    /// particle's flipbook cell walk is a UV MAPPING mode on the material, not a
    /// flag on the `PAR_`. The emitter's own flipbook fields say how many cells
    /// and when; this says whether they are used at all.
    bool particleFlipbookUv = false;
    u8 channels = 0;    ///< Raw ColorChannelSelect, or @ref kM3ChannelsLuminance.
    u8 mode = 0;        ///< 0 off, 1 texture, 2 solid colour.
    u8 blendOp = 0;     ///< Raw LayerBlendOp; decal, emissive and env slots only.
    /// The environment slot under an Envio mapping: a cube on t13, looked up by
    /// the normal or the reflection. On any other mapping the slot is a flat
    /// picture read through its own UV, like every other layer.
    bool cube = false;
    /// TEAMCOLOR_DIFFUSE (psmateriallayer.fx): 1 on the diffuse layer when its
    /// channel select is not RGB — the diffuse alpha is the team mask. The
    /// engine keys this on "the instance has a team colour", which the viewer
    /// always does.
    u8 teamColorMode = 0;
    u32 wrapFlags = 0x3;
    /// Bind-pose rgbMultiply, on all four channels (`cResult * multiply`).
    Vector4f tint = {1.0f, 1.0f, 1.0f, 1.0f};
    /// A solid layer's p_cConstantColor, the LAYR colour: it IS the layer's
    /// sample (psmateriallayercolor.fx:14), so the channel select, the invert
    /// and the multiply all act on it. Unread on a textured layer.
    Vector4f color = {1.0f, 1.0f, 1.0f, 1.0f};
    /// rgbAdd — the `+ add` half of psmateriallayer.fx's
    /// `cResult.rgba = cResult.rgba * multiply + add`, applied to rgb AND
    /// alpha.
    f32 add = 0.0f;
    /// What the material multiplies the finished layer's rgb by, after
    /// ColorClamp and the fresnel term: hdrSpecularMultiplier x the
    /// energy-conserving dim on the specular slot, 1 elsewhere. The emissive
    /// multiplier is not here
    /// (see M3Surface::emissiveMultiplier — retail scales the additive
    /// emissive sum, team-colour adds included).
    f32 postScale = 1.0f;
    /// ColorInvert (0x10) / b_iClamp — `1 - c` before the multiply, `saturate`
    /// after it. The clamp is ColorClamp (0x20) with ColorAdd or ColorMultiply
    /// (0xC0) beside it (`0x102B5B8E0`); 0x20 alone does not clamp.
    u8 invert = 0;
    u8 clampColor = 0;
    /// `FresnelMode`: 0 off, 1 standard (edge glow), 2 inverted (centre glow).
    /// 26463 of the corpus's 2862196 standard layers carry one, 14036 mode 1
    /// and 12427 mode 2, and they sit mostly on emissive1 (11196) and the
    /// alpha masks (5513) — this is how a hero's rim light is authored.
    u8 fresnelMode = 0;
    /// bit 0 = `TextureLayerFlag::FresnelTransform`, bit 1 = `FresnelNormalize`,
    /// bit 2 = LAYR 0x10000, the transform taken into the model's frame.
    u8 fresnelFlags = 0;
    /// `b_i<Layer>FresnelSaturate` (LAYR 0x20000): the term saturates the
    /// facing ratio instead of taking its absolute value.
    bool fresnelSaturate = false;
    /// `p_v<L>FresnelExponentBiasScale` — psmateriallayer.fx applies
    /// `saturate(f * scale + bias)` after the pow, and the record's
    /// `fresnelMin`/`fresnelMax` are that bias and scale as uploaded. The Art
    /// Tools' Min and Max are bias and bias + scale (or, with Clamp position,
    /// the points the exporter solved them from).
    Vector3f fresnelExponentBiasScale = {1.0f, 0.0f, 1.0f};
    /// `p_m<L>FresnelTransform`'s parts (0x1028AD620): the eye vector turned
    /// about the camera's up by `fresnelRotation.x` and its right by `.y`
    /// (radians), scaled per axis by the mask, offset by the translation. The
    /// matrix itself needs the camera, so the draw builds it.
    Vector3f fresnelMask = {1.0f, 1.0f, 1.0f};
    Vector3f fresnelTranslation = {0.0f, 0.0f, 0.0f};
    Vector2f fresnelRotation = {0.0f, 0.0f};
    /// `FrameState::texAnimMatrices` id for this layer's `p_m<L>UVTransform`
    /// (io::M3UvTransformId). Stamped on every resolved layer; the palette
    /// carries an entry only for the layers whose transform actually moves,
    /// and a miss is the identity.
    i32 uvTransformId = -1;
    /// What that identity scales the UV by: the `TER_` stand-in's dirt tiles
    /// over world XY at its own rate.
    f32 uvScale = 1.0f;
    /// The `mapAlpha` a frame with no sample for this layer draws with —
    /// retail's `cResult.a *= p_vMultiplyAddAlphaTrans.z` right after the
    /// channel select. A driven track overrides it through
    /// `layerMapAlphaPalette`, keyed by @ref uvTransformId.
    f32 mapAlpha = 1.0f;
};

/// What a surface draws as: the standard material, a DIS_ (heat haze), which
/// draws only into the distortion buffer, a VOL_ (fog inside the mesh), a REF_
/// or a VON_ (noise marched through the mesh).
enum class M3SurfaceKind : u8 { Standard = 0, Displacement = 1, Volume = 2, Reflection = 3, VolumeNoise = 4 };

struct M3Surface {
    bool valid = false; ///< Resolved to a standard material.
    /// GeometryVisible clear on a geoset's MAT_ (0x1028B91C0): the game draws it
    /// into shadow views alone. Fake shadows and invisible walkable ground.
    bool hidden = false;
    /// The raw MAT_ value, 0-7: WhiteoutLib's enum stops at Mod2x, and 6 (a
    /// Mod that fades) and 7 (premultiplied alpha) ship on 245 materials.
    ::whiteout::m3::BlendMode blendMode = ::whiteout::m3::BlendMode::Opaque;
    u32 materialFlags = 0; ///< Raw m3::MaterialFlag bits.
    /// `b_useVertexColors` / `b_useVertexAlpha`: MAT_ additionalFlags 0x4 /
    /// 0x8. Vertex colour and alpha reach the material only through these
    /// (`0x102B362F0`), on geosets, particles and ribbons alike.
    bool vertexColor = false;
    bool vertexAlpha = false;
    /// `b_iTwoSided`: MAT_ flags 0x8, or additionalFlags 0x400. Back faces
    /// light from behind.
    bool twoSided = false;
    /// `b_useDepthBlend` (`0x102B362F0`): additionalFlags & 3 == 1, not
    /// DisableSoft (0x40000), not Opaque. The surface fades where it nears
    /// the scene behind it, over @ref depthBlendFalloff game units; a falloff
    /// of 0 is off.
    bool depthBlend = false;
    f32 depthBlendFalloff = 0.0f;
    M3SurfaceKind kind = M3SurfaceKind::Standard;
    /// A DIS_: its record (`FrameState::displaceStrengths` holds the frame's
    /// strength) and the rest strength; its normal map rides the Normal slot
    /// and its strength map the AlphaMask slot.
    i32 displaceIndex = -1;
    f32 displaceStrength = 0.0f;
    /// A VOL_: its record (`FrameState::volumeDensities` holds the frame's
    /// density), the rest density and the exponential falloff. Its colour
    /// layer rides the Diffuse slot.
    i32 volumeIndex = -1;
    f32 volumeDensity = 0.0f;
    bool volumeExponential = false;
    /// A REF_: its record (`FrameState::reflections` holds the frame's values)
    /// and its switches (0x1 normal map, 0x2 strength map, 0x4 transparent
    /// pass, 0x8 blur, 0x10 blur mask). Its normal map rides the Normal slot,
    /// its strength map the AlphaMask slot and its blur mask AlphaMask2.
    i32 reflectionIndex = -1;
    u32 reflectionFlags = 0;
    /// A VON_: its record (`FrameState::volumeNoises` holds the frame's
    /// values), the model's box, whose unit cube its UVW spans, and the
    /// region's faces in model space (unit normal, its distance from the
    /// origin), which @ref M3VolumeNoiseInside tests the eye against. Its
    /// colour layer rides the Diffuse slot on register 0, its noise maps
    /// AlphaMask and AlphaMask2 on registers 1 and 2.
    i32 volumeNoiseIndex = -1;
    Vector3f volumeBoxMin = {0.0f, 0.0f, 0.0f};
    Vector3f volumeBoxMax = {0.0f, 0.0f, 0.0f};
    Vector3f volumeBoxExtent = {1.0f, 1.0f, 1.0f};
    std::vector<Vector4f> volumePlanes;
    /// A noise map's generated volume (m3_noise_volume.h): `pocTexture` 1 or 2,
    /// and the Perlin one's amplitude and octave multiplier (noiseAmplitude,
    /// noiseFrequency). Type 0 reads the map's file, or nothing.
    struct NoiseVolume {
        u8 type = 0;
        f32 amplitude = 0.0f;
        f32 persistence = 0.0f;
    };
    NoiseVolume noiseVolumes[2];
    /// p_vNormalBlendingFactors and ...2 (MAT_ v19+): each mask's channels
    /// dotted into the blend factor.
    Vector4f normalBlendFactors[2] = {{0.0f, 0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f, 0.0f}};
    /// The material's, or for a composite section the composite's: the game
    /// sorts every section at the composite's priority, in section order.
    i32 priority = 0;
    /// A later section of a composite whose first section is opaque. The game
    /// enlists the whole stack in that section's bucket (`0x1028B5E30`), so
    /// while the first draws opaque at full alpha this one draws in the opaque
    /// list right after it, keeping its own blend. `compositeLead` is the
    /// geoset the first section draws as, or -1 when it draws nothing here.
    bool opaqueBucket = false;
    i32 compositeLead = -1;
    /// An emitter row drawn for a composite section: its slot in
    /// `FrameState::compositeWeights`, which scales the row's alpha. -1 for
    /// any other row; a geoset section's weight rides its geoset alpha.
    i32 weightSlot = -1;
    /// The material constant. A gloss layer scales it per pixel by its alpha
    /// squared (psmaterial.fx MaterialSpecularity), so this is the ceiling
    /// rather than the value whenever `layers[Gloss]` is on.
    f32 specularExponent = 20.0f;
    /// FakeEnergyConservingSpec (SimulateRoughness) could not be folded into
    /// the specular tint: the gloss layer makes the exponent, and so the dim,
    /// per-pixel.
    bool dimPerPixel = false;
    /// The environment layer looks the cube up along the REFLECTED view
    /// vector rather than along the normal — UVMappingMode Reflect*Envio
    /// against plain *Envio. 710 of the 744 shipped env layers reflect.
    bool envReflect = true;
    /// `b_iEnvioMultipliers` (0x102B36F9C): .x hdrEnvironmentConstant, .y
    /// hdrEnvironmentDiffuse (times the diffuse light), .z
    /// hdrEnvironmentSpecular (times the specular light), .w 1 when either of
    /// the last two is above zero. Otherwise the reflection is added as it is
    /// and the constant is not read at all.
    Vector4f envMultipliers = {1.0f, 0.0f, 0.0f, 0.0f};
    /// SimulateRoughness beside a gloss layer: the cube is read at a mip
    /// biased by `1 - gloss` (psmainshading.fx b_iBlurEnvironmentMap), so a
    /// rough texel reflects a blur and a glossy one a mirror. The range is the
    /// bound cube's own last level, read where the draw is written.
    bool envBlur = false;
    /// Normalised [0,1]; 0 disables the test.
    f32 alphaTestThreshold = 0.0f;
    /// REGN v5+ per-region decode (`uv = i16 * uvMultiply + uvOffset`); older
    /// regions imply the spec constant 1/2048.
    f32 uvMultiply = 1.0f / 2048.0f;
    f32 uvOffset = 0.0f;
    /// hdrEmissiveMultiplier — applied by the shader to the Add-family
    /// emissive accumulation (psmaterial.fx:270 `cEmissive *
    /// p_fEmissiveMultiplier`), so the TeamColor*Add contributions scale too.
    f32 emissiveMultiplier = 1.0f;
    /// HeightMapScale (MAT_ parallaxHeight): how far the parallax march
    /// reaches into a textured height layer. 0 is off, as for every emitter row.
    f32 parallaxHeight = 0.0f;
    /// A `TER_` or a `CREP`, drawn with the map's own textures
    /// (io::Sc2MapTexture). Its diffuse is a mean colour while that texture is
    /// unresolved, which it stays where no install serves it.
    bool mapGround = false;
    /// The `CREP`: the edge map on the Normal slot, the height on Height and its
    /// noise on NormalBlendNormal, registers 0 and 1, the base, the specular and
    /// the edge on 2 to 4.
    bool creep = false;
    /// Nothing but creep in the model, which draws whatever Sc2Creep says.
    bool creepAlone = false;
    M3Layer layers[kM3LayerCount];
};

class M3SurfaceTable final : public core::ISurfaceTable {
public:
    static constexpr core::ProductId kProduct = core::ProductId::Sc2;

    core::ProductId Product() const override {
        return kProduct;
    }
    usize Count() const override {
        return surfaces_.size();
    }

    /// @brief Surface @p index, or null when out of range — which a draw can
    ///        legitimately hit for an actor mid-reload.
    const M3Surface* Surface(u32 index) const {
        return index < surfaces_.size() ? &surfaces_[index] : nullptr;
    }

    std::vector<M3Surface>& Surfaces() {
        return surfaces_;
    }
    const std::vector<M3Surface>& Surfaces() const {
        return surfaces_;
    }

    /// @brief The surfaces an emitter draws: one for a standard material, one
    ///        per resolved section for a composite (each its own pass, as a
    ///        geoset's sections are), none for anything else.
    struct Range {
        i32 first = -1;
        i32 count = 0;
    };

    /// @brief `RIB_` i's surfaces, appended after the geoset entries (a
    ///        material only a ribbon references has no geoset, so it needs its
    ///        own rows). An empty range when out of bounds.
    Range RibbonSurfaces(usize i) const {
        return i < ribbonRanges_.size() ? ribbonRanges_[i] : Range{};
    }
    /// @brief `PAR_` i's surfaces, appended after the ribbon block for the same
    ///        reason; the two id spaces are independent.
    Range ParticleSurfaces(usize i) const {
        return i < particleRanges_.size() ? particleRanges_[i] : Range{};
    }
    /// @brief `PROJ` i's surfaces, after the particle block: the splat draws
    ///        each the way an emitter does.
    Range ProjectorSurfaces(usize i) const {
        return i < projectorRanges_.size() ? projectorRanges_[i] : Range{};
    }
    std::vector<Range>& ProjectorRanges() {
        return projectorRanges_;
    }
    std::vector<Range>& RibbonRanges() {
        return ribbonRanges_;
    }
    std::vector<Range>& ParticleRanges() {
        return particleRanges_;
    }

    /// @brief Whether any surface, emitter rows included, blends against the
    ///        scene's depth — what asks the frame for a depth copy.
    bool AnySoft() const {
        for (const M3Surface& s : surfaces_)
            if (s.depthBlend || s.kind != M3SurfaceKind::Standard)
                return true;
        // A flare's occlusion test reads the copy too.
        return !lensFlares_.empty();
    }
    /// @brief One LFLR record: its sprite layout, and its atlas and dirty-lens
    ///        mask as texture ids (-1 for none). Indexed as the model's
    ///        records, which `FrameState::lensFlares` name.
    struct LensFlare {
        sc2::Sc2LensFlareDesc desc;
        i32 atlas = -1;
        i32 mask = -1;
    };
    std::vector<LensFlare>& LensFlares() {
        return lensFlares_;
    }
    const std::vector<LensFlare>& LensFlares() const {
        return lensFlares_;
    }

    /// @brief Whether any surface is a VOL_ or a VON_, which need a pass
    ///        ahead of the transparents.
    bool AnyVolume() const {
        for (const M3Surface& s : surfaces_)
            if (s.valid && (s.kind == M3SurfaceKind::Volume || s.kind == M3SurfaceKind::VolumeNoise))
                return true;
        return false;
    }
    /// @brief Whether any surface is a REF_, which needs a mirror rendered.
    bool AnyReflection() const {
        for (const M3Surface& s : surfaces_)
            if (s.valid && s.kind == M3SurfaceKind::Reflection)
                return true;
        return false;
    }

private:
    std::vector<M3Surface> surfaces_;
    std::vector<Range> ribbonRanges_;
    std::vector<Range> particleRanges_;
    std::vector<Range> projectorRanges_;
    std::vector<LensFlare> lensFlares_;
};

/// @brief Build the table for @p model. @p emittedRegions and
///        @p emittedMaterials are the adapter's emission order
///        (M3ModelAdapter::EmittedRegions / EmittedMaterials) — entry g
///        describes geoset g, naming the region it covers and the `MATM` entry
///        it draws. The two are separate because a composite material emits one
///        geoset per section over the same region. Returns an empty table
///        rather than null when the model has no divisions, so callers never
///        branch on a null table. @p heroesRibbons maps the ribbons' layers as
///        Heroes does.
std::unique_ptr<M3SurfaceTable> BuildM3SurfaceTable(const ::whiteout::m3::Model& model,
                                                    std::span<const std::size_t> emittedRegions,
                                                    std::span<const u32> emittedMaterials,
                                                    bool heroesRibbons = false);

/// @brief Whether a ribbon of @p model asks for one of the coordinates only
///        Heroes gives, which tells a model opened without its game apart.
bool M3AsksHeroesRibbons(const ::whiteout::m3::Model& model);

/// @brief The blend mode a draw uses, the material's promoted when it fades
///        (`0x1028BB670`): Opaque becomes AlphaBlend and Add becomes AlphaAdd
///        when @p modelAlpha (geoset alpha x parent visibility) is below one,
///        or when the material takes vertex alpha. Raw 0-7.
u8 M3EffectiveBlend(const M3Surface& surface, f32 modelAlpha);

/// @brief The alpha-test reference a draw uses, normalised; 0 = no test. The
///        game scales the threshold by the fade and floors it at 1/255.
f32 M3AlphaRef(const M3Surface& surface, f32 modelAlpha);

/// @brief Whether a VON_ draw marches from the eye at @p eye (model space), as
///        the game decides each frame (`0x1028D94B0`): within the model's box
///        grown by 0.1, and no more than 0.1 in front of any of its faces.
bool M3VolumeNoiseInside(const M3Surface& surface, const Vector3f& eye);

/// @brief Which bucket a surface draws in, at @p modelAlpha. Opaque with an
///        alpha test is AlphaKey; every real (or promoted) blend mode is
///        transparent. Invalid surfaces are invisible to this model — the
///        loader keeps them on Unlit instead.
core::SurfaceClass M3ClassifySurface(const M3Surface& surface, f32 modelAlpha = 1.0f);

/// @brief Does an SC2 `PAR_` drawn with @p surface walk its flipbook cells?
///
/// `b_iUVMapping[slot]` is per texture SLOT (`Particle.fx:131`) and retail
/// builds a UV per slot in the vertex shader. The particle's world vertex
/// carries the flipbook cell beside the plain corner UV, so this asks whether
/// ANY active layer wants the cell walked; each layer then reads its own
/// (@ref M3UvSourceFor). 1223 of 5037 surveyed emitters have no diffuse layer
/// and 1057 have layers that disagree about the mapping.
bool M3ParticleFlipbookUv(const M3Surface& surface);

} // namespace whiteout::flakes::renderer::profiles::sc2_heroes
