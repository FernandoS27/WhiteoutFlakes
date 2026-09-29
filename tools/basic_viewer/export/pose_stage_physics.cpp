// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026 Fernando Sahmkow

#include "pose_stage_physics.h"

#include "renderer/physics/ground_plane.h"

#if defined(WDX_HAS_SNOWBALL)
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
#include <vector>

namespace whiteout::flakes {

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

/// Metres per document unit: Earth's gravity over the document's game's.
/// Snowball's slop and sleep tolerances are metres, and a Warcraft III
/// figure is ninety units tall.
f32 MetresPerUnit(const wem::Document& document) {
    const f32 gravity = wem::DefaultGravity(wem::GameOf(document.defaultProfile));
    return gravity > 0.0f ? 9.8f / gravity : 1.0f;
}

/// @p frame as a body stands, in the scene's metres.
sb::Transform Placed(const Matrix44f& frame, f32 metres) {
    return sb::Transform{ToVec4(RotationOf(frame)), ToVec4(Origin(frame) * metres)};
}

/// @p shape in its body's frame, which is its node's with @p scale taken out:
/// the points carry the scale, and a sphere or capsule the smallest of it.
/// A triangle mesh makes none, as in the StarCraft II stage.
sb::ShapeId AddShape(sb::ShapeStore& shapes, const wem::PhysicsShape& shape, const Vector3f& scale) {
    const auto place = [&](const Vector3f& p) {
        const Vector3f n = Through(shape.transform, p);
        return sb::Vec4{n.x * scale.x, n.y * scale.y, n.z * scale.z, 0.0f};
    };
    const Vector3f rows = RowLengths(shape.transform);
    const f32 uniform = (std::min)({scale.x, scale.y, scale.z}) * (std::max)({rows.x, rows.y, rows.z});
    std::vector<sb::Vec4> points;
    switch (shape.kind) {
    case wem::PhysicsShapeKind::Box:
        for (const f32 sx : {-1.0f, 1.0f})
            for (const f32 sy : {-1.0f, 1.0f})
                for (const f32 sz : {-1.0f, 1.0f})
                    points.push_back(place(Vector3f{(std::max)(shape.halfExtents.x, sb::kMinBoxHalfExtent) * sx,
                                                    (std::max)(shape.halfExtents.y, sb::kMinBoxHalfExtent) * sy,
                                                    (std::max)(shape.halfExtents.z, sb::kMinBoxHalfExtent) * sz}));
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
        // A prism: Snowball has no cylinder.
        for (int k = 0; k < 8; ++k) {
            const f32 a = 6.2831853f * static_cast<f32>(k) / 8.0f;
            const f32 x = shape.radius * std::cos(a), y = shape.radius * std::sin(a);
            points.push_back(place(Vector3f{x, y, shape.length * 0.5f}));
            points.push_back(place(Vector3f{x, y, -shape.length * 0.5f}));
        }
        break;
    case wem::PhysicsShapeKind::ConvexHull:
        for (const Vector3f& p : shape.points)
            points.push_back(place(p));
        break;
    default:
        return -1;
    }
    return points.size() >= 4 ? shapes.Add(sb::MakePolytope(points)) : -1;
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
    renderer::physics::SettleRamp settle;
    f32 accumulator = 0.0f;
};

#else

/// Without Snowball there is nothing to step: a ragdoll previews as the
/// animation, and an export reports it as not baked.
struct StagePhysics::Rig {};

#endif

StagePhysics::StagePhysics() : floor_(renderer::physics::kGroundZ) {}
StagePhysics::~StagePhysics() = default;

wem::StageHooks StagePhysics::Hooks() {
    wem::StageHooks hooks;
    hooks.step = [this](const wem::Document& document, u32 model, const wem::PoseStage& stage, wem::Pose& pose,
                        f32 dt) { return Step(document, model, stage, pose, dt); };
    hooks.reset = [this](u32 model, const wem::PoseStage& stage) { Reset(model, stage); };
    return hooks;
}

void StagePhysics::Reset(u32 model, const wem::PoseStage& stage) {
    rigs_.erase({model, stage.id});
}

void StagePhysics::Clear() {
    rigs_.clear();
}

#if !defined(WDX_HAS_SNOWBALL)
bool StagePhysics::Step(const wem::Document&, u32, const wem::PoseStage&, wem::Pose&, f32) {
    return false;
}

bool StagePhysics::StepPreview(const wem::Document&, u32, u32, const wem::PhysicsRig&, f32, wem::Pose&, f32) {
    return false;
}

void StagePhysics::LayFloor(Rig&) const {}

void StagePhysics::Pull(Rig&, const std::vector<u32>&) const {}

void StagePhysics::Advance(Rig&, const std::vector<u32>&, const wem::Pose&, f32) const {}

void StagePhysics::WriteBack(const wem::Document&, u32, const Rig&, wem::Pose&, f32) const {}

bool StagePhysics::StepRig(const wem::Document&, u32, const wem::PoseStage&, const wem::PhysicsRig&, wem::Pose&,
                           f32) {
    return false;
}
#else
bool StagePhysics::Step(const wem::Document& document, u32 model, const wem::PoseStage& stage, wem::Pose& pose,
                        f32 dt) {
    if (stage.kind != wem::StageKind::Ragdoll || model >= document.models.size())
        return false;
    if (stage.rig != 0) {
        const wem::PhysicsRig* rig = document.models[model].physics.rig(stage.rig);
        return rig != nullptr && StepRig(document, model, stage, *rig, pose, dt);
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
                to = at + wem::Rotate(turn, Vector3f{1, 0, 0}) * 5.0f;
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
                sb::Capsule{sb::Vec4{0, 0, 0, 0}, ToVec4(end), std::max(length * 0.15f, 0.1f) * metres});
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
    Advance(rig, rig.nodes, pose, dt);

    WriteBack(document, model, rig, pose, wem::StageWeight(document.models[model], stage, pose));
    return true;
}

bool StagePhysics::StepRig(const wem::Document& document, u32 model, const wem::PoseStage& stage,
                           const wem::PhysicsRig& rig, wem::Pose& pose, f32 dt) {
    const wem::Model& owner = document.models[model];
    const wem::NodeTree& tree = owner.nodes;
    const wem::PhysicsSet& physics = owner.physics;
    const auto rides = [&](const wem::PhysicsBody* body) {
        return body != nullptr && body->node < tree.size() && body->node < pose.frame.size();
    };

    std::unique_ptr<Rig>& slot = rigs_[{model, stage.id}];
    if (!slot || slot->rig != stage.rig || slot->gravity != stage.gravity) {
        // The rig's bodies, then each body outside it that one inside hangs
        // from, which holds it up by following the animation.
        std::vector<const wem::PhysicsBody*> members;
        std::vector<u8> follows;
        const auto has = [&](u32 id) {
            return std::any_of(members.begin(), members.end(), [id](const wem::PhysicsBody* b) { return b->id == id; });
        };
        for (const u32 id : rig.bodies) {
            const wem::PhysicsBody* body = physics.body(id);
            if (rides(body) && !has(id)) {
                members.push_back(body);
                // Kinematic, switched off or exempt, a body follows its bone.
                const bool moves = body->motion == wem::BodyMotion::Dynamic && body->simulates &&
                                   !body->exemptFromRagdoll;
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
        slot = std::make_unique<Rig>(stage.gravity, metres);
        Rig& built = *slot;
        built.rig = stage.rig;
        built.follows = std::move(follows);
        std::vector<sb::BodyDef> defs;
        std::vector<std::vector<sb::FixtureDef>> fixtures;
        for (std::size_t k = 0; k < members.size(); ++k) {
            const wem::PhysicsBody& body = *members[k];
            const Matrix44f& frame = pose.frame[body.node];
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
            built.nodes.push_back(body.node);
            built.scales.push_back(scale);
            built.dynamic.push_back(def.type == sb::BodyType::Dynamic ? 1 : 0);
        }
        const auto indexOf = [&](u32 id) {
            for (std::size_t k = 0; k < members.size(); ++k)
                if (members[k]->id == id)
                    return static_cast<i32>(k);
            return -1;
        };
        std::vector<std::pair<std::size_t, std::size_t>> links, movingLinks;
        for (const wem::PhysicsJoint& joint : physics.joints) {
            const i32 a = indexOf(joint.bodyA), b = indexOf(joint.bodyB);
            if (a < 0 || b < 0)
                continue;
            const auto pair = std::make_pair(static_cast<std::size_t>(a), static_cast<std::size_t>(b));
            links.push_back(pair);
            if (built.dynamic[pair.first] != 0 && built.dynamic[pair.second] != 0)
                movingLinks.push_back(pair);
        }
        renderer::physics::LiftLightBodies(built.shapes, defs, fixtures, movingLinks);
        for (std::size_t k = 0; k < members.size(); ++k) {
            const sb::BodyId id = built.scene.AddBody(defs[k]);
            built.scene.SetTransform(id, Placed(pose.frame[members[k]->node], metres));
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
            const sb::Transform& xa = built.scene.Get(bodyA).transform;
            const sb::Transform& xb = built.scene.Get(bodyB).transform;
            const Vector3f anchor = vec(xa.position) + wem::Rotate(quat(xa.rotation), vec(def.localAnchorA));
            def.localAnchorB = ToVec4(wem::Rotate(Conjugate(quat(xb.rotation)), anchor - vec(xb.position)));
            built.scene.AddJoint(def);
        }
        renderer::physics::ExcludeSeedOverlaps(built.scene, built.shapes, built.bodies, built.dynamic);
        built.settle.Build(built.bodies.size(), links);
        built.composition = wem::Animator(document, model).composition();
        LayFloor(built);
    }
    Rig& built = *slot;
    Advance(built, built.nodes, pose, dt);

    WriteBack(document, model, built, pose, wem::StageWeight(owner, stage, pose));
    return true;
}

void StagePhysics::WriteBack(const wem::Document& document, u32 model, const Rig& rig, wem::Pose& pose,
                             f32 weight) const {
    const wem::NodeTree& tree = document.models[model].nodes;
    const wem::Animator animator(document, model);
    std::vector<i32> bodyOf(tree.size(), -1);
    for (std::size_t k = 0; k < rig.bodies.size() && k < rig.nodes.size(); ++k)
        if (rig.dynamic[k] != 0 && rig.nodes[k] < tree.size())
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
            if (carried) {
                animator.composeNode(pose, node, parent);
                moved[node] = 1;
            }
            continue;
        }
        const sb::Transform& xf = rig.scene.Get(rig.bodies[static_cast<std::size_t>(k)]).transform;
        const Quaternion turn = Quaternion{xf.rotation.x, xf.rotation.y, xf.rotation.z, xf.rotation.w}.normalized();
        const Matrix44f frame = wem::ToMatrix(wem::Transform{
            Vector3f{xf.position.x * back, xf.position.y * back, xf.position.z * back}, turn,
            rig.scales[static_cast<std::size_t>(k)]});
        const wem::Transform simulated = wem::StageLocalFor(tree, pose, node, frame);
        wem::Transform& local = pose.local[node];
        local.translation = local.translation + (simulated.translation - local.translation) * weight;
        local.scale = local.scale + (simulated.scale - local.scale) * weight;
        local.rotation = Quaternion::slerp(local.rotation, simulated.rotation, weight);
        animator.composeNode(pose, node, parent);
        moved[node] = 1;
    }
}

bool StagePhysics::StepPreview(const wem::Document& document, u32 model, u32 key, const wem::PhysicsRig& rig,
                               f32 gravity, wem::Pose& pose, f32 dt) {
    if (model >= document.models.size())
        return false;
    wem::PoseStage stage;
    stage.id = key;
    stage.kind = wem::StageKind::Ragdoll;
    stage.rig = rig.id;
    stage.gravity = gravity;
    return StepRig(document, model, stage, rig, pose, dt);
}

void StagePhysics::Advance(Rig& rig, const std::vector<u32>& nodes, const wem::Pose& pose, f32 dt) const {
    if (dt <= 0.0f)
        return;
    rig.accumulator = std::min(rig.accumulator + dt, kStep * static_cast<f32>(kMaxSteps));
    // A hair short of a whole step is one: a bake's 1/60 must not drift a step.
    const i32 steps = static_cast<i32>((rig.accumulator + kStep * 1e-3f) / kStep);
    if (steps <= 0)
        return;
    const f32 span = kStep * static_cast<f32>(steps);
    // Once per call against the whole span, as StarCraft II drives its bones.
    for (std::size_t k = 0; k < rig.bodies.size() && k < nodes.size(); ++k)
        if (rig.follows[k] != 0 && nodes[k] < pose.frame.size())
            Drive(rig.scene, rig.bodies[k], Placed(pose.frame[nodes[k]], rig.metres), span);
    for (i32 step = 0; step < steps; ++step) {
        Pull(rig, nodes);
        rig.settle.Apply(rig.scene, rig.bodies, rig.dynamic, kStep);
        rig.scene.Step(kStep, kVelocityIterations, kPositionIterations);
    }
    rig.accumulator = std::max(rig.accumulator - span, 0.0f);
    // Where the animation has them, whatever the integration made of it.
    for (std::size_t k = 0; k < rig.bodies.size() && k < nodes.size(); ++k)
        if (rig.follows[k] != 0 && nodes[k] < pose.frame.size())
            rig.scene.SetTransform(rig.bodies[k], Placed(pose.frame[nodes[k]], rig.metres));
}

void StagePhysics::LayFloor(Rig& rig) const {
    if (!floor_)
        return;
    // The grid, as the StarCraft II stage stands its ragdolls on it: a deep
    // slab, so a fast body does not step through it, of the terrain's material.
    // Where the pose starts deep through it -- a flier drawn about its origin,
    // a hanging wing -- just under the lowest shape instead: a floor through a
    // body throws it clear in one step. A foot ten centimetres under it is
    // only lifted.
    using namespace renderer::physics;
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
    const sb::BodyId body = rig.scene.AddBody(floor);
    sb::FixtureDef fd;
    fd.shape = rig.shapes.Add(sb::MakeBox(sb::Vec4{kGroundSlabHalfExtent, kGroundSlabHalfExtent, kGroundSlabThickness, 0.0f}));
    fd.density = 0.0f;
    fd.friction = 0.8f;
    fd.rollingResistance = 0.05f;
    rig.scene.AddFixture(body, fd);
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
#endif

} // namespace whiteout::flakes
