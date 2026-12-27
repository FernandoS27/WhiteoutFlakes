#include "sc2_corn_build.h"

#include "baked_texture.h"
#include "sc2_corn_fields.h"
#include "sc2_corn_gains.h"
#include "sc2_corn_lanes.h"
#include "sc2_corn_sheet.h"
#include "sc2_corn_writer.h"
#include "sc2_ribbon_writer.h"
#include "texture_bakes.h"
#include "texture_codec.h"
#include "texture_io.h"

#include "io/m3/m3_billboard.h"
#include "io/wem/wem_export.h"
#include "renderer/particle/base/emitter_desc.h"
#include "renderer/particle/particle_adapters.h"
#include "renderer/ribbon/ribbon_desc.h"
#include "whiteout/flakes/content_provider.h"
#include "whiteout/flakes/util/path_utf8.h"

#include <whiteout/models/m3/structures/base.h>
#include <whiteout/models/wem/anim/channel.h>
#include <whiteout/models/wem/anim/clip.h>
#include <whiteout/models/wem/anim/crossing.h>
#include <whiteout/models/wem/anim/pose.h>
#include <whiteout/models/wem/anim/rests.h>
#include <whiteout/models/wem/anim/track_read.h>
#include <whiteout/models/wem/native/m3_material.h>
#include <whiteout/models/wem/nodes/emitters.h>
#include <whiteout/models/wem/retarget.h>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <array>
#include <functional>
#include <iterator>
#include <map>
#include <memory>
#include <numeric>
#include <optional>
#include <set>
#include <tuple>

namespace whiteout::flakes {

namespace wem = ::whiteout::models::wem;

namespace {

namespace nat = ::whiteout::models::wem::native;
namespace tx = ::whiteout::textures;
using P = wem::Sc2ParticleProperty;
using R = wem::Sc2RibbonProperty;
constexpr u32 kNone = 0xFFFFFFFFu;
/// No bone either: the model's origin (`Planned::bone`).
constexpr u32 kOrigin = kNone - 1;

u32 Sub(P p, u32 element = 0) {
    return wem::EmitterPropertySub(static_cast<u32>(p), element);
}

u32 Sub(R r, u32 element = 0) {
    return wem::EmitterPropertySub(static_cast<u32>(r), element);
}

std::string FileSafe(const std::string& name) {
    std::string out;
    for (const char c : name) {
        const unsigned char u = static_cast<unsigned char>(c);
        if (std::isalnum(u) != 0 && u < 0x80)
            out += static_cast<char>(std::tolower(u));
        else if (!out.empty() && out.back() != '_')
            out += '_';
    }
    while (!out.empty() && out.back() == '_')
        out.pop_back();
    return out;
}

/// @p staged with the staging's ×100 undone by the table that applied it, so a
/// field the library starts scaling is undone here too (§3.3).
template <class Payload>
Payload InSimUnits(const Payload& staged) {
    wem::NodePayload payload = staged;
    wem::RescaleNodePayload(payload, 1.0f / kSc2CornSimUnit);
    return std::get<Payload>(std::move(payload));
}

} // namespace

renderer::effects::Sc2ParticleEmitterConfig Sc2CornConfig(const wem::Sc2ParticleEmitterPayload& staged) {
    const wem::Sc2ParticleEmitterPayload e = InSimUnits(staged);
    renderer::effects::Sc2ParticleEmitterConfig c;
    c.flags = e.flags;
    c.additionalFlags = e.additionalFlags;
    c.rotationFlags = e.rotationFlags;
    c.forces = static_cast<u32>(e.localForces) | (static_cast<u32>(e.worldForces) << 16);
    c.forcesFallback = static_cast<u32>(e.localForcesFallback) | (static_cast<u32>(e.worldForcesFallback) << 16);
    c.emitShape = static_cast<u8>(e.emitterShape);
    c.velocityType = static_cast<u32>(e.velocityType);
    c.maxParticles = e.maxParticles;
    c.lodReduce = static_cast<u8>(e.lodReduce);
    c.lodCut = static_cast<u8>(e.lodCut);
    c.slotBones = {0};
    c.squirt.resize(1);
    c.sizeRandom = e.sizeRandomEnable != 0;
    c.rotationRandom = e.rotationRandomEnable != 0;
    c.colorRandom = e.colorRandomEnable != 0;
    // The record's first group (`pitch*`) drives yaw (RE §11.5).
    const wem::Sc2Variation* waves[9] = {&e.pitch, &e.yaw,      &e.speed,      &e.size,    &e.alpha,
                                         &e.color, &e.rotation, &e.horizontal, &e.vertical};
    for (int k = 0; k < 9; ++k)
        c.overlayType[k] = static_cast<u32>(waves[k]->type);
    c.drag = e.drag;
    c.mass = e.mass;
    c.massRandom = e.massRandom;
    c.gravity3 = {std::bit_cast<f32>(e.gravityX), std::bit_cast<f32>(e.gravityY), e.gravity};
    c.bounce = e.bounce;
    c.friction = e.friction;
    c.collisionDieBounce = e.collisionDieBounce;
    c.killRadius = e.killRadius; // compared with the SQUARED distance (RE §17.7)
    c.windMultiplier = e.windMultiplier;
    c.noiseAmplitude = e.noiseAmplitude;
    c.noiseFrequency = e.noiseFrequency;
    c.noiseCoherence = e.noiseCoherence;
    c.noiseEdge = e.noiseEdge;
    c.instanceType = static_cast<u8>(e.instanceType);
    c.midTime[0] = e.sizeMidTime;
    c.midTime[1] = e.colorMidTime;
    c.midTime[2] = e.alphaMidTime;
    c.midTime[3] = e.rotationMidTime;
    c.midHold[0] = e.sizeMidHoldTime;
    c.midHold[1] = e.colorMidHoldTime;
    c.midHold[2] = e.alphaMidHoldTime;
    c.midHold[3] = e.rotationMidHoldTime;
    c.sizeSmoothing = static_cast<u8>(e.sizeSmoothing);
    c.colorSmoothing = static_cast<u8>(e.colorSmoothing);
    c.rotationSmoothing = static_cast<u8>(e.rotationSmoothing);
    c.flipbookMidTime = e.flipbookMidTime;
    c.flipbookColumns = e.flipbookColumns;
    c.flipbookRows = e.flipbookRows;
    c.flipbookColumnFraction = e.flipbookColumnFraction;
    c.flipbookRowFraction = e.flipbookRowFraction;
    c.flipbookStartInit = e.flipbookStartInitIndex;
    c.flipbookStartStop = e.flipbookStartStopIndex;
    c.flipbookEndInit = e.flipbookEndInitIndex;
    c.tailLength = e.tailLength;
    c.instanceAngle = e.instanceAngle;
    c.instanceDistance = e.instanceDistance;
    c.collisionSpawnIndex = e.collisionSpawn != wem::kInvalidNode ? 0 : -1;
    c.collisionSpawnMin = e.collisionSpawnMin;
    c.collisionSpawnMax = e.collisionSpawnMax;
    c.collisionSpawnChance = e.collisionSpawnChance;
    c.collisionSpawnEnergy = e.collisionSpawnEnergy;
    c.trailLinkIndex = e.trailLink != wem::kInvalidNode ? 0 : -1;
    c.trailChance = e.trailChance;
    c.splatProjectorIndex = e.splatProjector != wem::kInvalidNode ? 0 : -1;
    c.splatChance = e.splatChance;
    c.modelOrientPreset = e.modelOrientation;
    c.modelOrientVariant = e.modelOrientationVariant;
    for (const wem::AssetKey& model : e.models)
        c.modelPaths.push_back(model.path);
    return c;
}

namespace {

const wem::AnimChannel* ChannelFor(const wem::Model& model, u32 node, u32 sub) {
    for (const wem::AnimChannel& channel : model.animChannels.channels)
        if (channel.target.kind == wem::TrackTarget::Kind::Node && channel.target.node == node &&
            channel.target.channel == wem::Channel::EmitterProperty && channel.target.sub == sub)
            return &channel;
    return nullptr;
}

/// The largest value @p property takes over every clip, seeded at zero, its
/// @p rest where a clip keys nothing.
f32 PeakOf(const wem::Document& doc, u32 model, u32 node, P property, f32 rest) {
    f32 peak = std::max(rest, 0.0f);
    const wem::AnimChannel* channel = ChannelFor(doc.models[model], node, Sub(property));
    if (channel == nullptr)
        return peak;
    for (const wem::Clip& clip : doc.clips) {
        if (clip.model != model)
            continue;
        const wem::SubTrack* sub = wem::FindSubTrack(clip, channel->id);
        if (sub == nullptr || !sub->wellSized(channel->valueType))
            continue;
        const std::size_t stride = wem::ValuesPerKey(sub->interp) * sizeof(f32);
        for (std::size_t k = 0; k < sub->times.size(); ++k) {
            f32 v = 0.0f;
            std::memcpy(&v, sub->values.data() + k * stride, sizeof(f32));
            peak = std::max(peak, v);
        }
    }
    return peak;
}

bool LivesAtRandom(const wem::Sc2ParticleEmitterPayload& e) {
    return (e.additionalFlags & static_cast<u32>(::whiteout::m3::ParticleAdditionalFlag::LifespanRandomize)) != 0;
}

/// `SimulateInit`'s budget: the peak of the lifetime track the pre-roll reads
/// (`lifetimeRandom` under LifespanRandomize, RE §15.4).
f32 PreRollBudget(const wem::Document& doc, u32 model, u32 node, const wem::Sc2ParticleEmitterPayload& e) {
    return LivesAtRandom(e) ? PeakOf(doc, model, node, P::LifetimeRandom, e.lifetimeRandom.initValue)
                            : PeakOf(doc, model, node, P::Lifetime, e.lifetime.initValue);
}

/// The squirt keys of @p node's own `squirtAmount` in the source, by the
/// staged clip each source clip became: every container's keys, the amount
/// read back signed as the runtime reads it (RE §16.31).
std::map<u32, Sc2SquirtKeyTimes> SquirtKeys(const wem::Document& source, u32 model, u32 node,
                                            const std::vector<u32>& clipMap) {
    std::map<u32, Sc2SquirtKeyTimes> out;
    const wem::AnimChannel* channel = ChannelFor(source.models[model], node, Sub(P::SquirtAmount));
    if (channel == nullptr)
        return out;
    const bool integer = channel->valueType == wem::geom::AttrType::U32;
    for (u32 c = 0; c < source.clips.size() && c < clipMap.size(); ++c) {
        const wem::Clip& clip = source.clips[c];
        if (clip.model != model || clipMap[c] == kNone)
            continue;
        Sc2SquirtKeyTimes& keys = out[clipMap[c]];
        for (const wem::SubTrackContainer& container : clip.containers) {
            for (const wem::SubTrack& sub : container.subTracks) {
                if (sub.channel != channel->id || !sub.wellSized(channel->valueType))
                    continue;
                const std::size_t stride = wem::ValuesPerKey(sub.interp) * 4;
                for (std::size_t k = 0; k < sub.times.size(); ++k) {
                    f32 amount = 0.0f;
                    if (integer) {
                        u32 bits = 0;
                        std::memcpy(&bits, sub.values.data() + k * stride, 4);
                        amount = static_cast<f32>(static_cast<i16>(static_cast<u16>(bits)));
                    } else {
                        std::memcpy(&amount, sub.values.data() + k * stride, 4);
                    }
                    if (amount > 0.0f)
                        keys.keys.emplace_back(sub.times[k], amount);
                }
            }
        }
    }
    return out;
}

/// The source's clip each staged clip came from, by model and order: the
/// staging keeps clips in place.
std::vector<u32> MapClips(const wem::Document& source, const wem::Document& staged) {
    std::vector<u32> out(source.clips.size(), kNone);
    if (source.clips.size() == staged.clips.size()) {
        for (u32 c = 0; c < source.clips.size(); ++c)
            if (source.clips[c].name == staged.clips[c].name && source.clips[c].model == staged.clips[c].model)
                out[c] = c;
        return out;
    }
    std::vector<bool> taken(staged.clips.size(), false);
    for (u32 c = 0; c < source.clips.size(); ++c) {
        for (u32 s = 0; s < staged.clips.size(); ++s) {
            if (!taken[s] && staged.clips[s].name == source.clips[c].name &&
                staged.clips[s].model == source.clips[c].model) {
                out[c] = s;
                taken[s] = true;
                break;
            }
        }
    }
    return out;
}

/// The StarCraft II material a slot draws in @p model of the source.
const nat::M3Material* SlotMaterial(const wem::Model& model, u32 slot, std::string& refusal) {
    const wem::ProfileMaterialSet* set = model.setFor(wem::ProfileId::Sc2);
    if (set == nullptr)
        set = model.setFor(wem::ProfileId::Heroes);
    if (set == nullptr || slot >= set->slotBindings.size()) {
        refusal = "its material is not a StarCraft II one";
        return nullptr;
    }
    const u32 look = set->slotBindings[slot].bound(set->defaultLook) ? set->defaultLook : 0;
    if (!set->slotBindings[slot].bound(look) || set->slotBindings[slot].byLook[look] >= set->materials.size()) {
        refusal = "its material slot is unbound";
        return nullptr;
    }
    const wem::Material& material = set->materials[set->slotBindings[slot].byLook[look]];
    const auto* m3 = std::get_if<nat::M3Material>(&material.Native());
    if (m3 == nullptr)
        refusal = "its material is not a StarCraft II one";
    return m3;
}

/// @p m3's standard form, or null with why it has none.
const nat::M3Standard* StandardOf(const nat::M3Material* m3, std::string& refusal) {
    if (m3 == nullptr)
        return nullptr;
    if (const auto* standard = std::get_if<nat::M3Standard>(&m3->body))
        return standard;
    if (m3->restoredStandard)
        return &*m3->restoredStandard;
    if (std::holds_alternative<nat::M3Displacement>(m3->body)) {
        refusal = "it bends the scene behind the rest of a composite";
        return nullptr;
    }
    refusal = "its material is of a kind a billboard cannot draw";
    return nullptr;
}

/// What slot @p slot of the source's @p model draws: its standard material, the
/// distortion it is, or each section of a composite in order, all at the composite's priority.
/// Empty, with the reason, where nothing can.
std::vector<Sc2MaterialSection> SectionsOf(const wem::Model& model, u32 slot, std::string& refusal,
                                           std::vector<std::string>& notes) {
    std::vector<Sc2MaterialSection> out;
    const nat::M3Material* m3 = SlotMaterial(model, slot, refusal);
    const auto* composite = m3 != nullptr ? std::get_if<nat::M3Composite>(&m3->body) : nullptr;
    if (composite == nullptr) {
        if (const auto* bends = m3 != nullptr ? std::get_if<nat::M3Displacement>(&m3->body) : nullptr)
            out.push_back(Sc2DistortionSection(*bends));
        else if (const nat::M3Standard* standard = StandardOf(m3, refusal))
            out.push_back({*standard, std::nullopt});
        return out;
    }
    refusal = "its material is a composite of nothing";
    for (const nat::M3CompositeSection& section : composite->sections) {
        std::string why;
        const nat::M3Standard* standard = StandardOf(SlotMaterial(model, section.materialIndex, why), why);
        if (standard == nullptr) {
            refusal = why;
            notes.push_back("a section of its composite is left out: " + why);
            continue;
        }
        out.push_back({*standard, section.mapMultiplier});
        out.back().material.priority = static_cast<i32>(composite->priority);
    }
    return out;
}

/// How far a quad of @p e's looks up: its normal's part along the sky, 0 for one
/// that turns to the camera. @p emitter is its emitter's own.
f32 SkyOf(const wem::Sc2ParticleEmitterPayload& e, f32 emitter) {
    switch (static_cast<renderer::particle::sc2::InstanceType>(e.instanceType)) {
    case renderer::particle::sc2::InstanceType::TerrainOriented:
    case renderer::particle::sc2::InstanceType::TerrainDirOriented:
        return 1.0f;
    case renderer::particle::sc2::InstanceType::EmitterOriented:
        return emitter;
    case renderer::particle::sc2::InstanceType::FaceWorldDir: {
        const f32 length = e.instanceAngle.length();
        return length > 0.0f ? std::fabs(e.instanceAngle.z) / length : 0.0f;
    }
    default:
        return 0.0f;
    }
}

/// The system whose properties node @p n draws with: what it copies, or itself.
u32 OwnerOf(const wem::Model& model, u32 n) {
    const auto& self = std::get<wem::Sc2ParticleEmitterPayload>(model.nodes.nodes[n].payload);
    return self.isCopy() && self.copyOf < model.nodes.size() ? self.copyOf : n;
}

/// Whether @p e fills its pool, by the peaks of its rate, its squirt and its
/// life: what of it the emitter on @p node may have at once, by its share of
/// the rate where `PARC` copies fill the same one (`PlanSpawnBatch`).
void PlanPool(const wem::Document& doc, u32 model, u32 node, u32 owner, const wem::Sc2ParticleEmitterPayload& e,
              const std::map<u32, Sc2SquirtKeyTimes>& squirts, Sc2CornEmitter& out) {
    const f32 life = PeakOf(doc, model, owner, P::Lifetime, e.lifetime.initValue);
    const f32 other = LivesAtRandom(e) ? PeakOf(doc, model, owner, P::LifetimeRandom, e.lifetimeRandom.initValue) : life;
    f32 burst = 0.0f;
    for (const auto& [clip, squirt] : squirts)
        for (const auto& [time, amount] : squirt.keys)
            burst = std::max(burst, amount);
    f32 rate = 0.0f;
    f32 own = 0.0f;
    const auto& nodes = doc.models[model].nodes.nodes;
    for (u32 n = 0; n < nodes.size(); ++n) {
        if (nodes[n].kind != wem::NodeKind::Sc2ParticleEmitter || nodes[n].removed || OwnerOf(doc.models[model], n) != owner)
            continue;
        const auto& copy = std::get<wem::Sc2ParticleEmitterPayload>(nodes[n].payload);
        const f32 peak = PeakOf(doc, model, n, P::EmissionRate, copy.emissionRate.initValue);
        rate += peak;
        own += n == node ? peak : 0.0f;
    }
    const f32 pool = static_cast<f32>(out.desc->sc2.emit.maxParticles);
    if (pool <= 0.0f || rate * 0.5f * (life + other) + burst <= pool)
        return;
    out.pool = rate > 0.0f ? std::max(pool * own / rate, 1.0f) : pool;
    out.poolLife = std::max({life, other, 0.01f});
}
/// A system another's particles ask for particles, and those its own ask.
struct Kin {
    u32 node = kNone;
    u32 owner = kNone;
    bool trail = false;
    /// Its place in `Sc2CornLaneInputs::children`.
    std::size_t index = 0;
    std::vector<Kin> kin;
    /// What pushes its particles.
    std::vector<Sc2CornField> fields;
};

/// What the particles of the system @p line ends at ask for (`sc2_tick.cpp`'s
/// `hasChildEmitter1`, `collisionChild`). A line stops at the third, and at one
/// already in it.
std::vector<Kin> KinOf(const wem::Model& model, std::vector<u32> line, std::vector<u32>& children) {
    constexpr std::size_t kGenerations = 3;
    using PF = ::whiteout::m3::ParticleFlag;
    using AF = ::whiteout::m3::ParticleAdditionalFlag;
    std::vector<Kin> out;
    const auto& props = std::get<wem::Sc2ParticleEmitterPayload>(model.nodes.nodes[line.back()].payload);
    const auto ask = [&](u32 node, bool trail) {
        if (node >= model.nodes.size() || model.nodes.nodes[node].removed || line.size() > kGenerations ||
            model.nodes.nodes[node].kind != wem::NodeKind::Sc2ParticleEmitter)
            return;
        Kin kin{node, OwnerOf(model, node), trail, children.size(), {}};
        if (std::find(line.begin(), line.end(), kin.owner) != line.end())
            return;
        const auto& child = std::get<wem::Sc2ParticleEmitterPayload>(model.nodes.nodes[kin.owner].payload);
        // A contact asks only a child that lives in the world.
        if (!trail && (child.additionalFlags & static_cast<u32>(AF::WorldSpace)) == 0)
            return;
        children.push_back(kin.owner);
        std::vector<u32> on = line;
        on.push_back(kin.owner);
        kin.kin = KinOf(model, std::move(on), children);
        out.push_back(std::move(kin));
    };
    if ((props.flags & static_cast<u32>(PF::CollideTerrain)) != 0)
        ask(props.collisionSpawn, false);
    if ((props.flags & static_cast<u32>(PF::SpawnTrailingParticles)) != 0)
        ask(props.trailLink, true);
    return out;
}

/// Whether any of what @p emitter's particles leave is drawn.
bool LeavesSomething(const Sc2CornEmitter& emitter) {
    return std::any_of(emitter.children.begin(), emitter.children.end(),
                       [](const Sc2CornChild& child) { return child.emitter != nullptr; });
}

/// What is said of the sheets @p emitter and its children draw.
void SheetNotes(const Sc2CornEmitter& emitter, const std::string& whose, std::vector<std::string>& notes) {
    const auto say = [&](const Sc2CornSheet& sheet) {
        for (const std::string& note : sheet.notes)
            notes.push_back(whose + note);
    };
    const auto sayLook = [&](const Sc2CornLook& look) {
        say(look.sheet);
        if (look.add)
            say(*look.add);
    };
    if (!emitter.unseen) {
        sayLook(emitter);
        for (const Sc2CornLook& look : emitter.over)
            sayLook(look);
    }
    for (const Sc2CornChild& child : emitter.children)
        if (child.emitter)
            SheetNotes(*child.emitter, (child.trail ? "its trail '" : "its impact effect '") + child.name + "': ",
                       notes);
}

/// @p emitter and all its children, each with a sheet of its own.
void Sheeted(Sc2CornEmitter& emitter, std::vector<Sc2CornEmitter*>& out) {
    out.push_back(&emitter);
    for (const Sc2CornChild& child : emitter.children)
        if (child.emitter)
            Sheeted(*child.emitter, out);
}

/// An emitter that emits nothing of its own: no rate and no squirt, neither
/// animated (§4.1). It lives only as another's child, or not at all.
bool EmitsNothing(const Sc2CornLanePlan& lanes) {
    const Sc2CornRead* rate = lanes.find(Sub(P::EmissionRate));
    const Sc2CornRead* squirt = lanes.find(Sub(P::SquirtAmount));
    const bool rated = rate != nullptr && (rate->animated || rate->value[0] > 0.0f);
    return !rated && (squirt == nullptr || !squirt->animated);
}

} // namespace

// --- ribbons (SC2_RIBBON_CORN_EXPORT_DESIGN.md) ------------------------------

renderer::effects::Sc2RibbonEmitterConfig Sc2CornConfig(const wem::Sc2RibbonEmitterPayload& staged) {
    const wem::Sc2RibbonEmitterPayload r = InSimUnits(staged);
    renderer::effects::Sc2RibbonEmitterConfig c;
    c.flags = r.flags;
    c.additionalFlags = r.additionalFlags;
    c.forcesFallback = static_cast<u32>(r.localForcesFallback) | (static_cast<u32>(r.worldForcesFallback) << 16);
    c.forces = static_cast<u32>(r.localForces) | (static_cast<u32>(r.worldForces) << 16);
    c.ribbonType = static_cast<u8>(r.crossSection);
    c.cullMethod = static_cast<u8>(r.cullMethod);
    c.divisions = r.divisions;
    c.edges = static_cast<i32>(r.edges);
    c.innerRadius = r.innerRadius;
    c.midTime[0] = r.sizeMidTime;
    c.midTime[1] = r.colorMidTime;
    c.midTime[2] = r.alphaMidTime;
    c.midTime[3] = r.rotationMidTime;
    c.midHold[0] = r.sizeMidHoldTime;
    c.midHold[1] = r.colorMidHoldTime;
    c.midHold[2] = r.alphaMidHoldTime;
    c.midHold[3] = r.rotationMidHoldTime;
    c.sizeSmoothing = static_cast<u8>(r.sizeSmoothing);
    c.colorSmoothing = static_cast<u8>(r.colorSmoothing);
    c.drag = r.drag;
    c.mass = r.mass;
    c.gravity3 = {r.gravityX, r.gravityY, r.gravity};
    c.friction = r.friction;
    c.bounce = r.bounce;
    c.noiseAmplitude = r.noiseAmplitude;
    c.noiseFrequency = r.noiseFrequency;
    c.noiseCoherence = r.noiseCoherence;
    c.noiseEdge = r.noiseEdge;
    c.lodReduce = static_cast<u8>(r.lodReduce);
    c.lodCut = static_cast<u8>(r.lodCut);
    const wem::Sc2Variation* waves[5] = {&r.yaw, &r.pitch, &r.speed, &r.size, &r.alpha};
    for (int w = 0; w < 5; ++w)
        c.waveTypes[w] = static_cast<u32>(waves[w]->type);
    c.lifetimeInit = r.lifetime.initValue;
    c.maxLengthInit = r.maxLength.initValue;
    c.initialSpeedInit = r.initialSpeed.initValue;
    for (const wem::Sc2RibbonSplinePoint& point : r.splinePoints) {
        renderer::effects::Sc2SplineRibbonConfig s;
        s.emissionOffset = point.emissionOffset;
        s.emissionVector = point.emissionVector;
        s.endTangent = point.endTangent;
        s.endOffset = point.endOffset;
        s.emissionVectorNormFactor = point.emissionVectorNormFactor;
        s.velocityNormFactor = point.velocityNormFactor;
        s.waveTypes[0] = static_cast<u32>(point.yawVariation.type);
        s.waveTypes[1] = static_cast<u32>(point.pitchVariation.type);
        s.waveTypes[2] = static_cast<u32>(point.velocityVariation.type);
        c.splines.push_back(s);
    }
    return c;
}

namespace {

/// The largest (or smallest) value property @p sub of @p node takes in any of
/// the model's clips, its rest among them.
f32 Extreme(const wem::Document& doc, u32 model, u32 node, u32 sub, f32 rest, bool largest) {
    f32 out = rest;
    const wem::AnimChannel* channel = ChannelFor(doc.models[model], node, sub);
    if (channel == nullptr || channel->valueType != wem::geom::AttrType::F32)
        return out;
    for (const wem::Clip& clip : doc.clips) {
        if (clip.model != model)
            continue;
        const wem::SubTrack* track = wem::FindSubTrack(clip, channel->id);
        if (track == nullptr || !track->wellSized(channel->valueType))
            continue;
        const std::size_t stride = wem::ValuesPerKey(track->interp) * sizeof(f32);
        for (std::size_t k = 0; k < track->times.size(); ++k) {
            f32 v = 0.0f;
            std::memcpy(&v, track->values.data() + k * stride, sizeof(f32));
            out = largest ? std::max(out, v) : std::min(out, v);
        }
    }
    return out;
}

/// `SimulateInit`'s budget for a trail (`CatchUpTicks`): the lifetime's peak,
/// or in length mode maxLength's peak over the launch speed's trough, at most
/// 2.5 s. 0 for none.
f32 RibbonPreRoll(const wem::Document& staged, u32 model, u32 node, const wem::Sc2RibbonEmitterPayload& r) {
    if ((r.flags & static_cast<u32>(::whiteout::m3::RibbonFlag::SimulateInit)) == 0)
        return 0.0f;
    f32 seconds = 0.0f;
    if (r.cullMethod == wem::Sc2RibbonCull::Length) {
        const f32 bound = Extreme(staged, model, node, Sub(R::MaxLength), r.maxLength.initValue, true);
        const f32 speed = Extreme(staged, model, node, Sub(R::InitialSpeed), r.initialSpeed.initValue, false);
        if (speed / kSc2CornSimUnit < renderer::ribbon::kHeadUGate)
            return 0.0f;
        seconds = bound / speed;
    } else {
        seconds = Extreme(staged, model, node, Sub(R::Lifetime), r.lifetime.initValue, true);
    }
    return std::clamp(seconds, 0.0f, static_cast<f32>(renderer::ribbon::kCatchUpCapMs) / 1000.0f);
}

/// Which layers slide along the strip, and the tracks that slide them
/// (§8.2–8.4): the layers whose `uvOffset` moves along, those that move alike
/// at one rate.
struct ScrollPlan {
    struct Rate {
        const wem::AnimChannel* channel = nullptr;
        u32 along = 1;
        f32 rest = 0.0f;
    };
    /// Each layer's of @ref rates, counted from 1; 0 holds.
    std::array<u32, kSc2SheetLayers> layers{};
    std::vector<Rate> rates;
    std::vector<std::string> notes;

    /// The shift at which @p wipe leaves the most of the strip.
    f32 Fullest(const wem::Document& source, u32 model, const Sc2RibbonWipe& wipe) const {
        const Rate& rate = rates[wipe.rate - 1];
        f32 best = 0.0f;
        f32 most = -1.0f;
        for (const wem::Clip& clip : source.clips) {
            if (clip.model != model)
                continue;
            std::vector<f32> times;
            Sc2ChannelTimes(clip, *rate.channel, times);
            for (const f32 t : times) {
                const f32 shift = Sc2ChannelAt(clip, *rate.channel, t)[rate.along] - rate.rest;
                f32 left = 0.0f;
                for (int i = 0; i <= 8; ++i)
                    left += wipe.At(static_cast<f32>(i) / 8.0f - shift);
                if (left > most) {
                    most = left;
                    best = shift;
                }
            }
        }
        return best;
    }
};

ScrollPlan PlanScroll(const wem::Document& source, u32 model, const nat::M3Standard& material) {
    ScrollPlan out;
    const std::array<Sc2RibbonLayerScroll, kSc2SheetLayers> scrolls = Sc2RibbonLayerScrolls(material);
    const wem::Model& m = source.models[model];
    using Rate = ScrollPlan::Rate;
    const auto shift = [&](const Rate& rate, const wem::Clip& clip, f32 t) {
        return Sc2ChannelAt(clip, *rate.channel, t)[rate.along] - rate.rest;
    };
    // The same shift at every key either keys, in every clip.
    const auto same = [&](const Rate& a, const Rate& b) {
        if (a.channel == b.channel && a.along == b.along && a.rest == b.rest)
            return true;
        for (const wem::Clip& clip : source.clips) {
            if (clip.model != model)
                continue;
            std::vector<f32> times;
            Sc2ChannelTimes(clip, *a.channel, times);
            Sc2ChannelTimes(clip, *b.channel, times);
            for (const f32 t : times)
                if (std::fabs(shift(a, clip, t) - shift(b, clip, t)) > 1e-4f)
                    return false;
        }
        return true;
    };
    bool across = false;
    for (std::size_t k = 0; k < kSc2SheetLayers; ++k) {
        const Sc2RibbonLayerScroll& scroll = scrolls[k];
        if (!scroll.active || scroll.animId == 0)
            continue;
        const wem::AnimChannel* channel = m.animChannels.find(scroll.animId);
        if (channel == nullptr || channel->valueType != wem::geom::AttrType::F32x2)
            continue;
        const Rate rate{channel, scroll.along, scroll.along == 0 ? scroll.rest.x : scroll.rest.y};
        const f32 restAcross = scroll.along == 0 ? scroll.rest.y : scroll.rest.x;
        bool moves = false;
        for (const wem::Clip& clip : source.clips) {
            if (clip.model != model)
                continue;
            std::vector<f32> times;
            Sc2ChannelTimes(clip, *channel, times);
            for (const f32 t : times) {
                const std::array<f32, 4> v = Sc2ChannelAt(clip, *channel, t);
                moves = moves || std::fabs(v[rate.along] - rate.rest) > 1e-5f;
                across = across || std::fabs(v[1 - rate.along] - restAcross) > 1e-5f;
            }
        }
        if (!moves)
            continue;
        const auto found =
            std::find_if(out.rates.begin(), out.rates.end(), [&](const Rate& made) { return same(made, rate); });
        out.layers[k] = static_cast<u32>(found - out.rates.begin()) + 1;
        if (found == out.rates.end())
            out.rates.push_back(rate);
    }
    if (across)
        out.notes.push_back("a scroll across its strip is held still");
    return out;
}

Sc2CornFlipbook FlipbookOf(const wem::Sc2ParticleEmitterPayload& props) {
    Sc2CornFlipbook grid;
    grid.columns = props.flipbookColumns;
    grid.rows = props.flipbookRows;
    grid.columnFraction = props.flipbookColumnFraction;
    grid.rowFraction = props.flipbookRowFraction;
    grid.randomUv = (props.rotationFlags & static_cast<u32>(::whiteout::m3::ParticleRotationFlag::RandomUvOffset)) != 0;
    return grid;
}

struct Planned {
    u32 model = 0;
    u32 node = 0;
    /// A part of a `Mesh` emitter's surface: the bone it rides on a node of its
    /// own, and which part it is; or `kOrigin`. The emitter's node stays a
    /// helper.
    u32 bone = kNone;
    u32 part = 0;
    u32 bundle = kNone;
    Sc2CornLanePlan lanes;
    bool team = false;
};

} // namespace

namespace {

bool IsSystem(const wem::Node& node) {
    return (node.kind == wem::NodeKind::Sc2ParticleEmitter || node.kind == wem::NodeKind::Sc2RibbonEmitter) &&
           !node.removed;
}

/// What ties the nodes made for a system to it, by name.
constexpr const char* kTwinMark = "_PopcornFX";

/// The name of the node that emits from part @p part of system @p name's
/// surface.
std::string PartName(const std::string& name, u32 part) {
    return name + kTwinMark + "_" + std::to_string(part + 1);
}

/// The system a node of @ref PartName was made for, or `kNone`.
u32 SystemOfPart(const wem::NodeTree& nodes, const std::string& name) {
    const std::size_t mark = name.rfind(std::string(kTwinMark) + "_");
    if (mark == std::string::npos)
        return kNone;
    for (u32 n = 0; n < nodes.size(); ++n)
        if (IsSystem(nodes.nodes[n]) && name.compare(0, mark, nodes.nodes[n].name) == 0)
            return n;
    return kNone;
}

/// What turns a node to the camera, of the bones it hangs from and itself.
struct Sc2Turner {
    u32 bone = kNone;
    /// An effect can turn with it: there is one, and it turns freely or about
    /// the world's up. The other kinds are some thirty bones in both games.
    bool follows = false;
};

Sc2Turner TurnerOf(const wem::NodeTree& tree, u32 n) {
    Sc2Turner out;
    for (u32 k = n; k < tree.size(); k = tree.nodes[k].parent) {
        const auto& billboards = tree.nodes[k].sc2Billboards;
        if (billboards.empty() || billboards.front().type == 4) // read, never applied
            continue;
        out.follows = out.bone == kNone && (billboards.front().type == 2 || billboards.front().type == 6);
        out.bone = k;
    }
    return out;
}

constexpr std::array<Vector3f, 3> kUnturned{Vector3f{1, 0, 0}, Vector3f{0, 1, 0}, Vector3f{0, 0, 1}};

/// @p v of a frame whose axes are @p turn.
Vector3f Turned(const Vector3f& v, const std::array<Vector3f, 3>& turn) {
    return turn[0] * v.x + turn[1] * v.y + turn[2] * v.z;
}

/// The axes of the billboarded @p bone against the camera's: `q_spin · q_correction`
/// of `M3ApplyBillboard`, at the bone's scale. @p rows is its frame at rest.
std::array<Vector3f, 3> TurnOf(const wem::NodeTree& tree, u32 bone, const std::array<Vector3f, 4>& rows) {
    const wem::Sc2Billboard& billboard = tree.nodes[bone].sc2Billboards.front();
    const bool root = tree.nodes[bone].parent >= tree.size();
    std::array<Vector3f, 3> out = kUnturned;
    if (billboard.type == 2 || !root) {
        const Matrix44f m = io::M3RotationRows(billboard.type == 2 ? billboard.up : billboard.forward);
        for (int r = 0; r < 3; ++r)
            out[r] = {m.data[r][0], m.data[r][1], m.data[r][2]};
    }
    const f32 scale[3] = {rows[0].length(), rows[1].length(), rows[2].length()};
    if (root) {
        std::array<Vector3f, 3> spin;
        for (int r = 0; r < 3; ++r)
            spin[r] = rows[r] * (1.0f / std::max(scale[r], 1e-6f));
        for (Vector3f& axis : out)
            axis = Turned(axis, spin);
    }
    for (int r = 0; r < 3; ++r)
        out[r] = out[r] * scale[r];
    return out;
}

/// The node of @p into that @p n of @p from is: of the same name, and as many
/// of that name before it.
u32 SameNode(const wem::NodeTree& from, u32 n, const wem::NodeTree& into) {
    if (n >= from.size())
        return kNone;
    const std::string& name = from.nodes[n].name;
    const auto named = [&](const wem::Node& node) { return node.name == name; };
    auto before = std::count_if(from.nodes.begin(), from.nodes.begin() + n, named);
    for (u32 k = 0; k < into.size(); ++k)
        if (named(into.nodes[k]) && before-- == 0)
            return k;
    return kNone;
}

/// Whether the effects of a `Mesh` emitter's @p parts stand at the model's
/// origin and are told how their bones move. @p held is that its particles, or
/// what pushes them, belong to the model.
bool StandsInModel(const std::vector<Sc2SurfacePart>& parts, bool held) {
    const auto any = [&](const auto& is) { return std::any_of(parts.begin(), parts.end(), is); };
    return any([](const Sc2SurfacePart& p) { return !p.surface.still; }) &&
           !any([](const Sc2SurfacePart& p) { return p.untold; }) &&
           (held || any([](const Sc2SurfacePart& p) { return p.scales || (!p.surface.still && p.surface.triangles.empty()); }));
}

/// Adds how @p bone, of the staged rig, stands in the model to @p inputs.
void TellBone(Sc2NodeFrames& bone, const wem::Document& staged, Sc2CornLaneInputs& inputs) {
    const Sc2NodeFrames::Motion motion = bone.Over(staged);
    for (u32 r = 0; r < 4; ++r) {
        const f32 unit = r == 3 ? 1.0f / kSc2CornSimUnit : 1.0f;
        Sc2CornMadeSource value;
        value.property = Sc2CornMadeProperty(kSc2CornSurfaceMade + r);
        value.components = 3;
        const Vector3f rest = motion.rows[r] * unit;
        value.rest = {rest.x, rest.y, rest.z};
        if (motion.moves[r]) {
            value.at = [&bone, r, unit](u32 clip, f32 t) {
                const Vector3f v = bone.RowsAt(clip, t)[r] * unit;
                return std::vector<f32>{v.x, v.y, v.z};
            };
            value.times = [&bone](u32 clip, std::vector<f32>& times) { bone.Times(clip, times); };
            value.slack = kSc2CornFrameSlack;
            inputs.forceClock = true;
        } else {
            value.at = [rest](u32, f32) { return std::vector<f32>{rest.x, rest.y, rest.z}; };
            value.times = [](u32, std::vector<f32>&) {};
        }
        inputs.made.push_back(std::move(value));
    }
}

/// Hands @p e, whose children are of @p kin, the plan of its own part.
void Relane(Sc2CornEmitter& e, Sc2CornLanePlan lanes, const std::vector<Kin>& kin) {
    const std::function<void(Sc2CornEmitter&, const std::vector<Kin>&)> down = [&](Sc2CornEmitter& of,
                                                                                    const std::vector<Kin>& theirs) {
        for (std::size_t k = 0; k < of.children.size() && k < theirs.size(); ++k) {
            if (!of.children[k].emitter)
                continue;
            auto child = std::make_shared<Sc2CornEmitter>(*of.children[k].emitter);
            child->lanes = lanes.ofChild(theirs[k].index);
            down(*child, theirs[k].kin);
            of.children[k].emitter = std::move(child);
        }
    };
    down(e, kin);
    e.lanes = std::move(lanes);
}

/// @p model's systems, in node order.
std::vector<u32> SystemsOf(const wem::Model& model) {
    std::vector<u32> out;
    for (u32 n = 0; n < model.nodes.size(); ++n)
        if (IsSystem(model.nodes.nodes[n]))
            out.push_back(n);
    return out;
}

} // namespace

bool CarriesSc2Emitters(const wem::Document& document) {
    for (const wem::Model& model : document.models)
        for (const wem::Node& node : model.nodes.nodes)
            if (IsSystem(node))
                return true;
    return false;
}

std::string Sc2ChildModelStem(const std::string& modelStem, const std::string& childStem) {
    const std::string child = FileSafe(childStem);
    const std::string model = FileSafe(modelStem);
    const bool repeats = child.size() > model.size() && child.compare(0, model.size() + 1, model + '_') == 0;
    return repeats ? modelStem + "_fx" + child.substr(model.size()) : modelStem + "_" + child;
}

void CrossSc2EmittersToCorn(wem::Document& staged, const wem::Document& source, const CornBuildContext& context,
                            io::IContentProvider* provider, wem::Diagnostics& diagnostics,
                            std::vector<Sc2ChildModel>* children) {
    const std::string fxFolder = context.modelStem + "_fx";
    const std::string generatedFolder = context.writeTexture ? fxFolder : std::string();
    // The files of the models an emitter's particles are, each listed once.
    const auto modelsOf = [&](const wem::Sc2ParticleEmitterPayload& props) {
        std::vector<std::string> files;
        if (children == nullptr || (props.flags & static_cast<u32>(::whiteout::m3::ParticleFlag::ModelParticles)) == 0)
            return files;
        for (const wem::AssetKey& key : props.models) {
            if (key.path.empty())
                continue;
            const std::string stem =
                Sc2ChildModelStem(context.modelStem, io::PathToUtf8(io::FsPathFromUtf8(key.path).stem()));
            std::string file = stem + ".mdx";
            for (u32 n = 2;; ++n) {
                const auto held = std::find_if(children->begin(), children->end(),
                                               [&](const Sc2ChildModel& c) { return c.file == file; });
                if (held != children->end() && held->path != key.path) {
                    file = stem + "_" + std::to_string(n) + ".mdx";
                    continue;
                }
                if (held == children->end()) {
                    std::optional<std::vector<u8>> bytes;
                    if (provider != nullptr)
                        bytes = provider->ReadFile(ContentRef::FromPath(key.path));
                    if (!bytes || bytes->empty()) {
                        diagnostics.warn(wem::DiagCode::LossyKindConversion,
                                         "the particle model '" + key.path + "' could not be read");
                        break;
                    }
                    children->push_back({key.path, file, std::move(*bytes)});
                }
                files.push_back(file);
                break;
            }
        }
        return files;
    };
    std::vector<u32> stagedClips(staged.clips.size());
    std::iota(stagedClips.begin(), stagedClips.end(), 0u);
    const std::vector<u32> clipMap = MapClips(source, staged);
    std::vector<u32> sourceOf(staged.clips.size(), kNone);
    for (u32 c = 0; c < clipMap.size(); ++c)
        if (clipMap[c] != kNone && clipMap[c] < sourceOf.size())
            sourceOf[clipMap[c]] = c;

    // Decoded textures, each once.
    std::map<std::string, std::optional<tx::Texture>> decoded;
    const Sc2CornTextureFetch fetch = [&](const std::string& path) -> const tx::Texture* {
        if (provider == nullptr)
            return nullptr;
        auto [it, fresh] = decoded.try_emplace(path);
        if (fresh) {
            wem::TextureRef ref;
            ref.path = path;
            it->second = DecodeRgba8(*provider, ref);
        }
        return it->second ? &*it->second : nullptr;
    };

    std::vector<CfxBundle> bundles;
    std::vector<Planned> planned;
    std::set<std::string> names;
    std::set<std::string> notes;
    std::map<u64, std::string> sheets; // pixel hash -> file
    u32 refused = 0;
    u32 silent = 0;
    u32 black = 0;
    // One file per distinct sheet; the path the `.pkb` names it by, or empty.
    const auto writeSheet = [&](std::optional<tx::Texture>& pixels, const std::string& label,
                                bool normal = false) -> std::string {
        if (!pixels || !context.writeTexture)
            return {};
        const std::span<const u8> px = pixels->data();
        u64 hash = 1469598103934665603ull ^ (normal ? 1u : 0u);
        for (const u8 b : px)
            hash = (hash ^ b) * 1099511628211ull;
        hash ^= (static_cast<u64>(pixels->width()) << 32) | pixels->height();
        auto [it, fresh] = sheets.try_emplace(hash);
        if (fresh) {
            char name[40];
            std::snprintf(name, sizeof(name), "sc2_%016llx.dds", static_cast<unsigned long long>(hash));
            it->second = name;
            if (normal)
                pixels->setKind(tx::TextureKind::Normal);
            const EncodedTexture made = EncodeBaked(
                normal ? BakedTexture::Declared(std::move(*pixels), tx::PixelFormat::BC5)
                       : BakedTexture(std::move(*pixels), tx::PixelFormat::BC3,
                                      {tx::TextureKind::Diffuse, tx::TextureKind::TransparencyMask, false}));
            if (!made || !WriteFileCreatingDirs(context.outputDir / io::FsPathFromUtf8(fxFolder) /
                                                    io::FsPathFromUtf8(it->second),
                                                made.bytes))
                diagnostics.warn(wem::DiagCode::TextureUnresolved, "the sheet of " + label + " was not written");
        }
        return fxFolder + "/" + it->second;
    };
    // The materials @p plans are of, baked into what @p e draws (§7), or why
    // none of them can be.
    const auto dress = [&](Sc2CornEmitter& e, const std::vector<Sc2MaterialSection>& sections,
                           std::vector<Sc2MaterialPlan>& plans, const wem::Sc2ParticleEmitterPayload& props,
                           const std::string& label, f32 emitterSky = 1.0f) -> std::string {
        const Sc2CornFlipbook grid = FlipbookOf(props);
        std::string why = Sc2CornRefusal(e);
        if (!why.empty() || !e.models.empty())
            return why;
        std::vector<Sc2CornLook> looks;
        std::vector<std::string> left;
        for (std::size_t k = 0; k < sections.size(); ++k) {
            Sc2MaterialPlan& plan = plans[k];
            if (plan.dark)
                continue;
            plan.sheets.sky = SkyOf(props, emitterSky);
            Sc2CornSheetBake bake = BakeSc2CornSheet(sections[k].material, grid, plan.sheets, fetch);
            if (!bake.sheet.refusal.empty()) {
                why = bake.sheet.refusal;
                left.push_back("a section of its composite is left out: " + why);
                continue;
            }
            Sc2CornLook& look = looks.emplace_back();
            look.sheet = std::move(bake.sheet);
            look.sheet.notes.insert(look.sheet.notes.end(), plan.notes.begin(), plan.notes.end());
            look.add = std::move(bake.add);
            look.gains = std::move(plan.gains);
            look.texturePath = writeSheet(bake.pixels, label);
            look.teamTexturePath = writeSheet(bake.teamPixels, label);
            look.addTexturePath = writeSheet(bake.addPixels, label);
            look.addTeamTexturePath = writeSheet(bake.addTeamPixels, label);
            look.normalPath = writeSheet(bake.normalPixels, label, true);
        }
        if (looks.empty())
            return why.empty() ? "its material never shows" : why;
        static_cast<Sc2CornLook&>(e) = std::move(looks.front());
        e.over.assign(std::make_move_iterator(looks.begin() + 1), std::make_move_iterator(looks.end()));
        e.sheet.notes.insert(e.sheet.notes.end(), left.begin(), left.end());
        return {};
    };
    // How far the source's node looks up, at the start of its first sequence.
    const auto emitterSky = [&](u32 m, u32 node) {
        if (node == kNone)
            return 1.0f;
        for (u32 c = 0; c < staged.clips.size(); ++c)
            if (staged.clips[c].model == m && sourceOf[c] != kNone && !wem::IsGlobalLoop(staged.clips[c])) {
                const Vector3f up = Sc2NodeFrames(source, m, kNone, node, sourceOf).RowsAt(c, 0.0f)[2];
                return up.length() > 0.0f ? std::fabs(up.z) / up.length() : 1.0f;
            }
        return 1.0f;
    };
    const auto allDark = [](const std::vector<Sc2MaterialPlan>& plans) {
        return !plans.empty() &&
               std::all_of(plans.begin(), plans.end(), [](const Sc2MaterialPlan& plan) { return plan.dark; });
    };
    // One that cannot be drawn is still there for what its particles leave.
    const auto hide = [](Sc2CornEmitter& e) {
        e.unseen = true;
        e.models.clear();
        static_cast<Sc2CornLook&>(e) = {};
        e.over.clear();
        return LeavesSomething(e);
    };
    // The systems @p kin names, as @p e's children. What moves in their
    // materials stands still: a gain would take a lane of their parent's.
    const std::function<void(Sc2CornEmitter&, const Sc2CornLanePlan&, const std::vector<Kin>&, u32, const std::string&,
                             const wem::ElementRef&)>
        adopt = [&](Sc2CornEmitter& e, const Sc2CornLanePlan& lanes, const std::vector<Kin>& kin, u32 m,
                    const std::string& label, const wem::ElementRef& where) {
            for (const Kin& k : kin) {
                const wem::Model& model = staged.models[m];
                const auto& props = std::get<wem::Sc2ParticleEmitterPayload>(model.nodes.nodes[k.owner].payload);
                Sc2CornChild& child = e.children.emplace_back();
                child.trail = k.trail;
                child.name = model.nodes.nodes[k.node].name;
                auto made = std::make_shared<Sc2CornEmitter>();
                made->desc = renderer::particle::DescFromSc2ParticleConfig(Sc2CornConfig(props), {});
                made->lanes = lanes.ofChild(k.index);
                made->fields = k.fields;
                made->generatedFolder = generatedFolder;
                made->models = modelsOf(props);
                adopt(*made, lanes, k.kin, m, label, where);
                std::string why;
                std::vector<std::string> left;
                std::vector<Sc2MaterialSection> sections;
                if (made->models.empty())
                    sections = SectionsOf(source.models[m], props.materialSlot, why, left);
                bool seen = !made->models.empty();
                if (!sections.empty()) {
                    std::vector<Sc2MaterialPlan> plans = PlanSc2Materials(sections, made->desc->sc2.look.lit, fetch);
                    why = dress(*made, sections, plans, props, label);
                    seen = why.empty();
                    made->sheet.notes.insert(made->sheet.notes.end(), left.begin(), left.end());
                }
                if (!seen)
                    diagnostics.info(wem::DiagCode::LossyKindConversion,
                                     label + ": what its particles leave, '" + child.name + "', is not written: " + why,
                                     where);
                if (seen || hide(*made))
                    child.emitter = std::move(made);
            }
        };
    // Every node first, its lanes sampled, before any node's channels go: a
    // `PARC` copy reads its source's (§4.2).
    struct Drawn {
        u32 model = 0;
        u32 node = 0;
        Sc2CornEmitter emitter;
        std::string label;
        u32 bone = kNone;
        u32 part = 0;
    };
    std::vector<Drawn> drawn;
    for (u32 m = 0; m < staged.models.size() && m < source.models.size(); ++m) {
        const wem::Model& model = staged.models[m];
        // The source's emitter nodes in order beside the staged ones.
        std::vector<u32> sourceNodes;
        for (u32 n = 0; n < source.models[m].nodes.size(); ++n)
            if (source.models[m].nodes.nodes[n].kind == wem::NodeKind::Sc2ParticleEmitter &&
                !source.models[m].nodes.nodes[n].removed)
                sourceNodes.push_back(n);
        u32 ordinal = 0;
        for (u32 n = 0; n < model.nodes.size(); ++n) {
            const wem::Node& node = model.nodes.nodes[n];
            if (node.kind != wem::NodeKind::Sc2ParticleEmitter || node.removed)
                continue;
            const u32 sourceNode = ordinal < sourceNodes.size() ? sourceNodes[ordinal] : kNone;
            ++ordinal;
            const auto& self = std::get<wem::Sc2ParticleEmitterPayload>(node.payload);
            const u32 owner = OwnerOf(model, n);
            const auto& props = std::get<wem::Sc2ParticleEmitterPayload>(model.nodes.nodes[owner].payload);
            const std::string label = "particle system '" + node.name + "'";
            const wem::ElementRef where(wem::ElementKind::Node, n);

            Sc2CornLaneInputs inputs;
            inputs.propertiesOf = owner;
            if (sourceNode != kNone && source.models[m].nodes.nodes[sourceNode].name == node.name)
                inputs.squirt = SquirtKeys(source, m, sourceNode, clipMap);
            else if (self.squirtAmount.initValue != 0 || ChannelFor(model, n, Sub(P::SquirtAmount)) != nullptr)
                notes.insert(label + ": its squirt keys were not found in the source; it squirts nothing");

            Sc2CornEmitter e;
            const renderer::effects::Sc2ParticleEmitterConfig config = Sc2CornConfig(props);
            e.desc = renderer::particle::DescFromSc2ParticleConfig(config, {});
            // What of the material moves takes lanes beside the emitter's own.
            std::string refusal;
            std::vector<std::string> left;
            e.models = modelsOf(props);
            std::vector<Sc2MaterialSection> sections;
            if (e.models.empty())
                sections = SectionsOf(source.models[m], props.materialSlot, refusal, left);
            const Sc2CornFlipbook quad = FlipbookOf(props);
            const Sc2MaterialTimelines timelines{source, staged, m, sourceOf, &quad};
            std::vector<Sc2MaterialPlan> plans =
                PlanSc2Materials(sections, e.desc->sc2.look.lit, fetch, &timelines);
            std::vector<Kin> kin = KinOf(model, {owner}, inputs.children);
            // What pushes its particles, seen from the node the effect rides; a
            // surface that stays put is one effect in the model's frame.
            const bool mesh = props.emitterShape == wem::Sc2EmitterShape::Mesh;
            std::vector<Sc2SurfacePart> parts;
            if (mesh)
                parts = Sc2SurfaceParts(staged, m, props.shapeSections, n);
            Sc2FieldPlanner fields(source, staged, m, sourceOf);
            // An effect is as big as the bone it rides, and takes along what
            // flies in its space; the game's stays in the model. Where that
            // would show, or a field pushes, it stands at the model's origin.
            const bool stands = StandsInModel(parts, !e.desc->sc2.emit.worldSpace || fields.Pushes(config.forces, config.forcesFallback));
            std::vector<std::unique_ptr<Sc2NodeFrames>> bones;
            if (stands)
                for (Sc2SurfacePart& part : parts) {
                    StandInModel(part.surface);
                    bones.push_back(part.surface.told
                                        ? std::make_unique<Sc2NodeFrames>(staged, m, kNone, part.node, stagedClips)
                                        : nullptr);
                    part.node = kOrigin;
                }
            if (mesh ? stands || (parts.size() == 1 && parts.front().surface.still) : sourceNode != kNone) {
                const u32 rider = mesh ? kNone : sourceNode;
                const Vector3f origin = mesh ? parts.front().surface.modelOrigin : Vector3f{0, 0, 0};
                e.fields = fields.Plan(config.forces, config.forcesFallback, rider, origin, inputs.made);
                const std::function<void(std::vector<Kin>&)> push = [&](std::vector<Kin>& of) {
                    for (Kin& k : of) {
                        const auto theirs = Sc2CornConfig(
                            std::get<wem::Sc2ParticleEmitterPayload>(model.nodes.nodes[k.owner].payload));
                        k.fields = fields.Plan(theirs.forces, theirs.forcesFallback, rider, origin, inputs.made);
                        push(k.kin);
                    }
                };
                push(kin);
            } else if (config.forcesFallback != 0) {
                notes.insert(label + ": the force fields that push it are left out, its surface being on bones that "
                                     "move");
            }
            // Last, so that they are the first given up.
            for (Sc2MaterialPlan& plan : plans)
                std::move(plan.made.begin(), plan.made.end(), std::back_inserter(inputs.made));
            const auto lanesOf = [&](std::size_t part) {
                if (part >= bones.size() || !bones[part])
                    return PlanSc2CornLanes(staged, m, n, inputs);
                Sc2CornLaneInputs own = inputs;
                TellBone(*bones[part], staged, own);
                return PlanSc2CornLanes(staged, m, n, own);
            };
            e.lanes = lanesOf(0);
            if (EmitsNothing(e.lanes)) {
                ++silent;
                continue;
            }
            e.preRoll = PreRollBudget(staged, m, owner, props);
            PlanPool(staged, m, n, owner, props, inputs.squirt, e);
            e.generatedFolder = generatedFolder;

            adopt(e, e.lanes, kin, m, label, where);
            const bool dark = allDark(plans);
            if (!plans.empty() && !dark)
                refusal = dress(e, sections, plans, props, label, emitterSky(m, sourceNode));
            e.sheet.notes.insert(e.sheet.notes.end(), left.begin(), left.end());
            if ((dark || !refusal.empty()) && (e.lanes.overflow || !hide(e))) {
                ++(dark ? black : refused);
                if (!dark)
                    diagnostics.info(wem::DiagCode::LossyKindConversion, label + " is not written: " + refusal, where);
                continue;
            }
            if (e.unseen && !dark)
                diagnostics.info(wem::DiagCode::LossyKindConversion,
                                 label + ": only what its particles leave is written: " + refusal, where);
            if (!mesh) {
                drawn.push_back({m, n, std::move(e), label});
                continue;
            }
            // Off the mesh: an effect for each bone its surface follows (§5.6).
            for (u32 k = 0; k < parts.size(); ++k) {
                Sc2CornEmitter one = e;
                one.surface = std::move(parts[k].surface);
                if (k != 0 && k < bones.size() && (bones[0] || bones[k]))
                    Relane(one, lanesOf(k), kin);
                drawn.push_back({m, n, std::move(one), label, parts[k].node, k});
            }
        }
    }

    // The ribbons (SC2_RIBBON_CORN_EXPORT_DESIGN.md), read the viewer's way.
    struct DrawnRibbon {
        u32 model = 0;
        u32 node = 0;
        Sc2RibbonCorn ribbon;
        std::string label;
        /// The effect stands at the model's origin, not on its node.
        bool atOrigin = false;
    };
    std::vector<DrawnRibbon> ribbons;
    u32 dark = 0;
    for (u32 m = 0; m < staged.models.size() && m < source.models.size(); ++m) {
        const wem::Model& model = staged.models[m];
        std::vector<u32> sourceNodes;
        for (u32 n = 0; n < source.models[m].nodes.size(); ++n)
            if (source.models[m].nodes.nodes[n].kind == wem::NodeKind::Sc2RibbonEmitter &&
                !source.models[m].nodes.nodes[n].removed)
                sourceNodes.push_back(n);
        u32 ordinal = 0;
        for (u32 n = 0; n < model.nodes.size(); ++n) {
            const wem::Node& node = model.nodes.nodes[n];
            if (node.kind != wem::NodeKind::Sc2RibbonEmitter || node.removed)
                continue;
            u32 sourceNode = ordinal < sourceNodes.size() ? sourceNodes[ordinal] : kNone;
            ++ordinal;
            if (sourceNode != kNone && source.models[m].nodes.nodes[sourceNode].name != node.name)
                sourceNode = kNone;
            const auto& r = std::get<wem::Sc2RibbonEmitterPayload>(node.payload);
            const std::string label = "ribbon '" + node.name + "'";
            const wem::ElementRef where(wem::ElementKind::Node, n);
            const bool spline = !r.splinePoints.empty();
            // A trail whose `active` is off and unkeyed never draws (§4.1).
            if (!spline && r.active.initValue == 0 && ChannelFor(model, n, Sub(R::Active)) == nullptr) {
                ++dark;
                continue;
            }

            Sc2RibbonCorn e;
            e.desc = std::make_shared<renderer::ribbon::RibbonDesc>(
                renderer::ribbon::DescFromSc2Config(Sc2CornConfig(r)));
            e.generatedFolder = generatedFolder;
            e.preRoll = spline ? 0.0f : RibbonPreRoll(staged, m, n, r);

            std::string refusal;
            std::vector<std::string> left;
            std::vector<Sc2MaterialSection> sections = SectionsOf(source.models[m], r.materialSlot, refusal, left);
            for (Sc2MaterialSection& section : sections)
                if (HoldSc2RibbonLayers(source, m, section.material))
                    left.push_back("a texture that turns or changes its tiling on its strip is held still");
            if (sections.empty()) {
                ++refused;
                diagnostics.info(wem::DiagCode::LossyKindConversion, label + " is not written: " + refusal, where);
                continue;
            }
            const Sc2MaterialTimelines timelines{source, staged, m, sourceOf};
            const renderer::ribbon::Sc2Section section = renderer::ribbon::Sc2SectionFor(e.desc->sc2, false);
            // The viewer lights a ribbon as its material says (`DrawRibbon`).
            std::vector<Sc2MaterialPlan> plans = PlanSc2Materials(sections, true, fetch, &timelines, section.tube);
            if (allDark(plans)) {
                ++black;
                continue;
            }
            const u32 ring = section.tube ? static_cast<u32>(section.ringEdges) : 0u;
            Sc2CornLaneInputs inputs;
            std::vector<Sc2RibbonSheetBake> bakes;
            std::vector<Sc2RibbonLook> looks;
            for (std::size_t k = 0; k < sections.size() && looks.size() < kSc2RibbonLooks; ++k) {
                Sc2MaterialPlan& plan = plans[k];
                if (plan.dark)
                    continue;
                const ScrollPlan scroll = PlanScroll(source, m, sections[k].material);
                Sc2RibbonSheetBake bake =
                    BakeSc2RibbonSheet(sections[k].material, plan.sheets, scroll.layers, ring, fetch);
                if (!bake.sheet.look.refusal.empty()) {
                    refusal = bake.sheet.look.refusal;
                    left.push_back("a section of its composite is left out: " + refusal);
                    continue;
                }
                const u32 nth = static_cast<u32>(looks.size());
                Sc2RibbonLook& look = looks.emplace_back();
                look.sheet = std::move(bake.sheet);
                look.sheet.look.notes.insert(look.sheet.look.notes.end(), plan.notes.begin(), plan.notes.end());
                look.add = std::move(bake.add);
                look.gains = std::move(plan.gains);
                for (const std::string& note : scroll.notes)
                    look.sheet.look.notes.push_back(note);
                if (bake.far) {
                    Sc2RibbonWall& far = look.far.emplace();
                    far.sheet = std::move(bake.far->sheet);
                    far.add = std::move(bake.far->add);
                }
                bakes.push_back(std::move(bake));
                // What each sheet slides along the strip, which it takes over
                // its own period (§8.2), and what each of their wipes does. The
                // first a sheet needs; the others hold where no lane is left, a
                // wipe where it shows the most.
                std::vector<std::pair<u32, f32>> slides;
                const auto slide = [&](u32 rate, const Sc2RibbonWipe* wipe) {
                    if (rate == 0 || std::any_of(slides.begin(), slides.end(), [&](const auto& s) { return s.first == rate; }))
                        return;
                    slides.emplace_back(rate, wipe != nullptr ? scroll.Fullest(source, m, *wipe) : 0.0f);
                };
                slide(look.sheet.scroll, nullptr);
                for (const Sc2RibbonSheet* sheet : {&look.sheet, look.add ? &*look.add : nullptr})
                    if (sheet != nullptr)
                        for (const Sc2RibbonWipe& wipe : sheet->wipes)
                            slide(wipe.rate, &wipe);
                if (look.add)
                    slide(look.add->scroll, nullptr);
                for (const auto& [rate, held] : slides) {
                    const auto [channel, along, rest] = scroll.rates[rate - 1];
                    Sc2CornMadeSource made;
                    made.property = Sc2CornMadeProperty(Sc2RibbonScrollMade(nth, rate));
                    made.rest = {0.0f};
                    if (rate != slides.front().first || held != 0.0f) {
                        made.held = {held};
                        made.dropped = "one of its scrolls holds still";
                    }
                    bool global = false;
                    bool sequences = false;
                    for (u32 c = 0; c < source.clips.size(); ++c) {
                        if (source.clips[c].model != m || wem::FindSubTrack(source.clips[c], channel->id) == nullptr)
                            continue;
                        if (wem::IsGlobalLoop(source.clips[c]) && clipMap[c] != kNone) {
                            if (!global)
                                made.timeline = clipMap[c];
                            global = true;
                        } else {
                            sequences = true;
                        }
                    }
                    if (sequences || !global)
                        made.timeline = kNone;
                    made.at = [&source, &sourceOf, channel = channel, along = along, rest = rest](u32 clip, f32 t) {
                        if (clip >= sourceOf.size() || sourceOf[clip] == kNone)
                            return std::vector<f32>{0.0f};
                        const std::array<f32, 4> v = Sc2ChannelAt(source.clips[sourceOf[clip]], *channel, t);
                        return std::vector<f32>{v[along] - rest};
                    };
                    made.times = [&source, &sourceOf, channel = channel](u32 clip, std::vector<f32>& times) {
                        if (clip < sourceOf.size() && sourceOf[clip] != kNone)
                            Sc2ChannelTimes(source.clips[sourceOf[clip]], *channel, times);
                    };
                    inputs.made.push_back(std::move(made));
                }
            }

            // A spline's end bone against its emitter (§6.2): a constant, or
            // four rows baked over the clock where the two move apart. Where
            // its emitter turns to the camera the effect stands at the model's
            // origin instead, for the end does not turn with it.
            std::vector<std::unique_ptr<Sc2NodeFrames>> ends;
            bool atOrigin = false;
            if (spline && sourceNode != kNone) {
                const wem::NodeTree& tree = source.models[m].nodes;
                const auto& sourceRibbon = std::get<wem::Sc2RibbonEmitterPayload>(tree.nodes[sourceNode].payload);
                const u32 endNode = sourceRibbon.splinePoints.empty() ? kNone : sourceRibbon.splinePoints.front().node;
                const auto framesOf = [&](u32 against, u32 node) {
                    return ends.emplace_back(std::make_unique<Sc2NodeFrames>(source, m, against, node, sourceOf)).get();
                };
                const auto bake = [&](Sc2NodeFrames* frames, u32 row, u32 made, const std::array<Vector3f, 3>& turn,
                                      const Vector3f& rest) {
                    Sc2CornMadeSource value;
                    value.property = Sc2CornMadeProperty(made);
                    value.components = 3;
                    value.at = [frames, row, turn](u32 clip, f32 t) {
                        const Vector3f v = Turned(frames->RowsAt(clip, t)[row], turn);
                        return std::vector<f32>{v.x, v.y, v.z};
                    };
                    value.rest = {rest.x, rest.y, rest.z};
                    value.times = [frames](u32 clip, std::vector<f32>& times) { frames->Times(clip, times); };
                    value.slack = kSc2CornFrameSlack;
                    inputs.forceClock = true;
                    inputs.made.push_back(std::move(value));
                };
                const auto any = [](const std::array<bool, 4>& moves) {
                    return std::find(moves.begin(), moves.end(), true) != moves.end();
                };
                // The frame of @p node against @p against, or on what turns it.
                const auto endOf = [&](u32 node, u32 against, u32 made) {
                    Sc2RibbonEnd end;
                    const Sc2Turner turner = TurnerOf(tree, node);
                    std::array<Vector3f, 3> turn = kUnturned;
                    u32 from = against;
                    if (turner.follows) {
                        from = turner.bone;
                        Sc2NodeFrames* bone = framesOf(against, turner.bone);
                        const Sc2NodeFrames::Motion motion = bone->Over(staged);
                        // One that looks at the camera is turned along the
                        // view as well: Warcraft III's bones turn so, and what
                        // else hangs on this one stays at the strip's end.
                        end.hinge = Sc2RibbonHinge{motion.rows[3], motion.moves[3],
                                                   tree.nodes[turner.bone].sc2Billboards.front().type == 2};
                        if (end.hinge->baked)
                            bake(bone, 3, made + 4, kUnturned, end.hinge->at);
                        turn = TurnOf(tree, turner.bone, motion.rows);
                    }
                    Sc2NodeFrames* frames = framesOf(from, node);
                    const Sc2NodeFrames::Motion motion = frames->Over(staged);
                    for (u32 k = 0; k < 4; ++k)
                        end.rows[k] = Turned(motion.rows[k], turn);
                    end.baked = any(motion.moves);
                    for (u32 k = 0; end.baked && k < 4; ++k)
                        bake(frames, k, made + k, turn, end.rows[k]);
                    return end;
                };
                if (endNode < tree.size()) {
                    atOrigin = TurnerOf(tree, sourceNode).bone != kNone;
                    if (atOrigin) {
                        e.start = endOf(sourceNode, kNone, kSc2RibbonStartMade);
                        e.startScale = e.start->rows[0].length();
                    }
                    e.end = endOf(endNode, atOrigin ? kNone : sourceNode, kSc2RibbonEndMade);
                }
            } else if (spline) {
                notes.insert(label + ": its spline's end bone was not found in the source; it ends in its emitter's "
                                     "frame");
            }
            // Last, so that they are the first given up.
            for (Sc2MaterialPlan& plan : plans)
                std::move(plan.made.begin(), plan.made.end(), std::back_inserter(inputs.made));
            e.lanes = PlanSc2CornLanes(staged, m, n, inputs);
            const std::string why = looks.empty() ? refusal : Sc2RibbonRefusal(e);
            if (!why.empty()) {
                ++refused;
                diagnostics.info(wem::DiagCode::LossyKindConversion, label + " is not written: " + why, where);
                continue;
            }
            const auto hang = [&](Sc2RibbonWall& wall, auto& bake) {
                wall.texturePath = writeSheet(bake.pixels, label);
                wall.addTexturePath = writeSheet(bake.addPixels, label);
                wall.teamTexturePath = writeSheet(bake.teamPixels, label);
                wall.addTeamTexturePath = writeSheet(bake.addTeamPixels, label);
                wall.normalPath = writeSheet(bake.normalPixels, label, true);
            };
            for (std::size_t k = 0; k < looks.size(); ++k) {
                hang(looks[k], bakes[k]);
                if (looks[k].far)
                    hang(*looks[k].far, *bakes[k].far);
            }
            static_cast<Sc2RibbonLook&>(e) = std::move(looks.front());
            e.over.assign(std::make_move_iterator(looks.begin() + 1), std::make_move_iterator(looks.end()));
            e.sheet.look.notes.insert(e.sheet.look.notes.end(), left.begin(), left.end());
            ribbons.push_back({m, n, std::move(e), label, atOrigin});
        }
    }

    // The draw order (§8): each group of emitters that would share a draw
    // call, ranked by the material's priority, then by its first emitter. Each
    // rank holds two orders for each look, the second for what is added over
    // the first, and as many below them where a tube's far wall draws.
    {
        using Key = std::tuple<i32, std::string, u8, bool>;
        std::map<Key, std::pair<i32, std::size_t>> groups;
        const auto keyOf = [](const Sc2CornEmitter& e) {
            return Key{e.sheet.priority, e.texturePath, e.sheet.blend, e.sheet.lit};
        };
        std::vector<Sc2CornEmitter*> sheeted;
        for (Drawn& d : drawn)
            Sheeted(d.emitter, sheeted);
        const auto ribbonKey = [](const DrawnRibbon& d) {
            return Key{d.ribbon.sheet.look.priority, d.ribbon.texturePath, d.ribbon.sheet.look.blend, d.ribbon.sheet.look.lit};
        };
        for (std::size_t i = 0; i < sheeted.size(); ++i)
            groups.try_emplace(keyOf(*sheeted[i]), sheeted[i]->sheet.priority, i);
        for (std::size_t i = 0; i < ribbons.size(); ++i)
            groups.try_emplace(ribbonKey(ribbons[i]), ribbons[i].ribbon.sheet.look.priority, sheeted.size() + i);
        const auto behind = [](const Sc2RibbonCorn& r) {
            const bool walls = r.far.has_value() || std::any_of(r.over.begin(), r.over.end(), [](const auto& look) {
                                   return look.far.has_value();
                               });
            return walls ? kSc2RibbonLookOrders * static_cast<u32>(1 + r.over.size()) : 0u;
        };
        std::size_t most = 1;
        u32 below = 0;
        for (const Sc2CornEmitter* e : sheeted)
            most = std::max(most, 1 + e->over.size());
        for (const DrawnRibbon& d : ribbons) {
            most = std::max(most, 1 + d.ribbon.over.size());
            below = std::max(below, behind(d.ribbon));
        }
        const u32 span = kSc2RibbonLookOrders * static_cast<u32>(most) + below;
        const auto orderOf = [&](const Key& key) {
            const auto mine = groups.find(key)->second;
            u32 order = 0;
            for (const auto& [other, place] : groups)
                order += place < mine ? span : 0u;
            return order;
        };
        for (Sc2CornEmitter* e : sheeted)
            e->drawOrder = orderOf(keyOf(*e));
        for (DrawnRibbon& d : ribbons)
            d.ribbon.drawOrder = orderOf(ribbonKey(d)) + behind(d.ribbon);
    }

    // The bundles, one per distinct text.
    const auto place = [&](u32 model, u32 node, Sc2CornBundleText text, Sc2CornLanePlan lanes,
                           const std::string& label, const std::vector<std::string>& sheetNotes, u32 bone = kNone,
                           u32 part = 0) {
        const wem::ElementRef where(wem::ElementKind::Node, node);
        // What the parts of one surface have in common is said once.
        if (part == 0) {
            for (const std::string& note : lanes.notes)
                diagnostics.info(wem::DiagCode::LossyKindConversion, label + ": " + note, where);
            for (const std::string& note : sheetNotes)
                diagnostics.info(wem::DiagCode::LossyKindConversion, label + ": " + note, where);
            for (const std::string& note : text.notes)
                diagnostics.info(wem::DiagCode::LossyKindConversion, label + ": " + note, where);
        }
        const u64 hash = ContentHash(text.files);
        const bool team = text.team;
        u32 bundle = kNone;
        for (u32 b = 0; b < bundles.size(); ++b)
            if (bundles[b].contentHash == hash)
                bundle = b;
        if (bundle == kNone) {
            CfxBundle out;
            std::string base = "sc2_" + FileSafe(staged.models[model].nodes.nodes[node].name);
            if (base == "sc2_")
                base = "sc2_emitter" + std::to_string(node);
            out.name = base;
            for (u32 k = 2; names.count(out.name) != 0; ++k)
                out.name = base + "_" + std::to_string(k);
            names.insert(out.name);
            out.files = std::move(text.files);
            out.generated = text.generated;
            out.contentHash = hash;
            bundle = static_cast<u32>(bundles.size());
            bundles.push_back(std::move(out));
        }
        planned.push_back({model, node, bone, part, bundle, std::move(lanes), team});
    };
    // Each text is written before its lanes move on: an argument list has no
    // order of evaluation.
    for (Drawn& d : drawn) {
        std::vector<std::string> sheetNotes;
        SheetNotes(d.emitter, {}, sheetNotes);
        Sc2CornBundleText text = WriteSc2CornBundle(d.emitter);
        place(d.model, d.node, std::move(text), std::move(d.emitter.lanes), d.label, sheetNotes, d.bone, d.part);
    }
    for (DrawnRibbon& d : ribbons) {
        std::vector<std::string> sheetNotes;
        const auto say = [&](const Sc2RibbonLook& look) {
            sheetNotes.insert(sheetNotes.end(), look.sheet.look.notes.begin(), look.sheet.look.notes.end());
            if (look.add)
                sheetNotes.insert(sheetNotes.end(), look.add->look.notes.begin(), look.add->look.notes.end());
        };
        say(d.ribbon);
        for (const Sc2RibbonLook& look : d.ribbon.over)
            say(look);
        Sc2CornBundleText text = WriteSc2RibbonBundle(d.ribbon);
        place(d.model, d.node, std::move(text), std::move(d.ribbon.lanes), d.label, sheetNotes,
              d.atOrigin ? kOrigin : kNone);
    }
    for (const std::string& note : notes)
        diagnostics.info(wem::DiagCode::LossyKindConversion, note);
    if (silent != 0)
        diagnostics.info(wem::DiagCode::LossyKindConversion,
                         std::to_string(silent) + " StarCraft II particle system(s) emit nothing of their own and stay "
                                                  "helpers");
    if (black != 0)
        diagnostics.info(wem::DiagCode::LossyKindConversion,
                         std::to_string(black) + " StarCraft II effect(s) have a material that never shows and stay "
                                                 "helpers");
    if (dark != 0)
        diagnostics.info(wem::DiagCode::LossyKindConversion,
                         std::to_string(dark) + " StarCraft II ribbon(s) never lay a segment and stay helpers");
    if (bundles.empty())
        return;

    const std::vector<std::optional<std::string>> paths =
        BuildCornBundles(bundles, Sc2CfxLibrary(), context,
                         {"every StarCraft II particle system and ribbon stays a helper", "its node stays a helper"},
                         diagnostics);

    // The nodes, in place (§4.1): the statics are the lanes' rests.
    u32 placed = 0;
    for (const Planned& p : planned) {
        if (p.bundle >= paths.size() || !paths[p.bundle])
            continue;
        wem::NodeTree& tree = staged.models[p.model].nodes;
        u32 index = p.node;
        if (p.bone < tree.size() || p.bone == kOrigin) {
            wem::Node made;
            made.name = PartName(tree.nodes[p.node].name, p.part);
            if (p.bone != kOrigin) {
                made.parent = p.bone;
                made.pivot = tree.nodes[p.bone].pivot;
            }
            made.profiles = tree.nodes[p.node].profiles;
            index = tree.add(std::move(made));
        }
        wem::Node& node = tree.nodes[index];
        const auto rest = [&](CornLane lane) { return p.lanes.rest[static_cast<std::size_t>(lane)]; };
        wem::Wc3CornEmitterPayload corn;
        corn.effect.path = *paths[p.bundle];
        corn.popcornScaling = true;
        corn.lifespan = rest(CornLane::Lifespan);
        corn.emissionRate = rest(CornLane::EmissionRate);
        corn.speed = rest(CornLane::Speed);
        corn.color = {rest(CornLane::ColorX), rest(CornLane::ColorY), rest(CornLane::ColorZ)};
        corn.alpha = rest(CornLane::Alpha);
        // The game sends `Game.TeamColor` to replaceable 0 and 1; 1 says so.
        if (p.team)
            corn.replaceableId = 1;
        node.kind = wem::NodeKind::Wc3CornEmitter;
        node.payload = corn;
        // Warcraft III HD's, even where a set added from StarCraft II left the
        // system out (profile_edits.h).
        node.profiles |= wem::ProfileBit(wem::ProfileId::Wc3Reforged) | wem::ProfileBit(wem::ProfileId::Wc3Definitive);
        ApplySc2CornLanes(staged, p.model, index, p.lanes);
        ++placed;
    }
    u32 built = 0;
    for (const std::optional<std::string>& path : paths)
        built += path ? 1 : 0;
    diagnostics.info(wem::DiagCode::LossyKindConversion,
                     std::to_string(placed) + " StarCraft II particle system(s) and ribbon(s) became " +
                         std::to_string(built) +
                         " PopcornFX effect(s); " + std::to_string(refused) + " refused (" + CornSyrupName() +
                         ")");
}

bool IsSc2CornTwin(const wem::NodeTree& nodes, u32 n) {
    if (n >= nodes.size())
        return false;
    const wem::Node& node = nodes.nodes[n];
    if (node.kind != wem::NodeKind::Wc3CornEmitter || node.removed)
        return false;
    return (node.parent < nodes.size() && IsSystem(nodes.nodes[node.parent])) ||
           SystemOfPart(nodes, node.name) != kNone;
}

u32 AddSc2CornTwins(wem::Document& document, wem::ProfileId profile, const CornBuildContext& context,
                    io::IContentProvider* provider, wem::Diagnostics& diagnostics) {
    const wem::ProfileMask bit = wem::ProfileBit(profile);
    // A twin a deleted set left is out of this one until its system builds again.
    for (wem::Model& model : document.models)
        for (u32 n = 0; n < model.nodes.size(); ++n)
            if (IsSc2CornTwin(model.nodes, n))
                model.nodes.nodes[n].profiles &= ~bit;
    if (!CarriesSc2Emitters(document))
        return 0;

    // Staged as the `.mdx` export stages it, so the effects and their lanes are
    // the ones it builds: Warcraft III's lengths, rig and read rule.
    io::WemStagingOptions staging;
    staging.rescale = wem::RescaleFactorBetween(document.defaultProfile, profile);
    wem::Document staged;
    const io::WemStagingResult prepared = io::PrepareWemExport(document, profile, staged, staging);
    if (!prepared.ok()) {
        diagnostics.warn(wem::DiagCode::LossyKindConversion,
                         "no StarCraft II particle system was built: this model " + prepared.error);
        return 0;
    }
    if (prepared.document != &staged)
        staged = *prepared.document;
    // The systems either side, in order: the retarget's helpers fall between
    // them, never among them.
    std::vector<std::vector<u32>> mine, theirs;
    for (u32 m = 0; m < document.models.size() && m < staged.models.size(); ++m) {
        mine.push_back(SystemsOf(document.models[m]));
        theirs.push_back(SystemsOf(staged.models[m]));
    }
    CrossSc2EmittersToCorn(staged, document, context, provider, diagnostics);

    const std::vector<u32> clipMap = MapClips(document, staged);
    u32 made = 0;
    for (u32 m = 0; m < mine.size(); ++m) {
        const wem::Model& from = staged.models[m];
        const wem::CrossingTolerance tolerance = wem::TolerancesOf(from);
        // What to build here: each built node, the node it hangs off and its name.
        struct Made {
            u32 built;
            u32 parent;
            std::string name;
        };
        std::vector<Made> twins;
        for (std::size_t k = 0; k < mine[m].size() && k < theirs[m].size(); ++k)
            twins.push_back({theirs[m][k], mine[m][k], document.models[m].nodes.nodes[mine[m][k]].name});
        std::erase_if(twins, [&](const Made& t) {
            const wem::Node& built = from.nodes.nodes[t.built];
            return built.kind != wem::NodeKind::Wc3CornEmitter || built.name != t.name;
        });
        for (Made& t : twins)
            t.name += kTwinMark;
        // The parts of a surface hang off the bones they ride, which stand in
        // the two trees under one name in one order.
        for (u32 n = 0; n < from.nodes.size(); ++n) {
            const wem::Node& built = from.nodes.nodes[n];
            if (built.kind != wem::NodeKind::Wc3CornEmitter || SystemOfPart(from.nodes, built.name) == kNone)
                continue;
            const u32 bone = SameNode(from.nodes, built.parent, document.models[m].nodes);
            if (bone != kNone || built.parent >= from.nodes.size())
                twins.push_back({n, bone, built.name});
        }
        for (const Made& t : twins) {
            const wem::Node& built = from.nodes.nodes[t.built];
            wem::Model& model = document.models[m];
            u32 twin = kNone;
            for (u32 n = 0; n < model.nodes.size() && twin == kNone; ++n)
                if (model.nodes.nodes[n].parent == t.parent && model.nodes.nodes[n].name == t.name &&
                    IsSc2CornTwin(model.nodes, n))
                    twin = n;
            if (twin == kNone) {
                wem::Node node;
                node.name = t.name;
                node.kind = wem::NodeKind::Wc3CornEmitter;
                node.parent = t.parent;
                node.poses.assign(model.nodes.poseSchema.size(), node.local);
                // An identity child binds where its parent does.
                if (t.parent < model.nodes.size()) {
                    node.pivot = model.nodes.nodes[t.parent].pivot;
                    node.poseMatrices = model.nodes.nodes[t.parent].poseMatrices;
                } else {
                    node.poseMatrices.assign(model.nodes.nodes.front().poseMatrices.size(), Matrix44f::identity());
                }
                twin = model.nodes.add(std::move(node));
            } else {
                std::vector<u32> old;
                for (const wem::AnimChannel& channel : model.animChannels.channels)
                    if (channel.target.kind == wem::TrackTarget::Kind::Node && channel.target.node == twin)
                        old.push_back(channel.id);
                for (const u32 id : old)
                    RemoveCornChannel(document, m, id);
            }
            model.nodes.nodes[twin].payload = built.payload;
            model.nodes.nodes[twin].profiles = bit;

            // The lanes, each restated for the rule its clip here reads by.
            for (const wem::AnimChannel& lane : from.animChannels.channels) {
                if (lane.target.kind != wem::TrackTarget::Kind::Node || lane.target.node != t.built ||
                    lane.target.channel == wem::Channel::Translation ||
                    lane.target.channel == wem::Channel::Rotation || lane.target.channel == wem::Channel::Scale)
                    continue;
                wem::AnimChannel channel = lane;
                channel.id = model.animChannels.nextFreeId();
                channel.target.node = twin;
                const std::vector<u8> rest = wem::RestValue(staged, m, lane);
                for (u32 c = 0; c < document.clips.size(); ++c) {
                    if (clipMap[c] == kNone || document.clips[c].model != m)
                        continue;
                    const wem::Clip& clip = staged.clips[clipMap[c]];
                    wem::Clip& into = document.clips[c];
                    for (const wem::SubTrackContainer& container : clip.containers)
                        for (const wem::SubTrack& track : container.subTracks) {
                            if (track.channel != lane.id)
                                continue;
                            wem::SubTrack keyed = clip.readRule == into.readRule
                                                      ? track
                                                      : wem::RestateTrack(clip, track, lane.valueType, lane.target,
                                                                          into.readRule, tolerance, rest);
                            keyed.channel = channel.id;
                            if (into.containers.empty())
                                into.containers.emplace_back();
                            into.containers[0].subTracks.push_back(std::move(keyed));
                        }
                }
                model.animChannels.add(channel);
            }
            ++made;
        }
    }
    return made;
}

void SetAsideSc2CornTwins(wem::Document& document) {
    for (wem::Model& model : document.models)
        for (u32 n = 0; n < model.nodes.size(); ++n)
            if (IsSc2CornTwin(model.nodes, n))
                model.nodes.nodes[n].profiles = 0;
}

} // namespace whiteout::flakes
