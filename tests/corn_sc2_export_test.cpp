// The CORN → StarCraft II crossing end to end (WC3_CORN_TO_SC2_PLAN.md P0.7,
// gate G3): the walking skeleton. One effect -- a constant rate, a sphere
// shell, a constant velocity in the emitter's frame, a three-key size curve,
// additive -- on a one-bone `.mdx` crosses to `.m3` through the export's hook
// with a crossing written by hand (P0 builds no fit). Recorded in cornflakes
// as the game places the effect and in the StarCraft II runtime from the
// written `.m3`, on a flown and turning host, the two agree in world space;
// each mutation the plan names for P0.7 turns the gate red.

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include "corn_sim.h"

#include "export/corn_fit.h"
#include "export/corn_read.h"
#include "export/wc3_to_sc2_export.h"
#include "io/file_content_provider.h"

#include "io/m3/m3_model_adapter.h"
#include "io/wem/wem_export.h"
#include "renderer/effect_record/compare.h"
#include "renderer/effect_record/corn_record.h"
#include "renderer/effect_record/sc2_record.h"
#include "whiteout/flakes/content_ref.h"
#include "whiteout/flakes/pose_request.h"

#include <whiteout/models/cross/wc3_sc2_emitters.h>
#include <whiteout/models/m3/parser.h>
#include <whiteout/models/m3/writer.h>
#include <whiteout/models/mdx/parser.h>
#include <whiteout/models/mdx/types.h>
#include <whiteout/models/mdx/writer.h>
#include <whiteout/models/wem/anim/pose.h>
#include <whiteout/models/wem/converters.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <functional>
#include <map>
#include <numbers>
#include <random>
#include <span>
#include <tuple>
#include <unordered_map>
#include <unordered_set>

using namespace whiteout::flakes;
namespace er = whiteout::flakes::effect_record;
namespace cross = ::whiteout::models::cross;
namespace wem = ::whiteout::models::wem;
namespace mdx = ::whiteout::mdx;
namespace m3 = ::whiteout::m3;

namespace {

std::vector<u8> ReadAll(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    return std::vector<u8>((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

// The skeleton effect, in the layout CornSyrup's decompiler writes (the binary's
// field names, `evolve physics`): an authored layout with a random draw in its
// drawn layer binds its renderer one field short (CORN_SC2_BUGS_HANDOFF.md B9).
constexpr f32 kRate = 50.0f;
constexpr f32 kLife = 2.0f;
constexpr f32 kRadius = 0.5f;
// Velocity (1, 0, 0.5) in the emitter's frame.
constexpr f32 kSpeedX = 1.0f;
constexpr f32 kSpeedZ = 0.5f;

std::vector<corn_sim::BundleFile> SkeletonBundle() {
    const std::string dir = "skeleton.cfxb/";
    const std::string effect = "header {\n"
                               "    format = \"cfx/1\";\n"
                               "    cfx_version = 100;\n"
                               "    family = Warcraft3;\n"
                               "    LayerGraphCompileCache = &graph;\n"
                               "    AttributeFlatList = &attrs;\n"
                               "}\n"
                               "attributes {\n"
                               "}\n"
                               "graph {\n"
                               "    coordsys = (1, 5, 3, 1);\n"
                               "    spawn &L0;\n"
                               "    &L0 emits \"Signal\" -> &L1;\n"
                               "    &L1 emits \"__e_Child\" -> &L2;\n"
                               "    &L1 emits \"__e_OnDeath\";\n"
                               "    entry;\n"
                               "    entry \"Root\" fires &L0.\"Signal\";\n"
                               "}\n";
    const std::string functions = "import \"stdlib/physics.cfx\";\n"
                                  "import \"stdlib/life.cfx\";\n"
                                  "import \"stdlib/space.cfx\";\n"
                                  "import \"stdlib/color.cfx\";\n"
                                  "import \"stdlib/payload.cfx\";\n";
    const std::string samplers = "sampler sd0 : EventStream {\n"
                                 "    Times = [0];\n"
                                 "}\n"
                                 "sampler sd1 : Curve {\n"
                                 "    Interpolator = Linear;\n"
                                 "    keys 3 {\n"
                                 "        0 = 0.2\n"
                                 "        0.5 = 0.6\n"
                                 "        1 = 0.3\n"
                                 "    }\n"
                                 "}\n"
                                 "sampler sd3 : Shape {\n"
                                 "    ShapeType = Sphere;\n"
                                 "    Radius = 0.5;\n"
                                 "}\n";
    const std::string renderers = "renderer rend0 : Billboard {\n"
                                  "    Transparent = true;\n"
                                  "    Diffuse = true;\n"
                                  "    EnableRendering = true;\n"
                                  "    BillboardingMode = ScreenAligned;\n"
                                  "    Diffuse.DiffuseMap = \"Textures/skeleton.dds\";\n"
                                  "}\n";
    const std::string code =
        "layer L0 {\n"
        "    properties {\n"
        "        Events = [];\n"
        "        NeedsEvolveOnDeath;\n"
        "        sampler \"EventStream\" : EventStream = &sd0;\n"
        "    }\n"
        "    event Signal;\n"
        "    root;\n"
        "    init {\n"
        "        needs {\n"
        "            \"PrevAge\" : f32;\n"
        "            \"EventAccum\" : i32x2;\n"
        "        }\n"
        "        self.invLife = 0.0;\n"
        "        PrevAge = 0.0;\n"
        "        EventAccum = #i32x2(0, 0);\n"
        "    }\n"
        "    evolve {\n"
        "        needs {\n"
        "            \"PrevAge\" : f32;\n"
        "            \"EventAccum\" : i32x2;\n"
        "        }\n"
        "        let v1 : f32 = PrevAge;\n"
        "        let v2 : f32 = effect.age();\n"
        "        let v3 : i32x2 = EventAccum;\n"
        "        let v4 : i32x3 = EventStream.generate(v3, v1, v2, 0.0, scene.dt);\n"
        "        PrevAge = v2;\n"
        "        EventAccum = v4.xy;\n"
        "        let v5 : i32 = Signal.initPayload(0, v4);\n"
        "        Signal.kick(v5);\n"
        "        let v6 : f32 = self.lifeRatio;\n"
        "        let v7 : bool = effect.isRunning();\n"
        "        let v8 : f32 = EventStream.duration();\n"
        "        self.lifeRatio = select(v7 & v2 <= v8, v6, 1.0);\n"
        "    }\n"
        "}\n"
        "layer L1 {\n"
        "    properties {\n"
        "        Events = [];\n"
        "        NeedsEvolveOnDeath;\n"
        "        metaData;\n"
        "    }\n"
        "    event __e_Child;\n"
        "    event __e_OnDeath;\n"
        "    root;\n"
        "    init {\n"
        "        needs {\n"
        "            \"internal_285275af\" : i32x2;\n"
        "        }\n"
        "        self.invLife = 0.0;\n"
        "        internal_285275af = #i32x2(1065353048, 0);\n"
        "    }\n"
        "    evolve {\n"
        "        needs {\n"
        "            \"internal_285275af\" : i32x2;\n"
        "        }\n"
        "        let v1 : bool = effect.isRunning();\n"
        "        self.kill(lnot(v1));\n"
        "        let v2 : i32x2 = internal_285275af;\n"
        "        let v3 : i32x3 = generate(v2, scene.dt * 50.0, 1.0, 0.0, 1.0);\n"
        "        let v4 : i32 = __e_Child.initPayload(0, v3);\n"
        "        __e_Child.kick(v4);\n"
        "        internal_285275af = v3.xy;\n"
        "    }\n"
        "}\n"
        "layer L2 {\n"
        "    properties {\n"
        "        Renderers = [&rend0];\n"
        "        sampler \"__sampler_2\" : Curve = &sd1;\n"
        "        sampler \"__sampler_6\" : Shape = &sd3;\n"
        "    }\n"
        "    root auto;\n"
        "    init {\n"
        "        needs {\n"
        "            \"Rotation_504b580e\" : f32;\n"
        "            \"n28__Enabled\" : bool;\n"
        "            \"internal_411b4b74\" : f32x3;\n"
        "            \"internal_116a6adc\" : f32x3;\n"
        "            \"internal_7f000001\" : f32x3;\n"
        "        }\n"
        "        self.invLife = 0.5;\n"
        "        Rotation_504b580e = 0.0;\n"
        "        internal_411b4b74 = coord_space.local_to_world_direction(#f32x3(1.0, 0.0, 0.5));\n"
        "        internal_116a6adc = __sampler_6.samplePosition();\n"
        "        internal_7f000001 = coord_space.world_base_position();\n"
        "        n28__Enabled = true;\n"
        "    }\n"
        "    evolve physics {\n"
        "        needs {\n"
        "            \"n28__Position\" : f32x3;\n"
        "            \"n28__Size\" : f32;\n"
        "            \"n28__Color\" : f32x4;\n"
        "            \"internal_411b4b74\" : f32x3;\n"
        "            \"internal_116a6adc\" : f32x3;\n"
        "            \"internal_7f000001\" : f32x3;\n"
        "        }\n"
        "        let v2 : f32 = self.lifeRatio;\n"
        "        let v4 : f32 = __sampler_2.sample(v2);\n"
        "        let l0 : f32x3 = internal_116a6adc;\n"
        "        let l1 : f32x3 = internal_411b4b74;\n"
        "        physics.integrate(\n"
        "            position = l0,\n"
        "            velocity = l1,\n"
        "            acceleration = #f32x3(0.0, 0.0, 0.0),\n"
        "            wind = #f32x3(0.0, 0.0, 0.0),\n"
        "            mass = 1.0,\n"
        "            drag = 0.0\n"
        "        );\n"
        "        n28__Position = internal_7f000001 + l0;\n"
        "        n28__Size = v4;\n"
        "        n28__Color = #f32x4(1.0, 1.0, 1.0, 1.0);\n"
        "        internal_116a6adc = l0;\n"
        "        internal_411b4b74 = l1;\n"
        "    }\n"
        "    bind rend0 {\n"
        "        \"n28__Position\" -> Position;\n"
        "        \"n28__Size\" -> SizeScale;\n"
        "        \"n28__Enabled\" -> Enabled;\n"
        "        \"Rotation_504b580e\" -> Rotation;\n"
        "        \"n28__Color\" -> Color;\n"
        "    }\n"
        "}\n";
    return {
        {dir + "effect.cfx", effect},     {dir + "functions.cfx", functions},
        {dir + "samplers.cfx", samplers}, {dir + "renderers.cfx", renderers},
        {dir + "code.cfx", code},
    };
}

constexpr f32 kPivotZ =
    0.5f; ///< The CORN node's pivot, in StarCraft II units (50 in Warcraft III's).

/// A one-bone `.mdx` with the effect's `CORN` node under it and a long Stand.
mdx::Model SkeletonHost() {
    mdx::Model model;
    model.version = 1000;
    model.modelName = "skeleton";
    mdx::Sequence stand;
    stand.name = "Stand";
    stand.intervalStart = 0;
    stand.intervalEnd = 30000;
    model.sequences.push_back(stand);
    mdx::Bone root;
    root.node.name = "root";
    root.node.objectId = 0;
    root.node.parentId = mdx::Node::NO_PARENT;
    root.geosetId = 0xFFFFFFFF;
    root.geosetAnimationId = 0xFFFFFFFF;
    model.bones.push_back(root);
    mdx::CornEmitter corn;
    corn.node.name = "Skeleton";
    corn.node.objectId = 1;
    corn.node.parentId = 0;
    corn.path = "skeleton.pkfx";
    corn.emissionRate = 1.0f;
    corn.lifeSpan = 1.0f;
    corn.speed = 1.0f;
    model.cornEmitters.push_back(corn);
    model.pivotPoints = {Vector3f{0, 0, 0}, Vector3f{0, 0, kPivotZ * 100.0f}};
    return model;
}

/// What the hand-written crossing may get wrong, one at a time (the mutations).
struct Mutation {
    bool halfSize = false;
    bool localSpace = false;
};

/// The skeleton's crossing, as P1's fit is to produce it: one `PAR_`.
cross::Sc2ParticleSpec SkeletonRecord(const Mutation& m) {
    cross::Sc2ParticleSpec spec;
    m3::ParticleEmitter& p = spec.record;
    p = cross::Sc2RestParticle();
    p.emissionRate.initValue = kRate;
    // The source's root spawns its emitter, which first emits two frames in
    // (B4's 2 dt): the rate is held at 0 until then, stepped, in Stand.
    p.emissionRate.animId = 1;
    // A pool the rate never fills: a birth the cap refuses is lost, and a
    // frame's deaths free their slots after its births.
    p.maxParticles = static_cast<u32>(std::ceil(kRate * (kLife + 4.0f / 30.0f))) + 2;
    p.lifetime.initValue = kLife;
    p.lifetimeRandom.initValue = kLife;
    p.emitterShape = m3::EmitterShape::Sphere;
    p.outerRadius.initValue = kRadius;
    p.innerRadius.initValue = kRadius;
    // The launch in the record's axes, StarCraft II's basis: (1, 0, 0.5)
    // becomes (0, −1, 0.5), which the cone's (sin pitch, −sin yaw·cos pitch,
    // cos yaw·cos pitch) reaches at pitch 0, yaw atan2(1, 0.5), in degrees.
    p.velocityType = 0;
    p.initialPitch.initValue = 0.0f;
    p.initialYaw.initValue = std::atan2(kSpeedX, kSpeedZ) * 180.0f / std::numbers::pi_v<f32>;
    const f32 speed = std::sqrt(kSpeedX * kSpeedX + kSpeedZ * kSpeedZ);
    p.initialSpeed.initValue = speed;
    p.initialSpeedRandom.initValue = speed;
    // A full width: twice the PopcornFX half extent (D§6).
    const f32 k = m.halfSize ? 1.0f : 2.0f;
    p.sizeAnimation.initValue = Vector3f{0.2f * k, 0.6f * k, 0.3f * k};
    p.sizeMidTime = 0.5f;
    const m3::ColorBGRA white{255, 255, 255, 255};
    p.colorStart.initValue = white;
    p.colorMid.initValue = white;
    p.colorEnd.initValue = white;
    if (!m.localSpace)
        p.additionalFlags |= m3::ParticleAdditionalFlag::WorldSpace;
    wem::SubTrack delay;
    delay.interp = wem::Interpolation::Step;
    // A hold at the clip's end: StarCraft II loops a track by its own length.
    delay.times = {0.0f, 2.0f / 30.0f, 30.0f};
    for (const f32 v : {0.0f, kRate, kRate}) {
        const auto* bytes = reinterpret_cast<const u8*>(&v);
        delay.values.insert(delay.values.end(), bytes, bytes + sizeof v);
    }
    spec.keys.push_back({{0u, delay}});
    // The source's carry starts full and StarCraft II's empty: the rate's
    // first birth is squirted as it keys on (M1), and held at 0 to the end.
    p.squirtAmount.animId = 2;
    wem::SubTrack first;
    first.interp = wem::Interpolation::Step;
    first.times = {2.0f / 30.0f, 30.0f};
    for (const u32 v : {1u, 0u}) {
        const auto* bytes = reinterpret_cast<const u8*>(&v);
        first.values.insert(first.values.end(), bytes, bytes + sizeof v);
    }
    spec.keys.push_back({{0u, first}});
    spec.look.texture = "Textures/skeleton.dds";
    spec.look.blend = m3::BlendMode::AlphaAdd;
    return spec;
}

/// The host exported to `.m3` bytes, its `CORN` node crossed by @p crossing
/// (none: the hook is left unset, as the option at Drop leaves it).
std::vector<u8> ExportM3(
    std::optional<std::function<std::vector<cross::Sc2CornCrossing>(const wem::Document&)>>
        crossing) {
    const mdx::Model host = SkeletonHost();
    wem::MdxConverter converter;
    auto imported = converter.fromMdx(host);
    REQUIRE(imported.ok());
    wem::Document document = std::move(*imported.value);
    wem::Diagnostics prepared;
    cross::PrepareWc3Effects(document, prepared, true);
    io::M3ExportOptions options;
    options.profile = wem::ProfileId::Sc2;
    options.effectNodeBones = true;
    options.warcraftEmitters = cross::Wc3EmitterOptions{};
    if (crossing)
        options.crossCorn = [fn = *crossing](const wem::Document& staged, wem::Diagnostics&) {
            return fn(staged);
        };
    io::M3ExportResult result = io::ConvertWemToM3(document, options);
    INFO(result.error);
    REQUIRE(result.ok());
    return m3::Writer().write(*result.model);
}

std::function<std::vector<cross::Sc2CornCrossing>(const wem::Document&)> Crossing(
    const Mutation& m) {
    return [m](const wem::Document& staged) {
        std::vector<cross::Sc2CornCrossing> out;
        for (u32 n = 0; n < staged.models[0].nodes.size(); ++n)
            if (staged.models[0].nodes.nodes[n].kind == wem::NodeKind::Wc3CornEmitter) {
                cross::Sc2CornCrossing c;
                c.node = n;
                c.particles.push_back(SkeletonRecord(m));
                out.push_back(std::move(c));
            }
        return out;
    };
}

/// The host's path: flown along +x and turning about z.
constexpr f32 kFly = 3.0f;
constexpr f32 kTurn = 0.6f;
constexpr u32 kFrames = 300;

/// The source as the game plays it: the effect at the host's pose times the
/// node's pivot, with the quarter turn about z in front (D§6). @p turn off is
/// the "drop the +90° turn" mutation, put on this side.
std::optional<er::Recording> RecordSource(const std::vector<u8>& pkb, u32 seed, bool turn = true) {
    er::CornRecordOptions o;
    o.seed = seed;
    o.frames = kFrames;
    o.path.start = {0.0f, 0.0f, kPivotZ};
    o.path.velocity = {kFly, 0.0f, 0.0f};
    o.path.yaw = turn ? std::numbers::pi_v<f32> / 2.0f : 0.0f;
    o.path.yawRate = kTurn;
    std::string error;
    auto r = er::RecordCorn(pkb, o, error);
    INFO(error);
    return r;
}

std::optional<er::Recording> RecordExport(const std::vector<u8>& m3bytes, u32 seed) {
    er::Sc2RecordOptions o;
    o.seed = seed;
    o.frames = kFrames;
    o.path.velocity = {kFly, 0.0f, 0.0f};
    o.path.yawRate = kTurn;
    std::string error;
    auto r = er::RecordSc2(m3bytes, o, error);
    INFO(error);
    return r;
}

std::size_t DrawnLayer(const er::Recording& r) {
    for (std::size_t l = 0; l < r.layers.size(); ++l)
        if (r.layers[l].drawn && r.Births(l) > 0)
            return l;
    return 0;
}

/// Each particle's world velocity, from its first and last positions over the
/// age between them: a last sighting holds the particle where it died, inside
/// its frame, so the frames' times would overcount.
std::vector<std::array<f64, 3>> Velocities(const er::Recording& r, std::size_t layer) {
    std::unordered_map<u64, std::pair<const er::Particle*, f64>> first, last;
    for (const er::Frame& f : r.frames)
        for (const er::Particle& p : f.layers[layer].particles) {
            const f64 age = static_cast<f64>(p.lifeRatio) * p.life;
            first.try_emplace(p.id, &p, age);
            last[p.id] = {&p, age};
        }
    std::vector<std::array<f64, 3>> out;
    for (const auto& [id, a] : first) {
        const auto& b = last[id];
        const f64 dt = b.second - a.second;
        if (dt < 0.5)
            continue;
        std::array<f64, 3> v{};
        for (int k = 0; k < 3; ++k)
            v[k] = ((*b.first)[er::Stream::Position][k] - (*a.first)[er::Stream::Position][k]) / dt;
        out.push_back(v);
    }
    return out;
}

/// G3 on one pair: the verdicts the plan's Rules give, and a line saying why.
struct G3 {
    bool births = false, life = false, size = false, vx = false, vy = false, vz = false;
    std::string why;
    std::string detail;
    bool Pass() const {
        return births && life && size && vx && vy && vz;
    }
};

G3 Judge(const er::Recording& source, const er::Recording& candidate) {
    G3 g;
    const std::size_t a = DrawnLayer(source);
    const std::size_t b = DrawnLayer(candidate);
    const f64 n = static_cast<f64>(std::min(source.Births(a), candidate.Births(b)));
    const f64 critical = er::RuleBCritical(n);
    const er::BirthGap births =
        er::CompareBirths(source.BirthsPerFrame(a), candidate.BirthsPerFrame(b));
    g.births = births.max <= 1.0 + 1e-9;
    // At the resolution the runtimes keep a lifetime to: two constant ones
    // differ in their last bits, and KS reads every bit.
    const auto quantised = [](std::vector<f64> v) {
        for (f64& x : v)
            x = std::round(x * 1e4) / 1e4;
        return v;
    };
    const f64 life =
        er::KsDistance(quantised(er::Lifetimes(source, a)), quantised(er::Lifetimes(candidate, b)));
    g.life = life <= critical;
    // Size against life, Rule A within 10% of the peak.
    const auto curve = [](const er::Recording& r, std::size_t l) {
        std::vector<f64> lr, size, w;
        for (const er::Particle* p : er::AllSeen(r, l)) {
            lr.push_back(p->lifeRatio);
            size.push_back((*p)[er::Stream::Size][0]);
            w.push_back(1.0);
        }
        return er::BinByLife(lr, size, w, 20);
    };
    const f64 sizeErr = er::RuleAError(curve(source, a), curve(candidate, b));
    g.size = sizeErr <= 0.1;
    const auto va = Velocities(source, a);
    const auto vb = Velocities(candidate, b);
    // A component both sides hold constant is a curve, not a distribution:
    // Rule A, its error within 10% of the speed. Otherwise Rule B.
    const f64 speed = std::sqrt(kSpeedX * kSpeedX + kSpeedZ * kSpeedZ);
    f64 dv[3];
    bool ok[3];
    for (int k = 0; k < 3; ++k) {
        std::vector<f64> xa, xb;
        for (const auto& v : va)
            xa.push_back(v[k]);
        for (const auto& v : vb)
            xb.push_back(v[k]);
        const auto stats = [](const std::vector<f64>& x) {
            f64 m = 0.0, v = 0.0;
            for (const f64 e : x)
                m += e;
            m /= static_cast<f64>(std::max<std::size_t>(1, x.size()));
            for (const f64 e : x)
                v += (e - m) * (e - m);
            return std::pair<f64, f64>{
                m, std::sqrt(v / static_cast<f64>(std::max<std::size_t>(1, x.size())))};
        };
        const auto [ma, sa] = stats(xa);
        const auto [mb, sb] = stats(xb);
        if (sa < 0.01 * speed && sb < 0.01 * speed && !xa.empty() && !xb.empty()) {
            dv[k] = std::abs(ma - mb) / speed;
            ok[k] = dv[k] <= 0.1;
        } else {
            dv[k] = er::KsDistance(xa, xb);
            ok[k] = dv[k] <= critical;
        }
    }
    g.vx = ok[0];
    g.vy = ok[1];
    g.vz = ok[2];
    const auto mean = [](const std::vector<std::array<f64, 3>>& v, int k) {
        f64 m = 0.0;
        for (const auto& x : v)
            m += x[k];
        return v.empty() ? 0.0 : m / static_cast<f64>(v.size());
    };
    const auto lifeRange = [](const std::vector<f64>& l) {
        f64 lo = 1e9, hi = -1e9;
        for (const f64 x : l) {
            lo = std::min(lo, x);
            hi = std::max(hi, x);
        }
        return std::to_string(lo) + ".." + std::to_string(hi);
    };
    std::string firstBirths;
    for (std::size_t f = 0; f < 8; ++f)
        firstBirths += std::to_string(source.BirthsPerFrame(a)[f]) + "/" +
                       std::to_string(candidate.BirthsPerFrame(b)[f]) + " ";
    g.detail = "v mean source (" + std::to_string(mean(va, 0)) + " " + std::to_string(mean(va, 1)) +
               " " + std::to_string(mean(va, 2)) + ") candidate (" + std::to_string(mean(vb, 0)) +
               " " + std::to_string(mean(vb, 1)) + " " + std::to_string(mean(vb, 2)) + "); life " +
               lifeRange(er::Lifetimes(source, a)) + " vs " +
               lifeRange(er::Lifetimes(candidate, b)) + "; births per frame " + firstBirths +
               "; totals " + std::to_string(source.Births(a)) + "/" +
               std::to_string(candidate.Births(b));
    char buf[400];
    std::snprintf(buf, sizeof buf,
                  "births gap %.2f; KS life %.3f, v (%.3f %.3f %.3f) vs critical %.3f (n %.0f); "
                  "size Rule A %.3f",
                  births.max, life, dv[0], dv[1], dv[2], critical, n, sizeErr);
    g.why = buf;
    return g;
}

} // namespace

TEST_CASE("corn_sc2: the walking skeleton crosses through every gate", "[cornsc2][g3]") {
    const corn_sim::Built built = corn_sim::BuildBundle(SkeletonBundle(), "skeleton.cfxb");
    INFO(built.log);
    REQUIRE(built.ok);
    const std::vector<u8> pkb = ReadAll(built.pkb);

    const std::vector<u8> m3bytes = ExportM3(Crossing(Mutation{}));
    const std::optional<er::Recording> source = RecordSource(pkb, 1);
    const std::optional<er::Recording> again = RecordSource(pkb, 2);
    const std::optional<er::Recording> exported = RecordExport(m3bytes, 1);
    REQUIRE(source);
    REQUIRE(again);
    REQUIRE(exported);
    REQUIRE(source->Births(DrawnLayer(*source)) > 400);
    {
        const m3::Model written = m3::Parser().parse(std::span<const u8>(m3bytes));
        std::string what = "written: " + std::to_string(written.particleEmitters.size()) +
                           " PAR_, " + std::to_string(written.bones.size()) + " bones, " +
                           std::to_string(written.sequences.size()) + " sequences";
        for (const auto& p : written.particleEmitters)
            what += "; rate " + std::to_string(p.emissionRate.initValue) + " life " +
                    std::to_string(p.lifetime.initValue) + " bone " + std::to_string(p.boneIndex);
        std::string births = "exported births per layer:";
        for (std::size_t l = 0; l < exported->layers.size(); ++l)
            births += " " + std::to_string(exported->Births(l));
        {
            const auto adapter =
                io::M3ModelAdapter::Load(ContentRef::FromPath("skeleton.m3"), m3bytes);
            REQUIRE(adapter);
            ClipRef clip;
            clip.sequence = 0;
            clip.timeMs = 500;
            clip.elapsedMs = 500;
            PoseRequest pose = PoseRequest::OneClip(clip);
            pose.globalTimeMs = 500;
            const auto fs = adapter->Evaluate(pose);
            for (const i32 t : {0, 33, 66, 100, 500, 5000}) {
                ClipRef c2 = clip;
                c2.timeMs = t;
                c2.elapsedMs = t;
                PoseRequest p2 = PoseRequest::OneClip(c2);
                p2.globalTimeMs = t;
                const auto f2 = adapter->Evaluate(p2);
                what += "; rate@" + std::to_string(t) + "=" +
                        std::to_string(f2.particleStates[0].sc2.emissionRate);
            }
            const m3::Model parsed = m3::Parser().parse(std::span<const u8>(m3bytes));
            what += "; animId " + std::to_string(parsed.particleEmitters[0].emissionRate.animId) +
                    " flags " + std::to_string(parsed.particleEmitters[0].emissionRate.interpType) +
                    " flags " + std::to_string(parsed.particleEmitters[0].emissionRate.flags) +
                    " seq " + parsed.sequences[0].name;
            what += "; configs " + std::to_string(adapter->GetSc2ParticleConfigs().size()) +
                    ", states " + std::to_string(fs.particleStates.size()) + ", players " +
                    std::to_string(fs.sc2AnimPlayers.size());
            for (const auto& ps : fs.particleStates)
                what += "; id " + std::to_string(ps.emitterId) + " vis " +
                        std::to_string(ps.visibility) + " rate " + std::to_string(ps.emissionRate) +
                        " enabled " + std::to_string(ps.enabled) + " sc2rate " +
                        std::to_string(ps.sc2.emissionRate) + " life " +
                        std::to_string(ps.sc2.lifetime) + " model " +
                        std::to_string(ps.modelParticle);
        }
        INFO(what << "; " << births);
        CHECK(exported->Births(DrawnLayer(*exported)) > 400);
    }

    SECTION("the noise floor: two seeds of the source pass") {
        const G3 floor = Judge(*source, *again);
        INFO(floor.why);
        CHECK(floor.Pass());
    }

    SECTION("G3: the written .m3 plays like the source, in world space, flown and turning") {
        const G3 g = Judge(*source, *exported);
        INFO(g.why);
        INFO(g.detail);
        CHECK(g.births);
        CHECK(g.life);
        CHECK(g.size);
        CHECK(g.vx);
        CHECK(g.vy);
        CHECK(g.vz);
    }

    SECTION("mutations turn G3 red") {
        {
            const std::optional<er::Recording> unturned = RecordSource(pkb, 1, false);
            REQUIRE(unturned);
            const G3 g = Judge(*unturned, *exported);
            INFO("no quarter turn: " << g.why);
            CHECK_FALSE(g.Pass());
        }
        {
            const auto m = RecordExport(ExportM3(Crossing(Mutation{.halfSize = true})), 1);
            REQUIRE(m);
            const G3 g = Judge(*source, *m);
            INFO("half size: " << g.why);
            CHECK_FALSE(g.size);
        }
        {
            const auto m = RecordExport(ExportM3(Crossing(Mutation{.localSpace = true})), 1);
            REQUIRE(m);
            const G3 g = Judge(*source, *m);
            INFO("local for world: " << g.why);
            CHECK_FALSE(g.Pass());
        }
    }

    SECTION("a hook that crosses nothing writes the same bytes as no hook") {
        const std::vector<u8> none = ExportM3(std::nullopt);
        const std::vector<u8> empty =
            ExportM3([](const wem::Document&) { return std::vector<cross::Sc2CornCrossing>{}; });
        CHECK(none == empty);
    }
}

// ---------------------------------------------------------------------------
// The probe models of plan §10, for the user to look at in the games (G6),
// written to WDX_TEST_CORN_PROBES_DIR with a README that says what to look
// for. Each StarCraft II probe is a host built here and crossed by hand, as
// the skeleton is; the Warcraft III half of U7 is an effect built with
// CornSyrup in the decompiler's layout (B9) on a host written here.
// ---------------------------------------------------------------------------

namespace {

using CrossingFn = std::function<std::vector<cross::Sc2CornCrossing>(const wem::Document&)>;

/// @p host as `.m3`, its CORN nodes crossed by @p crossing.
std::vector<u8> ExportHost(const mdx::Model& host, const CrossingFn& crossing) {
    wem::MdxConverter converter;
    auto imported = converter.fromMdx(host);
    REQUIRE(imported.ok());
    wem::Document document = std::move(*imported.value);
    wem::Diagnostics prepared;
    cross::PrepareWc3Effects(document, prepared, true);
    io::M3ExportOptions options;
    options.profile = wem::ProfileId::Sc2;
    options.effectNodeBones = true;
    options.warcraftEmitters = cross::Wc3EmitterOptions{};
    options.crossCorn = [crossing](const wem::Document& staged, wem::Diagnostics&) {
        return crossing(staged);
    };
    io::M3ExportResult result = io::ConvertWemToM3(document, options);
    INFO(result.error);
    REQUIRE(result.ok());
    return m3::Writer().write(*result.model);
}

/// Each CORN node crossed to the particle its name selects.
CrossingFn ByName(std::unordered_map<std::string, cross::Sc2ParticleSpec> specs) {
    return [specs = std::move(specs)](const wem::Document& staged) {
        std::vector<cross::Sc2CornCrossing> out;
        const auto& nodes = staged.models[0].nodes.nodes;
        for (u32 n = 0; n < nodes.size(); ++n)
            if (nodes[n].kind == wem::NodeKind::Wc3CornEmitter)
                if (const auto it = specs.find(nodes[n].name); it != specs.end()) {
                    cross::Sc2CornCrossing c;
                    c.node = n;
                    c.particles.push_back(it->second);
                    out.push_back(std::move(c));
                }
        return out;
    };
}

/// The probes' texture: 16 × 16 opaque white, uncompressed, so a particle's
/// colour on screen is its colour alone.
constexpr const char* kProbeTextureSc2 = "Assets\\Textures\\probe_white.dds";
constexpr const char* kProbeTextureWc3 = "probe_white.dds";

std::vector<u8> WhiteDds() {
    std::vector<u32> h(32, 0);
    h[0] = 124;                            // size
    h[1] = 0x1 | 0x2 | 0x4 | 0x8 | 0x1000; // caps, height, width, pitch, pixel format
    h[2] = 16;                             // height
    h[3] = 16;                             // width
    h[4] = 16 * 4;                         // pitch
    h[18] = 32;                            // pixel format: size
    h[19] = 0x1 | 0x40;                    // alpha pixels, RGB
    h[21] = 32;                            // bits
    h[22] = 0x00FF0000u;                   // R
    h[23] = 0x0000FF00u;                   // G
    h[24] = 0x000000FFu;                   // B
    h[25] = 0xFF000000u;                   // A
    h[26] = 0x1000;                        // caps: texture
    std::vector<u8> out = {'D', 'D', 'S', ' '};
    const auto* bytes = reinterpret_cast<const u8*>(h.data());
    out.insert(out.end(), bytes, bytes + 124);
    out.insert(out.end(), 16 * 16 * 4, 0xFF);
    return out;
}

/// A probe's particle: a point, a constant rate, a lifetime, a full width, a
/// velocity straight up, one colour, in world space.
cross::Sc2ParticleSpec ProbeParticle(f32 rate, f32 life, f32 width, f32 up, m3::ColorBGRA colour,
                                     m3::BlendMode blend, u32 maxParticles = 0) {
    cross::Sc2ParticleSpec spec;
    m3::ParticleEmitter& p = spec.record;
    p = cross::Sc2RestParticle();
    p.emissionRate.initValue = rate;
    p.maxParticles = maxParticles ? maxParticles : static_cast<u32>(std::ceil(rate * life)) + 2;
    p.lifetime.initValue = life;
    p.lifetimeRandom.initValue = life;
    p.emitterShape = m3::EmitterShape::Point;
    p.velocityType = 0;
    p.initialPitch.initValue = 0.0f;
    p.initialYaw.initValue = 0.0f;
    p.initialSpeed.initValue = up;
    p.initialSpeedRandom.initValue = up;
    p.sizeAnimation.initValue = Vector3f{width, width, width};
    p.colorStart.initValue = colour;
    p.colorMid.initValue = colour;
    p.colorEnd.initValue = colour;
    p.additionalFlags |= m3::ParticleAdditionalFlag::WorldSpace;
    spec.look.texture = kProbeTextureSc2;
    spec.look.blend = blend;
    return spec;
}

/// A constant over a clip of @p seconds, as a stepped sub-track.
wem::SubTrack Held(f32 value, f32 seconds) {
    wem::SubTrack t;
    t.interp = wem::Interpolation::Step;
    t.times = {0.0f, seconds};
    for (const f32 v : {value, value}) {
        const auto* bytes = reinterpret_cast<const u8*>(&v);
        t.values.insert(t.values.end(), bytes, bytes + sizeof v);
    }
    return t;
}

mdx::Sequence Clip(const char* name, u32 start, u32 end, bool loops) {
    mdx::Sequence s;
    s.name = name;
    s.intervalStart = start;
    s.intervalEnd = end;
    if (!loops)
        s.flags = mdx::Sequence::Flag::NonLooping;
    return s;
}

mdx::Bone ProbeBone(const char* name, u32 id) {
    mdx::Bone b;
    b.node.name = name;
    b.node.objectId = id;
    b.node.parentId = mdx::Node::NO_PARENT;
    b.geosetId = 0xFFFFFFFF;
    b.geosetAnimationId = 0xFFFFFFFF;
    return b;
}

mdx::CornEmitter ProbeCorn(const char* name, u32 id, u32 parent, const char* path) {
    mdx::CornEmitter c;
    c.node.name = name;
    c.node.objectId = id;
    c.node.parentId = parent;
    c.path = path;
    c.emissionRate = 1.0f;
    c.lifeSpan = 1.0f;
    c.speed = 1.0f;
    return c;
}

/// One turn about z over a global loop of @p ms.
mdx::Track<Quaternion> Spin(u32 ms, u32 globalSequence) {
    mdx::Track<Quaternion> t;
    t.isUsed = true;
    t.interpolationType = mdx::InterpolationType::Linear;
    t.globalSequenceId = globalSequence;
    for (u32 k = 0; k <= 4; ++k) {
        const f32 half = static_cast<f32>(k) * std::numbers::pi_v<f32> / 4.0f;
        Quaternion q;
        q.x = 0.0f;
        q.y = 0.0f;
        q.z = std::sin(half);
        q.w = std::cos(half);
        t.timestamps.push_back(ms * k / 4);
        t.keys_data.push_back(q);
    }
    t.keyCount = t.timestamps.size();
    return t;
}

/// U7's colours: name, colour (BGRA as StarCraft II stores it), blend.
struct Swatch {
    const char* name;
    u8 r, g, b;
    bool additive;
};
constexpr Swatch kSwatches[] = {
    {"White", 255, 255, 255, false}, {"Grey", 128, 128, 128, false},
    {"Red", 255, 0, 0, false},       {"Green", 0, 255, 0, false},
    {"Blue", 0, 0, 255, false},      {"WhiteAdd", 255, 255, 255, true},
};

/// U7's Warcraft III effect: one particle per swatch, alive for ever, laid out
/// along the host's x every 1.5 units, 1 unit above it, 1 unit across.
std::vector<corn_sim::BundleFile> CalibrationBundle() {
    const std::string dir = "probe_u7.cfxb/";
    // The entry fires the root's `Signal`, which goes nowhere: the root's own
    // stream kicks one particle into each swatch's layer.
    std::string graph =
        "graph {\n    coordsys = (1, 5, 3, 1);\n    spawn &L0;\n    &L0 emits \"Signal\";\n";
    std::string events, kicks, layers, renderers;
    for (std::size_t i = 0; i < std::size(kSwatches); ++i) {
        const Swatch& s = kSwatches[i];
        const std::string n = std::to_string(i);
        graph += "    &L0 emits \"S" + n + "\" -> &D" + n + ";\n";
        events += "    event S" + n + ";\n";
        // Each emission its own payload table, as the baker numbers them.
        kicks += "        let k" + n + " : i32 = S" + n + ".initPayload(" + n +
                 ", v4);\n        S" + n + ".kick(k" + n + ");\n";
        char colour[96];
        std::snprintf(colour, sizeof colour, "#f32x4(%.6f, %.6f, %.6f, 1.0)", s.r / 255.0,
                      s.g / 255.0, s.b / 255.0);
        // A drawn position's third component is up on the host.
        char position[64];
        std::snprintf(position, sizeof position, "#f32x3(%.3f, 0.0, 1.0)",
                      1.5 * static_cast<f64>(i));
        layers += "layer D" + n +
                  " {\n"
                  "    properties {\n"
                  "        Renderers = [&rend" +
                  n +
                  "];\n"
                  "    }\n"
                  "    root auto;\n"
                  "    init {\n"
                  "        needs {\n"
                  "            \"n28__Enabled\" : bool;\n"
                  "            \"n28__Color\" : f32x4;\n"
                  "        }\n"
                  "        self.invLife = 0.0;\n"
                  "        n28__Enabled = true;\n"
                  "        n28__Color = " +
                  colour +
                  ";\n"
                  "    }\n"
                  "    evolve physics {\n"
                  "        needs {\n"
                  "            \"n28__Position\" : f32x3;\n"
                  "            \"n28__Size\" : f32;\n"
                  "        }\n"
                  "        n28__Position = " +
                  position +
                  ";\n"
                  "        n28__Size = 0.5;\n"
                  "    }\n"
                  "    bind rend" +
                  n +
                  " {\n"
                  "        \"n28__Position\" -> Position;\n"
                  "        \"n28__Size\" -> SizeScale;\n"
                  "        \"n28__Enabled\" -> Enabled;\n"
                  "        \"n28__Color\" -> Color;\n"
                  "    }\n"
                  "}\n";
        renderers += "renderer rend" + n +
                     " : Billboard {\n"
                     "    Transparent = true;\n"
                     "    Diffuse = true;\n"
                     "    EnableRendering = true;\n"
                     "    BillboardingMode = ScreenAligned;\n" +
                     std::string(s.additive ? "" : "    Transparent.Type = AlphaBlend;\n") +
                     "    Diffuse.DiffuseMap = \"" + kProbeTextureWc3 +
                     "\";\n"
                     "}\n";
    }
    graph += "    entry;\n    entry \"Root\" fires &L0.\"Signal\";\n}\n";
    const std::string effect = "header {\n"
                               "    format = \"cfx/1\";\n"
                               "    cfx_version = 100;\n"
                               "    family = Warcraft3;\n"
                               "    LayerGraphCompileCache = &graph;\n"
                               "    AttributeFlatList = &attrs;\n"
                               "}\n"
                               "attributes {\n"
                               "}\n" +
                               graph;
    const std::string code =
        "layer L0 {\n"
        "    properties {\n"
        "        Events = [];\n"
        "        sampler \"EventStream\" : EventStream = &sd0;\n"
        "    }\n"
        "    event Signal;\n" +
        events +
        "    root;\n"
        "    init {\n"
        "        needs {\n"
        "            \"PrevAge\" : f32;\n"
        "            \"EventAccum\" : i32x2;\n"
        "        }\n"
        "        self.invLife = 0.0;\n"
        "        PrevAge = 0.0;\n"
        "        EventAccum = #i32x2(0, 0);\n"
        "    }\n"
        "    evolve {\n"
        "        needs {\n"
        "            \"PrevAge\" : f32;\n"
        "            \"EventAccum\" : i32x2;\n"
        "        }\n"
        "        let v1 : f32 = PrevAge;\n"
        "        let v2 : f32 = effect.age();\n"
        "        let v3 : i32x2 = EventAccum;\n"
        "        let v4 : i32x3 = EventStream.generate(v3, v1, v2, 0.0, scene.dt);\n"
        "        PrevAge = v2;\n"
        "        EventAccum = v4.xy;\n" +
        kicks + "    }\n}\n" + layers;
    return {
        {dir + "effect.cfx", effect},
        {dir + "functions.cfx", "import \"stdlib/physics.cfx\";\nimport \"stdlib/life.cfx\";\n"},
        {dir + "samplers.cfx", "sampler sd0 : EventStream {\n    Times = [0];\n}\n"},
        {dir + "renderers.cfx", renderers},
        {dir + "code.cfx", code},
    };
}

/// U2's Warcraft III effect: one particle every 2 s from the start, each
/// living 10 s and rising 0.2 a second. The gate fixture's layout, ungated.
std::vector<corn_sim::BundleFile> FirstParticleBundle() {
    const std::string dir = "probe_u2.cfxb/";
    const std::string effect = "header {\n"
                               "    format = \"cfx/1\";\n"
                               "    cfx_version = 100;\n"
                               "    family = Warcraft3;\n"
                               "    LayerGraphCompileCache = &graph;\n"
                               "    AttributeFlatList = &attrs;\n"
                               "}\n"
                               "attributes {\n"
                               "}\n"
                               "graph {\n"
                               "    coordsys = (1, 5, 3, 1);\n"
                               "    spawn &L0;\n"
                               "    &L0 emits \"Signal\" -> &L1;\n"
                               "    &L1 emits \"__e_Child\" -> &L2;\n"
                               "    &L1 emits \"__e_OnDeath\";\n"
                               "    entry;\n"
                               "    entry \"Root\" fires &L0.\"Signal\";\n"
                               "}\n";
    const std::string code =
        "layer L0 {\n"
        "    properties {\n"
        "        Events = [];\n"
        "        NeedsEvolveOnDeath;\n"
        "        sampler \"EventStream\" : EventStream = &sd0;\n"
        "    }\n"
        "    event Signal;\n"
        "    root;\n"
        "    init {\n"
        "        needs {\n"
        "            \"PrevAge\" : f32;\n"
        "            \"EventAccum\" : i32x2;\n"
        "        }\n"
        "        self.invLife = 0.0;\n"
        "        PrevAge = 0.0;\n"
        "        EventAccum = #i32x2(0, 0);\n"
        "    }\n"
        "    evolve {\n"
        "        needs {\n"
        "            \"PrevAge\" : f32;\n"
        "            \"EventAccum\" : i32x2;\n"
        "        }\n"
        "        let v1 : f32 = PrevAge;\n"
        "        let v2 : f32 = effect.age();\n"
        "        let v3 : i32x2 = EventAccum;\n"
        "        let v4 : i32x3 = EventStream.generate(v3, v1, v2, 0.0, scene.dt);\n"
        "        PrevAge = v2;\n"
        "        EventAccum = v4.xy;\n"
        "        let v5 : i32 = Signal.initPayload(0, v4);\n"
        "        Signal.kick(v5);\n"
        "        let v6 : f32 = self.lifeRatio;\n"
        "        let v7 : bool = effect.isRunning();\n"
        "        let v8 : f32 = EventStream.duration();\n"
        "        self.lifeRatio = select(v7 & v2 <= v8, v6, 1.0);\n"
        "    }\n"
        "}\n"
        "layer L1 {\n"
        "    properties {\n"
        "        Events = [];\n"
        "        NeedsEvolveOnDeath;\n"
        "    }\n"
        "    event __e_Child;\n"
        "    event __e_OnDeath;\n"
        "    root;\n"
        "    init {\n"
        "        needs {\n"
        "            \"internal_285275af\" : i32x2;\n"
        "        }\n"
        "        self.invLife = 0.0;\n"
        "        internal_285275af = #i32x2(1065353048, 0);\n"
        "    }\n"
        "    evolve {\n"
        "        needs {\n"
        "            \"internal_285275af\" : i32x2;\n"
        "        }\n"
        "        let v1 : bool = effect.isRunning();\n"
        "        self.kill(lnot(v1));\n"
        "        let v2 : i32x2 = internal_285275af;\n"
        "        let v3 : i32x3 = generate(v2, scene.dt * 0.5, 1.0, 0.0, 1.0);\n"
        "        let v4 : i32 = __e_Child.initPayload(0, v3);\n"
        "        __e_Child.kick(v4);\n"
        "        internal_285275af = v3.xy;\n"
        "    }\n"
        "}\n"
        "layer L2 {\n"
        "    properties {\n"
        "        Renderers = [&rend0];\n"
        "    }\n"
        "    root auto;\n"
        "    init {\n"
        "        needs {\n"
        "            \"n28__Enabled\" : bool;\n"
        "            \"n28__Position\" : f32x3;\n"
        "        }\n"
        "        self.invLife = 0.1;\n"
        "        n28__Enabled = true;\n"
        "        n28__Position = #f32x3(0.0, 0.0, 0.5);\n"
        "    }\n"
        "    evolve physics {\n"
        "        needs {\n"
        "            \"n28__Position\" : f32x3;\n"
        "            \"n28__Size\" : f32;\n"
        "        }\n"
        "        n28__Position = n28__Position + #f32x3(0.0, 0.0, 0.2) * scene.dt;\n"
        "        n28__Size = 0.25;\n"
        "    }\n"
        "    bind rend0 {\n"
        "        \"n28__Position\" -> Position;\n"
        "        \"n28__Size\" -> SizeScale;\n"
        "        \"n28__Enabled\" -> Enabled;\n"
        "    }\n"
        "}\n";
    return {
        {dir + "effect.cfx", effect},
        {dir + "functions.cfx", "import \"stdlib/physics.cfx\";\nimport \"stdlib/life.cfx\";\n"},
        {dir + "samplers.cfx", "sampler sd0 : EventStream {\n    Times = [0];\n}\n"},
        {dir + "renderers.cfx",
         std::string("renderer rend0 : Billboard {\n    Transparent = true;\n    Diffuse = true;\n"
                     "    EnableRendering = true;\n    BillboardingMode = ScreenAligned;\n"
                     "    Diffuse.DiffuseMap = \"") +
             kProbeTextureWc3 + "\";\n}\n"},
        {dir + "code.cfx", code},
    };
}

void WriteFile(const std::filesystem::path& path, std::span<const u8> bytes) {
    std::ofstream out(path, std::ios::binary);
    out.write(reinterpret_cast<const char*>(bytes.data()),
              static_cast<std::streamsize>(bytes.size()));
    REQUIRE(out.good());
}

} // namespace

TEST_CASE("corn_sc2: the probe models of plan section 10", "[.corn-probes]") {
    const char* dirEnv = std::getenv("WDX_TEST_CORN_PROBES_DIR");
    if (dirEnv == nullptr)
        SKIP("WDX_TEST_CORN_PROBES_DIR names where the probes go");
    const std::filesystem::path dir = dirEnv;
    std::filesystem::create_directories(dir);
    WriteFile(dir / "probe_white.dds", WhiteDds());
    const m3::ColorBGRA white{255, 255, 255, 255};

    // U4: the stop content. 20 a second in Stand, none in Death, each living
    // 6 s and rising 0.3 a second; Death lasts 1 s.
    {
        mdx::Model host;
        host.version = 1000;
        host.modelName = "probe_u4_stop";
        host.sequences = {Clip("Stand", 0, 3000, true), Clip("Death", 3000, 4000, false)};
        host.bones.push_back(ProbeBone("root", 0));
        host.cornEmitters.push_back(ProbeCorn("Stop", 1, 0, "probe.pkfx"));
        host.pivotPoints = {Vector3f{0, 0, 0}, Vector3f{0, 0, 50}};
        cross::Sc2ParticleSpec p =
            ProbeParticle(20.0f, 6.0f, 0.3f, 0.3f, white, m3::BlendMode::AlphaAdd);
        p.record.emissionRate.animId = 1;
        p.keys.push_back({{0u, Held(20.0f, 3.0f)}, {1u, Held(0.0f, 1.0f)}});
        WriteFile(dir / "probe_u4_stop.m3", ExportHost(host, ByName({{"Stop", p}})));
    }
    // U5: two global loops, 1 s and 1.7 s, each turning a bone that carries an
    // emitter 1 unit out: red traces the 1 s ring, blue the 1.7 s one.
    {
        mdx::Model host;
        host.version = 1000;
        host.modelName = "probe_u5_loops";
        host.sequences = {Clip("Stand", 0, 10000, true)};
        host.globalSequences = {1000, 1700};
        mdx::Bone a = ProbeBone("LoopA", 0), b = ProbeBone("LoopB", 1);
        a.node.rotationTracks = Spin(1000, 0);
        b.node.rotationTracks = Spin(1700, 1);
        host.bones = {a, b};
        host.cornEmitters = {ProbeCorn("RingA", 2, 0, "probe.pkfx"),
                             ProbeCorn("RingB", 3, 1, "probe.pkfx")};
        host.pivotPoints = {Vector3f{0, 0, 0}, Vector3f{300, 0, 0}, Vector3f{100, 0, 50},
                            Vector3f{400, 0, 50}};
        WriteFile(
            dir / "probe_u5_loops.m3",
            ExportHost(host,
                       ByName({{"RingA", ProbeParticle(60.0f, 0.6f, 0.15f, 0.0f, {0, 0, 255, 255},
                                                       m3::BlendMode::AlphaAdd)},
                               {"RingB", ProbeParticle(60.0f, 0.6f, 0.15f, 0.0f, {255, 0, 0, 255},
                                                       m3::BlendMode::AlphaAdd)}})));
    }
    // U6: the actor scale. 4 a second, 1 unit across, rising 1 a second for 2 s.
    {
        mdx::Model host;
        host.version = 1000;
        host.modelName = "probe_u6_scale";
        host.sequences = {Clip("Stand", 0, 10000, true)};
        host.bones.push_back(ProbeBone("root", 0));
        host.cornEmitters.push_back(ProbeCorn("Scale", 1, 0, "probe.pkfx"));
        host.pivotPoints = {Vector3f{0, 0, 0}, Vector3f{0, 0, 0}};
        WriteFile(dir / "probe_u6_scale.m3",
                  ExportHost(host, ByName({{"Scale", ProbeParticle(4.0f, 2.0f, 1.0f, 1.0f, white,
                                                                   m3::BlendMode::AlphaBlend)}})));
    }
    // U2: the first particle's time (B4), in Warcraft III: a slow emitter.
    {
        const corn_sim::Built built = corn_sim::BuildBundle(FirstParticleBundle(), "probe_u2.cfxb");
        INFO(built.log);
        REQUIRE(built.ok);
        WriteFile(dir / "probe_u2_first.pkb", ReadAll(built.pkb));
        mdx::Model wc3;
        wc3.version = 1000;
        wc3.modelName = "probe_u2_first";
        wc3.sequences = {Clip("Stand", 0, 10000, true)};
        wc3.bones.push_back(ProbeBone("root", 0));
        wc3.cornEmitters.push_back(ProbeCorn("First", 1, 0, "probe_u2_first.pkb"));
        wc3.pivotPoints = {Vector3f{0, 0, 0}, Vector3f{0, 0, 0}};
        WriteFile(dir / "probe_u2_first.mdx", mdx::Writer().write(wc3));
        // In cornflakes the first particle comes within the first frames
        // (trap 8's carry), then one every 2 s.
        std::string loadError;
        std::unique_ptr<corn_sim::Effect> effect = corn_sim::Effect::Load(built.pkb, loadError);
        INFO(loadError);
        REQUIRE(effect);
        std::size_t drawnLayer = effect->LayerCount();
        for (std::size_t l = 0; l < effect->LayerCount(); ++l)
            if (!effect->Renderers(l).empty())
                drawnLayer = l;
        REQUIRE(drawnLayer < effect->LayerCount());
        u32 first = 0;
        for (u32 f = 1; f <= 90 && first == 0; ++f) {
            effect->Tick(1.0f / 30.0f);
            if (effect->Spawned(drawnLayer) > 0)
                first = f;
        }
        INFO("first particle in frame " << first);
        CHECK((first >= 1 && first <= 3));
    }
    // U7: the calibration scene, in both games. One particle per swatch, still,
    // 1 unit across, every 1.5 units along x, 1 unit up.
    {
        mdx::Model host;
        host.version = 1000;
        host.modelName = "probe_u7_calibration";
        host.sequences = {Clip("Stand", 0, 10000, true)};
        host.bones.push_back(ProbeBone("root", 0));
        host.pivotPoints = {Vector3f{0, 0, 0}};
        std::unordered_map<std::string, cross::Sc2ParticleSpec> specs;
        for (std::size_t i = 0; i < std::size(kSwatches); ++i) {
            const Swatch& s = kSwatches[i];
            host.cornEmitters.push_back(
                ProbeCorn(s.name, static_cast<u32>(1 + i), 0, "probe.pkfx"));
            host.pivotPoints.push_back(Vector3f{150.0f * static_cast<f32>(i), 0, 100});
            // One particle, for ever: the first birth fills a pool of one.
            specs[s.name] =
                ProbeParticle(10.0f, 100000.0f, 1.0f, 0.0f, {s.b, s.g, s.r, 255},
                              s.additive ? m3::BlendMode::AlphaAdd : m3::BlendMode::AlphaBlend, 1);
        }
        const std::vector<u8> m3bytes = ExportHost(host, ByName(std::move(specs)));
        WriteFile(dir / "probe_u7_calibration.m3", m3bytes);
        // In our StarCraft II runtime: one particle per swatch.
        er::Sc2RecordOptions o;
        o.frames = 60;
        std::string error;
        const std::optional<er::Recording> r = er::RecordSc2(m3bytes, o, error);
        INFO(error);
        REQUIRE(r);
        REQUIRE(r->layers.size() == std::size(kSwatches));
        for (std::size_t l = 0; l < r->layers.size(); ++l)
            CHECK(r->frames.back().layers[l].particles.size() == 1u);

        // The Warcraft III half: the effect and a host whose one CORN node
        // plays it.
        const corn_sim::Built built = corn_sim::BuildBundle(CalibrationBundle(), "probe_u7.cfxb");
        INFO(built.log);
        REQUIRE(built.ok);
        const std::vector<u8> pkb = ReadAll(built.pkb);
        WriteFile(dir / "probe_u7_calibration.pkb", pkb);
        mdx::Model wc3;
        wc3.version = 1000;
        wc3.modelName = "probe_u7_calibration";
        wc3.sequences = {Clip("Stand", 0, 10000, true)};
        wc3.bones.push_back(ProbeBone("root", 0));
        wc3.cornEmitters.push_back(ProbeCorn("Calibration", 1, 0, "probe_u7_calibration.pkb"));
        wc3.pivotPoints = {Vector3f{0, 0, 0}, Vector3f{0, 0, 0}};
        WriteFile(dir / "probe_u7_calibration.mdx", mdx::Writer().write(wc3));
        // In cornflakes: every swatch's particle, in its colour.
        std::string loadError;
        std::unique_ptr<corn_sim::Effect> effect = corn_sim::Effect::Load(built.pkb, loadError);
        INFO(loadError);
        REQUIRE(effect);
        effect->Run(30, 1.0f / 30.0f);
        std::size_t drawn = 0;
        for (std::size_t l = 0; l < effect->LayerCount(); ++l) {
            const auto rs = effect->Renderers(l);
            if (rs.empty())
                continue;
            ++drawn;
            CHECK(effect->Alive(l) == 1u);
        }
        CHECK(drawn == std::size(kSwatches));
    }

    std::ofstream readme(dir / "README.txt");
    readme
        << "Probe models for WC3_CORN_TO_SC2_PLAN.md section 10 (written by corn_sc2_export_test "
           "\"[.corn-probes]\").\n"
           "Every StarCraft II probe draws with Assets\\Textures\\probe_white.dds: import "
           "probe_white.dds at that "
           "path. The Warcraft III probe draws with probe_white.dds at the map's root.\n\n"
           "U1 (Warcraft III, no probe file): do arrow impact sparks show? Have Archers (Night "
           "Elf) shoot a target and "
           "watch the point of impact: arrowmissile.pkb's layers L5 and L7 burst small sparks "
           "there when the arrow "
           "dies. Our viewer draws none today (it holds that fix back until you say they show).\n\n"
           "U2 probe_u2_first.mdx playing probe_u2_first.pkb (Warcraft III; import both and "
           "probe_white.dds at "
           "the map's root): one small white square every 2 s from the moment the model appears, "
           "each rising 0.2 "
           "a second for 10 s. Question: does the first square appear the moment the model "
           "appears, or 2 s "
           "later? (Our runtime draws it in the first frames.)\n\n"
           "U4 probe_u4_stop.m3: Stand (3 s, loops) emits 20 white particles a second, each living "
           "6 s and "
           "rising 0.3 a second; Death (1 s, plays once) emits none. Play Stand, then Death. "
           "Question: when Death "
           "ends, do the particles already in the air live on to the end of their 6 s, or vanish "
           "with the "
           "model?\n\n"
           "U5 probe_u5_loops.m3: two global loops on one model, 1 s and 1.7 s, each turning a "
           "bone that carries "
           "an emitter 1 unit out. Red should trace a ring every 1 s and blue every 1.7 s, both "
           "for as long as "
           "the model stands. Question: do both rings turn, each at its own period, together?\n\n"
           "U6 probe_u6_scale.m3: 4 white squares a second, 1 unit across, rising 1 unit a second "
           "for 2 s. Place "
           "two actors, scale 1 and scale 2, side by side. Question: at scale 2, are the squares 2 "
           "units across, "
           "and do they rise 4 units (speed scaled too) or 2?\n\n"
           "U7 the calibration scene, in both games, one still square per swatch, 1 unit across, "
           "every 1.5 "
           "units along x, 1 unit up: white, grey 128, red, green, blue (alpha blended) and white "
           "additive.\n"
           "  StarCraft II: probe_u7_calibration.m3.\n"
           "  Warcraft III: probe_u7_calibration.mdx, playing probe_u7_calibration.pkb (import "
           "both, and "
           "probe_white.dds, at the map's root).\n"
           "Shoot each game straight down on the squares, in daylight and over a plain ground, and "
           "send the "
           "screenshots: the colours on screen measure the transfer between the two.\n";
}

// ---------------------------------------------------------------------------
// P1's first carrier (plan §6, "one carrier first"): smokesmudge crossed by
// the fit (corn_fit), not by hand, and held to G3 on a flown, turning host.
// ---------------------------------------------------------------------------

namespace {

std::vector<u8> FromStorage(const std::string& leaf, std::string& skip,
                            Wc3ArtTier tier = Wc3ArtTier::Definitive) {
    static io::FileContentProvider provider;
    static std::vector<std::string> pkbs;
    static std::string why;
    static bool opened = false;
    if (!opened) {
        opened = true;
        provider.SetGame(ProductId::Wc3);
        const std::string root = provider.GamePath(ProductId::Wc3);
        if (root.empty())
            why = "no Warcraft III install";
        else {
            provider.SetInstallPath(root);
            if (!provider.HasCasc())
                why = "no Warcraft III storage";
            else {
                provider.SetArtTier(Wc3ArtTier::Definitive);
                for (const std::string& f : provider.ListFiles("", true))
                    if (f.size() > 4 && f.compare(f.size() - 4, 4, ".pkb") == 0)
                        pkbs.push_back(f);
            }
        }
    }
    skip = why;
    for (const std::string& f : pkbs) {
        std::string l = f;
        for (char& c : l)
            c = static_cast<char>(std::tolower(static_cast<unsigned char>(c == '\\' ? '/' : c)));
        if (l.size() >= leaf.size() && l.compare(l.size() - leaf.size(), leaf.size(), leaf) == 0) {
            provider.SetArtTier(tier);
            std::vector<u8> bytes = provider.ReadFile(f).value_or(std::vector<u8>{});
            provider.SetArtTier(Wc3ArtTier::Definitive);
            return bytes;
        }
    }
    return {};
}

/// G3 for a carrier's one drawn layer: Rule A on the curves over life, Rule B
/// on the draws, each metric beside the noise floor (the source under another
/// seed).
struct CarrierG3 {
    std::map<std::string, f64> error;
    std::map<std::string, f64> limit;
};

/// The sRGB curve, carried on above 1 (an HDR colour).
f64 EncodeSrgb(f64 c) {
    c = std::max(c, 0.0);
    return c <= 0.0031308 ? c * 12.92 : 1.055 * std::pow(c, 1.0 / 2.4) - 0.055;
}

/// A stream's lane against life, binned, as Rule A reads it. @p srgb encodes
/// the source's linear colour as it shows. With @p byAlpha, each particle
/// weighs its alpha (D§20.1: a value no one sees is no error).
er::LifeCurve LaneOverLife(const er::Recording& r, std::size_t layer, er::Stream s, u32 lane,
                           bool srgb, bool byAlpha = false) {
    std::vector<f64> lr, v, w;
    for (const er::Particle* p : er::AllSeen(r, layer)) {
        lr.push_back(p->lifeRatio);
        const f64 x = (*p)[s][lane];
        v.push_back(srgb ? EncodeSrgb(x) : x);
        w.push_back(byAlpha ? std::max(0.0, f64((*p)[er::Stream::Color][3])) : 1.0);
    }
    return er::BinByLife(lr, v, w, 20);
}

/// Each particle's height above the emitter against life: the rise. The
/// StarCraft II recorder's emitter is the model, @p pivot below the node.
er::LifeCurve RiseOverLife(const er::Recording& r, std::size_t layer, f64 pivot) {
    std::vector<f64> lr, v, w;
    for (const er::Frame& f : r.frames)
        for (const er::Particle& p : f.layers[layer].particles) {
            lr.push_back(p.lifeRatio);
            v.push_back(p[er::Stream::Position][2] - f.emitter[2][3] - pivot);
            w.push_back(1.0);
        }
    return er::BinByLife(lr, v, w, 20);
}

/// Rule A on a rise, over the larger of the source's travel and its quad's
/// size: an offset well inside the quad does not show, and a still layer's
/// rounding (under a hundredth of a Warcraft III unit) is no rise.
f64 RiseError(const er::LifeCurve& source, const er::LifeCurve& candidate, const er::LifeCurve& size) {
    constexpr f64 kRounding = 1e-4;
    return er::RuleAError(source, candidate, std::max({er::Peak(source), er::Peak(size), kRounding}));
}

CarrierG3 JudgeCarrier(const er::Recording& source, const er::Recording& candidate,
                       bool sc2Candidate) {
    CarrierG3 g;
    const std::size_t a = DrawnLayer(source);
    const std::size_t b = DrawnLayer(candidate);
    const f64 n = static_cast<f64>(std::min(source.Births(a), candidate.Births(b)));
    g.limit["births"] = 1.0;
    g.error["births"] =
        er::CompareBirths(source.BirthsPerFrame(a), candidate.BirthsPerFrame(b)).max;
    const auto quantised = [](std::vector<f64> v) {
        for (f64& x : v)
            x = std::round(x * 1e4) / 1e4;
        return v;
    };
    g.limit["lifetime KS"] = er::RuleBCritical(n);
    g.error["lifetime KS"] =
        er::KsDistance(quantised(er::Lifetimes(source, a)), quantised(er::Lifetimes(candidate, b)));
    const auto birthValues = [](const er::Recording& r, std::size_t l, er::Stream s) {
        std::vector<f64> out;
        for (const er::Particle& p : er::FirstSeen(r, l)) {
            // Radians, a turn's worth.
            constexpr f64 kTurn = 2.0 * std::numbers::pi;
            f64 x = std::fmod(p[s][0], kTurn);
            out.push_back(x < 0.0 ? x + kTurn : x);
        }
        return out;
    };
    g.limit["rotation KS"] = er::RuleBCritical(n);
    g.error["rotation KS"] = er::KsDistance(birthValues(source, a, er::Stream::Rotation),
                                            birthValues(candidate, b, er::Stream::Rotation));
    // Size and colour weighted by alpha (D§20.1).
    g.limit["size"] = 0.1;
    g.error["size"] = er::RuleAError(LaneOverLife(source, a, er::Stream::Size, 0, false, true),
                                     LaneOverLife(candidate, b, er::Stream::Size, 0, false, true));
    // Each colour lane over the brightest lane's peak: a lane near black
    // does not show (D§20.1).
    f64 rgbPeak = 0.0;
    for (u32 k = 0; k < 3; ++k)
        rgbPeak = std::max(rgbPeak, er::Peak(LaneOverLife(source, a, er::Stream::Color, k, true, true)));
    for (u32 k = 0; k < 3; ++k) {
        const std::string name = std::string("colour ") + "rgb"[k];
        g.limit[name] = 0.1;
        g.error[name] =
            er::RuleAError(LaneOverLife(source, a, er::Stream::Color, k, true, true),
                           LaneOverLife(candidate, b, er::Stream::Color, k, !sc2Candidate, true), rgbPeak);
    }
    g.limit["alpha"] = 0.1;
    g.error["alpha"] = er::RuleAError(LaneOverLife(source, a, er::Stream::Color, 3, false),
                                      LaneOverLife(candidate, b, er::Stream::Color, 3, false));
    g.limit["rise"] = 0.1;
    g.error["rise"] = RiseError(RiseOverLife(source, a, 0.0),
                                RiseOverLife(candidate, b, sc2Candidate ? kPivotZ : 0.0),
                                LaneOverLife(source, a, er::Stream::Size, 0, false));
    return g;
}

} // namespace

TEST_CASE("corn_sc2: smokesmudge, fitted, crosses through G3", "[cornsc2][g3][casc]") {
    std::string skip;
    const std::vector<u8> pkb =
        FromStorage("doodads/lordaeronsummer/props/smokesmudge/smokesmudge.pkb", skip);
    if (!skip.empty())
        SKIP(skip);
    REQUIRE_FALSE(pkb.empty());
    const corn_read::ReadResult read = corn_read::ReadEffect(pkb);
    INFO(read.error);
    REQUIRE(read.model);
    corn_fit::FitOptions options;
    options.clips = {{30.0f}};
    const corn_fit::EffectFit fit = corn_fit::FitEffect(*read.model, options);
    std::string ledger;
    for (const corn_fit::LedgerLine& l : fit.ledger)
        ledger += "\n  " + l.layer + ": " + l.what;
    INFO("ledger:" << ledger);
    REQUIRE(fit.layers.size() == 1);
    const auto& par = fit.layers[0].particles[0].record;
    INFO("rate " << par.emissionRate.initValue << ", life " << par.lifetime.initValue << ".."
                 << par.lifetimeRandom.initValue << ", size " << par.sizeAnimation.initValue.x
                 << " " << par.sizeAnimation.initValue.y << " " << par.sizeAnimation.initValue.z
                 << " at " << par.sizeMidTime << ", speed " << par.initialSpeed.initValue
                 << ", drag " << par.drag << ", gravity " << par.gravity);

    mdx::Model host = SkeletonHost();
    host.cornEmitters[0].path = "smokesmudge.pkb";
    const std::vector<u8> m3bytes = ExportHost(host, [&](const wem::Document& staged) {
        std::vector<cross::Sc2CornCrossing> out;
        for (u32 n = 0; n < staged.models[0].nodes.size(); ++n)
            if (staged.models[0].nodes.nodes[n].kind == wem::NodeKind::Wc3CornEmitter) {
                cross::Sc2CornCrossing c;
                c.node = n;
                for (const corn_fit::LayerFit& l : fit.layers)
                    c.particles.insert(c.particles.end(), l.particles.begin(), l.particles.end());
                out.push_back(std::move(c));
            }
        return out;
    });
    const std::optional<er::Recording> source = RecordSource(pkb, 1);
    const std::optional<er::Recording> again = RecordSource(pkb, 2);
    const std::optional<er::Recording> exported = RecordExport(m3bytes, 1);
    REQUIRE(source);
    REQUIRE(again);
    REQUIRE(exported);
    const CarrierG3 floor = JudgeCarrier(*source, *again, false);
    const CarrierG3 g = JudgeCarrier(*source, *exported, true);
    std::string table;
    for (const auto& [k, e] : g.error) {
        char row[160];
        std::snprintf(row, sizeof row, "\n  %-12s %.4f (floor %.4f) / %.4f", k.c_str(), e,
                      floor.error.at(k), g.limit.at(k));
        table += row;
    }
    INFO("G3 smokesmudge:" << table);
    std::string rise;
    const er::LifeCurve ra = RiseOverLife(*source, DrawnLayer(*source), 0.0);
    const er::LifeCurve rb = RiseOverLife(*exported, DrawnLayer(*exported), kPivotZ);
    for (std::size_t i = 0; i < ra.mean.size() && i < rb.mean.size(); i += 4)
        rise += " " + std::to_string(ra.mean[i]) + "/" + std::to_string(rb.mean[i]);
    INFO("rise over life, source/export:" << rise);
    for (const auto& [k, e] : g.error) {
        INFO(k);
        CHECK(floor.error.at(k) <= g.limit.at(k)); // measured, not under the floor
        CHECK(e <= g.limit.at(k));
    }
}

// ---------------------------------------------------------------------------
// P3.6: the human building's sparks bounce off the ground (0.82 of the speed
// into it back out, 0.82 along it kept, never killed by a hit). Their record
// collides with the terrain, and in both runtimes, on the recorders' ground at
// 0, no spark passes through it and some come back up from it.
// ---------------------------------------------------------------------------

TEST_CASE("corn_sc2: bouncing sparks cross as a terrain collision", "[cornsc2][casc]") {
    std::string skip;
    const std::vector<u8> pkb = FromStorage(
        "sharedfx/humanbuildingbirth_small/humanbuildingbirth_small.pkb", skip, Wc3ArtTier::Reforged);
    if (!skip.empty())
        SKIP(skip);
    REQUIRE_FALSE(pkb.empty());
    const corn_read::ReadResult read = corn_read::ReadEffect(pkb);
    REQUIRE(read.model);
    corn_fit::FitOptions options;
    options.clips = {{6.0f}};
    const corn_fit::EffectFit fit = corn_fit::FitEffect(*read.model, options);
    const corn_fit::LayerFit* sparks = nullptr;
    for (const corn_fit::LayerFit& l : fit.layers)
        if (l.layer == "FlareSimpleBW2")
            sparks = &l;
    REQUIRE(sparks);
    REQUIRE_FALSE(sparks->particles.empty());
    for (const cross::Sc2ParticleSpec& spec : sparks->particles) {
        const m3::ParticleEmitter& p = spec.record;
        CHECK((p.flags & m3::ParticleFlag::CollideTerrain) != m3::ParticleFlag::None);
        CHECK_THAT(p.bounce, Catch::Matchers::WithinAbs(0.82, 1e-4));
        CHECK_THAT(p.friction, Catch::Matchers::WithinAbs(0.82, 1e-4));
        CHECK(p.collisionDieBounce == 0u);
    }

    mdx::Model host = SkeletonHost();
    host.cornEmitters[0].path = "humanbuildingbirth_small.pkb";
    const std::vector<u8> m3bytes = ExportHost(host, [&](const wem::Document& staged) {
        std::vector<cross::Sc2CornCrossing> out;
        for (u32 n = 0; n < staged.models[0].nodes.size(); ++n)
            if (staged.models[0].nodes.nodes[n].kind == wem::NodeKind::Wc3CornEmitter) {
                cross::Sc2CornCrossing c;
                c.node = n;
                c.particles = sparks->particles;
                out.push_back(std::move(c));
            }
        return out;
    });
    const std::optional<er::Recording> source = RecordSource(pkb, 1);
    const std::optional<er::Recording> exported = RecordExport(m3bytes, 1);
    REQUIRE(source);
    REQUIRE(exported);
    // The recording's layers are the reader's, in order.
    REQUIRE(source->layers.size() == read.model->layers.size());
    std::size_t a = source->layers.size();
    for (std::size_t l = 0; l < read.model->layers.size(); ++l)
        if (read.model->layers[l].Drawn() && read.model->layers[l].name == "FlareSimpleBW2")
            a = l;
    REQUIRE(a < source->layers.size());
    // The lowest a spark comes, and how many come back up a tenth of a unit
    // after coming within a tenth of the ground.
    const auto bounces = [](const er::Recording& r, std::size_t layer, f32& lowest) {
        std::unordered_map<u64, f32> landed;
        std::unordered_set<u64> up;
        lowest = std::numeric_limits<f32>::infinity();
        for (const er::Frame& f : r.frames)
            for (const er::Particle& p : f.layers[layer].particles) {
                const f32 z = p[er::Stream::Position][2];
                lowest = std::min(lowest, z);
                if (z < 0.1f)
                    landed[p.id] = z;
                else if (landed.count(p.id) != 0 && z > 0.2f)
                    up.insert(p.id);
            }
        return up.size();
    };
    f32 lowSource = 0.0f, lowExport = 0.0f;
    const std::size_t upSource = bounces(*source, a, lowSource);
    const std::size_t upExport = bounces(*exported, DrawnLayer(*exported), lowExport);
    INFO("lowest " << lowSource << " / " << lowExport << ", back up " << upSource << " / "
                   << upExport);
    CHECK(lowSource > -0.01f);
    CHECK(lowExport > -0.01f);
    CHECK(lowExport < 0.1f);
    CHECK(upSource > 0u);
    CHECK(upExport > 0u);
}

// ---------------------------------------------------------------------------
// The persist rung (D§12.4): hero_glow, born once and never killed, crosses as
// records that keep their pool full, each particle living one period of its
// streams. G3 over time, since its phase is not carried: every record holds
// its pool on every frame after the first, its life is the period the source
// repeats with, and each stream's values over time match the source's under
// Rule A, quantile for quantile. The colour is the team's (P1.2).
// ---------------------------------------------------------------------------

namespace {

/// Layer @p l's stream @p s lane @p lane on every frame from @p from, each
/// particle seen, sorted; the source's colour encoded as it shows.
std::vector<f64> ValuesOverTime(const er::Recording& r, std::size_t l, er::Stream s, u32 lane,
                                u32 from, bool srgb) {
    std::vector<f64> v;
    for (std::size_t f = from; f < r.frames.size(); ++f)
        for (const er::Particle& p : r.frames[f].layers[l].particles)
            v.push_back(srgb ? EncodeSrgb(p[s][lane]) : p[s][lane]);
    std::sort(v.begin(), v.end());
    return v;
}

/// The largest gap between two sorted samples' quantiles, over @p peak.
f64 QuantileGap(const std::vector<f64>& a, const std::vector<f64>& b, f64 peak) {
    if (a.empty() || b.empty())
        return 1.0;
    f64 gap = 0.0;
    for (u32 q = 0; q <= 20; ++q) {
        const auto at = [q](const std::vector<f64>& v) {
            return v[std::min(v.size() - 1, static_cast<std::size_t>(q / 20.0 * (v.size() - 1)))];
        };
        gap = std::max(gap, std::abs(at(a) - at(b)));
    }
    return gap / std::max(peak, 1e-6);
}

/// The smallest lag in frames a layer's lane repeats at from @p from, within
/// 1% of its range; 0 when it does not change.
u32 RecordedPeriod(const er::Recording& r, std::size_t l, er::Stream s, u32 lane, u32 from) {
    std::vector<f64> v;
    for (std::size_t f = from; f < r.frames.size(); ++f)
        v.push_back(r.frames[f].layers[l].particles.empty()
                        ? 0.0
                        : r.frames[f].layers[l].particles[0][s][lane]);
    const auto [lo, hi] = std::minmax_element(v.begin(), v.end());
    const f64 range = *hi - *lo;
    if (range <= 1e-6)
        return 0;
    for (u32 lag = 2; 2 * lag <= v.size(); ++lag) {
        bool repeats = true;
        for (std::size_t k = 0; k + lag < v.size() && repeats; ++k)
            repeats = std::abs(v[k] - v[k + lag]) <= 0.01 * range;
        if (repeats)
            return lag;
    }
    return 0;
}

} // namespace

TEST_CASE("corn_sc2: hero_glow, born once and never killed, crosses as a kept pool",
          "[cornsc2][g3][casc]") {
    for (const auto& [tier, label] : {std::pair{Wc3ArtTier::Reforged, "hd"},
                                      std::pair{Wc3ArtTier::Definitive, "de"}}) {
        DYNAMIC_SECTION(label) {
            std::string skip;
            const std::vector<u8> pkb =
                FromStorage("sharedfx/hero_glow/hero_glow.pkb", skip, tier);
            if (!skip.empty())
                SKIP(skip);
            REQUIRE_FALSE(pkb.empty());
            const corn_read::ReadResult read = corn_read::ReadEffect(pkb);
            INFO(read.error);
            REQUIRE(read.model);
            corn_fit::FitOptions options;
            options.clips = {{30.0f}};
            const corn_fit::EffectFit fit = corn_fit::FitEffect(*read.model, options);
            std::string ledger;
            for (const corn_fit::LedgerLine& l : fit.ledger)
                ledger += "\n  " + l.layer + ": " + l.what;
            INFO("ledger:" << ledger);
            u32 drawn = 0;
            for (const corn_read::Layer& l : read.model->layers)
                drawn += l.Drawn() ? 1 : 0;
            REQUIRE(fit.layers.size() == drawn);

            mdx::Model host = SkeletonHost();
            host.cornEmitters[0].path = "hero_glow.pkb";
            std::vector<cross::Sc2ParticleSpec> records;
            std::vector<std::string> recordLayer;
            for (const corn_fit::LayerFit& l : fit.layers)
                for (const cross::Sc2ParticleSpec& p : l.particles) {
                    records.push_back(p);
                    recordLayer.push_back(l.layer);
                    INFO(l.layer);
                    CHECK(p.record.maxParticles == 1);
                    CHECK(p.record.squirtAmount.animId == 0);
                    CHECK(p.record.emissionRate.initValue >= 60.0f);
                    CHECK(p.look.teamGlow);
                }
            const std::vector<u8> m3bytes = ExportHost(host, [&](const wem::Document& staged) {
                std::vector<cross::Sc2CornCrossing> out;
                for (u32 n = 0; n < staged.models[0].nodes.size(); ++n)
                    if (staged.models[0].nodes.nodes[n].kind == wem::NodeKind::Wc3CornEmitter) {
                        cross::Sc2CornCrossing c;
                        c.node = n;
                        c.particles = records;
                        out.push_back(std::move(c));
                    }
                return out;
            });
            const std::optional<er::Recording> source = RecordSource(pkb, 1);
            const std::optional<er::Recording> exported = RecordExport(m3bytes, 1);
            REQUIRE(source);
            REQUIRE(exported);
            REQUIRE(exported->layers.size() == records.size());
            // Past the source's intro and two periods of its slowest stream.
            constexpr u32 kFrom = 120;
            // The recording's drawn layers in the effect's order, as the fit's.
            std::vector<std::size_t> drawnLayers;
            for (std::size_t l = 0; l < source->layers.size(); ++l)
                if (source->layers[l].drawn)
                    drawnLayers.push_back(l);
            REQUIRE(drawnLayers.size() == fit.layers.size());
            for (std::size_t r = 0; r < records.size(); ++r) {
                std::size_t a = 0;
                for (std::size_t l = 0; l < fit.layers.size(); ++l)
                    if (fit.layers[l].layer == recordLayer[r])
                        a = drawnLayers[l];
                INFO("record " << r << " of layer " << recordLayer[r]);
                // The pool held on every frame after the first: no gap where a
                // particle is replaced.
                u32 short_ = 0;
                for (std::size_t f = 2; f < exported->frames.size(); ++f)
                    short_ += exported->frames[f].layers[r].particles.size() == 1 ? 0 : 1;
                CHECK(short_ == 0);
                // The life is the period the source repeats with, within a frame.
                const u32 period = RecordedPeriod(*source, a, er::Stream::Size, 0, kFrom);
                const f32 life = records[r].record.lifetime.initValue;
                INFO("source period " << period << " frames, record life " << life << " s");
                if (period > 0 && life < 1000.0f) {
                    const u32 colour = RecordedPeriod(*source, a, er::Stream::Color, 3, kFrom);
                    const f64 want = static_cast<f64>(life) * 30.0;
                    CHECK((std::abs(period - want) <= 1.0 || std::abs(colour - want) <= 1.0));
                }
                // Each stream's values over time, quantile for quantile.
                const auto judge = [&](const char* name, er::Stream s, u32 lane, bool srgb) {
                    const std::vector<f64> va = ValuesOverTime(*source, a, s, lane, kFrom, srgb);
                    const std::vector<f64> vb = ValuesOverTime(*exported, r, s, lane, kFrom, false);
                    f64 peak = 1e-6;
                    for (const f64 x : va)
                        peak = std::max(peak, std::abs(x));
                    const f64 gap = QuantileGap(va, vb, peak);
                    INFO(name << ": source " << va.front() << ".." << va.back() << ", export "
                              << (vb.empty() ? 0.0 : vb.front()) << ".."
                              << (vb.empty() ? 0.0 : vb.back()) << ", gap " << gap);
                    CHECK(gap <= 0.1);
                };
                // The second billboard of a layer draws the source's second size.
                const bool second = r > 0 && recordLayer[r - 1] == recordLayer[r];
                judge("size", second ? er::Stream::Size2 : er::Stream::Size, 0, false);
                judge("red", er::Stream::Color, 0, true);
                // An additive layer's alpha shows encoded, as its colour does.
                judge("alpha", er::Stream::Color, 3,
                      records[r].look.blend == m3::BlendMode::AlphaAdd);
            }
            // Mutation: a tenth of the refill, which leaves the pool short
            // after each death.
            std::vector<cross::Sc2ParticleSpec> slow = records;
            for (cross::Sc2ParticleSpec& p : slow)
                p.record.emissionRate.initValue /= 10.0f;
            const std::optional<er::Recording> mutated =
                RecordExport(ExportHost(host,
                                        [&](const wem::Document& staged) {
                                            std::vector<cross::Sc2CornCrossing> out;
                                            const auto& nodes = staged.models[0].nodes.nodes;
                                            for (u32 n = 0; n < nodes.size(); ++n)
                                                if (nodes[n].kind ==
                                                    wem::NodeKind::Wc3CornEmitter) {
                                                    cross::Sc2CornCrossing c;
                                                    c.node = n;
                                                    c.particles = slow;
                                                    out.push_back(std::move(c));
                                                }
                                            return out;
                                        }),
                             1);
            REQUIRE(mutated);
            u32 short_ = 0;
            for (std::size_t f = 2; f < mutated->frames.size(); ++f)
                short_ += mutated->frames[f].layers[0].particles.size() == 1 ? 0 : 1;
            CHECK(short_ > 0);
        }
    }
}

// ---------------------------------------------------------------------------
// P1.5 and P1.6: each shape and velocity law on a synthetic probe, fitted,
// written and recorded in both runtimes on a still host; Rule B on where the
// particles are born (each axis, the radius about the shape's centre and the
// direction) and on their velocities, each beside the noise floor (the source
// under another seed); no particle born outside the source's radius.
// ---------------------------------------------------------------------------

namespace {

/// The skeleton's effect with its drawn layer's shape and birth replaced:
/// @p shape is the sampler's body, @p birth the init lines that set the
/// birth's place from the emitter (`internal_116a6adc`, world) and its
/// velocity (`internal_411b4b74`, world).
std::vector<corn_sim::BundleFile> LawProbe(
    const std::string& shape, const std::string& birth,
    const std::vector<std::pair<std::string, std::string>>& code = {}) {
    std::vector<corn_sim::BundleFile> files = SkeletonBundle();
    const auto swap = [](std::string& text, const std::string& from, const std::string& to) {
        const std::size_t at = text.find(from);
        REQUIRE(at != std::string::npos);
        text.replace(at, from.size(), to);
    };
    for (corn_sim::BundleFile& f : files) {
        if (f.first.ends_with("samplers.cfx"))
            swap(f.second, "    ShapeType = Sphere;\n    Radius = 0.5;\n", shape);
        if (f.first.ends_with("code.cfx"))
            swap(f.second,
                 "        internal_411b4b74 = coord_space.local_to_world_direction(#f32x3(1.0, "
                 "0.0, 0.5));\n        internal_116a6adc = __sampler_6.samplePosition();\n",
                 birth);
    }
    // Every place of each other change, in whichever file holds it.
    for (const auto& [from, to] : code) {
        bool found = false;
        for (corn_sim::BundleFile& f : files)
            for (std::size_t at = f.second.find(from); at != std::string::npos;
                 at = f.second.find(from, at + to.size())) {
                f.second.replace(at, from.size(), to);
                found = true;
            }
        REQUIRE(found);
    }
    return files;
}

std::optional<er::Recording> RecordStill(const std::vector<u8>& pkb, u32 seed) {
    er::CornRecordOptions o;
    o.seed = seed;
    o.frames = kFrames;
    o.path.start = {0.0f, 0.0f, kPivotZ};
    o.path.yaw = std::numbers::pi_v<f32> / 2.0f;
    std::string error;
    auto r = er::RecordCorn(pkb, o, error);
    INFO(error);
    return r;
}

std::optional<er::Recording> RecordStillExport(const std::vector<u8>& m3bytes, u32 seed) {
    er::Sc2RecordOptions o;
    o.seed = seed;
    o.frames = kFrames;
    std::string error;
    auto r = er::RecordSc2(m3bytes, o, error);
    INFO(error);
    return r;
}

/// Each particle where it was born, in the effect's frame: where it is first
/// seen, less its age then times its velocity (first to last sighting), so
/// the two runtimes' first steps do not count. The source's emitter is that
/// frame; StarCraft II's is the model, the node's pivot below the frame,
/// which is turned +90° about z.
std::vector<std::array<f64, 3>> BirthPlaces(const er::Recording& r, std::size_t layer, bool sc2) {
    struct Seen {
        const er::Particle* first = nullptr;
        const er::Frame* frame = nullptr;
        const er::Particle* last = nullptr;
        f32 lastTime = 0.0f;
    };
    std::unordered_map<u64, Seen> seen;
    std::vector<u64> order;
    for (const er::Frame& f : r.frames)
        for (const er::Particle& p : f.layers[layer].particles) {
            Seen& s = seen[p.id];
            if (s.first == nullptr) {
                s.first = &p;
                s.frame = &f;
                order.push_back(p.id);
            }
            s.last = &p;
            s.lastTime = f.time;
        }
    std::vector<std::array<f64, 3>> out;
    for (const u64 id : order) {
        const Seen& s = seen[id];
        const f64 span = s.lastTime - s.frame->time;
        const f64 age = static_cast<f64>(s.first->lifeRatio) * s.first->life;
        std::array<f64, 3> d{}, l{};
        for (int k = 0; k < 3; ++k) {
            const f64 at = (*s.first)[er::Stream::Position][k];
            const f64 v = span >= 0.5 ? ((*s.last)[er::Stream::Position][k] - at) / span : 0.0;
            d[k] = at - v * age - s.frame->emitter[k][3];
        }
        for (int i = 0; i < 3; ++i)
            for (int k = 0; k < 3; ++k)
                l[i] += s.frame->emitter[k][i] * d[k];
        if (sc2) {
            l[2] -= kPivotZ;
            l = {l[1], -l[0], l[2]};
        }
        out.push_back(l);
    }
    return out;
}

/// Each particle's launch: its velocity over its first two sightings, by age.
std::vector<std::array<f64, 3>> Launches(const er::Recording& r, std::size_t layer) {
    std::unordered_map<u64, std::pair<const er::Particle*, const er::Particle*>> seen;
    std::vector<u64> order;
    for (const er::Frame& f : r.frames)
        for (const er::Particle& p : f.layers[layer].particles) {
            auto& s = seen[p.id];
            if (s.first == nullptr) {
                s.first = &p;
                order.push_back(p.id);
            } else if (s.second == nullptr)
                s.second = &p;
        }
    std::vector<std::array<f64, 3>> out;
    for (const u64 id : order) {
        const auto& [a, b] = seen[id];
        if (b == nullptr)
            continue;
        const f64 dt =
            static_cast<f64>(b->lifeRatio) * b->life - static_cast<f64>(a->lifeRatio) * a->life;
        if (!(dt > 1e-4))
            continue;
        std::array<f64, 3> v{};
        for (int k = 0; k < 3; ++k)
            v[k] = ((*b)[er::Stream::Position][k] - (*a)[er::Stream::Position][k]) / dt;
        out.push_back(v);
    }
    return out;
}

/// Each particle's distance, rise and horizontal drift from the emitter
/// against life, binned, as Rule A reads them (the host still and unturned).
struct Path {
    er::LifeCurve distance, rise, drift;
};

Path Trajectory(const er::Recording& r, std::size_t layer, f64 pivot) {
    std::vector<f64> lr, distance, rise, drift, w;
    for (const er::Frame& f : r.frames)
        for (const er::Particle& p : f.layers[layer].particles) {
            const f64 dx = p[er::Stream::Position][0] - f.emitter[0][3];
            const f64 dy = p[er::Stream::Position][1] - f.emitter[1][3];
            const f64 dz = p[er::Stream::Position][2] - f.emitter[2][3] - pivot;
            lr.push_back(p.lifeRatio);
            distance.push_back(std::sqrt(dx * dx + dy * dy + dz * dz));
            rise.push_back(dz);
            drift.push_back(std::sqrt(dx * dx + dy * dy));
            w.push_back(1.0);
        }
    return {er::BinByLife(lr, distance, w, 20), er::BinByLife(lr, rise, w, 20),
            er::BinByLife(lr, drift, w, 20)};
}

/// Rule B on each named distribution of where and how fast @p candidate's
/// particles are born against @p source's; the radius and direction about
/// @p centre.
std::map<std::string, f64> LawDistances(const er::Recording& source, const er::Recording& candidate,
                                        bool sc2, const std::array<f64, 3>& centre, f64 bound,
                                        bool moving, f64& outside) {
    const std::size_t a = DrawnLayer(source);
    const std::size_t b = DrawnLayer(candidate);
    const auto places = [&](const er::Recording& r, std::size_t l, bool s) {
        std::map<std::string, std::vector<f64>> d;
        for (const auto& p : BirthPlaces(r, l, s)) {
            const std::array<f64, 3> q{p[0] - centre[0], p[1] - centre[1], p[2] - centre[2]};
            const f64 radius = std::sqrt(q[0] * q[0] + q[1] * q[1] + q[2] * q[2]);
            d["x"].push_back(p[0]);
            d["y"].push_back(p[1]);
            d["z"].push_back(p[2]);
            d["radius"].push_back(radius);
            if (radius > 1e-6) {
                d["polar"].push_back(q[2] / radius);
                d["azimuth"].push_back(std::atan2(q[1], q[0]));
            }
        }
        {
            std::unordered_map<u64, std::pair<const er::Particle*, const er::Particle*>> seen;
            for (const er::Frame& f : r.frames)
                for (const er::Particle& p : f.layers[l].particles) {
                    auto& e = seen[p.id];
                    if (e.first == nullptr)
                        e.first = &p;
                    e.second = &p;
                }
            for (const auto& [id, e] : seen) {
                const f64 span = static_cast<f64>(e.second->lifeRatio) - e.first->lifeRatio;
                if (span < 0.5)
                    continue;
                const f64 r1 = (*e.first)[er::Stream::Rotation][0];
                const f64 r2 = (*e.second)[er::Stream::Rotation][0];
                const f64 change = (r2 - r1) / span;
                constexpr f64 kTurn = 2.0 * std::numbers::pi;
                const f64 start = std::fmod(r1 - change * e.first->lifeRatio, kTurn);
                d["turn"].push_back(start < 0.0 ? start + kTurn : start);
                d["spin"].push_back(change);
            }
        }
        // Each particle's atlas cell where it is first seen: the source's id
        // floored, as cornflakes picks it, the export's cell as it is.
        for (const er::Particle& p : er::FirstSeen(r, l))
            if (p.Has(er::Stream::TextureID))
                d["cell"].push_back(s ? p[er::Stream::TextureID][0]
                                      : std::floor(std::max(0.0f, p[er::Stream::TextureID][0])));
        // Each particle's colour where it is first seen, as it shows: the
        // source's linear colour encoded, the export's bytes times its gain.
        // The probes draw additive, where only rgb·α shows, so the alpha is
        // encoded too (D§10.6).
        for (const er::Particle& p : er::FirstSeen(r, l)) {
            if (!p.Has(er::Stream::Color))
                continue;
            for (u32 k = 0; k < 4; ++k) {
                const f64 c = p[er::Stream::Color][k];
                d[std::string("colour ") + "rgba"[k]].push_back(!s ? EncodeSrgb(c) : c);
            }
        }
        for (const auto& v : Launches(r, l)) {
            d["vx"].push_back(v[0]);
            d["vy"].push_back(v[1]);
            d["vz"].push_back(v[2]);
            d["speed"].push_back(std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]));
        }
        return d;
    };
    const auto da = places(source, a, false);
    const auto db = places(candidate, b, sc2);
    // At the resolution the runtimes keep a value to: two constant ones
    // differ in their last bits, and KS reads every bit.
    const auto quantised = [](std::vector<f64> v) {
        for (f64& x : v)
            x = std::round(x * 1e4) / 1e4;
        return v;
    };
    // A value the source holds (near) constant is a value, not a distribution:
    // Rule A on the export's mean, within 10% (the export's drag floor or a
    // random mass spreads it a little; KS would read that spread as a miss).
    const auto constant = [](const std::vector<f64>& v, f64& mean) {
        f64 lo = 1e300, hi = -1e300;
        mean = 0.0;
        for (const f64 x : v) {
            lo = std::min(lo, x);
            hi = std::max(hi, x);
            mean += x;
        }
        mean /= static_cast<f64>(std::max<std::size_t>(1, v.size()));
        return !v.empty() && hi - lo <= 0.02 * (1.0 + std::abs(mean));
    };
    std::map<std::string, f64> out;
    for (const auto& [k, v] : da)
        if (const auto it = db.find(k); it != db.end()) {
            f64 ma = 0.0, mb = 0.0;
            if (constant(v, ma)) {
                constant(it->second, mb);
                out[k] = std::abs(ma - mb) <= 0.1 * (1.0 + std::abs(ma)) ? 0.0 : 1.0;
            } else
                out[k] = er::KsDistance(quantised(v), quantised(it->second));
        }
    // Where a moving particle is born along its velocity is its first
    // step's, which the two runtimes take apart (P1.4, P2.6): only the
    // direction from a shape's centre stays.
    if (moving) {
        for (const char* k : {"x", "y", "z", "radius"})
            out.erase(k);
        if (bound <= 0.0)
            for (const char* k : {"polar", "azimuth"})
                out.erase(k);
    }
    const auto widest = [](const std::vector<f64>& v) {
        f64 m = 0.0;
        for (const f64 x : v)
            m = std::max(m, x);
        return m;
    };
    outside = moving ? 0.0 : widest(db.at("radius")) - bound;
    return out;
}

struct Law {
    const char* name;
    std::string shape;
    std::string birth;
    std::array<f64, 3> centre;
    /// The source's support: its farthest point from the centre.
    f64 bound;
    bool moving = false;
    /// Other changes to the layer's code, each at every place.
    std::vector<std::pair<std::string, std::string>> code = {};
    /// A launch that drag or gravity bends at once is read off its first
    /// frame, which the runtimes take apart (P1.4, P2.6): the law is judged
    /// by its path over life alone.
    bool byPath = false;
};

} // namespace

TEST_CASE("corn_sc2: each shape and velocity law crosses under Rule B", "[cornsc2][g3]") {
    const std::string still = "        internal_411b4b74 = #f32x3(0.0, 0.0, 0.0);\n";
    const std::string turned = "coord_space.local_to_world_direction";
    const std::vector<Law> laws = {
        {"sphere surface",
         "    ShapeType = Sphere;\n    Radius = 0.6;\n",
         still + "        internal_116a6adc = " + turned + "(__sampler_6.samplePosition());\n",
         {0, 0, 0},
         0.6},
        {"sphere volume",
         "    SampleDimensionality = 3;\n    ShapeType = Sphere;\n    Radius = 0.6;\n",
         still + "        internal_116a6adc = " + turned + "(__sampler_6.samplePosition());\n",
         {0, 0, 0},
         0.6},
        {"a ring lifted off the emitter",
         "    ShapeType = Cylinder;\n    Radius = 0.5;\n",
         still + "        internal_116a6adc = " + turned +
             "(__sampler_6.samplePosition() + #f32x3(0.3, 0.0, 0.2));\n",
         {0.3, 0, 0.2},
         0.5},
        {"a cylinder volume, scaled",
         "    SampleDimensionality = 3;\n    ShapeType = Cylinder;\n    Radius = 0.25;\n"
         "    Height = 0.2;\n",
         still + "        internal_116a6adc = " + turned +
             "(__sampler_6.samplePosition() * 2.0.xxx);\n",
         {0, 0, 0},
         0.5385164807},
        {"box surface",
         "    ShapeType = Box;\n    BoxDimensions = (0.3, 0.4, 0.2);\n",
         still + "        internal_116a6adc = " + turned + "(__sampler_6.samplePosition());\n",
         {0, 0, 0},
         0.2692582404},
        {"a box volume in the world's axes, off the emitter",
         "    SampleDimensionality = 3;\n    ShapeType = Box;\n    BoxDimensions = (0.3, 0.4, "
         "0.2);\n",
         still +
             "        internal_116a6adc = __sampler_6.samplePosition() + #f32x3(0.2, 0.1, 0.0);\n",
         {0.1, -0.2, 0.0},
         0.2692582404},
        {"two shells",
         "    ShapeType = Sphere;\n    Radius = 0.6;\n    InnerRadius = 0.3;\n",
         still + "        internal_116a6adc = " + turned + "(__sampler_6.samplePosition());\n",
         {0, 0, 0},
         0.6},
        {"a spin, its start and its rate drawn",
         "    ShapeType = Sphere;\n    Radius = 0.0;\n",
         still + "        internal_116a6adc = #f32x3(0.0, 0.0, 0.0);\n",
         {0, 0, 0},
         0.0,
         false,
         {{"            \"internal_7f000001\" : f32x3;\n",
           "            \"internal_7f000001\" : f32x3;\n            \"internal_spin\" : f32;\n"},
          {"            \"n28__Position\" : f32x3;\n",
           "            \"n28__Position\" : f32x3;\n            \"Rotation_504b580e\" : f32;\n"},
          {"        Rotation_504b580e = 0.0;\n",
           "        Rotation_504b580e = rand(-3.14159, 3.14159);\n        internal_spin = "
           "rand(1.5, 6.0);\n"},
          {"        n28__Size = v4;\n", "        Rotation_504b580e = Rotation_504b580e + "
                                        "internal_spin * scene.dt;\n        n28__Size = v4;\n"}}},
        {"a colour drawn, a curve times a draw",
         "    ShapeType = Sphere;\n    Radius = 0.0;\n",
         still + "        internal_116a6adc = #f32x3(0.0, 0.0, 0.0);\n",
         {0, 0, 0},
         0.0,
         false,
         {{"            \"internal_7f000001\" : f32x3;\n",
           "            \"internal_7f000001\" : f32x3;\n            \"internal_c\" : f32;\n"},
          {"        Rotation_504b580e = 0.0;\n",
           "        Rotation_504b580e = 0.0;\n        internal_c = rand(0.3, 1.0);\n"},
          {"        n28__Color = #f32x4(1.0, 1.0, 1.0, 1.0);\n",
           "        n28__Color = #f32x4(0.9, 0.5, 0.2, 1.0) * internal_c.xxxx;\n"}}},
        {"a colour above 1 (the material's gain)",
         "    ShapeType = Sphere;\n    Radius = 0.0;\n",
         still + "        internal_116a6adc = #f32x3(0.0, 0.0, 0.0);\n",
         {0, 0, 0},
         0.0,
         false,
         {{"        n28__Color = #f32x4(1.0, 1.0, 1.0, 1.0);\n",
           "        n28__Color = #f32x4(2.5, 1.2, 0.4, 0.8);\n"}}},
        {"an atlas cell drawn for life",
         "    ShapeType = Sphere;\n    Radius = 0.0;\n",
         still + "        internal_116a6adc = #f32x3(0.0, 0.0, 0.0);\n",
         {0, 0, 0},
         0.0,
         false,
         {{"    BillboardingMode = ScreenAligned;\n",
           "    BillboardingMode = ScreenAligned;\n    Atlas = true;\n    Atlas.Source = 1;\n"
           "    Atlas.SubDiv = (4, 4);\n"},
          {"            \"internal_7f000001\" : f32x3;\n",
           "            \"internal_7f000001\" : f32x3;\n            \"internal_cell\" : f32;\n"},
          {"        Rotation_504b580e = 0.0;\n",
           "        Rotation_504b580e = 0.0;\n        internal_cell = rand(0.0, 16.0);\n"},
          {"        \"n28__Color\" -> Color;\n",
           "        \"n28__Color\" -> Color;\n        \"internal_cell\" -> TextureID;\n"}}},
        {"a ring scaled by a draw",
         "    ShapeType = Cylinder;\n    Radius = 0.5;\n",
         still + "        let k : f32 = rand(1.0, 1.4);\n        internal_116a6adc = " + turned +
             "(__sampler_6.samplePosition() * k.xxx);\n",
         {0, 0, 0},
         0.7},
        {"radial velocity",
         "    ShapeType = Sphere;\n    Radius = 0.3;\n",
         "        let s : f32x3 = __sampler_6.samplePosition();\n"
         "        let k : f32 = rand(3.0, 6.0);\n"
         "        internal_411b4b74 = " +
             turned + "(s * k.xxx);\n        internal_116a6adc = " + turned + "(s);\n",
         {0, 0, 0},
         0.3,
         true},
        {"a random direction",
         "    ShapeType = Sphere;\n    Radius = 0.0;\n",
         "        internal_411b4b74 = " + turned +
             "(vrand() * 1.5.xxx);\n        internal_116a6adc = #f32x3(0.0, 0.0, 0.0);\n",
         {0, 0, 0},
         0.0,
         true},
        {"a sideways cone of one direction, the speed drawn",
         "    ShapeType = Sphere;\n    Radius = 0.0;\n",
         "        let k : f32 = rand(1.0, 2.0);\n"
         "        internal_411b4b74 = " +
             turned +
             "(#f32x3(0.48, 0.36, 0.8) * k.xxx);\n"
             "        internal_116a6adc = #f32x3(0.0, 0.0, 0.0);\n",
         {0, 0, 0},
         0.0,
         true},
        {"a drag per particle (a random mass)",
         "    ShapeType = Sphere;\n    Radius = 0.0;\n",
         "        internal_d = rand(0.5, 2.0);\n        internal_411b4b74 = " + turned +
             "(#f32x3(0.6, 0.0, 2.0));\n        internal_116a6adc = #f32x3(0.0, 0.0, 0.0);\n",
         {0, 0, 0},
         0.0,
         true,
         {{"            \"internal_7f000001\" : f32x3;\n",
           "            \"internal_7f000001\" : f32x3;\n            \"internal_d\" : f32;\n"},
          {"            acceleration = #f32x3(0.0, 0.0, 0.0),",
           "            acceleration = #f32x3(0.0, 0.0, -3.0),"},
          {"            drag = 0.0", "            drag = internal_d"}},
         true},
        {"an acceleration per particle under one drag",
         "    ShapeType = Sphere;\n    Radius = 0.0;\n",
         "        internal_d = rand(2.0, 4.0);\n        internal_411b4b74 = " + turned +
             "(#f32x3(0.6, 0.0, -2.5));\n        internal_116a6adc = #f32x3(0.0, 0.0, 0.0);\n",
         {0, 0, 0},
         0.0,
         true,
         {{"            \"internal_7f000001\" : f32x3;\n",
           "            \"internal_7f000001\" : f32x3;\n            \"internal_d\" : f32;\n"},
          {"            acceleration = #f32x3(0.0, 0.0, 0.0),",
           "            acceleration = #f32x3(0.0, 0.0, 0.0 - internal_d),"},
          {"            drag = 0.0", "            drag = 1.0"}},
         true},
    };
    for (const Law& law : laws) {
        DYNAMIC_SECTION(law.name) {
            const corn_sim::Built built =
                corn_sim::BuildBundle(LawProbe(law.shape, law.birth, law.code), "skeleton.cfxb");
            INFO(built.log);
            REQUIRE(built.ok);
            const std::vector<u8> pkb = ReadAll(built.pkb);
            const corn_read::ReadResult read = corn_read::ReadEffect(pkb);
            INFO(read.error);
            REQUIRE(read.model);
            corn_fit::FitOptions options;
            options.clips = {{30.0f}};
            const corn_fit::EffectFit fit = corn_fit::FitEffect(*read.model, options);
            std::string ledger;
            for (const corn_fit::LedgerLine& l : fit.ledger)
                ledger += "\n  " + l.layer + ": " + l.what;
            INFO("ledger:" << ledger);
            REQUIRE(fit.layers.size() == 1);
            std::string records;
            for (const auto& spec : fit.layers[0].particles) {
                const auto& q = spec.record;
                char row[240];
                std::snprintf(row, sizeof row,
                              "\n  shape %u r %.3f..%.3f dims (%.3f %.3f %.3f) at (%.3f %.3f %.3f) "
                              "rate %.2f; velocity %u yaw %.2f pitch %.2f spread %.3f %.3f speed "
                              "%.3f..%.3f",
                              static_cast<u32>(q.emitterShape), q.innerRadius.initValue,
                              q.outerRadius.initValue, q.shapeOuter.initValue.x,
                              q.shapeOuter.initValue.y, q.shapeOuter.initValue.z, spec.offset.x,
                              spec.offset.y, spec.offset.z, q.emissionRate.initValue,
                              q.velocityType, q.initialYaw.initValue, q.initialPitch.initValue,
                              q.initialHorizontal.initValue, q.initialVertical.initValue,
                              q.initialSpeed.initValue, q.initialSpeedRandom.initValue);
                records += row;
            }
            INFO("records:" << records);

            mdx::Model host = SkeletonHost();
            host.cornEmitters[0].path = "law.pkb";
            const std::vector<u8> m3bytes = ExportHost(host, [&](const wem::Document& staged) {
                std::vector<cross::Sc2CornCrossing> out;
                for (u32 n = 0; n < staged.models[0].nodes.size(); ++n)
                    if (staged.models[0].nodes.nodes[n].kind == wem::NodeKind::Wc3CornEmitter) {
                        cross::Sc2CornCrossing c;
                        c.node = n;
                        c.particles = fit.layers[0].particles;
                        out.push_back(std::move(c));
                    }
                return out;
            });
            // Where each written record hangs: its bones to the root.
            std::string chain;
            {
                const m3::Model written = m3::Parser().parse(std::span<const u8>(m3bytes));
                for (const auto& par : written.particleEmitters) {
                    chain += "\n ";
                    for (u32 b = par.boneIndex; b < written.bones.size();
                         b = written.bones[b].parentIndex) {
                        const auto& bone = written.bones[b];
                        char row[200];
                        std::snprintf(row, sizeof row,
                                      " %s (%.3f %.3f %.3f | %.3f %.3f %.3f %.3f) <",
                                      bone.name.c_str(), bone.position.initValue.x,
                                      bone.position.initValue.y, bone.position.initValue.z,
                                      bone.rotation.initValue.x, bone.rotation.initValue.y,
                                      bone.rotation.initValue.z, bone.rotation.initValue.w);
                        chain += row;
                    }
                }
            }
            INFO("bones:" << chain);
            const std::optional<er::Recording> source = RecordStill(pkb, 1);
            const std::optional<er::Recording> again = RecordStill(pkb, 2);
            const std::optional<er::Recording> exported = RecordStillExport(m3bytes, 1);
            REQUIRE(source);
            REQUIRE(again);
            REQUIRE(exported);
            const std::size_t sa = DrawnLayer(*source);
            u64 exportedBirths = 0;
            for (std::size_t l = 0; l < exported->layers.size(); ++l)
                exportedBirths += exported->Births(l);
            INFO("births " << source->Births(sa) << " / " << exportedBirths);
            REQUIRE(source->Births(sa) > 400);
            f64 floorOutside = 0.0, outside = 0.0;
            auto floor = LawDistances(*source, *again, false, law.centre, law.bound, law.moving,
                                      floorOutside);
            // Every record of the export is one layer of its recording: the
            // shells together are the law.
            er::Recording merged = *exported;
            if (merged.layers.size() > 1) {
                for (er::Frame& f : merged.frames) {
                    for (std::size_t l = 1; l < f.layers.size(); ++l) {
                        // A record's ids are its own: a slot and a birth time.
                        for (er::Particle& q : f.layers[l].particles)
                            q.id ^= static_cast<u64>(l) << 56;
                        f.layers[0].particles.insert(f.layers[0].particles.end(),
                                                     f.layers[l].particles.begin(),
                                                     f.layers[l].particles.end());
                        f.layers[0].births += f.layers[l].births;
                    }
                    f.layers.resize(1);
                }
                merged.layers.resize(1);
            }
            auto g =
                LawDistances(*source, merged, true, law.centre, law.bound, law.moving, outside);
            if (law.byPath)
                for (auto* m : {&floor, &g})
                    for (const char* k : {"vx", "vy", "vz", "speed"})
                        m->erase(k);
            const f64 n = static_cast<f64>(
                std::min<u64>(source->Births(sa), merged.Births(DrawnLayer(merged))));
            // Rule B at α = 0.05 over every distance this case tests
            // (Bonferroni, as G2), so the case fails by chance one time in
            // twenty rather than nearly always.
            const f64 tests = 10.0 * static_cast<f64>(laws.size());
            const f64 limit = std::sqrt(-0.5 * std::log(0.05 / (2.0 * tests))) * std::sqrt(2.0 / n);
            std::string table;
            for (const auto& [k, e] : g) {
                char row[120];
                std::snprintf(row, sizeof row, "\n  %-8s %.4f (floor %.4f) / %.4f", k.c_str(), e,
                              floor.at(k), limit);
                table += row;
            }
            const auto ranges = [](const std::vector<std::array<f64, 3>>& v) {
                std::string out;
                for (int k = 0; k < 3; ++k) {
                    f64 lo = 1e9, hi = -1e9;
                    for (const auto& p : v) {
                        lo = std::min(lo, p[k]);
                        hi = std::max(hi, p[k]);
                    }
                    out += " " + std::to_string(lo) + ".." + std::to_string(hi);
                }
                return out;
            };
            const auto speeds = [](const std::vector<std::array<f64, 3>>& v) {
                f64 lo = 1e9, hi = -1e9;
                for (const auto& x : v) {
                    const f64 sp = std::sqrt(x[0] * x[0] + x[1] * x[1] + x[2] * x[2]);
                    lo = std::min(lo, sp);
                    hi = std::max(hi, sp);
                }
                return std::to_string(lo) + ".." + std::to_string(hi);
            };
            INFO("ranges source" << ranges(BirthPlaces(*source, sa, false)) << " speed "
                                 << speeds(Velocities(*source, sa)) << " launch "
                                 << speeds(Launches(*source, sa)) << "; export"
                                 << ranges(BirthPlaces(merged, DrawnLayer(merged), true))
                                 << " speed " << speeds(Velocities(merged, DrawnLayer(merged)))
                                 << " launch " << speeds(Launches(merged, DrawnLayer(merged))));
            INFO("Rule B:" << table << "\n  outside the source's radius by " << outside);
            for (const auto& [k, e] : g) {
                INFO(k);
                CHECK(floor.at(k) <= limit);
                CHECK(e <= limit);
            }
            // A moving particle's path over life, Rule A within 10% (P1.8,
            // P1.10); a still cloud's mean place is its centre, read above.
            if (law.moving) {
                const Path a = Trajectory(*source, sa, 0.0);
                const Path b = Trajectory(merged, DrawnLayer(merged), kPivotZ);
                const auto peak = [](const er::LifeCurve& c) {
                    f64 m = 0.0;
                    for (const f64 x : c.mean)
                        m = std::isfinite(x) ? std::max(m, std::abs(x)) : m;
                    return m;
                };
                const f64 distance = er::RuleAError(a.distance, b.distance);
                const f64 drift = er::RuleAError(a.drift, b.drift);
                // The mean rise is a motion of its own only where it is not
                // the cancelling of a cloud that goes every way.
                const f64 rise =
                    peak(a.rise) >= 0.5 * peak(a.distance) ? er::RuleAError(a.rise, b.rise) : 0.0;
                INFO("Rule A: distance " << distance << ", rise " << rise << ", drift " << drift);
                CHECK(distance <= 0.1);
                CHECK(rise <= 0.1);
                CHECK(drift <= 0.1);
            }
            CHECK(floorOutside <= 1e-3);
            CHECK(outside <= 1e-3);
        }
    }
}

// ---------------------------------------------------------------------------
// P1.13: a quad off the camera's axes (D§10.4). A quad on an axis along the
// velocity crosses as a Tail; a plane on constant axes as FaceWorldDir, turned
// onto the source's width. With WDX_TEST_CORN_G4_DIR set, each probe is
// written there for G4, and beside it the mutation G4 must fail, the record
// facing the camera:
//   render-g4.py compare --a "probe_<name>.mdx|content=<dir>|hd|..."
//                        --b "probe_<name>[_facing].m3|content=<dir>|game=sc2|..."
// ---------------------------------------------------------------------------

namespace {

/// 16 × 16, a colour per quadrant (red top left, green top right, blue
/// bottom left, white bottom right), so a quad drawn turned or mirrored
/// shows in G4.
std::vector<u8> QuadrantDds() {
    std::vector<u8> out = WhiteDds();
    const std::size_t pixels = out.size() - 16 * 16 * 4;
    for (u32 y = 0; y < 16; ++y)
        for (u32 x = 0; x < 16; ++x) {
            const bool right = x >= 8, bottom = y >= 8;
            // B, G, R, A.
            const std::array<u8, 4> c = !bottom && !right  ? std::array<u8, 4>{0, 0, 255, 255}
                                        : !bottom          ? std::array<u8, 4>{0, 255, 0, 255}
                                        : !right           ? std::array<u8, 4>{255, 0, 0, 255}
                                                           : std::array<u8, 4>{255, 255, 255, 255};
            std::copy(c.begin(), c.end(), out.begin() + static_cast<std::ptrdiff_t>(pixels) +
                                              (y * 16 + x) * 4);
        }
    return out;
}

} // namespace

TEST_CASE("corn_sc2: a quad off the camera's axes crosses as its instance type",
          "[cornsc2][g3]") {
    struct Probe {
        const char* name;
        const char* mode;
        u32 bits;
        std::string shape, birth;
        /// Axis0 and Axis1 (empty: unbound), of the velocity `l1`.
        std::string axis0, axis1;
        /// The size, an expression of the curve `v4` (0.2 to 0.6 over life).
        const char* size;
        /// The record the fit should write: its type, and a Tail's length or a
        /// plane's facing and start angle (radians).
        m3::ParticleInstanceType type;
        f32 tail = 0.0f;
        bool fixed = false;
        Vector3f facing{};
        f32 angle = 0.0f;
        /// How near the tail must come, relative.
        f32 within = 0.05f;
        /// The spawner's rate (the skeleton's 50 a second).
        const char* rate = "50.0";
    };
    // Launched every way at a speed uniform in [1, 2] (median 1.5), 0.1 across
    // (the key 0.2); or still on a sphere, 0.3 across and turned 0.5 rad.
    const std::string flying = "        let k : f32 = rand(1.0, 2.0);\n"
                               "        internal_411b4b74 = coord_space.local_to_world_direction("
                               "vrand() * k.xxx);\n"
                               "        internal_116a6adc = #f32x3(0.0, 0.0, 0.0);\n";
    const std::string point = "    ShapeType = Sphere;\n    Radius = 0.0;\n";
    const std::string sphere = "    ShapeType = Sphere;\n    Radius = 1.5;\n";
    const std::string still = "        internal_411b4b74 = #f32x3(0.0, 0.0, 0.0);\n"
                              "        internal_116a6adc = coord_space.local_to_world_direction("
                              "__sampler_6.samplePosition());\n";
    const f64 median = 1.5;
    const f32 caps = static_cast<f32>((0.5 * median + 0.2) / (0.2 * median));
    constexpr f32 kDeg = std::numbers::pi_v<f32> / 180.0f;
    using T = m3::ParticleInstanceType;
    const Probe probes[] = {
        {"axis", "AxisAligned", 2, point, flying, "l1 * 0.5.xxx", "", "0.1", T::Tail, 0.5f / 0.2f},
        {"spheroid", "AxisAlignedSpheroid", 3, point, flying, "l1 * 0.5.xxx", "", "0.1", T::Tail,
         caps},
        {"capsule", "AxisAlignedCapsule", 4, point, flying, "l1 * 0.5.xxx", "", "0.1", T::Tail,
         caps},
        {"axis_fixed", "AxisAligned", 2, point, flying, "l1 * (0.8 / sqrt(dot(l1, l1))).xxx", "",
         "0.1", T::Tail, 0.8f / 0.2f, true},
        // Four sizes long on the velocity's direction, the size a curve:
        // a fixed tail of two keys.
        {"axis_by_size", "AxisAligned", 2, point, flying,
         "l1 * (4.0 * n28__Size / sqrt(dot(l1, l1))).xxx", "", "v4 * 0.3", T::Tail, 2.0f, true},
        // Upright, 0.8 long: a single axis of 0.8 over the key 0.2, unturned.
        // On the velocity at 1.5 times the curve (0.2 to 0.6), the size fixed:
        // one tail near 7.5 times the curve's mean, its miss in the ledger.
        {"axis_curve", "AxisAligned", 2, point, flying, "l1 * (v4 * 1.5).xxx", "", "0.1", T::Tail,
         3.0f, false, {}, 0.0f, 0.35f},
        {"axis_upright", "AxisAligned", 2, point, flying, "#f32x3(0.0, 0.0, 0.8)", "", "0.1",
         T::SingleAxis, 0.0f, false, {0, 0, 4}, 0.0f},
        // Width (1,0,0)×(0,0,1) = −y; StarCraft II's for a facing of z is −x:
        // a quarter turn, less from the source's 0.5 rad.
        {"plane_ground", "PlaneAligned", 5, sphere, still, "#f32x3(1.0, 0.0, 0.0)",
         "#f32x3(0.0, 0.0, 1.0)", "0.3", T::FaceWorldDir, 0.0f, false, {0, 0, 1},
         0.5f - 90.0f * kDeg},
        // Width (0,0,1)×(1,0,0) = y; StarCraft II's for a facing of x is y.
        // Facing its velocity, its width z × v̂: StarCraft II's own, no turn.
        {"plane_travel", "PlaneAligned", 5, point, flying, "#f32x3(0.0, 0.0, 1.0)",
         "l1 * (1.0 / sqrt(dot(l1, l1))).xxx", "0.1", T::FaceTravelDir, 0.0f, false, {},
         0.5f},
        // Width (0,0,1)×(1,0,0) = y; StarCraft II's for a facing of x is y.
        {"plane_wall", "PlaneAligned", 5, sphere, still, "#f32x3(0.0, 0.0, 1.0)",
         "#f32x3(1.0, 0.0, 0.0)", "0.3", T::FaceWorldDir, 0.0f, false, {1, 0, 0}, 0.5f},
        // The same, every particle at the emitter: one sharp quad for G4.
        {"plane_wall_one", "PlaneAligned", 5, point, still, "#f32x3(0.0, 0.0, 1.0)",
         "#f32x3(1.0, 0.0, 0.0)", "0.3", T::FaceWorldDir, 0.0f, false, {1, 0, 0}, 0.5f},
        {"plane_ground_one", "PlaneAligned", 5, point, still, "#f32x3(1.0, 0.0, 0.0)",
         "#f32x3(0.0, 0.0, 1.0)", "0.3", T::FaceWorldDir, 0.0f, false, {0, 0, 1},
         0.5f - 90.0f * kDeg},
        // A camera-facing quad turned by its rotation: the rotation's units.
        {"screen_one", "ScreenAligned", 0, point, still, "", "", "0.3", T::Billboard, 0.0f, false,
         {}, 0.5f},
        // The ground plane a sixth as dense, its quads seldom over each other:
        // where the renderers' sums of overlaps part (D§10.6) drops out.
        {"plane_ground_sparse", "PlaneAligned", 5, sphere, still, "#f32x3(1.0, 0.0, 0.0)",
         "#f32x3(0.0, 0.0, 1.0)", "0.3", T::FaceWorldDir, 0.0f, false, {0, 0, 1},
         0.5f - 90.0f * kDeg, 0.05f, "8.0"},
    };
    const char* dirEnv = std::getenv("WDX_TEST_CORN_G4_DIR");
    for (const Probe& probe : probes) {
        DYNAMIC_SECTION(probe.name) {
            std::vector<std::pair<std::string, std::string>> code = {
                {"    BillboardingMode = ScreenAligned;\n",
                 std::string("    BillboardingMode = ") + probe.mode + ";\n"},
                {"        Rotation_504b580e = 0.0;\n", "        Rotation_504b580e = 0.5;\n"},
                {"scene.dt * 50.0", std::string("scene.dt * ") + probe.rate}};
            std::string needs, stores, binds;
            for (const auto& [field, expr, slot] :
                 {std::tuple{"n28__Axis", probe.axis0, "Axis0"},
                  std::tuple{"n28__NormalAxis", probe.axis1, "Axis1"}}) {
                if (expr.empty())
                    continue;
                needs += std::string("            \"") + field + "\" : f32x3;\n";
                stores += std::string("        ") + field + " = " + expr + ";\n";
                binds += std::string("        \"") + field + "\" -> " + slot + ";\n";
            }
            const std::string size = std::string("        n28__Size = ") + probe.size + ";\n";
            code.push_back({"            \"n28__Color\" : f32x4;\n",
                            "            \"n28__Color\" : f32x4;\n" + needs});
            code.push_back({"        n28__Size = v4;\n", size + stores});
            code.push_back(
                {"        \"n28__Color\" -> Color;\n", "        \"n28__Color\" -> Color;\n" + binds});
            const corn_sim::Built built = corn_sim::BuildBundle(
                LawProbe(probe.shape, probe.birth, code),
                "skeleton.cfxb");
            INFO(built.log);
            REQUIRE(built.ok);
            const std::vector<u8> pkb = ReadAll(built.pkb);
            const corn_read::ReadResult read = corn_read::ReadEffect(pkb);
            REQUIRE(read.model);
            corn_fit::FitOptions options;
            options.clips = {{30.0f}};
            const corn_fit::EffectFit fit = corn_fit::FitEffect(*read.model, options);
            std::string ledger;
            for (const corn_fit::LedgerLine& l : fit.ledger)
                ledger += "\n  " + l.layer + ": " + l.what;
            INFO("ledger:" << ledger);
            REQUIRE(fit.layers.size() == 1);
            bool modeRead = false;
            for (const corn_read::Layer& l : read.model->layers)
                for (const corn_read::Renderer& r : l.renderers)
                    modeRead = modeRead || r.billboardMode == probe.bits;
            CHECK(modeRead);
            REQUIRE(fit.layers[0].particles.size() == 1);
            const m3::ParticleEmitter& q = fit.layers[0].particles[0].record;
            CHECK(q.instanceType == probe.type);
            if (probe.type == T::Tail) {
                CHECK_THAT(q.tailLength, Catch::Matchers::WithinRel(probe.tail, probe.within));
                CHECK(((q.flags & m3::ParticleFlag::FixTailLengthOnCreation) ==
                       m3::ParticleFlag::FixTailLengthOnCreation) == probe.fixed);
            } else {
                if (probe.type == T::FaceWorldDir || probe.type == T::SingleAxis) {
                    CHECK_THAT(q.instanceAngle.x, Catch::Matchers::WithinAbs(probe.facing.x, 1e-4));
                    CHECK_THAT(q.instanceAngle.y, Catch::Matchers::WithinAbs(probe.facing.y, 1e-4));
                    CHECK_THAT(q.instanceAngle.z, Catch::Matchers::WithinAbs(probe.facing.z, 1e-4));
                }
                CHECK_THAT(q.rotationAnimation.initValue.x,
                           Catch::Matchers::WithinAbs(probe.angle, 1e-3));
            }

            // No early return: Catch finds a later section only by reaching it.
            if (dirEnv == nullptr)
                continue;
            const std::filesystem::path dir = dirEnv;
            std::filesystem::create_directories(dir / "Textures");
            WriteFile(dir / "Textures" / "skeleton.dds", QuadrantDds());
            const std::string leaf = std::string("probe_") + probe.name;
            WriteFile(dir / (leaf + ".pkb"), pkb);
            mdx::Model host = SkeletonHost();
            host.modelName = leaf;
            host.cornEmitters[0].path = leaf + ".pkb";
            WriteFile(dir / (leaf + ".mdx"), mdx::Writer().write(host));
            for (const bool facing : {false, true}) {
                std::vector<cross::Sc2ParticleSpec> specs = fit.layers[0].particles;
                if (facing)
                    for (cross::Sc2ParticleSpec& s : specs)
                        s.record.instanceType = T::Billboard;
                WriteFile(dir / (leaf + (facing ? "_facing.m3" : ".m3")),
                          ExportHost(host, [&](const wem::Document& staged) {
                              std::vector<cross::Sc2CornCrossing> out;
                              for (u32 n = 0; n < staged.models[0].nodes.size(); ++n)
                                  if (staged.models[0].nodes.nodes[n].kind ==
                                      wem::NodeKind::Wc3CornEmitter) {
                                      cross::Sc2CornCrossing c;
                                      c.node = n;
                                      c.particles = specs;
                                      out.push_back(std::move(c));
                                  }
                              return out;
                          }));
            }
            // A one-quad probe's start angle swept in 30° steps (`_t<deg>.m3`), for
            // reading a turn convention off G4's pictures.
            if (std::getenv("WDX_TEST_CORN_G4_TURNS") == nullptr ||
                !std::string_view(probe.name).ends_with("_one"))
                continue;
            for (int deg = 0; deg < 360; deg += 30) {
                std::vector<cross::Sc2ParticleSpec> specs = fit.layers[0].particles;
                for (cross::Sc2ParticleSpec& s : specs) {
                    s.record.rotationAnimation.initValue.x += static_cast<f32>(deg) * kDeg;
                    s.record.rotationRandomAnimation.initValue.x += static_cast<f32>(deg) * kDeg;
                }
                WriteFile(dir / (leaf + "_t" + std::to_string(deg) + ".m3"),
                          ExportHost(host, [&](const wem::Document& staged) {
                              std::vector<cross::Sc2CornCrossing> out;
                              for (u32 n = 0; n < staged.models[0].nodes.size(); ++n)
                                  if (staged.models[0].nodes.nodes[n].kind ==
                                      wem::NodeKind::Wc3CornEmitter) {
                                      cross::Sc2CornCrossing c;
                                      c.node = n;
                                      c.particles = specs;
                                      out.push_back(std::move(c));
                                  }
                              return out;
                          }));
            }
        }
    }
}

// ---------------------------------------------------------------------------
// P1.4: a spawner that only kicks at its birth is a burst, which crosses as a
// squirt at the clip's start. The skeleton's spawner with its evolve folded
// into its init, kicking 20 at once.
// ---------------------------------------------------------------------------

TEST_CASE("corn_sc2: a spawner's burst crosses as a squirt", "[cornsc2][g3]") {
    const corn_sim::Built built = corn_sim::BuildBundle(
        LawProbe("    ShapeType = Sphere;\n    Radius = 0.0;\n",
                 "        internal_411b4b74 = coord_space.local_to_world_direction("
                 "vrand() * 1.5.xxx);\n"
                 "        internal_116a6adc = #f32x3(0.0, 0.0, 0.0);\n",
                 {{"        internal_285275af = #i32x2(1065353048, 0);\n"
                   "    }\n"
                   "    evolve {\n"
                   "        needs {\n"
                   "            \"internal_285275af\" : i32x2;\n"
                   "        }\n"
                   "        let v1 : bool = effect.isRunning();\n"
                   "        self.kill(lnot(v1));\n"
                   "        let v2 : i32x2 = internal_285275af;\n"
                   "        let v3 : i32x3 = generate(v2, scene.dt * 50.0, 1.0, 0.0, 1.0);\n"
                   "        let v4 : i32 = __e_Child.initPayload(0, v3);\n"
                   "        __e_Child.kick(v4);\n"
                   "        internal_285275af = v3.xy;\n"
                   "    }\n",
                   "        internal_285275af = #i32x2(1065353048, 0);\n"
                   "        let v3 : i32x3 = generate(#i32x2(1065353048, 0), 20.0, 1.0, 0.0, "
                   "1.0);\n"
                   "        let v4 : i32 = __e_Child.initPayload(0, v3);\n"
                   "        __e_Child.kick(v4);\n"
                   "    }\n"}}),
        "skeleton.cfxb");
    INFO(built.log);
    REQUIRE(built.ok);
    const std::vector<u8> pkb = ReadAll(built.pkb);
    const corn_read::ReadResult read = corn_read::ReadEffect(pkb);
    REQUIRE(read.model);
    corn_fit::FitOptions options;
    options.clips = {{30.0f}};
    const corn_fit::EffectFit fit = corn_fit::FitEffect(*read.model, options);
    std::string ledger;
    for (const corn_fit::LedgerLine& l : fit.ledger)
        ledger += "\n  " + l.layer + ": " + l.what;
    INFO("ledger:" << ledger);
    REQUIRE(fit.layers.size() == 1);
    REQUIRE(fit.layers[0].particles.size() == 1);
    const cross::Sc2ParticleSpec& spec = fit.layers[0].particles[0];
    CHECK(spec.record.emissionRate.initValue == 0.0f);

    mdx::Model host = SkeletonHost();
    host.cornEmitters[0].path = "burst.pkb";
    const std::vector<u8> m3bytes = ExportHost(host, [&](const wem::Document& staged) {
        std::vector<cross::Sc2CornCrossing> out;
        for (u32 n = 0; n < staged.models[0].nodes.size(); ++n)
            if (staged.models[0].nodes.nodes[n].kind == wem::NodeKind::Wc3CornEmitter) {
                cross::Sc2CornCrossing c;
                c.node = n;
                c.particles = fit.layers[0].particles;
                out.push_back(std::move(c));
            }
        return out;
    });
    const std::optional<er::Recording> source = RecordStill(pkb, 1);
    const std::optional<er::Recording> exported = RecordStillExport(m3bytes, 1);
    REQUIRE(source);
    REQUIRE(exported);
    // Each side's births, frame by frame: all of them in the first frames,
    // and as many.
    const auto births = [](const er::Recording& r, std::size_t l, u64& early) {
        u64 total = 0;
        early = 0;
        for (std::size_t f = 0; f < r.frames.size(); ++f) {
            const u64 b = r.frames[f].layers[l].births;
            total += b;
            if (f < 4)
                early += b;
        }
        return total;
    };
    u64 earlyA = 0, earlyB = 0;
    const u64 a = births(*source, DrawnLayer(*source), earlyA);
    const u64 b = births(*exported, DrawnLayer(*exported), earlyB);
    INFO("births: source " << a << " (" << earlyA << " early), export " << b << " (" << earlyB
                           << " early)");
    CHECK(a >= 19);
    CHECK(earlyA == a);
    CHECK(earlyB == b);
    CHECK(std::abs(static_cast<i64>(a) - static_cast<i64>(b)) <= 1);
}

// A spawner's own life ends its births (its `self.invLife`, as the runtime
// ages it): one that dies after its first step is a burst, and one that lives
// two seconds keys its rate to stop then.
TEST_CASE("corn_sc2: a spawner's life ends its births", "[cornsc2]") {
    std::vector<u8> pkb;
    const auto fitted = [&](const std::string& life, const std::string& offset) {
        const corn_sim::Built built = corn_sim::BuildBundle(
            LawProbe("    ShapeType = Sphere;\n    Radius = 0.0;\n",
                     "        internal_411b4b74 = #f32x3(0.0, 0.0, 0.0);\n"
                     "        internal_116a6adc = #f32x3(0.0, 0.0, 0.0);\n",
                     {{"        self.invLife = 0.0;\n"
                       "        internal_285275af = #i32x2(1065353048, 0);\n",
                       "        self.invLife = " + life + ";\n"
                       "        internal_285275af = #i32x2(1065353048, 0);\n"},
                      {"generate(v2, scene.dt * 50.0, 1.0, 0.0, 1.0)",
                       "generate(v2, " + offset + ", 1.0, 0.0, 1.0)"}}),
            "skeleton.cfxb");
        INFO(built.log);
        REQUIRE(built.ok);
        pkb = ReadAll(built.pkb);
        const corn_read::ReadResult read = corn_read::ReadEffect(pkb);
        REQUIRE(read.model);
        corn_fit::FitOptions options;
        options.clips = {{5.0f}};
        return corn_fit::FitEffect(*read.model, options);
    };
    const auto ledgerOf = [](const corn_fit::EffectFit& fit) {
        std::string out;
        for (const corn_fit::LedgerLine& l : fit.ledger)
            out += "\n  " + l.layer + ": " + l.what;
        return out;
    };

    // One birth a step, dead after its first full one: what the runtime
    // births, squirted when that step's births show (B4), then nothing. The
    // event stream's kick at 0 hands the spawner its whole first frame (B2,
    // as the game's EventStream places it), so it lives one step.
    const corn_fit::EffectFit once = fitted("1000.0", "1.0");
    INFO("ledger:" << ledgerOf(once));
    REQUIRE(once.layers.size() == 1);
    const cross::Sc2ParticleSpec& burst = once.layers[0].particles.at(0);
    CHECK(burst.record.emissionRate.initValue == 0.0f);
    CHECK(burst.record.emissionRate.animId == 0u);
    REQUIRE(burst.record.squirtAmount.animId != 0u);
    const wem::SubTrack& squirt = burst.keys.at(burst.record.squirtAmount.animId - 1).at(0).second;
    REQUIRE(squirt.times.size() == 2);
    REQUIRE(squirt.values.size() == 2 * sizeof(u32));
    u32 counts[2] = {};
    std::memcpy(counts, squirt.values.data(), sizeof counts);
    const std::optional<er::Recording> played = RecordStill(pkb, 1);
    REQUIRE(played);
    u64 born = 0;
    u32 bornAt = 0;
    for (std::size_t f = 0; f < played->frames.size(); ++f)
        if (const u64 b = played->frames[f].layers[DrawnLayer(*played)].births; b > 0) {
            bornAt = born == 0 ? static_cast<u32>(f) : bornAt;
            born += b;
        }
    INFO("the runtime births " << born << " from frame " << bornAt);
    CHECK(born == 1u);
    CHECK(std::abs(squirt.times[0] - static_cast<f32>(bornAt + 1) / 30.0f) <= 1e-4f);
    CHECK(counts[0] == born);
    CHECK(counts[1] == 0u);

    // Fifty a second for two seconds: the rate from the frame after its first
    // births show (B4), then nothing, held to the clip's end (StarCraft II
    // wraps a track at its last key).
    const corn_fit::EffectFit two = fitted("0.5", "scene.dt * 50.0");
    INFO("ledger:" << ledgerOf(two));
    REQUIRE(two.layers.size() == 1);
    const cross::Sc2ParticleSpec& stops = two.layers[0].particles.at(0);
    REQUIRE(stops.record.emissionRate.animId != 0u);
    const wem::SubTrack& rate = stops.keys.at(stops.record.emissionRate.animId - 1).at(0).second;
    REQUIRE(rate.times.size() == 4);
    REQUIRE(rate.values.size() == 4 * sizeof(f32));
    f32 values[4] = {};
    std::memcpy(values, rate.values.data(), sizeof values);
    CHECK(rate.interp == wem::Interpolation::Step);
    CHECK(rate.times[0] == 0.0f);
    CHECK(values[0] == 0.0f);
    CHECK(std::abs(rate.times[1] - 4.0f / 30.0f) <= 1.5f / 30.0f);
    CHECK(std::abs(values[1] - 50.0f) <= 2.5f);
    // Its f32 clock reaches 1 on the 61st step, a frame past the two seconds.
    CHECK(std::abs(rate.times[2] - rate.times[1] - 2.0f) <= 1.5f / 30.0f);
    CHECK(values[2] == 0.0f);
    CHECK(rate.times[3] == 5.0f);
    CHECK(values[3] == 0.0f);
}

// Rule A (D§20.1): a colour is fitted where it shows. One that starts white
// while alpha is 0 and is a tent of three keys after fits those keys when
// weighted by alpha; pinned to its start, it cannot.
TEST_CASE("corn_sc2: three keys fit a colour where its alpha shows it", "[cornsc2]") {
    std::vector<f64> at, byAlpha;
    std::vector<corn_dag::Lanes> colour;
    for (u32 i = 0; i <= 40; ++i) {
        const f64 x = i / 40.0;
        at.push_back(x);
        const bool hidden = x < 0.1;
        const f64 tent = x < 0.5 ? 0.2 + 0.4 * (x / 0.5) : 0.6 - 0.4 * ((x - 0.5) / 0.5);
        colour.push_back({hidden ? 1.0 : tent, 0.0, 0.0, 0.0});
        byAlpha.push_back(hidden ? 0.0 : 1.0);
    }
    const corn_fit::Keys3 plain = corn_fit::FitKeys3(at, colour, 1);
    const corn_fit::Keys3 shown = corn_fit::FitKeys3(at, colour, 1, false, &byAlpha);
    INFO("plain " << plain.error << ", weighted " << shown.error << " (start " << shown.start[0]
                  << ", mid " << shown.mid[0] << " at " << shown.midTime << ", end "
                  << shown.end[0] << ")");
    CHECK(plain.error > 0.2);
    CHECK(shown.error < 0.02);
    CHECK(std::abs(shown.mid[0] - 0.6) < 0.02);
    CHECK(std::abs(shown.end[0] - 0.2) < 0.02);
}

// P1.18 (D§14): a node's guide says which clips its effect plays in, its KPPE
// gates what reads it, and what the effect does once plays once.
TEST_CASE("corn_sc2: the guide and KPPE key the births per clip; a one-shot plays once",
          "[cornsc2]") {
    const auto built = [](const std::vector<std::pair<std::string, std::string>>& code) {
        const corn_sim::Built b =
            corn_sim::BuildBundle(LawProbe("    ShapeType = Sphere;\n    Radius = 0.0;\n",
                                           "        internal_411b4b74 = #f32x3(0.0, 0.0, 0.0);\n"
                                           "        internal_116a6adc = #f32x3(0.0, 0.0, 0.0);\n",
                                           code),
                                  "skeleton.cfxb");
        INFO(b.log);
        REQUIRE(b.ok);
        return ReadAll(b.pkb);
    };
    // One particle at the start (a spawner dead after its first step); the
    // skeleton's steady 50 a second; and that rate times the multiplier.
    const std::vector<u8> burst = built({{"        self.invLife = 0.0;\n"
                                          "        internal_285275af = #i32x2(1065353048, 0);\n",
                                          "        self.invLife = 1000.0;\n"
                                          "        internal_285275af = #i32x2(1065353048, 0);\n"},
                                         {"generate(v2, scene.dt * 50.0,", "generate(v2, 1.0,"}});
    const std::vector<u8> steady = built({});
    const std::vector<u8> gated = built(
        {{"generate(v2, scene.dt * 50.0,",
          "generate(v2, scene.dt * 50.0 * Wc3.Attributes.EmissionRateMultiplier,"},
         {"        metaData;\n",
          "        metaData;\n        attrib \"__a_Game.EmissionRateMultiplier\";\n"}});

    struct Seq {
        std::string name;
        u32 start = 0, end = 0;
        bool once = false;
    };
    const auto host = [](const std::vector<Seq>& seqs, const std::string& guide,
                         const mdx::Track<f32>* kppe = nullptr) {
        mdx::Model model = SkeletonHost();
        model.sequences.clear();
        for (const Seq& s : seqs) {
            mdx::Sequence q;
            q.name = s.name;
            q.intervalStart = s.start;
            q.intervalEnd = s.end;
            if (s.once)
                q.flags = mdx::Sequence::Flag::NonLooping;
            model.sequences.push_back(q);
        }
        model.cornEmitters[0].animVisibilityGuide = guide;
        if (kppe != nullptr)
            model.cornEmitters[0].emissionRateTracks = *kppe;
        wem::MdxConverter converter;
        auto imported = converter.fromMdx(model);
        REQUIRE(imported.ok());
        return std::move(*imported.value);
    };
    const auto crossed = [](wem::Document& document, const std::vector<u8>& pkb,
                            wem::Diagnostics& diagnostics) {
        return corn_fit::CrossCorn(
            document,
            [&](const std::string&) { return std::optional<std::vector<u8>>(pkb); },
            diagnostics);
    };
    const auto clipNamed = [](const wem::Document& d, const std::string& name) {
        for (u32 c = 0; c < d.clips.size(); ++c)
            if (d.clips[c].name == name)
                return c;
        return wem::kInvalidIndex;
    };
    // The clips @p animId keys @p spec in.
    const auto keyedIn = [](const cross::Sc2ParticleSpec& spec, u32 animId) {
        std::vector<u32> out;
        if (animId != 0)
            for (const auto& [clip, track] : spec.keys.at(animId - 1))
                out.push_back(clip);
        return out;
    };
    const auto squirtsIn = [&](const cross::Sc2ParticleSpec& spec) {
        return keyedIn(spec, spec.record.squirtAmount.animId);
    };
    // A rate track's value at @p at seconds, held from its last key.
    const auto rateAt = [](const cross::Sc2ParticleSpec& spec, u32 clip, f32 at) {
        f32 v = spec.record.emissionRate.initValue;
        if (spec.record.emissionRate.animId == 0)
            return v;
        for (const auto& [c, track] : spec.keys.at(spec.record.emissionRate.animId - 1))
            if (c == clip)
                for (std::size_t i = 0; i < track.times.size(); ++i)
                    if (track.times[i] <= at + 1e-4f)
                        std::memcpy(&v, track.values.data() + i * sizeof v, sizeof v);
        return v;
    };
    const std::vector<Seq> units = {
        {"Stand", 0, 2000}, {"Walk", 3000, 4000}, {"Death", 5000, 6000, true}};

    SECTION("R4b: a looping first clip of several gains a Birth, its first lap, for the burst") {
        wem::Document d = host(units, "Always=On, Death=Off");
        wem::Diagnostics diagnostics;
        const auto out = crossed(d, burst, diagnostics);
        const u32 birth = clipNamed(d, "Birth");
        REQUIRE(birth != wem::kInvalidIndex);
        CHECK(d.clips.size() == 4);
        CHECK_FALSE(d.clips[birth].looping);
        CHECK(d.clips[birth].duration == d.clips[clipNamed(d, "Stand")].duration);
        CHECK(d.clips[clipNamed(d, "Stand")].looping);
        REQUIRE(out.size() == 1);
        CHECK(squirtsIn(out[0].particles.at(0)) == std::vector<u32>{birth});
    }
    SECTION("R4a: a host's only clip, looping, plays once and holds") {
        wem::Document d = host({{"Stand", 0, 2000}}, "");
        wem::Diagnostics diagnostics;
        const auto out = crossed(d, burst, diagnostics);
        REQUIRE(d.clips.size() == 1);
        CHECK_FALSE(d.clips[0].looping);
        REQUIRE(out.size() == 1);
        CHECK(squirtsIn(out[0].particles.at(0)) == std::vector<u32>{0});
    }
    SECTION("R1: a non-looping Birth carries the burst alone") {
        wem::Document d = host({{"Birth", 0, 1000, true}, {"Stand", 2000, 4000}},
                               "Always=On, Death=Off");
        wem::Diagnostics diagnostics;
        const auto out = crossed(d, burst, diagnostics);
        CHECK(d.clips.size() == 2);
        CHECK(d.clips[clipNamed(d, "Stand")].looping);
        REQUIRE(out.size() == 1);
        CHECK(squirtsIn(out[0].particles.at(0)) == std::vector<u32>{clipNamed(d, "Birth")});
    }
    SECTION("R3: off by default, the burst fires in each clip the guide turns on") {
        wem::Document d = host(units, "Always=Off, Walk=On");
        wem::Diagnostics diagnostics;
        const auto out = crossed(d, burst, diagnostics);
        CHECK(d.clips.size() == 3);
        CHECK(d.clips[clipNamed(d, "Stand")].looping);
        REQUIRE(out.size() == 1);
        CHECK(squirtsIn(out[0].particles.at(0)) == std::vector<u32>{clipNamed(d, "Walk")});
    }
    SECTION("the guide names the clips the game knew, before the export renumbered them") {
        wem::Document d = host({{"Stand 1", 0, 2000}, {"Attack 1", 3000, 4000, true},
                                {"Attack 2", 5000, 6000, true}},
                               "Always=Off, Attack 2=On");
        wem::Diagnostics diagnostics;
        CHECK(RenameSequencesForSc2(d, diagnostics) == 3);
        const auto out = crossed(d, burst, diagnostics);
        REQUIRE(out.size() == 1);
        const std::vector<u32> in = squirtsIn(out[0].particles.at(0));
        REQUIRE(in.size() == 1);
        CHECK(d.clips[in[0]].native.text(kWc3ClipName) == "Attack 2");
        CHECK(d.clips[in[0]].name.starts_with("Attack 0"));
    }
    SECTION("a guide on in no clip crosses nothing, and says so") {
        wem::Document d = host(units, "Always=Off, Spell=On");
        wem::Diagnostics diagnostics;
        CHECK(crossed(d, burst, diagnostics).empty());
        bool said = false;
        for (const wem::Diagnostic& line : diagnostics.all())
            said = said || line.message.find("on in no clip") != std::string::npos;
        CHECK(said);
    }
    SECTION("a steady rate runs on through Walk and stops in Death; no Birth is added") {
        wem::Document d = host(units, "Always=On, Death=Off");
        wem::Diagnostics diagnostics;
        const auto out = crossed(d, steady, diagnostics);
        CHECK(d.clips.size() == 3);
        REQUIRE(out.size() == 1);
        const cross::Sc2ParticleSpec& p = out[0].particles.at(0);
        CHECK(std::abs(rateAt(p, clipNamed(d, "Stand"), 1.0f) - 50.0f) <= 2.5f);
        CHECK(std::abs(rateAt(p, clipNamed(d, "Walk"), 0.0f) - 50.0f) <= 2.5f);
        CHECK(rateAt(p, clipNamed(d, "Death"), 0.5f) == 0.0f);
        // Stand loops and nothing is done once: the rate runs on through it,
        // its first birth and its spawner's birth frames not back each lap.
        CHECK(squirtsIn(p).empty());
        CHECK(std::abs(rateAt(p, clipNamed(d, "Stand"), 0.0f) - 50.0f) <= 2.5f);
    }
    SECTION("a steady rate starts in a Birth that plays once: its first birth there") {
        wem::Document d = host({{"Birth", 0, 1000, true}, {"Stand", 2000, 4000}}, "");
        wem::Diagnostics diagnostics;
        const auto out = crossed(d, steady, diagnostics);
        REQUIRE(out.size() == 1);
        const cross::Sc2ParticleSpec& p = out[0].particles.at(0);
        CHECK(squirtsIn(p) == std::vector<u32>{clipNamed(d, "Birth")});
        CHECK(std::abs(rateAt(p, clipNamed(d, "Stand"), 0.0f) - 50.0f) <= 2.5f);
    }
    SECTION("KPPE steps the rate that reads it, and only that one") {
        mdx::Track<f32> kppe;
        kppe.isUsed = true;
        kppe.interpolationType = mdx::InterpolationType::None;
        kppe.keyCount = 2;
        kppe.timestamps = {0, 1000};
        kppe.keys_data = {1.0f, 0.0f};
        const std::vector<Seq> two = {{"Stand", 0, 2000}, {"Walk", 3000, 4000}};
        for (const bool reads : {true, false}) {
            INFO("reads the multiplier: " << reads);
            wem::Document d = host(two, "", &kppe);
            wem::Diagnostics diagnostics;
            const auto out = crossed(d, reads ? gated : steady, diagnostics);
            REQUIRE(out.size() == 1);
            const cross::Sc2ParticleSpec& p = out[0].particles.at(0);
            const u32 stand = clipNamed(d, "Stand"), walk = clipNamed(d, "Walk");
            CHECK(std::abs(rateAt(p, stand, 0.5f) - 50.0f) <= 2.5f);
            // Off from 1 s in Stand; Walk keys none, so it reads 1.
            if (reads)
                CHECK(rateAt(p, stand, 1.5f) == 0.0f);
            else
                CHECK(std::abs(rateAt(p, stand, 1.5f) - 50.0f) <= 2.5f);
            CHECK(std::abs(rateAt(p, walk, 0.5f) - 50.0f) <= 2.5f);
        }
    }
}

// A probe of the frames a model's CORN nodes stand in once staged for the
// export: WDX_TEST_CORN_FRAMES_MODEL=<Warcraft III path> (Reforged art). Each
// node's rest rotation and, through its first clip, its z axis and how far it
// turns from the rest: what a record kept in the world's axes undoes.
TEST_CASE("corn_sc2: a model's CORN frames as the export stages them", "[.corn-frames]") {
    const char* path = std::getenv("WDX_TEST_CORN_FRAMES_MODEL");
    if (path == nullptr)
        SKIP("WDX_TEST_CORN_FRAMES_MODEL names the model");
    io::FileContentProvider provider;
    provider.SetGame(ProductId::Wc3);
    provider.SetInstallPath(provider.GamePath(ProductId::Wc3));
    if (!provider.HasCasc())
        SKIP("no Warcraft III storage");
    provider.SetArtTier(Wc3ArtTier::Reforged);
    const std::optional<std::vector<u8>> bytes = provider.ReadFile(path);
    REQUIRE(bytes);
    mdx::Parser parser(mdx::Parser::UpgradeMode::PreserveOriginal);
    const mdx::Model host = parser.parse(std::span<const u8>(*bytes));
    const auto show = [](const Quaternion& q) {
        const Matrix44f m = Matrix44f::rotation(q);
        char line[160];
        std::snprintf(line, sizeof(line), "q (%.3f %.3f %.3f %.3f) z (%.2f %.2f %.2f)", q.x, q.y,
                      q.z, q.w, m.data[0][2], m.data[1][2], m.data[2][2]);
        return std::string(line);
    };
    ExportHost(host, [&](const wem::Document& staged) {
        const wem::Animator animator(staged, 0);
        wem::Mix still;
        still.globals = false;
        wem::Pose rest;
        animator.evaluate(still, rest);
        const wem::ClipPose pose(staged, 0, 0);
        std::printf("[corn-frames] clip 0: %s\n", staged.clips[0].name.c_str());
        const auto& nodes = staged.models[0].nodes.nodes;
        for (u32 n = 0; n < nodes.size(); ++n) {
            if (nodes[n].kind != wem::NodeKind::Wc3CornEmitter)
                continue;
            const Quaternion r = wem::FromMatrix(rest.frame[n]).rotation;
            std::printf("[corn-frames] %s rest %s\n", nodes[n].name.c_str(), show(r).c_str());
            for (const f32 t : {0.0f, 0.5f, 1.0f, 1.5f, 2.0f, 2.5f, 3.0f}) {
                const Quaternion q = wem::FromMatrix(pose.frame(n, t)).rotation;
                const f32 d = std::min(1.0f, std::abs(q.x * r.x + q.y * r.y + q.z * r.z + q.w * r.w));
                std::printf("[corn-frames]   %.1f s %s, %.0f deg from the rest\n", t,
                            show(q).c_str(), 2.0f * std::acos(d) * 180.0f / std::numbers::pi_v<f32>);
            }
        }
        return std::vector<cross::Sc2CornCrossing>{};
    });
}

// An exported model's PAR_: WDX_TEST_CORN_FRAMES_M3=<file.m3>. Each record's
// bone, its cone's yaw and pitch, and their keys in the first sequence, with
// whether its bone keys a rotation there.
TEST_CASE("corn_sc2: an exported model's PAR_ cones", "[.corn-frames]") {
    const char* path = std::getenv("WDX_TEST_CORN_FRAMES_M3");
    if (path == nullptr)
        SKIP("WDX_TEST_CORN_FRAMES_M3 names the file");
    const std::vector<u8> bytes = ReadAll(path);
    REQUIRE(!bytes.empty());
    const m3::Model read = m3::Parser().parse(std::span<const u8>(bytes));
    REQUIRE(!read.sequences.empty());
    const u32 stc = read.animationGroups.at(0).subtrackIndices.at(0);
    const m3::SubTrackContainer& container = read.subTrackCollections.at(stc);
    // The keys of @p animId in the first sequence, when it holds a scalar block.
    const auto keys = [&](u32 animId) {
        std::string out;
        for (std::size_t j = 0; j < container.animIds.size() && animId != 0; ++j) {
            if (container.animIds[j] != animId)
                continue;
            const u32 word = container.animRefs[j];
            if ((word >> 16) == 5) {
                const auto& block = container.sdr3.at(word & 0xFFFF);
                for (std::size_t k = 0; k < block.keys.size() && k < 8; ++k)
                    out += " " + std::to_string(block.timestamps[k]) + ":" +
                           std::to_string(block.keys[k]);
            } else {
                out += " (slot " + std::to_string(word >> 16) + ")";
            }
        }
        return out.empty() ? std::string(" none") : out;
    };
    const auto keyed = [&](u32 animId) {
        for (std::size_t j = 0; j < container.animIds.size(); ++j)
            if (animId != 0 && container.animIds[j] == animId)
                return true;
        return false;
    };
    std::printf("[corn-frames] %s, sequence 0: %s\n", path, read.sequences[0].name.c_str());
    for (const m3::ParticleEmitter& p : read.particleEmitters) {
        const m3::Bone& bone = read.bones.at(p.boneIndex);
        std::printf("[corn-frames] %s: velocity %u, yaw %.2f pitch %.2f, gravity %.2f, "
                    "bone rotation keyed %d\n  yaw keys%s\n  pitch keys%s\n  rate %.2f keys%s\n",
                    bone.name.c_str(), p.velocityType, p.initialYaw.initValue,
                    p.initialPitch.initValue, p.gravity, keyed(bone.rotation.animId) ? 1 : 0,
                    keys(p.initialYaw.animId).c_str(), keys(p.initialPitch.animId).c_str(),
                    p.emissionRate.initValue, keys(p.emissionRate.animId).c_str());
    }
}

// A probe of when an exported model's PAR_ are born (P1.18):
// WDX_TEST_CORN_BIRTHS_M3=<.m3>. Each sequence, whether it loops, and each
// record's squirt and rate keys in it.
TEST_CASE("corn_sc2: an exported model's births per sequence", "[.corn-frames]") {
    const char* path = std::getenv("WDX_TEST_CORN_BIRTHS_M3");
    if (path == nullptr)
        SKIP("WDX_TEST_CORN_BIRTHS_M3 names the file");
    const std::vector<u8> bytes = ReadAll(path);
    REQUIRE(!bytes.empty());
    const m3::Model read = m3::Parser().parse(std::span<const u8>(bytes));
    for (std::size_t s = 0; s < read.sequences.size() && s < read.animationGroups.size(); ++s) {
        const m3::Sequence& seq = read.sequences[s];
        std::printf("[corn-births] %s %s, %u ms\n", seq.name.c_str(),
                    m3::hasFlag(seq.flags, m3::SequenceFlag::NotLooping) ? "once" : "loops",
                    seq.endFrame - seq.startFrame);
        // @p animId's keys in the sequence: `slot` 7 counts (sds6), 5 scalars.
        const auto keys = [&](u32 animId) {
            std::string out;
            for (const u32 stc : read.animationGroups[s].subtrackIndices) {
                const m3::SubTrackContainer& c = read.subTrackCollections.at(stc);
                for (std::size_t j = 0; j < c.animIds.size() && animId != 0; ++j) {
                    if (c.animIds[j] != animId)
                        continue;
                    const u32 word = c.animRefs[j];
                    char key[48];
                    if ((word >> 16) == 7)
                        for (std::size_t k = 0; k < c.sds6.at(word & 0xFFFF).keys.size(); ++k) {
                            const auto& b = c.sds6.at(word & 0xFFFF);
                            std::snprintf(key, sizeof key, " %d:%d", b.timestamps[k],
                                          static_cast<int>(b.keys[k]));
                            out += key;
                        }
                    else if ((word >> 16) == 5)
                        for (std::size_t k = 0; k < c.sdr3.at(word & 0xFFFF).keys.size(); ++k) {
                            const auto& b = c.sdr3.at(word & 0xFFFF);
                            std::snprintf(key, sizeof key, " %d:%.1f", b.timestamps[k],
                                          static_cast<f64>(b.keys[k]));
                            out += key;
                        }
                }
            }
            return out.empty() ? std::string(" -") : out;
        };
        for (std::size_t p = 0; p < read.particleEmitters.size(); ++p) {
            const m3::ParticleEmitter& e = read.particleEmitters[p];
            std::printf("[corn-births]   PAR_%zu %s: squirts%s | rate %.1f%s\n", p,
                        read.bones.at(e.boneIndex).name.c_str(), keys(e.squirtAmount.animId).c_str(),
                        e.emissionRate.initValue, keys(e.emissionRate.animId).c_str());
        }
    }
}

// ---------------------------------------------------------------------------
// The P1 gate's held-out sample (plan §3): hosts whose every drawn layer
// crosses, drawn with a fixed seed from the fit census's hosts
// (`WDX_TEST_CORN_FIT_HOSTS_OUT` of corn_sc2_read_test's `[.corn-fit-census]`).
// Each effect is fitted, written on the skeleton host and recorded in both
// runtimes, the source moving and turning; each drawn layer is judged as a
// carrier's is, beside the noise floor (the source under another seed).
// ---------------------------------------------------------------------------

namespace {

struct SweepHost {
    std::string tier, host;
    std::vector<std::string> effects;
};

/// The census's hosts whose every node crosses every drawn layer.
std::vector<SweepHost> CoveredHosts(const std::string& path) {
    std::vector<SweepHost> out;
    std::ifstream in(path, std::ios::binary);
    const auto field = [](const std::string& line, std::size_t from, const std::string& key) {
        const std::size_t at = line.find("\"" + key + "\":", from);
        if (at == std::string::npos)
            return std::string();
        const std::size_t v = at + key.size() + 3;
        if (line[v] == '"') {
            const std::size_t end = line.find('"', v + 1);
            return line.substr(v + 1, end - v - 1);
        }
        const std::size_t end = line.find_first_of(",}", v);
        return line.substr(v, end - v);
    };
    for (std::string line; std::getline(in, line);) {
        SweepHost h;
        h.tier = field(line, 0, "tier");
        h.host = field(line, 0, "host");
        bool covered = true, any = false;
        for (std::size_t at = line.find("\"effect\":"); at != std::string::npos;
             at = line.find("\"effect\":", at + 1)) {
            const std::string effect = field(line, at, "effect");
            const std::string drawn = field(line, at, "drawn");
            const std::string crossed = field(line, at, "crossed");
            covered = covered && !drawn.empty() && drawn == crossed;
            any = any || (!drawn.empty() && drawn != "0");
            if (std::find(h.effects.begin(), h.effects.end(), effect) == h.effects.end())
                h.effects.push_back(effect);
        }
        if (covered && any && !h.host.empty())
            out.push_back(std::move(h));
    }
    return out;
}

/// Runs of one effect under several seeds as one: each frame's particles side
/// by side, ids apart, births summed.
er::Recording Pooled(const std::vector<er::Recording>& runs) {
    er::Recording out = runs.front();
    for (std::size_t k = 1; k < runs.size(); ++k)
        for (std::size_t f = 0; f < out.frames.size() && f < runs[k].frames.size(); ++f)
            for (std::size_t l = 0; l < out.frames[f].layers.size(); ++l) {
                er::LayerFrame& to = out.frames[f].layers[l];
                const er::LayerFrame& from = runs[k].frames[f].layers.at(l);
                to.births += from.births;
                for (er::Particle p : from.particles) {
                    p.id += static_cast<u64>(k) << 48;
                    to.particles.push_back(p);
                }
            }
    return out;
}

/// @p layers of @p r as one layer: a layer's records, drawn apart.
er::Recording MergedLayers(const er::Recording& r, const std::vector<std::size_t>& layers) {
    er::Recording out;
    out.dt = r.dt;
    out.layers.push_back(layers.empty() ? er::LayerInfo{} : r.layers.at(layers.front()));
    for (const er::Frame& f : r.frames) {
        er::Frame g;
        g.time = f.time;
        g.emitter = f.emitter;
        g.layers.resize(1);
        for (const std::size_t l : layers) {
            g.layers[0].births += f.layers.at(l).births;
            for (er::Particle p : f.layers.at(l).particles) {
                p.id += static_cast<u64>(l) << 40;
                g.layers[0].particles.push_back(p);
            }
        }
        out.frames.push_back(std::move(g));
    }
    return out;
}

/// A colour lane as an additive layer shows it (D§20.1): times its alpha and
/// its quad's area (the fit may move alpha's excess into the colour's gain:
/// the product is what draws). @p srgb encodes a linear recording first.
er::LifeCurve ShownOverLife(const er::Recording& r, std::size_t layer, u32 lane, bool srgb) {
    std::vector<f64> lr, v, w;
    for (const er::Particle* p : er::AllSeen(r, layer)) {
        const auto& c = (*p)[er::Stream::Color];
        const f64 size = (*p)[er::Stream::Size][0];
        lr.push_back(p->lifeRatio);
        v.push_back((srgb ? EncodeSrgb(c[lane]) * EncodeSrgb(c[3]) : f64(c[lane]) * c[3]) * size *
                    size);
        w.push_back(1.0);
    }
    return er::BinByLife(lr, v, w, 20);
}

/// The rise as the recorder's camera sees it: each particle's offset up the
/// picture from the node, in world units at the node's depth. A push along
/// the ray to the camera (D§9.7) does not move it.
er::LifeCurve ScreenRiseOverLife(const er::Recording& r, std::size_t layer, f64 pivot) {
    using V = std::array<f64, 3>;
    const auto dot = [](const V& a, const V& b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; };
    const auto unit = [&](V v) {
        const f64 l = std::sqrt(dot(v, v));
        for (f64& x : v)
            x /= l;
        return v;
    };
    const V eye{er::kRecordEye[0], er::kRecordEye[1], er::kRecordEye[2]};
    const V forward = unit({-eye[0], -eye[1], -eye[2]});
    const V right = unit({forward[1], -forward[0], 0.0}); // forward × z
    const V up{right[1] * forward[2] - right[2] * forward[1],
               right[2] * forward[0] - right[0] * forward[2],
               right[0] * forward[1] - right[1] * forward[0]};
    std::vector<f64> lr, v, w;
    for (const er::Frame& f : r.frames) {
        const V node{f.emitter[0][3] - eye[0], f.emitter[1][3] - eye[1], f.emitter[2][3] - eye[2]};
        const f64 depth = dot(node, forward);
        for (const er::Particle& p : f.layers[layer].particles) {
            const auto& x = p[er::Stream::Position];
            const V at{x[0] - eye[0], x[1] - eye[1], x[2] - pivot - eye[2]};
            lr.push_back(p.lifeRatio);
            v.push_back((dot(at, up) / dot(at, forward) - dot(node, up) / depth) * depth);
            w.push_back(1.0);
        }
    }
    return er::BinByLife(lr, v, w, 20);
}

/// One layer's metrics, source layer @p a of @p s against layer 0 of @p c,
/// as a carrier's (`JudgeCarrier`): Rule A on the births, the curves over life
/// and the rise, Rule B on the lifetimes; an immortal layer's values over
/// time, quantile for quantile, past its intro. Each is (distance, threshold).
/// An additive layer is judged on what it shows, each colour lane times its
/// alpha, both encoded.
std::map<std::string, std::pair<f64, f64>> LayerMetrics(const er::Recording& s, std::size_t a,
                                                       const er::Recording& c, bool sc2,
                                                       bool additive, bool nudged) {
    std::map<std::string, std::pair<f64, f64>> m;
    const std::vector<f64> lives = er::Lifetimes(s, a);
    if (lives.empty()) {
        constexpr u32 kFrom = 120;
        const auto gap = [&](er::Stream st, u32 lane, bool srgb, f64 peak = 1e-6) {
            const std::vector<f64> va = ValuesOverTime(s, a, st, lane, kFrom, srgb);
            const std::vector<f64> vb = ValuesOverTime(c, 0, st, lane, kFrom, srgb && !sc2);
            for (const f64 x : va)
                peak = std::max(peak, std::abs(x));
            if (sc2 && std::getenv("WDX_TEST_CORN_SWEEP_SHOW") != nullptr && !va.empty() &&
                !vb.empty())
                std::printf("[corn-sweep]       stream %u.%u: source %.3f %.3f %.3f, export %.3f "
                            "%.3f %.3f\n",
                            static_cast<u32>(st), lane, va.front(), va[va.size() / 2], va.back(),
                            vb.front(), vb[vb.size() / 2], vb.back());
            return QuantileGap(va, vb, peak);
        };
        // What an additive layer shows: each lane times its alpha.
        const auto shown = [&](const er::Recording& r, std::size_t l, u32 lane, bool srgb) {
            std::vector<f64> v;
            for (std::size_t f = kFrom; f < r.frames.size(); ++f)
                for (const er::Particle& p : r.frames[f].layers[l].particles) {
                    const auto& col = p[er::Stream::Color];
                    v.push_back(srgb ? EncodeSrgb(col[lane]) * EncodeSrgb(col[3])
                                     : f64(col[lane]) * col[3]);
                }
            std::sort(v.begin(), v.end());
            return v;
        };
        m["size"] = {gap(er::Stream::Size, 0, false), 0.1};
        // Each colour lane over the brightest lane's peak.
        f64 rgbPeak = 1e-6;
        for (u32 k = 0; k < 3; ++k)
            for (const f64 x : additive ? shown(s, a, k, true)
                                        : ValuesOverTime(s, a, er::Stream::Color, k, kFrom, true))
                rgbPeak = std::max(rgbPeak, std::abs(x));
        for (u32 k = 0; k < 3; ++k) {
            if (!additive) {
                m[std::string("colour ") + "rgb"[k]] = {gap(er::Stream::Color, k, true, rgbPeak),
                                                        0.1};
                continue;
            }
            const std::vector<f64> va = shown(s, a, k, true), vb = shown(c, 0, k, !sc2);
            const f64 peak = rgbPeak;
            if (sc2 && std::getenv("WDX_TEST_CORN_SWEEP_SHOW") != nullptr && !va.empty() &&
                !vb.empty())
                std::printf("[corn-sweep]       shown %c: source %.3f %.3f %.3f, export %.3f %.3f "
                            "%.3f\n",
                            "rgb"[k], va.front(), va[va.size() / 2], va.back(), vb.front(),
                            vb[vb.size() / 2], vb.back());
            m[std::string("colour ") + "rgb"[k]] = {QuantileGap(va, vb, peak), 0.1};
        }
        if (!additive)
            m["alpha"] = {gap(er::Stream::Color, 3, false), 0.1};
        return m;
    }
    // Cumulative births, each frame against the other side's nearest within
    // two frames (a sixty-sixth of a second no one sees), over the total.
    const auto cumulative = [](const std::vector<u32>& v) {
        std::vector<f64> out;
        f64 sum = 0.0;
        for (const u32 x : v)
            out.push_back(sum += x);
        return out;
    };
    const std::vector<f64> ca = cumulative(s.BirthsPerFrame(a)), cb = cumulative(c.BirthsPerFrame(0));
    f64 birthGap = 0.0;
    for (std::size_t f = 0; f < ca.size() && !cb.empty(); ++f) {
        f64 best = 1e300;
        for (int d = -2; d <= 2; ++d) {
            // None born before the first frame.
            const i64 g = static_cast<i64>(f) + d;
            const f64 other =
                g < 0 ? 0.0 : cb[static_cast<std::size_t>(std::min<i64>(g, cb.size() - 1))];
            best = std::min(best, std::abs(ca[f] - other));
        }
        birthGap = std::max(birthGap, best);
    }
    m["births"] = {birthGap / static_cast<f64>(std::max<u64>(1, s.Births(a))), 0.1};
    const auto quantised = [](std::vector<f64> v) {
        for (f64& x : v)
            x = std::round(x * 1e4) / 1e4;
        return v;
    };
    const f64 n = static_cast<f64>(std::min(s.Births(a), c.Births(0)));
    m["lifetime KS"] = {er::KsDistance(quantised(lives), quantised(er::Lifetimes(c, 0))),
                        er::RuleBCritical(n)};
    // WDX_TEST_CORN_SWEEP_SHOW: a curve's bins, source over export.
    const auto show = [&](const char* name, const er::LifeCurve& x, const er::LifeCurve& y) {
        if (!sc2 || std::getenv("WDX_TEST_CORN_SWEEP_SHOW") == nullptr)
            return;
        for (const er::LifeCurve* curve : {&x, &y}) {
            std::string line = std::string("[corn-sweep]       ") + name + ":";
            for (const f64 v : curve->mean) {
                char cell[16];
                std::snprintf(cell, sizeof(cell), " %.3g", v);
                line += cell;
            }
            std::printf("%s\n", line.c_str());
        }
    };
    show("size", LaneOverLife(s, a, er::Stream::Size, 0, false),
         LaneOverLife(c, 0, er::Stream::Size, 0, false));
    // A layer pushed toward the camera (dropped, D§9.7) rises as the camera
    // sees it, where the push does not move it.
    const auto rise = [&](const er::Recording& r, std::size_t l, f64 pivot) {
        return nudged ? ScreenRiseOverLife(r, l, pivot) : RiseOverLife(r, l, pivot);
    };
    show(nudged ? "rise on screen" : "rise", rise(s, a, 0.0), rise(c, 0, sc2 ? kPivotZ : 0.0));
    for (u32 k = 0; k < 4; ++k) {
        const std::string name = std::string("colour ") + "rgba"[k] + (additive ? " shown" : "");
        if (additive && k == 3)
            break;
        show(name.c_str(),
             additive ? ShownOverLife(s, a, k, true) : LaneOverLife(s, a, er::Stream::Color, k, k < 3),
             additive ? ShownOverLife(c, 0, k, !sc2)
                      : LaneOverLife(c, 0, er::Stream::Color, k, k < 3 && !sc2));
    }
    // Rule A as D§20.1 states it: an additive layer's rgb·α·area; a blended
    // one's α, and its rgb weighted by α; size weighted by α.
    m["size"] = {er::RuleAError(LaneOverLife(s, a, er::Stream::Size, 0, false, true),
                                LaneOverLife(c, 0, er::Stream::Size, 0, false, true)),
                 0.1};
    // Each colour lane over the brightest lane's peak: a lane near black
    // does not show.
    const auto sourceColour = [&](u32 k) {
        return additive ? ShownOverLife(s, a, k, true) : LaneOverLife(s, a, er::Stream::Color, k, true, true);
    };
    f64 rgbPeak = 0.0;
    for (u32 k = 0; k < 3; ++k)
        rgbPeak = std::max(rgbPeak, er::Peak(sourceColour(k)));
    for (u32 k = 0; k < 3; ++k)
        m[std::string("colour ") + "rgb"[k]] = {
            er::RuleAError(sourceColour(k),
                           additive ? ShownOverLife(c, 0, k, !sc2)
                                    : LaneOverLife(c, 0, er::Stream::Color, k, !sc2, true),
                           rgbPeak),
            0.1};
    if (!additive)
        m["alpha"] = {er::RuleAError(LaneOverLife(s, a, er::Stream::Color, 3, false),
                                     LaneOverLife(c, 0, er::Stream::Color, 3, false)),
                      0.1};
    m["rise"] = {RiseError(rise(s, a, 0.0), rise(c, 0, sc2 ? kPivotZ : 0.0),
                           LaneOverLife(s, a, er::Stream::Size, 0, false)),
                 0.1};
    return m;
}

} // namespace

TEST_CASE("corn_sc2: the held-out sample through G3", "[.corn-sc2-sweep]") {
    const char* hostsPath = std::getenv("WDX_TEST_CORN_SWEEP_HOSTS");
    if (hostsPath == nullptr)
        SKIP("WDX_TEST_CORN_SWEEP_HOSTS names the census's hosts (WDX_TEST_CORN_FIT_HOSTS_OUT)");
    std::vector<SweepHost> hosts = CoveredHosts(hostsPath);
    REQUIRE_FALSE(hosts.empty());
    // The sample: a fixed draw of 30 (WDX_TEST_CORN_SWEEP_COUNT; 0 for every
    // covered host).
    std::size_t count = 30;
    if (const char* c = std::getenv("WDX_TEST_CORN_SWEEP_COUNT"))
        count = static_cast<std::size_t>(std::strtoul(c, nullptr, 10));
    std::mt19937_64 draw(0x5EED2026ull);
    std::shuffle(hosts.begin(), hosts.end(), draw);
    if (count != 0 && hosts.size() > count)
        hosts.resize(count);
    std::printf("[corn-sweep] %zu hosts\n", hosts.size());

    struct Judged {
        u32 layers = 0, passed = 0, unmeasured = 0;
        std::vector<std::string> lines;
        std::string note;
    };
    std::map<std::size_t, Judged> byEffect;
    const auto judgeEffect = [&](const std::string& tierLabel, const std::string& effect,
                                 const std::vector<u8>& pkb) {
        Judged j;
        const corn_read::ReadResult read = corn_read::ReadEffect(pkb);
        if (!read.model) {
            j.note = "not read: " + read.error;
            return j;
        }
        corn_fit::FitOptions options;
        options.clips = {{30.0f}};
        const corn_fit::EffectFit fit = corn_fit::FitEffect(*read.model, options);
        std::vector<cross::Sc2ParticleSpec> records;
        std::vector<std::size_t> recordLayer;
        for (std::size_t l = 0; l < fit.layers.size(); ++l)
            for (const cross::Sc2ParticleSpec& p : fit.layers[l].particles) {
                records.push_back(p);
                recordLayer.push_back(l);
            }
        mdx::Model host = SkeletonHost();
        host.cornEmitters[0].path = "sweep.pkb";
        const std::vector<u8> m3bytes = ExportHost(host, [&](const wem::Document& staged) {
            std::vector<cross::Sc2CornCrossing> out;
            for (u32 n = 0; n < staged.models[0].nodes.size(); ++n)
                if (staged.models[0].nodes.nodes[n].kind == wem::NodeKind::Wc3CornEmitter) {
                    cross::Sc2CornCrossing c;
                    c.node = n;
                    c.particles = records;
                    out.push_back(std::move(c));
                }
            return out;
        });
        // WDX_TEST_CORN_SWEEP_M3_DIR=<dir>: each effect's written model.
        if (const char* dir = std::getenv("WDX_TEST_CORN_SWEEP_M3_DIR")) {
            std::string name = tierLabel + "_" + effect;
            for (char& ch : name)
                ch = (ch == '/' || ch == ':') ? '_' : ch;
            WriteFile(std::filesystem::path(dir) / (name + ".m3"), m3bytes);
        }
        // Several seeds, pooled, until the sparsest drawn layer holds 500
        // particles (D§3.2), at most six; the floor under seeds of its own.
        std::optional<er::Recording> source = RecordSource(pkb, 1);
        if (!source) {
            j.note = "not recorded";
            return j;
        }
        u64 fewest = 500;
        for (std::size_t l = 0; l < source->layers.size(); ++l)
            if (source->layers[l].drawn && source->Births(l) > 0)
                fewest = std::min(fewest, source->Births(l));
        u64 most = 6;
        if (const char* cap = std::getenv("WDX_TEST_CORN_SWEEP_RUNS"))
            most = std::max<u64>(1, std::strtoul(cap, nullptr, 10));
        const u32 runs = static_cast<u32>(std::min<u64>(most, (500 + fewest - 1) / fewest));
        std::vector<er::Recording> sources{*source}, agains, exports;
        for (u32 k = 0; k < runs; ++k) {
            std::optional<er::Recording> s = k == 0 ? source : RecordSource(pkb, 1 + k);
            std::optional<er::Recording> f = RecordSource(pkb, 101 + k);
            std::optional<er::Recording> e = RecordExport(m3bytes, 1 + k);
            if (!s || !f || !e) {
                j.note = "not recorded";
                return j;
            }
            if (k > 0)
                sources.push_back(std::move(*s));
            agains.push_back(std::move(*f));
            exports.push_back(std::move(*e));
        }
        source = Pooled(sources);
        const std::optional<er::Recording> again = Pooled(agains);
        const std::optional<er::Recording> exported = Pooled(exports);
        // Each crossed layer's source layer: the fit and the effect keep one
        // order, so the next drawn layer of its name; the recording's layers
        // are the effect's.
        const std::vector<corn_read::Layer>& effectLayers = read.model->layers;
        std::vector<std::size_t> drawnLayers;
        std::size_t next = 0, drawn = 0;
        for (const corn_read::Layer& el : effectLayers)
            drawn += el.Drawn() ? 1 : 0;
        for (const corn_fit::LayerFit& lf : fit.layers) {
            while (next < effectLayers.size() &&
                   !(effectLayers[next].Drawn() && effectLayers[next].name == lf.layer))
                ++next;
            drawnLayers.push_back(next++);
        }
        if (exported->layers.size() != records.size() || drawnLayers.empty() ||
            source->layers.size() != effectLayers.size() ||
            drawnLayers.back() >= source->layers.size()) {
            j.note = "its layers do not match the recording's";
            return j;
        }
        if (fit.layers.size() != drawn)
            j.note = "the fit crosses " + std::to_string(fit.layers.size()) + " of " +
                     std::to_string(drawn) + " drawn layers";
        for (std::size_t l = 0; l < fit.layers.size(); ++l) {
            const std::size_t a = drawnLayers[l];
            std::vector<std::size_t> mine;
            bool additive = false;
            for (std::size_t r = 0; r < records.size(); ++r)
                if (recordLayer[r] == l) {
                    mine.push_back(r);
                    additive = additive || records[r].look.blend == m3::BlendMode::AlphaAdd;
                }
            // The recording keeps the first renderer's streams; each billboard
            // is a record set of its own, the first billboard's first.
            std::size_t billboards = 0;
            for (const corn_read::Renderer& rd : effectLayers[a].renderers)
                billboards += rd.enabled && rd.cls == corn_read::RendererClass::Billboard ? 1 : 0;
            if (billboards > 1 && mine.size() % billboards == 0)
                mine.resize(mine.size() / billboards);
            const er::Recording merged = MergedLayers(*exported, mine);
            if (std::getenv("WDX_TEST_CORN_SWEEP_SHOW") != nullptr) {
                // Each stream as the fit reads it.
                corn_dag::ClassifyOptions classify;
                classify.persist = classify.emitterAtRest = classify.calm = true;
                const corn_dag::LayerReading layerReading =
                    corn_dag::Classify(*read.model, effectLayers[a], classify);
                // The sampled births' velocity, its mean and its speed's, and
                // the record's law.
                if (const auto& m = layerReading.motion; m.seeded > 0) {
                    std::array<f64, 3> mean{}, unit{};
                    f64 speed = 0.0, square = 0.0, down = 0.0;
                    const f64 n = static_cast<f64>(m.seeded);
                    for (std::size_t i = 0; i < m.seeded && i < m.birthVelocities.size(); ++i) {
                        const auto& v = m.birthVelocities[i];
                        const f64 s = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
                        for (int k = 0; k < 3; ++k) {
                            mean[k] += v[k] / n;
                            unit[k] += s > 0.0 ? v[k] / s / n : 0.0;
                        }
                        speed += s / n;
                        square += s * s / n;
                        down += v[2] < 0.0 ? 1.0 / n : 0.0;
                    }
                    char line[256];
                    std::snprintf(line, sizeof(line),
                                  "    velocity, source: mean (%.3f %.3f %.3f), speed %.3f ± %.3f, "
                                  "direction (%.3f %.3f %.3f), %.2f downward",
                                  mean[0], mean[1], mean[2], speed,
                                  std::sqrt(std::max(0.0, square - speed * speed)), unit[0],
                                  unit[1], unit[2], down);
                    j.lines.push_back(line);
                    const auto meanLife = [](const std::vector<f64>& lives) {
                        f64 sum = 0.0;
                        for (const f64 x : lives)
                            sum += x / static_cast<f64>(std::max<std::size_t>(1, lives.size()));
                        return sum;
                    };
                    std::snprintf(line, sizeof(line),
                                  "    lifetime: source %.3f s, export %.3f s; gravity %.3f, "
                                  "drag %.3f",
                                  meanLife(er::Lifetimes(*source, a)),
                                  meanLife(er::Lifetimes(merged, 0)), m.gravity[2], m.drag);
                    j.lines.push_back(line);
                    for (const std::size_t r : mine) {
                        const m3::ParticleEmitter& e = records[r].record;
                        std::snprintf(line, sizeof(line),
                                      "    velocity, record: type %u, yaw %.3f pitch %.3f, spread "
                                      "%.3f x %.3f, speed %.3f..%.3f, gravity %.3f, drag %.3f",
                                      static_cast<u32>(e.velocityType), e.initialYaw.initValue,
                                      e.initialPitch.initValue, e.initialHorizontal.initValue,
                                      e.initialVertical.initValue, e.initialSpeed.initValue,
                                      e.initialSpeedRandom.initValue, e.gravity, e.drag);
                        j.lines.push_back(line);
                        if ((e.flags & m3::ParticleFlag::CollideTerrain) != m3::ParticleFlag::None) {
                            std::snprintf(line, sizeof(line),
                                          "    collision, record: bounce %.3f, friction %.3f, "
                                          "dies on hit %u",
                                          e.bounce, e.friction, e.collisionDieBounce);
                            j.lines.push_back(line);
                        }
                        const auto rgba = [](const m3::ColorBGRA& c) {
                            char t[24];
                            std::snprintf(t, sizeof(t), "%u %u %u %u", c.r, c.g, c.b, c.a);
                            return std::string(t);
                        };
                        std::snprintf(line, sizeof(line),
                                      "    colour, record: %s | %s | %s, mid %.3f (alpha %.3f), "
                                      "hold %.3f (alpha %.3f), smoothing %u",
                                      rgba(e.colorStart.initValue).c_str(),
                                      rgba(e.colorMid.initValue).c_str(),
                                      rgba(e.colorEnd.initValue).c_str(), e.colorMidTime,
                                      e.alphaMidTime, e.colorMidHoldTime, e.alphaMidHoldTime,
                                      static_cast<u32>(e.colorSmoothing));
                        j.lines.push_back(line);
                    }
                }
                // What spawns the layer: each event, and the layer kicking it.
                {
                    std::string line = "    spawned by:";
                    for (const i32 e : effectLayers[a].parentEvents) {
                        if (e < 0 || static_cast<std::size_t>(e) >= read.model->eventSlots.size())
                            continue;
                        const corn_read::EventSlot& slot = read.model->eventSlots[e];
                        line += " " + slot.name + " of " +
                                (slot.parentLayer < 0 ? std::string("the root")
                                                      : effectLayers[slot.parentLayer].name);
                    }
                    j.lines.push_back(line);
                }
                // Each record's births as the fit keys them.
                for (const corn_fit::Births& b : fit.layers[l].births) {
                    std::string line = "    births, record: rate " + std::to_string(b.rate) +
                                       ", delay " + std::to_string(b.delay) + ", weight " +
                                       std::to_string(b.weight) + ", squirts";
                    for (const auto& [at, n] : b.squirts)
                        line += " " + std::to_string(n) + "@" + std::to_string(at);
                    j.lines.push_back(line);
                }
                for (const corn_dag::StreamReading& st : layerReading.streams) {
                    f64 mean = 0.0;
                    for (const f64 d : st.draws)
                        mean += d / static_cast<f64>(st.draws.size());
                    char line[256];
                    std::snprintf(line, sizeof(line),
                                  "    stream %s: %s lo %.4g hi %.4g, %zu draws of mean %.3f %s",
                                  st.field.c_str(), corn_dag::FormName(st.form), st.lo[0],
                                  st.hi[0], st.draws.size(), mean, st.why.c_str());
                    j.lines.push_back(line);
                }
                // The first births' places against the emitter, both sides.
                using Side = std::tuple<const er::Recording*, std::size_t, f64>;
                for (const auto& [rec, layer, pivot] :
                     {Side{&*source, a, 0.0}, Side{&merged, 0, f64{kPivotZ}}}) {
                    std::string line = rec == &merged ? "    born, export:" : "    born, source:";
                    u32 shown = 0;
                    std::unordered_set<u64> seen;
                    for (const er::Frame& f : rec->frames)
                        for (const er::Particle& p : f.layers[layer].particles)
                            if (seen.insert(p.id).second && shown++ < 3) {
                                char cell[96];
                                std::snprintf(cell, sizeof(cell), " (%.3f %.3f %.3f)@(%.3f %.3f %.3f)",
                                              p[er::Stream::Position][0], p[er::Stream::Position][1],
                                              p[er::Stream::Position][2], f.emitter[0][3],
                                              f.emitter[1][3], f.emitter[2][3] + pivot);
                                line += cell;
                            }
                    j.lines.push_back(line);
                }
                // Cumulative births on both sides at a few frames.
                std::string line = "    births " + fit.layers[l].layer + ":";
                const std::vector<u32> sa = source->BirthsPerFrame(a), sb = merged.BirthsPerFrame(0);
                u64 ca = 0, cb = 0;
                for (std::size_t f = 0; f < std::max(sa.size(), sb.size()); ++f) {
                    ca += f < sa.size() ? sa[f] : 0;
                    cb += f < sb.size() ? sb[f] : 0;
                    if (f == 0 || f == 2 || f == 5 || f == 10 || f == 30 || f == 60 || f == 150 ||
                        f + 1 == sa.size())
                        line += " f" + std::to_string(f) + " " + std::to_string(ca) + "/" +
                                std::to_string(cb);
                }
                j.lines.push_back(line);
                // The first frames that bear, both sides.
                for (const auto& [side, per] : {std::pair{"source", &sa}, std::pair{"export", &sb}}) {
                    std::string first = std::string("    first births, ") + side + ":";
                    u32 shown = 0;
                    for (std::size_t f = 0; f < per->size() && shown < 12; ++f)
                        if ((*per)[f] > 0) {
                            first += " " + std::to_string((*per)[f]) + "@f" + std::to_string(f);
                            ++shown;
                        }
                    j.lines.push_back(first);
                }
            }
            if (std::getenv("WDX_TEST_CORN_SWEEP_SHOW") != nullptr)
                std::printf("[corn-sweep]     %s, %u run(s):\n", fit.layers[l].layer.c_str(), runs);
            const bool nudged = corn_dag::Classify(*read.model, effectLayers[a]).motion.nudged;
            const auto metrics = LayerMetrics(*source, a, merged, true, additive, nudged);
            const auto floors =
                LayerMetrics(*source, a, MergedLayers(*again, {a}), false, additive, nudged);
            // Green only when every metric is measured and under its limit; a
            // pass over a floor above the limit is "not measured" (§3).
            bool pass = true, measured = true;
            std::string failed, unmeasuredOnes;
            for (const auto& [name, value] : metrics) {
                const auto f = floors.find(name);
                const er::Verdict v =
                    er::Judge(value.first, value.second, f == floors.end() ? -1.0 : f->second.first);
                measured = measured && v.measured;
                char line[160];
                std::snprintf(line, sizeof(line), " %s %.3f/%.3f (floor %.3f)", name.c_str(),
                              v.distance, v.threshold, v.floor);
                if (!v.pass && v.measured) {
                    pass = false;
                    failed += line;
                } else if (!v.measured) {
                    unmeasuredOnes += line;
                }
            }
            ++j.layers;
            j.passed += pass && measured ? 1 : 0;
            j.unmeasured += pass && !measured ? 1 : 0;
            std::string ledger;
            for (const corn_fit::LedgerLine& line : fit.ledger)
                if (line.layer == fit.layers[l].layer)
                    ledger += "\n      " + line.what;
            j.lines.push_back(!pass      ? "FAIL | " + fit.layers[l].layer + " |" + failed + ledger
                              : measured ? "pass | " + fit.layers[l].layer
                                         : "n/m  | " + fit.layers[l].layer + " |" + unmeasuredOnes);
        }
        return j;
    };

    // WDX_TEST_CORN_SWEEP_EFFECT=<text>: only the effects whose path holds it.
    const char* only = std::getenv("WDX_TEST_CORN_SWEEP_EFFECT");
    u32 layers = 0, passed = 0, unmeasured = 0;
    for (const SweepHost& h : hosts) {
        std::printf("[corn-sweep] %s:%s\n", h.tier.c_str(), h.host.c_str());
        for (const std::string& effect : h.effects) {
            if (only != nullptr && effect.find(only) == std::string::npos)
                continue;
            const Wc3ArtTier tier = h.tier == "sd"   ? Wc3ArtTier::Classic
                                    : h.tier == "hd" ? Wc3ArtTier::Reforged
                                                     : Wc3ArtTier::Definitive;
            std::string skip;
            const std::vector<u8> pkb = FromStorage(effect, skip, tier);
            if (pkb.empty()) {
                std::printf("[corn-sweep]   %s (not read%s)\n", effect.c_str(),
                            skip.empty() ? "" : (": " + skip).c_str());
                continue;
            }
            // An effect several hosts share, in any tier, counts once (the
            // plan's P1 gate): keyed by its bytes.
            const std::size_t key = std::hash<std::string_view>{}(
                std::string_view(reinterpret_cast<const char*>(pkb.data()), pkb.size()));
            if (byEffect.count(key)) {
                std::printf("[corn-sweep]   %s (judged above)\n", effect.c_str());
                continue;
            }
            const Judged& j = byEffect[key] = judgeEffect(h.tier, effect, pkb);
            std::printf("[corn-sweep]   %s%s\n", effect.c_str(),
                        j.note.empty() ? "" : (" (" + j.note + ")").c_str());
            for (const std::string& line : j.lines)
                std::printf("[corn-sweep]     %s\n", line.c_str());
            layers += j.layers;
            passed += j.passed;
            unmeasured += j.unmeasured;
        }
    }
    std::printf("[corn-sweep] layers %u, passing G3 %u (%.1f%%), not measured %u, failing %u\n",
                layers, passed, layers ? 100.0 * passed / layers : 0.0, unmeasured,
                layers - passed - unmeasured);
}

// ---------------------------------------------------------------------------
// Where the fit spends its time (the P1 export-time budget):
// WDX_TEST_CORN_FIT_TIME=<tier>:<effect path>, each drawn layer's reading,
// spawn and handed places apart, then the whole fit.
// ---------------------------------------------------------------------------

TEST_CASE("corn_sc2: where the fit spends its time", "[.corn-fit-time]") {
    const char* spec = std::getenv("WDX_TEST_CORN_FIT_TIME");
    if (spec == nullptr)
        SKIP("WDX_TEST_CORN_FIT_TIME names <tier>:<effect path>");
    const std::string s = spec;
    const std::string tierLabel = s.substr(0, s.find(':'));
    const std::string effect = s.substr(s.find(':') + 1);
    const Wc3ArtTier tier = tierLabel == "sd"   ? Wc3ArtTier::Classic
                            : tierLabel == "hd" ? Wc3ArtTier::Reforged
                                                : Wc3ArtTier::Definitive;
    std::string skip;
    const std::vector<u8> pkb = FromStorage(effect, skip, tier);
    if (!skip.empty())
        SKIP(skip);
    REQUIRE_FALSE(pkb.empty());
    const corn_read::ReadResult read = corn_read::ReadEffect(pkb);
    REQUIRE(read.model);
    using Clock = std::chrono::steady_clock;
    const auto ms = [](Clock::time_point a) {
        return std::chrono::duration<f64, std::milli>(Clock::now() - a).count();
    };
    corn_dag::ClassifyOptions classify;
    classify.persist = classify.emitterAtRest = classify.calm = true;
    for (const corn_read::Layer& l : read.model->layers) {
        if (!l.Drawn())
            continue;
        auto t = Clock::now();
        const corn_dag::HandedPlaces handed = corn_dag::HandedDown(*read.model, l);
        const f64 handedMs = ms(t);
        t = Clock::now();
        corn_dag::Classify(*read.model, l, classify);
        const f64 classifyMs = ms(t);
        t = Clock::now();
        corn_fit::ReadSpawn(*read.model, l);
        std::printf("[corn-time] %-28s classify %8.1f ms (handed %6.1f ms, %zu places) spawn %8.1f ms\n",
                    l.name.c_str(), classifyMs, handedMs, handed.at.size(), ms(t));
    }
    corn_fit::FitOptions options;
    options.clips = {{30.0f}};
    const auto t = Clock::now();
    corn_fit::FitEffect(*read.model, options);
    std::printf("[corn-time] the whole fit %.1f ms\n", ms(t));
}
