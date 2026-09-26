// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026 Fernando Sahmkow

#include "pose_stage_physics.h"

#if defined(WDX_HAS_SNOWBALL)
#include "snowball/joint.h"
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

} // namespace

/// One stage's bodies.
struct StagePhysics::Rig {
    /// Downward by the stage's gravity, in document units per second squared.
    explicit Rig(f32 fall) : gravity(fall), scene{shapes, sb::Vec4{0.0f, 0.0f, -fall, 0.0f}} {}

    f32 gravity = 0.0f;
    sb::ShapeStore shapes;
    sb::Scene scene;
    sb::BodyId anchor = -1;
    std::vector<sb::BodyId> bodies; ///< One per driven node.
    /// Each driven node's row lengths, so a written frame keeps its scale.
    std::vector<Vector3f> scales;
    std::vector<u32> driven;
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
#else
bool StagePhysics::Step(const wem::Document& document, u32 model, const wem::PoseStage& stage, wem::Pose& pose,
                        f32 dt) {
    if (stage.kind != wem::StageKind::Ragdoll || model >= document.models.size() || stage.driven.empty())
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
#endif

} // namespace whiteout::flakes
