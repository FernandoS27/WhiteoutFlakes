#include "renderer/effect_record/corn_record.h"

#include "renderer/corn_effects/corn_render_inputs.h"

#include <cornflakes/interface/asset/pkb_reader.hpp>
#include <cornflakes/interface/binding/effect_execution_plan.hpp>
#include <cornflakes/interface/binding/layer_program.hpp>
#include <cornflakes/interface/core/arena.hpp>
#include <cornflakes/interface/render/render_packet.hpp>
#include <cornflakes/interface/sim/effect_runtime.hpp>
#include <cornflakes/interface/sim/scene_query.hpp>

#include <cmath>
#include <cstring>
#include <memory>
#include <unordered_set>

namespace whiteout::flakes::effect_record {

namespace {

namespace cf = ::whiteout::cornflakes;

constexpr f32 kRenderUnitsPerSim = 100.0f;

void LookAt(cf::Mat4& v, const f32 eye[3]) {
    f32 f[3] = {-eye[0], -eye[1], -eye[2]};
    const f32 fl = std::sqrt(f[0] * f[0] + f[1] * f[1] + f[2] * f[2]);
    for (f32& x : f)
        x /= fl;
    const f32 up[3] = {0, 0, 1};
    f32 r[3] = {f[1] * up[2] - f[2] * up[1], f[2] * up[0] - f[0] * up[2], f[0] * up[1] - f[1] * up[0]};
    const f32 rl = std::sqrt(r[0] * r[0] + r[1] * r[1] + r[2] * r[2]);
    for (f32& x : r)
        x /= rl;
    const f32 u[3] = {r[1] * f[2] - r[2] * f[1], r[2] * f[0] - r[0] * f[2], r[0] * f[1] - r[1] * f[0]};
    const f32 nf[3] = {-f[0], -f[1], -f[2]};
    const f32* rows[3] = {r, u, nf};
    v.m = {};
    for (int i = 0; i < 3; ++i) {
        for (int c = 0; c < 3; ++c)
            v.m[c * 4 + i] = rows[i][c];
        v.m[12 + i] = -(rows[i][0] * eye[0] + rows[i][1] * eye[1] + rows[i][2] * eye[2]) * kRenderUnitsPerSim;
    }
    v.m[15] = 1.0f;
}

void Perspective(cf::Mat4& p) {
    constexpr f32 kFovY = 70.0f * 3.14159265f / 180.0f;
    constexpr f32 kAspect = 16.0f / 9.0f;
    constexpr f32 kNear = 10.0f;
    constexpr f32 kFar = 100000.0f;
    const f32 t = 1.0f / std::tan(kFovY * 0.5f);
    p.m = {};
    p.m[0] = t / kAspect;
    p.m[5] = t;
    p.m[10] = -(kFar + kNear) / (kFar - kNear);
    p.m[11] = -1.0f;
    p.m[14] = -2.0f * kFar * kNear / (kFar - kNear);
}

/// The recording's stream a render slot draws, or Count for one it does not keep.
Stream StreamOf(cf::RenderSlot slot) {
    switch (slot) {
    case cf::RenderSlot::Position: return Stream::Position;
    case cf::RenderSlot::Size: return Stream::Size;
    case cf::RenderSlot::Size2: return Stream::Size2;
    case cf::RenderSlot::Color: return Stream::Color;
    case cf::RenderSlot::Rotation: return Stream::Rotation;
    case cf::RenderSlot::TextureID: return Stream::TextureID;
    case cf::RenderSlot::Axis0: return Stream::Axis0;
    case cf::RenderSlot::Axis1: return Stream::Axis1;
    case cf::RenderSlot::Orientation: return Stream::Orientation;
    case cf::RenderSlot::TextureU: return Stream::TextureU;
    default: return Stream::Count;
    }
}

/// Per layer: each kept stream's external slot (the first renderer that binds
/// it wins), the Enabled slot, and the inverse life's.
struct LayerSlots {
    std::array<i32, kStreamCount> stream{};
    i32 enabled = -1;
    i32 invLife = -1;
};

i32 SlotOf(const cf::LayerProgram& lp, std::string_view name) {
    if (name.empty())
        return -1;
    const cf::ExternalBinding* b = cf::findBindingAcrossScopes(lp, name);
    return b != nullptr ? static_cast<i32>(cf::resolveExternalSlot(*b)) : -1;
}

} // namespace

std::array<std::array<f32, 4>, 3> EmitterPath::At(f32 t) const {
    const f32 a = yaw + yawRate * t;
    const f32 c = std::cos(a), s = std::sin(a);
    return {{{c, -s, 0.0f, start[0] + velocity[0] * t},
             {s, c, 0.0f, start[1] + velocity[1] * t},
             {0.0f, 0.0f, 1.0f, start[2] + velocity[2] * t}}};
}

std::vector<Attribute> GameAttributes() {
    // A weather area is 512 game units, 5.12 sim units, on a side.
    return {
        {"Game.LifespanMultiplier", {1, 0, 0, 0}},
        {"Game.EmissionRateMultiplier", {1, 0, 0, 0}},
        {"Game.SpeedMultiplier", {1, 0, 0, 0}},
        {"Game.ColorMultiplier", {1, 1, 1, 1}},
        {"Game.TeamColor", {1.0f, 0.0118f, 0.0118f, 1.0f}},
        {"Game.TargetPosition", {0, 0, 0, 0}},
        {"Game.Scale", {1, 0, 0, 0}},
        {"Weather.TileCenter", {0, 0, 0, 0}},
        {"Weather.Size", {5.12f, 5.12f, 0, 0}},
        {"Weather.EmissionRate", {1, 0, 0, 0}},
    };
}

std::optional<Recording> RecordCorn(std::span<const u8> pkb, const CornRecordOptions& options, std::string& error) {
    std::vector<std::byte> bytes(pkb.size());
    std::memcpy(bytes.data(), pkb.data(), pkb.size());
    cf::ExpandingArena assetArena{1U << 16};
    cf::ExpandingArena bindArena{1U << 16};
    cf::ExpandingArena frameArena{1U << 20};
    cf::PkbReader reader;
    cf::IssueBag issues;
    const cf::BakedSource src{"recorded.pkb", std::span<const std::byte>(bytes.data(), bytes.size())};
    std::optional<cf::EffectAssetModel> model = reader.read(src, assetArena, issues);
    if (!model || issues.hasFatal()) {
        error = "cornflakes cannot read the effect";
        return std::nullopt;
    }
    auto rt = std::make_unique<cf::EffectRuntime>(*model, cf::EffectId{1}, bindArena, frameArena, issues);
    if (!rt->isValid() || rt->plan() == nullptr) {
        error = "cornflakes cannot bind the effect";
        return std::nullopt;
    }
    // As the viewer sets it up: input maps and pools, then the SIMT model.
    renderer::corn_effects::ApplyRenderInputMaps(*rt, options.poolSize);
    std::optional<cf::PlaneSceneQuery> ground;
    if (options.ground) {
        ground.emplace(*options.ground);
        rt->setSceneQuery(&*ground);
    }
    rt->setNewbornFrameShare(options.newbornShare);
    rt->setEvolveOnDeath(options.evolveOnDeath);
    for (std::size_t i = 0; i < rt->layerCount(); ++i)
        rt->setLayerModel(i, cf::EffectRuntime::LayerModel::ModelB);

    const cf::EffectExecutionPlan& plan = *rt->plan();
    Recording rec;
    rec.seed = options.seed;
    rec.dt = options.dt;
    std::vector<LayerSlots> slots(plan.layers.size());
    for (std::size_t li = 0; li < plan.layers.size(); ++li) {
        const cf::LayerProgram& lp = plan.layers[li];
        LayerInfo info;
        info.name = std::string(lp.name);
        info.renderers = static_cast<u32>(lp.renderers.size());
        info.fields = static_cast<u32>(lp.renderFieldNames.size());
        for (const cf::LayerRenderer& r : lp.renderers)
            info.drawn = info.drawn || r.isRenderingEnabled;
        if (!lp.renderers.empty()) {
            info.diffuse = std::string(lp.renderers[0].diffuseTexturePath);
            info.blend = lp.renderers[0].blendMode;
            info.billboard = lp.renderers[0].billboardingMode;
        }
        rec.layers.push_back(std::move(info));
        LayerSlots& s = slots[li];
        s.stream.fill(-1);
        for (const cf::RenderInputMap& map : renderer::corn_effects::RendererInputMaps(lp)) {
            for (std::size_t k = 0; k < cf::kRenderSlotCount; ++k) {
                const auto slot = static_cast<cf::RenderSlot>(k);
                if (slot == cf::RenderSlot::Enabled) {
                    if (s.enabled < 0)
                        s.enabled = SlotOf(lp, map.names[k]);
                    continue;
                }
                const Stream st = StreamOf(slot);
                if (st != Stream::Count && s.stream[static_cast<std::size_t>(st)] < 0)
                    s.stream[static_cast<std::size_t>(st)] = SlotOf(lp, map.names[k]);
            }
        }
        s.invLife = SlotOf(lp, "self.invLife");
    }

    cf::EffectFrameInputs inputs;
    inputs.renderUnitsPerSimUnit = kRenderUnitsPerSim;
    inputs.baseRngSeed = options.seed;
    LookAt(inputs.view.view, kRecordEye);
    Perspective(inputs.view.proj);
    inputs.view.viewport = {0.0f, 0.0f, 1920.0f, 1080.0f};

    std::vector<Attribute> attributes = options.attributes;
    std::vector<std::unordered_set<u64>> previous(plan.layers.size());
    std::vector<u64> spawned(plan.layers.size(), 0);
    f32 age = 0.0f;
    for (u32 f = 0; f < options.frames; ++f) {
        const f32 t = static_cast<f32>(f) * options.dt;
        Frame frame;
        frame.time = static_cast<f32>(f + 1) * options.dt;
        frame.emitter = options.path.At(frame.time);
        for (int r = 0; r < 3; ++r)
            for (int c = 0; c < 4; ++c)
                inputs.emitterL2W.m[r][c] = frame.emitter[r][c];
        inputs.dt = options.dt;
        inputs.effectAge = age;
        const bool running = t < options.stopAt;
        inputs.effectIsRunning = running;
        rt->setSpawnerEnabled(true);
        if (options.schedule)
            options.schedule(t, attributes);
        for (const Attribute& a : attributes)
            rt->setAttribute("__a_" + a.first, a.second);
        frameArena.reset();
        cf::IssueBag tickIssues;
        rt->tick(inputs, tickIssues);
        for (const auto& is : tickIssues.view())
            if (rec.issues.size() < 16)
                rec.issues.emplace_back(is.message);
        if (running)
            age += options.dt;

        frame.layers.resize(plan.layers.size());
        for (std::size_t li = 0; li < plan.layers.size(); ++li) {
            LayerFrame& lf = frame.layers[li];
            const LayerSlots& s = slots[li];
            std::unordered_set<u64> ids;
            for (std::size_t p = 0; p < rt->poolSize(li); ++p) {
                const cf::ParticleInspection P = rt->inspectParticle(li, p);
                if (!P.valid || P.dead)
                    continue;
                rec.simLod = P.simLod;
                Particle q;
                q.id = P.selfId;
                q.parent = P.parentSelfId;
                q.lifeRatio = P.lifeRatio;
                const auto lanes = [&](i32 slot, Lanes& out) {
                    if (slot < 0 || static_cast<std::size_t>(slot) >= P.externals.size())
                        return false;
                    const cf::RegisterValue v = P.externals[static_cast<std::size_t>(slot)];
                    for (int c = 0; c < 4; ++c)
                        out[c] = v.lanes[c];
                    return true;
                };
                Lanes inv{};
                q.life = lanes(s.invLife, inv) && inv[0] > 0.0f ? 1.0f / inv[0] : std::numeric_limits<f32>::infinity();
                Lanes en{};
                if (lanes(s.enabled, en)) {
                    u32 bits = 0;
                    std::memcpy(&bits, &en[0], 4);
                    q.enabled = bits != 0;
                }
                for (std::size_t k = 0; k < kStreamCount; ++k)
                    if (lanes(s.stream[k], q.v[k]))
                        q.has |= 1u << k;
                // A renderer with EnableSize2D draws two extents and no size:
                // the first, its quad's width, is the size (an axial quad's
                // only one).
                if (q.Has(Stream::Size2) && !q.Has(Stream::Size)) {
                    q.v[static_cast<std::size_t>(Stream::Size)] = {q[Stream::Size2][0], 0.0f, 0.0f,
                                                                   0.0f};
                    q.has |= 1u << static_cast<u32>(Stream::Size);
                }
                ids.insert(q.id);
                lf.particles.push_back(q);
            }
            // From the runtime's count: a particle may be born and die in one frame.
            const u64 total = rt->spawnedTotal(li);
            lf.births = static_cast<u32>(total - spawned[li]);
            spawned[li] = total;
            for (const u64 id : previous[li])
                if (!ids.count(id))
                    lf.deaths.push_back(id);
            previous[li] = std::move(ids);
        }
        rec.frames.push_back(std::move(frame));
    }
    return rec;
}

} // namespace whiteout::flakes::effect_record
