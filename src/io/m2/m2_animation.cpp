#include "io/m2/m2_animation.h"

#include <cmath>
#include <cstring>

#include <whiteout/models/m2/animation_names.h>

namespace whiteout::flakes::io {

namespace wm2 = ::whiteout::m2;

namespace {

// Whether `M2AnimateTrack` goes on to the secondary for this track. It returns
// before the blend for a stepped track, and skips it for a global one.
bool BlendsSecondary(const wm2::AnimationTrackBase& track, const M2AnimTime& at) {
    return at.secondaryWeight != 0.0f && track.globalSequenceId == 0xFFFF && !M2TrackSteps(track);
}

M2AnimTime SecondaryOf(const M2AnimTime& at) {
    M2AnimTime s = at;
    s.sequence = at.secondarySequence;
    s.timeMs = at.secondaryTimeMs;
    s.secondaryWeight = 0.0f;
    return s;
}

// The client's secondary step for the linear types, `v + (s - v) * f`.
f32 TowardSecondary(f32 v, f32 s, f32 f) {
    return v + (s - v) * f;
}
Vector3f TowardSecondary(const Vector3f& v, const Vector3f& s, f32 f) {
    return {v.x + (s.x - v.x) * f, v.y + (s.y - v.y) * f, v.z + (s.z - v.z) * f};
}

Vector3f SampleVec3Once(const wm2::AnimationTrack<Vector3f>& track, const M2AnimTime& at,
                        const Vector3f& def) {
    const M2KeySpan k = LocateM2Key(track, at);
    if (!k.valid)
        return def;
    const auto& v = track.values[static_cast<usize>(k.sub)];
    const Vector3f& a = v[static_cast<usize>(k.k0)];
    if (k.k0 == k.k1 || M2TrackSteps(track))
        return a;
    const Vector3f& b = v[static_cast<usize>(k.k1)];
    return {a.x + (b.x - a.x) * k.blend, a.y + (b.y - a.y) * k.blend,
            a.z + (b.z - a.z) * k.blend};
}

// The two key encodings a rotation track can carry. Which one a track uses is
// a property of what it drives, not of the file version.
Quaternion M2QuatKey(const wm2::CompatQuaternion& q) {
    return M2DecodeQuat(q);
}
Quaternion M2QuatKey(const Quaternion& q) {
    return q;
}

template <class Key>
Quaternion SampleQuatOnce(const wm2::AnimationTrack<Key>& track, const M2AnimTime& at,
                          const Quaternion& def) {
    const M2KeySpan k = LocateM2Key(track, at);
    if (!k.valid)
        return def;
    const auto& v = track.values[static_cast<usize>(k.sub)];
    const Quaternion a = M2QuatKey(v[static_cast<usize>(k.k0)]);
    if (k.k0 == k.k1 || M2TrackSteps(track))
        return a;
    const Quaternion b = M2QuatKey(v[static_cast<usize>(k.k1)]);

    // Nlerp, and no shortest-path sign flip: C4Quaternion::Nlerp lerps the four
    // components and renormalises, full stop. Flipping here would be a
    // *different* rotation than the client produces wherever a key pair
    // straddles hemispheres.
    Quaternion q{a.x + (b.x - a.x) * k.blend, a.y + (b.y - a.y) * k.blend,
                 a.z + (b.z - a.z) * k.blend, a.w + (b.w - a.w) * k.blend};
    const f32 len2 = q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w;
    if (len2 > 1e-12f) {
        const f32 inv = 1.0f / std::sqrt(len2);
        q.x *= inv;
        q.y *= inv;
        q.z *= inv;
        q.w *= inv;
    }
    return q;
}

template <class Key>
Quaternion SampleQuatTrack(const wm2::AnimationTrack<Key>& track,
                           const wm2::AnimationTrack<Key>& secondary, const M2AnimTime& at,
                           const Quaternion& def) {
    const Quaternion q = SampleQuatOnce(track, at, def);
    if (!BlendsSecondary(track, at))
        return q;
    return M2Slerp(q, SampleQuatOnce(secondary, SecondaryOf(at), def), at.secondaryWeight);
}

f32 SampleFixed16Once(const wm2::AnimationTrack<i16>& track, const M2AnimTime& at, f32 def) {
    const M2KeySpan k = LocateM2Key(track, at);
    if (!k.valid)
        return def;
    const auto& v = track.values[static_cast<usize>(k.sub)];
    const f32 a = M2DecodeFixed16(v[static_cast<usize>(k.k0)]);
    if (k.k0 == k.k1 || M2TrackSteps(track))
        return a;
    return a + (M2DecodeFixed16(v[static_cast<usize>(k.k1)]) - a) * k.blend;
}

f32 SampleFloatOnce(const wm2::AnimationTrack<f32>& track, const M2AnimTime& at, f32 def) {
    const M2KeySpan k = LocateM2Key(track, at);
    if (!k.valid)
        return def;
    const auto& v = track.values[static_cast<usize>(k.sub)];
    const f32 a = v[static_cast<usize>(k.k0)];
    if (k.k0 == k.k1 || M2TrackSteps(track))
        return a;
    return a + (v[static_cast<usize>(k.k1)] - a) * k.blend;
}

Vector3f SampleCompressedGravityOnce(const wm2::AnimationTrack<f32>& track, const M2AnimTime& at) {
    const M2KeySpan k = LocateM2Key(track, at);
    if (!k.valid)
        return {0.0f, 0.0f, 0.0f};
    const auto& v = track.values[static_cast<usize>(k.sub)];
    const Vector3f a = M2DecodeCompressedGravity(v[static_cast<usize>(k.k0)]);
    if (k.k0 == k.k1 || M2TrackSteps(track))
        return a;
    const Vector3f b = M2DecodeCompressedGravity(v[static_cast<usize>(k.k1)]);
    return {a.x + (b.x - a.x) * k.blend, a.y + (b.y - a.y) * k.blend,
            a.z + (b.z - a.z) * k.blend};
}

} // namespace

Vector3f SampleM2Vec3(const wm2::AnimationTrack<Vector3f>& track, const M2AnimTime& at,
                      const Vector3f& def) {
    return SampleM2Vec3(track, track, at, def);
}

Vector3f SampleM2Vec3(const wm2::AnimationTrack<Vector3f>& primary,
                      const wm2::AnimationTrack<Vector3f>& secondary, const M2AnimTime& at,
                      const Vector3f& def) {
    const Vector3f v = SampleVec3Once(primary, at, def);
    if (!BlendsSecondary(primary, at))
        return v;
    return TowardSecondary(v, SampleVec3Once(secondary, SecondaryOf(at), def), at.secondaryWeight);
}

Quaternion SampleM2Quat(const wm2::AnimationTrack<wm2::CompatQuaternion>& track,
                        const M2AnimTime& at, const Quaternion& def) {
    return SampleQuatTrack(track, track, at, def);
}

Quaternion SampleM2Quat(const wm2::AnimationTrack<wm2::CompatQuaternion>& primary,
                        const wm2::AnimationTrack<wm2::CompatQuaternion>& secondary,
                        const M2AnimTime& at, const Quaternion& def) {
    return SampleQuatTrack(primary, secondary, at, def);
}

Quaternion SampleM2Quat(const wm2::AnimationTrack<Quaternion>& track, const M2AnimTime& at,
                        const Quaternion& def) {
    return SampleQuatTrack(track, track, at, def);
}

Quaternion M2Slerp(const Quaternion& a, const Quaternion& b, f32 t) {
    // The client's own term order for the dot.
    f32 d = a.w * b.w + (a.z * b.z + (a.x * b.x + a.y * b.y));
    f32 sign = 1.0f;
    if (d < 0.0f) {
        d = -d;
        sign = -1.0f;
    }
    const f32 sinTheta = std::sqrt(std::fabs(1.0f - d * d));
    if (std::fabs(sinTheta) < 4.7683716e-7f)
        return a;
    const f32 theta = std::atan2(sinTheta, d);
    const f32 inv = 1.0f / sinTheta;
    const f32 s0 = std::sin((1.0f - t) * theta) * inv;
    const f32 s1 = sign * (std::sin(theta * t) * inv);
    return Quaternion{a.x * s0 + b.x * s1, a.y * s0 + b.y * s1, a.z * s0 + b.z * s1,
                      a.w * s0 + b.w * s1};
}

f32 SampleM2Fixed16(const wm2::AnimationTrack<i16>& track, const M2AnimTime& at, f32 def) {
    const f32 v = SampleFixed16Once(track, at, def);
    if (!BlendsSecondary(track, at))
        return v;
    return TowardSecondary(v, SampleFixed16Once(track, SecondaryOf(at), def), at.secondaryWeight);
}

f32 SampleM2Float(const wm2::AnimationTrack<f32>& track, const M2AnimTime& at, f32 def) {
    const f32 v = SampleFloatOnce(track, at, def);
    if (!BlendsSecondary(track, at))
        return v;
    return TowardSecondary(v, SampleFloatOnce(track, SecondaryOf(at), def), at.secondaryWeight);
}

Vector3f M2DecodeCompressedGravity(f32 packed) {
    // Bit-for-bit as CM2Shared::DecompressParticleSequence decodes it,
    // arithmetic order included — the client folds `1 - dx*dx` before
    // subtracting `dy*dy`, and takes the Z hemisphere from the magnitude's sign
    // rather than storing it in the direction.
    u8 raw[4];
    std::memcpy(raw, &packed, 4);
    const f32 dx = static_cast<f32>(static_cast<i8>(raw[0])) * 0.0078125f;
    const f32 dy = static_cast<f32>(static_cast<i8>(raw[1])) * 0.0078125f;
    i16 mz = 0;
    std::memcpy(&mz, raw + 2, 2);
    f32 mag = static_cast<f32>(mz) * 0.042385526f;

    const f32 zz = (1.0f - dx * dx) - dy * dy;
    f32 dz = std::sqrt(zz > 0.0f ? zz : 0.0f);
    if (mag < 0.0f) {
        dz = -dz;
        mag = -mag;
    }
    return {dx * mag, dy * mag, dz * mag};
}

Vector3f SampleM2ParticleGravity(const wm2::AnimationTrack<f32>& track, const M2AnimTime& at,
                                 bool compressed) {
    if (!compressed)
        return {0.0f, 0.0f, -SampleM2Float(track, at, 0.0f)};

    const Vector3f v = SampleCompressedGravityOnce(track, at);
    if (!BlendsSecondary(track, at))
        return v;
    return TowardSecondary(v, SampleCompressedGravityOnce(track, SecondaryOf(at)),
                           at.secondaryWeight);
}

// Neither integer sampler blends: the client's `M2AnimateTrack<uchar>` and
// `<ushort>` step the secondary's key cursor and never write its value.
u8 SampleM2U8(const wm2::AnimationTrack<u8>& track, const M2AnimTime& at, u8 def) {
    const M2KeySpan k = LocateM2Key(track, at);
    if (!k.valid)
        return def;
    return track.values[static_cast<usize>(k.sub)][static_cast<usize>(k.k0)];
}

u16 SampleM2U16(const wm2::AnimationTrack<u16>& track, const M2AnimTime& at, u16 def) {
    const M2KeySpan k = LocateM2Key(track, at);
    if (!k.valid)
        return def;
    return track.values[static_cast<usize>(k.sub)][static_cast<usize>(k.k0)];
}

std::string_view M2AnimationName(u16 animationId) {
    return ::whiteout::m2::animationName(animationId);
}

} // namespace whiteout::flakes::io
