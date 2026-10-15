#include "edit/effect_edits.h"

#include "edit/anim_channels.h"
#include "edit/effect_stage_doc.h"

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
    if (draft.tool == CreateTool::Sc2SplineRibbon)
        draft.end = at + Vector3f{1.0f, 0.0f, 0.0f};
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

/// Every float the captured channel holds, put back as the grab found it and
/// mapped by @p map(value, isValue, interp): the drag maps from the capture
/// every frame, never from its own last frame.
template <class F>
void MapTrack(wem::Document& document, u32 model, const TrackCapture& capture, F&& map) {
    const auto mapBytes = [&](std::vector<u8>& bytes, usize per, usize count, wem::Interpolation interp) {
        if (count == 0 || per == 0)
            return;
        const usize floats = bytes.size() / sizeof(f32);
        const usize components = floats / (count * per);
        for (usize k = 0; k < count; ++k)
            for (usize v = 0; v < per; ++v)
                for (usize e = 0; e < components; ++e) {
                    u8* at = bytes.data() + ((k * per + v) * components + e) * sizeof(f32);
                    f32 value = 0.0f;
                    std::memcpy(&value, at, sizeof(f32));
                    value = map(value, v == 0, interp);
                    std::memcpy(at, &value, sizeof(f32));
                }
    };
    for (usize i = 0; i < capture.clips.clips.size(); ++i) {
        const u32 c = capture.clips.clips[i];
        if (c >= document.clips.size() || i >= capture.clips.before.size())
            continue;
        document.clips[c] = capture.clips.before[i];
        for (wem::SubTrackContainer& container : document.clips[c].containers)
            for (wem::SubTrack& track : container.subTracks)
                if (track.channel == capture.channel)
                    mapBytes(track.values, wem::ValuesPerKey(track.interp), track.times.size(), track.interp);
    }
    if (model < document.models.size())
        if (wem::AnimChannel* channel = document.models[model].animChannels.find(capture.channel)) {
            channel->initValue = capture.initBefore;
            mapBytes(channel->initValue, 1, 1, wem::Interpolation::Linear);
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

void ScaleChannelTrack(wem::Document& document, u32 model, f32 k, const TrackCapture& capture) {
    MapTrack(document, model, capture, [k](f32 value, bool, wem::Interpolation) { return value * k; });
}

void OffsetChannelTrack(wem::Document& document, u32 model, f32 offset, const TrackCapture& capture) {
    // A Bezier key's handles are positions and move with it; a Hermite key's
    // tangents are slopes, which an offset leaves alone.
    MapTrack(document, model, capture, [offset](f32 value, bool isValue, wem::Interpolation interp) {
        return isValue || interp == wem::Interpolation::Bezier ? value + offset : value;
    });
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

u32 PropertyChannel(const wem::Model& model, u32 node, u32 property) {
    wem::TrackTarget target;
    target.kind = wem::TrackTarget::Kind::Node;
    target.node = node;
    target.channel = wem::Channel::EmitterProperty;
    target.sub = wem::EmitterPropertySub(property);
    const wem::AnimChannel* channel = FindChannel(model, target);
    return channel ? channel->id : kNoChannel;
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
    // A shape's extents, as Shape's handles drag them: the rest only.
    {"shape_outer_x", kPar, [](wem::Node& n) { return &Par(n).shapeOuter.initValue.x; }, kNoProperty, false, 0.0f},
    {"shape_outer_y", kPar, [](wem::Node& n) { return &Par(n).shapeOuter.initValue.y; }, kNoProperty, false, 0.0f},
    {"shape_outer_z", kPar, [](wem::Node& n) { return &Par(n).shapeOuter.initValue.z; }, kNoProperty, false, 0.0f},
    {"drag", kPar, [](wem::Node& n) { return &Par(n).drag; }, kNoProperty, false, 0.0f},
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
    wem::TurnFrame(document, capture.model, node, turn, scale, counts);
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
