#include "renderer/profiles/overwatch/ow_physics.h"

#include "renderer/physics/bone_frame.h"

#include "snowball/joint.h"
#include "snowball/polytope.h"
#include "snowball/scene.h"
#include "snowball/shape.h"

#include <whiteout/models/ow/ragdoll.h>
#include <whiteout/models/ow/skeleton.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <numbers>
#include <vector>

namespace whiteout::flakes::renderer::profiles::overwatch {
namespace {

namespace sb = ::snowball;
namespace ow = ::whiteout::models::ow;
using ::whiteout::flakes::renderer::animation::IPoseStage;
using ::whiteout::flakes::renderer::animation::PoseStageContext;
using ::whiteout::flakes::renderer::model::FrameState;

constexpr f32 kGravity = 10.0f; // m/s^2, down Z
constexpr f32 kWater = 1000.0f; // kg/m^3, which densities are in

// The step: one each frame, however long, up to a thirtieth of a second.
constexpr f32 kLongestStep = 1.0f / 30.0f;
constexpr f32 kShortestStep = 0.0001f;
constexpr i32 kVelocityIterations = 5;
constexpr i32 kPositionIterations = 3;

// A clip that moves a body further than this in a frame has jumped, and takes what hangs
// from the body along.
constexpr f32 kJump = 0.5f;
constexpr f32 kJumpTurn = std::numbers::pi_v<f32> * 0.25f;

/// What a rig's bodies are to each other's masks.
constexpr u16 kRigCategory = 4;

sb::Vec4 V(const Vector3f& v, f32 s = 1.0f) {
    return {v.x * s, v.y * s, v.z * s, 0.0f};
}

sb::Vec4 Q(const Quaternion& q) {
    return {q.x, q.y, q.z, q.w};
}

sb::Vec4 Conj(const sb::Vec4& q) {
    return {-q.x, -q.y, -q.z, q.w};
}

f32 Length(const sb::Vec4& v) {
    return std::sqrt(sb::LengthSquared3(v));
}

/// @p b first.
sb::Vec4 Turn(const sb::Vec4& a, const sb::Vec4& b) {
    return sb::QuatNormalize(sb::QuatMultiply(a, b));
}

/// @p b first.
sb::Transform Compose(const sb::Transform& a, const sb::Transform& b) {
    return {Turn(a.rotation, b.rotation), a.position + sb::QuatRotate(a.rotation, b.position)};
}

sb::Transform Inverse(const sb::Transform& a) {
    const sb::Vec4 q = Conj(a.rotation);
    return {q, sb::QuatRotate(q, a.position) * -1.0f};
}

/// The turn from @p a to @p b the short way: its axis, as long as its angle.
sb::Vec4 TurnBetween(const sb::Vec4& a, const sb::Vec4& b) {
    sb::Vec4 q = sb::QuatMultiply(b, Conj(a));
    if (q.w < 0.0f)
        q = q * -1.0f;
    const f32 sine = Length(q);
    if (sine < 1.0e-6f)
        return sb::Vec4{q.x, q.y, q.z, 0.0f} * 2.0f;
    return sb::Vec4{q.x, q.y, q.z, 0.0f} * (2.0f * std::atan2(sine, q.w) / sine);
}

sb::Vec4 Nlerp(const sb::Vec4& a, sb::Vec4 b, f32 t) {
    if (a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w < 0.0f)
        b = b * -1.0f;
    return sb::QuatNormalize(a + (b - a) * t);
}

struct Frame {
    sb::Transform at;
    f32 scale = 1.0f;
};

Frame FrameOf(const Matrix44f& m) {
    const physics::BoneFrame f = physics::DecomposeBone(m);
    return {{Q(f.q), V(f.p)}, f.scale};
}

Matrix44f MatrixOf(const sb::Transform& t) {
    return physics::BoneMatrix({t.rotation.x, t.rotation.y, t.rotation.z, t.rotation.w},
                               {t.position.x, t.position.y, t.position.z});
}

/// What holds the weight of @p body still at @p anchor, in its frame.
f32 HoldingTorque(const sb::Body& body, const sb::Vec4& anchor) {
    if (!(body.mass > 0.0f))
        return 0.0f;
    const f32 trace = body.inertia.c[0].x + body.inertia.c[1].y + body.inertia.c[2].z;
    const f32 gyration = std::sqrt(std::max(trace * body.invMass / 3.0f, 0.0f));
    return kGravity * body.mass * std::max(gyration, Length(anchor - body.localCentre));
}

// ---------------------------------------------------------------------------

/// The bodies of one entity, in a world of their own.
class Rig {
public:
    Rig(const OwRigSource& source, u64 shownParts);

    /// Puts every body where @p pose has its bone.
    void Place(std::span<const Matrix44f> pose);
    /// Has the still pose they were placed in settle.
    void Settle();
    /// @p held has the nodes the clip poses itself, or nothing for none.
    void Advance(std::span<const Matrix44f> pose, std::span<const u8> held, f32 dt);
    /// Moves the bones the simulation has. @p moved says for each node how it was, and
    /// @p isMoved whether.
    void WriteBack(std::vector<Matrix44f>& pose, std::span<const i32> parents,
                   std::vector<Matrix44f>& moved, std::vector<u8>& isMoved) const;
    void Report(const char* when) const;

private:
    struct Body {
        i32 node = 0;
        i32 above = -1; ///< Into bodies_: of the first bone up the skeleton that has one.
        sb::BodyId id = -1;
        bool dynamic = false;
        bool held = false;       ///< A dynamic one that follows the clip for now.
        sb::Transform carried{}; ///< How far this frame's clip took it along.

        bool swings() const {
            return dynamic && !held;
        }
    };

    void AddBody(const ow::Ragdoll& ragdoll, u64 shownParts, u32 bone, const Frame& bind);
    void AddJoint(const ow::RagdollJoint& joint, const OwRigSource& source);

    sb::ShapeStore shapes_; ///< The scene points into it, so the scene goes first.
    sb::Scene scene_{shapes_, sb::Vec4{0.0f, 0.0f, -kGravity, 0.0f}};
    std::vector<Body> bodies_; ///< In the order of their bones: what is above comes first.
    std::vector<i32> bodyOf_;  ///< Per bone; -1 for none.
    usize dynamics_ = 0;
    usize joints_ = 0;
    f32 inherited_ = 0.0f;
    f32 settle_ = 0.0f;
};

Rig::Rig(const OwRigSource& source, u64 shownParts)
    : bodyOf_(source.skeleton->bones.size(), -1),
      inherited_(std::clamp(source.inheritedMotion, 0.0f, 1.0f)),
      settle_(std::clamp(source.settleSeconds, 0.0f, 10.0f)) {
    for (u32 b = 0; b < bodyOf_.size() && b < source.binds.size(); ++b)
        AddBody(*source.ragdoll, shownParts, b, FrameOf(source.binds[b]));
    for (Body& body : bodies_) {
        i32 bone = body.node; // a node here is a bone until the end
        do
            bone = source.skeleton->bones[static_cast<usize>(bone)].parent;
        while (bone >= 0 && bodyOf_[static_cast<usize>(bone)] < 0);
        body.above = bone < 0 ? -1 : bodyOf_[static_cast<usize>(bone)];
    }
    for (const ow::RagdollJoint& joint : source.ragdoll->joints)
        AddJoint(joint, source);
    for (Body& body : bodies_)
        body.node += source.firstNode;
}

void Rig::AddBody(const ow::Ragdoll& ragdoll, u64 shownParts, u32 bone, const Frame& bind) {
    Body body;
    sb::BodyDef def;
    std::vector<sb::FixtureDef> fixtures;
    for (const ow::RagdollShape& shape : ragdoll.shapes) {
        if (shape.bone != bone || (shape.parts & shownParts) == 0 ||
            (shape.partial != ow::BodyMotion::Dynamic &&
             shape.partial != ow::BodyMotion::Kinematic))
            continue;
        sb::FixtureDef fixture;
        const f32 s = bind.scale;
        switch (shape.form) {
        case ow::RagdollShape::Form::Sphere:
            fixture.shape = shapes_.Add(sb::Sphere{V(shape.a, s), shape.radius * s});
            break;
        case ow::RagdollShape::Form::Capsule:
            fixture.shape = shapes_.Add(sb::Capsule{V(shape.a, s), V(shape.b, s), shape.radius * s});
            break;
        case ow::RagdollShape::Form::Hull: {
            std::vector<sb::Vec4> points;
            for (const Vector3f& point : shape.points)
                points.push_back(V(point, s));
            sb::Polytope hull = sb::MakePolytope(points);
            if (!(hull.volume > 0.0f))
                continue;
            fixture.shape = shapes_.Add(std::move(hull));
            break;
        }
        }
        if (fixtures.empty()) { // One bone's shapes agree on these, but for three bones' gravity.
            body.dynamic = shape.partial == ow::BodyMotion::Dynamic;
            def.gravityScale = shape.gravityScale;
        }
        fixture.density = shape.density * kWater;
        fixture.friction = shape.friction;
        fixture.restitution = shape.restitution;
        fixture.rollingResistance = shape.rollingResistance;
        fixture.softContactHertz = shape.contactHertz;
        fixture.softContactDampingRatio = shape.contactDamping;
        fixture.filter.categoryBits = kRigCategory;
        fixture.filter.includeMask = shape.collides ? kRigCategory : u16{0};
        fixtures.push_back(fixture);
    }
    if (fixtures.empty())
        return;
    def.type = body.dynamic ? sb::BodyType::Dynamic : sb::BodyType::Kinematic;
    def.position = bind.at.position;
    def.rotation = bind.at.rotation;
    def.gyroscopic = true;
    body.id = scene_.AddBody(def);
    for (const sb::FixtureDef& fixture : fixtures)
        scene_.AddFixture(body.id, fixture);
    body.node = static_cast<i32>(bone);
    dynamics_ += body.dynamic ? 1 : 0;
    bodyOf_[bone] = static_cast<i32>(bodies_.size());
    bodies_.push_back(body);
}

void Rig::AddJoint(const ow::RagdollJoint& joint, const OwRigSource& source) {
    using Kind = ow::RagdollJoint::Kind;
    if (joint.child >= bodyOf_.size() || joint.parent >= bodyOf_.size() || bodyOf_[joint.child] < 0)
        return;
    i32 up = static_cast<i32>(joint.parent);
    while (up >= 0 && bodyOf_[static_cast<usize>(up)] < 0 && joint.kind != Kind::Distance)
        up = source.skeleton->bones[static_cast<usize>(up)].parent;
    if (up < 0 || bodyOf_[static_cast<usize>(up)] < 0)
        return;
    const Body& a = bodies_[static_cast<usize>(bodyOf_[static_cast<usize>(up)])];
    const Body& b = bodies_[static_cast<usize>(bodyOf_[joint.child])];
    if (a.id == b.id || (!a.dynamic && !b.dynamic))
        return;

    const Frame parent = FrameOf(source.binds[static_cast<usize>(up)]);
    const Frame child = FrameOf(source.binds[joint.child]);
    const sb::Transform toParent = Inverse(parent.at);
    sb::JointDef def;
    def.bodyA = a.id;
    def.bodyB = b.id;
    def.collideConnected = joint.collide;
    def.localAnchorB = V(joint.pivot, child.scale);
    const sb::Vec4 anchor =
        child.at.position + sb::QuatRotate(child.at.rotation, def.localAnchorB);
    def.localAnchorA = toParent.position + sb::QuatRotate(toParent.rotation, anchor);
    const sb::Vec4 frame = Turn(child.at.rotation, Q(joint.frame)); // at rest, for both
    def.localFrameB = Q(joint.frame);
    def.localFrameA = Turn(toParent.rotation, frame);
    def.lower = std::min(joint.lower, joint.upper);
    def.upper = std::max(joint.lower, joint.upper);
    def.enableLimit = joint.limited;

    const f32 torque = joint.friction * HoldingTorque(scene_.Get(b.id), def.localAnchorB);
    if (joint.motor == ow::RagdollJoint::Motor::Spring) {
        def.motorMode = sb::MotorMode::Spring;
        def.motorHertz = joint.motorHertz;
        def.motorDampingRatio = joint.motorDamping;
    } else if (joint.motor == ow::RagdollJoint::Motor::Friction) {
        def.motorMode = sb::MotorMode::Velocity;
        def.maxMotorTorque = torque;
    }

    switch (joint.kind) {
    case Kind::Spherical:
        def.kind = sb::JointKind::Spherical;
        def.frictionTorque = torque;
        break;
    case Kind::Shoulder: {
        def.kind = sb::JointKind::Shoulder;
        def.coneAngle = joint.coneAngle;
        // The parent's side is turned to where the cone leans.
        const f32 out = std::sin(joint.coneTilt);
        const sb::Vec4 lean =
            sb::QuatRotate(frame, {out * std::cos(joint.coneAzimuth), out * std::sin(joint.coneAzimuth),
                                   std::cos(joint.coneTilt), 0.0f});
        const sb::Vec4 z = sb::QuatRotate(frame, {0.0f, 0.0f, 1.0f, 0.0f});
        const sb::Vec4 arc{z.y * lean.z - z.z * lean.y, z.z * lean.x - z.x * lean.z,
                           z.x * lean.y - z.y * lean.x,
                           1.0f + z.x * lean.x + z.y * lean.y + z.z * lean.z};
        if (arc.w > 1.0e-4f)
            def.localFrameA = Turn(toParent.rotation, Turn(sb::QuatNormalize(arc), frame));
        break;
    }
    case Kind::Revolute:
        def.kind = sb::JointKind::Revolute;
        break;
    case Kind::Weld:
        def.kind = sb::JointKind::Weld;
        def.angularHertz = joint.angularHertz;
        def.angularDampingRatio = joint.angularDamping;
        def.linearHertz = joint.linearHertz;
        def.linearDampingRatio = joint.linearDamping;
        break;
    case Kind::Prismatic:
        def.kind = sb::JointKind::Prismatic;
        def.maxMotorTorque = joint.friction * kGravity * scene_.Get(b.id).mass;
        break;
    case Kind::Empty:
        def.kind = sb::JointKind::Empty;
        break;
    case Kind::Distance:
        def.kind = sb::JointKind::Distance;
        def.localAnchorA = V(joint.pivot, parent.scale);
        def.localAnchorB = V(joint.childPivot, child.scale);
        def.minLength = joint.minLength;
        def.maxLength = joint.maxLength;
        def.hertz = joint.hertz;
        def.dampingRatio = joint.damping;
        break;
    }
    const sb::JointId id = scene_.AddJoint(def);
    if (id < 0)
        return;
    ++joints_;
    if (def.motorMode == sb::MotorMode::Spring)
        scene_.SetJointSpringTarget(id, parent.at.rotation, child.at.rotation);
}

void Rig::Place(std::span<const Matrix44f> pose) {
    for (const Body& body : bodies_) {
        scene_.SetTransform(body.id, FrameOf(pose[static_cast<usize>(body.node)]).at);
        scene_.SetLinearVelocity(body.id, {});
        scene_.SetAngularVelocity(body.id, {});
    }
}

void Rig::Settle() {
    constexpr f32 kStep = 1.0f / 30.0f;
    f32 quiet = 0.0f;
    for (i32 left = static_cast<i32>(std::ceil(settle_ / kStep)); left > 0 && quiet < sb::kTimeToSleep;
         --left) {
        scene_.Step(kStep, kVelocityIterations, kPositionIterations);
        const bool still = std::ranges::all_of(bodies_, [&](const Body& body) {
            return !body.dynamic || scene_.Get(body.id).IsQuiet();
        });
        quiet = still ? quiet + kStep : 0.0f;
    }
}

void Rig::Advance(std::span<const Matrix44f> pose, std::span<const u8> held, f32 dt) {
    dt = std::min(dt, kLongestStep);
    const bool steps = dt >= kShortestStep;
    for (Body& body : bodies_) {
        const usize node = static_cast<usize>(body.node);
        if (const bool holds = body.dynamic && node < held.size() && held[node];
            holds != body.held) {
            body.held = holds;
            scene_.SetBodyType(body.id, holds ? sb::BodyType::Kinematic : sb::BodyType::Dynamic);
        }
        const sb::Body& now = scene_.Get(body.id);
        if (body.swings()) {
            // Along with what it hangs from, whose clip is not to shake it by that share.
            body.carried = body.above < 0 ? sb::Transform{}
                                          : bodies_[static_cast<usize>(body.above)].carried;
            const sb::Transform next = Compose(body.carried, now.transform);
            scene_.SetTransform(body.id, next);
            continue;
        }
        const sb::Transform target = FrameOf(pose[node]).at;
        const sb::Vec4 centre = now.localCentre, from = now.worldCentre;
        const sb::Vec4 to = target.position + sb::QuatRotate(target.rotation, centre);
        const bool jumps = Length(to - from) > kJump ||
                           Length(TurnBetween(now.transform.rotation, target.rotation)) > kJumpTurn;
        const f32 share = jumps || body.held ? 1.0f : steps ? inherited_ : 0.0f;

        const sb::Transform was = now.transform;
        sb::Transform next;
        next.rotation = Nlerp(was.rotation, target.rotation, share);
        const sb::Vec4 nextCentre = from + (to - from) * share;
        next.position = nextCentre - sb::QuatRotate(next.rotation, centre);
        body.carried = Compose(next, Inverse(was));
        scene_.SetTransform(body.id, next);
        if (steps) {
            scene_.SetLinearVelocity(body.id, (to - nextCentre) * (1.0f / dt));
            scene_.SetAngularVelocity(body.id,
                                      TurnBetween(next.rotation, target.rotation) * (1.0f / dt));
        }
    }
    if (steps)
        scene_.Step(dt, kVelocityIterations, kPositionIterations);
}

void Rig::WriteBack(std::vector<Matrix44f>& pose, std::span<const i32> parents,
                    std::vector<Matrix44f>& moved, std::vector<u8>& isMoved) const {
    if (bodies_.empty())
        return;
    const usize first = static_cast<usize>(bodies_.front().node);
    moved.resize(pose.size());
    isMoved.assign(pose.size(), 0);
    // Under a body that swings everything goes with it, down to the next body.
    usize next = 0;
    for (usize n = first; n < pose.size(); ++n) {
        const Body* body = nullptr;
        if (next < bodies_.size() && static_cast<usize>(bodies_[next].node) == n)
            body = &bodies_[next++];
        const Frame clip = body ? FrameOf(pose[n]) : Frame{};
        if (body && body->swings() && clip.scale > 0.0f) {
            moved[n] = MatrixOf(Compose(scene_.Get(body->id).transform, Inverse(clip.at)));
            isMoved[n] = 1;
        } else if (const i32 parent = parents[n];
                   parent >= 0 && isMoved[static_cast<usize>(parent)] && (!body || body->swings())) {
            moved[n] = moved[static_cast<usize>(parent)];
            isMoved[n] = 1;
        }
        if (isMoved[n])
            pose[n] = pose[n] * moved[n];
    }
}

void Rig::Report(const char* when) const {
    f32 fastest = 0.0f, furthest = 0.0f;
    bool finite = true;
    usize held = 0;
    for (const Body& body : bodies_) {
        held += body.held ? 1 : 0;
        if (!body.swings())
            continue;
        const sb::Body& now = scene_.Get(body.id);
        finite = finite && std::isfinite(Length(now.transform.position));
        fastest = std::max(fastest, Length(now.linearVelocity));
        if (body.above >= 0)
            furthest = std::max(
                furthest, Length(now.transform.position -
                                 scene_.Get(bodies_[static_cast<usize>(body.above)].id).transform.position));
    }
    std::fprintf(stderr,
                 "[phys] ow %s: bodies=%zu dyn=%zu held=%zu joints=%zu fastest=%.3f m/s from-above=%.3f m "
                 "contacts=%d finite=%d\n",
                 when, bodies_.size(), dynamics_, held, joints_, fastest, furthest, scene_.ContactCount(),
                 finite ? 1 : 0);
}

/// Claims nothing: a bone the simulation has is still posed first, for what hangs under it.
class OwPhysicsStage final : public IPoseStage {
public:
    explicit OwPhysicsStage(std::vector<OwRigSource> sources) {
        for (OwRigSource& source : sources)
            entities_.push_back({std::move(source)});
    }

    void Run(FrameState& fs, const PoseStageContext& ctx) override {
        std::vector<Matrix44f>& pose = fs.boneWorldMatrices;
        if (pose.empty() || ctx.nodeParents.size() != pose.size())
            return;
        const f32 dt = static_cast<f32>(ctx.frameDtMs) * 0.001f;
        const bool report = std::getenv("WDX_PHYSICS_DEBUG") != nullptr && frame_ % 200 == 0;
        // What a rig hangs from may be on another's: the body's come first.
        for (Entity& entity : entities_) {
            const u64 shown = entity.source.shownParts ? entity.source.shownParts() : ~u64{0};
            const bool fresh = !entity.rig || entity.shown != shown;
            if (fresh) {
                entity.rig = std::make_unique<Rig>(entity.source, shown);
                entity.shown = shown;
                entity.rig->Place(pose);
                entity.rig->Settle();
            } else {
                entity.rig->Advance(pose, fs.heldNodes, dt);
            }
            entity.rig->WriteBack(pose, ctx.nodeParents, moved_, isMoved_);
            if (report || (fresh && std::getenv("WDX_PHYSICS_DEBUG")))
                entity.rig->Report(fresh ? "start" : "runs");
        }
        ++frame_;
    }

    /// The model is all there is to a rig.
    bool NeedsHostInputs() const override {
        return false;
    }

private:
    struct Entity {
        OwRigSource source;
        std::unique_ptr<Rig> rig; ///< For the parts in @ref shown.
        u64 shown = 0;
    };
    std::vector<Entity> entities_;
    std::vector<Matrix44f> moved_;
    std::vector<u8> isMoved_;
    u64 frame_ = 0;
};

} // namespace

std::unique_ptr<IPoseStage> CreateOwPhysicsStage(std::vector<OwRigSource> sources) {
    std::erase_if(sources, [](const OwRigSource& source) {
        return !source.ragdoll || !source.skeleton || !source.ragdoll->hasPartial();
    });
    return sources.empty() ? nullptr : std::make_unique<OwPhysicsStage>(std::move(sources));
}

} // namespace whiteout::flakes::renderer::profiles::overwatch
