// Births on an actor's surface, and the particles stuck to an emitter: the area
// table, `ParticleEmitter_SampleSubObjectSurface` and the top of
// `Particle_Update`'s motion, in the game's order of operations
// (tests/d4_particle_oracle_test.cpp).
#include "renderer/particle/d4/d4_emitter.h"

#include <algorithm>
#include <cmath>

namespace whiteout::flakes::renderer::particle::d4 {

namespace {

constexpr f32 kEps = 0.000001f;

// @p v through @p m, in the game's order of adding.
Vector3f ToWorld(const Vector3f& v, const Matrix44f& m) {
    const auto lane = [&](int j) {
        return (v.y * m.data[1][j] + v.x * m.data[0][j]) + (v.z * m.data[2][j] + m.data[3][j]);
    };
    return {lane(0), lane(1), lane(2)};
}

// `sub_140F742C0`: the influences above a tenth, scaled to one between them;
// with none, the first alone.
Vector3f Posed(const EmitSurface& s, u32 vertex) {
    const EmitMesh& m = *s.mesh;
    const Vector3f& rest = m.rest[vertex];
    if (m.bones.empty() || s.pose.empty())
        return rest;
    const auto& bones = m.bones[vertex];
    const auto& weights = m.weights[vertex];
    const usize count = std::min(s.pose.size(), s.invBind.size());
    const auto by = [&](i32 bone, Vector3f& out) {
        if (bone < 0 || static_cast<usize>(bone) >= count)
            return false;
        const usize b = static_cast<usize>(bone);
        out = ToWorld(whiteout::transform_point(rest, s.invBind[b]), s.pose[b]);
        return true;
    };
    f32 total = 0.0f;
    for (const f32 w : weights)
        if (w > 0.1f)
            total = total + w;
    Vector3f at = rest;
    if (!(total >= 1.1920929e-7f)) {
        by(bones[0], at);
        return at;
    }
    Vector3f sum{0, 0, 0};
    for (usize k = 0; k < kEmitMeshBones; ++k) {
        if (!(weights[k] > 0.1f) || !by(bones[k], at))
            continue;
        const f32 w = weights[k] / total;
        sum = {at.x * w + sum.x, at.y * w + sum.y, at.z * w + sum.z};
    }
    return sum;
}

// A number under @p n off one word, as `sub_140728820` draws it.
u32 Below(MwcRng& rng, u32 n) {
    const u32 word = rng.Next();
    return (n & (n - 1)) != 0 ? word % n : word & (n - 1);
}

// @p m's turn: its rows, each made a unit.
Quat TurnOf(const Matrix44f& m) {
    std::array<f32, 9> b{};
    for (usize r = 0; r < 3; ++r) {
        const f32 x = m.data[r][0], y = m.data[r][1], z = m.data[r][2];
        const f32 l = std::sqrt((x * x + y * y) + z * z);
        const f32 k = l > kEps ? 1.0f / l : 0.0f;
        b[r * 3] = x * k;
        b[r * 3 + 1] = y * k;
        b[r * 3 + 2] = z * k;
    }
    return QuatFromBasis(b);
}

Vector3f Cross(const Vector3f& a, const Vector3f& b) {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}

Quat Conjugate(const Quat& q) {
    return {-q.x, -q.y, -q.z, q.w};
}

} // namespace

void BuildSurfaceAreas(EmitMesh& m) {
    m.areaCdf.assign(m.tris.size() / 3, 0.0f);
    for (const EmitMesh::SubMesh& sub : m.subs) {
        f32 running = 0.0f;
        for (u32 t = sub.firstTri; t < sub.firstTri + sub.triCount; ++t) {
            const Vector3f &p0 = m.rest[m.tris[t * 3]], &p1 = m.rest[m.tris[t * 3 + 1]],
                           &p2 = m.rest[m.tris[t * 3 + 2]];
            const Vector3f u{p2.x - p0.x, p2.y - p0.y, p2.z - p0.z}, v{p1.x - p0.x, p1.y - p0.y, p1.z - p0.z};
            const f32 a = u.z * v.y - u.y * v.z, b = u.x * v.z - u.z * v.x, c = u.y * v.x - u.x * v.y;
            running = std::sqrt((b * b + a * a) + c * c) * 0.5f + running;
            m.areaCdf[t] = running;
        }
    }
}

bool SampleSurface(MwcRng& rng, const EmitterParams& p, Vector3f& pos, Vector3f& normal, i32& bone) {
    bone = -1;
    if (!p.surface || !p.surface->mesh)
        return false;
    const EmitMesh& m = *p.surface->mesh;
    // Every part shows, so all of them are drawn from.
    i32 part = p.part;
    if (part == -1)
        part = m.parts.size() <= 1 ? 0 : static_cast<i32>(Below(rng, static_cast<u32>(m.parts.size())));
    if (static_cast<usize>(part) >= m.parts.size())
        return false;
    const EmitMesh::Part& on = m.parts[static_cast<usize>(part)];
    if (on.subCount == 0)
        return false;
    const u32 at = p.sub == -1 ? Below(rng, on.subCount) : static_cast<u32>(p.sub);
    if (at >= on.subCount)
        return false;
    const EmitMesh::SubMesh& sub = m.subs[on.firstSub + at];
    if (sub.triCount == 0)
        return false;
    u32 tri = 0;
    if (p.sequential) {
        const f32 n = static_cast<f32>(sub.triCount);
        const i32 span = std::max(1, static_cast<i32>(std::nearbyint((p.seqHi - p.seqLo) * n)));
        const i32 i = static_cast<i32>(p.counter % static_cast<u32>(span)) + static_cast<i32>(n * p.seqLo);
        tri = static_cast<u32>(std::min(static_cast<i32>(sub.triCount) - 1, i));
    } else {
        // `SubObject_PickTriangleByArea` (0x140F5F0A0).
        const auto first = m.areaCdf.begin() + sub.firstTri, last = first + sub.triCount - 1;
        const f32 area = std::fmin(*last, rng.NextUnit() * *last);
        tri = static_cast<u32>(std::lower_bound(first, last, area) - first);
    }
    std::array<Vector3f, 3> c;
    f32 best = 0.0f;
    for (usize k = 0; k < 3; ++k) {
        const u32 vertex = m.tris[(sub.firstTri + tri) * 3 + k];
        c[k] = ToWorld(Posed(*p.surface, vertex), p.surface->toWorld);
        if (!m.bones.empty() && m.weights[vertex][0] >= best) {
            best = m.weights[vertex][0];
            bone = m.bones[vertex][0];
        }
    }
    const f32 a = static_cast<f32>(rng.Next()), b = static_cast<f32>(rng.Next());
    f32 u = a * 2.3283064e-10f, v = b * 2.3283064e-10f;
    if ((a + b) * 2.3283064e-10f > 1.0f) {
        u = 1.0f - u;
        v = 1.0f - v;
    }
    const f32 w = (1.0f - u) - v;
    pos = {(c[0].x * w + c[1].x * u) + c[2].x * v, (c[0].y * w + c[1].y * u) + c[2].y * v,
           (c[0].z * w + c[1].z * u) + c[2].z * v};
    const Vector3f q{c[2].x - c[0].x, c[2].y - c[0].y, c[2].z - c[0].z};
    const Vector3f r{c[1].x - c[0].x, c[1].y - c[0].y, c[1].z - c[0].z};
    normal = Cross(r, q);
    const f32 l = std::sqrt((normal.x * normal.x + normal.y * normal.y) + normal.z * normal.z);
    if (l > kEps) {
        const f32 k = 1.0f / l;
        normal = {normal.x * k, normal.y * k, normal.z * k};
    }
    return true;
}

Quat SurfaceFrame(const Quat& sys, const Quat& ride, const Vector3f& normal) {
    const auto unit = [](Vector3f v) {
        const f32 l2 = (v.y * v.y + v.x * v.x) + v.z * v.z;
        if (l2 > 1.1754944e-35f) {
            const f32 k = 1.0f / std::sqrt(l2);
            v = {v.x * k, v.y * k, v.z * k};
        }
        return v;
    };
    const Quat inv = Conjugate(sys);
    const Vector3f n = unit(QuatRotate(inv, normal));
    const auto across = [&](const Vector3f& axis) {
        return Cross(unit(QuatRotate(inv, QuatRotate(ride, axis))), n);
    };
    Vector3f x = across({1, 0, 0});
    if (!((x.y * x.y + x.x * x.x) + x.z * x.z >= 1.1920929e-7f))
        x = across({0, 1, 0});
    x = unit(x);
    const Vector3f y = Cross(n, x);
    return QuatMul(sys, QuatFromBasis({x.x, x.y, x.z, y.x, y.y, y.z, n.x, n.y, n.z}));
}

bool Emitter::Restick(Particle& p, const EvalCtx& c, f32 dt, Vector3f& disp) {
    const EmitterDesc& d = *desc_;
    EmitterParams e = BuildParams();
    e.counter = p.counter;
    // The birth's own draws again, off a copy of the stream it was left with.
    MwcRng rng = p.rng;
    Vector3f at = p.pos, normal{0, 0, 1};
    i32 bone = -1;
    SampleEmitter(rng, e, p.birthCount, p.birthIndex, p.evenPhase, at, normal, &bone);
    if (e.kind != ShapeKind::SubObject) {
        // It keeps what it has moved, in the system's frame, and takes the
        // change of its birth place.
        const Quat inv = Conjugate(e.quat);
        const auto local = [&](const Vector3f& v) {
            return QuatRotate(inv, {v.x - e.offset.x, v.y - e.offset.y, v.z - e.offset.z});
        };
        const Vector3f was = local(p.pos), now = local(at);
        const Vector3f r = QuatRotate(e.quat, {was.x + (now.x - p.local.x), was.y + (now.y - p.local.y),
                                               was.z + (now.z - p.local.z)});
        p.local = now;
        p.pos = {e.offset.x + r.x, e.offset.y + r.y, e.offset.z + r.z};
        return false;
    }
    p.pos = at;
    disp = {0, 0, 0};
    Quat ride = quat_;
    if (bone >= 0 && static_cast<usize>(bone) < surface_.pose.size())
        ride = QuatMul(TurnOf(surface_.toWorld), TurnOf(surface_.pose[static_cast<usize>(bone)]));
    const Quat f = SurfaceFrame(quat_, ride, normal);
    if (d.facing == 19)
        p.birthQuat = f;
    if (d.flagsEx & 0x20000000u)
        return true;
    // What it has moved over the surface, in the surface's frame.
    const MotionSystem s = MotionFrame();
    const Quat inv = Conjugate(f);
    f32 zAcc = 0.0f;
    Vector3f m{0, 0, 0}, noise{0, 0, 0};
    MotionWorld(s, c, p, m, dt, zAcc);
    m = QuatRotate(inv, m);
    MotionRelative(s, c, p, m, zAcc, dt, true);
    MotionNoise(s, c, p.seed, p.noise, noise, dt, true);
    if (d.flagsEx & 0x1000000u)
        noise = QuatRotate(inv, noise);
    p.local = {(m.x + noise.x) + p.local.x, (m.y + noise.y) + p.local.y, (m.z + noise.z) + p.local.z};
    disp = QuatRotate(f, p.local);
    p.pos = {disp.x + p.pos.x, disp.y + p.pos.y, disp.z + p.pos.z};
    return true;
}

} // namespace whiteout::flakes::renderer::particle::d4
