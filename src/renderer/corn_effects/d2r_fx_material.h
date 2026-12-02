#pragma once

// ============================================================================
// Diablo II Resurrected's effect materials, as a draw needs them.
//
// A D2R `.particles` renderer names its material by feature set
// (`vfx/materials/Diablo_Uber.pkma`, `..._Ribbon`, `Diablo_Smoke`, PopcornFX's
// own `Default_Billboard`) and carries the material's switches as renderer
// properties; each particle carries the rest as named streams
// (`Blend.BaseUVScaleAndOffset`, `Exposure.ExposureMultiplier`, ...). This
// reads both into what d2r_fx.slang draws with. Which property means what was
// read in D2R.exe's material setup and in the game's own program; see the
// shader's header.
// ============================================================================

#include "renderer/types.h"
#include "whiteout/flakes/types.h"

#include <array>
#include <span>
#include <string>
#include <string_view>

namespace whiteout::cornflakes {
struct LayerRenderer;
struct NamedStream;
} // namespace whiteout::cornflakes

namespace whiteout::flakes::renderer::corn_effects {

struct D2rFxMaterial {
    enum Map : u8 {
        Base,
        Blend,
        BlendMask,
        AlphaMask,
        DistortBlend,
        DistortMask,
        AlphaRemap,
        Gradient,
        Fresnel,      ///< A mesh's only.
        LitNormal,    ///< `Lit.NormalMap` under FastLit or FullLit.
        Displacement, ///< `VertexDisplacement.DisplacementMap`, a mesh's.
        LiquidMask,   ///< Liquid's; its base is Base.
        LiquidNormal,
        Speckle,
        DecalNormal, ///< A decal's; its diffuse is Base.
        DecalOrm,
        DecalEmissive,
        MapCount
    };
    /// Read without an sRGB view whatever the file says: the program decodes
    /// the gradients' sRGB itself, and the rest are data.
    static bool Linear(u32 map) {
        return map == Gradient || map == Fresnel || map == LitNormal || map == Displacement ||
               map == LiquidNormal || map == DecalNormal || map == DecalOrm;
    }

    /// Whether this renderer is one d2r_fx.slang draws: an Uber, Smoke, Liquid or
    /// core billboard/ribbon material. Light, decal and stencil ones are not.
    bool drawn = false;
    /// A Mesh renderer under ModelInstanceTracking: it draws the model the
    /// effect is the object effect of (`CreateAnimatedModelInstance`), with this
    /// material, in place of its own mesh. Drawn by the model's shading.
    bool trackedMesh = false;
    /// A Mesh renderer's particle that tracks no model instance (its
    /// `AnimatedModelInstanceIds` 0) draws the renderer's `.model`
    /// (`pkMeshPolicy`): an Uber, Smoke or Default mesh with this material, a
    /// Standard mesh with its model's own albedo, lit by the key light.
    enum class MeshKind : u8 { None, Effect, Standard };
    MeshKind meshKind = MeshKind::None;
    /// A Light renderer under Diablo_Light: each particle is a point light
    /// (D2rStandardShading lights the models with them).
    bool light = false;
    /// The light's falloff exponent: `LightAttenuation.AttenuationSteepness`
    /// times 8, as D2R.exe 0x1409AFF50 stores it.
    f32 lightExponent = 4.0f;
    /// A Light renderer under Diablo_Decal: each particle lays its
    /// `Decal.DiffuseMap` (`maps[Base]`) on what lies in its box (D2rFxDraw).
    bool decal = false;
    /// The decal's `Decal.ApplyToNormal`, `ApplyToRoughness`, `ApplyToMetalness`
    /// and `ApplyToOcclusion` where it names the map, and `Emissive`.
    bool decalNormal = false;
    bool decalRoughness = false;
    bool decalMetalness = false;
    bool decalOcclusion = false;
    bool decalEmissive = false;
    /// FastLit or FullLit: lit by the scene as the models are (the programs'
    /// POPCORN_LIGHTING), through `Lit.NormalMap` where it names one.
    bool lit = false;
    /// `NormalWrap.WrapFactor`: n.l taken as n.l * (1 - w) + w.
    f32 normalWrap = 0.0f;
    /// Diablo_Liquid, _Mesh and _Ribbon: drawn by psD2rFxLiquid.
    bool liquid = false;
    u32 liquidBaseOp = 0;        ///< Liquid.LiquidBaseOp, as Blend.BlendOp's four
    bool liquidBaseInvert = false;
    Vector2f headlight = {1.0f, 0.002f}; ///< Liquid.HeadlightContribution: diffuse, specular
    /// VertexDisplacement on a mesh: its vertices pushed along their normals.
    bool displacement = false;
    /// Animation on a mesh: each particle an instance of its own `.model`
    /// (vvCreateAnimatedModelInstance), skinned to `Animation.Skeleton` and
    /// playing `Animation.AnimationFile` from its birth at `Animation.Speed`,
    /// `Animation.LoopCount` times (0 for ever).
    bool animated = false;
    std::string animSkeleton;
    std::string animFile;
    f32 animSpeed = 1.0f;
    u32 animLoops = 0;
    /// PopcornFX's own Default_Billboard / Default_Ribbon: an RGBA diffuse map.
    bool diffuse = false;
    std::array<std::string, MapCount> maps{};

    bool blend = false;
    bool blendMask = false;
    bool uvDistortion = false;
    bool alphaRemap = false;
    bool dissolve = false;
    bool gradient = false;
    bool soft = false;
    bool physicalExposure = false;
    bool atlasBlending = false;
    bool fresnel = false;
    u32 fresnelOp = 0;
    bool fresnelToColor = false;
    bool fresnelToAlpha = false;
    bool fresnelDoubleSided = false;
    bool backfaceCulling = false;

    u32 blendOp = 0;
    u32 blendMaskOp = 0;
    u32 alphaMaskOp = 0;
    bool alphaOnly = false;
    bool atlasAlphaOnly = false;
    bool blendMaskInvert = false;
    bool alphaMaskInvert = false;

    /// d2r_fx.slang's output: 0 additive without alpha, 1 additive, 2
    /// premultiplied, 3 alpha blend, 4 opaque, 5 multiplicative.
    u32 mode = 1;
    f32 opaqueCutoff = 0.0f;
    f32 mipBias = 0.0f;
    f32 softness = 0.0f; ///< In sim units.

    bool Blends() const {
        return mode != 4;
    }
};

D2rFxMaterial ReadD2rFxMaterial(const ::whiteout::cornflakes::LayerRenderer& renderer);

/// The material's per-particle inputs, index-parallel with the quad vertices
/// (CornEffectsVertex) cornflakes' billboarder builds. 160 bytes. A liquid
/// takes the lanes its program has no use for (D2rFxStreams::Particle):
/// blendST its roughness, normal, speckle and cubemap intensities, blendMaskST
/// its alpha threshold and the liquid, edge hardness and edge control,
/// alphaMaskST its centre colour and distortMaskST its edge colour.
struct D2rFxVertex {
    Vector4f baseST = {1, 1, 0, 0};
    Vector4f blendST = {1, 1, 0, 0};
    Vector4f blendMaskST = {1, 1, 0, 0};
    Vector4f alphaMaskST = {1, 1, 0, 0};
    Vector4f contrib = {1, 1, 0, 0}; ///< base, blend, blend distortion, mask distortion
    Vector4f distortBlendST = {1, 1, 0, 0};
    Vector4f distortMaskST = {1, 1, 0, 0};
    Vector4f cursors = {0, 0, 0, 0}; ///< alpha remap .xy, gradient .zw
    Vector4f dissolveST = {1, 1, 0, 0};
    Vector4f misc = {1, 0, 0, 0};    ///< .x exposure, .y atlas blend, .z fresnel cursor
};
static_assert(sizeof(D2rFxVertex) == 160);

/// One packet's named streams, looked up once: each particle's inputs read
/// from them, defaulting where the effect binds none.
class D2rFxStreams {
public:
    D2rFxStreams(std::span<const ::whiteout::cornflakes::NamedStream> named, bool physicalExposure,
                 bool liquid = false);
    /// @p particle's inputs, its colour's alpha times its fade into @p fade.
    D2rFxVertex Particle(u32 particle, f32& fade) const;
    /// A mesh particle's `VertexDisplacement`: the map's scale and offset, and
    /// how far a full value pushes a vertex (model units).
    void Displacement(u32 particle, Vector4f& st, f32& distance) const;

private:
    struct Lane {
        const f32* values = nullptr;
        usize count = 0;
        Vector4f At(u32 p, const Vector4f& fallback) const;
    };
    Lane baseST_, blendST_, blendMaskST_, alphaMaskST_, baseContribution_, blendContribution_;
    Lane distortBlendIntensity_, distortMaskIntensity_, distortBlendST_, distortMaskST_;
    Lane alphaCursor_, gradientCursor_, dissolveST_, intensity_, multiplier_, fade_, fresnelCursor_;
    Lane displaceST_, displaceDistance_;
    Lane roughness_, normalIntensity_, speckleIntensity_, cubemapIntensity_;
    Lane alphaThreshold_, liquidHardness_, edgeHardness_, edgeControl_, centerColor_, edgeColor_;
    bool physical_ = false;
    bool liquid_ = false;
};

/// sRGB-encoded particle colour, as the game's vertex program decodes it.
Vector3f D2rFxLinearColor(const Vector3f& srgb);

} // namespace whiteout::flakes::renderer::corn_effects
