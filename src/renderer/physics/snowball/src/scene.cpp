#include "snowball/scene.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <optional>

#include "snowball/joint.h"
#include "snowball/mesh_contact.h"
#include "snowball/raycast.h"
#include "snowball/solver.h"
#include "snowball/alloc.h"

namespace snowball {
namespace {

constexpr f32 kTiny = 1.1754944e-35f;

bool Finite3(const Vec4& v) {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

bool Finite4(const Vec4& v) { return Finite3(v) && std::isfinite(v.w); }

/// Through the rotation matrix, which rounds differently from QuatRotate.
Vec4 Rotate(const Vec4& q, const Vec4& v) { return RotationMatrix(q).Transform(v); }

Transform InverseTransform(const Transform& xf) {
    Transform out;
    out.rotation = Vec4{-xf.rotation.x, -xf.rotation.y, -xf.rotation.z, xf.rotation.w};
    out.position = -Rotate(out.rotation, xf.position);
    return out;
}

/// `conj(qa) * qb`, summed x, w, y, z as the engine does.
Vec4 RelativeRotation(const Vec4& qa, const Vec4& qb) {
    const Vec4 c{-qa.x, -qa.y, -qa.z, qa.w};
    return ((Vec4{c.w, c.z, -c.y, -c.x} * qb.x + c * qb.w) + Vec4{-c.z, c.w, c.x, -c.y} * qb.y) +
           Vec4{c.y, -c.x, c.w, -c.z} * qb.z;
}

/// A point of B's frame in A's: `conj(qA) ((qB p + pB) - pA)`.
Vec4 IntoFrame(const Transform& xfA, const Transform& xfB, const Vec4& p) {
    return QuatInvRotate(xfA.rotation, (QuatRotate(xfB.rotation, p) + xfB.position) - xfA.position);
}

/// `q + (w, 0) * q * h/2`, the derivative summed as dmIsland::Solve does (WoW 0x1434A8280):
/// q's w.y column, then w.x's, then w.z's.
Vec4 IntegrateOrientation(const Vec4& q, const Vec4& w, f32 h) {
    const Vec4 x{q.w, -q.z, q.y, -q.x};
    const Vec4 y{q.z, q.w, -q.x, -q.y};
    const Vec4 z{-q.y, q.x, q.w, -q.z};
    return ((y * w.y + x * w.x) + z * w.z) * (0.5f * h) + q;
}

/// Bullet's implicit gyroscopic step as dmIsland::Solve applies it to a body with the def's
/// gyroscopic flag (dmRotateInertia, WoW 0x1434A7EE0): one Newton step of
/// `I w' = I w - h (w' x I w')` in the body frame, solved by Cramer's rule.
Vec4 GyroscopicStep(const Vec4& q, const Mtx& inertia, const Vec4& w, f32 h) {
    const Vec4 conj{-q.x, -q.y, -q.z, q.w};
    const Vec4 wb = QuatRotate(conj, w);
    const auto mul = [](const Mtx& m, const Vec4& v) {
        return (m.c[1] * v.y + m.c[0] * v.x) + m.c[2] * v.z;
    };
    const auto skew = [](const Vec4& v) {
        Mtx s;
        s.c[0] = {0.0f, v.z, -v.y, 0.0f};
        s.c[1] = {-v.z, -0.0f, v.x, 0.0f};
        s.c[2] = {v.y, -v.x, -0.0f, 0.0f};
        return s;
    };
    const Vec4 iw = mul(inertia, wb);
    const Vec4 f = Cross3(wb, iw) * h;
    const Mtx sw = skew(wb);
    const Mtx siw = skew(iw);
    Mtx j;
    for (i32 i = 0; i < 3; ++i) {
        j.c[i] = (mul(sw, inertia.c[i]) - siw.c[i]) * h + inertia.c[i];
    }
    const Vec4 bc = Cross3(j.c[1], j.c[2]);
    const f32 det = Dot3(bc, j.c[0]);
    const f32 inv = std::abs(det) > kTiny ? 1.0f / det : 0.0f;
    const Vec4 delta = Vec4{Dot3(bc, f), Dot3(Cross3(f, j.c[2]), j.c[0]),
                            Dot3(Cross3(j.c[1], f), j.c[0]), 0.0f} *
                       inv;
    return QuatRotate(q, wb - delta);
}

Vec4 Normalize4(const Vec4& q) {
    const f32 lengthSquared = (q.x * q.x + q.y * q.y) + (q.z * q.z + q.w * q.w);
    return q * (1.0f / std::sqrt(lengthSquared));
}

/// A `TriangleSource` view over whichever mesh kind a fixture's shape holds.
struct MeshSourceView {
    std::optional<HeightFieldSource> field;
    std::optional<TreeMeshSource> tree;
    const TriangleSource* source{nullptr};

    MeshSourceView(const Shape& shape, u16 mask) {
        if (const HeightField* f = std::get_if<HeightField>(&shape)) {
            source = &field.emplace(*f);
        } else {
            source = &tree.emplace(As<TreeMesh>(shape), mask);
        }
    }
};

/// The engine's shape-type numbering: 0 sphere, 1 capsule, 2 polytope, 3 mesh, 4 height field.
/// A contact's fixture A is the one ranking higher (ties keep the pair's own order).
i32 ShapeRank(ShapeType type) {
    switch (type) {
        case ShapeType::Sphere: return 0;
        case ShapeType::Capsule: return 1;
        case ShapeType::Polytope: return 2;
        case ShapeType::TreeMesh: return 3;
        case ShapeType::HeightField: return 4;
        case ShapeType::Triangle: break;
    }
    return 2;
}

/// Which entry point a convex pair routes to: the narrowphase entries are written for one
/// ordering apiece, higher first.
i32 DispatchRank(ShapeType type) {
    switch (type) {
        case ShapeType::Triangle: return 3;
        case ShapeType::Polytope: return 2;
        case ShapeType::Capsule: return 1;
        default: break;
    }
    return 0;
}

ContactManifold CollidePair(const Shape& a, const Shape& b, SatCache* cache) {
    switch (TypeOf(a)) {
        case ShapeType::Triangle:
            switch (TypeOf(b)) {
                case ShapeType::Sphere:
                    return CollideTriangleSphere(As<Triangle>(a), As<Sphere>(b));
                case ShapeType::Capsule:
                    return CollideTriangleCapsule(As<Triangle>(a), As<Capsule>(b));
                case ShapeType::Polytope:
                    return CollideTrianglePolytope(As<Triangle>(a), As<Polytope>(b),
                                                   Transform{});
                default:
                    return ContactManifold{};  // two triangle fixtures: no entry point
            }
        case ShapeType::Polytope:
            switch (TypeOf(b)) {
                case ShapeType::Sphere:
                    return CollidePolytopeSphere(As<Polytope>(a), As<Sphere>(b));
                case ShapeType::Capsule:
                    return CollidePolytopeCapsule(As<Polytope>(a), As<Capsule>(b));
                default:
                    return CollidePolytopePolytope(As<Polytope>(a), As<Polytope>(b),
                                                   Transform{}, cache);
            }
        case ShapeType::Capsule:
            if (TypeOf(b) == ShapeType::Sphere) {
                return CollideCapsuleSphere(As<Capsule>(a), As<Sphere>(b));
            }
            return CollideCapsuleCapsule(As<Capsule>(a), As<Capsule>(b));
        default:
            break;
    }
    return CollideSphereSphere(As<Sphere>(a), As<Sphere>(b));
}

/// A sphere or capsule in world space, rotated by the quaternion as the round pairs are
/// (WoW 0x1434C40F0).
Shape RoundInWorld(const Shape& shape, const Transform& xf) {
    if (const Sphere* sphere = std::get_if<Sphere>(&shape)) {
        Sphere out = *sphere;
        out.centre = QuatRotate(xf.rotation, sphere->centre) + xf.position;
        return out;
    }
    if (const Capsule* capsule = std::get_if<Capsule>(&shape)) {
        Capsule out = *capsule;
        out.p1 = QuatRotate(xf.rotation, capsule->p1) + xf.position;
        out.p2 = QuatRotate(xf.rotation, capsule->p2) + xf.position;
        return out;
    }
    return TransformShape(shape, xf);
}

/// A polytope pair collides in the polytope's own frame, the other shape brought into it, and
/// the manifold is carried back out (dmConvexContact::ComputeManifold, WoW 0x1434C40F0).
ContactManifold CollidePolytopeInFrame(const Polytope& a, const Shape& b, const Transform& xfA,
                                       const Transform& xfB, SatCache* cache, GjkCache* gjk) {
    const Vec4& qa = xfA.rotation;
    const Vec4 inverse{-qa.x, -qa.y, -qa.z, qa.w};
    const auto intoA = [&](const Vec4& p) { return IntoFrame(xfA, xfB, p); };
    ContactManifold m;
    switch (TypeOf(b)) {
        case ShapeType::Polytope: {
            Transform relative;
            relative.rotation = RelativeRotation(qa, xfB.rotation);
            relative.position = QuatRotate(inverse, xfB.position - xfA.position);
            m = CollidePolytopePolytope(a, As<Polytope>(b), relative, cache);
            break;
        }
        case ShapeType::Sphere: {
            Sphere sphere = As<Sphere>(b);
            sphere.centre = intoA(sphere.centre);
            m = CollidePolytopeSphere(a, sphere, gjk);
            break;
        }
        case ShapeType::Capsule: {
            Capsule capsule = As<Capsule>(b);
            capsule.p1 = intoA(capsule.p1);
            capsule.p2 = intoA(capsule.p2);
            m = CollidePolytopeCapsule(a, capsule, gjk);
            break;
        }
        default:
            return m;
    }
    for (i32 i = 0; i < m.count; ++i) {
        ContactPoint& point = m.points[static_cast<usize>(i)];
        point.point = QuatRotate(qa, point.point) + xfA.position;
    }
    m.normal = QuatRotate(qa, m.normal);
    return m;
}

u64 PairKey(FixtureId a, FixtureId b) {
    const u64 lo = static_cast<u64>(std::min(a, b));
    const u64 hi = static_cast<u64>(std::max(a, b));
    return (hi << 32) | lo;
}

ProxyTree TreeOf(BodyType type) {
    switch (type) {
        case BodyType::Static: return ProxyTree::Static;
        case BodyType::Kinematic: return ProxyTree::Kinematic;
        case BodyType::Dynamic: break;
    }
    return ProxyTree::Dynamic;
}

/// The radius a contact's rolling resistance acts through: a sphere's or capsule's radius, and
/// the polytope skin otherwise.
f32 RollingRadius(const Shape& shape) {
    if (const Sphere* s = std::get_if<Sphere>(&shape)) {
        return s->radius;
    }
    if (const Capsule* c = std::get_if<Capsule>(&shape)) {
        return c->radius;
    }
    return 0.01f;
}

// -- world casts ---------------------------------------------------------------------------

/// Triangles cast in their owner's frame, as D4's tree mesh (0x141A571C0) and height field
/// (0x141A5A800) cast them: the segment and any swept shape are brought into local space once --
/// a mesh's divided by its scale, the shape placed about its rotated box's centre, which becomes
/// p1 -- and the walk (shape_cast.h) answers there, each hit clipping the fraction the later
/// triangles are cast with.
bool CastTriangles(const Shape& shape, const Transform& xf, const CastInput& in, u16 category,
                   CastHit& out, i32& triangle) {
    const Triangle* lone = std::get_if<Triangle>(&shape);
    const TreeMesh* mesh = std::get_if<TreeMesh>(&shape);
    const HeightField* field = std::get_if<HeightField>(&shape);
    // A height field or a lone triangle is a mesh of scale 1, where every product below is exact.
    const Vec4 scale = Vec4::Splat(mesh != nullptr ? mesh->Scale() : 1.0f);
    const Vec4 inverse = Vec4::Splat(mesh != nullptr ? mesh->InverseScale() : 1.0f);
    const Vec4& q = xf.rotation;
    const Vec4 conj{-q.x, -q.y, -q.z, q.w};
    CastInput local = in;
    local.p1 = inverse * QuatRotate(conj, in.p1 - xf.position);
    local.p2 = QuatRotate(conj, in.p2 - xf.position) * inverse;
    local.rotation = constants::kQuatIdentity;
    local.radius = inverse.x * in.radius;
    const auto minps = [](const Vec4& x, const Vec4& y) {
        return Vec4{x.x < y.x ? x.x : y.x, x.y < y.y ? x.y : y.y, x.z < y.z ? x.z : y.z, 0.0f};
    };
    const auto maxps = [](const Vec4& x, const Vec4& y) {
        return Vec4{x.x > y.x ? x.x : y.x, x.y > y.y ? x.y : y.y, x.z > y.z ? x.z : y.z, 0.0f};
    };
    Vec4 placed[kMaxCastVertices];
    Vec4 inflate = Vec4::Splat(0.0f < local.radius ? 0.02f + local.radius : local.radius);
    if (!in.vertices.empty()) {
        const Mtx cols = SolverRotation(RelativeRotation(q, in.rotation));
        const Vec4 origin = QuatRotate(conj, in.p1 - xf.position);
        const usize count = in.vertices.size();
        Vec4 lo{};
        Vec4 hi{};
        for (usize i = 0; i < count; ++i) {
            const Vec4& v = in.vertices[i];
            placed[i] = inverse * (((cols.c[0] * v.x + origin) + cols.c[1] * v.y) + cols.c[2] * v.z);
            lo = i == 0 ? placed[i] : minps(lo, placed[i]);
            hi = i == 0 ? placed[i] : maxps(hi, placed[i]);
        }
        const Vec4 centre = (hi + lo) * 0.5f;
        local.p2 = local.p2 + (centre - local.p1);
        local.p1 = centre;
        for (usize i = 0; i < count; ++i) {
            placed[i] = placed[i] - centre;
        }
        local.vertices = std::span<const Vec4>(placed, count);
        inflate = Vec4::Splat(0.02f) + ((hi - lo) * 0.5f + Vec4::Splat(local.radius));
    }

    CastHit h;
    bool found = false;
    if (mesh != nullptr) {
        found = CastMesh(mesh->Data(), local, inflate, category, h, triangle);
    } else if (field != nullptr) {
        found = CastHeightField(*field, local, inflate, h, triangle);
    } else if (lone != nullptr) {
        found = CastTriangle(lone->v1, lone->v2, lone->v3, local, h);
    }
    if (found) {
        out.point = QuatRotate(q, scale * h.point) + xf.position;
        out.normal = QuatRotate(q, h.normal);
        out.fraction = h.fraction;
    }
    return found;
}

}  // namespace

// -- bodies and fixtures -------------------------------------------------------------------

void Body::SyncTransform() {
    const Mtx rotation = RotationMatrix(transform.rotation);
    // The origin from the centre as the island writes it back (WoW 0x1434A8280).
    transform.position = worldCentre - QuatRotate(transform.rotation, localCentre);
    invInertiaWorld = Concat3(Concat3(rotation, invInertia), Transpose3(rotation));
}

ShapeId ShapeStore::Add(Shape shape) {
    shapes_.push_back(std::move(shape));
    return static_cast<ShapeId>(shapes_.size()) - 1;
}

BodyId Scene::AddBody(const BodyDef& def) {
    if (locked_) {
        return -1;
    }
    Body body;
    body.transform.rotation = Normalize4(def.rotation);
    body.transform.position = def.position;
    body.worldCentre = def.position;
    body.type = def.type;
    body.active = def.active;
    body.linearDamping = def.linearDamping;
    body.angularDamping = def.angularDamping;
    body.gravityScale = def.gravityScale;
    body.inertiaScale = def.inertiaScale;
    body.allowSleep = def.allowSleep;
    body.isBullet = def.isBullet;
    body.allowFastRotation = def.allowFastRotation;
    body.gyroscopic = def.gyroscopic;
    // A dynamic body weighs one unit until its fixtures say otherwise.
    body.mass = def.type == BodyType::Dynamic ? 1.0f : 0.0f;
    body.invMass = body.mass;
    body.SyncTransform();
    body.sweep.c0 = body.sweep.c = body.worldCentre;
    body.sweep.q0 = body.sweep.q = body.transform.rotation;

    const BodyId id = static_cast<BodyId>(bodies_.size());
    // Static bodies are never awake; the rest start awake unless asked not to.
    const bool awake = def.type != BodyType::Static && !def.sleeping;
    body.sleeping = !awake;
    bodies_.push_back(body);
    if (awake && def.active) {
        bodies_.back().awakeIndex = static_cast<i32>(awake_.size());
        awake_.push_back(id);
    }
    return id;
}

Aabb Scene::FixtureAabb(const Fixture& f, const Transform& xf) const {
    return ComputeAabb(shapes_->Get(f.def.shape), xf);
}

void Scene::SynchronizeFixtures(Body& body) {
    // dmBody::SynchronizeFixtures (WoW 0x143494C90): the start pose's origin by the quaternion
    // formula, as the island writes the end pose's back.
    Transform start;
    start.rotation = body.sweep.q0;
    start.position = body.sweep.c0 - QuatRotate(body.sweep.q0, body.localCentre);
    for (FixtureId f = body.fixtureHead; f != -1; f = fixtures_[static_cast<usize>(f)].next) {
        Fixture& fixture = fixtures_[static_cast<usize>(f)];
        fixture.aabb = SweptAabb(shapes_->Get(fixture.def.shape), start, body.transform);
    }
}

Vec4 Scene::FixtureCentre(FixtureId fixture) const {
    const Fixture& f = fixtures_[static_cast<usize>(fixture)];
    return FixtureAabb(f, bodies_[static_cast<usize>(f.body)].transform).Centre();
}

void Scene::CreateProxy(FixtureId fixture) {
    // The fixture's STORED box goes in, whatever the last step left there -- the swept bounds
    // after a solve (dmFixture::CreateProxies, D4 0x141A322C0). Only a new fixture and
    // SetActive(true) compute one first.
    Fixture& f = fixtures_[static_cast<usize>(fixture)];
    const Body& body = bodies_[static_cast<usize>(f.body)];
    f.proxy = broadphase_.CreateProxy(f.aabb, f.def.aabbMargin, TreeOf(body.type),
                                      static_cast<u64>(fixture));
    newFixture_ = true;
}

void Scene::DestroyProxy(FixtureId fixture) {
    Fixture& f = fixtures_[static_cast<usize>(fixture)];
    if (f.proxy != kNullNode) {
        broadphase_.DestroyProxy(f.proxy);
        f.proxy = kNullNode;
    }
}

FixtureId Scene::AddFixture(BodyId body, ShapeId shape, f32 density, f32 friction,
                            f32 restitution) {
    FixtureDef def;
    def.shape = shape;
    def.density = density;
    def.friction = friction;
    def.restitution = restitution;
    return AddFixture(body, def);
}

namespace {

/// Whether a density weighs anything in dmBody::SetMassFromFixtures: finite and positive.
bool Weighs(f32 density) { return std::isfinite(density) && 0.0f < density; }

}  // namespace

FixtureId Scene::AddFixture(BodyId body, const FixtureDef& def) {
    if (locked_ || !Contains(body) || !shapes_->Contains(def.shape)) {
        return -1;
    }
    // Shapes whose traversals trust their data: a height field that does not hold its samples
    // or holds a non-finite one (V10), or a hull that enclosed nothing, is refused rather than
    // read.
    const Shape& shape = shapes_->Get(def.shape);
    if (const HeightField* field = std::get_if<HeightField>(&shape);
        field && (!field->IsValid() || !HeightFieldIsFinite(*field))) {
        return -1;
    }
    if (const Polytope* polytope = std::get_if<Polytope>(&shape);
        polytope && !polytope->hull.IsValid()) {
        return -1;
    }
    Body& b = bodies_[static_cast<usize>(body)];
    if (b.type != BodyType::Static) {
        // A fixture that would weigh the body out of the float range (density 1e38) is refused:
        // the engine stores mass 0 for it and the body floats (V3, DOMINO_SPEC 1.9). Summed in
        // RecomputeMass's order, the new fixture first; the centre's moment counts too.
        f32 mass = 0.0f;
        Vec4 moment{};
        const auto weigh = [&](const FixtureDef& d) {
            if (Weighs(d.density)) {
                const Shape& s = shapes_->Get(d.shape);
                const f32 m = MassVolume(s) * d.density;
                mass = mass + m;
                moment = moment + Vec4::Splat(m) * ShapeCentroid(s);
            }
        };
        weigh(def);
        for (FixtureId i = b.fixtureHead; i != -1; i = fixtures_[static_cast<usize>(i)].next) {
            weigh(fixtures_[static_cast<usize>(i)].def);
        }
        if (!std::isfinite(mass) || !Finite3(moment)) {
            return -1;
        }
    }
    const FixtureId id = static_cast<FixtureId>(fixtures_.size());
    Fixture f;
    f.def = def;
    f.body = body;
    f.aabb = FixtureAabb(f, b.transform);
    f.next = b.fixtureHead;
    b.fixtureHead = id;
    ++b.fixtureCount;
    fixtures_.push_back(f);
    if (b.active) {
        CreateProxy(id);
    }
    if (b.type != BodyType::Static) {
        RecomputeMass(b);
    }
    if (def.useContinuous) {
        b.useContinuous = true;
    }
    return id;
}

void Scene::RecomputeMass(Body& body) {
    body.minExtent = constants::kMaxFloat.x;
    body.maxExtent = 0.0f;
    body.inertia = Mtx{};
    body.invInertia = Mtx{};
    if (body.type == BodyType::Static) {
        // dmBody::SetType (D4 0x141A2E0E0) weighs nothing for a static body: its mass and
        // inertia go, its centre and pose stay where they were.
        body.mass = 0.0f;
        body.invMass = 0.0f;
        body.invInertiaWorld = Mtx{};
        return;
    }

    // dmBody::SetMassFromFixtures (WoW 0x143493DF0) in its two passes: the mass and centre
    // from each fixture's volume, then every fixture's tensor taken about that centre. Any
    // non-dynamic body is weighed at density 1 (0x143493EDC) for its centre alone, so a
    // kinematic body turns about its fixtures' centroid.
    const bool dynamic = body.type == BodyType::Dynamic;
    const auto density = [dynamic](const Fixture& f) { return dynamic ? f.def.density : 1.0f; };
    f32 mass = 0.0f;
    Vec4 weightedCentre{};
    for (FixtureId i = body.fixtureHead; i != -1; i = fixtures_[static_cast<usize>(i)].next) {
        const Fixture& f = fixtures_[static_cast<usize>(i)];
        const Shape& shape = shapes_->Get(f.def.shape);
        if (Weighs(density(f))) {
            const f32 m = MassVolume(shape) * density(f);
            mass = mass + m;
            weightedCentre = weightedCentre + Vec4::Splat(m) * ShapeCentroid(shape);
        }
        f32 minExtent = 0.0f;
        f32 maxExtent = 0.0f;
        ShapeExtents(shape, minExtent, maxExtent);
        body.minExtent = std::min(body.minExtent, minExtent);
        body.maxExtent = std::max(body.maxExtent, maxExtent);
    }

    // No mass is a non-finite sum or one at most 1.1754944e-35 (0x143493FEF), or -- Snowball's
    // own guard -- a moment past the float range: the centre is the origin. The engine then
    // stores mass 0 even for a dynamic body, which floats free of gravity and its joints;
    // Snowball keeps the unit default instead (V3, DOMINO_SPEC 1.9).
    const bool weighed = std::isfinite(mass) && kTiny < mass && Finite3(weightedCentre);
    Vec4 c{};
    f32 invMass = 0.0f;
    if (weighed) {
        invMass = 1.0f / mass;
        c = weightedCentre * invMass;
    }
    if (dynamic) {
        body.mass = weighed ? mass : 1.0f;
        body.invMass = weighed ? invMass : 1.0f;
    } else {
        body.mass = 0.0f;   // what a kinematic body reads back, its inertia zero too
        body.invMass = 0.0f;
    }

    Mtx inertia{};
    for (FixtureId i = body.fixtureHead; i != -1; i = fixtures_[static_cast<usize>(i)].next) {
        const Fixture& f = fixtures_[static_cast<usize>(i)];
        if (dynamic && weighed && Weighs(f.def.density)) {
            const MassProperties m = ComputeMass(shapes_->Get(f.def.shape), f.def.density, c);
            for (i32 k = 0; k < 3; ++k) {
                inertia.c[k] = inertia.c[k] + m.inertia.c[k];
            }
        }
    }

    // A tensor that is degenerate before the scale is dropped entirely; otherwise it is
    // inverted by cofactors and one true divide, stored transposed as the engine writes it.
    const f32 det = Dot3(Cross3(inertia.c[1], inertia.c[2]), inertia.c[0]);
    if (!std::isfinite(det) || det <= kTiny) {
        body.inertia = Mtx{};
        body.invInertia = Mtx{};
    } else {
        for (i32 k = 0; k < 3; ++k) {
            inertia.c[k] = inertia.c[k] * body.inertiaScale;
        }
        const Vec4 r0 = Cross3(inertia.c[1], inertia.c[2]);
        const Vec4 r1 = Cross3(inertia.c[2], inertia.c[0]);
        const Vec4 r2 = Cross3(inertia.c[0], inertia.c[1]);
        const f32 scaledDet = Dot3(r0, inertia.c[0]);
        const f32 inv = std::abs(scaledDet) > kTiny ? 1.0f / scaledDet : 0.0f;
        const Vec4 a = r0 * inv;
        const Vec4 b = r1 * inv;
        const Vec4 d = r2 * inv;
        body.inertia = inertia;
        body.invInertia.c[0] = {a.x, b.x, d.x, 0.0f};
        body.invInertia.c[1] = {a.y, b.y, d.y, 0.0f};
        body.invInertia.c[2] = {a.z, b.z, d.z, 0.0f};
    }

    // The transform stays; the sweep's centres move by the change of local centre, each turned
    // by its own rotation (0x1434945E9). No caller -- AddFixture, SetBodyType -- needs the pose
    // written back, so only the world inverse inertia, which the engine does not keep, is
    // re-derived.
    const Vec4 delta = c - body.localCentre;
    body.localCentre = c;
    body.sweep.c = QuatRotate(body.sweep.q, delta) + body.sweep.c;
    body.sweep.c0 = QuatRotate(body.sweep.q0, delta) + body.sweep.c0;
    body.worldCentre = body.sweep.c;
    const Mtx rotation = RotationMatrix(body.transform.rotation);
    body.invInertiaWorld = Concat3(Concat3(rotation, body.invInertia), Transpose3(rotation));
}

void Scene::MoveProxies(Body& body) {
    for (FixtureId i = body.fixtureHead; i != -1; i = fixtures_[static_cast<usize>(i)].next) {
        Fixture& f = fixtures_[static_cast<usize>(i)];
        if (f.proxy != kNullNode) {
            broadphase_.MoveProxy(f.proxy, f.aabb, f.def.aabbMargin);
        }
    }
}

// -- driving bodies ------------------------------------------------------------------------

void Scene::SetLinearVelocity(BodyId body, const Vec4& v) {
    if (Contains(body) && Finite3(v) && !bodies_[static_cast<usize>(body)].IsStatic()) {
        bodies_[static_cast<usize>(body)].linearVelocity = v;
    }
}

void Scene::SetAngularVelocity(BodyId body, const Vec4& w) {
    if (Contains(body) && Finite3(w) && !bodies_[static_cast<usize>(body)].IsStatic()) {
        bodies_[static_cast<usize>(body)].angularVelocity = w;
    }
}

void Scene::SetPosition(BodyId body, const Vec4& p) {
    if (Contains(body)) {
        Transform xf = bodies_[static_cast<usize>(body)].transform;
        xf.position = p;
        SetTransform(body, xf);
    }
}

void Scene::SetTransform(BodyId body, const Transform& xf) {
    const Vec4& r = xf.rotation;
    if (locked_ || !Contains(body) || !Finite3(xf.position) || !Finite4(r) ||
        (r.x * r.x + r.y * r.y) + (r.z * r.z + r.w * r.w) <= kTiny) {
        return;  // non-finite, or a rotation with no direction (dmBody_SetTransform)
    }
    Body& b = bodies_[static_cast<usize>(body)];
    const Vec4 q = Normalize4(xf.rotation);
    // An unchanged pose -- the rotation as given or as normalised -- touches nothing: the stored
    // (swept) fixture boxes and the proxies stay as the step left them (WoW 0x1434949E0).
    const Vec4& p0 = b.transform.position;
    const Vec4& q0 = b.transform.rotation;
    const auto same4 = [](const Vec4& a, const Vec4& c) {
        return a.x == c.x && a.y == c.y && a.z == c.z && a.w == c.w;
    };
    if (p0.x == xf.position.x && p0.y == xf.position.y && p0.z == xf.position.z &&
        (same4(q0, xf.rotation) || same4(q0, q))) {
        return;
    }
    b.transform.rotation = q;
    b.worldCentre = QuatRotate(q, b.localCentre) + xf.position;
    b.sweep.c0 = b.sweep.c = b.worldCentre;
    b.sweep.q0 = b.sweep.q = q;
    b.SyncTransform();
    // dmBody::SetTransform (WoW 0x1434949E0) keeps the origin it was given; only the island
    // re-derives it from the centre.
    b.transform.position = xf.position;
    for (FixtureId i = b.fixtureHead; i != -1; i = fixtures_[static_cast<usize>(i)].next) {
        Fixture& f = fixtures_[static_cast<usize>(i)];
        f.aabb = FixtureAabb(f, b.transform);
        if (f.proxy != kNullNode) {
            broadphase_.MoveProxy(f.proxy, f.aabb, f.def.aabbMargin);
        }
    }
    newFixture_ = true;
}

void Scene::SetGyroscopic(BodyId body, bool gyroscopic) {
    if (Contains(body)) {
        bodies_[static_cast<usize>(body)].gyroscopic = gyroscopic;
    }
}

void Scene::SetMaterialTable(std::span<const SurfaceMaterial> table) {
    materials_.assign(table.begin(), table.end());
}

void Scene::SetActive(BodyId body, bool active) {
    if (locked_ || !Contains(body)) {
        return;
    }
    Body& b = bodies_[static_cast<usize>(body)];
    if (b.active == active) {
        return;
    }
    b.active = active;
    if (active) {
        // Each stored box is re-fitted at the current pose before its proxy is built, so a
        // body disabled after a fast step does not come back with the step's swept box
        // (dmBody::SetEnabled, WoW 0x143494730 / D4 0x141A2E250, via dmFixture::GetAABB).
        for (FixtureId i = b.fixtureHead; i != -1; i = fixtures_[static_cast<usize>(i)].next) {
            Fixture& f = fixtures_[static_cast<usize>(i)];
            f.aabb = FixtureAabb(f, b.transform);
            CreateProxy(i);
        }
        if (!b.sleeping) {
            b.awakeIndex = static_cast<i32>(awake_.size());
            awake_.push_back(body);
        }
    } else {
        DestroyContactsOf(body);
        for (FixtureId i = b.fixtureHead; i != -1; i = fixtures_[static_cast<usize>(i)].next) {
            DestroyProxy(i);
        }
        if (b.awakeIndex != -1) {
            awake_[static_cast<usize>(b.awakeIndex)] = -1;
            b.awakeIndex = -1;
        }
    }
}

void Scene::SetFilter(FixtureId fixture, const Filter& filter) {
    if (locked_ || fixture < 0 || fixture >= FixtureCount()) {
        return;
    }
    Fixture& f = fixtures_[static_cast<usize>(fixture)];
    if (f.def.filter.categoryBits == filter.categoryBits &&
        f.def.filter.includeMask == filter.includeMask &&
        f.def.filter.groupIndex == filter.groupIndex) {
        return;
    }
    f.def.filter = filter;
    for (i32 e = f.contactHead; e != -1;) {
        const i32 id = e >> 1;
        const Contact& c = contacts_[static_cast<usize>(id)].contact;
        const i32 next = c.next[e & 1];
        const FixtureId other = (e & 1) == 0 ? c.fixtureB : c.fixtureA;
        if (!ShouldCollide(f.def.filter, fixtures_[static_cast<usize>(other)].def.filter)) {
            DestroyContact(id);
        }
        e = next;
    }
    if (f.proxy != kNullNode) {
        broadphase_.TouchProxy(f.proxy);
    }
    newFixture_ = true;
}

void Scene::SetScale(BodyId body, f32 ratio) {
    if (locked_ || !Contains(body) || !(std::fabs(ratio - 1.0f) >= 1.1920929e-7f)) {
        return;
    }
    Body& b = bodies_[static_cast<usize>(body)];
    // dmFixture::ApplyScale (0x14349CCE0): spheres, capsules and hulls; a height field is left
    // as it is, box and proxy included.
    for (FixtureId i = b.fixtureHead; i != -1; i = fixtures_[static_cast<usize>(i)].next) {
        Fixture& f = fixtures_[static_cast<usize>(i)];
        Shape& shape = shapes_->Mutable(f.def.shape);
        if (Sphere* s = std::get_if<Sphere>(&shape)) {
            s->centre = s->centre * ratio;
            s->radius = ratio * s->radius;
        } else if (Capsule* c = std::get_if<Capsule>(&shape)) {
            c->p1 = c->p1 * ratio;
            c->p2 = c->p2 * ratio;
            c->radius = ratio * c->radius;
        } else if (Polytope* p = std::get_if<Polytope>(&shape)) {
            ScalePolytope(*p, ratio);
        } else {
            continue;
        }
        f.aabb = FixtureAabb(f, b.transform);
        if (f.proxy != kNullNode) {
            broadphase_.MoveProxy(f.proxy, f.aabb, f.def.aabbMargin);
        }
    }
    if (b.type != BodyType::Static) {
        RecomputeMass(b);
    }
    // dmJoint::ScaleLocalAnchor (0x1434997D0): this body's side of each joint, anchor only.
    for (i32 e = b.jointHead; e != -1;) {
        Joint& j = joints_[static_cast<usize>(e >> 1)];
        const i32 side = e & 1;
        Vec4& anchor = side == 0 ? j.def.localAnchorA : j.def.localAnchorB;
        anchor = anchor * ratio;
        e = j.next[side];
    }
}

void Scene::SetBodyType(BodyId body, BodyType type) {
    if (locked_ || !Contains(body)) {
        return;
    }
    Body& b = bodies_[static_cast<usize>(body)];
    if (b.type == type) {
        return;
    }
    DestroyContactsOf(body);
    b.type = type;
    RecomputeMass(b);
    if (type == BodyType::Static) {
        // Not through SetAwake, which refuses a static body: the body leaves the awake list
        // here (dmBody::SetType, D4 0x141A2E0E0).
        b.linearVelocity = Vec4{};
        b.angularVelocity = Vec4{};
        b.sleeping = true;
        if (b.awakeIndex != -1) {
            awake_[static_cast<usize>(b.awakeIndex)] = -1;
            b.awakeIndex = -1;
        }
    }
    // Every change clears what was accumulated under the old type.
    b.force = Vec4{};
    b.torque = Vec4{};
    b.sweep.c0 = b.sweep.c = b.worldCentre;
    b.sweep.q0 = b.sweep.q = b.transform.rotation;
    // The proxies move to their new type's tree.
    for (FixtureId i = b.fixtureHead; i != -1; i = fixtures_[static_cast<usize>(i)].next) {
        if (fixtures_[static_cast<usize>(i)].proxy != kNullNode) {
            DestroyProxy(i);
            CreateProxy(i);
        }
    }
}

void Scene::ApplyForceAtPoint(BodyId body, const Vec4& force, const Vec4& point) {
    if (!Contains(body) || !Finite3(force) || !Finite3(point)) {
        return;
    }
    Body& b = bodies_[static_cast<usize>(body)];
    if (!b.active || b.sleeping) {
        return;
    }
    b.force = force + b.force;
    b.torque = Cross3(point - b.worldCentre, force) + b.torque;
}

void Scene::ApplyTorque(BodyId body, const Vec4& torque) {
    if (!Contains(body) || !Finite3(torque)) {
        return;
    }
    Body& b = bodies_[static_cast<usize>(body)];
    if (b.active && !b.sleeping) {
        b.torque = torque + b.torque;
    }
}

void Scene::ApplyLinearImpulse(BodyId body, const Vec4& impulse, const Vec4& point) {
    if (!Contains(body) || !Finite3(impulse) || !Finite3(point)) {
        return;
    }
    Body& b = bodies_[static_cast<usize>(body)];
    if (!b.active || b.sleeping || b.type != BodyType::Dynamic) {
        return;
    }
    b.linearVelocity = b.linearVelocity + impulse * b.invMass;
    b.angularVelocity =
        b.angularVelocity + b.invInertiaWorld.Transform(Cross3(point - b.worldCentre, impulse));
}

void Scene::Wake(BodyId body) {
    if (Contains(body)) {
        SetAwake(bodies_[static_cast<usize>(body)], true);
    }
}

void Scene::SetAwake(Body& body, bool awake) {
    if (body.IsStatic() || !body.active || body.sleeping == !awake) {
        return;
    }
    const BodyId id = static_cast<BodyId>(&body - bodies_.data());
    if (awake) {
        body.linearVelocity = Vec4{};
        body.angularVelocity = Vec4{};
        body.force = Vec4{};
        body.torque = Vec4{};
        body.sleepTime = 0.0f;
        body.awakeIndex = static_cast<i32>(awake_.size());
        awake_.push_back(id);
        // Its contacts come back onto the update list.
        for (FixtureId i = body.fixtureHead; i != -1; i = fixtures_[static_cast<usize>(i)].next) {
            for (i32 e = fixtures_[static_cast<usize>(i)].contactHead; e != -1;) {
                const ContactId c = e >> 1;
                const i32 next = contacts_[static_cast<usize>(c)].contact.next[e & 1];
                if (contacts_[static_cast<usize>(c)].contact.updateIndex == -1) {
                    QueueContact(c);
                }
                e = next;
            }
        }
    } else {
        body.linearVelocity = Vec4{};
        body.angularVelocity = Vec4{};
        body.force = Vec4{};
        body.torque = Vec4{};
        if (body.awakeIndex != -1) {
            awake_[static_cast<usize>(body.awakeIndex)] = -1;
            body.awakeIndex = -1;
        }
    }
    body.sleeping = !awake;
}

// -- joints --------------------------------------------------------------------------------

JointId Scene::AddJoint(const JointDef& def) {
    if (locked_ || !Contains(def.bodyA) || !Contains(def.bodyB) || def.bodyA == def.bodyB) {
        return -1;
    }
    const JointId id = static_cast<JointId>(joints_.size());
    Joint joint = MakeJoint(def);
    Body& a = bodies_[static_cast<usize>(def.bodyA)];
    Body& b = bodies_[static_cast<usize>(def.bodyB)];
    joint.next[0] = a.jointHead;
    a.jointHead = id << 1;
    joint.next[1] = b.jointHead;
    b.jointHead = (id << 1) | 1;
    joints_.push_back(joint);

    if (!def.collideConnected) {
        DestroyContactsBetween(def.bodyA, def.bodyB);
    }
    return id;
}

void Scene::DestroyContactsBetween(BodyId a, BodyId b) {
    for (FixtureId i = bodies_[static_cast<usize>(b)].fixtureHead; i != -1;
         i = fixtures_[static_cast<usize>(i)].next) {
        for (i32 e = fixtures_[static_cast<usize>(i)].contactHead; e != -1;) {
            const ContactId c = e >> 1;
            const Contact& contact = contacts_[static_cast<usize>(c)].contact;
            const i32 next = contact.next[e & 1];
            const BodyId other = (e & 1) == 0 ? contact.bodyB : contact.bodyA;
            if (other == a) {
                DestroyContact(c);
            }
            e = next;
        }
    }
}

void Scene::SetJointFrames(JointId joint, const Vec4& anchorA, const Vec4& anchorB, const Vec4& frameA,
                           const Vec4& frameB) {
    if (locked_ || joint < 0 || joint >= JointCount() || !Finite3(anchorA) || !Finite3(anchorB) ||
        !Finite4(frameA) || !Finite4(frameB)) {
        return;
    }
    Joint& old = joints_[static_cast<usize>(joint)];
    JointDef def = old.def;
    def.localAnchorA = anchorA;
    def.localAnchorB = anchorB;
    def.localFrameA = frameA;
    def.localFrameB = frameB;
    Joint fresh = MakeJoint(def);
    fresh.next[0] = old.next[0];
    fresh.next[1] = old.next[1];
    fresh.islandStamp = old.islandStamp;
    old = fresh;
}

void Scene::ReplaceJoint(JointId joint, const JointDef& def) {
    if (locked_ || joint < 0 || joint >= JointCount()) {
        return;
    }
    Joint& old = joints_[static_cast<usize>(joint)];
    if (def.bodyA != old.bodyA || def.bodyB != old.bodyB) {
        return;
    }
    const bool dropContacts = old.collideConnected && !def.collideConnected;
    Joint fresh = MakeJoint(def);
    fresh.next[0] = old.next[0];
    fresh.next[1] = old.next[1];
    fresh.islandStamp = old.islandStamp;
    old = fresh;
    if (dropContacts) {
        DestroyContactsBetween(def.bodyA, def.bodyB);
    }
}

// -- jointed masses ------------------------------------------------------------------------

namespace {

/// How far a joint's anchor on one body sits from that body's centre of mass
/// (dmJoint::AnchorDistanceA/B, D4 0x141A62A90): zero for the families with no anchor there.
f32 AnchorDistance(const Joint& joint, i32 side, const Body& body) {
    if (joint.def.kind == JointKind::Position || joint.def.kind == JointKind::Mouse) {
        return 0.0f;
    }
    const Vec4& anchor = side == 0 ? joint.def.localAnchorA : joint.def.localAnchorB;
    return std::sqrt(LengthSquared3(anchor - body.localCentre));
}

void ScaleRows(Mtx& m, f32 s) {
    for (Vec4& c : m.c) {
        c = c * Vec4::Splat(s);
    }
}

/// The engine's check before it rescales a body: finite and symmetric, determinant >= 0.
bool ValidInertia(const Mtx& m) {
    for (i32 i = 0; i < 3; ++i) {
        if (!Finite3(m.c[i])) {
            return false;
        }
    }
    const f32 det = Dot3(m.c[0], Cross3(m.c[1], m.c[2]));
    return std::isfinite(det) && det >= 0.0f && m.c[0].y == m.c[1].x && m.c[0].z == m.c[2].x &&
           m.c[1].z == m.c[2].y;
}

bool ValidMass(f32 m) {
    return std::isfinite(m) && m >= 0.0f;
}

}  // namespace

void Scene::ConditionMass(BodyId id, BodyId parent, Vector<u8>& visited) {
    // dmBody::ConditionMassRecursive (D4 0x141A5BE60). Visited before the type test: a
    // kinematic anchor is walked through, not conditioned.
    visited[static_cast<usize>(id)] = 1;
    Body& body = bodies_[static_cast<usize>(id)];
    if (body.type == BodyType::Dynamic) {
        f32 reach = 0.0f;
        for (i32 e = body.jointHead; e != -1;) {
            const Joint& j = joints_[static_cast<usize>(e >> 1)];
            const i32 side = e & 1;
            e = j.next[side];
            if (j.def.kind != JointKind::Empty) {
                reach = std::max(AnchorDistance(j, side, body), reach);
            }
        }
        // The radius of gyration about the stiffest axis.
        const f32 gyration = std::sqrt(
            std::max(std::max(body.inertia.c[1].y, body.inertia.c[2].z), body.inertia.c[0].x) *
            body.invMass);
        f32 factor = 1.5f;
        if (reach > gyration && gyration > 0.0f) {
            factor = (reach / gyration) * (reach / gyration) * 1.5f;
        }
        const f32 parentMass =
            parent >= 0 ? bodies_[static_cast<usize>(parent)].mass : 0.0f;
        if (parent >= 0 && parentMass > 0.0f && body.mass > 0.0f) {
            const f32 mass = std::min(body.mass, parentMass * 0.75f);
            ScaleRows(body.inertia, (mass / body.mass) * factor);
            ScaleRows(body.invInertia, body.mass / (mass * factor));
            body.mass = mass;
            body.invMass = 1.0f / mass;
        } else {
            ScaleRows(body.inertia, factor);
            ScaleRows(body.invInertia, 1.0f / factor);
        }
    }
    for (i32 e = body.jointHead; e != -1;) {
        const Joint& j = joints_[static_cast<usize>(e >> 1)];
        const i32 side = e & 1;
        e = j.next[side];
        const BodyId other = side == 0 ? j.bodyB : j.bodyA;
        if (j.def.kind != JointKind::Empty && other != parent &&
            !visited[static_cast<usize>(other)]) {
            ConditionMass(other, id, visited);
        }
    }
}

void Scene::ConditionJointedMasses(BodyId root) {
    if (locked_ || !Contains(root)) {
        return;
    }
    // The jointed set, depth first through every joint but an empty one.
    Vector<u8> visited(bodies_.size(), 0);
    Vector<BodyId> set;
    Vector<BodyId> stack{root};
    visited[static_cast<usize>(root)] = 1;
    while (!stack.empty()) {
        const BodyId id = stack.back();
        stack.pop_back();
        set.push_back(id);
        for (i32 e = bodies_[static_cast<usize>(id)].jointHead; e != -1;) {
            const Joint& j = joints_[static_cast<usize>(e >> 1)];
            const i32 side = e & 1;
            e = j.next[side];
            const BodyId other = side == 0 ? j.bodyB : j.bodyA;
            if (j.def.kind != JointKind::Empty && !visited[static_cast<usize>(other)]) {
                visited[static_cast<usize>(other)] = 1;
                stack.push_back(other);
            }
        }
    }
    f32 before = 0.0f;
    for (const BodyId id : set) {
        before = before + bodies_[static_cast<usize>(id)].mass;
    }

    std::fill(visited.begin(), visited.end(), u8{0});
    ConditionMass(root, -1, visited);

    f32 after = 0.0f;
    for (const BodyId id : set) {
        after = after + bodies_[static_cast<usize>(id)].mass;
    }
    if (before != 0.0f && after != 0.0f) {
        // Back to the set's old total. The engine stops at the first body the rescale would
        // leave invalid, keeping the ones before it.
        const f32 up = before / after;
        const f32 down = after / before;
        for (const BodyId id : set) {
            Body& body = bodies_[static_cast<usize>(id)];
            Mtx inertia = body.inertia;
            Mtx invInertia = body.invInertia;
            ScaleRows(inertia, up);
            ScaleRows(invInertia, down);
            const f32 mass = up * body.mass;
            const f32 invMass = down * body.invMass;
            if (!ValidMass(mass) || !ValidMass(invMass) || !ValidInertia(inertia) ||
                !ValidInertia(invInertia)) {
                break;
            }
            body.mass = mass;
            body.invMass = invMass;
            body.inertia = inertia;
            body.invInertia = invInertia;
        }
    }
    for (const BodyId id : set) {
        bodies_[static_cast<usize>(id)].SyncTransform();
    }
}

// -- contacts ------------------------------------------------------------------------------

ContactId Scene::FirstContact() const {
    for (usize i = 0; i < contacts_.size(); ++i) {
        if (contacts_[i].alive) {
            return static_cast<ContactId>(i);
        }
    }
    return -1;
}

ContactId Scene::NextContact(ContactId id) const {
    if (id < 0) {
        return -1;  // no contact has one; FirstContact starts a walk
    }
    for (usize i = static_cast<usize>(id) + 1; i < contacts_.size(); ++i) {
        if (contacts_[i].alive) {
            return static_cast<ContactId>(i);
        }
    }
    return -1;
}

const Contact* Scene::GetContact(ContactId id) const {
    if (id < 0 || id >= static_cast<ContactId>(contacts_.size()) ||
        !contacts_[static_cast<usize>(id)].alive) {
        return nullptr;
    }
    return &contacts_[static_cast<usize>(id)].contact;
}

Contact* Scene::GetContact(ContactId id) {
    return const_cast<Contact*>(static_cast<const Scene*>(this)->GetContact(id));
}

void Scene::QueueContact(ContactId id) {
    Contact& c = contacts_[static_cast<usize>(id)].contact;
    c.updateIndex = static_cast<i32>(contactUpdate_.size());
    contactUpdate_.push_back(id);
}

void Scene::UpdatePairs() {
    broadphase_.UpdatePairs([this](u64 a, u64 b) {
        AddPair(static_cast<FixtureId>(a), static_cast<FixtureId>(b));
    });
}

void Scene::AddPair(FixtureId a, FixtureId b) {
    const Fixture& fa = fixtures_[static_cast<usize>(a)];
    const Fixture& fb = fixtures_[static_cast<usize>(b)];
    if (fa.body == fb.body) {
        return;
    }
    const Filter& filterA = fa.def.filter;
    const Filter& filterB = fb.def.filter;
    if (filterA.groupIndex != 0 && filterA.groupIndex == filterB.groupIndex) {
        if (filterA.groupIndex <= 0) {
            return;
        }
    } else if ((filterA.includeMask & filterB.categoryBits) == 0 ||
               (filterB.includeMask & filterA.categoryBits) == 0) {
        return;
    }
    if (pairs_.count(PairKey(a, b)) != 0) {
        return;
    }
    const Body& ba = bodies_[static_cast<usize>(fa.body)];
    const Body& bb = bodies_[static_cast<usize>(fb.body)];
    if (ba.type != BodyType::Dynamic && bb.type != BodyType::Dynamic) {
        return;
    }
    // A joint with collideConnected off keeps its two bodies apart.
    for (i32 e = ba.jointHead; e != -1;) {
        const Joint& joint = joints_[static_cast<usize>(e >> 1)];
        const BodyId other = (e & 1) == 0 ? joint.bodyB : joint.bodyA;
        if (other == fb.body && !joint.collideConnected) {
            return;
        }
        e = joint.next[e & 1];
    }
    const i32 rankA = ShapeRank(TypeOf(shapes_->Get(fa.def.shape)));
    const i32 rankB = ShapeRank(TypeOf(shapes_->Get(fb.def.shape)));
    if (rankA >= 3 && rankB >= 3) {
        return;  // two meshes never collide
    }
    if (rankA >= rankB) {
        CreateContact(a, b);
    } else {
        CreateContact(b, a);
    }
}

ContactId Scene::CreateContact(FixtureId a, FixtureId b) {
    ContactId id;
    if (freeContact_ >= 0) {
        id = freeContact_;
        freeContact_ = contacts_[static_cast<usize>(id)].nextFree;
        contacts_[static_cast<usize>(id)] = ContactSlot{};
    } else {
        id = static_cast<ContactId>(contacts_.size());
        contacts_.emplace_back();
    }
    contacts_[static_cast<usize>(id)].alive = true;
    ++liveContacts_;

    Fixture& fa = fixtures_[static_cast<usize>(a)];
    Fixture& fb = fixtures_[static_cast<usize>(b)];
    Contact& c = contacts_[static_cast<usize>(id)].contact;
    c.fixtureA = a;
    c.fixtureB = b;
    c.bodyA = fa.body;
    c.bodyB = fb.body;
    c.enabled = !(fa.def.isSensor || fb.def.isSensor);
    c.touching = false;
    c.friction = MixFriction(fb.def.friction, fa.def.friction);
    c.restitution = MixRestitution(fa.def.restitution, fb.def.restitution);
    c.rollingResistance =
        std::fmax(RollingRadius(shapes_->Get(fa.def.shape)), RollingRadius(shapes_->Get(fb.def.shape))) *
        std::sqrt(fb.def.rollingResistance * fa.def.rollingResistance);

    const Body& ba = bodies_[static_cast<usize>(c.bodyA)];
    const Body& bb = bodies_[static_cast<usize>(c.bodyB)];
    if (!bb.sleeping || !ba.sleeping) {
        QueueContact(id);
    }

    // Newest first in both fixtures' edge lists.
    c.prev[0] = -1;
    c.next[0] = fa.contactHead;
    if (fa.contactHead != -1) {
        contacts_[static_cast<usize>(fa.contactHead >> 1)].contact.prev[fa.contactHead & 1] = id << 1;
    }
    fa.contactHead = id << 1;
    ++fa.contactCount;
    Contact& c2 = contacts_[static_cast<usize>(id)].contact;
    c2.prev[1] = -1;
    c2.next[1] = fb.contactHead;
    if (fb.contactHead != -1) {
        contacts_[static_cast<usize>(fb.contactHead >> 1)].contact.prev[fb.contactHead & 1] =
            (id << 1) | 1;
    }
    fb.contactHead = (id << 1) | 1;
    ++fb.contactCount;
    pairs_.insert(PairKey(a, b));
    return id;
}

void Scene::DestroyContact(ContactId id) {
    Contact& c = contacts_[static_cast<usize>(id)].contact;
    const FixtureId owners[2] = {c.fixtureA, c.fixtureB};
    for (i32 side = 0; side < 2; ++side) {
        const i32 prev = c.prev[side];
        const i32 next = c.next[side];
        if (prev != -1) {
            contacts_[static_cast<usize>(prev >> 1)].contact.next[prev & 1] = next;
        }
        if (next != -1) {
            contacts_[static_cast<usize>(next >> 1)].contact.prev[next & 1] = prev;
        }
        Fixture& f = fixtures_[static_cast<usize>(owners[side])];
        if (f.contactHead == ((id << 1) | side)) {
            f.contactHead = next;
        }
        --f.contactCount;
    }
    if (c.updateIndex != -1) {
        contactUpdate_[static_cast<usize>(c.updateIndex)] = -1;
    }
    pairs_.erase(PairKey(c.fixtureA, c.fixtureB));
    ContactSlot& slot = contacts_[static_cast<usize>(id)];
    slot = ContactSlot{};
    slot.nextFree = freeContact_;
    freeContact_ = id;
    --liveContacts_;
}

void Scene::DestroyContactsOf(BodyId body) {
    const Body& b = bodies_[static_cast<usize>(body)];
    for (FixtureId i = b.fixtureHead; i != -1; i = fixtures_[static_cast<usize>(i)].next) {
        while (fixtures_[static_cast<usize>(i)].contactHead != -1) {
            DestroyContact(fixtures_[static_cast<usize>(i)].contactHead >> 1);
        }
    }
}

void Scene::Collide() {
    for (usize k = 0; k < contactUpdate_.size(); ++k) {
        const i32 id = contactUpdate_[k];
        if (id == -1 || !contacts_[static_cast<usize>(id)].alive) {
            continue;
        }
        contactUpdate_[k] = -1;
        Contact& c = contacts_[static_cast<usize>(id)].contact;
        c.updateIndex = -1;
        const Fixture& fa = fixtures_[static_cast<usize>(c.fixtureA)];
        const Fixture& fb = fixtures_[static_cast<usize>(c.fixtureB)];
        if (!Overlaps(broadphase_.FatAabb(fa.proxy), broadphase_.FatAabb(fb.proxy))) {
            DestroyContact(id);
            continue;
        }
        const Body& a = bodies_[static_cast<usize>(c.bodyA)];
        const Body& b = bodies_[static_cast<usize>(c.bodyB)];
        if (a.sleeping && b.sleeping) {
            continue;
        }
        CollideContact(c);
    }
    contactUpdate_.clear();
}

void Scene::CollideContact(Contact& c, bool invalidateSat) {
    const Body& a = bodies_[static_cast<usize>(c.bodyA)];
    const Body& b = bodies_[static_cast<usize>(c.bodyB)];
    const Shape& shapeA = shapes_->Get(fixtures_[static_cast<usize>(c.fixtureA)].def.shape);
    const Shape& shapeB = shapes_->Get(fixtures_[static_cast<usize>(c.fixtureB)].def.shape);

    if (IsMesh(TypeOf(shapeA))) {
        CollideMeshContact(c, invalidateSat);
        return;
    }
    // A convex pair runs its narrowphase only while the fixtures' stored boxes overlap; apart,
    // the contact drops its manifold and keeps its warm caches (dmConvexContact::UpdateManifold,
    // WoW 0x1434C3CE0 -- the sign bits of both differences, x, y and z).
    const Aabb& boxA = fixtures_[static_cast<usize>(c.fixtureA)].aabb;
    const Aabb& boxB = fixtures_[static_cast<usize>(c.fixtureB)].aabb;
    const Vec4 over1 = boxB.upper - boxA.lower;
    const Vec4 over2 = boxA.upper - boxB.lower;
    if (std::signbit(over1.x) || std::signbit(over1.y) || std::signbit(over1.z) ||
        std::signbit(over2.x) || std::signbit(over2.y) || std::signbit(over2.z)) {
        c.touching = false;
        c.manifolds.clear();
        return;
    }
    if (invalidateSat) {
        c.sat.type = 0;
    }
    const bool swap = DispatchRank(TypeOf(shapeB)) > DispatchRank(TypeOf(shapeA));
    const Shape& first = swap ? shapeB : shapeA;
    const Shape& second = swap ? shapeA : shapeB;
    const Transform& xfFirst = swap ? b.transform : a.transform;
    const Transform& xfSecond = swap ? a.transform : b.transform;
    ContactManifold fresh =
        TypeOf(first) == ShapeType::Polytope
            ? CollidePolytopeInFrame(As<Polytope>(first), second, xfFirst, xfSecond, &c.sat,
                                     &c.gjk)
            : CollidePair(RoundInWorld(first, xfFirst), RoundInWorld(second, xfSecond), &c.sat);
    if (swap) {
        fresh.normal = -fresh.normal;
    }

    Manifold next;
    next.count = fresh.count;
    next.normal = fresh.normal;
    for (i32 i = 0; i < fresh.count; ++i) {
        next.points[static_cast<usize>(i)].point = fresh.points[static_cast<usize>(i)].point;
        next.points[static_cast<usize>(i)].separation =
            fresh.points[static_cast<usize>(i)].separation;
        next.points[static_cast<usize>(i)].id = fresh.points[static_cast<usize>(i)].id;
    }
    if (next.count == 0) {
        c.touching = false;
        c.manifolds.clear();
        return;
    }
    if (c.manifolds.empty()) {
        next.token = nextManifoldToken_++;
        for (i32 i = 0; i < next.count; ++i) {
            next.points[static_cast<usize>(i)].isNew = true;
        }
        c.manifolds.push_back(next);
    } else {
        MatchManifold(c.manifolds.front(), next);
        c.manifolds.front() = next;
    }
    c.touching = true;
}

void Scene::CollideMeshContact(Contact& c, bool invalidateSat) {
    const Body& meshBody = bodies_[static_cast<usize>(c.bodyA)];
    const Body& convexBody = bodies_[static_cast<usize>(c.bodyB)];
    const Fixture& convexFixture = fixtures_[static_cast<usize>(c.fixtureB)];
    const Shape& meshShape = shapes_->Get(fixtures_[static_cast<usize>(c.fixtureA)].def.shape);
    const Shape& convexShape = shapes_->Get(convexFixture.def.shape);
    const Transform& xfA = meshBody.transform;
    const Transform& xfB = convexBody.transform;

    const MeshSourceView view(meshShape, convexFixture.def.filter.categoryBits);
    const Transform inverse = InverseTransform(xfA);
    UpdateTriangleBuffer(c.mesh, *view.source, TransformAabb(inverse, convexFixture.aabb),
                         convexFixture.def.aabbMargin);

    Vector<Manifold> fresh;
    if (!c.mesh.entries.empty()) {
        switch (TypeOf(convexShape)) {
            case ShapeType::Polytope: {
                // Into the mesh's frame by quaternion, as dmMeshContact::UpdateManifolds
                // (WoW 0x1434A61D0) carries every convex shape.
                Transform xfRel;
                xfRel.rotation = RelativeRotation(xfA.rotation, xfB.rotation);
                xfRel.position = QuatRotate(inverse.rotation, xfB.position - xfA.position);
                fresh = CollideMeshPolytope(*view.source, c.mesh.entries,
                                            As<Polytope>(convexShape), xfRel, xfA,
                                            c.manifolds, invalidateSat);
                break;
            }
            case ShapeType::Capsule: {
                const Capsule& capsule = As<Capsule>(convexShape);
                Capsule local = capsule;
                local.p1 = IntoFrame(xfA, xfB, capsule.p1);
                local.p2 = IntoFrame(xfA, xfB, capsule.p2);
                fresh = CollideMeshCapsule(*view.source, c.mesh.entries, local, xfA, c.manifolds);
                break;
            }
            case ShapeType::Sphere: {
                const Sphere& sphere = As<Sphere>(convexShape);
                Sphere local = sphere;
                local.centre = IntoFrame(xfA, xfB, sphere.centre);
                fresh = CollideMeshSphere(*view.source, c.mesh.entries, local, xfA, c.manifolds);
                break;
            }
            default:
                break;
        }
    }
    if (fresh.empty()) {
        c.manifolds.clear();
        c.touching = false;
        return;
    }
    for (Manifold& m : fresh) {
        if (m.token == 0) {
            m.token = nextManifoldToken_++;
        }
    }
    c.manifolds = std::move(fresh);
    c.touching = true;

    // A height field re-mixes the contact against the world material table, over the cells its
    // points name by triangle (the id's high half), every step (WoW 0x1434A61D0). A point whose
    // id names no cell is skipped where the engine would read past the samples.
    const HeightField* field = std::get_if<HeightField>(&meshShape);
    if (field == nullptr || materials_.empty() || field->countY < 2) {
        return;
    }
    i32 count = 0;
    f32 friction = 0.0f;
    f32 restitution = 0.0f;
    for (const Manifold& m : c.manifolds) {
        for (i32 p = 0; p < m.count; ++p) {
            const i32 cell = static_cast<i32>(m.points[static_cast<usize>(p)].id >> 32) >> 1;
            const i64 sample = static_cast<i64>(cell) + cell / (field->countY - 1);
            if (cell < 0 || sample >= static_cast<i64>(field->samples.size())) {
                continue;
            }
            const u16 material = field->samples[static_cast<usize>(sample)].material;
            if (material < materials_.size()) {
                ++count;
                friction = friction + materials_[material].friction;
                restitution = restitution + materials_[material].restitution;
            }
        }
    }
    if (count > 0) {
        const f32 inv = 1.0f / static_cast<f32>(count);
        c.friction = std::sqrt((inv * convexFixture.def.friction) * friction);
        c.restitution = std::fmax(inv * restitution, convexFixture.def.restitution);
    }
}

// -- the step ------------------------------------------------------------------------------

void Scene::Step(f32 dt, i32 velocityIterations, i32 positionIterations) {
    if (locked_) {
        return;
    }
    ++stepCount_;
    if (newFixture_) {
        UpdatePairs();
        newFixture_ = false;
    }

    StepContext step;
    step.dt = dt;
    step.invDt = std::abs(dt) > kTiny ? 1.0f / dt : 0.0f;
    step.dtRatio = std::min(invDt0_ * dt, 2.0f);
    step.velocityIterations = velocityIterations;
    step.positionIterations = positionIterations;

    Collide();
    if (dt > 0.0f) {
        Solve(step);
        SolveToi(step);
        invDt0_ = step.invDt;
    }
    broadphase_.Optimize();
}

void Scene::ClearIslandStamps() {
    // dmWorld::ClearIslandStamps (WoW 0x143490310): every body, contact and joint stamp.
    for (Body& body : bodies_) {
        body.islandStamp = 0;
    }
    for (ContactSlot& slot : contacts_) {
        slot.contact.islandStamp = 0;
    }
    for (Joint& joint : joints_) {
        joint.islandStamp = 0;
    }
    islandStamp_ = 0;
}

void Scene::Solve(const StepContext& step) {
    fastBodies_.clear();
    // The engine clears the stamps once its counter reaches 0x7fffffff (dmWorld::Solve, WoW
    // 0x14348D8A8) and compares them unsigned, so its counter may pass that mark within a
    // solve. Snowball's are signed, so it clears while this solve's islands -- at most one per
    // awake entry -- still fit. A clear changes nothing observable.
    if (static_cast<i64>(islandStamp_) + static_cast<i64>(awake_.size()) >=
        static_cast<i64>(std::numeric_limits<i32>::max())) {
        ClearIslandStamps();
    }
    const i32 stamp0 = islandStamp_;
    localIndex_.assign(bodies_.size(), -1);

    Vector<Island> islands;
    const usize seeds = awake_.size();
    for (usize k = 0; k < seeds; ++k) {
        const i32 seed = awake_[k];
        if (seed == -1) {
            continue;
        }
        Body& seedBody = bodies_[static_cast<usize>(seed)];
        if (seedBody.islandStamp > stamp0 || !seedBody.active) {
            continue;
        }
        const i32 stamp = ++islandStamp_;
        Island island;
        stack_.clear();
        stack_.push_back(seed);
        island.bodies.push_back(seed);
        localIndex_[static_cast<usize>(seed)] = 0;
        seedBody.islandStamp = stamp;

        while (!stack_.empty()) {
            const i32 index = stack_.back();
            stack_.pop_back();
            Body& body = bodies_[static_cast<usize>(index)];
            body.sleeping = true;   // re-set by the island sync if the island stays awake
            body.awakeIndex = -1;

            for (FixtureId f = body.fixtureHead; f != -1; f = fixtures_[static_cast<usize>(f)].next) {
                for (i32 e = fixtures_[static_cast<usize>(f)].contactHead; e != -1;) {
                    const ContactId cid = e >> 1;
                    Contact& c = contacts_[static_cast<usize>(cid)].contact;
                    const i32 side = e & 1;
                    e = c.next[side];
                    if (c.islandStamp == stamp || !c.enabled) {
                        continue;
                    }
                    if (c.updateIndex == -1) {
                        QueueContact(cid);
                    }
                    if (!c.touching) {
                        continue;
                    }
                    island.contacts.push_back(cid);
                    c.islandStamp = stamp;
                    const i32 other = side == 0 ? c.bodyB : c.bodyA;
                    Body& o = bodies_[static_cast<usize>(other)];
                    if (o.islandStamp != stamp) {
                        if (o.type != BodyType::Static) {
                            stack_.push_back(other);
                        }
                        localIndex_[static_cast<usize>(other)] =
                            static_cast<i32>(island.bodies.size());
                        island.bodies.push_back(other);
                        o.islandStamp = stamp;
                    }
                }
            }

            for (i32 e = body.jointHead; e != -1;) {
                const JointId jid = e >> 1;
                Joint& joint = joints_[static_cast<usize>(jid)];
                const i32 side = e & 1;
                e = joint.next[side];
                if (joint.islandStamp == stamp) {
                    continue;
                }
                const i32 other = side == 0 ? joint.bodyB : joint.bodyA;
                Body& o = bodies_[static_cast<usize>(other)];
                if (!o.active || (body.type == BodyType::Kinematic && o.type == BodyType::Kinematic)) {
                    continue;
                }
                island.joints.push_back(jid);
                joint.islandStamp = stamp;
                if (o.islandStamp != stamp) {
                    if (o.type != BodyType::Static) {
                        stack_.push_back(other);
                    }
                    localIndex_[static_cast<usize>(other)] = static_cast<i32>(island.bodies.size());
                    island.bodies.push_back(other);
                    o.islandStamp = stamp;
                }
            }
        }
        SolveIsland(island, step);
        islands.push_back(std::move(island));
    }

    // The awake list is rebuilt from the islands still awake, newest island first.
    awake_.clear();
    for (usize k = islands.size(); k-- > 0;) {
        if (islands[k].awake) {
            SynchronizeIsland(islands[k], step);
        }
    }
    UpdatePairs();
}

void Scene::SolveIsland(Island& island, const StepContext& step) {
    const f32 h = step.dt;
    Vector<SolverBody> solverBodies(island.bodies.size());
    for (usize k = 0; k < island.bodies.size(); ++k) {
        Body& body = bodies_[island.bodies[k]];
        SolverBody& s = solverBodies[k];
        s.c = body.sweep.c;
        s.q = body.sweep.q;
        if (body.type == BodyType::Static) {
            continue;  // zero velocity, zero inverse inertia
        }
        if (body.type == BodyType::Kinematic) {
            s.v = body.linearVelocity;
            s.w = body.angularVelocity;
            body.sweep.c0 = body.sweep.c;
            body.sweep.q0 = body.sweep.q;
            continue;
        }
        s.invInertiaWorld = WorldInverseInertia(body.sweep.q, body.invInertia);
        Vec4 v = (gravity_ * (body.gravityScale * body.mass) + body.force) * (body.invMass * h) +
                 body.linearVelocity;
        Vec4 w = (s.invInertiaWorld.c[1] * body.torque.y + s.invInertiaWorld.c[0] * body.torque.x +
                  s.invInertiaWorld.c[2] * body.torque.z) *
                     h +
                 body.angularVelocity;
        if (body.gyroscopic) {
            w = GyroscopicStep(body.sweep.q, body.inertia, w, h);
        }
        if (step.clearForces) {
            body.force = Vec4{};
            body.torque = Vec4{};
        }
        const f32 linear = std::max(0.0f, std::min(1.0f - body.linearDamping * h, 1.0f));
        const f32 angular = std::max(0.0f, std::min(1.0f - body.angularDamping * h, 1.0f));
        s.v = v * linear;
        s.w = w * angular;
        body.sweep.c0 = body.sweep.c;
        body.sweep.q0 = body.sweep.q;
        body.sweep.alpha0 = 0.0f;
    }

    SolverData data;
    data.step = &step;
    data.bodies = &solverBodies;

    Vector<IslandContact> contacts;
    contacts.reserve(island.contacts.size());
    for (const ContactId cid : island.contacts) {
        Contact& c = contacts_[static_cast<usize>(cid)].contact;
        contacts.push_back({&c, localIndex_[static_cast<usize>(c.bodyA)],
                            localIndex_[static_cast<usize>(c.bodyB)]});
    }
    Vector<IslandJoint> joints;
    joints.reserve(island.joints.size());
    for (const JointId jid : island.joints) {
        Joint& j = joints_[static_cast<usize>(jid)];
        IslandJoint ij{&j, localIndex_[static_cast<usize>(j.bodyA)],
                       localIndex_[static_cast<usize>(j.bodyB)]};
        if (j.def.kind == JointKind::Position && j.def.touchFixture >= 0) {
            // Only the other side's fixture index is compared, as the engine does.
            const Body& b = bodies_[static_cast<usize>(j.bodyB)];
            for (FixtureId f = b.fixtureHead; f != -1 && !ij.touching;
                 f = fixtures_[static_cast<usize>(f)].next) {
                for (i32 e = fixtures_[static_cast<usize>(f)].contactHead; e != -1;) {
                    const Contact& c = contacts_[static_cast<usize>(e >> 1)].contact;
                    const FixtureId other = (e & 1) == 0 ? c.fixtureB : c.fixtureA;
                    if (c.touching && other == j.def.touchFixture) {
                        ij.touching = true;
                    }
                    e = c.next[e & 1];
                }
            }
        }
        joints.push_back(ij);
    }

    JointSolver jointSolver(bodies_, joints, data);
    ContactSolver solver(bodies_, fixtures_, contacts, data);
    for (i32 i = 0; i < step.velocityIterations; ++i) {
        jointSolver.SolveVelocityConstraints();
        solver.SolveVelocityConstraints();
    }
    solver.StoreImpulses();

    // Integrate positions, under the per-step translation and rotation clamps.
    for (usize k = 0; k < island.bodies.size(); ++k) {
        const Body& body = bodies_[island.bodies[k]];
        if (body.type == BodyType::Static) {
            continue;
        }
        SolverBody& s = solverBodies[k];
        Vec4 v = s.v;
        Vec4 w = s.w;
        if (!Finite3(v) || !Finite3(w)) {
            v = Vec4{};
            w = Vec4{};
        }
        f32 scale = 1.0f;
        const Vec4 translation = v * h;
        const f32 tt = LengthSquared3(translation);
        if (16.0f < tt) {
            scale = 4.0f / std::sqrt(tt);
        }
        if (!body.allowFastRotation) {
            const Vec4 rotation = w * h;
            const f32 rr = LengthSquared3(rotation);
            if (0.61685032f < rr) {
                scale = std::min(scale, 0.78539819f / std::sqrt(rr));
            }
        }
        w = w * scale;
        v = v * scale;
        s.c = v * h + s.c;
        const Vec4 q = IntegrateOrientation(s.q, w, h);
        const f32 qq = (q.x * q.x + q.y * q.y) + (q.z * q.z + q.w * q.w);
        if (qq > kTiny) {
            s.q = q * (1.0f / std::sqrt(qq));
        }
        s.v = v;
        s.w = w;
    }

    for (i32 i = 0; i < step.positionIterations; ++i) {
        jointSolver.SolvePositionConstraints();
        solver.SolvePositionConstraints(kBaumgarte);
    }

    // Write back, and refit each body's fixture bounds over the swept step.
    for (usize k = 0; k < island.bodies.size(); ++k) {
        Body& body = bodies_[island.bodies[k]];
        if (body.type == BodyType::Static) {
            continue;
        }
        const SolverBody& s = solverBodies[k];
        if (Finite3(s.c) && Finite4(s.q)) {
            body.sweep.c = s.c;
            body.sweep.q = s.q;
            body.worldCentre = s.c;
            body.transform.rotation = s.q;
            body.SyncTransform();
        }
        if (Finite3(s.v) && Finite3(s.w)) {
            body.linearVelocity = s.v;
            body.angularVelocity = s.w;
        }
        SynchronizeFixtures(body);
    }

    // Sleep, per island: the slowest member to settle decides.
    island.awake = true;
    if (step.enableSleep) {
        f32 minSleep = constants::kMaxFloat.x;
        for (const i32 index : island.bodies) {
            Body& body = bodies_[static_cast<usize>(index)];
            if (body.type == BodyType::Static) {
                continue;
            }
            if (!body.allowSleep || !body.IsQuiet()) {
                body.sleepTime = 0.0f;
                minSleep = 0.0f;
            } else {
                body.sleepTime = h + body.sleepTime;
                minSleep = std::fmin(body.sleepTime, minSleep);
            }
        }
        if (minSleep >= kTimeToSleep) {
            for (const i32 index : island.bodies) {
                Body& body = bodies_[static_cast<usize>(index)];
                body.linearVelocity = Vec4{};
                body.angularVelocity = Vec4{};
                body.force = Vec4{};
                body.torque = Vec4{};
            }
            island.awake = false;
        }
    }
}

bool Scene::IsFast(const Body& body, f32 dt) const {
    const Vec4 r = body.transform.position - body.sweep.c;
    const Vec4 tip = Cross3(body.angularVelocity, r) + body.linearVelocity;
    const f32 motion = std::sqrt(LengthSquared3(body.angularVelocity)) * body.maxExtent +
                       std::sqrt(LengthSquared3(tip));
    return (0.5f * 0.5f) * body.minExtent < motion * dt;
}

void Scene::SynchronizeIsland(const Island& island, const StepContext& step) {
    for (const i32 index : island.bodies) {
        Body& body = bodies_[static_cast<usize>(index)];
        if (body.type == BodyType::Static) {
            continue;
        }
        body.isFast = false;
        MoveProxies(body);
        body.awakeIndex = static_cast<i32>(awake_.size());
        awake_.push_back(index);
        body.sleeping = false;
        if (body.type == BodyType::Dynamic && body.useContinuous && IsFast(body, step.dt)) {
            body.isFast = true;
            body.toiCount = 0;
            fastBodies_.push_back(index);
        }
    }
}

// -- continuous collision ------------------------------------------------------------------

void Scene::FinalizeSweep(Body& body) {
    body.sweep.c0 = body.sweep.c;
    body.sweep.q0 = body.sweep.q;
    body.sweep.alpha0 = 1.0f;
    body.worldCentre = body.sweep.c;
    body.transform.rotation = body.sweep.q;
    body.SyncTransform();
}

bool Scene::ProcessToiBody(i32 index, f32& fraction) {
    Body& body = bodies_[static_cast<usize>(index)];
    if (fraction == 1.0f) {
        return false;
    }
    if (body.toiCount == kMaxToiSubSteps) {
        FinalizeSweep(body);
        fraction = 1.0f;
        return false;
    }

    // The contacts to sweep against: static partners, or for a bullet anything non-dynamic
    // (a kinematic only while it is not already touching). At most 32, in fixture-list order.
    Vector<ContactId> candidates;
    for (FixtureId f = body.fixtureHead; f != -1; f = fixtures_[static_cast<usize>(f)].next) {
        for (i32 e = fixtures_[static_cast<usize>(f)].contactHead; e != -1;) {
            if (static_cast<i32>(candidates.size()) >= kMaxToiContacts) {
                break;
            }
            const ContactId cid = e >> 1;
            const Contact& c = contacts_[static_cast<usize>(cid)].contact;
            const i32 side = e & 1;
            e = c.next[side];
            const Body& other = bodies_[static_cast<usize>(side == 0 ? c.bodyB : c.bodyA)];
            bool eligible = false;
            if (body.isBullet) {
                eligible = other.type == BodyType::Static ||
                           (other.type == BodyType::Kinematic && !c.touching);
            } else {
                eligible = other.type == BodyType::Static;
            }
            if (eligible) {
                candidates.push_back(cid);
            }
        }
    }

    f32 minT = constants::kMaxFloat.x;
    bool hit = false;
    for (const ContactId cid : candidates) {
        Contact& c = contacts_[static_cast<usize>(cid)].contact;
        const Body& a = bodies_[static_cast<usize>(c.bodyA)];
        const Body& b = bodies_[static_cast<usize>(c.bodyB)];
        const Shape& shapeA = shapes_->Get(fixtures_[static_cast<usize>(c.fixtureA)].def.shape);
        const Fixture& fixtureB = fixtures_[static_cast<usize>(c.fixtureB)];
        const Shape& shapeB = shapes_->Get(fixtureB.def.shape);
        if (IsMesh(TypeOf(shapeA))) {
            const MeshSourceView view(shapeA, fixtureB.def.filter.categoryBits);
            UpdateTriangleBuffer(c.mesh, *view.source,
                                 TransformAabb(InverseTransform(a.transform), fixtureB.aabb),
                                 fixtureB.def.aabbMargin);
            Sweep sweepMesh = a.sweep;
            sweepMesh.alpha0 = body.sweep.alpha0;
            const ToiOutput out = MeshTimeOfImpact(c.mesh, *view.source, sweepMesh, a.localCentre,
                                                   SupportProxy(shapeB), ShapeCentroid(shapeB),
                                                   b.sweep, b.localCentre);
            if (out.state != ToiState::Separated && out.t < minT) {
                minT = out.t;
                hit = true;
            }
            continue;
        }
        ToiInput in;
        in.proxyA = SupportProxy(shapeA);
        in.proxyB = SupportProxy(shapeB);
        in.sweepA = a.sweep;
        in.sweepB = b.sweep;
        in.localCentreA = a.localCentre;
        in.localCentreB = b.localCentre;
        (c.bodyA == index ? in.sweepB : in.sweepA).alpha0 = body.sweep.alpha0;
        const ToiOutput out = TimeOfImpact(in);
        if (out.state != ToiState::Separated && out.t < minT) {
            minT = out.t;
            hit = true;
        }
    }
    if (!hit) {
        FinalizeSweep(body);
        fraction = 1.0f;
        return false;
    }

    f32 alpha = (1.0f - body.sweep.alpha0) * minT + body.sweep.alpha0;
    if (kToiSnapToOne < alpha) {
        alpha = 1.0f;
    }
    fraction = alpha;
    ++body.toiCount;

    const Sweep backup = body.sweep;
    AdvanceSweep(body.sweep, alpha);
    body.sweep.c = body.sweep.c0;
    body.sweep.q = body.sweep.q0;
    body.worldCentre = body.sweep.c0;
    body.transform.rotation = body.sweep.q0;
    body.SyncTransform();

    bool touching = false;
    for (const ContactId cid : candidates) {
        Contact& c = contacts_[static_cast<usize>(cid)].contact;
        CollideContact(c, true);
        touching = touching || c.touching;
    }
    if (!touching) {
        body.sweep = backup;
        FinalizeSweep(body);
        fraction = 1.0f;
        return false;
    }
    return true;
}

void Scene::SolveToiIsland(i32 index, f32 dt, const StepContext& step) {
    Body& body = bodies_[static_cast<usize>(index)];

    // The fast body plus its non-dynamic partners that hold a manifold, at most 32.
    Vector<i32> bodies{index};
    Vector<ContactId> contactIds;
    for (FixtureId f = body.fixtureHead; f != -1; f = fixtures_[static_cast<usize>(f)].next) {
        for (i32 e = fixtures_[static_cast<usize>(f)].contactHead; e != -1;) {
            if (static_cast<i32>(contactIds.size()) >= kMaxToiContacts) {
                break;
            }
            const ContactId cid = e >> 1;
            const Contact& c = contacts_[static_cast<usize>(cid)].contact;
            const i32 side = e & 1;
            e = c.next[side];
            if (c.manifolds.empty()) {
                continue;
            }
            const i32 other = side == 0 ? c.bodyB : c.bodyA;
            const BodyType type = bodies_[static_cast<usize>(other)].type;
            if (body.isBullet ? type == BodyType::Dynamic : type != BodyType::Static) {
                continue;
            }
            contactIds.push_back(cid);
            bodies.push_back(other);
        }
    }

    Vector<SolverBody> solverBodies(bodies.size());
    for (usize k = 0; k < bodies.size(); ++k) {
        const Body& b = bodies_[static_cast<usize>(bodies[k])];
        SolverBody& s = solverBodies[k];
        s.c = b.sweep.c;
        s.q = b.sweep.q;
        if (b.type != BodyType::Static) {
            // From the transform's rotation, as dmIsland::SolveTOI (WoW 0x1434A9590) reads it.
            s.invInertiaWorld = WorldInverseInertia(b.transform.rotation, b.invInertia);
            s.v = b.linearVelocity;
            s.w = b.angularVelocity;
        }
    }

    StepContext toi;
    toi.dt = dt;
    toi.invDt = std::abs(dt) > kTiny ? 1.0f / dt : 0.0f;
    toi.dtRatio = 1.0f;
    toi.velocityIterations = step.velocityIterations;
    toi.positionIterations = kToiPositionIterations;
    toi.warmStarting = false;
    toi.enableSleep = false;
    toi.clearForces = false;
    SolverData data;
    data.step = &toi;
    data.bodies = &solverBodies;
    Vector<IslandContact> contacts;
    for (usize k = 0; k < contactIds.size(); ++k) {
        Contact& c = contacts_[static_cast<usize>(contactIds[k])].contact;
        const i32 local = static_cast<i32>(k) + 1;
        contacts.push_back({&c, c.bodyA == index ? 0 : local, c.bodyA == index ? local : 0});
    }
    ContactSolver solver(bodies_, fixtures_, contacts, data);
    for (i32 i = 0; i < toi.velocityIterations; ++i) {
        solver.SolveVelocityConstraints();
    }
    for (i32 i = 0; i < toi.positionIterations; ++i) {
        if (solver.SolvePositionConstraints(kToiBaumgarte)) {
            break;
        }
    }

    SolverBody& s = solverBodies[0];
    if (Finite3(s.c) && Finite4(s.q)) {
        body.sweep.c0 = body.sweep.c = s.c;
        body.sweep.q0 = body.sweep.q = s.q;
        body.worldCentre = s.c;
        body.transform.rotation = s.q;
        body.SyncTransform();
    }
    Vec4 v = s.v;
    Vec4 w = s.w;
    if (!Finite3(v) || !Finite3(w)) {
        v = Vec4{};
        w = Vec4{};
    }
    f32 scale = 1.0f;
    const f32 tt = LengthSquared3(v * dt);
    if (16.0f < tt) {
        scale = 4.0f / std::sqrt(tt);
    }
    if (!body.allowFastRotation) {
        const f32 rr = LengthSquared3(w * dt);
        if (0.61685032f < rr) {
            scale = std::min(scale, 0.78539819f / std::sqrt(rr));
        }
    }
    w = w * scale;
    v = v * scale;
    const Vec4 centre = v * dt + body.sweep.c;
    const Vec4 spin = Normalize4(IntegrateOrientation(body.sweep.q, w, dt));
    if (Finite3(centre) && Finite4(spin)) {
        body.sweep.c = centre;
        body.sweep.q = spin;
        body.worldCentre = centre;
        body.transform.rotation = spin;
        body.SyncTransform();
    }
    if (Finite3(v) && Finite3(w)) {
        body.linearVelocity = v;
        body.angularVelocity = w;
    }
    SynchronizeFixtures(body);
}

void Scene::SolveToi(const StepContext& step) {
    if (fastBodies_.empty()) {
        return;
    }
    Vector<f32> fractions(fastBodies_.size(), 0.0f);
    Vector<u8> hits(fastBodies_.size(), 0);
    for (;;) {
        bool any = false;
        for (usize k = 0; k < fastBodies_.size(); ++k) {
            hits[k] = ProcessToiBody(fastBodies_[k], fractions[k]) ? 1 : 0;
            any = any || hits[k] != 0;
        }
        if (!any) {
            break;
        }
        for (usize k = 0; k < fastBodies_.size(); ++k) {
            if (hits[k] != 0) {
                SolveToiIsland(fastBodies_[k], (1.0f - fractions[k]) * step.dt, step);
            }
        }
        for (usize k = 0; k < fastBodies_.size(); ++k) {
            if (hits[k] != 0) {
                MoveProxies(bodies_[static_cast<usize>(fastBodies_[k])]);
            }
        }
        UpdatePairs();
    }
}

// -- world queries -------------------------------------------------------------------------

bool Scene::PassesQueryFilter(const Fixture& f, const QueryFilter& filter) const {
    const Filter& fixture = f.def.filter;
    if ((fixture.categoryBits & filter.includeMask) == 0) {
        return false;
    }
    if (!filter.ignoreFixtureMask && (fixture.includeMask & filter.categoryBits) == 0) {
        return false;
    }
    if (filter.groupIndex != 0 && fixture.groupIndex != 0) {
        if (filter.groupIndex == fixture.groupIndex) {
            return filter.groupIndex > 0;
        }
        return filter.groupIndex < 0;
    }
    return true;
}

void Scene::QueryAabb(const Aabb& box, u32 treeMask, const QueryFilter& filter,
                      Vector<FixtureId>& out) const {
    for (i32 t = 0; t < kProxyTreeCount; ++t) {
        if (((treeMask >> t) & 1u) == 0) {
            continue;
        }
        const AabbTree& tree = broadphase_.Tree(static_cast<ProxyTree>(t));
        tree.Query(box, [&](i32 node) {
            const FixtureId fixture = static_cast<FixtureId>(tree.UserData(node));
            if (PassesQueryFilter(fixtures_[static_cast<usize>(fixture)], filter)) {
                out.push_back(fixture);
            }
        });
    }
}

bool Scene::CastFixture(FixtureId fixture, const CastInput& in, u16 category,
                        RayHit& hit) const {
    const Fixture& f = fixtures_[static_cast<usize>(fixture)];
    const Shape& shape = shapes_->Get(f.def.shape);
    const Transform& xf = bodies_[static_cast<usize>(f.body)].transform;
    CastHit out;
    i32 triangle = -1;
    bool found = false;
    if (const Sphere* s = std::get_if<Sphere>(&shape)) {
        found = CastSphere(s->centre, s->radius, xf, in, out);
    } else if (const Capsule* c = std::get_if<Capsule>(&shape)) {
        found = CastCapsule(c->p1, c->p2, c->radius, xf, in, out);
    } else if (const Polytope* p = std::get_if<Polytope>(&shape)) {
        found = CastPolytope(*p, xf, in, out);
    } else {
        found = CastTriangles(shape, xf, in, category, out, triangle);
    }
    if (found) {
        hit.fixture = fixture;
        hit.point = out.point;
        hit.normal = out.normal;
        hit.fraction = out.fraction;
        hit.triangle = triangle;
    }
    return found;
}

}  // namespace snowball
