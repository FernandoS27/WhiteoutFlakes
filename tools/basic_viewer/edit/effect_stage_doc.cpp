#include "edit/effect_stage_doc.h"

#include "edit/anim_channels.h"
#include "edit/anim_sample.h"
#include "edit/edit_units.h"
#include "edit/effect_clock.h"
#include "edit/material_preview.h"
#include "edit/node_edits.h"
#include "renderer/corn_effects/corn_guide.h"

#include <whiteout/models/wem/anim/track_read.h>
#include <whiteout/models/wem/nodes/presence.h>

#include <algorithm>
#include <cmath>
#include <cstring>

namespace whiteout::flakes::edit {

namespace {

bool Member(const std::vector<u32>& set, u32 value) {
    return std::find(set.begin(), set.end(), value) != set.end();
}

f32 FloatOf(const std::vector<u8>& bytes, f32 fallback) {
    if (bytes.size() < sizeof(f32))
        return fallback;
    f32 value = 0.0f;
    std::memcpy(&value, bytes.data(), sizeof(f32));
    return value;
}

/// The node property sub-track that is an effect's rate, or none: a ribbon's
/// is static.
bool RateSub(wem::NodeKind kind, u32& sub) {
    switch (kind) {
    case wem::NodeKind::Sc2ParticleEmitter:
        sub = wem::EmitterPropertySub(static_cast<u32>(wem::Sc2ParticleProperty::EmissionRate));
        return true;
    case wem::NodeKind::Wc3ParticleEmitter2:
        sub = wem::EmitterPropertySub(static_cast<u32>(wem::Wc3Particle2Property::EmissionRate));
        return true;
    case wem::NodeKind::Wc3ParticleEmitter1:
        sub = wem::EmitterPropertySub(static_cast<u32>(wem::Wc3Particle1Property::EmissionRate));
        return true;
    case wem::NodeKind::Wc3CornEmitter:
        sub = wem::EmitterPropertySub(static_cast<u32>(wem::Wc3CornProperty::EmissionRate));
        return true;
    default:
        return false;
    }
}

wem::TrackTarget NodeTarget(u32 node, wem::Channel channel, u32 sub = 0) {
    wem::TrackTarget target;
    target.kind = wem::TrackTarget::Kind::Node;
    target.node = node;
    target.channel = channel;
    target.sub = sub;
    return target;
}

/// The payload's rate field, which a keyed rate's largest value replaces.
f32* RateField(wem::Node& node) {
    if (auto* sc2 = std::get_if<wem::Sc2ParticleEmitterPayload>(&node.payload))
        return &sc2->emissionRate.initValue;
    if (auto* pre2 = std::get_if<wem::Wc3ParticleEmitter2Payload>(&node.payload))
        return &pre2->emissionRate;
    if (auto* prem = std::get_if<wem::Wc3ParticleEmitter1Payload>(&node.payload))
        return &prem->emissionRate;
    if (auto* corn = std::get_if<wem::Wc3CornEmitterPayload>(&node.payload))
        return &corn->emissionRate;
    return nullptr;
}

/// The largest value @p channel reaches in any clip of @p model, and its rest.
f32 LargestValue(const wem::Document& document, u32 model, const wem::AnimChannel& channel, f32 rest) {
    f32 largest = rest;
    for (const wem::Clip& clip : document.clips) {
        if (clip.model != model)
            continue;
        for (const wem::SubTrackContainer& container : clip.containers)
            for (const wem::SubTrack& track : container.subTracks) {
                if (track.channel != channel.id || track.times.empty())
                    continue;
                // The value of each key is its first f32; tangents follow it.
                const usize stride = track.values.size() / track.times.size();
                for (usize k = 0; k < track.times.size() && stride >= sizeof(f32); ++k) {
                    f32 value = 0.0f;
                    std::memcpy(&value, track.values.data() + k * stride, sizeof(f32));
                    largest = std::max(largest, value);
                }
            }
    }
    return largest;
}

} // namespace

bool IsEffectKind(wem::NodeKind kind) {
    return wem::HasNodeKind(wem::kWc3NodeKinds | wem::kSc2NodeKinds | wem::kSc2FieldKinds, kind);
}

std::vector<u32> EffectNodes(const wem::Document& document, u32 model, wem::ProfileId profile) {
    std::vector<u32> effects;
    if (model >= document.models.size())
        return effects;
    const wem::NodeTree& tree = document.models[model].nodes;
    const std::vector<wem::NodePresence> presence = wem::NodePresenceIn(tree, profile);
    for (u32 n = 0; n < tree.size(); ++n)
        if (!tree.nodes[n].removed && IsEffectKind(tree.nodes[n].kind) &&
            presence[n] == wem::NodePresence::Present)
            effects.push_back(n);
    return effects;
}

Matrix44f RuntimeFrame(const wem::NodeTree& tree, u32 node, const Matrix44f& posed) {
    if (node >= tree.size() || tree.rig == wem::RigConvention::PivotRelative)
        return posed;
    return Matrix44f::translation(tree.nodes[node].pivot) * Matrix44f::inverse(wem::ToMatrix(tree.worldBind(node))) *
           posed;
}

bool IsPath(EffectMotion motion) {
    return motion == EffectMotion::Orbit || motion == EffectMotion::Swing || motion == EffectMotion::Line ||
           motion == EffectMotion::Figure8 || motion == EffectMotion::Hand;
}

Quaternion QuatFromBasis(const Vector3f& x, const Vector3f& y, const Vector3f& z) {
    // The matrix whose columns are the images of the axes, read by Shepperd.
    const f32 m00 = x.x, m10 = x.y, m20 = x.z;
    const f32 m01 = y.x, m11 = y.y, m21 = y.z;
    const f32 m02 = z.x, m12 = z.y, m22 = z.z;
    const f32 trace = m00 + m11 + m22;
    Quaternion q;
    if (trace > 0.0f) {
        const f32 s = std::sqrt(trace + 1.0f) * 2.0f;
        q = Quaternion{(m21 - m12) / s, (m02 - m20) / s, (m10 - m01) / s, 0.25f * s};
    } else if (m00 > m11 && m00 > m22) {
        const f32 s = std::sqrt(1.0f + m00 - m11 - m22) * 2.0f;
        q = Quaternion{0.25f * s, (m01 + m10) / s, (m02 + m20) / s, (m21 - m12) / s};
    } else if (m11 > m22) {
        const f32 s = std::sqrt(1.0f + m11 - m00 - m22) * 2.0f;
        q = Quaternion{(m01 + m10) / s, 0.25f * s, (m12 + m21) / s, (m02 - m20) / s};
    } else {
        const f32 s = std::sqrt(1.0f + m22 - m00 - m11) * 2.0f;
        q = Quaternion{(m02 + m20) / s, (m12 + m21) / s, 0.25f * s, (m10 - m01) / s};
    }
    return q.normalized();
}

f32 EffectReach(const wem::Node& node, f32 unit) {
    // StarCraft's in its own units; the floors are Warcraft III's, restated.
    if (const auto* sc2 = std::get_if<wem::Sc2ParticleEmitterPayload>(&node.payload)) {
        const f32 life = std::max(sc2->lifetime.initValue + std::abs(sc2->lifetimeRandom.initValue), 0.0f);
        const f32 speed = std::abs(sc2->initialSpeed.initValue) + std::abs(sc2->initialSpeedRandom.initValue);
        const f32 flight = speed * life + 0.5f * std::abs(sc2->gravity) * life * life;
        const Vector3f& size = sc2->sizeAnimation.initValue;
        return std::max({flight, size.x, size.y, size.z, 16.0f * unit});
    }
    if (const auto* sc2 = std::get_if<wem::Sc2RibbonEmitterPayload>(&node.payload)) {
        const f32 life = std::max(sc2->lifetime.initValue, 0.0f);
        const Vector3f& size = sc2->sizeAnimation.initValue;
        return std::max({std::abs(sc2->initialSpeed.initValue) * life, size.x, size.y, size.z, 32.0f * unit});
    }
    if (const auto* pre2 = std::get_if<wem::Wc3ParticleEmitter2Payload>(&node.payload)) {
        const f32 life = std::max(pre2->lifespan, 0.0f);
        const f32 flight = std::abs(pre2->speed) * (1.0f + std::abs(pre2->variation)) * life +
                           0.5f * std::abs(pre2->gravity) * life * life;
        const f32 size = std::max({pre2->start.scaling, pre2->middle.scaling, pre2->end.scaling});
        return std::max({flight, pre2->width * 0.5f, pre2->length * 0.5f, size, 16.0f * unit});
    }
    if (const auto* prem = std::get_if<wem::Wc3ParticleEmitter1Payload>(&node.payload)) {
        const f32 life = std::max(prem->lifespan, 0.0f);
        return std::max(std::abs(prem->speed) * life + 0.5f * std::abs(prem->gravity) * life * life, 32.0f * unit);
    }
    if (const auto* ribbon = std::get_if<wem::Wc3RibbonEmitterPayload>(&node.payload))
        return std::max({ribbon->heightAbove, ribbon->heightBelow, 32.0f * unit}) * 2.0f;
    return 128.0f * unit;
}

f32 EffectLifespan(const wem::Node& node, f32 fallback) {
    if (const auto* sc2 = std::get_if<wem::Sc2ParticleEmitterPayload>(&node.payload))
        return sc2->lifetime.initValue + std::abs(sc2->lifetimeRandom.initValue);
    if (const auto* sc2 = std::get_if<wem::Sc2RibbonEmitterPayload>(&node.payload))
        return std::max(sc2->lifetime.initValue, 0.25f);
    if (const auto* pre2 = std::get_if<wem::Wc3ParticleEmitter2Payload>(&node.payload))
        return pre2->lifespan;
    if (const auto* prem = std::get_if<wem::Wc3ParticleEmitter1Payload>(&node.payload))
        return prem->lifespan;
    if (const auto* ribbon = std::get_if<wem::Wc3RibbonEmitterPayload>(&node.payload))
        return std::max(ribbon->lifespan, 0.25f);
    return fallback;
}

f32 PathRadius(const wem::Node& node, f32 unit) {
    if (const auto* ribbon = std::get_if<wem::Wc3RibbonEmitterPayload>(&node.payload))
        return std::max(2.0f * std::max(ribbon->heightAbove, ribbon->heightBelow), 64.0f * unit);
    return std::max(2.0f * EffectReach(node, unit), 64.0f * unit);
}

f32 PathPeriod(const wem::Node& node) {
    if (std::holds_alternative<wem::Wc3RibbonEmitterPayload>(node.payload) ||
        std::holds_alternative<wem::Sc2RibbonEmitterPayload>(node.payload))
        return std::max(3.0f * EffectLifespan(node, 0.25f), 0.75f);
    return 1.5f;
}

PathPose PathAt(EffectMotion motion, const StageOptions& options, f32 radius, f32 period, bool turn, f32 t) {
    constexpr f32 kTau = 6.28318530717958647692f;
    const Vector3f up{0, 0, 1};
    Vector3f across{options.across.x, options.across.y, 0.0f};
    across = across.length() > 1e-6f ? across * (1.0f / across.length()) : Vector3f{0, 1, 0};
    const f32 phase = period > 0.0f ? kTau * t / period : 0.0f;
    PathPose pose;
    Vector3f travel{1, 0, 0};
    Vector3f span = up;
    switch (motion) {
    case EffectMotion::Orbit:
        pose.offset = Vector3f{std::cos(phase), std::sin(phase), 0.0f} * radius;
        travel = {-std::sin(phase), std::cos(phase), 0.0f};
        break;
    case EffectMotion::Line:
        pose.offset = across * (radius * std::sin(phase));
        travel = across;
        break;
    case EffectMotion::Figure8:
        // Gerono's lemniscate, lying flat.
        pose.offset = Vector3f{std::sin(phase), std::sin(phase) * std::cos(phase), 0.0f} * radius;
        travel = {std::cos(phase), std::cos(2.0f * phase), 0.0f};
        break;
    case EffectMotion::Swing: {
        // 120° back and forth from upright, or round and round; the arm is
        // what the span lies along.
        const f32 angle = options.fullTurn ? phase : (kTau / 6.0f) * std::sin(phase);
        const Vector3f arm = up * std::cos(angle) + across * std::sin(angle);
        pose.offset = arm * radius;
        travel = across * std::cos(angle) - up * std::sin(angle);
        span = arm;
        break;
    }
    case EffectMotion::Hand: {
        const std::vector<Vector3f>& stroke = options.stroke;
        if (stroke.empty())
            break;
        // Back and forth from the last sample: the stroke reversed, then
        // forward again, one sample a stage step, as it was drawn.
        const usize n = stroke.size();
        const usize loop = n > 1 ? 2 * (n - 1) : 1;
        const i64 ms = static_cast<i64>(std::floor(std::max(t, 0.0f) * 1000.0f + 1e-3f));
        u64 step = EffectStepsTo(60, ms);
        if (EffectTimeAfter(60, step) > ms && step > 0)
            --step;
        const i64 from = EffectTimeAfter(60, step);
        const f32 frac = std::clamp(static_cast<f32>(ms - from) / static_cast<f32>(EffectStepMs(60, step)), 0.0f, 1.0f);
        const usize at = static_cast<usize>(step % loop);
        const auto sample = [&](usize k) { return stroke[k < n ? n - 1 - k : k - (n - 1)]; };
        const Vector3f a = sample(at);
        const Vector3f b = sample((at + 1) % loop);
        pose.offset = a + (b - a) * frac;
        travel = b - a;
        // Across the stroke: the span stands upright unless the stroke does.
        span = std::abs(travel.length() > 1e-6f ? travel.z / travel.length() : 0.0f) > 0.95f ? across : up;
        break;
    }
    default:
        return pose;
    }
    if (!turn)
        return pose;
    // The node's X along the travel, its Y (the span) as the motion stands it.
    Vector3f x = travel.length() > 1e-6f ? travel * (1.0f / travel.length()) : Vector3f{1, 0, 0};
    Vector3f y = span - x * span.dot(x);
    if (y.length() < 1e-6f)
        y = cross(up, x).length() > 1e-6f ? cross(up, x) : Vector3f{0, 1, 0};
    y = y * (1.0f / y.length());
    pose.turn = QuatFromBasis(x, y, cross(x, y));
    return pose;
}

f32 LargestRate(const wem::Document& document, u32 model, u32 node) {
    if (model >= document.models.size() || node >= document.models[model].nodes.size())
        return 0.0f;
    const wem::Model& owner = document.models[model];
    wem::Node copy = owner.nodes.nodes[node];
    const f32* rest = RateField(copy);
    u32 rateSub = 0;
    if (!rest || !RateSub(copy.kind, rateSub))
        return rest ? *rest : 0.0f;
    for (const wem::AnimChannel& channel : owner.animChannels.channels) {
        const wem::TrackTarget& t = channel.target;
        if (t.kind == wem::TrackTarget::Kind::Node && t.node == node && t.channel == wem::Channel::EmitterProperty &&
            t.sub == rateSub)
            return LargestValue(document, model, channel, *rest);
    }
    return *rest;
}

std::optional<StageDocument> BuildEffectStageDocument(const wem::Document& source, u32 model,
                                                      wem::ProfileId profile, u32 effect,
                                                      const StageOptions& options) {
    if (model >= source.models.size())
        return std::nullopt;
    const wem::Model& from = source.models[model];
    const wem::NodeTree& tree = from.nodes;
    if (effect >= tree.size() || tree.nodes[effect].removed || !IsEffectKind(tree.nodes[effect].kind))
        return std::nullopt;

    // What is shown, in tree order.
    const std::vector<u32> all = EffectNodes(source, model, profile);
    std::vector<u32> shown;
    for (const u32 n : all) {
        const bool sibling = tree.nodes[n].parent == tree.nodes[effect].parent;
        if (n == effect || options.show == EffectShow::All || (options.show == EffectShow::Siblings && sibling))
            shown.push_back(n);
    }
    // One carrier cannot place effects that hang from different bones (§3.6).
    const bool chained = options.motion == EffectMotion::Model || options.show == EffectShow::All;

    // The nodes copied, in the model's order: the shown ones, and every node
    // one names -- a PARC's source, a trail or spawned emitter, a spline's
    // bones -- or what it names would not draw.
    std::vector<u32> named = shown;
    for (usize i = 0; i < named.size(); ++i) {
        wem::NodePayload payload = tree.nodes[named[i]].payload;
        wem::ForEachNodeLink(payload, [&](u32& link, auto) {
            if (link < tree.size() && !tree.nodes[link].removed && !Member(named, link))
                named.push_back(link);
        });
    }
    std::vector<u32> copied;
    for (const u32 n : named) {
        copied.push_back(n);
        if (!chained)
            continue;
        for (u32 up = tree.nodes[n].parent; up != wem::kInvalidNode && up < tree.size(); up = tree.nodes[up].parent)
            copied.push_back(up);
    }
    std::sort(copied.begin(), copied.end());
    copied.erase(std::unique(copied.begin(), copied.end()), copied.end());

    StageDocument stage;
    wem::Document& doc = stage.document;
    doc.name = "effect stage";
    doc.space = source.space;
    doc.unitScale = source.unitScale;
    doc.declare(profile);
    // `toMdx` keeps replaceable ids and wrap words only for an MDX-authored
    // default, as the material preview's (Materials §9.1).
    doc.defaultProfile = wem::Profile(source.defaultProfile).nativeMaterialKind == wem::NativeKind::Mdx
                             ? profile
                             : source.defaultProfile;
    if (doc.defaultProfile != profile)
        doc.declare(doc.defaultProfile);
    // Whole and in order: a PRE2 names its texture by document index.
    doc.textures = source.textures;

    wem::Model target;
    target.name = "stage";
    target.nodes.rig = tree.rig;
    target.nodes.poseSchema = tree.poseSchema;
    target.nodes.authoritativePose = tree.authoritativePose;
    wem::Node root;
    root.name = "stage";
    root.kind = wem::NodeKind::Helper;
    root.payload = wem::HelperPayload{};
    target.nodes.add(root);
    // An explicit rig's carrier stands where the effect's parent does: its
    // channels hold the whole local, so a path keys that rest and its motion.
    const bool pivotRig = tree.rig == wem::RigConvention::PivotRelative;
    wem::Transform carrierRest;
    if (!chained) {
        wem::Node carrier;
        carrier.name = "carrier";
        carrier.kind = wem::NodeKind::Helper;
        carrier.payload = wem::HelperPayload{};
        carrier.parent = 0;
        carrier.pivot = tree.nodes[effect].pivot;
        if (!pivotRig) {
            carrierRest = EffectiveParentBind(tree, effect);
            carrier.local = carrierRest;
        }
        stage.carrier = target.nodes.add(carrier);
    }
    const bool path = !chained && IsPath(options.motion);
    u32 translation = 0;
    u32 rotation = 0;
    if (path) {
        stage.radius = options.radius > 0.0f ? options.radius : PathRadius(tree.nodes[effect], EditSize(source, 1.0f));
        stage.period = options.period > 0.0f ? options.period : PathPeriod(tree.nodes[effect]);
        // A stroke loops back and forth, one sample a step at 60 Hz.
        if (options.motion == EffectMotion::Hand && options.stroke.size() > 1)
            stage.period = static_cast<f32>(EffectTimeAfter(60, 2 * (options.stroke.size() - 1))) * 0.001f;
        // Past every id of the model's: its channels come along with theirs.
        const u32 first = from.animChannels.nextFreeId();
        for (const bool rotate : {false, true}) {
            wem::AnimChannel channel;
            channel.id = first + (rotate ? 1u : 0u);
            channel.target.kind = wem::TrackTarget::Kind::Node;
            channel.target.node = stage.carrier;
            channel.target.channel = rotate ? wem::Channel::Rotation : wem::Channel::Translation;
            channel.valueType = rotate ? wem::geom::AttrType::Quat : wem::geom::AttrType::F32x3;
            (rotate ? rotation : translation) = channel.id;
            target.animChannels.add(channel);
        }
    }
    std::vector<u32> remap(tree.size(), wem::kInvalidNode);
    for (const u32 n : copied) {
        wem::Node node = tree.nodes[n];
        // Nothing about another node of the model comes along.
        node.skin = {};
        node.rig = {};
        remap[n] = target.nodes.add(std::move(node));
    }
    // Parents once every node is in: a model may list a child before its
    // parent (Guldan's root is node 41, its chest node 8).
    for (const u32 n : copied) {
        const u32 up = tree.nodes[n].parent;
        const u32 parent = chained ? (up != wem::kInvalidNode ? remap[up] : 0) : stage.carrier;
        target.nodes.nodes[remap[n]].parent = parent == wem::kInvalidNode ? 0 : parent;
    }
    for (const u32 n : shown)
        stage.emitters.push_back({n, remap[n]});
    // Their links name the stage's nodes; one past it names nothing.
    for (const u32 n : copied)
        wem::ForEachNodeLink(target.nodes.nodes[remap[n]].payload, [&](u32& link, auto) {
            link = link < tree.size() ? remap[link] : wem::kInvalidNode;
        });

    // A ribbon draws through its material (`ForEachMaterialLink`): each distinct
    // slot the shown ribbons use, in the order they first use it.
    std::vector<u32> slots;
    for (const u32 n : shown) {
        wem::Node& node = target.nodes.nodes[remap[n]];
        wem::ForEachMaterialLink(node.payload, [&](u32& slot) {
            if (slot == wem::kInvalidIndex || slot >= from.materialSlots.size() ||
                !wem::Resolve(from, slot, profile)) {
                slot = wem::kInvalidIndex;
                return;
            }
            auto at = std::find(slots.begin(), slots.end(), slot);
            if (at == slots.end()) {
                slots.push_back(slot);
                at = slots.end() - 1;
            }
            slot = static_cast<u32>(at - slots.begin());
        });
    }
    wem::ProfileMaterialSet set;
    set.profile = profile;
    set.looks = wem::LookTable::Single();
    for (const u32 slot : slots) {
        target.materialSlots.push_back(from.materialSlots[slot]);
        // A copy, not a re-derive: the stage shows the document.
        set.materials.push_back(*wem::Resolve(from, slot, profile));
    }
    set.resizeBindings(target.materialSlots.size());
    for (u32 i = 0; i < set.materials.size(); ++i)
        set.slotBindings[i].byLook.assign(set.looks.size(), i);
    target.profileSets.push_back(std::move(set));

    // The copied nodes' channels and the ribbons' materials', ids kept: nothing
    // else in this document has a channel for one to collide with.
    std::vector<u32> kept;
    for (const wem::AnimChannel& channel : from.animChannels.channels) {
        wem::AnimChannel copy = channel;
        const wem::TrackTarget& t = channel.target;
        if (t.kind == wem::TrackTarget::Kind::Node) {
            if (t.node >= tree.size() || remap[t.node] == wem::kInvalidNode)
                continue;
            copy.target.node = remap[t.node];
        } else if (wem::IsMaterialTarget(t.kind)) {
            const auto at = std::find(slots.begin(), slots.end(), t.material.slot);
            if (t.material.profile != profile || t.material.look != 0 || at == slots.end())
                continue;
            copy.target.material.slot = static_cast<u32>(at - slots.begin());
        } else {
            continue;
        }
        target.animChannels.add(copy);
        kept.push_back(channel.id);
    }

    // Emit ▾ Always (§3.5): visible throughout, at the largest rate reached.
    if (options.emit == EffectEmit::Always) {
        for (const StageDocument::Emitter& e : stage.emitters) {
            wem::Node& node = target.nodes.nodes[e.stage];
            // A PopcornFX emitter's guide is its visibility: Always plays it in
            // every animation.
            if (auto* corn = std::get_if<wem::Wc3CornEmitterPayload>(&node.payload))
                corn->animVisibilityGuide.clear();
            u32 rateSub = 0;
            const bool hasRate = RateSub(node.kind, rateSub);
            std::vector<u32> dropped;
            for (const wem::AnimChannel& channel : target.animChannels.channels) {
                const wem::TrackTarget& t = channel.target;
                if (t.kind != wem::TrackTarget::Kind::Node || t.node != e.stage)
                    continue;
                if (t.channel == wem::Channel::Visibility) {
                    dropped.push_back(channel.id);
                } else if (hasRate && t.channel == wem::Channel::EmitterProperty && t.sub == rateSub) {
                    if (f32* rate = RateField(node))
                        *rate = LargestValue(source, model, channel, *rate);
                    dropped.push_back(channel.id);
                }
            }
            std::vector<wem::AnimChannel>& list = target.animChannels.channels;
            list.erase(std::remove_if(list.begin(), list.end(),
                                      [&](const wem::AnimChannel& c) { return Member(dropped, c.id); }),
                       list.end());
            kept.erase(std::remove_if(kept.begin(), kept.end(), [&](u32 id) { return Member(dropped, id); }),
                       kept.end());
        }
    }

    target.bounds = from.bounds;
    doc.bounds = from.bounds;
    if (options.checker > 0.0f) {
        u32 version = wem::IsWc3Hd(profile) ? 1000u : 800u;
        if (!target.profileSets.front().materials.empty()) {
            const wem::NativeMaterial& first = target.profileSets.front().materials.front().Native();
            if (const auto* block = std::get_if<wem::native::MdxMaterial>(&first))
                version = block->sourceVersion;
            if (const auto* block = std::get_if<wem::native::M3Material>(&first))
                version = block->sourceVersion;
        }
        AppendCheckerBackdrop(doc, target, profile, version, options.checker, 0);
    }
    doc.models.push_back(std::move(target));

    // Every clip of the model, so animation n is the model's animation n and a
    // global loop still loops; each keeps only the copied channels' sub-tracks
    // and none of its events, which name nodes this document does not have.
    for (const wem::Clip& clip : source.clips) {
        if (clip.model != model)
            continue;
        wem::Clip copy;
        copy.name = clip.name;
        copy.model = 0;
        copy.duration = clip.duration;
        copy.looping = clip.looping;
        copy.flags = clip.flags;
        copy.native = clip.native;
        copy.bounds = clip.bounds;
        copy.readRule = clip.readRule;
        for (const wem::SubTrackContainer& container : clip.containers) {
            wem::SubTrackContainer& shell = copy.containers.emplace_back();
            shell.name = container.name;
            shell.priority = container.priority;
            shell.concurrent = container.concurrent;
            shell.native = container.native;
            for (const wem::SubTrack& track : container.subTracks)
                if (Member(kept, track.channel))
                    shell.subTracks.push_back(track);
        }
        doc.clips.push_back(std::move(copy));
    }

    // A path: one key a step of its period at 60 Hz, on a loop of the stage's
    // own after the model's clips, so animation n is still the model's n.
    if (path) {
        const bool ribbon = std::holds_alternative<wem::Wc3RibbonEmitterPayload>(tree.nodes[effect].payload) ||
                            std::holds_alternative<wem::Sc2RibbonEmitterPayload>(tree.nodes[effect].payload);
        const bool turn = options.turn.value_or(ribbon);
        wem::Clip loop;
        loop.name = "stage path";
        loop.model = 0;
        loop.duration = stage.period;
        loop.looping = true;
        loop.flags = wem::ClipFlags::AutoPlay | wem::ClipFlags::WorldClocked;
        // Concurrent, as an imported global sequence's: it plays over the
        // animation, which would otherwise hide it on the channels it keys.
        wem::SubTrackContainer& keys = loop.containers.emplace_back();
        keys.concurrent = true;
        wem::SubTrack move;
        move.channel = translation;
        move.interp = wem::Interpolation::Linear;
        wem::SubTrack spin;
        spin.channel = rotation;
        spin.interp = wem::Interpolation::Slerp;
        const u64 steps = EffectStepsTo(60, static_cast<i64>(std::lround(stage.period * 1000.0f)));
        for (u64 i = 0; i <= steps; ++i) {
            const f32 t = std::min(static_cast<f32>(EffectTimeAfter(60, i)) * 0.001f, stage.period);
            const PathPose pose = PathAt(options.motion, options, stage.radius, stage.period, turn, t);
            const auto append = [](std::vector<u8>& bytes, const auto& value) {
                const usize at = bytes.size();
                bytes.resize(at + sizeof(value));
                std::memcpy(bytes.data() + at, &value, sizeof(value));
            };
            move.times.push_back(t);
            append(move.values, pivotRig ? pose.offset : carrierRest.translation + pose.offset);
            spin.times.push_back(t);
            append(spin.values, pivotRig ? pose.turn : (pose.turn * carrierRest.rotation).normalized());
            if (t >= stage.period)
                break;
        }
        keys.subTracks.push_back(std::move(move));
        keys.subTracks.push_back(std::move(spin));
        stage.stageLoop = static_cast<u32>(doc.clips.size());
        doc.clips.push_back(std::move(loop));
    }
    return stage;
}

std::vector<u8> EmitsIn(const wem::Document& document, u32 model, u32 effect) {
    std::vector<u8> emits(document.clips.size(), 0);
    if (model >= document.models.size() || effect >= document.models[model].nodes.size())
        return emits;
    const wem::Model& host = document.models[model];
    const wem::Node& node = host.nodes.nodes[effect];
    u32 rateSub = 0;
    const bool keyedRate = RateSub(node.kind, rateSub);
    const wem::AnimChannel* rate =
        keyedRate ? FindChannel(host, NodeTarget(effect, wem::Channel::EmitterProperty, rateSub)) : nullptr;
    const wem::AnimChannel* visibility = FindChannel(host, NodeTarget(effect, wem::Channel::Visibility));
    f32 restRate = 0.0f;
    if (const auto* pre2 = std::get_if<wem::Wc3ParticleEmitter2Payload>(&node.payload))
        restRate = pre2->emissionRate;
    else if (const auto* prem = std::get_if<wem::Wc3ParticleEmitter1Payload>(&node.payload))
        restRate = prem->emissionRate;
    else if (const auto* ribbon = std::get_if<wem::Wc3RibbonEmitterPayload>(&node.payload))
        restRate = static_cast<f32>(ribbon->emissionRate);
    else if (const auto* corn = std::get_if<wem::Wc3CornEmitterPayload>(&node.payload))
        restRate = corn->emissionRate;
    else if (const auto* sc2 = std::get_if<wem::Sc2ParticleEmitterPayload>(&node.payload))
        restRate = sc2->emissionRate.initValue;
    // A StarCraft ribbon and a field act wherever they are shown.
    else if (node.kind == wem::NodeKind::Sc2RibbonEmitter || node.kind == wem::NodeKind::ForceField ||
             node.kind == wem::NodeKind::VertexWarp)
        restRate = 1.0f;

    // A StarCraft system bursts too: a keyed squirt emits where its rate
    // rests at zero, as a copy that only squirts does.
    const wem::AnimChannel* squirt =
        std::holds_alternative<wem::Sc2ParticleEmitterPayload>(node.payload)
            ? FindChannel(host, NodeTarget(effect, wem::Channel::EmitterProperty,
                                           wem::EmitterPropertySub(static_cast<u32>(
                                               wem::Sc2ParticleProperty::SquirtAmount))))
            : nullptr;

    // A PopcornFX emitter plays only in the animations its guide allows.
    std::optional<renderer::corn_effects::CornGuide> guide;
    if (const auto* corn = std::get_if<wem::Wc3CornEmitterPayload>(&node.payload))
        guide = renderer::corn_effects::CornGuide::Parse(corn->animVisibilityGuide);

    for (u32 c = 0; c < document.clips.size(); ++c) {
        const wem::Clip& clip = document.clips[c];
        if (clip.model != model || wem::IsGlobalLoop(clip) || (guide && !guide->Allows(clip.name)))
            continue;
        const u32 durationMs = static_cast<u32>(std::max(clip.duration, 0.0f) * 1000.0f);
        for (u32 ms = 0;; ms = std::min(ms + 33u, durationMs)) {
            PoseTime when;
            when.clip = c;
            when.ms = ms;
            when.globalMs = static_cast<i32>(ms);
            const f32 r = rate ? FloatOf(SampleChannel(document, model, *rate, when), restRate) : restRate;
            const f32 v = visibility ? FloatOf(SampleChannel(document, model, *visibility, when), 1.0f) : 1.0f;
            u32 burst = 0;
            if (squirt) {
                const std::vector<u8> bytes = SampleChannel(document, model, *squirt, when);
                if (bytes.size() >= sizeof burst)
                    std::memcpy(&burst, bytes.data(), sizeof burst);
            }
            if ((r > 0.0f || burst > 0) && v > 0.0f) {
                emits[c] = 1;
                break;
            }
            if (ms >= durationMs)
                break;
        }
    }
    return emits;
}

std::vector<u8> MovesIn(const wem::Document& document, u32 model, u32 node) {
    std::vector<u8> moves(document.clips.size(), 0);
    if (model >= document.models.size() || node >= document.models[model].nodes.size())
        return moves;
    // A step of one Warcraft III unit, in the document's.
    const f32 step = EditSize(document, 1.0f);
    for (u32 c = 0; c < document.clips.size(); ++c) {
        const wem::Clip& clip = document.clips[c];
        if (clip.model != model || wem::IsGlobalLoop(clip))
            continue;
        const u32 durationMs = static_cast<u32>(std::max(clip.duration, 0.0f) * 1000.0f);
        std::optional<Vector3f> last;
        for (u32 ms = 0;; ms = std::min(ms + 33u, durationMs)) {
            PoseTime when;
            when.clip = c;
            when.ms = ms;
            when.globalMs = static_cast<i32>(ms);
            const NodePose pose = PoseNodes(document, model, when, {}, /*constrain=*/false);
            if (node < pose.frame.size()) {
                const Vector3f at{pose.frame[node].data[3][0], pose.frame[node].data[3][1],
                                  pose.frame[node].data[3][2]};
                if (last && (at - *last).length() >= step) {
                    moves[c] = 1;
                    break;
                }
                last = at;
            }
            if (ms >= durationMs)
                break;
        }
    }
    return moves;
}

i32 SequenceOfClip(const wem::Document& document, u32 model, u32 clip) {
    if (clip >= document.clips.size() || document.clips[clip].model != model ||
        wem::IsGlobalLoop(document.clips[clip]))
        return -1;
    i32 sequence = 0;
    for (u32 c = 0; c < clip; ++c)
        sequence += document.clips[c].model == model && !wem::IsGlobalLoop(document.clips[c]) ? 1 : 0;
    return sequence;
}

u32 ClipOfSequence(const wem::Document& document, u32 model, i32 sequence) {
    i32 at = 0;
    for (u32 c = 0; c < document.clips.size(); ++c) {
        if (document.clips[c].model != model || wem::IsGlobalLoop(document.clips[c]))
            continue;
        if (at++ == sequence)
            return c;
    }
    return wem::kInvalidIndex;
}

} // namespace whiteout::flakes::edit
