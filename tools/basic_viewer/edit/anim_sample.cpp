#include "edit/anim_sample.h"

#include "edit/anim_edits.h"
#include "io/mdx_eval_math.h"

#include <whiteout/models/mdx/structures.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <optional>

namespace whiteout::flakes::edit {

namespace {

using NF = ::whiteout::mdx::Node::NodeFlag;

template <class T>
T Load(const u8* at) {
    T value{};
    std::memcpy(&value, at, sizeof(T));
    return value;
}

template <class T>
std::vector<u8> Bytes(const T& value) {
    std::vector<u8> out(sizeof(T));
    std::memcpy(out.data(), &value, sizeof(T));
    return out;
}

// ---- The curves between two keys, per value type, as `EvaluateTrack*` has them ----

f32 Linear(f32 a, f32 b, f32 t) {
    return a + (b - a) * t;
}
Vector3f Linear(const Vector3f& a, const Vector3f& b, f32 t) {
    return Vector3f::lerp(a, b, t);
}
Vector4f Linear(const Vector4f& a, const Vector4f& b, f32 t) {
    return Vector4f::lerp(a, b, t);
}
Quaternion Linear(const Quaternion& a, const Quaternion& b, f32 t) {
    return io::Wc3Slerp(a, b, t);
}

f32 Curve(wem::Interpolation interp, f32 a, f32 outA, f32 inB, f32 b, f32 t) {
    return interp == wem::Interpolation::Hermite ? io::HermiteInterp(a, outA, inB, b, t)
                                                 : io::BezierInterp(a, outA, inB, b, t);
}
Vector3f Curve(wem::Interpolation interp, const Vector3f& a, const Vector3f& outA,
               const Vector3f& inB, const Vector3f& b, f32 t) {
    return {Curve(interp, a.x, outA.x, inB.x, b.x, t), Curve(interp, a.y, outA.y, inB.y, b.y, t),
            Curve(interp, a.z, outA.z, inB.z, b.z, t)};
}
Vector4f Curve(wem::Interpolation interp, const Vector4f& a, const Vector4f& outA,
               const Vector4f& inB, const Vector4f& b, f32 t) {
    return {Curve(interp, a.x, outA.x, inB.x, b.x, t), Curve(interp, a.y, outA.y, inB.y, b.y, t),
            Curve(interp, a.z, outA.z, inB.z, b.z, t), Curve(interp, a.w, outA.w, inB.w, b.w, t)};
}
/// Hermite and Bezier alike: the engine plays both as squad (§3.4).
Quaternion Curve(wem::Interpolation, const Quaternion& a, const Quaternion& outA,
                 const Quaternion& inB, const Quaternion& b, f32 t) {
    return io::Wc3Squad(a, outA, inB, b, t);
}

// ---- What `toMdx` writes for one sub-track -------------------------------------

template <class T>
struct Key {
    i32 ms = 0;
    T value{};
    T in{};
    T out{};
};

/// A clip's value at @p time (seconds) the way the export reads a source that
/// is not an `.mdx` — its `SampleValue` (mdx_anim.cpp): the first key held
/// before it and the last past it, stepped or lerped between, a quaternion the
/// short way round and normalised. On f32 components, as the export computes.
template <class T>
T EdgeValue(const wem::SubTrack& track, const std::vector<T>& values, bool quat, f32 time) {
    usize after = 0;
    while (after < track.times.size() && track.times[after] <= time)
        ++after;
    if (after == 0)
        return values.front();
    const usize before = after - 1;
    if (after >= track.times.size() || track.interp == wem::Interpolation::Step)
        return values[before];
    const f32 span = track.times[after] - track.times[before];
    const f32 alpha = span > 0.0f ? (time - track.times[before]) / span : 0.0f;
    constexpr usize kCount = sizeof(T) / sizeof(f32);
    f32 a[kCount], b[kCount], v[kCount];
    std::memcpy(a, &values[before], sizeof(T));
    std::memcpy(b, &values[after], sizeof(T));
    if (!quat) {
        for (usize i = 0; i < kCount; ++i)
            v[i] = a[i] + (b[i] - a[i]) * alpha;
    } else {
        f32 dot = 0.0f;
        for (usize i = 0; i < kCount; ++i)
            dot += a[i] * b[i];
        const f32 sign = dot < 0.0f ? -1.0f : 1.0f;
        f32 length = 0.0f;
        for (usize i = 0; i < kCount; ++i) {
            v[i] = a[i] + (sign * b[i] - a[i]) * alpha;
            length += v[i] * v[i];
        }
        length = std::sqrt(length);
        for (usize i = 0; i < kCount; ++i)
            v[i] = length > 0.0f ? v[i] / length : v[i];
    }
    T out{};
    std::memcpy(&out, v, sizeof(T));
    return out;
}

/// The keys the export writes for @p track in @p clip, on the clip's own
/// timeline in milliseconds (mdx_anim.cpp's `gather`, for one part).
///
/// A clip that keeps its window has its keys written as they stand, bracket
/// keys and all. Any other gets the keys inside `[0, endMs]` plus a made-up key
/// at each edge it does not key, holding what it shows there; on a tangent
/// stream that key is flat, and so is the side of its neighbour facing it.
template <class T>
std::vector<Key<T>> ExportedKeys(const wem::Clip& clip, const wem::SubTrack& track, bool quat,
                                 i32 endMs) {
    const u32 perKey = wem::ValuesPerKey(track.interp);
    const usize stride = perKey * sizeof(T);
    std::vector<T> values(track.times.size());
    std::vector<Key<T>> raw(track.times.size());
    for (usize k = 0; k < track.times.size(); ++k) {
        const u8* at = track.values.data() + k * stride;
        raw[k].value = Load<T>(at);
        raw[k].in = perKey == 3 ? Load<T>(at + sizeof(T)) : raw[k].value;
        raw[k].out = perKey == 3 ? Load<T>(at + 2 * sizeof(T)) : raw[k].value;
        values[k] = raw[k].value;
    }

    std::vector<Key<T>> keys;
    if (KeepsWindow(clip)) {
        const i64 stored = clip.native.value("intervalStart", -1);
        const i64 start = IsGlobalLoop(clip) || stored < 0 ? 0 : stored;
        for (usize k = 0; k < raw.size(); ++k) {
            const f32 absolute = track.times[k] * 1000.0f + static_cast<f32>(start);
            const i64 ms = absolute <= 0.0f ? 0 : static_cast<i64>(static_cast<u32>(absolute + 0.5f));
            Key<T> key = raw[k];
            key.ms = static_cast<i32>(ms - start);
            keys.push_back(key);
        }
    } else {
        const u32 end = static_cast<u32>(std::max(endMs, 0));
        bool keyedStart = false;
        bool keyedEnd = false;
        std::vector<usize> inside;
        std::vector<i32> insideMs;
        for (usize k = 0; k < raw.size(); ++k) {
            const f32 t = track.times[k];
            if (t < -1e-4f || t > clip.duration + 1e-4f)
                continue;
            const u32 time = std::clamp(static_cast<u32>(std::max(t, 0.0f) * 1000.0f + 0.5f), 0u, end);
            keyedStart = keyedStart || time == 0;
            keyedEnd = keyedEnd || time == end;
            inside.push_back(k);
            insideMs.push_back(static_cast<i32>(time));
        }
        const bool smooth = perKey == 3;
        const bool derivative = track.interp == wem::Interpolation::Hermite && !quat;
        const auto flat = [&](const T& value) { return derivative ? T{} : value; };
        for (usize i = 0; i < inside.size(); ++i) {
            Key<T> key = raw[inside[i]];
            key.ms = insideMs[i];
            if (smooth && !keyedStart && i == 0)
                key.in = flat(key.value);
            if (smooth && !keyedEnd && i + 1 == inside.size())
                key.out = flat(key.value);
            keys.push_back(key);
        }
        const auto edge = [&](i32 ms, f32 t) {
            Key<T> key;
            key.ms = ms;
            key.value = EdgeValue(track, values, quat, t);
            key.in = key.out = smooth ? flat(key.value) : key.value;
            keys.push_back(key);
        };
        if (!keyedStart && !values.empty())
            edge(0, 0.0f);
        if (!keyedEnd && !values.empty())
            edge(static_cast<i32>(end), clip.duration);
    }
    // One key per millisecond, the first claim winning, as the export merges.
    std::stable_sort(keys.begin(), keys.end(),
                     [](const Key<T>& a, const Key<T>& b) { return a.ms < b.ms; });
    keys.erase(std::unique(keys.begin(), keys.end(),
                           [](const Key<T>& a, const Key<T>& b) { return a.ms == b.ms; }),
               keys.end());
    return keys;
}

/// @p keys read in @p window the way `EvaluateTrackImpl` reads a track.
template <class T>
T Evaluate(const std::vector<Key<T>>& keys, wem::Interpolation interp, const SampleWindow& window,
           const T& fallback) {
    std::vector<i32> times(keys.size());
    for (usize k = 0; k < keys.size(); ++k)
        times[k] = keys[k].ms;
    const io::KeyBracket br = io::FindBracket(times.data(), static_cast<i32>(times.size()),
                                              window.timeMs, window.startMs, window.endMs);
    if (br.lo < 0)
        return fallback;
    const Key<T>& a = keys[static_cast<usize>(br.lo)];
    const Key<T>& b = keys[static_cast<usize>(br.hi)];
    if (interp == wem::Interpolation::Hermite || interp == wem::Interpolation::Bezier) {
        if (br.lo == br.hi)
            return a.value;
        return Curve(interp, a.value, a.out, b.in, b.value, br.t);
    }
    if (br.lo == br.hi || interp == wem::Interpolation::Step)
        return a.value;
    return Linear(a.value, b.value, br.t);
}

template <class T>
T SampleTyped(const wem::Clip& clip, const wem::SubTrack& track, bool quat,
              const SampleWindow& window, const T& fallback) {
    if (track.times.empty() ||
        track.values.size() != track.times.size() * wem::ValuesPerKey(track.interp) * sizeof(T))
        return fallback;
    // The export places a windowless clip's edges at its own length, whatever
    // window it is later read in.
    return Evaluate(ExportedKeys<T>(clip, track, quat, static_cast<i32>(ClipMs(clip))), track.interp,
                    window, fallback);
}

/// The first of @p model's clips, in document order, that keys @p channelId.
/// The export takes a merged track's clock from it (§1.4), which is what makes
/// a channel a global loop's or the sequences'.
const wem::Clip* ClockOwner(const wem::Document& document, u32 model, u32 channelId) {
    for (const wem::Clip& clip : document.clips) {
        if (clip.model != model)
            continue;
        const wem::SubTrack* track = FindSubTrack(clip, channelId);
        if (track && !track->times.empty())
            return &clip;
    }
    return nullptr;
}

std::vector<u8> RestValue(const wem::AnimChannel& channel) {
    switch (channel.target.channel) {
    case wem::Channel::Rotation:
        return Bytes(Quaternion{0, 0, 0, 1});
    case wem::Channel::Scale:
        return channel.valueType == wem::geom::AttrType::F32 ? Bytes(1.0f) : Bytes(Vector3f{1, 1, 1});
    default:
        return std::vector<u8>(wem::geom::AttrTypeSize(channel.valueType), 0);
    }
}

} // namespace

bool KeepsWindow(const wem::Clip& clip) {
    return clip.native.value("intervalStart", -1) >= 0 ||
           clip.native.value("globalSequenceId", -1) >= 0;
}

SampleWindow ClipWindow(const wem::Clip& clip, u32 ms, i32 globalMs) {
    SampleWindow window;
    if (IsGlobalLoop(clip)) {
        const u32 duration = ClipMs(clip);
        if (duration == 0) {
            window.endMs = 0x3FFFFFFF;
            return window;
        }
        const i32 clock = globalMs >= 0 ? globalMs : static_cast<i32>(ms);
        window.endMs = static_cast<i32>(duration);
        window.timeMs = static_cast<i32>(std::fmod(static_cast<f32>(clock), static_cast<f32>(duration)));
        return window;
    }
    // The sequence's window: the stored one, or the one the export gives it.
    const i64 start = clip.native.value("intervalStart", -1);
    const i64 end = clip.native.value("intervalEnd", -1);
    window.endMs = start >= 0 && end >= start ? static_cast<i32>(end - start)
                                              : static_cast<i32>(ClipMs(clip));
    window.timeMs = static_cast<i32>(ms);
    return window;
}

std::vector<u8> SampleSubTrack(const wem::Clip& clip, const wem::SubTrack& track,
                               wem::geom::AttrType valueType, const SampleWindow& window,
                               std::span<const u8> fallback) {
    const std::vector<u8> otherwise(fallback.begin(), fallback.end());
    if (fallback.size() != wem::geom::AttrTypeSize(valueType))
        return otherwise;
    switch (valueType) {
    case wem::geom::AttrType::F32:
        return Bytes(SampleTyped<f32>(clip, track, false, window, Load<f32>(fallback.data())));
    case wem::geom::AttrType::F32x3:
        return Bytes(SampleTyped<Vector3f>(clip, track, false, window, Load<Vector3f>(fallback.data())));
    case wem::geom::AttrType::F32x4:
        return Bytes(SampleTyped<Vector4f>(clip, track, false, window, Load<Vector4f>(fallback.data())));
    case wem::geom::AttrType::Quat:
        return Bytes(SampleTyped<Quaternion>(clip, track, true, window, Load<Quaternion>(fallback.data())));
    default:
        return otherwise;
    }
}

Vector3f SampleVec3(const wem::Clip& clip, const wem::SubTrack& track, const SampleWindow& window,
                    const Vector3f& fallback) {
    return SampleTyped<Vector3f>(clip, track, false, window, fallback);
}

Quaternion SampleQuat(const wem::Clip& clip, const wem::SubTrack& track,
                      const SampleWindow& window, const Quaternion& fallback) {
    return SampleTyped<Quaternion>(clip, track, true, window, fallback);
}

namespace {

/// @p channel at @p when, or @p outside where the clip it plays in keys none of
/// it; nothing when no clip keys it at all.
std::optional<std::vector<u8>> SampleKeyed(const wem::Document& document, u32 model,
                                           const wem::AnimChannel& channel, const PoseTime& when,
                                           std::span<const u8> outside) {
    const wem::Clip* owner = ClockOwner(document, model, channel.id);
    if (!owner)
        return std::nullopt;
    // A channel on a global loop runs on that loop's clock and no other; one on
    // the sequence timeline plays in the animation the actor is posed in.
    const wem::Clip* source = nullptr;
    if (IsGlobalLoop(*owner))
        source = owner;
    else if (IsModelClip(document, model, when.clip) && !IsGlobalLoop(document.clips[when.clip]))
        source = &document.clips[when.clip];
    const wem::SubTrack* track = source ? FindSubTrack(*source, channel.id) : nullptr;
    if (!track)
        return std::vector<u8>(outside.begin(), outside.end());
    return SampleSubTrack(*source, *track, channel.valueType, ClipWindow(*source, when.ms, when.globalMs),
                          outside);
}

} // namespace

std::vector<u8> SampleChannel(const wem::Document& document, u32 model, const wem::AnimChannel& channel,
                              const PoseTime& when) {
    const std::vector<u8> rest = RestValue(channel);
    return SampleKeyed(document, model, channel, when, rest).value_or(rest);
}

bool SectionDrawn(const wem::Document& document, u32 model, const wem::MeshSection& section,
                  const wem::AnimChannel* alpha, const PoseTime& when) {
    // `MdxModelAdapter` reads a keyed geoset alpha as 1 outside its keys and
    // ignores the static one; only an unkeyed geoset shows the static alpha,
    // which a hidden section writes as 0.
    const std::optional<std::vector<u8>> value =
        alpha && alpha->valueType == wem::geom::AttrType::F32
            ? SampleKeyed(document, model, *alpha, when, Bytes(1.0f))
            : std::nullopt;
    if (!value)
        return !wem::hasFlag(section.flags, wem::SectionFlags::Hidden);
    return value->size() == sizeof(f32) && Load<f32>(value->data()) > 0.0f;
}

u32 MdxNodeFlags(const wem::Node& node) {
    // `toMdx`'s rule (mdx_converter.cpp, `FromNodeFlags`): the raw word carries
    // the bits WEM has no name for, and the shared ones are rewritten from
    // `NodeFlags` so an edit to those survives.
    constexpr u32 kShared = static_cast<u32>(NF::DontInheritTranslation) |
                            static_cast<u32>(NF::DontInheritRotation) |
                            static_cast<u32>(NF::DontInheritScaling) |
                            static_cast<u32>(NF::Billboarded) |
                            static_cast<u32>(NF::BillboardedLockX) |
                            static_cast<u32>(NF::BillboardedLockY) |
                            static_cast<u32>(NF::BillboardedLockZ) | static_cast<u32>(NF::ModelSpace);
    const auto* raw = node.native.find("mdxFlagBits");
    u32 bits = (raw ? static_cast<u32>(raw->value) : 0u) & ~kShared;
    const auto map = [&](wem::NodeFlags from, NF to) {
        if (wem::hasFlag(node.flags, from))
            bits |= static_cast<u32>(to);
    };
    map(wem::NodeFlags::DontInheritTranslation, NF::DontInheritTranslation);
    map(wem::NodeFlags::DontInheritRotation, NF::DontInheritRotation);
    map(wem::NodeFlags::DontInheritScale, NF::DontInheritScaling);
    map(wem::NodeFlags::Billboarded, NF::Billboarded);
    map(wem::NodeFlags::BillboardLockX, NF::BillboardedLockX);
    map(wem::NodeFlags::BillboardLockY, NF::BillboardedLockY);
    map(wem::NodeFlags::BillboardLockZ, NF::BillboardedLockZ);
    map(wem::NodeFlags::ModelSpace, NF::ModelSpace);
    return bits;
}

bool Billboarded(const wem::NodeTree& tree, u32 node) {
    constexpr u32 kTurns = static_cast<u32>(NF::Billboarded) | static_cast<u32>(NF::BillboardedLockX) |
                           static_cast<u32>(NF::BillboardedLockY) |
                           static_cast<u32>(NF::BillboardedLockZ) | static_cast<u32>(NF::CameraAnchored);
    for (u32 at = node; at < tree.size(); at = tree.nodes[at].parent)
        if (MdxNodeFlags(tree.nodes[at]) & kTurns)
            return true;
    return false;
}

NodePose PoseNodes(const wem::Document& document, u32 model, const PoseTime& when) {
    NodePose pose;
    if (model >= document.models.size())
        return pose;
    const wem::Model& source = document.models[model];
    const wem::NodeTree& tree = source.nodes;
    const u32 count = tree.size();

    std::vector<Vector3f>& t = pose.t;
    std::vector<Quaternion>& r = pose.r;
    std::vector<Vector3f>& s = pose.s;
    t.assign(count, Vector3f{0, 0, 0});
    r.assign(count, Quaternion{0, 0, 0, 1});
    s.assign(count, Vector3f{1, 1, 1});
    for (const wem::AnimChannel& channel : source.animChannels.channels) {
        const u8 bit = TrsBit(channel);
        const u32 node = channel.target.node;
        if (bit == 0 || node >= count)
            continue;
        const std::vector<u8> value = SampleChannel(document, model, channel, when);
        if (bit == kTrsRotation && value.size() == sizeof(Quaternion))
            r[node] = Load<Quaternion>(value.data());
        else if (bit == kTrsTranslation && value.size() == sizeof(Vector3f))
            t[node] = Load<Vector3f>(value.data());
        else if (bit == kTrsScale && value.size() == sizeof(Vector3f))
            s[node] = Load<Vector3f>(value.data());
    }

    // The pivot and the parent exactly as `toMdx` writes them: a pivot rig's
    // pivot, and no parent for a node under a camera, which has no object id.
    const auto pivotOf = [&](u32 node) {
        return tree.rig == wem::RigConvention::PivotRelative ? tree.nodes[node].pivot
                                                             : tree.worldBind(node).translation;
    };
    pose.skin.assign(count, Matrix44f::identity());
    pose.frame.assign(count, Matrix44f::identity());
    // Parents first, whatever the storage order: an import can leave a parent
    // after its child (a Hive rig numbers `Bip001 Pelvis` ahead of the bone it
    // hangs from), and composing in index order would take such a node for a
    // root. A cycle, which no renderer can compose either, is cut where found.
    enum : u8 { kTodo, kBusy, kDone };
    std::vector<u8> state(count, kTodo);
    std::vector<u32> stack;
    for (u32 root = 0; root < count; ++root) {
        stack.push_back(root);
        while (!stack.empty()) {
            const u32 i = stack.back();
            if (state[i] == kDone) {
                stack.pop_back();
                continue;
            }
            const wem::Node& node = tree.nodes[i];
            const u32 parent = node.parent;
            const bool hasParent = parent < count && parent != i && node.kind != wem::NodeKind::Camera &&
                                   tree.nodes[parent].kind != wem::NodeKind::Camera;
            if (hasParent && state[parent] == kTodo && state[i] == kTodo) {
                state[i] = kBusy;
                stack.push_back(parent);
                continue;
            }
            stack.pop_back();
            if (node.kind == wem::NodeKind::Camera) {
                // Not in the hierarchy: its position, plus the translation keys
                // the renderer adds to it.
                pose.frame[i] = wem::ToMatrix(tree.worldBind(i));
                pose.frame[i].data[3][0] += t[i].x;
                pose.frame[i].data[3][1] += t[i].y;
                pose.frame[i].data[3][2] += t[i].z;
                state[i] = kDone;
                continue;
            }
            const bool rooted = hasParent && state[parent] == kDone;
            const Matrix44f parentFrame = rooted ? pose.frame[parent] : Matrix44f::identity();
            const Vector3f parentPivot = rooted ? pivotOf(parent) : Vector3f{0, 0, 0};
            const Vector3f pivot = pivotOf(i);
            pose.frame[i] =
                io::ComposeNode(parentFrame, parentPivot, pivot, t[i], r[i], s[i], MdxNodeFlags(node)).frame;
            pose.skin[i] = io::SkinFromFrame(pose.frame[i], pivot);
            state[i] = kDone;
        }
    }
    return pose;
}

NodeSolveFrame SolveFrameOf(const wem::NodeTree& tree, const NodePose& pose, u32 node) {
    NodeSolveFrame out;
    if (node >= tree.size() || node >= pose.frame.size())
        return out;
    out.t = pose.t[node];
    out.r = pose.r[node];
    out.s = pose.s[node];
    out.frame = pose.frame[node];
    const wem::Node& self = tree.nodes[node];
    if (self.kind == wem::NodeKind::Camera)
        return out; // No parent, no turn: the offset is its world displacement.
    const u32 parent = self.parent;
    const bool rooted = parent < tree.size() && parent != node && tree.nodes[parent].kind != wem::NodeKind::Camera;
    const auto pivotOf = [&](u32 n) {
        return tree.rig == wem::RigConvention::PivotRelative ? tree.nodes[n].pivot : tree.worldBind(n).translation;
    };
    const io::ComposedNode composed = io::ComposeNode(
        rooted ? pose.frame[parent] : Matrix44f::identity(), rooted ? pivotOf(parent) : Vector3f{0, 0, 0},
        pivotOf(node), out.t, out.r, out.s, MdxNodeFlags(self));
    out.translateBasis = composed.translateBasis;
    out.rotateBasis = composed.rotateBasis;
    return out;
}

std::vector<Matrix44f> PoseAt(const wem::Document& document, u32 model, const PoseTime& when) {
    return PoseNodes(document, model, when).skin;
}

} // namespace whiteout::flakes::edit
