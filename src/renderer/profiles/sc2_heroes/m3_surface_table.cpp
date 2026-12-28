#include "m3_surface_table.h"

#include "io/m3/m3_model_adapter.h"
#include "renderer/ribbon/ribbon_constants.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <string>
#include <unordered_map>

namespace whiteout::flakes::renderer::profiles::sc2_heroes {

namespace {

using ::whiteout::m3::BlendMode;
using ::whiteout::m3::ColorChannelSelect;
using ::whiteout::m3::LayerBlendOp;
using ::whiteout::m3::MaterialClass;
using ::whiteout::m3::Model;
using ::whiteout::m3::SpecularMode;
using ::whiteout::m3::StandardMaterial;
using ::whiteout::m3::TextureLayer;
using ::whiteout::m3::TextureLayerFlag;
using ::whiteout::m3::UVMappingMode;
using io::M3LayerSlot;

/// LAYR flag bits WhiteoutLib's enum does not name.
constexpr u32 kLayerFresnelSaturate = 0x20000u;
constexpr u32 kLayerFresnelLocal = 0x10000u;
constexpr u32 kLayerUvRandomOffset = 0x2000u;

static_assert(kM3LayerCount == static_cast<u32>(M3LayerSlot::Count));
static_assert(kM3LayerNormal == static_cast<u32>(M3LayerSlot::Normal));
static_assert(kM3LayerAlphaMask == static_cast<u32>(M3LayerSlot::AlphaMask));
static_assert(kM3LayerAlphaMask2 == static_cast<u32>(M3LayerSlot::AlphaMask2));
static_assert(kM3LayerEnvironment == static_cast<u32>(M3LayerSlot::Environment));
static_assert(kM3LayerAmbientOcclusion == static_cast<u32>(M3LayerSlot::AmbientOcclusion));
static_assert(kM3LayerSpecular == static_cast<u32>(M3LayerSlot::Specular));
static_assert(kM3LayerNormalBlendNormal == static_cast<u32>(M3LayerSlot::NormalBlendNormal));
static_assert(kM3LayerHeight == static_cast<u32>(M3LayerSlot::Height));
static_assert(kM3RegisterPoolSize == sizeof(kM3RegisterPool));

/// Bind-pose colour, multiply, add and map alpha. Retail multiplies all four
/// channels, so a mask layer's multiply IS its weight (Blizzard's own Warcraft
/// III conversions fade a ghost with `alphaLayer1.rgbMultiply = 0.66`); the
/// colour reaches only a solid layer's ConstantColor (0x1028AD120). A zero is
/// a zero: 3% of the shipped models switch a layer off with one.
void LayerTint(const TextureLayer& layer, M3Layer& out) {
    out.color = io::M3LayerColorRest(layer);
    const f32 mul = io::M3LayerMultiply(layer, layer.rgbMultiply.initValue);
    out.tint = {mul, mul, mul, mul};
    out.add = io::M3LayerAdd(layer, layer.rgbAdd.initValue);
    out.mapAlpha = io::M3LayerMapAlphaRest(layer);
}

/// The invert and the clamp (M3Layer::invert, ::clampColor).
void LayerOps(const TextureLayer& layer, M3Layer& out) {
    const u32 f = static_cast<u32>(layer.flags);
    out.invert = (f & static_cast<u32>(TextureLayerFlag::ColorInvert)) ? u8{1} : u8{0};
    out.clampColor = (f & static_cast<u32>(TextureLayerFlag::ColorClamp)) != 0 &&
                             (f & (static_cast<u32>(TextureLayerFlag::ColorAdd) |
                                   static_cast<u32>(TextureLayerFlag::ColorMultiply))) != 0
                         ? u8{1}
                         : u8{0};
}

u32 LayerWrapFlags(const TextureLayer& layer) {
    const u32 f = static_cast<u32>(layer.flags);
    return ((f & static_cast<u32>(TextureLayerFlag::UVWrapX)) ? 0x1u : 0u) |
           ((f & static_cast<u32>(TextureLayerFlag::UVWrapY)) ? 0x2u : 0u);
}

/// psmateriallayer.fx CalcFresnelTerm's constants, straight off the LAYR.
///
/// `fresnelMin`/`fresnelMax` ARE the bias/scale pair `saturate(f * scale +
/// bias)` wants: the engine uploads LAYR +420..+428 verbatim
/// (`Material_UploadLayerFresnelTransform`), and Star2Exporter writes max - min
/// into the second (`ExportFresnelMinMax`) — see M3Layer::fresnelExponentBiasScale.
///
/// The transform's parts: mask, translation and the two rotations, which turn
/// about the camera's axes and so are composed per draw. LAYR 0x10000 takes
/// it into the model's frame.
///
/// `b_i<Layer>FresnelSaturate` is LAYR 0x20000 (the layer key builder,
/// 0x102B5B8E0): `1 - saturate(-dot(N,V))` rather than `1 - abs(dot(N,V))`.
/// The two differ only where the normal faces away from the camera.
void ResolveFresnel(const TextureLayer& layer, M3Layer& out) {
    out.fresnelMode = static_cast<u8>(layer.fresnelMode);
    if (out.fresnelMode == 0)
        return;
    out.fresnelExponentBiasScale = {layer.fresnelExponent, layer.fresnelMin, layer.fresnelMax};
    const u32 f = static_cast<u32>(layer.flags);
    out.fresnelSaturate = (f & kLayerFresnelSaturate) != 0;
    if ((f & static_cast<u32>(TextureLayerFlag::FresnelTransform)) == 0)
        return;
    out.fresnelFlags = 0x1u;
    if ((f & static_cast<u32>(TextureLayerFlag::FresnelNormalize)) != 0)
        out.fresnelFlags |= 0x2u;
    if ((f & kLayerFresnelLocal) != 0)
        out.fresnelFlags |= 0x4u;
    out.fresnelMask = layer.fresnelMask;
    out.fresnelTranslation = layer.fresnelTranslation;
    out.fresnelRotation = layer.fresnelRotation;
}

/// Resolve one MATM entry into @p s — the shared half of the geoset loop and
/// the appended per-`RIB_` block. Leaves `s.valid` false when the entry does
/// not resolve to a standard material, exactly as the loop always did.
// The pool registers: every textured 2D layer one, the height map's always
// the first, which M3ParallaxOffset reads without a register switch, then the
// rest in slot order. The census's widest material fills 10 of the 13; past
// them a layer is off.
void AssignRegisters(M3Surface& s) {
    u32 next = 0;
    if (s.layers[kM3LayerHeight].mode == 1)
        s.layers[kM3LayerHeight].reg = static_cast<u8>(next++);
    // Creep's noise takes the one after, which M3CreepHeight reads the same way.
    if (s.creep)
        s.layers[kM3LayerNormalBlendNormal].reg = static_cast<u8>(next++);
    for (u32 slot = 0; slot < kM3LayerCount; ++slot) {
        M3Layer& l = s.layers[slot];
        if (l.cube || slot == kM3LayerHeight || l.mode != 1 || (s.creep && slot == kM3LayerNormalBlendNormal))
            continue;
        if (next < kM3RegisterPoolSize)
            l.reg = static_cast<u8>(next++);
        else
            l.mode = 0;
    }
}

// A DIS_ (U4): its normal map on the Normal slot and its strength map on the
// AlphaMask slot, both read raw and each by its layer's own mapping and channel
// (psdisplacement.fx). It blends like a transparent surface, but only into the
// distortion buffer.
void ResolveDisplacementMaterial(const Model& model, u32 matmIndex,
                                 const std::unordered_map<std::string, i32>& textureIndex, M3Producer producer,
                                 M3Surface& s) {
    if (matmIndex >= model.materialMaps.size())
        return;
    const auto& map = model.materialMaps[matmIndex];
    if (map.materialType != ::whiteout::m3::MaterialType::Displacement ||
        map.materialIndex >= model.displacementMaterials.size())
        return;
    const auto& dis = model.displacementMaterials[map.materialIndex];
    s = M3Surface{};
    s.valid = true;
    s.kind = M3SurfaceKind::Displacement;
    s.blendMode = BlendMode::AlphaBlend;
    s.priority = static_cast<i32>(dis.priority);
    s.displaceIndex = static_cast<i32>(map.materialIndex);
    s.displaceStrength = dis.strength.initValue;
    s.vertexAlpha = (dis.unknown & io::kM3DisplacementVertexAlpha) != 0;
    const auto take = [&](const std::optional<TextureLayer>& src, u32 slot) {
        if (!src || !io::M3LayerActive(*src))
            return;
        M3Layer& out = s.layers[slot];
        out.mode = io::M3LayerHasTexture(*src) ? u8{1} : u8{2};
        if (out.mode == 1) {
            const auto it = textureIndex.find(io::M3TextureKey(io::M3CleanPath(src->texturePath), false, true));
            if (it != textureIndex.end())
                out.textureId = it->second;
        }
        out.uvMapping = static_cast<u8>(src->uvMapping);
        out.uvRandomOffset = (static_cast<u32>(src->flags) & kLayerUvRandomOffset) != 0;
        out.uvSource = static_cast<u8>(M3UvSourceFor(src->uvMapping, out.uvRandomOffset, producer));
        out.particleFlipbookUv = src->uvMapping == UVMappingMode::ParticleFlipbook;
        out.uvTransformId = io::M3UvTransformId(io::M3DisplacementLayerIndex(model, map.materialIndex),
                                                static_cast<M3LayerSlot>(slot));
        // The strength is a mask: its alpha unless the author picked a channel.
        out.channels = static_cast<u8>(slot != kM3LayerNormal && src->colorType == ColorChannelSelect::RGB
                                           ? ColorChannelSelect::Alpha
                                           : src->colorType);
        out.wrapFlags = LayerWrapFlags(*src);
        LayerTint(*src, out);
        LayerOps(*src, out);
        ResolveFresnel(*src, out);
    };
    take(dis.normalMap, kM3LayerNormal);
    take(dis.strengthMap, static_cast<u32>(M3LayerSlot::AlphaMask));
    AssignRegisters(s);
}

// An STBM, the "splat terrain bake": the game blends its diffuse, normal and
// specular into the terrain's own under a mask alpha (terrainblend.fx
// BLEND_PROJECTOR_*). With the grid for terrain that is a lit surface blended
// by the diffuse's alpha.
void ResolveSplatBakeMaterial(const Model& model, u32 matmIndex,
                              const std::unordered_map<std::string, i32>& textureIndex, M3Surface& s) {
    if (matmIndex >= model.materialMaps.size())
        return;
    const auto& map = model.materialMaps[matmIndex];
    if (map.materialType != ::whiteout::m3::MaterialType::SplatTerrainBake ||
        map.materialIndex >= model.stbMaterials.size())
        return;
    const auto& stb = model.stbMaterials[map.materialIndex];
    s = M3Surface{};
    s.valid = true;
    s.blendMode = BlendMode::AlphaBlend;
    // `view` is the slot whose texture view the map was collected under.
    const auto take = [&](const std::optional<TextureLayer>& src, M3LayerSlot slot, M3LayerSlot view, u8 channels) {
        if (!src || !io::M3LayerHasTexture(*src))
            return;
        M3Layer& out = s.layers[static_cast<u32>(slot)];
        out.mode = 1;
        const auto key = io::M3TextureKey(io::M3CleanPath(src->texturePath), false, io::M3SlotIsLinear(view));
        if (const auto it = textureIndex.find(key); it != textureIndex.end())
            out.textureId = it->second;
        out.channels = channels;
        out.wrapFlags = LayerWrapFlags(*src);
        out.uvSource = static_cast<u8>(M3UvSourceFor(UVMappingMode::ExplicitUV0, false, M3Producer::Ribbon));
    };
    using Slot = M3LayerSlot;
    if (stb.diffuseMap) {
        take(stb.diffuseMap, Slot::Diffuse, Slot::Diffuse, static_cast<u8>(stb.diffuseMap->colorType));
        take(stb.diffuseMap, Slot::AlphaMask, Slot::Diffuse, static_cast<u8>(ColorChannelSelect::Alpha));
    }
    if (stb.normalMap)
        take(stb.normalMap, Slot::Normal, Slot::Normal, static_cast<u8>(stb.normalMap->colorType));
    // terrainblend.fx takes the bake's specular as one value, its luminance.
    if (stb.specularMap)
        take(stb.specularMap, Slot::Specular, Slot::Specular, kM3ChannelsLuminance);
    AssignRegisters(s);
}

// A VOL_, the uniform volume (CVolumeMaterialUniform, 0x1028DAFC0): fog as
// thick as the mesh is deep, blended 0 alpha or 1 alpha-add. Its blend 2 needs
// b_iVolumeMod, which nothing found sets, so it stays undrawn. Every shipped
// colour layer is a solid colour; a textured one would read its colour too,
// with no texture.
void ResolveVolumeMaterial(const Model& model, u32 matmIndex, M3Surface& s) {
    if (matmIndex >= model.materialMaps.size())
        return;
    const auto& map = model.materialMaps[matmIndex];
    if (map.materialType != ::whiteout::m3::MaterialType::Volume ||
        map.materialIndex >= model.volumeMaterials.size())
        return;
    const auto& vol = model.volumeMaterials[map.materialIndex];
    if (vol.blendMode > 1)
        return;
    s = M3Surface{};
    s.valid = true;
    s.kind = M3SurfaceKind::Volume;
    s.blendMode = vol.blendMode == 1 ? BlendMode::AlphaAdd : BlendMode::AlphaBlend;
    s.twoSided = true;
    s.volumeIndex = static_cast<i32>(map.materialIndex);
    s.volumeDensity = vol.density.initValue;
    s.volumeExponential = vol.falloffType == ::whiteout::m3::VolumeFalloffType::Exponential;
    if (vol.alphaThreshold > 0)
        s.alphaTestThreshold = std::min(static_cast<f32>(vol.alphaThreshold) / 255.0f, 1.0f);
    if (vol.colorMap && io::M3LayerActive(*vol.colorMap)) {
        M3Layer& out = s.layers[static_cast<u32>(M3LayerSlot::Diffuse)];
        out.mode = 2;
        out.channels = static_cast<u8>(ColorChannelSelect::RGBA);
        LayerTint(*vol.colorMap, out);
    }
}

// A VON_, the noisy volume (CVolumeMaterialNoisy, 0x1028D9910): psvolume.fx
// VolumeNoisy marches its two noise maps 40 steps through the mesh and blends
// the sum over the scene as alpha. Each noise map is the volume the game makes
// for its pocTexture, else its file, else nothing (a null texture); either way
// it wraps (sampler 9, 0x1028D9E60). Their registers are fixed for the march.
void ResolveVolumeNoiseMaterial(const Model& model, u32 matmIndex,
                                const std::unordered_map<std::string, i32>& textureIndex, M3Surface& s) {
    if (matmIndex >= model.materialMaps.size())
        return;
    const auto& map = model.materialMaps[matmIndex];
    if (map.materialType != ::whiteout::m3::MaterialType::VolumeNoise ||
        map.materialIndex >= model.volumeNoiseMaterials.size())
        return;
    const auto& von = model.volumeNoiseMaterials[map.materialIndex];
    s = M3Surface{};
    s.valid = true;
    s.kind = M3SurfaceKind::VolumeNoise;
    s.blendMode = BlendMode::AlphaBlend;
    s.volumeNoiseIndex = static_cast<i32>(map.materialIndex);
    // The model's box (0x1028DD3A0); one too small to span is 0.001 a side.
    const Vector3f lo = model.bounds.min;
    const Vector3f hi = model.bounds.max;
    s.volumeBoxMax = hi;
    Vector3f extent{hi.x - lo.x, hi.y - lo.y, hi.z - lo.z};
    if (extent.x * extent.x + extent.y * extent.y + extent.z * extent.z < 1e-4f)
        extent = {0.001f, 0.001f, 0.001f};
    // A flat box would make the game's view-to-volume matrix singular; ours keeps a sliver.
    for (f32* side : {&extent.x, &extent.y, &extent.z})
        if (!(*side > 0.0f))
            *side = 0.001f;
    s.volumeBoxMin = lo;
    s.volumeBoxExtent = extent;
    if (von.alphaThreshold > 0)
        s.alphaTestThreshold = std::min(static_cast<f32>(von.alphaThreshold) / 255.0f, 1.0f);
    if (von.colorMap && io::M3LayerActive(*von.colorMap)) {
        const TextureLayer& src = *von.colorMap;
        M3Layer& out = s.layers[static_cast<u32>(M3LayerSlot::Diffuse)];
        out.mode = io::M3LayerHasTexture(src) ? u8{1} : u8{2};
        if (out.mode == 1) {
            out.reg = 0;
            const auto key = io::M3TextureKey(io::M3CleanPath(src.texturePath), false, false);
            if (const auto it = textureIndex.find(key); it != textureIndex.end())
                out.textureId = it->second;
        }
        out.uvMapping = static_cast<u8>(src.uvMapping);
        out.uvSource = static_cast<u8>(M3UvSourceFor(src.uvMapping, false, M3Producer::Geoset));
        out.channels = static_cast<u8>(src.colorType);
        out.wrapFlags = LayerWrapFlags(src);
        LayerTint(src, out);
        ResolveFresnel(src, out);
    }
    const std::optional<TextureLayer>* noise[2] = {&von.noiseMap1, &von.noiseMap2};
    const M3LayerSlot slots[2] = {M3LayerSlot::AlphaMask, M3LayerSlot::AlphaMask2};
    for (u32 k = 0; k < 2; ++k) {
        if (!*noise[k])
            continue;
        const TextureLayer& src = **noise[k];
        M3Layer& out = s.layers[static_cast<u32>(slots[k])];
        out.reg = static_cast<u8>(k + 1);
        out.wrapFlags = 0x3u;
        out.channels = static_cast<u8>(ColorChannelSelect::RGBA);
        if (src.pocTexture == 1 || src.pocTexture == 2) {
            s.noiseVolumes[k] = {static_cast<u8>(src.pocTexture), src.noiseAmplitude, src.noiseFrequency};
            out.mode = 1;
        } else if (src.pocTexture == 0 && io::M3LayerHasTexture(src)) {
            out.mode = 1;
            const auto key = io::M3TextureKey(io::M3CleanPath(src.texturePath), false, true);
            if (const auto it = textureIndex.find(key); it != textureIndex.end())
                out.textureId = it->second;
        }
    }
}

// The faces of @p region in model space, as `0x1028D94B0` tests the eye
// against them: each one's normal (its first edge across its second),
// normalised, and its distance from the origin. A degenerate face tests
// nothing, as the game's NaN distance does.
void VolumePlanes(const Model& model, const ::whiteout::m3::Region& region, std::vector<Vector4f>& out) {
    const auto& div = model.divisions[0];
    const std::size_t stride = model.vertices.vertexSize();
    const std::vector<u8>& blob = model.vertices.data;
    const auto at = [&](u32 v, Vector3f& p) {
        const std::size_t offset = (static_cast<std::size_t>(region.firstVertex) + v) * stride;
        if (stride < sizeof(f32) * 3 || offset + sizeof(f32) * 3 > blob.size())
            return false;
        std::memcpy(&p, blob.data() + offset, sizeof(f32) * 3);
        return true;
    };
    const std::size_t end = std::min<std::size_t>(div.faces.size(), static_cast<std::size_t>(region.firstIndex) +
                                                                         region.indexCount);
    for (std::size_t i = region.firstIndex; i + 2 < end; i += 3) {
        Vector3f p0, p1, p2;
        if (!at(div.faces[i], p0) || !at(div.faces[i + 1], p1) || !at(div.faces[i + 2], p2))
            continue;
        const Vector3f a{p1.x - p0.x, p1.y - p0.y, p1.z - p0.z};
        const Vector3f b{p2.x - p0.x, p2.y - p0.y, p2.z - p0.z};
        const Vector3f n{a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
        const f32 length2 = n.x * n.x + n.y * n.y + n.z * n.z;
        if (!(length2 > 0.0f))
            continue;
        const f32 inv = 1.0f / std::sqrt(length2);
        const Vector3f u{n.x * inv, n.y * inv, n.z * inv};
        out.push_back({u.x, u.y, u.z, u.x * p0.x + u.y * p0.y + u.z * p0.z});
    }
}

// A REF_ (CReflectionMaterial, 4.8 0x1028CECB0): the mirror the frame renders
// for it, added ONE/ONE after the opaques (display list 13), or with the
// transparents under 0x4, and neither lit nor fogged. Its first layer is the
// normal map that bends the mirror (0x1), its second the strength map (0x2),
// its third the blur mask (0x10 under 0x8), as `sub_102B39490` reads them;
// both masks are read for their alpha.
void ResolveReflectionMaterial(const Model& model, u32 matmIndex,
                               const std::unordered_map<std::string, i32>& textureIndex, M3Surface& s) {
    if (matmIndex >= model.materialMaps.size())
        return;
    const auto& map = model.materialMaps[matmIndex];
    if (map.materialType != ::whiteout::m3::MaterialType::Reflection ||
        map.materialIndex >= model.reflectionMaterials.size())
        return;
    const auto& ref = model.reflectionMaterials[map.materialIndex];
    s = M3Surface{};
    s.valid = true;
    s.kind = M3SurfaceKind::Reflection;
    s.blendMode = BlendMode::Add;
    s.reflectionIndex = static_cast<i32>(map.materialIndex);
    s.reflectionFlags = static_cast<u32>(ref.flags);
    // List 13 is drawn after the opaque lists; a composite holding it does not
    // move it (the enlist never reads the composite's bucket or priority).
    s.opaqueBucket = (s.reflectionFlags & 0x4u) == 0;
    // Each read as a MAT_ layer in the same slot is: its mapping, and a mask's
    // alpha unless the author picked a channel.
    const auto take = [&](const std::optional<TextureLayer>& src, M3LayerSlot slot) {
        if (!src || !io::M3LayerActive(*src))
            return;
        M3Layer& out = s.layers[static_cast<u32>(slot)];
        out.mode = io::M3LayerHasTexture(*src) ? u8{1} : u8{2};
        if (out.mode == 1) {
            const auto key = io::M3TextureKey(io::M3CleanPath(src->texturePath), false, io::M3SlotIsLinear(slot));
            if (const auto it = textureIndex.find(key); it != textureIndex.end())
                out.textureId = it->second;
        }
        out.uvMapping = static_cast<u8>(src->uvMapping);
        out.uvSource = static_cast<u8>(M3UvSourceFor(src->uvMapping, false, M3Producer::Geoset));
        out.channels = static_cast<u8>(slot != M3LayerSlot::Normal && src->colorType == ColorChannelSelect::RGB
                                           ? ColorChannelSelect::Alpha
                                           : src->colorType);
        out.wrapFlags = LayerWrapFlags(*src);
        LayerTint(*src, out);
    };
    if ((s.reflectionFlags & 0x1u) != 0)
        take(ref.normalMap, M3LayerSlot::Normal);
    if ((s.reflectionFlags & 0x2u) != 0)
        take(ref.strengthMap, M3LayerSlot::AlphaMask);
    if ((s.reflectionFlags & 0x18u) == 0x18u)
        take(ref.blurMask, M3LayerSlot::AlphaMask2);
    AssignRegisters(s);
}

/// Game units one tile of the terrain stand-in covers. The game's own tiling
/// is the map's, so this is a pick: Agria's pebbles at about their size on a
/// map.
constexpr f32 kTerrainStandInTile = 4.0f;
/// p_vTerrainTiling, which the shader's planar-world source already applies.
constexpr f32 kTerrainTiling = 0.09375f;
/// Creep.dds's mean colour.
constexpr Vector4f kCreepStandInColor = {50.0f / 255.0f, 47.0f / 255.0f, 53.0f / 255.0f, 1.0f};
/// Agria_Dirt.dds's mean colour, what the stand-in draws until it lands.
constexpr Vector4f kTerrainStandInColor = {108.0f / 255.0f, 80.0f / 255.0f, 58.0f / 255.0f, 1.0f};

// One of the map's textures over world XY, still under the model as the map's
// ground would be, @p tile game units a repeat.
void MapTextureLayer(M3Surface& s, M3LayerSlot slot, io::Sc2MapTexture texture, f32 tile,
                     const std::unordered_map<std::string, i32>& textureIndex) {
    M3Layer& out = s.layers[static_cast<u32>(slot)];
    out.mode = 1;
    if (const auto it = textureIndex.find(io::M3MapTextureKey(texture)); it != textureIndex.end())
        out.textureId = it->second;
    out.uvSource = static_cast<u8>(M3UvSourceFor(UVMappingMode::PlanarWorldZ, false, M3Producer::Geoset));
    out.uvScale = 1.0f / (tile * kTerrainTiling);
    out.channels = static_cast<u8>(ColorChannelSelect::RGB);
}

// The mask a TER_ or CREP is as opaque as, over the model's own UV.
void GroundMaskLayer(M3Surface& s, const std::optional<TextureLayer>& mask,
                     const std::unordered_map<std::string, i32>& textureIndex) {
    if (!mask || !io::M3LayerActive(*mask))
        return;
    const TextureLayer& src = *mask;
    M3Layer& out = s.layers[static_cast<u32>(M3LayerSlot::AlphaMask)];
    out.mode = io::M3LayerHasTexture(src) ? u8{1} : u8{2};
    if (out.mode == 1) {
        const auto key = io::M3TextureKey(io::M3CleanPath(src.texturePath), false, true);
        if (const auto it = textureIndex.find(key); it != textureIndex.end())
            out.textureId = it->second;
    }
    out.uvMapping = static_cast<u8>(src.uvMapping);
    out.uvSource = static_cast<u8>(M3UvSourceFor(src.uvMapping, false, M3Producer::Geoset));
    out.channels =
        static_cast<u8>(src.colorType == ColorChannelSelect::RGB ? ColorChannelSelect::Alpha : src.colorType);
    out.wrapFlags = LayerWrapFlags(src);
    LayerTint(src, out);
    s.blendMode = BlendMode::AlphaBlend;
}

// A CREP (pscreep.fx): the map's creep over the world, where its mask and the
// edge map's alpha leave it. The game draws it where the map has creep, which
// most of these, rocks and floors, stand clear of; Sc2Creep is the viewer's map.
void ResolveCreepMaterial(const Model& model, u32 matmIndex,
                          const std::unordered_map<std::string, i32>& textureIndex, M3Surface& s) {
    if (matmIndex >= model.materialMaps.size())
        return;
    const auto& map = model.materialMaps[matmIndex];
    if (map.materialType != ::whiteout::m3::MaterialType::Creep || map.materialIndex >= model.creepMaterials.size())
        return;
    s = M3Surface{};
    s.valid = true;
    s.mapGround = true;
    s.creep = true;
    s.blendMode = BlendMode::AlphaBlend;
    const auto put = [&](M3LayerSlot slot, io::Sc2MapTexture texture, ColorChannelSelect channels) {
        MapTextureLayer(s, slot, texture, 1.0f, textureIndex);
        s.layers[static_cast<u32>(slot)].channels = static_cast<u8>(channels);
    };
    put(M3LayerSlot::Diffuse, io::Sc2MapTexture::CreepBase, ColorChannelSelect::RGB);
    put(M3LayerSlot::Specular, io::Sc2MapTexture::CreepSpecular, ColorChannelSelect::RGB);
    put(M3LayerSlot::Normal, io::Sc2MapTexture::CreepEdge, ColorChannelSelect::RGBA);
    put(M3LayerSlot::Height, io::Sc2MapTexture::CreepHeight, ColorChannelSelect::RGBA);
    put(M3LayerSlot::NormalBlendNormal, io::Sc2MapTexture::CreepNoise, ColorChannelSelect::RGBA);
    s.layers[static_cast<u32>(M3LayerSlot::Diffuse)].color = kCreepStandInColor;
    GroundMaskLayer(s, model.creepMaterials[map.materialIndex].maskMap, textureIndex);
    AssignRegisters(s);
}

// A TER_ (psterraindoodad.fx ShadeTerrain_TerrainBase): the map's terrain
// diffuse and normal at the surface's world position, lit, at the alpha of its
// mask layer. It enlists in the opaque bucket, as a composite's first section
// shows.
void ResolveTerrainMaterial(const Model& model, u32 matmIndex,
                            const std::unordered_map<std::string, i32>& textureIndex, M3Surface& s) {
    if (matmIndex >= model.materialMaps.size())
        return;
    const auto& map = model.materialMaps[matmIndex];
    if (map.materialType != ::whiteout::m3::MaterialType::Terrain ||
        map.materialIndex >= model.terrainMaterials.size())
        return;
    const auto& ter = model.terrainMaterials[map.materialIndex];
    s = M3Surface{};
    s.valid = true;
    s.mapGround = true;
    s.opaqueBucket = true;
    // The terrain texture's alpha is its specular, not coverage.
    MapTextureLayer(s, M3LayerSlot::Diffuse, io::Sc2MapTexture::GroundDiffuse, kTerrainStandInTile, textureIndex);
    MapTextureLayer(s, M3LayerSlot::Normal, io::Sc2MapTexture::GroundNormal, kTerrainStandInTile, textureIndex);
    s.layers[static_cast<u32>(M3LayerSlot::Diffuse)].color = kTerrainStandInColor;
    GroundMaskLayer(s, ter.terrainMap, textureIndex);
    AssignRegisters(s);
}

void ResolveSurfaceMaterial(const Model& model, u32 matmIndex,
                            const std::unordered_map<std::string, i32>& textureIndex,
                            M3Producer producer, M3Surface& s) {
    const StandardMaterial* mat = io::M3StandardForMaterial(model, matmIndex);
    if (!mat)
        return;
    // M3StandardForMaterial only ever points into this array, so the index
    // the UV-transform palette is keyed on comes straight back out of it.
    const u32 matIndex = static_cast<u32>(mat - model.standardMaterials.data());

    // AcceptSplatsOnly: a surface that only receives splats. The game's
    // enlist (0x1028B91C0) returns before drawing it.
    if (producer == M3Producer::Geoset &&
        (static_cast<u32>(mat->flags) & static_cast<u32>(::whiteout::m3::MaterialFlag::AcceptSplatsOnly)) != 0)
        return;

    s.valid = true;
    s.blendMode = mat->blendMode;
    s.materialFlags = static_cast<u32>(mat->flags);
    // The loader sets the bit on every record from before it existed
    // (0x102A4A6F0).
    s.hidden = producer == M3Producer::Geoset && mat->getVersion() >= 17 &&
               (s.materialFlags & static_cast<u32>(::whiteout::m3::MaterialFlag::GeometryVisible)) == 0;
    const u32 extra = static_cast<u32>(mat->additionalFlags);
    s.vertexColor = (extra & 0x4u) != 0;
    s.vertexAlpha = (extra & 0x8u) != 0;
    s.twoSided = (s.materialFlags & static_cast<u32>(::whiteout::m3::MaterialFlag::TwoSided)) != 0 ||
                 (extra & 0x400u) != 0;
    s.depthBlend = (extra & 3u) == 1u && (s.materialFlags & 0x40000u) == 0 &&
                   mat->blendMode != ::whiteout::m3::BlendMode::Opaque && mat->depthBlendFalloff > 0.0f;
    s.depthBlendFalloff = s.depthBlend ? mat->depthBlendFalloff : 0.0f;
    s.priority = mat->priority;
    s.specularExponent = mat->specularExponent;
    if (mat->alphaTestThreshold > 0) {
        s.alphaTestThreshold =
            std::min(static_cast<f32>(mat->alphaTestThreshold) / 255.0f, 1.0f);
    }

    f32 hdrSpec = mat->hdrSpecularMultiplier;
    s.emissiveMultiplier = mat->hdrEmissiveMultiplier;

    // FakeEnergyConservingSpec (psmaterial.fx:203): dim the material
    // specular by a polynomial fit of the relative highlight area, so high
    // exponents keep their energy and broad ones dim. SimulateRoughness turns
    // it on (4.8 0x102B36ED7, Heroes 0x10289DF5B: flags >> 11 & 1); 1.7% of
    // StarCraft II's materials and 8.6% of Heroes' carry the flag.
    //
    // Retail feeds it the SPECULARITY, which a gloss layer varies per
    // pixel (psmainshading.fx:154 -> MaterialSpecularity). Constant
    // exponent, constant dim: fold it into the spec tint. Gloss layer, and
    // the shader has to pay it per pixel instead — `dimPerPixel` is that
    // hand-off.
    const bool energyDim =
        (static_cast<u32>(mat->flags) &
         static_cast<u32>(::whiteout::m3::MaterialFlag::SimulateRoughness)) != 0;
    const TextureLayer* gloss = io::M3LayerForSlot(*mat, M3LayerSlot::Gloss);
    s.dimPerPixel = energyDim && gloss && io::M3LayerActive(*gloss);
    // The same flag makes the gloss a roughness the environment reflection
    // blurs by (the StarTools guide's "automatic mip bias of cube environment
    // maps based on gloss").
    s.envBlur = energyDim && gloss && io::M3LayerActive(*gloss);
    if (energyDim && !s.dimPerPixel) {
        const f32 p = std::clamp(s.specularExponent, 1.0f, 512.0f);
        const f32 dim =
            std::clamp(-0.000004444f * p * p + 0.004333f * p + 0.0020834f, 0.0f, 1.0f);
        hdrSpec *= dim;
    }

    // p_vEnvioConstantDiffSpec, which only MAT_ v20 carries (the parser leaves
    // the three at zero below that).
    if (mat->hdrEnvironmentDiffuse > 0.0f || mat->hdrEnvironmentSpecular > 0.0f)
        s.envMultipliers = {mat->hdrEnvironmentConstant, mat->hdrEnvironmentDiffuse, mat->hdrEnvironmentSpecular,
                            1.0f};

    for (u32 slot = 0; slot < kM3LayerCount; ++slot) {
        M3Layer& out = s.layers[slot];
        const TextureLayer* layer =
            io::M3LayerForSlot(*mat, static_cast<M3LayerSlot>(slot));
        if (!layer || !io::M3LayerActive(*layer))
            continue;
        out.mode = io::M3LayerHasTexture(*layer) ? u8{1} : u8{2};
        if (out.mode == 1) {
            const auto s = static_cast<M3LayerSlot>(slot);
            out.cube = s == M3LayerSlot::Environment && io::M3IsEnvMapping(layer->uvMapping);
            const std::string key =
                io::M3TextureKey(io::M3CleanPath(layer->texturePath), out.cube, io::M3SlotIsLinear(s));
            if (auto it = textureIndex.find(key); it != textureIndex.end())
                out.textureId = it->second;
        }
        out.uvMapping = static_cast<u8>(layer->uvMapping);
        out.uvRandomOffset = (static_cast<u32>(layer->flags) & kLayerUvRandomOffset) != 0;
        out.uvSource = static_cast<u8>(M3UvSourceFor(layer->uvMapping, out.uvRandomOffset, producer));
        out.particleFlipbookUv = layer->uvMapping == UVMappingMode::ParticleFlipbook;
        out.channels = static_cast<u8>(layer->colorType);
        out.wrapFlags = LayerWrapFlags(*layer);
        out.uvTransformId = io::M3UvTransformId(matIndex, static_cast<M3LayerSlot>(slot));
        ResolveFresnel(*layer, out);

        // The slot's multiplier beyond the layer's own (hdrSpecular x the
        // energy dim). Retail applies it to the layer's finished value, after
        // ColorClamp and the fresnel term.
        f32 extraMul = 1.0f;
        switch (static_cast<M3LayerSlot>(slot)) {
        case M3LayerSlot::Diffuse:
            // TEAMCOLOR_DIFFUSE: the diffuse alpha is the team mask. The
            // permutation sets it for an RGBA select on anything but a doodad
            // (0x102B362F0: MAT_+280 != 2, LAYR+44 == 1).
            if (layer->colorType == ColorChannelSelect::RGBA &&
                mat->materialClass != MaterialClass::Doodad)
                out.teamColorMode = 1;
            break;
        case M3LayerSlot::Decal:
            // b_iDecalOp is Lerp on every material (0x102B362F0), whatever
            // layerBlendMode says. Read as that field, a Mod there blacked out
            // the war-chest skins' bodies under their decal sheets.
            out.blendOp = static_cast<u8>(LayerBlendOp::Lerp);
            break;
        case M3LayerSlot::Specular:
            extraMul = hdrSpec;
            if (mat->specularMode == SpecularMode::AlphaOnly)
                out.channels = static_cast<u8>(ColorChannelSelect::Alpha);
            break;
        case M3LayerSlot::Emissive:
            out.blendOp = static_cast<u8>(mat->emissiveBlendMode1);
            break;
        case M3LayerSlot::Emissive2:
            out.blendOp = static_cast<u8>(mat->emissiveBlendMode2);
            break;
        case M3LayerSlot::AlphaMask:
        case M3LayerSlot::AlphaMask2:
            // A mask samples its alpha unless the author picked a channel. The
            // game reads 1 from an RGB one, and no shipped mask selects RGB. An
            // AO layer on RGB does ship, and darkens nothing.
            if (layer->colorType == ColorChannelSelect::RGB)
                out.channels = static_cast<u8>(ColorChannelSelect::Alpha);
            break;
        case M3LayerSlot::Environment:
            // ApplyEnv's op is the material's layer blend (psmaterial.fx:332,
            // b_iEnvioOp = MAT_+284 in 0x102B362F0).
            out.blendOp = static_cast<u8>(mat->layerBlendMode);
            s.envReflect = layer->uvMapping == UVMappingMode::ReflectCubicEnvio ||
                           layer->uvMapping == UVMappingMode::ReflectSphericalEnvio;
            break;
        default:
            break;
        }
        LayerTint(*layer, out);
        out.postScale = extraMul;
        LayerOps(*layer, out);
    }

    // b_iNormalBlending is MAT_ flag 0x4 and its second mask 0x08000000
    // (psmainshading.fx:140, psmaterial.fx:606), from v19: below it the bit
    // meant something else and the game's loader clears it. Off, the four
    // layers are never read.
    using ::whiteout::m3::MaterialFlag;
    const bool normalBlend =
        mat->getVersion() >= 19 && (s.materialFlags & static_cast<u32>(MaterialFlag::NormalBlend)) != 0;
    const bool normalBlend2 = normalBlend && (s.materialFlags & static_cast<u32>(MaterialFlag::NormalBlend2)) != 0;
    for (const M3LayerSlot slot : {M3LayerSlot::NormalBlendMask, M3LayerSlot::NormalBlendMask2,
                                   M3LayerSlot::NormalBlendNormal, M3LayerSlot::NormalBlendNormal2}) {
        if (!normalBlend || (slot == M3LayerSlot::NormalBlendMask2 && !normalBlend2))
            s.layers[static_cast<u32>(slot)].mode = 0;
    }

    AssignRegisters(s);

    if (mat->getVersion() >= 19) {
        const auto& f = mat->normalBlendFactors;
        const auto at = [&](usize i) { return i < f.size() ? f[i].initValue : 0.0f; };
        s.normalBlendFactors[0] = {at(0), at(1), at(2), at(3)};
        s.normalBlendFactors[1] = {at(4), at(5), at(6), at(7)};
    }

    // psparallax.fx ApplyParallax marches a geoset's height layer, and only
    // above a zero scale (:91); a particle's VS emits no parallax vector
    // (particle.fx:618).
    if (producer == M3Producer::Geoset && s.layers[static_cast<u32>(M3LayerSlot::Height)].mode == 1 &&
        mat->parallaxHeight.initValue > 0.0f)
        s.parallaxHeight = mat->parallaxHeight.initValue;
}

::whiteout::m3::MaterialType TypeOf(const Model& model, u32 matm) {
    return matm < model.materialMaps.size() ? model.materialMaps[matm].materialType
                                            : ::whiteout::m3::MaterialType::Standard;
}

// A geoset's place in its composite (CCompositeMaterial's enlist, 0x1028B5E30):
// every section sorts at the composite's priority, and while the first section
// is an opaque MAT_ (or a TER_) the later ones ride its opaque bucket, until a
// CREP section hands them back their own. `cursor` walks the sections as the
// region's geosets come; `lead` is the run's first geoset.
void PlaceCompositeSection(const Model& model, const ::whiteout::m3::CompositeMaterial& composite,
                           u32 matm, std::size_t& cursor, i32 lead, M3Surface& s) {
    using ::whiteout::m3::MaterialType;
    const auto& sections = composite.sections;
    while (cursor < sections.size() && sections[cursor].materialIndex != matm)
        ++cursor;
    if (cursor >= sections.size())
        return;
    const std::size_t index = cursor++;
    s.priority = static_cast<i32>(composite.priority);
    if (index == 0)
        return;
    for (std::size_t k = 1; k <= index; ++k)
        if (TypeOf(model, sections[k].materialIndex) == MaterialType::Creep)
            return;
    const u32 first = sections[0].materialIndex;
    const StandardMaterial* firstMat = io::M3StandardForMaterial(model, first);
    s.opaqueBucket = firstMat ? firstMat->blendMode == BlendMode::Opaque
                              : TypeOf(model, first) == MaterialType::Terrain;
    s.compositeLead = io::M3MaterialDraws(model, first) ? lead : -1;
}

} // namespace

std::unique_ptr<M3SurfaceTable> BuildM3SurfaceTable(const Model& model,
                                                    std::span<const std::size_t> emittedRegions,
                                                    std::span<const u32> emittedMaterials,
                                                    bool heroesRibbons) {
    auto table = std::make_unique<M3SurfaceTable>();
    if (model.divisions.empty())
        return table;
    const auto& div = model.divisions[0];

    // The adapter's canonical texture order, keyed the way it dedupes.
    const std::vector<io::M3TextureRef> textures = io::CollectM3RenderTextures(model);
    std::unordered_map<std::string, i32> textureIndex;
    textureIndex.reserve(textures.size());
    for (std::size_t i = 0; i < textures.size(); ++i)
        textureIndex.emplace(textures[i].mapTexture != 0
                                 ? io::M3MapTextureKey(static_cast<io::Sc2MapTexture>(textures[i].mapTexture -
                                                                                      io::kSc2MapTextureFirst))
                                 : io::M3TextureKey(textures[i].path, textures[i].cube, textures[i].linear),
                             static_cast<i32>(i));

    // The region's first batch names its material, as the adapter reads it; a
    // composite there means the region's run of geosets is its drawable
    // sections, in order.
    const auto batchMaterial = [&](std::size_t r) -> u32 {
        for (const auto& batch : div.batches)
            if (batch.regionIndex == r)
                return batch.materialIndex;
        return 0xFFFFFFFFu;
    };
    std::size_t runStart = 0;
    std::size_t sectionCursor = 0;

    auto& surfaces = table->Surfaces();
    surfaces.resize(emittedRegions.size());
    for (std::size_t g = 0; g < emittedRegions.size(); ++g) {
        M3Surface& s = surfaces[g];
        if (g == 0 || emittedRegions[g] != emittedRegions[g - 1]) {
            runStart = g;
            sectionCursor = 0;
        }
        if (emittedRegions[g] >= div.regions.size())
            continue;
        const auto& region = div.regions[emittedRegions[g]];

        // The MATM index the adapter settled on for this geoset — the region's
        // first batch, or one section of the composite that batch names.
        if (g < emittedMaterials.size()) {
            ResolveSurfaceMaterial(model, emittedMaterials[g], textureIndex, M3Producer::Geoset, s);
            if (!s.valid)
                ResolveDisplacementMaterial(model, emittedMaterials[g], textureIndex, M3Producer::Geoset, s);
            if (!s.valid)
                ResolveVolumeMaterial(model, emittedMaterials[g], s);
            if (!s.valid) {
                ResolveVolumeNoiseMaterial(model, emittedMaterials[g], textureIndex, s);
                if (s.kind == M3SurfaceKind::VolumeNoise)
                    VolumePlanes(model, region, s.volumePlanes);
            }
            if (!s.valid)
                ResolveReflectionMaterial(model, emittedMaterials[g], textureIndex, s);
            if (!s.valid)
                ResolveTerrainMaterial(model, emittedMaterials[g], textureIndex, s);
            if (!s.valid)
                ResolveCreepMaterial(model, emittedMaterials[g], textureIndex, s);
            if (const auto* composite = io::M3CompositeForMaterial(model, batchMaterial(emittedRegions[g]))) {
                const M3Surface own = s;
                PlaceCompositeSection(model, *composite, emittedMaterials[g], sectionCursor,
                                      static_cast<i32>(runStart), s);
                // A REF_ keeps its own place whatever section it is.
                if (s.kind == M3SurfaceKind::Reflection)
                    s = own;
            }
        }

        // After the resolvers, which start a DIS_, VOL_, VON_, REF_, TER_ or CREP afresh.
        if (region.getVersion() >= 5 && region.uvScale > 0.0f) {
            // The stored scale is in SNORM space: a stock v5 region carries
            // 16.0, and 16/32767 is the same 1/2048 older regions imply. This
            // table keeps uvMultiply per RAW i16 unit (the shader folds the
            // 32767 back in), so convert.
            s.uvMultiply = region.uvScale / 32767.0f;
            s.uvOffset = region.uvOffset;
        }
    }
    const bool creepAlone = std::all_of(surfaces.begin(), surfaces.end(),
                                        [](const M3Surface& s) { return !s.valid || s.creep; });
    for (M3Surface& s : surfaces)
        s.creepAlone = s.creep && creepAlone;

    // The emitters' rows: a material only a ribbon or a particle emitter
    // references has no geoset and therefore no entry above, and both draw
    // paths route through the same table (RIBBON_SERVICE.md §4). A standard
    // material is one row; a composite one row per section that resolves, each
    // drawn as its own pass like a geoset's sections (CCompositeMaterial,
    // 0x1028B6F70) and scaled by its multiplier; anything else none, and the
    // emitter draws nothing.
    // Registration stamps the range into the emitter's desc. The two id spaces
    // are independent, so the particle block follows the ribbon one.
    const auto appendEmitter = [&](u32 matm, M3Producer producer) {
        M3SurfaceTable::Range range{static_cast<i32>(surfaces.size()), 0};
        const auto push = [&](u32 index) {
            M3Surface s;
            ResolveSurfaceMaterial(model, index, textureIndex, producer, s);
            if (!s.valid)
                ResolveDisplacementMaterial(model, index, textureIndex, producer, s);
            if (!s.valid)
                ResolveSplatBakeMaterial(model, index, textureIndex, s);
            if (!s.valid)
                return;
            surfaces.push_back(s);
            ++range.count;
        };
        if (const auto* composite = io::M3CompositeForMaterial(model, matm)) {
            const u32 base = io::M3CompositeWeightBase(
                model, static_cast<u32>(composite - model.compositeMaterials.data()));
            for (std::size_t k = 0; k < composite->sections.size(); ++k) {
                const i32 before = range.count;
                push(composite->sections[k].materialIndex);
                if (range.count == before)
                    continue;
                surfaces.back().weightSlot = static_cast<i32>(base + k);
                surfaces.back().priority = static_cast<i32>(composite->priority);
            }
        } else {
            push(matm);
        }
        return range;
    };
    for (const auto& rib : model.ribbonEmitters)
        table->RibbonRanges().push_back(
            appendEmitter(rib.materialIndex, heroesRibbons ? M3Producer::HeroesRibbon : M3Producer::Ribbon));
    for (const auto& par : model.particleEmitters)
        table->ParticleRanges().push_back(appendEmitter(par.materialIndex, M3Producer::Particle));
    // A projector's splat reads one UV, which splat.fx hands every layer, so a
    // ribbon's mapping rule serves it when the vertex repeats (u, v) in both
    // pairs. Its alpha rides the vertex whatever the material says.
    for (const auto& proj : model.projections) {
        const auto range = appendEmitter(proj.materialReferenceIndex, M3Producer::Ribbon);
        for (i32 k = 0; k < range.count; ++k)
            surfaces[static_cast<std::size_t>(range.first + k)].vertexAlpha = true;
        table->ProjectorRanges().push_back(range);
    }
    for (const auto& flare : model.lensFlareMaterials) {
        M3SurfaceTable::LensFlare out;
        out.desc.columns = flare.columns;
        out.desc.rows = flare.rows;
        out.desc.distanceFade = flare.distanceFade;
        for (const auto& sub : flare.subFlares) {
            sc2::Sc2LensFlareSprite s;
            s.cell = sub.index;
            s.position = sub.position;
            s.size = sub.sizeXY;
            s.sizeFaded = sub.scaleXY;
            s.fadeIn = sub.fadeIn;
            s.fadeOut = sub.fadeOut;
            s.offset = sub.offset;
            s.color = {sub.colorAlpha.r / 255.0f, sub.colorAlpha.g / 255.0f, sub.colorAlpha.b / 255.0f,
                       sub.colorAlpha.a / 255.0f};
            s.faceCenter = sub.faceCenter != 0;
            out.desc.sprites.push_back(s);
        }
        const auto texture = [&](const std::optional<TextureLayer>& layer) {
            if (!layer || !io::M3LayerHasTexture(*layer))
                return -1;
            const auto it = textureIndex.find(io::M3TextureKey(io::M3CleanPath(layer->texturePath), false, false));
            return it != textureIndex.end() ? it->second : -1;
        };
        out.atlas = texture(flare.flareMap);
        out.mask = texture(flare.maskMap);
        table->LensFlares().push_back(std::move(out));
    }
    return table;
}

u8 M3EffectiveBlend(const M3Surface& surface, f32 modelAlpha) {
    const u8 blend = static_cast<u8>(surface.blendMode);
    if (modelAlpha >= 1.0f && !surface.vertexAlpha)
        return blend;
    if (surface.blendMode == BlendMode::Opaque)
        return static_cast<u8>(BlendMode::AlphaBlend);
    if (surface.blendMode == BlendMode::Add)
        return static_cast<u8>(BlendMode::AlphaAdd);
    return blend;
}

f32 M3AlphaRef(const M3Surface& surface, f32 modelAlpha) {
    if (surface.alphaTestThreshold <= 0.0f)
        return 0.0f;
    return std::max(surface.alphaTestThreshold * std::clamp(modelAlpha, 0.0f, 1.0f), 1.0f / 255.0f);
}

bool M3VolumeNoiseInside(const M3Surface& surface, const Vector3f& eye) {
    constexpr f32 kMargin = 0.1f;
    const Vector3f& lo = surface.volumeBoxMin;
    const Vector3f& hi = surface.volumeBoxMax;
    if (!(eye.x > lo.x - kMargin && eye.y > lo.y - kMargin && eye.z > lo.z - kMargin && eye.x < hi.x + kMargin &&
          eye.y < hi.y + kMargin && eye.z < hi.z + kMargin))
        return false;
    for (const Vector4f& p : surface.volumePlanes)
        if (p.x * eye.x + p.y * eye.y + p.z * eye.z - p.w > kMargin)
            return false;
    return true;
}

bool M3ParticleFlipbookUv(const M3Surface& surface) {
    for (const auto& layer : surface.layers) {
        if (layer.mode != 0 && layer.particleFlipbookUv)
            return true;
    }
    return false;
}

M3UvSource M3UvSourceFor(UVMappingMode mapping, bool randomOffset, M3Producer producer) {
    using U = UVMappingMode;
    using S = M3UvSource;
    const auto planar = [](U m, S x) {
        switch (m) {
        case U::PlanarLocalX:
        case U::PlanarWorldX:
            return x;
        case U::PlanarLocalY:
        case U::PlanarWorldY:
            return static_cast<S>(static_cast<u8>(x) + 1);
        default:
            return static_cast<S>(static_cast<u8>(x) + 2);
        }
    };
    switch (mapping) {
    case U::ScreenSpace:
        return S::Screen;
    case U::PlanarLocalX:
    case U::PlanarLocalY:
    case U::PlanarLocalZ:
        // A particle's or a ribbon's "local" position is its world one, but it
        // still tiles at the local rate (`Particle.fx:170`, `VSUVMapping.fx:80`).
        return planar(mapping, S::PlanarLocalX);
    case U::PlanarWorldX:
    case U::PlanarWorldY:
    case U::PlanarWorldZ:
        // The world position in game units for every producer, which the shader
        // tiles at p_vTerrainTiling: 0.09375 with no map (0x1029726ca reads its
        // handle in one load with the three fog handles, so no displacement names it).
        return planar(mapping, S::PlanarWorldX);
    default:
        break;
    }
    switch (producer) {
    case M3Producer::Geoset:
        switch (mapping) {
        case U::ExplicitUV1:
            return S::Uv01Zw;
        case U::ExplicitUV2:
            return S::Uv23Xy;
        case U::ExplicitUV3:
            return S::Uv23Zw;
        case U::TriPlanarLocal:
            return S::TriPlanarLocal;
        case U::TriPlanarWorld:
            return S::TriPlanarWorld;
        case U::TriPlanarWorldLocalZ:
            return S::TriPlanarWorldLocalZ;
        default:
            return S::Uv01Xy;
        }
    case M3Producer::Particle:
        switch (mapping) {
        case U::ParticleFlipbook:
            return S::Uv01Xy;
        case U::ExplicitUV0:
        case U::ExplicitUV1:
        case U::ExplicitUV2:
        case U::ExplicitUV3:
            return randomOffset ? S::RandomOffset : S::Uv01Zw;
        default:
            return S::Zero;
        }
    case M3Producer::Ribbon:
    case M3Producer::HeroesRibbon:
        switch (mapping) {
        case U::ExplicitUV2:
            return producer == M3Producer::HeroesRibbon ? S::Uv23Xy : S::Uv01Zw;
        case U::ExplicitUV3:
            return producer == M3Producer::HeroesRibbon ? S::Uv23Zw : S::Uv01Zw;
        case U::ExplicitUV0:
        case U::ExplicitUV1:
        case U::ParticleFlipbook:
            return S::Uv01Xy;
        default:
            return S::Zero;
        }
    }
    return S::Uv01Xy;
}

bool M3AsksHeroesRibbons(const Model& model) {
    return std::any_of(model.ribbonEmitters.begin(), model.ribbonEmitters.end(), [](const auto& rib) {
        return (static_cast<u32>(rib.flags) & (ribbon::kUvByLengthFlag | ribbon::kUvByDistanceFlag)) != 0;
    });
}

core::SurfaceClass M3ClassifySurface(const M3Surface& surface, f32 modelAlpha) {
    core::SurfaceClass c;
    if (surface.kind == M3SurfaceKind::Displacement) {
        // Only into the distortion buffer (D3's phase 3), never the scene.
        c.blend = core::BlendClass::Transparent;
        c.needsDistortion = surface.valid;
        return c;
    }
    c.visible = surface.valid;
    if (M3EffectiveBlend(surface, modelAlpha) == static_cast<u8>(BlendMode::Opaque)) {
        c.blend = surface.alphaTestThreshold > 0.0f ? core::BlendClass::AlphaKey
                                                    : core::BlendClass::Opaque;
    } else {
        c.blend = core::BlendClass::Transparent;
        // DepthPrepass: a transparent surface first lays its own depth down,
        // so it hides its own far side.
        using ::whiteout::m3::MaterialFlag;
        const auto has = [&](MaterialFlag f) { return (surface.materialFlags & static_cast<u32>(f)) != 0; };
        // Hair lays its solid core instead (0x1028B91C0).
        c.hairLayers = has(MaterialFlag::HairLayerSorting);
        c.needsDepthTwin = !c.hairLayers && has(MaterialFlag::DepthPrepass);
        c.drawsFirst = !c.hairLayers && has(MaterialFlag::DecalLighting);
        c.laysLateDepth = c.hairLayers || has(MaterialFlag::TransparentDepthEffects);
        c.solidCore = surface.creep;
    }
    return c;
}

} // namespace whiteout::flakes::renderer::profiles::sc2_heroes
