// `ParticleSystem_ApplyFacing_q` (0x140FEA050), its helpers and `Quat_Slerp`,
// in the game's order of operations (tests/d4_particle_oracle_test.cpp). The
// axes are the game's constants, multiplied rather than folded, so a zero's
// sign comes out as the game's.
#include "renderer/particle/d4/d4_emitter.h"

#include <array>
#include <bit>
#include <cmath>

namespace whiteout::flakes::renderer::particle::d4 {

namespace {

constexpr f32 kPi = 3.1415927f;
constexpr f32 kHalfPi = 1.5707964f;
constexpr f32 kEps = 0.000001f;
constexpr f32 kTiny = std::bit_cast<f32>(0x2B8CBCCCu); // 1e-12
constexpr Vector3f kX{1, 0, 0}, kY{0, 1, 0}, kZ{0, 0, 1};

/// Three rows, the images of X, Y and Z.
using Mat3 = std::array<f32, 9>;

Mat3 Rows(const Vector3f& a, const Vector3f& b, const Vector3f& c) {
    return {a.x, a.y, a.z, b.x, b.y, b.z, c.x, c.y, c.z};
}

// sub_1406FA110: scaled by the reciprocal length; left alone at 1e-6.
void Normalize(Vector3f& v) {
    const f32 l = std::sqrt((v.x * v.x + v.y * v.y) + v.z * v.z);
    if (!(l > kEps))
        return;
    const f32 k = 1.0f / l;
    v = {v.x * k, v.y * k, v.z * k};
}

// `Math_AcosApprox` (0x1419B90A0): x clamped into [0, 1].
f32 AcosApprox(f32 x) {
    const f32 c = x >= 0.0f ? (x < 1.0f ? x : 1.0f) : 0.0f;
    const f32 s = std::sqrt(1.0f - c);
    f32 p = std::bit_cast<f32>(0x3D981627u) - c * std::bit_cast<f32>(0x3C996E30u);
    p = p * c - std::bit_cast<f32>(0x3E593484u);
    p = p * c + std::bit_cast<f32>(0x3FC90DA4u);
    return s * p;
}

// 0x1419B9190: an odd polynomial in y / x, or in its reciprocal past 1,
// wrapped into [0, 2π); straight up or down when |x| <= 1e-6, unwrapped.
f32 Atan2(f32 y, f32 x) {
    if (!(std::fabs(x) > kEps))
        return y > 0.0f ? kHalfPi : std::bit_cast<f32>(0x4096CBE4u);
    const auto poly = [](f32 r) {
        const f32 r2 = r * r;
        f32 p = r2 * std::bit_cast<f32>(0x3CAAAE5Fu) - std::bit_cast<f32>(0x3DAE5A36u);
        p = p * r2 + std::bit_cast<f32>(0x3E3876E2u);
        p = p * r2 - std::bit_cast<f32>(0x3EA91D04u);
        p = p * r2 + std::bit_cast<f32>(0x3F7FF738u);
        return p * r;
    };
    const f32 t = y / x;
    f32 a;
    if (t > 1.0f)
        a = kHalfPi - poly(1.0f / t);
    else if (t >= -1.0f)
        a = poly(t);
    else
        a = -kHalfPi - poly(1.0f / t);
    if (!(x >= 0.0f))
        a += -kPi;
    return Wrap2Pi(a);
}

// `Quat_FromMatrix3_q` (0x1407CFAB0): off the largest of w, x, y, z, then
// scaled to unit length.
Quat QuatFromBasis(const Mat3& m) {
    Quat q;
    const f32 t = (m[0] + m[4]) + (m[8] + 1.0f);
    if (t >= 1.0f) {
        q = {m[5] - m[7], m[6] - m[2], m[1] - m[3], t};
    } else if (m[0] >= m[4] && m[0] >= m[8]) {
        q = {((m[0] - m[4]) - m[8]) + 1.0f, m[3] + m[1], m[6] + m[2], m[5] - m[7]};
    } else if (m[4] >= m[0] && m[4] >= m[8]) {
        q = {m[3] + m[1], ((m[4] - m[8]) - m[0]) + 1.0f, m[7] + m[5], m[6] - m[2]};
    } else {
        q = {m[6] + m[2], m[7] + m[5], ((m[8] - m[0]) - m[4]) + 1.0f, m[1] - m[3]};
    }
    const f32 k = 1.0f / std::sqrt((q.w * q.w + q.z * q.z) + (q.x * q.x + q.y * q.y));
    return {q.x * k, q.y * k, q.z * k, q.w * k};
}

// `Quat_ToMatrix3_q` (0x140FE1910).
Mat3 QuatToBasis(const Quat& q) {
    const f32 xx = q.x * q.x + q.x * q.x, yy = q.y * q.y + q.y * q.y, zz = q.z * q.z + q.z * q.z;
    const f32 yx = q.y * q.x, wz = q.w * q.z, zx = q.z * q.x, wy = q.w * q.y, wx = q.w * q.x, zy = q.z * q.y;
    return {1.0f - (yy + zz),           (yx + yx) + (wz + wz),     (zx - wy) + (zx - wy),
            (yx - wz) + (yx - wz),       1.0f - (zz + xx),          (wx + wx) + (zy + zy),
            (zx + zx) + (wy + wy),       (zy - wx) + (zy - wx),     1.0f - (yy + xx)};
}

// `Mat3_Multiply_q` (0x1407CF890).
Mat3 Mul(const Mat3& a, const Mat3& b) {
    Mat3 o{};
    for (usize i = 0; i < 3; ++i)
        for (usize j = 0; j < 3; ++j)
            o[i * 3 + j] = (a[i * 3] * b[j] + a[i * 3 + 1] * b[3 + j]) + a[i * 3 + 2] * b[6 + j];
    return o;
}

// `Quat_FrameToFrame_q` (0x1407CFC50): the turn taking frame A (rows a0..a2)
// onto B, through A's inverse by cofactors; A taken as the identity when its
// determinant is within 1e-6 of 0.
Quat FrameToFrame(const Vector3f& a0, const Vector3f& a1, const Vector3f& a2, const Vector3f& b0,
                  const Vector3f& b1, const Vector3f& b2) {
    const Mat3 a = Rows(a0, a1, a2);
    const f32 det = (((((a[4] * a[0]) * a[8] - (a[5] * a[0]) * a[7]) + (a[5] * a[1]) * a[6]) - (a[3] * a[1]) * a[8]) +
                     (a[3] * a[2]) * a[7]) -
                    (a[4] * a[2]) * a[6];
    Mat3 inv{1, 0, 0, 0, 1, 0, 0, 0, 1};
    if (std::fabs(det) > kEps) {
        const f32 k = 1.0f / det;
        inv = {(a[8] * a[4] - a[7] * a[5]) * k, (a[7] * a[2] - a[8] * a[1]) * k, (a[5] * a[1] - a[4] * a[2]) * k,
               (a[6] * a[5] - a[8] * a[3]) * k, (a[8] * a[0] - a[6] * a[2]) * k, (a[3] * a[2] - a[5] * a[0]) * k,
               (a[7] * a[3] - a[6] * a[4]) * k, (a[6] * a[1] - a[7] * a[0]) * k, (a[4] * a[0] - a[3] * a[1]) * k};
    }
    return QuatFromBasis(Mul(inv, Rows(b0, b1, b2)));
}

// 0x140FE8F20: @p a normalised if it has a length, else @p b as it is, else +X.
Vector3f PickDir(const Vector3f& a, const Vector3f& b) {
    if ((a.x * a.x + a.y * a.y) + a.z * a.z >= kTiny) {
        Vector3f v = a;
        Normalize(v);
        return v;
    }
    if ((b.x * b.x + b.y * b.y) + b.z * b.z >= kTiny)
        return b;
    return kX;
}

// The level pick inlined in 0x140FE8FC0 and 0x140FE9250: the first of a.xy
// and b.xy with a length, normalised in the plane, else +X.
Vector3f FlatDir(const Vector3f& a, const Vector3f& b) {
    const Vector3f* s = a.y * a.y + a.x * a.x >= kTiny ? &a : b.y * b.y + b.x * b.x >= kTiny ? &b : nullptr;
    if (!s)
        return kX;
    f32 x = s->x, y = s->y;
    const f32 l = std::sqrt(x * x + y * y);
    if (l > kEps) {
        const f32 k = 1.0f / l;
        x *= k;
        y *= k;
    }
    return {x, y, 0.0f};
}

// 0x140FE8BF0, facing 0 in an actor's frame: the eye's frame turned by the
// spin, its X reversed to face the eye, Y and Z rebuilt about it.
Quat CameraActor(const Quat& view, const Quat& spin) {
    const Quat t = QuatMul(view, spin);
    const Vector3f rx = QuatRotate(t, kX), rz = QuatRotate(t, kZ);
    const Vector3f n{-rx.x, -rx.y, -rx.z};
    const Vector3f y{n.z * rz.y - n.y * rz.z, n.x * rz.z - n.z * rz.x, n.y * rz.x - n.x * rz.y};
    const Vector3f w{y.z * n.y - y.y * n.z, y.x * n.z - y.z * n.x, y.y * n.x - y.x * n.y};
    return QuatFromBasis(Rows(n, y, w));
}

// 0x140FE8FC0: X along the direction, Y level across it, then the spin.
// Nothing is written when the direction is vertical.
void AlongDir(const Vector3f& a, const Vector3f& b, bool flat, const Quat& spin, Quat& out) {
    const Vector3f v = flat ? FlatDir(a, b) : PickDir(a, b);
    const Vector3f c{v.z * kZ.y - v.y * kZ.z, v.x * kZ.z - v.z * kZ.x, v.y * kZ.x - v.x * kZ.y};
    const f32 l2 = (c.y * c.y + c.x * c.x) + c.z * c.z;
    if (!(l2 >= kTiny))
        return;
    const f32 k = 1.0f / std::sqrt(l2);
    const Vector3f w{k * c.x, k * c.y, k * c.z};
    const Vector3f u{w.z * v.y - w.y * v.z, w.x * v.z - w.z * v.x, w.y * v.x - w.x * v.y};
    out = QuatMul(FrameToFrame(kX, kY, kZ, v, w, u), spin);
}

// 0x140FE9250: a quad's Y along the direction, turned about it to the eye;
// an actor takes 0x140FE8FC0.
void AlongDirToView(bool actor, const Vector3f& a, const Vector3f& b, const Vector3f& forward, bool flat,
                    const Quat& spin, Quat& out) {
    if (actor) {
        AlongDir(a, b, flat, spin, out);
        return;
    }
    const Vector3f d = flat ? FlatDir(a, b) : PickDir(a, b);
    const Vector3f n{-forward.x, -forward.y, -forward.z};
    Vector3f c{n.y * d.z - n.z * d.y, n.z * d.x - n.x * d.z, n.x * d.y - n.y * d.x};
    const f32 l = std::sqrt((c.y * c.y + c.x * c.x) + c.z * c.z);
    if (l > kEps) {
        const f32 k = 1.0f / l;
        c = {c.x * k, c.y * k, c.z * k};
    }
    const Vector3f r{c.z * d.y - c.y * d.z, c.x * d.z - c.z * d.x, c.y * d.x - c.x * d.y};
    out = QuatMul(QuatFromBasis(Rows({-c.x, -c.y, -c.z}, d, r)), spin);
}

// 0x140FE9500: facing along the direction (a quad's Z, an actor's X), the
// other axes level. Nothing is written when the direction is vertical.
void PlaneDir(bool actor, const Vector3f& a, const Vector3f& b, const Quat& spin, Quat& out) {
    const Vector3f v = PickDir(a, b);
    if (actor) {
        const Vector3f c{v.z * kZ.y - v.y * kZ.z, v.x * kZ.z - v.z * kZ.x, v.y * kZ.x - v.x * kZ.y};
        const f32 l2 = (c.y * c.y + c.x * c.x) + c.z * c.z;
        if (!(l2 >= kTiny))
            return;
        const f32 k = 1.0f / std::sqrt(l2);
        const Vector3f w{k * c.x, k * c.y, k * c.z};
        const Vector3f u{w.y * v.z - w.z * v.y, w.z * v.x - w.x * v.z, w.x * v.y - w.y * v.x};
        out = QuatMul(FrameToFrame(kZ, kY, kX, v, w, u), spin);
        return;
    }
    const Vector3f c{v.y * kZ.z - v.z * kZ.y, v.z * kZ.x - v.x * kZ.z, v.x * kZ.y - v.y * kZ.x};
    const f32 l2 = (c.y * c.y + c.x * c.x) + c.z * c.z;
    if (!(l2 >= kTiny))
        return;
    const f32 k = 1.0f / std::sqrt(l2);
    const Vector3f w{k * c.x, k * c.y, k * c.z};
    const Vector3f y{w.y * v.z - w.z * v.y, w.z * v.x - w.x * v.z, w.x * v.y - w.y * v.x};
    out = QuatMul(QuatFromBasis(Rows({-w.x, -w.y, -w.z}, y, v)), spin);
}

// An actor's frame (X, Y, Z) as a quad's: rows Y, Z, X of @p t.
Quat ActorToQuad(const Quat& t) {
    return QuatFromBasis(Rows(QuatRotate(t, kY), QuatRotate(t, kZ), QuatRotate(t, kX)));
}

// 0x140FE9930, facing 13: X level toward the eye, Z kept as near @p q's
// up as that allows. Nothing is written for a vertical eye or up.
void UpToView(bool actor, const Quat& q, const Quat& view, const Quat& spin, Quat& out) {
    const Vector3f r = QuatRotate(view, kX);
    f32 hx = -r.x, hy = -r.y;
    const f32 l2 = hy * hy + hx * hx;
    if (!(l2 >= kTiny))
        return;
    const f32 k = 1.0f / std::sqrt(l2);
    hx = hx * k;
    hy = hy * k;
    const Vector3f u = QuatRotate(q, kZ);
    const Vector3f s{-(u.z * hy), u.z * hx, u.x * hy - u.y * hx};
    const f32 m2 = (s.y * s.y + s.x * s.x) + s.z * s.z;
    if (!(m2 >= kTiny))
        return;
    const f32 j = 1.0f / std::sqrt(m2);
    const Vector3f t{j * s.x, j * s.y, j * s.z};
    const Quat f = QuatMul(QuatFromBasis(Rows({hx, hy, 0.0f}, t, {t.z * hy, -(t.z * hx), t.y * hx - t.x * hy})), spin);
    out = actor ? f : ActorToQuad(f);
}

// 0x140FE9C70: @p q turned by the spin, an actor's frame made a quad's.
Quat QuatFacing(bool actor, const Quat& q, const Quat& spin) {
    const Quat t = QuatMul(q, spin);
    return actor ? t : ActorToQuad(t);
}

// Cases 1, 15 and 18: the turn about Z by @p t's yaw, its X axis's heading.
Quat Yaw(const Quat& t) {
    const f32 y = (t.y * t.x + t.y * t.x) + (t.z * t.w + t.z * t.w);
    const f32 x = 1.0f - ((t.z * t.z + t.z * t.z) + (t.y * t.y + t.y * t.y));
    f32 s = 0.0f, c = 1.0f;
    SinCos(Atan2(y, x) * 0.5f, s, c);
    return {s * kZ.x, s * kZ.y, s * kZ.z, c};
}

// 0x140FE1630: the turn from @p q's frame onto one with Z along @p n and X
// across q's Y; none when n is within 0.999 of q's Y.
Quat SurfaceAlign(const Quat& q, const Vector3f& n) {
    const Mat3 m = QuatToBasis(q);
    if ((n.x * m[3] + n.y * m[4]) + n.z * m[5] > 0.999f)
        return {};
    Vector3f c{n.z * m[4] - n.y * m[5], n.x * m[5] - n.z * m[3], n.y * m[3] - n.x * m[4]};
    const f32 l = std::sqrt((c.y * c.y + c.x * c.x) + c.z * c.z);
    if (l > kEps) {
        const f32 k = 1.0f / l;
        c = {c.x * k, c.y * k, c.z * k};
    }
    const Vector3f y{n.y * c.z - n.z * c.y, n.z * c.x - n.x * c.z, n.x * c.y - n.y * c.x};
    return QuatMul({-q.x, -q.y, -q.z, q.w}, QuatFromBasis(Rows(c, y, n)));
}

// `sub_140B8FCF0`: the turn taking X, -Y, Z onto @p f, @p r and r × f; a
// fixed one when they are parallel.
Quat ActorFrame(const Vector3f& f, const Vector3f& r) {
    const f32 cx = r.z * f.y - r.y * f.z, cy = r.x * f.z - f.x * r.z, cz = f.x * r.y - r.x * f.y;
    if (!(std::sqrt((cy * cy + cx * cx) + cz * cz) >= kEps))
        return f.z >= 0.0f ? Quat{} : Quat{0, 1, 0, 0};
    Vector3f a = f, b = r;
    Normalize(a);
    Normalize(b);
    const Vector3f c{b.y * a.z - b.z * a.y, b.z * a.x - b.x * a.z, b.x * a.y - b.y * a.x};
    return FrameToFrame(kX, {-0.0f, -1.0f, -0.0f}, kZ, a, b, c);
}

// `Quat_NlerpShortest_q` (0x1407D0BA0).
Quat NlerpShortest(const Quat& p, const Quat& q, f32 t) {
    Quat s = q;
    if (!((q.w * p.w + q.z * p.z) + (q.x * p.x + q.y * p.y) >= 0.0f))
        s = {-q.x, -q.y, -q.z, -q.w};
    const Quat r{(s.x - p.x) * t + p.x, (s.y - p.y) * t + p.y, (s.z - p.z) * t + p.z, (s.w - p.w) * t + p.w};
    const f32 k = 1.0f / std::sqrt((r.w * r.w + r.z * r.z) + (r.y * r.y + r.x * r.x));
    return {r.x * k, r.y * k, r.z * k, r.w * k};
}

} // namespace

FacingView MakeFacingView(const Vector3f& right, const Vector3f& up, const Vector3f& forward) {
    FacingView v;
    v.quad = QuatFromBasis(Rows(right, up, {-forward.x, -forward.y, -forward.z}));
    v.actor = ActorFrame(forward, right);
    v.forward = forward;
    return v;
}

bool FacingActorFrame(const EmitterDesc& d) {
    return (d.caps & kCapScaleClamp) != 0 || d.type == 9 || d.type == 6;
}

Quat QuatSlerp(const Quat& a, const Quat& b, f32 t) {
    f32 d = (a.y * b.y + b.x * a.x) + (a.w * b.w + a.z * b.z);
    Quat s = a;
    if (!(d >= 0.0f)) {
        s = {-a.x, -a.y, -a.z, -a.w};
        d = -d;
    }
    if (d >= 0.95f)
        return NlerpShortest(a, b, t);
    // The CRT's sinf, within an ulp or so of std::sin.
    const f32 th = d >= 0.0f ? AcosApprox(d) : kPi - AcosApprox(-d);
    const f32 k = 1.0f / std::sin(th);
    const f32 ka = std::sin((1.0f - t) * th) * k;
    const f32 kb = std::sin(th * t) * k;
    return {b.x * kb + s.x * ka, kb * b.y + s.y * ka, kb * b.z + s.z * ka, kb * b.w + s.w * ka};
}

Quat ApplyFacing(i32 facing, const FacingInput& in, const FacingView& view, Quat out) {
    const bool actor = in.actor;
    switch (facing) {
    case 0:
        out = actor ? CameraActor(view.actor, in.spin) : view.quad;
        break;
    case 1:
    case 15:
        out = Yaw(QuatMul(in.quat, in.spin));
        break;
    case 2:
    case 14:
        AlongDirToView(actor, in.a, in.b, view.forward, facing == 14, in.spin, out);
        break;
    case 11:
        AlongDirToView(actor, {in.pos.x - in.sysPos.x, in.pos.y - in.sysPos.y, in.pos.z - in.sysPos.z}, in.b,
                       view.forward, false, in.spin, out);
        break;
    case 3: PlaneDir(actor, in.a, in.b, in.spin, out); break;
    case 4:
        PlaneDir(actor, {in.pos.x - in.sysPos.x, in.pos.y - in.sysPos.y, 0.0f}, in.b, in.spin, out);
        break;
    case 5:
        PlaneDir(actor, {in.pos.x - in.sysPos.x, in.pos.y - in.sysPos.y, in.pos.z - in.sysPos.z}, in.b, in.spin, out);
        break;
    case 6: PlaneDir(actor, {-view.forward.x, -view.forward.y, 0.0f}, in.b, in.spin, out); break;
    case 7:
    case 19: out = QuatFacing(actor, in.quat, in.spin); break;
    case 12:
    case 17: {
        if (actor) {
            AlongDir(in.a, in.b, false, in.spin, out);
            break;
        }
        const Vector3f v = PickDir(in.a, in.b);
        Vector3f c{v.y * kZ.z - v.z * kZ.y, v.z * kZ.x - v.x * kZ.z, v.x * kZ.y - v.y * kZ.x};
        const f32 l = std::sqrt((c.y * c.y + c.x * c.x) + c.z * c.z);
        if (l > kEps) {
            const f32 k = 1.0f / l;
            c = {c.x * k, c.y * k, c.z * k};
        }
        const Vector3f r{c.y * v.z - c.z * v.y, c.z * v.x - c.x * v.z, c.x * v.y - c.y * v.x};
        out = QuatMul(QuatFromBasis(Rows(c, v, r)), in.spin);
        break;
    }
    case 13: UpToView(actor, in.quat, view.actor, in.spin, out); break;
    case 18: {
        const Quat yaw = Yaw(in.quat);
        out = QuatFacing(actor, QuatMul(yaw, SurfaceAlign(yaw, in.normal)), in.spin);
        break;
    }
    default: break; // 8 writes nothing; the rest the game logs
    }
    return out;
}

} // namespace whiteout::flakes::renderer::particle::d4
