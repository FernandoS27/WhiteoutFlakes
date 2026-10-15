#include "edit/material_edits.h"
#include "edit/material_game.h"

#include "io/m3/m3_model_adapter.h"

#include <whiteout/models/wem/converters.h>

#include <cctype>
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

/// Every layer of @p standard that names @p was moved to @p now.
bool FollowPath(native::M3Standard& standard, const std::string& was, const std::string& now) {
    bool moved = false;
    for (const M3LayerSlot& slot : kM3Slots) {
        std::optional<native::M3TextureLayer>& layer = standard.*slot.layer;
        if (layer && PathKey(layer->texturePath) == was) {
            layer->texturePath = now;
            moved = true;
        }
    }
    return moved;
}

u32 AppendM3(wem::Document& document, u32 model, wem::ProfileId profile, u32 slot, const std::string& name,
             u32 colourMap, MaterialUse use) {
    if (model >= document.models.size() || !document.models[model].setFor(profile))
        return kInvalidIndex;
    native::M3Material block = wem::M3Converter{}.defaultMaterialBlock(document, model, profile, colourMap);
    auto& standard = std::get<native::M3Standard>(block.body);
    standard.name = name;
    if (use == MaterialUse::Particles) {
        // The model's style, drawn as WC3's Create draws a new emitter: added,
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
    if (auto* standard = std::get_if<native::M3Standard>(&probe.body))
        return FollowPath(*standard, wanted, wanted);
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
    bool changed = false;
    if (auto* standard = std::get_if<native::M3Standard>(&moved.body))
        changed = FollowPath(*standard, was, now);
    if (auto* madd = std::get_if<native::M3DataDriven>(&moved.body)) {
        for (std::string& path : madd->texturePaths) {
            if (PathKey(path) == was) {
                path = now;
                changed = true;
            }
        }
        if (moved.restoredStandard)
            changed = FollowPath(*moved.restoredStandard, was, now) || changed;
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
