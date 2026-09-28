#include "renderer/profiles/wow/wow_physics.h"

#include "renderer/physics/ground_plane.h"
#include "whiteout/models/m2/structures.h"

#include "snowball/joint.h"
#include "snowball/polytope.h"
#include "snowball/scene.h"
#include "snowball/shape.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cmath>
#include <string>
#include <vector>

namespace whiteout::flakes::renderer::profiles::wow {
namespace {

namespace sb = ::snowball;
using ::whiteout::flakes::renderer::animation::BoneClaim;
using ::whiteout::flakes::renderer::animation::IPoseStage;
using ::whiteout::flakes::renderer::animation::PoseStageContext;
using ::whiteout::flakes::renderer::model::FrameState;

/// Gravity, in the model space this stage simulates in: the client creates its
/// worlds with `(0, 0, -10)` — z-up yards, and **-10 rather than -9.81**, which
/// is a tuning decision and not an approximation of one.
constexpr sb::Vec4 kGravity{0.0f, 0.0f, -10.0f, 0.0f};

constexpr f32 kPi = 3.14159265f;

/// `Physics_Update` takes one variable step, clamped to 1/30 in 12.1 (6.0.1
/// clamped to 1/60) — no accumulator, no substepping. Below 30 fps the
/// simulation runs slow rather than catching up.
constexpr f32 kMaxStep = 1.0f / 30.0f;

/// The snap thresholds scale with the step rate, capped at 45 per second.
constexpr f32 kMaxRate = 45.0f;

/// The shared world steps with 8 velocity and 2 position iterations; a PHYT 4
/// model's private world with 8 and 12.
constexpr i32 kVelocityIterations = 8;
constexpr i32 kSharedPositionIterations = 2;
constexpr i32 kPrivatePositionIterations = 12;

/// The follow factor a PHAO list imposes on a host skeleton it does not name.
constexpr f32 kUnlistedHostFollow = 0.7f;

/// The client numbers each ragdoll's collision group from 0x5000 up; positive,
/// so a model's fixtures always collide with each other.
constexpr i16 kGroupIndex = 0x5000;

/// Slower than this, a sleeping anchor is left asleep where it is rather than woken.
constexpr f32 kWakeSpeed = 1.0e-3f;

sb::Vec4 ToVec4(const Vector3f& v) {
    return sb::Vec4{v.x, v.y, v.z, 0.0f};
}

/// @brief `p * m`, row-vector — the image of a bind-space point under a bone's
///        palette entry.
sb::Vec4 TransformPoint(const Vector3f& p, const Matrix44f& m) {
    return sb::Vec4{p.x * m.data[0][0] + p.y * m.data[1][0] + p.z * m.data[2][0] + m.data[3][0],
                    p.x * m.data[0][1] + p.y * m.data[1][1] + p.z * m.data[2][1] + m.data[3][1],
                    p.x * m.data[0][2] + p.y * m.data[1][2] + p.z * m.data[2][2] + m.data[3][2],
                    0.0f};
}

/// Quaternion from a bone matrix.
///
/// Bone matrices here are **row-vector**: row `i` is the image of basis vector
/// `i` (`ComposePivotSRT` transposes `Matrix44f::rotation` for exactly that
/// reason), so the column-major basis this extraction wants is the transpose of
/// the top-left 3x3. Reading it the other way round yields the conjugate, which
/// looks correct for any symmetric pose and mirrors every other one.
sb::Vec4 RotationOf(const Matrix44f& m) {
    const f32 r[3][3] = {{m.data[0][0], m.data[1][0], m.data[2][0]},
                         {m.data[0][1], m.data[1][1], m.data[2][1]},
                         {m.data[0][2], m.data[1][2], m.data[2][2]}};
    const f32 trace = r[0][0] + r[1][1] + r[2][2];
    sb::Vec4 q{};
    if (trace > 0.0f) {
        const f32 s = std::sqrt(trace + 1.0f) * 2.0f;
        q = {(r[2][1] - r[1][2]) / s, (r[0][2] - r[2][0]) / s, (r[1][0] - r[0][1]) / s,
             0.25f * s};
    } else if (r[0][0] > r[1][1] && r[0][0] > r[2][2]) {
        const f32 s = std::sqrt(1.0f + r[0][0] - r[1][1] - r[2][2]) * 2.0f;
        q = {0.25f * s, (r[0][1] + r[1][0]) / s, (r[0][2] + r[2][0]) / s,
             (r[2][1] - r[1][2]) / s};
    } else if (r[1][1] > r[2][2]) {
        const f32 s = std::sqrt(1.0f + r[1][1] - r[0][0] - r[2][2]) * 2.0f;
        q = {(r[0][1] + r[1][0]) / s, 0.25f * s, (r[1][2] + r[2][1]) / s,
             (r[0][2] - r[2][0]) / s};
    } else {
        const f32 s = std::sqrt(1.0f + r[2][2] - r[0][0] - r[1][1]) * 2.0f;
        q = {(r[0][2] + r[2][0]) / s, (r[1][2] + r[2][1]) / s, 0.25f * s,
             (r[1][0] - r[0][1]) / s};
    }
    return sb::QuatNormalize(q);
}

/// The inverse of @ref RotationOf plus a translation: a row-vector matrix.
///
/// @param pivot the bone's bind-space origin, subtracted back out — see
///        @ref BoneFrame for why the palette is not the frame.
Matrix44f ToMatrix(const sb::Transform& xf, const Vector3f& pivot) {
    const sb::Mtx b = sb::RotationMatrix(xf.rotation);
    Matrix44f m = Matrix44f::identity();
    // **Row `j` of `data` is column `j` of `Mtx`, not its row `j`.** Work it out
    // from @ref RotationOf, which this has to invert exactly: that builds
    // `r[i][j] = data[j][i]` and extracts the quaternion whose rotation matrix
    // has `c[j] == r[:,j] == data[j][:]`. So each `Mtx` column is copied into
    // the matching `data` row, componentwise — the two are *not* related by a
    // transpose, and writing one in produces the conjugate rotation.
    //
    // That conjugate is silent in position (translation is carried separately)
    // and total in orientation: every simulated bone renders spun the wrong way,
    // which reads as cloth twisting about its own length and rigid pieces —
    // a pauldron, a scabbard — rotating backwards.
    m.data[0][0] = b.c[0].x; m.data[0][1] = b.c[0].y; m.data[0][2] = b.c[0].z;
    m.data[1][0] = b.c[1].x; m.data[1][1] = b.c[1].y; m.data[1][2] = b.c[1].z;
    m.data[2][0] = b.c[2].x; m.data[2][1] = b.c[2].y; m.data[2][2] = b.c[2].z;
    // `S = T(-pivot) * F`, so the translation is `position - pivot*R`.
    const sb::Vec4 shifted = TransformPoint(pivot, m);
    m.data[3][0] = xf.position.x - shifted.x;
    m.data[3][1] = xf.position.y - shifted.y;
    m.data[3][2] = xf.position.z - shifted.z;
    return m;
}

/// @brief The bone's model-space frame, recovered from its palette entry.
///
/// **`FrameState::boneWorldMatrices` is a skinning palette, not a set of bone
/// transforms**, whatever the name says. `M2ModelAdapter::Evaluate` builds each
/// entry as `ComposePivotSRT(t, r, s, pivot) * parentM`, and `ComposePivotSRT`
/// brackets the local SRT with `T(-pivot) ... T(+pivot)` — so an unanimated bone
/// gets **identity**, not a translation to where it lives. The bind frame is
/// carried by the pivot alone, which is why every other consumer in the adapter
/// (ribbons, particle emitters, attachments) pushes its own bind-space offset
/// through the palette entry rather than reading the translation row out of it.
///
/// Reading that row as a position is silent and total: at bind pose it is zero
/// for every bone, so the whole rig seeds onto the model origin, and what hangs
/// off the character afterwards is the tangle the joints pull that into. The
/// shapes and joint anchors in `.phys` are bone-local — relative to the pivot —
/// so they only make sense against this frame.
sb::Transform BoneFrame(const Matrix44f& palette, const Vector3f& pivot) {
    sb::Transform xf;
    xf.rotation = RotationOf(palette);
    xf.position = TransformPoint(pivot, palette);
    return xf;
}

/// `.phys` stores an affine frame as three basis vectors plus an origin
/// (`PhysicsFrame`), which is what `dmQuatFromMtx` is handed.
///
/// **Each consecutive triple is one `dmMtx` *column*, and a `dmMtx` column is
/// the image of a basis vector** — measured, not inferred:
/// `Physics::LegacyLoadPhysData` @ 0x101724744 loads `[rec+0x3C]`, `[rec+0x40]`
/// and `[rec+0x44]` and packs them straight into `m_col[1]`. So `axisX` is the
/// image of local X, and in this codebase's **row-vector** `Matrix44f` the image
/// of a basis vector is a *row*.
///
/// Writing the axes down the columns instead transposes the frame, which for an
/// orthonormal basis is exactly its inverse — so every joint frame comes out as
/// the **conjugate rotation**. That is invisible in the anchors (those are
/// `origin`, untouched) and invisible at bind pose (all three frames of a
/// resting rig nearly agree), and it points every shoulder's cone and twist axis
/// the wrong way the moment the rig moves: the chains fold through themselves.
sb::Transform FrameToTransform(const ::whiteout::m2::PhysicsFrame& f) {
    Matrix44f m = Matrix44f::identity();
    m.data[0][0] = f.axisX.x; m.data[0][1] = f.axisX.y; m.data[0][2] = f.axisX.z;
    m.data[1][0] = f.axisY.x; m.data[1][1] = f.axisY.y; m.data[1][2] = f.axisY.z;
    m.data[2][0] = f.axisZ.x; m.data[2][1] = f.axisZ.y; m.data[2][2] = f.axisZ.z;
    sb::Transform xf;
    xf.rotation = RotationOf(m);
    xf.position = ToVec4(f.origin);
    return xf;
}

f32 Length3(const sb::Vec4& v) {
    return std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z);
}

/// @brief `.phys` joint angles are **degrees**; Domino's are radians.
///
/// `ShoulderJoint::coneAngle`'s own doc in WhiteoutLib says the loader converts on the way in.
/// It does not — `binary_parse_visitor/phys.cpp` reads the float straight through — so the
/// conversion has to happen here, and the comment is describing an intention rather than the
/// code. Measured on Lor'themar: cones of **60** and twists of **±20**, which are only
/// sensible as degrees.
///
/// Getting this wrong is silent and catastrophic. `dmShoulderJoint::Create` clamps the cone to
/// [10°, 170°] *expressed in radians*, and Snowball reproduces the clamp — so a cone handed
/// over as 60 does not blow up, it saturates at 170°. Every joint in the rig becomes a free
/// ball joint that still looks like a configured cone in a debug dump, and the cloth folds
/// through itself and through the body.
constexpr f32 kDegreesToRadians = 3.14159265f / 180.0f;

/// @brief A frame joint's two frames, `(position, quaternion)` per body, as retail's
///        `PhysicsDef_BuildJointDefs` writes them (`PHYS_FORMAT.md` §4.3).
void SetFrames(sb::JointDef& def, const ::whiteout::m2::PhysicsFrame& a,
               const ::whiteout::m2::PhysicsFrame& b) {
    const sb::Transform fa = FrameToTransform(a);
    const sb::Transform fb = FrameToTransform(b);
    def.localAnchorA = fa.position;
    def.localFrameA = fa.rotation;
    def.localAnchorB = fb.position;
    def.localFrameB = fb.rotation;
}

/// The motor mode is the low byte of the file's word (`PHYS_FORMAT.md` §3.8).
sb::MotorMode MotorModeOf(::whiteout::u32 mode) {
    return static_cast<sb::MotorMode>(mode & 0xFFu);
}

// ---------------------------------------------------------------------------

/// `Phys_GetCollisionMaskForCategory`: the include mask a category collides with, from the table
/// `Physics_InitializeConsole` fills (`PHYS_FORMAT.md` §4.4). Zero for anything unlisted.
u16 MaskForCategory(u16 category) {
    switch (category) {
    case 0x001: return 0x001A;
    case 0x002: return 0x000F;
    case 0x004: return 0x001A;
    case 0x008: return 0x0027;
    case 0x010: return 0x0097;
    case 0x020: return 0x00A2;
    case 0x040: return 0x0007;
    case 0x080: return 0x0020;
    case 0x100: return 0x0200;
    case 0x200: return 0x0100;
    default: return 0;
    }
}

/// `2 * dq (x) conj(q) / dt`: the angular velocity that turns `q` into `target` in one step.
/// Routed through `QuatMultiply` rather than expanded by hand: an expansion here once had the
/// cross-product term negated, which is a no-op standing still and spins every collider
/// backwards the moment an animation plays.
sb::Vec4 SpinToward(const sb::Vec4& q, const sb::Vec4& target, f32 invDt) {
    const sb::Vec4 dq{target.x - q.x, target.y - q.y, target.z - q.z, target.w - q.w};
    const sb::Vec4 w = sb::QuatMultiply(dq, sb::Vec4{-q.x, -q.y, -q.z, q.w});
    return sb::Vec4{2.0f * w.x * invDt, 2.0f * w.y * invDt, 2.0f * w.z * invDt, 0.0f};
}

/// `target`, or its negation when that is the nearer hemisphere to `q`.
sb::Vec4 NearHemisphere(const sb::Vec4& q, const sb::Vec4& target) {
    const f32 dot = q.x * target.x + q.y * target.y + q.z * target.z + q.w * target.w;
    return dot < 0.0f ? sb::Vec4{-target.x, -target.y, -target.z, -target.w} : target;
}

// ---------------------------------------------------------------------------

class WowPhysicsStage final : public IPoseStage {
public:
    explicit WowPhysicsStage(const ::whiteout::m2::Model& model) : scene_(shapes_, kGravity) {
        Build(model);
    }

    /// Nothing to write back: no dynamic body is grouped behind an anchor.
    bool Empty() const {
        return dynamicCount_ == 0;
    }

    void Run(FrameState& fs, const PoseStageContext& ctx) override;

    std::vector<BoneClaim> Claims() const override {
        return claims_;
    }

    /// A `.phys` rig needs no ground query and no aim target — everything it
    /// simulates comes out of the model file — so it does not belong behind the
    /// solver toggle.
    bool NeedsHostInputs() const override {
        return false;
    }

private:
    /// One `PhysicsBone`: a body the client drives or writes back, in the order
    /// `Phys_SyncBonesFromBodies` lays them out (`BuildOrder`).
    struct Link {
        i32 bone = -1;
        sb::BodyId body = -1;
        bool dynamic = false;
        /// The bone's bind-space origin. `.phys` geometry is expressed relative
        /// to it, and the palette does not carry it (see @ref BoneFrame).
        Vector3f pivot{};
        /// The share of the way to its bone a kinematic body is snapped each step.
        f32 follow = 0.9f;
        /// `PhysicsBody::attachment` after the client's defaulting (`BuildOrder`).
        u16 attachment = 0;
        /// Index into `claims_`, or -1 for a bone physics writes but does not own.
        i32 claim = -1;
        /// Where Seed put this body. Debug only — the baseline for "has the rig
        /// moved at all", which no per-frame delta can answer.
        sb::Vec4 seedPos{};
    };

    /// A snap: rotation `dq` and translation `dp` about `centre`, the snapped body's old origin.
    struct Delta {
        sb::Vec4 dp{};
        sb::Vec4 dq{0.0f, 0.0f, 0.0f, 1.0f};
        sb::Vec4 centre{};
    };

    /// The per-step thresholds `Physics_Update` hands the ragdolls: the snap ramps from the
    /// follow factor to a full teleport between `lo` and `hi`.
    struct Ramp {
        f32 linearLo = 0.0f, linearHi = 0.0f;
        f32 angularLo = 0.0f, angularHi = 0.0f;
    };

    i32 BoneOf(sb::BodyId id) const {
        for (const Link& l : links_) {
            if (l.body == id) return l.bone;
        }
        return -1;
    }

    void Build(const ::whiteout::m2::Model& model);
    void BuildOrder(const ::whiteout::m2::Model& model, const std::vector<sb::BodyId>& bodyOf,
                    const std::vector<u8>& kinematic);
    void Seed(const FrameState& fs);
    sb::Transform Target(const Link& l, const FrameState& fs) const;
    bool Sync(const Link& l, const FrameState& fs, f32 invDt, const Ramp& ramp, Delta* delta);
    void Carry(sb::BodyId body, const Delta& d);
    std::size_t CarryFollowing(std::size_t i, const Delta& d);
    void PreStep(const FrameState& fs, f32 dt);
    void WriteBack(FrameState& fs);
    void Debug();

    sb::ShapeStore shapes_;
    sb::Scene scene_;
    std::vector<Link> links_;
    std::vector<BoneClaim> claims_;
    /// Index into `links_` of the ragdoll's root, or -1.
    i32 root_ = -1;
    std::size_t dynamicCount_ = 0;
    /// PHYT 0 and 1: kinematic bodies follow the model, not their bones.
    bool followsModel_ = false;
    i32 positionIterations_ = kSharedPositionIterations;
    bool seeded_ = false;
    int debugFrame_ = 0;
};

void WowPhysicsStage::Build(const ::whiteout::m2::Model& model) {
    namespace w2 = ::whiteout::m2;
    const w2::PhysicsData& phys = *model.physics;
    const std::size_t boneCount = model.bones.size();
    int fixtureCount = 0, jointCount = 0, skippedShapes = 0;
    const bool debug = std::getenv("WDX_PHYSICS_DEBUG") != nullptr;

    // What `CM2Model_CreatePhysicsObject` makes of the model (`PHYS_FORMAT.md` §3.10): PHYT 0 and
    // 1 are attachments whose anchors follow the model, 4 gets a world of its own solved with
    // twelve position iterations, and the category comes from the kind. A file with no PHYT is 0.
    const u32 kind = phys.phyt.value_or(0);
    followsModel_ = kind <= 1;
    positionIterations_ = kind == static_cast<u32>(w2::PhysicsObjectKind::PrivateWorldRagdoll)
                              ? kPrivatePositionIterations
                              : kSharedPositionIterations;
    const u16 category = kind <= 1 ? 0x20 : 0x10;
    // One positive group per model: a model's own fixtures always collide, whatever the masks.
    const sb::Filter filter{category, MaskForCategory(category), kGroupIndex};

    std::vector<sb::BodyId> bodyOf(phys.bodies.size(), -1);
    std::vector<u8> kinematic(phys.bodies.size(), 0);

    for (std::size_t i = 0; i < phys.bodies.size(); ++i) {
        const w2::PhysicsBody& pb = phys.bodies[i];

        sb::BodyDef def;
        // `.phys` inverts Domino's own enum: file 0 is the kinematic anchor, 1 dynamic, the rest
        // static (`PHYS_FORMAT.md` §3.1).
        def.type = pb.type == w2::PhysicsBodyType::Kinematic ? sb::BodyType::Kinematic
                   : pb.type == w2::PhysicsBodyType::Dynamic ? sb::BodyType::Dynamic
                                                             : sb::BodyType::Static;
        def.position = ToVec4(pb.position);
        def.linearDamping = pb.linearDamping;
        def.angularDamping = pb.angularDamping;
        def.gravityScale = pb.gravityScale;
        def.inertiaScale = pb.inertiaScale;
        // Retail sets the gyroscopic flag on every `.phys` body. It also forces sleeping off
        // and switches a far-off ragdoll off instead; the viewer lets a still chain sleep, and
        // the drive wakes it when its anchor moves.
        def.gyroscopic = true;
        def.allowSleep = true;

        const sb::BodyId body = scene_.AddBody(def);
        bodyOf[i] = body;

        int built = 0;
        const std::size_t first = static_cast<std::size_t>(std::max(0, pb.shapeIndex));
        const std::size_t count = static_cast<std::size_t>(std::max(0, pb.shapeCount));
        for (std::size_t s = first; s < first + count && s < phys.shapes.size(); ++s) {
            const w2::PhysicsShape& ps = phys.shapes[s];
            const std::size_t idx = static_cast<std::size_t>(std::max<i16>(0, ps.shapeIndex));
            sb::ShapeId shape = -1;
            f32 density = ps.density;

            switch (ps.shapeType) {
            case w2::PhysicsShapeType::Box:
                if (idx < phys.boxShapes.size()) {
                    const w2::BoxShape& b = phys.boxShapes[idx];
                    // A `.phys` box is a **polytope** to Domino, not a shape
                    // kind of its own: the client hands the transform and half
                    // extents over as polytope data.
                    shape = shapes_.Add(sb::MakeBox(ToVec4(b.halfExtents),
                                                    FrameToTransform(b.frame)));
                }
                break;
            case w2::PhysicsShapeType::Capsule:
                if (idx < phys.capsuleShapes.size()) {
                    const w2::CapsuleShape& c = phys.capsuleShapes[idx];
                    // Two endpoints, not centre-and-height.
                    shape = shapes_.Add(sb::Capsule{ToVec4(c.localPosition1),
                                                    ToVec4(c.localPosition2), c.radius});
                    density = WowCapsuleDensity(ps.density, c, phys.version);
                }
                break;
            case w2::PhysicsShapeType::Sphere:
                if (idx < phys.sphereShapes.size()) {
                    const w2::SphereShape& sp = phys.sphereShapes[idx];
                    shape = shapes_.Add(sb::Sphere{ToVec4(sp.localPosition), sp.radius});
                }
                break;
            case w2::PhysicsShapeType::Polytope:
                if (idx < phys.polytopeShapes.size()) {
                    const w2::PolytopeShape& hull = phys.polytopeShapes[idx];
                    std::vector<sb::Vec4> pts;
                    pts.reserve(hull.vertices.size());
                    for (const Vector3f& v : hull.vertices) {
                        pts.push_back(ToVec4(v));
                    }
                    if (pts.size() >= 4) {
                        // Rebuilt through our own hull builder rather than
                        // trusting the file's half-edge table: a corrupt table
                        // would otherwise reach the narrowphase intact.
                        shape = shapes_.Add(sb::MakePolytope(pts));
                    }
                }
                break;
            }

            // Every `.phys` fixture is continuous in retail, which keeps a falling chain from
            // tunnelling the ground. -1 is a shape Snowball refused (a non-finite hull point, say).
            sb::FixtureId fixture = -1;
            if (shape >= 0) {
                sb::FixtureDef fd;
                fd.shape = shape;
                fd.density = density;
                fd.friction = ps.friction;
                fd.restitution = ps.restitution;
                fd.filter = filter;
                fd.useContinuous = true;
                fixture = scene_.AddFixture(body, fd);
            }
            if (fixture >= 0) {
                ++fixtureCount;
                ++built;
                if (debug) {
                    std::fprintf(stderr, "[phys]   fixture bone %d shapeType=%d density=%g\n",
                                 static_cast<int>(pb.boneIndex), static_cast<int>(ps.shapeType),
                                 density);
                }
            } else {
                ++skippedShapes;
            }
        }
        // A body with no shapes has no mass to simulate; the client makes it kinematic.
        if (built == 0 && def.type != sb::BodyType::Kinematic) {
            scene_.SetBodyType(body, sb::BodyType::Kinematic);
        }
        kinematic[i] = scene_.Get(body).type == sb::BodyType::Kinematic ? 1u : 0u;
    }

    BuildOrder(model, bodyOf, kinematic);

    for (const w2::PhysicsJoint& pj : phys.joints) {
        if (pj.bodyAIndex >= bodyOf.size() || pj.bodyBIndex >= bodyOf.size()) {
            continue;
        }
        const sb::BodyId a = bodyOf[pj.bodyAIndex];
        const sb::BodyId b = bodyOf[pj.bodyBIndex];
        if (a < 0 || b < 0) {
            continue;
        }
        const std::size_t id = static_cast<std::size_t>(std::max<i16>(0, pj.jointId));

        sb::JointDef def;
        def.bodyA = a;
        def.bodyB = b;
        // Every WoW joint def leaves this false, which is what keeps the two
        // halves of a chain from colliding at the hinge.
        def.collideConnected = false;

        // Retail's mapping, family by family (`PHYS_FORMAT.md` §4.3): frames as
        // `(position, quaternion)` per body, angles converted, `enableLimit` derived as
        // `upper > lower` because the file stores no enable, and the motor fields straight
        // through.
        switch (pj.jointType) {
        case w2::PhysicsJointType::Spherical: {
            if (id >= phys.sphericalJoints.size()) continue;
            const w2::SphericalJoint& sj = phys.sphericalJoints[id];
            def.kind = sb::JointKind::Spherical;
            def.localAnchorA = ToVec4(sj.anchorA);
            def.localAnchorB = ToVec4(sj.anchorB);
            def.frictionTorque = sj.frictionTorque;
            break;
        }
        case w2::PhysicsJointType::Shoulder: {
            if (id >= phys.shoulderJoints.size()) continue;
            const w2::ShoulderJoint& sj = phys.shoulderJoints[id];
            def.kind = sb::JointKind::Shoulder;
            SetFrames(def, sj.frameA, sj.frameB);
            def.coneAngle = sj.coneAngle * kDegreesToRadians;
            def.lower = sj.lowerTwistAngle * kDegreesToRadians;
            def.upper = sj.upperTwistAngle * kDegreesToRadians;
            def.enableLimit = def.upper > def.lower;
            def.motorMode = MotorModeOf(sj.motorMode);
            def.maxMotorTorque = sj.maxMotorTorque;
            def.motorHertz = sj.motorFrequencyHz;
            def.motorDampingRatio = sj.motorDampingRatio;
            break;
        }
        case w2::PhysicsJointType::Weld: {
            if (id >= phys.weldJoints.size()) continue;
            const w2::WeldJoint& wj = phys.weldJoints[id];
            def.kind = sb::JointKind::Weld;
            SetFrames(def, wj.frameA, wj.frameB);
            // Zero hertz is a rigid axis. `unused70` (WLJ3+112) is read by nothing.
            def.angularHertz = wj.angularFrequencyHz;
            def.angularDampingRatio = wj.angularDampingRatio;
            def.linearHertz = wj.linearFrequencyHz;
            def.linearDampingRatio = wj.linearDampingRatio;
            break;
        }
        case w2::PhysicsJointType::Distance: {
            if (id >= phys.distanceJoints.size()) continue;
            const w2::DistanceJoint& dj = phys.distanceJoints[id];
            def.kind = sb::JointKind::Distance;
            def.localAnchorA = ToVec4(dj.localAnchorA);
            def.localAnchorB = ToVec4(dj.localAnchorB);
            // A rod: both lengths the authored distance, rigid at damping 0.7.
            def.minLength = dj.distance;
            def.maxLength = dj.distance;
            def.hertz = 0.0f;
            def.dampingRatio = 0.7f;
            break;
        }
        case w2::PhysicsJointType::Revolute: {
            if (id >= phys.revoluteJoints.size()) continue;
            const w2::RevoluteJoint& rj = phys.revoluteJoints[id];
            def.kind = sb::JointKind::Revolute;
            SetFrames(def, rj.frameA, rj.frameB);
            def.lower = rj.lowerAngle * kDegreesToRadians;
            def.upper = rj.upperAngle * kDegreesToRadians;
            def.enableLimit = def.upper > def.lower;
            def.motorMode = MotorModeOf(rj.motorMode);
            def.maxMotorTorque = rj.maxMotorTorque;
            def.motorHertz = rj.motorFrequencyHz;
            def.motorDampingRatio = rj.motorDampingRatio;
            break;
        }
        case w2::PhysicsJointType::Prismatic: {
            if (id >= phys.prismaticJoints.size()) continue;
            const w2::PrismaticJoint& pr = phys.prismaticJoints[id];
            def.kind = sb::JointKind::Prismatic;
            SetFrames(def, pr.frameA, pr.frameB);
            // Distances, not converted.
            def.lower = pr.lowerLimit;
            def.upper = pr.upperLimit;
            def.enableLimit = def.upper > def.lower;
            def.motorMode = MotorModeOf(pr.motorMode);
            def.maxMotorTorque = pr.maxMotorForce;
            def.motorHertz = pr.motorFrequencyHz;
            def.motorDampingRatio = pr.motorDampingRatio;
            // Retail writes the speed into the live joint after creation. The reference
            // translation has no Snowball slot; it is zero in all twelve corpus prismatics.
            def.motorSpeed = pr.motorSpeed;
            break;
        }
        default:
            continue;
        }
        if (scene_.AddJoint(def) < 0) {
            continue;
        }
        ++jointCount;

        if (debug) {
            std::fprintf(stderr,
                         "[phys] joint filetype=%d kind=%d %d(%s) -> %d(%s) cone=%g limit=[%g %g] "
                         "motor=%d torque=%g hz=%g\n",
                         static_cast<int>(pj.jointType), static_cast<int>(def.kind), BoneOf(a),
                         scene_.Get(a).IsDynamic() ? "dyn" : "kine", BoneOf(b),
                         scene_.Get(b).IsDynamic() ? "dyn" : "kine", def.coneAngle, def.lower,
                         def.upper, static_cast<int>(def.motorMode), def.maxMotorTorque,
                         def.motorHertz);
        }
    }

    // The ground. The shipped client collides cloth against the world collider; the viewer's
    // world is the grid (ground_plane.h), so one static slab whose top face is the grid plane
    // stands in for it. Category 0x2 is the one every `.phys` include mask accepts. The friction
    // is a viewer choice, not a recovered material. `WDX_PHYSICS_GROUND=0` removes it.
    {
        const char* g = std::getenv("WDX_PHYSICS_GROUND");
        if (!(g != nullptr && g[0] == '0' && g[1] == '\0')) {
            using namespace renderer::physics;
            sb::BodyDef groundDef;
            groundDef.type = sb::BodyType::Static;
            const sb::BodyId ground = scene_.AddBody(groundDef);
            sb::Transform xf;
            xf.position = sb::Vec4{0.0f, 0.0f, kGroundZ - kGroundSlabThickness, 0.0f};
            sb::FixtureDef fd;
            fd.shape = shapes_.Add(sb::MakeBox(
                sb::Vec4{kGroundSlabHalfExtent, kGroundSlabHalfExtent, kGroundSlabThickness, 0.0f},
                xf));
            fd.density = 0.0f;
            fd.friction = 0.8f;
            fd.filter = sb::Filter{0x2, 0xFFFF, 0};
            scene_.AddFixture(ground, fd);
        }
    }

    // **Print the mass.** A massless dynamic body still falls but no joint can hold it, which
    // reads as "the joints are broken" and is invisible in a dump of bodies or positions.
    if (debug) {
        std::fprintf(stderr,
                     "[phys] PHYT=%u follows-model=%d posIters=%d bodies=%zu listed=%zu dyn=%zu "
                     "root=%d fixtures=%d joints=%d/%zu skipped=%d\n",
                     kind, followsModel_ ? 1 : 0, positionIterations_, phys.bodies.size(),
                     links_.size(), dynamicCount_, root_, fixtureCount, jointCount,
                     phys.joints.size(), skippedShapes);
        for (const Link& l : links_) {
            const sb::Body& b = scene_.Get(l.body);
            std::fprintf(stderr,
                         "[phys]   bone %d %s mass=%g fixtures=%d follow=%g attach=0x%04x "
                         "claimed=%d\n",
                         l.bone, l.dynamic ? "dyn " : "kine", b.mass, b.fixtureCount, l.follow,
                         static_cast<unsigned>(l.attachment), l.claim >= 0 ? 1 : 0);
        }
    }
}

/// @brief The `PhysicsBone` array, as `Phys_SyncBonesFromBodies` lays it out.
///
/// Every kinematic body, each followed by the dynamic bodies naming it as their parent when it
/// carries `kPhysicsAttachmentHasChildren`; the one carrying `kPhysicsAttachmentRagdollRoot` is
/// the root. A file whose kinematic bodies name no children is given one parent: the first
/// kinematic body, with every body after it hanging off it. Only the bodies listed are driven or
/// written back — every dynamic body in the corpus is.
void WowPhysicsStage::BuildOrder(const ::whiteout::m2::Model& model,
                                 const std::vector<sb::BodyId>& bodyOf,
                                 const std::vector<u8>& kinematic) {
    namespace w2 = ::whiteout::m2;
    const w2::PhysicsData& phys = *model.physics;
    const std::size_t n = phys.bodies.size();

    std::vector<u16> attach(n, 0);
    bool anyParent = false;
    for (std::size_t i = 0; i < n; ++i) {
        attach[i] = phys.bodies[i].attachment;
        anyParent = anyParent || (kinematic[i] != 0u &&
                                  (attach[i] & w2::kPhysicsAttachmentHasChildren) != 0u);
    }
    if (!anyParent) {
        u16 parent = 0;
        bool found = false;
        for (std::size_t i = 0; i < n; ++i) {
            if (kinematic[i] != 0u && !found) {
                parent = static_cast<u16>(i);
                found = true;
                attach[i] = w2::kPhysicsAttachmentHasChildren;
            } else {
                attach[i] = parent;
            }
        }
    }

    // A PHAO list the model's owner is not on replaces every authored follow factor. The viewer
    // shows a model without an owner, so a list means the flat factor.
    const bool unlisted = phys.allowList.has_value() && !phys.allowList->keys.empty();
    const auto link = [&](std::size_t i) {
        const w2::PhysicsBody& pb = phys.bodies[i];
        Link l;
        l.bone = pb.boneIndex < model.bones.size() ? static_cast<i32>(pb.boneIndex) : -1;
        l.body = bodyOf[i];
        l.dynamic = kinematic[i] == 0u;
        l.pivot = l.bone >= 0 ? model.bones[static_cast<std::size_t>(l.bone)].pivot : Vector3f{};
        l.follow = unlisted ? kUnlistedHostFollow : pb.followFactor;
        l.attachment = attach[i];
        // A dynamic body's matrix replaces its bone's animation only on a bone flagged
        // `Kinematic`: `CM2Model_AnimateBone` tests the file bit with the runtime one physics
        // sets, and without it the bone animates and its children with it. Every dynamic bone
        // in the corpus carries it.
        if (l.dynamic && l.bone >= 0 &&
            (model.bones[static_cast<std::size_t>(l.bone)].flags &
             static_cast<u32>(w2::BoneFlag::Kinematic)) != 0u) {
            l.claim = static_cast<i32>(claims_.size());
            claims_.push_back(BoneClaim{l.bone, Matrix44f::identity()});
        }
        dynamicCount_ += l.dynamic && l.bone >= 0 ? 1u : 0u;
        links_.push_back(l);
    };

    for (std::size_t v = 0; v < n; ++v) {
        if (kinematic[v] == 0u || scene_.Get(bodyOf[v]).type != sb::BodyType::Kinematic) {
            continue;
        }
        if ((attach[v] & w2::kPhysicsAttachmentRagdollRoot) != 0u) {
            root_ = static_cast<i32>(links_.size());
        }
        link(v);
        if ((attach[v] & w2::kPhysicsAttachmentHasChildren) == 0u) {
            continue;
        }
        for (std::size_t d = 0; d < n; ++d) {
            if (kinematic[d] == 0u && scene_.Get(bodyOf[d]).type == sb::BodyType::Dynamic &&
                attach[d] == v) {
                link(d);
            }
        }
    }
}

/// The first frame's teleport: every body onto its bone's animated pivot — the model's origin
/// when it has no bone — in the model's orientation, at rest.
void WowPhysicsStage::Seed(const FrameState& fs) {
    for (Link& l : links_) {
        sb::Transform xf;
        if (l.bone >= 0 && static_cast<std::size_t>(l.bone) < fs.boneWorldMatrices.size()) {
            xf.position = TransformPoint(l.pivot, fs.boneWorldMatrices[static_cast<std::size_t>(l.bone)]);
        }
        scene_.SetTransform(l.body, xf);
        scene_.SetLinearVelocity(l.body, sb::Vec4{});
        scene_.SetAngularVelocity(l.body, sb::Vec4{});
        l.seedPos = xf.position;
    }
    seeded_ = true;
}

/// Where a kinematic body is driven: its bone's animated frame, or, for an attachment (PHYT 0
/// and 1) or a body with no bone, the model's own transform.
sb::Transform WowPhysicsStage::Target(const Link& l, const FrameState& fs) const {
    if (followsModel_ || l.bone < 0 ||
        static_cast<std::size_t>(l.bone) >= fs.boneWorldMatrices.size()) {
        return sb::Transform{};
    }
    return BoneFrame(fs.boneWorldMatrices[static_cast<std::size_t>(l.bone)], l.pivot);
}

/// @brief `PhysicsRagdoll_SyncKinematicBones`: snap a kinematic body part of the way to its
///        target and hand the rest to the solver as velocity.
///
/// The share is the body's follow factor, ramping to a full teleport as the speed the motion
/// would take crosses the step's thresholds. Returns whether it moved, and the snap in @p delta
/// for the bodies it carries.
bool WowPhysicsStage::Sync(const Link& l, const FrameState& fs, f32 invDt, const Ramp& ramp,
                           Delta* delta) {
    const sb::Transform target = Target(l, fs);
    const sb::Body& b = scene_.Get(l.body);
    const sb::Vec4 q = b.transform.rotation;
    const sb::Vec4 p = b.transform.position;
    const sb::Vec4 lc = b.localCentre;
    const sb::Vec4 goalRot = NearHemisphere(q, target.rotation);

    // The body turns about its centre of mass, so it is the centre that is sent where the
    // target pose puts it.
    const sb::Vec4 centre = p + sb::QuatRotate(q, lc);
    const sb::Vec4 goal = target.position + sb::QuatRotate(target.rotation, lc);
    const sb::Vec4 v = (goal - centre) * invDt;
    const sb::Vec4 w = SpinToward(q, goalRot, invDt);

    // A sleeping anchor the pose barely moves is left asleep where it is; one it moves is
    // woken first, which clears its velocity.
    if (b.sleeping) {
        if ((std::max)(Length3(v), Length3(w)) < kWakeSpeed) {
            return false;
        }
        scene_.Wake(l.body);
    }

    const auto share = [&](f32 speed, f32 lo, f32 hi) {
        if (!(speed > lo)) return 0.0f;
        if (speed > hi) return 1.0f;
        return std::clamp((speed - lo) / (hi - lo), 0.0f, 1.0f) * (1.0f - l.follow) + l.follow;
    };
    const f32 t = (std::max)({l.follow, share(Length3(v), ramp.linearLo, ramp.linearHi),
                              share(Length3(w), ramp.angularLo, ramp.angularHi)});
    if (!(t > 0.0f)) {
        scene_.SetLinearVelocity(l.body, v);
        scene_.SetAngularVelocity(l.body, w);
        return false;
    }

    sb::Transform snapped;
    const sb::Vec4 blended{q.x + (goalRot.x - q.x) * t, q.y + (goalRot.y - q.y) * t,
                           q.z + (goalRot.z - q.z) * t, q.w + (goalRot.w - q.w) * t};
    const f32 len2 = blended.x * blended.x + blended.y * blended.y + blended.z * blended.z +
                     blended.w * blended.w;
    snapped.rotation = len2 > 1e-35f ? sb::QuatNormalize(blended) : q;
    const sb::Vec4 centreSnapped = centre + (goal - centre) * t;
    snapped.position = centreSnapped - sb::QuatRotate(snapped.rotation, lc);
    scene_.SetTransform(l.body, snapped);

    // The residual becomes velocity rather than being snapped away: that is what the contact
    // solver reads, and it is why the cloth is dragged instead of merely displaced.
    scene_.SetLinearVelocity(l.body, (goal - centreSnapped) * invDt);
    scene_.SetAngularVelocity(l.body, SpinToward(snapped.rotation,
                                                 NearHemisphere(snapped.rotation, target.rotation),
                                                 invDt));
    if (delta != nullptr) {
        delta->dq = sb::QuatMultiply(snapped.rotation, sb::Vec4{-q.x, -q.y, -q.z, q.w});
        delta->dp = snapped.position - p;
        delta->centre = p;
    }
    return true;
}

/// Move a dynamic body rigidly with a snap, leaving its velocity alone.
void WowPhysicsStage::Carry(sb::BodyId body, const Delta& d) {
    const f32 turn = std::abs(1.0f - std::abs(d.dq.w));
    if (Length3(d.dp) + turn == 0.0f) {
        return;
    }
    if (scene_.Get(body).sleeping) {
        scene_.Wake(body);
    }
    const sb::Transform& xf = scene_.Get(body).transform;
    sb::Transform carried;
    carried.position = d.centre + d.dp + sb::QuatRotate(d.dq, xf.position - d.centre);
    carried.rotation = sb::QuatNormalize(sb::QuatMultiply(d.dq, xf.rotation));
    scene_.SetTransform(body, carried);
}

/// Carry the dynamic bodies grouped behind entry @p i; returns the last one carried.
std::size_t WowPhysicsStage::CarryFollowing(std::size_t i, const Delta& d) {
    std::size_t j = i + 1;
    for (; j < links_.size() && links_[j].dynamic; ++j) {
        Carry(links_[j].body, d);
    }
    return j - 1;
}

/// @brief `PhysicsRagdoll_PreStep`, for a live model: sync the root, then every other kinematic
///        body, carrying the dynamic bodies grouped behind each.
///
/// A parent carries its group by its own snap, or by the root's when the ragdoll has one; a
/// kinematic body with no children, and the root's own entry, carry what follows by the root's.
/// Retail turns the root's snap about the parent's old origin in the first of those cases; here
/// it turns about the root's, which is the snap it is.
void WowPhysicsStage::PreStep(const FrameState& fs, f32 dt) {
    const f32 invDt = 1.0f / dt;
    const f32 rate = (std::min)(invDt, kMaxRate);
    const Ramp ramp{0.25f * rate, 0.5f * rate, 0.125f * kPi * rate, 0.25f * kPi * rate};

    Delta rootDelta;
    if (root_ >= 0) {
        Sync(links_[static_cast<std::size_t>(root_)], fs, invDt, ramp, &rootDelta);
    }
    for (std::size_t i = 0; i < links_.size(); ++i) {
        const Link& l = links_[i];
        if (l.dynamic || static_cast<i32>(i) == root_) {
            if (root_ >= 0) {
                i = CarryFollowing(i, rootDelta);
            }
            continue;
        }
        const bool parent = l.attachment == ::whiteout::m2::kPhysicsAttachmentHasChildren;
        Delta own;
        if (!Sync(l, fs, invDt, ramp, parent ? &own : nullptr)) {
            continue;
        }
        if (parent) {
            i = CarryFollowing(i, root_ >= 0 ? rootDelta : own);
        } else if (root_ >= 0) {
            i = CarryFollowing(i, rootDelta);
        }
    }
}

/// `Physics_PostStepAll`: every listed dynamic body's pose onto its bone.
void WowPhysicsStage::WriteBack(FrameState& fs) {
    for (const Link& l : links_) {
        if (!l.dynamic || l.bone < 0 ||
            static_cast<std::size_t>(l.bone) >= fs.boneWorldMatrices.size()) {
            continue;
        }
        const Matrix44f m = ToMatrix(scene_.Get(l.body).transform, l.pivot);
        fs.boneWorldMatrices[static_cast<std::size_t>(l.bone)] = m;
        if (l.claim >= 0) {
            claims_[static_cast<std::size_t>(l.claim)].transform = m;
        }
    }
}

void WowPhysicsStage::Run(FrameState& fs, const PoseStageContext& ctx) {
    if (links_.empty() || fs.boneWorldMatrices.empty()) {
        return;
    }
    if (!seeded_) {
        Seed(fs);
        return;
    }

    // Real time, not animation time: a paused actor's cloth still settles, and
    // that is what `PoseStageContext::frameDtMs` exists to say.
    const f32 dt = std::min(static_cast<f32>(ctx.frameDtMs) * 0.001f, kMaxStep);
    if (dt <= 0.0f) {
        return;
    }
    PreStep(fs, dt);
    scene_.Step(dt, kVelocityIterations, positionIterations_);
    WriteBack(fs);
    if (std::getenv("WDX_PHYSICS_DEBUG") != nullptr) {
        Debug();
    }
}

void WowPhysicsStage::Debug() {
    ++debugFrame_;
    // **Displacement from the seed pose, not from the animated one**: a claimed bone's entry in
    // the palette *is* last frame's physics result, so comparing against it measures physics
    // against itself.
    if (debugFrame_ % 200 == 0) {
        f32 worst = 0.0f, drop = 0.0f;
        i32 worstBone = -1;
        for (const Link& l : links_) {
            if (!l.dynamic) continue;
            const sb::Vec4& p = scene_.Get(l.body).transform.position;
            const f32 d = Length3(p - l.seedPos);
            if (d > worst) { worst = d; worstBone = l.bone; }
            drop = std::min(drop, p.z - l.seedPos.z);
        }
        // **Are the joints holding?** Every family joins `localAnchorA` on A to `localAnchorB`
        // on B, so the gap between their world images reads how well the position pass converged.
        f32 worstSep = 0.0f;
        i32 sepBone = -1;
        for (i32 j = 0; j < scene_.JointCount(); ++j) {
            const sb::Joint& jt = scene_.GetJoint(j);
            const sb::Transform& ta = scene_.Get(jt.bodyA).transform;
            const sb::Transform& tb = scene_.Get(jt.bodyB).transform;
            const sb::Vec4 onA = ta.position + sb::QuatRotate(ta.rotation, jt.def.localAnchorA);
            const sb::Vec4 onB = tb.position + sb::QuatRotate(tb.rotation, jt.def.localAnchorB);
            const f32 sep = Length3(onB - onA);
            if (sep > worstSep) { worstSep = sep; sepBone = BoneOf(jt.bodyB); }
        }
        std::fprintf(stderr,
                     "[phys] f%d moved-from-seed max=%.4f (bone %d) lowest dz=%.4f joint "
                     "separation max=%.4f (bone %d)\n",
                     debugFrame_, worst, worstBone, drop, worstSep, sepBone);
    }
    // Contact count: cloth that hangs correctly but is never asked to collide looks the same as
    // cloth that collides, unless you count the pairs the broadphase found.
    if (debugFrame_ % 100 == 1) {
        int touching = 0;
        for (sb::ContactId c = scene_.FirstContact(); c >= 0; c = scene_.NextContact(c)) {
            const sb::Contact* ct = scene_.GetContact(c);
            if (ct == nullptr) break;
            touching += ct->touching ? 1 : 0;
        }
        std::fprintf(stderr, "[phys] f%d contacts=%d touching=%d\n", debugFrame_,
                     scene_.ContactCount(), touching);
    }
}

} // namespace

Matrix44f RoundTripBoneFrame(const Matrix44f& palette, const Vector3f& pivot) {
    return ToMatrix(BoneFrame(palette, pivot), pivot);
}

std::vector<::whiteout::u16> WowPolytopeEdges(const ::whiteout::m2::PolytopeShape& hull) {
    std::vector<::whiteout::u16> out;
    out.reserve(hull.edges.size());
    for (std::size_t e = 0; e < hull.edges.size(); ++e) {
        if (hull.edges[e].twinOffset <= 0) {
            continue;
        }
        const std::size_t twin = e + static_cast<std::size_t>(hull.edges[e].twinOffset);
        if (twin >= hull.edges.size()) {
            continue;
        }
        const std::size_t a = hull.edges[e].originVertex;
        const std::size_t b = hull.edges[twin].originVertex;
        if (a >= hull.vertices.size() || b >= hull.vertices.size() || a == b) {
            continue;
        }
        out.push_back(static_cast<::whiteout::u16>(a));
        out.push_back(static_cast<::whiteout::u16>(b));
    }
    return out;
}

f32 WowCapsuleDensity(f32 density, const ::whiteout::m2::CapsuleShape& c, u16 version) {
    if (version > 4) {
        return density;
    }
    const f32 dx = c.localPosition2.x - c.localPosition1.x;
    const f32 dy = c.localPosition2.y - c.localPosition1.y;
    const f32 dz = c.localPosition2.z - c.localPosition1.z;
    const f32 r3 = c.radius * c.radius * c.radius;
    const f32 cylinder = std::sqrt(dx * dx + dy * dy + dz * dz) * kPi * c.radius * c.radius;
    const f32 authored = (4.0f / 3.0f) * kPi * r3 + cylinder;
    return authored > 0.0f ? density * ((4.0f / 3.0f) * r3 + cylinder) / authored : density;
}

std::unique_ptr<animation::IPoseStage> CreateWowPhysicsStage(const ::whiteout::m2::Model& model) {
    namespace w2 = ::whiteout::m2;
    if (!model.physics.has_value()) {
        return nullptr;
    }
    const w2::PhysicsData& phys = *model.physics;
    // What 12.1 declines to build: a file past version 6 fails to load, a PFID the model's
    // SuppressPhysicsFile flag disowns is never read, and a vegetation phantom (PHYT 2) has no
    // bodies — it is pushed by units walking through it, and the viewer has none.
    if (phys.version > 6) {
        return nullptr;
    }
    if (model.physicsFileId.has_value() &&
        hasFlag(model.globalFlags.value, w2::GlobalFlag::SuppressPhysicsFile)) {
        return nullptr;
    }
    if (phys.phyt.value_or(0) == static_cast<u32>(w2::PhysicsObjectKind::VegetationPhantom)) {
        return nullptr;
    }
    auto stage = std::make_unique<WowPhysicsStage>(model);
    // No dynamic body means nothing is ever written back, and an inert stage
    // still costs a virtual call and a claim copy per actor per frame.
    if (stage->Empty()) {
        return nullptr;
    }
    return stage;
}

} // namespace whiteout::flakes::renderer::profiles::wow
