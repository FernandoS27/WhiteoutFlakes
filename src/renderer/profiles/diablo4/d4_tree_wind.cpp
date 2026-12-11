#include "renderer/profiles/diablo4/d4_tree_wind.h"

#include <cmath>

namespace whiteout::flakes::renderer::profiles::diablo4 {

using sno::d4::SpeedTreeGust;
using sno::d4::SpeedTreeWind8;
using sno::d4::SpeedTreeWind9;

namespace {

// minss / maxss: the second operand unless the first is strictly past it.
f32 MinSs(f32 a, f32 b) {
    return a < b ? a : b;
}
f32 MaxSs(f32 a, f32 b) {
    return a > b ? a : b;
}
// ucomiss then jz: equal and unordered both count as the same.
bool Differ(f32 a, f32 b) {
    return a < b || a > b;
}

// sub_1406FA110.
void Normalize(Vector3f& v) {
    f32 const len = std::sqrt((v.x * v.x + v.y * v.y) + v.z * v.z);
    if (!(len > 1e-6f))
        return;
    f32 const inv = 1.0f / len;
    v.x *= inv;
    v.y *= inv;
    v.z *= inv;
}

// A curve's sample at the strength's cell.
struct Cell {
    int i = 0, j = 1;
    f32 t = 0.0f;
    f32 operator()(const std::array<f32, 20>& a) const {
        return (a[j] - a[i]) * t + a[i];
    }
};

Cell CellAt(f32 x) {
    Cell c;
    c.i = static_cast<int>(x);
    c.j = c.i + 1;
    if (c.j >= 20) {
        c.i = c.j = 19;
    } else if (c.i < 0) {
        c.i = c.j = 0;
    } else {
        c.t = x - static_cast<f32>(c.i);
    }
    return c;
}

// The eased progress both versions take: 1 / (exp(6 - 12x) + 1), the constants as the game has them.
f32 Ease(f32 x) {
    return 1.0f / (std::exp(x * -12.0f - -6.0f) + 1.0f);
}

// sub_14134C470 / sub_14134D200.
void Gust(const SpeedTreeGust& g, D4TreeWindState& s, f32 t, D4WindRandom& random) {
    if (!s.noNewGusts) {
        bool start = s.forceGust;
        if (!start && (t > s.fallEnd || (!(t >= s.holdEnd) && t > s.riseEnd))) {
            f32 const r = random.Next(0.0f, s.dt);
            start = !(r >= (g.frequency * s.dt) * (g.frequency * 0.1f));
        }
        if (start) {
            s.gustStartStrength = s.gust;
            s.gustStart = t;
            f32 const target = MinSs(1.0f - s.strength, random.Next(g.strengthMin, g.strengthMax));
            bool const falling = !(target > s.gust);
            s.gustTarget = target;
            f32 const half = g.strengthResponse * 0.5f;
            f32 const span = std::fabs(target - s.strength) * (g.strengthResponse - half) + half;
            f32 const span2 = span + span;
            s.riseEnd = random.Next(span, span2) * (falling ? g.fallScalar : g.riseScalar) + t;
            s.holdEnd = random.Next(g.durationMin, g.durationMax) + s.riseEnd;
            s.fallEnd = random.Next(span2, span * 3.0f) * g.fallScalar + s.holdEnd;
        }
    }
    if (!(t >= s.riseEnd)) {
        f32 const x = (t - s.gustStart) / (s.riseEnd - s.gustStart);
        s.gust = (s.gustTarget - s.gustStartStrength) / (std::exp(6.0f - x * 12.0f) + 1.0f) + s.gustStartStrength;
    } else if (t > s.holdEnd && s.fallEnd > 0.0f && s.fallEnd > s.holdEnd) {
        f32 x = (t - s.holdEnd) / (s.fallEnd - s.holdEnd);
        f32 const k = 1.0f / (std::exp(6.0f - x * 12.0f) + 1.0f);
        x = (x - k) * 0.5f + k;
        s.gust = s.gustTarget - x * s.gustTarget;
    }
    s.forceGust = false;
    s.gust = s.gust >= 0.0f ? MinSs(s.gust, 1.0f) : 0.0f;
}

// The head of sub_14134C700 / sub_14134D490: the clock, the gust, and the
// direction and strength eased toward the world's. False when this frame has run.
bool Step(const SpeedTreeGust& g, D4TreeWindState& s, f32 time, u32 frame, D4WindRandom& random) {
    if (s.frame == frame)
        return false;
    f32 const t = MaxSs(time, 0.0f);
    s.dt = Differ(s.time, -1.0f) ? t - s.time : 0.0f;
    s.frame = frame;
    s.time = t;
    if (s.gusts)
        Gust(g, s, t, random);
    else
        s.gust = 0.0f;

    f32 x = 1.0f;
    if (Differ(s.directionEndTime, s.directionStartTime)) {
        x = (t - s.directionStartTime) / (s.directionEndTime - s.directionStartTime);
        x = x >= 0.0f ? MinSs(x, 1.0f) : 0.0f;
    }
    f32 const k = Ease(x);
    x = (x - k) * 0.5f + k;
    // Start to midpoint in the first half, midpoint to target in the second.
    bool const first = !(x >= 0.5f);
    const Vector3f& a = first ? s.directionStart : s.directionMid;
    const Vector3f& b = first ? s.directionMid : s.directionTarget;
    f32 const u = first ? x + x : ((x - 0.5f) + x) - 0.5f;
    s.direction = {(b.x - a.x) * u + a.x, (b.y - a.y) * u + a.y, (b.z - a.z) * u + a.z};
    Normalize(s.direction);

    f32 y = 0.0f;
    if (Differ(s.strengthEndTime, s.strengthStartTime)) {
        y = (t - s.strengthStartTime) / (s.strengthEndTime - s.strengthStartTime);
        y = y >= 0.0f ? MinSs(y, 1.0f) : 0.0f;
    }
    s.strength = (s.strengthTarget - s.strengthStart) / (std::exp(y * -12.0f - -6.0f) + 1.0f) + s.strengthStart;
    return true;
}

// Moves an oscillator along the wind: xyz back by direction · dt · speed.
void Drift(Vector4f& row, const Vector3f& d, f32 dt, f32 speed) {
    row.x -= (dt * d.x) * speed;
    row.y -= (d.y * dt) * speed;
    row.z -= (d.z * dt) * speed;
}

void Advance8(const SpeedTreeWind8& p, D4TreeWindState& s, std::array<Vector4f, 13>& r) {
    f32 const dt = s.dt;
    const Vector3f& d = s.direction;
    Cell c;
    f32 const now = s.strength + s.gust;
    if (!(now >= 0.0f)) {
        s.strengthNow = 0.0f;
    } else {
        s.strengthNow = MinSs(now, 1.0f);
        c = CellAt(s.strengthNow * 19.0f);
    }
    // Grass moves its shared and branch levels ten times as fast.
    f32 const pace = 0.0f >= p.isGrass ? 1.0f : 10.0f;

    f32 speed = c(p.shared.frequency) * pace;
    r[5].w -= speed * dt;
    Drift(r[4], d, dt, speed);
    r[4].w = p.shared.turbulenceIndependence;
    r[5].x = c(p.shared.bend);
    r[5].y = c(p.shared.turbulence);
    r[5].z = c(p.shared.flexibility);

    speed = c(p.branch.frequency) * pace;
    r[7].w -= speed * dt;
    Drift(r[6], d, dt, speed);
    r[6].w = p.branch.turbulenceIndependence;
    r[7].x = c(p.branch.bend);
    r[7].y = c(p.branch.turbulence);
    r[7].z = c(p.branch.flexibility);

    speed = c(p.ripple.turbulenceFrequency);
    r[9].z -= speed * dt;
    Drift(r[8], d, dt, speed);
    r[8].w = p.globalHeight > 0.0f ? p.ripple.turbulenceIndependence / p.globalHeight
                                   : p.ripple.turbulenceIndependence * 0.05f;
    r[9].x = c(p.ripple.bend);
    r[9].y = c(p.ripple.turbulence);

    // Across the wind, then the third axis.
    Vector3f side{d.y, -d.x, 0.0f};
    Normalize(side);
    Vector3f third{d.z * side.y - d.y * side.z, d.x * side.z - side.x * d.z, side.x * d.y - d.x * side.y};
    Normalize(third);
    r[11] = {side.x, side.y, side.z, p.shimmer};
    r[12] = {third.x, third.y, third.z, p.isGrass};
    r[10] = {d.x, d.y, d.z, p.branchStretch};
    r[0] = {d.x, d.y, d.z, s.rowZeroW};
    r[1] = {Differ(p.globalHeight, 0.0f) ? 1.0f / p.globalHeight : 1.0f, p.fullBranchMove, p.fullRipple, s.time};
    r[2] = {p.boundsMin.x, p.boundsMin.y, p.boundsMin.z, p.refreshSecondary};
    r[3] = {p.boundsMax.x, p.boundsMax.y, p.boundsMax.z, p.unknown76};
}

// sub_14134D490's function-static: the first level's speed, read once.
f32 gTree9Speed = 0.0f;
bool gTree9SpeedSet = false;

void Advance9(const SpeedTreeWind9& p, D4TreeWindState& s, std::array<Vector4f, 13>& r) {
    f32 const dt = s.dt;
    const Vector3f& d = s.direction;
    s.strengthNow = MaxSs(MinSs(s.strength + s.gust, 1.0f), 0.0f);
    Cell const c = CellAt(s.strengthNow * 19.0f);

    const sno::d4::SpeedTree9WindLevel* levels[] = {&p.shared, &p.branch1, &p.branch2};
    for (int k = 0; k < 3; ++k) {
        const sno::d4::SpeedTree9WindLevel& l = *levels[k];
        if (!gTree9SpeedSet) {
            gTree9Speed = c(l.speed) * 0.1f;
            gTree9SpeedSet = true;
        }
        Vector4f& a = r[3 + 2 * k];
        Drift(a, d, dt, gTree9Speed);
        a.w = l.independence;
        r[4 + 2 * k] = {c(l.bend), c(l.oscillation), c(l.turbulence), c(l.flexibility)};
    }

    r[1].w = p.unknown1608;
    Drift(r[9], d, dt, c(p.ripple.speed) * 0.1f);
    r[9].w = p.ripple.independence;
    r[10] = {c(p.ripple.planar), c(p.ripple.directional), c(p.ripple.flexibility), p.ripple.shimmer};
    r[0] = {d.x, d.y, d.z, s.strengthNow};
    r[1].x = p.boundsMin.x;
    r[1].y = p.boundsMin.y;
    r[1].z = p.boundsMin.z;
    r[2] = {p.boundsMax.x, p.boundsMax.y, p.boundsMax.z, p.unknown60};
    r[11].x = p.unknown64;
}

} // namespace

f32 D4WindRandom::Next(f32 min, f32 max) {
    f32 const range = max - min;
    if (!Differ(range, 0.0f))
        return min;
    u64 const v = static_cast<u64>(lo) * 0x6AC690C5ull + carry;
    carry = static_cast<u32>(v >> 32);
    lo = static_cast<u32>(v);
    return static_cast<f32>(lo) * 2.3283064365386963e-10f * range + min;
}

D4TreeWind::D4TreeWind(const sno::d4::SpeedTreeWind& p) : params(p) {
    rows[0] = {1.0f, 0.0f, 0.0f, 0.0f};
    if (const auto* w8 = std::get_if<SpeedTreeWind8>(&params)) {
        rows[1].x = w8->globalHeight != 0.0f ? 1.0f / w8->globalHeight : 1.0f;
        rows[2] = {-0.5f, -0.5f, -0.5f, 0.0f};
        rows[3] = {0.5f, 0.5f, 0.5f, 0.0f};
    } else {
        rows[1] = {-0.5f, -0.5f, -0.5f, 0.0f};
        rows[2] = {0.5f, 0.5f, 0.5f, 0.0f};
    }
    lastRows = rows;
}

void D4TreeWind::Input(const D4WindInput& in) {
    if (!Valid())
        return;
    const SpeedTreeGust& g =
        Version() == 8 ? std::get<SpeedTreeWind8>(params).gust : std::get<SpeedTreeWind9>(params).gust;
    D4TreeWindState& s = state;
    f32 const strength = in.strength >= 0.0f ? MinSs(in.strength, 1.0f) : 0.0f;
    s.rowZeroW = in.rowZeroW;
    const Vector3f& d = in.direction;
    bool const usable = (d.x * d.x + d.y * d.y) + d.z * d.z > 1e-6f;
    if (in.reset) {
        s.strengthStart = s.strengthTarget = strength;
        s.strengthStartTime = s.strengthEndTime = s.time;
        if (usable)
            s.directionStart = s.directionMid = s.directionTarget = d;
        s.directionStartTime = s.directionEndTime = s.time;
        return;
    }
    if (Differ(strength, s.strength)) {
        s.strengthStartTime = s.time;
        s.strengthStart = s.strength;
        s.strengthTarget = strength;
        f32 const half = g.strengthResponse * 0.5f;
        s.strengthEndTime = (std::fabs(strength - s.strength) * (g.strengthResponse - half) + half) + s.time;
    }
    const Vector3f& now = s.direction;
    if ((Differ(d.x, now.x) || Differ(now.y, d.y) || Differ(now.z, d.z)) && usable) {
        s.directionTarget = d;
        f32 const along = (now.y * d.y + now.x * d.x) + now.z * d.z;
        s.directionStartTime = s.time;
        f32 const half = g.directionResponse * 0.5f;
        s.directionEndTime = ((g.directionResponse - half) * (0.5f - along * 0.5f) + half) + s.time;
        s.directionStart = now;
        s.directionMid = {(s.directionTarget.x + s.directionStart.x) * 0.5f,
                          (s.directionTarget.y + s.directionStart.y) * 0.5f,
                          (s.directionTarget.z + s.directionStart.z) * 0.5f};
        Normalize(s.directionMid);
    }
}

void D4TreeWind::Advance(f32 time, u32 frame, D4WindRandom& random) {
    if (!Valid())
        return;
    if (const auto* w8 = std::get_if<SpeedTreeWind8>(&params)) {
        if (!Step(w8->gust, state, time, frame, random))
            return;
        lastRows = rows;
        Advance8(*w8, state, rows);
    } else {
        const auto& w9 = std::get<SpeedTreeWind9>(params);
        if (!Step(w9.gust, state, time, frame, random))
            return;
        lastRows = rows;
        Advance9(w9, state, rows);
    }
}

std::array<Vector4f, 27> D4TreeWind::Constants() const {
    std::array<Vector4f, 27> out{};
    size_t const n = Version() == 8 ? 13 : 12;
    for (size_t i = 0; i < n; ++i) {
        out[i] = rows[i];
        out[n + i] = lastRows[i];
    }
    return out;
}

void ResetTree9WindSpeed() {
    gTree9Speed = 0.0f;
    gTree9SpeedSet = false;
}

} // namespace whiteout::flakes::renderer::profiles::diablo4
