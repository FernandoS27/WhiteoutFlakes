#include "renderer/profiles/wow/wow_physics.h"

#include "whiteout/models/m2/phys_file.h"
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

/// The client numbers each ragdoll's collision group from 0x5000 up, below
/// 0x5800; positive, so a model's fixtures always collide with each other.
constexpr i16 kGroupIndex = 0x5000;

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
constexpr f32 kDegreesToRadians = ::whiteout::m2::kPhysicsDegreesToRadians;

/// @brief A frame joint's two frames, `(position, quaternion)` per body, as retail's
///        `PhysicsDef_BuildJointDefs` writes them (`PHYS_FORMAT.md` §4.3), the positions at the
///        model's scale.
void SetFrames(sb::JointDef& def, const ::whiteout::m2::PhysicsFrame& a,
               const ::whiteout::m2::PhysicsFrame& b, f32 scale) {
    const sb::Transform fa = FrameToTransform(a);
    const sb::Transform fb = FrameToTransform(b);
    def.localAnchorA = fa.position * scale;
    def.localFrameA = fa.rotation;
    def.localAnchorB = fb.position * scale;
    def.localFrameB = fb.rotation;
}

/// The motor mode is the low byte of the file's word (`PHYS_FORMAT.md` §3.8).
sb::MotorMode MotorModeOf(::whiteout::u32 mode) {
    return static_cast<sb::MotorMode>(mode & 0xFFu);
}

// ---------------------------------------------------------------------------

/// `Phys_GetCollisionMaskForCategory`: the include mask a category collides with, from the u16
/// table `Physics_InitializeConsole` writes (`0x141978465`, `PHYS_FORMAT.md` §4.4). Zero for
/// anything unlisted.
u16 MaskForCategory(u16 category) {
    switch (category) {
    case 0x001: return 0x001A;
    case 0x002: return 0x000F;
    case 0x004: return 0x001A;
    case 0x008: return 0x0027;
    case 0x010: return 0x0017;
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

sb::Vec4 Conjugate(const sb::Vec4& q) {
    return sb::Vec4{-q.x, -q.y, -q.z, q.w};
}

/// The model's world matrix in yards, as `PhysicsRagdoll_PreStep` reads it: the matrix itself,
/// its orthonormal rotation and origin, and the length of its X row, which is 12.1's scale.
struct ModelFrame {
    Matrix44f yards = Matrix44f::identity();
    sb::Vec4 rotation{0.0f, 0.0f, 0.0f, 1.0f};
    sb::Vec4 position{};
    f32 row0 = 1.0f;
};

ModelFrame FrameOf(const Matrix44f& world, f32 worldScale) {
    ModelFrame f;
    const f32 toYards = worldScale > 0.0f ? 1.0f / worldScale : 1.0f;
    Matrix44f axes = Matrix44f::identity();
    for (int r = 0; r < 4; ++r) {
        for (int c = 0; c < 3; ++c) {
            f.yards.data[r][c] = world.data[r][c] * toYards;
        }
    }
    for (int r = 0; r < 3; ++r) {
        const f32 len = std::sqrt(f.yards.data[r][0] * f.yards.data[r][0] +
                                  f.yards.data[r][1] * f.yards.data[r][1] +
                                  f.yards.data[r][2] * f.yards.data[r][2]);
        const f32 inv = len > 0.0f ? 1.0f / len : 0.0f;
        for (int c = 0; c < 3; ++c) {
            axes.data[r][c] = f.yards.data[r][c] * inv;
        }
        if (r == 0) {
            f.row0 = len;
        }
    }
    f.rotation = RotationOf(axes);
    f.position = sb::Vec4{f.yards.data[3][0], f.yards.data[3][1], f.yards.data[3][2], 0.0f};
    return f;
}

/// Whether the build makes a fixture of @p ps: its record is in range, and a hull has the four
/// points the builder needs.
bool ShapeBuilds(const ::whiteout::m2::PhysicsData& phys, const ::whiteout::m2::PhysicsShape& ps) {
    namespace w2 = ::whiteout::m2;
    const std::size_t idx = static_cast<std::size_t>(std::max<i16>(0, ps.shapeIndex));
    switch (ps.shapeType) {
    case w2::PhysicsShapeType::Box: return idx < phys.boxShapes.size();
    case w2::PhysicsShapeType::Capsule: return idx < phys.capsuleShapes.size();
    case w2::PhysicsShapeType::Sphere: return idx < phys.sphereShapes.size();
    case w2::PhysicsShapeType::Polytope:
        return idx < phys.polytopeShapes.size() && phys.polytopeShapes[idx].vertices.size() >= 4;
    }
    return false;
}

/// 12.1 switches off a ragdoll whose model is further than this from the camera (`distSq >
/// 17689`, 133 yards).
constexpr f32 kCullDistanceSq = 17689.0f;

/// `PhysicsRagdoll_PreStep`'s scale floor.
constexpr f32 kMinScale = 0.016f;

/// A stand-in unit's character capsule (`PhysicsCharacter_CreateVolumes`): a creature without
/// the model-collision flag gets this fixed, unscaled size.
constexpr f32 kUnitRadius = 0.33333334f;
constexpr f32 kUnitHeight = 2.0277777f;

} // namespace

// ---------------------------------------------------------------------------

struct WowPhysicsWorld::Impl {
    sb::ShapeStore shapes;
    std::unique_ptr<sb::Scene> scene = std::make_unique<sb::Scene>(shapes, kGravity);
    std::vector<IWowRagdollStage*> rigs;
    /// The next ragdoll's collision group: positive, from 0x5000, one per ragdoll.
    i16 nextGroup = kGroupIndex;

    struct Unit {
        u32 id = 0;
        sb::BodyId body = -1;
    };
    std::vector<Unit> units;
    i16 nextUnitGroup = 4096;

    i16 TakeGroup() {
        const i16 group = nextGroup;
        nextGroup = static_cast<i16>(nextGroup + 1 >= 0x5800 ? kGroupIndex : nextGroup + 1);
        return group;
    }

    void Add(IWowRagdollStage* rig) {
        rigs.push_back(rig);
    }

    /// A rig leaving switches its bodies off. Snowball never frees a body, so a world left with
    /// nothing live in it starts over.
    void Remove(IWowRagdollStage* rig) {
        rigs.erase(std::remove(rigs.begin(), rigs.end(), rig), rigs.end());
        if (rigs.empty() && units.empty()) {
            scene.reset();
            shapes.Clear();
            scene = std::make_unique<sb::Scene>(shapes, kGravity);
        }
    }
};

WowPhysicsWorld::WowPhysicsWorld() : impl_(std::make_unique<Impl>()) {}

WowPhysicsWorld::~WowPhysicsWorld() {
    for (IWowRagdollStage* rig : impl_->rigs) {
        rig->Detach();
    }
}

void WowPhysicsWorld::SetUnits(std::span<const u32> ids, std::span<const Vector3f> origins,
                               f32 frameSeconds) {
    Impl& w = *impl_;
    const f32 dt = std::min(frameSeconds, kMaxStep);
    std::vector<Impl::Unit> kept;
    kept.reserve(ids.size());
    for (std::size_t i = 0; i < ids.size() && i < origins.size(); ++i) {
        const sb::Vec4 at = ToVec4(origins[i]);
        auto found = std::find_if(w.units.begin(), w.units.end(),
                                  [&](const Impl::Unit& u) { return u.id == ids[i]; });
        if (found != w.units.end()) {
            // Driven by velocity, as `0x141982F50` moves a character body: what pushes cloth is
            // the unit's motion, not a teleport.
            if (dt > 0.0f) {
                w.scene->SetLinearVelocity(found->body,
                                           (at - w.scene->Get(found->body).transform.position) *
                                               (1.0f / dt));
            }
            kept.push_back(*found);
            w.units.erase(found);
            continue;
        }
        sb::BodyDef def;
        def.type = sb::BodyType::Kinematic;
        def.position = at;
        const sb::BodyId body = w.scene->AddBody(def);
        sb::FixtureDef fd;
        fd.shape = w.shapes.Add(sb::Capsule{sb::Vec4{0.0f, 0.0f, kUnitRadius, 0.0f},
                                            sb::Vec4{0.0f, 0.0f, kUnitHeight - kUnitRadius, 0.0f},
                                            kUnitRadius});
        fd.friction = 0.6f;
        fd.restitution = 0.0f;
        fd.rollingResistance = 0.2f;
        fd.aabbMargin = 0.1f;
        fd.softContactHertz = 10.0f;
        fd.softContactDampingRatio = 0.7f;
        fd.filter = sb::Filter{0x80, MaskForCategory(0x80), w.nextUnitGroup++};
        w.scene->AddFixture(body, fd);
        kept.push_back({ids[i], body});
    }
    for (const Impl::Unit& gone : w.units) {
        w.scene->SetActive(gone.body, false);
    }
    w.units = std::move(kept);
}

void WowPhysicsWorld::Step(f32 frameSeconds) {
    const f32 dt = std::min(frameSeconds, kMaxStep);
    if (!(dt > 0.0f)) {
        return;
    }
    // `Physics_DebugValidate` steps the PHYT 4 worlds before the shared world's `dmWorld_Step`.
    for (IWowRagdollStage* rig : impl_->rigs) {
        rig->StepPrivate(dt);
    }
    impl_->scene->Step(dt, kVelocityIterations, kSharedPositionIterations);
}

// ---------------------------------------------------------------------------

namespace {

class WowPhysicsStage final : public IWowRagdollStage {
public:
    explicit WowPhysicsStage(const ::whiteout::m2::Model& model);
    ~WowPhysicsStage() override;

    /// Nothing to write back: no dynamic body with a bone and a shape.
    bool Empty() const {
        return !anyDynamic_;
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

    void SetFrame(const WowRagdollFrame& frame) override;
    bool WriteBack(std::span<Matrix44f> palette) override;
    void StepPrivate(f32 dt) override;
    void Detach() override;

private:
    /// One `PhysicsBone`: a body the client drives or writes back, in the order
    /// `Phys_SyncBonesFromBodies` lays them out (`BuildOrder`).
    struct Link {
        /// The body's index in the file, and its id once built.
        std::size_t index = 0;
        i32 bone = -1;
        sb::BodyId body = -1;
        bool dynamic = false;
        /// The bone's bind-space origin. `.phys` geometry is expressed relative
        /// to it, and the palette does not carry it (see @ref BoneFrame).
        Vector3f pivot{};
        /// The file's share of the way to its bone a kinematic body is snapped each step.
        f32 follow = 0.9f;
        /// `PhysicsBody::attachment` after the client's defaulting (`BuildOrder`).
        u16 attachment = 0;
        /// Index into `claims_`, or -1 for a bone physics writes but does not own.
        i32 claim = -1;
        /// Where Seed put this body. Debug only — the baseline for "has the rig
        /// moved at all", which no per-frame delta can answer.
        sb::Vec4 seedPos{};
    };

    /// A snap: rotation `dq` and translation `dp` about `centre`.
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

    sb::Scene& Scene() {
        return privateScene_ ? *privateScene_ : *world_->Internal().scene;
    }

    void Build();
    void BuildOrder(const std::vector<u8>& kinematic);
    void Release();
    void Seed(const FrameState& fs);
    sb::Transform Target(const Link& l, const FrameState& fs) const;
    bool Sync(const Link& l, f32 follow, const FrameState& fs, f32 invDt, const Ramp& ramp,
              Delta* delta);
    void Carry(sb::BodyId body, const Delta& d);
    std::size_t CarryFollowing(std::size_t i, const Delta& d);
    void PreStep(const FrameState& fs, f32 dt);
    void Debug();

    // The model, as much of it as the rig reads.
    ::whiteout::m2::PhysicsData phys_;
    std::vector<Vector3f> pivots_;
    std::vector<u32> boneFlags_;
    u32 kind_ = 0;
    bool anyDynamic_ = false;

    WowPhysicsWorld* world_ = nullptr;
    WowRagdollFrame frame_;
    ModelFrame model_;
    /// A PHYT 4 rig's world of its own; null in the shared one.
    std::unique_ptr<sb::ShapeStore> privateShapes_;
    std::unique_ptr<sb::Scene> privateScene_;

    std::vector<Link> links_;
    std::vector<sb::BodyId> bodies_;
    std::vector<sb::FixtureId> fixtures_;
    std::vector<BoneClaim> claims_;
    /// Index into `links_` of the ragdoll's root, or -1.
    i32 root_ = -1;
    /// PHYT 0 and 1: kinematic bodies follow the model, not their bones.
    bool followsModel_ = false;
    i16 group_ = kGroupIndex;
    /// `rd+32`: the scale the bodies were last built or rescaled at.
    f32 appliedScale_ = 1.0f;
    bool built_ = false;
    bool attachedWhenBuilt_ = false;
    bool restamped_ = false;
    bool culled_ = false;
    bool seeded_ = false;
    int debugFrame_ = 0;
};

WowPhysicsStage::WowPhysicsStage(const ::whiteout::m2::Model& model) : phys_(*model.physics) {
    namespace w2 = ::whiteout::m2;
    pivots_.reserve(model.bones.size());
    boneFlags_.reserve(model.bones.size());
    for (const w2::Bone& b : model.bones) {
        pivots_.push_back(b.pivot);
        boneFlags_.push_back(b.flags);
    }
    kind_ = phys_.phyt.value_or(0);
    followsModel_ = kind_ <= 1;
    // A body with no shape to weigh it becomes kinematic, whatever the file says (Build).
    std::vector<u8> kinematic(phys_.bodies.size(), 0);
    for (std::size_t i = 0; i < phys_.bodies.size(); ++i) {
        const w2::PhysicsBody& pb = phys_.bodies[i];
        bool weighed = false;
        const std::size_t first = static_cast<std::size_t>(std::max(0, pb.shapeIndex));
        const std::size_t count = static_cast<std::size_t>(std::max(0, pb.shapeCount));
        for (std::size_t k = first; k < first + count && k < phys_.shapes.size(); ++k)
            weighed = weighed || ShapeBuilds(phys_, phys_.shapes[k]);
        kinematic[i] = pb.type == w2::PhysicsBodyType::Kinematic || !weighed ? 1u : 0u;
    }
    BuildOrder(kinematic);
    for (const Link& l : links_)
        anyDynamic_ = anyDynamic_ || (l.dynamic && l.bone >= 0);
}

WowPhysicsStage::~WowPhysicsStage() {
    Release();
    if (world_ != nullptr) {
        world_->Internal().Remove(this);
    }
}

void WowPhysicsStage::SetFrame(const WowRagdollFrame& frame) {
    if (frame.world != world_) {
        Release();
        if (world_ != nullptr) {
            world_->Internal().Remove(this);
        }
        world_ = frame.world;
        if (world_ != nullptr) {
            world_->Internal().Add(this);
        }
    }
    frame_ = frame;
}

void WowPhysicsStage::Detach() {
    // The shared world's bodies go with it; a private world is the stage's own.
    if (!privateScene_) {
        built_ = false;
        seeded_ = false;
        bodies_.clear();
        fixtures_.clear();
    }
    world_ = nullptr;
}

/// `PhysicsRagdoll_DestroyBodies`: a shared-world rig's bodies are switched off where they are,
/// a private world is dropped.
void WowPhysicsStage::Release() {
    if (built_ && !privateScene_ && world_ != nullptr) {
        for (const sb::BodyId body : bodies_) {
            Scene().SetActive(body, false);
        }
    }
    privateScene_.reset();
    privateShapes_.reset();
    built_ = false;
    seeded_ = false;
    culled_ = false;
    restamped_ = false;
    bodies_.clear();
    fixtures_.clear();
}

void WowPhysicsStage::StepPrivate(f32 dt) {
    if (privateScene_ && built_ && !culled_) {
        privateScene_->Step(dt, kVelocityIterations, kPrivatePositionIterations);
    }
}

/// `Phys_SyncBonesFromBodies` into the world the frame names, at the model's current scale:
/// bodies placed at `R·(p·s) + t`, shapes and joint anchors scaled by `s`.
void WowPhysicsStage::Build() {
    namespace w2 = ::whiteout::m2;
    const w2::PhysicsData& phys = phys_;
    int fixtureCount = 0, jointCount = 0, skippedShapes = 0;
    const bool debug = std::getenv("WDX_PHYSICS_DEBUG") != nullptr;

    // What `CM2Model_CreatePhysicsObject` makes of the model (`PHYS_FORMAT.md` §3.10): PHYT 4 is a
    // world of its own solved with twelve position iterations; the category comes from the kind,
    // and a worn item (PHYT 0/1) already attached takes 0x40 rather than 0x20.
    const bool privateWorld = kind_ == static_cast<u32>(w2::PhysicsObjectKind::PrivateWorldRagdoll);
    sb::ShapeStore* shapes = &world_->Internal().shapes;
    if (privateWorld) {
        privateShapes_ = std::make_unique<sb::ShapeStore>();
        privateScene_ = std::make_unique<sb::Scene>(*privateShapes_, kGravity);
        shapes = privateShapes_.get();
    }
    sb::Scene& scene = Scene();
    attachedWhenBuilt_ = frame_.attached;
    const u16 category = kind_ <= 1 ? (frame_.attached ? 0x40 : 0x20) : 0x10;
    group_ = world_->Internal().TakeGroup();
    // One positive group per model: a model's own fixtures always collide, whatever the masks.
    const sb::Filter filter{category, MaskForCategory(category), group_};
    appliedScale_ = model_.row0 < kMinScale ? 1.0f : model_.row0;
    const f32 s = appliedScale_;

    std::vector<sb::BodyId> bodyOf(phys.bodies.size(), -1);

    for (std::size_t i = 0; i < phys.bodies.size(); ++i) {
        const w2::PhysicsBody& pb = phys.bodies[i];

        sb::BodyDef def;
        // `.phys` inverts Domino's own enum: file 0 is the kinematic anchor, 1 dynamic, the rest
        // static (`PHYS_FORMAT.md` §3.1).
        def.type = pb.type == w2::PhysicsBodyType::Kinematic ? sb::BodyType::Kinematic
                   : pb.type == w2::PhysicsBodyType::Dynamic ? sb::BodyType::Dynamic
                                                             : sb::BodyType::Static;
        def.position = sb::QuatRotate(model_.rotation, ToVec4(pb.position) * s) + model_.position;
        def.rotation = model_.rotation;
        def.linearDamping = pb.linearDamping;
        def.angularDamping = pb.angularDamping;
        def.gravityScale = pb.gravityScale;
        def.inertiaScale = pb.inertiaScale;
        // Retail sets the gyroscopic flag on every `.phys` body and forces sleeping off.
        def.gyroscopic = true;
        def.allowSleep = false;

        const sb::BodyId body = scene.AddBody(def);
        bodyOf[i] = body;
        bodies_.push_back(body);

        int built = 0;
        const std::size_t first = static_cast<std::size_t>(std::max(0, pb.shapeIndex));
        const std::size_t count = static_cast<std::size_t>(std::max(0, pb.shapeCount));
        for (std::size_t k = first; k < first + count && k < phys.shapes.size(); ++k) {
            const w2::PhysicsShape& ps = phys.shapes[k];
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
                    shape = shapes->Add(sb::MakeBox(ToVec4(b.halfExtents),
                                                    FrameToTransform(b.frame), s));
                }
                break;
            case w2::PhysicsShapeType::Capsule:
                if (idx < phys.capsuleShapes.size()) {
                    const w2::CapsuleShape& c = phys.capsuleShapes[idx];
                    // Two endpoints, not centre-and-height.
                    shape = shapes->Add(sb::Capsule{ToVec4(c.localPosition1) * s,
                                                    ToVec4(c.localPosition2) * s, c.radius * s});
                    density = WowCapsuleDensity(ps.density, c, phys.version);
                }
                break;
            case w2::PhysicsShapeType::Sphere:
                if (idx < phys.sphereShapes.size()) {
                    const w2::SphereShape& sp = phys.sphereShapes[idx];
                    shape = shapes->Add(sb::Sphere{ToVec4(sp.localPosition) * s, sp.radius * s});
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
                        shape = shapes->Add(sb::MakePolytope(pts, s));
                    }
                }
                break;
            }

            // Every `.phys` fixture is continuous in retail, which keeps a falling chain from
            // tunnelling. -1 is a shape Snowball refused (a non-finite hull point, say).
            sb::FixtureId fixture = -1;
            if (shape >= 0) {
                sb::FixtureDef fd;
                fd.shape = shape;
                fd.density = density;
                fd.friction = ps.friction;
                fd.restitution = ps.restitution;
                fd.filter = filter;
                fd.useContinuous = true;
                fixture = scene.AddFixture(body, fd);
            }
            if (fixture >= 0) {
                fixtures_.push_back(fixture);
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
            scene.SetBodyType(body, sb::BodyType::Kinematic);
        }
    }
    for (Link& l : links_) {
        l.body = bodyOf[l.index];
    }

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
        f32 reference = 0.0f;

        // Retail's mapping, family by family (`PHYS_FORMAT.md` §4.3): frames as
        // `(position, quaternion)` per body, angles converted, `enableLimit` derived as
        // `upper > lower` because the file stores no enable, and the motor fields straight
        // through. A private world (`PhysicsWorld2__CreateJoint`) zeroes the motor strength of
        // the prismatic, revolute and shoulder families and the spherical friction, and skips
        // the prismatic's speed and reference.
        switch (pj.jointType) {
        case w2::PhysicsJointType::Spherical: {
            if (id >= phys.sphericalJoints.size()) continue;
            const w2::SphericalJoint& sj = phys.sphericalJoints[id];
            def.kind = sb::JointKind::Spherical;
            def.localAnchorA = ToVec4(sj.anchorA) * s;
            def.localAnchorB = ToVec4(sj.anchorB) * s;
            def.frictionTorque = privateWorld ? 0.0f : sj.frictionTorque;
            break;
        }
        case w2::PhysicsJointType::Shoulder: {
            if (id >= phys.shoulderJoints.size()) continue;
            const w2::ShoulderJoint& sj = phys.shoulderJoints[id];
            def.kind = sb::JointKind::Shoulder;
            SetFrames(def, sj.frameA, sj.frameB, s);
            def.coneAngle = sj.coneAngle * kDegreesToRadians;
            def.lower = sj.lowerTwistAngle * kDegreesToRadians;
            def.upper = sj.upperTwistAngle * kDegreesToRadians;
            def.enableLimit = def.upper > def.lower;
            def.motorMode = MotorModeOf(sj.motorMode);
            def.maxMotorTorque = privateWorld ? 0.0f : sj.maxMotorTorque;
            def.motorHertz = sj.motorFrequencyHz;
            def.motorDampingRatio = sj.motorDampingRatio;
            break;
        }
        case w2::PhysicsJointType::Weld: {
            if (id >= phys.weldJoints.size()) continue;
            const w2::WeldJoint& wj = phys.weldJoints[id];
            def.kind = sb::JointKind::Weld;
            SetFrames(def, wj.frameA, wj.frameB, s);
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
            def.localAnchorA = ToVec4(dj.localAnchorA) * s;
            def.localAnchorB = ToVec4(dj.localAnchorB) * s;
            // A rod: both lengths the authored distance, rigid at damping 0.7.
            def.minLength = dj.distance * s;
            def.maxLength = dj.distance * s;
            def.hertz = 0.0f;
            def.dampingRatio = 0.7f;
            break;
        }
        case w2::PhysicsJointType::Revolute: {
            if (id >= phys.revoluteJoints.size()) continue;
            const w2::RevoluteJoint& rj = phys.revoluteJoints[id];
            def.kind = sb::JointKind::Revolute;
            SetFrames(def, rj.frameA, rj.frameB, s);
            def.lower = rj.lowerAngle * kDegreesToRadians;
            def.upper = rj.upperAngle * kDegreesToRadians;
            def.enableLimit = def.upper > def.lower;
            def.motorMode = MotorModeOf(rj.motorMode);
            def.maxMotorTorque = privateWorld ? 0.0f : rj.maxMotorTorque;
            def.motorHertz = rj.motorFrequencyHz;
            def.motorDampingRatio = rj.motorDampingRatio;
            break;
        }
        case w2::PhysicsJointType::Prismatic: {
            if (id >= phys.prismaticJoints.size()) continue;
            const w2::PrismaticJoint& pr = phys.prismaticJoints[id];
            def.kind = sb::JointKind::Prismatic;
            SetFrames(def, pr.frameA, pr.frameB, s);
            // Distances, not converted.
            def.lower = pr.lowerLimit;
            def.upper = pr.upperLimit;
            def.enableLimit = def.upper > def.lower;
            def.motorMode = MotorModeOf(pr.motorMode);
            def.maxMotorTorque = privateWorld ? 0.0f : pr.maxMotorForce;
            def.motorHertz = pr.motorFrequencyHz;
            def.motorDampingRatio = pr.motorDampingRatio;
            // The shared world writes the speed and the spring's rest translation into the live
            // joint after creating it (0x14197AB50).
            def.motorSpeed = privateWorld ? 0.0f : pr.motorSpeed;
            reference = privateWorld ? 0.0f : pr.referenceTranslation;
            break;
        }
        default:
            continue;
        }
        const sb::JointId joint = scene.AddJoint(def);
        if (joint < 0) {
            continue;
        }
        if (def.kind == sb::JointKind::Prismatic) {
            scene.SetPrismaticReference(joint, reference);
        }
        ++jointCount;

        if (debug) {
            std::fprintf(stderr,
                         "[phys] joint filetype=%d kind=%d %d(%s) -> %d(%s) cone=%g limit=[%g %g] "
                         "motor=%d torque=%g hz=%g\n",
                         static_cast<int>(pj.jointType), static_cast<int>(def.kind), BoneOf(a),
                         scene.Get(a).IsDynamic() ? "dyn" : "kine", BoneOf(b),
                         scene.Get(b).IsDynamic() ? "dyn" : "kine", def.coneAngle, def.lower,
                         def.upper, static_cast<int>(def.motorMode), def.maxMotorTorque,
                         def.motorHertz);
        }
    }
    built_ = true;

    // **Print the mass.** A massless dynamic body still falls but no joint can hold it, which
    // reads as "the joints are broken" and is invisible in a dump of bodies or positions.
    if (debug) {
        std::fprintf(stderr,
                     "[phys] PHYT=%u follows-model=%d private=%d category=0x%x scale=%g bodies=%zu "
                     "listed=%zu root=%d fixtures=%d joints=%d/%zu skipped=%d\n",
                     kind_, followsModel_ ? 1 : 0, privateWorld ? 1 : 0, category, s,
                     phys.bodies.size(), links_.size(), root_, fixtureCount, jointCount,
                     phys.joints.size(), skippedShapes);
        for (const Link& l : links_) {
            const sb::Body& b = scene.Get(l.body);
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
void WowPhysicsStage::BuildOrder(const std::vector<u8>& kinematic) {
    namespace w2 = ::whiteout::m2;
    const w2::PhysicsData& phys = phys_;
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

    const auto link = [&](std::size_t i) {
        const w2::PhysicsBody& pb = phys.bodies[i];
        Link l;
        l.index = i;
        l.bone = pb.boneIndex < pivots_.size() ? static_cast<i32>(pb.boneIndex) : -1;
        l.dynamic = kinematic[i] == 0u;
        l.pivot = l.bone >= 0 ? pivots_[static_cast<std::size_t>(l.bone)] : Vector3f{};
        l.follow = pb.followFactor;
        l.attachment = attach[i];
        // A dynamic body's matrix replaces its bone's animation only on a bone flagged
        // `Kinematic`: `CM2Model_AnimateBone` tests the file bit with the runtime one physics
        // sets, and without it the bone animates and its children with it. Every dynamic bone
        // in the corpus carries it.
        if (l.dynamic && l.bone >= 0 &&
            (boneFlags_[static_cast<std::size_t>(l.bone)] &
             static_cast<u32>(w2::BoneFlag::Kinematic)) != 0u) {
            l.claim = static_cast<i32>(claims_.size());
            claims_.push_back(BoneClaim{l.bone, Matrix44f::identity()});
        }
        links_.push_back(l);
    };

    for (std::size_t v = 0; v < n; ++v) {
        if (kinematic[v] == 0u) {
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
            if (kinematic[d] == 0u && phys.bodies[d].type == w2::PhysicsBodyType::Dynamic &&
                attach[d] == v) {
                link(d);
            }
        }
    }
}

/// The first step's teleport: every body onto its bone's animated pivot in the world — the
/// model's origin when it has no bone — in the model's orientation, at rest.
void WowPhysicsStage::Seed(const FrameState& fs) {
    sb::Scene& scene = Scene();
    for (Link& l : links_) {
        sb::Transform xf;
        xf.rotation = model_.rotation;
        xf.position = model_.position;
        if (l.bone >= 0 && static_cast<std::size_t>(l.bone) < fs.boneWorldMatrices.size()) {
            const sb::Vec4 m =
                TransformPoint(l.pivot, fs.boneWorldMatrices[static_cast<std::size_t>(l.bone)]);
            xf.position = TransformPoint(Vector3f{m.x, m.y, m.z}, model_.yards);
        }
        scene.SetTransform(l.body, xf);
        scene.SetLinearVelocity(l.body, sb::Vec4{});
        scene.SetAngularVelocity(l.body, sb::Vec4{});
        l.seedPos = xf.position;
    }
    seeded_ = true;
}

/// Where a kinematic body is driven: its bone's animated frame in the world, or, for an
/// attachment (PHYT 0 and 1) or a body with no bone, the model's own.
sb::Transform WowPhysicsStage::Target(const Link& l, const FrameState& fs) const {
    sb::Transform xf;
    xf.rotation = model_.rotation;
    xf.position = model_.position;
    if (followsModel_ || l.bone < 0 ||
        static_cast<std::size_t>(l.bone) >= fs.boneWorldMatrices.size()) {
        return xf;
    }
    const sb::Transform bone =
        BoneFrame(fs.boneWorldMatrices[static_cast<std::size_t>(l.bone)], l.pivot);
    xf.position = TransformPoint(Vector3f{bone.position.x, bone.position.y, bone.position.z},
                                 model_.yards);
    xf.rotation = sb::QuatNormalize(sb::QuatMultiply(model_.rotation, bone.rotation));
    return xf;
}

/// @brief `PhysicsRagdoll_SyncKinematicBones`: snap a kinematic body part of the way to its
///        target and hand the rest to the solver as velocity.
///
/// The share is the body's follow factor, ramping to a full teleport as the speed the motion
/// would take crosses the step's thresholds. Returns whether it moved, and the snap in @p delta
/// for the bodies it carries.
bool WowPhysicsStage::Sync(const Link& l, f32 follow, const FrameState& fs, f32 invDt,
                           const Ramp& ramp, Delta* delta) {
    sb::Scene& scene = Scene();
    const sb::Transform target = Target(l, fs);
    const sb::Body& b = scene.Get(l.body);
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

    const auto share = [&](f32 speed, f32 lo, f32 hi) {
        if (!(speed > lo)) return 0.0f;
        if (speed > hi) return 1.0f;
        return std::clamp((speed - lo) / (hi - lo), 0.0f, 1.0f) * (1.0f - follow) + follow;
    };
    const f32 t = (std::max)({follow, share(Length3(v), ramp.linearLo, ramp.linearHi),
                              share(Length3(w), ramp.angularLo, ramp.angularHi)});
    if (!(t > 0.0f)) {
        scene.SetLinearVelocity(l.body, v);
        scene.SetAngularVelocity(l.body, w);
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
    scene.SetTransform(l.body, snapped);

    // The residual becomes velocity rather than being snapped away: that is what the contact
    // solver reads, and it is why the cloth is dragged instead of merely displaced.
    scene.SetLinearVelocity(l.body, (goal - centreSnapped) * invDt);
    scene.SetAngularVelocity(l.body, SpinToward(snapped.rotation,
                                                NearHemisphere(snapped.rotation, target.rotation),
                                                invDt));
    if (delta != nullptr) {
        delta->dq = sb::QuatMultiply(snapped.rotation, Conjugate(q));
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
    sb::Scene& scene = Scene();
    const sb::Transform& xf = scene.Get(body).transform;
    sb::Transform carried;
    carried.position = d.centre + d.dp + sb::QuatRotate(d.dq, xf.position - d.centre);
    carried.rotation = sb::QuatNormalize(sb::QuatMultiply(d.dq, xf.rotation));
    scene.SetTransform(body, carried);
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
/// A parent carries its group by its own snap, or by the root's when the ragdoll has one, turned
/// about the parent's own old origin; a kinematic body with no children, and the root's own
/// entry, carry what follows by the root's snap about the root's.
void WowPhysicsStage::PreStep(const FrameState& fs, f32 dt) {
    const f32 invDt = 1.0f / dt;
    const f32 rate = (std::min)(invDt, kMaxRate);
    const Ramp ramp{0.25f * rate, 0.5f * rate, 0.125f * kPi * rate, 0.25f * kPi * rate};

    // `PHAO` lists animations: while the owner's key bone 4 plays one of them the file's follow
    // factors hold, and otherwise, owner or none, a flat 0.7 does.
    bool unlisted = false;
    if (phys_.allowList.has_value() && !phys_.allowList->keys.empty()) {
        const std::vector<u32>& keys = phys_.allowList->keys;
        unlisted = !(frame_.ownerAnimation.has_value() &&
                     std::find(keys.begin(), keys.end(), *frame_.ownerAnimation) != keys.end());
    }
    const auto follow = [&](const Link& l) { return unlisted ? kUnlistedHostFollow : l.follow; };

    Delta rootDelta;
    if (root_ >= 0) {
        const Link& r = links_[static_cast<std::size_t>(root_)];
        Sync(r, follow(r), fs, invDt, ramp, &rootDelta);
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
        if (!Sync(l, follow(l), fs, invDt, ramp, parent ? &own : nullptr)) {
            continue;
        }
        if (parent) {
            Delta d = own;
            if (root_ >= 0) {
                d.dq = rootDelta.dq;
                d.dp = rootDelta.dp;
            }
            i = CarryFollowing(i, d);
        } else if (root_ >= 0) {
            i = CarryFollowing(i, rootDelta);
        }
    }
}

void WowPhysicsStage::Run(FrameState& fs, const PoseStageContext& ctx) {
    if (world_ == nullptr || fs.boneWorldMatrices.empty()) {
        return;
    }
    // Real time, not animation time: a paused actor's cloth still settles, and
    // that is what `PoseStageContext::frameDtMs` exists to say.
    const f32 dt = std::min(static_cast<f32>(ctx.frameDtMs) * 0.001f, kMaxStep);
    if (dt <= 0.0f) {
        return;
    }
    model_ = FrameOf(ctx.world, ctx.worldScale);
    if (!built_) {
        Build();
    }
    sb::Scene& scene = Scene();

    // Far off, every body is switched off where it is, its velocity kept, and nothing else runs
    // until the model comes back; then it carries on, not re-seeded.
    const f32 toYards = ctx.worldScale > 0.0f ? 1.0f / ctx.worldScale : 1.0f;
    const f32 dx = (ctx.cameraPos.x - frame_.cullFrom.x) * toYards;
    const f32 dy = (ctx.cameraPos.y - frame_.cullFrom.y) * toYards;
    const f32 dz = (ctx.cameraPos.z - frame_.cullFrom.z) * toYards;
    if (dx * dx + dy * dy + dz * dz > kCullDistanceSq) {
        if (!culled_) {
            for (const sb::BodyId body : bodies_) {
                scene.SetActive(body, false);
            }
            culled_ = true;
        }
        return;
    }
    if (culled_) {
        for (const sb::BodyId body : bodies_) {
            scene.SetActive(body, true);
            scene.Wake(body);
        }
        culled_ = false;
    }

    // `CM2Model_AttachToParent` re-stamps a rig attached after it was built, whatever its kind,
    // and nothing stamps it back.
    if (frame_.attached && !attachedWhenBuilt_ && !restamped_) {
        for (const sb::FixtureId fixture : fixtures_) {
            scene.SetFilter(fixture, sb::Filter{0x40, MaskForCategory(0x40), group_});
        }
        restamped_ = true;
    }

    // A scale change past a thousandth rescales every body about its origin.
    const f32 s = std::max(model_.row0, kMinScale);
    if (s < appliedScale_ * 0.999f || appliedScale_ * 1.001f < s) {
        const f32 ratio = std::max(s / appliedScale_, kMinScale);
        if (std::isfinite(ratio) && ratio >= 0.01f) {
            for (const sb::BodyId body : bodies_) {
                scene.SetScale(body, ratio);
            }
        }
        appliedScale_ = s;
    }

    if (!seeded_) {
        Seed(fs);
        return;
    }
    PreStep(fs, dt);
}

/// `Physics_PostStepAll`: every listed dynamic body's pose into model space, `conj(q_model)` of
/// its rotation and `conj(q_model)·(p − t) / scale` of its position.
bool WowPhysicsStage::WriteBack(std::span<Matrix44f> palette) {
    if (!built_ || !seeded_ || culled_ || world_ == nullptr) {
        return false;
    }
    sb::Scene& scene = Scene();
    const sb::Vec4 inverse = Conjugate(model_.rotation);
    const f32 invScale = std::abs(appliedScale_) > 1e-35f ? 1.0f / appliedScale_ : 0.0f;
    for (const Link& l : links_) {
        if (!l.dynamic || l.bone < 0 || static_cast<std::size_t>(l.bone) >= palette.size()) {
            continue;
        }
        const sb::Transform& xf = scene.Get(l.body).transform;
        sb::Transform local;
        local.rotation = sb::QuatMultiply(inverse, xf.rotation);
        local.position = sb::QuatRotate(inverse, xf.position - model_.position) * invScale;
        const Matrix44f m = ToMatrix(local, l.pivot);
        palette[static_cast<std::size_t>(l.bone)] = m;
        if (l.claim >= 0) {
            claims_[static_cast<std::size_t>(l.claim)].transform = m;
        }
    }
    if (std::getenv("WDX_PHYSICS_DEBUG") != nullptr) {
        Debug();
    }
    return true;
}

void WowPhysicsStage::Debug() {
    ++debugFrame_;
    sb::Scene& scene = Scene();
    // **Displacement from the seed pose, not from the animated one**: a claimed bone's entry in
    // the palette *is* last frame's physics result, so comparing against it measures physics
    // against itself.
    if (debugFrame_ % 200 == 0) {
        f32 worst = 0.0f, drop = 0.0f;
        i32 worstBone = -1;
        for (const Link& l : links_) {
            if (!l.dynamic) continue;
            const sb::Vec4& p = scene.Get(l.body).transform.position;
            const f32 d = Length3(p - l.seedPos);
            if (d > worst) { worst = d; worstBone = l.bone; }
            drop = std::min(drop, p.z - l.seedPos.z);
        }
        std::fprintf(stderr, "[phys] f%d moved-from-seed max=%.4f (bone %d) lowest dz=%.4f\n",
                     debugFrame_, worst, worstBone, drop);
    }
}

} // namespace

::whiteout::u16 WowCollisionMask(::whiteout::u16 category) {
    return MaskForCategory(category);
}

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
    return ::whiteout::m2::capsuleDensity(density, c, version);
}

std::unique_ptr<animation::IPoseStage> CreateWowPhysicsStage(const ::whiteout::m2::Model& model) {
    namespace w2 = ::whiteout::m2;
    if (!model.physics.has_value()) {
        return nullptr;
    }
    const w2::PhysicsData& phys = *model.physics;
    // What 12.1 declines to build: nothing at all without CreatePhysics (0x20), whatever PFDC or
    // PFID loaded; a file past version 6 fails to load, a PFID the model's SuppressPhysicsFile
    // flag disowns is never read, and a vegetation phantom (PHYT 2) has no bodies: it is its own
    // stage (CreateWowVegetationStage).
    if (!hasFlag(model.globalFlags.value, w2::GlobalFlag::CreatePhysics)) {
        return nullptr;
    }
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
    // still costs a virtual call per actor per frame.
    if (stage->Empty()) {
        return nullptr;
    }
    return stage;
}

} // namespace whiteout::flakes::renderer::profiles::wow
