//===----------------------------------------------------------------------===//
// snowball/scene.h -- bodies, fixtures, contacts, and the step that advances them.
//
// Modern Domino's world, which is Box2D 2.4's in three dimensions. The step is: new pairs if a
// fixture was added, collide the contacts on the update list, build and solve islands from the
// awake list, sweep the fast bodies (continuous collision), then optimise the broadphase trees.
// Several orders here are observable and pinned, because the solver is sequential and a
// different order settles a stack differently:
//
//   * **Islands are seeded from the awake list**, in list order, and grown depth-first through
//     each body's fixtures (newest first) and each fixture's contacts (newest first), then its
//     joints. The awake list is rebuilt after the solve, newest island first.
//   * **A static body joins every island it touches but carries none**; a kinematic body does
//     carry its island.
//   * **Sleep is per island**: a body resets its timer when it moves faster than 0.05 m/s or
//     5 deg/s (or may not sleep), and the island goes under once the slowest-to-settle member
//     has been quiet for 0.5 s. Position convergence is not required.
//   * **Continuous collision is opt-in**: only a body with a fixture that asked for it
//     (`FixtureDef::useContinuous`) is swept, against static bodies -- or, if it is a bullet,
//     against anything non-dynamic.
//
// Waking comes from a touching contact reaching an awake body during the island walk, the world
// adding a contact, and `Wake`. The body setters never wake anything -- a sleeping body given a
// velocity keeps sleeping and a teleported sleeper hangs where it was put.
//===----------------------------------------------------------------------===//
#pragma once

#include <cmath>
#include <span>
#include <utility>

#include "snowball/aabb_tree.h"
#include "snowball/broadphase.h"
#include "snowball/common_types.h"
#include "snowball/contact.h"
#include "snowball/filter.h"
#include "snowball/joint.h"
#include "snowball/shape.h"
#include "snowball/shape_cast.h"
#include "snowball/toi.h"
#include "snowball/transform.h"

namespace snowball {

/// How long an island must be quiet before it sleeps, and the speeds below which a body counts
/// as quiet: 0.05 m/s and five degrees per second.
inline constexpr f32 kTimeToSleep = 0.5f;
inline constexpr f32 kLinearSleepTolerance = 0.05f;
/// Five degrees per second, squared, and stored as the engine stores it: one ulp below the
/// float square (0x3BF98AE8, dmIsland::Solve, WoW 0x1434A908D), so a spin of exactly five
/// degrees per second never counts as quiet.
inline constexpr f32 kAngularSleepToleranceSquared = 0.0076154359f;

using ShapeId = i32;
using BodyId = i32;
using FixtureId = i32;
using ContactId = i32;
using JointId = i32;

/// @brief Shapes, owned in one place so a fixture can name one without owning it.
class ShapeStore {
public:
    ShapeId Add(Shape shape);
    const Shape& Get(ShapeId id) const { return shapes_[static_cast<usize>(id)]; }
    bool Contains(ShapeId id) const {
        return id >= 0 && id < static_cast<ShapeId>(shapes_.size());
    }
    void Clear() { shapes_.clear(); }

private:
    /// Scene::SetScale rescales a shape in place, refitting what it has to afterwards.
    friend class Scene;
    Shape& Mutable(ShapeId id) { return shapes_[static_cast<usize>(id)]; }

    Vector<Shape> shapes_;
};

/// The per-fixture coefficients a host's explosion and wind laws read. Domino stores them and
/// applies nothing of its own; `forces.h` has Snowball's optional helper.
struct ForceFactors {
    f32 impulse{0.0f};
    f32 explosion{0.0f};
    f32 explosionLift{0.0f};
    f32 wind{0.0f};
    f32 drag{0.0f};
    f32 lift{1.0f};
};

/// @brief Everything a fixture is authored with.
struct FixtureDef {
    ShapeId shape{-1};
    f32 density{1.0f};
    f32 friction{0.5f};
    f32 restitution{0.0f};
    f32 rollingResistance{0.0f};
    Filter filter{};

    /// How far the broadphase fattens this fixture's proxy. Per fixture, and it decides which
    /// pairs exist.
    f32 aabbMargin{0.1f};

    /// Contact softness against a kinematic body, read from the dynamic side. Zero is rigid.
    f32 softContactHertz{0.0f};
    f32 softContactDampingRatio{0.0f};

    ForceFactors forces{};

    u16 material{0};
    bool isSensor{false};

    /// Continuous collision for this fixture's body. Off by default: the library's user decides.
    bool useContinuous{false};
};

struct Fixture {
    FixtureDef def{};
    BodyId body{-1};
    FixtureId next{-1};           ///< the body's fixture list, newest first
    i32 proxy{kNullNode};         ///< broadphase proxy, `node << 2 | tree`
    /// The stored box: tight when the fixture is made or its body is placed, the body's swept
    /// bounds after each step. Proxies are built from it and the mesh buffer queries around it.
    Aabb aabb{};
    i32 contactHead{-1};          ///< contact edge list, newest first: `contact << 1 | side`
    i32 contactCount{0};

    ShapeId shape() const { return def.shape; }
};

/// @brief Body type, with dynamic deliberately numbered 0 and static 2.
enum class BodyType : i32 { Dynamic = 0, Kinematic = 1, Static = 2 };

/// @brief Everything a body is authored with. Defaults are a plain dynamic body.
struct BodyDef {
    Vec4 position{};
    Vec4 rotation{constants::kQuatIdentity};
    BodyType type{BodyType::Dynamic};
    f32 linearDamping{0.0f};
    f32 angularDamping{0.0f};
    f32 gravityScale{1.0f};
    f32 inertiaScale{1.0f};
    bool active{true};

    /// Separate on purpose: a body can be created asleep that was never allowed to sleep.
    bool allowSleep{false};
    bool sleeping{false};

    /// Sweep against every non-dynamic body, not just static ones.
    bool isBullet{false};

    /// Skip the per-step rotation clamp.
    bool allowFastRotation{false};

    /// Integrate the gyroscopic torque implicitly (the engine's def +62), so a body spinning
    /// about an axis that is not a principal one precesses instead of gaining energy.
    bool gyroscopic{false};
};

struct Body {
    Transform transform{};
    Vec4 linearVelocity{};
    Vec4 angularVelocity{};
    Vec4 force{};
    Vec4 torque{};

    /// The centre of mass, which is what integrates: `transform.position` is derived from it.
    Vec4 worldCentre{};
    Vec4 localCentre{};

    BodyType type{BodyType::Dynamic};
    bool active{true};
    bool allowSleep{false};
    bool sleeping{false};
    bool isBullet{false};
    bool allowFastRotation{false};
    bool gyroscopic{false};
    bool useContinuous{false};   ///< any fixture asked for continuous collision
    bool isFast{false};          ///< a TOI candidate this step

    f32 sleepTime{0.0f};

    f32 linearDamping{0.0f};
    f32 angularDamping{0.0f};
    f32 gravityScale{1.0f};
    f32 inertiaScale{1.0f};

    f32 mass{0.0f};
    f32 invMass{0.0f};
    Mtx inertia{};        ///< about the centre of mass, in the body frame
    Mtx invInertia{};
    Mtx invInertiaWorld{};

    FixtureId fixtureHead{-1};
    i32 fixtureCount{0};
    i32 jointHead{-1};    ///< joint edge list, newest first: `joint << 1 | side`

    i32 awakeIndex{-1};
    i32 islandStamp{0};

    Sweep sweep{};
    f32 minExtent{constants::kMaxFloat.x};
    f32 maxExtent{0.0f};
    i32 toiCount{0};

    bool IsStatic() const { return type == BodyType::Static; }
    bool IsKinematic() const { return type == BodyType::Kinematic; }
    bool IsDynamic() const { return type == BodyType::Dynamic && active; }
    bool IsSimulated() const { return IsDynamic() && !sleeping; }

    /// Slow enough for the sleep timer to run: squared speeds against the tolerances.
    bool IsQuiet() const {
        return !(LengthSquared3(angularVelocity) > kAngularSleepToleranceSquared ||
                 LengthSquared3(linearVelocity) > kLinearSleepTolerance * kLinearSleepTolerance);
    }

    /// @brief Re-derive the world-frame inverse inertia and the body origin after a rotation.
    void SyncTransform();
};

/// One step's parameters, as every solver pass sees them.
struct StepContext {
    f32 dt{0.0f};
    f32 invDt{0.0f};
    f32 dtRatio{0.0f};   ///< this step's dt over the last one's, capped at 2; scales warm starts
    i32 velocityIterations{8};
    i32 positionIterations{2};
    bool warmStarting{true};
    bool enableSleep{true};
    bool clearForces{true};
};

class Scene {
public:
    Scene(ShapeStore& shapes, const Vec4& gravity) : shapes_(&shapes), gravity_(gravity) {}

    BodyId AddBody(const BodyDef& def);

    /// @brief Attach a fixture and recompute the body's mass from all of them. Returns -1 for a
    /// fixture whose mass, or the non-static body's new total, would not be finite.
    FixtureId AddFixture(BodyId body, const FixtureDef& def);
    FixtureId AddFixture(BodyId body, ShapeId shape, f32 density, f32 friction, f32 restitution);

    /// @brief Connect two bodies. Returns the new joint, or -1 if either body is unknown.
    ///
    /// A joint with `collideConnected` false destroys the contacts between its two bodies **on
    /// creation** as well as refusing new ones.
    JointId AddJoint(const JointDef& def);

    const Joint& GetJoint(JointId joint) const { return joints_[static_cast<usize>(joint)]; }

    /// @brief Restate a joint's anchors and frames on its two bodies: what a host does when an
    /// animation, not the joint, placed both until now, so the joint holds them where they stand
    /// rather than yanking them back to where they were built. The solver state goes with the
    /// old frames, so the warm start pushes toward nothing. Refused while locked, and for a
    /// non-finite input.
    void SetJointFrames(JointId joint, const Vec4& anchorA, const Vec4& anchorB, const Vec4& frameA,
                        const Vec4& frameB);

    /// @brief Give a joint a new def in place, on the same two bodies: D4 turns a timed joint
    /// into a friction ball once its time is up, and the slot keeps its id this way. The solver
    /// state starts over. A def that stops colliding the two drops their contacts, as AddJoint
    /// does. Refused while locked, for an unknown joint and for a def naming other bodies.
    void ReplaceJoint(JointId joint, const JointDef& def);

    /// @brief `dmJoint_SetMotorModeVelocity` (D4 3.3.0) and its siblings: the motor's mode is
    /// runtime state too, which D4 switches when a ragdoll goes limp. Wakes nothing.
    void SetJointMotorMode(JointId joint, MotorMode mode) {
        if (joint >= 0 && joint < JointCount()) {
            joints_[static_cast<usize>(joint)].def.motorMode = mode;
        }
    }

    /// @brief `dmJoint_SetMaxMotorTorque` (D4 3.3.0): the motor's ceiling on a revolute,
    /// shoulder or prismatic, and on a spherical the friction torque, the one ceiling it has.
    /// Refused for non-finite or negative input and for the other families.
    void SetJointMaxMotorTorque(JointId joint, f32 torque) {
        if (joint < 0 || joint >= JointCount() || !std::isfinite(torque) || torque < 0.0f) {
            return;
        }
        JointDef& def = joints_[static_cast<usize>(joint)].def;
        switch (def.kind) {
            case JointKind::Revolute:
            case JointKind::Shoulder:
            case JointKind::Prismatic:
                def.maxMotorTorque = torque;
                break;
            case JointKind::Spherical:
                def.frictionTorque = torque;
                break;
            default:
                break;
        }
    }

    /// @brief A spring motor's rest, as the bodies' relative rotation at world rotations `qA`
    /// and `qB`: D4 sets it every frame from the animated pose while a rig's motors follow
    /// the animation (RagdollCtrl_EvalBone, 3.3.0 0x140F7AD70). Wakes nothing. Refused for
    /// non-finite input.
    void SetJointSpringTarget(JointId joint, const Vec4& qA, const Vec4& qB) {
        if (joint >= 0 && joint < JointCount() && std::isfinite(qA.x) && std::isfinite(qA.y) &&
            std::isfinite(qA.z) && std::isfinite(qA.w) && std::isfinite(qB.x) &&
            std::isfinite(qB.y) && std::isfinite(qB.z) && std::isfinite(qB.w)) {
            SetSpringTarget(joints_[static_cast<usize>(joint)], qA, qB);
        }
    }

    /// @brief `dmBody_ConditionJointedMasses` (D4 0x141A5B6F0): even out the masses of the
    /// bodies jointed to `root`, so a chain does not hang a heavy limb off a light one. From
    /// the root outward each dynamic body is capped at 3/4 of its parent's mass, and its
    /// inertia is raised to at least 1.5 times its own, more where a joint anchor sits far
    /// out against its radius of gyration; then the whole set is rescaled to its old total
    /// mass. Call it after the bodies' fixtures and joints are in. Refused while locked.
    void ConditionJointedMasses(BodyId root);

    i32 JointCount() const { return static_cast<i32>(joints_.size()); }

    /// @brief A velocity motor's target speed (revolute, prismatic). It is runtime state, not
    /// part of the def the engine creates a joint from, which is why it has a setter of its
    /// own. Wakes nothing. A shoulder's target is a vector: `SetShoulderMotorVelocity`.
    void SetJointMotorSpeed(JointId joint, f32 speed) {
        if (joint >= 0 && joint < JointCount() && std::isfinite(speed) &&
            joints_[static_cast<usize>(joint)].def.kind != JointKind::Shoulder) {
            joints_[static_cast<usize>(joint)].def.motorSpeed = speed;
        }
    }

    /// @brief A prismatic joint's reference translation, where its spring motor (mode 1) rests:
    /// runtime state WoW 12.1 writes into the live joint after creating it (0x14197AB50), as it
    /// does the motor speed. Refused for other families and non-finite input.
    void SetPrismaticReference(JointId joint, f32 translation) {
        if (joint >= 0 && joint < JointCount() && std::isfinite(translation) &&
            joints_[static_cast<usize>(joint)].def.kind == JointKind::Prismatic) {
            joints_[static_cast<usize>(joint)].prismatic.referenceTranslation = translation;
        }
    }

    /// @brief A shoulder velocity motor's target: an angular velocity in A's frame, the
    /// engine's record +656, zeroed at create. Neither WoW 12.1 nor D4 has a setter for it, so
    /// this wakes nothing, as the scalar one. Refused for other families and non-finite input.
    void SetShoulderMotorVelocity(JointId joint, const Vec4& velocity) {
        if (joint < 0 || joint >= JointCount() || !std::isfinite(velocity.x) ||
            !std::isfinite(velocity.y) || !std::isfinite(velocity.z)) {
            return;
        }
        Joint& j = joints_[static_cast<usize>(joint)];
        if (j.def.kind == JointKind::Shoulder) {
            j.shoulder.motorVelocity = Vec4{velocity.x, velocity.y, velocity.z, 0.0f};
        }
    }

    /// @brief Advance the world by `dt`. Modern Domino fixes the iteration counts at 8 and 2.
    void Step(f32 dt, i32 velocityIterations = 8, i32 positionIterations = 2);

    const Body& Get(BodyId body) const { return bodies_[static_cast<usize>(body)]; }
    bool Contains(BodyId body) const {
        return body >= 0 && body < static_cast<BodyId>(bodies_.size());
    }
    i32 BodyCount() const { return static_cast<i32>(bodies_.size()); }
    const Vec4& Gravity() const { return gravity_; }
    i32 StepCount() const { return stepCount_; }

    const Fixture& GetFixture(FixtureId fixture) const {
        return fixtures_[static_cast<usize>(fixture)];
    }
    /// The body's newest fixture, or -1.
    FixtureId FirstFixture(BodyId body) const { return Get(body).fixtureHead; }

    const BroadPhase& GetBroadPhase() const { return broadphase_; }

    void SetForceFactors(FixtureId fixture, const ForceFactors& forces) {
        fixtures_[static_cast<usize>(fixture)].def.forces = forces;
    }
    i32 FixtureCount() const { return static_cast<i32>(fixtures_.size()); }

    void SetLinearVelocity(BodyId body, const Vec4& v);
    void SetAngularVelocity(BodyId body, const Vec4& w);
    void SetPosition(BodyId body, const Vec4& p);

    /// @brief Place a body outright, position and rotation together. Re-fits its proxies
    /// against the new pose and does not wake it. An unchanged pose is a no-op, and a
    /// non-finite pose or a zero-length rotation is refused.
    void SetTransform(BodyId body, const Transform& xf);

    void SetActive(BodyId body, bool active);

    /// @brief `dmFixture_TouchProxy` (WoW 0x14349D150): give a fixture a new filter. Its contacts
    /// the new filter refuses go (the group and mask rule alone), and its proxy is queued so pairs
    /// it now admits form on the next step. An unchanged filter does nothing.
    void SetFilter(FixtureId fixture, const Filter& filter);

    /// @brief `dmBody_SetScale` (WoW 0x143495260): scale a body by `ratio` about its origin --
    /// each fixture's shape (refitting its box and proxy), the body's mass unless it is static,
    /// and the body's own local anchor on every joint. Its pose, joint limits and lengths stay.
    /// A ratio within FLT_EPSILON of 1 does nothing. A shape shared with another fixture scales
    /// for both; the engine gives every fixture its own.
    void SetScale(BodyId body, f32 ratio);

    /// @brief Turn the implicit gyroscopic step on or off, as BodyDef::gyroscopic does.
    void SetGyroscopic(BodyId body, bool gyroscopic);

    /// A height-field sample material's surface: what its contacts re-mix against.
    struct SurfaceMaterial {
        f32 friction{0.0f};
        f32 restitution{0.0f};
    };

    /// @brief The world material table, indexed by a height field's sample material. Every
    /// step, a height-field contact whose points land on materials the table covers takes
    /// friction `sqrt(f * mean)` against the convex fixture's own and restitution
    /// `max(mean, e)` (dmMeshContact::UpdateManifolds, WoW 0x1434A61D0). Empty by default,
    /// which leaves contacts with the usual fixture mix.
    void SetMaterialTable(std::span<const SurfaceMaterial> table);

    /// @brief Change a body's type: its contacts go, force and torque are cleared, its proxies
    /// move to the new type's tree, and a body made static also leaves the awake list.
    void SetBodyType(BodyId body, BodyType type);

    /// @brief True inside a ray-cast callback. The structural calls -- AddBody, AddFixture,
    /// AddJoint, SetTransform, SetActive, SetBodyType, Step -- are refused while it holds, the
    /// way the engine's world lock refuses them, instead of invalidating the walk in progress.
    bool IsLocked() const { return locked_; }

    /// @brief A fixture's centre at its body's current pose: its tight bounds' centre, not the
    /// swept box the last step stored.
    Vec4 FixtureCentre(FixtureId fixture) const;

    /// @brief Accumulate a force at a world point, as `dmBody_ApplyForceAtPoint` does: ignored
    /// for a non-finite input, and for a body that is disabled or asleep -- it never wakes one.
    void ApplyForceAtPoint(BodyId body, const Vec4& force, const Vec4& point);

    /// @brief Accumulate a torque, with the same gating.
    void ApplyTorque(BodyId body, const Vec4& torque);

    /// @brief Change a body's velocity by `impulse` at a world point, with the same gating.
    void ApplyLinearImpulse(BodyId body, const Vec4& impulse, const Vec4& point);

    /// @brief Wake a body, putting it back on the awake list.
    void Wake(BodyId body);

    // -- contacts
    i32 ContactCount() const { return liveContacts_; }
    ContactId FirstContact() const;
    ContactId NextContact(ContactId id) const;
    const Contact* GetContact(ContactId id) const;
    Contact* GetContact(ContactId id);

    // -- world queries
    /// A query filter: the fixture's category must meet `includeMask` and, unless
    /// `ignoreFixtureMask`, the fixture's includeMask must meet `categoryBits`; then the group
    /// rule, with the query as the first party.
    struct QueryFilter {
        u16 categoryBits{0xFFFF};
        u16 includeMask{0xFFFF};
        i16 groupIndex{0};
        bool ignoreFixtureMask{false};
    };

    /// @brief Every fixture whose fat proxy overlaps `box`, trees in type order (bit 0 static,
    /// 1 kinematic, 2 dynamic, 3 other), each walked depth-first second child first.
    void QueryAabb(const Aabb& box, u32 treeMask, const QueryFilter& filter,
                   Vector<FixtureId>& out) const;

    /// What a ray or shape cast reports for one hit.
    struct RayHit {
        FixtureId fixture{-1};
        Vec4 point{};
        Vec4 normal{};
        f32 fraction{0.0f};
        i32 triangle{-1};   ///< the mesh or height-field triangle hit; -1 for other shapes
    };

    /// The shape a cast sweeps: vertices local to `rotation` (at most kMaxCastVertices), a
    /// radius, both empty for a ray.
    struct CastShape {
        std::span<const Vec4> vertices;
        Vec4 rotation{constants::kQuatIdentity};
        f32 radius{0.0f};
        /// A cast that starts inside a shape reports it at fraction 0 instead of skipping it.
        bool reportInitialOverlap{false};
    };

    /// The callback's answer: `kRayStop` ends the current tree's walk (the cast continues with
    /// the next tree), `kRayClip` shortens the ray to this hit for every later node and tree,
    /// and anything else continues.
    static constexpr i32 kRayStop = 1;
    static constexpr i32 kRayClip = 2;

    /// @brief Cast `p1 -> p2` (up to `maxFraction`) through the selected trees.
    template <typename Callback>
    void RayCast(const Vec4& p1, const Vec4& p2, f32 maxFraction, u32 treeMask,
                 const QueryFilter& filter, Callback&& callback) const;

    /// @brief Sweep `shape` from `p1` to `p2` through the selected trees (D4's world cast,
    /// 0x141A3E950): the nodes are culled with the shape's rotated box, each fixture answers
    /// with its own shape's routine (shape_cast.h), and the callback protocol is RayCast's.
    /// Sensors are reported. A shape of more than kMaxCastVertices vertices casts nothing, and
    /// so does a non-finite start, end, `maxFraction`, radius, rotation or vertex.
    template <typename Callback>
    void ShapeCast(const Vec4& p1, const Vec4& p2, f32 maxFraction, u32 treeMask,
                   const QueryFilter& filter, const CastShape& shape, Callback&& callback) const;

private:
    /// Catch2's window onto the island counter (tests/scene_test_access.h).
    friend struct SceneTestAccess;

    struct ContactSlot {
        Contact contact;
        bool alive{false};
        i32 nextFree{-1};
    };

    struct Island {
        Vector<i32> bodies;
        Vector<ContactId> contacts;
        Vector<JointId> joints;
        bool awake{true};
    };

    bool PassesQueryFilter(const Fixture& f, const QueryFilter& filter) const;
    /// One fixture's answer to a cast, in world space. `category` masks mesh triangles.
    bool CastFixture(FixtureId fixture, const CastInput& in, u16 category, RayHit& hit) const;

    void RecomputeMass(Body& body);
    Aabb FixtureAabb(const Fixture& f, const Transform& xf) const;
    /// Each fixture's stored box over the body's step, sweep start to transform.
    void SynchronizeFixtures(Body& body);
    void CreateProxy(FixtureId fixture);
    void DestroyProxy(FixtureId fixture);
    void MoveProxies(Body& body);

    void UpdatePairs();
    void AddPair(FixtureId a, FixtureId b);
    ContactId CreateContact(FixtureId a, FixtureId b);
    void DestroyContact(ContactId id);
    void DestroyContactsOf(BodyId body);
    /// The contacts between two bodies, found through B's fixtures.
    void DestroyContactsBetween(BodyId a, BodyId b);
    void ConditionMass(BodyId body, BodyId parent, Vector<u8>& visited);
    void QueueContact(ContactId id);
    void Collide();

    /// @brief Rebuild one contact's manifolds at the bodies' current poses.
    ///
    /// `invalidateSat` is the TOI advance's flag: the body was just teleported to its impact
    /// pose, so every cached SAT axis is cooled before colliding. The GJK caches stay warm.
    void CollideContact(Contact& contact, bool invalidateSat = false);
    void CollideMeshContact(Contact& contact, bool invalidateSat);

    void SetAwake(Body& body, bool awake);
    void ClearIslandStamps();
    void Solve(const StepContext& step);
    void SolveIsland(Island& island, const StepContext& step);
    void SynchronizeIsland(const Island& island, const StepContext& step);

    bool IsFast(const Body& body, f32 dt) const;
    void SolveToi(const StepContext& step);
    bool ProcessToiBody(i32 index, f32& fraction);
    void SolveToiIsland(i32 index, f32 dt, const StepContext& step);
    void FinalizeSweep(Body& body);

    ShapeStore* shapes_;
    Vec4 gravity_{};
    Vector<Body> bodies_;
    Vector<Fixture> fixtures_;
    BroadPhase broadphase_;

    Vector<ContactSlot> contacts_;
    Vector<Joint> joints_;
    UnorderedSet<u64> pairs_;
    i32 freeContact_{-1};
    i32 liveContacts_{0};
    u64 nextManifoldToken_{1};
    Vector<SurfaceMaterial> materials_;
    i32 stepCount_{0};

    bool newFixture_{false};
    mutable bool locked_{false};    ///< inside a ray-cast callback; see IsLocked
    f32 invDt0_{0.0f};

    Vector<i32> awake_;          ///< the awake list; -1 marks a removed entry
    Vector<i32> contactUpdate_;  ///< contacts to collide next step; -1 marks a removed one
    Vector<i32> fastBodies_;     ///< this step's TOI candidates
    i32 islandStamp_{0};

    // Scratch reused across steps.
    Vector<i32> stack_;
    Vector<i32> localIndex_;
    Vector<i32> contactStamp_;
    Vector<i32> jointStamp_;
};

}  // namespace snowball

#include "snowball/scene_raycast.inl"
#include "snowball/alloc.h"
