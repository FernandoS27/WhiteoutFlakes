// `Particle_Update`'s motion models, in the game's order of operations
// (tests/d4_particle_oracle_test.cpp).
#include "renderer/particle/d4/d4_emitter.h"

#include <algorithm>
#include <cmath>

namespace whiteout::flakes::renderer::particle::d4 {

namespace {

constexpr f32 kEps = 0.000001f;

// Scaled by the reciprocal length when that is above 1e-6; @p l reads 0 otherwise.
Vector3f Unit(const Vector3f& v, f32& l) {
    l = std::sqrt((v.y * v.y + v.x * v.x) + v.z * v.z);
    if (!(l > kEps)) {
        l = 0.0f;
        return v;
    }
    const f32 k = 1.0f / l;
    return {v.x * k, v.y * k, v.z * k};
}

} // namespace

// Clamped to ±16π first, then a turn at a time, so 2π itself stays and NaN
// comes out near 0.
f32 Wrap2Pi(f32 a) {
    constexpr f32 kTwoPi = 6.2831855f; // 0x40C90FDB
    constexpr f32 kLimit = 50.265484f; // 0x42490FDB
    f32 r = a >= -kLimit ? (a < kLimit ? a : kLimit) : -kLimit;
    if (r < 0.0f) {
        do
            r = r + kTwoPi;
        while (r < 0.0f);
    }
    while (r > kTwoPi)
        r = r + -kTwoPi;
    return r;
}

Quat ArcBetween(const Vector3f& from, const Vector3f& to) {
    f32 la = 0.0f, lb = 0.0f;
    const Vector3f a = Unit(from, la), b = Unit(to, lb);
    if (la < kEps || lb < kEps)
        return {};
    const f32 d = (b.y * a.y + b.x * a.x) + b.z * a.z;
    if (d > 0.999f)
        return {};
    if (d >= -0.999f) {
        const f32 s2 = (d + d) + 2.0f;
        const Vector3f c{b.z * a.y - b.y * a.z, b.x * a.z - b.z * a.x, b.y * a.x - b.x * a.y};
        if (s2 < kEps) {
            f32 l = 0.0f;
            const Vector3f n = Unit(c, l);
            return {n.x, n.y, n.z, 0.0f};
        }
        const f32 r = std::sqrt(s2), k = 1.0f / r;
        return {k * c.x, k * c.y, k * c.z, r * 0.5f};
    }
    // Opposite: half a turn about a perpendicular.
    Vector3f p = std::fabs(a.x) <= 0.5f ? Vector3f{0.0f, a.z, -a.y} : Vector3f{a.y, -a.x, 0.0f};
    const f32 l = std::sqrt((p.x * p.x + p.y * p.y) + p.z * p.z);
    if (l > kEps) {
        const f32 k = 1.0f / l;
        p = {k * p.x, k * p.y, k * p.z};
    }
    return {p.x, p.y, p.z, 0.0f};
}

Quat QuatFromEuler(f32 x, f32 y, f32 z) {
    // `sub_1422F0B53` for the first two pairs; the third is SinCos's.
    const auto ab = SinCos2(Wrap2Pi(z) * 0.5f, Wrap2Pi(y) * 0.5f);
    const f32 sa = ab[0], ca = ab[1], sb = ab[2], cb = ab[3];
    f32 sc = 0.0f, cc = 1.0f;
    SinCos(Wrap2Pi(x) * 0.5f, sc, cc);
    return {(cb * ca) * sc + (sb * sa) * cc, (sa * cb) * sc + (sb * ca) * cc, (sa * cb) * cc - (sb * ca) * sc,
            (cb * ca) * cc - (sb * sa) * sc};
}

namespace {

// `VectorField_AddressCoord` (0x1413923A0); false when the border mode
// leaves @p t outside [0, 1]. The game stops on any other mode.
bool AddressCoord(f32& t, i32 mode) {
    switch (mode) {
    case 0:
        t = t >= 0.0f ? std::min(t, 1.0f) : 0.0f;
        return true;
    case 1:
        if (t > 0.0f) {
            t = t - std::trunc(t);
        } else {
            const f32 n = -t;
            t = 1.0f - (n - std::trunc(n));
        }
        return true;
    case 2: return t >= 0.0f && t <= 1.0f;
    default: return false;
    }
}

} // namespace

Vector3f SampleVectorField(const VectorFieldGrid& g, Vector3f uvw, i32 mode) {
    if (!AddressCoord(uvw.x, mode) || !AddressCoord(uvw.y, mode) || !AddressCoord(uvw.z, mode))
        return {0, 0, 0};
    const f32 fx = static_cast<f32>(g.dimX - 1) * uvw.x;
    const f32 fy = static_cast<f32>(g.dimY - 1) * uvw.y;
    const f32 fz = static_cast<f32>(g.dimZ - 1) * uvw.z;
    // A NaN coordinate survives the wrap; the game then reads outside the grid.
    if (!(fx >= 0.0f && fy >= 0.0f && fz >= 0.0f))
        return {0, 0, 0};
    const i32 x0 = static_cast<i32>(fx), y0 = static_cast<i32>(fy), z0 = static_cast<i32>(fz);
    const auto next = [mode](i32 i, i32 dim) { return i + 1 > dim - 1 ? (mode == 1 ? 0 : dim - 1) : i + 1; };
    const i32 x1 = next(x0, g.dimX), y1 = next(y0, g.dimY), z1 = next(z0, g.dimZ);
    const auto at = [&](i32 x, i32 y, i32 z) { return g.samples[static_cast<usize>((z * g.dimY + y) * g.dimX + x)]; };
    const f32 tx = fx - std::trunc(fx), ty = fy - std::trunc(fy), tz = fz - std::trunc(fz);
    const auto lerp = [](const Vector3f& a, const Vector3f& b, f32 t) {
        return Vector3f{(b.x - a.x) * t + a.x, (b.y - a.y) * t + a.y, (b.z - a.z) * t + a.z};
    };
    const Vector3f b0 = lerp(lerp(at(x0, y0, z0), at(x1, y0, z0), tx), lerp(at(x0, y1, z0), at(x1, y1, z0), tx), ty);
    const Vector3f b1 = lerp(lerp(at(x0, y0, z1), at(x1, y0, z1), tx), lerp(at(x0, y1, z1), at(x1, y1, z1), tx), ty);
    return lerp(b0, b1, tz);
}

void MotionCylinder(const MotionSystem& s, const EvalCtx& c, Particle& p, Vector3f& disp, f32 dt) {
    const EmitterDesc& d = *s.desc;
    if (!(d.caps & kCapCylinder))
        return;
    Vector3f axis{0, 0, 1};
    if (!d.cylAxis.Empty()) {
        f32 l = 0.0f;
        const Vector3f v = Unit(DrawVec3(d.cylAxis, 13, p.seed, c, {0, 0, 0}), l);
        if (l > 0.0f)
            axis = v;
    }
    const Quat q = QuatMul(s.quat, ArcBetween({0, 0, 1}, axis));
    const Vector3f& o = (d.flags & 0x100000u) ? p.birthSysPos : s.pos;
    const Vector3f local = QuatRotate({-q.x, -q.y, -q.z, q.w}, {p.pos.x - o.x, p.pos.y - o.y, p.pos.z - o.z});
    const f32 lx = local.x, ly = local.y;
    const f32 l2 = ly * ly + lx * lx;
    if (l2 >= kEps) {
        const f32 l = std::sqrt(l2);
        p.cylDir = {lx, ly};
        if (l > kEps) {
            const f32 k = 1.0f / l;
            p.cylDir = {k * lx, k * ly};
        }
    }
    const f32 vel = DrawFloat(d.cylRadialVel, 11, p.seed, c, 0.0f);
    const f32 rp = DrawFloat(d.cylRadialPos, 10, p.seed, c, 0.0f);
    const f32 dr = vel * dt + (rp - p.cylRadial);
    p.cylRadial = rp;
    f32 sn = 0.0f, cs = 1.0f;
    SinCos(DrawFloat(d.cylAngleVel, 12, p.seed, c, 0.0f) * dt, sn, cs);
    const f32 mx = ((lx * cs - ly * sn) - lx) + p.cylDir.x * dr;
    const f32 my = ((ly * cs + lx * sn) - ly) + p.cylDir.y * dr;
    // Back out of the cylinder's frame: QuatRotate(q, (mx, my, 0)) as the
    // game writes it, the zero's terms dropped.
    const f32 tc = q.x * my - q.y * mx, ta = q.w * mx - q.z * my, tb = q.w * my + q.z * mx;
    const f32 x = q.y * tc - q.z * tb, y = q.z * ta - q.x * tc, z = q.x * tb - q.y * ta;
    disp = {((x + x) + mx) + disp.x, ((y + y) + my) + disp.y, (z + z) + disp.z};
}

void MotionSphere(const MotionSystem& s, const EvalCtx& c, Particle& p, Vector3f& disp, f32 dt) {
    const EmitterDesc& d = *s.desc;
    if (!(d.caps & kCapSphere))
        return;
    const Vector3f& o = (d.flags & 0x100000u) ? p.birthSysPos : s.pos;
    Vector3f v{p.pos.x - o.x, p.pos.y - o.y, p.pos.z - o.z};
    const f32 l2 = (v.y * v.y + v.x * v.x) + v.z * v.z;
    if (l2 >= kEps) {
        const f32 l = std::sqrt(l2);
        if (l > kEps) {
            const f32 k = 1.0f / l;
            v = {v.x * k, v.y * k, v.z * k};
        }
        p.sphereDir = v;
    } else {
        v = p.sphereDir;
    }
    const f32 vel = DrawFloat(d.sphereRadialVel, 15, p.seed, c, 0.0f);
    const f32 rp = DrawFloat(d.sphereRadialPos, 14, p.seed, c, 0.0f);
    const f32 dr = vel * dt + (rp - p.sphereRadial);
    p.sphereRadial = rp;
    disp = {v.x * dr + disp.x, v.y * dr + disp.y, v.z * dr + disp.z};
}

namespace {

// World and relative: the velocity path plus the position path's change,
// and the acceleration path integrated into @p accVel.
Vector3f Cartesian(const Path& velPath, i32 velK, const Path& posPath, i32 posK, const Path& accPath, i32 accK,
                   const EvalCtx& c, Particle& p, Vector3f& prev, Vector3f& accVel, f32 dt, f32& posZ) {
    Vector3f v = DrawVec3(velPath, velK, p.seed, c, {0, 0, 0});
    const Vector3f pos = DrawVec3(posPath, posK, p.seed, c, {0, 0, 0});
    if (dt > 0.0f) {
        const f32 k = 1.0f / dt;
        v = {v.x + (pos.x - prev.x) * k, v.y + (pos.y - prev.y) * k, v.z + (pos.z - prev.z) * k};
    }
    prev = pos;
    posZ = pos.z;
    const Vector3f a = DrawVec3(accPath, accK, p.seed, c, {0, 0, 0});
    accVel = {a.x * dt + accVel.x, a.y * dt + accVel.y, a.z * dt + accVel.z};
    return {(accVel.x + v.x) * dt, (accVel.y + v.y) * dt, (accVel.z + v.z) * dt};
}

} // namespace

void MotionWorld(const MotionSystem& s, const EvalCtx& c, Particle& p, Vector3f& disp, f32 dt, f32& zAcc) {
    const EmitterDesc& d = *s.desc;
    if (!(d.caps & kCapWorld))
        return;
    f32 z = 0.0f;
    const Vector3f m = Cartesian(d.worldVel, 24, d.worldPos, 23, d.worldAcc, 25, c, p, p.worldPrev, p.worldAccVel, dt, z);
    disp = {m.x + disp.x, m.y + disp.y, m.z + disp.z};
    zAcc = z + zAcc;
}

void MotionRelative(const MotionSystem& s, const EvalCtx& c, Particle& p, Vector3f& disp, f32& zAcc, f32 dt,
                    bool local) {
    const EmitterDesc& d = *s.desc;
    if (!(d.caps & kCapRelative))
        return;
    f32 z = 0.0f;
    Vector3f m = Cartesian(d.relVel, 27, d.relPos, 26, d.relAcc, 28, c, p, p.relPrev, p.relAccVel, dt, z);
    p.relTravel = {m.x + p.relTravel.x, m.y + p.relTravel.y, m.z + p.relTravel.z};
    if (!local)
        m = QuatRotate(p.birthQuat, m);
    disp = {m.x + disp.x, m.y + disp.y, m.z + disp.z};
    zAcc = z + zAcc;
}

void NoiseRegen(const MotionSystem& s, const EvalCtx& c, u32 seed, NoiseState& n) {
    if (n.period > n.timer)
        return;
    const EmitterDesc& d = *s.desc;
    const f32 freq = (d.flagsEx & 0x2000000u) ? s.noiseFreq : DrawFloat(d.noiseFrequency, 33, seed, c, 1.0f);
    n.period = freq > 0.0f ? 1.0f / freq : 3.4028235e38f;
    const f32 amp = (d.flagsEx & 0x8000000u) ? s.noiseAmp : DrawFloat(d.noiseAmplitude, 35, seed, c, 0.0f);
    Vector3f lo{-1, -1, -1}, hi{1, 1, 1};
    if (d.flagsEx & 0x10000000u) {
        lo = s.noiseLo;
        hi = s.noiseHi;
    } else if (!d.noiseRange.Empty()) {
        EvalLanes3(d.noiseRange, c, lo, hi);
    }
    n.prev = n.target;
    // Off the system's stream, and only on an axis whose range is open.
    const auto axis = [&](f32 l, f32 h) {
        const f32 span = h - l;
        if (span != 0.0f)
            l = s.rng->NextUnit() * span + l;
        return l * amp;
    };
    n.target.x = axis(lo.x, hi.x);
    n.target.y = axis(lo.y, hi.y);
    n.target.z = axis(lo.z, hi.z);
    n.timer = 0.0f;
}

void MotionNoise(const MotionSystem& s, const EvalCtx& c, u32 seed, NoiseState& n, Vector3f& disp, f32 dt,
                 bool local) {
    const EmitterDesc& d = *s.desc;
    if (!(d.caps & kCapNoise))
        return;
    n.timer = dt + n.timer;
    NoiseRegen(s, c, seed, n);
    const f32 smooth = (d.flagsEx & 0x4000000u) ? s.noiseSmooth : DrawFloat(d.noiseSmoothness, 34, seed, c, 1.0f);
    Vector3f v = n.target;
    if (!(smooth <= 0.0f)) {
        const f32 k = n.timer / (smooth * n.period);
        const f32 u = k >= 0.0f ? std::fmin(k, 1.0f) : 0.0f;
        v = {(n.target.x - n.prev.x) * u + n.prev.x, (n.target.y - n.prev.y) * u + n.prev.y,
             (n.target.z - n.prev.z) * u + n.prev.z};
    }
    Vector3f w{v.x * dt, v.y * dt, v.z * dt};
    if (!(d.flagsEx & 0x1000000u) && !local)
        w = QuatRotate(s.quat, w);
    disp = {w.x + disp.x, w.y + disp.y, w.z + disp.z};
}

void MotionVectorField(const MotionSystem& s, const EvalCtx& c, u32 seed, const Vector3f& pos, Vector3f& sample,
                       Vector3f& disp, f32 dt) {
    const VectorFieldInstance* f = s.field;
    const EmitterDesc& d = *s.desc;
    if (!f || !d.vectorField)
        return;
    const f32 mag = DrawFloat(d.vectorFieldMagScale, 53, seed, c, 1.0f);
    const Vector3f axis = DrawVec3(d.vectorFieldAxisScale, 66, seed, c, {1, 1, 1});
    // Into the field's frame, its corner at 0 and its far corner at 1.
    const Quat inv{-f->quat.x, -f->quat.y, -f->quat.z, f->quat.w};
    const Vector3f a = QuatRotate(inv, {-f->pos.x, -f->pos.y, -f->pos.z});
    const Vector3f b = QuatRotate(inv, pos);
    const Vector3f uvw{((a.x + b.x) - (f->centre.x - f->size.x * 0.5f)) / f->size.x,
                       ((a.y + b.y) - (f->centre.y - f->size.y * 0.5f)) / f->size.y,
                       ((a.z + b.z) - (f->centre.z - f->size.z * 0.5f)) / f->size.z + f->scroll};
    const Vector3f v = SampleVectorField(*d.vectorField, uvw, f->mode);
    sample = {(v.x * f->strength - sample.x) * dt + sample.x, (v.y * f->strength - sample.y) * dt + sample.y,
              (v.z * f->strength - sample.z) * dt + sample.z};
    disp = {((sample.x * mag) * axis.x) * dt + disp.x, ((sample.y * mag) * axis.y) * dt + disp.y,
            ((sample.z * mag) * axis.z) * dt + disp.z};
}

void MotionSurface(const MotionSystem& s, const EvalCtx& c, Particle& p, Vector3f& disp, f32 dt) {
    const EmitterDesc& d = *s.desc;
    if (d.shape.kind != ShapeKind::SubObject)
        return;
    Vector3f v = DrawVec3(d.surfaceVel, 68, p.seed, c, {0, 0, 0});
    const Vector3f pos = DrawVec3(d.surfacePos, 69, p.seed, c, {0, 0, 0});
    // `sub_140829550`: +Z onto the normal, +Y across it and the world's up.
    const Vector3f& n = p.normal;
    const auto across = [](const Vector3f& a) { // a x (0, 0, 1)
        return Vector3f{1.0f * a.y - 0.0f * a.z, 0.0f * a.z - 1.0f * a.x, 0.0f * a.x - 0.0f * a.y};
    };
    const Vector3f level = across(n);
    Quat q{0.0f, 0.0f, 0.0f, 1.0f};
    if (std::sqrt((level.y * level.y + level.x * level.x) + level.z * level.z) >= kEps) {
        const auto unit = [](Vector3f a) {
            const f32 l = std::sqrt((a.x * a.x + a.y * a.y) + a.z * a.z);
            if (l > kEps) {
                const f32 k = 1.0f / l;
                a = {a.x * k, a.y * k, a.z * k};
            }
            return a;
        };
        const Vector3f u = unit(n);
        const Vector3f t = unit(across(u));
        q = FrameToFrame({0, 0, 1}, {0, 1, 0}, {1, 0, 0}, u, t,
                         {t.y * u.z - t.z * u.y, t.z * u.x - t.x * u.z, t.x * u.y - t.y * u.x});
    } else if (!(n.z >= 0.0f)) {
        q = {0.0f, 1.0f, 0.0f, 0.0f};
    }
    if (dt > 0.0f) {
        const f32 k = 1.0f / dt;
        v = {v.x + (pos.x - p.surfacePrev.x) * k, v.y + (pos.y - p.surfacePrev.y) * k,
             v.z + (pos.z - p.surfacePrev.z) * k};
    }
    const Vector3f r = QuatRotate(q, {v.x * dt, v.y * dt, v.z * dt});
    const Vector3f m{0.0f + r.x, 0.0f + r.y, 0.0f + r.z};
    p.surfacePrev = pos;
    disp = {m.x + disp.x, m.y + disp.y, m.z + disp.z};
    if ((m.y * m.y + m.x * m.x) + m.z * m.z >= 1.1920929e-7f && d.facing == 19)
        p.birthQuat = q;
}

bool MotionAttractor(const MotionSystem& s, const EvalCtx& c, Particle& p, Vector3f& disp, f32 dt) {
    if (!s.attractor)
        return false;
    const EmitterDesc& d = *s.desc;
    const Attractor& a = *s.attractor;
    const Vector3f o = QuatRotate(a.quat, p.attractOff);
    const Vector3f target{o.x + a.pos.x, o.y + a.pos.y, o.z + a.pos.z};
    f32 dist = 0.0f;
    const Vector3f dir = Unit({target.x - p.pos.x, target.y - p.pos.y, target.z - p.pos.z}, dist);
    f32 step = DrawFloat(d.attractorVel, 16, p.seed, c, 0.0f) * dt;
    if (!(d.flags & 0x800000u)) {
        // The position path is the share of the way there from where it was
        // born, as its relative motion has moved that.
        const Vector3f b = QuatRotate(p.birthQuat, p.relPrev);
        const f32 y = target.y - (b.y + p.birthSysPos.y), x = target.x - (b.x + p.birthSysPos.x);
        const f32 z = target.z - (b.z + p.birthSysPos.z);
        const f32 way = std::sqrt((y * y + x * x) + z * z);
        const f32 at = DrawFloat(d.attractorPos, 17, p.seed, c, 0.0f);
        step = (step + (at - p.attractPrev)) * way;
        p.attractPrev = at;
    }
    if (d.facing == 7 || d.facing == 19) {
        const f32 t = DrawFloat(d.attractorOri, 18, p.seed, c, 0.0f);
        if (t > 0.0f)
            p.birthQuat = QuatSlerp(s.quat, a.quat, t);
    }
    if (!(dist >= step)) {
        // There this step.
        if (d.flags & 0x40u)
            return true;
        if (d.flagsEx & 1u) {
            if (!(d.flagsEx2 & 4u))
                return false;
            const Vector3f left{target.x - p.pos.x, target.y - p.pos.y, target.z - p.pos.z};
            bool land = dist < 0.0001f;
            if (!land) {
                f32 l = 0.0f;
                const Vector3f past = Unit({target.x - (dir.x * step + p.pos.x), target.y - (dir.y * step + p.pos.y),
                                            target.z - (dir.z * step + p.pos.z)},
                                           l);
                land = (past.y * dir.y + past.x * dir.x) + past.z * dir.z < 0.0f;
            }
            if (land) {
                disp = left;
                return false;
            }
        }
    }
    disp = {dir.x * step + disp.x, dir.y * step + disp.y, dir.z * step + disp.z};
    return false;
}

MotionSystem Emitter::MotionFrame() {
    MotionSystem s;
    s.desc = desc_.get();
    s.pos = pos_;
    s.quat = quat_;
    s.rng = &rng_;
    s.noiseFreq = noiseFreq_;
    s.noiseSmooth = noiseSmooth_;
    s.noiseAmp = noiseAmp_;
    s.noiseLo = noiseLo_;
    s.noiseHi = noiseHi_;
    s.field = hasField_ ? &field_ : nullptr;
    s.attractor = attracted_ ? &attractor_ : nullptr;
    return s;
}

bool Emitter::Motion(Particle& p, const EvalCtx& c, f32 dt, Vector3f& disp) {
    const MotionSystem s = MotionFrame();
    f32 zAcc = 0.0f;
    MotionCylinder(s, c, p, disp, dt);
    MotionSphere(s, c, p, disp, dt);
    MotionWorld(s, c, p, disp, dt, zAcc);
    MotionRelative(s, c, p, disp, zAcc, dt, false);
    MotionVectorField(s, c, p.seed, p.pos, p.fieldSample, disp, dt);
    MotionNoise(s, c, p.seed, p.noise, disp, dt, false);
    MotionSurface(s, c, p, disp, dt);
    return MotionAttractor(s, c, p, disp, dt);
}

void Emitter::Roll(Particle& p, const EvalCtx& c, f32 dt) {
    // `Particle_UpdateRoll` (0x140FE5530).
    const EmitterDesc& d = *desc_;
    if (!(d.caps & kCapRoll))
        return;
    f32 v = DrawFloat(d.angularVelocity, 32, p.seed, c, 0.0f);
    const f32 pos = DrawFloat(d.angularPosition, 31, p.seed, c, 0.0f);
    const f32 step = pos - p.rollPrev;
    p.rollPrev = pos;
    if (dt > 0.0f)
        v = step / dt + v;
    // Flag 0x40000000 turns it the other way when its motion (flagsEx bit
    // 31: its birth direction) runs down the camera's Y.
    if ((d.flags & 0x40000000u) && QuatRotate(view_.camera, (d.flagsEx & 0x80000000u) ? p.birthDir : p.disp).y < 0.0f)
        v = -v;
    if (v != 0.0f)
        p.roll = Wrap2Pi(v * dt + p.roll);
}

void Emitter::Orientation(Particle& p, const EvalCtx& c, f32 dt) {
    const EmitterDesc& d = *desc_;
    if (!(d.caps & kCapOrientation))
        return;
    // `Particle_UpdateOrientation` (0x140FE57B0): a turn about the axis by
    // the velocity less the position path's change, onto both orientations.
    // A drawn axis is kept; the system's frame is flag 0x400000's for the
    // first turn and flagsEx 0x400's for the second, facings 7 and 19 the
    // other way round.
    const bool invert = d.facing == 7 || d.facing == 19;
    const auto unit = [](const Quat& q) {
        const f32 k = 1.0f / std::sqrt((q.w * q.w + q.z * q.z) + (q.x * q.x + q.y * q.y));
        return Quat{q.x * k, q.y * k, q.z * k, q.w * k};
    };
    auto turn = [&](bool draw, const Path& axisPath, i32 axisK, Vector3f& stored, bool sysFrame, const Path& velPath,
                    i32 velK, const Path& posPath, i32 posK, f32& prev) {
        Vector3f axis = stored;
        if (draw && !axisPath.Empty()) {
            f32 l = 0.0f;
            const Vector3f u = Unit(DrawVec3(axisPath, axisK, p.seed, c, {0, 0, 0}), l);
            if (l > 0.0f)
                axis = stored = u;
        }
        if (sysFrame != invert)
            axis = QuatRotate(quat_, axis);
        f32 v = DrawFloat(velPath, velK, p.seed, c, 0.0f);
        const f32 pos = DrawFloat(posPath, posK, p.seed, c, 0.0f);
        if (dt > 0.0f)
            v = v + (prev - pos) / dt;
        prev = pos;
        f32 s = 0.0f, k = 1.0f;
        SinCos((v * dt) * 0.5f, s, k);
        const Quat dq{s * axis.x, s * axis.y, s * axis.z, k};
        p.orient2 = unit(QuatMul(dq, p.orient2));
        p.orient = unit(QuatMul(dq, p.orient));
    };
    turn((d.caps & kCapAxis) != 0, d.orientAxis, 29, p.axis, (d.flags & 0x400000u) != 0, d.orientVelocity, 19,
         d.orientPosition, 21, p.orientPrev);
    if (d.flagsEx & 0x800u)
        turn((d.caps & kCapAxis2) != 0, d.orientAxis2, 30, p.axis2, (d.flagsEx & 0x400u) != 0, d.orientVelocity2, 20,
             d.orientPosition2, 22, p.orientPrev2);
}

} // namespace whiteout::flakes::renderer::particle::d4
