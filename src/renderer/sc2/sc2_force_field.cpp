#include "renderer/sc2/sc2_force_field.h"

#include "renderer/sc2/sc2_element.h"

#include <cmath>

namespace whiteout::flakes::renderer::sc2 {

namespace {

// The kernel's own constants: 0.5 and -0.5 are `xmmword_103BC8C00` lanes 0 and
// 3, -3 is `dword_103C472C0`; the cone vortex's are `dword_103C29EE0/EE4`,
// `dword_103AAD5F4` and the double at `qword_103C06360`.
constexpr f32 kHalf = 0.5f;
constexpr f32 kVortexDotLow = 0.82103199f;
constexpr f32 kVortexDotHigh = 1.1108079f;
constexpr f32 kVortexBlendRate = 3.0f;
constexpr f64 kVortexMinCrossSq = 0.0001;

/// One `rsqrtss` and the engine's Newton step, with the two partial products
/// the LENGTH spelling reuses: `inv = (r·−0.5)·t`, `len = t·(vr·−0.5)`.
struct Root {
    f32 vr = 0.0f;
    f32 t = 0.0f;
    f32 inv = 0.0f;
};

Root Rsqrt(f32 v, RsqrtSeedFn seed) {
    const f32 r = seed(v);
    Root q;
    q.vr = v * r;
    q.t = q.vr * r + -3.0f;
    q.inv = (r * -0.5f) * q.t;
    return q;
}

/// The length a root gives, masked to zero at a zero square as `cmpeqss` /
/// `andnps` mask it (a NaN square stays NaN).
f32 MaskedLength(f32 sq, const Root& q) {
    return sq == 0.0f ? 0.0f : q.t * (q.vr * -0.5f);
}

void ScaleVelocity(Vector3f& v, f32 g, f32 im, f32 dt, f32 s) {
    const f32 fac = g * (1.0f - (im * dt) * s);
    v = {v.x * fac, v.y * fac, fac * v.z};
}

void AddScaled(Vector3f& acc, const Vector3f& a, f32 k) {
    acc = {a.x * k + acc.x, a.y * k + acc.y, k * a.z + acc.z};
}

/// `(m10·dy − dz·m9, m8·dz − dx·m10, dx·m9 − m8·dy)`: the offset crossed with
/// the field's WORLD z row, unnormalised — the row the vortex spins about.
Vector3f CrossRow2(const std::array<f32, 16>& m, f32 dx, f32 dy, f32 dz) {
    return {m[10] * dy - dz * m[9], m[8] * dz - dx * m[10], dx * m[9] - m[8] * dy};
}

/// The square `(z² + x²) + y²` both vortex normalises take, and the normalise.
void NormalizeZxy(Vector3f& c, RsqrtSeedFn seed) {
    const f32 sq = (c.z * c.z + c.x * c.x) + c.y * c.y;
    if (sq > 0.0f) {
        const f32 inv = Rsqrt(sq, seed).inv;
        c = {c.x * inv, c.y * inv, c.z * inv};
    }
}

/// The sphere and hemisphere vortex: a step of `strength` along the tangent,
/// pulled back to the radius the element had, and the velocity that lands it
/// there in one `dt`.
void RoundVortex(const std::array<f32, 16>& m, const Vector3f& c, const Vector3f& p, f32 dx,
                 f32 dy, f32 dz, f32 d2, f32 s, f32 dt, Vector3f& v, RsqrtSeedFn seed) {
    Vector3f t = CrossRow2(m, dx, dy, dz);
    NormalizeZxy(t, seed);
    Vector3f q{(s * t.x + p.x) - c.x, (s * t.y + p.y) - c.y, (t.z * s + p.z) - c.z};
    NormalizeZxy(q, seed);
    const f32 len = MaskedLength(d2, Rsqrt(d2, seed));
    const f32 idt = 1.0f / dt;
    v = {((q.x * len) + c.x - p.x) * idt, ((q.y * len) + c.y - p.y) * idt,
         idt * ((len * q.z) + c.z - p.z)};
}

void SphereKernel(const CollectedField& cf, const Vector3f& p, Vector3f& v, Vector3f& acc,
                  f32 dt, f32 im, RsqrtSeedFn seed) {
    const ForceFieldInstance& f = *cf.field;
    const std::array<f32, 16>& m = f.world;
    const Vector3f& c = cf.position;
    const f32 dx = p.x - c.x, dy = p.y - c.y, dz = p.z - c.z;
    const bool bounded = (f.flags & kForceUnbounded) == 0;
    const f32 d2 = dz * dz + (dy * dy + dx * dx);
    f32 g = 1.0f;
    if ((f.flags & kForceHeightGradient) != 0)
        g = (1.0f - (dz * m[10] + (m[9] * dy + m[8] * dx)) / f.width) * kHalf;

    switch (static_cast<ForceKind>(f.type)) {
    case ForceKind::Directional:
        if (bounded && d2 > cf.widthSq)
            return;
        AddScaled(acc, cf.direction, g * im);
        return;
    case ForceKind::Vortex:
        if (bounded && d2 > cf.widthSq)
            return;
        RoundVortex(m, c, p, dx, dy, dz, d2, f.strength, dt, v, seed);
        acc = {0.0f, 0.0f, 0.0f};
        return;
    case ForceKind::Drag:
        if (bounded && d2 > cf.widthSq)
            return;
        ScaleVelocity(v, g, im, dt, f.strength);
        return;
    default:
        break;
    }
    // Radial, measured against the width itself rather than the record's
    // square, and only this kind refuses an element sitting on the origin.
    if (bounded && (d2 > f.width * f.width || !(d2 > 0.0f)))
        return;
    const Root q = Rsqrt(d2, seed);
    const Vector3f n{dx * q.inv, dy * q.inv, q.inv * dz};
    if ((f.flags & kForceFalloff) != 0) {
        const f32 fo = (1.0f - MaskedLength(d2, q) / f.width) * f.strength;
        const f32 kk = g * im;
        acc = {(n.x * kk) * fo + acc.x, (n.y * kk) * fo + acc.y, (kk * n.z) * fo + acc.z};
        return;
    }
    AddScaled(acc, n, (f.strength * im) * g);
}

void CylinderKernel(const CollectedField& cf, const Vector3f& p, Vector3f& v, Vector3f& acc,
                    f32 dt, f32 im, RsqrtSeedFn seed) {
    const ForceFieldInstance& f = *cf.field;
    const std::array<f32, 16>& m = f.world;
    const Vector3f& a = cf.direction;
    const Vector3f& c = cf.position; // the base
    const f32 dx = p.x - c.x, dy = p.y - c.y, dz = p.z - c.z;
    const f32 along = a.z * dz + (a.y * dy + a.x * dx);
    if (!(along >= 0.0f))
        return;
    const Vector3f onAxis{a.x * along, a.y * along, a.z * along};
    if ((f.flags & kForceUnbounded) == 0) {
        const Vector3f& t = cf.top;
        if ((p.z - t.z) * a.z + ((p.y - t.y) * a.y + (p.x - t.x) * a.x) > 0.0f)
            return;
        const f32 ex = dx - onAxis.x, ey = dy - onAxis.y, ez = dz - onAxis.z;
        if ((ez * ez + ex * ex) + ey * ey > cf.widthSq)
            return;
    }
    f32 g = 1.0f;
    if ((f.flags & kForceHeightGradient) != 0)
        g = 1.0f - along / f.height;
    const f32 s = f.strength;

    switch (static_cast<ForceKind>(f.type)) {
    case ForceKind::Directional:
        AddScaled(acc, a, (s * im) * g);
        return;
    case ForceKind::Drag:
        ScaleVelocity(v, g, im, dt, s);
        return;
    case ForceKind::Vortex: {
        // About the axis point beside the element, not the base.
        const f32 px = c.x + onAxis.x, py = c.y + onAxis.y, pz = c.z + onAxis.z;
        const f32 ex = p.x - px, ey = p.y - py, ez = p.z - pz;
        Vector3f t = CrossRow2(m, ex, ey, ez);
        NormalizeZxy(t, seed);
        const f32 sx = t.x * s, sy = t.y * s, sz = t.z * s;
        Vector3f q{sx + (p.x - px), p.y + (sy - py), (sz - pz) + p.z};
        NormalizeZxy(q, seed);
        const f32 r2 = ez * ez + (ey * ey + ex * ex);
        const f32 len = MaskedLength(r2, Rsqrt(r2, seed));
        const f32 idt = 1.0f / dt;
        v = {((q.x * len) + px - p.x) * idt, ((q.y * len) + py - p.y) * idt,
             idt * ((len * q.z) + pz - p.z)};
        return;
    }
    default:
        break;
    }
    // Radial from the BASE, with no guard for an element sitting on it.
    const f32 d2 = dz * dz + (dy * dy + dx * dx);
    const Root q = Rsqrt(d2, seed);
    const Vector3f n{dx * q.inv, dy * q.inv, q.inv * dz};
    if ((f.flags & kForceFalloff) != 0) {
        const f32 fo = (1.0f - MaskedLength(d2, q) / f.width) * s;
        const f32 kk = g * im;
        acc = {(n.x * kk) * fo + acc.x, (n.y * kk) * fo + acc.y, (kk * n.z) * fo + acc.z};
        return;
    }
    AddScaled(acc, n, (s * im) * g);
}

void BoxKernel(const CollectedField& cf, const Vector3f& p, Vector3f& v, Vector3f& acc, f32 dt,
               f32 im, RsqrtSeedFn seed) {
    const ForceFieldInstance& f = *cf.field;
    const std::array<f32, 16>& m = f.world;
    const Vector3f& c = cf.position;
    const f32 dx = p.x - c.x, dy = p.y - c.y, dz = p.z - c.z;
    // Through the field's own rows, unnormalised: a scaled bone scales the box.
    const f32 up = m[10] * dz + (m[9] * dy + m[8] * dx);
    if ((f.flags & kForceUnbounded) == 0) {
        if (std::fabs(up) > f.height)
            return;
        if (std::fabs(m[2] * dz + (m[1] * dy + m[0] * dx)) > kHalf * f.width)
            return;
        if (std::fabs(m[6] * dz + (m[5] * dy + m[4] * dx)) > f.length)
            return;
    }
    f32 g = 1.0f;
    if ((f.flags & kForceHeightGradient) != 0)
        g = (1.0f - up / f.height) * kHalf;
    const f32 s = f.strength;

    switch (static_cast<ForceKind>(f.type)) {
    case ForceKind::Directional:
        AddScaled(acc, cf.direction, g * im);
        return;
    case ForceKind::Drag:
        ScaleVelocity(v, g, im, dt, s);
        return;
    default:
        break; // a box vortex pushes as a radial field does
    }
    const f32 d2 = dz * dz + (dy * dy + dx * dx);
    const Root q = Rsqrt(d2, seed);
    const Vector3f n{dx * q.inv, q.inv * dy, q.inv * dz};
    if ((f.flags & kForceFalloff) != 0) {
        // The one falloff that stops at nothing rather than turning round.
        f32 fo = 1.0f - MaskedLength(d2, q) / f.width;
        fo = (fo > 0.0f ? fo : 0.0f) * s;
        const f32 kk = g * im;
        acc = {(n.x * kk) * fo + acc.x, (n.y * kk) * fo + acc.y, (kk * n.z) * fo + acc.z};
        return;
    }
    AddScaled(acc, n, (s * im) * g);
}

void HemisphereKernel(const CollectedField& cf, const Vector3f& p, Vector3f& v, Vector3f& acc,
                      f32 dt, f32 im, RsqrtSeedFn seed) {
    const ForceFieldInstance& f = *cf.field;
    const Vector3f& a = cf.direction;
    const Vector3f& c = cf.position;
    const f32 dx = p.x - c.x, dy = p.y - c.y, dz = p.z - c.z;
    const bool bounded = (f.flags & kForceUnbounded) == 0;
    const f32 d2 = dz * dz + (dy * dy + dx * dx);
    if (bounded && d2 > cf.widthSq)
        return;
    const f32 along = a.z * dz + (a.y * dy + a.x * dx);
    if (bounded && !(along >= 0.0f))
        return;
    f32 g = 1.0f;
    if ((f.flags & kForceHeightGradient) != 0)
        g = 1.0f - along / f.width;
    const f32 s = f.strength;

    switch (static_cast<ForceKind>(f.type)) {
    case ForceKind::Directional:
        AddScaled(acc, a, (s * im) * g);
        return;
    case ForceKind::Vortex:
        // The sphere's vortex, without its reset of the accumulator.
        RoundVortex(f.world, c, p, dx, dy, dz, d2, s, dt, v, seed);
        return;
    case ForceKind::Drag:
        ScaleVelocity(v, g, im, dt, s);
        return;
    default:
        break;
    }
    const Root q = Rsqrt(d2, seed);
    const Vector3f n{dx * q.inv, q.inv * dy, q.inv * dz};
    if ((f.flags & kForceFalloff) != 0) {
        const f32 fo = (1.0f - MaskedLength(d2, q) / f.width) * s;
        const f32 kk = g * im;
        acc = {(n.x * kk) * fo + acc.x, (n.y * kk) * fo + acc.y, (kk * n.z) * fo + acc.z};
        return;
    }
    AddScaled(acc, n, (s * im) * g);
}

void ConeKernel(const CollectedField& cf, const Vector3f& p, Vector3f& v, Vector3f& acc, f32 dt,
                f32 im, RsqrtSeedFn seed) {
    const ForceFieldInstance& f = *cf.field;
    const Vector3f& a = cf.direction;
    const Vector3f& c = cf.position;
    const f32 dx = p.x - c.x, dy = p.y - c.y, dz = p.z - c.z;
    const bool bounded = (f.flags & kForceUnbounded) == 0;
    const f32 d2 = dz * dz + (dy * dy + dx * dx);
    if (bounded && d2 > cf.widthSq)
        return;
    const Root q = Rsqrt(d2, seed);
    const f32 along = a.z * dz + (a.y * dy + a.x * dx);
    // The height is the cosine of the half angle.
    if (!(along * q.inv > f.height) && bounded)
        return;
    f32 g = 1.0f;
    if ((f.flags & kForceHeightGradient) != 0)
        g = 1.0f - 1.0f / (q.inv * f.width);
    const f32 s = f.strength;

    switch (static_cast<ForceKind>(f.type)) {
    case ForceKind::Directional:
        AddScaled(acc, a, (s * im) * g);
        return;
    case ForceKind::Drag:
        ScaleVelocity(v, g, im, dt, s);
        return;
    case ForceKind::Vortex: {
        // A Rodrigues turn of the offset about the axis, by an angle that
        // grows as the element nears it, taken outright when it agrees with
        // the velocity and blended in by `|3·k/r|` when it does not.
        const Vector3f cr{a.z * dy - a.y * dz, a.x * dz - a.z * dx, a.y * dx - a.x * dy};
        const f32 c2 = cr.z * cr.z + (cr.y * cr.y + cr.x * cr.x);
        f32 n = 1.0f;
        if (static_cast<f64>(c2) > kVortexMinCrossSq)
            n = Rsqrt(c2, seed).inv;
        const f32 k = (s * im) * g;
        // `__sincosf_stret`, rounded once from the double as the oracle models it.
        const f32 angle = n * k;
        const f32 sn = static_cast<f32>(std::sin(static_cast<f64>(angle)));
        const f32 cs = static_cast<f32>(std::cos(static_cast<f64>(angle)));
        const f32 alc = along * (1.0f - cs);
        const f32 rx = ((cr.x * sn - dx) + cs * dx) + a.x * alc;
        const f32 ry = ((cr.y * sn - dy) + cs * dy) + a.y * alc;
        const f32 rz = ((cr.z * sn - dz) + cs * dz) + alc * a.z;
        const f32 idt = 1.0f / dt;
        const Vector3f w{rx * idt, ry * idt, idt * rz};
        const f32 dot = w.z * v.z + (w.y * v.y + w.x * v.x);
        const f32 w2 = w.z * w.z + (w.y * w.y + w.x * w.x);
        if (dot > kVortexDotLow * w2 && !(dot >= w2 * kVortexDotHigh)) {
            v = w;
            return;
        }
        f32 t = std::fabs((k * kVortexBlendRate) * n);
        t = t < 1.0f ? t : 1.0f;
        const f32 keep = 1.0f - t;
        v = {v.x * keep + w.x * t, v.y * keep + w.y * t, keep * v.z + w.z * t};
        return;
    }
    default:
        break;
    }
    const Vector3f n{dx * q.inv, dy * q.inv, dz * q.inv};
    if ((f.flags & kForceFalloff) != 0) {
        const f32 fo = (1.0f - MaskedLength(d2, q) / f.width) * s;
        acc = {((n.x * im) * fo) * g + acc.x, ((n.y * im) * fo) * g + acc.y,
               ((n.z * im) * fo) * g + acc.z};
        return;
    }
    const f32 k = s * im;
    acc = {(n.x * k) * g + acc.x, (n.y * k) * g + acc.y, (k * n.z) * g + acc.z};
}

/// `normalize(row 2)` as the collection takes it: `((z² + y²) + x²)`.
Vector3f UnitRow2(const std::array<f32, 16>& m, RsqrtSeedFn seed) {
    const f32 sq = (m[10] * m[10] + m[9] * m[9]) + m[8] * m[8];
    const f32 inv = Rsqrt(sq, seed).inv;
    return {m[8] * inv, m[9] * inv, inv * m[10]};
}

} // namespace

void MoveFieldsToEmitterSpace(CollectedFields& fields, const std::array<f32, 16>& emitterWorld) {
    if (fields.count == 0)
        return;
    const std::array<f32, 16> r = Mat4Inverse(emitterWorld);
    for (u32 i = 0; i < fields.count; ++i) {
        CollectedField& cf = fields.fields[i];
        const Vector3f p = cf.position;
        cf.position = {(p.z * r[8] + p.y * r[4]) + (p.x * r[0] + r[12]),
                       (p.z * r[9] + p.y * r[5]) + (p.x * r[1] + r[13]),
                       (p.z * r[10] + p.y * r[6]) + (p.x * r[2] + r[14])};
        // Only a Directional field's axis moves: every other kind keeps
        // reading a world axis against an emitter-space offset, and no
        // cylinder's top moves at all.
        if (cf.field->type != static_cast<u32>(ForceKind::Directional))
            continue;
        const Vector3f d = cf.direction;
        cf.direction = {d.z * r[8] + (d.y * r[4] + d.x * r[0]),
                        d.z * r[9] + (d.y * r[5] + d.x * r[1]),
                        d.z * r[10] + (d.y * r[6] + d.x * r[2])};
    }
}

void CollectForceFields(std::span<const ForceFieldInstance* const> local,
                        std::span<const ForceFieldInstance* const> world, u32 mask,
                        bool worldSearch, const Vector3f& pos,
                        const std::array<f32, 16>* targetMatrix, CollectedFields& out,
                        RsqrtSeedFn seed) {
    out.count = 0;
    for (const ForceFieldInstance* f : local) {
        if (out.count >= kMaxCollectedFields)
            break;
        // Strictly outside the epsilon either way; a NaN strength passes.
        const f32 s = f->strength;
        if ((!(kForceStrengthEpsilon >= s) || s < -kForceStrengthEpsilon) && (mask & f->channels) != 0)
            out.fields[out.count++].field = f;
    }
    if (worldSearch) {
        for (const ForceFieldInstance* f : world) {
            if ((mask & f->channels) == 0)
                continue;
            bool listed = false;
            for (u32 j = 0; j < out.count && !listed; ++j)
                listed = out.fields[j].field == f;
            if (listed)
                continue;
            if (out.count >= kMaxCollectedFields)
                break;
            const f32 dx = f->world[12] - pos.x, dy = f->world[13] - pos.y,
                      dz = f->world[14] - pos.z;
            const f32 reach = f->width + kWorldFieldReach;
            if (dz * dz + (dy * dy + dx * dx) >= reach * reach)
                continue;
            // An EQUALITY with the epsilon, not the local list's band: a world
            // field of zero strength is collected.
            if (f->strength == kForceStrengthEpsilon || f->strength != f->strength)
                continue;
            out.fields[out.count++].field = f;
        }
    }

    for (u32 i = 0; i < out.count; ++i) {
        CollectedField& cf = out.fields[i];
        const ForceFieldInstance& f = *cf.field;
        const std::array<f32, 16>& m = f.world;
        cf.position = {m[12], m[13], m[14]};
        cf.widthSq = f.width * f.width;
        switch (static_cast<ForceVolume>(f.shape)) {
        case ForceVolume::Sphere:
            if (f.type != static_cast<u32>(ForceKind::Directional))
                break;
            [[fallthrough]];
        case ForceVolume::Box: {
            const f32 sq = (m[10] * m[10] + m[9] * m[9]) + m[8] * m[8];
            const f32 inv = Rsqrt(sq, seed).inv;
            const f32 s = f.strength;
            cf.direction = {(m[8] * s) * inv, (m[9] * s) * inv, (m[10] * s) * inv};
            break;
        }
        case ForceVolume::Hemisphere:
        case ForceVolume::Cone:
            cf.direction = UnitRow2(m, seed);
            break;
        case ForceVolume::Cylinder: {
            cf.direction = UnitRow2(m, seed);
            const f32 h = f.height;
            const Vector3f hd{cf.direction.x * h, cf.direction.y * h, cf.direction.z * h};
            const Vector3f o = cf.position;
            cf.top = {o.x + hd.x, o.y + hd.y, o.z + hd.z};
            cf.position = {o.x - hd.x, o.y - hd.y, o.z - hd.z};
            break;
        }
        }
    }
    if (targetMatrix != nullptr)
        MoveFieldsToEmitterSpace(out, *targetMatrix);
}

void ForceFieldScene::Set(u32 owner, std::span<const ForceFieldInstance> fields) {
    if (fields.empty()) {
        owned_.erase(owner);
        return;
    }
    owned_[owner].assign(fields.begin(), fields.end());
}

void ForceFieldScene::Remove(u32 owner) {
    owned_.erase(owner);
}

void ForceFieldScene::Clear() {
    owned_.clear();
    world_.clear();
}

void ForceFieldScene::Rebuild() {
    world_.clear();
    for (const auto& [owner, fields] : owned_)
        for (const ForceFieldInstance& f : fields)
            world_.push_back(&f);
}

std::span<const ForceFieldInstance> ForceFieldScene::Owned(u32 owner) const {
    const auto it = owned_.find(owner);
    if (it == owned_.end())
        return {};
    return it->second;
}

void ApplyForceField(const CollectedField& cf, const Vector3f& pos, Vector3f& vel, Vector3f& accum,
                     f32 dt, f32 invMass, RsqrtSeedFn seed) {
    if (cf.field == nullptr || (cf.field->flags & kForceAffectsParticles) == 0)
        return;
    switch (static_cast<ForceVolume>(cf.field->shape)) {
    case ForceVolume::Sphere:
        SphereKernel(cf, pos, vel, accum, dt, invMass, seed);
        break;
    case ForceVolume::Cylinder:
        CylinderKernel(cf, pos, vel, accum, dt, invMass, seed);
        break;
    case ForceVolume::Box:
        BoxKernel(cf, pos, vel, accum, dt, invMass, seed);
        break;
    case ForceVolume::Hemisphere:
        HemisphereKernel(cf, pos, vel, accum, dt, invMass, seed);
        break;
    case ForceVolume::Cone:
        ConeKernel(cf, pos, vel, accum, dt, invMass, seed);
        break;
    }
}

} // namespace whiteout::flakes::renderer::sc2
