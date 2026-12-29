#include "renderer/profiles/wow/wow_zone_light.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <span>
#include <utility>
#include <vector>

namespace whiteout::flakes::renderer::profiles::wow {

namespace {

constexpr i32 kDayHalfMinutes = 2880;

// `DayNight_InterpTable`'s two tables: (time of day, radians).
struct Key2 {
    f32 t;
    f32 v;
};
constexpr Key2 kPolar[4] = {{0.0f, 2.2165682f}, {0.25f, 1.9198622f}, {0.5f, 2.2165682f},
                            {0.75f, 1.9198622f}};
constexpr Key2 kAzimuth[4] = {{0.0f, 3.9269907f}, {0.25f, 3.9269907f}, {0.5f, 3.9269907f},
                              {0.75f, 3.9269907f}};
// `DayNight_SetPlanets`' tables: the in-scatter weight's ramp (0x1445803B0),
// the sun body's polar angle and azimuth (0x144580368, 0x1445803D0) and its
// size (0x144580468).
constexpr Key2 kSunFogRamp[4] = {{0.270833343f, 0.0f}, {0.291666657f, 1.0f}, {0.75f, 1.0f},
                                 {0.770833373f, 0.0f}};
constexpr Key2 kSunBodyPolar[5] = {{0.25f, 1.74532926f},
                                   {0.496527791f, 0.0872664601f},
                                   {0.5f, 0.0872664601f},
                                   {0.503472209f, 0.0872664601f},
                                   {0.791666687f, 1.74532926f}};
constexpr Key2 kSunBodyAzimuth[3] = {{0.25f, 0.785398185f}, {0.5f, 0.785398185f}, {0.791666687f, 0.785398185f}};
constexpr Key2 kSunBodySize[4] = {{0.270833343f, 2.0f}, {0.302083343f, 1.0f}, {0.739583373f, 1.0f},
                                  {0.770833373f, 2.0f}};

// `DayNight_InterpTable` (0x14346B890): the first key at or after t, lerped from the
// one before it, cyclically through 1.0.
template <u32 N>
f32 InterpTable(const Key2 (&keys)[N], f32 tod) {
    const f32 t = tod >= 0.0f ? std::min(tod, 1.0f) : 0.0f;
    u32 at = 0;
    while (at < N && t > keys[at].t)
        ++at;
    const u32 hi = at == N ? 0 : at;
    const u32 lo = hi != 0 ? hi - 1 : N - 1;
    f32 span = keys[hi].t - keys[lo].t;
    if (std::fabs(span) < 0.001f)
        return keys[lo].v;
    if (span < 0.0f)
        span += 1.0f;
    f32 into = t - keys[lo].t;
    if (into < 0.0f)
        into += 1.0f;
    return (keys[hi].v - keys[lo].v) * (into / span) + keys[lo].v;
}

// Both approximations share this: v in half-turns, floored the client's way (an
// exact negative integer lands one below), then a cubic per half-turn.
f32 Cubic(f32 v) {
    const i32 n = v <= 0.0f ? -1 - static_cast<i32>(-v) : static_cast<i32>(v);
    const f32 g = v - static_cast<f32>(n);
    const f32 c = (6.0f - g * 4.0f) * (g * g);
    return (n & 1) != 0 ? c - 1.0f : 1.0f - c;
}

// `(u8)(int)(float)((to - from)·f + from)` per channel of `0x00RRGGBB`.
u32 LerpColor(u32 from, u32 to, f32 f) {
    u32 out = 0;
    for (u32 shift = 0; shift < 24; shift += 8) {
        const i32 a = static_cast<i32>((from >> shift) & 0xFFu);
        const i32 b = static_cast<i32>((to >> shift) & 0xFFu);
        const f32 v = static_cast<f32>(b - a) * f + static_cast<f32>(a);
        out |= (static_cast<u32>(static_cast<i32>(v)) & 0xFFu) << shift;
    }
    return out;
}

// `DayNight_FindLightDataKeys` (0x14346C190): the time-sorted pair around
// `(int)(tod*2880)`, wrapping last to first, and how far between them.
struct KeyPair {
    const io::wow::LightDataRow* from = nullptr;
    const io::wow::LightDataRow* to = nullptr;
    f32 f = 0.0f;
};

KeyPair FindKeys(std::span<const io::wow::LightDataRow> keys, f32 tod) {
    KeyPair p;
    if (keys.empty())
        return p;
    p.from = p.to = &keys[0];
    if (keys.size() == 1)
        return p;
    const i32 t = static_cast<i32>(tod * 2880.0f);
    for (usize i = 0; i + 1 < keys.size(); ++i) {
        if (keys[i].time <= t && t < keys[i + 1].time) {
            p.from = &keys[i];
            p.to = &keys[i + 1];
            p.f = static_cast<f32>(t - keys[i].time) /
                  static_cast<f32>(keys[i + 1].time - keys[i].time);
            return p;
        }
    }
    p.from = &keys.back();
    p.to = &keys.front();
    const i32 last = p.from->time;
    const i32 into = (t >= last ? t : t + kDayHalfMinutes) - last;
    p.f = static_cast<f32>(into) / static_cast<f32>(p.to->time - last + kDayHalfMinutes);
    return p;
}

f32 Lerp(f32 from, f32 to, f32 f) {
    return (to - from) * f + from;
}

Vector4f Lerp(const Vector4f& a, const Vector4f& b, f32 f) {
    return {Lerp(a.x, b.x, f), Lerp(a.y, b.y, f), Lerp(a.z, b.z, f), Lerp(a.w, b.w, f)};
}

f32 Clamp1(f32 v) {
    return std::clamp(v, -1.0f, 1.0f);
}

// `sub_14346D6C0`: a key without its own density takes one from how far its fog
// reaches before the far clip.
f32 DefaultFogDensity(f32 endTimesScaler, f32 end, f32 farClip) {
    const f32 span = end - endTimesScaler;
    const f32 lim = std::min(farClip, 700.0f) - 200.0f;
    return (span > lim || lim <= 0.0f) ? 1.5f : (1.0f - span / lim) * 5.5f + 1.5f;
}

bool IsZero(const Vector4f& v) {
    return v.x == 0.0f && v.y == 0.0f && v.z == 0.0f && v.w == 0.0f;
}

Vector3f Unpack(u32 c) {
    constexpr f32 k = 0.0039215689f;
    return {static_cast<f32>((c >> 16) & 0xFFu) * k, static_cast<f32>((c >> 8) & 0xFFu) * k,
            static_cast<f32>(c & 0xFFu) * k};
}

} // namespace

f32 WowQuantizeTimeOfDay(f32 tod) {
    return static_cast<f32>(static_cast<i32>(tod * 10000.0f + 0.5f)) * 0.0001f;
}

f32 WowCosApprox(f32 x) {
    return Cubic(x * 0.31830987f);
}

f32 WowSinApprox(f32 x) {
    return Cubic(x * 0.31830987f - 0.5f);
}

f32 WowSunPolar(f32 tod) {
    return InterpTable(kPolar, tod);
}

f32 WowSunAzimuth(f32 tod) {
    return InterpTable(kAzimuth, tod);
}

Vector3f WowSunDirection(f32 polar, f32 azimuth) {
    const f32 s = WowSinApprox(polar);
    return {WowCosApprox(azimuth) * s, WowSinApprox(azimuth) * s, WowCosApprox(polar)};
}

f32 WowSunFogRamp(f32 tod) {
    return InterpTable(kSunFogRamp, tod);
}

namespace {

Vector3f UnitBody(const Vector3f& d) {
    const f32 len2 = d.y * d.y + d.x * d.x + d.z * d.z;
    if (len2 <= 0.0000099999997f)
        return d;
    const f32 inv = 1.0f / std::sqrt(len2);
    return {d.x * inv, d.y * inv, d.z * inv};
}

} // namespace

Vector3f WowSunBodyDirection(f32 tod) {
    return UnitBody(WowSunDirection(InterpTable(kSunBodyPolar, tod), InterpTable(kSunBodyAzimuth, tod)));
}

Vector3f WowSunBodyDirection(f32 tod, const WowZoneLight& light) {
    Vector3f d = WowSunDirection(InterpTable(kSunBodyPolar, tod), InterpTable(kSunBodyAzimuth, tod));
    if (light.celestialOverride && tod >= 0.25f && tod <= 0.89583331f) {
        const Vector3f& o = light.celestialSphere;
        const f32 w = light.celestialWeight;
        d = {(d.x - o.x) * w + o.x, (d.y - o.y) * w + o.y, (d.z - o.z) * w + o.z};
    }
    return UnitBody(d);
}

f32 WowSunBodySize(f32 tod) {
    return InterpTable(kSunBodySize, tod);
}

f32 WowStepSunVisibility(f32 s, f32 raw, f32 dt) {
    const f32 next = std::fmin(std::fmax((raw - s) * dt * 1.25f, -0.25f), 0.25f) + s;
    return std::fmax(next <= 1.0f ? next : 1.0f, 0.0f);
}

f32 WowSunInScatter(const WowZoneLight& light, f32 visibility) {
    if (light.sunPositional)
        return light.fog.sunFogStrength;
    return visibility * light.fog.sunFogWeight * light.fog.sunFogStrength;
}

WowZoneColors EvaluateWowZoneColors(std::span<const io::wow::LightDataRow> keys, f32 tod) {
    WowZoneColors out;
    const KeyPair p = FindKeys(keys, tod);
    if (!p.from)
        return out;
    const io::wow::LightDataRow* from = p.from;
    const io::wow::LightDataRow* to = p.to;
    const f32 f = p.f;
    out.ambient = LerpColor(from->ambient, to->ambient, f);
    out.horizon = LerpColor(from->horizon, to->horizon, f);
    out.ground = LerpColor(from->ground, to->ground, f);
    out.direct = LerpColor(from->direct, to->direct, f);
    out.sun = LerpColor(from->sun, to->sun, f);
    for (u32 k = 0; k < 4; ++k)
        out.water[k] = LerpColor(from->water[k], to->water[k], f);
    // More than half the rows store no horizon or ground at all.
    if (out.horizon == 0)
        out.horizon = out.ambient;
    if (out.ground == 0)
        out.ground = out.ambient;
    return out;
}

WowZoneFog EvaluateWowZoneFog(std::span<const io::wow::LightDataRow> keys, f32 tod, f32 farClip) {
    WowZoneFog out;
    const KeyPair p = FindKeys(keys, tod);
    if (!p.from)
        return out;
    const io::wow::LightDataRow& a = *p.from;
    const io::wow::LightDataRow& b = *p.to;
    const f32 f = p.f;

    // Colours pick their fallbacks per key, before the lerp.
    const auto pick = [](u32 first, u32 second) { return first != 0 ? first : second; };
    out.skyFog = Unpack(LerpColor(a.skyFog, b.skyFog, f));
    out.endFog = Unpack(LerpColor(pick(a.endFogColor, a.skyFog), pick(b.endFogColor, b.skyFog), f));
    out.sunFog = Unpack(LerpColor(a.sunFogColor, b.sunFogColor, f));
    out.heightFog =
        Unpack(LerpColor(pick(a.fogHeightColor, a.skyFog), pick(b.fogHeightColor, b.skyFog), f));
    out.endHeightFog =
        Unpack(LerpColor(pick(a.endFogHeightColor, pick(a.endFogColor, a.skyFog)),
                         pick(b.endFogHeightColor, pick(b.endFogColor, b.skyFog)), f));

    // Each key: its own density, else one from its end; its height density,
    // else that density when it has no height scaler.
    struct Key {
        f32 scaler, density, heightScaler, heightDensity, height;
    };
    const auto key = [&](const io::wow::LightDataRow& r) {
        Key k;
        k.scaler = Clamp1(r.fogScaler);
        const f32 end = std::max(r.fogEnd, 10.0f);
        k.density = r.fogDensity > 0.0f ? r.fogDensity : DefaultFogDensity(end * k.scaler, end, farClip);
        k.heightScaler = Clamp1(r.fogHeightScaler);
        k.heightDensity = k.heightScaler == 0.0f ? k.density : r.fogHeightDensity;
        k.height = std::max(r.fogHeight, -10000.0f);
        if (k.height > 10000.0f)
            k.height = 0.0f;
        return k;
    };
    const Key ka = key(a);
    const Key kb = key(b);
    out.scaler = Lerp(ka.scaler, kb.scaler, f);
    // An authored density keeps the start from reaching far behind the camera.
    if (a.fogDensity > 0.0f || b.fogDensity > 0.0f)
        out.scaler = std::max(out.scaler, -0.2f);
    out.density = std::max(Lerp(ka.density, kb.density, f), 0.9f);
    out.startOffset = Lerp(a.fogStartOffset, b.fogStartOffset, f);
    out.height = Lerp(ka.height, kb.height, f);
    out.heightScaler = Lerp(ka.heightScaler, kb.heightScaler, f);
    out.heightDensity = Lerp(ka.heightDensity, kb.heightDensity, f);
    out.zScalar = Lerp(a.fogZScalar, b.fogZScalar, f);
    out.mainStart = Lerp(a.mainFogStartDist, b.mainFogStartDist, f);
    out.mainEnd = Lerp(a.mainFogEndDist, b.mainFogEndDist, f);
    out.endColorDistance =
        Lerp(a.endFogColorDistance > 0.0f ? a.endFogColorDistance : farClip,
             b.endFogColorDistance > 0.0f ? b.endFogColorDistance : farClip, f);
    out.endColorDistanceUnset = a.endFogColorDistance == 0.0f && b.endFogColorDistance == 0.0f;
    out.heightCoefficients = Lerp(a.fogHeightCoefficients, b.fogHeightCoefficients, f);
    out.mainCoefficients = Lerp(a.mainFogCoefficients, b.mainFogCoefficients, f);
    out.heightDensityCoefficients =
        Lerp(a.heightDensityFogCoefficients, b.heightDensityFogCoefficients, f);
    out.mix = (IsZero(out.mainCoefficients) && IsZero(out.heightDensityCoefficients)) ? 1.0f : 0.0f;
    // No default or fallback (`DayNight_CalcColors`).
    out.modelFogScale = Lerp(a.field43, b.field43, f);

    // Sun fog: a key without a sun fog colour has no angle. The in-scatter
    // weighs by the share of the keys that have one, at their strength.
    const f32 angleA = a.sunFogColor != 0 ? a.sunFogAngle : 1.0f;
    const f32 angleB = b.sunFogColor != 0 ? b.sunFogAngle : 1.0f;
    if (angleA < 1.0f && angleB < 1.0f) {
        out.sunFogAngle = Lerp(angleA, angleB, f);
        out.sunFogWeight = 1.0f;
        out.sunFogStrength = Lerp(a.sunFogStrength, b.sunFogStrength, f);
    } else if (angleA < 1.0f) {
        out.sunFogAngle = angleA;
        out.sunFogWeight = 1.0f - f;
        out.sunFogStrength = a.sunFogStrength;
    } else if (angleB < 1.0f) {
        out.sunFogAngle = angleB;
        out.sunFogWeight = f;
        out.sunFogStrength = b.sunFogStrength;
    } else {
        out.sunFogAngle = 1.0f;
        out.sunFogWeight = 0.0f;
        out.sunFogStrength = 0.0f;
    }
    return out;
}

WowWorldShadow EvaluateWowWorldShadow(const io::wow::LightTables& tables, u32 paramsId, f32 tod) {
    const std::span<const io::wow::LightWorldShadowKey> keys = tables.WorldShadowKeys(paramsId);
    if (keys.empty())
        return {};
    // FindKeys' walk, over keys the file does not keep in time order.
    const io::wow::LightWorldShadowKey* from = &keys[0];
    const io::wow::LightWorldShadowKey* to = from;
    f32 f = 0.0f;
    if (keys.size() > 1) {
        const i32 t = static_cast<i32>(tod * 2880.0f);
        bool found = false;
        for (usize i = 0; i + 1 < keys.size() && !found; ++i) {
            if (keys[i].time < 0 || keys[i + 1].time < 0)
                return {};
            if (keys[i].time <= t && t < keys[i + 1].time) {
                from = &keys[i];
                to = &keys[i + 1];
                f = static_cast<f32>(t - from->time) / static_cast<f32>(to->time - from->time);
                found = true;
            }
        }
        if (!found) {
            from = &keys.back();
            to = &keys.front();
            const i32 into = (t >= from->time ? t : t + kDayHalfMinutes) - from->time;
            f = static_cast<f32>(into) / static_cast<f32>(to->time - from->time + kDayHalfMinutes);
        }
    }
    const io::wow::WorldShadowRow* a = tables.FindWorldShadow(from->worldShadowId);
    const io::wow::WorldShadowRow* b = tables.FindWorldShadow(to->worldShadowId);
    if (!a || !b)
        return {};
    WowWorldShadow out;
    out.key = paramsId;
    out.textureFileId = a->textureFileId;
    out.intensity = Lerp(a->intensity, b->intensity, f);
    out.scale = Lerp(static_cast<f32>(a->scale), static_cast<f32>(b->scale), f);
    out.speed = {Lerp(a->speed.x, b->speed.x, f), Lerp(a->speed.y, b->speed.y, f)};
    return out;
}

f32 WowFogStrength(const WowZoneFog& fog, std::optional<f32> afraScale) {
    return afraScale ? fog.modelFogScale * *afraScale : 1.0f;
}

WowFogRecord MakeWowFogRecord(const WowZoneLight& light, f32 farClip) {
    WowFogRecord r;
    const auto v4 = [](const Vector3f& v, f32 w) { return Vector4f{v.x, v.y, v.z, w}; };
    if (!light.hasFog) {
        // `sub_1419C9350`'s null record: no density, and an end past any view.
        r.reg[0] = {0.0f, 1.0e7f, 0.0f, 0.0f};
        r.reg[1] = {0.0f, 1.0e10f, 1.0e-10f, 1.0f};
        r.reg[2] = {0.0f, 0.0f, 1.0f, -10000.0f};
        r.reg[5] = {1.0f, 0.0f, 0.0f, 0.0f};
        r.reg[6] = {0.0f, 0.0f, 0.0f, 1.0e7f};
        r.reg[7] = {0.0f, 0.0f, 1.0f, 1.0f};
        for (u32 i = 8; i < 12; ++i)
            r.reg[i] = {0.0f, 0.0f, 1.0f, 0.0f};
        r.reg[12] = {1.0e7f, 0.0f, 1.0f, 1.0f};
        return r;
    }
    const WowZoneFog& f = light.fog;
    // The far clip at rest: the smoothed end, min(max(end, 277.5), far), has
    // caught up with it.
    const f32 far = std::min(farClip, 1300.0f);
    const f32 end = f.rangeSet ? f.end : far;
    const f32 start = f.rangeSet ? f.start : f.scaler * std::min(far, 3000.0f);
    // `DayNight_BuildFogInfos`: the record's densities per yard.
    const f32 k = f.densityPerYard;
    // `DayNight_BuildFogInfos` floors the density at 0.5, then doubles the
    // underwater record's.
    r.reg[0] = {start, end, std::max(f.density, 0.5f) * light.fogDensityScale * k, 0.0f};
    r.reg[1] = {0.0f, end, end != start ? 1.0f / (end - start) : 1.0e10f, 1.0f};
    r.reg[2] = {0.0f, 0.0f, 1.0f, light.gameZ - f.height};
    r.reg[3] = v4(f.skyFog, f.heightScaler);
    r.reg[4] = {f.heightDensity * k, f.endFog.x, f.endFog.y, f.endFog.z};
    r.reg[5] = {f.sunFogAngle, f.sunFog.x, f.sunFog.y, f.sunFog.z};
    r.reg[6] = v4(f.heightFog, f.endColorDistance);
    r.reg[7] = {f.sunInScatter.value_or(light.sunInScatter), 0.0f, 1.0f, 1.0f};
    // Toward the sun: the direction it travels, reversed and made unit.
    const Vector3f s = light.sunDirection;
    const f32 len = std::sqrt(s.x * s.x + s.y * s.y + s.z * s.z);
    const f32 inv = len > 0.0f ? -1.0f / len : 0.0f;
    r.reg[8] = {s.x * inv, s.y * inv, s.z * inv, f.zScalar};
    const Vector4f& h = f.heightCoefficients;
    const bool noHeightCurve = h.x * h.x + h.y * h.y + h.z * h.z + h.w * h.w <= 1.1920929e-7f;
    r.reg[9] = noHeightCurve ? Vector4f{0.0f, 0.0f, 1.0f, 0.0f} : h;
    r.reg[10] = f.mainCoefficients;
    r.reg[11] = f.heightDensityCoefficients;
    r.reg[12] = {std::max(f.mainStart + 0.001f, f.mainEnd), std::max(f.mainStart, 0.0f), f.mix, 1.0f};
    r.reg[13] = v4(f.endHeightFog, f.startOffset);
    return r;
}

WowFogRecords MakeWowFogRecords(const WowZoneLight& light, f32 farClip) {
    WowFogRecords out;
    if (!light.hasFog || light.fogLayerCount == 0) {
        out.rec[0] = MakeWowFogRecord(light, farClip);
        return out;
    }
    out.count = std::min(light.fogLayerCount, kWowFogLayers);
    WowZoneLight layer = light;
    for (u32 i = 0; i < out.count; ++i) {
        layer.fog = light.fogLayers[i].fog;
        out.rec[i] = MakeWowFogRecord(layer, farClip);
        out.rec[i].reg[12].w = light.fogLayers[i].weight;
    }
    return out;
}

WowFogRecord MakeWowInteriorFogRecord(const WowZoneLight& light, f32 farClip) {
    WowZoneLight interior = light;
    interior.fog = light.interiorFog;
    return MakeWowFogRecord(interior, farClip);
}

namespace {

u8 ToByte(f32 c) {
    return static_cast<u8>(std::lround(c * 255.0f));
}

// `DayNight_BlendWmoFogInfo`'s colour: per byte `z + (u32(w8·(w − z)) >> 8)`,
// the WMO's outright at 255.
Vector3f FogByteBlend(const Vector3f& z, const Vector3f& w, i32 w8) {
    if (w8 == 0)
        return z;
    if (w8 == 255)
        return w;
    const auto ch = [&](f32 a, f32 b) {
        const i32 za = ToByte(a), wb = ToByte(b);
        const u8 o = static_cast<u8>(za + (static_cast<u32>(w8 * (wb - za)) >> 8));
        return static_cast<f32>(o) * 0.0039215689f;
    };
    return {ch(z.x, w.x), ch(z.y, w.y), ch(z.z, w.z)};
}

// `DayNight_CalcColors` makes an unauthored height curve (0, 0, 1, 0) before
// anything blends it.
Vector4f FogHeightCurve(const Vector4f& h) {
    return h.x * h.x + h.y * h.y + h.z * h.z + h.w * h.w <= 1.1920929e-7f ? Vector4f{0.0f, 0.0f, 1.0f, 0.0f}
                                                                        : h;
}

// `DayNight_FogInfoFromWmoFog` 0x1434813C0; the fields it never writes are
// @p carry's.
WowZoneFog WmoFogInfo(f32 fogEnd, f32 startScalar, u32 color, f32 far, bool keepsUnderwaterDensity,
                      const WowZoneState::WmoFogCarry& carry) {
    WowZoneFog w;
    const Vector3f c = Unpack(color);
    w.skyFog = w.endFog = w.sunFog = w.heightFog = w.endHeightFog = c;
    f32 e = std::min(fogEnd, far);
    const f32 s = e * startScalar;
    w.rangeSet = true;
    w.start = s;
    w.end = e;
    w.density = w.heightDensity = 1.0f;
    if (e < 30.0f) {
        w.end = 30.0f;
        e = 30.0f;
    }
    if (!keepsUnderwaterDensity) {
        const f32 band = e - s;
        const f32 span = std::min(far, 700.0f) - 200.0f;
        const f32 d = (band > span || span <= 0.0f) ? 1.5f : (1.0f - band / span) * 5.5f + 1.5f;
        w.density = w.heightDensity = d;
        w.end = far;
        if (s < 0.0f)
            w.start = 0.0f;
    }
    w.height = -10000.0f;
    w.heightScaler = 1.0f;
    w.zScalar = 0.0f;
    w.startOffset = 0.0f;
    w.mix = 1.0f;
    w.endColorDistance = 10000.0f;
    w.sunFogAngle = carry.sunFogAngle;
    w.sunInScatter = carry.sunInScatter;
    w.heightCoefficients = carry.heightCoefficients;
    return w;
}

// `DayNight_BlendWmoFogInfo` 0x14347C4F0: @p z toward @p w by @p t. The
// end-height colour is not written, so it stays @p endHeightFog.
WowZoneFog BlendWmoFogInfo(const WowZoneFog& z, const WowZoneFog& w, f32 t, bool underwater,
                           const Vector3f& endHeightFog) {
    WowZoneFog o = z;
    const i32 w8 = static_cast<u8>(std::lrint(t * 255.0f)); // cvtss2si: to nearest
    o.skyFog = FogByteBlend(z.skyFog, w.skyFog, w8);
    o.endFog = FogByteBlend(z.endFog, w.endFog, w8);
    o.sunFog = FogByteBlend(z.sunFog, w.sunFog, w8);
    o.heightFog = FogByteBlend(z.heightFog, w.heightFog, w8);
    o.endHeightFog = endHeightFog;
    const f32 u = 1.0f - t;
    o.start = u * z.start + t * w.start;
    o.end = u * z.end + t * w.end;
    o.density = u * z.density + t * w.density;
    if (w.height >= -9999.0f || underwater) {
        const f32 t3 = t * t * t;
        o.height = (1.0f - t3) * z.height + t3 * w.height;
        o.heightScaler = u * z.heightScaler + t * w.heightScaler;
        o.heightDensity = u * z.heightDensity + t * w.heightDensity;
        o.zScalar = u * z.zScalar + t * w.zScalar;
        const Vector4f& a = z.heightCoefficients;
        const Vector4f& b = w.heightCoefficients;
        o.heightCoefficients = {a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t,
                                a.w + (b.w - a.w) * t};
    } else {
        // The outdoor WMO info's height is −10000: the zone keeps its plane,
        // and its height density goes toward the WMO's density.
        o.heightDensity = u * z.heightDensity + t * w.density;
        o.zScalar = u * z.zScalar;
    }
    o.sunFogAngle = u * z.sunFogAngle + t * w.sunFogAngle;
    o.endColorDistance = u * z.endColorDistance + t * w.endColorDistance;
    o.sunInScatter = u * z.sunInScatter.value_or(0.0f) + t * w.sunInScatter.value_or(0.0f);
    o.mix = u * z.mix + t;
    return o;
}

} // namespace

void MergeWmoFog(WowZoneLight& light, const WowWmoFogView& view, f32 farClip, bool underwater,
                 u32 liquidTypeId, const io::wow::LiquidTypeRow* liquid, bool keepsUnderwaterDensity,
                 i32 mapId, WowZoneState& state) {
    WowZoneState::WmoFogCarry& carry = state.wmoFog[underwater ? 1 : 0];
    const f32 far = std::min(farClip, 1300.0f); // DN+68

    // The zone's info: its range made explicit, as `DayNight_FogInfoFromLight` builds it.
    WowZoneFog zone = light.fog;
    if (!zone.rangeSet) {
        zone.rangeSet = true;
        zone.start = light.fog.scaler * std::min(far, 3000.0f);
        zone.end = far;
    }
    if (!zone.sunInScatter)
        zone.sunInScatter = light.sunInScatter;
    zone.heightCoefficients = FogHeightCurve(zone.heightCoefficients);
    WowZoneFog wmo = zone;

    if (view.valid) {
        // A liquid the camera is in can veto the WMO fog (its LiquidType
        // flags against the fog's), and a liquid id without a row always does.
        bool ok = false;
        if (liquidTypeId != 0 && liquid) {
            ok = true;
            if (liquid->flags & 0x20u)
                ok = (view.flags & 0x100u) != 0;
            if ((liquid->flags & 0x100u) && !(view.flags & 0x10u))
                ok = false;
        }
        if (liquidTypeId != 0 && !ok) {
            wmo = zone;
            carry.sunFogAngle = zone.sunFogAngle;
            carry.sunInScatter = *zone.sunInScatter;
            carry.heightCoefficients = zone.heightCoefficients;
        } else {
            const bool uw = underwater && ok;
            wmo = WmoFogInfo(uw ? view.underwaterEnd : view.end,
                             uw ? view.underwaterStartScalar : view.startScalar,
                             uw ? view.underwaterColor : view.color, far, keepsUnderwaterDensity, carry);
            // Map 1651's own outdoor density.
            if (!underwater && mapId == 1651 && wmo.density == 1.5f) {
                const f32 e = std::min(view.end, 5554.0f);
                if (e > 500.0f)
                    wmo.density = 1.5f - (e - 500.0f) * 0.0002967359f;
            }
            // LiquidType 0x40: the underwater zone record takes the WMO's
            // range, density and sky colour, interior or not.
            if (underwater && ok && (liquid->flags & 0x40u)) {
                zone.start = wmo.start;
                zone.end = wmo.end;
                zone.density = wmo.density;
                zone.skyFog = wmo.skyFog;
                zone.startOffset = 0.0f;
                light.fog.rangeSet = true;
                light.fog.start = zone.start;
                light.fog.end = zone.end;
                light.fog.density = zone.density;
                light.fog.skyFog = zone.skyFog;
                light.fog.startOffset = 0.0f;
            }
        }
    }

    // t: the WMO's share, 0 at the portal and 1 from 25 yd in.
    const f32 x = (view.valid ? view.portalDistance : 0.0f) * 0.039999999f;
    const f32 t = x >= 0.0f ? std::min(x, 1.0f) : 0.0f;
    light.wmoFogWeight = t;

    if (view.valid && view.inInterior) {
        const Vector3f kept = carry.endHeightFog.value_or(zone.endHeightFog);
        const WowZoneFog o = BlendWmoFogInfo(zone, wmo, t, underwater, kept);
        light.interiorFog = o;
        // The copy-back: the zone record takes the distances, not the colours.
        WowZoneFog& f = light.fog;
        f.rangeSet = true;
        f.start = o.start;
        f.end = o.end;
        f.density = o.density;
        if (!underwater) {
            f.height = o.height;
            f.heightScaler = o.heightScaler;
            f.heightDensity = o.heightDensity;
            f.zScalar = o.zScalar;
            f.heightCoefficients = o.heightCoefficients;
            f.mix = o.mix;
        } else {
            f.startOffset = o.startOffset;
        }
    } else {
        light.interiorFog = zone;
        carry.endHeightFog = zone.endHeightFog;
    }
    light.interiorFog.densityPerYard = view.inInterior ? (t + 1.0f) * 0.0005f : 0.001f;
}

WowZoneLight WowZoneLightWithoutData(f32 tod) {
    WowZoneLight out;
    out.ambient = out.horizon = out.ground = {1.0f, 1.0f, 1.0f};
    // `DayNight_SetColors`' defaults.
    out.waterColor.fill(Unpack(0x404040u));
    const f32 t = WowQuantizeTimeOfDay(tod);
    out.sunDirection = WowSunDirection(WowSunPolar(t), WowSunAzimuth(t));
    return out;
}

void ApplyWowSsaoSettings(const io::wow::SsaoSettingsRow* row, WowZoneLight& light) {
    if (!row)
        return;
    light.hasSsao = true;
    light.ssaoRadius = row->radius;
    light.ssaoShadowMult = row->shadowMult;
    light.ssaoShadowPower = row->shadowPower;
    light.ssaoShadowClamp = row->shadowClamp;
    light.ssaoK = row->k >= 0.0f && row->k <= 1.0f ? row->k : 0.0f;
}

u8 WowBlendByte(u8 acc, u8 layer, f32 w) {
    const f32 a = static_cast<f32>(acc);
    return static_cast<u8>(static_cast<i32>(a + (static_cast<f32>(layer) - a) * w));
}

void WowBlendSunFog(WowZoneFog& acc, const WowZoneFog& layer, f32 w) {
    if (acc.sunFogWeight == 0.0f)
        acc.sunFogAngle = layer.sunFogAngle;
    else if (layer.sunFogWeight > 0.0f)
        acc.sunFogAngle = Lerp(acc.sunFogAngle, layer.sunFogAngle, w);
    acc.sunFogWeight = Lerp(acc.sunFogWeight, layer.sunFogWeight, w);
    acc.sunFogStrength = Lerp(acc.sunFogStrength, layer.sunFogStrength, w);
}

u32 WowBlendSunFogColor(u32 acc, u32 layer, f32 w) {
    if (acc == 0)
        return layer;
    if (layer == 0)
        return acc;
    u32 out = 0;
    for (u32 shift : {16u, 8u, 0u})
        out |= static_cast<u32>(WowBlendByte(static_cast<u8>(acc >> shift), static_cast<u8>(layer >> shift), w))
               << shift;
    return out;
}

void WowBlendWorldShadow(std::array<WowWorldShadow, kWowWorldShadows>& acc, const WowWorldShadow& layer, f32 w) {
    if (layer.key == 0)
        return;
    for (WowWorldShadow& slot : acc) {
        if (slot.key == layer.key) {
            slot.intensity = w * layer.intensity + slot.intensity;
            return;
        }
        if (slot.key == 0) {
            slot = layer;
            slot.intensity = w * layer.intensity;
            return;
        }
    }
}

u8 WowWeatherBlendByte(u8 acc, u8 layer, f32 w) {
    const f32 c = w >= 0.0f ? std::min(w, 1.0f) : 0.0f;
    const i32 w8 = static_cast<u8>(static_cast<i32>(c * 255.0f));
    if (w8 == 0)
        return acc;
    if (w8 == 255)
        return layer;
    const u16 step = static_cast<u16>(w8 * (static_cast<i32>(layer) - static_cast<i32>(acc)));
    return static_cast<u8>(acc + (step >> 8));
}

Vector4f WowUnderwaterDarkeningTarget(const io::wow::LiquidTypeRow* liquid, f32 noDarken, f32 depth) {
    // Without a row the target is 0 throughout, which leaves both factors at 1.
    if (!liquid || liquid->maxDarkenDepth <= 0.0000099999997f)
        return {0.0f, 0.0f, 0.0f, 0.0f};
    const f32 deepest = -liquid->maxDarkenDepth;
    f32 v = (noDarken - 1.0f) * depth;
    const f32 below = v <= 0.0f ? v : 0.0f;
    if (below <= deepest)
        v = deepest;
    else if (v > 0.0f)
        v = 0.0f;
    return {1.0f - v / deepest, liquid->fogDarken, liquid->ambientDarken, liquid->directDarken};
}

WowUnderwaterDarkening WowUnderwaterDarkeningOf(const Vector4f& darkening) {
    const auto factor = [&darkening](f32 intensity) {
        const f32 f = (darkening.x - 1.0f) * intensity + 1.0f;
        return f >= 0.0f ? std::min(f, 1.0f) : 0.0f;
    };
    return {factor(darkening.z), factor(darkening.w)};
}

WowUnderwaterDarkening WowUnderwaterDarkeningFor(const io::wow::LiquidTypeRow* liquid, f32 noDarken, f32 depth) {
    return WowUnderwaterDarkeningOf(WowUnderwaterDarkeningTarget(liquid, noDarken, depth));
}

void WowSpringStep(Vector4f& value, Vector4f& velocity, const Vector4f& target, f32 omega, f32 dt, f32 epsilon) {
    const f32 d[4] = {value.x - target.x, value.y - target.y, value.z - target.z, value.w - target.w};
    // `sub_1436892F0`: the lane farthest off, the first on a tie.
    u32 farthest = 0;
    for (u32 i = 1; i < 4; ++i)
        if (std::fabs(d[i]) > std::fabs(d[farthest]))
            farthest = i;
    if (std::fabs(d[farthest]) > std::max(epsilon, 0.0000099999997f)) {
        const f32 x = omega * dt;
        const f32 k = 1.0f / (x * x * 0.235f * x + 1.0f + (x * x * 0.47999999f + x));
        f32* v[4] = {&velocity.x, &velocity.y, &velocity.z, &velocity.w};
        const f32 t[4] = {target.x, target.y, target.z, target.w};
        f32 next[4];
        for (u32 i = 0; i < 4; ++i) {
            const f32 step = (d[i] * omega + *v[i]) * dt;
            next[i] = (d[i] + step) * k + t[i];
            *v[i] = (*v[i] - step * omega) * k;
        }
        // Kept unless it has passed the target.
        if ((next[3] - t[3]) * d[3] + (next[2] - t[2]) * d[2] + ((next[1] - t[1]) * d[1] + (next[0] - t[0]) * d[0]) >
            0.0f) {
            value = {next[0], next[1], next[2], next[3]};
            return;
        }
    }
    value = target;
    velocity = {0.0f, 0.0f, 0.0f, 0.0f};
}

std::optional<f32> WowCharacterAmbientTarget(const io::wow::LightTables& tables, u32 areaId) {
    const io::wow::AreaRow* area = tables.FindArea(areaId);
    if (!area)
        return std::nullopt;
    if ((area->flags & 0x2000) == 0 && area->parentAreaId != 0) {
        area = tables.FindArea(area->parentAreaId);
        if (!area)
            return std::nullopt;
    }
    return area->ambientMultiplier + area->ambientMultiplier + 1.0f;
}

f32 WowChaseCharacterAmbient(f32 current, f32 target, f32 dt) {
    const f32 delta = target - current;
    return std::fabs(delta) > 0.0099999998f && dt < 1.0f ? delta * dt + current : target;
}

Vector3f WowCharacterAmbient(const Vector3f& color, f32 multiplier) {
    Vector3f c = {color.x * multiplier, color.y * multiplier, color.z * multiplier};
    // `sub_14367A040`: the largest channel, ties as the client breaks them.
    const f32 a[3] = {std::fabs(c.x), std::fabs(c.y), std::fabs(c.z)};
    const f32 ch[3] = {c.x, c.y, c.z};
    const u32 hi = a[0] <= a[1] ? (a[1] <= a[2] ? 2u : 1u) : (a[0] <= a[2] ? 2u : 0u);
    if (ch[hi] > 1.0f) {
        const f32 inv = 1.0f / ch[hi];
        c = {std::min(c.x * inv, 1.0f), std::min(c.y * inv, 1.0f), std::min(c.z * inv, 1.0f)};
    }
    return c;
}

u32 WowDarkenColor(u32 rgb, f32 factor) {
    constexpr f32 k = 0.0039215689f;
    const f32 c[3] = {static_cast<f32>((rgb >> 16) & 0xFFu) * k, static_cast<f32>((rgb >> 8) & 0xFFu) * k,
                      static_cast<f32>(rgb & 0xFFu) * k};
    // `Color_RGBToHSV`: the largest and smallest channels, ties as the client
    // breaks them.
    const u32 hi = c[0] <= c[1] ? (c[1] <= c[2] ? 2u : 1u) : (c[0] <= c[2] ? 2u : 0u);
    const u32 lo = c[0] >= c[1] ? (c[1] > c[2] ? 2u : 1u) : (c[0] >= c[2] ? 2u : 0u);
    f32 h = -1.0f;
    f32 s = 0.0f;
    f32 v = c[hi];
    if (v != 0.0f) {
        s = (c[hi] - c[lo]) / c[hi];
        if (s != 0.0f) {
            const f32 delta = c[hi] - c[lo];
            h = hi == 0 ? (c[1] - c[2]) / delta : hi == 1 ? (c[2] - c[0]) / delta + 2.0f : (c[0] - c[1]) / delta + 4.0f;
            h *= 60.0f;
            if (h < 0.0f)
                h += 360.0f;
        }
    }
    v *= factor;
    // `Color_HSVToRGB`.
    f32 out[3] = {0.0f, 0.0f, 0.0f};
    if (h < 0.0f || h > 360.0f || v < 0.0f || v > 1.0f) {
        if (h == -1.0f && s == 0.0f)
            out[0] = out[1] = out[2] = v;
    } else if (s < 0.0f || s > 1.0f) {
    } else if (s == 0.0f) {
        out[0] = out[1] = out[2] = v;
    } else {
        const f32 sixth = h * 0.016666668f;
        const i32 sector = std::min(static_cast<i32>(sixth), 5);
        const f32 f = sixth - static_cast<f32>(sector);
        const f32 p = (1.0f - s) * v;
        const f32 q = (1.0f - f * s) * v;
        const f32 t = (1.0f - (1.0f - f) * s) * v;
        const f32 rows[6][3] = {{v, t, p}, {q, v, p}, {p, v, t}, {p, q, v}, {t, p, v}, {v, p, q}};
        for (u32 i = 0; i < 3; ++i)
            out[i] = rows[sector][i];
    }
    // `sub_143688E10` packs truncated.
    const auto byte = [](f32 x) { return static_cast<u32>(static_cast<u8>(static_cast<i32>(x * 255.0f))); };
    return byte(out[0]) << 16 | byte(out[1]) << 8 | byte(out[2]);
}

namespace {

// `sub_14368B3C0`: the squared distance from @p p to the edge from @p a, the
// ring's current point, back to @p b, the one before it.
f32 EdgeDistanceSq(const Vector2f& a, const Vector2f& b, const Vector2f& p) {
    const f32 ex = b.x - a.x;
    const f32 ey = b.y - a.y;
    const f32 px = p.x - a.x;
    const f32 py = p.y - a.y;
    const f32 len2 = ey * ey + ex * ex;
    if (std::fabs(len2) < 2.3841858e-7f) {
        const f32 dy = a.y - p.y;
        const f32 dx = a.x - p.x;
        return dy * dy + dx * dx;
    }
    const f32 u = (ey * py + ex * px) / len2;
    if (u < 0.0f)
        return py * py + px * px;
    const f32 dy = u <= 1.0f ? p.y - (u * ey + a.y) : p.y - b.y;
    const f32 dx = u <= 1.0f ? p.x - (u * ex + a.x) : p.x - b.x;
    return dy * dy + dx * dx;
}

} // namespace

f32 WowZoneLightPolygonDistance(std::span<const Vector2f> ring, const Vector2f& p) {
    if (ring.empty())
        return std::numeric_limits<f32>::max();
    f32 nearest = std::numeric_limits<f32>::max();
    bool inside = false;
    for (usize i = 0, j = ring.size() - 1; i < ring.size(); j = i++) {
        const Vector2f& a = ring[i];
        const Vector2f& b = ring[j];
        // Even-odd: a crossing of the ray toward -x.
        if ((a.y >= p.y) != (b.y >= p.y) && (p.y - a.y) / (b.y - a.y) * (b.x - a.x) + a.x < p.x)
            inside = !inside;
        nearest = std::min(EdgeDistanceSq(a, b, p), nearest);
    }
    nearest = std::sqrt(nearest);
    return inside ? -nearest : nearest;
}

std::optional<f32> WowZoneLightMargin(const io::wow::ZoneLightRow& zone, const Vector3f& position) {
    if (zone.points.empty())
        return std::nullopt;
    // The candidate box: the ring's bounds and the height band, 50 yd wider.
    const bool noBand = zone.zMin == 0.0f && zone.zMax == 0.0f;
    Vector2f lo = zone.points.front();
    Vector2f hi = lo;
    for (const Vector2f& q : zone.points) {
        lo = {std::min(lo.x, q.x), std::min(lo.y, q.y)};
        hi = {std::max(hi.x, q.x), std::max(hi.y, q.y)};
    }
    if (!noBand && (position.x < lo.x - 50.0f || position.x > hi.x + 50.0f || position.y < lo.y - 50.0f ||
                    position.y > hi.y + 50.0f || position.z < zone.zMin - 50.0f ||
                    position.z > zone.zMax + 50.0f))
        return std::nullopt;
    const f32 edge = WowZoneLightPolygonDistance(zone.points, {position.x, position.y}) - 50.0f;
    const f32 above = zone.zMax - position.z;
    const f32 below = position.z - zone.zMin;
    f32 height = std::min(std::fabs(below), std::fabs(above));
    if (above > 0.0f && below > 0.0f)
        height = -height;
    height -= 50.0f;
    if (!(edge < 0.0f && height < 0.0f))
        return std::nullopt;
    return std::min(std::fabs(edge), std::fabs(height));
}

f32 WowZoneLightWeight(f32 margin) {
    const f32 over = (100.0f - margin) * 0.0099999998f;
    return std::min(over > 0.0f ? std::max(1.0f - over, 0.0f) : 1.0f, 1.0f);
}

f32 WowZoneLightWeight(const io::wow::ZoneLightRow& zone, const Vector3f& position) {
    const std::optional<f32> margin = WowZoneLightMargin(zone, position);
    return margin ? WowZoneLightWeight(*margin) : 0.0f;
}

f32 WowAreaLightWeight(f32 d, f32 start, f32 end) {
    if (d <= start)
        return 1.0f;
    return std::max(1.0f - (d - start) / (end - start), 0.0f);
}

void WowFogShares(std::span<f32> weights) {
    for (usize i = 0; i < weights.size(); ++i) {
        f32 share = weights[i];
        for (usize j = i + 1; j < weights.size(); ++j)
            share *= 1.0f - weights[j];
        weights[i] = share;
    }
}

namespace {

// One `Light` row's contribution as the blend sees it
// (`DayNight_CalcLightWithWeather`): its colours as bytes, its fog floats, its
// sun and its SSAO row.
struct Layer {
    bool valid = false;
    WowZoneColors colors;
    u32 fogColors[5] = {}; ///< sky, end, sun, height, end height
    WowZoneFog fog;
    f32 polar = 0.0f;   ///< the table's angles, or the params' override
    f32 azimuth = 0.0f;
    bool positional = false;
    Vector3f sunPosition = {0.0f, 0.0f, 0.0f};
    f32 sunAttenuationStart = 0.0f;
    f32 sunAttenuationEnd = 0.0f;
    bool hasSsao = false;
    io::wow::SsaoSettingsRow ssao; ///< zero without a row, which the blend lerps toward
    f32 noDarken = 0.0f;           ///< CurrentLight+136: `LightParams` Flags 0x1, which water leaves undarkened
    std::array<f32, 4> waterAlpha{}; ///< `LightParams` 6-9
    std::array<WowWorldShadow, kWowWorldShadows> worldShadows{}; ///< a light's own in slot 0
    bool sunVisible = true; ///< CurrentLight+228 bit 0
    // The sky bodies' override (`LightParams` Flags 0x20): CurrentLight+228 bit
    // 3, +192 and the weight the computed direction keeps, +236.
    bool celestialOverride = false;
    Vector3f celestialSphere = {0.0f, 0.0f, 0.0f};
    f32 celestialWeight = 1.0f;
};

u32 Pack(const Vector3f& v) {
    const auto byte = [](f32 c) { return static_cast<u32>(std::lround(c / 0.0039215689f)) & 0xFFu; };
    return byte(v.x) << 16 | byte(v.y) << 8 | byte(v.z);
}

// `DayNight_CalcColors` for one params id at @p t.
Layer EvaluateParams(const io::wow::LightTables& tables, u32 paramsId, f32 t) {
    Layer l;
    const std::span<const io::wow::LightDataRow> keys = tables.Keys(paramsId);
    if (paramsId == 0 || keys.empty())
        return l;
    l.valid = true;
    l.worldShadows[0] = EvaluateWowWorldShadow(tables, paramsId, t);
    l.colors = EvaluateWowZoneColors(keys, t);
    l.fog = EvaluateWowZoneFog(keys, t, kWowFarClip);
    const Vector3f* fogColors[5] = {&l.fog.skyFog, &l.fog.endFog, &l.fog.sunFog, &l.fog.heightFog,
                                    &l.fog.endHeightFog};
    for (u32 i = 0; i < 5; ++i)
        l.fogColors[i] = Pack(*fogColors[i]);
    l.polar = WowSunPolar(t);
    l.azimuth = WowSunAzimuth(t);
    if (const io::wow::LightParamsRow* p = tables.FindParams(paramsId)) {
        constexpr f32 kDegToRad = 0.017453292f;
        if (p->flags & 0x200) {
            l.polar = p->sunPolarDeg * kDegToRad + 1e-5f;
            l.azimuth = p->sunAzimuthDeg * kDegToRad + 1e-5f;
        }
        if (p->flags & 0x1)
            l.noDarken = 1.0f;
        l.waterAlpha = p->waterAlpha;
        // No sun: nothing measures it, and the in-scatter's angle is past reach.
        if (p->flags & 0x4) {
            l.sunVisible = false;
            l.fog.sunFogAngle = 1.1f;
        }
        // The sky bodies' direction, unless it is too short to have one; the
        // weight follows the flag alone.
        const Vector3f& o = p->overrideCelestialSphere;
        l.celestialSphere = o;
        l.celestialWeight = (p->flags & 0x20) ? 0.0f : 1.0f;
        l.celestialOverride = (p->flags & 0x20) && o.y * o.y + o.x * o.x + o.z * o.z >= 0.001f;
        if (p->flags & 0x100) {
            l.positional = true;
            l.sunPosition = p->overrideSunPosition;
            l.sunAttenuationStart = p->sunAttenuationStart;
            l.sunAttenuationEnd = p->sunAttenuationEnd;
        }
        if (const io::wow::SsaoSettingsRow* s = p->ssaoSettingsId != 0 ? tables.FindSsao(p->ssaoSettingsId)
                                                                         : nullptr) {
            l.hasSsao = true;
            l.ssao = *s;
        }
    }
    return l;
}

// The CurrentLight and CurrentFog a group of zones blends into
// (`sub_14346A810` and the template at 0x143FA7C00): black, no fog, and the
// EndFogColorDistance unset.
Layer TemplateLayer() {
    Layer l;
    WowZoneFog& f = l.fog;
    f.scaler = 0.0f;
    f.density = 0.0f;
    f.startOffset = 0.0f;
    f.height = -10000.0f;
    f.heightScaler = 0.0f;
    f.heightDensity = 1.0f;
    f.zScalar = 0.0f;
    f.mainStart = 0.0f;
    f.mainEnd = 0.001f;
    f.endColorDistance = 0.0f;
    f.endColorDistanceUnset = true;
    f.mix = 1.0f;
    f.heightCoefficients = {0.0f, 0.0f, 1.0f, 0.0f};
    f.mainCoefficients = {0.0f, 0.0f, 0.0f, 0.0f};
    f.heightDensityCoefficients = {0.0f, 0.0f, 1.0f, 0.0f};
    f.sunFogAngle = 1.0f;
    f.modelFogScale = 1.0f;
    l.sunVisible = false;
    l.celestialWeight = 0.0f;
    return l;
}

u32 BlendColor(u32 acc, u32 layer, f32 w) {
    u32 out = 0;
    for (u32 shift : {16u, 8u, 0u})
        out |= static_cast<u32>(WowBlendByte(static_cast<u8>(acc >> shift), static_cast<u8>(layer >> shift), w))
               << shift;
    return out;
}

// `DayNight_BlendSunOverrides` 0x143470800: above a weight of 0.05 the layer's
// sun bits are taken, the sun's angles move toward the layer's, and so does a
// positional sun, which a light without one takes outright.
void BlendSun(Layer& acc, const Layer& l, f32 w) {
    if (w <= 0.05f)
        return;
    acc.sunVisible = l.sunVisible;
    acc.celestialOverride = l.celestialOverride;
    acc.celestialSphere = l.celestialSphere;
    acc.celestialWeight = w * l.celestialWeight + (1.0f - w) * acc.celestialWeight;
    acc.polar = Lerp(acc.polar, l.polar, w);
    acc.azimuth = Lerp(acc.azimuth, l.azimuth, w);
    if (!l.positional)
        return;
    if (acc.positional) {
        acc.sunPosition = {Lerp(acc.sunPosition.x, l.sunPosition.x, w), Lerp(acc.sunPosition.y, l.sunPosition.y, w),
                           Lerp(acc.sunPosition.z, l.sunPosition.z, w)};
        acc.sunAttenuationStart = w * l.sunAttenuationStart + (1.0f - w) * acc.sunAttenuationStart;
        acc.sunAttenuationEnd = w * l.sunAttenuationEnd + (1.0f - w) * acc.sunAttenuationEnd;
    } else {
        acc.sunPosition = l.sunPosition;
        acc.sunAttenuationStart = l.sunAttenuationStart;
        acc.sunAttenuationEnd = l.sunAttenuationEnd;
    }
    acc.positional = true;
}

// `DayNight_BlendOutputs` 0x143470B80 and the CurrentFog's `sub_143471B90`:
// colours per byte, the fog's floats by the same lerp; the SSAO row's floats
// lerp and its presence ORs. Of the clouds, only the layer's slot 0 blends.
void BlendLayer(Layer& acc, const Layer& l, f32 w) {
    WowBlendWorldShadow(acc.worldShadows, l.worldShadows[0], w);
    acc.colors.ambient = BlendColor(acc.colors.ambient, l.colors.ambient, w);
    acc.colors.horizon = BlendColor(acc.colors.horizon, l.colors.horizon, w);
    acc.colors.ground = BlendColor(acc.colors.ground, l.colors.ground, w);
    acc.colors.direct = BlendColor(acc.colors.direct, l.colors.direct, w);
    acc.colors.sun = BlendColor(acc.colors.sun, l.colors.sun, w);
    for (u32 k = 0; k < 4; ++k) {
        acc.colors.water[k] = BlendColor(acc.colors.water[k], l.colors.water[k], w);
        acc.waterAlpha[k] = Lerp(acc.waterAlpha[k], l.waterAlpha[k], w);
    }
    for (u32 i = 0; i < 5; ++i)
        acc.fogColors[i] =
            i == 2 ? WowBlendSunFogColor(acc.fogColors[i], l.fogColors[i], w) : BlendColor(acc.fogColors[i], l.fogColors[i], w);
    WowZoneFog& a = acc.fog;
    const WowZoneFog& b = l.fog;
    for (auto m : {&WowZoneFog::scaler, &WowZoneFog::density, &WowZoneFog::startOffset, &WowZoneFog::height,
                   &WowZoneFog::heightScaler, &WowZoneFog::heightDensity, &WowZoneFog::zScalar,
                   &WowZoneFog::mainStart, &WowZoneFog::mainEnd, &WowZoneFog::mix, &WowZoneFog::modelFogScale})
        a.*m = Lerp(a.*m, b.*m, w);
    WowBlendSunFog(a, b, w);
    a.heightCoefficients = Lerp(a.heightCoefficients, b.heightCoefficients, w);
    a.mainCoefficients = Lerp(a.mainCoefficients, b.mainCoefficients, w);
    a.heightDensityCoefficients = Lerp(a.heightDensityCoefficients, b.heightDensityCoefficients, w);
    if (!b.endColorDistanceUnset) {
        a.endColorDistance = a.endColorDistanceUnset ? b.endColorDistance
                                                     : Lerp(a.endColorDistance, b.endColorDistance, w);
        a.endColorDistanceUnset = false;
    }
    acc.hasSsao = acc.hasSsao || l.hasSsao;
    for (auto m : {&io::wow::SsaoSettingsRow::radius, &io::wow::SsaoSettingsRow::shadowMult,
                   &io::wow::SsaoSettingsRow::shadowPower, &io::wow::SsaoSettingsRow::shadowClamp,
                   &io::wow::SsaoSettingsRow::k})
        acc.ssao.*m = Lerp(acc.ssao.*m, l.ssao.*m, w);
    acc.noDarken = Lerp(acc.noDarken, l.noDarken, w);
    BlendSun(acc, l, w);
}

// The weather a layer is computed under: the storm and the slots it blends
// toward, the second by the crossfade.
struct Weather {
    f32 storm = 0.0f;
    u32 slotA = 0;
    u32 slotB = 0;
    f32 crossfade = 0.0f;
};

u32 WeatherColor(u32 acc, u32 layer, f32 w) {
    u32 out = 0;
    for (u32 shift : {16u, 8u, 0u})
        out |= static_cast<u32>(
                   WowWeatherBlendByte(static_cast<u8>(acc >> shift), static_cast<u8>(layer >> shift), w))
               << shift;
    return out;
}

// `DayNight_BlendColors` 0x14346C470 and the CurrentFog's `sub_14346D400`:
// colours by the fixed-point byte blend, the fog's floats by the lerp at the
// raw weight, EndFogColorDistance too and its unset flag untouched; the SSAO
// row and the in-scatter's weight stay the base's.
void WeatherBlend(Layer& acc, const Layer& l, f32 w) {
    const f32 c = w >= 0.0f ? std::min(w, 1.0f) : 0.0f;
    acc.colors.ambient = WeatherColor(acc.colors.ambient, l.colors.ambient, c);
    acc.colors.horizon = WeatherColor(acc.colors.horizon, l.colors.horizon, c);
    acc.colors.ground = WeatherColor(acc.colors.ground, l.colors.ground, c);
    acc.colors.direct = WeatherColor(acc.colors.direct, l.colors.direct, c);
    acc.colors.sun = WeatherColor(acc.colors.sun, l.colors.sun, c);
    for (u32 k = 0; k < 4; ++k) {
        acc.colors.water[k] = WeatherColor(acc.colors.water[k], l.colors.water[k], c);
        acc.waterAlpha[k] = Lerp(acc.waterAlpha[k], l.waterAlpha[k], c);
    }
    for (u32 i = 0; i < 5; ++i)
        acc.fogColors[i] = WeatherColor(acc.fogColors[i], l.fogColors[i], c);
    acc.fog.sunFogAngle = Lerp(acc.fog.sunFogAngle, l.fog.sunFogAngle, c);
    acc.fog.sunFogStrength = Lerp(acc.fog.sunFogStrength, l.fog.sunFogStrength, c);
    acc.noDarken = Lerp(acc.noDarken, l.noDarken, c);
    WowZoneFog& a = acc.fog;
    const WowZoneFog& b = l.fog;
    for (auto m : {&WowZoneFog::scaler, &WowZoneFog::density, &WowZoneFog::startOffset, &WowZoneFog::height,
                   &WowZoneFog::heightScaler, &WowZoneFog::heightDensity, &WowZoneFog::zScalar,
                   &WowZoneFog::mainStart, &WowZoneFog::mainEnd, &WowZoneFog::endColorDistance, &WowZoneFog::mix,
                   &WowZoneFog::modelFogScale})
        a.*m = Lerp(a.*m, b.*m, w);
    a.heightCoefficients = Lerp(a.heightCoefficients, b.heightCoefficients, w);
    a.mainCoefficients = Lerp(a.mainCoefficients, b.mainCoefficients, w);
    a.heightDensityCoefficients = Lerp(a.heightDensityCoefficients, b.heightDensityCoefficients, w);
    BlendSun(acc, l, c);
}

// `DayNight_CalcLightWithWeather` 0x143470410: the slot's params, then under a
// storm the weather slots' toward them. A weather slot without a `LightParams`
// row falls back to the storm slot (3 underwater, else 2); one without data
// fails the whole layer.
Layer EvaluateLayer(const io::wow::LightTables& tables, const io::wow::LightRow& light, u32 slot, f32 t,
                    const Weather& weather = {}) {
    const auto params = [&light](u32 s) -> u32 { return s < 8 ? light.paramsId[s] : 0u; };
    Layer base = EvaluateParams(tables, params(slot), t);
    if (!base.valid || weather.storm <= 0.0f)
        return base;
    const auto weatherLayer = [&](u32 s) {
        u32 id = params(s);
        if (!tables.FindParams(id))
            id = params(slot == 1 ? 3 : 2);
        return EvaluateParams(tables, id, t);
    };
    const Layer a = weatherLayer(weather.slotA);
    if (weather.slotA == weather.slotB) {
        if (!a.valid)
            return Layer{};
        WeatherBlend(base, a, weather.storm);
        return base;
    }
    const Layer b = weatherLayer(weather.slotB);
    if (!a.valid || !b.valid)
        return Layer{};
    WeatherBlend(base, a, weather.storm);
    WeatherBlend(base, b, weather.crossfade);
    return base;
}

// The light and the fog list `DayNight_DoAreaLights` 0x143472350 leaves.
struct Area {
    Layer light;
    std::vector<WowZoneFogLayer> fogs;
};

// `DayNight_DoAreaLights` over @p base, the global light's layer.
Area DoAreaLights(const io::wow::LightTables& tables, i32 mapId, const Vector3f& position, u32 slot,
                  const Weather& weather, f32 t, const Layer& base) {
    Area out;
    Layer& acc = out.light;
    acc = base;

    // The fog list starts with the global light's; a layer taken whole
    // replaces everything before it.
    std::vector<WowZoneFogLayer>& fogs = out.fogs;
    fogs = {{acc.fog, 1.0f}};
    const auto push = [&fogs](const WowZoneFog& fog, f32 weight, f32 w) {
        if (w >= 1.0f)
            fogs.clear();
        if (w > 0.0f)
            fogs.push_back({fog, weight});
    };

    // The map's ZoneLight polygons in reach: the first 5 in table order, then
    // by Flags and id. A polygon naming a missing Light row ends the search
    // there, unsorted.
    struct Zone {
        const io::wow::ZoneLightRow* row;
        const io::wow::LightRow* light;
        f32 margin;
    };
    std::vector<Zone> zones;
    bool complete = true;
    for (const io::wow::ZoneLightRow& z : tables.ZoneLights()) {
        if (z.mapId != mapId)
            continue;
        const std::optional<f32> margin = WowZoneLightMargin(z, position);
        if (!margin)
            continue;
        const io::wow::LightRow* light = tables.FindLight(z.lightId);
        if (!light) {
            complete = false;
            break;
        }
        if (zones.size() < 5)
            zones.push_back({&z, light, *margin});
    }
    if (complete)
        std::stable_sort(zones.begin(), zones.end(), [](const Zone& a, const Zone& b) {
            return a.row->flags != b.row->flags ? a.row->flags < b.row->flags : a.row->id < b.row->id;
        });
    if (!tables.GroupsZoneLights(mapId)) {
        for (const Zone& z : zones) {
            const Layer l = EvaluateLayer(tables, *z.light, slot, t, weather);
            if (!l.valid)
                continue;
            const f32 w = WowZoneLightWeight(z.margin);
            BlendLayer(acc, l, w);
            push(l.fog, w, w);
        }
    } else {
        // Each run of equal Flags blends from black by each polygon's share of
        // the run's total, then into the light by that total. The fog list
        // takes the run's last polygon's own fog at its share of the run.
        WowZoneFogLayer last{TemplateLayer().fog, 1.0f};
        for (usize first = 0; first < zones.size();) {
            usize end = first + 1;
            while (end < zones.size() && zones[end].row->flags == zones[first].row->flags)
                ++end;
            f32 total = 0.0f;
            for (usize k = first; k < end; ++k)
                total += WowZoneLightWeight(zones[k].margin);
            Layer group = TemplateLayer();
            for (usize k = first; k < end; ++k) {
                const Layer l = EvaluateLayer(tables, *zones[k].light, slot, t, weather);
                if (!l.valid)
                    continue;
                const f32 share = WowZoneLightWeight(zones[k].margin) / total;
                BlendLayer(group, l, share);
                last = {l.fog, share};
            }
            const f32 w = std::min(total, 1.0f);
            BlendLayer(acc, group, w);
            push(last.fog, last.weight, w);
            first = end;
        }
    }

    // The area lights that reach the point in 3-D, far to near
    // (`World_QueryAreaLights` 0x141A8E280). The rows at the origin are the
    // global light's candidates, not area lights.
    std::vector<std::pair<f32, const io::wow::LightRow*>> areas;
    for (const io::wow::LightRow& r : tables.Lights()) {
        if (r.continentId != mapId || r.falloffEnd < 3.0f)
            continue;
        const Vector3f& c = r.gameCoords;
        if (c.x * c.x + c.y * c.y + c.z * c.z < 2.3841858e-7f)
            continue;
        const f32 dx = position.x - c.x;
        const f32 dy = position.y - c.y;
        const f32 dz = position.z - c.z;
        const f32 d2 = dx * dx + dy * dy + dz * dz;
        if (d2 < r.falloffEnd * r.falloffEnd)
            areas.push_back({d2, &r});
    }
    std::stable_sort(areas.begin(), areas.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
    for (const auto& [d2, row] : areas) {
        const Layer l = EvaluateLayer(tables, *row, slot, t, weather);
        if (!l.valid)
            continue;
        // `DayNight_BlendAreaLight` 0x1434720C0 measures again, y first.
        const Vector3f& c = row->gameCoords;
        const f32 dx = position.x - c.x;
        const f32 dy = position.y - c.y;
        const f32 dz = position.z - c.z;
        const f32 w = WowAreaLightWeight(std::sqrt(dy * dy + dx * dx + dz * dz), row->falloffStart,
                                         row->falloffEnd);
        BlendLayer(acc, l, w);
        push(l.fog, w, w);
    }

    // Each fog's share of what the later ones leave, the largest 4 kept
    // (std::sort, stable at these sizes).
    std::vector<f32> shares(fogs.size());
    for (usize i = 0; i < fogs.size(); ++i)
        shares[i] = fogs[i].weight;
    WowFogShares(shares);
    for (usize i = 0; i < fogs.size(); ++i)
        fogs[i].weight = shares[i];
    std::stable_sort(fogs.begin(), fogs.end(),
                     [](const WowZoneFogLayer& a, const WowZoneFogLayer& b) { return a.weight > b.weight; });
    return out;
}

// What reaches the model standing at @position (game coordinates), and the fog
// list, its colours the blended ones.
WowZoneLight Finish(const Layer& acc, const Vector3f& position, std::span<const WowZoneFogLayer> fogs) {
    WowZoneLight out;
    // After the blend, as after each layer: no horizon or ground is ambient.
    const u32 horizon = acc.colors.horizon != 0 ? acc.colors.horizon : acc.colors.ambient;
    const u32 ground = acc.colors.ground != 0 ? acc.colors.ground : acc.colors.ambient;
    out.ambient = Unpack(acc.colors.ambient);
    out.horizon = Unpack(horizon);
    out.ground = Unpack(ground);
    out.direct = Unpack(acc.colors.direct);
    for (u32 k = 0; k < 4; ++k)
        out.waterColor[k] = Unpack(acc.colors.water[k]);
    out.waterAlpha = acc.waterAlpha;
    out.sunColor = Unpack(acc.colors.sun);
    out.hasFog = true;
    out.fog = acc.fog;
    Vector3f* fogColors[5] = {&out.fog.skyFog, &out.fog.endFog, &out.fog.sunFog, &out.fog.heightFog,
                              &out.fog.endHeightFog};
    for (u32 i = 0; i < 5; ++i)
        *fogColors[i] = Unpack(acc.fogColors[i]);
    out.fogLayerCount = static_cast<u32>(std::min<usize>(fogs.size(), kWowFogLayers));
    for (u32 i = 0; i < out.fogLayerCount; ++i) {
        WowZoneFogLayer& f = out.fogLayers[i];
        f = fogs[i];
        f.fog.skyFog = out.fog.skyFog;
        f.fog.endFog = out.fog.endFog;
        f.fog.sunFog = out.fog.sunFog;
        f.fog.heightFog = out.fog.heightFog;
        f.fog.endHeightFog = out.fog.endHeightFog;
        f.fog.sunFogAngle = out.fog.sunFogAngle;
    }
    out.gameZ = position.z;
    if (acc.positional) {
        out.sunPositional = true;
        out.sunPosition = {acc.sunPosition.x - position.x, acc.sunPosition.y - position.y,
                           acc.sunPosition.z - position.z};
        out.sunAttenuationStart = acc.sunAttenuationStart;
        out.sunAttenuationEnd = acc.sunAttenuationEnd;
    }
    if (acc.hasSsao)
        ApplyWowSsaoSettings(&acc.ssao, out);
    out.sunDirection = WowSunDirection(acc.polar, acc.azimuth);
    out.worldShadows = acc.worldShadows;
    out.sunVisible = acc.sunVisible;
    out.celestialOverride = acc.celestialOverride;
    out.celestialSphere = acc.celestialSphere;
    out.celestialWeight = acc.celestialWeight;
    return out;
}

// `Weather` field 1 to the weather's `LightParams` slot (0x143BC9408), and
// underwater (0x143BC93F0).
constexpr u32 kWeatherSlot[6] = {2, 0, 5, 6, 7, 0};
constexpr u32 kUnderwaterWeatherSlot[6] = {3, 1, 5, 6, 7, 0};

} // namespace

WowZoneLight EvaluateWowZoneLight(const io::wow::LightTables& tables, u32 lightId, u32 slot,
                                  f32 tod) {
    const io::wow::LightRow* light = tables.FindLight(lightId);
    const f32 t = WowQuantizeTimeOfDay(tod);
    const Layer l = light ? EvaluateLayer(tables, *light, slot, t) : Layer{};
    if (!l.valid)
        return WowZoneLightWithoutData(tod);
    const WowZoneFogLayer fog{l.fog, 1.0f};
    WowZoneLight out = Finish(l, light->gameCoords, {&fog, 1});
    out.fog.sunFogWeight *= WowSunFogRamp(t);
    return out;
}

WowZoneLight EvaluateWowZoneLightAt(const io::wow::LightTables& tables, i32 mapId, const Vector3f& position,
                                    const WowZoneConditions& conditions, f32 tod, WowZoneState* state, f32 dt) {
    const f32 t = WowQuantizeTimeOfDay(tod);
    const io::wow::LightRow* global = tables.FindLight(tables.GlobalLightFor(mapId));
    // `DayNight_Update`: a ghost has no storm.
    const f32 storm = conditions.ghost ? 0.0f : std::min(conditions.weatherIntensity * 4.0f, 1.0f);
    const u32 kind = std::min<u32>(conditions.weather, 5);
    const Weather outside{storm, kWeatherSlot[kind], kWeatherSlot[kind], 0.0f};
    const u32 slot = conditions.ghost ? 4 : 0;
    const Layer base = global ? EvaluateLayer(tables, *global, slot, t, outside) : Layer{};
    if (!base.valid)
        return WowZoneLightWithoutData(tod);
    const Area exterior = DoAreaLights(tables, mapId, position, slot, outside, t, base);
    WowZoneLight above = Finish(exterior.light, position, exterior.fogs);
    // `DayNight_SetPlanets`: the in-scatter's day, after the blend.
    above.fog.sunFogWeight *= WowSunFogRamp(t);
    const std::optional<f32> ambientTarget = WowCharacterAmbientTarget(tables, conditions.areaId);
    if (state && ambientTarget)
        state->characterAmbient = WowChaseCharacterAmbient(state->characterAmbient, *ambientTarget, dt);
    above.characterAmbient = state ? state->characterAmbient : ambientTarget.value_or(1.0f);
    if (!conditions.underwater) {
        // Dry, the darkening's target is 0, which its spring still chases.
        if (state)
            WowSpringStep(state->darkening, state->darkeningVelocity, {0.0f, 0.0f, 0.0f, 0.0f}, 1.0f, dt, 0.0f);
        return above;
    }

    // Underwater (`DayNight_SetColors`) the walk runs again for slot 1, from
    // black when the global light has no data there. Its weather's first slot
    // comes from the underwater table, its second from the outside one; a
    // settled weather leaves that second one no weight.
    const Weather inside{storm, kUnderwaterWeatherSlot[kind], kWeatherSlot[kind], 0.0f};
    Layer insideBase = global ? EvaluateLayer(tables, *global, 1, t, inside) : Layer{};
    if (!insideBase.valid)
        insideBase = TemplateLayer();
    Area under = DoAreaLights(tables, mapId, position, 1, inside, t, insideBase);
    const io::wow::LiquidTypeRow* liquid = tables.FindLiquidType(conditions.liquidType);
    if (liquid && liquid->lightParamsId != 0) {
        const Layer own = EvaluateParams(tables, liquid->lightParamsId, t);
        if (own.valid)
            under.light = own;
    }
    WowZoneLight water = Finish(under.light, position, {});
    // Only the ambient and the direct light darken, after horizon and ground
    // have fallen back to the undarkened ambient.
    // The factors chase their target by the spring (omega 1, the DayNight's
    // own clock).
    Vector4f darkening = WowUnderwaterDarkeningTarget(liquid, under.light.noDarken, conditions.liquidDepth);
    if (state) {
        WowSpringStep(state->darkening, state->darkeningVelocity, darkening, 1.0f, dt, 0.0f);
        darkening = state->darkening;
    }
    const WowUnderwaterDarkening dark = WowUnderwaterDarkeningOf(darkening);
    water.ambient = Unpack(WowDarkenColor(under.light.colors.ambient, dark.ambient));
    water.direct = Unpack(WowDarkenColor(under.light.colors.direct, dark.direct));
    // Its one fog record, the world's record 7.
    water.fogDensityScale = tables.KeepsUnderwaterFogDensity(mapId) ? 1.0f : 2.0f;
    // The sun's direction and the AO stay the outside light's (INFERRED for a
    // positional sun).
    water.sunDirection = above.sunDirection;
    water.sunPositional = above.sunPositional;
    water.sunPosition = above.sunPosition;
    water.sunAttenuationStart = above.sunAttenuationStart;
    water.sunAttenuationEnd = above.sunAttenuationEnd;
    water.hasSsao = above.hasSsao;
    water.ssaoRadius = above.ssaoRadius;
    water.ssaoShadowMult = above.ssaoShadowMult;
    water.ssaoShadowPower = above.ssaoShadowPower;
    water.ssaoShadowClamp = above.ssaoShadowClamp;
    water.ssaoK = above.ssaoK;
    water.characterAmbient = above.characterAmbient;
    // The clouds read the outside light's (the DayNight's +3804).
    water.worldShadows = above.worldShadows;
    return water;
}

WowZoneSpot FindWowZoneSpot(const io::wow::LightTables& tables, i32 mapId, const Vector3f& lo, const Vector3f& hi) {
    // The rows that reach the box and have a light to give.
    std::vector<const io::wow::LightRow*> areas;
    for (const io::wow::LightRow& r : tables.Lights()) {
        const Vector3f& c = r.gameCoords;
        if (r.continentId != mapId || r.falloffEnd < 3.0f || c.x * c.x + c.y * c.y + c.z * c.z < 2.3841858e-7f ||
            tables.Keys(r.paramsId[0]).empty())
            continue;
        const f32 dx = c.x - std::clamp(c.x, lo.x, hi.x);
        const f32 dy = c.y - std::clamp(c.y, lo.y, hi.y);
        if (dx * dx + dy * dy < r.falloffEnd * r.falloffEnd)
            areas.push_back(&r);
    }
    std::vector<const io::wow::ZoneLightRow*> zones;
    for (const io::wow::ZoneLightRow& z : tables.ZoneLights()) {
        const io::wow::LightRow* light = z.mapId == mapId ? tables.FindLight(z.lightId) : nullptr;
        if (light && !tables.Keys(light->paramsId[0]).empty())
            zones.push_back(&z);
    }
    std::stable_sort(zones.begin(), zones.end(), [](const auto* a, const auto* b) {
        return a->flags != b->flags ? a->flags < b->flags : a->id < b->id;
    });
    const bool grouped = tables.GroupsZoneLights(mapId);

    constexpr u32 kSide = 16;
    struct Sample {
        Vector3f at;
        f32 middle = 0.0f; ///< 1 in the middle of the box, 0 at its edges
        std::vector<std::pair<u32, f32>> shares;
    };
    std::vector<Sample> samples;
    samples.reserve(kSide * kSide);
    std::vector<std::pair<u32, f32>> totals;
    const u32 global = tables.GlobalLightFor(mapId);
    for (u32 i = 0; i < kSide * kSide; ++i) {
        const f32 u = (static_cast<f32>(i % kSide) + 0.5f) / static_cast<f32>(kSide);
        const f32 v = (static_cast<f32>(i / kSide) + 0.5f) / static_cast<f32>(kSide);
        Sample s;
        s.middle = (1.0f - std::fabs(2.0f * u - 1.0f)) * (1.0f - std::fabs(2.0f * v - 1.0f));
        s.at = {Lerp(lo.x, hi.x, u), Lerp(lo.y, hi.y, v), 0.0f};
        f32 nearest = std::numeric_limits<f32>::max();
        for (const io::wow::LightRow* r : areas) {
            const f32 dx = r->gameCoords.x - s.at.x;
            const f32 dy = r->gameCoords.y - s.at.y;
            if (dx * dx + dy * dy < nearest) {
                nearest = dx * dx + dy * dy;
                s.at.z = r->gameCoords.z;
            }
        }
        s.at.z = std::clamp(s.at.z, lo.z, std::max(lo.z, hi.z));

        // What each layer leaves of those under it, in DoAreaLights' order: the map's, the
        // polygons', whose runs of equal Flags share one layer where the map says so, the areas'.
        s.shares.push_back({global, 1.0f});
        const auto lay = [&s](std::span<const std::pair<u32, f32>> layer) {
            f32 total = 0.0f;
            for (const auto& [id, w] : layer)
                total += w;
            const f32 over = std::min(total, 1.0f);
            for (auto& share : s.shares)
                share.second *= 1.0f - over;
            for (const auto& [id, w] : layer)
                s.shares.push_back({id, w / total * over});
        };
        std::vector<std::pair<u32, f32>> run;
        for (usize k = 0; k < zones.size(); ++k) {
            if (const f32 w = WowZoneLightWeight(*zones[k], s.at); w > 0.0f)
                run.push_back({zones[k]->lightId, w});
            const bool last = k + 1 == zones.size() || !grouped || zones[k + 1]->flags != zones[k]->flags;
            if (last && !run.empty()) {
                lay(run);
                run.clear();
            }
        }
        std::vector<std::pair<f32, const io::wow::LightRow*>> reach;
        for (const io::wow::LightRow* r : areas) {
            const Vector3f& c = r->gameCoords;
            const f32 d = std::sqrt((c.x - s.at.x) * (c.x - s.at.x) + (c.y - s.at.y) * (c.y - s.at.y) +
                                    (c.z - s.at.z) * (c.z - s.at.z));
            if (d < r->falloffEnd)
                reach.push_back({d, r});
        }
        std::stable_sort(reach.begin(), reach.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
        for (const auto& [d, r] : reach) {
            const std::pair<u32, f32> one[] = {{r->id, WowAreaLightWeight(d, r->falloffStart, r->falloffEnd)}};
            if (one[0].second > 0.0f)
                lay(one);
        }
        for (const auto& share : s.shares) {
            const auto it = std::find_if(totals.begin(), totals.end(),
                                         [&share](const auto& t) { return t.first == share.first; });
            if (it != totals.end())
                it->second += share.second * s.middle;
            else
                totals.push_back({share.first, share.second * s.middle});
        }
        samples.push_back(std::move(s));
    }

    WowZoneSpot out;
    out.lightId = std::max_element(totals.begin(), totals.end(), [](const auto& a, const auto& b) {
                      return a.second < b.second;
                  })->first;
    // A light nearly to itself beats a point a little nearer the middle.
    constexpr f32 kMiddle = 0.2f;
    f32 best = -1.0f;
    for (const Sample& s : samples) {
        f32 share = 0.0f;
        for (const auto& [id, w] : s.shares)
            share += id == out.lightId ? w : 0.0f;
        if (const f32 score = share + kMiddle * s.middle; score > best) {
            best = score;
            out.position = s.at;
        }
    }
    return out;
}

void WowStepCloudLayers(WowZoneState& state, std::span<const WowWorldShadow, kWowWorldShadows> entries,
                        const Vector2f& camera, f32 dt, WowCloudTextures* textures) {
    std::vector<WowCloudLayer>& layers = state.clouds;
    for (const WowWorldShadow& e : entries) {
        if (e.key == 0)
            break;
        const auto it = std::find_if(layers.begin(), layers.end(),
                                     [&e](const WowCloudLayer& c) { return c.key == e.key; });
        if (it != layers.end()) {
            it->target = e.intensity;
            it->scale = e.scale;
            it->speed = e.speed;
            it->keepalive = 60;
            it->offset = {dt * e.speed.x + it->offset.x, dt * e.speed.y + it->offset.y};
            continue;
        }
        WowCloudLayer c;
        c.key = e.key;
        c.textureFileId = e.textureFileId;
        if (textures) {
            WowCloudTexture texture = textures->Acquire(e.textureFileId);
            c.texture = texture.handle;
            c.held = std::move(texture.held);
        }
        c.target = e.intensity;
        c.scale = e.scale;
        c.speed = e.speed;
        c.offset = camera;
        layers.push_back(c);
    }
    // Gone layers keep their place in the list until the chase below has
    // counted them.
    std::vector<bool> gone(layers.size(), false);
    for (usize i = 0; i < layers.size(); ++i) {
        WowCloudLayer& c = layers[i];
        if (c.keepalive < 60)
            c.target = 0.0f;
        if (--c.keepalive <= 0)
            gone[i] = true;
    }
    const f32 rate = dt * 0.5f;
    for (usize i = 0; i < layers.size(); ++i) {
        WowCloudLayer& c = layers[i];
        if (gone[i])
            continue;
        if (i >= 3) {
            c.intensity = 0.0f;
            continue;
        }
        const bool loaded = textures ? c.texture != 0 && textures->Loaded(c.texture) : true;
        if (loaded && c.intensity != c.target) {
            const f32 next = c.intensity >= c.target ? c.intensity - rate : c.intensity + rate;
            c.intensity = c.intensity >= c.target ? std::max(next, c.target) : std::min(next, c.target);
        }
        c.offset = {dt * c.speed.x + c.offset.x, dt * c.speed.y + c.offset.y};
    }
    usize kept = 0;
    for (usize i = 0; i < layers.size(); ++i)
        if (!gone[i])
            layers[kept++] = layers[i];
    layers.resize(kept);
}

} // namespace whiteout::flakes::renderer::profiles::wow
