#include "edit/material_edits.h"
#include "edit/material_game.h"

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

// ---- A copy's keys ------------------------------------------------------------

/// Every sub-track of @p model's clips that joins a channel @p ids has first,
/// duplicated to join its second: appended to its own container, and to @p made.
void CopyTracks(wem::Document& document, u32 model, const std::vector<std::pair<u32, u32>>& ids,
                std::vector<MaterialAddEdit::Track>& made) {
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
                made.push_back({c, k, std::move(copy)});
            }
        }
    }
}

/// The channels and sub-tracks an entry appended, taken off again last first.
void PopKeys(wem::Document& document, wem::Model& model, const std::vector<wem::AnimChannel>& channels,
             const std::vector<MaterialAddEdit::Track>& tracks) {
    for (auto it = tracks.rbegin(); it != tracks.rend(); ++it) {
        if (it->clip >= document.clips.size() || it->container >= document.clips[it->clip].containers.size())
            continue;
        auto& held = document.clips[it->clip].containers[it->container].subTracks;
        if (!held.empty() && held.back().channel == it->track.channel)
            held.pop_back();
    }
    for (auto it = channels.rbegin(); it != channels.rend(); ++it) {
        auto& held = model.animChannels.channels;
        if (!held.empty() && held.back().id == it->id)
            held.pop_back();
    }
}

void PushKeys(wem::Document& document, wem::Model& model, const std::vector<wem::AnimChannel>& channels,
              const std::vector<MaterialAddEdit::Track>& tracks) {
    for (const wem::AnimChannel& channel : channels)
        model.animChannels.add(channel);
    for (const MaterialAddEdit::Track& entry : tracks)
        if (entry.clip < document.clips.size() && entry.container < document.clips[entry.clip].containers.size())
            document.clips[entry.clip].containers[entry.container].subTracks.push_back(entry.track);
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
    state.soft = model.physics.soft;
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
    model.physics.soft = state.soft;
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

/// Every material of an edited game whose block mentions one of @p textures.
std::vector<MaterialRef> MaterialsNaming(const wem::Document& document,
                                         const std::vector<u32>& textures) {
    std::vector<MaterialRef> found;
    for (u32 m = 0; m < document.models.size(); ++m) {
        for (const wem::ProfileMaterialSet& set : document.models[m].profileSets) {
            const MaterialGame* game = MaterialGameOf(set.profile);
            if (!game)
                continue;
            for (u32 i = 0; i < set.materials.size(); ++i) {
                for (const u32 texture : textures) {
                    if (game->names(document, set.materials[i], texture)) {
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

// ---- Warcraft III's arm of `MaterialGame` -------------------------------------

u32 AppendWc3(wem::Document& document, u32 model, wem::ProfileId profile, u32 slot, const std::string& name,
              u32 colourMap, MaterialUse) {
    if (model >= document.models.size() || !document.models[model].setFor(profile))
        return kInvalidIndex;
    const u32 version = BlockVersion(*document.models[model].setFor(profile));
    // Interns the neutrals into `document.textures`, so the set is looked up
    // again rather than held across the call.
    const wem::MaterialBlockDraft draft =
        wem::MdxConverter{}.defaultMaterialBlock(document, profile, colourMap, version);
    const u32 index = AppendMaterial(*document.models[model].setFor(profile), slot, name, draft.block);
    Derive(document, model, profile, index, draft.block);
    return index;
}

bool NamesWc3(const wem::Document&, const wem::Material& material, u32 texture) {
    const auto* block = std::get_if<wem::native::MdxMaterial>(&material.Native());
    return block && BlockMentions(*block, texture);
}

/// The wrap word is read into the common view through the texture table, so
/// the block is re-derived as it stands (§6.3).
void RetexturedWc3(wem::Document& document, u32 model, wem::ProfileId profile, u32 material, u32,
                   const wem::TextureRef&) {
    Rederive(document, {model, profile, material});
}

const MaterialGame kWarcraftMaterials = {
    .append = &AppendWc3,
    .names = &NamesWc3,
    .retextured = &RetexturedWc3,
};

} // namespace

const MaterialGame* MaterialGameOf(wem::ProfileId profile) {
    if (wem::IsWc3(profile))
        return &kWarcraftMaterials;
    if (wem::IsStarCraft(profile))
        return &kStarCraftMaterials;
    return nullptr;
}

bool IsMaterialProfile(wem::ProfileId profile) {
    return MaterialGameOf(profile) != nullptr;
}

u32 AppendMaterial(wem::ProfileMaterialSet& set, u32 slot, const std::string& name, wem::NativeMaterial native) {
    wem::Material material;
    material.name = name;
    material.SetNativeInSync(std::move(native));
    const u32 index = static_cast<u32>(set.materials.size());
    set.materials.push_back(std::move(material));
    BindAt(set, slot, index);
    return index;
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

std::string NewMaterialName(const wem::Model& model, const char* base) {
    for (u32 n = 1;; ++n) {
        const std::string name = std::string(base) + " " + std::to_string(n);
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

TextureUsers UsersOfTexture(const wem::Document& document, u32 model, u32 texture) {
    TextureUsers users;
    if (model >= document.models.size())
        return users;
    const wem::Model& target = document.models[model];
    for (const wem::TextureUser& user : wem::FindTextureUsers(document, texture)) {
        if (user.model != model)
            continue;
        if (user.kind == wem::TextureUser::Kind::Node) {
            users.nodes.push_back(user.index);
        } else if (user.kind == wem::TextureUser::Kind::Flipbook) {
            for (const wem::AnimChannel& channel : target.animChannels.channels)
                if (channel.id == user.index)
                    users.sets.push_back(channel.target.material.slot);
        } else if (const wem::ProfileMaterialSet* set = target.setFor(user.profile)) {
            for (u32 slot = 0; slot < set->slotBindings.size(); ++slot) {
                const std::vector<u32>& looks = set->slotBindings[slot].byLook;
                if (std::find(looks.begin(), looks.end(), user.index) != looks.end())
                    users.slots.push_back(slot);
            }
        }
    }
    for (std::vector<u32>* rows : {&users.slots, &users.sets, &users.nodes}) {
        std::sort(rows->begin(), rows->end());
        rows->erase(std::unique(rows->begin(), rows->end()), rows->end());
    }
    return users;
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
    // An id is what resolves (`TextureRef`): two ids are the same texture only
    // when they are the same id, whatever their paths say -- often both empty
    // (CLP-2). A path key is matched by its path, as a file names it.
    const auto sameId = [](const wem::TextureKey& a, const wem::TextureKey& b) {
        if (a.index() != b.index())
            return false;
        if (const auto* x = std::get_if<wem::TextureFileDataId>(&a))
            return x->value == std::get<wem::TextureFileDataId>(b).value;
        if (const auto* x = std::get_if<wem::TextureSnoId>(&a))
            return x->group == std::get<wem::TextureSnoId>(b).group && x->id == std::get<wem::TextureSnoId>(b).id;
        return true;
    };
    const bool byId = std::holds_alternative<wem::TextureFileDataId>(texture.key) ||
                      std::holds_alternative<wem::TextureSnoId>(texture.key);
    const std::string wanted = NormalisedPath(texture.path);
    for (u32 i = 0; i < document.textures.size(); ++i) {
        const wem::TextureRef& entry = document.textures[i];
        if (entry.replaceableId != texture.replaceableId)
            continue;
        const bool idEntry = std::holds_alternative<wem::TextureFileDataId>(entry.key) ||
                             std::holds_alternative<wem::TextureSnoId>(entry.key);
        if (byId || idEntry ? sameId(entry.key, texture.key) : NormalisedPath(entry.path) == wanted)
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
    if (up && layer == 0)
        return {};
    return MoveLayers(block, std::span<const u32>(&layer, 1), up ? layer - 1 : layer + 2);
}

LayerEdit MoveLayers(const wem::native::MdxMaterial& block, std::span<const u32> layers, u32 before) {
    LayerEdit edit;
    const u32 count = static_cast<u32>(block.layers.size());
    if (layers.empty() || before > count || layers.back() >= count)
        return edit;
    // The new order, as the layers' old numbers.
    std::vector<u32> order;
    order.reserve(count);
    for (u32 at = 0; at <= count; ++at) {
        if (at == before)
            order.insert(order.end(), layers.begin(), layers.end());
        if (at < count && std::find(layers.begin(), layers.end(), at) == layers.end())
            order.push_back(at);
    }
    if (std::is_sorted(order.begin(), order.end()))
        return edit;
    edit.block = block;
    edit.remap.resize(count);
    for (u32 at = 0; at < count; ++at) {
        edit.block.layers[at] = block.layers[order[at]];
        edit.remap[order[at]] = at;
    }
    edit.ok = true;
    return edit;
}

namespace {

/// @p one after another over @p layers, from the last so the rest keep their
/// numbers, their maps made one.
LayerEdit EachLayer(const wem::native::MdxMaterial& block, std::span<const u32> layers,
                    LayerEdit (*one)(const wem::native::MdxMaterial&, u32)) {
    LayerEdit all;
    all.block = block;
    all.remap.resize(block.layers.size());
    std::iota(all.remap.begin(), all.remap.end(), 0u);
    for (auto layer = layers.rbegin(); layer != layers.rend(); ++layer) {
        LayerEdit step = one(all.block, *layer);
        if (!step.ok)
            return {};
        all.block = std::move(step.block);
        for (u32& to : all.remap)
            to = to < step.remap.size() ? step.remap[to] : kInvalidIndex;
    }
    all.ok = !layers.empty();
    return all;
}

} // namespace

LayerEdit DuplicateLayers(const wem::native::MdxMaterial& block, std::span<const u32> layers) {
    return EachLayer(block, layers, &DuplicateLayer);
}

LayerEdit RemoveLayers(const wem::native::MdxMaterial& block, std::span<const u32> layers) {
    return EachLayer(block, layers, &RemoveLayer);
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

MaterialAddEdit AddMaterial(wem::Document& document, u32 model, u32 colourMap, MaterialUse use) {
    MaterialAddEdit edit;
    if (model >= document.models.size() || (colourMap >= document.textures.size() && use == MaterialUse::Surface))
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
    for (usize s = 0; s < document.models[model].profileSets.size(); ++s) {
        const wem::ProfileId profile = document.models[model].profileSets[s].profile;
        const MaterialGame* game = MaterialGameOf(profile);
        if (!game)
            continue;
        const u32 index = game->append(document, model, profile, edit.slot, edit.name, colourMap, use);
        if (index != kInvalidIndex)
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
    CopyTracks(document, model, ids, edit.tracks);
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
    const u32 index = MaterialGameOf(profile)->append(document, model, profile, slot,
                                                      document.models[model].materialSlots[slot], colourMap,
                                                      MaterialUse::Surface);
    if (index == kInvalidIndex)
        return edit;
    edit.slot = slot;
    edit.profile = profile;
    edit.material = std::make_shared<const wem::Material>(document.models[model].setFor(profile)->materials[index]);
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

// ---- A material per profile (EDIT_MODE_MESH_DESIGN.md §6.1) -------------------------

namespace {

/// The channels that key @p slot's material in @p profile, in table order.
std::vector<u32> KeysOf(const wem::Model& model, wem::ProfileId profile, u32 slot) {
    std::vector<u32> found;
    const auto& channels = model.animChannels.channels;
    for (u32 c = 0; c < channels.size(); ++c)
        if (wem::IsMaterialTarget(channels[c].target.kind) && channels[c].target.material.profile == profile &&
            channels[c].target.material.slot == slot)
            found.push_back(c);
    return found;
}

/// Whether @p profile keys slots @p a and @p b alike: channel for channel and,
/// in every clip, sub-track for sub-track, their ids and the slot aside. What
/// `CopyMaterial` and `ReplaceMaterialFrom` leave between a copy and its source.
bool KeyedAlike(const wem::Document& document, u32 model, wem::ProfileId profile, u32 a, u32 b) {
    const wem::Model& owner = document.models[model];
    const std::vector<u32> mine = KeysOf(owner, profile, a);
    const std::vector<u32> theirs = KeysOf(owner, profile, b);
    if (mine.size() != theirs.size())
        return false;
    for (usize k = 0; k < mine.size(); ++k) {
        wem::AnimChannel left = owner.animChannels.channels[mine[k]];
        wem::AnimChannel right = owner.animChannels.channels[theirs[k]];
        const u32 leftId = left.id;
        const u32 rightId = right.id;
        left.id = right.id = 0;
        left.target.material.slot = right.target.material.slot = 0;
        if (!wem::SameReflected(left, right))
            return false;
        for (const wem::Clip& clip : document.clips) {
            if (clip.model != model)
                continue;
            for (const wem::SubTrackContainer& container : clip.containers) {
                std::vector<wem::SubTrack> lefts, rights;
                for (const wem::SubTrack& track : container.subTracks) {
                    if (track.channel != leftId && track.channel != rightId)
                        continue;
                    std::vector<wem::SubTrack>& side = track.channel == leftId ? lefts : rights;
                    side.push_back(track);
                    side.back().channel = 0;
                }
                if (!wem::SameReflected(lefts, rights))
                    return false;
            }
        }
    }
    return true;
}

const wem::MeshSection* SectionAt(const wem::Model& model, const SectionRef& ref) {
    return ref.mesh < model.meshes.size() && ref.section < model.meshes[ref.mesh].sections.size()
               ? &model.meshes[ref.mesh].sections[ref.section]
               : nullptr;
}

/// The profiles of @p model's sets that draw any of @p sections.
std::vector<wem::ProfileId> ProfilesDrawing(const wem::Model& model, const std::vector<SectionRef>& sections) {
    std::vector<wem::ProfileId> drawn;
    for (const wem::ProfileMaterialSet& set : model.profileSets)
        for (const SectionRef& ref : sections)
            if (const wem::MeshSection* section = SectionAt(model, ref);
                section && (section->profiles & wem::ProfileBit(set.profile)) != 0) {
                drawn.push_back(set.profile);
                break;
            }
    return drawn;
}

/// @p sections that @p profile draws, by the slot each wears.
std::vector<std::pair<u32, std::vector<SectionRef>>> WornIn(const wem::Model& model,
                                                           const std::vector<SectionRef>& sections,
                                                           wem::ProfileId profile) {
    std::vector<std::pair<u32, std::vector<SectionRef>>> groups;
    for (const SectionRef& ref : sections) {
        const wem::MeshSection* section = SectionAt(model, ref);
        if (!section || (section->profiles & wem::ProfileBit(profile)) == 0)
            continue;
        auto at = std::find_if(groups.begin(), groups.end(),
                               [&](const auto& group) { return group.first == section->materialSlot; });
        if (at == groups.end()) {
            groups.emplace_back(section->materialSlot, std::vector<SectionRef>{});
            at = groups.end() - 1;
        }
        at->second.push_back(ref);
    }
    return groups;
}

/// Whether @p slot is made of copies: in each of @p drawn its material is
/// alike another slot's. Nothing of it exists in one place alone, which is what
/// lets a pick rewrite it where it stands, and what tells it from the slots it
/// copies — a copy and its source are alike both ways, in that profile alone.
bool MadeOfCopies(const wem::Document& document, u32 model, u32 slot, const std::vector<wem::ProfileId>& drawn) {
    const u32 slots = static_cast<u32>(document.models[model].materialSlots.size());
    for (const wem::ProfileId each : drawn) {
        bool copied = false;
        for (u32 other = 0; other < slots && !copied; ++other)
            copied = other != slot && SameMaterialIn(document, model, each, slot, other);
        if (!copied)
            return false;
    }
    return !drawn.empty();
}

/// What slot @p worn reads as in @p profile, for sections drawn in @p drawn:
/// itself, unless it is made of copies and not of one slot's alone — a plain
/// duplicate — and then the slot it copies there: the lowest that is not made
/// of copies too.
u32 ReadsAs(const wem::Document& document, u32 model, u32 worn, wem::ProfileId profile,
            const std::vector<wem::ProfileId>& drawn) {
    const u32 slots = static_cast<u32>(document.models[model].materialSlots.size());
    if (worn >= slots || drawn.size() < 2 || !MadeOfCopies(document, model, worn, drawn))
        return worn;
    std::vector<u32> here;
    for (u32 other = 0; other < slots; ++other) {
        if (other == worn)
            continue;
        bool everywhere = true;
        bool inThis = false;
        for (const wem::ProfileId each : drawn) {
            const bool same = SameMaterialIn(document, model, each, worn, other);
            everywhere = everywhere && same;
            inThis = inThis || (same && each == profile);
        }
        if (everywhere)
            return worn;
        if (inThis)
            here.push_back(other);
    }
    for (const u32 other : here)
        if (!MadeOfCopies(document, model, other, drawn))
            return other;
    return here.empty() ? worn : here.front();
}

/// `SetSectionMaterialsIn` for sections that all wear @p worn.
ProfileMaterialEdit WearIn(wem::Document& document, u32 model, const std::vector<SectionRef>& group, u32 worn,
                           wem::ProfileId profile, u32 slot) {
    ProfileMaterialEdit edit;
    wem::Model& target = document.models[model];
    const u32 slots = static_cast<u32>(target.materialSlots.size());
    // No material is the section's, not a profile's: nothing to keep in the
    // other profiles, and nothing to copy into this one.
    if (worn >= slots || slot >= slots) {
        edit.sections = SetSectionMaterials(document, model, group, slot);
        return edit;
    }

    // A slot that already is the combination: the picked one where the other
    // profiles agree, the worn one where this profile does, or one made for
    // it before.
    const std::vector<wem::ProfileId> drawn = ProfilesDrawing(target, group);
    const auto answers = [&](u32 candidate) {
        for (const wem::ProfileId each : drawn)
            if (!SameMaterialIn(document, model, each, candidate, each == profile ? slot : worn))
                return false;
        for (const SectionRef& ref : group)
            if (!SectionCanUse(target, *SectionAt(target, ref), candidate))
                return false;
        return true;
    };
    u32 found = answers(slot) ? slot : answers(worn) ? worn : kInvalidIndex;
    for (u32 candidate = 0; found == kInvalidIndex && candidate < slots; ++candidate)
        if (answers(candidate))
            found = candidate;
    if (found != kInvalidIndex) {
        edit.sections = SetSectionMaterials(document, model, group, found);
        return edit;
    }

    if (!SlotBound(target, slot, profile) || !SlotBound(target, worn, profile))
        return edit;
    // Theirs alone and made of copies, the slot is rewritten where it stands:
    // nothing is lost. Shared with another section or an emitter, or holding
    // a block that exists nowhere else, it is copied first.
    const MaterialUsers users = UsersOfSlot(target, worn);
    u32 own = worn;
    if (!users.nodes.empty() || users.sections.size() != group.size() ||
        !MadeOfCopies(document, model, worn, drawn)) {
        edit.own = CopyMaterial(document, model, worn);
        if (edit.own.empty())
            return {};
        own = edit.own.slot;
    }
    edit.block = ReplaceMaterialFrom(document, model, profile, own, slot);
    if (edit.block.empty()) {
        if (!edit.own.empty())
            Undo(document, edit.own, model);
        return {};
    }
    if (own != worn)
        edit.sections = SetSectionMaterials(document, model, group, own);
    return edit;
}

} // namespace

bool SameMaterialIn(const wem::Document& document, u32 model, wem::ProfileId profile, u32 a, u32 b) {
    if (a == b)
        return true;
    if (model >= document.models.size())
        return false;
    const wem::ProfileMaterialSet* set = document.models[model].setFor(profile);
    if (!set)
        return true;
    const u32 mine = BoundMaterial(*set, a);
    const u32 theirs = BoundMaterial(*set, b);
    const bool bound = mine < set->materials.size();
    if (!bound || theirs >= set->materials.size())
        return !bound && theirs >= set->materials.size();
    if (mine != theirs) {
        wem::Material renamed = set->materials[mine];
        renamed.name = set->materials[theirs].name;
        if (!wem::SameReflected(renamed, set->materials[theirs]))
            return false;
    }
    return KeyedAlike(document, model, profile, a, b);
}

std::vector<u32> SlotsShownIn(const wem::Document& document, u32 model, const std::vector<SectionRef>& sections,
                              wem::ProfileId profile) {
    std::vector<u32> shown;
    if (model >= document.models.size())
        return shown;
    const wem::Model& owner = document.models[model];
    for (const auto& [worn, group] : WornIn(owner, sections, profile))
        shown.push_back(ReadsAs(document, model, worn, profile, ProfilesDrawing(owner, group)));
    std::sort(shown.begin(), shown.end());
    shown.erase(std::unique(shown.begin(), shown.end()), shown.end());
    return shown;
}

MaterialValueEdit ReplaceMaterialFrom(wem::Document& document, u32 model, wem::ProfileId profile, u32 slot,
                                      u32 source) {
    MaterialValueEdit edit;
    if (model >= document.models.size() || SameMaterialIn(document, model, profile, slot, source))
        return edit;
    wem::Model& target = document.models[model];
    wem::ProfileMaterialSet* set = target.setFor(profile);
    if (!set)
        return edit;
    const u32 to = BoundMaterial(*set, slot);
    const u32 from = BoundMaterial(*set, source);
    if (to >= set->materials.size() || from >= set->materials.size())
        return edit;
    edit.profile = profile;
    edit.material = to;
    edit.before = std::make_shared<const wem::Material>(set->materials[to]);
    edit.targetsBefore = ChannelTargets(target);
    // The slot's name stays its material's (§1.4).
    wem::Material copy = set->materials[from];
    copy.name = edit.before->name;
    set->materials[to] = std::move(copy);
    edit.after = std::make_shared<const wem::Material>(set->materials[to]);

    // The keys of the block that went die with it, as a removed layer's do;
    // the source's come with the new one, as a copy's do.
    std::vector<std::pair<u32, u32>> ids;
    u32 next = target.animChannels.nextFreeId();
    for (wem::AnimChannel& channel : target.animChannels.channels) {
        if (!wem::IsMaterialTarget(channel.target.kind) || channel.target.material.profile != profile)
            continue;
        if (channel.target.material.slot == slot) {
            channel.target.material.slot = kInvalidIndex;
        } else if (channel.target.material.slot == source) {
            wem::AnimChannel made = channel;
            made.id = next++;
            made.target.material.slot = slot;
            ids.push_back({channel.id, made.id});
            edit.channels.push_back(std::move(made));
        }
    }
    edit.targetsAfter = ChannelTargets(target);
    for (const wem::AnimChannel& channel : edit.channels)
        target.animChannels.add(channel);
    CopyTracks(document, model, ids, edit.tracks);
    return edit;
}

std::vector<ProfileMaterialEdit> SetSectionMaterialsIn(wem::Document& document, u32 model,
                                                       const std::vector<SectionRef>& sections,
                                                       wem::ProfileId profile, u32 slot) {
    std::vector<ProfileMaterialEdit> edits;
    if (model >= document.models.size())
        return edits;
    // Grouped before anything is written: a group's copy is a new slot, and
    // the next group's sections still name the one they wore.
    for (const auto& [worn, group] : WornIn(document.models[model], sections, profile)) {
        ProfileMaterialEdit edit = WearIn(document, model, group, worn, profile, slot);
        if (!edit.empty())
            edits.push_back(std::move(edit));
    }
    return edits;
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
    MaterialCapture after = CaptureMaterial(document, model, before.profile, before.material);
    if (after.material == kInvalidIndex || before.material == kInvalidIndex)
        return edit;
    if (wem::SameReflected(before.value, after.value) &&
        wem::SameReflected(before.targets, after.targets))
        return edit;
    edit.profile = before.profile;
    edit.material = before.material;
    edit.before = std::make_shared<const wem::Material>(std::move(before.value));
    edit.after = std::make_shared<const wem::Material>(std::move(after.value));
    edit.targetsBefore = std::move(before.targets);
    edit.targetsAfter = std::move(after.targets);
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
    if (!wem::IsWc3Hd(profile))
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

MaterialValueEdit AddFresnel(wem::Document& document, u32 model, wem::ProfileId profile, u32 slot, u32 ordinal) {
    if (model >= document.models.size())
        return {};
    const wem::ProfileMaterialSet* set = document.models[model].setFor(profile);
    const wem::Material* resolved = wem::Resolve(document.models[model], slot, profile);
    if (!set || !resolved)
        return {};
    const u32 material = static_cast<u32>(resolved - set->materials.data());
    const auto* block = std::get_if<wem::native::MdxMaterial>(&resolved->Native());
    if (!block || ordinal >= block->layers.size())
        return {};
    for (const wem::MaterialFeature& feature : resolved->Common().features)
        if (feature.kind() == wem::FeatureKind::Fresnel && feature.layer == ordinal)
            return {};
    const wem::native::MdxLayer& layer = block->layers[ordinal];
    // Only a Reforged layer's shader has a fresnel.
    if (!layer.isHd && layer.shaderType != wem::native::MdxShaderType::SDOnHD)
        return {};
    MaterialCapture before = CaptureMaterial(document, model, profile, material);
    // As the material import states one (`addFresnel`): the block keeps the
    // fields, so it does not go stale.
    wem::FresnelFeature fresnel;
    fresnel.color = layer.fresnelColor;
    fresnel.exponent = 2.0f;
    fresnel.outMin = 0.0f;
    fresnel.outMax = layer.fresnelOpacity;
    fresnel.teamColor = layer.fresnelTeamColor;
    wem::CommonMaterial& common = MaterialAt(document, model, profile, material)->InitCommon();
    wem::MaterialFeature feature;
    feature.id = wem::NextFeatureId(common.features);
    for (const wem::AnimChannel& channel : document.models[model].animChannels.channels)
        if (channel.target.kind == wem::TrackTarget::Kind::MaterialFeature &&
            channel.target.material.profile == profile && channel.target.material.slot == slot)
            feature.id = std::max(feature.id, channel.target.sub + 1);
    feature.layer = ordinal;
    feature.payload = fresnel;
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
        MaterialGameOf(entry.profile)
            ->retextured(document, entry.model, entry.profile, entry.material, texture, edit.before);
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
        MaterialGameOf(ref.profile)->retextured(document, ref.model, ref.profile, ref.material, kInvalidIndex, {});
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
    PopKeys(document, target, edit.channels, edit.tracks);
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
    PushKeys(document, target, edit.channels, edit.tracks);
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
    set->materials.push_back(*edit.material);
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
        PopKeys(document, document.models[model], edit.channels, edit.tracks);
        *material = *edit.before;
        RestoreTargets(document.models[model], edit.targetsBefore);
    }
    if (document.textures.size() >= edit.textures.size())
        document.textures.resize(document.textures.size() - edit.textures.size());
}

void Redo(wem::Document& document, const MaterialValueEdit& edit, u32 model) {
    document.textures.insert(document.textures.end(), edit.textures.begin(), edit.textures.end());
    if (wem::Material* material = MaterialAt(document, model, edit.profile, edit.material)) {
        *material = *edit.after;
        RestoreTargets(document.models[model], edit.targetsAfter);
        PushKeys(document, document.models[model], edit.channels, edit.tracks);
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
