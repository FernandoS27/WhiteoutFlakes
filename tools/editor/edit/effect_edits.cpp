#include "edit/effect_edits.h"

#include "edit/anim_channels.h"
#include "edit/effect_gizmo_math.h"
#include "edit/effect_stage_doc.h"
#include "edit/scene_edits.h"

#include <whiteout/models/wem/scene_ops.h>

#include <algorithm>
#include <cstring>
#include <vector>

namespace whiteout::flakes::edit {

CreateTool EffectTool(wem::NodeKind kind) {
    switch (kind) {
    case wem::NodeKind::Wc3ParticleEmitter1:
        return CreateTool::Particle;
    case wem::NodeKind::Wc3ParticleEmitter2:
        return CreateTool::Particle2;
    case wem::NodeKind::Wc3RibbonEmitter:
        return CreateTool::Ribbon;
    case wem::NodeKind::Wc3CornEmitter:
        return CreateTool::Corn;
    case wem::NodeKind::Sc2ParticleEmitter:
        return CreateTool::Sc2Particle;
    case wem::NodeKind::Sc2RibbonEmitter:
        return CreateTool::Sc2Ribbon;
    case wem::NodeKind::ForceField:
        return CreateTool::ForceField;
    case wem::NodeKind::VertexWarp:
        return CreateTool::VertexWarp;
    default:
        return CreateTool::Count;
    }
}

void SeedEffectMedians(NodeDraft& draft) {
    if (auto* pre2 = std::get_if<wem::Wc3ParticleEmitter2Payload>(&draft.node.payload)) {
        pre2->width = 5.0f;
        pre2->length = 5.0f;
    } else if (auto* ribbon = std::get_if<wem::Wc3RibbonEmitterPayload>(&draft.node.payload)) {
        ribbon->heightAbove = 20.0f;
        ribbon->heightBelow = 20.0f;
    }
}

void SeedSplineEnd(NodeDraft& draft, const Vector3f& at) {
    // Across the stage's first view (`StageOptions::across`), so its arch is
    // seen side on, not end on.
    if (draft.tool == CreateTool::Sc2SplineRibbon)
        draft.end = at + Vector3f{0.0f, 1.0f, 0.0f};
}

NodeDraft EffectDraft(const wem::NodeTree& tree, CreateTool tool, u32 parent, const std::string& name) {
    NodeDraft draft = BeginDraft(tool, tree, parent, name);
    SeedEffectMedians(draft);
    // At the parent: a pivot rig takes the position as the pivot (AddNode's
    // ConformPivots), and the effect is born where its parent stands.
    const wem::Transform parentWorld =
        draft.node.parent == wem::kInvalidNode ? wem::Transform{} : tree.worldBind(draft.node.parent);
    wem::Transform world;
    world.translation = parentWorld.translation;
    draft.node.local = wem::Compose(wem::Inverse(parentWorld), world);
    SeedSplineEnd(draft, world.translation);
    return draft;
}

NodeAddEdit AddEmissionPoint(wem::NodeTree& tree, u32 source, u32 bone) {
    const auto* system =
        source < tree.size() ? std::get_if<wem::Sc2ParticleEmitterPayload>(&tree.nodes[source].payload) : nullptr;
    if (!system || system->isCopy() || bone >= tree.size())
        return {};
    wem::Node copy;
    copy.kind = wem::NodeKind::Sc2ParticleEmitter;
    copy.parent = bone;
    copy.name = UniqueNodeName(tree, tree.nodes[source].name + "_copy");
    wem::Sc2ParticleEmitterPayload payload;
    payload.copyOf = source;
    payload.emissionRate = system->emissionRate;
    payload.squirtAmount = system->squirtAmount;
    copy.payload = std::move(payload);
    return AddNode(tree, std::move(copy));
}

NodeAddEdit NewEffect(wem::NodeTree& tree, CreateTool tool, u32 parent, const std::string& name) {
    return AddNode(tree, EffectDraft(tree, tool, parent, name).node);
}

namespace {

/// Every float @p channel holds in @p clips, mapped by @p map(value, isValue,
/// interp, component) where @p components has the component's bit, after the
/// clips are put back as the grab found them when @p restore: the drag maps
/// from the capture every frame, never from its own last frame.
template <class F>
void MapTrack(wem::Document& document, u32 model, const AnimCapture& clips, u32 channel,
              const std::vector<u8>& initBefore, bool restore, u32 components, F&& map) {
    const auto mapBytes = [&](std::vector<u8>& bytes, usize per, usize count, wem::Interpolation interp) {
        if (count == 0 || per == 0)
            return;
        const usize floats = bytes.size() / sizeof(f32);
        const usize width = floats / (count * per);
        for (usize k = 0; k < count; ++k)
            for (usize v = 0; v < per; ++v)
                for (usize e = 0; e < width; ++e) {
                    if (e < 32 && !(components & (1u << e)))
                        continue;
                    u8* at = bytes.data() + ((k * per + v) * width + e) * sizeof(f32);
                    f32 value = 0.0f;
                    std::memcpy(&value, at, sizeof(f32));
                    value = map(value, v == 0, interp, e);
                    std::memcpy(at, &value, sizeof(f32));
                }
    };
    for (usize i = 0; i < clips.clips.size(); ++i) {
        const u32 c = clips.clips[i];
        if (c >= document.clips.size() || i >= clips.before.size())
            continue;
        if (restore)
            document.clips[c] = clips.before[i];
        for (wem::SubTrackContainer& container : document.clips[c].containers)
            for (wem::SubTrack& track : container.subTracks)
                if (track.channel == channel)
                    mapBytes(track.values, wem::ValuesPerKey(track.interp), track.times.size(), track.interp);
    }
    if (model < document.models.size())
        if (wem::AnimChannel* found = document.models[model].animChannels.find(channel)) {
            found->initValue = initBefore;
            mapBytes(found->initValue, 1, 1, wem::Interpolation::Linear);
        }
}

} // namespace

TrackCapture CaptureTrack(const wem::Document& document, u32 model, u32 channel) {
    TrackCapture capture;
    capture.channel = channel;
    // Every clip holding a key of it, a window's bracket keys included, so
    // the whole track moves as one.
    std::vector<u32> clips;
    for (u32 c = 0; c < document.clips.size(); ++c) {
        if (document.clips[c].model != model)
            continue;
        bool holds = false;
        for (const wem::SubTrackContainer& container : document.clips[c].containers)
            for (const wem::SubTrack& track : container.subTracks)
                holds |= track.channel == channel && !track.times.empty();
        if (holds)
            clips.push_back(c);
    }
    capture.clips = CaptureClips(document, model, std::move(clips));
    if (model < document.models.size())
        if (const wem::AnimChannel* found = document.models[model].animChannels.find(channel))
            capture.initBefore = found->initValue;
    return capture;
}

void ScaleChannelTrack(wem::Document& document, u32 model, f32 k, const TrackCapture& capture, u32 components) {
    MapTrack(document, model, capture.clips, capture.channel, capture.initBefore, true, components,
             [k](f32 value, bool, wem::Interpolation, usize) { return value * k; });
}

void OffsetChannelTrack(wem::Document& document, u32 model, f32 offset, const TrackCapture& capture,
                        u32 components) {
    // A Bezier key's handles are positions and move with it; a Hermite key's
    // tangents are slopes, which an offset leaves alone.
    MapTrack(document, model, capture.clips, capture.channel, capture.initBefore, true, components,
             [offset](f32 value, bool isValue, wem::Interpolation interp, usize) {
                 return isValue || interp == wem::Interpolation::Bezier ? value + offset : value;
             });
}

TracksCapture CaptureTracks(const wem::Document& document, u32 model, std::vector<u32> channels) {
    TracksCapture capture;
    std::vector<u32> clips;
    for (u32 c = 0; c < document.clips.size(); ++c) {
        if (document.clips[c].model != model)
            continue;
        bool holds = false;
        for (const wem::SubTrackContainer& container : document.clips[c].containers)
            for (const wem::SubTrack& track : container.subTracks)
                holds |= !track.times.empty() &&
                         std::find(channels.begin(), channels.end(), track.channel) != channels.end();
        if (holds)
            clips.push_back(c);
    }
    capture.clips = CaptureClips(document, model, std::move(clips));
    for (const u32 channel : channels) {
        const wem::AnimChannel* found =
            model < document.models.size() ? document.models[model].animChannels.find(channel) : nullptr;
        capture.initsBefore.push_back(found ? found->initValue : std::vector<u8>{});
    }
    capture.channels = std::move(channels);
    return capture;
}

void OffsetChannelTracks(wem::Document& document, u32 model, std::span<const Vector3f> offsets,
                         const TracksCapture& capture) {
    for (usize i = 0; i < capture.channels.size() && i < offsets.size(); ++i) {
        // Each channel's own pass over the clips as captured, the clips put
        // back only by the first: the later ones map what it left.
        const Vector3f& offset = offsets[i];
        MapTrack(document, model, capture.clips, capture.channels[i], capture.initsBefore[i], i == 0, 0b111u,
                 [&offset](f32 value, bool isValue, wem::Interpolation interp, usize component) {
                     const f32 by = component == 0 ? offset.x : component == 1 ? offset.y : offset.z;
                     return isValue || interp == wem::Interpolation::Bezier ? value + by : value;
                 });
    }
}

EffectValueEdit FinishTracksEdit(const wem::Document& document, u32 model, const TracksCapture& capture,
                                 NodePropsEdit props) {
    EffectValueEdit edit;
    edit.props = std::move(props);
    edit.keys = DiffClips(document, model, capture.clips);
    if (model < document.models.size())
        for (usize i = 0; i < capture.channels.size(); ++i)
            if (const wem::AnimChannel* channel = document.models[model].animChannels.find(capture.channels[i]))
                if (channel->initValue != capture.initsBefore[i])
                    edit.inits.push_back({capture.channels[i], capture.initsBefore[i], channel->initValue});
    return edit;
}

EffectValueEdit FinishTrackEdit(const wem::Document& document, u32 model, const TrackCapture& capture,
                                NodePropsEdit props) {
    EffectValueEdit edit;
    edit.props = std::move(props);
    edit.keys = DiffClips(document, model, capture.clips);
    if (model < document.models.size())
        if (const wem::AnimChannel* channel = document.models[model].animChannels.find(capture.channel))
            if (channel->initValue != capture.initBefore)
                edit.inits.push_back({capture.channel, capture.initBefore, channel->initValue});
    return edit;
}

u32 PropertyChannel(const wem::Model& model, u32 node, u32 property, u32 element) {
    wem::TrackTarget target;
    target.kind = wem::TrackTarget::Kind::Node;
    target.node = node;
    target.channel = wem::Channel::EmitterProperty;
    target.sub = wem::EmitterPropertySub(property, element);
    const wem::AnimChannel* channel = FindChannel(model, target);
    return channel ? channel->id : kNoChannel;
}

bool PropertyKeyed(const wem::Document& document, u32 model, u32 node, u32 property, u32 element) {
    const u32 channel = PropertyChannel(document.models[model], node, property, element);
    return channel != kNoChannel && ClipsKeying(document, model, channel).Keyed();
}

std::span<const wem::Sc2ParticleProperty> Sc2LifeLaneProperties(u32 lane) {
    using SP = wem::Sc2ParticleProperty;
    static constexpr SP kSize[] = {SP::SizeAnimation};
    static constexpr SP kColour[] = {SP::ColorStart, SP::ColorMid, SP::ColorEnd};
    static constexpr SP kRotation[] = {SP::RotationAnimation};
    return lane == 0 ? std::span<const SP>(kSize) : lane == 3 ? std::span<const SP>(kRotation) : kColour;
}

bool Sc2LifeKeysKeyed(const wem::Document& document, u32 model, u32 node, u32 lane) {
    if (model >= document.models.size())
        return false;
    for (const wem::Sc2ParticleProperty property : Sc2LifeLaneProperties(lane))
        if (PropertyKeyed(document, model, node, static_cast<u32>(property)))
            return true;
    return false;
}

// ---- A spline shape's points (X2, D§3.4) ----

f32 SplineJoinTolerance(std::span<const Vector3f> points) {
    if (points.empty())
        return 1e-6f;
    Vector3f lo = points.front(), hi = points.front();
    for (const Vector3f& p : points) {
        lo = {std::min(lo.x, p.x), std::min(lo.y, p.y), std::min(lo.z, p.z)};
        hi = {std::max(hi.x, p.x), std::max(hi.y, p.y), std::max(hi.z, p.z)};
    }
    return std::max(0.001f * (hi - lo).length(), 1e-6f);
}

std::vector<u32> SplineJoinedPoints(std::span<const Vector3f> points, u32 point, f32 tolerance) {
    std::vector<u32> out{point};
    if (point % 4 == 3 && point + 1 < points.size() && (points[point] - points[point + 1]).length() <= tolerance)
        out.push_back(point + 1);
    if (point % 4 == 0 && point >= 1 && (points[point] - points[point - 1]).length() <= tolerance)
        out.push_back(point - 1);
    return out;
}

std::optional<SplineNeighbour> SplineNeighbourOf(std::span<const Vector3f> points, u32 point, f32 tolerance) {
    // A segment's second point leans on its start, its third on its end.
    if (point % 4 == 1 && point >= 3 && (points[point - 1] - points[point - 2]).length() <= tolerance)
        return SplineNeighbour{point - 3, point - 1};
    if (point % 4 == 2 && point + 3 < points.size() && (points[point + 1] - points[point + 2]).length() <= tolerance)
        return SplineNeighbour{point + 3, point + 1};
    return std::nullopt;
}

bool SplineSmoothAt(std::span<const Vector3f> points, u32 point, f32 tolerance) {
    const std::optional<SplineNeighbour> n = SplineNeighbourOf(points, point, tolerance);
    if (!n)
        return false;
    const Vector3f a = points[point] - points[n->joint];
    const Vector3f c = points[n->point] - points[n->joint];
    if (a.length() <= tolerance || c.length() <= tolerance)
        return false;
    return -a.dot(c) / (a.length() * c.length()) >= std::cos(1.0f * 3.14159265f / 180.0f);
}

Vector3f SplineMirrored(std::span<const Vector3f> points, const SplineNeighbour& n, const Vector3f& moved) {
    const Vector3f d = moved - points[n.joint];
    const f32 length = d.length();
    if (length < 1e-9f)
        return points[n.point];
    return points[n.joint] - d * ((points[n.point] - points[n.joint]).length() / length);
}

bool AddSplineSegment(wem::Sc2ParticleEmitterPayload& p) {
    std::vector<Vector3f> next;
    const usize count = p.splinePoints.size() / 4 * 4;
    if (count == 0) {
        for (int i = 0; i < 4; ++i)
            next.push_back({0.5f * static_cast<f32>(i), 0.0f, 0.0f});
    } else {
        // Straight on from the last end, at its tangent's length.
        const Vector3f c0 = p.splinePoints[count - 4].initValue, c2 = p.splinePoints[count - 2].initValue;
        const Vector3f c3 = p.splinePoints[count - 1].initValue;
        Vector3f d = c3 - c2;
        if (d.length() < 1e-6f)
            d = (c3 - c0) * (1.0f / 3.0f);
        if (d.length() < 1e-6f)
            d = {0.5f, 0.0f, 0.0f};
        for (int i = 0; i < 4; ++i)
            next.push_back(c3 + d * static_cast<f32>(i));
    }
    p.splinePoints.resize(count);
    for (const Vector3f& at : next) {
        p.splinePoints.emplace_back();
        p.splinePoints.back().initValue = at;
    }
    return true;
}

bool DeleteSplineSegment(wem::Sc2ParticleEmitterPayload& p, u32 segment) {
    if (static_cast<usize>(segment) * 4 + 4 > p.splinePoints.size())
        return false;
    p.splinePoints.erase(p.splinePoints.begin() + segment * 4, p.splinePoints.begin() + segment * 4 + 4);
    return true;
}

bool JoinSplineSegments(wem::Sc2ParticleEmitterPayload& p, u32 segment) {
    const usize end = static_cast<usize>(segment) * 4 + 3;
    if (end + 1 >= p.splinePoints.size())
        return false;
    Vector3f& a = p.splinePoints[end].initValue;
    Vector3f& b = p.splinePoints[end + 1].initValue;
    if (a == b)
        return false;
    a = b = (a + b) * 0.5f;
    return true;
}

bool Sc2LinkTarget(const wem::NodeTree& tree, u32 node, u32 child) {
    if (child >= tree.size() || child == node || tree.nodes[child].removed)
        return false;
    const auto* system = std::get_if<wem::Sc2ParticleEmitterPayload>(&tree.nodes[child].payload);
    return system && !system->isCopy();
}

u8 Sc2LinkProblems(const wem::NodeTree& tree, u32 node, Sc2Link link) {
    const auto* p = node < tree.size() ? std::get_if<wem::Sc2ParticleEmitterPayload>(&tree.nodes[node].payload) : nullptr;
    if (!p)
        return 0;
    u8 problems = 0;
    if (link == Sc2Link::Trail) {
        const bool linked = p->trailLink < tree.size();
        const bool flag = (p->flags & kSc2SpawnTrailing) != 0;
        if (linked && !flag)
            problems |= kSc2LinkNoFlag;
        if (flag && !linked)
            problems |= kSc2LinkFlagOnly;
        return problems;
    }
    if (p->collisionSpawn >= tree.size())
        return 0;
    if (const auto* child = std::get_if<wem::Sc2ParticleEmitterPayload>(&tree.nodes[p->collisionSpawn].payload);
        child && (child->additionalFlags & kSc2WorldSpace) == 0)
        problems |= kSc2LinkChildLocal;
    // Objects are other units, which a viewer has none of.
    if ((p->flags & kSc2CollideTerrain) == 0)
        problems |= kSc2LinkNoCollision;
    return problems;
}

bool ApplySc2Link(const wem::NodeTree& tree, u32 node, wem::Sc2ParticleEmitterPayload& p, Sc2Link link, u32 child,
                  bool withFlag) {
    if (child != wem::kInvalidNode && !Sc2LinkTarget(tree, node, child))
        return false;
    if (link == Sc2Link::Collision) {
        p.collisionSpawn = child;
        return true;
    }
    p.trailLink = child;
    if (withFlag)
        p.flags = child != wem::kInvalidNode ? p.flags | kSc2SpawnTrailing : p.flags & ~kSc2SpawnTrailing;
    return true;
}

Sc2ModelsNote ApplySc2Models(wem::Sc2ParticleEmitterPayload& p, const Sc2ModelsRequest& request) {
    Sc2ModelsNote note = Sc2ModelsNote::None;
    if (request.paths) {
        p.models.clear();
        for (const std::string& path : *request.paths)
            if (!path.empty()) {
                wem::AssetKey key;
                key.path = path;
                p.models.push_back(std::move(key));
            }
    }
    const auto set = [](u32& word, u32 bit, bool on) { word = on ? word | bit : word & ~bit; };
    if (request.useModel)
        set(p.flags, kSc2ModelParticles, *request.useModel);
    if (request.swapYZ)
        set(p.flags, kSc2SwapYZ, *request.swapYZ);
    if (request.randomAxis)
        set(p.rotationFlags, kSc2RandomSpinAxis, *request.randomAxis);
    if ((p.flags & kSc2ModelParticles) && p.models.empty()) {
        p.flags &= ~kSc2ModelParticles;
        note = request.useModel && *request.useModel ? Sc2ModelsNote::Refused : Sc2ModelsNote::TurnedOff;
    }
    return note;
}

bool ReverseSpline(wem::Sc2ParticleEmitterPayload& p) {
    if (p.splinePoints.size() < 4)
        return false;
    // Each segment backwards and the segments in turn: t runs the other way,
    // and the bounds with it.
    p.splinePoints.resize(p.splinePoints.size() / 4 * 4);
    std::reverse(p.splinePoints.begin(), p.splinePoints.end());
    const f32 lower = p.lowerBound.initValue;
    p.lowerBound.initValue = 1.0f - p.upperBound.initValue;
    p.upperBound.initValue = 1.0f - lower;
    return true;
}

bool SplinePointsKeyed(const wem::Document& document, u32 model, u32 node) {
    const auto* p = std::get_if<wem::Sc2ParticleEmitterPayload>(&document.models[model].nodes.nodes[node].payload);
    if (!p)
        return false;
    for (u32 i = 0; i < p->splinePoints.size(); ++i)
        if (PropertyKeyed(document, model, node, static_cast<u32>(wem::Sc2ParticleProperty::SplinePoint), i))
            return true;
    return false;
}

namespace {

wem::Wc3ParticleEmitter2Payload& Pre2(wem::Node& node) {
    return std::get<wem::Wc3ParticleEmitter2Payload>(node.payload);
}

wem::Wc3ParticleEmitter1Payload& Prem(wem::Node& node) {
    return std::get<wem::Wc3ParticleEmitter1Payload>(node.payload);
}

wem::Wc3RibbonEmitterPayload& Ribb(wem::Node& node) {
    return std::get<wem::Wc3RibbonEmitterPayload>(node.payload);
}

wem::Sc2ParticleEmitterPayload& Par(wem::Node& node) {
    return std::get<wem::Sc2ParticleEmitterPayload>(node.payload);
}

wem::Sc2RibbonEmitterPayload& Rib(wem::Node& node) {
    return std::get<wem::Sc2RibbonEmitterPayload>(node.payload);
}

/// The spline point a spline ribbon's end tangent handle edits. A ribbon with
/// none answers a scratch value, which no handle is offered for.
Vector3f& EndTangent(wem::Node& node) {
    static Vector3f none;
    auto& points = std::get<wem::Sc2RibbonEmitterPayload>(node.payload).splinePoints;
    return points.empty() ? none : points.front().endTangent;
}

/// A spline ribbon's one SRIB; a scratch one for a ribbon without.
wem::Sc2RibbonSplinePoint& Spline(wem::Node& node) {
    static wem::Sc2RibbonSplinePoint none;
    auto& points = std::get<wem::Sc2RibbonEmitterPayload>(node.payload).splinePoints;
    return points.empty() ? none : points.front();
}

wem::ForceFieldPayload& For(wem::Node& node) {
    return std::get<wem::ForceFieldPayload>(node.payload);
}

wem::VertexWarpPayload& Wrp(wem::Node& node) {
    return std::get<wem::VertexWarpPayload>(node.payload);
}

using P2 = wem::Wc3Particle2Property;
using PR = wem::Wc3RibbonProperty;
using P1 = wem::Wc3Particle1Property;
constexpr wem::NodeKind kPrem = wem::NodeKind::Wc3ParticleEmitter1;
constexpr wem::NodeKind kPre2 = wem::NodeKind::Wc3ParticleEmitter2;
constexpr wem::NodeKind kRibb = wem::NodeKind::Wc3RibbonEmitter;
using SP = wem::Sc2ParticleProperty;
using SR = wem::Sc2RibbonProperty;
using FF = wem::ForceFieldProperty;
using VW = wem::VertexWarpProperty;
constexpr wem::NodeKind kPar = wem::NodeKind::Sc2ParticleEmitter;
constexpr wem::NodeKind kRib = wem::NodeKind::Sc2RibbonEmitter;
constexpr wem::NodeKind kFor = wem::NodeKind::ForceField;
constexpr wem::NodeKind kWrp = wem::NodeKind::VertexWarp;

constexpr f32 kAny = 1e30f;

// The form's ranges (node_payload_forms.cpp): `Positive` fields from 0.
const EffectField kFields[] = {
    {"speed", kPre2, [](wem::Node& n) { return &Pre2(n).speed; }, static_cast<u32>(P2::Speed), false, -kAny},
    {"variation", kPre2, [](wem::Node& n) { return &Pre2(n).variation; }, static_cast<u32>(P2::Variation), false, 0.0f},
    {"latitude", kPre2, [](wem::Node& n) { return &Pre2(n).latitude; }, static_cast<u32>(P2::Latitude), true, -kAny},
    {"gravity", kPre2, [](wem::Node& n) { return &Pre2(n).gravity; }, static_cast<u32>(P2::Gravity), false, -kAny},
    {"emission_rate", kPre2, [](wem::Node& n) { return &Pre2(n).emissionRate; }, static_cast<u32>(P2::EmissionRate),
     false, 0.0f},
    {"width", kPre2, [](wem::Node& n) { return &Pre2(n).width; }, static_cast<u32>(P2::Width), false, 0.0f},
    {"length", kPre2, [](wem::Node& n) { return &Pre2(n).length; }, static_cast<u32>(P2::Length), false, 0.0f},
    {"lifespan", kPre2, [](wem::Node& n) { return &Pre2(n).lifespan; }, kNoProperty, false, 0.0f},
    {"middle_time", kPre2, [](wem::Node& n) { return &Pre2(n).time; }, kNoProperty, false, 0.0f, 1.0f},
    {"start_size", kPre2, [](wem::Node& n) { return &Pre2(n).start.scaling; }, kNoProperty, false, 0.0f},
    {"middle_size", kPre2, [](wem::Node& n) { return &Pre2(n).middle.scaling; }, kNoProperty, false, 0.0f},
    {"end_size", kPre2, [](wem::Node& n) { return &Pre2(n).end.scaling; }, kNoProperty, false, 0.0f},
    {"tail_length", kPre2, [](wem::Node& n) { return &Pre2(n).tailLength; }, kNoProperty, false, 0.0f},
    {"height_above", kRibb, [](wem::Node& n) { return &Ribb(n).heightAbove; }, static_cast<u32>(PR::HeightAbove), false,
     0.0f},
    {"height_below", kRibb, [](wem::Node& n) { return &Ribb(n).heightBelow; }, static_cast<u32>(PR::HeightBelow), false,
     0.0f},
    {"lifespan", kRibb, [](wem::Node& n) { return &Ribb(n).lifespan; }, kNoProperty, false, 0.0f},
    {"gravity", kRibb, [](wem::Node& n) { return &Ribb(n).gravity; }, kNoProperty, false, -kAny},
    // A PREM's angles are radians, as the payload stores them.
    {"latitude", kPrem, [](wem::Node& n) { return &Prem(n).latitude; }, static_cast<u32>(P1::Latitude), true, -kAny},
    {"longitude", kPrem, [](wem::Node& n) { return &Prem(n).longitude; }, static_cast<u32>(P1::Longitude), true,
     -kAny},
    {"speed", kPrem, [](wem::Node& n) { return &Prem(n).speed; }, static_cast<u32>(P1::Speed), false, -kAny},
    {"gravity", kPrem, [](wem::Node& n) { return &Prem(n).gravity; }, static_cast<u32>(P1::Gravity), false, -kAny},
    {"lifespan", kPrem, [](wem::Node& n) { return &Prem(n).lifespan; }, static_cast<u32>(P1::Lifespan), false, 0.0f},
    {"emission_rate", kPrem, [](wem::Node& n) { return &Prem(n).emissionRate; }, static_cast<u32>(P1::EmissionRate),
     false, 0.0f},
    // StarCraft II's: a property's rest value, `initValue`. Yaw and pitch are degrees,
    // the spreads radians, as the runtime reads them.
    {"emission_rate", kPar, [](wem::Node& n) { return &Par(n).emissionRate.initValue; },
     static_cast<u32>(SP::EmissionRate), false, 0.0f},
    {"speed", kPar, [](wem::Node& n) { return &Par(n).initialSpeed.initValue; }, static_cast<u32>(SP::InitialSpeed),
     false, -kAny},
    {"speed_random", kPar, [](wem::Node& n) { return &Par(n).initialSpeedRandom.initValue; },
     static_cast<u32>(SP::InitialSpeedRandom), false, -kAny},
    {"yaw", kPar, [](wem::Node& n) { return &Par(n).initialYaw.initValue; }, static_cast<u32>(SP::InitialYaw), true,
     -kAny},
    {"pitch", kPar, [](wem::Node& n) { return &Par(n).initialPitch.initValue; }, static_cast<u32>(SP::InitialPitch),
     true, -kAny},
    {"spread_horizontal", kPar, [](wem::Node& n) { return &Par(n).initialHorizontal.initValue; },
     static_cast<u32>(SP::InitialHorizontal), true, -kAny},
    {"spread_vertical", kPar, [](wem::Node& n) { return &Par(n).initialVertical.initValue; },
     static_cast<u32>(SP::InitialVertical), true, -kAny},
    {"lifespan", kPar, [](wem::Node& n) { return &Par(n).lifetime.initValue; }, static_cast<u32>(SP::Lifetime), false,
     0.0f},
    {"lifespan_random", kPar, [](wem::Node& n) { return &Par(n).lifetimeRandom.initValue; },
     static_cast<u32>(SP::LifetimeRandom), false, 0.0f},
    {"outer_radius", kPar, [](wem::Node& n) { return &Par(n).outerRadius.initValue; },
     static_cast<u32>(SP::OuterRadius), false, 0.0f},
    {"inner_radius", kPar, [](wem::Node& n) { return &Par(n).innerRadius.initValue; },
     static_cast<u32>(SP::InnerRadius), false, 0.0f},
    {"gravity", kPar, [](wem::Node& n) { return &Par(n).gravity; }, kNoProperty, false, -kAny},
    // A shape's extents, each one component of its channel (L5), and a
    // spline's bounds.
    {"shape_outer_x", kPar, [](wem::Node& n) { return &Par(n).shapeOuter.initValue.x; },
     static_cast<u32>(SP::ShapeOuter), false, 0.0f, 1e30f, 0},
    {"shape_outer_y", kPar, [](wem::Node& n) { return &Par(n).shapeOuter.initValue.y; },
     static_cast<u32>(SP::ShapeOuter), false, 0.0f, 1e30f, 1},
    {"shape_outer_z", kPar, [](wem::Node& n) { return &Par(n).shapeOuter.initValue.z; },
     static_cast<u32>(SP::ShapeOuter), false, 0.0f, 1e30f, 2},
    {"shape_inner_x", kPar, [](wem::Node& n) { return &Par(n).shapeInner.initValue.x; },
     static_cast<u32>(SP::ShapeInner), false, 0.0f, 1e30f, 0},
    {"shape_inner_y", kPar, [](wem::Node& n) { return &Par(n).shapeInner.initValue.y; },
     static_cast<u32>(SP::ShapeInner), false, 0.0f, 1e30f, 1},
    {"shape_inner_z", kPar, [](wem::Node& n) { return &Par(n).shapeInner.initValue.z; },
     static_cast<u32>(SP::ShapeInner), false, 0.0f, 1e30f, 2},
    {"lower_bound", kPar, [](wem::Node& n) { return &Par(n).lowerBound.initValue; },
     static_cast<u32>(SP::LowerBound), false, -kAny},
    {"upper_bound", kPar, [](wem::Node& n) { return &Par(n).upperBound.initValue; },
     static_cast<u32>(SP::UpperBound), false, -kAny},
    {"drag", kPar, [](wem::Node& n) { return &Par(n).drag; }, kNoProperty, false, 0.0f},
    // Its Field (X4): the kill sphere's stored square, the noise, the bounce.
    {"kill_radius", kPar, [](wem::Node& n) { return &Par(n).killRadius; }, kNoProperty, false, 0.0f},
    {"noise_amplitude", kPar, [](wem::Node& n) { return &Par(n).noiseAmplitude; }, kNoProperty, false, 0.0f},
    {"noise_edge", kPar, [](wem::Node& n) { return &Par(n).noiseEdge; }, kNoProperty, false, 0.0f, 1.0f},
    {"bounce", kPar, [](wem::Node& n) { return &Par(n).bounce; }, kNoProperty, false, 0.0f},
    {"friction", kPar, [](wem::Node& n) { return &Par(n).friction; }, kNoProperty, false, 0.0f},
    // Its Look (X5): the three size and rotation keys (radians), each one
    // component of its channel, the size's mid time, a tail, the facing and a
    // pinned quad's offset.
    {"size_start", kPar, [](wem::Node& n) { return &Par(n).sizeAnimation.initValue.x; },
     static_cast<u32>(SP::SizeAnimation), false, 0.0f, 1e30f, 0},
    {"size_middle", kPar, [](wem::Node& n) { return &Par(n).sizeAnimation.initValue.y; },
     static_cast<u32>(SP::SizeAnimation), false, 0.0f, 1e30f, 1},
    {"size_end", kPar, [](wem::Node& n) { return &Par(n).sizeAnimation.initValue.z; },
     static_cast<u32>(SP::SizeAnimation), false, 0.0f, 1e30f, 2},
    {"rotation_start", kPar, [](wem::Node& n) { return &Par(n).rotationAnimation.initValue.x; },
     static_cast<u32>(SP::RotationAnimation), true, -kAny, 1e30f, 0},
    {"rotation_middle", kPar, [](wem::Node& n) { return &Par(n).rotationAnimation.initValue.y; },
     static_cast<u32>(SP::RotationAnimation), true, -kAny, 1e30f, 1},
    {"rotation_end", kPar, [](wem::Node& n) { return &Par(n).rotationAnimation.initValue.z; },
     static_cast<u32>(SP::RotationAnimation), true, -kAny, 1e30f, 2},
    {"size_mid_time", kPar, [](wem::Node& n) { return &Par(n).sizeMidTime; }, kNoProperty, false, 0.0f, 1.0f},
    {"tail_length", kPar, [](wem::Node& n) { return &Par(n).tailLength; }, kNoProperty, false, 0.0f},
    {"instance_angle_x", kPar, [](wem::Node& n) { return &Par(n).instanceAngle.x; }, kNoProperty, false, -kAny},
    {"instance_angle_y", kPar, [](wem::Node& n) { return &Par(n).instanceAngle.y; }, kNoProperty, false, -kAny},
    {"instance_angle_z", kPar, [](wem::Node& n) { return &Par(n).instanceAngle.z; }, kNoProperty, false, -kAny},
    {"instance_distance", kPar, [](wem::Node& n) { return &Par(n).instanceDistance; }, kNoProperty, false, -kAny},
    {"speed", kRib, [](wem::Node& n) { return &Rib(n).initialSpeed.initValue; }, static_cast<u32>(SR::InitialSpeed),
     false, -kAny},
    {"yaw", kRib, [](wem::Node& n) { return &Rib(n).initialYaw.initValue; }, static_cast<u32>(SR::InitialYaw), true,
     -kAny},
    {"pitch", kRib, [](wem::Node& n) { return &Rib(n).initialPitch.initValue; }, static_cast<u32>(SR::InitialPitch),
     true, -kAny},
    {"lifespan", kRib, [](wem::Node& n) { return &Rib(n).lifetime.initValue; }, static_cast<u32>(SR::Lifetime), false,
     0.0f},
    {"max_length", kRib, [](wem::Node& n) { return &Rib(n).maxLength.initValue; }, static_cast<u32>(SR::MaxLength),
     false, 0.0f},
    {"inner_radius", kRib, [](wem::Node& n) { return &Rib(n).innerRadius; }, kNoProperty, false, 0.0f},
    // The birth size, which is the width a ribbon is laid at.
    {"span", kRib, [](wem::Node& n) { return &Rib(n).sizeAnimation.initValue.x; }, kNoProperty, false, 0.0f},
    {"end_tangent_x", kRib, [](wem::Node& n) { return &EndTangent(n).x; }, kNoProperty, false, -kAny},
    {"end_tangent_y", kRib, [](wem::Node& n) { return &EndTangent(n).y; }, kNoProperty, false, -kAny},
    {"end_tangent_z", kRib, [](wem::Node& n) { return &EndTangent(n).z; }, kNoProperty, false, -kAny},
    {"gravity", kRib, [](wem::Node& n) { return &Rib(n).gravity; }, kNoProperty, false, -kAny},
    {"drag", kRib, [](wem::Node& n) { return &Rib(n).drag; }, kNoProperty, false, 0.0f},
    // A trail's Shape and Look (EDIT_MODE_SC2_EFFECTS_PLAN.md X8): its density,
    // its middle and end sizes, the size's mid time and the end's twist.
    {"divisions", kRib, [](wem::Node& n) { return &Rib(n).divisions; }, kNoProperty, false, 0.0f},
    {"size_middle", kRib, [](wem::Node& n) { return &Rib(n).sizeAnimation.initValue.y; }, kNoProperty, false, 0.0f},
    {"size_end", kRib, [](wem::Node& n) { return &Rib(n).sizeAnimation.initValue.z; }, kNoProperty, false, 0.0f},
    {"size_mid_time", kRib, [](wem::Node& n) { return &Rib(n).sizeMidTime; }, kNoProperty, false, 0.0f, 1.0f},
    {"twist_end", kRib, [](wem::Node& n) { return &Rib(n).rotationAnimation.initValue.z; }, kNoProperty, false,
     -kAny},
    // Its Waves and Field (X8b): each yaw and pitch wave's amplitude and
    // frequency, the one phase every wave shares, and the noise.
    {"yaw_amplitude", kRib, [](wem::Node& n) { return &Rib(n).yaw.amplitude.initValue; },
     static_cast<u32>(SR::YawAmplitude), false, -kAny},
    {"yaw_frequency", kRib, [](wem::Node& n) { return &Rib(n).yaw.frequency.initValue; },
     static_cast<u32>(SR::YawFrequency), false, -kAny},
    {"pitch_amplitude", kRib, [](wem::Node& n) { return &Rib(n).pitch.amplitude.initValue; },
     static_cast<u32>(SR::PitchAmplitude), false, -kAny},
    {"pitch_frequency", kRib, [](wem::Node& n) { return &Rib(n).pitch.frequency.initValue; },
     static_cast<u32>(SR::PitchFrequency), false, -kAny},
    {"overlay", kRib, [](wem::Node& n) { return &Rib(n).overlay.initValue; }, static_cast<u32>(SR::Overlay), true,
     -kAny},
    {"noise_amplitude", kRib, [](wem::Node& n) { return &Rib(n).noiseAmplitude; }, kNoProperty, false, 0.0f},
    {"noise_edge", kRib, [](wem::Node& n) { return &Rib(n).noiseEdge; }, kNoProperty, false, 0.0f, 1.0f},
    // A spline ribbon's curve (X8c): its four control points' records, the two
    // factors, and the end's waves.
    {"emission_offset_x", kRib, [](wem::Node& n) { return &Spline(n).emissionOffset.x; }, kNoProperty, false, -kAny},
    {"emission_offset_y", kRib, [](wem::Node& n) { return &Spline(n).emissionOffset.y; }, kNoProperty, false, -kAny},
    {"emission_offset_z", kRib, [](wem::Node& n) { return &Spline(n).emissionOffset.z; }, kNoProperty, false, -kAny},
    {"emission_vector_x", kRib, [](wem::Node& n) { return &Spline(n).emissionVector.x; }, kNoProperty, false, -kAny},
    {"emission_vector_y", kRib, [](wem::Node& n) { return &Spline(n).emissionVector.y; }, kNoProperty, false, -kAny},
    {"emission_vector_z", kRib, [](wem::Node& n) { return &Spline(n).emissionVector.z; }, kNoProperty, false, -kAny},
    {"end_offset_x", kRib, [](wem::Node& n) { return &Spline(n).endOffset.x; }, kNoProperty, false, -kAny},
    {"end_offset_y", kRib, [](wem::Node& n) { return &Spline(n).endOffset.y; }, kNoProperty, false, -kAny},
    {"end_offset_z", kRib, [](wem::Node& n) { return &Spline(n).endOffset.z; }, kNoProperty, false, -kAny},
    {"velocity_base_factor", kRib, [](wem::Node& n) { return &Spline(n).velocityBaseFactor.initValue; },
     static_cast<u32>(SR::SplineVelocityBaseFactor), false, -kAny},
    {"velocity_end_factor", kRib, [](wem::Node& n) { return &Spline(n).velocityEndFactor.initValue; },
     static_cast<u32>(SR::SplineVelocityEndFactor), false, -kAny},
    {"spline_yaw_amplitude", kRib, [](wem::Node& n) { return &Spline(n).yawVariation.amplitude.initValue; },
     static_cast<u32>(SR::SplineYawAmplitude), false, -kAny},
    {"spline_pitch_amplitude", kRib, [](wem::Node& n) { return &Spline(n).pitchVariation.amplitude.initValue; },
     static_cast<u32>(SR::SplinePitchAmplitude), false, -kAny},
    // The end's own turn, the Art Tools' end point's Yaw and Pitch (degrees).
    {"end_yaw", kRib, [](wem::Node& n) { return &Spline(n).yaw.initValue; }, static_cast<u32>(SR::SplineYaw), true,
     -kAny},
    {"end_pitch", kRib, [](wem::Node& n) { return &Spline(n).pitch.initValue; }, static_cast<u32>(SR::SplinePitch),
     true, -kAny},
    {"strength", kFor, [](wem::Node& n) { return &For(n).strength; }, static_cast<u32>(FF::Strength), false, -kAny},
    {"width", kFor, [](wem::Node& n) { return &For(n).width; }, static_cast<u32>(FF::Width), false, 0.0f},
    {"height", kFor, [](wem::Node& n) { return &For(n).height; }, static_cast<u32>(FF::Height), false, 0.0f},
    {"length", kFor, [](wem::Node& n) { return &For(n).length; }, static_cast<u32>(FF::Length), false, 0.0f},
    {"radius", kWrp, [](wem::Node& n) { return &Wrp(n).radius; }, static_cast<u32>(VW::Radius), false, 0.0f},
    {"height", kWrp, [](wem::Node& n) { return &Wrp(n).height; }, static_cast<u32>(VW::Height), false, 0.0f},
    {"strength", kWrp, [](wem::Node& n) { return &Wrp(n).strength; }, static_cast<u32>(VW::Strength), false, -kAny},
    {"warp_angular", kWrp, [](wem::Node& n) { return &Wrp(n).angular; }, static_cast<u32>(VW::Angular), false, 0.0f,
     1.0f},
    {"warp_axial", kWrp, [](wem::Node& n) { return &Wrp(n).axial; }, static_cast<u32>(VW::Axial), false, 0.0f, 1.0f},
    {"warp_radial", kWrp, [](wem::Node& n) { return &Wrp(n).radial; }, static_cast<u32>(VW::Radial), false, 0.0f,
     1.0f},
};

} // namespace

void PlaceEffectFrom(wem::Document& document, const ScenePlaceEdit& capture, u32 node, const Quaternion& turn,
                     f32 scale) {
    Undo(document, capture, capture.model);
    wem::FrameCounts counts;
    // StarCraft II plays an unkeyed node at its rest: the turn goes there, not
    // into a key a clip would then hold.
    wem::TurnFrame(document, capture.model, node, turn, scale, counts, wem::IsStarCraft(document.defaultProfile));
}

Quaternion AimTurn(const wem::Document& document, u32 model, u32 node, const PoseTime& when, const Matrix44f& delta) {
    if (model >= document.models.size() || node >= document.models[model].nodes.size())
        return Quaternion{0, 0, 0, 1};
    const NodePose pose = PoseNodes(document, model, when, {}, /*constrain=*/false);
    return AimTurn(SolveFrameOf(document.models[model].nodes, pose, node), delta);
}

Quaternion AimTurn(const NodeSolveFrame& at, const Matrix44f& delta) {
    return wem::FromMatrix(TurnInBasis(at, delta)).rotation.normalized();
}

std::span<const EffectField> EffectFields() {
    return kFields;
}

const EffectField* FindEffectField(wem::NodeKind kind, std::string_view name) {
    constexpr std::string_view kKey = "edit.field.";
    if (name.substr(0, kKey.size()) == kKey)
        name.remove_prefix(kKey.size());
    for (const EffectField& field : kFields)
        if (field.kind == kind && field.name == name)
            return &field;
    return nullptr;
}

u32 ResolveEffect(const wem::Document& document, u32 model, wem::ProfileId profile, u32 primary) {
    const std::vector<u32> effects = EffectNodes(document, model, profile);
    if (effects.empty())
        return wem::kInvalidNode;
    if (std::find(effects.begin(), effects.end(), primary) != effects.end())
        return primary;
    const wem::NodeTree& tree = document.models[model].nodes;
    if (primary < tree.size())
        for (const u32 n : effects)
            for (u32 up = tree.nodes[n].parent; up != wem::kInvalidNode && up < tree.size();
                 up = tree.nodes[up].parent)
                if (up == primary)
                    return n;
    return effects.front();
}

} // namespace whiteout::flakes::edit
