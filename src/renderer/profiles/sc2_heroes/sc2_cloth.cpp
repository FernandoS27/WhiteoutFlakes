#include "renderer/profiles/sc2_heroes/sc2_cloth.h"

#include "renderer/profiles/sc2_heroes/sc2_native_stage.h"
#include "renderer/profiles/sc2_heroes/sc2_physics.h"

#include "whiteout/models/m3/structures.h"

#include "snowball/cloth_cook.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <vector>

namespace whiteout::flakes::renderer::profiles::sc2_heroes {
namespace {

namespace sb = ::snowball;
namespace w3 = ::whiteout::m3;
using ::whiteout::flakes::renderer::animation::IPoseStage;
using ::whiteout::flakes::renderer::animation::PoseStageContext;
using ::whiteout::flakes::renderer::model::FrameState;

/// The same world gravity the rigid-body stage runs at, scaled per cloth by
/// `PHCL.gravity` — `CModelPhysics_Build` multiplies `dmWorld_GetGravity()` by
/// that float and stores the product as the cloth's own gravity vector, so a
/// cloth at `gravity = 3` falls three times as fast as the ragdoll beside it.
constexpr sb::Vec4 kGravity{0.0f, 0.0f, -8.8f, 0.0f};

/// @name The warm-up, from `M3Physics_StepCloth`
///
/// A freshly built cloth is stepped **fifty times at 0.017 s** before its first
/// real frame — about 0.85 s of settling — so it enters the world hanging
/// rather than standing out in its authored rest shape. The dt is a distinct
/// literal (`0x3C8B4396`), not the 1/60 the same function writes and discards
/// one line earlier.
/// @{
constexpr f32 kWarmupDt = 0.017000001f;
constexpr i32 kWarmupSteps = 50;
/// @}

/// A frame longer than this settles slowly instead of exploding — the same cap
/// the rigid-body stage puts on its accumulator, for the same reason.
constexpr f32 kMaxDt = 0.05f;

/// @name Substepping
///
/// StarCraft II steps each cloth exactly once per rendered frame, at the
/// world's frame delta (`CModel_Update` hands `M3Physics_StepCloth` the world's
/// dt and nothing subdivides it). That is only accurate while the frame is
/// short: a collider that moves further than its own radius between two
/// samples can end the step on the far side of the cloth.
///
/// Measured on Jaina — whose `PHCL.gravity` of 5 is the second highest in the
/// corpus, so her cape is authored heavy and fast — the thigh and knee capsules
/// sweep 1.0 to 1.6 times their own radius per 60 Hz frame during a walk, and
/// half of those frames ended with cloth inside a leg under the 2018 solver.
/// D4's side-aware capsule modes answer part of that; the substeps answer the
/// rest, and touch only how often the host calls `Cloth::Step`.
/// `PoseStageContext::substepPhysics` turns them off.
///
/// The frame is split into equal parts rather than run off a fixed-rate
/// accumulator: an accumulator leaves some frames stepping zero times, which
/// reads as a stuttering cape above 60 fps, where equal parts always advance
/// exactly one frame's worth.
/// @{
constexpr f32 kMaxSubStep = 1.0f / 240.0f;
constexpr i32 kMaxSubSteps = 8;
/// @}

/// An M3 vertex names its bone in a **byte** and the skinning constant buffer
/// holds `bls::kMaxBones` = 256 matrices, so a cloth of more than 256 particles
/// cannot be addressed by the region it drives — both ceilings land on the same
/// number. Twenty of the corpus's 216 mesh-carrying cloths are over it (Zeratul
/// at 282, Tyrande Warden at 447, Zeratul Ultimate at 458); those models keep
/// their authored skin, which is the cape carried rigidly rather than nothing
/// at all. Lifting it means splitting the influenced region's triangles into
/// groups of at most 256 distinct particles and emitting one geoset per group.
constexpr std::size_t kMaxParticles = 256;

Vector3f RowOf(const Matrix44f& m, int r) {
    return {m.data[r][0], m.data[r][1], m.data[r][2]};
}

f32 Length3(const Vector3f& v) {
    return std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z);
}

sb::Vec4 ToVec4(const Vector3f& v) {
    return sb::Vec4{v.x, v.y, v.z, 0.0f};
}

/// A bone's model-space pose with its scale divided out, which is what
/// `M3Physics_StepCloth` hands the solver (rows normalised).
sb::ClothSqt SqtOf(const Matrix44f& m) {
    Quaternion q;
    Vector3f t;
    Sc2DecomposeBone(m, q, t);
    sb::ClothSqt s;
    s.position = sb::Vec4{t.x, t.y, t.z, 0.0f};
    s.rotation = sb::Vec4{q.x, q.y, q.z, q.w};
    return s;
}

/// @brief `PHCC` -> `ClothCapsuleDef`, per `CLOTH_HOST_NOTES.md` §3.6.
///
/// Two things in here look like transcription errors and are not. The **axis
/// swizzle** `(r0, r1, r2, r3) -> (r2, r1, -r0, r3)` maps the collider's
/// authored Z axis onto the +X the cloth narrowphase works along — the two
/// halves of the engine disagree about which way a capsule points. And the
/// **crossed scale factors**: after the swizzle the capsule's axis is the
/// authored row 2, yet the client scales the *length* by |row 0| and the
/// *radius* by |row 2|. Invisible for a uniformly scaled collider, which is
/// almost all of them, and as-built for the rest.
sb::ClothCapsuleDef BuildCapsule(const w3::ClothCollider& cc, const Matrix44f& inverseBind,
                                 i16 bone, f32 friction) {
    const Vector3f r0 = RowOf(cc.transform, 0);
    const Vector3f r1 = RowOf(cc.transform, 1);
    const Vector3f r2 = RowOf(cc.transform, 2);
    const f32 nAxis = Length3(r2);
    const f32 nY = Length3(r1);
    const f32 nZ = Length3(r0);

    Matrix44f swizzled = Matrix44f::identity();
    for (std::size_t j = 0; j < 3; ++j) {
        swizzled.data[0][j] = r2.data[j];
        swizzled.data[1][j] = r1.data[j];
        swizzled.data[2][j] = -r0.data[j];
        swizzled.data[3][j] = cc.transform.data[3][j];
    }

    // The bind matrix's own row norms, which the translation picks back up: the
    // client re-scales `Mloc.row3` by them because the inverse bind it just
    // multiplied through carried their reciprocals.
    const Matrix44f bind = Matrix44f::inverse(inverseBind);
    const Vector3f bindScale{Length3(RowOf(bind, 0)), Length3(RowOf(bind, 1)),
                             Length3(RowOf(bind, 2))};

    const Matrix44f local = swizzled * inverseBind;
    Quaternion q;
    Vector3f t;
    Sc2DecomposeBone(local, q, t);

    // A radius at or below 0.005 is kept and made inert by the solver, so the
    // record count always matches the chunk's.
    sb::ClothCapsuleDef def;
    def.rotation = sb::Vec4{q.x, q.y, q.z, q.w};
    def.position = sb::Vec4{t.x * bindScale.x, t.y * bindScale.y, t.z * bindScale.z, 0.0f};
    def.scale = sb::Vec4{nAxis, nY, nZ, 1.0f};
    def.radius0 = cc.radius * nAxis;
    def.radius1 = def.radius0;
    def.length = cc.height * nZ;
    def.friction = friction;
    def.bone = bone;
    return def;
}

/// @brief `PHCL`'s tuning block -> D4's `ClothParams`.
///
/// The chunk *is* SC2's 2018 parameter block wearing a tool's field names
/// (`DOMINO_GLUE.md` §6.8), and most of it lands on a lane of the same meaning:
/// the damping is D4's `drag` (both `v *= exp(-dt * k)`), the drag factor and
/// lift weigh the same aerodynamic force, the "skin collision" floats are the
/// attachment LUT and its stiffness, and `tracking` is how much of the frame's
/// motion the cloth is carried by. Three things do not carry over:
///
///   - the cooker packs every mesh edge into one phase, so `horizontal` and
///     `shear` have no lane of their own — `stretch` governs all of them, and
///     `bending` the pairs across each edge;
///   - D4 bends by distance, so `flatten` (the rest-angle kill) has nothing to
///     act on;
///   - the 2018 wind impulse's air density literal (1.2041) and its
///     uninitialised rest-pull lane are D4's own constants instead (1.225, and
///     a pull that defaults off — the same answer the zeroed stack gave).
sb::ClothParams ParamsOf(const w3::ClothPhysics& c) {
    sb::ClothParams p;
    p.gravity = kGravity * c.gravity;
    p.localWind = ToVec4(c.localWind);
    p.teleportFrame = c.tracking;
    p.teleportParent = c.tracking;
    p.stiffness3 = c.stretchStiffness;
    p.stiffness2 = c.bendingStiffness;
    p.impulseScale = c.explosionScale;
    p.windGain = c.windScale;
    p.aeroVelocity = c.dragFactor;
    p.lift = c.liftFactor;
    p.drag = c.damping;
    p.lutScale = c.skinOffset;
    p.lutExponent = c.skinExponent;
    p.attachStiffness = c.useSkinCollision != 0 ? c.skinStiffness : 0.0f;
    p.tetherStiffness = c.sphereStiffness;
    // StarCraft II's capsule test is D4's mode 2: the particle's proxy, its
    // neighbour one hop nearer the pins, picks the side and the normal, and the
    // particle takes the push (`CLOTH_SOLVE_NOTES.md` §3). D4's default adds a
    // refine that can end a push back inside: a fifth of Jaina's walk frames
    // left cloth in a leg, against none here.
    p.capsuleMode = 2;
    // No ground patch reaches the cloth; the height-field pass is off rather than
    // handed an empty one every step.
    p.heightField = false;
    return p;
}

// ---------------------------------------------------------------------------

class Sc2ClothStage final : public IPoseStage, public INativeStage {
public:
    Sc2ClothStage(const w3::Model& model, std::shared_ptr<const Sc2ClothBuild> build, i32 firstNode);

    void Run(FrameState& fs, const PoseStageContext& ctx) override;

    /// Nothing here needs the ground query or an aim target — a cloth is fully
    /// described by the model, exactly as a ragdoll is.
    bool NeedsHostInputs() const override {
        return false;
    }

    model::NativeStage Kind() const override {
        return model::NativeStage::Cloth;
    }
    /// Created again at the next run, and warmed up on that pose.
    void Reseed() override {
        cloths_.clear();
        created_ = false;
    }
    void SetHostWorld(const model::HostClothWorld* world) override {
        world_ = world != nullptr && world->set ? world : nullptr;
    }

private:
    void Create();
    /// The host's air and kicks onto every live cloth, before this frame's step.
    void Blow();
    void Step(f32 dt, const std::vector<sb::ClothSqt>& bones);
    void WriteFrames(FrameState& fs);
    void WriteSkinned(FrameState& fs, std::size_t piece);

    /// @brief Fill `animStep_` with the bone pose a fraction @p t through this
    ///        frame, from `animPrev_` to `anim_`.
    ///
    /// Nlerp, not slerp: the two poses are one rendered frame apart, where the
    /// angular error between the two is far below what a cloth collider can
    /// resolve, and the solver renormalises nothing it is handed — so the
    /// shorter-arc sign fix matters and the constant-speed property does not.
    void LerpBones(f32 t);

    /// @brief Whether @p piece is enabled this frame. Absent sampling — a
    ///        format or a model that never keys it — reads as on.
    static bool Active(const FrameState& fs, const Sc2ClothPiece& piece) {
        return piece.chunkIndex >= fs.clothActive.size() || fs.clothActive[piece.chunkIndex] != 0;
    }

    const w3::Model* model_;
    std::shared_ptr<const Sc2ClothBuild> build_;
    i32 firstNode_ = 0;
    std::vector<sb::Cloth> cloths_;
    /// Per cloth, whether `Create` took its asset; a refused one is never read.
    std::vector<u8> live_;
    /// Per cloth, local bone -> skeleton bone: the bone map inverted.
    std::vector<std::vector<std::size_t>> skeletonOf_;
    /// Every skeleton bone some piece skins to or hangs a collider on — the ones
    /// the frame has to refresh.
    std::vector<std::size_t> bones_;
    /// Skeleton bone -> its bind pose, which is what the cloth is created on.
    std::vector<sb::ClothSqt> bind_;
    /// Skeleton bone -> this frame's pose. One array for every piece, because
    /// the solver indexes it by skeleton bone and two cloths on one model
    /// routinely share bones.
    std::vector<sb::ClothSqt> anim_;
    /// Last frame's `anim_`, and the interpolated pose a substep is handed.
    /// Both empty until the first stepped frame, which is why substepping only
    /// engages once `animPrev_` has a frame in it.
    std::vector<sb::ClothSqt> animPrev_;
    std::vector<sb::ClothSqt> animStep_;
    bool created_ = false;
    const model::HostClothWorld* world_ = nullptr;
    /// A host's wind was handed the solver, and is taken back once it has none.
    bool blown_ = false;
};

Sc2ClothStage::Sc2ClothStage(const w3::Model& model, std::shared_ptr<const Sc2ClothBuild> build,
                             i32 firstNode)
    : model_(&model), build_(std::move(build)), firstNode_(firstNode) {
    const std::size_t boneCount = model.bones.size();
    bind_.resize(boneCount);
    for (std::size_t b = 0; b < boneCount; ++b) {
        bind_[b] = SqtOf(b < model.initialReference.size()
                             ? Matrix44f::inverse(model.initialReference[b].matrix)
                             : Matrix44f::identity());
    }
    std::vector<u8> used(boneCount, 0);
    for (const Sc2ClothPiece& piece : build_->pieces) {
        std::vector<std::size_t>& skeleton = skeletonOf_.emplace_back(piece.asset.bind.size(), 0);
        for (std::size_t b = 0; b < piece.asset.boneMap.size() && b < boneCount; ++b) {
            const i16 local = piece.asset.boneMap[b];
            used[b] |= local >= 0 ? 1u : 0u;
            if (local >= 0 && static_cast<std::size_t>(local) < skeleton.size())
                skeleton[static_cast<std::size_t>(local)] = b;
        }
    }
    for (std::size_t b = 0; b < boneCount; ++b) {
        if (used[b] != 0u) {
            bones_.push_back(b);
        }
    }
    anim_ = bind_;
}

void Sc2ClothStage::LerpBones(f32 t) {
    animStep_ = anim_;
    for (std::size_t b : bones_) {
        const sb::ClothSqt& a = animPrev_[b];
        const sb::ClothSqt& c = anim_[b];
        const f32 dot = a.rotation.x * c.rotation.x + a.rotation.y * c.rotation.y +
                        a.rotation.z * c.rotation.z + a.rotation.w * c.rotation.w;
        const f32 sign = dot < 0.0f ? -1.0f : 1.0f;
        sb::Vec4 q{a.rotation.x + (c.rotation.x * sign - a.rotation.x) * t,
                   a.rotation.y + (c.rotation.y * sign - a.rotation.y) * t,
                   a.rotation.z + (c.rotation.z * sign - a.rotation.z) * t,
                   a.rotation.w + (c.rotation.w * sign - a.rotation.w) * t};
        const f32 lenSq = q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w;
        // A blend of two opposed unit quaternions can cancel; identity is the
        // only answer here that cannot spread NaN through the solver.
        if (lenSq > 1e-12f) {
            const f32 inv = 1.0f / std::sqrt(lenSq);
            q = sb::Vec4{q.x * inv, q.y * inv, q.z * inv, q.w * inv};
        } else {
            q = sb::Vec4{0.0f, 0.0f, 0.0f, 1.0f};
        }
        animStep_[b].rotation = q;
        animStep_[b].position = a.position + (c.position - a.position) * t;
    }
}

void Sc2ClothStage::Create() {
    cloths_.resize(build_->pieces.size());
    live_.assign(build_->pieces.size(), 0);
    for (std::size_t i = 0; i < build_->pieces.size(); ++i) {
        const Sc2ClothPiece& piece = build_->pieces[i];
        // Created on the bind pose, which is where the cooked rest mesh is; the
        // warm-up's first step then carries it onto the live pose.
        live_[i] = cloths_[i].Create(piece.asset, sb::ClothSqt{}, bind_.data(), piece.params) &&
                           cloths_[i].ParticleCount() == static_cast<i32>(piece.particleCount)
                       ? 1u
                       : 0u;
    }
    created_ = true;
}

void Sc2ClothStage::Blow() {
    if (world_ == nullptr && !blown_)
        return;
    const Vector3f air = world_ != nullptr ? world_->wind : Vector3f{0.0f, 0.0f, 0.0f};
    for (std::size_t i = 0; i < cloths_.size(); ++i) {
        if (live_[i] == 0u)
            continue;
        cloths_[i].SetWind(build_->pieces[i].params.localWind, sb::Vec4{air.x, air.y, air.z, 0.0f});
        if (world_ == nullptr)
            continue;
        for (const model::HostClothWorld::Blast& blast : world_->blasts)
            cloths_[i].ApplyImpulse(sb::Vec4{blast.centre.x, blast.centre.y, blast.centre.z, 0.0f}, blast.radius,
                                    blast.strength);
    }
    blown_ = world_ != nullptr;
}

void Sc2ClothStage::Step(f32 dt, const std::vector<sb::ClothSqt>& bones) {
    sb::ClothStepInput input;
    input.dt = dt;
    input.bones = bones.data();
    input.boneCount = static_cast<i32>(bones.size());
    for (std::size_t i = 0; i < cloths_.size(); ++i) {
        if (live_[i] != 0u) {
            cloths_[i].Step(input);
        }
    }
}

void Sc2ClothStage::WriteFrames(FrameState& fs) {
    for (std::size_t i = 0; i < build_->pieces.size(); ++i) {
        const Sc2ClothPiece& piece = build_->pieces[i];
        // `active` gates the *write-back*, not the step. StarCraft II samples it
        // after `dmCloth_Step` and tests it at the top of the skinning pass, so
        // an inactive cloth goes on simulating and simply stops feeding the
        // mesh — which is why it snaps back to a settled shape rather than a
        // stale one when it comes on again.
        if (live_[i] == 0u || !Active(fs, piece)) {
            WriteSkinned(fs, i);
            continue;
        }
        const sb::Cloth& cloth = cloths_[i];
        const std::size_t base =
            static_cast<std::size_t>(firstNode_) + piece.firstParticle;
        for (std::size_t k = 0; k < piece.particleCount; ++k) {
            // Three basis rows and the origin: the rows already map rest onto
            // live, which is what makes `translate(-rest)` the whole inverse
            // bind.
            const sb::ClothFrame& frame = cloth.OutputFrame(static_cast<i32>(k));
            Matrix44f m = Matrix44f::identity();
            for (int r = 0; r < 4; ++r) {
                m.data[r][0] = frame[static_cast<std::size_t>(r)].x;
                m.data[r][1] = frame[static_cast<std::size_t>(r)].y;
                m.data[r][2] = frame[static_cast<std::size_t>(r)].z;
            }
            fs.boneWorldMatrices[base + k] = m;
        }
    }
}

/// What StarCraft II draws for a region nobody feeds was not traced; left alone,
/// the palette holds the seeded bind pose, which leaves the cape on the ground
/// while its rider mounts (every `active` key in the corpus turns a cloth off
/// for a ride or a hearth). So the region rides the particles' own skin
/// instead: each node is `translate(rest)` times its bones' blended skinning
/// matrix, the authored cape carried rigidly by the body.
void Sc2ClothStage::WriteSkinned(FrameState& fs, std::size_t i) {
    const Sc2ClothPiece& piece = build_->pieces[i];
    const std::vector<std::size_t>& skeleton = skeletonOf_[i];
    const std::size_t base = static_cast<std::size_t>(firstNode_) + piece.firstParticle;
    const std::size_t count = (std::min)(
        {piece.particleCount, piece.asset.skinWeights.size(), piece.asset.skinBones.size()});
    for (std::size_t k = 0; k < count; ++k) {
        const sb::Vec4& w = piece.asset.skinWeights[k];
        const f32 weights[4] = {w.x, w.y, w.z, w.w};
        Matrix44f skin = Matrix44f::identity();
        for (auto& row : skin.data)
            for (f32& v : row)
                v = 0.0f;
        f32 sum = 0.0f;
        for (std::size_t j = 0; j < 4; ++j) {
            const std::size_t local = static_cast<std::size_t>(piece.asset.skinBones[k][j]);
            if (!(weights[j] > 0.0f) || local >= skeleton.size())
                continue;
            const std::size_t b = skeleton[local];
            if (b >= model_->initialReference.size())
                continue;
            const Matrix44f m = model_->initialReference[b].matrix * fs.boneWorldMatrices[b];
            for (int r = 0; r < 4; ++r)
                for (int c = 0; c < 4; ++c)
                    skin.data[r][c] += weights[j] * m.data[r][c];
            sum += weights[j];
        }
        if (sum > 0.0f)
            fs.boneWorldMatrices[base + k] = Matrix44f::translation(piece.restPositions[k]) * skin;
    }
}

void Sc2ClothStage::Run(FrameState& fs, const PoseStageContext& ctx) {
    if (fs.boneWorldMatrices.size() < static_cast<std::size_t>(firstNode_) + build_->particleCount)
        return; // The palette was not widened; writing would run off the end.

    for (std::size_t b : bones_) {
        if (b < fs.boneWorldMatrices.size())
            anim_[b] = SqtOf(fs.boneWorldMatrices[b]);
    }

    if (!created_) {
        Create();
        // The warm-up runs on the pose that built it, so a model that spawns
        // mid-animation settles into *that* pose rather than into bind. Its
        // first step is a teleport, which carries the whole cloth from the bind
        // pose it was created on with its pinned roots, rather than dragging the
        // free half across by its constraints.
        for (sb::Cloth& cloth : cloths_)
            cloth.ForceTeleport();
        for (i32 s = 0; s < kWarmupSteps; ++s)
            Step(kWarmupDt, anim_);
        animPrev_ = anim_;
        WriteFrames(fs);
        return;
    }

    Blow();
    // Real time, not animation time: a paused actor's cloth still settles. Same
    // rule as the WoW stage, and for the same reason.
    const f32 dt = (std::min)(static_cast<f32>(ctx.frameDtMs) * 0.001f, kMaxDt);
    if (dt > 0.0f) {
        i32 steps = 1;
        if (ctx.substepPhysics && dt > kMaxSubStep && animPrev_.size() == anim_.size()) {
            steps = (std::min)(static_cast<i32>(std::ceil(dt / kMaxSubStep)), kMaxSubSteps);
        }
        const f32 subDt = dt / static_cast<f32>(steps);
        for (i32 s = 1; s <= steps; ++s) {
            // Substepping only helps if the colliders move *between* substeps.
            // Handing every substep the same end-of-frame pose would shrink the
            // cloth's own integration but leave each capsule teleporting its
            // whole frame of travel in one go — the thing being fixed. So the
            // bones are walked from last frame's pose to this one.
            if (steps > 1) {
                LerpBones(static_cast<f32>(s) / static_cast<f32>(steps));
                Step(subDt, animStep_);
            } else {
                Step(subDt, anim_);
            }
        }
    }
    animPrev_ = anim_;
    WriteFrames(fs);
}

} // namespace

Sc2ClothBuild Sc2BuildCloth(const w3::Model& model) {
    Sc2ClothBuild out;
    if (model.clothPhysics.empty() || model.bones.empty() || model.divisions.empty())
        return out;

    const auto& div = model.divisions[0];
    const std::size_t vertexCount = model.vertices.vertexCount();
    if (vertexCount == 0)
        return out;
    const std::vector<Vector3f> positions = model.vertices.getPositions();
    const std::size_t boneCount = model.bones.size();

    for (std::size_t ci = 0; ci < model.clothPhysics.size(); ++ci) {
        const w3::ClothPhysics& c = model.clothPhysics[ci];

        // A `PHCL` with no per-vertex data is not a broken cloth: it is a
        // **collider source**, a record that exists only to carry `PHCC`
        // capsules for *another* model's cloth to collide against — a mount
        // under a rider's cape. StarCraft II attaches those through
        // `RegisterClothColliderSource` on the actor layer
        // (`CLOTH_HOST_NOTES.md` §3.5), which needs two models and an
        // attachment; the viewer has neither, so there is nothing to build.
        // Common enough to be worth naming: it is most of the corpus's `PHCL`
        // records.
        if (c.simEnabled.empty())
            continue;

        const std::size_t simRegion = c.cageRegion;
        if (simRegion >= div.regions.size())
            continue;
        const auto& region = div.regions[simRegion];
        const std::size_t n = region.vertexCount;
        if (n < 3 || n > kMaxParticles || region.indexCount < 3)
            continue;
        if (c.simEnabled.size() != n || c.vertexBones.size() != n || c.vertexWeights.size() != n)
            continue;
        if (static_cast<std::size_t>(region.firstVertex) + n > vertexCount)
            continue;
        const std::size_t iEnd = static_cast<std::size_t>(region.firstIndex) + region.indexCount;
        if (iEnd > div.faces.size())
            continue;

        const auto colliderBone = [&](const w3::ClothCollider& cc) {
            const std::size_t bone = cc.bone;
            return bone < boneCount && bone < model.initialReference.size() ? bone : boneCount;
        };

        // The cloth's own bones: every bone a vertex skins to or a collider
        // rides, in skeleton order. The solver places a capsule through this
        // map too, so a collider's bone is one of them.
        std::vector<u8> used(boneCount, 0);
        for (std::size_t v = 0; v < n; ++v) {
            for (int k = 0; k < 4; ++k) {
                const ::whiteout::u32 slot = (c.vertexBones[v] >> (8 * k)) & 0xFFu;
                const ::whiteout::u32 w = (c.vertexWeights[v] >> (8 * k)) & 0xFFu;
                if (w != 0u && slot < boneCount)
                    used[slot] = 1;
            }
        }
        for (const w3::ClothCollider& cc : c.colliders) {
            if (colliderBone(cc) < boneCount)
                used[colliderBone(cc)] = 1;
        }

        sb::ClothMesh mesh;
        mesh.boneMap.assign(boneCount, i16{-1});
        for (std::size_t b = 0; b < boneCount; ++b) {
            if (used[b] == 0u)
                continue;
            mesh.boneMap[b] = static_cast<i16>(mesh.bind.size());
            mesh.bind.push_back(SqtOf(b < model.initialReference.size()
                                          ? Matrix44f::inverse(model.initialReference[b].matrix)
                                          : Matrix44f::identity()));
        }
        if (mesh.bind.empty())
            mesh.boneMap.clear();

        mesh.vertices.resize(n);
        for (std::size_t v = 0; v < n; ++v) {
            sb::ClothMeshVertex& mv = mesh.vertices[v];
            mv.position = ToVec4(positions[region.firstVertex + v]);
            // `simEnabled` bit 0 is *movable*: clear means pinned. Bit 1 flagged
            // the vertex for the 2018 solver's self collision (which also made
            // its capsule test sample the particle, not the proxy); D4 has no
            // counterpart, and no shipped cloth sets it.
            mv.pinned = (c.simEnabled[v] & 1u) == 0u;
            f32 lanes[4] = {};
            f32 sum = 0.0f;
            for (int k = 0; k < 4; ++k) {
                const ::whiteout::u32 slot = (c.vertexBones[v] >> (8 * k)) & 0xFFu;
                const f32 w = static_cast<f32>((c.vertexWeights[v] >> (8 * k)) & 0xFFu) / 255.0f;
                const bool live = w > 0.0f && slot < boneCount;
                mv.bones[static_cast<std::size_t>(k)] = live ? mesh.boneMap[slot] : i16{0};
                lanes[k] = live ? w : 0.0f;
                sum += lanes[k];
            }
            // **Normalised.** The solver skins with the weights as given, and a
            // four-influence set that floor-rounds to 253 rather than 255 would
            // hold a pinned particle 1% of its distance from the origin off its
            // vertex. A vertex with no skin at all cannot be held by anything,
            // so it is left free rather than pinned to the origin.
            if (sum > 0.0f) {
                const f32 inv = 1.0f / sum;
                mv.weights = sb::Vec4{lanes[0] * inv, lanes[1] * inv, lanes[2] * inv, lanes[3] * inv};
            } else {
                mv.pinned = false;
            }
        }

        mesh.triangles.reserve(region.indexCount / 3);
        for (std::size_t i = region.firstIndex; i + 2 < iEnd; i += 3) {
            const ::whiteout::u16 a = div.faces[i];
            const ::whiteout::u16 b = div.faces[i + 1];
            const ::whiteout::u16 d = div.faces[i + 2];
            if (a >= n || b >= n || d >= n)
                continue;
            mesh.triangles.push_back({a, b, d});
        }
        if (mesh.triangles.empty())
            continue;

        for (const w3::ClothCollider& cc : c.colliders) {
            const std::size_t bone = colliderBone(cc);
            if (bone < boneCount) {
                mesh.capsules.push_back(BuildCapsule(cc, model.initialReference[bone].matrix,
                                                     static_cast<i16>(bone), c.friction));
            }
        }
        // `PHCL.density` weighs the cloth against the air: the solver divides
        // its aerodynamic forces and impulses by it.
        mesh.density = std::isfinite(c.density) && c.density > 0.0f ? c.density : 1.0f;

        sb::ClothCooked cooked;
        if (!sb::CookCloth(mesh, cooked))
            continue;

        Sc2ClothPiece piece;
        piece.asset = std::move(cooked.asset);
        piece.params = ParamsOf(c);
        piece.chunkIndex = ci;
        piece.simRegion = simRegion;
        piece.oldToNew.resize(n);
        for (std::size_t v = 0; v < n; ++v)
            piece.oldToNew[v] = static_cast<::whiteout::i16>(cooked.particleOf[v]);
        piece.particleCount = static_cast<std::size_t>(piece.asset.count);
        piece.firstParticle = out.particleCount;

        piece.restPositions.resize(piece.particleCount);
        for (std::size_t p = 0; p < piece.particleCount; ++p) {
            const sb::Vec4& r = piece.asset.rest[p];
            piece.restPositions[p] = {r.x, r.y, r.z};
        }

        for (const w3::ClothProxy& proxy : c.proxies) {
            if (proxy.clothIndex == simRegion && proxy.proxyIndex < div.regions.size())
                piece.influencedRegions.push_back(proxy.proxyIndex);
        }

        out.particleCount += piece.particleCount;
        out.pieces.push_back(std::move(piece));
    }
    return out;
}

std::unique_ptr<animation::IPoseStage>
CreateSc2ClothStage(const w3::Model& model, std::shared_ptr<const Sc2ClothBuild> build,
                    i32 firstNode) {
    if (!build || build->pieces.empty())
        return nullptr;
    return std::make_unique<Sc2ClothStage>(model, std::move(build), firstNode);
}

} // namespace whiteout::flakes::renderer::profiles::sc2_heroes
