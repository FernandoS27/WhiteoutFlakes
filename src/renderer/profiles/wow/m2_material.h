#pragma once

// ============================================================================
// M2Material → GPU state. The other device-free half of the M2 path.
//
// Deliberately *not* routed through bls::MatParams. That vocabulary is MDX's —
// seven WC3 filter modes and a `disables` bitfield whose depth bits mean the
// opposite of M2's — so translating M2 into it and back out loses the blend
// mode and inverts two flags on the way. M2's state is small enough to state
// directly, and BlendFor/DepthFor/RasterFor are internal to bls_pso_builder.cpp
// anyway.
//
// Verified against `CM2SceneRender::SetupMaterial` @ 0x100f84a90 and the
// `s_gxBlend` / `s_fogModeList` tables in a WoW 6.0.1 client.
// ============================================================================

#include "gfx/gfx_pipeline_types.h"
#include "whiteout/flakes/types.h"

namespace whiteout::flakes::renderer::profiles::wow {

/// @brief `M2Material::blendingMode`. Maps onto EGxBlend through the client's
///        `s_gxBlend` = {0, 1, 2, 10, 3, 4, 5, 13}; we go straight to blend
///        factors instead, so the intermediate index buys nothing.
enum class M2Blend : u8 {
    Opaque = 0,
    AlphaKey = 1,
    Alpha = 2,
    NoAlphaAdd = 3,
    Add = 4,
    Mod = 5,
    Mod2x = 6,
    BlendAdd = 7,

    Count,
};

/// @brief `M2Material::flags`.
///
/// The depth bits are *disables*, despite wowdev.wiki (and our own
/// M2_FILE_FORMAT_SPECIFICATION §8.4) naming them "depthTest" and "depthWrite"
/// as if they enabled something. `SetupMaterial` settles it: `0x10` set selects
/// the preset whose write bit is *clear*. The name says which knob; the bit
/// turns it off — the same convention MDX spells out as MAT_NO_DEPTH_TEST /
/// MAT_NO_DEPTH_SET.
enum M2MaterialFlag : u16 {
    kM2Unlit = 0x01,
    kM2Unfogged = 0x02,
    kM2TwoSided = 0x04,
    /// Parsed, never honoured — the client ignores it too (M2StateFor).
    kM2NoDepthTest = 0x08,
    kM2NoDepthWrite = 0x10,
    /// `M2BuildBatchShaderKey` 0x1418FB81C leaves a batch with it out of the
    /// shadows, as it does an unlit one.
    kM2NoShadows = 0x100,
    kM2NoAlphaComposite = 0x800,
    /// Soft edges against the scene depth copy (M2_FLAGS_RE.md §3.9b).
    kM2SoftEdge = 0x1000,
    /// 12.1 keeps a transparent batch's depth twin even under kM2NoDepthWrite.
    kM2ForceDepthTwin = 0x4000,
    /// 12.1 fills the forward clusters for a blended batch's point lights
    /// only when its material sets this (M2_FLAGS_RE.md §5.1e).
    kM2ClusterLights = 0x8000,
};

/// @brief What the shader does with fog for a given blend mode — `s_fogModeList`.
///
/// Additive and modulate blends need fog *neutralised* rather than disabled:
/// fogging an additive surface toward the fog colour brightens it, so the
/// client swaps in the colour that is a no-op for that blend instead.
enum class M2FogMode : u8 {
    Disabled = 0,   ///< No fog logic at all.
    FogColor = 1,   ///< The scene fog colour, unmodified.
    Black = 2,      ///< 0x000000 — additive.
    White = 3,      ///< 0xFFFFFF — modulate.
    HalfWhite = 4,  ///< 0x808080 — modulate-2x.
};

/// @brief Everything a batch's material decides, resolved once.
struct M2DrawState {
    gfx::BlendDesc blend;
    gfx::DepthStencilDesc depth;
    gfx::RasterizerDesc raster;

    u8 shaderBlend = 1; ///< M2ShaderBlend
    M2FogMode fog = M2FogMode::FogColor;
    bool lit = true;
};

gfx::BlendDesc M2BlendDesc(M2Blend mode);

/// @brief 12.1's shader blend, `cb0[24].x` (`s_gxBlend`'s shader side,
///        M2_FLAGS_RE.md §5.1f): 1 Opaque, whose alpha is the transparency
///        alone; 2 AlphaKey, which also discards a combiner alpha under
///        128/255; 4 BlendAdd, whose colour the transparency premultiplies;
///        0 the rest, which test nothing.
u8 M2ShaderBlend(M2Blend mode);

M2FogMode M2FogModeFor(M2Blend mode);

/// @brief A tabard's colours, 0xAARRGGBB: background, emblem, border. The model
///        starts with these (`CM2Model` constructor 0x1418B4BB0), and only a
///        guild's `SetTabard` (0x141FE5A20) replaces them and lets them reach
///        the shader. The viewer has no guild, so they are its stand-in: with
///        the flag clear 12.1 leaves the previous draw's constants in place.
inline constexpr u32 kM2DefaultTabardColors[3] = {0xFFFF0000u, 0xFF00FF00u, 0xFF0000FFu};

/// @brief 0xAARRGGBB as 12.1 unpacks it (`sub_143689290`): bytes / 255.
Vector4f M2UnpackColor(u32 argb);

/// @brief Where a lit batch's point lights come from (M2_FLAGS_RE.md §5.1e).
enum class M2LightSource : u8 {
    None = 0,
    LightBuffer = 1, ///< t11, which only 12.1's opaque lists read
    Clusters = 2,    ///< the forward clusters, filled for material 0x8000 alone
};

/// @brief 12.1's opaque lists (`CM2Scene_BeginDraw`): at most AlphaKey, at full
///        alpha, not fading. Everything else is sorted.
bool M2InOpaqueList(M2Blend mode, f32 elementAlpha, f32 fade);

/// @brief The light buffer for an opaque list while the prepass makes one
///        (@p lightBuffer), else the clusters for material 0x8000, else none.
M2LightSource M2LightSourceFor(bool opaqueList, u16 materialFlags, bool lightBuffer);

/// @brief Where a batch's sun shadow comes from (M2_FLAGS_RE.md §5.1h).
enum class M2ShadowSource : u8 {
    None = 0,
    Mask = 1,     ///< t12, (shadow, AO), for a batch that reads the light buffer
    Cascades = 2, ///< its own 5-tap filter of the cascades, with no AO
};

/// @brief `M2BuildBatchShaderKey`'s SHADOWS bit and route: none without the
///        scene's shadows or under material 0x1 or 0x100; the mask for a batch
///        on the light buffer; else the cascades.
M2ShadowSource M2ShadowSourceFor(bool sceneShadows, u16 materialFlags, M2LightSource light);

/// @brief Lighting is off for the modulate blends, whatever the material says.
bool M2LightingEnabled(M2Blend mode, u16 materialFlags);

/// @brief The combiner table's `in` — what a batch multiplies its textures by.
///
/// `SetupMaterial` does not merely unlight the modulate blends: it zeroes
/// diffuse and writes a constant into emissive, ignoring the batch's colour
/// track entirely. Mod2x's constant is 0.5, and its DstColor/SrcColor blend
/// doubles that back to unity — feed it the usual ~1.0 and the surface comes
/// out twice as bright.
Vector3f M2CombinerInput(M2Blend mode, const Vector3f& batchColor, const Vector3f& geosetColor);

/// @brief What one batch draws with once the model's render state is in
///        (`sub_1418FF100`, M2_FLAGS_RE.md §3.2).
struct M2BatchColor {
    Vector3f in;                            ///< the combiner's `in`
    Vector3f ambientAdd = {0.0f, 0.0f, 0.0f}; ///< joins all three ambients of a lit batch
    f32 alpha = 1.0f;                       ///< the shader's alpha
};

/// @param diffuse, emissive  the model's render state
/// @param transparentPass    the fade reaches the shader's alpha there only
M2BatchColor M2BatchColorFor(M2Blend mode, bool lit, const Vector3f& trackColor,
                             const Vector3f& geosetColor, const Vector3f& diffuse,
                             const Vector3f& emissive, f32 elementAlpha, f32 fade,
                             bool transparentPass);

/// @brief The whole translation.
///
/// @p mirrored is the actor's reverse-culling bit. `SetupMaterial` picks front
/// or back from it and only drops to no culling on a two-sided material, so a
/// mirrored model draws its far faces rather than turning inside out.
M2DrawState M2StateFor(M2Blend mode, u16 materialFlags, bool mirrored = false);

/// @brief 12.1's depth-stencil rows without MSAA (`M2InitPipelineStateTable`
///        0x141904390), in the viewer's forward depth where 12.1's is reversed.
enum class M2DepthRow : u8 {
    Write = 0,   ///< tested and written
    NoWrite = 1, ///< tested only
    Equal = 3,   ///< only on the depth the prepass laid, nothing written
    Mark = 5,    ///< tested, written, and the stencil mark replaced
};

/// @brief Whether 12.1's prepass draws a batch (`CM2Scene_BeginDraw`
///        0x1418F7E50): layer 0 of an opaque list, at most AlphaKey at an alpha
///        of 0.99999 or more (the fade not counted), writing depth.
bool M2InPrepass(M2Blend mode, f32 elementAlpha, u16 materialFlags, u32 materialLayer);

/// @brief The row a draw takes (`M2SelectPipelineState` 0x1418FEE98): a prepass
///        draw (@p prepass) marks; an opaque colour draw while the prepass runs
///        (@p overPrepass, element 0x20) tests for the depth the prepass laid.
M2DepthRow M2DepthRowFor(bool prepass, bool overPrepass, u16 materialFlags);

gfx::DepthStencilDesc M2DepthStencilFor(M2DepthRow row);

/// @brief Clamp a raw `blendingMode` into the enum. Values above 7 do not occur
///        in shipped data; treating one as Opaque draws something rather than
///        indexing off the end of the tables.
M2Blend M2BlendFromRaw(u16 blendingMode);

} // namespace whiteout::flakes::renderer::profiles::wow
