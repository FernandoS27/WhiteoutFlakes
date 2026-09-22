#include "edit/anim_sample.h"

#include "edit/anim_edits.h"
#include "io/mdx_eval_math.h"

#include <whiteout/models/mdx/structures.h>
#include <whiteout/models/wem/converters.h>
#include <whiteout/models/wem/native/mdx_native.h>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <optional>
#include <type_traits>
#include <variant>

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
    // An integer is held between keys whatever it says, as the export holds it.
    if (after >= track.times.size() || track.interp == wem::Interpolation::Step || std::is_same_v<T, u32>)
        return values[before];
    const f32 span = track.times[after] - track.times[before];
    const f32 alpha = span > 0.0f ? (time - track.times[before]) / span : 0.0f;
    constexpr usize kCount = std::max<usize>(sizeof(T) / sizeof(f32), 1);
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

/// The exported keys of one sub-track and their times, built once and read at
/// as many times as a caller likes.
template <class T>
struct ExportedTrack {
    std::vector<Key<T>> keys;
    std::vector<i32> times;
    wem::Interpolation interp = wem::Interpolation::Linear;
    bool valid = false;
};

template <class T>
ExportedTrack<T> Export(const wem::Clip& clip, const wem::SubTrack& track, bool quat) {
    ExportedTrack<T> out;
    out.interp = track.interp;
    if (track.times.empty() ||
        track.values.size() != track.times.size() * wem::ValuesPerKey(track.interp) * sizeof(T))
        return out;
    // The export places a windowless clip's edges at its own length, whatever
    // window it is later read in.
    out.keys = ExportedKeys<T>(clip, track, quat, static_cast<i32>(ClipMs(clip)));
    out.times.resize(out.keys.size());
    for (usize k = 0; k < out.keys.size(); ++k)
        out.times[k] = out.keys[k].ms;
    out.valid = true;
    return out;
}

/// @p track read in @p window the way `EvaluateTrackImpl` reads a track, and an
/// integer the way `EvaluateTrackU32` holds one. With @p held, the "from" key
/// whatever the controller: the renderer's `forceNoInterp`.
template <class T>
T Evaluate(const ExportedTrack<T>& track, const SampleWindow& window, const T& fallback, bool held = false) {
    if (!track.valid)
        return fallback;
    const io::KeyBracket br = io::FindBracket(track.times.data(), static_cast<i32>(track.times.size()),
                                              window.timeMs, window.startMs, window.endMs);
    if (br.lo < 0)
        return fallback;
    const Key<T>& a = track.keys[static_cast<usize>(br.lo)];
    const Key<T>& b = track.keys[static_cast<usize>(br.hi)];
    if constexpr (std::is_same_v<T, u32>) {
        return a.value;
    } else {
        if (held)
            return a.value;
        const wem::Interpolation interp = track.interp;
        if (interp == wem::Interpolation::Hermite || interp == wem::Interpolation::Bezier) {
            if (br.lo == br.hi)
                return a.value;
            return Curve(interp, a.value, a.out, b.in, b.value, br.t);
        }
        if (br.lo == br.hi || interp == wem::Interpolation::Step)
            return a.value;
        return Linear(a.value, b.value, br.t);
    }
}

template <class T>
T SampleTyped(const wem::Clip& clip, const wem::SubTrack& track, bool quat,
              const SampleWindow& window, const T& fallback, bool held = false) {
    return Evaluate(Export<T>(clip, track, quat), window, fallback, held);
}

template <class T>
std::vector<u8> SampleBatch(const wem::Clip& clip, const wem::SubTrack& track, bool quat,
                            std::span<const i32> timesMs, const T& fallback, bool held) {
    const ExportedTrack<T> exported = Export<T>(clip, track, quat);
    std::vector<u8> out(timesMs.size() * sizeof(T));
    for (usize i = 0; i < timesMs.size(); ++i) {
        const T value =
            Evaluate(exported, ClipWindow(clip, static_cast<u32>(std::max(timesMs[i], 0)), -1), fallback, held);
        std::memcpy(out.data() + i * sizeof(T), &value, sizeof(T));
    }
    return out;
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

namespace {

std::vector<u8> SampleSubTrackHeld(const wem::Clip& clip, const wem::SubTrack& track,
                                   wem::geom::AttrType valueType, const SampleWindow& window,
                                   std::span<const u8> fallback, bool held) {
    const std::vector<u8> otherwise(fallback.begin(), fallback.end());
    if (fallback.size() != wem::geom::AttrTypeSize(valueType))
        return otherwise;
    switch (valueType) {
    case wem::geom::AttrType::F32:
        return Bytes(SampleTyped<f32>(clip, track, false, window, Load<f32>(fallback.data()), held));
    case wem::geom::AttrType::F32x3:
        return Bytes(SampleTyped<Vector3f>(clip, track, false, window, Load<Vector3f>(fallback.data()), held));
    case wem::geom::AttrType::F32x4:
        return Bytes(SampleTyped<Vector4f>(clip, track, false, window, Load<Vector4f>(fallback.data()), held));
    case wem::geom::AttrType::Quat:
        return Bytes(SampleTyped<Quaternion>(clip, track, true, window, Load<Quaternion>(fallback.data()), held));
    case wem::geom::AttrType::U32:
        return Bytes(SampleTyped<u32>(clip, track, false, window, Load<u32>(fallback.data())));
    default:
        return otherwise;
    }
}

} // namespace

std::vector<u8> SampleSubTrack(const wem::Clip& clip, const wem::SubTrack& track,
                               wem::geom::AttrType valueType, const SampleWindow& window,
                               std::span<const u8> fallback) {
    return SampleSubTrackHeld(clip, track, valueType, window, fallback, false);
}

std::vector<u8> SampleSubTrackBatch(const wem::Clip& clip, const wem::SubTrack& track,
                                    wem::geom::AttrType valueType, std::span<const i32> timesMs,
                                    std::span<const u8> fallback, bool held) {
    if (fallback.size() != wem::geom::AttrTypeSize(valueType))
        return {};
    switch (valueType) {
    case wem::geom::AttrType::F32:
        return SampleBatch<f32>(clip, track, false, timesMs, Load<f32>(fallback.data()), held);
    case wem::geom::AttrType::F32x3:
        return SampleBatch<Vector3f>(clip, track, false, timesMs, Load<Vector3f>(fallback.data()), held);
    case wem::geom::AttrType::F32x4:
        return SampleBatch<Vector4f>(clip, track, false, timesMs, Load<Vector4f>(fallback.data()), held);
    case wem::geom::AttrType::Quat:
        return SampleBatch<Quaternion>(clip, track, true, timesMs, Load<Quaternion>(fallback.data()), held);
    case wem::geom::AttrType::U32:
        return SampleBatch<u32>(clip, track, false, timesMs, Load<u32>(fallback.data()), held);
    default: {
        std::vector<u8> out;
        for (usize i = 0; i < timesMs.size(); ++i)
            out.insert(out.end(), fallback.begin(), fallback.end());
        return out;
    }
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

bool HeldByRenderer(const wem::Document& document, u32 model, const wem::AnimChannel& channel) {
    const wem::TrackTarget& target = channel.target;
    if (model >= document.models.size() || target.kind != wem::TrackTarget::Kind::Node ||
        target.channel != wem::Channel::EmitterProperty ||
        wem::EmitterPropertyOf(target.sub) != static_cast<u32>(wem::Wc3Particle2Property::EmissionRate) ||
        target.node >= document.models[model].nodes.size())
        return false;
    const auto* emitter =
        std::get_if<wem::Wc3ParticleEmitter2Payload>(&document.models[model].nodes.nodes[target.node].payload);
    return emitter && emitter->squirt;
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
    return SampleSubTrackHeld(*source, *track, channel.valueType, ClipWindow(*source, when.ms, when.globalMs),
                              outside, HeldByRenderer(document, model, channel));
}

} // namespace

namespace {

/// An f32 kept as its bit pattern in a native bag, as the MDX import keeps a
/// light's ambient colour.
std::optional<f32> NativeBits(const wem::NativeBag& bag, const char* name) {
    const wem::NativeBag::Entry* entry = bag.find(name);
    if (!entry)
        return std::nullopt;
    return std::bit_cast<f32>(static_cast<u32>(entry->value));
}

Vector3f NativeColour(const wem::NativeBag& bag, const char* r, const char* g, const char* b,
                      const Vector3f& otherwise) {
    const std::optional<f32> x = NativeBits(bag, r);
    const std::optional<f32> y = NativeBits(bag, g);
    const std::optional<f32> z = NativeBits(bag, b);
    return x && y && z ? Vector3f{*x, *y, *z} : otherwise;
}

/// A section's static tint, read through the converter that writes it: the
/// geoset's bag layout is the MDX converter's to know (L1).
wem::GeosetTint SectionTint(const wem::MeshSection& section) {
    static const wem::MdxConverter converter;
    return converter.geosetTint(section);
}

/// A section's static alpha as `toMdx` writes it: 0 when hidden, else its
/// partial alpha.
f32 SectionStaticAlpha(const wem::MeshSection& section) {
    const wem::GeosetTint tint = SectionTint(section);
    return tint.hidden ? 0.0f : tint.alpha;
}

/// The static field of an emitter's property, read where `toMdx` writes it
/// from (`mdx_converter.cpp`, the PREM, PRE2 and RIBB branches).
std::optional<f32> EmitterStatic(const wem::Node& node, u32 sub) {
    const u32 property = wem::EmitterPropertyOf(sub);
    if (const auto* pe = std::get_if<wem::Wc3ParticleEmitter1Payload>(&node.payload)) {
        using P = wem::Wc3Particle1Property;
        switch (static_cast<P>(property)) {
        case P::EmissionRate: return pe->emissionRate;
        case P::Gravity: return pe->gravity;
        case P::Longitude: return pe->longitude;
        case P::Latitude: return pe->latitude;
        case P::Lifespan: return pe->lifespan;
        case P::Speed: return pe->speed;
        default: return std::nullopt;
        }
    }
    if (const auto* pe = std::get_if<wem::Wc3ParticleEmitter2Payload>(&node.payload)) {
        using P = wem::Wc3Particle2Property;
        switch (static_cast<P>(property)) {
        case P::Speed: return pe->speed;
        case P::Variation: return pe->variation;
        case P::Latitude: return pe->latitude;
        case P::Gravity: return pe->gravity;
        case P::EmissionRate: return pe->emissionRate;
        case P::Width: return pe->width;
        case P::Length: return pe->length;
        default: return std::nullopt;
        }
    }
    if (const auto* ribbon = std::get_if<wem::Wc3RibbonEmitterPayload>(&node.payload)) {
        using P = wem::Wc3RibbonProperty;
        switch (static_cast<P>(property)) {
        case P::HeightAbove: return ribbon->heightAbove;
        case P::HeightBelow: return ribbon->heightBelow;
        default: return std::nullopt;
        }
    }
    if (const auto* corn = std::get_if<wem::Wc3CornEmitterPayload>(&node.payload)) {
        using P = wem::Wc3CornProperty;
        switch (static_cast<P>(property)) {
        case P::Lifespan: return corn->lifespan;
        case P::EmissionRate: return corn->emissionRate;
        case P::Speed: return corn->speed;
        default: return std::nullopt;
        }
    }
    return std::nullopt;
}

/// The layer @p ordinal of @p profile's material at @p slot, in its native
/// block: the block holds exactly the layers the profile keeps, in order, so an
/// ordinal is its index (`ImportMaterial`).
const wem::native::MdxLayer* NativeLayerOf(const wem::Model& model, const wem::MaterialChannelRef& ref,
                                           u32 ordinal) {
    const wem::Material* material = wem::Resolve(model, ref.slot, ref.profile, ref.look);
    if (!material)
        return nullptr;
    const auto* block = std::get_if<wem::native::MdxMaterial>(&material->Native());
    return block && ordinal < block->layers.size() ? &block->layers[ordinal] : nullptr;
}

/// The ordinal a `MaterialFeature` target's feature sits on, or none.
std::optional<u32> FeatureLayer(const wem::Model& model, const wem::TrackTarget& target) {
    const wem::Material* material =
        wem::Resolve(model, target.material.slot, target.material.profile, target.material.look);
    if (!material)
        return std::nullopt;
    for (const wem::MaterialFeature& feature : material->Common().features)
        if (feature.id == target.sub)
            return feature.layer;
    return std::nullopt;
}

/// @p value as @p type's bytes: a float, a colour or vector, a quaternion or an
/// integer, whichever the type is.
std::vector<u8> AsType(wem::geom::AttrType type, f32 scalar, const Vector3f& vector = {0, 0, 0}) {
    switch (type) {
    case wem::geom::AttrType::F32:
        return Bytes(scalar);
    case wem::geom::AttrType::F32x3:
        return Bytes(vector);
    case wem::geom::AttrType::Quat:
        return Bytes(Quaternion{0, 0, 0, 1});
    case wem::geom::AttrType::U32:
        return Bytes(static_cast<u32>(std::max(scalar, 0.0f)));
    default:
        return std::vector<u8>(wem::geom::AttrTypeSize(type), 0);
    }
}

TrackRests Same(std::vector<u8> value) {
    TrackRests rests;
    rests.unkeyed = value;
    rests.keyedElsewhere = std::move(value);
    return rests;
}

TrackRests Pair(std::vector<u8> unkeyed, std::vector<u8> keyedElsewhere) {
    TrackRests rests;
    rests.unkeyed = std::move(unkeyed);
    rests.keyedElsewhere = std::move(keyedElsewhere);
    return rests;
}

} // namespace

TrackRests RestsOf(const wem::Document& document, u32 model, const wem::TrackTarget& target,
                   wem::geom::AttrType type) {
    using wem::Channel;
    const usize size = wem::geom::AttrTypeSize(type);
    const TrackRests none = Same(std::vector<u8>(size, 0));
    if (model >= document.models.size())
        return none;
    const wem::Model& source = document.models[model];
    const Channel channel = target.channel;

    // A transform, and a texture animation: the identity offset either way.
    switch (channel) {
    case Channel::Translation:
    case Channel::UvTranslate:
        return Same(AsType(type, 0.0f));
    case Channel::Rotation:
    case Channel::UvRotate:
        return Same(AsType(type, 0.0f));
    case Channel::Scale:
    case Channel::UvScale:
        return Same(AsType(type, 1.0f, Vector3f{1, 1, 1}));
    case Channel::Visibility:
        return Same(AsType(type, 1.0f));
    default:
        break;
    }

    switch (target.kind) {
    case wem::TrackTarget::Kind::Node: {
        if (target.node >= source.nodes.size())
            return none;
        const wem::Node& node = source.nodes.nodes[target.node];
        if (const auto* light = std::get_if<wem::LightPayload>(&node.payload)) {
            const bool ambient = target.sub == 1;
            switch (channel) {
            case Channel::Color:
                return Pair(AsType(type, 0.0f,
                                   ambient ? NativeColour(node.native, "ambientColorR", "ambientColorG",
                                                          "ambientColorB", Vector3f{0, 0, 0})
                                           : light->color),
                            AsType(type, 0.0f));
            case Channel::Intensity:
                return Pair(AsType(type, ambient ? wem::Milli(node.native, "ambientIntensity", 0.0f)
                                                 : light->intensity),
                            AsType(type, 0.0f));
            // Neither the game nor the renderer animates a light's attenuation:
            // it plays the static field whatever keys it.
            case Channel::AttenuationStart:
                return Same(AsType(type, light->attenuationStart));
            case Channel::AttenuationEnd:
                return Same(AsType(type, light->attenuationEnd));
            // Nor its 3.0 shadow range and falloff: the renderer hands the
            // static fields to the lighting frame as they are.
            case Channel::ShadowCastingStart:
                return Same(AsType(type, light->shadowCastingStart));
            case Channel::ShadowCastingEnd:
                return Same(AsType(type, light->shadowCastingEnd));
            case Channel::QuadraticFalloff:
                return Same(AsType(type, light->quadraticFalloff));
            case Channel::LinearFalloff:
                return Same(AsType(type, light->linearFalloff));
            case Channel::Damping:
                return Same(AsType(type, light->damping));
            default:
                return none;
            }
        }
        // A PopcornFX emitter (`SetPopcornValues`): its multipliers play the
        // static unkeyed and 1 keyed elsewhere, its colour the static or
        // black, and its alpha 1 either way — the static alpha is never read.
        if (const auto* corn = std::get_if<wem::Wc3CornEmitterPayload>(&node.payload)) {
            switch (channel) {
            case Channel::Color:
                return Pair(AsType(type, 0.0f, corn->color), AsType(type, 0.0f));
            case Channel::Alpha:
                return Same(AsType(type, 1.0f));
            case Channel::EmitterProperty:
                if (const std::optional<f32> value = EmitterStatic(node, target.sub))
                    return Pair(AsType(type, *value), AsType(type, 1.0f));
                return none;
            default:
                return none;
            }
        }
        if (const auto* ribbon = std::get_if<wem::Wc3RibbonEmitterPayload>(&node.payload)) {
            switch (channel) {
            case Channel::Color:
                return Pair(AsType(type, 0.0f, ribbon->color), AsType(type, 0.0f));
            case Channel::Alpha:
                return Pair(AsType(type, ribbon->alpha), AsType(type, 0.0f));
            case Channel::TextureIndex:
                return Pair(Bytes(ribbon->textureSlot), Bytes(u32{0}));
            default:
                break;
            }
        }
        if (channel == Channel::EmitterProperty)
            if (const std::optional<f32> value = EmitterStatic(node, target.sub))
                return Pair(AsType(type, *value), AsType(type, 0.0f));
        return none;
    }
    case wem::TrackTarget::Kind::MaterialLayer: {
        const wem::native::MdxLayer* layer = NativeLayerOf(source, target.material, target.sub);
        if (!layer)
            return none;
        switch (channel) {
        case Channel::Alpha:
            return Pair(AsType(type, layer->alpha), AsType(type, 1.0f));
        case Channel::Emissive:
            return Pair(AsType(type, layer->emissiveGain), AsType(type, 1.0f));
        case Channel::TextureIndex: {
            // The game resets a flipbook to the layer's own texture every frame
            // it writes none, so both rests are the texture.
            const u32 texture = layer->subTextures.empty() ? layer->textureId : layer->subTextures.front().textureId;
            return Same(Bytes(texture));
        }
        default:
            return none;
        }
    }
    case wem::TrackTarget::Kind::MaterialFeature: {
        const std::optional<u32> ordinal = FeatureLayer(source, target);
        const wem::native::MdxLayer* layer = ordinal ? NativeLayerOf(source, target.material, *ordinal) : nullptr;
        if (!layer)
            return none;
        switch (channel) {
        case Channel::Color:
            return Pair(AsType(type, 0.0f, layer->fresnelColor), AsType(type, 1.0f, Vector3f{1, 1, 1}));
        case Channel::Alpha:
            return Pair(AsType(type, layer->fresnelOpacity), AsType(type, 0.0f));
        case Channel::Weight:
            return Pair(AsType(type, layer->fresnelTeamColor), AsType(type, 0.0f));
        default:
            return none;
        }
    }
    case wem::TrackTarget::Kind::Section: {
        // A geoset channel names a mesh and is written onto every geoset it
        // became (C7); the first section's record is the one read.
        if (target.mesh >= source.meshes.size() || source.meshes[target.mesh].sections.empty())
            return none;
        const wem::MeshSection& section = source.meshes[target.mesh].sections.front();
        switch (channel) {
        case Channel::Alpha:
            return Pair(AsType(type, SectionStaticAlpha(section)), AsType(type, 1.0f));
        case Channel::Color:
            return Pair(AsType(type, 0.0f, SectionTint(section).color), AsType(type, 0.0f));
        default:
            return none;
        }
    }
    default:
        return none;
    }
}

bool KeyedAnywhere(const wem::Document& document, u32 model, u32 channelId) {
    return ClockOwner(document, model, channelId) != nullptr;
}

std::vector<u8> RestValue(const wem::Document& document, u32 model, const wem::AnimChannel& channel) {
    TrackRests rests = RestsOf(document, model, channel.target, channel.valueType);
    return KeyedAnywhere(document, model, channel.id) ? std::move(rests.keyedElsewhere)
                                                      : std::move(rests.unkeyed);
}

std::vector<u8> RestValue(const wem::Document& document, u32 model, const TrackRow& row) {
    TrackRests rests = RestsOf(document, model, row.target, row.type);
    return row.channel != kNoChannel && KeyedAnywhere(document, model, row.channel)
               ? std::move(rests.keyedElsewhere)
               : std::move(rests.unkeyed);
}

std::vector<u8> SampleChannel(const wem::Document& document, u32 model, const wem::AnimChannel& channel,
                              const PoseTime& when) {
    const std::vector<u8> rest = RestValue(document, model, channel);
    return SampleKeyed(document, model, channel, when, rest).value_or(rest);
}

bool SectionDrawn(const wem::Document& document, u32 model, const wem::MeshSection& section,
                  const wem::AnimChannel* alpha, const PoseTime& when) {
    // A keyed geoset alpha reads 1 outside its keys and ignores the static one
    // (`CalcGeosetColor`); only a geoset nothing keys shows its static alpha,
    // which a hidden section writes as 0.
    const std::optional<std::vector<u8>> value =
        alpha && alpha->valueType == wem::geom::AttrType::F32
            ? SampleKeyed(document, model, *alpha, when,
                          RestsOf(document, model, alpha->target, alpha->valueType).keyedElsewhere)
            : std::nullopt;
    if (!value)
        return SectionStaticAlpha(section) > 0.0f;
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

namespace {

/// The 3x3 linear part of @p m, as a 4x4 with no translation.
Matrix44f Linear3(const Matrix44f& m) {
    Matrix44f out = Matrix44f::identity();
    for (i32 r = 0; r < 3; ++r)
        for (i32 c = 0; c < 3; ++c)
            out.data[r][c] = m.data[r][c];
    return out;
}

/// The rotation nearest @p m (§5.1): polar decomposition by Newton's
/// iteration, `R <- (R + R⁻ᵀ) / 2`, which converges for any non-singular
/// linear part and is the identity map on a rotation.
Matrix44f NearestRotation(Matrix44f m) {
    for (i32 k = 0; k < 12; ++k) {
        const Matrix44f inverse = Matrix44f::inverse(m);
        Matrix44f next = m;
        for (i32 r = 0; r < 3; ++r)
            for (i32 c = 0; c < 3; ++c)
                next.data[r][c] = 0.5f * (m.data[r][c] + inverse.data[c][r]);
        m = next;
    }
    return m;
}

} // namespace

Matrix44f TurnInBasis(const NodeSolveFrame& at, const Matrix44f& delta) {
    // The frame's linear part is `S · R · A_r`; turning it by D about its own
    // origin is `R' = R · (A_r · D · A_r⁻¹)`, S cancelling on the left.
    const Matrix44f basis = Linear3(at.rotateBasis);
    return NearestRotation(basis * Linear3(delta) * Matrix44f::inverse(basis));
}

Quaternion ComposeTurn(const Quaternion& rotation, const Matrix44f& turn) {
    const Matrix44f rowR = Matrix44f::rotation(rotation).transpose();
    const Matrix44f next = NearestRotation(Linear3(rowR) * turn);
    return wem::FromMatrix(next).rotation.normalized();
}

Vector3f StepInBasis(const NodeSolveFrame& at, const Matrix44f& delta) {
    // The origin moves by `Δt · A_t`, so the world displacement comes back
    // through A_t's inverse.
    const Vector3f d{delta.data[3][0], delta.data[3][1], delta.data[3][2]};
    const Matrix44f inverse = Matrix44f::inverse(Linear3(at.translateBasis));
    return whiteout::transform_point(d, inverse);
}

Quaternion ComposeDelta(const Quaternion& track, const Quaternion& delta) {
    if (delta.x == 0.0f && delta.y == 0.0f && delta.z == 0.0f && delta.w == 1.0f)
        return track;
    // The delta as the turn it is, in the same row convention `SolveKey` states.
    return ComposeTurn(track, Matrix44f::rotation(delta).transpose());
}

NodePose PoseNodes(const wem::Document& document, u32 model, const PoseTime& when,
                   std::span<const NodeDelta> deltas) {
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

    // The hand moves, on top of the animation and before anything composes: a
    // delta is about the node's own pivot in the parent's space, which is the
    // space `t` and `r` are already in (§11.2).
    for (const NodeDelta& delta : deltas) {
        if (delta.node >= count)
            continue;
        r[delta.node] = ComposeDelta(r[delta.node], delta.rotation);
        t[delta.node].x += delta.translation.x;
        t[delta.node].y += delta.translation.y;
        t[delta.node].z += delta.translation.z;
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

wem::RigPoses RigPosesOf(const wem::Document& document, u32 model) {
    wem::RigPoses poses;
    if (model >= document.models.size())
        return poses;
    const std::vector<u32> animations = ListTimelineClips(document, model).animations;
    const wem::Document* doc = &document;
    poses.clipCount = [animations] { return static_cast<u32>(animations.size()); };
    // Where the roots have keys: what a rider, a weapon or a face does is
    // decided where the figure it rides is keyed. A clip keying no root still
    // has its two edges.
    poses.keyTimes = [doc, model, animations](u32 index) {
        std::vector<f32> times;
        if (index >= animations.size())
            return times;
        const wem::Clip& clip = doc->clips[animations[index]];
        const wem::Model& source = doc->models[model];
        for (u32 n = 0; n < source.nodes.size(); ++n) {
            if (source.nodes.nodes[n].parent < source.nodes.size())
                continue;
            for (const u8 kind : {kTrsTranslation, kTrsRotation}) {
                const wem::AnimChannel* channel = TrsChannel(source, n, kind);
                const wem::SubTrack* track = channel ? FindSubTrack(clip, channel->id) : nullptr;
                if (track == nullptr)
                    continue;
                for (const f32 t : track->times)
                    times.push_back(static_cast<f32>(Milliseconds(t)));
            }
        }
        if (times.empty())
            times = {0.0f, static_cast<f32>(ClipMs(clip))};
        std::sort(times.begin(), times.end());
        times.erase(std::unique(times.begin(), times.end()), times.end());
        return times;
    };
    poses.worldAt = [doc, model, animations](u32 index, f32 ms) {
        if (index >= animations.size())
            return std::vector<Matrix44f>{};
        const u32 at = static_cast<u32>(std::max(0.0f, ms));
        return PoseNodes(*doc, model, PoseTime{animations[index], at, static_cast<i32>(at)}).frame;
    };
    return poses;
}

} // namespace whiteout::flakes::edit
