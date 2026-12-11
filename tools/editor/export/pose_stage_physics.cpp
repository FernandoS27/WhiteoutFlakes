// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026 Fernando Sahmkow

#include "pose_stage_physics.h"

#include "renderer/physics/ground_plane.h"

#if defined(WDX_HAS_SNOWBALL)
#include "renderer/physics/force_fields.h"
#include "renderer/physics/rig_settle.h"
#include "snowball/joint.h"
#include "snowball/polytope.h"
#include "snowball/scene.h"
#include "snowball/shape.h"
#endif

#include <whiteout/models/wem/anim/animator.h>
#include <whiteout/models/wem/rigging/ik.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <set>
#include <vector>

namespace whiteout::flakes {

void DropAndTilt(std::vector<Matrix44f>& frames, f32 height, f32 tiltX, f32 tiltY) {
    if (height == 0.0f && tiltX == 0.0f && tiltY == 0.0f)
        return;
    const auto turned = [](const Vector3f& v, f32 x, f32 y) {
        const Vector3f a{v.x, v.y * std::cos(x) - v.z * std::sin(x), v.y * std::sin(x) + v.z * std::cos(x)};
        return Vector3f{a.x * std::cos(y) + a.z * std::sin(y), a.y, -a.x * std::sin(y) + a.z * std::cos(y)};
    };
    for (Matrix44f& frame : frames) {
        for (int r = 0; r < 4; ++r) {
            const Vector3f row = turned(Vector3f{frame.data[r][0], frame.data[r][1], frame.data[r][2]}, tiltX, tiltY);
            frame.data[r][0] = row.x;
            frame.data[r][1] = row.y;
            frame.data[r][2] = row.z;
        }
        frame.data[3][2] += height;
    }
}

std::vector<u8> BodyMoves(const wem::PhysicsSet& physics, const wem::NodeTree& tree) {
    const std::size_t count = physics.bodies.size();
    // 0 unknown, 1 still, 2 moves; an Inherit body asks the one above it.
    std::vector<u8> state(count, 0);
    const auto indexOn = [&](u32 node) -> std::size_t {
        for (std::size_t i = 0; i < count; ++i)
            if (physics.bodies[i].node == node)
                return i;
        return count;
    };
    const auto resolve = [&](auto&& self, std::size_t i, u32 depth) -> u8 {
        if (state[i] != 0)
            return state[i];
        const wem::PhysicsBody& body = physics.bodies[i];
        u8 moves = 1;
        if (body.exemptFromRagdoll) {
            moves = 1;
        } else if (body.inheritDynamic) {
            for (u32 at = body.node < tree.size() ? tree.nodes[body.node].parent : wem::kInvalidNode;
                 at < tree.size() && depth <= tree.size(); at = tree.nodes[at].parent) {
                const std::size_t above = indexOn(at);
                if (above < count) {
                    moves = self(self, above, depth + 1);
                    break;
                }
            }
        } else {
            moves = body.motion == wem::BodyMotion::Dynamic && body.simulates ? 2 : 1;
        }
        state[i] = moves;
        return moves;
    };
    std::vector<u8> out(count, 0);
    for (std::size_t i = 0; i < count; ++i)
        out[i] = resolve(resolve, i, 0) == 2 ? 1 : 0;
    return out;
}

#if defined(WDX_HAS_SNOWBALL)

namespace {

namespace sb = ::snowball;

/// StarCraft II's step: a fixed 60 Hz behind an accumulator, at most four a
/// call, and time past that dropped rather than banked, so a stall settles
/// slowly instead of exploding.
constexpr f32 kStep = 1.0f / 60.0f;
constexpr i32 kMaxSteps = 4;
/// Twice Domino's 8 and 2: a figure is a long chain of joints, and a corpus of
/// 66 Warcraft III figures holds within 2% of its height at 16 and 4 where 8
/// and 2 tear a quarter of them on landing.
constexpr i32 kVelocityIterations = 16;
constexpr i32 kPositionIterations = 4;

sb::Vec4 ToVec4(const Vector3f& v) {
    return sb::Vec4{v.x, v.y, v.z, 0.0f};
}

sb::Vec4 ToVec4(const Quaternion& q) {
    return sb::Vec4{q.x, q.y, q.z, q.w};
}

Vector3f Origin(const Matrix44f& m) {
    return Vector3f{m.data[3][0], m.data[3][1], m.data[3][2]};
}

/// @p frame's rotation as a quaternion, its rows made unit length.
Quaternion RotationOf(const Matrix44f& frame) {
    Matrix44f unit = Matrix44f::identity();
    for (int r = 0; r < 3; ++r) {
        const Vector3f row{frame.data[r][0], frame.data[r][1], frame.data[r][2]};
        const f32 length = row.length();
        for (int c = 0; c < 3; ++c)
            unit.data[r][c] = length > 1e-8f ? frame.data[r][c] / length : (r == c ? 1.0f : 0.0f);
    }
    return wem::FromMatrix(unit).rotation.normalized();
}

Quaternion Conjugate(const Quaternion& q) {
    return Quaternion{-q.x, -q.y, -q.z, q.w};
}

/// Hamilton's product, @p b turned by @p a after it.
Quaternion Product(const Quaternion& a, const Quaternion& b) {
    return Quaternion{a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y, a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
                      a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w, a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z};
}

Vector3f RowLengths(const Matrix44f& m) {
    return Vector3f{Vector3f{m.data[0][0], m.data[0][1], m.data[0][2]}.length(),
                    Vector3f{m.data[1][0], m.data[1][1], m.data[1][2]}.length(),
                    Vector3f{m.data[2][0], m.data[2][1], m.data[2][2]}.length()};
}

/// @p p through the row-vector matrix @p m.
Vector3f Through(const Matrix44f& m, const Vector3f& p) {
    return Vector3f{p.x * m.data[0][0] + p.y * m.data[1][0] + p.z * m.data[2][0] + m.data[3][0],
                    p.x * m.data[0][1] + p.y * m.data[1][1] + p.z * m.data[2][1] + m.data[3][1],
                    p.x * m.data[0][2] + p.y * m.data[1][2] + p.z * m.data[2][2] + m.data[3][2]};
}

/// Metres per document unit. Snowball's slop and sleep tolerances are
/// metres, and a Warcraft III figure is ninety units tall.
f32 MetresPerUnit(const wem::Document& document) {
    return 1.0f / wem::UnitsPerMetre(wem::GameOf(document.defaultProfile));
}

/// @p wc3Size, a Warcraft III size, in @p document's units: as the editor's
/// `EditSize` restates it, by the profile's scene scale.
f32 DocumentSize(const wem::Document& document, f32 wc3Size) {
    const f32 scale = wem::Profile(document.defaultProfile).sceneScale;
    return scale > 0.0f ? wc3Size / scale : wc3Size;
}

/// @p frame as a body stands, in the scene's metres.
sb::Transform Placed(const Matrix44f& frame, f32 metres) {
    return sb::Transform{ToVec4(RotationOf(frame)), ToVec4(Origin(frame) * metres)};
}

/// @p points (metres) as a polytope the builder takes, so no box, cylinder or
/// hull goes without a collider: whole when it can be; else, flat, made as
/// thick as the engine's thinnest box along its flat way; else capped and
/// simplified, as the exporters simplify a hull to fit; else the box round
/// it. The builder refuses a cloud under 0.01 m on an axis, which is 0.55
/// Warcraft III units, and a hull past 128 edges.
sb::Polytope PolytopeOf(std::vector<sb::Vec4> points) {
    const auto v3 = [](const sb::Vec4& p) { return Vector3f{p.x, p.y, p.z}; };
    if (sb::Polytope whole = sb::MakePolytope(points); !whole.hull.vertices.empty())
        return whole;
    // The plane through three far-apart points; thickened along it when the
    // cloud is thinner than the engine's box.
    if (points.size() >= 3) {
        const Vector3f o = v3(points[0]);
        Vector3f far = o, third = o;
        for (const sb::Vec4& p : points)
            if ((v3(p) - o).length() > (far - o).length())
                far = v3(p);
        const Vector3f line = (far - o).length() > 1e-9f ? (far - o).normalized() : Vector3f{1, 0, 0};
        f32 off = 0.0f;
        for (const sb::Vec4& p : points) {
            const Vector3f d = v3(p) - o;
            if (const f32 away = (d - line * d.dot(line)).length(); away > off) {
                off = away;
                third = v3(p);
            }
        }
        Vector3f n = cross(far - o, third - o);
        if (n.length() > 1e-12f) {
            n = n.normalized();
            f32 low = 1e30f, high = -1e30f;
            for (const sb::Vec4& p : points) {
                low = std::min(low, v3(p).dot(n));
                high = std::max(high, v3(p).dot(n));
            }
            const f32 grow = sb::kMinBoxHalfExtent - (high - low) * 0.5f;
            if (grow > 0.0f) {
                std::vector<sb::Vec4> slab;
                for (const sb::Vec4& p : points)
                    for (const f32 side : {-grow, grow})
                        slab.push_back(sb::Vec4{p.x + n.x * side, p.y + n.y * side, p.z + n.z * side, 0.0f});
                if (sb::Polytope thick = sb::MakePolytope(slab); !thick.hull.vertices.empty())
                    return thick;
                points = std::move(slab);
            }
        }
    }
    for (const i32 cap : {40, 24})
        if (sb::Polytope capped = sb::MakePolytope(points, cap, true); !capped.hull.vertices.empty())
            return capped;
    Vector3f low{1e30f, 1e30f, 1e30f}, high{-1e30f, -1e30f, -1e30f};
    for (const sb::Vec4& p : points) {
        low = Vector3f{std::min(low.x, p.x), std::min(low.y, p.y), std::min(low.z, p.z)};
        high = Vector3f{std::max(high.x, p.x), std::max(high.y, p.y), std::max(high.z, p.z)};
    }
    const Vector3f mid = (low + high) * 0.5f, half = (high - low) * 0.5f;
    return sb::MakeBox(sb::Vec4{half.x, half.y, half.z, 0.0f},
                       sb::Transform{sb::Vec4{0, 0, 0, 1}, sb::Vec4{mid.x, mid.y, mid.z, 0.0f}});
}

/// @p shape in its body's frame, which is its node's with @p scale taken out:
/// the points carry the scale, and a sphere's or capsule's radius
/// `RoundShapeScale` of it. A triangle mesh makes none, as in the StarCraft II
/// stage.
sb::ShapeId AddShape(sb::ShapeStore& shapes, const wem::PhysicsShape& shape, const Vector3f& scale) {
    const auto place = [&](const Vector3f& p) {
        const Vector3f n = Through(shape.transform, p);
        return sb::Vec4{n.x * scale.x, n.y * scale.y, n.z * scale.z, 0.0f};
    };
    const f32 uniform = RoundShapeScale(shape, scale);
    std::vector<sb::Vec4> points;
    switch (shape.kind) {
    case wem::PhysicsShapeKind::Box:
        // Thin ones thickened in metres, by `PolytopeOf`.
        for (const f32 sx : {-1.0f, 1.0f})
            for (const f32 sy : {-1.0f, 1.0f})
                for (const f32 sz : {-1.0f, 1.0f})
                    points.push_back(place(Vector3f{shape.halfExtents.x * sx, shape.halfExtents.y * sy,
                                                    shape.halfExtents.z * sz}));
        break;
    case wem::PhysicsShapeKind::Sphere:
        return shapes.Add(sb::Sphere{place(Vector3f{0, 0, 0}), shape.radius * uniform});
    case wem::PhysicsShapeKind::Capsule: {
        const auto [a, b] = wem::CapsuleEnds(shape);
        const auto scaled = [&](const Vector3f& p) { return sb::Vec4{p.x * scale.x, p.y * scale.y, p.z * scale.z, 0.0f}; };
        if ((b - a).length() * uniform <= 1e-4f)
            return shapes.Add(sb::Sphere{scaled((a + b) * 0.5f), shape.radius * uniform});
        return shapes.Add(sb::Capsule{scaled(b), scaled(a), shape.radius * uniform});
    }
    case wem::PhysicsShapeKind::Cylinder:
        // Snowball has no cylinder: the prism a game without one carries,
        // which weighs what the editor says it does.
        for (const Vector3f& p : wem::CylinderPrism(shape))
            points.push_back(place(p));
        break;
    case wem::PhysicsShapeKind::ConvexHull:
        for (const Vector3f& p : shape.points)
            points.push_back(place(p));
        break;
    default:
        return -1;
    }
    return points.empty() ? -1 : shapes.Add(PolytopeOf(std::move(points)));
}

/// @p body's shapes as fixtures on a node scaled by @p scale, in metres, with
/// the density that keeps the document's mass.
std::vector<sb::FixtureDef> FixturesOf(sb::ShapeStore& shapes, const wem::PhysicsBody& body, const Vector3f& scale,
                                       f32 metres) {
    std::vector<sb::FixtureDef> out;
    const f32 cube = metres * metres * metres;
    for (const wem::PhysicsShape& shape : body.shapes) {
        sb::FixtureDef fd;
        fd.shape = AddShape(shapes, shape, scale * metres);
        if (fd.shape < 0)
            continue;
        fd.density = shape.material.density / cube;
        fd.friction = shape.material.friction;
        fd.restitution = shape.material.restitution;
        // As StarCraft II's round shapes: what stops a capsule rolling on.
        const bool round = shape.kind == wem::PhysicsShapeKind::Sphere || shape.kind == wem::PhysicsShapeKind::Capsule;
        fd.rollingResistance = round ? 0.05f : 0.0f;
        out.push_back(fd);
    }
    return out;
}

/// @p joint between two built bodies, its frames' anchors scaled as their
/// nodes are (@p scaleA, @p scaleB, metres included). A torque is the
/// document's times @p metres squared, the masses being kept. A StarCraft II
/// gravity-hold friction is the host's estimate (WEM_PHYSICS_DESIGN.md §3.9)
/// and comes over frictionless.
sb::JointDef JointOf(const wem::PhysicsJoint& joint, sb::BodyId a, sb::BodyId b, const Vector3f& scaleA,
                     const Vector3f& scaleB, f32 metres) {
    sb::JointDef def;
    def.bodyA = a;
    def.bodyB = b;
    def.collideConnected = joint.collideConnected;
    const Vector3f originA = Origin(joint.frameA), originB = Origin(joint.frameB);
    def.localAnchorA = sb::Vec4{originA.x * scaleA.x, originA.y * scaleA.y, originA.z * scaleA.z, 0.0f};
    def.localAnchorB = sb::Vec4{originB.x * scaleB.x, originB.y * scaleB.y, originB.z * scaleB.z, 0.0f};
    def.localFrameA = ToVec4(RotationOf(joint.frameA));
    def.localFrameB = ToVec4(RotationOf(joint.frameB));
    def.lower = joint.lower;
    def.upper = joint.upper;
    def.enableLimit = joint.limitEnabled;
    const f32 lever = metres * metres;
    const f32 friction = joint.friction == wem::JointFriction::Torque ? joint.frictionAmount * lever : 0.0f;
    // A motor as World of Warcraft hands it over, a friction as a speed-zero
    // drive under its torque.
    const auto motor = [&](const wem::JointSpring& spring, f32 unit) {
        switch (joint.motor) {
        case wem::JointMotorMode::Position:
            def.motorMode = sb::MotorMode::Spring;
            def.motorHertz = spring.hz;
            def.motorDampingRatio = spring.damping;
            def.maxMotorTorque = joint.maxMotorForce * unit;
            break;
        case wem::JointMotorMode::Velocity:
            def.motorMode = sb::MotorMode::Velocity;
            def.maxMotorTorque = joint.maxMotorForce * unit;
            def.motorSpeed = joint.motorSpeed;
            break;
        default:
            if (friction > 0.0f) {
                def.motorMode = sb::MotorMode::Velocity;
                def.maxMotorTorque = friction;
            }
            break;
        }
    };
    switch (joint.kind) {
    case wem::JointKind::Spherical:
        def.kind = sb::JointKind::Spherical;
        def.frictionTorque = friction;
        break;
    case wem::JointKind::Revolute:
        def.kind = sb::JointKind::Revolute;
        motor(joint.angularSpring, lever);
        break;
    case wem::JointKind::ConeTwist:
        def.kind = sb::JointKind::Shoulder;
        def.coneAngle = joint.cone;
        motor(joint.angularSpring, lever);
        break;
    case wem::JointKind::Weld:
        def.kind = sb::JointKind::Weld;
        def.angularHertz = joint.angularSpring.hz;
        def.angularDampingRatio = joint.angularSpring.damping;
        def.linearHertz = joint.linearSpring.hz;
        def.linearDampingRatio = joint.linearSpring.damping;
        break;
    case wem::JointKind::Prismatic:
        def.kind = sb::JointKind::Prismatic;
        def.lower = joint.lower * metres;
        def.upper = joint.upper * metres;
        motor(joint.linearSpring, metres);
        def.motorSpeed *= metres;
        break;
    default:
        def.kind = sb::JointKind::Distance;
        def.minLength = def.maxLength = joint.restLength * metres;
        def.hertz = joint.linearSpring.hz;
        def.dampingRatio = joint.linearSpring.damping;
        break;
    }
    return def;
}

/// @p body taken to @p target over @p span seconds by its velocity, so what
/// hangs from it or lies on it feels the move.
void Drive(sb::Scene& scene, sb::BodyId body, const sb::Transform& target, f32 span) {
    const sb::Transform& at = scene.Get(body).transform;
    const sb::Vec4 linear = (target.position - at.position) * (1.0f / span);
    Quaternion turn = Product(Quaternion{target.rotation.x, target.rotation.y, target.rotation.z, target.rotation.w},
                              Conjugate(Quaternion{at.rotation.x, at.rotation.y, at.rotation.z, at.rotation.w}));
    if (turn.w < 0.0f)
        turn = Quaternion{-turn.x, -turn.y, -turn.z, -turn.w};
    const Vector3f axis{turn.x, turn.y, turn.z};
    const f32 half = std::atan2(axis.length(), turn.w);
    const Vector3f spin =
        axis.length() > 1e-8f ? axis * (2.0f * half / (axis.length() * span)) : Vector3f{0.0f, 0.0f, 0.0f};
    scene.SetLinearVelocity(body, linear);
    scene.SetAngularVelocity(body, ToVec4(spin));
    if (linear.x != 0.0f || linear.y != 0.0f || linear.z != 0.0f || spin.length() > 0.0f)
        scene.Wake(body);
}

} // namespace

namespace {

/// @p payload at @p frame (model space) in the scene's units: a cone's height
/// is a cosine, and stays one.
renderer::physics::ForceField FieldOf(const wem::ForceFieldPayload& payload, const Matrix44f& frame, f32 metres,
                                      bool world) {
    renderer::physics::ForceField field;
    field.kind = static_cast<renderer::physics::FieldKind>(payload.kind);
    field.volume = static_cast<renderer::physics::FieldVolume>(payload.volume);
    field.falloff = payload.falloff;
    field.heightGradient = payload.heightGradient;
    field.unbounded = payload.unbounded;
    field.affectsBodies = payload.affectsBodies;
    field.channels = payload.channels;
    field.strength = payload.strength * metres;
    field.width = payload.width * metres;
    field.height = payload.volume == wem::ForceVolume::Cone ? payload.height : payload.height * metres;
    field.length = payload.length * metres;
    field.frame = frame;
    for (int c = 0; c < 3; ++c)
        field.frame.data[3][c] *= metres;
    field.world = world;
    return field;
}

} // namespace

/// One stage's bodies.
struct StagePhysics::Rig {
    /// Downward by the stage's gravity, in document units per second squared.
    Rig(f32 fall, f32 scale) : gravity(fall), metres(scale), scene{shapes, sb::Vec4{0.0f, 0.0f, -fall * scale, 0.0f}} {}

    f32 gravity = 0.0f;
    f32 metres = 1.0f; ///< Per document unit.
    sb::ShapeStore shapes;
    sb::Scene scene;
    sb::BodyId anchor = -1;
    std::vector<sb::BodyId> bodies; ///< One per driven node, or per rig body.
    /// Each driven node's row lengths, so a written frame keeps its scale.
    std::vector<Vector3f> scales;
    std::vector<u32> driven;

    /// A rig stage's: the rig, the node under each body, and whether the body
    /// follows the animation instead: exempt from the rig, or outside it with
    /// a rig body jointed to it.
    u32 rig = 0;
    std::vector<u32> nodes;
    std::vector<u8> follows;
    /// How the model composes, parents first: the write-back's order.
    wem::Animator::Composition composition;

    /// Per body, whether the solver moves it; what the settle ramp reads.
    std::vector<u8> dynamic;
    /// Per body, the force channels it shares a field's by; and this call's
    /// fields, in the scene's units.
    std::vector<u32> channels;
    std::vector<renderer::physics::ForceField> fields;
    renderer::physics::SettleRamp settle;
    f32 accumulator = 0.0f;

    // Switched each call (the Test, the bake): EDIT_MODE_PHYSICS_BAKE_DESIGN.md §6.
    bool switched = false;
    /// Per body, its index among the model's bodies, whether the rig switches
    /// it (a body outside it that one inside hangs from always follows), and
    /// whether it never simulates: Static, or nothing to collide with.
    std::vector<u32> index;
    std::vector<u8> member;
    std::vector<u8> fixed;
    /// Per body, handed back to its animation (§4.4): where it left the
    /// simulation, and its Blend.
    std::vector<u8> returning;
    std::vector<sb::Transform> leftAt;
    std::vector<f32> blend;
    /// Pairs whose overlap was decided when both first moved.
    std::set<std::pair<std::size_t, std::size_t>> tested;
    /// The document's joints as built: each one's two bodies.
    struct Built {
        sb::JointId id = -1;
        std::size_t a = 0;
        std::size_t b = 0;
    };
    std::vector<Built> joints;
    /// Carried by travel, document units; and the floor, whichever it is.
    Vector3f travel{0, 0, 0};
    wem::BakeFloor floor = wem::BakeFloor::Grid;
    f32 floorHeight = 0.0f;
    sb::BodyId floorBody = -1;
    /// T and R written back, and the scale left as the animation has it.
    bool keepScale = false;
    /// A fracture's rig: its pieces touch, so a pair is kept apart only where
    /// their cores overlap (EDIT_MODE_FRACTURE_DESIGN.md §9.4).
    bool cores = false;
    /// Per body, whether a shape of it is a sphere or a capsule: a part of a
    /// ragdoll cut with a fracture (EDIT_MODE_FRACTURE_NEXT_DESIGN.md §12.5),
    /// whose core is a point or a line.
    std::vector<u8> round;
};

#else

/// Without Snowball there is nothing to step: a ragdoll previews as the
/// animation, and an export reports it as not baked.
struct StagePhysics::Rig {};

#endif

namespace {

/// A frame at @p origin whose +Z runs along @p along.
Matrix44f FrameAlong(const Vector3f& origin, const Vector3f& along) {
    const f32 length = along.length();
    const Vector3f z = length > 1e-6f ? along * (1.0f / length) : Vector3f{0, 0, 1};
    const Vector3f helper = std::abs(z.z) < 0.9f ? Vector3f{0, 0, 1} : Vector3f{1, 0, 0};
    const Vector3f x = cross(helper, z).normalized();
    const Vector3f y = cross(z, x);
    Matrix44f frame = Matrix44f::identity();
    const Vector3f rows[4] = {x, y, z, origin};
    for (int r = 0; r < 4; ++r) {
        frame.data[r][0] = rows[r].x;
        frame.data[r][1] = rows[r].y;
        frame.data[r][2] = rows[r].z;
    }
    return frame;
}

constexpr f32 kHalfTurn = 3.14159265358979323846f;

} // namespace

WorldForce WindForce(f32 strength, f32 headingDegrees, f32 riseDegrees, f32 gusts, f32 gustSpeed, f32 time,
                     u32 channels, const Vector3f& lower, const Vector3f& upper) {
    // Gusts: a few slow waves, never the same twice in a run, and the heading
    // swaying with them.
    const f32 f = 2.0f * kHalfTurn * std::max(gustSpeed, 0.0f) * time;
    const f32 gust = gusts * (0.55f * std::sin(f) + 0.3f * std::sin(f * 2.17f + 1.3f) + 0.15f * std::sin(f * 4.03f + 2.1f));
    const f32 heading = (headingDegrees + gusts * 15.0f * std::sin(f * 0.71f + 0.4f)) * kHalfTurn / 180.0f;
    const f32 rise = riseDegrees * kHalfTurn / 180.0f;
    const Vector3f along{std::cos(rise) * std::cos(heading), std::cos(rise) * std::sin(heading), std::sin(rise)};
    WorldForce wind;
    wind.field.kind = wem::ForceKind::Directional;
    wind.field.volume = wem::ForceVolume::Sphere;
    wind.field.strength = strength * std::max(1.0f + gust, 0.0f);
    wind.field.unbounded = true;
    // Everywhere: past any body's reach.
    wind.field.width = 1.0e6f;
    wind.field.height = 1.0f;
    wind.field.length = 1.0f;
    wind.field.channels = channels;
    // Drawn upwind of the model, blowing at it: through it, the mesh would
    // hide it.
    const Vector3f size = upper - lower;
    wind.frame = FrameAlong((lower + upper) * 0.5f - along * (size.length() * 0.6f), along);
    return wind;
}

WorldForce BlastForce(f32 strength, f32 radius, const Vector3f& centre, u32 channels) {
    WorldForce blast;
    blast.field.kind = wem::ForceKind::Radial;
    blast.field.volume = wem::ForceVolume::Sphere;
    blast.field.falloff = true;
    blast.field.strength = strength;
    blast.field.width = std::max(radius, 1e-3f);
    blast.field.height = 1.0f;
    blast.field.length = 1.0f;
    blast.field.channels = channels;
    blast.frame = Matrix44f::identity();
    blast.frame.data[3][0] = centre.x;
    blast.frame.data[3][1] = centre.y;
    blast.frame.data[3][2] = centre.z;
    return blast;
}

std::vector<WorldForce> BakeWorldForces(const wem::BakeStep& step, f32 oneG, std::span<const Matrix44f> frames) {
    std::vector<WorldForce> out;
    const Vector3f size = step.upper - step.lower;
    const f32 height = std::max({size.z, size.x * 0.5f, size.y * 0.5f, 1e-3f});
    const Vector3f middle = (step.lower + step.upper) * 0.5f;
    const f32 t = step.time;
    for (const wem::BakeWorldForce& force : step.world) {
        const bool wind = force.kind == wem::BakeWorldForce::Kind::Wind;
        // A World channel by kind where none is given: Wind, or Explosion.
        const u32 channels = force.channels != 0 ? force.channels : (wind ? 1u << 16 : 1u << 17);
        WorldForce made;
        if (wind) {
            if (t < force.start || t > force.end || force.end <= force.start)
                continue;
            f32 ramp = 1.0f;
            if (force.rampIn > 0.0f)
                ramp = std::min(ramp, (t - force.start) / force.rampIn);
            if (force.rampOut > 0.0f)
                ramp = std::min(ramp, (force.end - t) / force.rampOut);
            if (ramp <= 0.0f)
                continue;
            made = WindForce(oneG * force.strength * std::min(ramp, 1.0f), force.heading, force.rise, force.gusts,
                             force.gustSpeed, t - force.start, channels, step.lower, step.upper);
        } else {
            if (t < force.start || t >= force.start + kBlastSeconds)
                continue;
            Vector3f centre{middle.x, middle.y, step.lower.z + force.height * height};
            if (force.centreNode < frames.size())
                centre = Vector3f{frames[force.centreNode].data[3][0], frames[force.centreNode].data[3][1],
                                  frames[force.centreNode].data[3][2]};
            made = BlastForce(oneG * force.strength, force.radius * height, centre, channels);
        }
        made.frame.data[3][0] += step.travel.x;
        made.frame.data[3][1] += step.travel.y;
        made.frame.data[3][2] += step.travel.z;
        out.push_back(made);
    }
    return out;
}

ClothWorld BakeClothWorld(const wem::BakeStep& step, f32 oneG, std::span<const Matrix44f> frames,
                          std::optional<f32> grid) {
    ClothWorld world;
    if (step.floor == wem::BakeFloor::FollowsRoot)
        world.floor = step.floorHeight + step.travel.z;
    else if (step.floor == wem::BakeFloor::Grid)
        world.floor = grid;
    const Vector3f size = step.upper - step.lower;
    const f32 height = std::max({size.z, size.x * 0.5f, size.y * 0.5f, 1e-3f});
    const Vector3f middle = (step.lower + step.upper) * 0.5f;
    const f32 t = step.time;
    for (const wem::BakeWorldForce& force : step.world) {
        if (force.kind == wem::BakeWorldForce::Kind::Wind) {
            if (t < force.start || t > force.end || force.end <= force.start)
                continue;
            f32 ramp = 1.0f;
            if (force.rampIn > 0.0f)
                ramp = std::min(ramp, (t - force.start) / force.rampIn);
            if (force.rampOut > 0.0f)
                ramp = std::min(ramp, (force.end - t) / force.rampOut);
            if (ramp > 0.0f)
                world.wind = world.wind + ClothWindAt(force.strength * std::min(ramp, 1.0f), force.heading, force.rise,
                                                      force.gusts, force.gustSpeed, t - force.start, oneG);
            continue;
        }
        // A blast kicks once, on the step it goes off in.
        if (t < force.start || t >= force.start + step.dt)
            continue;
        Vector3f centre{middle.x, middle.y, step.lower.z + force.height * height};
        if (force.centreNode < frames.size())
            centre = Vector3f{frames[force.centreNode].data[3][0], frames[force.centreNode].data[3][1],
                              frames[force.centreNode].data[3][2]};
        world.blasts.push_back({centre + step.travel, std::max(force.radius, 0.01f) * height,
                                oneG * force.strength * kBlastSeconds});
    }
    return world;
}

StagePhysics::StagePhysics() : floor_(renderer::physics::kGroundZ) {}
StagePhysics::~StagePhysics() = default;

wem::StageHooks StagePhysics::Hooks() {
    wem::StageHooks hooks;
    hooks.step = [this](const wem::Document& document, u32 model, const wem::PoseStage& stage, wem::Pose& pose,
                        f32 dt) { return Step(document, model, stage, pose, dt); };
    hooks.reset = [this](u32 model, const wem::PoseStage& stage) { Reset(model, stage); };
    // A Cloth stage is not built here, so a bake reports it instead of keying
    // its nodes where the animation left them.
#if defined(WDX_HAS_SNOWBALL)
    hooks.steps = [](wem::StageKind kind) { return kind == wem::StageKind::Ragdoll; };
#else
    hooks.steps = [](wem::StageKind) { return false; };
#endif
    return hooks;
}

wem::BakeHooks StagePhysics::BakeHooks() {
    wem::BakeHooks hooks;
    hooks.reset = [this](const wem::Document&, u32 model, std::span<const u8> movable) { BakeReset(model, movable); };
    hooks.step = [this](const wem::Document& document, u32 model, const wem::BakeStep& step, wem::Pose& pose) {
        BakeStep(document, model, step, pose);
    };
    hooks.cloth = [this](const wem::Document& document, u32 model, const wem::BakeStep& step, const wem::Pose& pose,
                         wem::BakeClothStep& out) { BakeCloth(document, model, step, pose, out); };
    return hooks;
}

wem::BakeHooks StagePhysics::OwnBakeHooks() {
    const std::shared_ptr<StagePhysics> host = std::make_shared<StagePhysics>();
    wem::BakeHooks hooks;
    hooks.reset = [host](const wem::Document&, u32 model, std::span<const u8> movable) { host->BakeReset(model, movable); };
    hooks.step = [host](const wem::Document& document, u32 model, const wem::BakeStep& step, wem::Pose& pose) {
        host->BakeStep(document, model, step, pose);
    };
    hooks.cloth = [host](const wem::Document& document, u32 model, const wem::BakeStep& step, const wem::Pose& pose,
                         wem::BakeClothStep& out) { host->BakeCloth(document, model, step, pose, out); };
    return hooks;
}

void StagePhysics::BakeCloth(const wem::Document& document, u32 model, const wem::BakeStep& step,
                             const wem::Pose& pose, wem::BakeClothStep& out) {
    if (model >= document.models.size() || document.models[model].physics.cloths.empty())
        return;
    std::unique_ptr<ClothHost>& host = bakeCloths_[model];
    if (!host) {
        host = std::make_unique<ClothHost>();
        host->Build(document, model);
    }
    if (host->Empty())
        return;
    // Carried with the travel, as the bodies are: the air it runs through
    // reaches it, and the floor stays where the run laid it.
    std::vector<Matrix44f> frames = pose.frame;
    for (Matrix44f& frame : frames) {
        frame.data[3][0] += step.travel.x;
        frame.data[3][1] += step.travel.y;
        frame.data[3][2] += step.travel.z;
    }
    const f32 oneG = wem::DefaultGravity(wem::GameOf(document.defaultProfile));
    host->Step(frames, step.dt, BakeClothWorld(step, oneG, pose.frame, floor_));
    for (const ClothState& state : host->States()) {
        out.cloths.push_back(state.cloth);
        out.particles.push_back(static_cast<u32>(state.frames.size()));
        out.vertices.insert(out.vertices.end(), state.vertex.begin(), state.vertex.end());
        for (const Matrix44f& frame : state.frames) {
            wem::ClothParticleFrame particle;
            particle.position = Vector3f{frame.data[3][0], frame.data[3][1], frame.data[3][2]} - step.travel;
            particle.rotation = wem::FromMatrix(frame).rotation;
            out.frames.push_back(particle);
        }
    }
}

void StagePhysics::Reset(u32 model, const wem::PoseStage& stage) {
    rigs_.erase({model, stage.id});
}

void StagePhysics::BakeReset(u32 model, std::span<const u8> movable) {
    std::erase_if(bake_, [model](const auto& entry) { return entry.first.first == model; });
    bakeCloths_.erase(model);
    movable_[model].assign(movable.begin(), movable.end());
}

void StagePhysics::Clear() {
    rigs_.clear();
    bake_.clear();
    bakeCloths_.clear();
}

bool StagePhysics::Available() {
#if defined(WDX_HAS_SNOWBALL)
    return true;
#else
    return false;
#endif
}

#if !defined(WDX_HAS_SNOWBALL)
bool StagePhysics::Step(const wem::Document&, u32, const wem::PoseStage&, wem::Pose&, f32) {
    return false;
}

bool StagePhysics::StepPreview(const wem::Document&, u32, u32, const wem::PhysicsRig&, f32, wem::Pose&, f32,
                               std::span<const wem::BodySwitch>) {
    return false;
}

void StagePhysics::BakeStep(const wem::Document&, u32, const wem::BakeStep&, wem::Pose&) {}

void StagePhysics::Switch(Rig&, const Run&, const wem::Pose&) const {}

void StagePhysics::LayFloor(Rig&) const {}

void StagePhysics::Pull(Rig&, const std::vector<u32>&) const {}
void StagePhysics::Strike(Rig&, const std::vector<u32>&) const {}
void StagePhysics::GatherFields(const wem::Document&, u32, const wem::Pose&, Rig&) const {}

void StagePhysics::Advance(Rig&, const std::vector<u32>&, const wem::Pose&, f32, bool, f32) const {}

void StagePhysics::WriteBack(const wem::Document&, u32, const Rig&, wem::Pose&, f32) const {}

bool StagePhysics::StepRig(const wem::Document&, u32, const wem::PhysicsRig&, std::unique_ptr<Rig>&, f32,
                           wem::Pose&, f32, f32, const Run&) {
    return false;
}
#else

namespace {

/// The steady speeds a body going dynamic keeps from its drive, as StarCraft
/// II caps them (`Sc2PhysicsStage::EnterDynamic`), in metres and radians a
/// second.
constexpr f32 kEnterLinear = 8.0f;
constexpr f32 kEnterAngular = 4.0f;
/// How fast a body handed back to its animation may be carried there (§4.4):
/// what hangs from it feels a body rising, not a teleport.
constexpr f32 kReturnLinear = 8.0f;
constexpr f32 kReturnAngular = 12.0f;

sb::Vec4 Capped(const sb::Vec4& v, f32 cap) {
    const f32 length = std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z);
    return length > cap ? v * (cap / length) : v;
}

/// @p frame carried by @p travel: the run's world, where the rig walks.
Matrix44f Carried(const Matrix44f& frame, const Vector3f& travel) {
    if (travel.x == 0.0f && travel.y == 0.0f && travel.z == 0.0f)
        return frame;
    Matrix44f out = frame;
    out.data[3][0] += travel.x;
    out.data[3][1] += travel.y;
    out.data[3][2] += travel.z;
    return out;
}

/// The way from @p from to @p to at @p u: the position straight, the turn
/// the short way.
sb::Transform Eased(const sb::Transform& from, const sb::Transform& to, f32 u) {
    const Quaternion a{from.rotation.x, from.rotation.y, from.rotation.z, from.rotation.w};
    const Quaternion b{to.rotation.x, to.rotation.y, to.rotation.z, to.rotation.w};
    return sb::Transform{ToVec4(Quaternion::slerp(a, b, u).normalized()),
                         from.position + (to.position - from.position) * u};
}

/// Bodies @p i and @p j of @p rig kept apart where they overlap now. A
/// fracture's two hulls only where their cores do; a pair with a round shape
/// as a ragdoll's is, wherever the shapes themselves do.
template <class Rig>
void KeepApart(Rig& rig, std::size_t i, std::size_t j) {
    if (rig.cores && rig.round[i] == 0 && rig.round[j] == 0)
        renderer::physics::ExcludeIfCoresOverlap(rig.scene, rig.shapes, rig.bodies[i], rig.bodies[j]);
    else
        renderer::physics::ExcludeIfOverlapping(rig.scene, rig.shapes, rig.bodies[i], rig.bodies[j]);
}

} // namespace

bool StagePhysics::Step(const wem::Document& document, u32 model, const wem::PoseStage& stage, wem::Pose& pose,
                        f32 dt) {
    if (stage.kind != wem::StageKind::Ragdoll || model >= document.models.size())
        return false;
    if (stage.rig != 0) {
        const wem::PhysicsRig* rig = document.models[model].physics.rig(stage.rig);
        return rig != nullptr && StepRig(document, model, *rig, rigs_[{model, stage.id}], stage.gravity, pose, dt,
                                         wem::StageWeight(document.models[model], stage, pose), Run{});
    }
    if (stage.driven.empty())
        return false;
    const wem::NodeTree& tree = document.models[model].nodes;
    for (const u32 node : stage.driven)
        if (node >= tree.size() || node >= pose.frame.size())
            return false;

    std::unique_ptr<Rig>& slot = rigs_[{model, stage.id}];
    if (!slot || slot->driven != stage.driven || slot->gravity != stage.gravity) {
        // Made where the pose stands now, at rest.
        const f32 metres = MetresPerUnit(document);
        slot = std::make_unique<Rig>(stage.gravity, metres);
        Rig& rig = *slot;
        rig.driven = stage.driven;
        const u32 first = stage.driven.front();
        const u32 parent = tree.nodes[first].parent;
        const Matrix44f hold = parent < tree.size() ? pose.frame[parent] : Matrix44f::identity();
        sb::BodyDef fixed;
        fixed.type = sb::BodyType::Kinematic;
        fixed.position = ToVec4(Origin(hold) * metres);
        rig.anchor = rig.scene.AddBody(fixed);
        rig.scene.SetTransform(rig.anchor, Placed(hold, metres));

        sb::BodyId previous = rig.anchor;
        Vector3f previousAt = Origin(hold);
        Quaternion previousTurn = RotationOf(hold);
        for (std::size_t k = 0; k < stage.driven.size(); ++k) {
            const Matrix44f& frame = pose.frame[stage.driven[k]];
            const Vector3f at = Origin(frame);
            const Quaternion turn = RotationOf(frame);
            // A capsule to the next driven bone, or along the bone's own x
            // axis for the last one, a tenth of the chain's reach.
            Vector3f to = k + 1 < stage.driven.size() ? Origin(pose.frame[stage.driven[k + 1]]) : at;
            if ((to - at).length() < 1e-3f)
                to = at + wem::Rotate(turn, Vector3f{1, 0, 0}) * DocumentSize(document, 5.0f);
            const f32 length = (to - at).length();
            sb::BodyDef def;
            def.type = sb::BodyType::Dynamic;
            def.position = ToVec4(at * metres);
            def.linearDamping = std::clamp(stage.damping, 0.0f, 1.0f) * 2.0f;
            def.angularDamping = std::clamp(stage.damping, 0.0f, 1.0f) * 2.0f;
            def.allowSleep = true;
            const sb::BodyId body = rig.scene.AddBody(def);
            rig.scene.SetTransform(body, Placed(frame, metres));
            const Vector3f end = wem::Rotate(Conjugate(turn), to - at) * metres;
            const sb::ShapeId shape = rig.shapes.Add(
                sb::Capsule{sb::Vec4{0, 0, 0, 0}, ToVec4(end), std::max(length * 0.15f, DocumentSize(document, 0.1f)) * metres});
            rig.scene.AddFixture(body, shape, 1.0f, 0.5f, 0.0f);

            // Hung from the one before at this bone's pivot.
            sb::JointDef joint;
            joint.kind = sb::JointKind::Spherical;
            joint.bodyA = previous;
            joint.bodyB = body;
            joint.localAnchorA = ToVec4(wem::Rotate(Conjugate(previousTurn), at - previousAt) * metres);
            joint.localAnchorB = sb::Vec4{0, 0, 0, 0};
            rig.scene.AddJoint(joint);

            rig.bodies.push_back(body);
            rig.nodes.push_back(stage.driven[k]);
            rig.scales.push_back(RowLengths(frame));
            previous = body;
            previousAt = at;
            previousTurn = turn;
        }
        // The anchor last: it follows, the chain does not.
        rig.bodies.push_back(rig.anchor);
        rig.nodes.push_back(parent);
        rig.follows.assign(rig.bodies.size(), 0);
        rig.follows.back() = 1;
        rig.dynamic.assign(rig.bodies.size(), 1);
        rig.dynamic.back() = 0;
        rig.returning.assign(rig.bodies.size(), 0);
        std::vector<std::pair<std::size_t, std::size_t>> links;
        for (std::size_t k = 0; k + 1 < stage.driven.size(); ++k)
            links.emplace_back(k, k + 1);
        links.emplace_back(0, rig.bodies.size() - 1);
        rig.settle.Build(rig.bodies.size(), links);
        rig.composition = wem::Animator(document, model).composition();
        LayFloor(rig);
    }
    Rig& rig = *slot;

    // The anchor follows the animation, or stays where it was made when the
    // chain has no parent; the chain hangs from it.
    Advance(rig, rig.nodes, pose, dt, false);

    WriteBack(document, model, rig, pose, wem::StageWeight(document.models[model], stage, pose));
    return true;
}

bool StagePhysics::StepRig(const wem::Document& document, u32 model, const wem::PhysicsRig& rig,
                           std::unique_ptr<Rig>& slot, f32 gravity, wem::Pose& pose, f32 dt, f32 weight,
                           const Run& run) {
    const wem::Model& owner = document.models[model];
    const wem::NodeTree& tree = owner.nodes;
    const wem::PhysicsSet& physics = owner.physics;
    const bool switched = !run.switches.empty();
    const auto rides = [&](const wem::PhysicsBody* body) {
        return body != nullptr && body->node < tree.size() && body->node < pose.frame.size();
    };
    const auto indexOfBody = [&](const wem::PhysicsBody* body) {
        return static_cast<u32>(body - physics.bodies.data());
    };

    if (!slot || slot->rig != rig.id || slot->gravity != gravity || slot->switched != switched) {
        // The rig's bodies, then each body outside it that one inside hangs
        // from, which holds it up by following the animation.
        std::vector<const wem::PhysicsBody*> members;
        std::vector<u8> follows;
        const auto has = [&](u32 id) {
            return std::any_of(members.begin(), members.end(), [id](const wem::PhysicsBody* b) { return b->id == id; });
        };
        const std::vector<u8> moving = switched ? std::vector<u8>{} : BodyMoves(physics, tree);
        for (const u32 id : rig.bodies) {
            const wem::PhysicsBody* body = physics.body(id);
            if (rides(body) && !has(id)) {
                members.push_back(body);
                const u32 index = indexOfBody(body);
                // A body its ragdoll does not move follows its bone; switched,
                // one the step does not hand the simulation.
                const bool moves = switched ? index < run.switches.size() && run.switches[index].dynamic()
                                            : moving[index] != 0;
                follows.push_back(moves ? 0 : 1);
            }
        }
        const std::size_t own = members.size();
        for (const wem::PhysicsJoint& joint : physics.joints) {
            const bool a = has(joint.bodyA), b = has(joint.bodyB);
            const wem::PhysicsBody* other = a && !b ? physics.body(joint.bodyB) : b && !a ? physics.body(joint.bodyA) : nullptr;
            if (rides(other) && !has(other->id)) {
                members.push_back(other);
                follows.push_back(1);
            }
        }
        if (own == 0)
            return false;

        const f32 metres = MetresPerUnit(document);
        slot = std::make_unique<Rig>(gravity, metres);
        Rig& built = *slot;
        built.rig = rig.id;
        built.switched = switched;
        built.keepScale = switched;
        built.cores = rig.fracture.has_value();
        built.travel = run.travel;
        // Unswitched, a rig stands on what its game's runtime gives it: the
        // grid for StarCraft II's and Diablo III's, none for a `.phys` rig.
        built.floor = switched                                                     ? run.floor
                      : wem::GameOf(document.defaultProfile) == wem::Game::Wow ? wem::BakeFloor::Off
                                                                                   : wem::BakeFloor::Grid;
        built.floorHeight = run.floorHeight;
        built.follows = std::move(follows);
        std::vector<sb::BodyDef> defs;
        std::vector<std::vector<sb::FixtureDef>> fixtures;
        for (std::size_t k = 0; k < members.size(); ++k) {
            const wem::PhysicsBody& body = *members[k];
            const Matrix44f frame = Carried(pose.frame[body.node], built.travel);
            sb::BodyDef def;
            def.type = body.motion == wem::BodyMotion::Static ? sb::BodyType::Static
                       : built.follows[k] != 0                     ? sb::BodyType::Kinematic
                                                                   : sb::BodyType::Dynamic;
            if (def.type == sb::BodyType::Static)
                built.follows[k] = 0;
            def.position = ToVec4(Origin(frame) * metres);
            def.linearDamping = body.linearDamping;
            def.angularDamping = body.angularDamping;
            def.gravityScale = body.gravityScale;
            def.inertiaScale = body.inertiaScale;
            def.allowSleep = true;
            defs.push_back(def);
            const Vector3f scale = RowLengths(frame);
            fixtures.push_back(FixturesOf(built.shapes, body, scale, metres));
            // Nothing to collide with (a mesh alone): it follows its bone
            // rather than fall through the floor at the engine's unit mass.
            const bool shapeless = fixtures.back().empty();
            if (shapeless && def.type == sb::BodyType::Dynamic) {
                defs.back().type = sb::BodyType::Kinematic;
                built.follows[k] = 1;
            }
            built.nodes.push_back(body.node);
            built.scales.push_back(scale);
            built.channels.push_back(body.forceChannels);
            built.dynamic.push_back(defs.back().type == sb::BodyType::Dynamic ? 1 : 0);
            built.index.push_back(indexOfBody(&body));
            built.member.push_back(k < own ? 1 : 0);
            built.fixed.push_back(def.type == sb::BodyType::Static || shapeless ? 1 : 0);
            built.round.push_back(std::any_of(body.shapes.begin(), body.shapes.end(), [](const wem::PhysicsShape& s) {
                return s.kind == wem::PhysicsShapeKind::Sphere || s.kind == wem::PhysicsShapeKind::Capsule;
            }) ? 1 : 0);
        }
        built.returning.assign(members.size(), 0);
        built.leftAt.assign(members.size(), sb::Transform{});
        built.blend.assign(members.size(), 1.0f);
        const auto indexOf = [&](u32 id) {
            for (std::size_t k = 0; k < members.size(); ++k)
                if (members[k]->id == id)
                    return static_cast<i32>(k);
            return -1;
        };
        // The pairs the mass lift weighs: those both moving now; switched,
        // those that can both move in some clip, so every clip weighs the same
        // pairs (§6).
        const auto canMove = [&](std::size_t k) {
            if (!switched)
                return built.dynamic[k] != 0;
            return built.member[k] != 0 && built.fixed[k] == 0 &&
                   (run.movable.empty() || (built.index[k] < run.movable.size() && run.movable[built.index[k]] != 0));
        };
        std::vector<std::pair<std::size_t, std::size_t>> links, movingLinks;
        for (const wem::PhysicsJoint& joint : physics.joints) {
            const i32 a = indexOf(joint.bodyA), b = indexOf(joint.bodyB);
            if (a < 0 || b < 0)
                continue;
            const auto pair = std::make_pair(static_cast<std::size_t>(a), static_cast<std::size_t>(b));
            links.push_back(pair);
            if (canMove(pair.first) && canMove(pair.second))
                movingLinks.push_back(pair);
        }
        renderer::physics::LiftLightBodies(built.shapes, defs, fixtures, movingLinks);
        for (std::size_t k = 0; k < members.size(); ++k) {
            const sb::BodyId id = built.scene.AddBody(defs[k]);
            built.scene.SetTransform(id, Placed(Carried(pose.frame[members[k]->node], built.travel), metres));
            for (const sb::FixtureDef& fd : fixtures[k])
                built.scene.AddFixture(id, fd);
            built.bodies.push_back(id);
        }
        // Each joint's anchor on B restated where A's stands in the pose it
        // starts from: a bone the pose moved off its bind (a translation key,
        // a stretched neck) would be yanked back on the first step. The
        // limits stay the rest's.
        const auto quat = [](const sb::Vec4& q) { return Quaternion{q.x, q.y, q.z, q.w}; };
        const auto vec = [](const sb::Vec4& v) { return Vector3f{v.x, v.y, v.z}; };
        for (const wem::PhysicsJoint& joint : physics.joints) {
            const i32 a = indexOf(joint.bodyA), b = indexOf(joint.bodyB);
            if (a < 0 || b < 0)
                continue;
            const sb::BodyId bodyA = built.bodies[static_cast<std::size_t>(a)];
            const sb::BodyId bodyB = built.bodies[static_cast<std::size_t>(b)];
            sb::JointDef def = JointOf(joint, bodyA, bodyB, built.scales[static_cast<std::size_t>(a)] * metres,
                                       built.scales[static_cast<std::size_t>(b)] * metres, metres);
            // A World of Warcraft private world (PHYT 4) zeroes its joints'
            // motor strength and friction (`PHYS_FORMAT.md` §4.6).
            if (rig.wow && rig.wow->kind == wem::WowPhysicsKind::PrivateWorld) {
                def.maxMotorTorque = 0.0f;
                def.frictionTorque = 0.0f;
            }
            const sb::Transform& xa = built.scene.Get(bodyA).transform;
            const sb::Transform& xb = built.scene.Get(bodyB).transform;
            const Vector3f anchor = vec(xa.position) + wem::Rotate(quat(xa.rotation), vec(def.localAnchorA));
            def.localAnchorB = ToVec4(wem::Rotate(Conjugate(quat(xb.rotation)), anchor - vec(xb.position)));
            const sb::JointId made = built.scene.AddJoint(def);
            built.joints.push_back(Rig::Built{made, static_cast<std::size_t>(a), static_cast<std::size_t>(b)});
        }
        if (!switched) {
            if (built.cores && std::find(built.round.begin(), built.round.end(), u8{1}) != built.round.end()) {
                // Hulls and a ragdoll's parts together: pair by pair.
                for (std::size_t i = 0; i < built.bodies.size(); ++i)
                    for (std::size_t j = i + 1; j < built.bodies.size(); ++j)
                        if (built.dynamic[i] != 0 || built.dynamic[j] != 0)
                            KeepApart(built, i, j);
            } else if (built.cores) {
                renderer::physics::ExcludeCoreOverlaps(built.scene, built.shapes, built.bodies, built.dynamic);
            } else {
                renderer::physics::ExcludeSeedOverlaps(built.scene, built.shapes, built.bodies, built.dynamic);
            }
        } else {
            // Only a pair that moves together is kept apart where it overlaps:
            // a moving body and a following one keep colliding, so a cape that
            // starts inside the back is pushed out of it (§6).
            for (std::size_t i = 0; i < built.bodies.size(); ++i)
                for (std::size_t j = i + 1; j < built.bodies.size(); ++j)
                    if (built.dynamic[i] != 0 && built.dynamic[j] != 0) {
                        built.tested.insert({i, j});
                        KeepApart(built, i, j);
                    }
        }
        built.settle.Build(built.bodies.size(), links);
        built.composition = wem::Animator(document, model).composition();
        LayFloor(built);
    }
    Rig& built = *slot;
    if (switched) {
        built.travel = run.travel;
        built.floorHeight = run.floorHeight;
        // Each clip of a chain stands on its own floor (§4.8): the one before
        // is put out of reach, the clip's laid, and what slept on it woken.
        if (run.floor != built.floor) {
            if (built.floorBody >= 0)
                built.scene.SetTransform(built.floorBody,
                                         sb::Transform{sb::Vec4{0, 0, 0, 1}, sb::Vec4{0, 0, -1.0e6f, 0}});
            built.floorBody = -1;
            built.floor = run.floor;
            LayFloor(built);
            for (std::size_t k = 0; k < built.bodies.size(); ++k)
                if (built.dynamic[k] != 0)
                    built.scene.Wake(built.bodies[k]);
        }
        Switch(built, run, pose);
    }
    GatherFields(document, model, pose, built);
    // A fracture's pieces in their own time once one has let go; StarCraft II
    // runs its own physics, at the clip's.
    f32 scale = 1.0f;
    if (rig.fracture && rig.fracture->timeScale > 0.0f && !wem::Profile(document.defaultProfile).physics.switches &&
        std::find(built.dynamic.begin(), built.dynamic.end(), u8{1}) != built.dynamic.end())
        scale = std::min(rig.fracture->timeScale, 4.0f);
    Advance(built, built.nodes, pose, dt, run.exact, scale);

    WriteBack(document, model, built, pose, weight);
    return true;
}

void StagePhysics::Switch(Rig& rig, const Run& run, const wem::Pose& pose) const {
    const std::vector<u8> before = rig.dynamic;
    const std::vector<u8> wasReturning = rig.returning;
    std::vector<std::size_t> woken;
    for (std::size_t k = 0; k < rig.bodies.size(); ++k) {
        if (rig.member[k] == 0 || rig.fixed[k] != 0 || rig.index[k] >= run.switches.size())
            continue;
        const wem::BodySwitch& now = run.switches[rig.index[k]];
        const sb::BodyId body = rig.bodies[k];
        if (now.dynamic() && rig.dynamic[k] == 0) {
            // Placed at the bone the animation just posed, not where its
            // drive had pushed it, and keeping that drive's speed, capped: a
            // limb already moving is thrown, as StarCraft II throws it.
            rig.scene.SetBodyType(body, sb::BodyType::Dynamic);
            rig.scene.Wake(body);
            if (rig.nodes[k] < pose.frame.size())
                rig.scene.SetTransform(body, Placed(Carried(pose.frame[rig.nodes[k]], rig.travel), rig.metres));
            rig.scene.SetLinearVelocity(body, Capped(rig.scene.Get(body).linearVelocity, kEnterLinear));
            rig.scene.SetAngularVelocity(body, Capped(rig.scene.Get(body).angularVelocity, kEnterAngular));
            rig.dynamic[k] = 1;
            rig.returning[k] = 0;
            woken.push_back(k);
        } else if (!now.dynamic() && rig.dynamic[k] != 0) {
            rig.scene.SetBodyType(body, sb::BodyType::Kinematic);
            rig.scene.Wake(body);
            rig.dynamic[k] = 0;
        }
        // Handed back: carried from where it left the simulation.
        if (now.returning() && rig.returning[k] == 0) {
            rig.returning[k] = 1;
            rig.leftAt[k] = rig.scene.Get(body).transform;
        } else if (!now.returning()) {
            rig.returning[k] = 0;
        }
        rig.blend[k] = now.blend;
        rig.follows[k] = rig.dynamic[k] == 0 && rig.returning[k] == 0 ? 1 : 0;
    }
    if (woken.empty())
        return;
    // A pair that first moves together is kept apart where it overlaps now.
    for (const std::size_t k : woken)
        for (std::size_t j = 0; j < rig.bodies.size(); ++j) {
            if (j == k || rig.dynamic[j] == 0)
                continue;
            if (!rig.tested.insert({std::min(j, k), std::max(j, k)}).second)
                continue;
            KeepApart(rig, std::min(j, k), std::max(j, k));
        }
    // A joint whose bodies both followed until now holds them where the drop
    // finds them, as the build holds them at the first pose: the animation's
    // travel since would otherwise yank them together. Each end as this
    // step's pose has it: a woken body was just placed there, and one still
    // following is driven there, from where the last step left it. An end
    // being handed back still moves, and keeps the frames.
    const auto quat = [](const sb::Vec4& q) { return Quaternion{q.x, q.y, q.z, q.w}; };
    const auto vec = [](const sb::Vec4& v) { return Vector3f{v.x, v.y, v.z}; };
    const auto posed = [&](std::size_t k) {
        return rig.nodes[k] < pose.frame.size() ? Placed(Carried(pose.frame[rig.nodes[k]], rig.travel), rig.metres)
                                                : rig.scene.Get(rig.bodies[k]).transform;
    };
    for (const Rig::Built& joint : rig.joints) {
        if (joint.id < 0 || before[joint.a] != 0 || before[joint.b] != 0 || wasReturning[joint.a] != 0 ||
            wasReturning[joint.b] != 0 || (rig.dynamic[joint.a] == 0 && rig.dynamic[joint.b] == 0))
            continue;
        const sb::JointDef& def = rig.scene.GetJoint(joint.id).def;
        const sb::Transform xa = posed(joint.a);
        const sb::Transform xb = posed(joint.b);
        const Vector3f anchor = vec(xa.position) + wem::Rotate(quat(xa.rotation), vec(def.localAnchorA));
        const sb::Vec4 anchorB = ToVec4(wem::Rotate(Conjugate(quat(xb.rotation)), anchor - vec(xb.position)));
        rig.scene.SetJointFrames(joint.id, def.localAnchorA, anchorB, def.localFrameA, def.localFrameB);
    }
}

void StagePhysics::WriteBack(const wem::Document& document, u32 model, const Rig& rig, wem::Pose& pose,
                             f32 weight) const {
    const wem::NodeTree& tree = document.models[model].nodes;
    const wem::Animator animator(document, model);
    std::vector<i32> bodyOf(tree.size(), -1);
    for (std::size_t k = 0; k < rig.bodies.size() && k < rig.nodes.size(); ++k)
        if ((rig.dynamic[k] != 0 || rig.returning[k] != 0) && rig.nodes[k] < tree.size())
            bodyOf[rig.nodes[k]] = static_cast<i32>(k);
    // A node between two bodies -- a twist bone, a folded spine -- is carried
    // by the one above, so it is composed again before the one below takes
    // its local against it; else the lower limb lands where the upper was.
    std::vector<u8> moved(tree.size(), 0);
    const f32 back = 1.0f / rig.metres;
    for (const u32 node : rig.composition.order) {
        if (node >= pose.frame.size() || node >= pose.local.size())
            continue;
        const u32 parent = rig.composition.parent[node];
        const bool carried = parent < tree.size() && moved[parent] != 0;
        const i32 k = bodyOf[node];
        if (k < 0) {
            // A force field rides its bone's animation, not the bodies it
            // pushes: the next rig reads it where the animation has it.
            if (carried && tree.nodes[node].kind != wem::NodeKind::ForceField) {
                animator.composeNode(pose, node, parent);
                moved[node] = 1;
            }
            continue;
        }
        const sb::Transform& xf = rig.scene.Get(rig.bodies[static_cast<std::size_t>(k)]).transform;
        const Quaternion turn = Quaternion{xf.rotation.x, xf.rotation.y, xf.rotation.z, xf.rotation.w}.normalized();
        const Vector3f at{xf.position.x * back - rig.travel.x, xf.position.y * back - rig.travel.y,
                          xf.position.z * back - rig.travel.z};
        const Matrix44f frame =
            wem::ToMatrix(wem::Transform{at, turn, rig.keepScale ? RowLengths(pose.frame[node])
                                                                 : rig.scales[static_cast<std::size_t>(k)]});
        const wem::Transform simulated = wem::StageLocalFor(tree, pose, node, frame);
        wem::Transform& local = pose.local[node];
        local.translation = local.translation + (simulated.translation - local.translation) * weight;
        if (!rig.keepScale)
            local.scale = local.scale + (simulated.scale - local.scale) * weight;
        local.rotation = Quaternion::slerp(local.rotation, simulated.rotation, weight);
        animator.composeNode(pose, node, parent);
        moved[node] = 1;
    }
}

bool StagePhysics::StepPreview(const wem::Document& document, u32 model, u32 key, const wem::PhysicsRig& rig,
                               f32 gravity, wem::Pose& pose, f32 dt, std::span<const wem::BodySwitch> switches) {
    if (model >= document.models.size())
        return false;
    Run run;
    run.switches = switches;
    return StepRig(document, model, rig, rigs_[{model, key}], gravity, pose, dt, 1.0f, run);
}

void StagePhysics::BakeStep(const wem::Document& document, u32 model, const wem::BakeStep& step, wem::Pose& pose) {
    if (model >= document.models.size() || step.switches.empty())
        return;
    const wem::Model& owner = document.models[model];
    const f32 gravity = wem::DefaultGravity(wem::GameOf(document.defaultProfile));
    world_ = BakeWorldForces(step, gravity, pose.frame);
    Run run;
    run.switches = step.switches;
    run.movable = movable_[model];
    run.exact = true;
    run.travel = step.travel;
    run.floor = step.floor;
    run.floorHeight = step.floorHeight;
    for (const wem::PhysicsRig& rig : owner.physics.rigs)
        if (rig.start != wem::RigStart::Never)
            StepRig(document, model, rig, bake_[{model, rig.id}], gravity, pose, step.dt, 1.0f, run);
    // The bodies no rig holds that some clip keys, as one more.
    wem::PhysicsRig loose;
    for (u32 b = 0; b < owner.physics.bodies.size(); ++b) {
        const u32 id = owner.physics.bodies[b].id;
        const bool held = std::any_of(owner.physics.rigs.begin(), owner.physics.rigs.end(), [&](const wem::PhysicsRig& r) {
            return std::find(r.bodies.begin(), r.bodies.end(), id) != r.bodies.end();
        });
        if (!held && b < run.movable.size() && run.movable[b] != 0)
            loose.bodies.push_back(id);
    }
    if (!loose.bodies.empty())
        StepRig(document, model, loose, bake_[{model, 0}], gravity, pose, step.dt, 1.0f, run);
}

void StagePhysics::Advance(Rig& rig, const std::vector<u32>& nodes, const wem::Pose& pose, f32 dt, bool exact,
                           f32 scale) const {
    if (dt <= 0.0f || !(scale > 0.0f))
        return;
    // Exact, in steps no longer than dt however fast the simulation runs.
    i32 steps = std::max(1, static_cast<i32>(std::ceil(scale - 1e-3f)));
    f32 span = dt * scale;
    f32 h = span / static_cast<f32>(steps);
    if (!exact) {
        rig.accumulator = std::min(rig.accumulator + dt * scale, kStep * static_cast<f32>(kMaxSteps));
        // A hair short of a whole step is one: a bake's 1/60 must not drift a step.
        steps = static_cast<i32>((rig.accumulator + kStep * 1e-3f) / kStep);
        if (steps <= 0)
            return;
        span = kStep * static_cast<f32>(steps);
        h = kStep;
    }
    // Once per call against the whole span, as StarCraft II drives its bones.
    for (std::size_t k = 0; k < rig.bodies.size() && k < nodes.size(); ++k) {
        if (nodes[k] >= pose.frame.size())
            continue;
        const sb::Transform bone = Placed(Carried(pose.frame[nodes[k]], rig.travel), rig.metres);
        if (rig.follows[k] != 0) {
            // At the clip's pace: one let go later keeps the animation's speed,
            // as one let go at the start does. Placed on its bone after the steps.
            Drive(rig.scene, rig.bodies[k], bone, span / scale);
        } else if (rig.returning[k] != 0) {
            // Carried from where it left toward its animation as the Blend
            // falls, no faster than a body rising.
            const sb::BodyId body = rig.bodies[k];
            Drive(rig.scene, body, Eased(rig.leftAt[k], bone, 1.0f - std::clamp(rig.blend[k], 0.0f, 1.0f)), span);
            rig.scene.SetLinearVelocity(body, Capped(rig.scene.Get(body).linearVelocity, kReturnLinear));
            rig.scene.SetAngularVelocity(body, Capped(rig.scene.Get(body).angularVelocity, kReturnAngular));
        }
    }
    // A floor under the root is carried with it, and wakes what lies on it.
    if (rig.floor == wem::BakeFloor::FollowsRoot && rig.floorBody >= 0) {
        const f32 top = (rig.floorHeight + rig.travel.z) * rig.metres;
        const sb::Transform to{sb::Vec4{0, 0, 0, 1},
                               sb::Vec4{rig.travel.x * rig.metres, rig.travel.y * rig.metres,
                                        top - renderer::physics::kGroundSlabThickness, 0.0f}};
        Drive(rig.scene, rig.floorBody, to, span);
        const sb::Body& floor = rig.scene.Get(rig.floorBody);
        if (floor.linearVelocity.x != 0.0f || floor.linearVelocity.y != 0.0f || floor.linearVelocity.z != 0.0f)
            for (std::size_t k = 0; k < rig.bodies.size(); ++k)
                if (rig.dynamic[k] != 0)
                    rig.scene.Wake(rig.bodies[k]);
    }
    for (i32 step = 0; step < steps; ++step) {
        // StarCraft II pushes once a frame, before its steps; at 60 Hz that is
        // once a step.
        renderer::physics::ApplyFields(rig.scene, rig.shapes, rig.bodies, rig.channels, rig.fields);
        Pull(rig, nodes);
        Strike(rig, nodes);
        rig.settle.Apply(rig.scene, rig.bodies, rig.dynamic, h);
        rig.scene.Step(h, kVelocityIterations, kPositionIterations);
    }
    if (!exact)
        rig.accumulator = std::max(rig.accumulator - span, 0.0f);
    // Where the animation has them, whatever the integration made of it.
    for (std::size_t k = 0; k < rig.bodies.size() && k < nodes.size(); ++k)
        if (rig.follows[k] != 0 && nodes[k] < pose.frame.size())
            rig.scene.SetTransform(rig.bodies[k], Placed(Carried(pose.frame[nodes[k]], rig.travel), rig.metres));
}

void StagePhysics::LayFloor(Rig& rig) const {
    using namespace renderer::physics;
    if (rig.floor == wem::BakeFloor::Off)
        return;
    const auto slab = [&] {
        sb::FixtureDef fd;
        fd.shape = rig.shapes.Add(sb::MakeBox(sb::Vec4{kGroundSlabHalfExtent, kGroundSlabHalfExtent, kGroundSlabThickness, 0.0f}));
        fd.density = 0.0f;
        fd.friction = 0.8f;
        fd.rollingResistance = 0.05f;
        return fd;
    };
    if (rig.floor == wem::BakeFloor::FollowsRoot) {
        // A kinematic slab the step carries with the root (§4.8): a corpse
        // that ignores its own animation sinks with it.
        sb::BodyDef floor;
        floor.type = sb::BodyType::Kinematic;
        floor.position = sb::Vec4{rig.travel.x * rig.metres, rig.travel.y * rig.metres,
                                  (rig.floorHeight + rig.travel.z) * rig.metres - kGroundSlabThickness, 0.0f};
        rig.floorBody = rig.scene.AddBody(floor);
        rig.scene.AddFixture(rig.floorBody, slab());
        return;
    }
    if (!floor_)
        return;
    // The grid, as the StarCraft II stage stands its ragdolls on it: a deep
    // slab, so a fast body does not step through it, of the terrain's material.
    // Where the pose starts deep through it -- a flier drawn about its origin,
    // a hanging wing -- just under the lowest shape instead: a floor through a
    // body throws it clear in one step. A foot ten centimetres under it is
    // only lifted.
    f32 top = *floor_ * rig.metres;
    f32 low = top;
    for (const sb::BodyId id : rig.bodies) {
        const sb::Body& body = rig.scene.Get(id);
        for (sb::FixtureId f = body.fixtureHead; f >= 0; f = rig.scene.GetFixture(f).next)
            low = std::min(low, sb::ComputeAabb(rig.shapes.Get(rig.scene.GetFixture(f).def.shape), body.transform).lower.z);
    }
    if (low < top - 0.1f)
        top = low - 0.01f;
    sb::BodyDef floor;
    floor.type = sb::BodyType::Static;
    floor.position = sb::Vec4{0.0f, 0.0f, top - kGroundSlabThickness, 0.0f};
    rig.floorBody = rig.scene.AddBody(floor);
    rig.scene.AddFixture(rig.floorBody, slab());
}

void StagePhysics::GatherFields(const wem::Document& document, u32 model, const wem::Pose& pose, Rig& rig) const {
    rig.fields.clear();
    const wem::Model& owner = document.models[model];
    const wem::NodeTree& tree = owner.nodes;
    const std::vector<wem::AnimChannel>& channels = owner.animChannels.channels;
    for (u32 n = 0; n < tree.size() && n < pose.frame.size(); ++n) {
        const wem::Node& node = tree.nodes[n];
        const auto* payload =
            node.kind == wem::NodeKind::ForceField ? std::get_if<wem::ForceFieldPayload>(&node.payload) : nullptr;
        // Scope 0: the model's own. The client leaves any other to the world.
        if (node.removed || payload == nullptr || payload->scope != 0)
            continue;
        wem::ForceFieldPayload now = *payload;
        // Where the animation keys them: the strength and the sizes.
        for (std::size_t c = 0; c < channels.size() && c < pose.channelValues.size(); ++c) {
            const wem::TrackTarget& target = channels[c].target;
            if (target.kind != wem::TrackTarget::Kind::Node || target.node != n ||
                target.channel != wem::Channel::EmitterProperty || pose.channelValues[c].size() != sizeof(f32))
                continue;
            f32 value = 0.0f;
            std::memcpy(&value, pose.channelValues[c].data(), sizeof value);
            switch (static_cast<wem::ForceFieldProperty>(target.sub)) {
            case wem::ForceFieldProperty::Strength:
                now.strength = value;
                break;
            case wem::ForceFieldProperty::Width:
                now.width = value;
                break;
            case wem::ForceFieldProperty::Height:
                now.height = value;
                break;
            case wem::ForceFieldProperty::Length:
                now.length = value;
                break;
            default:
                break;
            }
        }
        rig.fields.push_back(FieldOf(now, Carried(now.transform * pose.frame[n], rig.travel), rig.metres, false));
    }
    for (const WorldForce& force : world_)
        rig.fields.push_back(FieldOf(force.field, force.frame, rig.metres, true));
}

void StagePhysics::Pull(Rig& rig, const std::vector<u32>& nodes) const {
    if (!grab_)
        return;
    for (std::size_t k = 0; k < nodes.size() && k < rig.bodies.size(); ++k) {
        if (nodes[k] != grab_->first)
            continue;
        const sb::Body& body = rig.scene.Get(rig.bodies[k]);
        if (!body.IsDynamic())
            return;
        // A spring near critical damping at about 1.6 Hz, by the body's own mass.
        constexpr f32 kOmega = 10.0f;
        const Vector3f at{body.worldCentre.x, body.worldCentre.y, body.worldCentre.z};
        const Vector3f velocity{body.linearVelocity.x, body.linearVelocity.y, body.linearVelocity.z};
        const Vector3f pull = ((grab_->second * rig.metres - at) * (kOmega * kOmega) - velocity * (2.0f * kOmega)) * body.mass;
        rig.scene.Wake(rig.bodies[k]);
        rig.scene.ApplyForceAtPoint(rig.bodies[k], ToVec4(pull), body.worldCentre);
        return;
    }
}

void StagePhysics::Strike(Rig& rig, const std::vector<u32>& nodes) const {
    if (!kick_)
        return;
    for (std::size_t k = 0; k < nodes.size() && k < rig.bodies.size(); ++k) {
        if (nodes[k] != kick_->node)
            continue;
        const sb::Body& body = rig.scene.Get(rig.bodies[k]);
        if (body.IsDynamic()) {
            // At the point struck, not the centre: an off-centre kick turns it.
            rig.scene.Wake(rig.bodies[k]);
            rig.scene.ApplyLinearImpulse(rig.bodies[k], ToVec4(kick_->velocity * (rig.metres * body.mass)),
                                         ToVec4(kick_->point * rig.metres));
        }
        kick_.reset();
        return;
    }
}
#endif

} // namespace whiteout::flakes
