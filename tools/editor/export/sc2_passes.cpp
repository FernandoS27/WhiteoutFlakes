// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026 Fernando Sahmkow

#include "sc2_passes.h"

#include "color_math.h"
#include "export_text.h"
#include "sc2_layer_rest.h"
#include "texture_io.h"

#include <whiteout/models/wem/anim/m3_uv.h>
#include <whiteout/models/wem/anim/rests.h>
#include <whiteout/models/wem/anim/track_read.h>
#include <whiteout/models/wem/geometry/render_view.h>
#include <whiteout/models/wem/materials/features.h>
#include <whiteout/models/wem/materials/native.h>
#include <whiteout/models/wem/physics/cloth_cage.h>
#include <whiteout/textures/texture.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <tuple>
#include <utility>

namespace whiteout::flakes {

namespace {

namespace nat = ::whiteout::models::wem::native;
namespace wem = ::whiteout::models::wem;
namespace tx = ::whiteout::textures;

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

/// Gives all of what @p slot wears a weight of @p rest, and returns its channel.
u32 AddPassWeight(wem::Document& document, u32 mi, u32 slot, wem::ProfileId source, f32 rest) {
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
    std::memcpy(weight.initValue.data(), &rest, sizeof(f32));
    table.add(weight);
    return weight.id;
}

/// A slot wearing @p section's material that fades by its weight alone.
u32 AddWeightedSlot(wem::Document& document, u32 mi, const DrawnSection& section,
                    wem::ProfileId source) {
    const u32 slot = AddSlotLike(document.models[mi], section.slot, " (weighted)");
    CloneSlotChannels(document, mi, section.slot, slot,
                      [](const wem::TrackTarget&) { return true; });
    const u32 weight = AddPassWeight(document, mi, slot, source, section.weight.rest);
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
                copy.channel = weight;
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

bool IsTeamOp(M3LayerBlendOp op) {
    return op == M3LayerBlendOp::TeamColorEmissiveAdd || op == M3LayerBlendOp::TeamColorDiffuseAdd;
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

/// A layer of a surface that has an ordinal, by which its tracks name it.
struct PlacedLayer {
    u32 ordinal = 0;
    wem::SurfaceChannel channel = wem::SurfaceChannel::Color;
    u32 which = 0; ///< The diffuse or the decal, the first emissive or mask or the second.
    std::optional<M3TextureLayer> nat::M3Standard::* layer = nullptr;
};

std::vector<PlacedLayer> PlacedLayersOf(const nat::M3Standard& standard,
                                        const wem::CompositeBody& body) {
    constexpr std::array<std::pair<wem::SurfaceChannel,
                                   std::array<std::optional<M3TextureLayer> nat::M3Standard::*, 2>>,
                         3>
        stacks = {{{wem::SurfaceChannel::Color,
                    {&nat::M3Standard::diffuseLayer, &nat::M3Standard::decalLayer}},
                   {wem::SurfaceChannel::Emissive,
                    {&nat::M3Standard::emissiveLayer1, &nat::M3Standard::emissiveLayer2}},
                   {wem::SurfaceChannel::Coverage,
                    {&nat::M3Standard::alphaLayer1, &nat::M3Standard::alphaLayer2}}}};
    std::vector<PlacedLayer> placed;
    for (const auto& [channel, layers] : stacks) {
        u32 nth = 0;
        for (u32 which = 0; which < layers.size(); ++which) {
            if (!IsActive(standard.*layers[which]))
                continue;
            const u32 ordinal = OrdinalOf(body, channel, nth++);
            if (ordinal != wem::kInvalidIndex)
                placed.push_back({ordinal, channel, which, layers[which]});
        }
    }
    return placed;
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

/// One track of a layer's coordinates: what it moves, where it plays, its keys.
using UvMotion = std::tuple<wem::Channel, u32, u32, std::vector<f32>, std::vector<u8>>;

/// How the clips move the coordinates of @p ordinal on @p slot; empty when none
/// does.
std::vector<UvMotion> MotionOf(const wem::Document& document, u32 mi, wem::ProfileId source,
                               u32 slot, const wem::CommonMaterial& common, u32 ordinal) {
    std::vector<UvMotion> motion;
    for (const wem::AnimChannel& channel : document.models[mi].animChannels.channels) {
        const wem::TrackTarget& target = channel.target;
        if (target.kind != wem::TrackTarget::Kind::MaterialFeature ||
            target.material.profile != source || target.material.slot != slot ||
            std::none_of(common.features.begin(), common.features.end(),
                         [&](const wem::MaterialFeature& feature) {
                             return feature.id == target.sub && feature.layer == ordinal &&
                                    feature.kind() == wem::FeatureKind::UvAnimation;
                         }) ||
            !Varies(document, mi, channel))
            continue;
        for (u32 c = 0; c < document.clips.size(); ++c) {
            if (document.clips[c].model != mi)
                continue;
            for (u32 k = 0; k < document.clips[c].containers.size(); ++k)
                for (const wem::SubTrack& track : document.clips[c].containers[k].subTracks)
                    if (track.channel == channel.id)
                        motion.emplace_back(target.channel, c, k, track.times, track.values);
        }
    }
    std::sort(motion.begin(), motion.end());
    return motion;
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

/// Points @p target, a track's on a material, at where `KeepLayers` put its
/// layer. False where the layer, or the feature @p kept no longer holds, went.
bool FollowLayers(wem::TrackTarget& target, const std::vector<wem::MaterialFeature>& kept,
                  const std::vector<u32>& place) {
    if (target.kind == wem::TrackTarget::Kind::MaterialFeature)
        return std::any_of(kept.begin(), kept.end(), [&](const wem::MaterialFeature& feature) {
            return feature.id == target.sub;
        });
    if (!wem::NamesOrdinal(target))
        return true;
    if (target.sub >= place.size() || place[target.sub] == wem::kInvalidIndex)
        return false;
    target.sub = place[target.sub];
    return true;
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

// --- maps laid over the screen ---------------------------------------------

/// Whether @p layer's map is spread over the screen.
bool IsOnScreen(const std::optional<M3TextureLayer>& layer) {
    return IsActive(layer) && !nat::hasFlag(layer->flags, nat::M3TextureLayerFlag::Color) &&
           layer->uvMapping == nat::M3UVMappingMode::ScreenSpace;
}

/// The UV sets the maps of @p standard read.
void AddUvSetsRead(const nat::M3Standard& standard, std::set<u32>& read) {
    for (const std::optional<M3TextureLayer>* layer :
         {&standard.diffuseLayer, &standard.decalLayer, &standard.specularLayer,
          &standard.glossLayer, &standard.emissiveLayer1, &standard.emissiveLayer2,
          &standard.environmentMaskLayer, &standard.alphaLayer1, &standard.alphaLayer2,
          &standard.normalLayer, &standard.heightLayer, &standard.lightMapLayer,
          &standard.ambientOcclusionLayer, &standard.normalBlend1MaskLayer,
          &standard.normalBlend2MaskLayer, &standard.normalBlend1Layer,
          &standard.normalBlend2Layer})
        if (const std::optional<u32> uvSet = UvSetOf(*layer))
            read.insert(*uvSet);
}

/// The screen of StarCraft II's game camera, 34 units off at a pitch of 56
/// degrees and 27.8 degrees high, over a unit that is turned to one side of it.
struct GameScreen {
    Vector3f right, up, away;

    explicit GameScreen(f32 turn) {
        constexpr f32 kPitch = 56.0f * 3.14159265f / 180.0f;
        const Vector3f ahead{-std::sin(turn), std::cos(turn), 0.0f};
        const Vector3f above{0.0f, 0.0f, 1.0f};
        right = {std::cos(turn), std::sin(turn), 0.0f};
        up = ahead * std::sin(kPitch) + above * std::cos(kPitch);
        away = ahead * std::cos(kPitch) - above * std::sin(kPitch);
    }

    Vector2f at(const Vector3f& point) const {
        constexpr f32 kHeight = 16.83f, kWidth = kHeight * 16.0f / 9.0f;
        return {0.5f + right.dot(point) / kWidth, 0.5f - up.dot(point) / kHeight};
    }
};

/// Which of @p screens each of @p faces is laid on, of those it faces by
/// @p facing: the first, which a unit facing the camera is seen on, but for a
/// face that one sees edge on, whose map would run. A map breaks where two
/// neighbours differ, so a face goes with its neighbours where it can.
template <std::size_t N>
std::vector<u32> ScreensOf(const std::vector<std::array<f32, N>>& facing,
                           const std::vector<std::vector<u32>>& neighbours) {
    constexpr f32 kEdgeOn = 0.35f;
    constexpr f32 kRuns = 2.0f; // what a map that runs costs, a break on every side costing one
    constexpr u32 kSweeps = 16;
    std::vector<u32> on(facing.size(), 0);
    for (std::size_t f = 0; f < facing.size(); ++f)
        if (facing[f][0] < kEdgeOn)
            on[f] = static_cast<u32>(std::max_element(facing[f].begin(), facing[f].end()) -
                                     facing[f].begin());
    for (u32 sweep = 0, moved = 1; sweep < kSweeps && moved != 0; ++sweep) {
        moved = 0;
        for (std::size_t f = 0; f < facing.size(); ++f) {
            const auto cost = [&](u32 screen) {
                const auto apart = std::count_if(neighbours[f].begin(), neighbours[f].end(),
                                                 [&](u32 by) { return on[by] != screen; });
                return kRuns * std::max(kEdgeOn - facing[f][screen], 0.0f) / kEdgeOn +
                       static_cast<f32>(apart) /
                           static_cast<f32>(std::max<std::size_t>(neighbours[f].size(), 1));
            };
            u32 best = on[f];
            for (u32 screen = 0; screen < N; ++screen)
                if (cost(screen) < cost(best) - 1e-4f)
                    best = screen;
            moved += best != on[f] ? 1 : 0;
            on[f] = best;
        }
    }
    return on;
}

/// Writes where the corners of the faces on @p slots lie on the screen to UV
/// set @p uvSet of @p mesh.
void ProjectOnScreen(wem::Mesh& mesh, const std::set<u32>& slots, u32 uvSet) {
    namespace geom = wem::geom;
    constexpr f32 kQuarter = 3.14159265f / 2.0f;
    const std::array<GameScreen, 4> screens = {GameScreen(0.0f), GameScreen(kQuarter),
                                               GameScreen(2.0f * kQuarter),
                                               GameScreen(3.0f * kQuarter)};
    if (std::none_of(mesh.sections.begin(), mesh.sections.end(),
                     [&](const wem::MeshSection& section) {
                         return slots.count(section.materialSlot) != 0;
                     }) ||
        !mesh.ensureConnectivity().ok())
        return;
    const geom::FaceSet& faces = mesh.faceSet();
    const geom::Topology& topology = std::as_const(mesh).topology();
    const std::span<const u32> sectionOf = std::as_const(mesh).faceSections();
    mesh.attributes.create(geom::names::uv(uvSet), geom::Domain::Halfedge, geom::AttrType::F32x2);
    const auto uv = mesh.attributes.edit<Vector2f>(geom::names::uv(uvSet), geom::Domain::Halfedge);
    const std::span<const Vector3f> positions =
        std::as_const(mesh.attributes).get<Vector3f>(geom::names::kPosition, geom::Domain::Vertex);
    std::vector<u32> laid; // the faces, and each one's place among them
    std::vector<u32> placeOf(faces.faceCount(), wem::kInvalidIndex);
    for (u32 f = 0; f < faces.faceCount(); ++f) {
        const u32 section = f < sectionOf.size() ? sectionOf[f] : 0;
        if (section < mesh.sections.size() &&
            slots.count(mesh.sections[section].materialSlot) != 0) {
            placeOf[f] = static_cast<u32>(laid.size());
            laid.push_back(f);
        }
    }
    std::vector<std::vector<u32>> corners(laid.size()), neighbours(laid.size());
    std::vector<std::array<f32, screens.size()>> facing(laid.size());
    for (std::size_t p = 0; p < laid.size(); ++p) {
        geom::HalfedgeId h = topology.halfedge(geom::FaceId(laid[p]));
        for (u32 k = 0; k < faces.faceValence[laid[p]]; ++k, h = topology.next(h)) {
            corners[p].push_back(h.index());
            const geom::FaceId beside = topology.face(geom::Topology::opposite(h));
            if (beside.valid() && placeOf[beside.index()] != wem::kInvalidIndex)
                neighbours[p].push_back(placeOf[beside.index()]);
        }
        const auto at = [&](std::size_t k) {
            return positions[topology.from(geom::HalfedgeId(corners[p][k])).index()];
        };
        Vector3f normal{0.0f, 0.0f, 0.0f};
        for (std::size_t k = 2; k < corners[p].size(); ++k)
            normal += cross(at(k - 1) - at(0), at(k) - at(0));
        normal = normal.length() > 0.0f ? normal.normalized() : normal;
        for (std::size_t s = 0; s < screens.size(); ++s)
            facing[p][s] = std::abs(screens[s].away.dot(normal));
    }
    const std::vector<u32> on = ScreensOf(facing, neighbours);
    for (std::size_t p = 0; p < laid.size(); ++p)
        for (const u32 corner : corners[p])
            uv[corner] =
                screens[on[p]].at(positions[topology.from(geom::HalfedgeId(corner)).index()]);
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

/// Whether @p glow and every mask of @p standard lie on one UV set the diffuse
/// does not: the glow leads there, and the diffuse only tints it.
bool GlowLeads(const nat::M3Standard& standard, u32 glow) {
    bool masked = false;
    for (const std::optional<M3TextureLayer>* mask :
         {&standard.alphaLayer1, &standard.alphaLayer2}) {
        const std::optional<u32> uvSet = UvSetOf(*mask);
        if (uvSet && *uvSet != glow)
            return false;
        masked = masked || uvSet.has_value();
    }
    return masked && UvSetOf(standard.diffuseLayer) != glow;
}

/// The materials the surface on @p slot is drawn with once each layer that
/// lies apart has its own: the body, its decal, its glow. Empty when none does.
std::vector<CutMaterial> CutApart(const wem::Document& document, u32 mi,
                                  const wem::ProfileMaterialSet& set, u32 slot) {
    const wem::Material* material = MaterialOf(set, slot);
    const nat::M3Standard* standard = material != nullptr ? Sc2StandardOf(*material) : nullptr;
    const wem::CompositeBody* body = material != nullptr ? material->Common().composite() : nullptr;
    // Over a cutout or a blend, a pass of its own would show in the holes. Two
    // additive passes under the same masks add up to the one.
    const bool additive =
        standard != nullptr && (standard->blendMode == nat::M3BlendMode::Add ||
                                standard->blendMode == nat::M3BlendMode::AlphaAdd);
    if (standard == nullptr || body == nullptr || (!additive && !IsPlainOpaque(*standard)) ||
        !UvSetOf(standard->diffuseLayer))
        return {};
    const u32 diffuse = OrdinalOf(*body, wem::SurfaceChannel::Color, 0);
    const std::vector<UvMotion> diffuseMotion =
        MotionOf(document, mi, set.profile, slot, material->Common(), diffuse);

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
        if (ordinal == wem::kInvalidIndex || !uvSet ||
            !(IsAdditiveOp(ops[e]) ||
              (additive && ops[e] == M3LayerBlendOp::TeamColorEmissiveAdd)) ||
            (glowSet && glowSet != uvSet) || (additive && GlowLeads(*standard, *uvSet)))
            continue;
        if (uvSet != UvSetOf(standard->diffuseLayer) ||
            MotionOf(document, mi, set.profile, slot, material->Common(), ordinal) !=
                diffuseMotion) {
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
        !additive && decalSet.has_value() && decalSet != UvSetOf(standard->diffuseLayer) &&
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
        if (additive) {
            kept.alphaLayer1 = standard->alphaLayer1;
            kept.alphaLayer2 = standard->alphaLayer2;
            for (u32 ordinal = 0; ordinal < body->layers.size(); ++ordinal)
                if (body->layers[ordinal].target == wem::SurfaceChannel::Coverage)
                    glow.insert(ordinal);
        } else {
            kept.blendMode = nat::M3BlendMode::Add;
        }
        SetStandard(lit.material, std::move(kept));
        wem::CommonMaterial& common = lit.material.InitCommon();
        if (!additive)
            common.blend = wem::BlendMode::Additive;
        lit.place = KeepLayers(common, glow);
        lit.what = " (glow)";
    }
    return cut;
}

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
    for (const PlacedLayer& at : PlacedLayersOf(*standard, *body)) {
        M3TextureLayer& layer = *(placed.*at.layer);
        Flipbook book;
        book.columns = layer.flipbookColumns & 0xFFu;
        book.rows = layer.flipbookRows & 0xFFu;
        // A particle's cell is its emitter's to say.
        if (book.columns * book.rows <= 1 ||
            layer.uvMapping == nat::M3UVMappingMode::ParticleFlipbook)
            continue;
        wem::m3_uv::UvValues& cell = cells[at.ordinal];
        cell.offset = book.offsetOf(layer.currentFrame.initValue);
        cell.tiling = {1.0f / static_cast<f32>(book.columns), 1.0f / static_cast<f32>(book.rows)};
        layer.uvOffset.initValue = cell.offset;
        layer.uvAngle.initValue = {0.0f, 0.0f, 0.0f};
        layer.uvTiling.initValue = cell.tiling;
        layer.flipbookColumns = 0;
        layer.flipbookRows = 0;
        books.emplace(at.ordinal, book);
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

// --- the fades of one surface ----------------------------------------------

/// One multiplier of a surface's that a clip drives, and what its fade is of.
struct LayerFade {
    enum class Of {
        Paint, ///< The surface: its diffuse, or an emissive that multiplies it.
        Glow,  ///< One emissive's light.
        Cover, ///< What of the surface shows.
        Pass,  ///< The same, by a composite's section weight, whatever the blend.
    };
    const wem::AnimChannel* channel = nullptr;
    Of of = Of::Paint;
    u32 component = 0; ///< Of the channel's value; a solid mask fades by its colour's alpha.
    u32 ordinal = wem::kInvalidIndex;
    std::optional<M3TextureLayer> nat::M3Standard::* layer = nullptr;
    f32 rest = 1.0f;
};

f32 FloatAt(std::span<const u8> bytes, std::size_t at) {
    f32 value = 0.0f;
    if (at + sizeof(value) <= bytes.size())
        std::memcpy(&value, bytes.data() + at, sizeof(value));
    return value;
}

/// What the clips drive on @p slot of @p set that crosses as a fade. A decal's
/// is no fade of the surface under it, nor is a colour layer's alpha, its team
/// mask's.
std::vector<LayerFade> FadesOf(const wem::Document& document, u32 mi,
                               const wem::ProfileMaterialSet& set, u32 slot) {
    std::vector<LayerFade> fades;
    const wem::Material* material = MaterialOf(set, slot);
    const nat::M3Standard* standard = material != nullptr ? Sc2StandardOf(*material) : nullptr;
    const wem::CompositeBody* body = material != nullptr ? material->Common().composite() : nullptr;
    if (standard == nullptr || body == nullptr)
        return fades;
    const std::vector<PlacedLayer> layers = PlacedLayersOf(*standard, *body);
    for (const wem::AnimChannel& channel : document.models[mi].animChannels.channels) {
        const wem::TrackTarget& target = channel.target;
        if (target.kind != wem::TrackTarget::Kind::MaterialLayer ||
            target.material.profile != set.profile || target.material.slot != slot)
            continue;
        LayerFade fade;
        fade.channel = &channel;
        if (IsPassWeight(target)) {
            fade.of = LayerFade::Of::Pass;
            fade.rest = FloatAt(channel.initValue, 0);
            fades.push_back(fade);
            continue;
        }
        const auto at = std::find_if(layers.begin(), layers.end(), [&](const PlacedLayer& layer) {
            return layer.ordinal == target.sub;
        });
        if (at == layers.end() || !wem::KeyedAnywhere(document, mi, channel.id))
            continue;
        const M3TextureLayer& layer = *(standard->*at->layer);
        const bool alpha = target.channel == wem::Channel::Alpha;
        if (!alpha && target.channel != wem::Channel::Weight &&
            !(target.channel == wem::Channel::Color &&
              at->channel == wem::SurfaceChannel::Coverage &&
              channel.valueType == wem::geom::AttrType::F32x4 &&
              nat::hasFlag(layer.flags, nat::M3TextureLayerFlag::Color)))
            continue;
        switch (at->channel) {
        case wem::SurfaceChannel::Coverage:
            fade.of = LayerFade::Of::Cover;
            fade.component = target.channel == wem::Channel::Color ? 3u : 0u;
            break;
        case wem::SurfaceChannel::Emissive: {
            const M3LayerBlendOp op =
                at->which == 0 ? standard->emissiveBlendMode1 : standard->emissiveBlendMode2;
            if (IsAdditiveOp(op) || op == M3LayerBlendOp::Lerp)
                fade.of = LayerFade::Of::Glow;
            else if (op != M3LayerBlendOp::Mod && op != M3LayerBlendOp::Mod2x)
                continue; // the team's, by the layer's alpha
            if (alpha && op != M3LayerBlendOp::Add && op != M3LayerBlendOp::Lerp)
                continue;
            break;
        }
        default:
            if (alpha || (at->which == 1 && IsActive(standard->diffuseLayer)))
                continue;
            break;
        }
        fade.ordinal = at->ordinal;
        fade.layer = at->layer;
        fade.rest = FloatAt(channel.initValue, fade.component * sizeof(f32));
        fades.push_back(fade);
    }
    return fades;
}

/// @p track's component @p component at @p t: linear between keys, held past
/// them (StarCraft II's read).
f32 KeyedAt(const wem::SubTrack& track, wem::geom::AttrType type, u32 component, f32 t) {
    const std::size_t stride = wem::ValuesPerKey(track.interp) * wem::geom::AttrTypeSize(type);
    const auto key = [&](std::size_t k) {
        return FloatAt(track.values, k * stride + component * sizeof(f32));
    };
    const std::size_t after = static_cast<std::size_t>(
        std::upper_bound(track.times.begin(), track.times.end(), t) - track.times.begin());
    if (after == 0)
        return key(0);
    if (after >= track.times.size() || track.interp == wem::Interpolation::Step)
        return key(after - 1);
    const f32 span = track.times[after] - track.times[after - 1];
    const f32 f = span > 0.0f ? (t - track.times[after - 1]) / span : 0.0f;
    return key(after - 1) + (key(after) - key(after - 1)) * f;
}

/// The most the clips drive @p fade to; its rest counts where one does not.
f32 PeakOf(const wem::Document& document, u32 mi, const LayerFade& fade) {
    f32 peak = 0.0f;
    for (const wem::Clip& clip : document.clips) {
        if (clip.model != mi)
            continue;
        const wem::SubTrack* track = wem::FindSubTrack(clip, fade.channel->id);
        if (track == nullptr || track->times.empty()) {
            if (!wem::IsGlobalLoop(clip))
                peak = std::max(peak, fade.rest);
            continue;
        }
        for (const f32 time : track->times)
            peak = std::max(peak, KeyedAt(*track, fade.channel->valueType, fade.component, time));
    }
    return peak;
}

bool IsAdditiveBlend(const nat::M3Standard& standard) {
    return standard.blendMode == nat::M3BlendMode::Add ||
           standard.blendMode == nat::M3BlendMode::AlphaAdd;
}

/// Whether the blend of @p standard reads the masks as how much shows, which
/// one that only cuts by them does not.
bool ShowsByMasks(const nat::M3Standard& standard) {
    return standard.blendMode == nat::M3BlendMode::AlphaAdd ||
           standard.blendMode == nat::M3BlendMode::AlphaBlend;
}

/// The value @p fade is written against, the most it needs of what its map can
/// hold: a glow's has a gain past the texel, a mask's peak is a full texel, and
/// a diffuse past 1 would clip. Its rest where it only goes down from there, or
/// where the fade has nowhere to go.
f32 LevelOf(const nat::M3Standard& standard, const LayerFade& fade, f32 peak) {
    if (fade.of == LayerFade::Of::Pass)
        return 1.0f;
    const f32 rest = fade.rest > 0.0f ? fade.rest : 1.0f;
    if ((fade.rest > 0.0f && peak <= fade.rest) || peak <= 0.0f ||
        (fade.of == LayerFade::Of::Cover && !ShowsByMasks(standard)))
        return rest;
    return fade.of == LayerFade::Of::Paint ? std::max(fade.rest, std::min(peak, 1.0f)) : peak;
}

/// The levels of material @p material of @p set, by the layer's ordinal and
/// what of it is driven, over every slot that wears it.
std::map<std::pair<u32, wem::Channel>, f32> FadeLevelsOf(const wem::Document& document, u32 mi,
                                                         const wem::ProfileMaterialSet& set,
                                                         u32 material) {
    std::map<std::pair<u32, wem::Channel>, f32> levels;
    const nat::M3Standard* standard = Sc2StandardOf(set.materials[material]);
    for (u32 slot = 0; standard != nullptr && slot < set.slotBindings.size(); ++slot) {
        if (MaterialIndexOf(set, slot) != material)
            continue;
        for (const LayerFade& fade : FadesOf(document, mi, set, slot)) {
            const f32 level = LevelOf(*standard, fade, PeakOf(document, mi, fade));
            const auto [at, fresh] =
                levels.try_emplace({fade.ordinal, fade.channel->target.channel}, level);
            if (!fresh)
                at->second = std::max(at->second, level);
        }
    }
    return levels;
}

/// How strong a glow of @p layer's is at these multipliers: `Add` and `Lerp`
/// weigh it by an alpha the multiply scales too.
f32 GlowStrength(const M3TextureLayer& layer, M3LayerBlendOp op, f32 multiply, f32 alphaFactor) {
    multiply = std::max(multiply, 0.0f);
    if (op != M3LayerBlendOp::Add && op != M3LayerBlendOp::Lerp)
        return multiply;
    const f32 weight = std::max(alphaFactor, 0.0f) * multiply;
    return multiply * (nat::hasFlag(layer.flags, nat::M3TextureLayerFlag::ColorClamp)
                           ? std::min(weight, 1.0f)
                           : weight);
}

/// Whether an emissive is light a Reforged emissive map can hold.
bool Shines(const std::optional<M3TextureLayer>& layer, M3LayerBlendOp op) {
    return IsActive(layer) && (IsAdditiveOp(op) || op == M3LayerBlendOp::Lerp || IsTeamOp(op));
}

f32 Brightest(const Vector3f& color) {
    return std::max({color.x, color.y, color.z});
}

/// One slot's fades as a Warcraft III material plays them.
class SlotFades {
public:
    /// @p gain is the emissive gain of the Reforged layer, 0 where the target
    /// has none and the glow fades with the surface.
    SlotFades(const wem::Document& document, u32 mi, const wem::ProfileMaterialSet& set, u32 slot,
              f32 gain, const std::array<f32, 2>& glows, const Sc2RimGlow* rim = nullptr)
        : document_(document), model_(mi), standard_(*Sc2StandardOf(*MaterialOf(set, slot))),
          fades_(FadesOf(document, mi, set, slot)), gain_(gain), glows_(glows), rim_(rim),
          additive_(IsAdditiveBlend(standard_)) {
        const auto levels = FadeLevelsOf(document, mi, set, MaterialIndexOf(set, slot));
        animated_ =
            std::any_of(document.clips.begin(), document.clips.end(), [&](const auto& clip) {
                return clip.model == mi && !wem::IsGlobalLoop(clip);
            });
        for (const LayerFade& fade : fades_) {
            const auto level = levels.find({fade.ordinal, fade.channel->target.channel});
            levels_.push_back(level != levels.end() ? level->second : 1.0f);
            const bool covers = fade.of == LayerFade::Of::Pass ||
                                (fade.of == LayerFade::Of::Cover && ShowsByMasks(standard_));
            paint_ |= fade.of == LayerFade::Of::Paint;
            glow_ |= fade.of == LayerFade::Of::Glow;
            rimFades_ |= rim_ != nullptr && fade.of == LayerFade::Of::Glow &&
                         EmissiveOf(fade) == rim_->emissive;
            cover_ |= covers;
            const wem::Clip* loop = LoopOf(*fade.channel);
            loops_.push_back(loop);
            if (fade.of != LayerFade::Of::Cover || covers) {
                oneLoop_ = owner_.has_value() ? (*owner_ == loop && oneLoop_) : loop != nullptr;
                owner_ = loop;
            }
        }
    }

    bool colours() const {
        return paint_ || (glow_ && gain_ <= 0.0f) || (additive_ && cover_);
    }
    bool showsBy() const {
        return !additive_ && cover_;
    }
    bool gains() const {
        return gain_ > 0.0f && (glow_ || paint_);
    }
    bool rims() const {
        return rimFades_;
    }

    /// Whether @p clip is one the tracks are written in: the loop that drives
    /// all of them, or each animation.
    bool playsIn(const wem::Clip& clip) const {
        return oneLoop_ ? &clip == *owner_ : !animated_ || !wem::IsGlobalLoop(clip);
    }

    struct Value {
        f32 colour = 1.0f; ///< Linear, as StarCraft II multiplies.
        f32 alpha = 1.0f;
        f32 gain = 1.0f;
        Sc2RimGlow::Rim rim;
    };

    /// How strong each emissive is, of what it is at the levels the fades are
    /// written against.
    std::array<f32, 2> glowsAt(const wem::Clip& clip, f32 t) const {
        std::array<f32, 2> multiply{}, alpha{};
        const std::array<const M3TextureLayer*, 2> layers = {
            IsActive(standard_.emissiveLayer1) ? &*standard_.emissiveLayer1 : nullptr,
            IsActive(standard_.emissiveLayer2) ? &*standard_.emissiveLayer2 : nullptr};
        for (std::size_t e = 0; e < layers.size(); ++e)
            if (layers[e] != nullptr) {
                multiply[e] = sc2layer::Multiply(*layers[e]);
                alpha[e] = sc2layer::MapAlpha(*layers[e]);
            }
        std::array<f32, 2> multiplyLevel = multiply, alphaLevel = alpha;
        for (std::size_t f = 0; f < fades_.size(); ++f) {
            const LayerFade& fade = fades_[f];
            if (fade.of != LayerFade::Of::Glow)
                continue;
            const std::size_t e = EmissiveOf(fade);
            const bool factor = fade.channel->target.channel == wem::Channel::Alpha;
            (factor ? alpha : multiply)[e] = std::max(valueAt(clip, f, t), 0.0f);
            (factor ? alphaLevel : multiplyLevel)[e] = levels_[f];
        }
        const std::array<M3LayerBlendOp, 2> ops = {standard_.emissiveBlendMode1,
                                                   standard_.emissiveBlendMode2};
        std::array<f32, 2> glows = {1.0f, 1.0f};
        for (std::size_t e = 0; e < layers.size(); ++e) {
            if (layers[e] == nullptr)
                continue;
            const f32 level = GlowStrength(*layers[e], ops[e], multiplyLevel[e], alphaLevel[e]);
            if (level > 0.0f)
                glows[e] = GlowStrength(*layers[e], ops[e], multiply[e], alpha[e]) / level;
        }
        return glows;
    }

    Value at(const wem::Clip& clip, f32 t) const {
        f32 paint = 1.0f, cover = 1.0f;
        for (std::size_t f = 0; f < fades_.size(); ++f) {
            const LayerFade& fade = fades_[f];
            const f32 value = std::max(valueAt(clip, f, t), 0.0f);
            if (fade.of == LayerFade::Of::Glow)
                continue;
            if (fade.of == LayerFade::Of::Paint) {
                // The diffuse is added by its alpha, which the multiply scales too.
                const f32 share = value / levels_[f];
                paint *= fade.channel->target.channel == wem::Channel::Weight ? share * share : share;
            } else if (fade.of == LayerFade::Of::Pass || ShowsByMasks(standard_)) {
                cover *= value / levels_[f];
            }
        }
        f32 lit = 0.0f, full = 0.0f;
        const std::array<f32, 2> glows = glowsAt(clip, t);
        const std::array<bool, 2> shines = {
            Shines(standard_.emissiveLayer1, standard_.emissiveBlendMode1),
            Shines(standard_.emissiveLayer2, standard_.emissiveBlendMode2)};
        for (std::size_t e = 0; e < glows.size(); ++e) {
            lit += shines[e] ? glows_[e] * glows[e] : 0.0f;
            full += shines[e] ? glows_[e] : 0.0f;
        }
        const f32 glow = full > 0.0f ? lit / full : 1.0f;

        Value value;
        value.colour = paint;
        if (gain_ > 0.0f) {
            // The geoset colour is over the glow too, whose gain pays it back:
            // past a point there is none to pay from.
            constexpr f32 kMostGain = 64.0f;
            if (paint_)
                value.colour = std::max(paint, glow / kMostGain);
            value.gain = value.colour > 0.0f ? gain_ * glow / value.colour : 0.0f;
        } else if (glow_) {
            value.colour = paint_ ? 0.5f * (paint + glow) : glow;
        }
        if (additive_)
            value.colour *= cover;
        value.alpha = cover;
        if (rimFades_)
            value.rim = rim_->at(glows[rim_->emissive]);
        return value;
    }

    /// When @p clip is keyed: where a fade is, and between those as often as
    /// the values need to run straight from one key to the next.
    std::vector<f32> timesIn(const wem::Clip& clip) const {
        constexpr f32 kMillisecond = 0.001f;
        const f32 duration = std::max(clip.duration, 0.0f);
        std::vector<f32> keyed = {0.0f, duration};
        for (std::size_t f = 0; f < fades_.size(); ++f) {
            const wem::Clip* from = &clip;
            const wem::SubTrack* track = trackIn(clip, f, from);
            if (track == nullptr)
                continue;
            const f32 turn = from != &clip && from->duration > kMillisecond ? from->duration : 0.0f;
            for (f32 start = 0.0f; start <= duration; start += turn) {
                for (const f32 time : track->times) {
                    // A step holds until the key after it.
                    if (track->interp == wem::Interpolation::Step)
                        keyed.push_back(start + time - kMillisecond);
                    keyed.push_back(start + time);
                }
                if (turn == 0.0f)
                    break;
                keyed.push_back(start + turn - kMillisecond);
            }
        }
        std::erase_if(keyed, [&](f32 time) { return time < 0.0f || time > duration; });
        std::sort(keyed.begin(), keyed.end());
        keyed.erase(std::unique(keyed.begin(), keyed.end(),
                                [](f32 a, f32 b) { return b - a < 0.5f * kMillisecond; }),
                    keyed.end());
        std::vector<f32> times = {keyed.front()};
        for (std::size_t k = 1; k < keyed.size(); ++k) {
            straighten(clip, keyed[k - 1], keyed[k], 4, times);
            times.push_back(keyed[k]);
        }
        return times;
    }

    /// The layer of @p clip that the first of the fades is keyed in.
    std::size_t containerIn(const wem::Clip& clip) const {
        for (std::size_t c = 0; c < clip.containers.size(); ++c)
            for (const wem::SubTrack& track : clip.containers[c].subTracks)
                for (const LayerFade& fade : fades_)
                    if (track.channel == fade.channel->id)
                        return c;
        return 0;
    }

    /// @p linear as the byte-side colour both of Warcraft III's shaders decode.
    static f32 Encoded(f32 linear) {
        return linear <= 1.0f ? color::LinearToSrgb(linear)
                              : 1.055f * std::pow(linear, 1.0f / 2.4f) - 0.055f;
    }

private:
    static u32 EmissiveOf(const LayerFade& glow) {
        return glow.layer == &nat::M3Standard::emissiveLayer1 ? 0 : 1;
    }

    /// The world-clocked loop that alone drives @p channel, if one does.
    const wem::Clip* LoopOf(const wem::AnimChannel& channel) const {
        const wem::Clip* loop = nullptr;
        for (const wem::Clip& clip : document_.clips) {
            const wem::SubTrack* track =
                clip.model == model_ ? wem::FindSubTrack(clip, channel.id) : nullptr;
            if (track == nullptr || track->times.empty())
                continue;
            if (!wem::IsGlobalLoop(clip))
                return nullptr;
            loop = &clip;
        }
        return loop;
    }

    /// The keys @p clip shows fade @p f by: its own, or those of the loop that
    /// plays beside it, which @p from then is.
    const wem::SubTrack* trackIn(const wem::Clip& clip, std::size_t f,
                                 const wem::Clip*& from) const {
        const u32 channel = fades_[f].channel->id;
        const wem::SubTrack* own = wem::FindSubTrack(clip, channel);
        if (own != nullptr && !own->times.empty())
            return own;
        from = loops_[f];
        return from != nullptr ? wem::FindSubTrack(*from, channel) : nullptr;
    }

    f32 valueAt(const wem::Clip& clip, std::size_t f, f32 t) const {
        const LayerFade& fade = fades_[f];
        const wem::Clip* from = &clip;
        const wem::SubTrack* track = trackIn(clip, f, from);
        if (track == nullptr)
            return fade.rest;
        if (from != &clip && from->duration > 0.0f)
            t = std::fmod(t, from->duration);
        return KeyedAt(*track, fade.channel->valueType, fade.component, t);
    }

    void straighten(const wem::Clip& clip, f32 from, f32 to, int depth,
                    std::vector<f32>& times) const {
        constexpr f32 kNear = 1.0f / 128.0f;
        if (depth == 0 || to - from < 0.01f)
            return;
        const f32 middle = 0.5f * (from + to);
        const Value a = at(clip, from), b = at(clip, to), is = at(clip, middle);
        const auto bends = [](f32 x, f32 y, f32 z, f32 scale) {
            return std::abs(0.5f * (x + y) - z) > kNear * scale;
        };
        if (!bends(Encoded(a.colour), Encoded(b.colour), Encoded(is.colour), 1.0f) &&
            !bends(a.alpha, b.alpha, is.alpha, 1.0f) &&
            !bends(a.rim.opacity, b.rim.opacity, is.rim.opacity, 1.0f) &&
            !bends(Brightest(a.rim.color), Brightest(b.rim.color), Brightest(is.rim.color), 1.0f) &&
            !bends(a.gain, b.gain, is.gain, std::max(gain_, 1.0f)))
            return;
        straighten(clip, from, middle, depth - 1, times);
        times.push_back(middle);
        straighten(clip, middle, to, depth - 1, times);
    }

    const wem::Document& document_;
    const u32 model_;
    const nat::M3Standard& standard_;
    const std::vector<LayerFade> fades_;
    std::vector<f32> levels_;             ///< by fade
    std::vector<const wem::Clip*> loops_; ///< by fade, the one that alone drives it
    const f32 gain_;
    const std::array<f32, 2> glows_;
    const Sc2RimGlow* const rim_;
    const bool additive_;
    bool rimFades_ = false;
    bool paint_ = false;
    bool glow_ = false;
    bool cover_ = false;
    bool animated_ = false; ///< the model has an animation beside its loops
    std::optional<const wem::Clip*> owner_;
    bool oneLoop_ = false;
};

// --- a mask no one set of coordinates holds -------------------------------

/// Reads what a mask layer leaves of a surface at a point of its UV set.
class MaskSampler {
public:
    MaskSampler(const M3TextureLayer& layer, const tx::Texture& map)
        : layer_(layer), map_(map.copyAsFormat(tx::PixelFormat::RGBA8)), width_(map_.width()),
          height_(map_.height()) {
        wem::m3_uv::UvValues values;
        values.offset = layer.uvOffset.initValue;
        values.angle = layer.uvAngle.initValue.z;
        const Vector2f tiling = layer.uvTiling.initValue;
        values.tiling = {tiling.x != 0.0f ? tiling.x : 1.0f, tiling.y != 0.0f ? tiling.y : 1.0f};
        place_ = wem::m3_uv::MatrixOf(values);
        switch (layer.colorType) {
        case nat::M3ColorChannelSelect::Red:
            channel_ = 0;
            break;
        case nat::M3ColorChannelSelect::Green:
            channel_ = 1;
            break;
        case nat::M3ColorChannelSelect::Blue:
            channel_ = 2;
            break;
        default:
            break;
        }
    }

    f32 at(const Vector2f& uv) const {
        const auto texel = [](f32 along, u32 size, bool wraps) {
            const f32 in = wraps ? along - std::floor(along) : std::clamp(along, 0.0f, 1.0f);
            return std::min(static_cast<u32>(in * static_cast<f32>(size)), size - 1);
        };
        const auto along = [&](int row) {
            return place_.m[row][0] * uv.x + place_.m[row][1] * uv.y + place_.m[row][2];
        };
        const u32 x =
            texel(along(0), width_, nat::hasFlag(layer_.flags, nat::M3TextureLayerFlag::UVWrapX));
        const u32 y =
            texel(along(1), height_, nat::hasFlag(layer_.flags, nat::M3TextureLayerFlag::UVWrapY));
        const std::size_t texelAt = (static_cast<std::size_t>(y) * width_ + x) * 4 + channel_;
        const f32 shown =
            static_cast<f32>(map_.mipData(0)[texelAt]) / 255.0f * sc2layer::MapAlpha(layer_);
        const bool invert = nat::hasFlag(layer_.flags, nat::M3TextureLayerFlag::ColorInvert);
        return std::clamp((invert ? 1.0f - shown : shown) * sc2layer::Multiply(layer_) +
                              sc2layer::Add(layer_),
                          0.0f, 1.0f);
    }

private:
    const M3TextureLayer& layer_;
    const tx::Texture map_;
    u32 width_ = 0;
    u32 height_ = 0;
    std::size_t channel_ = 3;
    wem::Matrix3x2f place_;
};

/// The still masks of the blended surface on @p slot that do not lie as the
/// map they are to be composed into does, on another UV set or under one that
/// moves.
std::vector<PlacedLayer> MasksApart(const wem::Document& document,
                                    const wem::ProfileMaterialSet& set, u32 slot) {
    const wem::Material* material = MaterialOf(set, slot);
    const nat::M3Standard* standard = material != nullptr ? Sc2StandardOf(*material) : nullptr;
    const wem::CompositeBody* body = material != nullptr ? material->Common().composite() : nullptr;
    if (standard == nullptr || body == nullptr || !ShowsByMasks(*standard))
        return {};
    const std::vector<PlacedLayer> layers = PlacedLayersOf(*standard, *body);
    const auto lead = std::find_if(layers.begin(), layers.end(), [&](const PlacedLayer& layer) {
        return layer.channel != wem::SurfaceChannel::Coverage && UvSetOf(standard->*layer.layer);
    });
    if (lead == layers.end() || (lead->channel == wem::SurfaceChannel::Color && lead->which != 0))
        return {};
    const auto motion = [&](const PlacedLayer& layer) {
        return MotionOf(document, 0, set.profile, slot, material->Common(), layer.ordinal);
    };
    const std::vector<LayerFade> fades = FadesOf(document, 0, set, slot);
    std::vector<PlacedLayer> apart;
    for (const PlacedLayer& layer : layers) {
        const std::optional<u32> uvSet = UvSetOf(standard->*layer.layer);
        if (layer.channel == wem::SurfaceChannel::Coverage && uvSet && motion(layer).empty() &&
            (uvSet != UvSetOf(standard->*lead->layer) || !motion(*lead).empty()) &&
            std::none_of(fades.begin(), fades.end(),
                         [&](const LayerFade& fade) { return fade.ordinal == layer.ordinal; }))
            apart.push_back(layer);
    }
    return apart;
}

/// One face of a slot's sections, or the two of a quad, and how much each of
/// its passes shows there.
struct BandedFace {
    u32 mesh = 0;
    u32 section = 0;
    std::vector<u32> faces;
    f32 area = 0.0f;
    std::vector<f32> shown;
};

/// The faces of @p slot's sections, under @p masks, a list for each pass.
/// @p tells says of each whether a level a face holds what its masks do: most
/// of what they vary by is from face to face.
std::vector<BandedFace> FacesUnder(
    const wem::Model& model, u32 slot,
    const std::vector<std::vector<std::pair<u32, MaskSampler>>>& masks, std::vector<bool>& tells) {
    constexpr f32 kMostWithin = 0.4f, kLeastSpread = 0.2f;
    namespace geom = wem::geom;
    std::vector<BandedFace> faces;
    std::vector<f64> squares(masks.size()), betweens(masks.size()), sums(masks.size());
    std::vector<f32> least(masks.size(), 1.0f), most(masks.size(), 0.0f);
    f64 area = 0.0;
    geom::RenderMeshDesc desc;
    desc.attributes.push_back({geom::names::kPosition, utils::AttributeClass::Position});
    std::set<u32> uvSets;
    for (const auto& pass : masks)
        for (const auto& [uvSet, mask] : pass)
            uvSets.insert(uvSet);
    for (const u32 uvSet : uvSets)
        desc.attributes.push_back({geom::names::uv(uvSet), utils::AttributeClass::UV});
    const std::size_t stride = sizeof(Vector3f) + uvSets.size() * sizeof(Vector2f);

    for (u32 m = 0; m < model.meshes.size(); ++m) {
        const wem::Mesh& mesh = model.meshes[m];
        if (std::none_of(
                mesh.sections.begin(), mesh.sections.end(),
                [&](const wem::MeshSection& section) { return section.materialSlot == slot; }))
            continue;
        const geom::RenderMesh view = geom::BuildRenderMesh(mesh, desc);
        if (view.vertices.vertex_stride != stride ||
            view.triangleFace.size() * 3 != view.indices.size()) {
            tells.assign(masks.size(), false);
            return {};
        }
        // The two triangles of a quad are one face here: they share the edge
        // that is the longest of both.
        std::map<u32, std::size_t> placeOf;               // a face to its place in `faces`
        std::map<std::array<u32, 3>, std::size_t> quadOf; // a section and a longest edge to it
        for (const geom::RenderRange& range : view.ranges) {
            if (range.materialSlot != slot)
                continue;
            for (u32 t = range.firstIndex / 3; t < (range.firstIndex + range.indexCount) / 3; ++t) {
                const auto corner = [&](u32 c) {
                    return view.vertices.data.data() +
                           std::size_t{view.indices[t * 3 + c]} * stride;
                };
                std::array<Vector3f, 3> at;
                for (u32 c = 0; c < 3; ++c)
                    std::memcpy(&at[c], corner(c), sizeof(Vector3f));
                const Vector3f a{at[1].x - at[0].x, at[1].y - at[0].y, at[1].z - at[0].z};
                const Vector3f b{at[2].x - at[0].x, at[2].y - at[0].y, at[2].z - at[0].z};
                const Vector3f n{a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z,
                                 a.x * b.y - a.y * b.x};
                const f32 size = std::sqrt(n.x * n.x + n.y * n.y + n.z * n.z) * 0.5f;
                std::array<u32, 3> longest{range.section, 0, 0};
                f32 length = -1.0f;
                for (u32 c = 0; c < 3; ++c) {
                    const Vector3f& from = at[c];
                    const Vector3f& to = at[(c + 1) % 3];
                    const f32 square = (to.x - from.x) * (to.x - from.x) +
                                       (to.y - from.y) * (to.y - from.y) +
                                       (to.z - from.z) * (to.z - from.z);
                    if (square <= length)
                        continue;
                    length = square;
                    const u32 a0 = view.vertexToWemVertex[view.indices[t * 3 + c]];
                    const u32 b0 = view.vertexToWemVertex[view.indices[t * 3 + (c + 1) % 3]];
                    longest = {range.section, std::min(a0, b0), std::max(a0, b0)};
                }
                const u32 slotFace = view.triangleFace[t];
                auto place = placeOf.find(slotFace);
                if (place == placeOf.end()) {
                    const auto [quad, first] = quadOf.try_emplace(longest, faces.size());
                    if (first)
                        faces.push_back(
                            {m, range.section, {}, 0.0f, std::vector<f32>(masks.size())});
                    place = placeOf.emplace(slotFace, quad->second).first;
                    faces[quad->second].faces.push_back(slotFace);
                }
                BandedFace& face = faces[place->second];
                constexpr u32 kSteps = 6;
                constexpr f32 kPoints = static_cast<f32>(kSteps * (kSteps + 1) / 2);
                for (std::size_t p = 0; p < masks.size(); ++p) {
                    for (u32 i = 0; i < kSteps; ++i)
                        for (u32 j = 0; j + i < kSteps; ++j) {
                            const f32 u =
                                (static_cast<f32>(i) + 1.0f / 3.0f) / static_cast<f32>(kSteps);
                            const f32 v =
                                (static_cast<f32>(j) + 1.0f / 3.0f) / static_cast<f32>(kSteps);
                            f32 shown = 1.0f;
                            for (const auto& [uvSet, mask] : masks[p]) {
                                const std::size_t offset =
                                    sizeof(Vector3f) +
                                    sizeof(Vector2f) * static_cast<std::size_t>(std::distance(
                                                           uvSets.begin(), uvSets.find(uvSet)));
                                std::array<Vector2f, 3> uv;
                                for (u32 c = 0; c < 3; ++c)
                                    std::memcpy(&uv[c], corner(c) + offset, sizeof(Vector2f));
                                shown *= mask.at(
                                    {uv[0].x + (uv[1].x - uv[0].x) * u + (uv[2].x - uv[0].x) * v,
                                     uv[0].y + (uv[1].y - uv[0].y) * u + (uv[2].y - uv[0].y) * v});
                            }
                            face.shown[p] += shown * size / kPoints;
                            squares[p] += static_cast<f64>(shown) * shown * size / kPoints;
                        }
                }
                face.area += size;
            }
        }
    }
    for (BandedFace& face : faces) {
        area += face.area;
        for (std::size_t p = 0; p < masks.size(); ++p) {
            face.shown[p] /= std::max(face.area, 1e-12f);
            sums[p] += static_cast<f64>(face.shown[p]) * face.area;
            betweens[p] += static_cast<f64>(face.shown[p]) * face.shown[p] * face.area;
            least[p] = std::min(least[p], face.shown[p]);
            most[p] = std::max(most[p], face.shown[p]);
        }
    }
    for (std::size_t p = 0; p < masks.size(); ++p) {
        const f64 mean = sums[p] / std::max(area, 1e-12);
        const f64 varies = squares[p] / std::max(area, 1e-12) - mean * mean;
        const f64 within = (squares[p] - betweens[p]) / std::max(area, 1e-12);
        tells[p] = !masks[p].empty() && most[p] - least[p] >= kLeastSpread &&
                   within <= varies * kMostWithin;
    }
    return faces;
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

void PlaceSc2Projections(wem::Document& document, const Sc2SlotPasses& passes,
                         wem::Diagnostics& out) {
    const wem::ProfileId source =
        document.models.empty() ? wem::ProfileId::Count : SourceOf(document.models.front());
    if (source == wem::ProfileId::Count || document.carries(wem::ProfileId::Wc3Reforged) ||
        document.carries(wem::ProfileId::Wc3Definitive))
        return;
    wem::Model& model = document.models.front();
    wem::ProfileMaterialSet& set = *model.setFor(source);
    std::set<u32> drawn, projected, read, materials;
    for (const wem::Mesh& mesh : model.meshes)
        for (const wem::MeshSection& section : mesh.sections)
            if ((section.profiles & wem::ProfileBit(source)) != 0)
                drawn.insert(section.materialSlot);
    for (const u32 slot : drawn) {
        const auto held = passes.find(slot);
        std::set<u32> sets;
        for (const u32 pass : held != passes.end() ? held->second : std::vector<u32>{slot}) {
            const wem::Material* material = MaterialOf(set, pass);
            const nat::M3Standard* standard =
                material != nullptr ? Sc2StandardOf(*material) : nullptr;
            const wem::CompositeBody* body =
                material != nullptr ? material->Common().composite() : nullptr;
            if (standard == nullptr)
                continue;
            AddUvSetsRead(*standard, sets);
            const std::vector<PlacedLayer> layers =
                body != nullptr ? PlacedLayersOf(*standard, *body) : std::vector<PlacedLayer>{};
            if (std::any_of(layers.begin(), layers.end(), [&](const PlacedLayer& layer) {
                    return IsOnScreen(standard->*layer.layer);
                })) {
                projected.insert(slot);
                materials.insert(MaterialIndexOf(set, pass));
            }
        }
        if (projected.count(slot) != 0)
            read.insert(sets.begin(), sets.end());
    }
    // The file's geosets hold two sets.
    const u32 uvSet = read.count(0) == 0 ? 0 : 1;
    if (projected.empty() || read.count(uvSet) != 0)
        return;
    for (wem::Mesh& mesh : model.meshes)
        ProjectOnScreen(mesh, projected, uvSet);
    for (const u32 index : materials) {
        wem::Material& material = set.materials[index];
        nat::M3Standard placed = EditableStandard(material);
        wem::CompositeBody& body = *material.InitCommon().composite();
        for (const PlacedLayer& layer : PlacedLayersOf(placed, body)) {
            if (!IsOnScreen(placed.*layer.layer))
                continue;
            (placed.*layer.layer)->uvMapping = uvSet == 0 ? nat::M3UVMappingMode::ExplicitUV0
                                                          : nat::M3UVMappingMode::ExplicitUV1;
            body.layers[layer.ordinal].input.uvSet = uvSet;
        }
        SetStandard(material, std::move(placed));
    }
    out.info(wem::DiagCode::LossyKindConversion,
             std::to_string(materials.size()) +
                 " StarCraft II surface(s) wear maps laid over the screen, which are laid over the "
                 "mesh as the game's camera sees it",
             wem::ElementRef(wem::ElementKind::Document, 0), wem::ProfileId::Wc3Reforged);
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
                return FollowLayers(target, kept, cut[c].place);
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

void BandSc2Masks(wem::Document& document, Sc2SlotPasses& passes, io::IContentProvider* provider,
                  wem::Diagnostics& out) {
    constexpr f32 kLevels = 4.0f;
    constexpr std::size_t kMostBands = 8;
    const wem::ProfileId source =
        document.models.empty() ? wem::ProfileId::Count : SourceOf(document.models.front());
    if (source == wem::ProfileId::Count || document.carries(wem::ProfileId::Wc3Reforged) ||
        document.carries(wem::ProfileId::Wc3Definitive))
        return;
    ExportTextureCache cache(document, provider);
    wem::Model& model = document.models.front();
    std::set<u32> drawn;
    for (const wem::Mesh& mesh : model.meshes)
        for (const wem::MeshSection& section : mesh.sections)
            if ((section.profiles & wem::ProfileBit(source)) != 0)
                drawn.insert(section.materialSlot);

    u32 banded = 0;
    std::map<std::pair<u32, std::set<u32>>, u32>
        without; // a material and its masks to the one free of them
    for (const u32 slot : drawn) {
        const auto held = passes.find(slot);
        const std::vector<u32> before =
            held != passes.end() ? held->second : std::vector<u32>{slot};
        std::vector<std::set<u32>> ordinals(before.size());
        std::vector<std::vector<std::pair<u32, MaskSampler>>> masks(before.size());
        for (std::size_t p = 0; p < before.size(); ++p) {
            const wem::ProfileMaterialSet& set = *model.setFor(source);
            for (const PlacedLayer& mask : MasksApart(document, set, before[p])) {
                const std::optional<M3TextureLayer>& layer =
                    Sc2StandardOf(*MaterialOf(set, before[p]))->*mask.layer;
                const tx::Texture* map = layer->colorType != nat::M3ColorChannelSelect::RGB
                                             ? cache.Decode(layer->texturePath)
                                             : nullptr;
                if (map == nullptr || map->width() == 0 || map->height() == 0)
                    continue;
                ordinals[p].insert(mask.ordinal);
                masks[p].emplace_back(*UvSetOf(layer), MaskSampler(*layer, *map));
            }
        }
        if (std::all_of(masks.begin(), masks.end(), [](const auto& pass) { return pass.empty(); }))
            continue;
        std::vector<bool> tells(before.size(), false);
        const std::vector<BandedFace> faces = FacesUnder(model, slot, masks, tells);
        std::map<std::vector<u32>, std::vector<const BandedFace*>>
            bands; // each pass's level to the faces at it
        for (const BandedFace& face : faces) {
            std::vector<u32> levels(before.size(), static_cast<u32>(kLevels));
            for (std::size_t p = 0; p < before.size(); ++p)
                if (tells[p])
                    levels[p] = static_cast<u32>(std::lround(face.shown[p] * kLevels));
            bands[levels].push_back(&face);
        }
        if (bands.size() < 2 || bands.size() > kMostBands)
            continue;

        ++banded;
        std::map<std::pair<std::size_t, u32>, u32>
            slotOf; // a pass at a level to the slot that shows it
        const auto passAt = [&](std::size_t p, u32 level) {
            const auto [made, fresh] = slotOf.try_emplace({p, level});
            if (!fresh)
                return made->second;
            const u32 like = before[p];
            const u32 pass = made->second = AddSlotLike(model, like, " (band)");
            wem::ProfileMaterialSet& set = *model.setFor(source);
            const u32 material = MaterialIndexOf(set, like);
            wem::Material free = set.materials[material];
            nat::M3Standard kept = EditableStandard(free);
            std::set<u32> keep;
            for (u32 ordinal = 0; ordinal < free.Common().composite()->layers.size(); ++ordinal)
                if (ordinals[p].count(ordinal) == 0)
                    keep.insert(ordinal);
            for (const PlacedLayer& layer : PlacedLayersOf(kept, *free.Common().composite()))
                if (ordinals[p].count(layer.ordinal) != 0)
                    (kept.*layer.layer).reset();
            SetStandard(free, std::move(kept));
            const std::vector<u32> place = KeepLayers(free.InitCommon(), keep);
            const auto [bare, first] = without.try_emplace({material, ordinals[p]},
                                                           static_cast<u32>(set.materials.size()));
            if (first)
                set.materials.push_back(std::move(free));
            std::fill(set.slotBindings[pass].byLook.begin(), set.slotBindings[pass].byLook.end(),
                      bare->second);
            const std::vector<wem::MaterialFeature> features =
                set.materials[bare->second].Common().features;
            CloneSlotChannels(document, 0, like, pass, [&](wem::TrackTarget& target) {
                return FollowLayers(target, features, place);
            });
            if (static_cast<f32>(level) < kLevels)
                AddPassWeight(document, 0, pass, source, static_cast<f32>(level) / kLevels);
            return pass;
        };
        for (const auto& [levels, at] : bands) {
            std::vector<u32> after;
            for (std::size_t p = 0; p < before.size(); ++p)
                if (!tells[p])
                    after.push_back(before[p]);
                else if (levels[p] != 0)
                    after.push_back(passAt(p, levels[p]));
            const u32 band = AddSlotLike(model, slot, " (band)");
            std::map<std::pair<u32, u32>, u32>
                sectionOf; // a mesh's section to its part in this band
            for (const BandedFace* face : at) {
                wem::Mesh& mesh = model.meshes[face->mesh];
                const auto [made, fresh] = sectionOf.try_emplace({face->mesh, face->section});
                if (fresh) {
                    made->second = static_cast<u32>(mesh.sections.size());
                    wem::MeshSection part = mesh.sections[face->section];
                    part.materialSlot = band;
                    if (after.empty())
                        part.profiles &= ~LeaveOutMask(wem::ProfileId::Count);
                    mesh.sections.push_back(std::move(part));
                    wem::CloneSectionChannels(document, 0, face->mesh, face->section, made->second);
                }
                for (const u32 f : face->faces)
                    mesh.editFaceSections()[f] = made->second;
            }
            if (!after.empty())
                passes[band] = std::move(after);
        }
        LeaveOutSections(model, LeaveOutMask(wem::ProfileId::Count),
                         [&](u32 worn) { return worn == slot; });
    }
    if (banded != 0)
        out.info(wem::DiagCode::LossyKindConversion,
                 std::to_string(banded) + " StarCraft II surface(s) are cut by the level of a mask "
                                          "that does not lie as their maps do",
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

nat::M3Standard AtSc2FadeLevels(const wem::Document& document, u32 mi,
                                const wem::ProfileMaterialSet& set, u32 material) {
    nat::M3Standard held = *Sc2StandardOf(set.materials[material]);
    const wem::CompositeBody* body = set.materials[material].Common().composite();
    if (body == nullptr)
        return held;
    const auto levels = FadeLevelsOf(document, mi, set, material);
    for (const PlacedLayer& at : PlacedLayersOf(held, *body)) {
        M3TextureLayer& layer = *(held.*at.layer);
        const auto raise = [&](wem::Channel channel, auto&& to) {
            if (const auto level = levels.find({at.ordinal, channel}); level != levels.end())
                to(level->second);
        };
        raise(wem::Channel::Weight, [&](f32 level) { layer.rgbMultiply.initValue = level; });
        raise(wem::Channel::Alpha, [&](f32 level) { layer.mapAlpha.initValue = level; });
        raise(wem::Channel::Color,
              [&](f32 level) { layer.color.initValue.a = color::UnitToByte(level); });
    }
    return held;
}

Sc2RimGlow::Rim Sc2RimGlow::at(f32 strength) const {
    const auto added = [strength](f32 light, f32 under) {
        const f32 held = std::clamp(under, 0.0f, 1.0f);
        return std::max(color::SrgbToLinear(held + light * strength) - color::SrgbToLinear(held),
                        0.0f);
    };
    const Vector3f light{added(glow.x, paint.x), added(glow.y, paint.y), added(glow.z, paint.z)};
    const f32 peak = Brightest(light);
    Rim rim;
    rim.opacity = std::clamp(peak, dark, 1.0f);
    // A dim glow is a bright one laid on thinly: at full strength it would
    // darken what it is added to. Past 1 its hue is kept, for it would bleach.
    const f32 scale = 1.0f / std::max({peak, rim.opacity, 1e-6f});
    rim.color = {light.x * scale, light.y * scale, light.z * scale};
    return rim;
}

std::array<f32, 2> UsualSc2Glows(const wem::Document& document, u32 mi,
                                 const wem::ProfileMaterialSet& set, u32 material) {
    constexpr u32 kSamples = 16; // of a clip
    std::array<f32, 2> usual = {1.0f, 1.0f};
    u32 slot = 0;
    while (slot < set.slotBindings.size() && MaterialIndexOf(set, slot) != material)
        ++slot;
    if (slot == set.slotBindings.size())
        return usual;
    const SlotFades fades(document, mi, set, slot, 0.0f, usual);
    std::array<std::vector<std::pair<f32, f32>>, 2> seen; // strength, for how long
    f32 whole = 0.0f;
    for (const wem::Clip& clip : document.clips) {
        if (clip.model != mi || !fades.playsIn(clip) || clip.duration <= 0.0f)
            continue;
        const f32 step = clip.duration / static_cast<f32>(kSamples);
        for (u32 s = 0; s < kSamples; ++s) {
            const std::array<f32, 2> glows =
                fades.glowsAt(clip, (static_cast<f32>(s) + 0.5f) * step);
            for (std::size_t e = 0; e < seen.size(); ++e)
                seen[e].emplace_back(glows[e], step);
        }
        whole += clip.duration;
    }
    for (std::size_t e = 0; e < seen.size(); ++e) {
        std::sort(seen[e].begin(), seen[e].end());
        f32 passed = 0.0f;
        for (const auto& [strength, time] : seen[e]) {
            passed += time;
            if (passed >= 0.5f * whole) {
                usual[e] = strength;
                break;
            }
        }
    }
    return usual;
}

void CrossSc2LayerFades(wem::Document& document, wem::Diagnostics& out, wem::ProfileId into,
                        const Sc2GlowShares& glows, const Sc2RimGlows& rims) {
    for (u32 mi = 0; mi < document.models.size(); ++mi) {
        wem::Model& model = document.models[mi];
        const wem::ProfileId source = SourceOf(model);
        if (source == wem::ProfileId::Count)
            continue;
        const wem::ProfileMaterialSet& set = *model.setFor(source);
        const wem::ProfileMaterialSet* derived =
            into != wem::ProfileId::Count && wem::IsWc3Hd(into) ? model.setFor(into) : nullptr;
        std::set<u32> faded;
        for (u32 slot = 0; slot < set.slotBindings.size(); ++slot)
            if (!FadesOf(document, mi, set, slot).empty())
                faded.insert(slot);
        // An earlier crossing's, whose levels the maps may no longer be at.
        if (into != wem::ProfileId::Count)
            DropSc2Tracks(document, mi, [&](const wem::TrackTarget& target) {
                return target.kind == wem::TrackTarget::Kind::MaterialLayer &&
                       target.material.profile == into && faded.count(target.material.slot) != 0 &&
                       (target.channel == wem::Channel::Emissive ||
                        (target.sub == wem::kWholeMaterial &&
                         (target.channel == wem::Channel::Color ||
                          target.channel == wem::Channel::Alpha)));
            });
        std::vector<wem::AnimChannel> made;
        u32 nextId = model.animChannels.nextFreeId();
        for (const u32 slot : faded) {
            f32 gain = 0.0f;
            const wem::Material* worn = derived != nullptr ? MaterialOf(*derived, slot) : nullptr;
            if (const wem::PbrDeferredBody* body = worn != nullptr ? worn->Common().pbr() : nullptr)
                if (const wem::TextureInput* glow = body->find(wem::PbrSlot::Emissive);
                    glow != nullptr && glow->hasTexture())
                    gain = std::max(
                        {body->emissiveFactor.x, body->emissiveFactor.y, body->emissiveFactor.z});
            const auto shares = glows.find({mi, MaterialIndexOf(set, slot)});
            const auto rimmed = rims.find({mi, MaterialIndexOf(set, slot)});
            const Sc2RimGlow* rim = rimmed != rims.end() ? &rimmed->second : nullptr;
            if (rim != nullptr)
                DropSc2Tracks(document, mi, [&](const wem::TrackTarget& target) {
                    return target.kind == wem::TrackTarget::Kind::MaterialFeature &&
                           target.material.profile == into && target.material.slot == slot &&
                           target.sub == rim->feature;
                });
            const nat::M3Standard& standard = *Sc2StandardOf(*MaterialOf(set, slot));
            const std::array<f32, 2> alone = {IsTeamOp(standard.emissiveBlendMode1) ? 0.0f : 1.0f,
                                              IsTeamOp(standard.emissiveBlendMode2) ? 0.0f : 1.0f};
            const SlotFades fades(document, mi, set, slot, gain,
                                  shares != glows.end() ? shares->second : alone, rim);

            const auto channelFor = [&](wem::Channel channel, u32 sub, wem::geom::AttrType type,
                                        wem::TrackTarget::Kind kind =
                                            wem::TrackTarget::Kind::MaterialLayer) {
                wem::AnimChannel& added = made.emplace_back();
                added.id = nextId++;
                added.target.kind = kind;
                added.target.material.profile = into != wem::ProfileId::Count ? into : source;
                added.target.material.slot = slot;
                added.target.sub = sub;
                added.target.channel = channel;
                added.valueType = type;
                return added.id;
            };
            constexpr u32 kNone = wem::kInvalidIndex;
            const u32 colour = fades.colours()
                                   ? channelFor(wem::Channel::Color, wem::kWholeMaterial,
                                                wem::geom::AttrType::F32x3)
                                   : kNone;
            const u32 alpha = fades.showsBy() ? channelFor(wem::Channel::Alpha, wem::kWholeMaterial,
                                                           wem::geom::AttrType::F32)
                                              : kNone;
            const u32 emissive =
                fades.gains() ? channelFor(wem::Channel::Emissive, 0, wem::geom::AttrType::F32)
                              : kNone;
            constexpr auto kFeature = wem::TrackTarget::Kind::MaterialFeature;
            const u32 rimColour = fades.rims()
                                      ? channelFor(wem::Channel::Color, rim->feature,
                                                   wem::geom::AttrType::F32x3, kFeature)
                                      : kNone;
            const u32 rimAlpha = fades.rims() ? channelFor(wem::Channel::Alpha, rim->feature,
                                                           wem::geom::AttrType::F32, kFeature)
                                              : kNone;
            if (colour == kNone && alpha == kNone && emissive == kNone && rimAlpha == kNone)
                continue;
            for (wem::Clip& clip : document.clips) {
                if (clip.model != mi || !fades.playsIn(clip))
                    continue;
                const std::vector<f32> times = fades.timesIn(clip);
                std::vector<f32> colours, alphas, gains, rimColours, rimAlphas;
                for (const f32 time : times) {
                    const SlotFades::Value value = fades.at(clip, time);
                    colours.insert(colours.end(), 3, SlotFades::Encoded(value.colour));
                    alphas.push_back(value.alpha);
                    gains.push_back(value.gain);
                    const Vector3f& edge = value.rim.color;
                    rimColours.insert(rimColours.end(), {edge.x, edge.y, edge.z});
                    rimAlphas.push_back(value.rim.opacity);
                }
                const std::size_t container = fades.containerIn(clip);
                if (clip.containers.empty())
                    clip.containers.emplace_back();
                const auto track = [&](u32 id, const std::vector<f32>& values) {
                    if (id == kNone)
                        return;
                    wem::SubTrack sub;
                    sub.channel = id;
                    sub.interp = wem::Interpolation::Linear;
                    sub.times = times;
                    const auto* bytes = reinterpret_cast<const u8*>(values.data());
                    sub.values.assign(bytes, bytes + values.size() * sizeof(f32));
                    clip.containers[container].subTracks.push_back(std::move(sub));
                };
                track(colour, colours);
                track(alpha, alphas);
                track(emissive, gains);
                track(rimColour, rimColours);
                track(rimAlpha, rimAlphas);
            }
        }
        DropPassWeights(document, mi);
        const std::size_t crossed = made.size();
        for (wem::AnimChannel& channel : made)
            model.animChannels.add(std::move(channel));
        if (crossed != 0)
            out.info(wem::DiagCode::LossyKindConversion,
                     std::to_string(crossed) +
                         " StarCraft II layer fade(s) cross as geoset colour or alpha, or as the "
                         "layer's emissive gain or rim",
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
