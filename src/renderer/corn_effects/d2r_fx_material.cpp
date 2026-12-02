#include "renderer/corn_effects/d2r_fx_material.h"

#include <cornflakes/interface/binding/layer_program.hpp>
#include <cornflakes/interface/render/render_packet.hpp>

#include <cmath>
#include <cstring>

namespace whiteout::flakes::renderer::corn_effects {

namespace {

const ::whiteout::cornflakes::RendererProperty* Find(const ::whiteout::cornflakes::LayerRenderer& r,
                                                      std::string_view name) {
    for (const auto& p : r.properties)
        if (p.name == name)
            return &p;
    return nullptr;
}

// A toggle is stored all ones; one the bake left at its default is absent.
bool On(const ::whiteout::cornflakes::LayerRenderer& r, std::string_view name) {
    const auto* p = Find(r, name);
    return p != nullptr && p->numeric[0] != 0;
}

u32 U32(const ::whiteout::cornflakes::LayerRenderer& r, std::string_view name, u32 fallback = 0) {
    const auto* p = Find(r, name);
    return p ? p->numeric[0] : fallback;
}

f32 F32(const ::whiteout::cornflakes::LayerRenderer& r, std::string_view name, f32 fallback = 0.0f,
        usize lane = 0) {
    const auto* p = Find(r, name);
    if (!p)
        return fallback;
    f32 v = 0.0f;
    std::memcpy(&v, &p->numeric[lane], sizeof(v));
    return std::isfinite(v) ? v : fallback;
}

std::string Text(const ::whiteout::cornflakes::LayerRenderer& r, std::string_view name) {
    const auto* p = Find(r, name);
    return p ? std::string(p->text) : std::string();
}

// `Transparent.Type` (billboards, ribbons) and `Transparency.Type` (meshes) to
// the program's output mode, as D2R.exe's material setup maps them: additive
// multiplies by alpha, additive-no-alpha does not, and the two blends swap.
u32 ModeOfType(u32 type) {
    switch (type) {
    case 0:
        return 1;
    case 1:
        return 0;
    case 2:
        return 3;
    case 3:
        return 2;
    default:
        return 4;
    }
}

} // namespace

D2rFxMaterial ReadD2rFxMaterial(const ::whiteout::cornflakes::LayerRenderer& r) {
    D2rFxMaterial m;
    const std::string_view set = r.featureSetPath;
    const bool uber = set.find("Diablo_Uber") != std::string_view::npos ||
                      set.find("Diablo_Smoke") != std::string_view::npos;
    m.diffuse = set.find("Default_Billboard") != std::string_view::npos ||
                set.find("Default_Ribbon") != std::string_view::npos;
    const bool mesh = r.cls == ::whiteout::cornflakes::RendererClass::Mesh;
    const bool defaultMesh = set.find("Diablo_Default_Mesh") != std::string_view::npos;
    if (r.cls == ::whiteout::cornflakes::RendererClass::Light && set.find("Diablo_Light") != std::string_view::npos) {
        m.light = true;
        const f32 steepness = F32(r, "LightAttenuation.AttenuationSteepness", 0.5f);
        m.lightExponent = std::isfinite(steepness) ? steepness * 8.0f : 4.0f;
        return m;
    }
    if (r.cls == ::whiteout::cornflakes::RendererClass::Light && set.find("Diablo_Decal") != std::string_view::npos) {
        using M = D2rFxMaterial;
        m.decal = On(r, "Decal.ApplyToAlbedo") && !Text(r, "Decal.DiffuseMap").empty();
        m.maps[M::Base] = Text(r, "Decal.DiffuseMap");
        // What else the decal lays on what it covers (ps_models_p's decal loop):
        // its normal in the box's frame, the ORM map's channels, and light.
        if (On(r, "Decal.ApplyToNormal"))
            m.maps[M::DecalNormal] = Text(r, "Decal.NormalMap");
        if (On(r, "Decal.ApplyToRoughness") || On(r, "Decal.ApplyToMetalness") || On(r, "Decal.ApplyToOcclusion"))
            m.maps[M::DecalOrm] = Text(r, "Decal.OrmMap");
        if (On(r, "Emissive"))
            m.maps[M::DecalEmissive] = Text(r, "Decal.EmissiveMap");
        m.decalNormal = !m.maps[M::DecalNormal].empty();
        const bool orm = !m.maps[M::DecalOrm].empty();
        m.decalRoughness = orm && On(r, "Decal.ApplyToRoughness");
        m.decalMetalness = orm && On(r, "Decal.ApplyToMetalness");
        m.decalOcclusion = orm && On(r, "Decal.ApplyToOcclusion");
        m.decalEmissive = !m.maps[M::DecalEmissive].empty();
        m.mode = 3;
        return m;
    }
    const bool liquid = set.find("Diablo_Liquid") != std::string_view::npos;
    m.liquid = liquid;
    m.drawn = (uber || m.diffuse || liquid) && !mesh;
    m.trackedMesh = mesh && On(r, "ModelInstanceTracking") && (uber || defaultMesh);
    if (mesh && !r.meshPath.empty()) {
        if (uber || defaultMesh || liquid)
            m.meshKind = D2rFxMaterial::MeshKind::Effect;
        else if (set.find("Diablo_Standard_Mesh") != std::string_view::npos)
            m.meshKind = D2rFxMaterial::MeshKind::Standard;
    }
    if (!m.drawn && !m.trackedMesh && m.meshKind == D2rFxMaterial::MeshKind::None)
        return m;
    // A Standard mesh's albedo is its model's, read where it is drawn.
    m.diffuse = m.diffuse || defaultMesh || m.meshKind == D2rFxMaterial::MeshKind::Standard;

    using M = D2rFxMaterial;
    if (liquid) {
        // ps_popcorn_liquid_billboard_p: the base at its own scale and offset,
        // the mask, normal and speckle maps, one distortion map.
        m.maps[M::Base] = Text(r, "Liquid.LiquidBase");
        m.maps[M::LiquidMask] = Text(r, "Liquid.LiquidMask");
        m.maps[M::LiquidNormal] = Text(r, "Liquid.NormalMap");
        m.maps[M::Speckle] = Text(r, "Liquid.SpeckleMap");
        if (On(r, "UVDistortion"))
            m.maps[M::DistortBlend] = Text(r, "UVDistortion.BlendDistort");
        if (On(r, "AlphaRemap"))
            m.maps[M::AlphaRemap] = Text(r, "AlphaRemap.AlphaMap");
        m.liquidBaseOp = U32(r, "Liquid.LiquidBaseOp");
        m.liquidBaseInvert = On(r, "Liquid.LiquidBaseInvert");
        m.headlight = {F32(r, "Liquid.HeadlightContribution", 1.0f, 0),
                       F32(r, "Liquid.HeadlightContribution", 0.002f, 1)};
    } else {
        m.maps[M::Base] = m.diffuse ? Text(r, "Diffuse.DiffuseMap") : Text(r, "Blend.TextureBase");
    }
    // FastLit and FullLit both light it (D2R.exe's material flag 0x2000); the
    // lit program with a normal map is picked when `Lit.NormalMap` names one.
    m.lit = On(r, "FastLit") || On(r, "FullLit");
    if (m.lit)
        m.maps[M::LitNormal] = Text(r, "Lit.NormalMap");
    m.normalWrap = On(r, "NormalWrap") ? F32(r, "NormalWrap.WrapFactor") : 0.0f;
    if (mesh && On(r, "VertexDisplacement"))
        m.maps[M::Displacement] = Text(r, "VertexDisplacement.DisplacementMap");
    m.displacement = !m.maps[M::Displacement].empty();
    if (mesh && On(r, "Animation")) {
        m.animSkeleton = Text(r, "Animation.Skeleton");
        m.animFile = Text(r, "Animation.AnimationFile");
        m.animSpeed = F32(r, "Animation.Speed", 1.0f);
        m.animLoops = U32(r, "Animation.LoopCount");
        m.animated = !m.animSkeleton.empty() && !m.animFile.empty();
    }
    if (!m.diffuse && !liquid) {
        if (On(r, "Blend"))
            m.maps[M::Blend] = Text(r, "Blend.TextureBlend");
        if (On(r, "BlendMask"))
            m.maps[M::BlendMask] = Text(r, "BlendMask.Mask");
        if (On(r, "AlphaMask"))
            m.maps[M::AlphaMask] = Text(r, "AlphaMask.Mask");
        if (On(r, "UVDistortion")) {
            m.maps[M::DistortBlend] = Text(r, "UVDistortion.BlendDistort");
            m.maps[M::DistortMask] = Text(r, "UVDistortion.MaskDistort");
        }
        if (On(r, "AlphaRemap"))
            m.maps[M::AlphaRemap] = Text(r, "AlphaRemap.AlphaMap");
        if (On(r, "GradientRemap"))
            m.maps[M::Gradient] = Text(r, "GradientRemap.GradientMap");
        if (On(r, "Fresnel"))
            m.maps[M::Fresnel] = Text(r, "Fresnel.Gradient");
    }
    m.blend = !m.maps[M::Blend].empty();
    m.blendMask = !m.maps[M::BlendMask].empty();
    m.uvDistortion = !m.maps[M::DistortBlend].empty() || !m.maps[M::DistortMask].empty();
    m.alphaRemap = !m.maps[M::AlphaRemap].empty();
    m.dissolve = m.alphaRemap && On(r, "AlphaRemap.Dissolve");
    m.gradient = !m.maps[M::Gradient].empty();
    m.physicalExposure = On(r, "Exposure") && On(r, "Exposure.PhysicalExposure");
    m.atlasBlending = On(r, "Atlas") && U32(r, "Atlas.Blending") == 1;
    m.fresnel = !m.maps[M::Fresnel].empty();
    m.fresnelOp = U32(r, "Fresnel.BlendOp");
    m.fresnelToColor = On(r, "Fresnel.ApplyToColor");
    m.fresnelToAlpha = On(r, "Fresnel.ApplyToAlpha");
    m.fresnelDoubleSided = On(r, "Fresnel.DoubleSided");
    m.backfaceCulling = On(r, "BackfaceCulling");

    m.blendOp = U32(r, "Blend.BlendOp");
    m.blendMaskOp = U32(r, "BlendMask.MaskOp");
    m.alphaMaskOp = U32(r, "AlphaMask.MaskOp");
    m.alphaOnly = On(r, "AlphaMask.AlphaOnly");
    m.atlasAlphaOnly = On(r, "AlphaMask.AtlasAlphaOnly");
    m.blendMaskInvert = On(r, "BlendMask.Invert");
    m.alphaMaskInvert = On(r, "AlphaMask.Invert");

    if (On(r, "Transparency"))
        m.mode = ModeOfType(U32(r, "Transparency.Type"));
    else if (On(r, "Transparent"))
        m.mode = ModeOfType(U32(r, "Transparent.Type"));
    else if (On(r, "Opaque"))
        m.mode = 4;
    if (On(r, "Multiplicative"))
        m.mode = 5;
    if (m.mode == 4 && U32(r, "Opaque.Type") == 1)
        m.opaqueCutoff = F32(r, "Opaque.MaskThreshold", 0.5f);

    m.soft = On(r, "SoftParticles") && F32(r, "SoftParticles.SoftnessDistance") > 0.0f;
    m.softness = F32(r, "SoftParticles.SoftnessDistance");
    m.mipBias = F32(r, "General.MipBias");
    return m;
}

Vector4f D2rFxStreams::Lane::At(u32 p, const Vector4f& fallback) const {
    if (!values || static_cast<usize>(p) * 4 + 3 >= count)
        return fallback;
    const f32* v = values + static_cast<usize>(p) * 4;
    return {v[0], v[1], v[2], v[3]};
}

D2rFxStreams::D2rFxStreams(std::span<const ::whiteout::cornflakes::NamedStream> named, bool physicalExposure,
                           bool liquid)
    : physical_(physicalExposure), liquid_(liquid) {
    const auto bind = [&](Lane& lane, std::string_view name) {
        for (const auto& s : named)
            if (s.name == name && !s.values.empty()) {
                lane.values = s.values.data();
                lane.count = s.values.size();
                return;
            }
    };
    bind(baseST_, "Blend.BaseUVScaleAndOffset");
    if (!baseST_.values)
        bind(baseST_, "Diffuse.UVScaleAndOffset");
    bind(blendST_, "Blend.BlendUVScaleAndOffset");
    bind(blendMaskST_, "BlendMask.BlendMaskUVScaleAndOffset");
    bind(alphaMaskST_, "AlphaMask.AlphaMaskUVScaleAndOffset");
    bind(baseContribution_, "Blend.BaseContribution");
    bind(blendContribution_, "Blend.BlendContribution");
    bind(distortBlendIntensity_, "UVDistortion.BlendDistortIntensity");
    bind(distortMaskIntensity_, "UVDistortion.MaskDistortIntensity");
    bind(distortBlendST_, "UVDistortion.BlendDistortUVScaleAndOffset");
    bind(distortMaskST_, "UVDistortion.MaskDistortUVScaleAndOffset");
    bind(alphaCursor_, "AlphaRemap.AlphaCursor");
    bind(gradientCursor_, "GradientRemap.GradientCursor");
    bind(dissolveST_, "AlphaRemap.DissolveUVScaleAndOffset");
    bind(intensity_, "Exposure.PhysicalIntensity");
    bind(multiplier_, "Exposure.ExposureMultiplier");
    bind(fade_, "MonsterFade.Fade");
    bind(fresnelCursor_, "Fresnel.FresnelCursor");
    bind(displaceST_, "VertexDisplacement.DisplacementUVScaleAndOffset");
    bind(displaceDistance_, "VertexDisplacement.DisplacementDistance");
    if (liquid_) {
        bind(baseST_, "Liquid.LiquidBaseUVScaleAndOffset");
        bind(roughness_, "Liquid.Roughness");
        bind(normalIntensity_, "Liquid.NormalIntensity");
        bind(speckleIntensity_, "Liquid.SpeckleIntensity");
        bind(cubemapIntensity_, "Liquid.CubemapIntensity");
        bind(alphaThreshold_, "Liquid.AlphaThreshold");
        bind(liquidHardness_, "Liquid.LiquidHardness");
        bind(edgeHardness_, "Liquid.EdgeHardness");
        bind(edgeControl_, "Liquid.EdgeControl");
        bind(centerColor_, "Liquid.CenterColor");
        bind(edgeColor_, "Liquid.EdgeColor");
    }
}

void D2rFxStreams::Displacement(u32 p, Vector4f& st, f32& distance) const {
    st = displaceST_.At(p, {1, 1, 0, 0});
    distance = displaceDistance_.At(p, {0, 0, 0, 0}).x;
}

D2rFxVertex D2rFxStreams::Particle(u32 p, f32& fade) const {
    constexpr Vector4f kIdentityST = {1, 1, 0, 0};
    constexpr Vector4f kOne = {1, 1, 1, 1};
    constexpr Vector4f kZero = {0, 0, 0, 0};
    D2rFxVertex v;
    v.baseST = baseST_.At(p, kIdentityST);
    v.blendST = blendST_.At(p, kIdentityST);
    v.blendMaskST = blendMaskST_.At(p, kIdentityST);
    v.alphaMaskST = alphaMaskST_.At(p, kIdentityST);
    v.contrib = {baseContribution_.At(p, kOne).x, blendContribution_.At(p, kOne).x,
                 distortBlendIntensity_.At(p, kZero).x, distortMaskIntensity_.At(p, kZero).x};
    v.distortBlendST = distortBlendST_.At(p, kIdentityST);
    v.distortMaskST = distortMaskST_.At(p, kIdentityST);
    const Vector4f alphaCursor = alphaCursor_.At(p, kZero);
    const Vector4f gradientCursor = gradientCursor_.At(p, kZero);
    v.cursors = {alphaCursor.x, alphaCursor.y, gradientCursor.x, gradientCursor.y};
    v.dissolveST = dissolveST_.At(p, kIdentityST);
    // `ExposureMultiplier * PhysicalIntensity / pi * exposure` under
    // PhysicalExposure. The game's frame exposure is not the viewer's; every
    // effect read leaves the intensity at 2000, which this takes as 1.
    constexpr f32 kDefaultIntensity = 2000.0f;
    const f32 multiplier = multiplier_.At(p, kOne).x;
    const f32 intensity = intensity_.At(p, {kDefaultIntensity, 0, 0, 0}).x / kDefaultIntensity;
    v.misc = {physical_ ? multiplier * intensity : multiplier, 0.0f, fresnelCursor_.At(p, kZero).x, 0.0f};
    fade = fade_.At(p, kOne).x;
    if (liquid_) {
        // The liquid program's eight scalars and its two colours, which its
        // vertex program decodes from sRGB.
        v.blendST = {roughness_.At(p, kOne).x, normalIntensity_.At(p, kOne).x, speckleIntensity_.At(p, kZero).x,
                     cubemapIntensity_.At(p, kZero).x};
        v.blendMaskST = {alphaThreshold_.At(p, kZero).x, liquidHardness_.At(p, kOne).x, edgeHardness_.At(p, kOne).x,
                         edgeControl_.At(p, kZero).x};
        const Vector4f center = centerColor_.At(p, kOne);
        const Vector4f edge = edgeColor_.At(p, kOne);
        const Vector3f c = D2rFxLinearColor({center.x, center.y, center.z});
        const Vector3f e = D2rFxLinearColor({edge.x, edge.y, edge.z});
        v.alphaMaskST = {c.x, c.y, c.z, 0.0f};
        v.distortMaskST = {e.x, e.y, e.z, 0.0f};
        v.misc.x = 1.0f;
    }
    return v;
}

Vector3f D2rFxLinearColor(const Vector3f& c) {
    const auto one = [](f32 x) {
        return x < 0.04045f ? x * 0.0773993808f : std::pow(std::fabs(x + 0.055f) * 0.947867299f, 2.4f);
    };
    return {one(c.x), one(c.y), one(c.z)};
}

} // namespace whiteout::flakes::renderer::corn_effects
