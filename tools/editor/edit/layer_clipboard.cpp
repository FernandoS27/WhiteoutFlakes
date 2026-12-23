#include "edit/layer_clipboard.h"

#include <algorithm>
#include <cstddef>
#include <utility>
#include <variant>

namespace whiteout::flakes::edit {

namespace native = wem::native;

namespace {

/// What @p layer draws with, as `SetLayerShader` names it.
native::MdxShaderType ShaderOf(const native::MdxLayer& layer) {
    using Shader = native::MdxShaderType;
    if (layer.isHd)
        return layer.shaderType == Shader::Crystal ? Shader::Crystal : Shader::HD;
    return layer.shaderType == Shader::SDOnHD ? Shader::SDOnHD : Shader::SD;
}

/// Calls @p fn with each texture index @p layer names.
template <class Fn>
void ForEachTexture(native::MdxLayer& layer, Fn&& fn) {
    fn(layer.textureId);
    for (native::MdxSubTexture& map : layer.subTextures)
        fn(map.textureId);
}

/// @p layer keyed by nothing: a stream that drives the one copied is its own.
void Still(native::M3TextureLayer& layer) {
    const auto still = [](auto&... refs) { ((refs.animId = 0u), ...); };
    still(layer.color, layer.rgbMultiply, layer.rgbAdd, layer.aviPlay, layer.aviRestart, layer.currentFrame,
          layer.uvOffset, layer.uvAngle, layer.uvTiling, layer.wOffset, layer.wTiling, layer.mapAlpha,
          layer.triplanarOffset, layer.triplanarScale);
}

template <class Block>
const Block* BlockAt(const wem::Document& document, u32 model, wem::ProfileId profile, u32 material) {
    if (model >= document.models.size())
        return nullptr;
    const wem::ProfileMaterialSet* set = document.models[model].setFor(profile);
    if (!set || material >= set->materials.size())
        return nullptr;
    return std::get_if<Block>(&set->materials[material].Native());
}

LayerPasteOutcome Refused(LayerPasteRefusal why) {
    LayerPasteOutcome out;
    out.refusal = why;
    return out;
}

} // namespace

LayerClipboard& SharedLayerClipboard() {
    static LayerClipboard clipboard;
    return clipboard;
}

LayerClipboard CopyLayersToClipboard(const wem::Document& document, const native::MdxMaterial& block,
                                     std::span<const u32> layers) {
    LayerClipboard out;
    std::vector<u32> held; ///< Per texture kept, its index in the document.
    for (const u32 index : layers) {
        if (index >= block.layers.size())
            continue;
        native::MdxLayer layer = block.layers[index];
        // Its UV animation is the original's, as Duplicate leaves it there.
        layer.textureAnimationId = wem::kInvalidIndex;
        ForEachTexture(layer, [&](u32& texture) {
            if (texture >= document.textures.size()) {
                texture = wem::kInvalidIndex;
                return;
            }
            const auto at = std::find(held.begin(), held.end(), texture);
            const u32 local = static_cast<u32>(at - held.begin());
            if (at == held.end()) {
                held.push_back(texture);
                out.textures.push_back(document.textures[texture]);
            }
            texture = local;
        });
        out.layers.push_back(std::move(layer));
    }
    return out;
}

LayerClipboard CopyM3LayerToClipboard(const native::M3Material& block, u32 slot) {
    LayerClipboard out;
    if (const std::optional<native::M3TextureLayer>* layer = M3LayerAt(block, slot); layer && *layer) {
        out.m3 = **layer;
        Still(*out.m3);
    }
    return out;
}

LayerPasteOutcome PasteLayers(wem::Document& document, u32 model, wem::ProfileId profile, u32 material, u32 after,
                              const LayerClipboard& from) {
    if (from.empty())
        return Refused(LayerPasteRefusal::Empty);
    const auto* found = BlockAt<native::MdxMaterial>(document, model, profile, material);
    if (!found || from.layers.empty())
        return Refused(LayerPasteRefusal::Game);
    native::MdxMaterial block = *found;
    after = std::min(after, static_cast<u32>(block.layers.size()) - 1u);
    const native::MdxLayer beside = block.layers[after];
    // Below v1100 the shader is the material's: a layer of another kind would
    // turn into the stack's.
    for (const native::MdxLayer& layer : from.layers)
        if (block.sourceVersion < 1100 && ShaderOf(layer) != ShaderOf(beside))
            return Refused(LayerPasteRefusal::Shader);
    LayerPasteOutcome out;
    MaterialCapture before = CaptureMaterial(document, model, profile, material);
    const usize texturesBefore = document.textures.size();
    for (native::MdxLayer layer : from.layers) {
        ForEachTexture(layer, [&](u32& texture) {
            if (texture >= from.textures.size())
                return;
            const wem::TextureRef& wanted = from.textures[texture];
            texture = FindTexture(document, wanted);
            if (texture == wem::kInvalidIndex) {
                texture = static_cast<u32>(document.textures.size());
                document.textures.push_back(wanted);
            }
        });
        // A classic layer in the shape its new neighbours have: its map in
        // `textureId`, or in a first sub-texture.
        if (!layer.isHd && !beside.isHd && layer.subTextures.empty() != beside.subTextures.empty()) {
            const u32 colour = ColourMapOfLayer(layer);
            layer.subTextures = beside.subTextures;
            SetColourMap(layer, colour);
        }
        const u32 at = after + 1u + static_cast<u32>(out.made.size());
        block.layers.insert(block.layers.begin() + static_cast<std::ptrdiff_t>(at), std::move(layer));
        out.made.push_back(at);
    }
    const auto undone = [&](LayerPasteRefusal why) {
        document.textures.resize(texturesBefore);
        out.made.clear();
        out.refusal = why;
        return std::move(out);
    };
    for (const u32 at : out.made)
        if (!ShaderAllowed(block, profile, ShaderOf(block.layers[at])))
            return undone(LayerPasteRefusal::Shader);
    const u32 count = static_cast<u32>(block.layers.size() - out.made.size());
    for (u32 old = 0; old < count; ++old)
        out.remap.push_back(old <= after ? old : old + static_cast<u32>(out.made.size()));
    if (!ApplyMaterialBlock(document, model, profile, material, block, out.remap, &out.why))
        return undone(LayerPasteRefusal::Block);
    std::vector<wem::TextureRef> interned(document.textures.begin() + static_cast<std::ptrdiff_t>(texturesBefore),
                                          document.textures.end());
    out.edit = MakeMaterialValueEdit(document, model, std::move(before));
    out.edit.textures = std::move(interned);
    return out;
}

LayerPasteOutcome PasteM3Layer(wem::Document& document, u32 model, wem::ProfileId profile, u32 material, u32 slot,
                               const LayerClipboard& from) {
    if (from.empty())
        return Refused(LayerPasteRefusal::Empty);
    const auto* found = BlockAt<native::M3Material>(document, model, profile, material);
    if (!found || !from.m3)
        return Refused(LayerPasteRefusal::Game);
    native::M3Material block = *found;
    std::optional<native::M3TextureLayer>* place = M3LayerAt(block, slot);
    const std::span<const M3SlotInfo> slots = M3SlotsOf(block);
    const bool noise = IsM3NoiseLayer(*from.m3);
    if (!place || slot >= slots.size() || (noise && !M3SlotTakesNoise(block, slot)) ||
        (slots[slot].pathOnly && (noise || IsM3ColourLayer(*from.m3))))
        return Refused(LayerPasteRefusal::Slot);
    native::M3TextureLayer layer = *from.m3;
    if (*place)
        layer.id = (*place)->id;
    // The layer it shared its UVs with stayed behind.
    layer.uvSourceRelated = wem::kInvalidIndex;
    *place = std::move(layer);
    LayerPasteOutcome out;
    out.edit = SetM3MaterialBlock(document, model, profile, material, block, &out.why);
    if (out.edit.empty() && !out.why.empty())
        out.refusal = LayerPasteRefusal::Block;
    return out;
}

} // namespace whiteout::flakes::edit
