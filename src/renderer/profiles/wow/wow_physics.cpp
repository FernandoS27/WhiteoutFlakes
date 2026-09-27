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

/// Gravity, in the model space this stage simulates in. `DOMINO_GLUE.md` §4:
/// the client creates its one `dmWorld` with `(0, 0, -10)` — z-up yards, and
/// **-10 rather than -9.81**, which is a tuning decision and not an
/// approximation of one. M2 model space is z-up too, so the vector carries
/// across unchanged.
constexpr sb::Vec4 kGravity{0.0f, 0.0f, -10.0f, 0.0f};

/// `Physics::Update` @ 0x101724ed0 takes a single variable step clamped to
/// 1/60 — no accumulator, no substepping. Below 60fps the simulation runs slow
/// rather than catching up (`DOMINO_GLUE.md` §4.1). Reproduced rather than
/// improved: a fixed-step accumulator here would settle cloth differently from
/// the client at every frame rate but one.
constexpr f32 kMaxStep = 1.0f / 60.0f;

/// The snap fraction from `KinematicGroup::PreStep` (`DOMINO_GLUE.md` §5.2).
/// The floor is a function-local static in the client, which is why the branch
/// that skips the snap is unreachable there: the root is *always* moved at
/// least 80% of the way to the animated pose, and the caps only push it further
/// toward a full teleport.
constexpr f32 kSnapFloor = 0.8f;
constexpr f32 kMaxAngularStep = 0.25f * 3.14159265f;  // 45 degrees per step
constexpr f32 kMaxLinearStep = 1.0f;                  // one yard per step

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

/// How far past a cap a required motion is, as a fraction in [0, 1).
f32 Excess(f32 magnitude, f32 cap) {
    return magnitude > cap && magnitude > 0.0f ? (magnitude - cap) / magnitude : 0.0f;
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

class WowPhysicsStage final : public IPoseStage {
public:
    explicit WowPhysicsStage(const ::whiteout::m2::Model& model) : scene_(shapes_, kGravity) {
        Build(model);
    }

    bool Empty() const {
        return links_.empty() || claims_.empty();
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
    struct Link {
        i32 bone = -1;
        sb::BodyId body = -1;
        bool dynamic = false;
        /// The bone's bind-space origin. `.phys` geometry is expressed relative
        /// to it, and the palette does not carry it (see @ref BoneFrame).
        Vector3f pivot{};
        /// Where Seed put this body. Debug only — the baseline for "has the rig
        /// moved at all", which is the question a stiff-looking chain poses and
        /// which no per-frame delta can answer.
        sb::Vec4 seedPos{};
    };

    i32 BoneOf(sb::BodyId id) const {
        for (const Link& l : links_) {
            if (l.body == id) return l.bone;
        }
        return -1;
    }

    void Build(const ::whiteout::m2::Model& model);
    void Seed(const FrameState& fs);
    void DriveKinematic(const FrameState& fs, f32 dt);
    void WriteBack(FrameState& fs);

    sb::ShapeStore shapes_;
    sb::Scene scene_;
    std::vector<Link> links_;
    std::vector<BoneClaim> claims_;
    bool seeded_ = false;
    int debugFrame_ = 0;
};

void WowPhysicsStage::Build(const ::whiteout::m2::Model& model) {
    namespace w2 = ::whiteout::m2;
    const w2::PhysicsData& phys = *model.physics;
    const std::size_t boneCount = model.bones.size();
    int fixtureCount = 0, jointCount = 0, skippedShapes = 0;
    const bool debug = std::getenv("WDX_PHYSICS_DEBUG") != nullptr;

    std::vector<sb::BodyId> bodyOf(phys.bodies.size(), -1);

    for (std::size_t i = 0; i < phys.bodies.size(); ++i) {
        const w2::PhysicsBody& pb = phys.bodies[i];
        if (pb.boneIndex >= boneCount) {
            continue;
        }

        sb::BodyDef def;
        // `.phys` inverts Domino's own enum: file 1 is dynamic and file 0 is
        // the kinematic anchor (`DOMINO_GLUE.md` §2.3). Domino in turn inverts
        // Box2D's, which is why this reads backwards twice and is still right.
        const bool dynamic = pb.type == w2::PhysicsBodyType::Dynamic;
        def.type = dynamic ? sb::BodyType::Dynamic : sb::BodyType::Kinematic;
        def.linearDamping = pb.linearDamping;
        def.angularDamping = pb.angularDamping;
        def.gravityScale = pb.gravityScale;
        def.inertiaScale = pb.inertiaScale;
        // As the client passes it: a still chain goes under, and the drive wakes
        // an anchor the animation moves, which wakes the chain through its joints.
        def.allowSleep = true;

        const sb::BodyId body = scene_.AddBody(def);
        bodyOf[i] = body;
        links_.push_back({static_cast<i32>(pb.boneIndex), body, dynamic,
                          model.bones[pb.boneIndex].pivot});

        const std::size_t first = static_cast<std::size_t>(std::max(0, pb.shapeIndex));
        const std::size_t count = static_cast<std::size_t>(std::max(0, pb.shapeCount));
        for (std::size_t s = first; s < first + count && s < phys.shapes.size(); ++s) {
            const w2::PhysicsShape& ps = phys.shapes[s];
            const std::size_t idx = static_cast<std::size_t>(std::max<i16>(0, ps.shapeIndex));
            sb::ShapeId shape = -1;

            switch (ps.shapeType) {
            case w2::PhysicsShapeType::Box:
                if (idx < phys.boxShapes.size()) {
                    const w2::BoxShape& b = phys.boxShapes[idx];
                    // A `.phys` box is a **polytope** to Domino, not a shape
                    // kind of its own: `CPhysicsBoxShapeDef::CreateInstance`
                    // sets `m_shapeType = 2` and hands the transform and half
                    // extents over as polytope data (§3.2).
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
                        // trusting the file's half-edge table: the topology is
                        // ours to choose (RE plan §4.4) and a corrupt table
                        // would otherwise reach the narrowphase intact.
                        shape = shapes_.Add(sb::MakePolytope(pts));
                    }
                }
                break;
            }

            // Every `.phys` fixture is continuous in retail (`PHYS_FORMAT.md` §3.3), which keeps a
            // falling chain from tunnelling the ground. -1 is a shape Snowball refused (a
            // non-finite hull point, say).
            sb::FixtureId fixture = -1;
            if (shape >= 0) {
                sb::FixtureDef fd;
                fd.shape = shape;
                fd.density = ps.density;
                fd.friction = ps.friction;
                fd.restitution = ps.restitution;
                fd.useContinuous = true;
                fixture = scene_.AddFixture(body, fd);
            }
            if (fixture >= 0) {
                ++fixtureCount;
                // Shape type next to the mass it produces: a whole shape family with no mass
                // association is invisible in every other view of the rig, and looks exactly
                // like a solver bug (see the joints-per-body dump below).
                if (debug) {
                    std::fprintf(stderr,
                                 "[phys]   fixture bone %d shapeType=%d density=%g scale=%g\n",
                                 static_cast<int>(pb.boneIndex), static_cast<int>(ps.shapeType),
                                 ps.density, ps.scale);
                }
            } else {
                ++skippedShapes;
            }
        }
    }

    auto boneOfBody = [&](sb::BodyId id) {
        for (const Link& l : links_) {
            if (l.body == id) return l.bone;
        }
        return -1;
    };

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
        // halves of a chain from colliding at the hinge (§3.4).
        def.collideConnected = false;

        // Retail's mapping, family by family (`PHYS_FORMAT.md` §4.3): frames as
        // `(position, quaternion)` per body, angles converted, `enableLimit` derived as
        // `upper > lower` because the file stores no enable, and the motor fields straight
        // through — `SHJ2`/`REV2`/`PRS2`'s spring included, which 6.0.1 zeroed.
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
            // Mode 0 on 19 of Lor'themar's 23 shoulders; the other four are mode 1 at a
            // 0.01 torque ceiling, which is a weak pull toward the rest pose, not a hold.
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
            // Zero hertz is a rigid axis. `unknown70` (WLJ3+112) is read by nothing.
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
            // `unknown70` is the motor speed retail writes into the live joint after
            // creation. `unknown68`, the reference translation, has no Snowball slot; it is
            // zero in all twelve corpus prismatics.
            def.motorSpeed = pr.unknown70;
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
                         "[phys] joint filetype=%d kind=%d %d(%s) -> %d(%s) "
                         "aA=(%.3f %.3f %.3f) aB=(%.3f %.3f %.3f) cone=%g limit=[%g %g] "
                         "motor=%d torque=%g hz=%g\n",
                         static_cast<int>(pj.jointType), static_cast<int>(def.kind),
                         boneOfBody(a), scene_.Get(a).IsDynamic() ? "dyn" : "kine",
                         boneOfBody(b), scene_.Get(b).IsDynamic() ? "dyn" : "kine",
                         def.localAnchorA.x, def.localAnchorA.y, def.localAnchorA.z,
                         def.localAnchorB.x, def.localAnchorB.y, def.localAnchorB.z,
                         def.coneAngle, def.lower, def.upper, static_cast<int>(def.motorMode),
                         def.maxMotorTorque, def.motorHertz);
        }
    }

    // The ground. The shipped client collides cloth against Domino's baked world collider
    // (`DOMINO_SPEC.md` phase 2h — the BVH the terrain bakes to); the viewer's world is the
    // grid, so a flat plane is what stands in for it: one static box whose top face is the
    // grid plane (ground_plane.h — shared with terrain IK and the SC2 stage). A box rather
    // than a halfspace because it is the shape the narrowphase already proves, and 100 yards
    // of it because model space is yards and nothing simulated leaves a model's own
    // neighbourhood.
    //
    // Two honest limits, both fine for a viewer: the plane lives in *model* space, so it is the
    // ground only while the host leaves the actor at the origin (this viewer does); and the
    // friction is a viewer choice, not a recovered material — the world collider's material
    // response has not been transcribed. `WDX_PHYSICS_GROUND=0` removes it.
    {
        const char* g = std::getenv("WDX_PHYSICS_GROUND");
        if (!(g != nullptr && g[0] == '0' && g[1] == '\0')) {
            using namespace renderer::physics;
            sb::BodyDef groundDef;
            groundDef.type = sb::BodyType::Static;
            const sb::BodyId ground = scene_.AddBody(groundDef);
            sb::Transform xf;
            xf.position = sb::Vec4{0.0f, 0.0f, kGroundZ - kGroundSlabThickness, 0.0f};
            const sb::ShapeId slab = shapes_.Add(sb::MakeBox(
                sb::Vec4{kGroundSlabHalfExtent, kGroundSlabHalfExtent, kGroundSlabThickness, 0.0f},
                xf));
            scene_.AddFixture(ground, slab, 0.0f, 0.8f, 0.0f);
        }
    }

    claims_.clear();
    for (const Link& l : links_) {
        if (l.dynamic) {
            claims_.push_back(BoneClaim{l.bone, Matrix44f::identity()});
        }
    }

    // **Print the mass.** A massless dynamic body still falls — gravity is applied to velocity
    // regardless of mass — but no joint can hold it, because every joint impulse is scaled by an
    // inverse mass of zero. It reads as "the joints are broken" and is not, and it is
    // invisible in a dump of bodies, joints or positions.
    //
    // This is not hypothetical: Snowball had no capsule mass association, so the eleven bodies
    // on Lor'themar's capsule fixtures came out at zero and the four chains hanging off them
    // fell through the floor while the sixteen polytope-shaped ones held perfectly.
    if (debug) {
        std::fprintf(stderr, "[phys] bodies=%zu dyn=%zu fixtures=%d joints=%d/%zu skipped=%d\n",
                     links_.size(), claims_.size(), fixtureCount, jointCount,
                     phys.joints.size(), skippedShapes);
        // Joints per body. A dynamic body that appears in no joint is attached
        // to nothing: it free-falls while every joint in the rig holds, which
        // is indistinguishable from "the solver is broken" unless you count.
        std::vector<int> jointsOn(links_.size(), 0);
        for (i32 j = 0; j < scene_.JointCount(); ++j) {
            const sb::Joint& jt = scene_.GetJoint(j);
            for (std::size_t k = 0; k < links_.size(); ++k) {
                if (links_[k].body == jt.bodyA || links_[k].body == jt.bodyB) {
                    ++jointsOn[k];
                }
            }
        }
        for (std::size_t k = 0; k < links_.size(); ++k) {
            const sb::Body& b = scene_.Get(links_[k].body);
            std::fprintf(stderr,
                         "[phys]   bone %d %s mass=%g fixtures=%d joints=%d gravityScale=%g "
                         "linDamp=%g angDamp=%g\n",
                         links_[k].bone, links_[k].dynamic ? "dyn " : "kine", b.mass,
                         b.fixtureCount, jointsOn[k], b.gravityScale, b.linearDamping,
                         b.angularDamping);
        }
    }
}

void WowPhysicsStage::Seed(const FrameState& fs) {
    for (Link& l : links_) {
        if (static_cast<std::size_t>(l.bone) >= fs.boneWorldMatrices.size()) {
            continue;
        }
        const Matrix44f& m = fs.boneWorldMatrices[static_cast<std::size_t>(l.bone)];
        const sb::Transform xf = BoneFrame(m, l.pivot);
        scene_.SetTransform(l.body, xf);
        scene_.SetLinearVelocity(l.body, sb::Vec4{});
        scene_.SetAngularVelocity(l.body, sb::Vec4{});
        l.seedPos = xf.position;
    }
    seeded_ = true;
}

void WowPhysicsStage::DriveKinematic(const FrameState& fs, f32 dt) {
    if (dt <= 0.0f) {
        return;
    }
    const f32 invDt = 1.0f / dt;

    for (const Link& l : links_) {
        if (l.dynamic || static_cast<std::size_t>(l.bone) >= fs.boneWorldMatrices.size()) {
            continue;
        }
        const Matrix44f& m = fs.boneWorldMatrices[static_cast<std::size_t>(l.bone)];
        const sb::Transform target = BoneFrame(m, l.pivot);
        const sb::Vec4 targetPos = target.position;
        sb::Vec4 targetRot = target.rotation;

        const sb::Transform& cur = scene_.Get(l.body).transform;

        // Hemisphere fix: q and -q are the same orientation, and interpolating
        // toward the far one takes the long way round — visibly, on a bone that
        // crosses the boundary mid-animation.
        const f32 dot = cur.rotation.x * targetRot.x + cur.rotation.y * targetRot.y +
                        cur.rotation.z * targetRot.z + cur.rotation.w * targetRot.w;
        if (dot < 0.0f) {
            targetRot = sb::Vec4{-targetRot.x, -targetRot.y, -targetRot.z, -targetRot.w};
        }

        const sb::Vec4 dp = targetPos - cur.position;
        const sb::Vec4 dq{targetRot.x - cur.rotation.x, targetRot.y - cur.rotation.y,
                          targetRot.z - cur.rotation.z, targetRot.w - cur.rotation.w};

        // A sleeping anchor is woken before it is moved -- waking clears its velocity -- and
        // one the pose barely moves stays put: placing a sleeper without waking it would leave
        // the chain asleep on it while the two drift apart.
        if (scene_.Get(l.body).sleeping) {
            if ((Length3(dp) + 2.0f * Length3(dq)) * invDt < kWakeSpeed) {
                continue;
            }
            scene_.Wake(l.body);
        }

        // §5.2: how far past the per-step caps the required motion is, floored
        // at 0.8. `t` is therefore never below 0.8 and rises to 1 for a large
        // move, which is what makes a warped character's cloth follow rather
        // than whip.
        const f32 t = std::min(1.0f, std::max(kSnapFloor,
            std::max(Excess(Length3(dp) * invDt, kMaxLinearStep * invDt),
                     Excess(2.0f * Length3(dq) * invDt, kMaxAngularStep * invDt))));

        sb::Transform snapped;
        snapped.position = cur.position + dp * t;
        snapped.rotation = sb::QuatNormalize(sb::Vec4{cur.rotation.x + dq.x * t,
                                                  cur.rotation.y + dq.y * t,
                                                  cur.rotation.z + dq.z * t,
                                                  cur.rotation.w + dq.w * t});
        scene_.SetTransform(l.body, snapped);

        // The residual becomes velocity rather than being snapped away. That is
        // what the contact solver reads, and it is why the cloth is dragged
        // instead of merely displaced — the whole point of the split.
        //
        // **The centre's velocity, not the origin's**: a kinematic body integrates
        // at its fixtures' centroid and turns about it, so the origin only lands
        // on `targetPos` if the centre is sent to where the target pose puts it.
        const sb::Vec4& lc = scene_.Get(l.body).localCentre;
        const sb::Vec4 targetCentre = targetPos + sb::QuatRotate(targetRot, lc);
        const sb::Vec4 snappedCentre = snapped.position + sb::QuatRotate(snapped.rotation, lc);
        scene_.SetLinearVelocity(l.body, (targetCentre - snappedCentre) * invDt);
        const sb::Vec4 rq{targetRot.x - snapped.rotation.x, targetRot.y - snapped.rotation.y,
                          targetRot.z - snapped.rotation.z, targetRot.w - snapped.rotation.w};
        // `IntegrateRotation` is `dq/dt = 0.5 * w (x) q` with **world-frame** w on the left, so
        // the inverse is `w = 2 * dq (x) conj(q)`. Routed through `QuatMultiply` rather than
        // expanded by hand: the expansion here had the cross-product term negated on all three
        // components, which is invisible at rest — `dq` is zero in a static pose — and turns
        // every moving collider's spin the wrong way the moment an animation plays.
        const sb::Vec4& q = snapped.rotation;
        const sb::Vec4 w = sb::QuatMultiply(rq, sb::Vec4{-q.x, -q.y, -q.z, q.w});
        scene_.SetAngularVelocity(l.body, sb::Vec4{2.0f * w.x * invDt, 2.0f * w.y * invDt,
                                                   2.0f * w.z * invDt, 0.0f});
    }
}

void WowPhysicsStage::WriteBack(FrameState& fs) {
    std::size_t claim = 0;
    for (const Link& l : links_) {
        if (!l.dynamic) {
            continue;
        }
        if (static_cast<std::size_t>(l.bone) < fs.boneWorldMatrices.size()) {
            const Matrix44f m = ToMatrix(scene_.Get(l.body).transform, l.pivot);
            fs.boneWorldMatrices[static_cast<std::size_t>(l.bone)] = m;
            if (claim < claims_.size()) {
                claims_[claim].transform = m;
            }
        }
        ++claim;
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

    const bool debug = std::getenv("WDX_PHYSICS_DEBUG") != nullptr;

    DriveKinematic(fs, dt);
    scene_.Step(dt);
    WriteBack(fs);

    // **Displacement from the seed pose, not from the animated one.** The
    // earlier probe here compared each simulated body against
    // `fs.boneWorldMatrices` and reported millimetres — which read as "the rig
    // tracks the animation closely" and was measuring nothing of the sort. A
    // claimed bone's entry in that array *is* last frame's physics result,
    // arriving back through the override path, so the comparison was physics
    // against itself: a per-frame delta wearing the label of an error.
    //
    // Against the seed it answers the question actually being asked — has
    // gravity moved this rig at all since it started.
    if (debug && (debugFrame_ + 1) % 200 == 0) {
        f32 worst = 0.0f, drop = 0.0f;
        i32 worstBone = -1;
        for (const Link& l : links_) {
            if (!l.dynamic) continue;
            const sb::Vec4& p = scene_.Get(l.body).transform.position;
            const f32 d = Length3(p - l.seedPos);
            if (d > worst) { worst = d; worstBone = l.bone; }
            drop = std::min(drop, p.z - l.seedPos.z);
        }
        std::fprintf(stderr, "[phys] f%d moved-from-seed max=%.4f (bone %d) lowest dz=%.4f\n",
                     debugFrame_ + 1, worst, worstBone, drop);

        // **Are the joints actually holding?** Every family joins `localAnchorA` on A to
        // `localAnchorB` on B, so the gap between their world images is a direct read of how
        // well the position constraint converged. A chain that has visibly come apart and one
        // that is merely posed oddly look the same in a wireframe; they do not look the same
        // here.
        f32 worstSep = 0.0f, worstCone = 0.0f;
        i32 sepJoint = -1, coneJoint = -1;
        for (i32 j = 0; j < scene_.JointCount(); ++j) {
            const sb::Joint& jt = scene_.GetJoint(j);
            const sb::Transform& ta = scene_.Get(jt.bodyA).transform;
            const sb::Transform& tb = scene_.Get(jt.bodyB).transform;
            const sb::Vec4 onA = ta.position + sb::QuatRotate(ta.rotation, jt.def.localAnchorA);
            const sb::Vec4 onB = tb.position + sb::QuatRotate(tb.rotation, jt.def.localAnchorB);
            const f32 sep = Length3(onB - onA);
            if (sep > worstSep) { worstSep = sep; sepJoint = BoneOf(jt.bodyB); }
            if (jt.def.kind != sb::JointKind::Shoulder) {
                continue;
            }
            // Cone: the angle between the two frames' local +Z against the limit it was given.
            auto axis = [](const sb::Vec4& q, const sb::Vec4& f) {
                return sb::QuatRotate(sb::QuatMultiply(q, f), sb::Vec4{0.0f, 0.0f, 1.0f, 0.0f});
            };
            const f32 dot = std::clamp(sb::Dot3(axis(ta.rotation, jt.def.localFrameA),
                                                axis(tb.rotation, jt.def.localFrameB)),
                                       -1.0f, 1.0f);
            const f32 over = std::acos(dot) - jt.coneAngle;
            if (over > worstCone) { worstCone = over; coneJoint = BoneOf(jt.bodyB); }
        }
        std::fprintf(stderr,
                     "[phys]      joint separation max=%.4f (bone %d), cone overshoot max=%.1f deg"
                     " (bone %d)\n",
                     worstSep, sepJoint, worstCone * 57.2957795f, coneJoint);
    }

    // Kinematic bodies never appear in Claims(), so a dump of the claimed
    // bones alone cannot tell "the chain sags off a fixed anchor" from "the
    // whole rig is falling". This prints both halves.
    if (std::getenv("WDX_PHYSICS_DEBUG") != nullptr) {
        ++debugFrame_;
        // Contact count. Cloth that hangs correctly but passes through the body
        // is indistinguishable from cloth that hangs correctly and is never
        // asked to collide, unless you count the pairs the broadphase found.
        if (debugFrame_ % 100 == 0 || debugFrame_ == 1) {
            int touching = 0, withKinematic = 0;
            std::string pairs;
            for (sb::ContactId c = scene_.FirstContact(); c >= 0;) {
                const sb::Contact* ct = scene_.GetContact(c);
                if (ct == nullptr) break;
                if (ct->touching) {
                    ++touching;
                    const bool kine = !scene_.Get(ct->bodyA).IsDynamic() ||
                                      !scene_.Get(ct->bodyB).IsDynamic();
                    if (kine) {
                        ++withKinematic;
                        char buf[32];
                        std::snprintf(buf, sizeof buf, " %d-%d", BoneOf(ct->bodyA),
                                      BoneOf(ct->bodyB));
                        pairs += buf;
                    }
                }
                c = scene_.NextContact(c);
            }
            std::fprintf(stderr, "[phys] f%d contacts=%d touching=%d vs-kinematic=%d:%s\n",
                         debugFrame_, scene_.ContactCount(), touching, withKinematic,
                         pairs.c_str());
        }
        // Joint-frame convention check. A shoulder's cone is measured between the
        // two frames' local +Z, and a rig is authored at rest — so at bind pose
        // `dot` must be near +1. If it is near -1 or scattered, `FrameToTransform`
        // is handing over the conjugate and every cone limit is constraining a
        // direction the author never meant.
        if (debugFrame_ == 1) {
            f32 sumDirect = 0.0f, sumConj = 0.0f;
            int n = 0;
            for (i32 j = 0; j < scene_.JointCount(); ++j) {
                const sb::Joint& jt = scene_.GetJoint(j);
                const sb::Vec4& qa = scene_.Get(jt.bodyA).transform.rotation;
                const sb::Vec4& qb = scene_.Get(jt.bodyB).transform.rotation;
                auto axis = [](const sb::Vec4& q, const sb::Vec4& f) {
                    return sb::RotationMatrix(sb::QuatMultiply(q, f))
                        .Transform(sb::Vec4{0.0f, 0.0f, 1.0f, 0.0f});
                };
                auto conj = [](const sb::Vec4& q) {
                    return sb::Vec4{-q.x, -q.y, -q.z, q.w};
                };
                sumDirect += sb::Dot3(axis(qa, jt.def.localFrameA), axis(qb, jt.def.localFrameB));
                sumConj += sb::Dot3(axis(qa, conj(jt.def.localFrameA)),
                                    axis(qb, conj(jt.def.localFrameB)));
                ++n;
            }
            if (n > 0) {
                std::fprintf(stderr,
                             "[phys] joint-frame cone alignment: as-read %.4f, conjugate %.4f "
                             "(want ~+1)\n",
                             sumDirect / static_cast<f32>(n), sumConj / static_cast<f32>(n));
            }
        }
        if (debugFrame_ == 1 || debugFrame_ == 300) {
            for (const Link& l : links_) {
                const sb::Vec4& p = scene_.Get(l.body).transform.position;
                std::fprintf(stderr, "[phys] f%d bone %d %s pos=(%.3f %.3f %.3f)\n",
                             debugFrame_, l.bone, l.dynamic ? "dyn " : "kine", p.x, p.y, p.z);
            }
        }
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

std::unique_ptr<animation::IPoseStage> CreateWowPhysicsStage(const ::whiteout::m2::Model& model) {
    if (!model.physics.has_value()) {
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
