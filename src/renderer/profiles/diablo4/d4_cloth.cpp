#include "renderer/profiles/diablo4/d4_cloth.h"

#include "renderer/profiles/diablo4/d4_bone_frame.h"

#include "whiteout/sno/d4/appearance.h"
#include "whiteout/sno/d4/physics.h"

#include "snowball/transform.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>

namespace whiteout::flakes::renderer::profiles::diablo4 {
namespace {

namespace sb = ::snowball;
namespace d4 = ::whiteout::sno::d4;
using animation::IPoseStage;
using animation::PoseStageContext;
using model::FrameState;

constexpr f32 kFltEpsilon = 1.1920929e-07f;
constexpr f32 kTiny = 1.1754944e-35f;
constexpr f32 kTwoPi = 6.2831855f;
/// ClothHost_Tick's clamp on the frame's dt.
constexpr f32 kMinDt = 0.005f;
constexpr f32 kMaxDt = 1.0f / 30.0f;
/// The shortest arc from +X to +Z: a hardpoint capsule lies along its Z, the
/// cloth's along X.
constexpr sb::Vec4 kXToZ{0.0f, -0.70710677f, 0.0f, 0.70710677f};

sb::Vec4 Vec(const Vector4f& v) {
    return sb::Vec4{v.x, v.y, v.z, v.w};
}
sb::Vec4 Point(const Vector3f& v) {
    return sb::Vec4{v.x, v.y, v.z, 0.0f};
}
sb::Vec4 Quat(const Quaternion& q) {
    return sb::Vec4{q.x, q.y, q.z, q.w};
}
i16 Index(u16 v) {
    return static_cast<i16>(v);
}

/// A model-space bone as the host hands it the solver: the rotation, the
/// position, and the largest axis scale on every lane.
sb::ClothSqt SqtOf(const Matrix44f& m) {
    const D4BoneFrame f = D4DecomposeBone(m);
    sb::ClothSqt s;
    s.rotation = Quat(f.q);
    s.position = Point(f.p);
    s.scale = sb::Vec4::Splat(f.scale);
    return s;
}

sb::ClothSqt SqtOf(const d4::Prs& p) {
    sb::ClothSqt s;
    s.position = Point(p.translation);
    s.rotation = Quat(p.q);
    s.scale = sb::Vec4::Splat((std::max)({p.scale.x, p.scale.y, p.scale.z}));
    return s;
}

/// The gust oscillator (`ClothHost_Gust`, update 0x14134BAB0). The game draws
/// from one generator every system shares; each cloth gets its own here, the
/// same multiply-with-carry.
struct Gust {
    u32 x = 0;
    u32 c = 0;
    f32 amplitudeTarget = 0.0f, amplitude = 0.0f;
    f32 frequencyTarget = 0.0f, frequency = 1.0f;
    f32 phase = 0.0f;

    u32 Draw() {
        const std::uint64_t t = 0x6AC690C5ull * x + c;
        x = static_cast<u32>(t);
        c = static_cast<u32>(t >> 32);
        return x;
    }
    static f32 Unit(u32 r) {
        return static_cast<f32>(r) * 2.3283064e-10f;
    }
    void Init(const D4ClothPiece& p, u32 seed) {
        x = seed;
        c = 0;
        phase = 0.0f;
        amplitude = 0.0f;
        frequency = 1.0f;
        amplitudeTarget = Unit(Draw()) * (p.amplitudeMax - p.amplitudeMin) + p.amplitudeMin;
        frequencyTarget = ((p.frequencyMax - p.frequencyMin) * static_cast<f32>(Draw())) * 2.3283064e-10f +
                          p.frequencyMin;
    }
    void Update(const D4ClothPiece& p, f32 dt) {
        if ((Draw() & 0x7Fu) == 0)
            amplitudeTarget = (p.amplitudeMax - p.amplitudeMin) * Unit(Draw()) + p.amplitudeMin;
        const f32 k = std::clamp(dt + dt, 0.0f, 1.0f);
        amplitude += (amplitudeTarget - amplitude) * k;
        if ((Draw() & 0xFFu) == 0)
            frequencyTarget = ((p.frequencyMax - p.frequencyMin) * static_cast<f32>(Draw())) * 2.3283064e-10f +
                              p.frequencyMin;
        frequency += (frequencyTarget - frequency) * k;
        phase += (frequency * kTwoPi) * dt;
        if (phase > kTwoPi)
            phase -= kTwoPi;
    }
};

class D4ClothStage final : public IPoseStage {
public:
    explicit D4ClothStage(std::vector<D4ClothPiece> pieces) : pieces_(std::move(pieces)) {
        cloths_.resize(pieces_.size());
        live_.assign(pieces_.size(), 0);
        relax_.assign(pieces_.size(), 0);
        gusts_.resize(pieces_.size());
        bones_.resize(pieces_.size());
    }

    void Run(FrameState& fs, const PoseStageContext& ctx) override;

    bool NeedsHostInputs() const override {
        return false;
    }

private:
    void Create(std::size_t i, const FrameState& fs);
    void ReadBones(std::size_t i, const FrameState& fs);
    void WriteBack(FrameState& fs, const PoseStageContext& ctx);

    std::vector<D4ClothPiece> pieces_;
    std::vector<sb::Cloth> cloths_;
    std::vector<u8> live_;
    /// Steps of settle still owed, run on the next frame in place of a step.
    std::vector<i32> relax_;
    std::vector<Gust> gusts_;
    /// Per piece, this frame's pose of every bone of its appearance.
    std::vector<std::vector<sb::ClothSqt>> bones_;
    /// The scale the world hands the step (host+228).
    std::vector<f32> scale_;
    bool created_ = false;
    std::vector<Matrix44f> animated_;
    std::vector<u8> written_;
    bool debug_ = std::getenv("WDX_PHYSICS_DEBUG") != nullptr;
    i32 debugFrame_ = 0;
};

void D4ClothStage::ReadBones(std::size_t i, const FrameState& fs) {
    const D4ClothPiece& p = pieces_[i];
    std::vector<sb::ClothSqt>& out = bones_[i];
    out = p.bind;
    for (std::size_t b = 0; b < p.nodes.size() && b < out.size(); ++b) {
        const auto node = static_cast<std::size_t>(p.nodes[b]);
        if (p.nodes[b] >= 0 && node < fs.boneWorldMatrices.size())
            out[b] = SqtOf(fs.boneWorldMatrices[node]);
    }
}

void D4ClothStage::Create(std::size_t i, const FrameState& fs) {
    const D4ClothPiece& p = pieces_[i];
    // ClothHost_Create: the actor's scale (1 here) times bone 0's.
    f32 s = 1.0f;
    if (!p.nodes.empty() && p.nodes[0] >= 0 && static_cast<std::size_t>(p.nodes[0]) < fs.boneWorldMatrices.size())
        s *= SqtOf(fs.boneWorldMatrices[static_cast<std::size_t>(p.nodes[0])]).scale.x;
    sb::ClothSqt world;
    world.scale = sb::Vec4::Splat(s);
    scale_[i] = s >= kFltEpsilon ? (std::min)(s, 100.0f) : kFltEpsilon;
    live_[i] = cloths_[i].Create(p.asset, world, p.bind.data(), p.params) ? 1u : 0u;
    if (live_[i] == 0u)
        return;
    if (debug_) {
        i32 outputs = 0;
        for (const i16 bone : p.asset.outputMap)
            outputs += bone >= 0 && static_cast<std::size_t>(bone) < p.nodes.size() && p.nodes[static_cast<std::size_t>(bone)] >= 0;
        std::fprintf(stderr, "[phys] d4 cloth %zu: particles=%d simulated=%d outputs=%d capsules=%zu\n", i,
                     cloths_[i].ParticleCount(), p.asset.count - p.asset.firstSimulated, outputs,
                     p.asset.capsules.size());
    }
    cloths_[i].SetCapsuleFriction(p.capsuleFriction);
    cloths_[i].SetPlaneParams(p.planeFriction, p.planePush);
    gusts_[i].Init(p, 0x9E3779B9u + static_cast<u32>(i));
    relax_[i] = p.relaxSteps;
}

void D4ClothStage::WriteBack(FrameState& fs, const PoseStageContext& ctx) {
    animated_.assign(fs.boneWorldMatrices.begin(), fs.boneWorldMatrices.end());
    written_.assign(fs.boneWorldMatrices.size(), 0);
    for (std::size_t i = 0; i < pieces_.size(); ++i) {
        if (live_[i] == 0u)
            continue;
        const D4ClothPiece& p = pieces_[i];
        const sb::Cloth& cloth = cloths_[i];
        const i32 count = (std::min)(cloth.ParticleCount(), static_cast<i32>(p.asset.outputMap.size()));
        for (i32 k = 0; k < count; ++k) {
            const i32 bone = p.asset.outputMap[static_cast<std::size_t>(k)];
            if (bone < 0 || static_cast<std::size_t>(bone) >= p.nodes.size())
                continue;
            const i32 node = p.nodes[static_cast<std::size_t>(bone)];
            if (node < 0 || static_cast<std::size_t>(node) >= fs.boneWorldMatrices.size())
                continue;
            // The host reads the frame back as a rotation and an origin,
            // unit scale (CLOTH_D4_NOTES.md §3).
            const sb::ClothFrame& f = cloth.OutputFrame(k);
            const f32 rows[3][3] = {{f[0].x, f[0].y, f[0].z}, {f[1].x, f[1].y, f[1].z}, {f[2].x, f[2].y, f[2].z}};
            fs.boneWorldMatrices[static_cast<std::size_t>(node)] =
                D4BoneMatrix(D4QuatOfRows(rows), Vector3f{f[3].x, f[3].y, f[3].z});
            written_[static_cast<std::size_t>(node)] = 1;
        }
    }
    if (debug_ && ++debugFrame_ % 200 == 0) {
        // How far the cloth carries its bones from the animation's pose.
        f32 moved = 0.0f;
        for (std::size_t n = 0; n < written_.size(); ++n)
            if (written_[n]) {
                const Matrix44f& a = animated_[n];
                const Matrix44f& c = fs.boneWorldMatrices[n];
                const f32 dx = c.data[3][0] - a.data[3][0], dy = c.data[3][1] - a.data[3][1],
                          dz = c.data[3][2] - a.data[3][2];
                moved = (std::max)(moved, std::sqrt(dx * dx + dy * dy + dz * dz));
            }
        std::fprintf(stderr, "[phys] d4 cloth f%d moved-from-animation max=%.3f\n", debugFrame_, moved);
    }
    // A bone below a cloth bone that the cloth does not pose keeps its
    // animated local transform on the new parent (pose_stage.h: a stage that
    // writes a bone owns its descendants). Parents come first.
    if (ctx.nodeParents.size() != fs.boneWorldMatrices.size())
        return;
    for (std::size_t n = 0; n < fs.boneWorldMatrices.size(); ++n) {
        const i32 parent = ctx.nodeParents[n];
        if (written_[n] || parent < 0 || !written_[static_cast<std::size_t>(parent)])
            continue;
        const auto pn = static_cast<std::size_t>(parent);
        fs.boneWorldMatrices[n] = animated_[n] * Matrix44f::inverse(animated_[pn]) * fs.boneWorldMatrices[pn];
        written_[n] = 1;
    }
}

void D4ClothStage::Run(FrameState& fs, const PoseStageContext& ctx) {
    if (fs.boneWorldMatrices.empty())
        return;
    if (!created_) {
        scale_.assign(pieces_.size(), 1.0f);
        for (std::size_t i = 0; i < pieces_.size(); ++i)
            Create(i, fs);
        created_ = true;
    }
    // Real time, as every cloth here: a paused actor's cloth still settles. A
    // frame with no time steps nothing but still shows the last readback.
    const f32 frame = static_cast<f32>(ctx.frameDtMs) * 0.001f;
    if (frame > 0.0f) {
        const f32 dt = frame >= kMinDt ? (std::min)(frame, kMaxDt) : kMinDt;
        for (std::size_t i = 0; i < pieces_.size(); ++i) {
            if (live_[i] == 0u)
                continue;
            const D4ClothPiece& p = pieces_[i];
            sb::Cloth& cloth = cloths_[i];
            ReadBones(i, fs);
            sb::Vec4 local = sb::Vec4::Splat(kTiny);
            if (sb::LengthSquared3(p.selfWind) >= kFltEpsilon) {
                Gust& g = gusts_[i];
                g.Update(p, dt);
                local = p.selfWind * ((std::sin(g.phase) * g.amplitude) * 0.25f + 1.0f);
            }
            cloth.SetWind(local, sb::Vec4{});

            sb::ClothSqt world;
            world.scale = sb::Vec4::Splat(scale_[i]);
            if (relax_[i] > 0) {
                sb::ClothRelaxInput in;
                in.dt = 1.0f / 60.0f;
                in.drag = p.params.drag;
                in.steps = relax_[i];
                in.world = world;
                in.bones = bones_[i].data();
                in.perParticleBlend = p.perParticleBlend;
                cloth.Relax(in);
                relax_[i] = 0;
                continue;
            }
            sb::ClothStepInput in;
            in.dt = dt;
            in.blend = 1.0f;
            in.world = world;
            in.bones = bones_[i].data();
            in.boneCount = static_cast<i32>(bones_[i].size());
            in.perParticleBlend = p.perParticleBlend;
            cloth.Step(in);
        }
    }
    WriteBack(fs, ctx);
}

} // namespace

D4ClothPiece D4BuildClothPiece(const d4::Appearance& app, const d4::ClothData& data, const d4::Cloth& def,
                               std::span<const std::pair<d4::CollisionCapsule, u32>> globalCapsules,
                               std::vector<i32> nodes) {
    D4ClothPiece out;
    const std::vector<d4::Bone>& bones = app.skeleton.bones;
    out.nodes = std::move(nodes);
    out.bind.reserve(bones.size());
    for (const d4::Bone& b : bones)
        out.bind.push_back(SqtOf(b.transform));

    // The cooked block is DmCloth_Create's asset as it stands
    // (CLOTH_D4_NOTES.md §2): every per-particle array holds the capacity.
    sb::ClothAsset& a = out.asset;
    a.count = static_cast<i16>(data.vertexCount);
    a.padded = static_cast<i16>(data.vertexCapacity);
    a.firstSimulated = static_cast<i16>(data.kinematicCount);
    a.lutLevels = static_cast<i16>(data.maxLevel);
    a.count268 = static_cast<i16>(data.constraintCount);
    a.density = data.density;
    const std::size_t np = data.vertexCapacity;
    a.rest.assign(np, sb::Vec4{});
    a.attachNormal.assign(np, sb::Vec4{});
    a.weight.assign(np, 0.0f);
    a.pullWeight.assign(np, 0.0f);
    a.skinBlend.assign(np, 0.0f);
    a.refFrame.assign(np, {});
    a.level.assign(np, 0);
    a.tetherLength.assign(np, 0.0f);
    a.parent.assign(np, -1);
    a.tetherRoot.assign(np, -1);
    a.frameNeighbour.assign(np, 0);
    a.skinWeights.assign(np, sb::Vec4{});
    a.skinBones.assign(np, {});
    a.outputMap.assign(np, -1);
    for (std::size_t i = 0; i < np; ++i) {
        if (i < data.bindVertices.size())
            a.rest[i] = Vec(data.bindVertices[i]);
        if (i < data.bindNormals.size())
            a.attachNormal[i] = Vec(data.bindNormals[i]);
        if (i < data.invMasses.size())
            a.weight[i] = data.invMasses[i];
        if (i < data.blendWeights.size())
            a.pullWeight[i] = data.blendWeights[i];
        if (i < data.animBlendFractions.size())
            a.skinBlend[i] = data.animBlendFractions[i];
        if (i < data.deltaFrames.size())
            for (int r = 0; r < 4; ++r)
                a.refFrame[i][static_cast<std::size_t>(r)] = Vec(data.deltaFrames[i][static_cast<std::size_t>(r)]);
        if (i < data.levels.size())
            a.level[i] = Index(data.levels[i]);
        if (i < data.attachmentLengths.size())
            a.tetherLength[i] = data.attachmentLengths[i];
        if (i < data.parentIndices.size())
            a.parent[i] = Index(data.parentIndices[i]);
        if (i < data.kinematicRoots.size())
            a.tetherRoot[i] = Index(data.kinematicRoots[i]);
        if (i < data.tangentIndices.size())
            a.frameNeighbour[i] = Index(data.tangentIndices[i]);
        if (i < data.weights.size())
            a.skinWeights[i] = Vec(data.weights[i]);
        for (std::size_t k = 0; k < 4 && 4 * i + k < data.driverInfluences.size(); ++k)
            a.skinBones[i][k] = Index(data.driverInfluences[4 * i + k]);
        if (i < data.followerIndices.size())
            a.outputMap[i] = Index(data.followerIndices[i]);
    }
    for (std::size_t t = 0; t + 2 < data.triangles.size(); t += 3)
        a.triangles.push_back({Index(data.triangles[t]), Index(data.triangles[t + 1]), Index(data.triangles[t + 2])});

    // Cluster slot k is the asset's phase table k; the solver runs them in the
    // order 2, 3, 1, 0, and whole quads past a batch's end, so those pairs
    // must exist too.
    constexpr std::size_t kSolveSlot[4] = {2, 3, 1, 0};
    std::size_t pairCount = data.constraintIndices.size() / 2;
    for (std::size_t phase = 0; phase < 4; ++phase) {
        for (const d4::ClothData::Cluster& c : data.clusters[kSolveSlot[phase]]) {
            a.phases[phase].push_back(sb::ClothBatch{c.start, c.end});
            const std::size_t quads = c.end > c.start ? (c.end - c.start + 3u) / 4u : 0u;
            pairCount = (std::max)(pairCount, static_cast<std::size_t>(c.start) + 4 * quads);
        }
    }
    a.pairs.assign(pairCount, {});
    a.restLength.assign(pairCount, 0.0f);
    for (std::size_t k = 0; k < pairCount && 2 * k + 1 < data.constraintIndices.size(); ++k)
        a.pairs[k] = {Index(data.constraintIndices[2 * k]), Index(data.constraintIndices[2 * k + 1])};
    for (std::size_t k = 0; k < pairCount && k < data.constraintLengths.size(); ++k)
        a.restLength[k] = data.constraintLengths[k];
    for (std::size_t t = 0; t + 2 < data.bendTriangles.size(); t += 3) {
        a.bendTriangles.push_back(
            {Index(data.bendTriangles[t]), Index(data.bendTriangles[t + 1]), Index(data.bendTriangles[t + 2])});
        a.bendWeights.push_back({data.bendWeights[t], data.bendWeights[t + 1], data.bendWeights[t + 2]});
    }
    for (const d4::ClothData::Capsule& c : data.capsules) {
        sb::ClothCapsuleDef d;
        d.position = Vec(c.position);
        d.rotation = Vec(c.rotation);
        d.scale = Vec(c.scale);
        d.radius0 = c.radius1;
        d.radius1 = c.radius2;
        d.length = c.height;
        d.friction = c.friction;
        d.bone = Index(c.bone);
        d.mode = c.solver;
        d.flag = c.hide;
        a.capsules.push_back(d);
    }
    for (const d4::ClothData::Plane& pl : data.planes) {
        sb::ClothPlaneDef d;
        d.origin = Vec(pl.position);
        d.rotation = Vec(pl.rotation);
        d.push = pl.stiffness;
        d.friction = pl.friction;
        d.bone = Index(pl.bone);
        a.planes.push_back(d);
    }
    for (const d4::ClothData::Frame& f : data.driverBindPose) {
        sb::ClothSqt s;
        s.position = Vec(f.position);
        s.rotation = Vec(f.rotation);
        s.scale = Vec(f.scale);
        a.bind.push_back(s);
    }
    for (u16 m : data.driverMap)
        a.boneMap.push_back(Index(m));

    // Flag 4: the actor's global cloth capsules, in the cloth bone's frame
    // through its `transformInv`, each on a local bone of its own if the map
    // has none (ClothHost_BuildAsset, 3.3.0 0x140DBE7C0).
    if ((def.flags & 4u) != 0) {
        for (const auto& [cc, slot] : globalCapsules) {
            (void)slot;
            if (a.capsules.size() >= 64)
                break;
            const d4::Hardpoint& hp = cc.hardpoint;
            const bool hasBone = hp.bone >= 0 && static_cast<std::size_t>(hp.bone) < bones.size();
            sb::Vec4 pq{0.0f, 0.0f, 0.0f, 1.0f};
            sb::Vec4 pp{};
            if (hasBone) {
                const d4::Prs& inv = bones[static_cast<std::size_t>(hp.bone)].transformInv;
                pq = Quat(inv.q);
                pp = Point(inv.translation);
            }
            if (hp.ignoreParentOrientation)
                pq = sb::Vec4{0.0f, 0.0f, 0.0f, 1.0f};
            sb::ClothCapsuleDef d;
            d.position = pp + sb::QuatRotate(pq, Point(hp.transform.translation));
            d.rotation = sb::QuatMultiply(sb::QuatMultiply(pq, Quat(hp.transform.q)), kXToZ);
            d.radius0 = cc.radiusA;
            d.radius1 = cc.radiusB;
            d.length = cc.length;
            d.friction = 0.1f;
            d.bone = static_cast<i16>(hp.bone);
            d.mode = 2;
            a.capsules.push_back(d);
            if (!hasBone)
                continue;
            const auto b = static_cast<std::size_t>(hp.bone);
            if (a.boneMap.size() <= b)
                a.boneMap.resize(b + 1, -1);
            if (a.boneMap[b] < 0) {
                a.boneMap[b] = static_cast<i16>(a.bind.size());
                a.bind.push_back(out.bind[b]);
            }
        }
    }

    // ClothHost_ParamsFromDef (CLOTH_D4_NOTES.md §1.3); the wind bone stays
    // -1 and the reference dt 1/60, the two fields no def sets.
    sb::ClothParams& p = out.params;
    p.gravity = Point(def.gravity);
    p.localWind = Point(def.selfWind);
    p.windRotation = Vec(def.windRotation);
    p.windBone = -1;
    p.iterations = def.iterations;
    p.teleportFrame = def.actorTrackingFactor;
    p.teleportParent = def.boneTrackingFactor;
    p.stiffness3 = def.stretchingStiffness;
    p.stiffness2 = def.horizontalStiffness;
    p.stiffness0 = def.shearStiffness;
    p.mode = def.bendModel;
    p.stiffness1 = def.bendingStiffness;
    p.impulseScale = def.explosionFactor;
    p.unused88 = def.impulseFactor;
    p.impulseClamp = def.impulseCap;
    p.windGain = def.windFactor;
    p.aeroVelocity = def.dragFactor;
    p.lift = def.liftFactor;
    p.drag = def.dampingFactor;
    p.lutScale = def.skinOffset;
    p.lutExponent = def.skinExponent;
    p.attachStiffness = def.skinStiffness;
    p.tetherStiffness = def.attachmentStiffness;
    p.pullFrequencyA = def.blendHertzAdd;
    p.pullFrequencyB = def.blendHertz;
    p.pullDamping = def.blendDampingRatio;
    p.skinBlend = def.animBlendFraction;
    p.frictionScale = def.frictionScale;
    p.referenceDt = 1.0f / 60.0f;
    p.collide = def.useShapeCollision != 0;
    p.heightField = def.heightField != 0;
    p.unused156 = def.heightFieldCellsPerUnit;
    p.frozenFrame = def.isStatic != 0;
    p.capsuleMode = def.solverOverride;

    out.capsuleFriction = def.capsuleFriction;
    out.planeFriction = def.planeFriction;
    out.planePush = def.planePush;
    out.relaxSteps = def.relaxSteps;
    out.perParticleBlend = (def.flags & 8u) != 0;
    out.selfWind = Point(def.selfWind);
    out.amplitudeMin = def.selfWindAmplitude.a;
    out.amplitudeMax = def.selfWindAmplitude.a + def.selfWindAmplitude.b;
    out.frequencyMin = def.selfWindFrequency.a;
    out.frequencyMax = def.selfWindFrequency.a + def.selfWindFrequency.b;
    return out;
}

std::unique_ptr<IPoseStage> CreateD4ClothStage(std::vector<D4ClothPiece> pieces) {
    if (pieces.empty())
        return nullptr;
    return std::make_unique<D4ClothStage>(std::move(pieces));
}

} // namespace whiteout::flakes::renderer::profiles::diablo4
