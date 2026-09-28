// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026 Fernando Sahmkow

#include "pose_stage_physics.h"

#if defined(WDX_HAS_SNOWBALL)
#include "snowball/joint.h"
#include "snowball/polytope.h"
#include "snowball/scene.h"
#include "snowball/shape.h"
#endif

#include <whiteout/models/wem/rigging/ik.h>

#include <algorithm>
#include <cmath>
#include <vector>

namespace whiteout::flakes {

#if defined(WDX_HAS_SNOWBALL)

namespace {

namespace sb = ::snowball;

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
    case wem::PhysicsShapeKind::Capsule:
        if (shape.length <= 1e-4f)
            return shapes.Add(sb::Sphere{place(Vector3f{0, 0, 0}), shape.radius * uniform});
        return shapes.Add(sb::Capsule{place(Vector3f{0, 0, shape.length * 0.5f}),
                                      place(Vector3f{0, 0, -shape.length * 0.5f}), shape.radius * uniform});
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

/// @p joint between two built bodies, its frames' anchors scaled as their
/// nodes are. A StarCraft II gravity-hold friction is the host's estimate
/// (WEM_PHYSICS_DESIGN.md §3.9) and comes over frictionless.
sb::JointDef JointOf(const wem::PhysicsJoint& joint, sb::BodyId a, sb::BodyId b, const Vector3f& scaleA,
                     const Vector3f& scaleB) {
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
    const f32 friction = joint.friction == wem::JointFriction::Torque ? joint.frictionAmount : 0.0f;
    const auto motor = [&] {
        if (friction > 0.0f) {
            def.motorMode = sb::MotorMode::Velocity;
            def.maxMotorTorque = friction;
        }
    };
    switch (joint.kind) {
    case wem::JointKind::Spherical:
        def.kind = sb::JointKind::Spherical;
        def.frictionTorque = friction;
        break;
    case wem::JointKind::Revolute:
        def.kind = sb::JointKind::Revolute;
        motor();
        break;
    case wem::JointKind::ConeTwist:
        def.kind = sb::JointKind::Shoulder;
        def.coneAngle = joint.cone;
        motor();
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
        motor();
        break;
    default:
        def.kind = sb::JointKind::Distance;
        def.minLength = def.maxLength = joint.restLength;
        def.hertz = joint.linearSpring.hz;
        def.dampingRatio = joint.linearSpring.damping;
        break;
    }
    return def;
}

} // namespace

/// One stage's bodies.
struct StagePhysics::Rig {
    /// Downward by the stage's gravity, in document units per second squared.
    explicit Rig(f32 fall) : gravity(fall), scene{shapes, sb::Vec4{0.0f, 0.0f, -fall, 0.0f}} {}

    f32 gravity = 0.0f;
    sb::ShapeStore shapes;
    sb::Scene scene;
    sb::BodyId anchor = -1;
    std::vector<sb::BodyId> bodies; ///< One per driven node, or per rig body.
    /// Each driven node's row lengths, so a written frame keeps its scale.
    std::vector<Vector3f> scales;
    std::vector<u32> driven;

    /// A rig stage's: the rig, the node under each body, and whether the body
    /// follows the animation instead: exempt from the rig, or outside it with
    /// a rig body jointed to it. Written back parents first, in `order`.
    u32 rig = 0;
    std::vector<u32> nodes;
    std::vector<u8> follows;
    std::vector<std::size_t> order;
};

#else

/// Without Snowball there is nothing to step: a ragdoll previews as the
/// animation, and an export reports it as not baked.
struct StagePhysics::Rig {};

#endif

StagePhysics::StagePhysics() = default;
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

#if !defined(WDX_HAS_SNOWBALL)
bool StagePhysics::Step(const wem::Document&, u32, const wem::PoseStage&, wem::Pose&, f32) {
    return false;
}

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
        slot = std::make_unique<Rig>(stage.gravity);
        Rig& rig = *slot;
        rig.driven = stage.driven;
        const u32 first = stage.driven.front();
        const u32 parent = tree.nodes[first].parent;
        const Matrix44f hold = parent < tree.size() ? pose.frame[parent] : Matrix44f::identity();
        sb::BodyDef fixed;
        fixed.type = sb::BodyType::Kinematic;
        fixed.position = ToVec4(Origin(hold));
        rig.anchor = rig.scene.AddBody(fixed);
        rig.scene.SetTransform(rig.anchor, sb::Transform{ToVec4(RotationOf(hold)), ToVec4(Origin(hold))});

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
            def.position = ToVec4(at);
            def.linearDamping = std::clamp(stage.damping, 0.0f, 1.0f) * 2.0f;
            def.angularDamping = std::clamp(stage.damping, 0.0f, 1.0f) * 2.0f;
            def.allowSleep = false;
            const sb::BodyId body = rig.scene.AddBody(def);
            rig.scene.SetTransform(body, sb::Transform{ToVec4(turn), ToVec4(at)});
            const Vector3f end = wem::Rotate(Conjugate(turn), to - at);
            const sb::ShapeId shape =
                rig.shapes.Add(sb::Capsule{sb::Vec4{0, 0, 0, 0}, ToVec4(end), std::max(length * 0.15f, 0.1f)});
            rig.scene.AddFixture(body, shape, 1.0f, 0.5f, 0.0f);

            // Hung from the one before at this bone's pivot.
            sb::JointDef joint;
            joint.kind = sb::JointKind::Spherical;
            joint.bodyA = previous;
            joint.bodyB = body;
            joint.localAnchorA = ToVec4(wem::Rotate(Conjugate(previousTurn), at - previousAt));
            joint.localAnchorB = sb::Vec4{0, 0, 0, 0};
            rig.scene.AddJoint(joint);

            rig.bodies.push_back(body);
            rig.scales.push_back(Vector3f{Vector3f{frame.data[0][0], frame.data[0][1], frame.data[0][2]}.length(),
                                          Vector3f{frame.data[1][0], frame.data[1][1], frame.data[1][2]}.length(),
                                          Vector3f{frame.data[2][0], frame.data[2][1], frame.data[2][2]}.length()});
            previous = body;
            previousAt = at;
            previousTurn = turn;
        }
    }
    Rig& rig = *slot;

    if (dt > 0.0f) {
        // The anchor follows the animation; the chain hangs from it.
        const u32 parent = tree.nodes[stage.driven.front()].parent;
        const Matrix44f hold = parent < tree.size() ? pose.frame[parent] : Matrix44f::identity();
        rig.scene.SetTransform(rig.anchor, sb::Transform{ToVec4(RotationOf(hold)), ToVec4(Origin(hold))});
        rig.scene.Step(dt);
    }

    // The bodies onto the pose, root first, each over its parent's new frame,
    // and weighed against the animation by the stage's weight.
    const f32 weight = wem::StageWeight(document.models[model], stage, pose);
    for (std::size_t k = 0; k < rig.bodies.size(); ++k) {
        const sb::Transform& xf = rig.scene.Get(rig.bodies[k]).transform;
        const Quaternion turn = Quaternion{xf.rotation.x, xf.rotation.y, xf.rotation.z, xf.rotation.w}.normalized();
        Matrix44f frame = wem::ToMatrix(wem::Transform{Vector3f{xf.position.x, xf.position.y, xf.position.z}, turn,
                                                       rig.scales[k]});
        const u32 node = stage.driven[k];
        const wem::Transform simulated = wem::StageLocalFor(tree, pose, node, frame);
        if (weight >= 1.0f) {
            pose.local[node] = simulated;
            pose.frame[node] = frame;
            continue;
        }
        // Part way: in the parent's space, and the runner composes it.
        wem::Transform& local = pose.local[node];
        local.translation = local.translation + (simulated.translation - local.translation) * weight;
        local.scale = local.scale + (simulated.scale - local.scale) * weight;
        local.rotation = Quaternion::slerp(local.rotation, simulated.rotation, weight);
    }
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
                follows.push_back(body->exemptFromRagdoll ? 1 : 0);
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

        slot = std::make_unique<Rig>(stage.gravity);
        Rig& built = *slot;
        built.rig = stage.rig;
        built.follows = std::move(follows);
        for (const wem::PhysicsBody* body : members) {
            const Matrix44f& frame = pose.frame[body->node];
            sb::BodyDef def;
            def.type = body->motion == wem::BodyMotion::Static ? sb::BodyType::Static
                       : built.follows[built.bodies.size()] != 0 ? sb::BodyType::Kinematic
                                                                  : sb::BodyType::Dynamic;
            def.position = ToVec4(Origin(frame));
            def.linearDamping = body->linearDamping;
            def.angularDamping = body->angularDamping;
            def.gravityScale = body->gravityScale;
            def.inertiaScale = body->inertiaScale;
            const sb::BodyId id = built.scene.AddBody(def);
            built.scene.SetTransform(id, sb::Transform{ToVec4(RotationOf(frame)), ToVec4(Origin(frame))});
            const Vector3f scale = RowLengths(frame);
            for (const wem::PhysicsShape& shape : body->shapes) {
                const sb::ShapeId made = AddShape(built.shapes, shape, scale);
                if (made >= 0)
                    built.scene.AddFixture(id, made, shape.material.density, shape.material.friction,
                                           shape.material.restitution);
            }
            built.bodies.push_back(id);
            built.nodes.push_back(body->node);
            built.scales.push_back(scale);
        }
        const auto indexOf = [&](u32 id) {
            for (std::size_t k = 0; k < members.size(); ++k)
                if (members[k]->id == id)
                    return static_cast<i32>(k);
            return -1;
        };
        for (const wem::PhysicsJoint& joint : physics.joints) {
            const i32 a = indexOf(joint.bodyA), b = indexOf(joint.bodyB);
            if (a >= 0 && b >= 0)
                built.scene.AddJoint(JointOf(joint, built.bodies[static_cast<std::size_t>(a)],
                                             built.bodies[static_cast<std::size_t>(b)],
                                             built.scales[static_cast<std::size_t>(a)],
                                             built.scales[static_cast<std::size_t>(b)]));
        }
        // Parents first, so each node is written over its parent's new frame.
        const auto depth = [&](u32 node) {
            u32 d = 0;
            for (u32 at = node; at < tree.size() && d <= tree.size(); at = tree.nodes[at].parent)
                ++d;
            return d;
        };
        built.order.resize(members.size());
        for (std::size_t k = 0; k < members.size(); ++k)
            built.order[k] = k;
        std::stable_sort(built.order.begin(), built.order.end(),
                         [&](std::size_t x, std::size_t y) { return depth(built.nodes[x]) < depth(built.nodes[y]); });
    }
    Rig& built = *slot;

    if (dt > 0.0f) {
        for (std::size_t k = 0; k < built.bodies.size(); ++k) {
            if (built.follows[k] != 0) {
                const Matrix44f& frame = pose.frame[built.nodes[k]];
                built.scene.SetTransform(built.bodies[k], sb::Transform{ToVec4(RotationOf(frame)), ToVec4(Origin(frame))});
            }
        }
        built.scene.Step(dt);
    }

    const f32 weight = wem::StageWeight(owner, stage, pose);
    for (const std::size_t k : built.order) {
        if (built.follows[k] != 0)
            continue;
        const sb::Transform& xf = built.scene.Get(built.bodies[k]).transform;
        const Quaternion turn = Quaternion{xf.rotation.x, xf.rotation.y, xf.rotation.z, xf.rotation.w}.normalized();
        const Matrix44f frame = wem::ToMatrix(
            wem::Transform{Vector3f{xf.position.x, xf.position.y, xf.position.z}, turn, built.scales[k]});
        const u32 node = built.nodes[k];
        const wem::Transform simulated = wem::StageLocalFor(tree, pose, node, frame);
        wem::Transform& local = pose.local[node];
        local.translation = local.translation + (simulated.translation - local.translation) * weight;
        local.scale = local.scale + (simulated.scale - local.scale) * weight;
        local.rotation = Quaternion::slerp(local.rotation, simulated.rotation, weight);
        if (weight >= 1.0f)
            pose.frame[node] = frame;
    }
    return true;
}
#endif

} // namespace whiteout::flakes
