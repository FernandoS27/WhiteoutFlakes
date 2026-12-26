// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026 Fernando Sahmkow

#include "sc2_passes.h"

#include "export_text.h"

#include <whiteout/models/wem/anim/m3_uv.h>
#include <whiteout/models/wem/anim/rests.h>
#include <whiteout/models/wem/anim/track_read.h>
#include <whiteout/models/wem/materials/features.h>
#include <whiteout/models/wem/materials/native.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <optional>
#include <set>
#include <string>
#include <utility>

namespace whiteout::flakes {

namespace {

namespace nat = ::whiteout::models::wem::native;
namespace wem = ::whiteout::models::wem;

using nat::M3LayerBlendOp;
using nat::M3TextureLayer;

/// The set @p model's StarCraft materials are in: StarCraft II's own, else the
/// Heroes one. `Count` when it has neither.
wem::ProfileId SourceOf(const wem::Model& model) {
    for (const wem::ProfileId profile : {wem::ProfileId::Sc2, wem::ProfileId::Heroes})
        if (model.setFor(profile) != nullptr)
            return profile;
    return wem::ProfileId::Count;
}

/// The index of the material @p slot wears in @p set's default look.
u32 MaterialIndexOf(const wem::ProfileMaterialSet& set, u32 slot) {
    if (slot >= set.slotBindings.size())
        return wem::kInvalidIndex;
    const wem::SlotBinding& binding = set.slotBindings[slot];
    const u32 look = binding.bound(set.defaultLook) ? set.defaultLook : 0;
    const u32 index = binding.bound(look) ? binding.byLook[look] : wem::kInvalidIndex;
    return index < set.materials.size() ? index : wem::kInvalidIndex;
}

const wem::Material* MaterialOf(const wem::ProfileMaterialSet& set, u32 slot) {
    const u32 index = MaterialIndexOf(set, slot);
    return index != wem::kInvalidIndex ? &set.materials[index] : nullptr;
}

template <class Body>
const Body* BodyOf(const wem::Material* material) {
    const auto* m3 =
        material != nullptr ? std::get_if<nat::M3Material>(&material->Native()) : nullptr;
    return m3 != nullptr ? std::get_if<Body>(&m3->body) : nullptr;
}

/// Whether @p material names any texture, which one derived from a kind the
/// slot maps cannot hold does not.
bool HasTexture(const wem::Material& material) {
    for (u32 ordinal = 0; ordinal < material.Common().ordinalCount(); ++ordinal)
        if (const wem::TextureInput* input = material.Common().inputAt(ordinal);
            input != nullptr && input->hasTexture())
            return true;
    return false;
}

bool IsPlainOpaque(const nat::M3Standard& standard) {
    return standard.blendMode == nat::M3BlendMode::Opaque && standard.alphaTestThreshold == 0;
}

/// The bits of every Warcraft III set and the source's, which a later derive
/// copies; or @p only's alone.
wem::ProfileMask LeaveOutMask(wem::ProfileId only) {
    if (only != wem::ProfileId::Count)
        return wem::ProfileBit(only);
    wem::ProfileMask mask =
        wem::ProfileBit(wem::ProfileId::Sc2) | wem::ProfileBit(wem::ProfileId::Heroes);
    for (u32 p = 0; p < static_cast<u32>(wem::ProfileId::Count); ++p)
        if (wem::IsWc3(static_cast<wem::ProfileId>(p)))
            mask |= wem::ProfileBit(static_cast<wem::ProfileId>(p));
    return mask;
}

/// Takes the sections on a slot @p leaves names out of @p mask's profiles, and
/// counts them.
template <class Leaves>
u32 LeaveOutSections(wem::Model& model, wem::ProfileMask mask, const Leaves& leaves) {
    u32 left = 0;
    for (wem::Mesh& mesh : model.meshes)
        for (wem::MeshSection& section : mesh.sections)
            if ((section.profiles & mask) != 0 && leaves(section.materialSlot)) {
                section.profiles &= ~mask;
                ++left;
            }
    return left;
}

// --- a composite's sections ----------------------------------------------

/// What a section's `mapMultiplier` plays over every clip.
struct SectionWeight {
    u32 channel = wem::kInvalidIndex;
    f32 rest = 1.0f;
    f32 least = 1.0f;
    f32 most = 1.0f;

    bool isOne() const {
        return least == 1.0f && most == 1.0f;
    }
};

/// One section of a composite that draws.
struct DrawnSection {
    u32 slot = wem::kInvalidIndex;
    SectionWeight weight;
};

SectionWeight WeightOf(const wem::Document& document, u32 mi, wem::ProfileId source, u32 slot,
                       u32 section, f32 initValue) {
    SectionWeight weight;
    weight.rest = weight.least = weight.most = initValue;
    for (const wem::AnimChannel& channel : document.models[mi].animChannels.channels) {
        const wem::TrackTarget& target = channel.target;
        if (target.kind == wem::TrackTarget::Kind::MaterialLayer &&
            target.material.profile == source && target.material.slot == slot &&
            target.sub == section && target.channel == wem::Channel::SectionWeight &&
            wem::KeyedAnywhere(document, mi, channel.id))
            weight.channel = channel.id;
    }
    if (weight.channel == wem::kInvalidIndex)
        return weight;
    for (const wem::Clip& clip : document.clips) {
        if (clip.model != mi)
            continue;
        for (const wem::SubTrackContainer& container : clip.containers)
            for (const wem::SubTrack& track : container.subTracks) {
                if (track.channel != weight.channel)
                    continue;
                const std::size_t stride = wem::ValuesPerKey(track.interp) * sizeof(f32);
                for (std::size_t at = 0; at + sizeof(f32) <= track.values.size(); at += stride) {
                    f32 value = 0.0f;
                    std::memcpy(&value, track.values.data() + at, sizeof(f32));
                    weight.least = std::min(weight.least, value);
                    weight.most = std::max(weight.most, value);
                }
            }
    }
    return weight;
}

/// The sections of the composite on @p slot that show, in the order they are
/// drawn. @p undrawn counts the ones no Warcraft III material can be.
std::vector<DrawnSection> DrawnSectionsOf(const wem::Document& document, u32 mi,
                                          const wem::ProfileMaterialSet& set, u32 slot,
                                          const nat::M3Composite& composite,
                                          u32* undrawn = nullptr) {
    std::vector<DrawnSection> drawn;
    for (u32 k = 0; k < composite.sections.size(); ++k) {
        const nat::M3CompositeSection& section = composite.sections[k];
        const SectionWeight weight =
            WeightOf(document, mi, set.profile, slot, k, section.mapMultiplier.initValue);
        if (weight.most <= 0.0f)
            continue;
        const wem::Material* material = MaterialOf(set, section.materialIndex);
        const nat::M3Standard* standard = material != nullptr ? Sc2StandardOf(*material) : nullptr;
        if (standard == nullptr) {
            if (undrawn != nullptr)
                ++*undrawn;
            continue;
        }
        if (IsPlainOpaque(*standard) && weight.least >= 1.0f)
            drawn.clear(); // it covers everything under it
        drawn.push_back({section.materialIndex, weight});
    }
    return drawn;
}

/// The section that is the surface: the last opaque or cutout one wearing a
/// diffuse, else the first wearing one, else the first.
u32 BodySlotOf(const wem::ProfileMaterialSet& set, const std::vector<DrawnSection>& drawn) {
    u32 body = wem::kInvalidIndex;
    for (const DrawnSection& section : drawn) {
        const nat::M3Standard* standard = Sc2StandardOf(*MaterialOf(set, section.slot));
        if (!standard->diffuseLayer.has_value() ||
            export_text::TrimFixedWidth(standard->diffuseLayer->texturePath).empty())
            continue;
        if (body == wem::kInvalidIndex || standard->blendMode == nat::M3BlendMode::Opaque)
            body = section.slot;
    }
    return body != wem::kInvalidIndex || drawn.empty() ? body : drawn.front().slot;
}

// --- a slot of its own ----------------------------------------------------

/// Copies the material channels of slot @p from onto slot @p to, with their
/// keys. @p adapt changes a copy's target, or refuses it by returning false.
template <class Adapt>
void CloneSlotChannels(wem::Document& document, u32 mi, u32 from, u32 to, const Adapt& adapt) {
    wem::AnimChannelTable& table = document.models[mi].animChannels;
    std::map<u32, u32> made;
    u32 nextId = table.nextFreeId();
    const std::size_t count = table.channels.size();
    for (std::size_t c = 0; c < count; ++c) {
        if (!wem::IsMaterialTarget(table.channels[c].target.kind) ||
            table.channels[c].target.material.slot != from)
            continue;
        wem::AnimChannel copy = table.channels[c];
        if (!adapt(copy.target))
            continue;
        copy.target.material.slot = to;
        copy.id = nextId++;
        made.emplace(table.channels[c].id, copy.id);
        table.add(copy);
    }
    if (made.empty())
        return;
    for (wem::Clip& clip : document.clips) {
        if (clip.model != mi)
            continue;
        for (wem::SubTrackContainer& container : clip.containers) {
            const std::size_t tracks = container.subTracks.size();
            for (std::size_t t = 0; t < tracks; ++t) {
                const auto twin = made.find(container.subTracks[t].channel);
                if (twin == made.end())
                    continue;
                wem::SubTrack copy = container.subTracks[t];
                copy.channel = twin->second;
                container.subTracks.push_back(std::move(copy));
            }
        }
    }
}

/// A new slot of @p model wearing what @p like does in every set.
u32 AddSlotLike(wem::Model& model, u32 like, const char* what) {
    const std::string stem = model.materialSlots[like] + what;
    std::string name = stem;
    for (u32 n = 2; model.slotIndex(name) != wem::kInvalidIndex; ++n)
        name = stem + " " + std::to_string(n);
    const u32 made = model.addSlot(name);
    for (wem::ProfileMaterialSet& set : model.profileSets) {
        set.resizeBindings(model.materialSlots.size());
        set.slotBindings[made] = set.slotBindings[like];
    }
    return made;
}

/// A slot wearing @p section's material that fades by its weight alone.
u32 AddWeightedSlot(wem::Document& document, u32 mi, const DrawnSection& section,
                    wem::ProfileId source) {
    const u32 slot = AddSlotLike(document.models[mi], section.slot, " (weighted)");
    CloneSlotChannels(document, mi, section.slot, slot,
                      [](const wem::TrackTarget&) { return true; });
    wem::AnimChannelTable& table = document.models[mi].animChannels;
    wem::AnimChannel weight;
    weight.id = table.nextFreeId();
    weight.target.kind = wem::TrackTarget::Kind::MaterialLayer;
    weight.target.material.profile = source;
    weight.target.material.slot = slot;
    weight.target.sub = wem::kWholeMaterial;
    weight.target.channel = wem::Channel::SectionWeight;
    weight.valueType = wem::geom::AttrType::F32;
    weight.initValue.resize(sizeof(f32));
    std::memcpy(weight.initValue.data(), &section.weight.rest, sizeof(f32));
    table.add(weight);
    if (section.weight.channel == wem::kInvalidIndex)
        return slot;
    for (wem::Clip& clip : document.clips) {
        if (clip.model != mi)
            continue;
        for (wem::SubTrackContainer& container : clip.containers) {
            const std::size_t tracks = container.subTracks.size();
            for (std::size_t t = 0; t < tracks; ++t) {
                if (container.subTracks[t].channel != section.weight.channel)
                    continue;
                wem::SubTrack copy = container.subTracks[t];
                copy.channel = weight.id;
                container.subTracks.push_back(std::move(copy));
            }
        }
    }
    return slot;
}

/// Whether @p target is the track `AddWeightedSlot` makes, which
/// `CrossSc2LayerFades` takes in.
bool IsPassWeight(const wem::TrackTarget& target) {
    return target.kind == wem::TrackTarget::Kind::MaterialLayer &&
           target.sub == wem::kWholeMaterial && target.channel == wem::Channel::SectionWeight;
}

/// Drops those tracks once their fade is the geoset's, which is all of them an
/// MDX can hold.
void DropPassWeights(wem::Document& document, u32 mi) {
    DropSc2Tracks(document, mi, IsPassWeight);
}

// --- the layers of one material that lie apart ----------------------------

bool IsAdditiveOp(M3LayerBlendOp op) {
    return op == M3LayerBlendOp::Add || op == M3LayerBlendOp::AddNoAlpha;
}

bool IsActive(const std::optional<M3TextureLayer>& layer) {
    return layer.has_value() && (nat::hasFlag(layer->flags, nat::M3TextureLayerFlag::Color) ||
                                 !export_text::TrimFixedWidth(layer->texturePath).empty());
}

/// The vertex UV set @p layer samples a map by; empty for a solid colour and
/// for a projection, which no set of a vertex holds.
std::optional<u32> UvSetOf(const std::optional<M3TextureLayer>& layer) {
    if (!IsActive(layer) || nat::hasFlag(layer->flags, nat::M3TextureLayerFlag::Color))
        return std::nullopt;
    switch (layer->uvMapping) {
    case nat::M3UVMappingMode::ExplicitUV0:
        return 0u;
    case nat::M3UVMappingMode::ExplicitUV1:
        return 1u;
    case nat::M3UVMappingMode::ExplicitUV2:
        return 2u;
    case nat::M3UVMappingMode::ExplicitUV3:
        return 3u;
    default:
        return std::nullopt;
    }
}

/// The ordinal of the @p nth layer of @p body that feeds @p channel.
u32 OrdinalOf(const wem::CompositeBody& body, wem::SurfaceChannel channel, u32 nth) {
    for (u32 ordinal = 0; ordinal < body.layers.size(); ++ordinal)
        if (body.layers[ordinal].target == channel && nth-- == 0)
            return ordinal;
    return wem::kInvalidIndex;
}

/// Whether the keys of @p channel hold more than one value.
bool Varies(const wem::Document& document, u32 mi, const wem::AnimChannel& channel) {
    const std::size_t size = wem::geom::AttrTypeSize(channel.valueType);
    std::vector<u8> first;
    for (const wem::Clip& clip : document.clips) {
        if (clip.model != mi)
            continue;
        for (const wem::SubTrackContainer& container : clip.containers)
            for (const wem::SubTrack& track : container.subTracks) {
                if (track.channel != channel.id)
                    continue;
                const std::size_t stride = wem::ValuesPerKey(track.interp) * size;
                for (std::size_t at = 0; at + size <= track.values.size(); at += stride) {
                    if (first.empty())
                        first.assign(track.values.begin() + at, track.values.begin() + at + size);
                    else if (std::memcmp(first.data(), track.values.data() + at, size) != 0)
                        return true;
                }
            }
    }
    return false;
}

/// Whether a clip moves the coordinates of @p ordinal on @p slot.
bool Moves(const wem::Document& document, u32 mi, wem::ProfileId source, u32 slot,
           const wem::CommonMaterial& common, u32 ordinal) {
    for (const wem::AnimChannel& channel : document.models[mi].animChannels.channels) {
        const wem::TrackTarget& target = channel.target;
        if (target.kind != wem::TrackTarget::Kind::MaterialFeature ||
            target.material.profile != source || target.material.slot != slot)
            continue;
        for (const wem::MaterialFeature& feature : common.features)
            if (feature.id == target.sub && feature.layer == ordinal &&
                feature.kind() == wem::FeatureKind::UvAnimation && Varies(document, mi, channel))
                return true;
    }
    return false;
}

/// Keeps the layers of @p common that @p keep names, and says where each went.
std::vector<u32> KeepLayers(wem::CommonMaterial& common, const std::set<u32>& keep) {
    wem::CompositeBody& body = *common.composite();
    std::vector<u32> place(body.layers.size(), wem::kInvalidIndex);
    std::vector<wem::CompositeLayer> kept;
    for (u32 ordinal = 0; ordinal < body.layers.size(); ++ordinal)
        if (keep.count(ordinal) != 0) {
            place[ordinal] = static_cast<u32>(kept.size());
            kept.push_back(std::move(body.layers[ordinal]));
        }
    body.layers = std::move(kept);
    std::erase_if(common.features, [&](const wem::MaterialFeature& feature) {
        return feature.layer < place.size() && place[feature.layer] == wem::kInvalidIndex;
    });
    for (wem::MaterialFeature& feature : common.features)
        if (feature.layer < place.size())
            feature.layer = place[feature.layer];
    return place;
}

/// One material a surface is cut into, and where its layers' ordinals went.
struct CutMaterial {
    wem::Material material;
    std::vector<u32> place;
    const char* what = "";
};

/// The native half of @p material, to be edited.
nat::M3Standard EditableStandard(const wem::Material& material) {
    return *Sc2StandardOf(material);
}

void SetStandard(wem::Material& material, nat::M3Standard standard) {
    nat::M3Material native = std::get<nat::M3Material>(material.Native());
    if (native.restoredStandard.has_value() &&
        !std::holds_alternative<nat::M3Standard>(native.body))
        native.restoredStandard = std::move(standard);
    else
        native.body = std::move(standard);
    material.SetNativeAuthoritative(std::move(native));
}

/// Every map of @p standard but its emissive layers and its diffuse.
void ClearSurface(nat::M3Standard& standard) {
    for (std::optional<M3TextureLayer>* layer :
         {&standard.decalLayer, &standard.specularLayer, &standard.glossLayer,
          &standard.environmentLayer, &standard.environmentMaskLayer, &standard.alphaLayer1,
          &standard.alphaLayer2, &standard.normalLayer, &standard.heightLayer,
          &standard.lightMapLayer, &standard.ambientOcclusionLayer, &standard.normalBlend1MaskLayer,
          &standard.normalBlend2MaskLayer, &standard.normalBlend1Layer,
          &standard.normalBlend2Layer})
        layer->reset();
}

/// The materials the surface on @p slot is drawn with once each layer that
/// lies apart has its own: the body, its decal, its glow. Empty when none does.
std::vector<CutMaterial> CutApart(const wem::Document& document, u32 mi,
                                  const wem::ProfileMaterialSet& set, u32 slot) {
    const wem::Material* material = MaterialOf(set, slot);
    const nat::M3Standard* standard = material != nullptr ? Sc2StandardOf(*material) : nullptr;
    const wem::CompositeBody* body = material != nullptr ? material->Common().composite() : nullptr;
    // Over a cutout or a blend, a pass of its own would show in the holes.
    if (standard == nullptr || body == nullptr || !IsPlainOpaque(*standard) ||
        !UvSetOf(standard->diffuseLayer))
        return {};
    const u32 diffuse = OrdinalOf(*body, wem::SurfaceChannel::Color, 0);
    const bool diffuseMoves = Moves(document, mi, set.profile, slot, material->Common(), diffuse);

    std::set<u32> glow, decal;
    const std::array<const std::optional<M3TextureLayer>*, 2> emissives = {
        &standard->emissiveLayer1, &standard->emissiveLayer2};
    const std::array<M3LayerBlendOp, 2> ops = {standard->emissiveBlendMode1,
                                               standard->emissiveBlendMode2};
    std::array<bool, 2> apart = {false, false};
    std::optional<u32> glowSet;
    u32 nth = 0;
    for (std::size_t e = 0; e < emissives.size(); ++e) {
        if (!IsActive(*emissives[e]))
            continue;
        const u32 ordinal = OrdinalOf(*body, wem::SurfaceChannel::Emissive, nth++);
        const std::optional<u32> uvSet = UvSetOf(*emissives[e]);
        if (ordinal == wem::kInvalidIndex || !uvSet || !IsAdditiveOp(ops[e]) ||
            (glowSet && glowSet != uvSet))
            continue;
        if (uvSet != UvSetOf(standard->diffuseLayer) ||
            Moves(document, mi, set.profile, slot, material->Common(), ordinal) != diffuseMoves) {
            apart[e] = true;
            glowSet = uvSet;
            glow.insert(ordinal);
        }
    }
    const M3LayerBlendOp decalOp = standard->layerBlendMode;
    const std::optional<u32> decalSet = UvSetOf(standard->decalLayer);
    const bool decalHasAlpha =
        decalSet.has_value() && standard->decalLayer->colorType == nat::M3ColorChannelSelect::RGBA;
    const bool decalApart =
        decalSet.has_value() && decalSet != UvSetOf(standard->diffuseLayer) &&
        (decalHasAlpha || (standard->decalLayer->colorType == nat::M3ColorChannelSelect::RGB &&
                           decalOp != M3LayerBlendOp::Lerp));
    std::optional<nat::M3BlendMode> decalBlend;
    if (decalApart) {
        if (decalOp == M3LayerBlendOp::Lerp)
            decalBlend = nat::M3BlendMode::AlphaBlend;
        else if (decalOp == M3LayerBlendOp::Add)
            decalBlend = nat::M3BlendMode::AlphaAdd;
        else if (decalOp == M3LayerBlendOp::AddNoAlpha)
            decalBlend = nat::M3BlendMode::Add;
    }
    if (decalBlend)
        if (const u32 ordinal = OrdinalOf(*body, wem::SurfaceChannel::Color, 1);
            ordinal != wem::kInvalidIndex)
            decal.insert(ordinal);
    if (glow.empty() && decal.empty())
        return {};

    std::vector<CutMaterial> cut;
    {
        CutMaterial& surface = cut.emplace_back();
        surface.material = *material;
        nat::M3Standard kept = EditableStandard(*material);
        if (apart[0])
            kept.emissiveLayer1.reset();
        if (apart[1])
            kept.emissiveLayer2.reset();
        if (!decal.empty())
            kept.decalLayer.reset();
        std::set<u32> keep;
        for (u32 ordinal = 0; ordinal < body->layers.size(); ++ordinal)
            if (glow.count(ordinal) == 0 && decal.count(ordinal) == 0)
                keep.insert(ordinal);
        SetStandard(surface.material, std::move(kept));
        surface.place = KeepLayers(surface.material.InitCommon(), keep);
        surface.what = " (body)";
    }
    if (!decal.empty()) {
        CutMaterial& worn = cut.emplace_back();
        worn.material = *material;
        worn.material.name += " Decal";
        nat::M3Standard kept = EditableStandard(*material);
        kept.diffuseLayer = kept.decalLayer;
        ClearSurface(kept);
        kept.emissiveLayer1.reset();
        kept.emissiveLayer2.reset();
        if (decalHasAlpha && *decalBlend != nat::M3BlendMode::Add) {
            kept.alphaLayer1 = kept.diffuseLayer;
            kept.alphaLayer1->colorType = nat::M3ColorChannelSelect::Alpha;
        }
        // The decal's alpha is where it lies, not a team mask.
        kept.diffuseLayer->colorType = nat::M3ColorChannelSelect::RGB;
        kept.blendMode = *decalBlend;
        SetStandard(worn.material, std::move(kept));
        wem::CommonMaterial& common = worn.material.InitCommon();
        common.blend = *decalBlend == nat::M3BlendMode::AlphaBlend ? wem::BlendMode::AlphaBlend
                       : *decalBlend == nat::M3BlendMode::AlphaAdd ? wem::BlendMode::AdditiveAlpha
                                                                   : wem::BlendMode::Additive;
        worn.place = KeepLayers(common, decal);
        worn.what = " (decal)";
    }
    if (!glow.empty()) {
        CutMaterial& lit = cut.emplace_back();
        lit.material = *material;
        lit.material.name += " Glow";
        nat::M3Standard kept = EditableStandard(*material);
        kept.diffuseLayer.reset();
        ClearSurface(kept);
        if (!apart[0])
            kept.emissiveLayer1.reset();
        if (!apart[1])
            kept.emissiveLayer2.reset();
        kept.blendMode = nat::M3BlendMode::Add;
        SetStandard(lit.material, std::move(kept));
        wem::CommonMaterial& common = lit.material.InitCommon();
        common.blend = wem::BlendMode::Additive;
        lit.place = KeepLayers(common, glow);
        lit.what = " (glow)";
    }
    return cut;
}

/// A scalar channel's value at @p t of @p clip: linear between keys, held past
/// them, the channel's rest where the clip keys nothing (StarCraft II's read).
/// A layer's grid, and the frame it rests on.
struct Flipbook {
    u32 columns = 1;
    u32 rows = 1;
    u32 feature = wem::kInvalidIndex; ///< The `UvAnimation` its frames move.

    /// The offset that lays @p frame's cell over the layer: cells run along the
    /// rows, and only the column wraps.
    Vector2f offsetOf(u32 frame) const {
        return {(static_cast<f32>(columns) - 1.0f) * 0.5f - static_cast<f32>(frame % columns),
                (static_cast<f32>(rows) - 1.0f) * 0.5f - static_cast<f32>(frame / columns)};
    }
};

/// The flipbook layers of @p material by ordinal, each restated on its resting
/// cell.
std::map<u32, Flipbook> RestFlipbooks(wem::Material& material) {
    std::map<u32, Flipbook> books;
    const nat::M3Standard* standard = Sc2StandardOf(material);
    const wem::CompositeBody* body = material.Common().composite();
    if (standard == nullptr || body == nullptr)
        return books;
    nat::M3Standard placed = *standard;
    std::map<u32, wem::m3_uv::UvValues> cells;
    const std::array<std::pair<wem::SurfaceChannel, std::vector<std::optional<M3TextureLayer>*>>, 3>
        stacks = {
            {{wem::SurfaceChannel::Color, {&placed.diffuseLayer, &placed.decalLayer}},
             {wem::SurfaceChannel::Emissive, {&placed.emissiveLayer1, &placed.emissiveLayer2}},
             {wem::SurfaceChannel::Coverage, {&placed.alphaLayer1, &placed.alphaLayer2}}}};
    for (const auto& [channel, layers] : stacks) {
        u32 nth = 0;
        for (std::optional<M3TextureLayer>* layer : layers) {
            if (!IsActive(*layer))
                continue;
            const u32 ordinal = OrdinalOf(*body, channel, nth++);
            Flipbook book;
            book.columns = (*layer)->flipbookColumns & 0xFFu;
            book.rows = (*layer)->flipbookRows & 0xFFu;
            // A particle's cell is its emitter's to say.
            if (ordinal == wem::kInvalidIndex || book.columns * book.rows <= 1 ||
                (*layer)->uvMapping == nat::M3UVMappingMode::ParticleFlipbook)
                continue;
            wem::m3_uv::UvValues& cell = cells[ordinal];
            cell.offset = book.offsetOf((*layer)->currentFrame.initValue);
            cell.tiling = {1.0f / static_cast<f32>(book.columns),
                           1.0f / static_cast<f32>(book.rows)};
            (*layer)->uvOffset.initValue = cell.offset;
            (*layer)->uvAngle.initValue = {0.0f, 0.0f, 0.0f};
            (*layer)->uvTiling.initValue = cell.tiling;
            (*layer)->flipbookColumns = 0;
            (*layer)->flipbookRows = 0;
            books.emplace(ordinal, book);
        }
    }
    if (books.empty())
        return books;
    SetStandard(material, std::move(placed));
    wem::CommonMaterial& common = material.InitCommon();
    for (auto& [ordinal, book] : books) {
        common.composite()->layers[ordinal].input.uvTransform =
            wem::m3_uv::MatrixOf(cells[ordinal]);
        for (const wem::MaterialFeature& feature : common.features)
            if (feature.layer == ordinal && feature.kind() == wem::FeatureKind::UvAnimation)
                book.feature = feature.id;
        if (book.feature != wem::kInvalidIndex)
            continue;
        wem::MaterialFeature feature;
        feature.id = book.feature = wem::NextFeatureId(common.features);
        feature.layer = ordinal;
        feature.payload = wem::UvAnimationFeature{};
        common.features.push_back(feature);
    }
    return books;
}

/// @p track's frames as @p book's offsets, stepped. The engine blends two keys'
/// frames and cuts the fraction off, so a run between them gets a key a frame.
void StepFrames(wem::SubTrack& track, const Flipbook& book) {
    const std::size_t stride = wem::ValuesPerKey(track.interp) * sizeof(u32);
    std::vector<f32> times;
    std::vector<u8> values;
    const auto key = [&](f32 time, u32 frame) {
        const Vector2f offset = book.offsetOf(frame);
        const u8* bytes = reinterpret_cast<const u8*>(&offset);
        times.push_back(time);
        values.insert(values.end(), bytes, bytes + sizeof(offset));
    };
    const auto frameAt = [&](std::size_t k) {
        u32 frame = 0;
        std::memcpy(&frame, track.values.data() + k * stride, sizeof(frame));
        return frame;
    };
    for (std::size_t k = 0; k < track.times.size() && (k + 1) * stride <= track.values.size();
         ++k) {
        const u32 to = frameAt(k);
        if (k != 0 && track.interp != wem::Interpolation::Step) {
            const u32 from = frameAt(k - 1);
            const f32 span = track.times[k] - track.times[k - 1];
            for (u32 frame = from + 1; frame < to; ++frame)
                key(track.times[k - 1] +
                        span * static_cast<f32>(frame - from) / static_cast<f32>(to - from),
                    frame);
        }
        key(track.times[k], to);
    }
    track.interp = wem::Interpolation::Step;
    track.times = std::move(times);
    track.values = std::move(values);
    track.tcb.clear();
}

f32 ScalarAt(const wem::Clip& clip, const wem::AnimChannel& channel, f32 t) {
    f32 rest = 0.0f;
    if (channel.initValue.size() >= sizeof(f32))
        std::memcpy(&rest, channel.initValue.data(), sizeof(f32));
    const wem::SubTrack* sub = wem::FindSubTrack(clip, channel.id);
    if (sub == nullptr || sub->times.empty())
        return rest;
    const std::size_t stride = wem::ValuesPerKey(sub->interp) * sizeof(f32);
    const auto key = [&](std::size_t k) {
        f32 v = 0.0f;
        if ((k + 1) * stride <= sub->values.size())
            std::memcpy(&v, sub->values.data() + k * stride, sizeof(f32));
        return v;
    };
    std::size_t after = 0;
    while (after < sub->times.size() && sub->times[after] <= t)
        ++after;
    if (after == 0)
        return key(0);
    if (after >= sub->times.size() || sub->interp == wem::Interpolation::Step)
        return key(after - 1);
    const f32 span = sub->times[after] - sub->times[after - 1];
    const f32 f = span > 0.0f ? (t - sub->times[after - 1]) / span : 0.0f;
    return key(after - 1) + (key(after) - key(after - 1)) * f;
}

} // namespace

const nat::M3Standard* Sc2StandardOf(const wem::Material& material) {
    const auto* m3 = std::get_if<nat::M3Material>(&material.Native());
    if (m3 == nullptr)
        return nullptr;
    if (const auto* standard = std::get_if<nat::M3Standard>(&m3->body))
        return standard;
    return m3->restoredStandard.has_value() ? &*m3->restoredStandard : nullptr;
}

void DropSc2Tracks(wem::Document& document, u32 mi,
                   const std::function<bool(const wem::TrackTarget&)>& leaves) {
    std::set<u32> spent;
    std::erase_if(document.models[mi].animChannels.channels, [&](const wem::AnimChannel& channel) {
        if (!leaves(channel.target))
            return false;
        spent.insert(channel.id);
        return true;
    });
    if (spent.empty())
        return;
    for (wem::Clip& clip : document.clips)
        if (clip.model == mi)
            for (wem::SubTrackContainer& container : clip.containers)
                std::erase_if(container.subTracks, [&](const wem::SubTrack& track) {
                    return spent.count(track.channel) != 0;
                });
}

void PlaceSc2Flipbooks(wem::Document& document, wem::Diagnostics& out) {
    u32 placed = 0;
    for (u32 mi = 0; mi < document.models.size(); ++mi) {
        wem::Model& model = document.models[mi];
        const wem::ProfileId source = SourceOf(model);
        if (source == wem::ProfileId::Count)
            continue;
        wem::ProfileMaterialSet& set = *model.setFor(source);
        std::map<u32, std::map<u32, Flipbook>> booksOf; // a material to its layers'
        for (u32 m = 0; m < set.materials.size(); ++m)
            if (std::map<u32, Flipbook> books = RestFlipbooks(set.materials[m]); !books.empty()) {
                placed += static_cast<u32>(books.size());
                booksOf.emplace(m, std::move(books));
            }
        if (booksOf.empty())
            continue;
        const auto booksOn = [&](const wem::TrackTarget& target) -> const std::map<u32, Flipbook>* {
            const auto books = target.material.profile == source
                                   ? booksOf.find(MaterialIndexOf(set, target.material.slot))
                                   : booksOf.end();
            return books != booksOf.end() ? &books->second : nullptr;
        };
        // The cell stands in place of what else moves the layer.
        DropSc2Tracks(document, mi, [&](const wem::TrackTarget& target) {
            const std::map<u32, Flipbook>* books =
                target.kind == wem::TrackTarget::Kind::MaterialFeature ? booksOn(target) : nullptr;
            return books != nullptr &&
                   std::any_of(books->begin(), books->end(),
                               [&](const auto& book) { return book.second.feature == target.sub; });
        });
        std::map<u32, Flipbook> framed; // a channel to the grid it steps over
        for (wem::AnimChannel& channel : model.animChannels.channels) {
            wem::TrackTarget& target = channel.target;
            const std::map<u32, Flipbook>* books =
                target.kind == wem::TrackTarget::Kind::MaterialLayer &&
                        target.channel == wem::Channel::TextureIndex &&
                        channel.valueType == wem::geom::AttrType::U32
                    ? booksOn(target)
                    : nullptr;
            const auto book = books != nullptr ? books->find(target.sub) : decltype(books->end()){};
            if (books == nullptr || book == books->end())
                continue;
            u32 frame = 0;
            if (channel.initValue.size() >= sizeof(frame))
                std::memcpy(&frame, channel.initValue.data(), sizeof(frame));
            const Vector2f offset = book->second.offsetOf(frame);
            channel.valueType = wem::geom::AttrType::F32x2;
            channel.initValue.resize(sizeof(offset));
            std::memcpy(channel.initValue.data(), &offset, sizeof(offset));
            target.kind = wem::TrackTarget::Kind::MaterialFeature;
            target.sub = book->second.feature;
            target.channel = wem::Channel::UvTranslate;
            framed.emplace(channel.id, book->second);
        }
        for (wem::Clip& clip : document.clips)
            if (clip.model == mi)
                for (wem::SubTrackContainer& container : clip.containers)
                    for (wem::SubTrack& track : container.subTracks)
                        if (const auto book = framed.find(track.channel); book != framed.end())
                            StepFrames(track, book->second);
    }
    if (placed != 0)
        out.info(wem::DiagCode::LossyKindConversion,
                 std::to_string(placed) +
                     " StarCraft II flipbook layer(s) show their frames by a texture animation",
                 wem::ElementRef(wem::ElementKind::Document, 0));
}

Sc2SlotPasses PlanSc2CompositePasses(wem::Document& document, wem::ProfileId target,
                                     wem::Diagnostics& out) {
    Sc2SlotPasses passes;
    const wem::ProfileId source =
        document.models.empty() ? wem::ProfileId::Count : SourceOf(document.models.front());
    if (source == wem::ProfileId::Count)
        return passes;
    wem::Model& model = document.models.front();
    // The set of the target's kind the document already carries, if any.
    const wem::ProfileMaterialSet* dressed = nullptr;
    for (const wem::ProfileMaterialSet& set : model.profileSets)
        if (wem::IsWc3(set.profile) && wem::IsWc3Hd(set.profile) == wem::IsWc3Hd(target))
            dressed = &set;

    std::map<u32, std::vector<DrawnSection>> drawnOf;
    u32 undrawn = 0;
    {
        const wem::ProfileMaterialSet& set = *model.setFor(source);
        for (u32 slot = 0; slot < set.slotBindings.size(); ++slot) {
            const wem::Material* material = MaterialOf(set, slot);
            const nat::M3Composite* composite = BodyOf<nat::M3Composite>(material);
            if (composite == nullptr || (HasTexture(*material) && !wem::IsWc3Hd(target)))
                continue;
            if (const wem::Material* worn =
                    dressed != nullptr ? MaterialOf(*dressed, slot) : nullptr;
                worn != nullptr && HasTexture(*worn)) {
                const bool ofASection =
                    std::any_of(composite->sections.begin(), composite->sections.end(),
                                [&](const nat::M3CompositeSection& section) {
                                    return MaterialOf(*dressed, section.materialIndex) == worn;
                                });
                if (!ofASection)
                    continue;
            }
            drawnOf.emplace(slot, DrawnSectionsOf(document, 0, set, slot, *composite, &undrawn));
        }
    }
    std::map<std::pair<u32, u32>, u32> weighted; // a section's slot and its weight's channel
    std::set<u32> empty;
    for (const auto& [slot, drawn] : drawnOf) {
        if (drawn.empty()) {
            empty.insert(slot);
            continue;
        }
        std::vector<u32>& of = passes[slot];
        for (const DrawnSection& section : drawn)
            of.push_back(section.weight.isOne() ? section.slot
                                                : AddWeightedSlot(document, 0, section, source));
    }
    const u32 left = LeaveOutSections(model, LeaveOutMask(wem::ProfileId::Count),
                                      [&](u32 slot) { return empty.count(slot) != 0; });
    const wem::ElementRef where(wem::ElementKind::Document, 0);
    if (!passes.empty())
        out.info(
            wem::DiagCode::LossyKindConversion,
            std::to_string(passes.size()) +
                " StarCraft II composite material(s) are written a pass at a time, a geoset each",
            where, target);
    if (undrawn != 0)
        out.warn(wem::DiagCode::LossyKindConversion,
                 std::to_string(undrawn) +
                     " section(s) of StarCraft II composite materials are not a surface "
                     "Warcraft III can draw, and are left out",
                 where, target);
    if (left != 0)
        out.warn(wem::DiagCode::LossyKindConversion,
                 std::to_string(left) +
                     " section(s) wear a StarCraft II composite material with nothing Warcraft III "
                     "can draw, and are left out",
                 where, target);
    return passes;
}

void SplitSc2Layers(wem::Document& document, Sc2SlotPasses& passes, wem::Diagnostics& out) {
    const wem::ProfileId source =
        document.models.empty() ? wem::ProfileId::Count : SourceOf(document.models.front());
    // The bake pairs the two sets' materials by index, so none is added once
    // the other set is there.
    if (source == wem::ProfileId::Count || document.carries(wem::ProfileId::Wc3Reforged) ||
        document.carries(wem::ProfileId::Wc3Definitive))
        return;
    wem::Model& model = document.models.front();
    std::set<u32> drawn;
    for (const wem::Mesh& mesh : model.meshes)
        for (const wem::MeshSection& section : mesh.sections)
            if ((section.profiles & wem::ProfileBit(source)) != 0)
                drawn.insert(section.materialSlot);

    u32 apart = 0;
    std::map<u32, std::vector<u32>> cutOf;       // a pass to the ones it became
    std::map<u32, std::vector<u32>> materialsOf; // a material to the ones it was cut into
    const auto cutPass = [&](u32 slot) -> const std::vector<u32>& {
        const auto [entry, fresh] = cutOf.try_emplace(slot);
        if (!fresh)
            return entry->second;
        std::vector<CutMaterial> cut = CutApart(document, 0, *model.setFor(source), slot);
        if (cut.empty()) {
            entry->second.push_back(slot);
            return entry->second;
        }
        ++apart;
        const u32 material = MaterialIndexOf(*model.setFor(source), slot);
        const auto [made, first] = materialsOf.try_emplace(material);
        for (std::size_t c = 0; c < cut.size(); ++c) {
            const u32 pass = AddSlotLike(model, slot, cut[c].what);
            wem::ProfileMaterialSet& set = *model.setFor(source);
            const std::vector<wem::MaterialFeature> kept = cut[c].material.Common().features;
            if (first || c >= made->second.size()) {
                made->second.push_back(static_cast<u32>(set.materials.size()));
                set.materials.push_back(std::move(cut[c].material));
            }
            std::fill(set.slotBindings[pass].byLook.begin(), set.slotBindings[pass].byLook.end(),
                      made->second[c]);
            CloneSlotChannels(document, 0, slot, pass, [&](wem::TrackTarget& target) {
                if (target.kind == wem::TrackTarget::Kind::MaterialFeature)
                    return std::any_of(kept.begin(), kept.end(),
                                       [&](const wem::MaterialFeature& feature) {
                                           return feature.id == target.sub;
                                       });
                if (!wem::NamesOrdinal(target))
                    return true;
                if (target.sub >= cut[c].place.size() ||
                    cut[c].place[target.sub] == wem::kInvalidIndex)
                    return false;
                target.sub = cut[c].place[target.sub];
                return true;
            });
            entry->second.push_back(pass);
        }
        return entry->second;
    };
    for (const u32 slot : drawn) {
        const auto held = passes.find(slot);
        const std::vector<u32> before =
            held != passes.end() ? held->second : std::vector<u32>{slot};
        std::vector<u32> after;
        for (const u32 pass : before) {
            const std::vector<u32>& cut = cutPass(pass);
            after.insert(after.end(), cut.begin(), cut.end());
        }
        if (after != before)
            passes[slot] = std::move(after);
    }
    if (apart != 0)
        out.info(wem::DiagCode::LossyKindConversion,
                 std::to_string(apart) +
                     " StarCraft II surface(s) hand the glow or decal that lies apart from their "
                     "diffuse to a pass of its own",
                 wem::ElementRef(wem::ElementKind::Document, 0), wem::ProfileId::Wc3Reforged);
}

void KeepSc2CompositeBodies(wem::Document& document, wem::Diagnostics& out) {
    for (u32 mi = 0; mi < document.models.size(); ++mi) {
        wem::Model& model = document.models[mi];
        const wem::ProfileId source = SourceOf(model);
        if (source == wem::ProfileId::Count)
            continue;
        const wem::ProfileMaterialSet& set = *model.setFor(source);
        std::map<u32, u32> bodies;
        u32 dropped = 0;
        for (u32 slot = 0; slot < set.slotBindings.size(); ++slot)
            if (const nat::M3Composite* composite =
                    BodyOf<nat::M3Composite>(MaterialOf(set, slot))) {
                const std::vector<DrawnSection> drawn =
                    DrawnSectionsOf(document, mi, set, slot, *composite);
                bodies.emplace(slot, BodySlotOf(set, drawn));
                dropped += drawn.size() > 1 ? static_cast<u32>(drawn.size() - 1) : 0u;
            }
        LeaveOutSections(model, LeaveOutMask(wem::ProfileId::Count), [&](u32 slot) {
            const auto body = bodies.find(slot);
            return body != bodies.end() && body->second == wem::kInvalidIndex;
        });
        for (wem::Mesh& mesh : model.meshes)
            for (wem::MeshSection& section : mesh.sections)
                if (const auto body = bodies.find(section.materialSlot);
                    body != bodies.end() && body->second != wem::kInvalidIndex)
                    section.materialSlot = body->second;
        if (dropped != 0)
            out.warn(wem::DiagCode::LossyKindConversion,
                     std::to_string(dropped) +
                         " pass(es) StarCraft II draws over a composite material's body are left "
                         "out: the format holds one surface a mesh",
                     wem::ElementRef(wem::ElementKind::Document, mi), source);
    }
}

void DressSc2Composites(wem::Document& document, wem::ProfileId profile) {
    for (u32 mi = 0; mi < document.models.size(); ++mi) {
        wem::Model& model = document.models[mi];
        const wem::ProfileId source = SourceOf(model);
        if (source == wem::ProfileId::Count || model.setFor(profile) == nullptr)
            continue;
        std::set<u32> empty;
        const u32 slots = static_cast<u32>(model.setFor(source)->slotBindings.size());
        for (u32 slot = 0; slot < slots; ++slot) {
            const wem::ProfileMaterialSet& set = *model.setFor(source);
            wem::ProfileMaterialSet& dressed = *model.setFor(profile);
            const nat::M3Composite* composite = BodyOf<nat::M3Composite>(MaterialOf(set, slot));
            const wem::Material* worn = MaterialOf(dressed, slot);
            if (composite == nullptr || worn == nullptr || HasTexture(*worn))
                continue;
            const u32 body = BodySlotOf(set, DrawnSectionsOf(document, mi, set, slot, *composite));
            if (body == wem::kInvalidIndex) {
                empty.insert(slot);
                continue;
            }
            dressed.slotBindings[slot] = dressed.slotBindings[body];
            CloneSlotChannels(document, mi, body, slot, [&](const wem::TrackTarget& target) {
                return target.material.profile == profile;
            });
        }
        LeaveOutSections(model, wem::ProfileBit(profile),
                         [&](u32 slot) { return empty.count(slot) != 0; });
    }
}

void CrossSc2LayerFades(wem::Document& document, wem::Diagnostics& out, wem::ProfileId into) {
    for (u32 mi = 0; mi < document.models.size(); ++mi) {
        wem::Model& model = document.models[mi];
        const wem::ProfileId source = SourceOf(model);
        if (source == wem::ProfileId::Count)
            continue;
        const wem::ProfileMaterialSet* set = model.setFor(source);
        std::vector<wem::AnimChannel> made;
        u32 nextId = model.animChannels.nextFreeId();
        for (u32 slot = 0; slot < set->slotBindings.size(); ++slot) {
            const wem::Material* material = MaterialOf(*set, slot);
            const nat::M3Standard* standard =
                material != nullptr ? Sc2StandardOf(*material) : nullptr;
            const wem::CompositeBody* body =
                material != nullptr ? material->Common().composite() : nullptr;
            if (standard == nullptr || body == nullptr)
                continue;
            // Each driven multiplier, and what the export already holds of it:
            // the rest of every layer the bake composes (with the
            // unauthored-zero guard), not that of an emissive it leaves alone,
            // nor the weight of a composite's pass, which fades it whatever its
            // blend.
            struct Fade {
                const wem::AnimChannel* channel;
                bool coverage;
                f32 baked;
                bool pass = false;
            };
            std::vector<Fade> fades;
            for (const wem::AnimChannel& channel : model.animChannels.channels) {
                const wem::TrackTarget& target = channel.target;
                if (IsPassWeight(target) && target.material.profile == source &&
                    target.material.slot == slot) {
                    fades.push_back({&channel, true, 1.0f, true});
                    continue;
                }
                if (target.kind != wem::TrackTarget::Kind::MaterialLayer ||
                    target.material.profile != source || target.material.slot != slot ||
                    target.sub >= body->layers.size() ||
                    (target.channel != wem::Channel::Weight &&
                     target.channel != wem::Channel::Alpha) ||
                    !wem::KeyedAnywhere(document, mi, channel.id))
                    continue;
                const wem::SurfaceChannel surface = body->layers[target.sub].target;
                const bool coverage = surface == wem::SurfaceChannel::Coverage;
                // A colour layer's alpha is its team mask, not a fade.
                if (target.channel == wem::Channel::Alpha && !coverage)
                    continue;
                if (!coverage && surface != wem::SurfaceChannel::Color &&
                    surface != wem::SurfaceChannel::Emissive)
                    continue;
                f32 rest = 0.0f;
                if (channel.initValue.size() >= sizeof(f32))
                    std::memcpy(&rest, channel.initValue.data(), sizeof(f32));
                const bool composed = surface != wem::SurfaceChannel::Emissive ||
                                      IsAdditiveOp(standard->emissiveBlendMode1);
                const f32 baked = composed && rest > 0.0f ? rest : 1.0f;
                fades.push_back({&channel, coverage, baked});
            }
            if (fades.empty())
                continue;
            // Additive output is colour times coverage, so both ride the
            // geoset's colour and its alpha stays the visibility's; under alpha
            // blending the coverage is the alpha.
            const bool additive = standard->blendMode == nat::M3BlendMode::Add ||
                                  standard->blendMode == nat::M3BlendMode::AlphaAdd;
            const bool coverageCounts = standard->blendMode == nat::M3BlendMode::AlphaAdd ||
                                        standard->blendMode == nat::M3BlendMode::AlphaBlend;
            const bool anyColour =
                std::any_of(fades.begin(), fades.end(), [](const Fade& f) { return !f.coverage; });
            const auto fadesAlpha = [&](const Fade& f) {
                return f.pass || (f.coverage && coverageCounts);
            };
            const bool anyCoverage = std::any_of(fades.begin(), fades.end(), fadesAlpha);
            const bool colourTrack = anyColour || (additive && anyCoverage);
            const bool alphaTrack = !additive && anyCoverage;
            if (!colourTrack && !alphaTrack)
                continue;

            wem::AnimChannel colour;
            colour.target.kind = wem::TrackTarget::Kind::MaterialLayer;
            colour.target.material.profile = into != wem::ProfileId::Count ? into : source;
            colour.target.material.slot = slot;
            colour.target.sub = wem::kWholeMaterial;
            colour.target.channel = wem::Channel::Color;
            colour.valueType = wem::geom::AttrType::F32x3;
            wem::AnimChannel alpha = colour;
            alpha.target.channel = wem::Channel::Alpha;
            alpha.valueType = wem::geom::AttrType::F32;
            if (colourTrack)
                colour.id = nextId++;
            if (alphaTrack)
                alpha.id = nextId++;
            for (wem::Clip& clip : document.clips) {
                if (clip.model != mi)
                    continue;
                std::vector<f32> times = {0.0f, std::max(clip.duration, 0.0f)};
                std::size_t container = 0;
                bool placed = false;
                for (const Fade& fade : fades) {
                    for (std::size_t c = 0; c < clip.containers.size(); ++c)
                        for (const wem::SubTrack& sub : clip.containers[c].subTracks)
                            if (sub.channel == fade.channel->id) {
                                times.insert(times.end(), sub.times.begin(), sub.times.end());
                                if (!placed) {
                                    container = c;
                                    placed = true;
                                }
                            }
                }
                std::sort(times.begin(), times.end());
                times.erase(std::unique(times.begin(), times.end()), times.end());
                std::vector<f32> colours, alphas;
                for (const f32 t : times) {
                    f32 sum = 0.0f, cover = 1.0f;
                    u32 sources = 0;
                    for (const Fade& fade : fades) {
                        const f32 ratio =
                            std::max(ScalarAt(clip, *fade.channel, t), 0.0f) / fade.baked;
                        if (fade.coverage) {
                            cover *= fadesAlpha(fade) ? ratio : 1.0f;
                        } else {
                            sum += ratio;
                            ++sources;
                        }
                    }
                    const f32 rgb = (sources != 0 ? sum / static_cast<f32>(sources) : 1.0f) *
                                    (additive ? cover : 1.0f);
                    colours.insert(colours.end(), {rgb, rgb, rgb});
                    alphas.push_back(cover);
                }
                if (clip.containers.empty())
                    clip.containers.emplace_back();
                const auto track = [&](u32 id, const std::vector<f32>& values) {
                    wem::SubTrack sub;
                    sub.channel = id;
                    sub.interp = wem::Interpolation::Linear;
                    sub.times = times;
                    const auto* bytes = reinterpret_cast<const u8*>(values.data());
                    sub.values.assign(bytes, bytes + values.size() * sizeof(f32));
                    clip.containers[container].subTracks.push_back(std::move(sub));
                };
                if (colourTrack)
                    track(colour.id, colours);
                if (alphaTrack)
                    track(alpha.id, alphas);
            }
            if (colourTrack)
                made.push_back(colour);
            if (alphaTrack)
                made.push_back(alpha);
        }
        DropPassWeights(document, mi);
        for (wem::AnimChannel& channel : made)
            model.animChannels.add(std::move(channel));
        if (!made.empty())
            out.info(wem::DiagCode::LossyKindConversion,
                     std::to_string(made.size()) +
                         " StarCraft II layer fade(s) cross as geoset colour or alpha",
                     wem::ElementRef(wem::ElementKind::Document, 0), wem::ProfileId::Wc3Reforged);
    }
}

void LeaveOutSc2Effects(wem::Document& document, wem::Diagnostics& out, wem::ProfileId only) {
    for (wem::Model& model : document.models) {
        const wem::ProfileId source = SourceOf(model);
        if (source == wem::ProfileId::Count)
            continue;
        const wem::ProfileMaterialSet& set = *model.setFor(source);
        struct Kind {
            const char* name;
            bool (*is)(const wem::Material*);
        };
        static constexpr Kind kKinds[] = {
            {"displacement",
             [](const wem::Material* m) { return BodyOf<nat::M3Displacement>(m) != nullptr; }},
            {"volume",
             [](const wem::Material* m) {
                 return BodyOf<nat::M3Volume>(m) != nullptr ||
                        BodyOf<nat::M3VolumeNoise>(m) != nullptr;
             }},
            {"reflection",
             [](const wem::Material* m) { return BodyOf<nat::M3Reflection>(m) != nullptr; }},
            {"lens flare",
             [](const wem::Material* m) { return BodyOf<nat::M3LensFlare>(m) != nullptr; }},
        };
        for (const Kind& kind : kKinds) {
            const u32 left = LeaveOutSections(model, LeaveOutMask(only), [&](u32 slot) {
                return kind.is(MaterialOf(set, slot));
            });
            if (left != 0)
                out.warn(
                    wem::DiagCode::LossyKindConversion,
                    std::to_string(left) + " section(s) drawn with a StarCraft II " + kind.name +
                        " material are left out: the target has nothing that draws one",
                    wem::ElementRef(wem::ElementKind::Document, 0), wem::ProfileId::Wc3Reforged);
        }
    }
}

} // namespace whiteout::flakes
