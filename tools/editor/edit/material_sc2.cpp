#include "edit/material_edits.h"
#include "edit/material_game.h"

#include "io/m3/m3_model_adapter.h"

#include <whiteout/models/wem/converters.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <initializer_list>
#include <iterator>
#include <type_traits>
#include <variant>

namespace whiteout::flakes::edit {

namespace {

using wem::kInvalidIndex;
namespace native = wem::native;

// `MAT_`'s eighteen slots, in the engine's order (EDIT_MODE_SC2_PROFILE_DESIGN.md
// App. A.1).
constexpr M3LayerSlot kM3Slots[] = {
    {"mat.m3.slot.diffuse", &native::M3Standard::diffuseLayer},
    {"mat.m3.slot.decal", &native::M3Standard::decalLayer},
    {"mat.m3.slot.specular", &native::M3Standard::specularLayer},
    {"mat.m3.slot.gloss", &native::M3Standard::glossLayer},
    {"mat.m3.slot.emissive1", &native::M3Standard::emissiveLayer1},
    {"mat.m3.slot.emissive2", &native::M3Standard::emissiveLayer2},
    {"mat.m3.slot.environment", &native::M3Standard::environmentLayer},
    {"mat.m3.slot.environment_mask", &native::M3Standard::environmentMaskLayer},
    {"mat.m3.slot.alpha1", &native::M3Standard::alphaLayer1},
    {"mat.m3.slot.alpha2", &native::M3Standard::alphaLayer2},
    {"mat.m3.slot.normal", &native::M3Standard::normalLayer},
    {"mat.m3.slot.height", &native::M3Standard::heightLayer},
    {"mat.m3.slot.lightmap", &native::M3Standard::lightMapLayer},
    {"mat.m3.slot.ao", &native::M3Standard::ambientOcclusionLayer},
    {"mat.m3.slot.blend_mask1", &native::M3Standard::normalBlend1MaskLayer},
    {"mat.m3.slot.blend_mask2", &native::M3Standard::normalBlend2MaskLayer},
    {"mat.m3.slot.blend_normal1", &native::M3Standard::normalBlend1Layer},
    {"mat.m3.slot.blend_normal2", &native::M3Standard::normalBlend2Layer},
};

using Channels = native::M3ColorChannelSelect;
using Mapping = native::M3UVMappingMode;

// Each kind's slots as its form lists them. The Standard's are `kM3Slots`'.
constexpr M3SlotInfo kStandardInfo[] = {
    {"mat.m3.slot.diffuse", "mat.m3.slot.diffuse.tip", "diffuse"},
    {"mat.m3.slot.decal", "mat.m3.slot.decal.tip", "decal"},
    {"mat.m3.slot.specular", "mat.m3.slot.specular.tip", "specular"},
    {"mat.m3.slot.gloss", "mat.m3.slot.gloss.tip", "gloss"},
    {"mat.m3.slot.emissive1", "mat.m3.slot.emissive1.tip", "emissive"},
    {"mat.m3.slot.emissive2", "mat.m3.slot.emissive2.tip", "emissive2"},
    {"mat.m3.slot.environment", "mat.m3.slot.environment.tip", "environment"},
    {"mat.m3.slot.environment_mask", "mat.m3.slot.environment_mask.tip", "environment_mask"},
    {"mat.m3.slot.alpha1", "mat.m3.slot.alpha1.tip", "alpha_mask"},
    {"mat.m3.slot.alpha2", "mat.m3.slot.alpha2.tip", "alpha_mask2"},
    {"mat.m3.slot.normal", "mat.m3.slot.normal.tip", "normal"},
    {"mat.m3.slot.height", "mat.m3.slot.height.tip", "height"},
    {"mat.m3.slot.lightmap", "mat.m3.slot.lightmap.tip", "lightmap"},
    {"mat.m3.slot.ao", "mat.m3.slot.ao.tip", "ao"},
    {"mat.m3.slot.blend_mask1", "mat.m3.slot.blend_mask.tip", "normal_blend_mask"},
    {"mat.m3.slot.blend_mask2", "mat.m3.slot.blend_mask.tip", "normal_blend_mask2"},
    {"mat.m3.slot.blend_normal1", "mat.m3.slot.blend_normal.tip", "normal_blend"},
    {"mat.m3.slot.blend_normal2", "mat.m3.slot.blend_normal.tip", "normal_blend2"},
};
static_assert(std::size(kStandardInfo) == std::size(kM3Slots));
// A strength or mask map reads one channel; the Art Tools ask for one, and
// shipped strength maps read alpha. A volume's colour is screen-mapped when it
// is a bitmap.
constexpr M3SlotInfo kDisplacementInfo[] = {
    {"mat.m3.slot.dis_normal", "mat.m3.slot.dis_normal.tip", "normal"},
    {"mat.m3.slot.dis_strength", "mat.m3.slot.dis_strength.tip", "strength", Channels::Alpha},
};
constexpr M3SlotInfo kTerrainInfo[] = {
    {"mat.m3.slot.terrain_mask", "mat.m3.slot.terrain_mask.tip", "mask", Channels::Alpha},
};
constexpr M3SlotInfo kVolumeInfo[] = {
    {"mat.m3.slot.volume_colour", "mat.m3.slot.volume_colour.tip", "colour", Channels::RGBA, Mapping::ScreenSpace},
};
// A Volume Noise's march samples both noise maps (psvolume.fx WalkVolume).
constexpr M3SlotInfo kVolumeNoiseInfo[] = {
    {"mat.m3.slot.volume_colour", "mat.m3.slot.volume_colour.tip", "colour", Channels::RGBA, Mapping::ScreenSpace},
    {"mat.m3.slot.noise_map1", "mat.m3.slot.noise_map.tip", "noise1", Channels::RGBA},
    {"mat.m3.slot.noise_map2", "mat.m3.slot.noise_map.tip", "noise2", Channels::RGBA},
};
constexpr M3SlotInfo kCreepInfo[] = {
    {"mat.m3.slot.creep_mask", "mat.m3.slot.creep_mask.tip", "mask", Channels::Alpha},
};
constexpr M3SlotInfo kStbInfo[] = {
    {"mat.m3.slot.diffuse", "mat.m3.slot.stb_diffuse.tip", "diffuse", Channels::RGB, Mapping::ExplicitUV0, true},
    {"mat.m3.slot.normal", "mat.m3.slot.stb_normal.tip", "normal", Channels::RGB, Mapping::ExplicitUV0, true},
    {"mat.m3.slot.specular", "mat.m3.slot.stb_specular.tip", "specular", Channels::RGB, Mapping::ExplicitUV0, true},
};
// The exporter names a Reflection's three Normal, Strength and BlurMask
// (`InitReflectionMaterialTracks`). The shader reads both masks' alpha
// (psreflection.fx).
constexpr M3SlotInfo kReflectionInfo[] = {
    {"mat.m3.slot.ref_normal", "mat.m3.slot.ref_normal.tip", "normal"},
    {"mat.m3.slot.ref_strength", "mat.m3.slot.ref_strength.tip", "strength", Channels::Alpha},
    {"mat.m3.slot.ref_blur_mask", "mat.m3.slot.ref_blur_mask.tip", "blur_mask", Channels::Alpha},
};
constexpr M3SlotInfo kLensFlareInfo[] = {
    {"mat.m3.slot.flare_atlas", "mat.m3.slot.flare_atlas.tip", "atlas", Channels::RGBA},
    {"mat.m3.slot.flare_dirty_lens", "mat.m3.slot.flare_dirty_lens.tip", "dirty_lens", Channels::RGBA},
};

constexpr M3NewKind kNewKinds[] = {
    {native::M3MaterialKind::Standard, "mat.m3.kind.standard", "mat.m3.kind.standard.tip", "mat.new.m3.standard",
     "Material", true},
    {native::M3MaterialKind::Displacement, "mat.m3.kind.displacement", "mat.m3.kind.displacement.tip",
     "mat.new.m3.displacement", "Displacement"},
    {native::M3MaterialKind::Composite, "mat.m3.kind.composite", "mat.m3.kind.composite.tip", "mat.new.m3.composite",
     "Composite"},
    {native::M3MaterialKind::Terrain, "mat.m3.kind.terrain", "mat.m3.kind.terrain.tip", "mat.new.m3.terrain",
     "Terrain"},
    {native::M3MaterialKind::Creep, "mat.m3.kind.creep", "mat.m3.kind.creep.tip", "mat.new.m3.creep", "Creep"},
    {native::M3MaterialKind::Volume, "mat.m3.kind.volume", "mat.m3.kind.volume.tip", "mat.new.m3.volume", "Volume"},
    {native::M3MaterialKind::VolumeNoise, "mat.m3.kind.volume_noise", "mat.m3.kind.volume_noise.tip",
     "mat.new.m3.volume_noise", "Volume Noise"},
    {native::M3MaterialKind::SplatTerrainBake, "mat.m3.kind.splat_bake", "mat.m3.kind.splat_bake.tip",
     "mat.new.m3.splat_bake", "Splat Bake"},
    {native::M3MaterialKind::Reflection, "mat.m3.kind.reflection", "mat.m3.kind.reflection.tip",
     "mat.new.m3.reflection", "Reflection"},
    {native::M3MaterialKind::LensFlare, "mat.m3.kind.lens_flare", "mat.m3.kind.lens_flare.tip",
     "mat.new.m3.lens_flare", "Lens Flare"},
};

/// A path as the game resolves it: no terminator, any case, either slash.
std::string PathKey(const std::string& path) {
    std::string out = path.substr(0, path.find('\0'));
    for (char& c : out)
        c = c == '\\' ? '/' : static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return out;
}

const native::M3Material* BlockAt(const wem::Document& document, u32 model, wem::ProfileId profile, u32 material) {
    if (model >= document.models.size())
        return nullptr;
    const wem::ProfileMaterialSet* set = document.models[model].setFor(profile);
    if (!set || material >= set->materials.size())
        return nullptr;
    return std::get_if<native::M3Material>(&set->materials[material].Native());
}

/// Every layer of @p block that names @p was moved to @p now.
bool FollowPath(native::M3Material& block, const std::string& was, const std::string& now) {
    bool moved = false;
    for (u32 slot = 0;; ++slot) {
        std::optional<native::M3TextureLayer>* layer = M3LayerAt(block, slot);
        if (!layer)
            break;
        if (*layer && PathKey((*layer)->texturePath) == was) {
            (*layer)->texturePath = now;
            moved = true;
        }
    }
    return moved;
}

/// An animated value the Art Tools' parameter starts at @p value, unkeyed.
template <class T>
native::M3AnimRef<T> Rest(const T& value) {
    native::M3AnimRef<T> ref;
    ref.initValue = value;
    ref.unused = -1;
    return ref;
}

void NameM3(native::M3Material& block, const std::string& name) {
    std::visit(
        [&](auto& body) {
            if constexpr (std::is_same_v<std::decay_t<decltype(body)>, native::M3DataDriven>)
                body.materialName = name;
            else
                body.name = name;
        },
        block.body);
}

u32 AppendM3(wem::Document& document, u32 model, wem::ProfileId profile, u32 slot, const std::string& name,
             u32 colourMap, MaterialUse use) {
    if (model >= document.models.size() || !document.models[model].setFor(profile))
        return kInvalidIndex;
    native::M3Material block = wem::M3Converter{}.defaultMaterialBlock(document, model, profile, colourMap);
    auto& standard = std::get<native::M3Standard>(block.body);
    standard.name = name;
    if (use == MaterialUse::Particles) {
        // The defaults, drawn as WC3's Create draws a new emitter: added,
        // unlit, and casting and taking no shadow.
        standard.blendMode = native::M3BlendMode::Add;
        using ::whiteout::m3::MaterialFlag;
        standard.flags = static_cast<native::M3MaterialFlag>(
            static_cast<u32>(standard.flags) | static_cast<u32>(MaterialFlag::Unshaded) |
            static_cast<u32>(MaterialFlag::NoShadowsCast) | static_cast<u32>(MaterialFlag::NoShadowsReceive));
        // No texture is the Art Tools' SC2 Color layer: white until one is picked.
        if (colourMap >= document.textures.size() && standard.diffuseLayer)
            standard.diffuseLayer->flags = static_cast<native::M3TextureLayerFlag>(
                static_cast<u32>(standard.diffuseLayer->flags) |
                static_cast<u32>(::whiteout::m3::TextureLayerFlag::Color));
    }
    const u32 index = AppendMaterial(*document.models[model].setFor(profile), slot, name, block);
    ApplyM3MaterialBlock(document, model, profile, index, block);
    return index;
}

bool NamesM3(const wem::Document& document, const wem::Material& material, u32 texture) {
    const auto* block = std::get_if<native::M3Material>(&material.Native());
    if (!block || texture >= document.textures.size())
        return false;
    const std::string wanted = PathKey(document.textures[texture].path);
    native::M3Material probe = *block;
    if (FollowPath(probe, wanted, wanted))
        return true;
    if (const auto* madd = std::get_if<native::M3DataDriven>(&block->body))
        for (const std::string& path : madd->texturePaths)
            if (PathKey(path) == wanted)
                return true;
    return false;
}

void RetexturedM3(wem::Document& document, u32 model, wem::ProfileId profile, u32 material, u32 texture,
                  const wem::TextureRef& before) {
    const native::M3Material* block = BlockAt(document, model, profile, material);
    if (!block || texture >= document.textures.size())
        return;
    native::M3Material moved = *block;
    const std::string was = PathKey(before.path);
    const std::string& now = document.textures[texture].path;
    bool changed = FollowPath(moved, was, now);
    if (auto* madd = std::get_if<native::M3DataDriven>(&moved.body)) {
        for (std::string& path : madd->texturePaths) {
            if (PathKey(path) == was) {
                path = now;
                changed = true;
            }
        }
        if (moved.restoredStandard) {
            native::M3Material restored;
            restored.body = *moved.restoredStandard;
            if (FollowPath(restored, was, now)) {
                moved.restoredStandard = std::get<native::M3Standard>(restored.body);
                changed = true;
            }
        }
    }
    if (changed)
        ApplyM3MaterialBlock(document, model, profile, material, moved);
}

} // namespace

const MaterialGame kStarCraftMaterials = {
    .append = &AppendM3,
    .names = &NamesM3,
    .retextured = &RetexturedM3,
};

std::span<const M3LayerSlot> M3LayerSlots() {
    return kM3Slots;
}

wem::native::M3TextureLayer FreshM3Layer(const wem::Document& document, u32 model, wem::ProfileId profile,
                                         u32 texture) {
    const native::M3Material fresh = wem::M3Converter{}.defaultMaterialBlock(document, model, profile, texture);
    return *std::get<native::M3Standard>(fresh.body).diffuseLayer;
}

std::span<const M3SlotInfo> M3SlotsOf(const wem::native::M3Material& block) {
    return std::visit(
        [](const auto& body) -> std::span<const M3SlotInfo> {
            using B = std::decay_t<decltype(body)>;
            if constexpr (std::is_same_v<B, native::M3Standard>)
                return kStandardInfo;
            else if constexpr (std::is_same_v<B, native::M3Displacement>)
                return kDisplacementInfo;
            else if constexpr (std::is_same_v<B, native::M3Terrain>)
                return kTerrainInfo;
            else if constexpr (std::is_same_v<B, native::M3Volume>)
                return kVolumeInfo;
            else if constexpr (std::is_same_v<B, native::M3VolumeNoise>)
                return kVolumeNoiseInfo;
            else if constexpr (std::is_same_v<B, native::M3Creep>)
                return kCreepInfo;
            else if constexpr (std::is_same_v<B, native::M3Stb>)
                return kStbInfo;
            else if constexpr (std::is_same_v<B, native::M3Reflection>)
                return kReflectionInfo;
            else if constexpr (std::is_same_v<B, native::M3LensFlare>)
                return kLensFlareInfo;
            else
                return {};
        },
        block.body);
}

std::optional<wem::native::M3TextureLayer>* M3LayerAt(wem::native::M3Material& block, u32 slot) {
    using Layer = std::optional<native::M3TextureLayer>;
    const auto pick = [slot](std::initializer_list<Layer*> layers) -> Layer* {
        return slot < layers.size() ? *(layers.begin() + slot) : nullptr;
    };
    return std::visit(
        [&](auto& body) -> Layer* {
            using B = std::decay_t<decltype(body)>;
            if constexpr (std::is_same_v<B, native::M3Standard>)
                return slot < std::size(kM3Slots) ? &(body.*kM3Slots[slot].layer) : nullptr;
            else if constexpr (std::is_same_v<B, native::M3Displacement>)
                return pick({&body.normalMap, &body.strengthMap});
            else if constexpr (std::is_same_v<B, native::M3Terrain>)
                return pick({&body.terrainMap});
            else if constexpr (std::is_same_v<B, native::M3Volume> || std::is_same_v<B, native::M3VolumeNoise>)
                return pick({&body.colorMap, &body.noiseMap1, &body.noiseMap2});
            else if constexpr (std::is_same_v<B, native::M3Creep>)
                return pick({&body.maskMap});
            else if constexpr (std::is_same_v<B, native::M3Stb>)
                return pick({&body.diffuseMap, &body.normalMap, &body.specularMap});
            else if constexpr (std::is_same_v<B, native::M3Reflection>)
                return pick({&body.normalMap, &body.strengthMap, &body.blurMask});
            else if constexpr (std::is_same_v<B, native::M3LensFlare>)
                return pick({&body.flareMap, &body.maskMap});
            else
                return nullptr;
        },
        block.body);
}

const std::optional<wem::native::M3TextureLayer>* M3LayerAt(const wem::native::M3Material& block, u32 slot) {
    return M3LayerAt(const_cast<native::M3Material&>(block), slot);
}

const char* M3LayerKey(const wem::Material& material, u32 ordinal) {
    const auto* block = std::get_if<native::M3Material>(&material.Native());
    if (!block)
        return nullptr;
    // A slot's place is its number in both.
    const std::vector<u32> ordinals = wem::M3Converter::layerOrdinals(*block);
    const std::span<const M3SlotInfo> slots = M3SlotsOf(*block);
    for (usize slot = 0; slot < ordinals.size() && slot < slots.size(); ++slot)
        if (ordinals[slot] == ordinal)
            return slots[slot].key;
    return nullptr;
}

u32 M3LayerOrdinal(const wem::native::M3Material& block, u32 slot) {
    const std::vector<u32> ordinals = wem::M3Converter::layerOrdinals(block);
    return slot < ordinals.size() ? ordinals[slot] : kInvalidIndex;
}

bool IsM3ColourLayer(const wem::native::M3TextureLayer& layer) {
    return (static_cast<u32>(layer.flags) & static_cast<u32>(native::M3TextureLayerFlag::Color)) != 0;
}

bool IsM3NoiseLayer(const wem::native::M3TextureLayer& layer) {
    return layer.pocTexture != 0 && !IsM3ColourLayer(layer);
}

bool M3SlotTakesNoise(const wem::native::M3Material& block, u32 slot) {
    return std::holds_alternative<native::M3VolumeNoise>(block.body) && (slot == 1 || slot == 2);
}

void SetM3LayerColour(wem::native::M3TextureLayer& layer) {
    // The video bit is the path's (SetM3LayerTexture), and goes with it.
    const u32 flags = static_cast<u32>(layer.flags) & ~static_cast<u32>(native::M3TextureLayerFlag::Video);
    layer.flags = static_cast<native::M3TextureLayerFlag>(flags | static_cast<u32>(native::M3TextureLayerFlag::Color));
    layer.texturePath.clear();
    layer.pocTexture = 0;
    native::M3ColorBGRA& colour = layer.color.initValue;
    if (colour.r == 0 && colour.g == 0 && colour.b == 0 && colour.a == 0)
        colour.r = colour.g = colour.b = colour.a = 255;
}

void SetM3LayerTexture(wem::native::M3TextureLayer& layer, const std::string& path) {
    layer.texturePath = path;
    layer.pocTexture = 0;
    std::string lower = path.substr(0, path.find('\0'));
    for (char& c : lower)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    const bool video = lower.ends_with(".ogv") || lower.ends_with(".ogg");
    u32 flags = static_cast<u32>(layer.flags) & ~static_cast<u32>(native::M3TextureLayerFlag::Color);
    flags = video ? flags | static_cast<u32>(native::M3TextureLayerFlag::Video)
                  : flags & ~static_cast<u32>(native::M3TextureLayerFlag::Video);
    layer.flags = static_cast<native::M3TextureLayerFlag>(flags);
}

void SetM3LayerNoise(wem::native::M3TextureLayer& layer) {
    constexpr u32 kDropped =
        static_cast<u32>(native::M3TextureLayerFlag::Color) | static_cast<u32>(native::M3TextureLayerFlag::Video);
    layer.flags = static_cast<native::M3TextureLayerFlag>(static_cast<u32>(layer.flags) & ~kDropped);
    layer.texturePath.clear();
    // 2 is the Perlin volume a new Volume Noise's maps get; a layer keeps its 1.
    if (layer.pocTexture == 0)
        layer.pocTexture = 2;
    if (layer.noiseAmplitude == 0.0f && layer.noiseFrequency == 0.0f) {
        layer.noiseAmplitude = 0.9f;
        layer.noiseFrequency = 0.5f;
    }
}

wem::native::M3TextureLayer NewM3SlotLayer(const wem::Document& document, u32 model, wem::ProfileId profile,
                                           const M3SlotInfo& info, u32 texture) {
    const bool colour = texture >= document.textures.size();
    native::M3TextureLayer layer = FreshM3Layer(document, model, profile, colour ? kInvalidIndex : texture);
    layer.colorType = info.channels;
    layer.uvMapping = info.mapping;
    if (colour) {
        SetM3LayerColour(layer);
        native::M3ColorBGRA& white = layer.color.initValue;
        white.r = white.g = white.b = white.a = 255;
    } else {
        SetM3LayerTexture(layer, document.textures[texture].path);
    }
    return layer;
}

std::span<const M3NewKind> M3NewKinds() {
    return kNewKinds;
}

wem::native::M3Material NewM3Block(const wem::Document& document, u32 model, wem::ProfileId profile,
                                   wem::native::M3MaterialKind kind, u32 texture, std::span<const u32> sections) {
    native::M3Material block = wem::M3Converter{}.defaultMaterialBlock(document, model, profile, texture);
    if (kind == native::M3MaterialKind::Standard)
        return block;
    // The model's version is kept; the other records have one layout the
    // writer knows, so no record version is pinned.
    block.kind = kind;
    block.recordVersions.clear();
    const auto over = [&](Channels channels) -> std::optional<native::M3TextureLayer> {
        if (texture >= document.textures.size())
            return std::nullopt;
        native::M3TextureLayer layer = FreshM3Layer(document, model, profile, texture);
        layer.colorType = channels;
        return layer;
    };
    // The Art Tools' SC2 Color: a white layer with no texture.
    const auto colour = [&] {
        native::M3TextureLayer layer = FreshM3Layer(document, model, profile, kInvalidIndex);
        layer.flags = static_cast<native::M3TextureLayerFlag>(static_cast<u32>(layer.flags) |
                                                              static_cast<u32>(::whiteout::m3::TextureLayerFlag::Color));
        layer.colorType = Channels::RGBA;
        layer.color.initValue.r = layer.color.initValue.g = layer.color.initValue.b = layer.color.initValue.a = 255;
        return layer;
    };
    // `CStar2VolumeNoisyMaterial::Star2_ExportMaterial`: both noise maps are
    // the game's procedural 3D noise (texture 2), at the material's
    // frequency and amplitude.
    const auto noise = [&] {
        native::M3TextureLayer layer = FreshM3Layer(document, model, profile, kInvalidIndex);
        layer.flags = native::M3TextureLayerFlag{};
        layer.pocTexture = 2;
        layer.noiseFrequency = 0.5f;
        layer.noiseAmplitude = 0.9f;
        return layer;
    };
    // Volume shadows are off by default, which the exporter writes as 0x20.
    constexpr u32 kNoShadowCast = 0x20u;
    switch (kind) {
    case native::M3MaterialKind::Displacement: {
        native::M3Displacement dis;
        dis.strength = Rest(1.0f);
        dis.normalMap = over(Channels::RGB);
        block.body = std::move(dis);
        break;
    }
    case native::M3MaterialKind::Composite: {
        native::M3Composite composite;
        for (const u32 slot : sections) {
            native::M3CompositeSection section;
            section.materialIndex = slot;
            section.mapMultiplier = Rest(1.0f);
            composite.sections.push_back(section);
        }
        block.body = std::move(composite);
        break;
    }
    case native::M3MaterialKind::Terrain:
        block.body = native::M3Terrain{};
        break;
    case native::M3MaterialKind::Creep:
        block.body = native::M3Creep{};
        break;
    case native::M3MaterialKind::Volume: {
        native::M3Volume volume;
        volume.density = Rest(1.0f);
        volume.colorMap = colour();
        volume.flags = kNoShadowCast;
        block.body = std::move(volume);
        break;
    }
    case native::M3MaterialKind::VolumeNoise: {
        native::M3VolumeNoise volume;
        // 1 draws after the transparencies, the Art Tools' default.
        volume.drawTransparency = native::M3VolumeNoiseCameraMode::Inside;
        volume.density = Rest(0.3f);
        volume.nearPlane = Rest(0.0f);
        volume.falloff = Rest(0.9f);
        volume.colorMap = colour();
        volume.noiseMap1 = noise();
        volume.noiseMap2 = noise();
        volume.scrollRate = Rest(Vector3f(0.0f, 0.0f, 0.08f));
        volume.position = Rest(Vector3f(0.0f, 0.0f, 0.0f));
        volume.scale = Rest(Vector3f(2.0f, 2.0f, 1.0f));
        volume.rotation = Rest(Vector3f(0.0f, 0.0f, 0.0f));
        volume.flags = static_cast<native::M3VolumeNoiseMaterialFlag>(kNoShadowCast);
        block.body = std::move(volume);
        break;
    }
    case native::M3MaterialKind::SplatTerrainBake: {
        native::M3Stb stb;
        stb.diffuseMap = over(Channels::RGB);
        block.body = std::move(stb);
        break;
    }
    case native::M3MaterialKind::Reflection: {
        // Full strength, and displacement, the strength map and blur off.
        native::M3Reflection reflection;
        reflection.reflectionStrength = Rest(1.0f);
        reflection.displacementStrength = Rest(1.0f);
        reflection.reflectionOffset = Rest(0.0f);
        // The angle's spinner starts at 0.1, which it shows for the 0 default.
        reflection.blurAngle = Rest(0.1f);
        reflection.blurDistanceMax = Rest(2.0f);
        // A Heroes v3 record names the MADD it became; a new one names none.
        reflection.unknown2 = 0xFFFFFFFFu;
        block.body = std::move(reflection);
        break;
    }
    case native::M3MaterialKind::LensFlare: {
        native::M3LensFlare flare;
        flare.flareMap = over(Channels::RGBA);
        flare.columns = 1;
        flare.rows = 1;
        // The colour, intensity and size are a track the exporter writes at one
        // when nothing keys it.
        flare.hdrScale = Rest(1.0f);
        flare.color = Rest(native::M3ColorBGRA{255, 255, 255, 255});
        flare.color.nullValue = flare.color.initValue;
        flare.intensity = Rest(1.0f);
        flare.intensity.nullValue = 1.0f;
        flare.size = Rest(1.0f);
        flare.size.nullValue = 1.0f;
        // The Art Tools start every sprite off, which draws nothing: one is on.
        flare.subFlares.push_back(NewM3FlareSprite());
        block.body = std::move(flare);
        break;
    }
    default:
        break;
    }
    return block;
}

native::M3SubFlare NewM3FlareSprite() {
    native::M3SubFlare sprite;
    sprite.position = 1.0f;
    sprite.sizeXY = Vector2f(100.0f, 100.0f);
    sprite.scaleXY = Vector2f(100.0f, 100.0f);
    sprite.fadeOut = M3FlareFadeRate(Vector2f(0.0f, 1.0f));
    sprite.colorAlpha = native::M3ColorBGRA{255, 255, 255, 255};
    return sprite;
}

Vector2f M3FlareFade(const Vector2f& startRate) {
    return Vector2f(startRate.x, startRate.y > 0.0f ? startRate.x + 1.0f / startRate.y : startRate.x);
}

Vector2f M3FlareFadeRate(const Vector2f& startEnd) {
    const f32 span = startEnd.y - startEnd.x;
    return Vector2f(startEnd.x, span > 0.0f ? 1.0f / span : 0.0f);
}

Vector2f M3FlareOffset(const Vector2f& vector) {
    const f32 distance = std::sqrt(vector.x * vector.x + vector.y * vector.y);
    if (distance <= 0.0f)
        return Vector2f(0.0f, 0.0f);
    f32 angle = std::atan2(vector.y, vector.x) * 57.2957795f;
    if (angle < 0.0f)
        angle += 360.0f;
    return Vector2f(angle, distance);
}

Vector2f M3FlareOffsetVector(const Vector2f& angleDistance) {
    // The exporter's own constant, degrees to radians.
    const f32 radians = angleDistance.x * 0.0055555557f * 3.14159265358979f;
    return Vector2f(std::cos(radians) * angleDistance.y, std::sin(radians) * angleDistance.y);
}

MaterialAddEdit AddM3Material(wem::Document& document, u32 model, wem::native::M3MaterialKind kind, u32 texture,
                              std::span<const u32> sections) {
    if (kind == native::M3MaterialKind::Standard)
        return AddMaterial(document, model, texture);
    MaterialAddEdit edit;
    const auto made = std::find_if(std::begin(kNewKinds), std::end(kNewKinds),
                                   [&](const M3NewKind& k) { return k.kind == kind; });
    if (made == std::end(kNewKinds) || model >= document.models.size())
        return edit;
    wem::Model& target = document.models[model];
    const bool starcraft = std::any_of(target.profileSets.begin(), target.profileSets.end(),
                                       [](const wem::ProfileMaterialSet& set) { return wem::IsStarCraft(set.profile); });
    if (!starcraft)
        return edit;
    for (const u32 slot : sections)
        if (slot >= target.materialSlots.size())
            return edit;
    const usize texturesBefore = document.textures.size();
    edit.slot = static_cast<u32>(target.materialSlots.size());
    edit.name = NewMaterialName(target, made->name);
    target.materialSlots.push_back(edit.name);
    for (wem::ProfileMaterialSet& set : target.profileSets)
        set.resizeBindings(target.materialSlots.size());
    for (usize s = 0; s < document.models[model].profileSets.size(); ++s) {
        const wem::ProfileId profile = document.models[model].profileSets[s].profile;
        if (!wem::IsStarCraft(profile))
            continue;
        native::M3Material block = NewM3Block(document, model, profile, kind, texture, sections);
        NameM3(block, edit.name);
        const u32 index = AppendMaterial(document.models[model].profileSets[s], edit.slot, edit.name, block);
        ApplyM3MaterialBlock(document, model, profile, index, block);
        edit.materials.push_back({profile, document.models[model].profileSets[s].materials[index]});
    }
    edit.textures.assign(document.textures.begin() + static_cast<std::ptrdiff_t>(texturesBefore),
                         document.textures.end());
    return edit;
}

bool M3SectionAllowed(const wem::Model& model, wem::ProfileId profile, u32 slot) {
    const wem::ProfileMaterialSet* set = model.setFor(profile);
    if (!set || slot >= set->slotBindings.size() || set->slotBindings[slot].byLook.empty())
        return false;
    const u32 bound = set->slotBindings[slot].byLook[0];
    const auto* block =
        bound < set->materials.size() ? std::get_if<native::M3Material>(&set->materials[bound].Native()) : nullptr;
    return block && (std::holds_alternative<native::M3Standard>(block->body) ||
                     std::holds_alternative<native::M3Displacement>(block->body) ||
                     std::holds_alternative<native::M3Terrain>(block->body) ||
                     std::holds_alternative<native::M3Creep>(block->body) ||
                     std::holds_alternative<native::M3Reflection>(block->body));
}

bool ApplyM3MaterialBlock(wem::Document& document, u32 model, wem::ProfileId profile, u32 material,
                          const wem::native::M3Material& block, std::string* why) {
    const wem::MaterialBlockResult result =
        wem::M3Converter{}.setMaterialBlock(document, {model, profile, material, block});
    if (!result.ok && why) {
        const auto all = result.diagnostics.all();
        *why = all.empty() ? std::string() : all.front().message;
    }
    return result.ok;
}

MaterialValueEdit SetM3MaterialBlock(wem::Document& document, u32 model, wem::ProfileId profile, u32 material,
                                     const wem::native::M3Material& block, std::string* why) {
    MaterialCapture before = CaptureMaterial(document, model, profile, material);
    if (before.material == kInvalidIndex)
        return {};
    const usize texturesBefore = document.textures.size();
    if (!ApplyM3MaterialBlock(document, model, profile, material, block, why))
        return {};
    MaterialValueEdit edit = MakeMaterialValueEdit(document, model, std::move(before));
    // A path no texture had joined the table; undo pops it with the entry.
    edit.textures.assign(document.textures.begin() + static_cast<std::ptrdiff_t>(texturesBefore),
                         document.textures.end());
    return edit;
}

namespace {

using LayerFlag = ::whiteout::m3::TextureLayerFlag;

// The fresnel bits: the two the Art Tools show, and the two the exporter
// derives from the transform after the fact (FinalizeExportData).
constexpr u32 kFresnelLocal = 0x10000u;
constexpr u32 kFresnelNoMirror = 0x20000u;
constexpr u32 kFresnelTransform = static_cast<u32>(LayerFlag::FresnelTransform);
constexpr u32 kFresnelNormalize = static_cast<u32>(LayerFlag::FresnelNormalize);
constexpr f32 kEpsilon = 1.1920929e-07f;
constexpr f32 kDegrees = 57.2957795f;

f32 Dot(const Vector3f& a, const Vector3f& b) {
    return a.x * b.x + a.y * b.y + a.z * b.z;
}

/// The term's curve at @p v, which the clamped form ramps between.
f32 Curve(f32 v, f32 exponent, bool inverted) {
    return inverted ? 1.0f - std::pow(1.0f - v, exponent) : std::pow(v, exponent);
}

} // namespace

M3Fresnel ReadM3Fresnel(const wem::native::M3TextureLayer& layer, bool preferClamp) {
    using Mode = M3Fresnel::Mode;
    M3Fresnel out;
    const u32 flags = static_cast<u32>(layer.flags);
    const bool inverted = layer.fresnelMode == native::M3FresnelMode::Inverted;
    // The game reads the translation, mask and rotation under this bit alone.
    const bool transformed = (flags & kFresnelTransform) != 0;
    const bool constant = transformed && layer.fresnelMode != native::M3FresnelMode::None &&
                          Dot(layer.fresnelMask, layer.fresnelMask) < kEpsilon &&
                          Dot(layer.fresnelTranslation, layer.fresnelTranslation) > kEpsilon;
    switch (layer.fresnelMode) {
    case native::M3FresnelMode::None:
        out.mode = Mode::None;
        break;
    case native::M3FresnelMode::Inverted:
        out.mode = constant ? Mode::ConstantInverted : Mode::Inverted;
        break;
    default:
        out.mode = constant ? Mode::ConstantStandard : Mode::Standard;
        break;
    }
    out.exponent = layer.fresnelExponent;
    out.noMirror = (flags & kFresnelNoMirror) != 0;
    out.localSpace = (flags & kFresnelLocal) != 0;

    // The file's pair is the shader's bias and scale. Spanned, min is the bias
    // and max their sum; a pair whose span leaves 0..1 but whose clamped
    // reading lands inside it was authored with Clamp position. Only (0, 1)
    // and (1, -1) read both ways, alike.
    const f32 bias = layer.fresnelMin;
    const f32 scale = layer.fresnelMax;
    out.min = bias;
    out.max = bias + scale;
    const auto inside = [](f32 v) { return v >= -1e-4f && v <= 1.0f + 1e-4f; };
    const bool spanned = inside(out.min) && inside(out.max);
    if ((!spanned || preferClamp) && std::fabs(scale) > kEpsilon && out.exponent > 0.0f) {
        const f32 x = -bias / scale;
        const f32 y = x + 1.0f / scale;
        if (inside(x) && inside(y)) {
            const auto uncurve = [&](f32 v) {
                return Curve(std::clamp(v, 0.0f, 1.0f), 1.0f / out.exponent, inverted);
            };
            out.clampPosition = true;
            out.min = uncurve(x);
            out.max = uncurve(y);
        }
    }

    if (constant) {
        // The direction the exporter turned (0, 0, -1) to: yaw about X, then
        // pitch about Y. The mask is unused by a constant mode.
        const f32 length = std::sqrt(Dot(layer.fresnelTranslation, layer.fresnelTranslation));
        const Vector3f n = layer.fresnelTranslation * (1.0f / length);
        out.rotation = Vector2f(std::atan2(-n.y, -n.z) * kDegrees, std::asin(std::clamp(n.x, -1.0f, 1.0f)) * kDegrees);
    } else if (transformed) {
        out.rotation = Vector2f(layer.fresnelRotation.x * kDegrees, layer.fresnelRotation.y * kDegrees);
        out.mask = Vector3f(1.0f - layer.fresnelMask.x, 1.0f - layer.fresnelMask.y, 1.0f - layer.fresnelMask.z);
    }
    return out;
}

void WriteM3Fresnel(const M3Fresnel& fresnel, wem::native::M3TextureLayer& layer) {
    using Mode = M3Fresnel::Mode;
    const bool inverted = fresnel.mode == Mode::Inverted || fresnel.mode == Mode::ConstantInverted;
    const bool constant = fresnel.mode == Mode::ConstantStandard || fresnel.mode == Mode::ConstantInverted;
    layer.fresnelMode = fresnel.mode == Mode::None ? native::M3FresnelMode::None
                        : inverted                 ? native::M3FresnelMode::Inverted
                                                   : native::M3FresnelMode::Standard;
    layer.fresnelExponent = fresnel.exponent;
    if (fresnel.clampPosition) {
        const f32 x = Curve(fresnel.min, fresnel.exponent, inverted);
        f32 span = Curve(fresnel.max, fresnel.exponent, inverted) - x;
        // The exporter divides by the span unguarded.
        if (std::fabs(span) < kEpsilon)
            span = span < 0.0f ? -kEpsilon : kEpsilon;
        layer.fresnelMin = -x / span;
        layer.fresnelMax = 1.0f / span;
    } else {
        layer.fresnelMin = fresnel.min;
        layer.fresnelMax = fresnel.max - fresnel.min;
    }

    const f32 yaw = fresnel.rotation.x / kDegrees;
    const f32 pitch = fresnel.rotation.y / kDegrees;
    if (constant) {
        layer.fresnelTranslation = Vector3f(std::sin(pitch), -std::sin(yaw) * std::cos(pitch),
                                            -std::cos(yaw) * std::cos(pitch));
        layer.fresnelMask = Vector3f(0.0f, 0.0f, 0.0f);
        layer.fresnelRotation = Vector2f(0.0f, 0.0f);
    } else {
        layer.fresnelTranslation = Vector3f(0.0f, 0.0f, 0.0f);
        layer.fresnelMask = Vector3f(1.0f - fresnel.mask.x, 1.0f - fresnel.mask.y, 1.0f - fresnel.mask.z);
        layer.fresnelRotation = Vector2f(yaw, pitch);
    }

    u32 flags = static_cast<u32>(layer.flags) &
                ~(kFresnelLocal | kFresnelNoMirror | kFresnelTransform | kFresnelNormalize);
    flags |= (fresnel.localSpace ? kFresnelLocal : 0u) | (fresnel.noMirror ? kFresnelNoMirror : 0u);
    const Vector3f& t = layer.fresnelTranslation;
    const Vector3f& m = layer.fresnelMask;
    const bool moved = Dot(t, t) > kEpsilon;
    const bool scaled = std::fabs(m.x - 1.0f) > kEpsilon || std::fabs(m.y - 1.0f) > kEpsilon ||
                        std::fabs(m.z - 1.0f) > kEpsilon;
    const bool turned = std::fabs(layer.fresnelRotation.x) > kEpsilon || std::fabs(layer.fresnelRotation.y) > kEpsilon;
    if (moved || scaled || turned) {
        flags |= kFresnelTransform;
        if (std::fabs(Dot(m, m)) >= kEpsilon) {
            if (moved || scaled)
                flags |= kFresnelNormalize;
        } else if (moved) {
            layer.fresnelTranslation = t * (1.0f / std::sqrt(Dot(t, t)));
        }
    }
    layer.flags = static_cast<native::M3TextureLayerFlag>(flags);
}

void SetM3NormalBlend(wem::native::M3Standard& standard, u32 masks) {
    using MaterialFlag = ::whiteout::m3::MaterialFlag;
    constexpr u32 kFirst = static_cast<u32>(MaterialFlag::NormalBlend);
    constexpr u32 kSecond = static_cast<u32>(MaterialFlag::NormalBlend2);
    masks = std::min(masks, 2u);
    u32 flags = static_cast<u32>(standard.flags) & ~(kFirst | kSecond);
    flags |= (masks >= 1 ? kFirst : 0u) | (masks >= 2 ? kSecond : 0u);
    standard.flags = static_cast<native::M3MaterialFlag>(flags);
    const usize was = standard.normalBlendFactors.size();
    standard.normalBlendFactors.resize(masks * 4u);
    for (usize i = was; i < standard.normalBlendFactors.size(); ++i) {
        native::M3AnimRef<f32>& factor = standard.normalBlendFactors[i];
        factor = {};
        factor.unused = -1;
        factor.initValue = i % 4u == 0 ? 1.0f : 0.0f;
    }
}

MaddRestore RestoreMadd(const wem::native::M3Material& block) {
    MaddRestore out;
    const auto* madd = std::get_if<native::M3DataDriven>(&block.body);
    if (!madd)
        return out;
    // The view's own restore, so what Convert writes is what was drawn.
    ::whiteout::m3::Model scratch;
    scratch.dataDrivenMaterials.push_back(wem::M3Converter::dataDrivenRecord(*madd));
    ::whiteout::m3::MaterialMap entry;
    entry.materialType = ::whiteout::m3::MaterialType::DataDriven;
    entry.materialIndex = 0;
    scratch.materialMaps.push_back(entry);
    const io::M3DataDrivenResult result = io::M3RestoreDataDrivenMaterials(scratch);
    if (result.refused != 0 || scratch.standardMaterials.empty())
        return out;
    out.state = result.restored != 0 ? MaddRestore::State::Exact : MaddRestore::State::Approximated;
    out.standard = wem::M3Converter::standardMaterialBlock(scratch.standardMaterials.front(), block.sourceVersion);
    return out;
}

MaterialValueEdit ConvertMaddToStandard(wem::Document& document, u32 model, wem::ProfileId profile, u32 material,
                                        std::string* why) {
    const native::M3Material* block = BlockAt(document, model, profile, material);
    if (!block)
        return {};
    const MaddRestore restore = RestoreMadd(*block);
    if (restore.state == MaddRestore::State::Refused)
        return {};
    return SetM3MaterialBlock(document, model, profile, material, restore.standard, why);
}

} // namespace whiteout::flakes::edit
