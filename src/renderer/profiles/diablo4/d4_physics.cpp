#include "renderer/profiles/diablo4/d4_physics.h"

#include "renderer/physics/ground_plane.h"
#include "renderer/physics/rig_settle.h"
#include "renderer/physics/bone_frame.h"

#include "snowball/joint.h"
#include "snowball/polytope.h"
#include "snowball/scene.h"
#include "snowball/shape.h"

#include <whiteout/sno/d4/appearance.h>
#include <whiteout/sno/d4/effect.h>
#include <whiteout/sno/d4/physics.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <numbers>
#include <vector>

namespace whiteout::flakes::renderer::profiles::diablo4 {
namespace {

namespace sb = ::snowball;
namespace d4 = ::whiteout::sno::d4;
using ::whiteout::flakes::renderer::animation::IPoseStage;
using ::whiteout::flakes::renderer::animation::PoseStageContext;
using ::whiteout::flakes::renderer::model::FrameState;

/// Every physics world's `dmWorldDef`, Z up.
constexpr f32 kGravityZ = -9.8f;

/// @name The step: one 1/60 s step per game tick, 8 velocity and 2 position iterations.
/// The accumulator's caps are the D3 stage's, for a viewer frame that stalls.
/// @{
constexpr f32 kSubStep = 1.0f / 60.0f;
constexpr i32 kMaxSubSteps = 3;
constexpr f32 kMaxAccumulator = 0.05f;
constexpr i32 kVelocityIterations = 8;
constexpr i32 kPositionIterations = 2;
/// @}

/// @name `DmEntity_CreateShapeFixture`'s floors and refusals
/// @{
constexpr f32 kMinRadius = 0.01f;
constexpr f32 kMinAuthoredRadius = 1.0e-6f;
constexpr f32 kMinCapsuleLengthSq = 1.0e-6f;
constexpr f32 kMinPolytopeVolume = 1.25e-7f;
constexpr f32 kMinDensity = 1.0e-6f;
/// @}

/// A spring motor needs at least this holding torque.
constexpr f32 kMinMotorTorque = 1.19e-7f;
/// The friction a timed joint's spherical replacement is built with.
constexpr f32 kTimedJointFriction = 1000.0f;

/// @name `RagdollCtrl_EvalBone`'s anchor snap
/// @{
constexpr f32 kSnapDistance = 0.67f;
constexpr f32 kSnapAngle = std::numbers::pi_v<f32> * 0.5f;
constexpr f32 kSnapAge = 1.0f / 15.0f;
/// @}

/// @name Collision filters (RIGID_SPEC §2.4)
/// @{
constexpr u16 kLiveCategory = 2;
constexpr u16 kDeathCategory = 4;
constexpr u16 kForcedMask = 0x4000;
constexpr u16 kDeathMaskKeep = 0xBFAF;
/// The ground's category. Every rig's mask has 0x4000 forced on, which only
/// makes sense as the world under it; bit 0 is Domino's default.
constexpr u16 kGroundCategory = 0x4001;
/// @}

/// `q ⊗ C` on a revolute's and a shoulder's frames: D3's two constants, unchanged.
constexpr sb::Vec4 kRevolutePreRotation{0.5f, 0.5f, 0.5f, 0.5f};
constexpr sb::Vec4 kShoulderPreRotation{-0.5f, -0.5f, -0.5f, 0.5f};

/// @name Flags read from the data
/// @{
constexpr u32 kStructureDeath = 0x2;
constexpr u32 kStructureLive = 0x4;
constexpr u32 kStructureBreakable = 0x10;
constexpr u32 kAppearanceKeepUncorrected = 0x20000;  ///< dynamic bones not moved with their anchor
constexpr u32 kAppearanceBigBudget = 0x20000000;     ///< 128 bodies, not 64
constexpr u32 kAppearanceKeepAnimated = 0x40000000;  ///< unbodied bones keep the animation
constexpr u32 kPhysicsNoSleep = 0x2;
constexpr u32 kPhysicsSelfCollide = 0x20000;
/// @}

enum class Rig { None, Live, Death };

/// `Phys_MaterialDensity`: kg/m^3 by `eMaterial`, whose names are unknown.
f32 MaterialDensity(i32 material) {
    switch (material) {
    case 1: case 9: case 10: return 7870.0f;
    case 2: case 8: case 11: case 12: return 500.0f;
    case 6: case 7: case 13: case 14: return 2739.0f;
    case 24: return 1600.0f;
    case 20: return 7870.0f * 0.271f;
    case 21: return 500.0f * 0.271f;
    case 22: return 2739.0f * 0.271f;
    case 23: return 1600.0f * 0.271f;
    default: return 1000.0f;
    }
}

/// Both builders read level 0: kind 3 always, and kind 1 at the high physics quality.
bool UsedShape(const d4::CollisionShape& s) {
    return (s.flags & 0x40u) == 0 && s.degrade == 0;
}

bool HasUsedShape(const d4::Bone& bone) {
    return std::any_of(bone.shapes.begin(), bone.shapes.end(), UsedShape);
}

bool IsAnchor(const d4::Bone& bone) {
    return std::any_of(bone.shapes.begin(), bone.shapes.end(),
                       [](const d4::CollisionShape& s) { return UsedShape(s) && (s.flags & 1u) != 0; });
}

bool Weighs(const d4::Bone& bone) {
    return std::any_of(bone.shapes.begin(), bone.shapes.end(),
                       [](const d4::CollisionShape& s) { return UsedShape(s) && s.densityFactor > 0.0f; });
}

i32 BodyBudget(const d4::Appearance& app) {
    return (app.flags & kAppearanceBigBudget) != 0 ? 128 : 64;
}

/// The nearest ancestor of @p bone with a body, -1 for none. @p bodied is per bone.
template <typename Bodied>
i32 BodiedAncestor(const d4::Skeleton& sk, std::size_t bone, const Bodied& bodied) {
    i32 p = sk.bones[bone].parent;
    for (std::size_t guard = 0; p >= 0 && static_cast<std::size_t>(p) < bone && guard < sk.bones.size(); ++guard) {
        if (bodied(static_cast<std::size_t>(p)))
            return p;
        p = sk.bones[static_cast<std::size_t>(p)].parent;
    }
    return -1;
}

/// The body @p bone gets under @p rig, or false for none, given its ancestors'.
/// @p dynamic says whether a bone already bodied is dynamic.
template <typename Bodied, typename Dynamic>
bool BodyTypeOf(const d4::Appearance& app, std::size_t b, Rig rig, const Bodied& bodied, const Dynamic& dynamic,
                sb::BodyType& type, i32& ancestor) {
    const d4::Bone& bone = app.skeleton.bones[b];
    ancestor = -1;
    if (bone.cloth || !HasUsedShape(bone))
        return false;
    if (rig == Rig::Death) {
        ancestor = BodiedAncestor(app.skeleton, b, bodied);
        type = Weighs(bone) ? sb::BodyType::Dynamic : sb::BodyType::Static;
        return true;
    }
    // Kind 3: a sub-appearance's bone is built only for its own slot, and only slot 0 is.
    if ((bone.flags & 2u) != 0)
        return false;
    if (IsAnchor(bone)) {
        type = sb::BodyType::Kinematic;
        return true;
    }
    ancestor = BodiedAncestor(app.skeleton, b, bodied);
    if (ancestor < 0 || bone.constraints.empty())
        return false;
    if ((bone.constraints[0].flags & 0x10u) == 0 && !dynamic(static_cast<std::size_t>(ancestor)))
        return false;
    type = sb::BodyType::Dynamic;
    return true;
}

/// Whether @p rig would hold a dynamic body, by the build's own rule.
bool PlansDynamicBody(const d4::Appearance& app, Rig rig) {
    const std::size_t n = app.skeleton.bones.size();
    std::vector<i8> plan(n, -1);
    const auto bodied = [&](std::size_t p) { return plan[p] >= 0; };
    const auto dynamic = [&](std::size_t p) { return plan[p] == static_cast<i8>(sb::BodyType::Dynamic); };
    i32 count = 0;
    bool any = false;
    for (std::size_t b = 0; b < n && count < BodyBudget(app); ++b) {
        sb::BodyType type{};
        i32 ancestor = -1;
        if (!BodyTypeOf(app, b, rig, bodied, dynamic, type, ancestor))
            continue;
        plan[b] = static_cast<i8>(type);
        any = any || type == sb::BodyType::Dynamic;
        ++count;
    }
    return any;
}

sb::Vec4 V(const Vector3f& v, f32 s = 1.0f) {
    return sb::Vec4{v.x * s, v.y * s, v.z * s, 0.0f};
}

sb::Vec4 Q(const Quaternion& q) {
    return sb::Vec4{q.x, q.y, q.z, q.w};
}

sb::Vec4 Conj(const sb::Vec4& q) {
    return sb::Vec4{-q.x, -q.y, -q.z, q.w};
}

f32 Dot4(const sb::Vec4& a, const sb::Vec4& b) {
    return a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w;
}

f32 Length3(const sb::Vec4& v) {
    return std::sqrt(sb::LengthSquared3(v));
}

struct Frame {
    sb::Transform xf;
    f32 scale = 1.0f;
};

Frame FrameOf(const Matrix44f& m) {
    const physics::BoneFrame f = physics::DecomposeBone(m);
    return Frame{sb::Transform{Q(f.q), V(f.p)}, f.scale};
}

Matrix44f MatrixOf(const sb::Transform& xf, f32 scale) {
    const sb::Vec4& q = xf.rotation;
    return physics::BoneMatrix(Quaternion{q.x, q.y, q.z, q.w}, Vector3f{xf.position.x, xf.position.y, xf.position.z}, scale);
}

/// @p a toward @p b by @p t: positions lerped, rotations nlerped the short way.
sb::Transform Blend(const sb::Transform& a, const sb::Transform& b, f32 t) {
    sb::Transform out;
    out.position = a.position + (b.position - a.position) * t;
    const sb::Vec4 to = Dot4(a.rotation, b.rotation) < 0.0f ? b.rotation * -1.0f : b.rotation;
    out.rotation = sb::QuatNormalize(a.rotation + (to - a.rotation) * t);
    return out;
}

/// `a ∘ b`: @p b first.
sb::Transform Compose(const sb::Transform& a, const sb::Transform& b) {
    return sb::Transform{sb::QuatNormalize(sb::QuatMultiply(a.rotation, b.rotation)),
                         a.position + sb::QuatRotate(a.rotation, b.position)};
}

sb::Transform Inverse(const sb::Transform& a) {
    const sb::Vec4 q = Conj(a.rotation);
    return sb::Transform{q, sb::QuatRotate(q, a.position) * -1.0f};
}

/// `w = 2 dq ⊗ conj(q)`: the angular velocity that turns @p q by @p dq in unit time.
sb::Vec4 AngularOf(const sb::Vec4& dq, const sb::Vec4& q) {
    const sb::Vec4 w = sb::QuatMultiply(dq, Conj(q));
    return sb::Vec4{2.0f * w.x, 2.0f * w.y, 2.0f * w.z, 0.0f};
}

/// `max(radius of gyration, lever) * weight`: what a joint on @p body may hold.
f32 HoldingTorque(const sb::Body& body, const sb::Vec4& anchor) {
    if (!(body.mass > 0.0f))
        return 0.0f;
    const f32 trace = body.inertia.c[0].x + body.inertia.c[1].y + body.inertia.c[2].z;
    const f32 gyration = std::sqrt((std::max)(trace * body.invMass / 3.0f, 0.0f));
    const f32 lever = Length3(anchor - body.localCentre);
    return (std::max)(gyration, lever) * -kGravityZ * body.mass;
}

/// `Phys_CreateConstraintJoint`, false for a type that builds none.
bool MakeJointDef(const d4::Constraint& c, sb::BodyId bodyA, sb::BodyId bodyB, f32 torque, sb::JointDef& def) {
    def = sb::JointDef{};
    def.bodyA = bodyA;
    def.bodyB = bodyB;
    def.collideConnected = (c.flags & 1u) != 0;
    def.localAnchorA = V(c.frame1.translation);
    def.localAnchorB = V(c.frame2.translation);
    const sb::Vec4 q1 = Q(c.frame1.q);
    const sb::Vec4 q2 = Q(c.frame2.q);
    const bool spring = c.motor != 0 && torque > kMinMotorTorque;

    switch (c.type) {
    case 0:
        def.kind = sb::JointKind::Revolute;
        def.localFrameA = sb::QuatMultiply(q1, kRevolutePreRotation);
        def.localFrameB = sb::QuatMultiply(q2, kRevolutePreRotation);
        def.enableLimit = (c.flags & 2u) != 0;
        def.lower = (std::min)(c.revoluteLow, c.revoluteHigh);
        def.upper = (std::max)(c.revoluteLow, c.revoluteHigh);
        break;
    case 1:
        def.kind = sb::JointKind::Shoulder;
        def.localFrameA = sb::QuatMultiply(q1, kShoulderPreRotation);
        def.localFrameB = sb::QuatMultiply(q2, kShoulderPreRotation);
        def.coneAngle = c.coneAngle;
        def.lower = c.twistLow;
        def.upper = c.twistHigh;
        def.enableLimit = true;
        break;
    case 2:
        def.kind = sb::JointKind::Spherical;
        def.frictionTorque = torque * c.friction;
        return true;
    case 3:
        def.kind = sb::JointKind::Weld;
        def.localFrameA = q1;
        def.localFrameB = q2;
        // Rigid unless authored: the default vector is (0, 0, 0.7, 0.7), hertz first.
        def.angularDampingRatio = 0.7f;
        def.linearDampingRatio = 0.7f;
        if (c.angularHertz > 0.0f) {
            def.angularHertz = c.angularHertz;
            def.angularDampingRatio = c.angularDampingRatio;
        } else if (c.compliance > 0.0f) {
            def.angularHertz = (std::max)(1.0f - c.compliance, 0.0f) * 15.0f + 1.0f;
            def.angularDampingRatio = 0.9f;
        }
        if (c.linearHertz > 0.0f) {
            def.linearHertz = c.linearHertz;
            def.linearDampingRatio = c.linearDampingRatio;
        }
        return true;
    default:
        return false;
    }
    // Revolute and shoulder: an unclamped 1 Hz spring toward the joint's rest, which the
    // live rig moves onto the animation every frame.
    if (spring) {
        def.motorMode = sb::MotorMode::Spring;
        def.motorHertz = 1.0f;
        def.motorDampingRatio = c.motorDampingRatio;
    }
    return true;
}

/// The cooked `dmPolytopeData` as Snowball's polytope, scaled as the fixture is.
bool CookedPolytope(const d4::Polytope& in, f32 scale, sb::Polytope& out) {
    if (!std::isfinite(in.volume) || in.volume < kMinPolytopeVolume)
        return false;
    const std::size_t nv = in.vertices.size(), nf = in.planes.size(), ne = in.subEdges.size();
    if (nv < 4 || nf < 4 || ne < 6 || in.faceSubEdges.size() != nf)
        return false;
    out = sb::Polytope{};
    out.hull.vertices.reserve(nv);
    for (const Vector3f& v : in.vertices)
        out.hull.vertices.push_back(V(v));
    out.hull.faces.reserve(nf);
    for (std::size_t f = 0; f < nf; ++f) {
        if (in.faceSubEdges[f] >= ne)
            return false;
        const Vector4f& pl = in.planes[f];
        out.hull.faces.push_back(sb::HullFace{in.faceSubEdges[f], sb::Vec4{pl.x, pl.y, pl.z, 0.0f}, pl.w});
    }
    out.hull.edges.reserve(ne);
    for (std::size_t i = 0; i < ne; ++i) {
        const d4::Polytope::SubEdge& e = in.subEdges[i];
        const i32 twin = static_cast<i32>(i) + e.twinOffset;
        if (twin < 0 || static_cast<std::size_t>(twin) >= ne || e.tail >= nv || e.left >= nf || e.next >= ne)
            return false;
        out.hull.edges.push_back(sb::HalfEdge{e.tail, twin, e.left, e.next});
    }
    out.volume = in.volume;
    out.centroid = V(in.centroid);
    sb::ScalePolytope(out, scale);
    return std::isfinite(out.volume) && out.volume > 0.0f;
}

// ---------------------------------------------------------------------------

/// Claims nothing: the live rig writes over the animation each frame and needs it under the
/// bones it moves, and the death ragdoll writes every bone of the appearance.
class D4PhysicsStage final : public IPoseStage {
public:
    D4PhysicsStage(D4RigSource source, std::shared_ptr<D4PhysicsControl> control)
        : src_(std::move(source)), control_(std::move(control)),
          hasLive_(D4HasLiveRig(src_)), hasDeath_(D4HasDeathRagdoll(src_)) {}

    ~D4PhysicsStage() override {
        Teardown();
    }

    void Run(FrameState& fs, const PoseStageContext& ctx) override;

    /// The model and the grid describe the whole rig.
    bool NeedsHostInputs() const override {
        return false;
    }

    D4PhysicsControl* Control() const {
        return control_.get();
    }

private:
    struct Link {
        i32 bone = -1;
        i32 node = -1;
        sb::BodyId body = -1;
        sb::BodyType type = sb::BodyType::Dynamic;
        i32 ancestor = -1; ///< Link index of the nearest bodied ancestor
        i32 anchor = -1;   ///< Link index of the kinematic anchor this hangs from
        /// `ConstraintParameters` +172 (`unk_5cad7b9`): the live rig's physics share.
        f32 weight = 1.0f;
        f32 velocityFactor = 0.0f; ///< Mean `flVelocityFactor` of the used shapes
        f32 scale = 1.0f;
        sb::Transform prev{};
        sb::Vec4 seedPos{}; ///< Where it was built, for the debug line
    };
    struct JointRec {
        sb::JointId id = -1;
        i32 linkA = -1, linkB = -1;
        sb::JointKind kind = sb::JointKind::Spherical;
        f32 friction = 0.0f;
        f32 duration = 0.0f;
        f32 timer = 0.0f;
        bool spring = false;
    };

    Rig Wanted() const;
    void Build(Rig rig, const std::vector<Matrix44f>& pose, const std::vector<Matrix44f>* previous, f32 dt);
    bool AddLink(std::size_t bone, sb::BodyType type, i32 ancestor, const std::vector<Matrix44f>& pose,
                 const d4::Physics& phys, const sb::Filter& filter);
    int AddFixtures(const d4::Bone& bone, sb::BodyId body, f32 scale, const d4::Physics& phys,
                    const sb::Filter& filter, f32& velocityFactor);
    void AddJoint(const d4::Constraint& c, i32 linkA, i32 linkB);
    void StartVelocities(const std::vector<Matrix44f>& pose, const std::vector<Matrix44f>& previous, f32 dt);
    void DriveAnchors(f32 dt);
    void FollowAnimation();
    void ExpireTimedJoints(f32 dt);
    void WriteBack(FrameState& fs, const PoseStageContext& ctx);
    void Teardown();

    sb::Transform Animated(const Link& l) const {
        return FrameOf(animated_[static_cast<std::size_t>(l.node)]).xf;
    }

    D4RigSource src_;
    std::shared_ptr<D4PhysicsControl> control_;
    bool hasLive_ = false;
    bool hasDeath_ = false;

    Rig rig_ = Rig::None;
    bool built_ = false;
    const d4::Physics* phys_ = nullptr;
    /// The scene points into the store, so the scene goes first.
    std::unique_ptr<sb::ShapeStore> shapes_;
    std::unique_ptr<sb::Scene> scene_;
    std::vector<Link> links_;
    std::vector<i32> linkOfBone_;
    std::vector<JointRec> joints_;
    std::vector<i32> linkOfNode_;
    std::vector<i32> boneOfNode_;
    std::vector<Matrix44f> animated_;
    std::vector<Matrix44f> previous_;
    std::vector<u8> written_;
    f32 accumulator_ = 0.0f;
    f32 alpha_ = 1.0f;
    f32 age_ = 0.0f;
    int debugFrame_ = 0;
};

Rig D4PhysicsStage::Wanted() const {
    if (control_ && control_->simulating && hasDeath_)
        return Rig::Death;
    return hasLive_ ? Rig::Live : Rig::None;
}

void D4PhysicsStage::Teardown() {
    scene_.reset();
    shapes_.reset();
    links_.clear();
    joints_.clear();
    linkOfBone_.clear();
    phys_ = nullptr;
    accumulator_ = 0.0f;
    alpha_ = 1.0f;
    age_ = 0.0f;
}

int D4PhysicsStage::AddFixtures(const d4::Bone& bone, sb::BodyId body, f32 s, const d4::Physics& phys,
                                const sb::Filter& filter, f32& velocityFactor) {
    int made = 0;
    int used = 0;
    velocityFactor = 0.0f;
    for (const d4::CollisionShape& shape : bone.shapes) {
        if (!UsedShape(shape))
            continue;
        velocityFactor += shape.velocityFactor;
        ++used;

        sb::FixtureDef def;
        switch (shape.type) {
        case 0:
            if (shape.radius < kMinAuthoredRadius)
                continue;
            def.shape = shapes_->Add(sb::Sphere{V(shape.p1, s), (std::max)(s * shape.radius, kMinRadius)});
            break;
        case 1: {
            const sb::Vec4 d = V(shape.p1) - V(shape.p2);
            if (shape.radius < kMinAuthoredRadius || sb::LengthSquared3(d) < kMinCapsuleLengthSq)
                continue;
            def.shape = shapes_->Add(
                sb::Capsule{V(shape.p1, s), V(shape.p2, s), (std::max)(s * shape.radius, kMinRadius)});
            break;
        }
        case 2: {
            if (shape.polytopes.empty())
                continue;
            sb::Polytope poly;
            if (!CookedPolytope(shape.polytopes[0], s, poly))
                continue;
            def.shape = shapes_->Add(std::move(poly));
            break;
        }
        default:
            continue;
        }

        const i32 material = shape.material != 0 ? shape.material : src_.material;
        def.density = (std::max)(MaterialDensity(material) * shape.densityFactor, kMinDensity);
        def.friction = phys.friction;
        def.restitution = phys.restitution;
        def.rollingResistance = shape.type == 2 ? 0.0f : phys.rollingResistance;
        def.filter = filter;
        def.aabbMargin = 0.1f;
        def.softContactHertz = 10.0f;
        def.softContactDampingRatio = 0.7f;
        def.forces = sb::ForceFactors{1.0f, 1.0f, 1.0f, 0.0f, 0.0f, 1.0f};
        def.useContinuous = true;
        if (scene_->AddFixture(body, def) >= 0)
            ++made;
    }
    if (used > 0)
        velocityFactor /= static_cast<f32>(used);
    return made;
}

bool D4PhysicsStage::AddLink(std::size_t b, sb::BodyType type, i32 ancestor, const std::vector<Matrix44f>& pose,
                             const d4::Physics& phys, const sb::Filter& filter) {
    const d4::Bone& bone = src_.appearance->skeleton.bones[b];
    const Frame frame = FrameOf(pose[static_cast<std::size_t>(src_.nodes[b])]);
    // The death ragdoll is scaled by the bone, the live rig by the actor alone.
    const f32 scale = rig_ == Rig::Death ? frame.scale : 1.0f;

    sb::BodyDef def;
    def.type = type;
    def.position = frame.xf.position;
    def.rotation = frame.xf.rotation;
    def.linearDamping = phys.linearDamping;
    def.angularDamping = phys.angularDamping;
    def.gravityScale = phys.gravityMultiplier;
    // A live weld that ignores gravity sets it on the child at its joint.
    if (rig_ == Rig::Live && !bone.constraints.empty() && bone.constraints[0].type == 3 &&
        bone.constraints[0].ignoreGravity)
        def.gravityScale = 0.0f;
    def.inertiaScale = 1.0f;
    def.allowSleep = (rig_ == Rig::Live && type == sb::BodyType::Dynamic) ? false : (phys.flags & kPhysicsNoSleep) == 0;
    def.gyroscopic = true;
    const sb::BodyId body = scene_->AddBody(def);
    scene_->SetTransform(body, frame.xf);

    Link link;
    if (AddFixtures(bone, body, scale, phys, filter, link.velocityFactor) == 0) {
        // The game destroys a body with no fixture; Snowball keeps it, inert.
        scene_->SetBodyType(body, sb::BodyType::Static);
        return false;
    }
    link.bone = static_cast<i32>(b);
    link.node = src_.nodes[b];
    link.body = body;
    link.type = type;
    link.ancestor = ancestor >= 0 ? linkOfBone_[static_cast<std::size_t>(ancestor)] : -1;
    link.scale = frame.scale;
    link.prev = frame.xf;
    link.seedPos = frame.xf.position;
    if (rig_ == Rig::Live && !bone.constraints.empty())
        link.weight = bone.constraints[0].unk172;
    if (link.ancestor >= 0) {
        const Link& up = links_[static_cast<std::size_t>(link.ancestor)];
        link.anchor = up.type == sb::BodyType::Kinematic ? link.ancestor : up.anchor;
    }
    linkOfBone_[b] = static_cast<i32>(links_.size());
    links_.push_back(link);
    return true;
}

void D4PhysicsStage::AddJoint(const d4::Constraint& c, i32 linkA, i32 linkB) {
    const Link& a = links_[static_cast<std::size_t>(linkA)];
    const Link& b = links_[static_cast<std::size_t>(linkB)];
    if (a.type != sb::BodyType::Dynamic && b.type != sb::BodyType::Dynamic)
        return;
    const f32 torque = HoldingTorque(scene_->Get(b.body), V(c.frame2.translation));
    sb::JointDef def;
    if (!MakeJointDef(c, a.body, b.body, torque, def))
        return;
    JointRec rec;
    rec.id = scene_->AddJoint(def);
    if (rec.id < 0)
        return;
    rec.linkA = linkA;
    rec.linkB = linkB;
    rec.kind = def.kind;
    rec.friction = torque * c.friction;
    rec.duration = c.duration;
    rec.spring = def.motorMode == sb::MotorMode::Spring;
    joints_.push_back(rec);
}

void D4PhysicsStage::StartVelocities(const std::vector<Matrix44f>& pose, const std::vector<Matrix44f>& previous,
                                     f32 dt) {
    // The game samples the death clip at t and t + 1/60 (`Ragdoll_ApplyAnimVelocities`);
    // the frame before this one stands in for it.
    for (const Link& l : links_) {
        if (l.type != sb::BodyType::Dynamic || l.velocityFactor == 0.0f)
            continue;
        const auto n = static_cast<std::size_t>(l.node);
        const sb::Transform x0 = FrameOf(previous[n]).xf;
        const sb::Transform x1 = FrameOf(pose[n]).xf;
        const sb::Vec4& lc = scene_->Get(l.body).localCentre;
        const sb::Vec4 c0 = x0.position + sb::QuatRotate(x0.rotation, lc);
        const sb::Vec4 c1 = x1.position + sb::QuatRotate(x1.rotation, lc);
        const sb::Vec4 q1 = Dot4(x0.rotation, x1.rotation) < 0.0f ? x1.rotation * -1.0f : x1.rotation;
        const f32 k = l.velocityFactor / dt;
        scene_->SetLinearVelocity(l.body, (c1 - c0) * k);
        scene_->SetAngularVelocity(l.body, AngularOf(q1 - x0.rotation, x0.rotation) * k);
    }
}

void D4PhysicsStage::Build(Rig rig, const std::vector<Matrix44f>& pose, const std::vector<Matrix44f>* previous,
                           f32 dt) {
    Teardown();
    rig_ = rig;
    if (rig == Rig::None)
        return;
    const d4::Appearance& app = *src_.appearance;
    const d4::Physics& phys = rig == Rig::Live ? *src_.live : *src_.death;
    phys_ = &phys;

    shapes_ = std::make_unique<sb::ShapeStore>();
    scene_ = std::make_unique<sb::Scene>(*shapes_, sb::Vec4{0.0f, 0.0f, kGravityZ, 0.0f});

    const u16 mask = static_cast<u16>(phys.collisionMask);
    sb::Filter filter;
    if (rig == Rig::Live) {
        filter.categoryBits = kLiveCategory;
        filter.includeMask = static_cast<u16>(mask | kForcedMask);
    } else {
        filter.categoryBits = kDeathCategory;
        filter.includeMask = static_cast<u16>((mask & kDeathMaskKeep) | kForcedMask);
        // A positive group lets the rig's own bodies collide; one rig per scene, so 1.
        filter.groupIndex = (phys.flags & kPhysicsSelfCollide) != 0 ? 1 : 0;
    }

    // Bones are stored parents first, so an ancestor is bodied before its children ask.
    const auto& bones = app.skeleton.bones;
    linkOfBone_.assign(bones.size(), -1);
    const auto bodied = [&](std::size_t p) { return linkOfBone_[p] >= 0; };
    const auto dynamic = [&](std::size_t p) {
        return links_[static_cast<std::size_t>(linkOfBone_[p])].type == sb::BodyType::Dynamic;
    };
    const auto budget = static_cast<std::size_t>(BodyBudget(app));
    for (std::size_t b = 0; b < bones.size() && links_.size() < budget; ++b) {
        if (b >= src_.nodes.size() || src_.nodes[b] < 0 || static_cast<std::size_t>(src_.nodes[b]) >= pose.size())
            continue;
        sb::BodyType type{};
        i32 ancestor = -1;
        if (BodyTypeOf(app, b, rig, bodied, dynamic, type, ancestor))
            AddLink(b, type, ancestor, pose, phys, filter);
    }

    // `ptConstraint[0]` to the nearest bodied ancestor; anchors have none.
    for (std::size_t i = 0; i < links_.size(); ++i) {
        const Link& l = links_[i];
        const auto& constraints = bones[static_cast<std::size_t>(l.bone)].constraints;
        if (l.ancestor >= 0 && l.type != sb::BodyType::Kinematic && !constraints.empty())
            AddJoint(constraints[0], l.ancestor, static_cast<i32>(i));
    }
    // Up to eight loop constraints between any two bodied bones.
    const auto& loops = app.skeleton.loopConstraints;
    for (std::size_t k = 0; k < (std::min)(loops.size(), std::size_t{8}); ++k) {
        const d4::Constraint& c = loops[k];
        if (c.bone1 < 0 || c.bone2 < 0 || c.bone1 == c.bone2 || static_cast<std::size_t>(c.bone1) >= bones.size() ||
            static_cast<std::size_t>(c.bone2) >= bones.size())
            continue;
        const i32 a = linkOfBone_[static_cast<std::size_t>(c.bone1)];
        const i32 b = linkOfBone_[static_cast<std::size_t>(c.bone2)];
        if (a >= 0 && b >= 0)
            AddJoint(c, a, b);
    }
    if (!links_.empty())
        scene_->ConditionJointedMasses(links_.front().body);

    // The grid stands in for the world, in the category every rig's mask forces on.
    {
        using namespace renderer::physics;
        sb::BodyDef groundDef;
        groundDef.type = sb::BodyType::Static;
        const sb::BodyId ground = scene_->AddBody(groundDef);
        sb::Transform xf;
        xf.position = sb::Vec4{0.0f, 0.0f, kGroundZ - kGroundSlabThickness, 0.0f};
        sb::FixtureDef def;
        def.shape = shapes_->Add(sb::MakeBox(
            sb::Vec4{kGroundSlabHalfExtent, kGroundSlabHalfExtent, kGroundSlabThickness, 0.0f}, xf));
        def.density = 0.0f;
        def.friction = phys.friction;
        def.restitution = phys.restitution;
        def.filter.categoryBits = kGroundCategory;
        scene_->AddFixture(ground, def);
    }

    // A self-colliding rig's pairs that overlap at the seed pose and share no joint would push
    // against the joints holding them there forever, and the corpse would never sleep.
    if (filter.groupIndex > 0) {
        std::vector<sb::BodyId> ids;
        std::vector<u8> movable;
        for (const Link& l : links_) {
            ids.push_back(l.body);
            movable.push_back(l.type == sb::BodyType::Dynamic ? 1 : 0);
        }
        renderer::physics::ExcludeSeedOverlaps(*scene_, *shapes_, ids, movable);
    }

    if (rig == Rig::Death) {
        // No ragdoll animation node runs in the viewer, so the motors go limp at once.
        for (const JointRec& j : joints_) {
            if (j.kind == sb::JointKind::Revolute || j.kind == sb::JointKind::Shoulder) {
                scene_->SetJointMotorMode(j.id, sb::MotorMode::Velocity);
                scene_->SetJointMaxMotorTorque(j.id, j.friction);
            }
        }
        for (const Link& l : links_)
            if (l.type == sb::BodyType::Dynamic)
                scene_->Wake(l.body);
        if (previous != nullptr && previous->size() == pose.size() && dt > 0.0f)
            StartVelocities(pose, *previous, dt);
    }

    if (std::getenv("WDX_PHYSICS_DEBUG") != nullptr) {
        std::size_t dyn = 0, kin = 0;
        for (const Link& l : links_) {
            dyn += l.type == sb::BodyType::Dynamic ? 1u : 0u;
            kin += l.type == sb::BodyType::Kinematic ? 1u : 0u;
        }
        std::fprintf(stderr, "[phys] d4: %s bodies=%zu dyn=%zu kine=%zu joints=%zu filter=%u/0x%x/%d\n",
                     rig == Rig::Live ? "live" : "death", links_.size(), dyn, kin, joints_.size(),
                     filter.categoryBits, filter.includeMask, filter.groupIndex);
    }
}

void D4PhysicsStage::DriveAnchors(f32 dt) {
    const f32 inv = 1.0f / (std::max)(kSubStep, dt);
    const f32 follow = std::clamp(src_.follow, 0.0f, 1.0f);
    for (Link& l : links_) {
        if (l.type != sb::BodyType::Kinematic)
            continue;
        sb::Transform target = Animated(l);
        const sb::Transform cur = scene_->Get(l.body).transform;
        if (Dot4(cur.rotation, target.rotation) < 0.0f)
            target.rotation = target.rotation * -1.0f;

        // Beyond 0.67 m or 90 degrees the excess is closed at once; the floor is the actor's
        // responsiveness, and a rig younger than a fifteenth of a second snaps.
        const f32 distance = Length3(target.position - cur.position);
        const f32 angle = 2.0f * std::acos((std::min)(std::abs(Dot4(cur.rotation, target.rotation)), 1.0f));
        f32 f = follow;
        if (distance > kSnapDistance)
            f = (std::max)(f, (distance - kSnapDistance) / distance);
        if (angle > kSnapAngle)
            f = (std::max)(f, (angle - kSnapAngle) / angle);
        if (age_ <= kSnapAge)
            f = 1.0f;

        const sb::Transform next = Blend(cur, target, f);
        if (scene_->Get(l.body).sleeping)
            scene_->Wake(l.body);
        scene_->SetTransform(l.body, next);

        // The rest is velocity, so what hangs off the anchor is dragged, not passed through.
        // The centre integrates, so it is sent where the target puts it.
        const sb::Vec4& lc = scene_->Get(l.body).localCentre;
        const sb::Vec4 turn = sb::QuatRotate(target.rotation, lc) - sb::QuatRotate(next.rotation, lc);
        scene_->SetLinearVelocity(l.body, (target.position - next.position + turn) * inv);
        scene_->SetAngularVelocity(l.body, AngularOf(target.rotation - next.rotation, next.rotation) * inv);
    }
}

void D4PhysicsStage::FollowAnimation() {
    // The live rig's motors stay on the animation: each spring's rest is the animated pose.
    for (const JointRec& j : joints_) {
        if (!j.spring)
            continue;
        scene_->SetJointSpringTarget(j.id, Animated(links_[static_cast<std::size_t>(j.linkA)]).rotation,
                                     Animated(links_[static_cast<std::size_t>(j.linkB)]).rotation);
    }
}

void D4PhysicsStage::ExpireTimedJoints(f32 dt) {
    for (JointRec& j : joints_) {
        if (j.duration <= 0.0f)
            continue;
        j.timer += dt;
        if (j.timer <= j.duration)
            continue;
        // Replaced by a stiff spherical at the same anchors (`Ragdoll_ExpireTimedJoints`).
        sb::JointDef def = scene_->GetJoint(j.id).def;
        const Link& b = links_[static_cast<std::size_t>(j.linkB)];
        def.kind = sb::JointKind::Spherical;
        def.collideConnected = false;
        def.enableLimit = false;
        def.motorMode = sb::MotorMode::Off;
        def.frictionTorque = HoldingTorque(scene_->Get(b.body), def.localAnchorB) * kTimedJointFriction;
        scene_->ReplaceJoint(j.id, def);
        j.kind = sb::JointKind::Spherical;
        j.duration = 0.0f;
        j.spring = false;
    }
}

void D4PhysicsStage::WriteBack(FrameState& fs, const PoseStageContext& ctx) {
    const std::size_t n = fs.boneWorldMatrices.size();
    if (ctx.nodeParents.size() != n)
        return;
    written_.assign(n, 0);
    linkOfNode_.assign(n, -1);
    boneOfNode_.assign(n, -1);
    for (std::size_t i = 0; i < links_.size(); ++i)
        linkOfNode_[static_cast<std::size_t>(links_[i].node)] = static_cast<i32>(i);
    for (std::size_t b = 0; b < src_.nodes.size(); ++b)
        if (src_.nodes[b] >= 0 && static_cast<std::size_t>(src_.nodes[b]) < n)
            boneOfNode_[static_cast<std::size_t>(src_.nodes[b])] = static_cast<i32>(b);

    const d4::Appearance& app = *src_.appearance;
    const bool correct = (app.flags & kAppearanceKeepUncorrected) == 0;
    const bool keepAnimated = (app.flags & kAppearanceKeepAnimated) != 0;

    // Parents first, so a bone composes onto its parent's new transform in one pass.
    for (std::size_t i = 0; i < n; ++i) {
        const i32 parent = ctx.nodeParents[i];
        const bool parentWritten = parent >= 0 && written_[static_cast<std::size_t>(parent)] != 0;
        const i32 li = linkOfNode_[i];
        const Link* l = li >= 0 ? &links_[static_cast<std::size_t>(li)] : nullptr;

        if (l != nullptr && (rig_ == Rig::Death || l->type == sb::BodyType::Dynamic)) {
            sb::Transform body = Blend(l->prev, scene_->Get(l->body).transform, alpha_);
            f32 scale = l->scale;
            if (rig_ == Rig::Live) {
                const Frame anim = FrameOf(animated_[i]);
                scale = anim.scale;
                // Moved with its anchor's lag taken out: animated ∘ inverse(anchor body).
                if (correct && l->anchor >= 0) {
                    const Link& a = links_[static_cast<std::size_t>(l->anchor)];
                    const sb::Transform anchorBody = Blend(a.prev, scene_->Get(a.body).transform, alpha_);
                    body = Compose(Compose(Animated(a), Inverse(anchorBody)), body);
                }
                // A share below one blends the locals: nlerp(animated, physics, w).
                if (l->weight < 1.0f && parent >= 0) {
                    const Frame up = FrameOf(fs.boneWorldMatrices[static_cast<std::size_t>(parent)]);
                    const Frame animUp = FrameOf(animated_[static_cast<std::size_t>(parent)]);
                    const f32 su = up.scale > 0.0f ? up.scale : 1.0f;
                    const f32 sa = animUp.scale > 0.0f ? animUp.scale : 1.0f;
                    sb::Transform physLocal = Compose(Inverse(up.xf), body);
                    physLocal.position = physLocal.position * (1.0f / su);
                    sb::Transform animLocal = Compose(Inverse(animUp.xf), anim.xf);
                    animLocal.position = animLocal.position * (1.0f / sa);
                    sb::Transform local = Blend(animLocal, physLocal, (std::max)(l->weight, 0.0f));
                    local.position = local.position * su;
                    body = Compose(up.xf, local);
                }
            }
            fs.boneWorldMatrices[i] = MatrixOf(body, scale);
            written_[i] = 1;
            continue;
        }

        if (rig_ == Rig::Death && l == nullptr && boneOfNode_[i] >= 0 && !keepAnimated) {
            // Without a body a corpse's bone falls back to its reference pose under its parent.
            const d4::Prs& rel = app.skeleton.bones[static_cast<std::size_t>(boneOfNode_[i])].transformParentRel;
            const f32 relScale = (std::max)({rel.scale.x, rel.scale.y, rel.scale.z});
            const sb::Transform local{Q(rel.q), V(rel.translation)};
            if (parent >= 0) {
                const Frame up = FrameOf(fs.boneWorldMatrices[static_cast<std::size_t>(parent)]);
                sb::Transform scaled = local;
                scaled.position = scaled.position * up.scale;
                fs.boneWorldMatrices[i] = MatrixOf(Compose(up.xf, scaled), up.scale * relScale);
            } else {
                fs.boneWorldMatrices[i] = MatrixOf(local, relScale);
            }
            written_[i] = 1;
            continue;
        }

        // A live anchor shows the animation.
        if (l != nullptr)
            continue;
        if (parentWritten) {
            // Anything else keeps its animated local on its parent's new transform.
            const auto p = static_cast<std::size_t>(parent);
            const Matrix44f local = animated_[i] * Matrix44f::inverse(animated_[p]);
            fs.boneWorldMatrices[i] = local * fs.boneWorldMatrices[p];
            written_[i] = 1;
        }
    }
}

void D4PhysicsStage::Run(FrameState& fs, const PoseStageContext& ctx) {
    if (fs.boneWorldMatrices.empty())
        return;
    const f32 dt = static_cast<f32>(ctx.frameDtMs) * 0.001f;
    animated_.assign(fs.boneWorldMatrices.begin(), fs.boneWorldMatrices.end());

    const Rig wanted = Wanted();
    if (!built_ || wanted != rig_) {
        // Every rig starts from the current animated pose; the death ragdoll also from its motion.
        Build(wanted, animated_, previous_.empty() ? nullptr : &previous_, dt);
        built_ = true;
        WriteBack(fs, ctx);
        previous_ = animated_;
        return;
    }
    previous_ = animated_;
    if (rig_ == Rig::None || links_.empty())
        return;

    age_ += dt;
    if (rig_ == Rig::Live) {
        DriveAnchors(dt);
        FollowAnimation();
    }
    ExpireTimedJoints(dt);

    // Real time, not animation time: a paused actor's rig still settles.
    accumulator_ = (std::min)(accumulator_ + dt, kMaxAccumulator);
    const i32 substeps = (std::min)(static_cast<i32>(accumulator_ / kSubStep), kMaxSubSteps);
    for (i32 k = 0; k < substeps; ++k) {
        if (k + 1 == substeps)
            for (Link& l : links_)
                l.prev = scene_->Get(l.body).transform;
        if (phys_->airBuoyancy != 0.0f) {
            for (const Link& l : links_) {
                const sb::Body& body = scene_->Get(l.body);
                if (l.type == sb::BodyType::Dynamic && !body.sleeping)
                    scene_->ApplyForceAtPoint(l.body, sb::Vec4{0.0f, 0.0f, body.mass * phys_->airBuoyancy, 0.0f},
                                              body.worldCentre);
            }
        }
        scene_->Step(kSubStep, kVelocityIterations, kPositionIterations);
        accumulator_ -= kSubStep;
    }
    alpha_ = std::clamp(accumulator_ / kSubStep, 0.0f, 1.0f);

    WriteBack(fs, ctx);

    if (std::getenv("WDX_PHYSICS_DEBUG") != nullptr && ++debugFrame_ % 200 == 0) {
        f32 moved = 0.0f, lowest = 1.0e30f;
        bool finite = true;
        for (const Link& l : links_) {
            const sb::Vec4& p = scene_->Get(l.body).transform.position;
            finite = finite && std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z);
            if (l.type != sb::BodyType::Dynamic)
                continue;
            moved = (std::max)(moved, Length3(p - l.seedPos));
            lowest = (std::min)(lowest, p.z);
        }
        std::fprintf(stderr, "[phys] d4 f%d %s moved-from-seed max=%.3f lowest z=%.3f finite=%d contacts=%d\n",
                     debugFrame_, rig_ == Rig::Live ? "live" : "death", moved, lowest, finite ? 1 : 0,
                     scene_->ContactCount());
    }
}

} // namespace

bool D4HasLiveRig(const D4RigSource& source) {
    if (source.appearance == nullptr || !source.live)
        return false;
    const u32 st = source.appearance->structureFlags;
    // A breakable builds its own rig (kind 4), which is not reproduced.
    if ((st & kStructureLive) == 0 || (st & kStructureBreakable) != 0)
        return false;
    return PlansDynamicBody(*source.appearance, Rig::Live);
}

bool D4HasDeathRagdoll(const D4RigSource& source) {
    if (source.appearance == nullptr || !source.death)
        return false;
    const u32 st = source.appearance->structureFlags;
    // A breakable shatters instead of dying, and that is not reproduced either.
    if ((st & kStructureDeath) == 0 || (st & kStructureBreakable) != 0)
        return false;
    return PlansDynamicBody(*source.appearance, Rig::Death);
}

std::unique_ptr<animation::IPoseStage> CreateD4PhysicsStage(D4RigSource source,
                                                            std::shared_ptr<D4PhysicsControl> control) {
    if (!D4HasLiveRig(source) && !D4HasDeathRagdoll(source))
        return nullptr;
    return std::make_unique<D4PhysicsStage>(std::move(source), std::move(control));
}

D4PhysicsControl* D4PhysicsControlOf(const animation::PoseStageList& stages) {
    for (const auto& stage : stages)
        if (const auto* d4 = dynamic_cast<const D4PhysicsStage*>(stage.get()))
            return d4->Control();
    return nullptr;
}

} // namespace whiteout::flakes::renderer::profiles::diablo4
