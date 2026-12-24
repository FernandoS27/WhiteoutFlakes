#include "renderer/physics/cooked_cloth.h"

#include "renderer/physics/bone_frame.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>

namespace whiteout::flakes::renderer::physics {
namespace {

namespace sb = ::snowball;
using animation::IPoseStage;
using animation::PoseStageContext;
using model::FrameState;

constexpr f32 kFltEpsilon = 1.1920929e-07f;
constexpr f32 kTiny = 1.1754944e-35f;
constexpr f32 kTwoPi = 6.2831855f;
/// ClothHost_Tick's clamp on the frame's dt.
constexpr f32 kMinDt = 0.005f;
constexpr f32 kMaxDt = 1.0f / 30.0f;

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
    void Init(const ClothPiece& p, u32 seed) {
        x = seed;
        c = 0;
        phase = 0.0f;
        amplitude = 0.0f;
        frequency = 1.0f;
        amplitudeTarget = Unit(Draw()) * (p.amplitudeMax - p.amplitudeMin) + p.amplitudeMin;
        frequencyTarget = ((p.frequencyMax - p.frequencyMin) * static_cast<f32>(Draw())) * 2.3283064e-10f +
                          p.frequencyMin;
    }
    void Update(const ClothPiece& p, f32 dt) {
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

class CookedClothStage final : public IPoseStage {
public:
    explicit CookedClothStage(std::vector<ClothPiece> pieces) : pieces_(std::move(pieces)) {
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

    std::vector<ClothPiece> pieces_;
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

void CookedClothStage::ReadBones(std::size_t i, const FrameState& fs) {
    const ClothPiece& p = pieces_[i];
    std::vector<sb::ClothSqt>& out = bones_[i];
    out = p.bind;
    for (std::size_t b = 0; b < p.nodes.size() && b < out.size(); ++b) {
        const auto node = static_cast<std::size_t>(p.nodes[b]);
        if (p.nodes[b] >= 0 && node < fs.boneWorldMatrices.size())
            out[b] = ClothBone(fs.boneWorldMatrices[node]);
    }
}

void CookedClothStage::Create(std::size_t i, const FrameState& fs) {
    const ClothPiece& p = pieces_[i];
    // ClothHost_Create: the actor's scale (1 here) times bone 0's.
    f32 s = 1.0f;
    if (!p.nodes.empty() && p.nodes[0] >= 0 && static_cast<std::size_t>(p.nodes[0]) < fs.boneWorldMatrices.size())
        s *= ClothBone(fs.boneWorldMatrices[static_cast<std::size_t>(p.nodes[0])]).scale.x;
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
        std::fprintf(stderr, "[phys] cooked cloth %zu: particles=%d simulated=%d outputs=%d capsules=%zu\n", i,
                     cloths_[i].ParticleCount(), p.asset.count - p.asset.firstSimulated, outputs,
                     p.asset.capsules.size());
    }
    if (p.contact) {
        cloths_[i].SetCapsuleFriction(p.contact->capsuleFriction);
        cloths_[i].SetPlaneParams(p.contact->planeFriction, p.contact->planePush);
    }
    gusts_[i].Init(p, 0x9E3779B9u + static_cast<u32>(i));
    relax_[i] = p.relaxSteps;
}

void CookedClothStage::WriteBack(FrameState& fs, const PoseStageContext& ctx) {
    animated_.assign(fs.boneWorldMatrices.begin(), fs.boneWorldMatrices.end());
    written_.assign(fs.boneWorldMatrices.size(), 0);
    for (std::size_t i = 0; i < pieces_.size(); ++i) {
        if (live_[i] == 0u)
            continue;
        const ClothPiece& p = pieces_[i];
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
                BoneMatrix(QuatOfRows(rows), Vector3f{f[3].x, f[3].y, f[3].z});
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
        std::fprintf(stderr, "[phys] cooked cloth f%d moved-from-animation max=%.3f\n", debugFrame_, moved);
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

void CookedClothStage::Run(FrameState& fs, const PoseStageContext& ctx) {
    if (fs.boneWorldMatrices.empty())
        return;
    if (!created_) {
        scale_.assign(pieces_.size(), 1.0f);
        for (std::size_t i = 0; i < pieces_.size(); ++i)
            Create(i, fs);
        created_ = true;
    }
    // Real time, as every cloth here: a paused actor's cloth still settles. A
    // frame with no time steps nothing but still shows the last readback, which
    // a cloth has only once it settled: that one does not wait for time.
    const f32 frame = static_cast<f32>(ctx.frameDtMs) * 0.001f;
    const f32 dt = frame >= kMinDt ? (std::min)(frame, kMaxDt) : kMinDt;
    for (std::size_t i = 0; i < pieces_.size(); ++i) {
        if (live_[i] == 0u || (frame <= 0.0f && relax_[i] <= 0))
            continue;
        const ClothPiece& p = pieces_[i];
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
            in.drag = p.relaxDrag.value_or(p.params.drag);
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
    WriteBack(fs, ctx);
}

} // namespace

::snowball::ClothSqt ClothBone(const Matrix44f& m) {
    const BoneFrame f = DecomposeBone(m);
    sb::ClothSqt s;
    s.rotation = sb::Vec4{f.q.x, f.q.y, f.q.z, f.q.w};
    s.position = sb::Vec4{f.p.x, f.p.y, f.p.z, 0.0f};
    s.scale = sb::Vec4::Splat(f.scale);
    return s;
}

std::unique_ptr<IPoseStage> CreateCookedClothStage(std::vector<ClothPiece> pieces) {
    if (pieces.empty())
        return nullptr;
    return std::make_unique<CookedClothStage>(std::move(pieces));
}

} // namespace whiteout::flakes::renderer::physics
