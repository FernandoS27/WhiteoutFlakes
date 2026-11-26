#include "edit/physics_tune.h"

#include "edit/edit_units.h"

#include <whiteout/models/wem/anim/animator.h>
#include <whiteout/models/wem/physics/materials.h>
#include <whiteout/models/wem/physics/switches.h>
#include <whiteout/models/wem/reflect_bytes.h>
#include <whiteout/models/wem/skinning/mirror.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <string>
#include <map>
#include <set>
#include <tuple>

namespace whiteout::flakes::edit {

namespace {

/// The runtime's cone clamp, 10° to 170° (`physics_overlay.cpp`, Snowball).
constexpr f32 kMaxSwing = 170.0f * fit::kDegree;
constexpr f32 kMaxTwist = 180.0f * fit::kDegree;
constexpr f32 kPi = 3.14159265f;

Vector3f RowOf(const Matrix44f& m, int r) {
    return {m.data[r][0], m.data[r][1], m.data[r][2]};
}

/// @p m's rotation, its rows made unit length.
Quaternion UnitTurn(const Matrix44f& m) {
    Matrix44f unit = Matrix44f::identity();
    for (int r = 0; r < 3; ++r) {
        const Vector3f row = RowOf(m, r);
        const f32 length = row.length();
        for (int c = 0; c < 3; ++c)
            unit.data[r][c] = length > 1e-8f ? m.data[r][c] / length : (r == c ? 1.0f : 0.0f);
    }
    return wem::FromMatrix(unit).rotation.normalized();
}

/// @p v turned @p angle about unit @p axis.
Vector3f Turned(const Vector3f& v, const Vector3f& axis, f32 angle) {
    const f32 c = std::cos(angle), s = std::sin(angle);
    return v * c + cross(axis, v) * s + axis * (axis.dot(v) * (1.0f - c));
}

/// @p frame's rows turned @p angle about @p axis, its origin kept.
Matrix44f TurnedFrame(const Matrix44f& frame, const Vector3f& axis, f32 angle) {
    const Vector3f unit = axis.length() > 1e-8f ? axis.normalized() : Vector3f{0, 0, 1};
    Matrix44f out = frame;
    for (int r = 0; r < 3; ++r) {
        const Vector3f row = Turned(RowOf(frame, r), unit, angle);
        out.data[r][0] = row.x;
        out.data[r][1] = row.y;
        out.data[r][2] = row.z;
    }
    return out;
}

Matrix44f WithOrigin(Matrix44f frame, const Vector3f& origin) {
    frame.data[3][0] = origin.x;
    frame.data[3][1] = origin.y;
    frame.data[3][2] = origin.z;
    return frame;
}

/// The unit rows of @p source at @p origin.
Matrix44f RowsAt(const Matrix44f& source, const Vector3f& origin) {
    Matrix44f frame = Matrix44f::identity();
    for (int r = 0; r < 3; ++r) {
        const Vector3f row = RowOf(source, r);
        const Vector3f unit = row.length() > 1e-8f ? row.normalized() : Vector3f{r == 0 ? 1.0f : 0.0f, r == 1 ? 1.0f : 0.0f, r == 2 ? 1.0f : 0.0f};
        frame.data[r][0] = unit.x;
        frame.data[r][1] = unit.y;
        frame.data[r][2] = unit.z;
    }
    return WithOrigin(frame, origin);
}

} // namespace

JointPose JointPoseOf(const Matrix44f& a, const Matrix44f& b) {
    const Quaternion p = UnitTurn(a), q = UnitTurn(b);
    // conj(p) * q, Hamilton's.
    const Quaternion r{p.w * q.x - p.x * q.w - p.y * q.z + p.z * q.y, p.w * q.y + p.x * q.z - p.y * q.w - p.z * q.x,
                       p.w * q.z - p.x * q.y + p.y * q.x - p.z * q.w, p.w * q.w + p.x * q.x + p.y * q.y + p.z * q.z};
    JointPose pose;
    pose.twist = 2.0f * std::atan2(r.z, r.w);
    pose.twist = pose.twist > kPi ? pose.twist - 2.0f * kPi : pose.twist < -kPi ? pose.twist + 2.0f * kPi : pose.twist;
    pose.axis = RowOf(b, 2).normalized();
    pose.swing = std::acos(std::clamp(RowOf(a, 2).normalized().dot(pose.axis), -1.0f, 1.0f));
    return pose;
}

bool PastLimits(const wem::PhysicsJoint& joint, const JointPose& pose, f32 slack) {
    const bool twisted = joint.limitEnabled && (pose.twist < joint.lower - slack || pose.twist > joint.upper + slack);
    switch (joint.kind) {
    case wem::JointKind::ConeTwist:
        return twisted || pose.swing > std::clamp(joint.cone, kMinCone, kMaxCone) + slack;
    case wem::JointKind::Revolute:
        return twisted;
    default:
        return false;
    }
}

f32 LimitExcess(const wem::PhysicsJoint& joint, const JointPose& pose) {
    f32 excess = 0.0f;
    if (joint.limitEnabled && (joint.kind == wem::JointKind::ConeTwist || joint.kind == wem::JointKind::Revolute))
        excess = (std::max)({excess, joint.lower - pose.twist, pose.twist - joint.upper});
    if (joint.kind == wem::JointKind::ConeTwist)
        excess = (std::max)(excess, pose.swing - std::clamp(joint.cone, kMinCone, kMaxCone));
    return excess;
}

Matrix44f JointFrame(const wem::Model& model, const wem::PhysicsJoint& joint, bool holder) {
    const wem::PhysicsBody* body = model.physics.body(holder ? joint.bodyA : joint.bodyB);
    const Matrix44f& stored = holder ? joint.frameA : joint.frameB;
    return body != nullptr ? stored * fit::NodeFrame(model.nodes, body->node) : stored;
}

const char* CanReframe(const wem::Model& model, const wem::PhysicsJoint& joint, JointFrameOp op) {
    if (model.physics.body(joint.bodyA) == nullptr || model.physics.body(joint.bodyB) == nullptr)
        return "physics.refused.joint_bodies";
    if (op == JointFrameOp::TurnAboutBone && joint.kind == wem::JointKind::ConeTwist)
        return "physics.refused.turn_cone";
    return nullptr;
}

bool Reframe(const wem::Model& model, wem::PhysicsJoint& joint, JointFrameOp op) {
    if (CanReframe(model, joint, op) != nullptr)
        return false;
    const wem::NodeTree& tree = model.nodes;
    const wem::PhysicsBody a = *model.physics.body(joint.bodyA), b = *model.physics.body(joint.bodyB);
    const fit::Figure figure(model);
    const Matrix44f frame = JointFrame(model, joint);
    const Vector3f o = fit::Origin(frame);
    const Vector3f out = fit::BoneOut(figure, a, b);
    Matrix44f next = frame;
    switch (op) {
    case JointFrameOp::PivotOnChild:
        next = WithOrigin(frame, fit::PivotOf(tree, b.node));
        break;
    case JointFrameOp::PivotOnParent:
        next = WithOrigin(frame, fit::PivotOf(tree, a.node));
        break;
    case JointFrameOp::PivotAtContact:
        next = WithOrigin(frame, fit::ContactPoint(model, a, b));
        break;
    case JointFrameOp::AxisAlongBone:
        next = fit::FrameAbout(o, out, RowOf(frame, 0));
        break;
    case JointFrameOp::AxisAcrossBend:
        next = fit::FrameAbout(o, fit::HingeOf(figure, a.node, b.node, out).axis, out);
        break;
    case JointFrameOp::AxisOfHolder:
        next = RowsAt(fit::NodeFrame(tree, a.node), o);
        break;
    case JointFrameOp::AxisOfHeld:
        next = RowsAt(fit::NodeFrame(tree, b.node), o);
        break;
    case JointFrameOp::TurnAboutBone:
        next = TurnedFrame(frame, out, 0.5f * kPi);
        break;
    case JointFrameOp::TurnAboutUp:
        next = TurnedFrame(frame, RowOf(frame, 1), 0.5f * kPi);
        break;
    case JointFrameOp::Flip: {
        // The same joint: z and y reversed, so an angle about z reads the
        // other way round.
        next = TurnedFrame(frame, RowOf(frame, 0), kPi);
        const f32 lower = joint.lower;
        joint.lower = -joint.upper;
        joint.upper = -lower;
        break;
    }
    case JointFrameOp::ResetToRig:
        fit::ShapeJoint(joint, figure, a, b, joint.kind, fit::PivotOf(tree, b.node));
        return true;
    case JointFrameOp::Count:
        return false;
    }
    fit::PlaceJoint(joint, tree, next, a.node, b.node);
    return true;
}

PhysicsEdit ReframeJoints(wem::Document& document, u32 model, std::span<const u32> ids, JointFrameOp op) {
    if (model >= document.models.size())
        return {};
    PhysicsState before = CapturePhysics(document, model);
    wem::Model& owner = document.models[model];
    for (const u32 id : ids) {
        const auto found = std::find_if(owner.physics.joints.begin(), owner.physics.joints.end(),
                                        [id](const wem::PhysicsJoint& joint) { return joint.id == id; });
        if (found == owner.physics.joints.end())
            continue;
        wem::PhysicsJoint joint = *found;
        if (!Reframe(owner, joint, op))
            continue;
        joint.locked = op != JointFrameOp::ResetToRig;
        *found = joint;
    }
    return FinishPhysics(document, model, std::move(before));
}

std::pair<f32, f32> FramesDisagree(const wem::Model& model, const wem::PhysicsJoint& joint) {
    const Matrix44f a = JointFrame(model, joint, true), b = JointFrame(model, joint, false);
    const Quaternion p = UnitTurn(a), q = UnitTurn(b);
    const f32 dot = std::clamp(std::abs(p.x * q.x + p.y * q.y + p.z * q.z + p.w * q.w), 0.0f, 1.0f);
    return {2.0f * std::acos(dot) / fit::kDegree, (fit::Origin(a) - fit::Origin(b)).length()};
}

void SnapFrames(const wem::Model& model, wem::PhysicsJoint& joint, bool toHolder) {
    const wem::PhysicsBody* a = model.physics.body(joint.bodyA);
    const wem::PhysicsBody* b = model.physics.body(joint.bodyB);
    if (a == nullptr || b == nullptr)
        return;
    fit::PlaceJoint(joint, model.nodes, JointFrame(model, joint, toHolder), a->node, b->node);
}

namespace {

wem::PhysicsJoint* JointIn(wem::PhysicsSet& physics, u32 id) {
    const auto found = std::find_if(physics.joints.begin(), physics.joints.end(),
                                    [id](const wem::PhysicsJoint& joint) { return joint.id == id; });
    return found != physics.joints.end() ? &*found : nullptr;
}

/// The radius a shape's size is stated by, or null for one a radius does not
/// state: a box, a hull, a mesh.
f32* RadiusOf(wem::PhysicsShape& shape) {
    switch (shape.kind) {
    case wem::PhysicsShapeKind::Capsule:
    case wem::PhysicsShapeKind::Sphere:
    case wem::PhysicsShapeKind::Cylinder:
        return &shape.radius;
    default:
        return nullptr;
    }
}

} // namespace

PhysicsEdit LimitsFromAnimation(wem::Document& document, u32 model, std::span<const u32> ids,
                                std::span<const u32> clips, f32 margin, TuneReport* report) {
    if (model >= document.models.size())
        return {};
    PhysicsState before = CapturePhysics(document, model);
    wem::Model& owner = document.models[model];
    // Each joint's widest swing and its least and most turn, over every
    // sampled pose; the rest pose first.
    struct Span {
        f32 swing = 0.0f;
        f32 low = 0.0f;
        f32 high = 0.0f;
    };
    std::vector<u32> wanted;
    for (const u32 id : ids)
        if (const wem::PhysicsJoint* joint = owner.physics.joint(id)) {
            const bool turns = joint->kind == wem::JointKind::ConeTwist || joint->kind == wem::JointKind::Revolute;
            if (turns && owner.physics.body(joint->bodyA) && owner.physics.body(joint->bodyB))
                wanted.push_back(id);
            else if (report)
                report->left.push_back(id);
        }
    std::map<u32, Span> spans;
    const wem::Animator animator(document, model);
    const auto measure = [&](const wem::Pose& pose) {
        for (const u32 id : wanted) {
            const wem::PhysicsJoint& joint = *owner.physics.joint(id);
            const u32 a = owner.physics.body(joint.bodyA)->node, b = owner.physics.body(joint.bodyB)->node;
            if (a >= pose.frame.size() || b >= pose.frame.size())
                continue;
            const JointPose at = JointPoseOf(joint.frameA * pose.frame[a], joint.frameB * pose.frame[b]);
            Span& span = spans[id];
            span.swing = std::max(span.swing, at.swing);
            span.low = std::min(span.low, at.twist);
            span.high = std::max(span.high, at.twist);
        }
    };
    wem::Pose pose;
    animator.evaluate(wem::Mix{}, pose);
    measure(pose);
    for (u32 c = 0; c < document.clips.size(); ++c) {
        const wem::Clip& clip = document.clips[c];
        if (clip.model != model || (!clips.empty() && std::find(clips.begin(), clips.end(), c) == clips.end()))
            continue;
        const u32 steps = std::max(1u, static_cast<u32>(std::ceil(clip.duration * 30.0f)));
        for (u32 s = 0; s <= steps; ++s) {
            wem::Mix mix;
            mix.plays.push_back(wem::Play{c, clip.duration * static_cast<f32>(s) / static_cast<f32>(steps), 1.0f, false});
            animator.evaluate(mix, pose);
            measure(pose);
        }
    }
    for (const u32 id : wanted) {
        wem::PhysicsJoint& joint = *JointIn(owner.physics, id);
        const Span& span = spans[id];
        if (joint.kind == wem::JointKind::ConeTwist)
            joint.cone = std::clamp(span.swing + margin, kMinCone, kMaxCone);
        joint.lower = std::max(span.low - margin, -kMaxTwist);
        joint.upper = std::min(span.high + margin, kMaxTwist);
        joint.limitEnabled = true;
        joint.locked = true;
        if (report)
            ++report->changed;
    }
    return FinishPhysics(document, model, std::move(before));
}

PhysicsEdit BalanceMasses(wem::Document& document, u32 model, std::span<const u32> ids) {
    if (model >= document.models.size())
        return {};
    PhysicsState before = CapturePhysics(document, model);
    wem::Model& owner = document.models[model];
    const wem::NodeTree& tree = owner.nodes;
    const std::set<u32> within(ids.begin(), ids.end());
    // The joints between two of them, holders nearest the root first.
    std::vector<const wem::PhysicsJoint*> joints;
    for (const wem::PhysicsJoint& joint : owner.physics.joints)
        if (within.count(joint.bodyA) != 0 && within.count(joint.bodyB) != 0)
            joints.push_back(&joint);
    const auto depth = [&](const wem::PhysicsJoint* joint) {
        return fit::DepthOf(tree, owner.physics.body(joint->bodyA)->node);
    };
    std::stable_sort(joints.begin(), joints.end(), [&](auto* x, auto* y) { return depth(x) < depth(y); });
    for (const wem::PhysicsJoint* joint : joints) {
        const f32 holding = fit::MassOf(tree, *owner.physics.body(joint->bodyA));
        wem::PhysicsBody& held = *owner.physics.body(joint->bodyB);
        const f32 carried = fit::MassOf(tree, held);
        if (holding <= 0.0f || carried <= 0.0f)
            continue;
        const f32 target = std::clamp(carried, holding * 0.1f, holding);
        if (target == carried)
            continue;
        for (wem::PhysicsShape& shape : held.shapes)
            shape.material.density *= target / carried;
    }
    return FinishPhysics(document, model, std::move(before));
}

PhysicsEdit ClearOverlaps(wem::Document& document, u32 model, std::span<const u32> ids, TuneReport* report) {
    if (model >= document.models.size())
        return {};
    PhysicsState before = CapturePhysics(document, model);
    wem::Model& owner = document.models[model];
    const wem::NodeTree& tree = owner.nodes;
    const fit::Figure figure(owner);
    const f32 gap = 0.01f * figure.height;
    std::vector<u32> bodies;
    for (const u32 id : ids)
        if (owner.physics.body(id) != nullptr && !owner.physics.body(id)->shapes.empty())
            bodies.push_back(id);
    // Each body's first shape as a segment and a radius, model space: its
    // own for a round shape, else one that bounds it, for finding the pair.
    const auto reach = [&](const wem::PhysicsBody& body) {
        const auto [a, b] = fit::AxisOf(owner, body);
        wem::PhysicsShape shape = body.shapes.front();
        const f32* radius = RadiusOf(shape);
        // A box's or a hull's half-diagonal.
        const f32 bound = radius ? *radius : fit::ShapeFrame(shape).second.length();
        const f32 scale = fit::ScaleOf(fit::NodeFrame(tree, body.node));
        return std::make_tuple(a, b, bound * scale, radius != nullptr);
    };
    for (usize i = 0; i < bodies.size(); ++i)
        for (usize j = i + 1; j < bodies.size(); ++j) {
            if (fit::Joined(owner.physics, bodies[i], bodies[j]))
                continue;
            wem::PhysicsBody& x = *owner.physics.body(bodies[i]);
            wem::PhysicsBody& y = *owner.physics.body(bodies[j]);
            const auto [xa, xb, xr, xRound] = reach(x);
            const auto [ya, yb, yr, yRound] = reach(y);
            const auto [p, q] = fit::Closest(xa, xb, ya, yb);
            const f32 apart = (p - q).length();
            if (apart - xr - yr >= gap)
                continue;
            // The smaller gives way; a pair no radius states is reported.
            wem::PhysicsBody& small = fit::MassOf(tree, x) <= fit::MassOf(tree, y) ? x : y;
            const bool smallRound = &small == &x ? xRound : yRound;
            const f32 other = &small == &x ? yr : xr;
            const f32 room = apart - other - gap;
            wem::PhysicsShape& shape = small.shapes.front();
            f32* radius = RadiusOf(shape);
            const f32 next = radius != nullptr ? *radius * room / (&small == &x ? xr : yr) : 0.0f;
            // Never thinner than a tenth of its length: a needle is a problem
            // of its own (§15). The pair is reported instead.
            const auto [ea, eb] = wem::CapsuleEnds(shape);
            const f32 floor = shape.kind == wem::PhysicsShapeKind::Capsule ? 0.1f * (eb - ea).length() : 0.0f;
            if (!smallRound || radius == nullptr || room <= 0.0f || next < std::max(floor, 1e-3f)) {
                if (report) {
                    report->left.push_back(x.id);
                    report->left.push_back(y.id);
                }
                continue;
            }
            // Thinner, not lighter: its mass kept, so no ratio breaks.
            const f32 mass = fit::MassOf(tree, small);
            *radius = next;
            const f32 now = fit::MassOf(tree, small);
            if (now > 0.0f)
                for (wem::PhysicsShape& each : small.shapes)
                    each.material.density *= mass / now;
            if (report)
                ++report->changed;
        }
    return FinishPhysics(document, model, std::move(before));
}

PhysicsEdit SetJointFrame(wem::Document& document, u32 model, u32 joint, const Matrix44f& inHolder) {
    if (model >= document.models.size())
        return {};
    const wem::Model& owner = document.models[model];
    const wem::PhysicsJoint* found = owner.physics.joint(joint);
    const wem::PhysicsBody* a = found ? owner.physics.body(found->bodyA) : nullptr;
    const wem::PhysicsBody* b = found ? owner.physics.body(found->bodyB) : nullptr;
    if (a == nullptr || b == nullptr)
        return {};
    wem::PhysicsJoint placed = *found;
    fit::PlaceJoint(placed, owner.nodes, inHolder * RestFrame(owner.nodes, a->node), a->node, b->node);
    placed.locked = true;
    return SetJoint(document, model, placed);
}

namespace {

/// The factor of @p of furthest from 1: the axis a drag moved most.
f32 MostOf(std::initializer_list<f32> of) {
    f32 best = 1.0f;
    for (const f32 s : of)
        if (std::abs(s - 1.0f) > std::abs(best - 1.0f))
            best = s;
    return std::max(best, 1e-3f);
}

} // namespace

void ScaleShape(wem::PhysicsShape& shape, const Vector3f& scale) {
    const Vector3f s{std::max(scale.x, 1e-3f), std::max(scale.y, 1e-3f), std::max(scale.z, 1e-3f)};
    switch (shape.kind) {
    case wem::PhysicsShapeKind::Sphere:
        shape.radius *= MostOf({s.x, s.y, s.z});
        break;
    case wem::PhysicsShapeKind::Capsule:
        // Stated by a length along z, when it has no ends.
        shape.radius *= MostOf({s.x, s.y});
        shape.length *= s.z;
        break;
    case wem::PhysicsShapeKind::Box:
        shape.halfExtents = Vector3f{shape.halfExtents.x * s.x, shape.halfExtents.y * s.y, shape.halfExtents.z * s.z};
        break;
    case wem::PhysicsShapeKind::Cylinder:
        shape.radius *= MostOf({s.x, s.y});
        shape.length *= s.z;
        break;
    default:
        for (Vector3f& p : shape.points)
            p = Vector3f{p.x * s.x, p.y * s.y, p.z * s.z};
        for (Vector3f& v : shape.vertices)
            v = Vector3f{v.x * s.x, v.y * s.y, v.z * s.z};
        break;
    }
}

void ScaleShapeRows(wem::PhysicsShape& shape, const Vector3f& scale) {
    Vector3f s{std::max(scale.x, 1e-3f), std::max(scale.y, 1e-3f), std::max(scale.z, 1e-3f)};
    switch (shape.kind) {
    case wem::PhysicsShapeKind::Sphere: {
        const f32 most = MostOf({s.x, s.y, s.z});
        s = Vector3f{most, most, most};
        break;
    }
    case wem::PhysicsShapeKind::Capsule:
        if (shape.points.size() == 2) {
            ScaleShape(shape, scale);
            return;
        }
        s.x = s.y = MostOf({s.x, s.y});
        break;
    case wem::PhysicsShapeKind::Box:
    case wem::PhysicsShapeKind::Cylinder:
        break;
    default:
        ScaleShape(shape, scale);
        return;
    }
    const f32 rows[3] = {s.x, s.y, s.z};
    for (int r = 0; r < 3; ++r)
        for (int c = 0; c < 3; ++c)
            shape.transform.data[r][c] *= rows[r];
}

PhysicsEdit ScaleShapes(wem::Document& document, u32 model, std::span<const u32> ids, f32 factor) {
    if (model >= document.models.size() || factor <= 0.0f)
        return {};
    PhysicsState before = CapturePhysics(document, model);
    for (const u32 id : ids) {
        wem::PhysicsBody* body = document.models[model].physics.body(id);
        if (body == nullptr)
            continue;
        for (wem::PhysicsShape& shape : body->shapes) {
            if (f32* radius = RadiusOf(shape))
                *radius *= factor;
            shape.halfExtents = shape.halfExtents * factor;
            if (shape.kind == wem::PhysicsShapeKind::ConvexHull || shape.kind == wem::PhysicsShapeKind::TriangleMesh) {
                const Vector3f middle = fit::MeanOf(shape.points.empty() ? shape.vertices : shape.points);
                for (Vector3f& p : shape.points)
                    p = middle + (p - middle) * factor;
                for (Vector3f& v : shape.vertices)
                    v = middle + (v - middle) * factor;
            }
        }
        body->locked = true;
    }
    return FinishPhysics(document, model, std::move(before));
}

PhysicsEdit FitToBoneLength(wem::Document& document, u32 model, std::span<const u32> ids) {
    if (model >= document.models.size())
        return {};
    PhysicsState before = CapturePhysics(document, model);
    wem::Model& owner = document.models[model];
    const wem::NodeTree& tree = owner.nodes;
    for (const u32 id : ids) {
        wem::PhysicsBody* body = owner.physics.body(id);
        const std::optional<Vector3f> child = body ? fit::ChildOrigin(tree, body->node) : std::nullopt;
        if (body == nullptr || !child)
            continue;
        const Vector3f from = fit::PivotOf(tree, body->node);
        const f32 length = (*child - from).length();
        if (length < 1e-4f)
            continue;
        fit::Capsule capsule;
        capsule.a = from;
        capsule.b = *child;
        capsule.radius = length / 6.0f;
        wem::PhysicsShape shape = fit::CapsuleShape(tree, body->node, capsule);
        if (!body->shapes.empty())
            shape.material = body->shapes.front().material;
        body->shapes = {std::move(shape)};
        body->locked = true;
    }
    return FinishPhysics(document, model, std::move(before));
}

PhysicsEdit FitToPoints(wem::Document& document, u32 model, std::span<const u32> ids,
                        std::span<const Vector3f> points, u32 hullPoints) {
    if (model >= document.models.size() || points.empty())
        return {};
    PhysicsState before = CapturePhysics(document, model);
    wem::Model& owner = document.models[model];
    fit::FitParams params;
    params.unit = EditSize(document, 1.0f);
    params.hullPoints = hullPoints;
    for (const u32 id : ids) {
        wem::PhysicsBody* body = owner.physics.body(id);
        if (body == nullptr || body->shapes.empty())
            continue;
        wem::PhysicsShape shape =
            fit::FitShape(body->shapes.front().kind, owner.nodes, body->node, points, std::nullopt, params);
        shape.material = body->shapes.front().material;
        body->shapes.front() = std::move(shape);
        body->locked = true;
    }
    return FinishPhysics(document, model, std::move(before));
}

wem::Mix TestMix(const wem::Document& document, u32 model, const PhysicsTestOptions& test, f32 seconds) {
    wem::Mix mix;
    u32 clip = wem::kInvalidIndex;
    f32 from = 0.0f;
    if (test.start == PhysicsTestOptions::Start::DeathClip) {
        for (u32 c = 0; c < document.clips.size() && clip == wem::kInvalidIndex; ++c) {
            std::string name = document.clips[c].name;
            for (char& ch : name)
                ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
            if (document.clips[c].model == model && name.rfind("death", 0) == 0)
                clip = c;
        }
    } else if (test.start == PhysicsTestOptions::Start::Clip && test.clip < document.clips.size() &&
               document.clips[test.clip].model == model) {
        clip = test.clip;
        from = test.startTime;
    }
    // *Loop* plays a clip that loops on round; one played once holds.
    if (clip != wem::kInvalidIndex)
        mix.plays.push_back(wem::Play{clip, from + seconds, 1.0f, test.loop && wem::BakeLoops(document.clips[clip])});
    return mix;
}

f32 TestStep(f32 dt, const PhysicsTestOptions& test) {
    return std::clamp(dt, 0.0f, 1.0f / 30.0f) * std::clamp(test.speed, 0.05f, 4.0f);
}

std::pair<f32, f32> TestTilt(const PhysicsTestOptions& test, u32 run) {
    constexpr f32 kRadians = 3.14159265f / 180.0f;
    if (!test.randomTilt)
        return {test.tiltX * kRadians, test.tiltY * kRadians};
    // A small hash, so the same seed and run tilt the same way again.
    const auto draw = [&](u32 salt) {
        u32 x = test.seed * 747796405u + run * 2891336453u + salt;
        x ^= x >> 16;
        x *= 0x7feb352du;
        x ^= x >> 15;
        return (static_cast<f32>(x & 0xFFFFu) / 65535.0f * 2.0f - 1.0f) * 45.0f * kRadians;
    };
    return {draw(1), draw(2)};
}

Vector3f StrikeVelocity(const wem::Document& document, const PhysicsTestOptions& test, const Vector3f& direction) {
    return direction * EditSize(document, test.kick);
}

void SymmetricCommit(wem::Document& document, u32 model, const PhysicsViewOptions& view, PhysicsEdit& edit) {
    // An entry that changed nothing holds no capture to compare with: read as
    // one, every record would count as new.
    if (!view.symmetric || model >= document.models.size() || edit.empty())
        return;
    // What the entry added or changed, by id.
    const wem::PhysicsSet& was = edit.before.physics;
    const wem::PhysicsSet& now = document.models[model].physics;
    std::vector<u32> touched;
    const auto differs = [&](const auto& list, const auto& find) {
        for (const auto& record : list) {
            const auto* old = find(record.id);
            if (old == nullptr || wem::ReflectBytes(*old) != wem::ReflectBytes(record))
                touched.push_back(record.id);
        }
    };
    differs(now.bodies, [&](u32 id) { return was.body(id); });
    differs(now.joints, [&](u32 id) { return was.joint(id); });
    if (touched.empty())
        return;
    // Warcraft III's +Y is the figure's left: a character mirrors across XZ.
    PhysicsState before = std::move(edit.before);
    const PhysicsEdit mirrored = MirrorRecords(document, model, touched, wem::skinning::MirrorAxis::Y, nullptr);
    (void)mirrored;
    edit = FinishPhysics(document, model, std::move(before));
}

PhysicsEdit ApplyRangeTo(wem::Document& document, u32 model, std::span<const u32> ids, RangePreset preset) {
    if (model >= document.models.size())
        return {};
    PhysicsState before = CapturePhysics(document, model);
    wem::Model& owner = document.models[model];
    const fit::Figure figure(owner);
    for (const u32 id : ids) {
        const auto found = std::find_if(owner.physics.joints.begin(), owner.physics.joints.end(),
                                        [id](const wem::PhysicsJoint& joint) { return joint.id == id; });
        if (found == owner.physics.joints.end())
            continue;
        const wem::PhysicsBody* a = owner.physics.body(found->bodyA);
        const wem::PhysicsBody* b = owner.physics.body(found->bodyB);
        if (a == nullptr || b == nullptr)
            continue;
        wem::PhysicsJoint joint = *found;
        ApplyRange(joint, figure, *a, *b, preset);
        joint.locked = true;
        *found = joint;
    }
    return FinishPhysics(document, model, std::move(before));
}

void ApplyRange(wem::PhysicsJoint& joint, const fit::Figure& figure, const wem::PhysicsBody& holder,
                const wem::PhysicsBody& held, RangePreset preset, bool chain) {
    if (preset == RangePreset::ByRole) {
        // The kind the role gives, turned to what it moves about where the
        // joint stands; then the role's own range.
        const wem::JointKind kind = fit::KindFor(figure.Role(held.node));
        if (kind != joint.kind)
            fit::ShapeJoint(joint, figure, holder, held, kind, fit::JointOrigin(figure.model, joint));
        preset = RangePreset::Normal;
    }
    const wem::Node& node = figure.tree.nodes[held.node];
    switch (joint.kind) {
    case wem::JointKind::ConeTwist: {
        if (preset == RangePreset::Free) {
            joint.cone = kMaxSwing;
            joint.limitEnabled = false;
            return;
        }
        auto [cone, twist] = fit::ConeTwistFor(node.rig.role, node.rig.limb);
        if (chain)
            cone = 40.0f * fit::kDegree, twist = 20.0f * fit::kDegree;
        const f32 scale = preset == RangePreset::Stiff ? 0.6f : preset == RangePreset::Loose ? 1.5f : 1.0f;
        joint.cone = std::min(cone * scale, kMaxSwing);
        joint.lower = -std::min(twist * scale, kMaxTwist);
        joint.upper = std::min(twist * scale, kMaxTwist);
        joint.limitEnabled = true;
        return;
    }
    case wem::JointKind::Revolute: {
        if (preset == RangePreset::Free) {
            joint.limitEnabled = false;
            return;
        }
        const Vector3f out = fit::BoneOut(figure, holder, held);
        const fit::Hinge normal = fit::HingeOf(figure, holder.node, held.node, out);
        joint.limitEnabled = true;
        joint.lower = normal.lower;
        joint.upper = normal.upper;
        // Counted from straight: the rest bend comes off the closing end.
        const f32 close = preset == RangePreset::Stiff ? 90.0f : preset == RangePreset::Loose ? 165.0f : 0.0f;
        if (close > 0.0f)
            joint.upper = std::max(close * fit::kDegree - fit::RestBend(figure, holder.node, held.node, out),
                                   10.0f * fit::kDegree);
        return;
    }
    default:
        return;
    }
}

BodyState BodyStateOf(const wem::PhysicsBody& body) {
    struct Row {
        BodyState state;
        wem::BodyMotion motion;
        bool simulates;
        bool inherit;
    };
    static constexpr Row kRows[] = {
        {BodyState::Dynamic, wem::BodyMotion::Dynamic, true, false},
        {BodyState::Follows, wem::BodyMotion::Kinematic, false, false},
        {BodyState::Static, wem::BodyMotion::Static, false, false},
        {BodyState::Inherit, wem::BodyMotion::Kinematic, true, true},
    };
    for (const Row& row : kRows)
        if (body.motion == row.motion && body.simulates == row.simulates && body.inheritDynamic == row.inherit)
            return row.state;
    return BodyState::Custom;
}

void SetBodyState(wem::PhysicsBody& body, BodyState state) {
    switch (state) {
    case BodyState::Dynamic:
        body.motion = wem::BodyMotion::Dynamic;
        body.simulates = true;
        body.inheritDynamic = false;
        return;
    case BodyState::Follows:
        body.motion = wem::BodyMotion::Kinematic;
        body.simulates = false;
        body.inheritDynamic = false;
        return;
    case BodyState::Static:
        body.motion = wem::BodyMotion::Static;
        body.simulates = false;
        body.inheritDynamic = false;
        return;
    case BodyState::Inherit:
        body.motion = wem::BodyMotion::Kinematic;
        body.simulates = true;
        body.inheritDynamic = true;
        return;
    default:
        return;
    }
}

bool SwitchesItself(const wem::PhysicsSet& physics, const wem::PhysicsBody& body, wem::Game game) {
    return game == wem::Game::StarCraft && std::none_of(physics.rigs.begin(), physics.rigs.end(), [&](const wem::PhysicsRig& rig) {
               return std::find(rig.bodies.begin(), rig.bodies.end(), body.id) != rig.bodies.end();
           });
}

BodyState BodyStateOf(const wem::PhysicsSet& physics, const wem::PhysicsBody& body, wem::Game game) {
    if (!SwitchesItself(physics, body, game))
        return BodyStateOf(body);
    if (body.motion == wem::BodyMotion::Static)
        return BodyState::Static;
    if (body.inheritDynamic)
        return BodyState::Inherit;
    return body.simulates ? BodyState::Dynamic : BodyState::Follows;
}

void SetBodyState(const wem::PhysicsSet& physics, wem::PhysicsBody& body, BodyState state, wem::Game game) {
    if (!SwitchesItself(physics, body, game)) {
        SetBodyState(body, state);
        return;
    }
    if (state == BodyState::Custom || state == BodyState::Count)
        return;
    if (state == BodyState::Static) {
        SetBodyState(body, state);
        return;
    }
    // Out of Static, as the game creates nearly every body: kinematic.
    if (body.motion == wem::BodyMotion::Static)
        body.motion = wem::BodyMotion::Kinematic;
    body.inheritDynamic = state == BodyState::Inherit;
    if (state != BodyState::Inherit)
        body.simulates = state == BodyState::Dynamic;
}

void RestateMoved(wem::PhysicsSet& after, const wem::PhysicsSet& before, wem::Game game) {
    if (game != wem::Game::StarCraft)
        return;
    for (wem::PhysicsBody& body : after.bodies) {
        const wem::PhysicsBody* was = before.body(body.id);
        if (was == nullptr || SwitchesItself(before, *was, game) == SwitchesItself(after, body, game) ||
            body.motion != was->motion || body.simulates != was->simulates ||
            body.inheritDynamic != was->inheritDynamic)
            continue;
        if (const BodyState state = BodyStateOf(before, *was, game); state != BodyState::Custom)
            SetBodyState(after, body, state, game);
    }
}

namespace {

/// Each body of @p ids changed by @p change, as one entry.
template <class Change>
PhysicsEdit ChangeBodies(wem::Document& document, u32 model, std::span<const u32> ids, Change change) {
    if (model >= document.models.size())
        return {};
    std::vector<wem::PhysicsBody> changed;
    for (const u32 id : ids)
        if (const wem::PhysicsBody* body = document.models[model].physics.body(id)) {
            changed.push_back(*body);
            change(changed.back());
        }
    return SetRecords(document, model, changed, {});
}

} // namespace

PhysicsEdit SetBodiesState(wem::Document& document, u32 model, std::span<const u32> ids, BodyState state) {
    if (model >= document.models.size())
        return {};
    const wem::Game game = wem::GameOf(document.defaultProfile);
    const wem::PhysicsSet& physics = document.models[model].physics;
    return ChangeBodies(document, model, ids,
                        [&](wem::PhysicsBody& body) { SetBodyState(physics, body, state, game); });
}

PhysicsEdit SetBodiesMaterial(wem::Document& document, u32 model, std::span<const u32> ids, u32 preset) {
    return ChangeBodies(document, model, ids, [preset](wem::PhysicsBody& body) { ApplyPreset(body, preset); });
}

PhysicsEdit SetLocked(wem::Document& document, u32 model, std::span<const u32> ids, bool locked) {
    if (model >= document.models.size())
        return {};
    const wem::PhysicsSet& physics = document.models[model].physics;
    std::vector<wem::PhysicsBody> bodies;
    std::vector<wem::PhysicsJoint> joints;
    for (const u32 id : ids) {
        if (const wem::PhysicsBody* body = physics.body(id)) {
            bodies.push_back(*body);
            bodies.back().locked = locked;
        } else if (const wem::PhysicsJoint* joint = physics.joint(id)) {
            joints.push_back(*joint);
            joints.back().locked = locked;
        }
    }
    return SetRecords(document, model, bodies, joints);
}

bool AllLocked(const wem::PhysicsSet& physics, std::span<const u32> ids) {
    bool any = false;
    for (const u32 id : ids) {
        if (const wem::PhysicsBody* body = physics.body(id)) {
            if (!body->locked)
                return false;
            any = true;
        } else if (const wem::PhysicsJoint* joint = physics.joint(id)) {
            if (!joint->locked)
                return false;
            any = true;
        }
    }
    return any;
}

PhysicsEdit SetCollide(wem::Document& document, u32 model, std::span<const u32> ids, bool collide) {
    if (model >= document.models.size())
        return {};
    std::vector<wem::PhysicsJoint> joints;
    for (const u32 id : ids)
        if (const wem::PhysicsJoint* joint = document.models[model].physics.joint(id)) {
            joints.push_back(*joint);
            joints.back().collideConnected = collide;
        }
    return SetRecords(document, model, {}, joints);
}

PhysicsOffers OffersFor(wem::ProfileId profile) {
    PhysicsOffers offers;
    const wem::PhysicsCaps& caps = wem::Profile(profile).physics;
    if (!caps.any())
        return offers;
    offers.jointKinds = caps.jointKinds;
    offers.motors = caps.motors;
    offers.jointBreaking = caps.jointBreaking;
    // A cloth collider means nothing to a format with no cloth.
    offers.planeColliders = caps.planeColliders || !caps.cloth;
    return offers;
}

std::string OfferRefusal(wem::ProfileId profile, const PhysicsEdit& edit) {
    const PhysicsOffers offers = OffersFor(profile);
    const wem::PhysicsSet& was = edit.before.physics;
    std::string what;
    for (const wem::PhysicsJoint& joint : edit.after.physics.joints) {
        const wem::PhysicsJoint* old = was.joint(joint.id);
        if (!offers.Joint(joint.kind) && (old == nullptr || old->kind != joint.kind))
            what = std::string("a ") + wem::ToString(joint.kind) + " joint";
        else if (!offers.motors && joint.motor != wem::JointMotorMode::Off &&
                 (old == nullptr || old->motor == wem::JointMotorMode::Off))
            what = "a joint's motor";
        else if (!offers.jointBreaking && (joint.breakForce != 0.0f || joint.breakTorque != 0.0f) &&
                 (old == nullptr || (old->breakForce == 0.0f && old->breakTorque == 0.0f)))
            what = "a joint's break force";
        if (!what.empty())
            break;
    }
    for (const wem::ClothCollider& collider : edit.after.physics.colliders) {
        const wem::ClothCollider* old = was.collider(collider.id);
        if (what.empty() && !offers.planeColliders && collider.kind == wem::ClothColliderKind::Plane &&
            (old == nullptr || old->kind != wem::ClothColliderKind::Plane))
            what = "a plane cloth collider";
    }
    return what.empty() ? what : std::string(wem::Profile(profile).displayName) + " cannot carry " + what + ".";
}

void MaterialForGame(const wem::Document& document, wem::PhysicsBody& body) {
    if (wem::GameOf(document.defaultProfile) == wem::Game::StarCraft)
        ApplyPreset(body, kFleshPreset);
}

void ApplyPreset(wem::PhysicsBody& body, u32 id) {
    const auto presets = wem::Sc2PhysicsMaterials();
    if (id >= presets.size())
        return;
    const wem::PhysicsMaterialPreset& preset = presets[id];
    for (wem::PhysicsShape& shape : body.shapes)
        shape.material = preset.material;
    body.linearDamping = preset.linearDamping;
    body.angularDamping = preset.angularDamping;
    if (!body.sc2)
        body.sc2 = wem::Sc2BodyExtension{};
    body.sc2->physicsMaterial = id;
}

} // namespace whiteout::flakes::edit
