#include "edit/material_edits.h"

#include "io/wem/wem_profiles.h"

#include <whiteout/models/wem/converters.h>
#include <whiteout/models/wem/geometry/attributes.h>
#include <whiteout/models/wem/materials/ops.h>
#include <whiteout/models/wem/reflect_bytes.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <numeric>
#include <utility>
#include <variant>

namespace whiteout::flakes::edit {

namespace {

using wem::kInvalidIndex;

/// The version the set's blocks were read at — they all came from one file —
/// or the one the profile is written at, for a set that has none.
u32 BlockVersion(const wem::ProfileMaterialSet& set) {
    for (const wem::Material& material : set.materials)
        if (const auto* block = std::get_if<wem::native::MdxMaterial>(&material.Native()))
            return block->sourceVersion;
    return io::MdxVersionForWemProfile(set.profile);
}

u32 BoundMaterial(const wem::ProfileMaterialSet& set, u32 slot) {
    if (slot >= set.slotBindings.size() || set.slotBindings[slot].byLook.empty())
        return kInvalidIndex;
    return set.slotBindings[slot].byLook[0];
}

/// Warcraft III has one look, so "bound at look 0" is the whole binding; every
/// look is written so a set with more is never left half-bound.
void BindAt(wem::ProfileMaterialSet& set, u32 slot, u32 material) {
    for (u32& bound : set.slotBindings[slot].byLook)
        bound = material;
}

/// A material appended to @p set, bound at @p slot, carrying @p block as its
/// native truth. Its common view is empty until `Derive` fills it.
u32 AppendMaterial(wem::ProfileMaterialSet& set, u32 slot, const std::string& name,
                   const wem::native::MdxMaterial& block) {
    wem::Material material;
    material.name = name;
    material.SetNativeInSync(block);
    const u32 index = static_cast<u32>(set.materials.size());
    set.materials.push_back(std::move(material));
    BindAt(set, slot, index);
    return index;
}

bool Derive(wem::Document& document, u32 model, wem::ProfileId profile, u32 material,
            const wem::native::MdxMaterial& block, const std::vector<u32>& remap = {},
            std::string* why = nullptr) {
    wem::MaterialBlockEdit edit;
    edit.model = model;
    edit.profile = profile;
    edit.material = material;
    edit.block = block;
    edit.layerRemap = remap;
    const wem::MdxConverter converter;
    const wem::MaterialBlockResult result = converter.setMaterialBlock(document, edit);
    if (!result.ok && why) {
        const auto all = result.diagnostics.all();
        *why = all.empty() ? std::string() : all.front().message;
    }
    return result.ok;
}

std::string FirstError(const wem::Diagnostics& diagnostics) {
    for (const wem::Diagnostic& entry : diagnostics.all())
        if (entry.severity == wem::Severity::Error)
            return entry.message;
    return {};
}

std::string NormalisedPath(const std::string& path) {
    std::string out = path;
    for (char& c : out)
        c = c == '\\' ? '/' : static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return out;
}

bool NamesSlot(const wem::NodePayload& payload, u32 slot) {
    bool named = false;
    wem::ForEachMaterialLink(payload, [&](const u32& link) { named |= link == slot; });
    return named;
}

void ApplyName(wem::Model& model, u32 slot, const std::string& name) {
    if (slot >= model.materialSlots.size())
        return;
    model.materialSlots[slot] = name;
    for (wem::ProfileMaterialSet& set : model.profileSets) {
        if (slot >= set.slotBindings.size())
            continue;
        for (const u32 material : set.slotBindings[slot].byLook)
            if (material < set.materials.size())
                set.materials[material].name = name;
    }
}

std::vector<wem::TrackTarget> ChannelTargets(const wem::Model& model) {
    std::vector<wem::TrackTarget> targets;
    targets.reserve(model.animChannels.channels.size());
    for (const wem::AnimChannel& channel : model.animChannels.channels)
        targets.push_back(channel.target);
    return targets;
}

void RestoreTargets(wem::Model& model, const std::vector<wem::TrackTarget>& targets) {
    auto& channels = model.animChannels.channels;
    for (usize i = 0; i < channels.size() && i < targets.size(); ++i)
        channels[i].target = targets[i];
}

// ---- The material axis --------------------------------------------------------

MaterialAxisState CaptureAxis(const wem::Model& model) {
    MaterialAxisState state;
    state.slots = model.materialSlots;
    state.sets = model.profileSets;
    for (const wem::Mesh& mesh : model.meshes) {
        std::vector<u32>& slots = state.sectionSlots.emplace_back();
        for (const wem::MeshSection& section : mesh.sections)
            slots.push_back(section.materialSlot);
    }
    for (u32 n = 0; n < model.nodes.size(); ++n) {
        bool linked = false;
        wem::ForEachMaterialLink(model.nodes.nodes[n].payload, [&](const u32&) { linked = true; });
        if (!linked)
            continue;
        state.linkNodes.push_back(n);
        state.linkPayloads.push_back(model.nodes.nodes[n].payload);
    }
    state.channelTargets = ChannelTargets(model);
    return state;
}

void RestoreAxis(wem::Model& model, const MaterialAxisState& state) {
    model.materialSlots = state.slots;
    model.profileSets = state.sets;
    for (usize m = 0; m < model.meshes.size() && m < state.sectionSlots.size(); ++m) {
        auto& sections = model.meshes[m].sections;
        for (usize s = 0; s < sections.size() && s < state.sectionSlots[m].size(); ++s)
            sections[s].materialSlot = state.sectionSlots[m][s];
    }
    for (usize k = 0; k < state.linkNodes.size(); ++k)
        if (state.linkNodes[k] < model.nodes.size())
            model.nodes.nodes[state.linkNodes[k]].payload = state.linkPayloads[k];
    RestoreTargets(model, state.channelTargets);
}

// ---- The texture axis ---------------------------------------------------------
//
// A superset of what `RemoveTexture` writes, so nothing it touches is missed and
// the policy of which rows it touches stays WEM's: every material, every payload
// with a texture link, and every `TextureIndex` channel and HD slot's — KRTX and
// `.m3` frames included, which restoring to their unchanged values costs nothing.

TextureAxisState CaptureTextureAxis(const wem::Document& document) {
    TextureAxisState state;
    state.textures = document.textures;
    std::vector<std::vector<u32>> indexChannels(document.models.size());
    for (u32 m = 0; m < document.models.size(); ++m) {
        const wem::Model& model = document.models[m];
        auto& sets = state.materials.emplace_back();
        for (const wem::ProfileMaterialSet& set : model.profileSets)
            sets.push_back(set.materials);
        for (u32 n = 0; n < model.nodes.size(); ++n) {
            bool linked = false;
            wem::ForEachTextureLink(model.nodes.nodes[n].payload, [&](const u32&) { linked = true; });
            if (linked)
                state.payloads.push_back({m, n, model.nodes.nodes[n].payload});
        }
        const auto& channels = model.animChannels.channels;
        for (u32 c = 0; c < channels.size(); ++c) {
            if (wem::LayerTextureSlot(channels[c].target.channel) == kInvalidIndex)
                continue;
            state.initValues.push_back({m, c, channels[c].initValue});
            indexChannels[m].push_back(channels[c].id);
        }
    }
    for (u32 c = 0; c < document.clips.size(); ++c) {
        const wem::Clip& clip = document.clips[c];
        if (clip.model >= indexChannels.size() || indexChannels[clip.model].empty())
            continue;
        const std::vector<u32>& ids = indexChannels[clip.model];
        for (u32 k = 0; k < clip.containers.size(); ++k) {
            const auto& tracks = clip.containers[k].subTracks;
            for (u32 t = 0; t < tracks.size(); ++t)
                if (std::find(ids.begin(), ids.end(), tracks[t].channel) != ids.end())
                    state.tracks.push_back({c, k, t, tracks[t].values});
        }
    }
    return state;
}

void RestoreTextureAxis(wem::Document& document, const TextureAxisState& state) {
    document.textures = state.textures;
    for (usize m = 0; m < document.models.size() && m < state.materials.size(); ++m) {
        auto& sets = document.models[m].profileSets;
        for (usize s = 0; s < sets.size() && s < state.materials[m].size(); ++s)
            sets[s].materials = state.materials[m][s];
    }
    for (const TextureAxisState::Payload& entry : state.payloads)
        if (entry.model < document.models.size() && entry.node < document.models[entry.model].nodes.size())
            document.models[entry.model].nodes.nodes[entry.node].payload = entry.payload;
    for (const TextureAxisState::InitValue& entry : state.initValues) {
        if (entry.model >= document.models.size())
            continue;
        auto& channels = document.models[entry.model].animChannels.channels;
        if (entry.channel < channels.size())
            channels[entry.channel].initValue = entry.value;
    }
    for (const SubTrackValues& entry : state.tracks) {
        if (entry.clip >= document.clips.size())
            continue;
        auto& containers = document.clips[entry.clip].containers;
        if (entry.container >= containers.size())
            continue;
        auto& tracks = containers[entry.container].subTracks;
        if (entry.track < tracks.size())
            tracks[entry.track].values = entry.values;
    }
}

/// Whether @p block mentions document texture @p texture anywhere — a
/// superset of what reads it, which is all that choosing what to re-derive
/// needs.
bool BlockMentions(const wem::native::MdxMaterial& block, u32 texture) {
    for (const wem::native::MdxLayer& layer : block.layers) {
        if (layer.textureId == texture)
            return true;
        for (const wem::native::MdxSubTexture& sub : layer.subTextures)
            if (sub.textureId == texture)
                return true;
    }
    return false;
}

struct MaterialRef {
    u32 model = 0;
    wem::ProfileId profile = wem::ProfileId::Generic;
    u32 material = 0;
};

/// Every Warcraft III material whose block mentions one of @p textures.
std::vector<MaterialRef> MaterialsNaming(const wem::Document& document,
                                         const std::vector<u32>& textures) {
    std::vector<MaterialRef> found;
    for (u32 m = 0; m < document.models.size(); ++m) {
        for (const wem::ProfileMaterialSet& set : document.models[m].profileSets) {
            if (!IsMaterialProfile(set.profile))
                continue;
            for (u32 i = 0; i < set.materials.size(); ++i) {
                const auto* block = std::get_if<wem::native::MdxMaterial>(&set.materials[i].Native());
                if (!block)
                    continue;
                for (const u32 texture : textures) {
                    if (BlockMentions(*block, texture)) {
                        found.push_back({m, set.profile, i});
                        break;
                    }
                }
            }
        }
    }
    return found;
}

/// @p material's common view re-derived from its own block, unchanged: what a
/// texture edit does to every material that samples the texture (§6.3).
void Rederive(wem::Document& document, const MaterialRef& ref) {
    wem::ProfileMaterialSet* set = document.models[ref.model].setFor(ref.profile);
    if (!set || ref.material >= set->materials.size())
        return;
    const auto* block = std::get_if<wem::native::MdxMaterial>(&set->materials[ref.material].Native());
    if (!block)
        return;
    const wem::native::MdxMaterial copy = *block;
    Derive(document, ref.model, ref.profile, ref.material, copy);
}

const wem::Material* MaterialAt(const wem::Document& document, const MaterialRef& ref) {
    if (ref.model >= document.models.size())
        return nullptr;
    const wem::ProfileMaterialSet* set = document.models[ref.model].setFor(ref.profile);
    return set && ref.material < set->materials.size() ? &set->materials[ref.material] : nullptr;
}

wem::Material* MaterialAt(wem::Document& document, u32 model, wem::ProfileId profile, u32 material) {
    if (model >= document.models.size())
        return nullptr;
    wem::ProfileMaterialSet* set = document.models[model].setFor(profile);
    return set && material < set->materials.size() ? &set->materials[material] : nullptr;
}

} // namespace

bool IsMaterialProfile(wem::ProfileId profile) {
    return profile == wem::ProfileId::Wc3Classic || profile == wem::ProfileId::Wc3Reforged;
}

// ---- Names --------------------------------------------------------------------

NameProblem CheckMaterialName(const wem::Model& model, u32 slot, const std::string& name) {
    if (name.empty())
        return NameProblem::Empty;
    for (u32 i = 0; i < model.materialSlots.size(); ++i)
        if (i != slot && model.materialSlots[i] == name)
            return NameProblem::Taken;
    return NameProblem::None;
}

std::string NewMaterialName(const wem::Model& model) {
    for (u32 n = 1;; ++n) {
        const std::string name = "Material " + std::to_string(n);
        if (model.slotIndex(name) == kInvalidIndex)
            return name;
    }
}

std::string CopyMaterialName(const wem::Model& model, const std::string& name) {
    std::string candidate = name + " copy";
    for (u32 n = 2; model.slotIndex(candidate) != kInvalidIndex; ++n)
        candidate = name + " copy " + std::to_string(n);
    return candidate;
}

// ---- Who uses what --------------------------------------------------------------

MaterialUsers UsersOfSlot(const wem::Model& model, u32 slot) {
    MaterialUsers users;
    for (u32 m = 0; m < model.meshes.size(); ++m)
        for (u32 s = 0; s < model.meshes[m].sections.size(); ++s)
            if (model.meshes[m].sections[s].materialSlot == slot)
                users.sections.push_back({m, s});
    for (u32 n = 0; n < model.nodes.size(); ++n)
        if (NamesSlot(model.nodes.nodes[n].payload, slot))
            users.nodes.push_back(n);
    for (const wem::AnimChannel& channel : model.animChannels.channels)
        if (wem::IsMaterialTarget(channel.target.kind) && channel.target.material.slot == slot)
            ++users.channels;
    return users;
}

bool SlotBound(const wem::Model& model, u32 slot, wem::ProfileId profile) {
    const wem::ProfileMaterialSet* set = model.setFor(profile);
    if (!set || slot >= set->slotBindings.size() || set->slotBindings[slot].byLook.empty())
        return false;
    for (const u32 material : set->slotBindings[slot].byLook)
        if (material == kInvalidIndex)
            return false;
    return true;
}

std::vector<u32> ReplacementSlots(const wem::Model& model, u32 slot) {
    std::vector<u32> slots;
    for (u32 candidate = 0; candidate < model.materialSlots.size(); ++candidate)
        if (candidate != slot && wem::SlotCanReplace(model, slot, candidate))
            slots.push_back(candidate);
    return slots;
}

bool SectionCanUse(const wem::Model& model, const wem::MeshSection& section, u32 slot,
                   wem::ProfileId* missing) {
    // No material at all is always takeable: there is no binding to be missing
    // in any profile, which is what the coverage rule asks about (§4.6).
    return (slot == wem::kInvalidIndex || slot < model.materialSlots.size()) &&
           wem::SlotCoversSection(model, section, slot, missing);
}

std::vector<u32> UnusedSlots(const wem::Model& model) {
    std::vector<u32> unused;
    for (u32 slot = 0; slot < model.materialSlots.size(); ++slot)
        if (UsersOfSlot(model, slot).count() == 0)
            unused.push_back(slot);
    return unused;
}

std::vector<u32> UnusedTextures(const wem::Document& document) {
    std::vector<u32> unused;
    for (u32 texture = 0; texture < document.textures.size(); ++texture)
        if (wem::CountTextureReferencers(document, texture).total() == 0)
            unused.push_back(texture);
    return unused;
}

u32 ColourMapOf(const wem::Material& material) {
    if (const auto* block = std::get_if<wem::native::MdxMaterial>(&material.Native())) {
        if (block->layers.empty())
            return kInvalidIndex;
        const wem::native::MdxLayer& layer = block->layers.front();
        return layer.subTextures.empty() ? layer.textureId : layer.subTextures.front().textureId;
    }
    const wem::TextureInput* input = material.Common().inputAt(0);
    return input ? input->texture : kInvalidIndex;
}

u32 FindTexture(const wem::Document& document, const wem::TextureRef& texture) {
    const std::string wanted = NormalisedPath(texture.path);
    for (u32 i = 0; i < document.textures.size(); ++i) {
        const wem::TextureRef& entry = document.textures[i];
        if (entry.replaceableId == texture.replaceableId && NormalisedPath(entry.path) == wanted)
            return i;
    }
    return kInvalidIndex;
}

// ---- The forms' arithmetic -----------------------------------------------------------

u32 ColourMapOfLayer(const wem::native::MdxLayer& layer) {
    return layer.subTextures.empty() ? layer.textureId : layer.subTextures.front().textureId;
}

void SetColourMap(wem::native::MdxLayer& layer, u32 texture) {
    if (layer.subTextures.empty())
        layer.textureId = texture;
    else
        layer.subTextures.front().textureId = texture;
}

u32 MapOfLayer(const wem::native::MdxLayer& layer, u32 map) {
    if (map == 0)
        return ColourMapOfLayer(layer);
    return map < layer.subTextures.size() ? layer.subTextures[map].textureId : kInvalidIndex;
}

bool SetMapOfLayer(wem::native::MdxLayer& layer, u32 map, u32 texture) {
    if (map != 0 && map >= layer.subTextures.size())
        return false;
    if (map == 0)
        SetColourMap(layer, texture);
    else
        layer.subTextures[map].textureId = texture;
    return true;
}

namespace {

/// old -> new for a new layer at @p at: everything from @p at down shifts one.
std::vector<u32> InsertedAt(usize layers, u32 at) {
    std::vector<u32> remap(layers);
    for (u32 i = 0; i < layers; ++i)
        remap[i] = i < at ? i : i + 1;
    return remap;
}

} // namespace

LayerEdit AddLayer(const wem::native::MdxMaterial& block, u32 after) {
    LayerEdit edit;
    if (after >= block.layers.size())
        return edit;
    const wem::native::MdxLayer& source = block.layers[after];
    wem::native::MdxLayer layer;
    // A fresh layer over the same map: a blend over the stack, fully opaque,
    // lit and fogged like the header says, keying nothing.
    layer.filterMode = wem::native::MdxFilterMode::Blend;
    layer.alpha = 1.0f;
    layer.emissiveGain = 1.0f;
    layer.fresnelColor = Vector3f{1.0f, 1.0f, 1.0f};
    layer.textureAnimationId = 0xFFFFFFFFu;
    layer.shaderType = source.shaderType;
    layer.isHd = source.isHd;
    layer.textureId = source.textureId;
    // The shape the selected layer has: a map in `textureId` or in the first
    // sub-texture, or an HD layer's six slots.
    layer.subTextures = source.subTextures;
    edit.block = block;
    edit.block.layers.insert(edit.block.layers.begin() + after + 1, layer);
    edit.remap = InsertedAt(block.layers.size(), after + 1);
    edit.ok = true;
    return edit;
}

LayerEdit DuplicateLayer(const wem::native::MdxMaterial& block, u32 layer) {
    LayerEdit edit;
    if (layer >= block.layers.size())
        return edit;
    wem::native::MdxLayer copy = block.layers[layer];
    // Its UV animation is the original's feature, which stays on the original.
    copy.textureAnimationId = 0xFFFFFFFFu;
    edit.block = block;
    edit.block.layers.insert(edit.block.layers.begin() + layer + 1, copy);
    edit.remap = InsertedAt(block.layers.size(), layer + 1);
    edit.ok = true;
    return edit;
}

LayerEdit RemoveLayer(const wem::native::MdxMaterial& block, u32 layer) {
    LayerEdit edit;
    if (layer >= block.layers.size() || block.layers.size() <= 1)
        return edit;
    edit.block = block;
    edit.block.layers.erase(edit.block.layers.begin() + layer);
    edit.remap.resize(block.layers.size());
    for (u32 i = 0; i < block.layers.size(); ++i)
        edit.remap[i] = i < layer ? i : (i == layer ? kInvalidIndex : i - 1);
    edit.ok = true;
    return edit;
}

LayerEdit MoveLayer(const wem::native::MdxMaterial& block, u32 layer, bool up) {
    LayerEdit edit;
    if (layer >= block.layers.size())
        return edit;
    const u32 other = up ? layer - 1 : layer + 1;
    if ((up && layer == 0) || other >= block.layers.size())
        return edit;
    edit.block = block;
    std::swap(edit.block.layers[layer], edit.block.layers[other]);
    edit.remap.resize(block.layers.size());
    std::iota(edit.remap.begin(), edit.remap.end(), 0u);
    std::swap(edit.remap[layer], edit.remap[other]);
    edit.ok = true;
    return edit;
}

std::vector<LayerAnimation> AnimationOfSlot(const wem::Document& document, u32 model,
                                            wem::ProfileId profile, u32 slot) {
    std::vector<LayerAnimation> layers;
    if (model >= document.models.size())
        return layers;
    const wem::Model& target = document.models[model];
    const wem::Material* material = wem::Resolve(target, slot, profile);
    if (!material)
        return layers;
    layers.resize(material->Common().ordinalCount());
    const auto clipsKeying = [&](u32 channel) {
        u32 clips = 0;
        for (const wem::Clip& clip : document.clips) {
            if (clip.model != model)
                continue;
            bool keyed = false;
            for (const wem::SubTrackContainer& container : clip.containers)
                for (const wem::SubTrack& track : container.subTracks)
                    keyed |= track.channel == channel;
            clips += keyed ? 1 : 0;
        }
        return clips;
    };
    for (const wem::AnimChannel& channel : target.animChannels.channels) {
        const wem::TrackTarget& t = channel.target;
        if (!wem::IsMaterialTarget(t.kind) || t.material.profile != profile ||
            t.material.slot != slot || t.material.look != 0)
            continue;
        u32 ordinal = t.sub;
        const wem::MaterialFeature* feature = nullptr;
        if (t.kind == wem::TrackTarget::Kind::MaterialFeature) {
            for (const wem::MaterialFeature& candidate : material->Common().features)
                if (candidate.id == t.sub)
                    feature = &candidate;
            if (!feature)
                continue;
            ordinal = feature->layer;
        }
        if (ordinal >= layers.size())
            continue;
        LayerAnimation& layer = layers[ordinal];
        const u32 clips = clipsKeying(channel.id);
        if (!feature) {
            if (t.channel == wem::Channel::Alpha)
                layer.alpha = std::max(layer.alpha, clips);
            else if (wem::LayerTextureSlot(t.channel) != kInvalidIndex)
                layer.flipbook = std::max(layer.flipbook, clips);
            else if (t.channel == wem::Channel::Emissive)
                layer.emissive = std::max(layer.emissive, clips);
        } else if (feature->kind() == wem::FeatureKind::UvAnimation) {
            layer.uv = std::max(layer.uv, clips);
        } else if (feature->kind() == wem::FeatureKind::Fresnel) {
            if (t.channel == wem::Channel::Color)
                layer.fresnelColour = std::max(layer.fresnelColour, clips);
            else if (t.channel == wem::Channel::Alpha)
                layer.fresnelOpacity = std::max(layer.fresnelOpacity, clips);
            else if (t.channel == wem::Channel::Weight)
                layer.fresnelTeam = std::max(layer.fresnelTeam, clips);
        }
    }
    return layers;
}

u32 WidestUvSetCount(const wem::Model& model) {
    u32 widest = 1;
    for (const wem::Mesh& mesh : model.meshes) {
        u32 sets = 0;
        while (sets < 8 && (mesh.attributes.has(wem::geom::names::uv(sets), wem::geom::Domain::Halfedge) ||
                            mesh.attributes.has(wem::geom::names::uv(sets), wem::geom::Domain::Vertex)))
            ++sets;
        widest = std::max(widest, sets);
    }
    return widest;
}

bool ApplyMaterialBlock(wem::Document& document, u32 model, wem::ProfileId profile, u32 material,
                        const wem::native::MdxMaterial& block, const std::vector<u32>& layerRemap,
                        std::string* why) {
    return Derive(document, model, profile, material, block, layerRemap, why);
}

// ---- Materials ----------------------------------------------------------------

MaterialAddEdit AddMaterial(wem::Document& document, u32 model, u32 colourMap) {
    MaterialAddEdit edit;
    if (model >= document.models.size() || colourMap >= document.textures.size())
        return edit;
    const usize texturesBefore = document.textures.size();
    {
        wem::Model& target = document.models[model];
        edit.slot = static_cast<u32>(target.materialSlots.size());
        edit.name = NewMaterialName(target);
        // The slot first, so every set's binding has a column to land in.
        target.materialSlots.push_back(edit.name);
        for (wem::ProfileMaterialSet& set : target.profileSets)
            set.resizeBindings(target.materialSlots.size());
    }
    const wem::MdxConverter converter;
    for (usize s = 0; s < document.models[model].profileSets.size(); ++s) {
        const wem::ProfileId profile = document.models[model].profileSets[s].profile;
        if (!IsMaterialProfile(profile))
            continue;
        const u32 version = BlockVersion(document.models[model].profileSets[s]);
        // Interns the neutrals into `document.textures`, so the set is looked
        // up again rather than held across the call.
        const wem::MaterialBlockDraft draft =
            converter.defaultMaterialBlock(document, profile, colourMap, version);
        wem::ProfileMaterialSet& set = document.models[model].profileSets[s];
        const u32 index = AppendMaterial(set, edit.slot, edit.name, draft.block);
        Derive(document, model, profile, index, draft.block);
        edit.materials.push_back({profile, document.models[model].profileSets[s].materials[index]});
    }
    edit.textures.assign(document.textures.begin() + static_cast<std::ptrdiff_t>(texturesBefore),
                         document.textures.end());
    return edit;
}

MaterialAddEdit CopyMaterial(wem::Document& document, u32 model, u32 slot) {
    MaterialAddEdit edit;
    if (model >= document.models.size() || slot >= document.models[model].materialSlots.size())
        return edit;
    wem::Model& target = document.models[model];
    edit.slot = static_cast<u32>(target.materialSlots.size());
    edit.name = CopyMaterialName(target, target.materialSlots[slot]);
    target.materialSlots.push_back(edit.name);

    // The copy's coverage is the source's, exactly: a set that does not bind the
    // source does not bind the copy.
    for (wem::ProfileMaterialSet& set : target.profileSets) {
        set.resizeBindings(target.materialSlots.size());
        const u32 source = BoundMaterial(set, slot);
        if (source >= set.materials.size())
            continue;
        wem::Material copy = set.materials[source];
        copy.name = edit.name;
        const u32 index = static_cast<u32>(set.materials.size());
        set.materials.push_back(copy);
        BindAt(set, edit.slot, index);
        edit.materials.push_back({set.profile, std::move(copy)});
    }

    // The copy animates as the source does. `add` appends the id it is given,
    // so the ids are minted here, past every id the table has ever declared
    // (an invalidated channel keeps its declaration, so its id stays taken).
    std::vector<std::pair<u32, u32>> ids;
    u32 next = target.animChannels.nextFreeId();
    const usize declared = target.animChannels.channels.size();
    for (usize i = 0; i < declared; ++i) {
        const wem::AnimChannel& channel = target.animChannels.channels[i];
        if (!wem::IsMaterialTarget(channel.target.kind) || channel.target.material.slot != slot)
            continue;
        wem::AnimChannel copy = channel;
        copy.id = next++;
        copy.target.material.slot = edit.slot;
        ids.push_back({channel.id, copy.id});
        edit.channels.push_back(copy);
    }
    for (const wem::AnimChannel& channel : edit.channels)
        target.animChannels.add(channel);

    for (u32 c = 0; c < document.clips.size(); ++c) {
        wem::Clip& clip = document.clips[c];
        if (clip.model != model)
            continue;
        for (u32 k = 0; k < clip.containers.size(); ++k) {
            auto& tracks = clip.containers[k].subTracks;
            const usize present = tracks.size();
            for (usize t = 0; t < present; ++t) {
                const auto joined = std::find_if(ids.begin(), ids.end(), [&](const auto& pair) {
                    return pair.first == tracks[t].channel;
                });
                if (joined == ids.end())
                    continue;
                wem::SubTrack copy = tracks[t];
                copy.channel = joined->second;
                tracks.push_back(copy);
                edit.tracks.push_back({c, k, std::move(copy)});
            }
        }
    }
    return edit;
}

MaterialRenameEdit RenameMaterial(wem::Document& document, u32 model, u32 slot,
                                  const std::string& name) {
    MaterialRenameEdit edit;
    if (model >= document.models.size())
        return edit;
    wem::Model& target = document.models[model];
    if (slot >= target.materialSlots.size() || target.materialSlots[slot] == name ||
        CheckMaterialName(target, slot, name) != NameProblem::None)
        return edit;
    edit.slot = slot;
    edit.before = target.materialSlots[slot];
    edit.after = name;
    ApplyName(target, slot, name);
    return edit;
}

MaterialBindEdit AddMaterialToProfile(wem::Document& document, u32 model, u32 slot,
                                      wem::ProfileId profile) {
    MaterialBindEdit edit;
    if (model >= document.models.size() || !IsMaterialProfile(profile))
        return edit;
    const wem::Model& source = document.models[model];
    const wem::ProfileMaterialSet* set = source.setFor(profile);
    if (!set || slot >= source.materialSlots.size() || SlotBound(source, slot, profile))
        return edit;

    // Over the colour map of the set that does bind the slot.
    u32 colourMap = kInvalidIndex;
    for (const wem::ProfileMaterialSet& other : source.profileSets) {
        const u32 bound = BoundMaterial(other, slot);
        if (other.profile == profile || bound >= other.materials.size())
            continue;
        colourMap = ColourMapOf(other.materials[bound]);
        if (colourMap < document.textures.size())
            break;
    }
    if (colourMap >= document.textures.size())
        return edit;

    const usize texturesBefore = document.textures.size();
    const u32 version = BlockVersion(*set);
    const wem::MdxConverter converter;
    const wem::MaterialBlockDraft draft =
        converter.defaultMaterialBlock(document, profile, colourMap, version);
    wem::ProfileMaterialSet& target = *document.models[model].setFor(profile);
    const u32 index =
        AppendMaterial(target, slot, document.models[model].materialSlots[slot], draft.block);
    Derive(document, model, profile, index, draft.block);
    edit.slot = slot;
    edit.profile = profile;
    edit.material = document.models[model].setFor(profile)->materials[index];
    edit.textures.assign(document.textures.begin() + static_cast<std::ptrdiff_t>(texturesBefore),
                         document.textures.end());
    return edit;
}

MaterialRemoveEdit RemoveMaterialSlots(wem::Document& document, u32 model, std::vector<u32> slots,
                                       u32 replacement, std::string* why) {
    MaterialRemoveEdit edit;
    if (model >= document.models.size())
        return edit;
    wem::Model& target = document.models[model];
    const u32 count = static_cast<u32>(target.materialSlots.size());
    std::sort(slots.begin(), slots.end());
    slots.erase(std::unique(slots.begin(), slots.end()), slots.end());
    slots.erase(std::remove_if(slots.begin(), slots.end(), [&](u32 s) { return s >= count; }),
                slots.end());
    if (slots.empty())
        return edit;

    edit.before = CaptureAxis(target);
    std::vector<u32> remap(count);
    std::iota(remap.begin(), remap.end(), 0u);
    u32 current = replacement;
    // Highest first, so no removal renumbers a slot still to be removed.
    for (auto it = slots.rbegin(); it != slots.rend(); ++it) {
        const wem::RemovalResult result = wem::RemoveSlot(target, *it, current);
        if (!result.removed) {
            RestoreAxis(target, edit.before);
            if (why)
                *why = FirstError(result.diagnostics);
            return {};
        }
        edit.invalidatedChannels += result.invalidated;
        for (u32& index : remap)
            if (index != kInvalidIndex)
                index = result.remap[index];
        if (current != kInvalidIndex && current < result.remap.size())
            current = result.remap[current];
    }
    edit.removed = std::move(slots);
    edit.remap = std::move(remap);
    edit.after = CaptureAxis(target);
    return edit;
}

SectionMaterialEdit SetSectionMaterials(wem::Document& document, u32 model,
                                        const std::vector<SectionRef>& sections, u32 slot) {
    SectionMaterialEdit edit;
    if (model >= document.models.size())
        return edit;
    wem::Model& target = document.models[model];
    for (const SectionRef& ref : sections) {
        if (ref.mesh >= target.meshes.size() || ref.section >= target.meshes[ref.mesh].sections.size())
            return {};
        const wem::MeshSection& section = target.meshes[ref.mesh].sections[ref.section];
        // The coverage rule, enforced where it can be explained (§4.6).
        if (!SectionCanUse(target, section, slot))
            return {};
        if (section.materialSlot != slot)
            edit.changes.push_back({ref, section.materialSlot, slot});
    }
    for (const SectionMaterialEdit::Change& change : edit.changes)
        target.meshes[change.section.mesh].sections[change.section.section].materialSlot = slot;
    return edit;
}

MaterialCapture CaptureMaterial(const wem::Document& document, u32 model, wem::ProfileId profile,
                                u32 material) {
    MaterialCapture capture;
    if (model >= document.models.size())
        return capture;
    const wem::ProfileMaterialSet* set = document.models[model].setFor(profile);
    if (!set || material >= set->materials.size())
        return capture;
    capture.profile = profile;
    capture.material = material;
    capture.value = set->materials[material];
    capture.targets = ChannelTargets(document.models[model]);
    return capture;
}

MaterialValueEdit MakeMaterialValueEdit(const wem::Document& document, u32 model,
                                        MaterialCapture before) {
    MaterialValueEdit edit;
    const MaterialCapture after = CaptureMaterial(document, model, before.profile, before.material);
    if (after.material == kInvalidIndex || before.material == kInvalidIndex)
        return edit;
    if (wem::SameReflected(before.value, after.value) &&
        wem::SameReflected(before.targets, after.targets))
        return edit;
    edit.profile = before.profile;
    edit.material = before.material;
    edit.before = std::move(before.value);
    edit.after = after.value;
    edit.targetsBefore = std::move(before.targets);
    edit.targetsAfter = after.targets;
    return edit;
}

MaterialValueEdit SetMaterialBlock(wem::Document& document, u32 model, wem::ProfileId profile,
                                   u32 material, const wem::native::MdxMaterial& block,
                                   const std::vector<u32>& layerRemap, std::string* why) {
    MaterialCapture before = CaptureMaterial(document, model, profile, material);
    if (before.material == kInvalidIndex)
        return {};
    if (!Derive(document, model, profile, material, block, layerRemap, why))
        return {};
    return MakeMaterialValueEdit(document, model, std::move(before));
}

MaterialValueEdit SetSlotToStock(wem::Document& document, u32 model, wem::ProfileId profile,
                                 u32 material, u32 layer, u32 slot) {
    const wem::Material* target = MaterialAt(document, model, profile, material);
    if (!target)
        return {};
    const auto* block = std::get_if<wem::native::MdxMaterial>(&target->Native());
    if (!block || layer >= block->layers.size() || slot >= block->layers[layer].subTextures.size())
        return {};
    wem::native::MdxMaterial edited = *block;
    MaterialCapture before = CaptureMaterial(document, model, profile, material);
    const usize texturesBefore = document.textures.size();
    const wem::MdxConverter converter;
    const u32 stock =
        converter.internStockTexture(document, static_cast<::whiteout::mdx::Layer::SlotType>(slot));
    if (stock == kInvalidIndex)
        return {};
    edited.layers[layer].subTextures[slot].textureId = stock;
    std::vector<wem::TextureRef> interned(document.textures.begin() +
                                              static_cast<std::ptrdiff_t>(texturesBefore),
                                          document.textures.end());
    if (!Derive(document, model, profile, material, edited)) {
        document.textures.resize(texturesBefore);
        return {};
    }
    MaterialValueEdit edit = MakeMaterialValueEdit(document, model, std::move(before));
    if (edit.empty() && !interned.empty()) {
        // The slot already named the neutral: nothing for the entry to hold.
        document.textures.resize(texturesBefore);
        return {};
    }
    edit.textures = std::move(interned);
    return edit;
}

bool ShadesAsHd(wem::native::MdxShaderType shader) {
    return shader == wem::native::MdxShaderType::HD || shader == wem::native::MdxShaderType::Crystal;
}

bool ShaderAllowed(const wem::native::MdxMaterial& block, wem::ProfileId profile,
                   wem::native::MdxShaderType shader) {
    using Shader = wem::native::MdxShaderType;
    if (profile != wem::ProfileId::Wc3Reforged)
        return shader == Shader::SD;
    if (shader != Shader::SD && shader != Shader::SDOnHD && !ShadesAsHd(shader))
        return false;
    return !(block.sourceVersion < 1100 && ShadesAsHd(shader) && block.layers.size() > 1);
}

namespace {

/// What says a stack's shader below v1100, where the layers name none — the
/// strings `IsHdLayer` and `IsSdOnHdLayer` read back.
const char* MaterialShaderName(wem::native::MdxShaderType shader) {
    switch (shader) {
    case wem::native::MdxShaderType::HD:
        return "Shader_HD_DefaultUnit";
    case wem::native::MdxShaderType::Crystal:
        return "Shader_HD_Crystal";
    case wem::native::MdxShaderType::SDOnHD:
        return "Shader_SD_FixedFunction";
    default:
        return "";
    }
}

} // namespace

MaterialValueEdit AddTextureAnimation(wem::Document& document, u32 model, wem::ProfileId profile, u32 slot,
                                      u32 ordinal) {
    if (model >= document.models.size())
        return {};
    const wem::ProfileMaterialSet* set = document.models[model].setFor(profile);
    const wem::Material* resolved = wem::Resolve(document.models[model], slot, profile);
    if (!set || !resolved)
        return {};
    const u32 material = static_cast<u32>(resolved - set->materials.data());
    // A material a derive made has no block, and its common view is the truth.
    const auto* block = std::get_if<wem::native::MdxMaterial>(&resolved->Native());
    if (ordinal >= (block ? static_cast<u32>(block->layers.size()) : resolved->Common().ordinalCount()))
        return {};
    for (const wem::MaterialFeature& feature : resolved->Common().features)
        if (feature.kind() == wem::FeatureKind::UvAnimation && feature.layer == ordinal)
            return {};
    MaterialCapture before = CaptureMaterial(document, model, profile, material);
    // `InitCommon`, as `FeatureIdFor` makes it on import: the native block says
    // nothing about UV motion, so it does not go stale.
    wem::CommonMaterial& common = MaterialAt(document, model, profile, material)->InitCommon();
    wem::MaterialFeature feature;
    feature.id = wem::NextFeatureId(common.features);
    // Never an id a channel still names, whose feature is gone: the channel
    // would join the new one (`setMaterialBlock`'s rule).
    for (const wem::AnimChannel& channel : document.models[model].animChannels.channels)
        if (channel.target.kind == wem::TrackTarget::Kind::MaterialFeature &&
            channel.target.material.profile == profile && channel.target.material.slot == slot)
            feature.id = std::max(feature.id, channel.target.sub + 1);
    feature.layer = ordinal;
    feature.payload = wem::UvAnimationFeature{};
    common.features.push_back(feature);
    return MakeMaterialValueEdit(document, model, std::move(before));
}

MaterialValueEdit SetLayerShader(wem::Document& document, u32 model, wem::ProfileId profile,
                                 u32 material, u32 layer, wem::native::MdxShaderType shader) {
    const wem::Material* target = MaterialAt(document, model, profile, material);
    if (!target)
        return {};
    const auto* block = std::get_if<wem::native::MdxMaterial>(&target->Native());
    if (!block || layer >= block->layers.size() || !ShaderAllowed(*block, profile, shader))
        return {};
    wem::native::MdxMaterial edited = *block;
    MaterialCapture before = CaptureMaterial(document, model, profile, material);
    const usize texturesBefore = document.textures.size();
    const wem::MdxConverter converter;
    const bool toHd = ShadesAsHd(shader);

    // Where the renderer reads each shape: an HD layer's six slots by position,
    // an SD layer's map in its first sub-texture (v900+) or its `textureId`.
    const auto reshape = [&](wem::native::MdxLayer& each) {
        const bool wasHd = each.isHd;
        each.shaderType = shader;
        each.isHd = toHd;
        if (wasHd == toHd)
            return true;
        const u32 colour = ColourMapOfLayer(each);
        each.subTextures.clear();
        each.textureId = 0;
        if (!toHd) {
            if (edited.sourceVersion >= 900)
                each.subTextures.push_back({colour, wem::native::MdxSlotType::DiffuseMap});
            else
                each.textureId = colour;
            return true;
        }
        for (u32 s = 0; s < 6; ++s) {
            wem::native::MdxSubTexture sub{colour, static_cast<wem::native::MdxSlotType>(s)};
            if (s != 0) {
                sub.textureId = converter.internStockTexture(
                    document, static_cast<::whiteout::mdx::Layer::SlotType>(s));
                if (sub.textureId == kInvalidIndex)
                    return false;
            }
            each.subTextures.push_back(sub);
        }
        return true;
    };
    bool ok = true;
    if (edited.sourceVersion < 1100) {
        edited.shader = MaterialShaderName(shader);
        for (wem::native::MdxLayer& each : edited.layers)
            ok = ok && reshape(each);
    } else {
        ok = reshape(edited.layers[layer]);
    }

    std::vector<wem::TextureRef> interned(document.textures.begin() +
                                              static_cast<std::ptrdiff_t>(texturesBefore),
                                          document.textures.end());
    if (!ok || !Derive(document, model, profile, material, edited)) {
        document.textures.resize(texturesBefore);
        return {};
    }
    MaterialValueEdit edit = MakeMaterialValueEdit(document, model, std::move(before));
    if (edit.empty()) {
        document.textures.resize(texturesBefore);
        return {};
    }
    edit.textures = std::move(interned);
    return edit;
}

// ---- Textures -------------------------------------------------------------------

TextureAddEdit AddTexture(wem::Document& document, const wem::TextureRef& texture) {
    TextureAddEdit edit;
    if (FindTexture(document, texture) != kInvalidIndex)
        return edit;
    edit.texture = static_cast<u32>(document.textures.size());
    edit.value = texture;
    document.textures.push_back(texture);
    return edit;
}

TextureAddEdit CopyTexture(wem::Document& document, u32 texture) {
    TextureAddEdit edit;
    if (texture >= document.textures.size())
        return edit;
    edit.texture = static_cast<u32>(document.textures.size());
    edit.value = document.textures[texture];
    document.textures.push_back(edit.value);
    return edit;
}

TextureValueEdit SetTexture(wem::Document& document, u32 texture, const wem::TextureRef& value) {
    TextureValueEdit edit;
    if (texture >= document.textures.size() || wem::SameReflected(document.textures[texture], value))
        return edit;
    const std::vector<MaterialRef> naming = MaterialsNaming(document, {texture});
    edit.texture = texture;
    edit.before = document.textures[texture];
    edit.after = value;
    for (const MaterialRef& ref : naming)
        edit.materials.push_back({ref.model, ref.profile, ref.material, *MaterialAt(document, ref), {}});
    document.textures[texture] = value;
    // The wrap word is read into the common view through the texture table, so
    // every material that samples the entry is re-derived with it (§6.3).
    for (TextureValueEdit::Rederived& entry : edit.materials) {
        Rederive(document, {entry.model, entry.profile, entry.material});
        entry.after = *MaterialAt(document, {entry.model, entry.profile, entry.material});
    }
    // `MaterialsNaming` is a superset — a v900+ layer's zeroed `textureId`
    // "mentions" texture 0 — and a material its re-derive left alone has
    // nothing for the entry to put back.
    std::erase_if(edit.materials, [](const TextureValueEdit::Rederived& entry) {
        return wem::SameReflected(entry.before, entry.after);
    });
    return edit;
}

TextureRemoveEdit RemoveTextures(wem::Document& document, std::vector<u32> textures,
                                 u32 replacement, std::string* why) {
    TextureRemoveEdit edit;
    const u32 count = static_cast<u32>(document.textures.size());
    std::sort(textures.begin(), textures.end());
    textures.erase(std::unique(textures.begin(), textures.end()), textures.end());
    textures.erase(std::remove_if(textures.begin(), textures.end(), [&](u32 t) { return t >= count; }),
                   textures.end());
    if (textures.empty())
        return edit;

    edit.before = CaptureTextureAxis(document);
    const std::vector<MaterialRef> naming = MaterialsNaming(document, textures);
    std::vector<u32> remap(count);
    std::iota(remap.begin(), remap.end(), 0u);
    u32 current = replacement;
    for (auto it = textures.rbegin(); it != textures.rend(); ++it) {
        const wem::RemovalResult result = wem::RemoveTexture(document, *it, current);
        if (!result.removed) {
            RestoreTextureAxis(document, edit.before);
            if (why)
                *why = FirstError(result.diagnostics);
            return {};
        }
        for (u32& index : remap)
            if (index != kInvalidIndex)
                index = result.remap[index];
        if (current != kInvalidIndex && current < result.remap.size())
            current = result.remap[current];
    }
    // The replacement's wrap word is not the removed one's.
    for (const MaterialRef& ref : naming)
        Rederive(document, ref);
    edit.removed = std::move(textures);
    edit.remap = std::move(remap);
    edit.after = CaptureTextureAxis(document);
    return edit;
}

// ---- Stepping ---------------------------------------------------------------------

void Undo(wem::Document& document, const MaterialAddEdit& edit, u32 model) {
    if (model >= document.models.size())
        return;
    wem::Model& target = document.models[model];
    // Only the LAST slot can be dropped without renumbering anything, and the
    // journal undoes in order, so it is the last one; anything else is a
    // journal stepped out of order, and the safe answer is to leave it alone.
    if (edit.slot == wem::kInvalidIndex || edit.slot + 1 != target.materialSlots.size())
        return;
    for (auto it = edit.tracks.rbegin(); it != edit.tracks.rend(); ++it) {
        if (it->clip >= document.clips.size() ||
            it->container >= document.clips[it->clip].containers.size())
            continue;
        auto& tracks = document.clips[it->clip].containers[it->container].subTracks;
        if (!tracks.empty() && tracks.back().channel == it->track.channel)
            tracks.pop_back();
    }
    for (auto it = edit.channels.rbegin(); it != edit.channels.rend(); ++it) {
        auto& channels = target.animChannels.channels;
        if (!channels.empty() && channels.back().id == it->id)
            channels.pop_back();
    }
    for (auto it = edit.materials.rbegin(); it != edit.materials.rend(); ++it)
        if (wem::ProfileMaterialSet* set = target.setFor(it->profile); set && !set->materials.empty())
            set->materials.pop_back();
    target.materialSlots.pop_back();
    for (wem::ProfileMaterialSet& set : target.profileSets)
        set.resizeBindings(target.materialSlots.size());
    if (document.textures.size() >= edit.textures.size())
        document.textures.resize(document.textures.size() - edit.textures.size());
}

void Redo(wem::Document& document, const MaterialAddEdit& edit, u32 model) {
    if (model >= document.models.size())
        return;
    wem::Model& target = document.models[model];
    if (edit.slot != target.materialSlots.size())
        return;
    document.textures.insert(document.textures.end(), edit.textures.begin(), edit.textures.end());
    target.materialSlots.push_back(edit.name);
    for (wem::ProfileMaterialSet& set : target.profileSets)
        set.resizeBindings(target.materialSlots.size());
    for (const MaterialAddEdit::SetMaterial& entry : edit.materials) {
        wem::ProfileMaterialSet* set = target.setFor(entry.profile);
        if (!set)
            continue;
        const u32 index = static_cast<u32>(set->materials.size());
        set->materials.push_back(entry.material);
        BindAt(*set, edit.slot, index);
    }
    for (const wem::AnimChannel& channel : edit.channels)
        target.animChannels.add(channel);
    for (const MaterialAddEdit::Track& entry : edit.tracks)
        if (entry.clip < document.clips.size() &&
            entry.container < document.clips[entry.clip].containers.size())
            document.clips[entry.clip].containers[entry.container].subTracks.push_back(entry.track);
}

void Undo(wem::Document& document, const MaterialBindEdit& edit, u32 model) {
    if (model >= document.models.size())
        return;
    wem::ProfileMaterialSet* set = document.models[model].setFor(edit.profile);
    if (!set || edit.slot >= set->slotBindings.size() || set->materials.empty())
        return;
    BindAt(*set, edit.slot, kInvalidIndex);
    set->materials.pop_back();
    if (document.textures.size() >= edit.textures.size())
        document.textures.resize(document.textures.size() - edit.textures.size());
}

void Redo(wem::Document& document, const MaterialBindEdit& edit, u32 model) {
    if (model >= document.models.size())
        return;
    wem::ProfileMaterialSet* set = document.models[model].setFor(edit.profile);
    if (!set || edit.slot >= set->slotBindings.size())
        return;
    document.textures.insert(document.textures.end(), edit.textures.begin(), edit.textures.end());
    const u32 index = static_cast<u32>(set->materials.size());
    set->materials.push_back(edit.material);
    BindAt(*set, edit.slot, index);
}

void Undo(wem::Document& document, const MaterialRenameEdit& edit, u32 model) {
    if (model < document.models.size())
        ApplyName(document.models[model], edit.slot, edit.before);
}

void Redo(wem::Document& document, const MaterialRenameEdit& edit, u32 model) {
    if (model < document.models.size())
        ApplyName(document.models[model], edit.slot, edit.after);
}

void Undo(wem::Document& document, const MaterialValueEdit& edit, u32 model) {
    if (wem::Material* material = MaterialAt(document, model, edit.profile, edit.material)) {
        *material = edit.before;
        RestoreTargets(document.models[model], edit.targetsBefore);
    }
    if (document.textures.size() >= edit.textures.size())
        document.textures.resize(document.textures.size() - edit.textures.size());
}

void Redo(wem::Document& document, const MaterialValueEdit& edit, u32 model) {
    document.textures.insert(document.textures.end(), edit.textures.begin(), edit.textures.end());
    if (wem::Material* material = MaterialAt(document, model, edit.profile, edit.material)) {
        *material = edit.after;
        RestoreTargets(document.models[model], edit.targetsAfter);
    }
}

void Undo(wem::Document& document, const MaterialRemoveEdit& edit, u32 model) {
    if (model < document.models.size())
        RestoreAxis(document.models[model], edit.before);
}

void Redo(wem::Document& document, const MaterialRemoveEdit& edit, u32 model) {
    if (model < document.models.size())
        RestoreAxis(document.models[model], edit.after);
}

void Undo(wem::Document& document, const SectionMaterialEdit& edit, u32 model) {
    if (model >= document.models.size())
        return;
    for (const SectionMaterialEdit::Change& change : edit.changes) {
        auto& meshes = document.models[model].meshes;
        if (change.section.mesh < meshes.size() &&
            change.section.section < meshes[change.section.mesh].sections.size())
            meshes[change.section.mesh].sections[change.section.section].materialSlot = change.before;
    }
}

void Redo(wem::Document& document, const SectionMaterialEdit& edit, u32 model) {
    if (model >= document.models.size())
        return;
    for (const SectionMaterialEdit::Change& change : edit.changes) {
        auto& meshes = document.models[model].meshes;
        if (change.section.mesh < meshes.size() &&
            change.section.section < meshes[change.section.mesh].sections.size())
            meshes[change.section.mesh].sections[change.section.section].materialSlot = change.after;
    }
}

void Undo(wem::Document& document, const TextureAddEdit& edit, u32) {
    if (edit.texture != wem::kInvalidIndex && edit.texture + 1 == document.textures.size())
        document.textures.pop_back();
}

void Redo(wem::Document& document, const TextureAddEdit& edit, u32) {
    if (edit.texture != wem::kInvalidIndex && edit.texture == document.textures.size())
        document.textures.push_back(edit.value);
}

void Undo(wem::Document& document, const TextureValueEdit& edit, u32) {
    if (edit.texture < document.textures.size())
        document.textures[edit.texture] = edit.before;
    for (const TextureValueEdit::Rederived& entry : edit.materials)
        if (wem::Material* material = MaterialAt(document, entry.model, entry.profile, entry.material))
            *material = entry.before;
}

void Redo(wem::Document& document, const TextureValueEdit& edit, u32) {
    if (edit.texture < document.textures.size())
        document.textures[edit.texture] = edit.after;
    for (const TextureValueEdit::Rederived& entry : edit.materials)
        if (wem::Material* material = MaterialAt(document, entry.model, entry.profile, entry.material))
            *material = entry.after;
}

void Undo(wem::Document& document, const TextureRemoveEdit& edit, u32) {
    RestoreTextureAxis(document, edit.before);
}

void Redo(wem::Document& document, const TextureRemoveEdit& edit, u32) {
    RestoreTextureAxis(document, edit.after);
}

} // namespace whiteout::flakes::edit
