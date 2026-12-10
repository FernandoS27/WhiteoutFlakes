// The Animations workspace's edits, writing a key (anim_edits.h).

#include "edit/anim_key_write.h"

#include "edit/anim_channels.h"
#include "edit/anim_clip_read.h"
#include "edit/anim_curves.h"
#include "edit/anim_edits_shared.h"
#include "edit/anim_entries.h"
#include "edit/anim_keys.h"
#include "edit/anim_sample.h"
#include "edit/edit_scope.h"
#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/anim/channel.h>
#include <whiteout/models/wem/anim/clip.h>
#include <whiteout/models/wem/anim/rests.h>
#include <whiteout/models/wem/geometry/attributes.h>
#include <whiteout/models/wem/model.h>
#include <whiteout/models/wem/nodes/node.h>
#include <whiteout/models/wem/nodes/tree.h>
#include <whiteout/models/wem/profile.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <optional>
#include <span>
#include <type_traits>
#include <utility>
#include <vector>

namespace whiteout::flakes::edit {

using anim_detail::EditedContainer;
using anim_detail::ContainerHolding;
using anim_detail::Seconds;
using anim_detail::NewController;
using anim_detail::UnitRange;
using anim_detail::HeldValue;
using anim_detail::ControllerFor;
using anim_detail::Loaded;
using anim_detail::Stored;
using anim_detail::KeyAny;
using anim_detail::KeepHemispheres;

// ---- Keys (§5) -----------------------------------------------------------------------------

wem::TrackTarget TrsTarget(u32 node, u8 kind) {
    wem::TrackTarget target;
    target.kind = wem::TrackTarget::Kind::Node;
    target.node = node;
    target.sub = 0;
    target.channel = kind == kTrsRotation ? wem::Channel::Rotation
                     : kind == kTrsScale  ? wem::Channel::Scale
                                          : wem::Channel::Translation;
    return target;
}

const wem::AnimChannel* TrsChannel(const wem::Model& model, u32 node, u8 kind) {
    return FindChannel(model, TrsTarget(node, kind));
}

namespace {

/// The index of the clip the export takes the merged track's clock from
/// (§1.4, `wem::ClockOwner`).
u32 ClockOwnerIndex(const wem::Document& document, u32 model, u32 channel) {
    const wem::Clip* owner = wem::ClockOwner(document, model, channel);
    return owner ? static_cast<u32>(owner - document.clips.data()) : wem::kInvalidIndex;
}

} // namespace

namespace anim_detail {

/// The controller a track keyed nowhere yet takes (CURVE §6.3): Don't
/// Interpolate for a visibility, a Link source's Enabled and an integer, the
/// on/off switches and a texture frame that hold from key to key; Linear for
/// everything else (§3.7), which a rotation spells Slerp.
wem::Interpolation NewController(const wem::TrackTarget& target, wem::geom::AttrType type) {
    if (type == wem::geom::AttrType::U32 || target.channel == wem::Channel::Visibility ||
        target.channel == wem::Channel::StageSourceEnabled)
        return wem::Interpolation::Step;
    return type == wem::geom::AttrType::Quat ? wem::Interpolation::Slerp : wem::Interpolation::Linear;
}

/// A visibility is off, on or a share between, and the game reads nothing
/// past either end: every value a key of one takes is held to [0, 1].
bool UnitRange(const wem::TrackTarget& target, wem::geom::AttrType type) {
    return type == wem::geom::AttrType::F32 && target.channel == wem::Channel::Visibility;
}

/// @p value as a key of @p target stores it (`UnitRange`).
std::vector<u8> HeldValue(const wem::TrackTarget& target, wem::geom::AttrType type, std::span<const u8> value) {
    std::vector<u8> out(value.begin(), value.end());
    if (UnitRange(target, type) && out.size() == sizeof(f32)) {
        f32 v = 0.0f;
        std::memcpy(&v, out.data(), sizeof(v));
        v = std::clamp(v, 0.0f, 1.0f);
        std::memcpy(out.data(), &v, sizeof(v));
    }
    return out;
}

/// The controller a new sub-track of @p channel takes: the one its sub-tracks
/// already have elsewhere (a controller belongs to the channel, §1.4), or a new
/// track's.
wem::Interpolation ControllerFor(const wem::Document& document, u32 model, const wem::AnimChannel& channel) {
    // Picked per animation, the first clip's says nothing once they differ
    // (SC2_CURVE_LIFT_DESIGN.md §3.3).
    if (ControllerPerAnimation(document)) {
        const Controller common = ControllerOf(document, model, channel);
        return common == Controller::None || common == Controller::Mixed
                   ? NewController(channel.target, channel.valueType)
                   : InterpOf(common, channel.valueType);
    }
    for (const wem::Clip& clip : document.clips)
        if (clip.model == model)
            if (const wem::SubTrack* track = FindSubTrack(clip, channel.id))
                return track->interp;
    return NewController(channel.target, channel.valueType);
}

} // namespace anim_detail

namespace {

template <class T>
T Minus(const T& a, const T& b) {
    T out{};
    const f32* x = reinterpret_cast<const f32*>(&a);
    const f32* y = reinterpret_cast<const f32*>(&b);
    f32* z = reinterpret_cast<f32*>(&out);
    for (usize i = 0; i < sizeof(T) / sizeof(f32); ++i)
        z[i] = x[i] - y[i];
    return out;
}

template <class T>
T Plus(const T& a, const T& b) {
    T out{};
    const f32* x = reinterpret_cast<const f32*>(&a);
    const f32* y = reinterpret_cast<const f32*>(&b);
    f32* z = reinterpret_cast<f32*>(&out);
    for (usize i = 0; i < sizeof(T) / sizeof(f32); ++i)
        z[i] = x[i] + y[i];
    return out;
}

/// One key of @p track written as §5.3 and §3.5 say. @p endMs, when not -1,
/// is the clip's end, which a first key also keys.
template <class T>
void KeyTyped(wem::SubTrack& track, u32 ms, const T& value, const T& before, bool onCurve, i32 endMs = -1) {
    constexpr bool kQuat = std::is_same_v<T, Quaternion>;
    const wem::Interpolation interp = track.interp;
    const bool smooth = interp == wem::Interpolation::Hermite || interp == wem::Interpolation::Bezier;
    std::vector<CurveKey<T>> keys = DecodeKeys<T>(track);
    const auto rederive = [&](usize i) {
        if constexpr (kQuat) {
            if (smooth)
                for (const usize k : {i - 1, i, i + 1})
                    if (k < keys.size())
                        DeriveSquadPoints(keys, k);
        }
    };

    if (keys.empty()) {
        // A first key away from 0 brings a key at 0, holding what the channel
        // showed before the edit; the end is not keyed (§5.3), unless asked.
        if (ms != 0)
            keys.push_back({0.0f, before, before, before});
        keys.push_back({Seconds(ms), value, value, value});
        if (endMs > static_cast<i32>(ms))
            keys.push_back({Seconds(static_cast<u32>(endMs)), value, value, value});
        KeepHemispheres(keys, {ms, endMs > static_cast<i32>(ms) ? static_cast<u32>(endMs) : ms});
        for (usize i = 0; i < keys.size(); ++i)
            SmoothTangents(interp, keys, i);
        EncodeKeys(track, keys);
        return;
    }

    const auto same = std::find_if(keys.begin(), keys.end(),
                                   [&](const CurveKey<T>& key) { return Milliseconds(key.time) == ms; });
    if (same != keys.end()) {
        const usize i = static_cast<usize>(same - keys.begin());
        const T moved = Minus(value, same->value);
        same->value = value;
        if constexpr (!kQuat && !std::is_same_v<T, u32>) {
            // A Bezier key's handles are positions and move with it; a Hermite
            // key's tangents are derivatives and do not (§3.5).
            if (interp == wem::Interpolation::Bezier) {
                same->in = Plus(same->in, moved);
                same->out = Plus(same->out, moved);
            }
        }
        KeepHemispheres(keys, {ms});
        rederive(i);
        EncodeKeys(track, keys);
        return;
    }

    const f32 time = Seconds(ms);
    const usize at = static_cast<usize>(
        std::find_if(keys.begin(), keys.end(), [&](const CurveKey<T>& key) { return key.time > time; }) -
        keys.begin());
    CurveKey<T> key{time, value, value, value};
    if (onCurve && smooth && at > 0 && at < keys.size()) {
        // Inside a span: the exact split, which leaves the curve as it was.
        const f32 u = std::clamp((time - keys[at - 1].time) / (keys[at].time - keys[at - 1].time), 0.0f, 1.0f);
        key = SplitSpan(interp, keys[at - 1], keys[at], u);
        key.time = time;
        key.value = value;
    } else if (onCurve && smooth) {
        // Past an end the clip holds; a key there keeps the hold.
        key.in = key.out = FlatTangent(interp, value);
        if (at == 0)
            keys.front().in = FlatTangent(interp, keys.front().value);
        else
            keys.back().out = FlatTangent(interp, keys.back().value);
    }
    keys.insert(keys.begin() + static_cast<std::ptrdiff_t>(at), key);
    KeepHemispheres(keys, {ms});
    if (!onCurve)
        SmoothTangents(interp, keys, at);
    rederive(at);
    EncodeKeys(track, keys);
}

/// One key of a value the curve code has no template for: two floats, which
/// only another game's track keys (an `.m3` layer's offset or tiling). Such a
/// stream holds no tangents, so a key is its value and nothing else: replaced
/// where one stands at @p ms, inserted in time order otherwise, and the first
/// one away from 0 brings a key at 0 holding @p before (§5.3).
void KeyPlain(wem::SubTrack& track, usize size, u32 ms, std::span<const u8> value, std::span<const u8> before,
              i32 endMs = -1) {
    if (value.size() != size || wem::ValuesPerKey(track.interp) != 1 || track.values.size() != track.times.size() * size)
        return;
    const auto put = [&](usize at, f32 time, std::span<const u8> bytes) {
        track.times.insert(track.times.begin() + static_cast<std::ptrdiff_t>(at), time);
        track.values.insert(track.values.begin() + static_cast<std::ptrdiff_t>(at * size), bytes.begin(), bytes.end());
    };
    if (track.times.empty()) {
        if (ms != 0 && before.size() == size)
            put(0, 0.0f, before);
        put(track.times.size(), Seconds(ms), value);
        if (endMs > static_cast<i32>(ms))
            put(track.times.size(), Seconds(static_cast<u32>(endMs)), value);
        return;
    }
    const f32 time = Seconds(ms);
    usize at = 0;
    for (; at < track.times.size() && track.times[at] <= time; ++at) {
        if (Milliseconds(track.times[at]) != ms)
            continue;
        std::copy(value.begin(), value.end(), track.values.begin() + static_cast<std::ptrdiff_t>(at * size));
        return;
    }
    put(at, time, value);
}

} // namespace

namespace anim_detail {

void KeyAny(wem::SubTrack& track, wem::geom::AttrType type, u32 ms, std::span<const u8> value,
            std::span<const u8> before, bool onCurve, i32 endMs) {
    switch (type) {
    case wem::geom::AttrType::F32x2:
        KeyPlain(track, sizeof(Vector2f), ms, value, before, endMs);
        break;
    case wem::geom::AttrType::F32:
        KeyTyped<f32>(track, ms, Loaded<f32>(value), Loaded<f32>(before), onCurve, endMs);
        break;
    case wem::geom::AttrType::F32x3:
        KeyTyped<Vector3f>(track, ms, Loaded<Vector3f>(value), Loaded<Vector3f>(before), onCurve, endMs);
        break;
    case wem::geom::AttrType::F32x4:
        KeyTyped<Vector4f>(track, ms, Loaded<Vector4f>(value), Loaded<Vector4f>(before), onCurve, endMs);
        break;
    case wem::geom::AttrType::Quat: {
        Quaternion q = Loaded<Quaternion>(value).normalized();
        KeyTyped<Quaternion>(track, ms, q, Loaded<Quaternion>(before).normalized(), onCurve, endMs);
        break;
    }
    case wem::geom::AttrType::U32:
        KeyTyped<u32>(track, ms, Loaded<u32>(value), Loaded<u32>(before), onCurve, endMs);
        break;
    default:
        break;
    }
}

} // namespace anim_detail

KeyGate CanKey(const wem::Document& document, u32 model, u32 clip, u32 node, u8 kind) {
    KeyGate gate;
    if (!IsModelClip(document, model, clip) || model >= document.models.size()) {
        gate.refusal = KeyRefusal::NoAnimation;
        return gate;
    }
    const wem::Model& source = document.models[model];
    // A camera aimed at a target turns by the target; one aimed by its node
    // (StarCraft II's) is a bone like any other (V24).
    if (node < source.nodes.size() && source.nodes.nodes[node].kind == wem::NodeKind::Camera &&
        kind != kTrsTranslation && CameraConventionOf(DrawnProfile(document.defaultProfile)).aimsAtTarget) {
        gate.refusal = KeyRefusal::Camera;
        return gate;
    }
    return CanKeyTrack(document, model, clip, TrsTarget(node, kind));
}

KeyGate CanKeyTrack(const wem::Document& document, u32 model, u32 clip, const wem::TrackTarget& target) {
    KeyGate gate;
    if (!IsModelClip(document, model, clip) || model >= document.models.size()) {
        gate.refusal = KeyRefusal::NoAnimation;
        return gate;
    }
    const wem::AnimChannel* channel = FindChannel(document.models[model], target);
    const u32 owner = channel ? ClockOwnerIndex(document, model, channel->id) : wem::kInvalidIndex;
    if (owner == wem::kInvalidIndex || owner == clip)
        return gate;
    const bool ownerLoop = IsGlobalLoop(document.clips[owner]);
    const bool clipLoop = IsGlobalLoop(document.clips[clip]);
    if (ownerLoop) {
        gate.refusal = KeyRefusal::OnGlobalLoop;
        gate.loop = owner;
    } else if (clipLoop) {
        gate.refusal = KeyRefusal::OnAnimations;
    }
    return gate;
}

std::vector<u32> DragRoots(const wem::NodeTree& tree, std::span<const u32> selected) {
    std::vector<u32> roots;
    for (const u32 node : selected) {
        if (node >= tree.size())
            continue;
        bool underSelected = false;
        for (u32 walk = tree.nodes[node].parent, guard = 0; walk < tree.size() && guard <= tree.size();
             walk = tree.nodes[walk].parent, ++guard) {
            if (std::find(selected.begin(), selected.end(), walk) != selected.end()) {
                underSelected = true;
                break;
            }
        }
        if (!underSelected)
            roots.push_back(node);
    }
    return roots;
}

u8 KindOf(KeyTool tool) {
    switch (tool) {
    case KeyTool::Rotate:
        return kTrsRotation;
    case KeyTool::Scale:
        return kTrsScale;
    default:
        return kTrsTranslation;
    }
}

std::vector<u8> SolveKey(const NodeSolveFrame& at, KeyTool tool, const Matrix44f& delta,
                         const Vector3f& factors) {
    switch (tool) {
    case KeyTool::Move: {
        const Vector3f step = StepInBasis(at, delta);
        return Stored(Vector3f{at.t.x + step.x, at.t.y + step.y, at.t.z + step.z});
    }
    case KeyTool::Rotate:
        return Stored(ComposeTurn(at.r, TurnInBasis(at, delta)));
    case KeyTool::Scale:
        return Stored(Vector3f{at.s.x * factors.x, at.s.y * factors.y, at.s.z * factors.z});
    }
    return {};
}

f32 BlendWeight(u32 ms, u32 centreMs, u32 halfMs) {
    if (halfMs == kBlendWhole)
        return 1.0f;
    const u32 distance = ms > centreMs ? ms - centreMs : centreMs - ms;
    if (halfMs == 0 || distance >= halfMs)
        return 0.0f;
    constexpr f32 kPi = 3.14159265358979323846f;
    return 0.5f * (1.0f + std::cos(kPi * static_cast<f32>(distance) / static_cast<f32>(halfMs)));
}

Matrix44f WeighDelta(const Matrix44f& delta, f32 weight) {
    // The turn is read from the linear part and slerped; the step, row 3, is
    // scaled. A gizmo hands over one or the other, never a mix that the two
    // halves would weigh differently.
    const Quaternion turn = wem::FromMatrix(delta).rotation.normalized();
    const Quaternion part = Quaternion::slerp(Quaternion::identity(), turn, weight);
    Matrix44f out = Matrix44f::rotation(part).transpose();
    for (i32 c = 0; c < 3; ++c) {
        out.data[3][c] = delta.data[3][c] * weight;
        out.data[c][3] = 0.0f;
    }
    out.data[3][3] = 1.0f;
    return out;
}

Vector3f WeighFactors(const Vector3f& factors, f32 weight) {
    return Vector3f{1.0f + (factors.x - 1.0f) * weight, 1.0f + (factors.y - 1.0f) * weight,
                    1.0f + (factors.z - 1.0f) * weight};
}

std::vector<BlendKey> BlendKeysOf(const wem::Document& document, u32 model, u32 clip, u32 node, u8 kind,
                                  u32 centreMs, u32 halfMs) {
    std::vector<BlendKey> keys;
    if (halfMs == 0 || !IsModelClip(document, model, clip) || model >= document.models.size())
        return keys;
    const wem::AnimChannel* channel = TrsChannel(document.models[model], node, kind);
    const wem::SubTrack* track = channel ? FindSubTrack(document.clips[clip], channel->id) : nullptr;
    if (track == nullptr)
        return keys;
    for (const f32 t : track->times) {
        const u32 ms = Milliseconds(t);
        if (ms == centreMs || BlendWeight(ms, centreMs, halfMs) <= 0.0f)
            continue;
        const NodePose pose = PoseNodes(document, model, PoseTime{clip, ms, static_cast<i32>(ms)});
        BlendKey key;
        key.ms = ms;
        key.frame = SolveFrameOf(document.models[model].nodes, pose, node);
        const usize size = kind == kTrsRotation ? sizeof(Quaternion) : sizeof(Vector3f);
        key.before.resize(size);
        std::memcpy(key.before.data(),
                    kind == kTrsRotation ? static_cast<const void*>(&key.frame.r)
                    : kind == kTrsScale  ? static_cast<const void*>(&key.frame.s)
                                         : static_cast<const void*>(&key.frame.t),
                    size);
        keys.push_back(std::move(key));
    }
    return keys;
}

void WriteBlendKeys(wem::Document& document, u32 model, u32 clip, u32 node, KeyTool tool,
                    std::span<const BlendKey> keys, u32 centreMs, u32 halfMs, const Matrix44f& delta,
                    const Vector3f& factors) {
    for (const BlendKey& key : keys) {
        const f32 weight = BlendWeight(key.ms, centreMs, halfMs);
        const std::vector<u8> value =
            SolveKey(key.frame, tool, WeighDelta(delta, weight), WeighFactors(factors, weight));
        WriteKey(document, model, clip, node, KindOf(tool), key.ms, value, key.before);
    }
}

void WriteKey(wem::Document& document, u32 model, u32 clip, u32 node, u8 kind, u32 ms,
              std::span<const u8> value, std::span<const u8> before, bool onCurve, u32 container) {
    if (!IsModelClip(document, model, clip) || model >= document.models.size() ||
        node >= document.models[model].nodes.size() || !CanKey(document, model, clip, node, kind).ok())
        return;
    WriteTrackKey(document, model, clip, TrsTarget(node, kind),
                  kind == kTrsRotation ? wem::geom::AttrType::Quat : wem::geom::AttrType::F32x3, ms, value,
                  before, onCurve, container);
}

void WriteTrackKey(wem::Document& document, u32 model, u32 clip, const wem::TrackTarget& target,
                   wem::geom::AttrType type, u32 ms, std::span<const u8> value, std::span<const u8> before,
                   bool onCurve, u32 container) {
    if (!IsModelClip(document, model, clip) || model >= document.models.size() ||
        !CanKeyTrack(document, model, clip, target).ok())
        return;
    if (target.kind == wem::TrackTarget::Kind::Node && target.node >= document.models[model].nodes.size())
        return;
    Detach(document, model, clip);
    wem::Model& owner = document.models[model];
    const wem::AnimChannel* existing = FindChannel(owner, target);
    if (!existing) {
        wem::AnimChannel made;
        made.id = owner.animChannels.nextFreeId();
        made.target = target;
        made.valueType = type;
        owner.animChannels.add(made);
        existing = FindChannel(owner, target);
    }
    const wem::AnimChannel channel = *existing;
    const bool wasKeyed = KeyedAnywhere(document, model, channel.id);
    wem::Clip& keyed = document.clips[clip];
    wem::SubTrackContainer& into = ContainerHolding(keyed, channel.id, container);
    auto track = std::find_if(into.subTracks.begin(), into.subTracks.end(),
                              [&](const wem::SubTrack& t) { return t.channel == channel.id; });
    if (track == into.subTracks.end()) {
        wem::SubTrack made;
        made.channel = channel.id;
        made.interp = ControllerFor(document, model, channel);
        into.subTracks.push_back(std::move(made));
        track = into.subTracks.end() - 1;
    }
    // A StarCraft II track loops at its own last key, so its first one keys the
    // clip's end too: it holds there, as a Warcraft III track holds past its
    // last key, and wraps with the clip (EDIT_MODE_SC2_PROFILE_PLAN.md G-S3b).
    const i32 endMs = keyed.readRule == wem::ReadRule::Sc2 ? static_cast<i32>(ClipMs(keyed)) : -1;
    KeyAny(*track, channel.valueType, std::min(ms, ClipMs(keyed)), HeldValue(target, channel.valueType, value), before,
           onCurve, endMs);
    HoldOtherAnimations(document, model, clip, channel.id, wasKeyed);
}

std::vector<u32> ClipsForTrack(const wem::Document& document, u32 model, u32 clip, const wem::TrackTarget& target,
                               wem::geom::AttrType type) {
    std::vector<u32> clips{clip};
    if (RestsOf(document, model, target, type).differ())
        for (u32 c = 0; c < document.clips.size(); ++c)
            if (document.clips[c].model == model && c != clip)
                clips.push_back(c);
    return clips;
}

void HoldOtherAnimations(wem::Document& document, u32 model, u32 clip, u32 channelId, bool wasKeyed,
                         std::optional<wem::Interpolation> interp) {
    HoldOtherAnimations(document, model, std::span<const u32>(&clip, 1), channelId, wasKeyed, interp);
}

void HoldOtherAnimations(wem::Document& document, u32 model, std::span<const u32> edited, u32 channelId,
                         bool wasKeyed, std::optional<wem::Interpolation> interp) {
    if (model >= document.models.size())
        return;
    const wem::AnimChannel* found = document.models[model].animChannels.find(channelId);
    if (!found)
        return;
    const wem::AnimChannel channel = *found;
    const u32 owner = ClockOwnerIndex(document, model, channelId);
    const bool keyed = owner != wem::kInvalidIndex;
    if (keyed == wasKeyed)
        return;
    // A global track plays in every animation on its own clock.
    if (keyed && IsGlobalLoop(document.clips[owner]))
        return;
    const TrackRests rests = RestsOf(document, model, channel, wem::GameOf(document.defaultProfile));
    if (!rests.differ())
        return;
    // What every other animation showed before the edit: the static while
    // nothing keyed the track, the keyed-elsewhere rest while something did.
    const std::vector<u8>& held = wasKeyed ? rests.keyedElsewhere : rests.unkeyed;
    // One key plays throughout whatever its controller; the channel's keeps
    // the track from reading Mixed.
    const wem::Interpolation controller = interp ? *interp : ControllerFor(document, model, channel);
    for (u32 c = 0; c < document.clips.size(); ++c) {
        const wem::Clip& other = document.clips[c];
        if (std::find(edited.begin(), edited.end(), c) != edited.end() || other.model != model ||
            IsGlobalLoop(other) || FindSubTrack(other, channelId))
            continue;
        Detach(document, model, c);
        wem::SubTrack hold;
        hold.channel = channelId;
        hold.interp = controller;
        KeyAny(hold, channel.valueType, 0, held, held, false);
        EditedContainer(document.clips[c]).subTracks.push_back(std::move(hold));
    }
}

AnimEdit SetKeys(wem::Document& document, u32 model, u32 clip, std::span<const u32> nodes, u8 filter,
                 u32 ms, const NodePose& pose) {
    if (!IsModelClip(document, model, clip))
        return {};
    const AnimCapture capture = CaptureClips(document, model, {clip});
    for (const u32 node : nodes) {
        if (node >= pose.t.size())
            continue;
        for (const u8 kind : {kTrsTranslation, kTrsRotation, kTrsScale}) {
            if (!(filter & kind) || !CanKey(document, model, clip, node, kind).ok())
                continue;
            const std::vector<u8> now = kind == kTrsRotation ? Stored(pose.r[node])
                                        : kind == kTrsScale  ? Stored(pose.s[node])
                                                             : Stored(pose.t[node]);
            WriteKey(document, model, clip, node, kind, ms, now, now, /*onCurve=*/true);
        }
    }
    return DiffClips(document, model, capture);
}

KeyDrag BeginKeyDrag(wem::Document& document, u32 model, u32 clip, bool detach) {
    KeyDrag drag;
    if (!IsModelClip(document, model, clip))
        return drag;
    drag.clip = clip;
    drag.before = CaptureClips(document, model, {clip});
    if (detach)
        Detach(document, model, clip);
    drag.base = document.clips[clip];
    return drag;
}

void ResetKeyDrag(wem::Document& document, u32 model, const KeyDrag& drag) {
    if (drag.clip >= document.clips.size() || model >= document.models.size())
        return;
    document.clips[drag.clip] = drag.base;
    document.models[model].animChannels.channels.resize(drag.before.channels);
}

void CancelKeyDrag(wem::Document& document, u32 model, const KeyDrag& drag) {
    if (drag.clip >= document.clips.size() || model >= document.models.size() || drag.before.before.empty())
        return;
    document.clips[drag.clip] = drag.before.before.front();
    document.models[model].animChannels.channels.resize(drag.before.channels);
}

} // namespace whiteout::flakes::edit
