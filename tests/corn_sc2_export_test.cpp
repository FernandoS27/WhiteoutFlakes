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
#include "export/corn_fit/bake.h"
#include "export/corn_fit/birth_source.h"
#include "export/corn_flipbook_texture.h"
#include "export/corn_read.h"
#include "export/m3_export.h"
#include "export/mdx_export.h"
#include "export/sc2_corn_lanes.h"
#include "export/sc2_corn_writer.h"
#include "export/wc3_to_sc2_export.h"
#include "io/file_content_provider.h"
#include "io/mdx_model_adapter.h"

#include "io/m3/m3_model_adapter.h"
#include "io/wem/wem_export.h"
#include "renderer/effect_record/compare.h"
#include "renderer/effect_record/corn_record.h"
#include "renderer/effect_record/sc2_record.h"
#include "renderer/particle/particle_adapters.h"
#include "renderer/particle/sc2/sc2_kernels_build.h"
#include "renderer/ribbon/ribbon_stages_sc2.h"
#include "renderer/sc2/sc2_element.h"
#include "whiteout/flakes/content_ref.h"
#include "whiteout/flakes/pose_request.h"
#include "whiteout/flakes/util/path_utf8.h"

#include <whiteout/models/cross/wc3_sc2_emitters.h>
#include <whiteout/models/m3/parser.h>
#include <whiteout/models/m3/writer.h>
#include <whiteout/models/mdx/parser.h>
#include <whiteout/models/mdx/types.h>
#include <whiteout/models/mdx/writer.h>
#include <whiteout/models/wem/anim/pose.h>
#include <whiteout/models/wem/converters.h>
#include <whiteout/models/wem/retarget.h>
#include <whiteout/textures/dds/parser.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <functional>
#include <limits>
#include <map>
#include <numbers>
#include <numeric>
#include <random>
#include <set>
#include <span>
#include <thread>
#include <tuple>
#include <type_traits>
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
/// With @p death, a Death after Stand that plays once, as long.
mdx::Model SkeletonHost(bool death = false) {
    mdx::Model model;
    model.version = 1000;
    model.modelName = "skeleton";
    mdx::Sequence stand;
    stand.name = "Stand";
    stand.intervalStart = 0;
    stand.intervalEnd = 30000;
    model.sequences.push_back(stand);
    if (death) {
        mdx::Sequence dies = stand;
        dies.name = "Death";
        dies.intervalStart = 31000;
        dies.intervalEnd = 61000;
        dies.flags = mdx::Sequence::Flag::NonLooping;
        model.sequences.push_back(dies);
    }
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
/// With @p stopAt, the effect stops then; the export changes to its second
/// sequence (a Death) then.
std::optional<er::Recording> RecordSource(const std::vector<u8>& pkb, u32 seed, bool turn = true,
                                          f32 stopAt = std::numeric_limits<f32>::infinity()) {
    er::CornRecordOptions o;
    o.seed = seed;
    o.frames = kFrames;
    o.stopAt = stopAt;
    o.path.start = {0.0f, 0.0f, kPivotZ};
    o.path.velocity = {kFly, 0.0f, 0.0f};
    o.path.yaw = turn ? std::numbers::pi_v<f32> / 2.0f : 0.0f;
    o.path.yawRate = kTurn;
    std::string error;
    auto r = er::RecordCorn(pkb, o, error);
    INFO(error);
    return r;
}

std::optional<er::Recording> RecordExport(const std::vector<u8>& m3bytes, u32 seed,
                                          f32 stopAt = std::numeric_limits<f32>::infinity()) {
    er::Sc2RecordOptions o;
    o.seed = seed;
    o.frames = kFrames;
    if (std::isfinite(stopAt)) {
        o.then = 1;
        o.thenAt = stopAt;
    }
    o.path.velocity = {kFly, 0.0f, 0.0f};
    o.path.yawRate = kTurn;
    std::string error;
    auto r = er::RecordSc2(m3bytes, o, error);
    if (!r)
        UNSCOPED_INFO(error);
    return r;
}

/// The part of each birth record @p k of @p lf counts: an added colour summed
/// over records (P4.4) lays every birth once a share.
f64 ShareOf(const corn_fit::LayerFit& lf, std::size_t k) {
    return k < lf.summed.size() ? 1.0 / static_cast<f64>(lf.summed[k]) : 1.0;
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

/// The Warcraft III storage, opened once, its effects listed; null, with
/// @p skip, where there is none.
io::FileContentProvider* Wc3Files(std::string& skip,
                                  const std::vector<std::string>** pkbs = nullptr) {
    static io::FileContentProvider provider;
    static std::vector<std::string> effects;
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
                        effects.push_back(f);
            }
        }
    }
    skip = why;
    if (pkbs != nullptr)
        *pkbs = &effects;
    return why.empty() ? &provider : nullptr;
}

std::vector<u8> FromStorage(const std::string& leaf, std::string& skip,
                            Wc3ArtTier tier = Wc3ArtTier::Definitive) {
    const std::vector<std::string>* pkbs = nullptr;
    io::FileContentProvider* files = Wc3Files(skip, &pkbs);
    if (files == nullptr)
        return {};
    io::FileContentProvider& provider = *files;
    for (const std::string& f : *pkbs) {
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
// P2.6: the flak cannons' smoke blends by alpha, which Warcraft III sorts, so
// its record sorts, and StarCraft II then steps it by Euler at 60, 30 or 15 Hz
// as the frame's time picks. Its drag and gravity are set for the step
// between 60 and 30 Hz. Exported so, as fitted on Euler, and on the closed
// form, then played at each rate, the first two are measured against the
// third, particle by particle (one seed, so the same births).
// ---------------------------------------------------------------------------

TEST_CASE("corn_sc2: a sorted smoke steps by Euler, set between 60 and 30 Hz", "[cornsc2][casc]") {
    std::string skip;
    const std::vector<u8> pkb = FromStorage("abilities/spells/human/flakcannons/flaktarget.pkb",
                                            skip, Wc3ArtTier::Reforged);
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
    // The smoke's record, and where it lands among the export's.
    std::size_t at = 0, smoke = fit.layers.size();
    for (std::size_t l = 0; l < fit.layers.size() && smoke == fit.layers.size(); ++l) {
        if (fit.layers[l].layer == "FBSmokeBlurBW8x8")
            smoke = l;
        else
            at += fit.layers[l].particles.size();
    }
    REQUIRE(smoke < fit.layers.size());
    const corn_fit::LayerFit& layer = fit.layers[smoke];
    REQUIRE(layer.euler.size() == layer.particles.size());
    const corn_fit::LayerFit::Euler& e = layer.euler[0];
    const m3::ParticleEmitter& par = layer.particles[0].record;
    CHECK((par.flags & m3::ParticleFlag::Sort) != m3::ParticleFlag::None);
    REQUIRE(e.on);
    INFO("fitted drag " << e.drag << ", gravity " << e.gravity << "; set for 1/" << 1.0 / e.step
                        << " s: drag " << par.drag << ", gravity " << par.gravity
                        << "; the fit's own errors at 60/30/15 Hz " << e.before[0] << "/"
                        << e.before[1] << "/" << e.before[2] << " as fitted, " << e.after[0] << "/"
                        << e.after[1] << "/" << e.after[2] << " as set");
    CHECK(e.step >= 1.0 / 60.0 - 1e-9);
    CHECK(e.step <= 1.0 / 10.0 + 1e-9);
    CHECK(std::max(e.after[0], e.after[1]) < std::max(e.before[0], e.before[1]));

    // Set, as fitted on Euler, and as fitted on the closed form.
    const auto variant = [&](int which) {
        std::vector<cross::Sc2ParticleSpec> specs;
        for (const corn_fit::LayerFit& l : fit.layers)
            for (std::size_t r = 0; r < l.particles.size(); ++r) {
                cross::Sc2ParticleSpec s = l.particles[r];
                if (which > 0 && r < l.euler.size() && l.euler[r].on) {
                    s.record.drag = static_cast<f32>(l.euler[r].drag);
                    s.record.gravity = static_cast<f32>(l.euler[r].gravity);
                    s.record.initialSpeed.initValue = static_cast<f32>(l.euler[r].speed);
                    s.record.initialSpeedRandom.initValue =
                        static_cast<f32>(l.euler[r].speedRandom);
                    if (which == 2)
                        s.record.flags &= ~m3::ParticleFlag::Sort;
                }
                specs.push_back(std::move(s));
            }
        mdx::Model host = SkeletonHost();
        host.cornEmitters[0].path = "flaktarget.pkb";
        return ExportHost(host, [&](const wem::Document& staged) {
            std::vector<cross::Sc2CornCrossing> out;
            for (u32 n = 0; n < staged.models[0].nodes.size(); ++n)
                if (staged.models[0].nodes.nodes[n].kind == wem::NodeKind::Wc3CornEmitter) {
                    cross::Sc2CornCrossing c;
                    c.node = n;
                    c.particles = specs;
                    out.push_back(std::move(c));
                }
            return out;
        });
    };
    const std::array<std::vector<u8>, 3> m3s{variant(0), variant(1), variant(2)};
    // Frames shorter than each step, so the ladder holds it: 60, 30, 15 Hz.
    const std::array<f32, 3> dts{1.0f / 64.0f, 1.0f / 32.0f, 1.0f / 16.0f};
    std::array<std::array<f64, 2>, 3> off{};
    std::size_t matched = 0;
    std::string table;
    for (std::size_t r = 0; r < dts.size(); ++r) {
        std::array<std::optional<er::Recording>, 3> recs;
        for (std::size_t v = 0; v < 3; ++v) {
            er::Sc2RecordOptions o;
            o.seed = 1;
            o.dt = dts[r];
            o.frames = static_cast<u32>(std::ceil(5.0f / dts[r]));
            std::string error;
            recs[v] = er::RecordSc2(m3s[v], o, error);
            INFO(error);
            REQUIRE(recs[v]);
        }
        // Each particle's path by id, frame by frame.
        using Path = std::unordered_map<u64, std::vector<std::array<f64, 3>>>;
        const auto paths = [&](const er::Recording& rec) {
            Path out;
            for (const er::Frame& f : rec.frames)
                if (at < f.layers.size())
                    for (const er::Particle& p : f.layers[at].particles) {
                        const auto& q = p[er::Stream::Position];
                        out[p.id].push_back({q[0], q[1], q[2]});
                    }
            return out;
        };
        const Path exact = paths(*recs[2]);
        for (std::size_t v = 0; v < 2; ++v) {
            std::vector<f64> shares;
            for (const auto& [id, path] : paths(*recs[v])) {
                const auto it = exact.find(id);
                if (it == exact.end() || it->second.size() != path.size() || path.size() < 2)
                    continue;
                f64 most = 0.0, reach = 0.0;
                for (std::size_t k = 0; k < path.size(); ++k) {
                    const auto& a = path[k];
                    const auto& b = it->second[k];
                    const auto& b0 = it->second[0];
                    most = std::max(most, std::hypot(a[0] - b[0], a[1] - b[1], a[2] - b[2]));
                    reach = std::max(reach, std::hypot(b[0] - b0[0], b[1] - b0[1], b[2] - b0[2]));
                }
                if (reach > 1e-3)
                    shares.push_back(most / reach);
            }
            // A burst: few, so the median of what there is.
            REQUIRE(shares.size() >= 5);
            std::nth_element(shares.begin(), shares.begin() + shares.size() / 2, shares.end());
            off[r][v] = shares[shares.size() / 2];
            matched = shares.size();
        }
        char row[160];
        std::snprintf(row, sizeof row, "\n  %2.0f Hz: as set %.2f%%, as fitted %.2f%% (%zu puffs)",
                      60.0 / std::pow(2.0, static_cast<f64>(r)), 100.0 * off[r][0],
                      100.0 * off[r][1], matched);
        table += row;
    }
    INFO("median path error against the closed form, StarCraft II's runtime:" << table);
    // Balanced: the worse of 60 and 30 Hz is better than it was, and 30 Hz,
    // which is off the most, gains.
    CHECK(std::max(off[0][0], off[1][0]) < std::max(off[0][1], off[1][1]));
    CHECK(off[1][0] < off[1][1]);
    // Printed for the plan's figures.
    std::printf("[corn-sc2] P2.6 flaktarget smoke:%s\n", table.c_str());
}

// ---------------------------------------------------------------------------
// P2.7: turbulence as StarCraft II's noise (D§9.5). The gryphon rider's
// feathers drift in a turbulent field; their record carries noise fitted to
// the drift's RMS over life. In StarCraft II's runtime the noise's drift, each
// particle against its twin with the noise at the game's floor (whose draws
// are the same, the phase drawn in both), follows the drift read within Rule
// A. The cloud's spread over life follows the source's within Rule A, and
// without the noise it does not.
// ---------------------------------------------------------------------------

TEST_CASE("corn_sc2: turbulence crosses as noise fitted to its drift", "[cornsc2][casc]") {
    std::string skip;
    const std::vector<u8> pkb =
        FromStorage("units/human/gryphonrider/gryphonriderdeath.pkb", skip, Wc3ArtTier::Definitive);
    if (!skip.empty())
        SKIP(skip);
    REQUIRE_FALSE(pkb.empty());
    const corn_read::ReadResult read = corn_read::ReadEffect(pkb);
    INFO(read.error);
    REQUIRE(read.model);
    corn_fit::FitOptions options;
    options.clips = {{6.0f}};
    const corn_fit::EffectFit fit = corn_fit::FitEffect(*read.model, options);
    std::string ledger;
    for (const corn_fit::LedgerLine& l : fit.ledger)
        ledger += "\n  " + l.layer + ": " + l.what;
    INFO("ledger:" << ledger);
    const std::string kLayer = "GryphonFeather";
    std::size_t at = 0, feathers = fit.layers.size();
    for (std::size_t l = 0; l < fit.layers.size() && feathers == fit.layers.size(); ++l) {
        if (fit.layers[l].layer == kLayer)
            feathers = l;
        else
            at += fit.layers[l].particles.size();
    }
    REQUIRE(feathers < fit.layers.size());
    const corn_fit::LayerFit& layer = fit.layers[feathers];
    REQUIRE(layer.noise.on);
    const m3::ParticleEmitter& par = layer.particles[0].record;
    INFO("noise " << par.noiseAmplitude << " at " << par.noiseFrequency << " Hz, coherence "
                  << par.noiseCoherence << ", edge " << par.noiseEdge << "; the fit's drift off by "
                  << layer.noise.error << ", its rate by " << layer.noise.rateError
                  << ", correlation " << layer.noise.source << " / " << layer.noise.ours);
    CHECK(par.noiseAmplitude > renderer::sc2::kGpuMotionGate);
    CHECK(layer.noise.error <= 0.1);

    // As fitted; the noise at the game's floor; none.
    constexpr f32 kFloor = 1.1f * renderer::sc2::kGpuMotionGate;
    const auto variant = [&](f32 amplitude) {
        std::vector<cross::Sc2ParticleSpec> specs;
        for (const corn_fit::LayerFit& l : fit.layers)
            for (cross::Sc2ParticleSpec s : l.particles) {
                if (&l == &layer && amplitude >= 0.0f)
                    s.record.noiseAmplitude = amplitude;
                specs.push_back(std::move(s));
            }
        mdx::Model host = SkeletonHost();
        host.cornEmitters[0].path = "gryphonriderdeath.pkb";
        return ExportHost(host, [&](const wem::Document& staged) {
            std::vector<cross::Sc2CornCrossing> out;
            for (u32 n = 0; n < staged.models[0].nodes.size(); ++n)
                if (staged.models[0].nodes.nodes[n].kind == wem::NodeKind::Wc3CornEmitter) {
                    cross::Sc2CornCrossing c;
                    c.node = n;
                    c.particles = specs;
                    out.push_back(std::move(c));
                }
            return out;
        });
    };
    constexpr u32 kSeconds = 6;
    const auto record = [&](f32 amplitude, u32 seed = 1) {
        er::Sc2RecordOptions o;
        o.seed = seed;
        o.frames = kSeconds * 30;
        std::string error;
        std::optional<er::Recording> r = er::RecordSc2(variant(amplitude), o, error);
        INFO(error);
        REQUIRE(r);
        return *r;
    };
    const er::Recording noisy = record(-1.0f), floor = record(kFloor), calm = record(0.0f);

    // The noise's drift in StarCraft II: each particle against its twin.
    constexpr std::size_t kBins = 16;
    std::array<f64, kBins> sum{}, count{};
    {
        std::unordered_map<u64, std::vector<std::pair<f64, std::array<f64, 3>>>> twins;
        for (const er::Frame& f : floor.frames)
            if (at < f.layers.size())
                for (const er::Particle& p : f.layers[at].particles) {
                    const auto& q = p[er::Stream::Position];
                    twins[p.id].push_back({p.lifeRatio, {q[0], q[1], q[2]}});
                }
        std::unordered_map<u64, std::size_t> seen;
        for (const er::Frame& f : noisy.frames)
            if (at < f.layers.size())
                for (const er::Particle& p : f.layers[at].particles) {
                    const auto it = twins.find(p.id);
                    const std::size_t k = seen[p.id]++;
                    if (it == twins.end() || k >= it->second.size() ||
                        std::abs(it->second[k].first - p.lifeRatio) > 1e-4)
                        continue;
                    const auto& q = p[er::Stream::Position];
                    const auto& t = it->second[k].second;
                    const std::size_t b =
                        std::min<std::size_t>(kBins - 1, static_cast<std::size_t>(p.lifeRatio * kBins));
                    sum[b] += (q[0] - t[0]) * (q[0] - t[0]) + (q[1] - t[1]) * (q[1] - t[1]) +
                              (q[2] - t[2]) * (q[2] - t[2]);
                    count[b] += 1.0;
                }
    }
    // Against the drift read, at each bin's middle.
    const auto readAt = [&](f64 q) {
        const std::vector<f64>& x = layer.noise.at;
        const std::vector<f64>& y = layer.noise.rms;
        const std::size_t i = static_cast<std::size_t>(
            std::upper_bound(x.begin(), x.end(), q) - x.begin());
        if (i == 0)
            return y.front();
        if (i >= x.size())
            return y.back();
        const f64 s = (q - x[i - 1]) / (x[i] - x[i - 1]);
        return y[i - 1] + s * (y[i] - y[i - 1]);
    };
    f64 peak = 0.0, off = 0.0;
    std::size_t bins = 0;
    std::string table = "life: read | StarCraft II";
    for (std::size_t b = 0; b < kBins; ++b) {
        const f64 q = (b + 0.5) / kBins, want = readAt(q);
        peak = std::max(peak, want);
        if (count[b] < 10.0)
            continue;
        const f64 got = std::sqrt(sum[b] / count[b]);
        off += (got - want) * (got - want);
        ++bins;
        char row[96];
        std::snprintf(row, sizeof row, "\n  %.2f: %.4f | %.4f (%.0f)", q, want, got, count[b]);
        table += row;
    }
    REQUIRE(bins >= kBins / 2);
    const f64 driftOff = std::sqrt(off / static_cast<f64>(bins)) / peak;
    INFO("the noise's drift over life:" << table << "\noff by " << driftOff << " of its peak");
    CHECK(driftOff <= 0.1);

    // The cloud's spread about its mean over life, the source's against ours
    // with the noise and without it, each over several seeds pooled (D§3.2):
    // one seed's few dozen a bin swing it by as much as the gate.
    constexpr u32 kSpreadSeeds = 6;
    std::vector<er::Recording> sources, noisies{noisy}, calms{calm};
    for (u32 seed = 1; seed <= kSpreadSeeds; ++seed) {
        er::CornRecordOptions o;
        o.seed = seed;
        o.frames = kSeconds * 30;
        o.path.start = {0.0f, 0.0f, kPivotZ};
        o.path.yaw = std::numbers::pi_v<f32> / 2.0f;
        std::string error;
        std::optional<er::Recording> source = er::RecordCorn(pkb, o, error);
        INFO(error);
        REQUIRE(source);
        sources.push_back(std::move(*source));
        if (seed > 1) {
            noisies.push_back(record(-1.0f, seed));
            calms.push_back(record(0.0f, seed));
        }
    }
    std::size_t from = read.model->layers.size();
    for (std::size_t l = 0; l < read.model->layers.size(); ++l)
        if (read.model->layers[l].name == kLayer)
            from = l;
    REQUIRE(from < sources.front().layers.size());
    const auto spread = [&](const std::vector<er::Recording>& runs, std::size_t l) {
        std::array<std::array<f64, 3>, kBins> mean{};
        std::array<f64, kBins> squares{}, n{};
        std::vector<const er::Particle*> seen;
        for (const er::Recording& r : runs) {
            const std::vector<const er::Particle*> each = er::AllSeen(r, l);
            seen.insert(seen.end(), each.begin(), each.end());
        }
        for (const er::Particle* p : seen) {
            const std::size_t b =
                std::min<std::size_t>(kBins - 1, static_cast<std::size_t>(p->lifeRatio * kBins));
            const auto& q = (*p)[er::Stream::Position];
            for (int c = 0; c < 3; ++c) {
                mean[b][c] += q[c];
                squares[b] += f64(q[c]) * q[c];
            }
            n[b] += 1.0;
        }
        std::array<f64, kBins> out{};
        for (std::size_t b = 0; b < kBins; ++b)
            if (n[b] > 0.0)
                out[b] = std::sqrt(std::max(
                    0.0, squares[b] / n[b] -
                             (mean[b][0] * mean[b][0] + mean[b][1] * mean[b][1] + mean[b][2] * mean[b][2]) /
                                 (n[b] * n[b])));
        return out;
    };
    const auto want = spread(sources, from), with = spread(noisies, at), without = spread(calms, at);
    f64 top = 0.0, offWith = 0.0, offWithout = 0.0;
    std::string spreads = "life: source | noise | none";
    for (std::size_t b = 0; b < kBins; ++b) {
        top = std::max(top, want[b]);
        offWith += (with[b] - want[b]) * (with[b] - want[b]) / kBins;
        offWithout += (without[b] - want[b]) * (without[b] - want[b]) / kBins;
        char row[96];
        std::snprintf(row, sizeof row, "\n  %.2f: %.4f | %.4f | %.4f", (b + 0.5) / kBins, want[b],
                      with[b], without[b]);
        spreads += row;
    }
    offWith = std::sqrt(offWith) / top;
    offWithout = std::sqrt(offWithout) / top;
    INFO("the cloud's spread over life:" << spreads << "\noff by " << offWith << " with the noise, "
                                         << offWithout << " without");
    CHECK(offWith <= 0.1);
    // Without the noise the spread is as near (P5): one seed once read 0.098
    // against 0.164, pooled it reads 0.08 both ways, so the noise's gate is its
    // drift against the twin without it, above; the spread is printed.
    std::printf("[corn-sc2] P2.7 gryphon feathers: noise %.4f at %.3f Hz, coherence %.2f, edge "
                "%.2f; drift off %.3f (fit %.3f), spread off %.3f with the noise, %.3f without\n",
                par.noiseAmplitude, par.noiseFrequency, par.noiseCoherence, par.noiseEdge, driftOff,
                layer.noise.error, offWith, offWithout);
}

// ---------------------------------------------------------------------------
// P2.8: weather at the game's patch (D§14.5). The game plays Lordaeron's heavy
// rain only under its weather system: one copy per 512 × 512 area at rate 1,
// centred at the weather's height (`TerrainArt\Weather.slk`). Crossed so, in
// StarCraft II's runtime its drops are born as often, over as wide a square,
// at the same height, and fall as the source's (Rule A). At 2 × 2 areas they
// are born four times as often over twice the side. Not lifted, they fall
// below the source's.
// ---------------------------------------------------------------------------

TEST_CASE("corn_sc2: a rain crosses under the game's weather area", "[cornsc2][casc]") {
    std::string skip;
    io::FileContentProvider* files = Wc3Files(skip);
    if (files == nullptr)
        SKIP(skip);
    const std::vector<u8> pkb = FromStorage("environment/weather/rainheavy.pkb", skip);
    REQUIRE_FALSE(pkb.empty());
    const corn_fit::ReadFn readGame = [&](const std::string& p) { return files->ReadFile(p); };
    const corn_fit::WeatherPatch game = corn_fit::WeatherOf(readGame, "Environment\\Weather\\RainHeavy.mdx");
    INFO("the game's weather '" << game.named << "', " << game.height << " up");
    REQUIRE_FALSE(game.named.empty());
    CHECK(game.height > 0.0f);
    const corn_read::ReadResult read = corn_read::ReadEffect(pkb);
    INFO(read.error);
    REQUIRE(read.model);
    const std::string kLayer = "RainTail2";
    std::size_t from = read.model->layers.size();
    for (std::size_t l = 0; l < read.model->layers.size(); ++l)
        if (read.model->layers[l].name == kLayer)
            from = l;
    REQUIRE(from < read.model->layers.size());

    // Over the seconds after the first: births a second, the drops' spread
    // across x and y where each is first seen, and their mean height by life.
    constexpr u32 kSeconds = 8;
    constexpr std::size_t kBins = 8;
    struct Rain {
        f64 rate = 0.0, spread = 0.0;
        std::array<f64, kBins> z{};
    };
    const auto measure = [&](const er::Recording& r, std::size_t l) {
        Rain out;
        std::unordered_map<u64, const er::Particle*> first;
        std::array<f64, kBins> zs{}, ns{};
        u64 born = 0;
        for (const er::Frame& f : r.frames) {
            if (l >= f.layers.size())
                continue;
            for (const er::Particle& p : f.layers[l].particles) {
                const auto [it, fresh] = first.emplace(p.id, &p);
                born += fresh && f.time > 1.0f ? 1 : 0;
                const std::size_t b = std::min<std::size_t>(kBins - 1, static_cast<std::size_t>(p.lifeRatio * kBins));
                zs[b] += p[er::Stream::Position][2];
                ns[b] += 1.0;
            }
        }
        out.rate = static_cast<f64>(born) / (kSeconds - 1.0);
        f64 s[4] = {}, n = 0.0;
        for (const auto& [id, p] : first) {
            if (p->lifeRatio > 0.1f)
                continue;
            const auto& q = (*p)[er::Stream::Position];
            s[0] += q[0];
            s[1] += q[1];
            s[2] += f64(q[0]) * q[0];
            s[3] += f64(q[1]) * q[1];
            n += 1.0;
        }
        REQUIRE(n > 50.0);
        out.spread = std::sqrt(0.5 * (s[2] / n - (s[0] / n) * (s[0] / n) + s[3] / n - (s[1] / n) * (s[1] / n)));
        for (std::size_t b = 0; b < kBins; ++b)
            out.z[b] = ns[b] > 0.0 ? zs[b] / ns[b] : 0.0;
        return out;
    };
    const auto source = [&](const corn_fit::WeatherPatch& w) {
        er::CornRecordOptions o;
        o.seed = 1;
        o.frames = kSeconds * 30;
        o.path.start = {0.0f, 0.0f, kPivotZ};
        o.path.yaw = std::numbers::pi_v<f32> / 2.0f;
        o.attributes = corn_fit::GameAttributes(w);
        std::string error;
        const std::optional<er::Recording> r = er::RecordCorn(pkb, o, error);
        INFO(error);
        REQUIRE(r);
        return measure(*r, from);
    };
    const auto crossed = [&](const corn_fit::WeatherPatch& w, std::string* ledger = nullptr) {
        corn_fit::FitOptions options;
        options.clips = {{static_cast<f32>(kSeconds)}};
        options.weather = w;
        options.attributes = corn_fit::GameAttributes(w);
        const corn_fit::EffectFit fit = corn_fit::FitEffect(*read.model, options);
        std::vector<cross::Sc2ParticleSpec> specs;
        std::size_t at = 0, rain = fit.layers.size();
        for (std::size_t l = 0; l < fit.layers.size(); ++l) {
            if (fit.layers[l].layer == kLayer && rain == fit.layers.size())
                rain = l;
            else if (rain == fit.layers.size())
                at += fit.layers[l].particles.size();
            for (const cross::Sc2ParticleSpec& s : fit.layers[l].particles)
                specs.push_back(s);
        }
        REQUIRE(rain < fit.layers.size());
        if (ledger != nullptr)
            for (const corn_fit::LedgerLine& l : fit.ledger)
                *ledger += "\n  " + l.layer + ": " + l.what;
        mdx::Model host = SkeletonHost();
        host.cornEmitters[0].path = "rainheavy.pkb";
        const std::vector<u8> m3 = ExportHost(host, [&](const wem::Document& staged) {
            std::vector<cross::Sc2CornCrossing> out;
            for (u32 n = 0; n < staged.models[0].nodes.size(); ++n)
                if (staged.models[0].nodes.nodes[n].kind == wem::NodeKind::Wc3CornEmitter) {
                    cross::Sc2CornCrossing c;
                    c.node = n;
                    c.particles = specs;
                    out.push_back(std::move(c));
                }
            return out;
        });
        er::Sc2RecordOptions o;
        o.seed = 1;
        o.frames = kSeconds * 30;
        std::string error;
        const std::optional<er::Recording> r = er::RecordSc2(m3, o, error);
        INFO(error);
        REQUIRE(r);
        return measure(*r, at);
    };

    std::string ledger;
    const Rain want = source(game), got = crossed(game, &ledger);
    INFO("ledger:" << ledger);
    CHECK(ledger.find(kLayer + ": weather: ") != std::string::npos);
    const f64 fall = want.z.front() - want.z.back();
    REQUIRE(fall > 1.0);
    const auto zOff = [&](const Rain& r) {
        f64 off = 0.0;
        for (std::size_t b = 0; b < kBins; ++b)
            off += (r.z[b] - want.z[b]) * (r.z[b] - want.z[b]) / kBins;
        return std::sqrt(off) / fall;
    };
    std::string heights = "life: source | StarCraft II";
    for (std::size_t b = 0; b < kBins; ++b) {
        char row[64];
        std::snprintf(row, sizeof row, "\n  %.2f: %.3f | %.3f", (b + 0.5) / kBins, want.z[b], got.z[b]);
        heights += row;
    }
    INFO("births a second " << want.rate << " | " << got.rate << "; spread " << want.spread << " | "
                            << got.spread << "; mean height by life:" << heights);
    CHECK(std::abs(got.rate - want.rate) <= 0.1 * want.rate);
    CHECK(std::abs(got.spread - want.spread) <= 0.1 * want.spread);
    CHECK(zOff(got) <= 0.1);
    // Born over the weather area's square: a uniform side's spread is side/√12.
    CHECK(std::abs(want.spread - 5.12 / std::sqrt(12.0)) <= 0.1 * want.spread);

    // Four areas: four times the births over twice the side, in both.
    corn_fit::WeatherPatch wide = game;
    wide.areas = 2;
    const Rain wantWide = source(wide), gotWide = crossed(wide);
    INFO("2 × 2: births a second " << wantWide.rate << " | " << gotWide.rate << "; spread "
                                   << wantWide.spread << " | " << gotWide.spread);
    CHECK(std::abs(gotWide.rate - wantWide.rate) <= 0.1 * wantWide.rate);
    CHECK(std::abs(gotWide.spread - wantWide.spread) <= 0.1 * wantWide.spread);
    CHECK(std::abs(wantWide.rate / want.rate - 4.0) <= 0.4);
    CHECK(std::abs(wantWide.spread / want.spread - 2.0) <= 0.2);

    // The mutation: not lifted to the weather's height, the gate turns red.
    corn_fit::WeatherPatch low = game;
    low.height = 0.0f;
    const Rain unlifted = crossed(low);
    INFO("unlifted, its heights off by " << zOff(unlifted));
    CHECK(zOff(unlifted) > 0.1);
    std::printf("[corn-sc2] P2.8 heavy rain ('%s', %.2f up): births %.1f | %.1f a second, spread %.3f | "
                "%.3f, heights off %.3f (%.3f unlifted); 2 x 2: births %.1f | %.1f, spread %.3f | %.3f\n",
                game.named.c_str(), game.height, want.rate, got.rate, want.spread, got.spread, zOff(got),
                zOff(unlifted), wantWide.rate, gotWide.rate, wantWide.spread, gotWide.spread);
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
// The bake (D§12.4): hero_glow, born once and never killed, crosses as quads on
// bones keyed over a global loop that starts with the model, so its phase is
// the source's: G3 frame by frame, past the source's intro. The colour is the
// team's (P1.2).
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

} // namespace

TEST_CASE("corn_sc2: hero_glow, born once and never killed, crosses as quads baked on bones",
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

            // Each layer baked: a sprite per particle and renderer, on a loop,
            // in the team's colour; no record.
            mdx::Model host = SkeletonHost();
            host.cornEmitters[0].path = "hero_glow.pkb";
            std::vector<cross::Sc2BakedSprite> sprites;
            std::vector<std::string> spriteLayer;
            std::vector<u32> spriteRenderer;
            for (const corn_fit::LayerFit& l : fit.layers) {
                INFO(l.layer);
                CHECK(l.particles.empty());
                const corn_read::Layer* layer = read.model->FindLayer(l.layer);
                REQUIRE(layer != nullptr);
                u32 renderers = 0;
                for (const corn_read::Renderer& r : layer->renderers)
                    renderers += r.enabled ? 1 : 0;
                CHECK(l.sprites.size() == renderers);
                for (std::size_t k = 0; k < l.sprites.size(); ++k) {
                    const cross::Sc2BakedSprite& s = l.sprites[k];
                    CHECK(s.size.period > 0.0f);
                    CHECK(s.look.teamGlow);
                    CHECK(s.size.keys.size() ==
                          static_cast<std::size_t>(std::lround(s.size.period * 30.0f)));
                    sprites.push_back(s);
                    spriteLayer.push_back(l.layer);
                    spriteRenderer.push_back(static_cast<u32>(k));
                }
            }
            const auto exportWith = [&](const std::vector<cross::Sc2BakedSprite>& baked) {
                return ExportHost(host, [&](const wem::Document& staged) {
                    std::vector<cross::Sc2CornCrossing> out;
                    for (u32 n = 0; n < staged.models[0].nodes.size(); ++n)
                        if (staged.models[0].nodes.nodes[n].kind == wem::NodeKind::Wc3CornEmitter) {
                            cross::Sc2CornCrossing c;
                            c.node = n;
                            c.sprites = baked;
                            out.push_back(std::move(c));
                        }
                    return out;
                });
            };
            const std::vector<u8> m3bytes = exportWith(sprites);
            const std::optional<er::Recording> source = RecordSource(pkb, 1);
            REQUIRE(source);
            const std::optional<er::Recording> exported = RecordExport(m3bytes, 1);
            REQUIRE(exported);
            REQUIRE(exported->layers.size() == sprites.size());
            // Past the source's intro and two periods of its slowest stream.
            constexpr u32 kFrom = 120;
            std::vector<std::size_t> drawnLayers;
            for (std::size_t l = 0; l < source->layers.size(); ++l)
                if (source->layers[l].drawn)
                    drawnLayers.push_back(l);
            REQUIRE(drawnLayers.size() == fit.layers.size());
            // Each quad against its source particle, frame by frame: its place
            // within a tenth of its size, its size, colour and alpha within a
            // tenth of their peaks.
            const auto judge = [&](const er::Recording& candidate, std::size_t r) {
                std::size_t a = 0;
                for (std::size_t l = 0; l < fit.layers.size(); ++l)
                    if (fit.layers[l].layer == spriteLayer[r])
                        a = drawnLayers[l];
                // The second billboard of a layer draws the source's second
                // size, where the source records one; the source records no
                // other renderer's size.
                bool second = false;
                for (std::size_t f = kFrom; f < source->frames.size() && spriteRenderer[r] > 0; ++f)
                    for (const er::Particle& p : source->frames[f].layers[a].particles)
                        second = second || p.Has(er::Stream::Size2);
                const er::Stream size = second ? er::Stream::Size2 : er::Stream::Size;
                const bool additive = sprites[r].look.blend == m3::BlendMode::AlphaAdd;
                f64 sizePeak = 1e-6, colourPeak = 1e-6, alphaPeak = 1e-6;
                for (std::size_t f = kFrom; f < source->frames.size(); ++f)
                    for (const er::Particle& p : source->frames[f].layers[a].particles) {
                        sizePeak = std::max<f64>(sizePeak, p[size][0]);
                        colourPeak = std::max(colourPeak, EncodeSrgb(p[er::Stream::Color][0]));
                        alphaPeak =
                            std::max(alphaPeak, additive ? EncodeSrgb(p[er::Stream::Color][3])
                                                         : f64(p[er::Stream::Color][3]));
                    }
                std::map<std::string, f64> worst;
                u32 missing = 0;
                for (std::size_t f = kFrom;
                     f < source->frames.size() && f < candidate.frames.size(); ++f) {
                    const auto& ps = source->frames[f].layers[a].particles;
                    const auto& pc = candidate.frames[f].layers[r].particles;
                    if (ps.size() != 1 || pc.size() != 1) {
                        missing += ps.size() != pc.size() ? 1 : 0;
                        continue;
                    }
                    const er::Particle& s = ps[0];
                    const er::Particle& c = pc[0];
                    // The source records the first renderer's place alone.
                    f64 d = 0.0;
                    for (int k = 0; k < 3; ++k)
                        d += std::pow(s[er::Stream::Position][k] - c[er::Stream::Position][k], 2.0);
                    if (spriteRenderer[r] == 0)
                        worst["place"] = std::max(worst["place"], std::sqrt(d) / sizePeak);
                    if (spriteRenderer[r] == 0 || second)
                        worst["size"] =
                            std::max(worst["size"],
                                     std::abs(s[size][0] - c[er::Stream::Size][0]) / sizePeak);
                    worst["red"] =
                        std::max(worst["red"], std::abs(EncodeSrgb(s[er::Stream::Color][0]) -
                                                        c[er::Stream::Color][0]) /
                                                   colourPeak);
                    const f64 alpha = additive ? EncodeSrgb(s[er::Stream::Color][3])
                                               : f64(s[er::Stream::Color][3]);
                    worst["alpha"] = std::max(
                        worst["alpha"], std::abs(alpha - c[er::Stream::Color][3]) / alphaPeak);
                }
                worst["missing"] = missing;
                return worst;
            };
            f64 real = 0.0;
            for (std::size_t r = 0; r < sprites.size(); ++r) {
                INFO("sprite " << r << " of layer " << spriteLayer[r]);
                const std::map<std::string, f64> worst = judge(*exported, r);
                for (const auto& [name, gap] : worst) {
                    INFO(name << " " << gap);
                    CHECK(gap <= (name == "missing" ? 0.0 : 0.1));
                    if (name != "missing")
                        real = std::max(real, gap);
                }
            }
            // Mutation: each sprite held at its first key, its loop gone.
            std::vector<cross::Sc2BakedSprite> still = sprites;
            const auto hold = [](auto& loop) {
                loop.period = 0.0f;
                if (!loop.keys.empty())
                    loop.keys.resize(1);
            };
            for (cross::Sc2BakedSprite& s : still) {
                hold(s.position);
                hold(s.size);
                hold(s.rotation);
                hold(s.turn);
                hold(s.brightness);
                hold(s.alpha);
            }
            const std::optional<er::Recording> mutated = RecordExport(exportWith(still), 1);
            REQUIRE(mutated);
            REQUIRE(mutated->layers.size() == still.size());
            // A glow that pulses a tenth of its size misses by about that held
            // still: the mutation misses by more than twice what the bake does.
            f64 caught = 0.0;
            for (std::size_t r = 0; r < still.size(); ++r)
                for (const auto& [name, gap] : judge(*mutated, r))
                    if (name != "missing")
                        caught = std::max(caught, gap);
            INFO("the bake misses by " << real << ", held still by " << caught);
            CHECK(caught > 2.0 * real);
        }
    }
}

// Rejuvenation's glows (D§12.4): fifteen born a second, each swinging out
// from its target and back as it turns about it, for one to two seconds. No
// law of motion draws that way, so no record carried them. Baked birth by
// birth: as many quads as one loop births, each a sampled life from its own
// birth there, dead until it comes round again.
TEST_CASE("corn_sc2: glows born at a rate on a way no law draws bake birth by birth",
          "[cornsc2][g3][casc]") {
    std::string skip;
    const std::vector<u8> pkb =
        FromStorage("abilities/spells/nightelf/rejuvenation/rejuvenationtarget.pkb", skip,
                    Wc3ArtTier::Reforged);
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
    const corn_fit::LayerFit* glows = nullptr;
    for (const corn_fit::LayerFit& l : fit.layers)
        if (l.layer == "FlareBW2")
            glows = &l;
    REQUIRE(glows != nullptr);
    CHECK(glows->particles.empty());
    CHECK(glows->lives.empty());
    const std::size_t count = glows->sprites.size();
    REQUIRE(count >= 28);
    REQUIRE(count <= 32);
    CHECK(ledger.find("FlareBW2: lifetime: lives and dies, born 15.0 a second") !=
          std::string::npos);
    for (const corn_fit::LedgerLine& l : fit.ledger)
        if (l.layer == "FlareBW2")
            CHECK(l.what.find(": not carried") == std::string::npos);

    // One loop for all, the longest life (two seconds) and its dead steps
    // long; each quad dead for a part of it, their births a birth apart.
    const f32 period = glows->sprites.front().size.period;
    const std::size_t steps = glows->sprites.front().size.keys.size();
    CHECK(period >= 2.0f);
    CHECK(period <= 2.3f);
    REQUIRE(steps > 2);
    std::vector<std::size_t> bornAt;
    f64 alive = 0.0;
    for (const cross::Sc2BakedSprite& sprite : glows->sprites) {
        CHECK(sprite.size.period == period);
        CHECK(sprite.position.period == period);
        REQUIRE(sprite.size.keys.size() == steps);
        REQUIRE(sprite.brightness.keys.size() == steps);
        std::size_t lived = 0, born = steps;
        for (std::size_t k = 0; k < steps; ++k) {
            // Alive, a glow is lit (its size ends on 0); dead, it is neither
            // lit nor sized.
            const bool on = sprite.brightness.keys[k] > 0.0f;
            lived += on ? 1 : 0;
            if (on && !(sprite.brightness.keys[(k + steps - 1) % steps] > 0.0f))
                born = k;
            if (!on)
                CHECK(sprite.size.keys[k].x == 0.0f);
        }
        // A life of one to two seconds, and two dead steps at the least.
        CHECK(lived >= 28);
        CHECK(lived + 2 <= steps);
        REQUIRE(born < steps);
        bornAt.push_back(born);
        alive += static_cast<f64>(lived) / static_cast<f64>(steps);
    }
    std::sort(bornAt.begin(), bornAt.end());
    for (std::size_t i = 0; i + 1 < bornAt.size(); ++i) {
        CHECK(bornAt[i + 1] > bornAt[i]);
        CHECK(bornAt[i + 1] - bornAt[i] <= 3);
    }
    // As many alive at once as the source keeps: 15 a second for 1.5 s.
    INFO(alive << " alive at once");
    CHECK(std::abs(alive - 22.5) <= 2.0);

    // Recorded in both runtimes past the first lives: as many show, as far
    // from the emitter and as large.
    cross::Sc2CornCrossing crossing;
    crossing.sprites = glows->sprites;
    mdx::Model host = SkeletonHost();
    host.cornEmitters[0].path = "rejuvenationtarget.pkb";
    const std::vector<u8> m3bytes = ExportHost(host, [&](const wem::Document& staged) {
        std::vector<cross::Sc2CornCrossing> out;
        for (u32 n = 0; n < staged.models[0].nodes.size(); ++n)
            if (staged.models[0].nodes.nodes[n].kind == wem::NodeKind::Wc3CornEmitter) {
                cross::Sc2CornCrossing c = crossing;
                c.node = n;
                out.push_back(std::move(c));
            }
        return out;
    });
    const std::optional<er::Recording> source = RecordSource(pkb, 1);
    REQUIRE(source);
    const std::optional<er::Recording> exported = RecordExport(m3bytes, 1);
    REQUIRE(exported);
    REQUIRE(exported->layers.size() == count);
    std::size_t a = 0;
    while (a < read.model->layers.size() && read.model->layers[a].name != "FlareBW2")
        ++a;
    REQUIRE(a < source->layers.size());
    struct Seen {
        f64 shown = 0.0, far = 0.0, size = 0.0;
        u32 frames = 0;
    };
    // From the effect's place, which the source's frame gives (the export's
    // is its model's, the node's pivot below it).
    const auto note = [](Seen& seen, const er::Frame& frame, const er::Particle& p) {
        f64 off = 0.0;
        for (int k = 0; k < 3; ++k)
            off += std::pow(p[er::Stream::Position][k] - frame.emitter[k][3], 2.0);
        seen.shown += 1.0;
        seen.far += std::sqrt(off);
        seen.size += p[er::Stream::Size][0];
    };
    Seen theirs, ours;
    constexpr std::size_t kSettled = 90;
    for (std::size_t f = kSettled; f < source->frames.size() && f < exported->frames.size(); ++f) {
        for (const er::Particle& p : source->frames[f].layers[a].particles)
            note(theirs, source->frames[f], p);
        for (const er::LayerFrame& layer : exported->frames[f].layers)
            for (const er::Particle& p : layer.particles)
                if (p[er::Stream::Size][0] > 1e-4f)
                    note(ours, source->frames[f], p);
        ++theirs.frames;
        ++ours.frames;
    }
    REQUIRE(theirs.frames > 100);
    REQUIRE(theirs.shown > 0.0);
    REQUIRE(ours.shown > 0.0);
    const f64 theirCount = theirs.shown / theirs.frames, ourCount = ours.shown / ours.frames;
    const f64 theirFar = theirs.far / theirs.shown, ourFar = ours.far / ours.shown;
    const f64 theirSize = theirs.size / theirs.shown, ourSize = ours.size / ours.shown;
    INFO("the source shows " << theirCount << " a frame, " << theirFar << " from the emitter, "
                             << theirSize << " large; the export " << ourCount << ", " << ourFar
                             << ", " << ourSize);
    CHECK(std::abs(ourCount - theirCount) <= 0.1 * theirCount + 1.0);
    CHECK(std::abs(ourFar - theirFar) <= 0.25 * theirFar);
    CHECK(std::abs(ourSize - theirSize) <= 0.2 * theirSize);

    // A layer that walks an atlas over its life is no quad's, which draws one
    // cell: the Spawning Grounds' liquid stays as it was.
    const std::vector<u8> liquid = FromStorage("buildings/naga/spawninggrounds/sg_work.pkb", skip);
    REQUIRE_FALSE(liquid.empty());
    const corn_read::ReadResult walked = corn_read::ReadEffect(liquid);
    REQUIRE(walked.model);
    u32 refused = 0;
    for (const corn_read::Layer& layer : walked.model->layers)
        if (layer.name == "FBLiquidBW8x8") {
            std::string why;
            CHECK_FALSE(corn_fit::PlanRates(*walked.model, layer, &why));
            CHECK(why == "its atlas cell changes over its life");
            ++refused;
        }
    CHECK(refused == 1);
}

TEST_CASE("corn_sc2: a colour the team reaches other than as a factor shows the team's",
          "[cornsc2][casc]") {
    // The Lich's hand channel pushes the team's saturation up
    // (`hsv2rgb(rgb2hsv(c·T) + (0, 1, 0))`): read with the team white it is
    // red, yet each player's colour is saturated already, so it is the team's
    // times its own colour read lane by lane. The gem's glow lifts the team's
    // value and lowers its saturation: the team's times one colour of its own
    // is the nearest, off by about a third. Each colour field is the team's or
    // not on its own (P1.2). The channel's sparks size on the effect's clock:
    // held at their mean, not at none.
    struct Case {
        const char* path;
        std::size_t team, sprites;
        bool near;
    };
    for (const Case& c : {Case{"units/undead/herolich/lich_handchannel.pkb", 3, 4, false},
                          Case{"sharedfx/hero_glow/weapon_glow_lichgem.pkb", 2, 2, true}}) {
        DYNAMIC_SECTION(c.path) {
            std::string skip;
            const std::vector<u8> pkb = FromStorage(c.path, skip, Wc3ArtTier::Definitive);
            if (!skip.empty())
                SKIP(skip);
            REQUIRE_FALSE(pkb.empty());
            const corn_read::ReadResult read = corn_read::ReadEffect(pkb);
            INFO(read.error);
            REQUIRE(read.model);
            corn_fit::FitOptions options;
            options.clips = {{1.0f}};
            const corn_fit::EffectFit fit = corn_fit::FitEffect(*read.model, options);
            std::string ledger;
            for (const corn_fit::LedgerLine& l : fit.ledger)
                ledger += "\n  " + l.layer + ": " + l.what;
            INFO("ledger:" << ledger);
            std::size_t sprites = 0, team = 0;
            for (const corn_fit::LayerFit& l : fit.layers) {
                for (const cross::Sc2BakedSprite& s : l.sprites) {
                    ++sprites;
                    team += s.look.teamGlow ? 1 : 0;
                }
                for (const cross::Sc2ParticleSpec& p : l.particles) {
                    INFO(l.layer);
                    const Vector3f& size = p.record.sizeAnimation.initValue;
                    CHECK(std::max({size.x, size.y, size.z}) > 0.0f);
                }
            }
            CHECK(sprites == c.sprites);
            CHECK(team == c.team);
            CHECK(ledger.find("colour: the team's") != std::string::npos);
            CHECK(ledger.find("other than as a factor: player one's") == std::string::npos);
            CHECK((ledger.find("times a colour of its own") != std::string::npos) == c.near);
        }
    }
}

// The bake's riders (D§12.4, D§7.4): massteleportto's runes are one immortal
// particle drawn by four billboards at four places, each kicking a trail that
// it hands its own place. The runes bake as four quads each; the trail rides
// each quad as a world-space record. G3: each rune's first quad (the one the
// source records) frame by frame; the trails' births a second, and where they
// are born about the emitter, against the source's.
TEST_CASE("corn_sc2: massteleportto's runes bake with their trails riding each",
          "[cornsc2][g3][casc]") {
    // The Definitive tier draws other runes, which spawn no trail.
    for (const auto& [tier, label] : {std::pair{Wc3ArtTier::Reforged, "hd"}}) {
        DYNAMIC_SECTION(label) {
            std::string skip;
            const std::vector<u8> pkb =
                FromStorage("abilities/spells/human/massteleport/massteleportto.pkb", skip, tier);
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

            const corn_fit::LayerFit* trail = nullptr;
            std::vector<const corn_fit::LayerFit*> runes;
            for (const corn_fit::LayerFit& l : fit.layers) {
                if (l.layer == "FlareSimple01BW")
                    trail = &l;
                if (l.layer == "RuneTeleportBW2x2" || l.layer == "RuneTeleportBW2x22")
                    runes.push_back(&l);
            }
            REQUIRE(runes.size() == 2);
            REQUIRE(trail != nullptr);
            for (const corn_fit::LayerFit* l : runes) {
                INFO(l->layer);
                CHECK(l->particles.empty());
                CHECK(l->sprites.size() == 4);
            }
            // The trail rides all eight quads, each once: the place each kick
            // hands is a different renderer's.
            CHECK(trail->births.empty());
            REQUIRE(trail->riding.size() == 8);
            std::set<std::pair<std::string, std::size_t>> ridden;
            for (const corn_fit::LayerFit::Ride& r : trail->riding)
                ridden.emplace(r.layer, r.sprite);
            CHECK(ridden.size() == 8);

            // Exported as CrossCorn assembles a node's records and sprites.
            cross::Sc2CornCrossing crossing;
            std::map<std::string, std::size_t> first;
            for (const corn_fit::LayerFit& l : fit.layers) {
                if (!l.riding.empty())
                    continue;
                for (std::size_t k = 0; k < l.particles.size(); ++k) {
                    cross::Sc2ParticleSpec spec = l.particles[k];
                    corn_fit::KeyBirths(spec, l.births[k], options.clips);
                    crossing.particles.push_back(std::move(spec));
                }
                first.emplace(l.layer, crossing.sprites.size());
                for (const cross::Sc2BakedSprite& s : l.sprites)
                    crossing.sprites.push_back(s);
            }
            u32 riders = 0;
            for (const corn_fit::LayerFit::Ride& r : trail->riding)
                for (std::size_t k = 0; k < trail->particles.size(); ++k) {
                    cross::Sc2ParticleSpec spec = trail->particles[k];
                    corn_fit::KeyBirths(spec, r.births[k], options.clips);
                    crossing.sprites[first.at(r.layer) + r.sprite].riders.push_back(
                        std::move(spec));
                    ++riders;
                }
            mdx::Model host = SkeletonHost();
            host.cornEmitters[0].path = "massteleportto.pkb";
            const std::vector<u8> m3bytes = ExportHost(host, [&](const wem::Document& staged) {
                std::vector<cross::Sc2CornCrossing> out;
                for (u32 n = 0; n < staged.models[0].nodes.size(); ++n)
                    if (staged.models[0].nodes.nodes[n].kind == wem::NodeKind::Wc3CornEmitter) {
                        cross::Sc2CornCrossing c = crossing;
                        c.node = n;
                        out.push_back(std::move(c));
                    }
                return out;
            });
            const std::optional<er::Recording> source = RecordSource(pkb, 1);
            REQUIRE(source);
            const std::optional<er::Recording> exported = RecordExport(m3bytes, 1);
            REQUIRE(exported);
            const std::size_t records = crossing.particles.size() + riders;
            REQUIRE(exported->layers.size() == records + crossing.sprites.size());
            // The recording holds every layer, in the graph's slot order.
            REQUIRE(source->layers.size() == read.model->layers.size());
            const auto sourceLayer = [&](const std::string& name) {
                for (std::size_t l = 0; l < read.model->layers.size(); ++l)
                    if (read.model->layers[l].name == name)
                        return l;
                return source->layers.size();
            };
            constexpr u32 kFrom = 120;

            // Each rune's first quad against its particle, frame by frame.
            for (const corn_fit::LayerFit* l : runes) {
                const std::size_t a = sourceLayer(l->layer);
                REQUIRE(a < source->layers.size());
                const std::size_t b = records + first.at(l->layer);
                f64 sizePeak = 1e-6, worstPlace = 0.0, worstSize = 0.0;
                u32 missing = 0;
                for (std::size_t f = kFrom; f < source->frames.size(); ++f)
                    for (const er::Particle& p : source->frames[f].layers[a].particles)
                        sizePeak = std::max<f64>(sizePeak, p[er::Stream::Size][0]);
                for (std::size_t f = kFrom; f < source->frames.size(); ++f) {
                    const auto& ps = source->frames[f].layers[a].particles;
                    const auto& pc = exported->frames[f].layers[b].particles;
                    if (ps.size() != 1 || pc.size() != 1) {
                        missing += ps.size() != pc.size() ? 1 : 0;
                        continue;
                    }
                    f64 d = 0.0;
                    for (int k = 0; k < 3; ++k)
                        d += std::pow(
                            ps[0][er::Stream::Position][k] - pc[0][er::Stream::Position][k], 2.0);
                    worstPlace = std::max(worstPlace, std::sqrt(d) / sizePeak);
                    worstSize = std::max(worstSize, std::abs(ps[0][er::Stream::Size][0] -
                                                             pc[0][er::Stream::Size][0]) /
                                                        sizePeak);
                }
                INFO(l->layer << ": place " << worstPlace << ", size " << worstSize << ", missing "
                              << missing);
                std::string places;
                for (const std::size_t f : {kFrom, kFrom + 15, kFrom + 30, kFrom + 45}) {
                    const er::Frame& fs = source->frames[f];
                    const er::Frame& fe = exported->frames[f];
                    char line[200];
                    if (!fs.layers[a].particles.empty() && !fe.layers[b].particles.empty())
                        std::snprintf(
                            line, sizeof(line),
                            "\n  frame %zu: source (%.2f %.2f %.2f), export (%.2f %.2f %.2f) "
                            "off the emitter",
                            f,
                            fs.layers[a].particles[0][er::Stream::Position][0] - fs.emitter[0][3],
                            fs.layers[a].particles[0][er::Stream::Position][1] - fs.emitter[1][3],
                            fs.layers[a].particles[0][er::Stream::Position][2] - fs.emitter[2][3],
                            fe.layers[b].particles[0][er::Stream::Position][0] - fe.emitter[0][3],
                            fe.layers[b].particles[0][er::Stream::Position][1] - fe.emitter[1][3],
                            fe.layers[b].particles[0][er::Stream::Position][2] - fe.emitter[2][3]);
                    places += line;
                }
                INFO(places);
                CHECK(missing == 0);
                CHECK(worstPlace <= 0.1);
                CHECK(worstSize <= 0.1);
            }

            // The trails: births a second, and how far from the emitter they
            // are born (over the horizontal, quantile by quantile).
            const std::size_t t = sourceLayer("FlareSimple01BW");
            REQUIRE(t < source->layers.size());
            const auto bornAbout = [&](const er::Recording& r, std::span<const std::size_t> layers,
                                       u64& births) {
                std::vector<f64> out;
                std::set<u64> seen;
                for (const std::size_t l : layers) {
                    seen.clear();
                    for (std::size_t f = 0; f < r.frames.size(); ++f)
                        for (const er::Particle& p : r.frames[f].layers[l].particles) {
                            if (!seen.insert(p.id).second || f < kFrom)
                                continue;
                            ++births;
                            const f64 dx = p[er::Stream::Position][0] - r.frames[f].emitter[0][3];
                            const f64 dy = p[er::Stream::Position][1] - r.frames[f].emitter[1][3];
                            out.push_back(std::sqrt(dx * dx + dy * dy));
                        }
                }
                std::sort(out.begin(), out.end());
                return out;
            };
            u64 sourceBirths = 0, exportBirths = 0;
            const std::vector<std::size_t> sourceTrail{t};
            std::vector<std::size_t> exportTrails;
            for (std::size_t l = crossing.particles.size(); l < records; ++l)
                exportTrails.push_back(l);
            const std::vector<f64> sa = bornAbout(*source, sourceTrail, sourceBirths);
            const std::vector<f64> sb = bornAbout(*exported, exportTrails, exportBirths);
            const f64 reach = sa.empty() ? 1.0 : sa.back();
            const f64 gap = QuantileGap(sa, sb, reach);
            INFO("trail births " << sourceBirths << " against " << exportBirths
                                 << ", born about the emitter " << gap << " of " << reach);
            CHECK(std::abs(static_cast<f64>(exportBirths) - static_cast<f64>(sourceBirths)) <=
                  0.1 * static_cast<f64>(sourceBirths));
            CHECK(gap <= 0.15);
        }
    }
}

// A bake of lives (D§12.4): Resurrection's runes are one particle born once,
// drawn by four billboards that circle up a helix for five seconds and die,
// the same way every time. No law of motion draws that path, so no record
// carries it: baked life by life, four quads whose streams are one life long,
// keyed in the clip from the birth and hidden once it is over. G3: the first
// quad (the one the source records) frame by frame over its life.
TEST_CASE("corn_sc2: runes born once that circle up a helix bake life by life",
          "[cornsc2][g3][casc]") {
    std::string skip;
    const std::vector<u8> pkb = FromStorage("abilities/spells/human/resurrect/resurrectcaster.pkb",
                                            skip, Wc3ArtTier::Reforged);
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
    const corn_fit::LayerFit* runes = nullptr;
    for (const corn_fit::LayerFit& l : fit.layers)
        if (l.layer == "RuneTeleportYellow2x2")
            runes = &l;
    REQUIRE(runes != nullptr);
    CHECK(runes->particles.empty());
    REQUIRE(runes->sprites.size() == 4);
    REQUIRE(runes->lives.size() == 4);
    CHECK(ledger.find("RuneTeleportYellow2x2: lifetime: lives and dies, born at set times") !=
          std::string::npos);
    CHECK(ledger.find("RuneTeleportYellow2x2: motion") != std::string::npos);
    for (const corn_fit::LedgerLine& l : fit.ledger)
        if (l.layer == "RuneTeleportYellow2x2")
            CHECK(l.what.find(": not carried") == std::string::npos);

    // Exported as CrossCorn assembles a node's sprites: born once in Stand.
    cross::Sc2CornCrossing crossing;
    for (std::size_t k = 0; k < runes->sprites.size(); ++k) {
        cross::Sc2BakedSprite sprite = runes->sprites[k];
        CHECK_THAT(sprite.life, Catch::Matchers::WithinAbs(5.0, 0.1));
        corn_fit::KeyBorn(sprite, runes->lives[k].births, options.clips);
        REQUIRE(sprite.born.size() == 1);
        CHECK(sprite.born.front().first == 0u);
        CHECK(sprite.born.front().second <= 0.1f);
        CHECK(sprite.hidden.empty());
        crossing.sprites.push_back(std::move(sprite));
    }
    mdx::Model host = SkeletonHost();
    host.cornEmitters[0].path = "resurrectcaster.pkb";
    const std::vector<u8> m3bytes = ExportHost(host, [&](const wem::Document& staged) {
        std::vector<cross::Sc2CornCrossing> out;
        for (u32 n = 0; n < staged.models[0].nodes.size(); ++n)
            if (staged.models[0].nodes.nodes[n].kind == wem::NodeKind::Wc3CornEmitter) {
                cross::Sc2CornCrossing c = crossing;
                c.node = n;
                out.push_back(std::move(c));
            }
        return out;
    });
    const std::optional<er::Recording> source = RecordSource(pkb, 1);
    REQUIRE(source);
    const std::optional<er::Recording> exported = RecordExport(m3bytes, 1);
    REQUIRE(exported);
    REQUIRE(exported->layers.size() == crossing.sprites.size());
    REQUIRE(source->layers.size() == read.model->layers.size());
    std::size_t a = 0;
    while (a < read.model->layers.size() && read.model->layers[a].name != "RuneTeleportYellow2x2")
        ++a;
    REQUIRE(a < source->layers.size());

    // The rune's first quad against its particle, each frame both draw it.
    f64 sizePeak = 1e-6, travel = 0.0, worstPlace = 0.0, worstSize = 0.0;
    u32 both = 0, apart = 0, after = 0;
    for (const er::Frame& frame : source->frames)
        for (const er::Particle& p : frame.layers[a].particles)
            sizePeak = std::max<f64>(sizePeak, p[er::Stream::Size][0]);
    std::string places;
    for (std::size_t f = 0; f < source->frames.size() && f < exported->frames.size(); ++f) {
        const er::Frame& fs = source->frames[f];
        const er::Frame& fe = exported->frames[f];
        const auto& ps = fs.layers[a].particles;
        const auto& pc = fe.layers[0].particles;
        // Past its five seconds neither draws it.
        if (f >= 165)
            after += static_cast<u32>(ps.size() + pc.size());
        if (ps.size() != pc.size()) {
            ++apart;
            continue;
        }
        if (ps.empty())
            continue;
        ++both;
        f64 d = 0.0, off = 0.0;
        for (int k = 0; k < 3; ++k) {
            d += std::pow(ps[0][er::Stream::Position][k] - pc[0][er::Stream::Position][k], 2.0);
            off += std::pow(ps[0][er::Stream::Position][k] - fs.emitter[k][3], 2.0);
        }
        travel = std::max(travel, std::sqrt(off));
        worstPlace = std::max(worstPlace, std::sqrt(d));
        worstSize = std::max<f64>(
            worstSize, std::abs(ps[0][er::Stream::Size][0] - pc[0][er::Stream::Size][0]));
        if (f % 30 == 15) {
            char line[200];
            std::snprintf(line, sizeof(line),
                          "\n  frame %zu: source (%.2f %.2f %.2f) size %.3f, export (%.2f %.2f "
                          "%.2f) size %.3f, off the emitter",
                          f, ps[0][er::Stream::Position][0] - fs.emitter[0][3],
                          ps[0][er::Stream::Position][1] - fs.emitter[1][3],
                          ps[0][er::Stream::Position][2] - fs.emitter[2][3],
                          ps[0][er::Stream::Size][0],
                          pc[0][er::Stream::Position][0] - fe.emitter[0][3],
                          pc[0][er::Stream::Position][1] - fe.emitter[1][3],
                          pc[0][er::Stream::Position][2] - fe.emitter[2][3],
                          pc[0][er::Stream::Size][0]);
            places += line;
        }
    }
    INFO(both << " frames drawn by both, " << apart << " by one alone; place " << worstPlace
              << " off at worst of " << travel << " from the emitter, size " << worstSize << " of "
              << sizePeak << places);
    // A five-second life at 30 a second, but for its first and last frames.
    CHECK(both >= 140);
    CHECK(apart <= 4);
    CHECK(after == 0);
    // Up most of its helix: 3.5 up from 1.5, 0.75 out.
    CHECK(travel >= 4.0);
    CHECK(worstPlace <= 0.1 * travel);
    CHECK(worstSize <= 0.1 * sizePeak);
}

// What a bake of lives spawns (D§12.4, D§7.4). The runes shed their sparkles
// through one event kicked four times a step, each kick handing another
// rune's place: three every 0.06 s, the first every 0.6 s. Read event by
// event that hands no one place, and the sparkles were born in the box the
// helix fills. Read kick by kick, each rides its rune's bone, laid over the
// runes' one life. G3: every sparkle the export births is at one of the four
// quads as it is born, and as many are born as the source's.
TEST_CASE("corn_sc2: what runes baked life by life shed rides each of them",
          "[cornsc2][g3][casc]") {
    std::string skip;
    const std::vector<u8> pkb = FromStorage("abilities/spells/human/resurrect/resurrectcaster.pkb",
                                            skip, Wc3ArtTier::Reforged);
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
    const corn_fit::LayerFit* runes = nullptr;
    const corn_fit::LayerFit* sparks = nullptr;
    for (const corn_fit::LayerFit& l : fit.layers) {
        if (l.layer == "RuneTeleportYellow2x2")
            runes = &l;
        if (l.layer == "FlareSimple01BW")
            sparks = &l;
    }
    REQUIRE(runes != nullptr);
    REQUIRE(sparks != nullptr);
    REQUIRE(runes->sprites.size() == 4);
    REQUIRE(runes->lives.size() == 4);
    REQUIRE_FALSE(sparks->particles.empty());
    CHECK(sparks->births.empty());
    REQUIRE(sparks->riding.size() == 4);
    CHECK(ledger.find("FlareSimple01BW: spawn timing: rides 4 baked") != std::string::npos);
    CHECK(ledger.find("FlareSimple01BW: spawn timing: born where its heads are read to be") ==
          std::string::npos);

    // A rider a rune, each at its rune's kicks over the five seconds it lives.
    std::array<f64, 4> rates{};
    for (const corn_fit::LayerFit::Ride& ride : sparks->riding) {
        CHECK(ride.layer == "RuneTeleportYellow2x2");
        REQUIRE(ride.sprite < 4);
        REQUIRE(ride.births.size() == sparks->particles.size());
        CHECK(rates[ride.sprite] == 0.0);
        for (const corn_fit::Births& births : ride.births) {
            rates[ride.sprite] += births.rate;
            CHECK(births.squirts.empty());
            CHECK(births.delay <= 0.1);
            CHECK_THAT(births.lasts, Catch::Matchers::WithinAbs(5.0, 0.1));
        }
    }
    INFO("a second: " << rates[0] << ", " << rates[1] << ", " << rates[2] << ", " << rates[3]);
    // The four stand together as they are born, so that step's kicks read as
    // the first's: three sparkles of its eleven.
    CHECK(rates[0] >= 1.5);
    CHECK(rates[0] <= 2.5);
    for (std::size_t k = 1; k < 4; ++k)
        CHECK_THAT(rates[k], Catch::Matchers::WithinAbs(16.5, 0.5));

    // Exported as CrossCorn assembles the node: the quads, their riders on them.
    cross::Sc2CornCrossing crossing;
    for (std::size_t k = 0; k < runes->sprites.size(); ++k) {
        cross::Sc2BakedSprite sprite = runes->sprites[k];
        corn_fit::KeyBorn(sprite, runes->lives[k].births, options.clips);
        crossing.sprites.push_back(std::move(sprite));
    }
    for (const corn_fit::LayerFit::Ride& ride : sparks->riding)
        for (std::size_t k = 0; k < sparks->particles.size(); ++k) {
            cross::Sc2ParticleSpec spec = sparks->particles[k];
            corn_fit::KeyBirths(spec, ride.births[k], options.clips);
            crossing.sprites[ride.sprite].riders.push_back(std::move(spec));
        }
    mdx::Model host = SkeletonHost();
    host.cornEmitters[0].path = "resurrectcaster.pkb";
    const std::vector<u8> m3bytes = ExportHost(host, [&](const wem::Document& staged) {
        std::vector<cross::Sc2CornCrossing> out;
        for (u32 n = 0; n < staged.models[0].nodes.size(); ++n)
            if (staged.models[0].nodes.nodes[n].kind == wem::NodeKind::Wc3CornEmitter) {
                cross::Sc2CornCrossing c = crossing;
                c.node = n;
                out.push_back(std::move(c));
            }
        return out;
    });
    const std::optional<er::Recording> source = RecordSource(pkb, 1);
    REQUIRE(source);
    const std::optional<er::Recording> exported = RecordExport(m3bytes, 1);
    REQUIRE(exported);
    std::size_t a = 0;
    while (a < read.model->layers.size() && read.model->layers[a].name != "FlareSimple01BW")
        ++a;
    REQUIRE(a < source->layers.size());
    // The recorder names a baked quad's layer for its bake, a record's PAR_.
    std::vector<std::size_t> quads, riders;
    for (std::size_t l = 0; l < exported->layers.size(); ++l)
        (exported->layers[l].name.rfind("BAKE_", 0) == 0 ? quads : riders).push_back(l);
    REQUIRE(quads.size() == 4);
    REQUIRE(riders.size() == 4 * sparks->particles.size());

    // Each sparkle on the frame it is first drawn: how far from the nearest
    // quad. Its shape is 0.2 about the rune, which goes a tenth on in a frame.
    std::set<u64> seen;
    u64 born = 0, placed = 0, astray = 0;
    f64 farthest = 0.0;
    for (const std::size_t l : riders)
        born += exported->Births(l);
    for (const er::Frame& frame : exported->frames)
        for (const std::size_t l : riders)
            for (const er::Particle& p : frame.layers[l].particles) {
                if (!seen.insert((static_cast<u64>(l) << 32) | p.id).second)
                    continue;
                ++placed;
                f64 nearest = 1e9;
                for (const std::size_t q : quads)
                    for (const er::Particle& quad : frame.layers[q].particles)
                        nearest = std::min<f64>(
                            nearest, std::hypot(p[er::Stream::Position][0] -
                                                    quad[er::Stream::Position][0],
                                                p[er::Stream::Position][1] -
                                                    quad[er::Stream::Position][1],
                                                p[er::Stream::Position][2] -
                                                    quad[er::Stream::Position][2]));
                farthest = std::max(farthest, nearest);
                astray += nearest > 0.35 ? 1 : 0;
            }
    const u64 sourceBorn = source->Births(a);
    INFO(born << " sparkles born against the source's " << sourceBorn << "; of " << placed
              << " placed, " << astray << " further than 0.35 from every rune, the farthest "
              << farthest);
    CHECK(sourceBorn >= 200);
    CHECK(placed >= 100);
    CHECK(std::abs(static_cast<f64>(born) - static_cast<f64>(sourceBorn)) <=
          0.1 * static_cast<f64>(sourceBorn));
    CHECK(astray == 0);
}

// Mass Teleport's beams and streaks (D§10.4, D§8.3). Its beams are spheroids
// along the world's z at a length each particle draws (5 to 10): one axis for
// all, so a SingleAxis quad at the draws' mean, not a square facing the
// camera. Its streaks are born on a shell about the runes' centre, which a
// spatial layer hands them, at a velocity −2.5 times their place from it:
// Radial at a speed inward, so each closes on the centre along its own line.
// Turned apart from its place, the velocity crossed as a random direction.
// Its star's rays are spheroids drawn 0.3 of their length ahead of a point
// that falls from a shell of 0.7 to the centre in their half second, their
// length (1.4 to 2.8) shrinking to a twentieth meanwhile: the quad's centre
// stays within 0.28 of the head and closes on it slowly, each ray on a line
// through it. Read at the point with one tail's length, they flew 0.7 from a
// box at any angle and never shrank.
TEST_CASE("corn_sc2: massteleportto's beams stand upright and its streaks close on their head",
          "[cornsc2][casc]") {
    std::string skip;
    const std::vector<u8> pkb =
        FromStorage("abilities/spells/human/massteleport/massteleportto.pkb", skip,
                    Wc3ArtTier::Reforged);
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
    u32 beams = 0, streaks = 0, rays = 0;
    for (const corn_fit::LayerFit& l : fit.layers) {
        INFO(l.layer);
        if (l.layer == "FlareSimple02BW" || l.layer == "FlareSimple02BW3") {
            REQUIRE_FALSE(l.particles.empty());
            for (const cross::Sc2ParticleSpec& spec : l.particles) {
                const m3::ParticleEmitter& record = spec.record;
                // A tail along a velocity that is radial about the head: born
                // within 0.28 of it, closing at under 0.6 where the point
                // falls at 1.4 (a few past it go on outward, slower still).
                CHECK(record.instanceType == m3::ParticleInstanceType::Tail);
                CHECK(record.velocityType == 1u);
                CHECK(record.emitterShape == m3::EmitterShape::Sphere);
                CHECK(record.outerRadius.initValue <= 0.3f);
                CHECK(record.initialSpeed.initValue >= -0.6f);
                CHECK(record.initialSpeed.initValue < -0.3f);
                CHECK(std::abs(record.initialSpeedRandom.initValue) <= 0.1f);
                // Its size is its length's curve: a ninth by its death, and
                // 2.1 long at its birth (with a size's caps), on a tail.
                const Vector3f& least = record.sizeAnimation.initValue;
                const Vector3f& most = record.sizeRandomAnimation.initValue;
                CHECK(record.sizeRandomEnable != 0);
                CHECK(least.x >= 4.0f * least.z);
                CHECK(most.x >= 4.0f * most.z);
                const f64 born = 0.5 * static_cast<f64>(least.x + most.x) * record.tailLength;
                INFO("a ray's length as it is born " << born);
                CHECK(born >= 1.9);
                CHECK(born <= 2.6);
                ++rays;
            }
        }
        if (l.layer == "FlareSimpleBW") {
            REQUIRE_FALSE(l.particles.empty());
            for (const cross::Sc2ParticleSpec& spec : l.particles) {
                const m3::ParticleEmitter& record = spec.record;
                CHECK(record.instanceType == m3::ParticleInstanceType::SingleAxis);
                // Along z alone, and many sizes long: 6.9 on a size of 0.03.
                CHECK(std::abs(record.instanceAngle.x) <= 1e-4f * record.instanceAngle.z);
                CHECK(std::abs(record.instanceAngle.y) <= 1e-4f * record.instanceAngle.z);
                CHECK(record.instanceAngle.z >= 50.0f);
                // A beam's length is held: one size over life, drawn over
                // the length's range about its mean (5 to 10 about 7.1, as
                // 4.8 to 9.5), so the longest is twice the shortest and
                // none follows the width's curve.
                const Vector3f& least = record.sizeAnimation.initValue;
                const Vector3f& most = record.sizeRandomAnimation.initValue;
                CHECK(least.x == least.y);
                CHECK(least.y == least.z);
                CHECK(most.x == most.z);
                CHECK(record.sizeRandomEnable != 0);
                CHECK_THAT(most.x / least.x, Catch::Matchers::WithinAbs(2.0, 0.05));
                const f64 longest = 0.5 * static_cast<f64>(record.instanceAngle.z) * most.x;
                INFO("the longest beam's half height " << longest);
                CHECK(longest >= 4.5);
                CHECK(longest <= 5.1);
                ++beams;
            }
        }
        if (l.layer == "FlareSimple01BW2" || l.layer == "FlareSimple01BW3") {
            REQUIRE_FALSE(l.particles.empty());
            for (const cross::Sc2ParticleSpec& spec : l.particles) {
                const m3::ParticleEmitter& record = spec.record;
                CHECK(record.velocityType == 1u);
                // Inward, at 2.5 times a place 1 to 2 from the centre.
                CHECK(record.initialSpeed.initValue <= -2.5f);
                CHECK(record.initialSpeedRandom.initValue >= -5.1f);
                CHECK(record.initialSpeedRandom.initValue < 0.0f);
                ++streaks;
            }
        }
    }
    CHECK(beams >= 1);
    CHECK(streaks >= 2);
    CHECK(rays >= 2);
    CHECK(ledger.find("FlareSimple02BW: billboard: a streak whose length follows a curve of its "
                      "own") != std::string::npos);
    CHECK(ledger.find("FlareSimple02BW: billboard: a quad off the point the velocity moves by "
                      "0.30 of a length that changes") != std::string::npos);
    CHECK(ledger.find("FlareSimpleBW: billboard: its axis lies one way at a length each particle "
                      "draws") != std::string::npos);
    CHECK(ledger.find("FlareSimpleBW: billboard: spheroid") == std::string::npos);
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
        /// How the record reads its texture (F1): -1 a mirror.
        Vector2f tiling{1.0f, 1.0f};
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
         caps, false, {}, 0.0f, 0.05f, "50.0", {-1.0f, 1.0f}},
        {"capsule", "AxisAlignedCapsule", 4, point, flying, "l1 * 0.5.xxx", "", "0.1", T::Tail,
         caps},
        {"axis_fixed", "AxisAligned", 2, point, flying, "l1 * (0.8 / sqrt(dot(l1, l1))).xxx", "",
         "0.1", T::Tail, 0.8f / 0.2f, true},
        // Against the velocity, as Garek's rays: the texture turned a half turn.
        {"axis_back", "AxisAligned", 2, point, flying, "l1 * (0.0 - 0.5).xxx", "", "0.1", T::Tail,
         0.5f / 0.2f, false, {}, 0.0f, 0.05f, "50.0", {-1.0f, -1.0f}},
        {"spheroid_back", "AxisAlignedSpheroid", 3, point, flying, "l1 * (0.0 - 0.5).xxx", "",
         "0.1", T::Tail, caps, false, {}, 0.0f, 0.05f, "50.0", {1.0f, -1.0f}},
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
         T::SingleAxis, 0.0f, false, {0, 0, 4}, 0.0f, 0.05f, "50.0", {-1.0f, 1.0f}},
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
            CHECK(fit.layers[0].particles[0].look.uvTiling.x == probe.tiling.x);
            CHECK(fit.layers[0].particles[0].look.uvTiling.y == probe.tiling.y);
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

// Fix plan F1: an axial quad shows its texture the source's way up. The
// source's quad as the game lays it (`TAxialBillboarderQuadImpl<0>::Align`,
// `CBillboarder::FillTexcoords`: V = 0 at +Axis0, U = 1 across
// (p − eye) × Axis0, the spheroid's side negated), against StarCraft II's
// corners (`ExpandQuad`) read through the tiling the fit gives the record:
// the texel at each corner must be the source's.
TEST_CASE("corn_sc2: an axial quad reads its texture the source's way up", "[cornsc2]") {
    namespace sc2p = renderer::particle::sc2;
    using T = m3::ParticleInstanceType;
    const auto unit = [](Vector3f a) {
        const f32 l = std::sqrt(a.x * a.x + a.y * a.y + a.z * a.z);
        return Vector3f{a.x / l, a.y / l, a.z / l};
    };
    const auto dot = [](Vector3f a, Vector3f b) { return a.x * b.x + a.y * b.y + a.z * b.z; };
    const auto cross = [](Vector3f a, Vector3f b) {
        return Vector3f{a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
    };
    const Vector3f dirs[] = {{1, 0, 0}, {0.3f, 0.4f, 0.866f}, {-0.6f, 0.2f, -0.3f}};
    const Vector3f eyes[] = {{0, -6, 1}, {4, 3, 5}, {-5, 1, -2}};
    for (const u32 mode : {2u, 3u})
        for (const T type : {T::Tail, T::Trail, T::SingleAxis})
            for (const f64 along : {1.0, -1.0}) {
                if (type == T::SingleAxis && along < 0.0)
                    continue; // its angle is Axis0 itself
                const Vector2f tiling = corn_fit::AxialTiling(mode, type, along);
                for (const Vector3f& dir : dirs)
                    for (const Vector3f& eye : eyes) {
                        INFO("mode " << mode << " type " << static_cast<u32>(type) << " along "
                                     << along << " dir (" << dir.x << " " << dir.y << " " << dir.z
                                     << ") eye (" << eye.x << " " << eye.y << " " << eye.z << ")");
                        const Vector3f d = unit(dir);
                        // The record's direction, and the source's Axis0 on it.
                        const Vector3f axis{static_cast<f32>(along) * d.x,
                                            static_cast<f32>(along) * d.y,
                                            static_cast<f32>(along) * d.z};
                        sc2p::QuadInput v;
                        v.deathTime = 1.0f;
                        sc2p::QuadFlags fl;
                        fl.instanceType = static_cast<u32>(type);
                        fl.fixedTailLength = true;
                        if (type == T::SingleAxis) {
                            v.instanceVec = d;
                        } else {
                            v.velocity = d;
                            v.instanceVec = {1.0f, 0.0f, 0.0f};
                        }
                        sc2p::QuadCamera cam;
                        cam.eye = eye;
                        cam.direction = unit({-eye.x, -eye.y, -eye.z});
                        const sc2p::QuadResult q = sc2p::ExpandQuad(v, sc2p::QuadBatch{}, cam, fl);
                        Vector3f centre{0, 0, 0};
                        for (const sc2p::QuadCorner& c : q.corner)
                            centre = {centre.x + c.position.x / 4, centre.y + c.position.y / 4,
                                      centre.z + c.position.z / 4};
                        Vector3f side = unit(cross(Vector3f{-eye.x, -eye.y, -eye.z}, axis));
                        if (mode == 3)
                            side = {-side.x, -side.y, -side.z};
                        for (const sc2p::QuadCorner& c : q.corner) {
                            const Vector3f off{c.position.x - centre.x, c.position.y - centre.y,
                                               c.position.z - centre.z};
                            const f32 wantV = dot(off, axis) > 0.0f ? 0.0f : 1.0f;
                            const f32 wantU = dot(off, side) > 0.0f ? 1.0f : 0.0f;
                            const f32 u = (c.plainUv.x - 0.5f) * tiling.x + 0.5f;
                            const f32 vv = (c.plainUv.y - 0.5f) * tiling.y + 0.5f;
                            CHECK(u == wantU);
                            CHECK(vv == wantV);
                        }
                    }
            }
    // The mapping switch alone moves nothing: a single image on the flipbook
    // mapping reads the quad's own corners.
    sc2p::QuadInput v;
    v.deathTime = 1.0f;
    v.velocity = {1.0f, 0.0f, 0.0f};
    v.instanceVec = {1.0f, 0.0f, 0.0f};
    sc2p::QuadFlags fl;
    fl.instanceType = static_cast<u32>(T::Tail);
    fl.flipbookUv = true;
    const sc2p::QuadResult q = sc2p::ExpandQuad(v, sc2p::QuadBatch{}, sc2p::QuadCamera{}, fl);
    for (const sc2p::QuadCorner& c : q.corner) {
        CHECK(c.uv.x == c.plainUv.x);
        CHECK(c.uv.y == c.plainUv.y);
    }
    // And the record's layers: a mirrored one on the explicit mapping, its
    // tiling off the null; an unmirrored one on the flipbook's.
    for (const bool mirrored : {false, true}) {
        cross::Sc2ParticleSpec spec = SkeletonRecord(Mutation{});
        spec.look.texture = kProbeTextureSc2;
        if (mirrored)
            spec.look.uvTiling = {-1.0f, -1.0f};
        const std::vector<u8> bytes = ExportHost(SkeletonHost(), ByName({{"Skeleton", spec}}));
        const m3::Model read = m3::Parser().parse(std::span<const u8>(bytes));
        REQUIRE(!read.particleEmitters.empty());
        const m3::MaterialMap& map = read.materialMaps.at(read.particleEmitters[0].materialIndex);
        REQUIRE(map.materialType == m3::MaterialType::Standard);
        const m3::StandardMaterial& mat = read.standardMaterials.at(map.materialIndex);
        INFO("mirrored " << mirrored);
        for (const auto* layer : {&mat.diffuseLayer, &mat.alphaLayer1}) {
            REQUIRE(layer->has_value());
            const m3::TextureLayer& l = **layer;
            CHECK((l.uvMapping == m3::UVMappingMode::ExplicitUV0) == mirrored);
            CHECK(m3::hasFlag(l.flags, m3::TextureLayerFlag::ParticleUVFlipbook) == !mirrored);
            CHECK(l.uvTiling.initValue.x == (mirrored ? -1.0f : 1.0f));
            CHECK(l.uvTiling.initValue.y == (mirrored ? -1.0f : 1.0f));
            CHECK(l.uvTiling.nullValue.x == 1.0f);
            CHECK(l.uvTiling.nullValue.y == 1.0f);
        }
    }
}

// Fix plan F2: a quad's axes read at rest are in the effect's frame, which the
// game spawns turned +90° about z on its node (`kCornFxSpawnFrameRotation`),
// and which the node's turn in the clip that plays it turns again. The Great
// Hall's work glow: an axis along the emitter's −Y, on a node turned −32°.
TEST_CASE("corn_sc2: a quad's axes read at rest turn with the frame its node plays in",
          "[cornsc2]") {
    const std::string still = "        internal_411b4b74 = #f32x3(0.0, 0.0, 0.0);\n"
                              "        internal_116a6adc = #f32x3(0.0, 0.0, 0.0);\n";
    const std::vector<std::pair<std::string, std::string>> code = {
        {"    BillboardingMode = ScreenAligned;\n", "    BillboardingMode = AxisAligned;\n"},
        {"            \"n28__Color\" : f32x4;\n",
         "            \"n28__Color\" : f32x4;\n            \"n28__Axis\" : f32x3;\n"},
        {"        n28__Size = v4;\n",
         "        n28__Size = 0.1;\n        n28__Axis = coord_space.local_to_world_direction("
         "#f32x3(0.0, -3.0, 0.0));\n"},
        {"        \"n28__Color\" -> Color;\n",
         "        \"n28__Color\" -> Color;\n        \"n28__Axis\" -> Axis0;\n"}};
    const corn_sim::Built built = corn_sim::BuildBundle(
        LawProbe("    ShapeType = Sphere;\n    Radius = 0.0;\n", still, code), "skeleton.cfxb");
    INFO(built.log);
    REQUIRE(built.ok);
    const std::vector<u8> pkb = ReadAll(built.pkb);
    for (const f32 deg : {0.0f, -32.0f}) {
        INFO("node turned " << deg << " deg");
        mdx::Model host = SkeletonHost();
        const f32 half = deg * std::numbers::pi_v<f32> / 360.0f;
        mdx::Track<Quaternion> turn;
        turn.isUsed = true;
        turn.interpolationType = mdx::InterpolationType::Linear;
        turn.globalSequenceId = 0xFFFFFFFFu;
        turn.timestamps = {0, 30000};
        turn.keys_data = {Quaternion{0.0f, 0.0f, std::sin(half), std::cos(half)},
                          Quaternion{0.0f, 0.0f, std::sin(half), std::cos(half)}};
        turn.keyCount = 2;
        host.cornEmitters[0].node.rotationTracks = turn;
        wem::MdxConverter converter;
        auto imported = converter.fromMdx(host);
        REQUIRE(imported.ok());
        wem::Document document = std::move(*imported.value);
        wem::Diagnostics diagnostics;
        const auto out = corn_fit::CrossCorn(
            document, [&](const std::string&) { return std::optional<std::vector<u8>>(pkb); },
            diagnostics);
        REQUIRE(out.size() == 1);
        REQUIRE(!out[0].particles.empty());
        const m3::ParticleEmitter& p = out[0].particles[0].record;
        REQUIRE(p.instanceType == m3::ParticleInstanceType::SingleAxis);
        // −Y turned +90° is +X, then by the node.
        const f32 rad = deg * std::numbers::pi_v<f32> / 180.0f;
        const Vector3f want{std::cos(rad), std::sin(rad), 0.0f};
        const Vector3f a = p.instanceAngle;
        const f32 len = std::sqrt(a.x * a.x + a.y * a.y + a.z * a.z);
        REQUIRE(len > 0.0f);
        CHECK_THAT(a.x / len, Catch::Matchers::WithinAbs(want.x, 1e-3));
        CHECK_THAT(a.y / len, Catch::Matchers::WithinAbs(want.y, 1e-3));
        CHECK_THAT(a.z / len, Catch::Matchers::WithinAbs(want.z, 1e-3));
    }
}

// Fix plan F2: the Death Knight's frost follows its sword's place while it
// falls in the world's axes, born along the blade as the sword stands. Its
// line of births outweighs what it falls, so it keeps the sword's turn rather
// than a child undoing it (which laid the line where the blade is at rest).
TEST_CASE("corn_sc2: a follower whose shape outweighs its fall keeps its emitter's turn",
          "[cornsc2][casc]") {
    io::FileContentProvider provider;
    provider.SetGame(ProductId::Wc3);
    provider.SetInstallPath(provider.GamePath(ProductId::Wc3));
    if (!provider.HasCasc())
        SKIP("no Warcraft III storage");
    provider.SetArtTier(Wc3ArtTier::Definitive);
    const std::optional<std::vector<u8>> pkb = provider.ReadFile("SharedFX/FrostSword/Frost.pkb");
    REQUIRE(pkb);
    const corn_read::ReadResult read = corn_read::ReadEffect(*pkb);
    REQUIRE(read.model);
    corn_fit::FitOptions options;
    options.clips = {{3.8f}};
    const corn_fit::EffectFit fit = corn_fit::FitEffect(*read.model, options);
    REQUIRE(fit.layers.size() == 1);
    REQUIRE(!fit.layers[0].particles.empty());
    CHECK_FALSE(fit.layers[0].particles[0].worldAxes);
    bool said = false;
    for (const corn_fit::LedgerLine& l : fit.ledger)
        said = said || l.what.find("kept in the emitter's") != std::string::npos;
    CHECK(said);
}

// The HD Skeleton Mage's staff smoke follows its emitter's place, born still
// and lifted up the world's z, on a node that lies on its side as it stands.
// A turn about z alone leaves a lift along it as it was: the step is read
// with the emitter tilted too, so the smoke keeps the world's axes and rises.
TEST_CASE("corn_sc2: a follower lifted up the world's z keeps the world's axes",
          "[cornsc2][casc]") {
    io::FileContentProvider provider;
    provider.SetGame(ProductId::Wc3);
    provider.SetInstallPath(provider.GamePath(ProductId::Wc3));
    if (!provider.HasCasc())
        SKIP("no Warcraft III storage");
    provider.SetArtTier(Wc3ArtTier::Reforged);
    const std::optional<std::vector<u8>> pkb =
        provider.ReadFile("units/undead/skeletonmage/skeletonmage.pkb");
    REQUIRE(pkb);
    const corn_read::ReadResult read = corn_read::ReadEffect(*pkb);
    REQUIRE(read.model);
    corn_fit::FitOptions options;
    options.clips = {{3.0f}};
    const corn_fit::EffectFit fit = corn_fit::FitEffect(*read.model, options);
    const corn_fit::LayerFit* smoke = nullptr;
    for (const corn_fit::LayerFit& lf : fit.layers)
        if (lf.layer == "SmokeWispy2x2")
            smoke = &lf;
    REQUIRE(smoke != nullptr);
    REQUIRE(!smoke->particles.empty());
    CHECK(smoke->particles[0].worldAxes);
    bool said = false;
    for (const corn_fit::LedgerLine& l : fit.ledger)
        said = said || (l.layer == "SmokeWispy2x2" &&
                        l.what.find("steps in the world's axes") != std::string::npos);
    CHECK(said);
}

// The DE Hero Farseer's club glow: a head runs up the club in 0.06 s, a
// flare every 0.1 units, each handed its place lerped along the head's step
// (cornflakes' `buildPayloadElement`). Laid as a trail, two steps would lay
// it in two clumps; born where the kicks hand their places, its flares fill
// the club, 1.2 long.
TEST_CASE("corn_sc2: a head gone in a few steps hands its children their places along it",
          "[cornsc2][casc]") {
    io::FileContentProvider provider;
    provider.SetGame(ProductId::Wc3);
    provider.SetInstallPath(provider.GamePath(ProductId::Wc3));
    if (!provider.HasCasc())
        SKIP("no Warcraft III storage");
    provider.SetArtTier(Wc3ArtTier::Definitive);
    const std::optional<std::vector<u8>> pkb =
        provider.ReadFile("sharedfx/hero_glow/weapon_glow_drumstick.pkb");
    REQUIRE(pkb);
    const corn_read::ReadResult read = corn_read::ReadEffect(*pkb);
    REQUIRE(read.model);
    corn_fit::FitOptions options;
    options.clips = {{3.0f}};
    const corn_fit::EffectFit fit = corn_fit::FitEffect(*read.model, options);
    const corn_fit::LayerFit* glow = nullptr;
    for (const corn_fit::LayerFit& lf : fit.layers)
        if (lf.layer == "FlareSimple02BW")
            glow = &lf;
    REQUIRE(glow != nullptr);
    REQUIRE(glow->particles.size() == 1);
    const m3::ParticleEmitter& record = glow->particles[0].record;
    CHECK((record.flags & m3::ParticleFlag::SpawnTrailingParticles) == m3::ParticleFlag::None);
    const f32 along = std::max({record.shapeOuter.initValue.x, record.shapeOuter.initValue.y,
                                record.shapeOuter.initValue.z});
    INFO("the box its flares fill, " << along << " along the club");
    CHECK_THAT(along, Catch::Matchers::WithinAbs(1.2, 0.05));
}

// Fix plan F5: a distortion renderer pulls the scene as Warcraft III's does:
// the two shaders' pulls agree at the game camera and part as 1/z against
// 1/sqrt(z) away from it; the Goblin Alchemist's Morph wave crosses as a DIS_
// on its map, not as an untextured opaque plane.
TEST_CASE("corn_sc2: a distortion renderer crosses as a displacement of the game's pull",
          "[cornsc2][casc]") {
    const f64 fov = 70.0 * std::numbers::pi / 180.0;
    const f64 strength = corn_fit::DistortionStrength(1.0);
    CHECK_THAT(corn_fit::Sc2DistortionPull(strength, 1650.0, fov),
               Catch::Matchers::WithinRel(corn_fit::Wc3DistortionPull(1650.0), 1e-9));
    for (const f64 z : {825.0, 1200.0, 2400.0, 3300.0}) {
        const f64 ratio =
            corn_fit::Sc2DistortionPull(strength, z, fov) / corn_fit::Wc3DistortionPull(z);
        CHECK_THAT(ratio, Catch::Matchers::WithinRel(std::sqrt(1650.0 / z), 1e-9));
    }
    CHECK(strength > 0.5);
    CHECK(strength < 10.0);

    // The lib writes the look as a DIS_ on its map.
    cross::Sc2ParticleSpec spec = SkeletonRecord(Mutation{});
    spec.look.texture = kProbeTextureSc2;
    spec.look.displace = static_cast<f32>(strength);
    const std::vector<u8> bytes = ExportHost(SkeletonHost(), ByName({{"Skeleton", spec}}));
    const m3::Model read = m3::Parser().parse(std::span<const u8>(bytes));
    REQUIRE(!read.particleEmitters.empty());
    const m3::MaterialMap& map = read.materialMaps.at(read.particleEmitters[0].materialIndex);
    REQUIRE(map.materialType == m3::MaterialType::Displacement);
    const m3::DisplacementMaterial& dis = read.displacementMaterials.at(map.materialIndex);
    CHECK_THAT(dis.strength.initValue, Catch::Matchers::WithinRel(static_cast<f32>(strength), 1e-6f));
    REQUIRE(dis.normalMap.has_value());
    CHECK(dis.normalMap->texturePath.find("probe_white") != std::string::npos);

    io::FileContentProvider provider;
    provider.SetGame(ProductId::Wc3);
    provider.SetInstallPath(provider.GamePath(ProductId::Wc3));
    if (!provider.HasCasc())
        SKIP("no Warcraft III storage");
    provider.SetArtTier(Wc3ArtTier::Definitive);
    const std::optional<std::vector<u8>> pkb =
        provider.ReadFile("SharedFX/HEROGoblinALCHEMIST/ChemicalRageMorph.pkb");
    REQUIRE(pkb);
    const corn_read::ReadResult effect = corn_read::ReadEffect(*pkb);
    REQUIRE(effect.model);
    corn_fit::FitOptions options;
    options.clips = {{1.0f}};
    const corn_fit::EffectFit fit = corn_fit::FitEffect(*effect.model, options);
    bool wave = false;
    for (const corn_fit::LayerFit& l : fit.layers) {
        if (l.layer != "DistortionWave")
            continue;
        wave = true;
        REQUIRE(!l.particles.empty());
        CHECK(l.particles[0].look.displace > 0.0f);
        CHECK(l.particles[0].look.texture.find("distortion_wave") != std::string::npos);
    }
    CHECK(wave);
}

// Fix plan F6: one gate per layer. The Definitive Tree of Life's guide plays
// the Tree of Eternity in "Stand Upgrade First Second" (its name holds
// "Second"), and its KPPE holds 0 there: nothing of it is born, records,
// baked quads born by the multiplier and the riders on them alike.
TEST_CASE("corn_sc2: a clip the multiplier starves births no record or quad or rider",
          "[cornsc2][casc]") {
    io::FileContentProvider provider;
    provider.SetGame(ProductId::Wc3);
    provider.SetInstallPath(provider.GamePath(ProductId::Wc3));
    if (!provider.HasCasc())
        SKIP("no Warcraft III storage");
    provider.SetArtTier(Wc3ArtTier::Definitive);
    const std::optional<std::vector<u8>> bytes =
        provider.ReadFile("buildings\\nightelf\\treeoflife\\treeoflife.mdx");
    REQUIRE(bytes);
    mdx::Parser parser(mdx::Parser::UpgradeMode::PreserveOriginal);
    wem::MdxConverter converter;
    auto imported = converter.fromMdx(parser.parse(std::span<const u8>(*bytes)));
    REQUIRE(imported.ok());
    wem::Document document = std::move(*imported.value);
    wem::Diagnostics diagnostics;
    const auto out = corn_fit::CrossCorn(
        document, [&](const std::string& p) { return provider.ReadFile(p); }, diagnostics);
    u32 clip = wem::kInvalidIndex;
    for (u32 c = 0; c < document.clips.size(); ++c)
        if (document.clips[c].name.rfind("Stand Upgrade First Second", 0) == 0)
            clip = c;
    REQUIRE(clip != wem::kInvalidIndex);
    // The most a record's rate keys anywhere in the clip, its squirts too.
    const auto bornIn = [&](const cross::Sc2ParticleSpec& spec) {
        f32 most = spec.record.emissionRate.animId == 0 ? spec.record.emissionRate.initValue : 0.0f;
        bool keyed = false;
        if (spec.record.emissionRate.animId != 0)
            for (const auto& [c, track] : spec.keys.at(spec.record.emissionRate.animId - 1))
                if (c == clip) {
                    keyed = true;
                    for (std::size_t i = 0; i < track.times.size(); ++i) {
                        f32 v = 0.0f;
                        std::memcpy(&v, track.values.data() + i * sizeof v, sizeof v);
                        most = std::max(most, v);
                    }
                }
        if (spec.record.emissionRate.animId != 0 && !keyed)
            most = spec.record.emissionRate.initValue;
        if (spec.record.squirtAmount.animId != 0)
            for (const auto& [c, track] : spec.keys.at(spec.record.squirtAmount.animId - 1))
                if (c == clip && !track.times.empty())
                    most = std::max(most, 1.0f);
        return most;
    };
    u32 checked = 0;
    for (const cross::Sc2CornCrossing& crossing : out) {
        const std::string& node = document.models[0].nodes.nodes[crossing.node].name;
        if (node.rfind("ToE_Hands", 0) != 0)
            continue;
        INFO("node " << node);
        for (const cross::Sc2ParticleSpec& spec : crossing.particles)
            CHECK(bornIn(spec) == 0.0f);
        for (const cross::Sc2BakedSprite& sprite : crossing.sprites) {
            CHECK(std::find(sprite.hidden.begin(), sprite.hidden.end(), clip) != sprite.hidden.end());
            for (const cross::Sc2ParticleSpec& rider : sprite.riders)
                CHECK(bornIn(rider) == 0.0f);
            ++checked;
        }
    }
    CHECK(checked > 0);
}

// Fix plan F4: a spawner whose instances each hand a running index to the few
// they kick reads it from 0 in each (cornflakes' `spawnIndexBase`). The
// twin-blade's L4 is a blade's side, index·2 − 1: read as a count running on
// over every instance, its sprites flew far out and laid 160 times the
// runtime's.
TEST_CASE("corn_sc2: a spawner handing each of its few kicks an index births as the runtime does",
          "[cornsc2][casc]") {
    std::string skip;
    const std::vector<u8> pkb = FromStorage("sharedfx/hero_glow/weapon_glow_twinblade.pkb", skip);
    if (!skip.empty())
        SKIP(skip);
    REQUIRE(!pkb.empty());
    const corn_read::ReadResult read = corn_read::ReadEffect(pkb);
    REQUIRE(read.model);
    corn_fit::FitOptions options;
    options.clips = {{30.0f}};
    const corn_fit::EffectFit fit = corn_fit::FitEffect(*read.model, options);
    f64 rate = 0.0;
    for (const corn_fit::LayerFit& l : fit.layers)
        if (l.layer == "FlareSimpleBW")
            for (const cross::Sc2ParticleSpec& spec : l.particles)
                rate += spec.record.emissionRate.initValue;
    const std::optional<er::Recording> played = RecordStill(pkb, 1);
    REQUIRE(played);
    std::size_t layer = 0;
    while (layer < read.model->layers.size() && read.model->layers[layer].name != "FlareSimpleBW")
        ++layer;
    REQUIRE(layer < played->layers.size());
    f64 born = 0.0;
    for (const u32 n : played->BirthsPerFrame(layer))
        born += n;
    const f64 runtime = born * 30.0 / kFrames;
    INFO("the runtime births " << runtime << " a second, the record " << rate);
    REQUIRE(runtime > 0.0);
    CHECK(rate > 0.5 * runtime);
    CHECK(rate < 2.0 * runtime);
}

// Fix plan F7: a trail laid by distance on a host no missile data names is
// laid as its node moves in the clips that play it. The Tree of Ages' hands
// sway at about 27 units a second; flown at the nominal 900, their riders
// laid 90 sprites a second where the game lays a few.
TEST_CASE("corn_sc2: a trail by distance on a standing host is laid at its node's speed",
          "[cornsc2][casc]") {
    io::FileContentProvider provider;
    provider.SetGame(ProductId::Wc3);
    provider.SetInstallPath(provider.GamePath(ProductId::Wc3));
    if (!provider.HasCasc())
        SKIP("no Warcraft III storage");
    provider.SetArtTier(Wc3ArtTier::Definitive);
    const std::optional<std::vector<u8>> bytes =
        provider.ReadFile("buildings\\nightelf\\treeoflife\\treeoflife.mdx");
    REQUIRE(bytes);
    mdx::Parser parser(mdx::Parser::UpgradeMode::PreserveOriginal);
    wem::MdxConverter converter;
    auto imported = converter.fromMdx(parser.parse(std::span<const u8>(*bytes)));
    REQUIRE(imported.ok());
    wem::Document document = std::move(*imported.value);
    // In StarCraft II's units, as staging leaves the document `CrossCorn` takes.
    wem::RescaleDocument(document, 0.01f);
    wem::Diagnostics diagnostics;
    const auto out = corn_fit::CrossCorn(
        document, [&](const std::string& p) { return provider.ReadFile(p); }, diagnostics);
    u32 riders = 0;
    for (const cross::Sc2CornCrossing& crossing : out) {
        const std::string& node = document.models[0].nodes.nodes[crossing.node].name;
        if (node.rfind("ToA_Hands", 0) != 0)
            continue;
        INFO("node " << node);
        for (const cross::Sc2BakedSprite& sprite : crossing.sprites)
            for (const cross::Sc2ParticleSpec& rider : sprite.riders) {
                CHECK(rider.record.emissionRate.initValue > 0.0f);
                CHECK(rider.record.emissionRate.initValue < 10.0f);
                ++riders;
            }
    }
    CHECK(riders > 0);
}

// Fix plan F8: the Tree of Ages' stars are no turbulence. Each SilverStar2
// lives on, turned about the effect's z at 80 to 120 degrees a second
// (`radians.sincos` of its age), its arm 0.77 to 0.96 out, and bobbing on a
// loop of its own: no one loop holds the two. The bake splits the turn off
// onto a bone, keys the rest on its loop, and the trail it lays rides the
// arm's end.
TEST_CASE("corn_sc2: a star on an orbit bakes on a turning bone with its trail riding it",
          "[cornsc2][casc]") {
    std::string skip;
    const std::vector<u8> pkb = FromStorage("buildings/nightelf/treeoflife/treeofages.pkb", skip);
    if (!skip.empty())
        SKIP(skip);
    REQUIRE(!pkb.empty());
    const corn_read::ReadResult read = corn_read::ReadEffect(pkb);
    REQUIRE(read.model);
    corn_fit::FitOptions options;
    options.clips = {{30.0f}};
    const corn_fit::EffectFit fit = corn_fit::FitEffect(*read.model, options);
    std::string ledger;
    for (const corn_fit::LedgerLine& l : fit.ledger)
        ledger += "\n  " + l.layer + ": " + l.what;
    INFO("ledger:" << ledger);
    // The reading itself: the place splits into a turn and a loop.
    for (const corn_read::Layer& layer : read.model->layers)
        if (layer.name == "SilverStar2") {
            const corn_dag::BakeReading r = corn_dag::ReadBake(*read.model, layer, 3, {"pPosition"});
            INFO("why: " << r.why);
            REQUIRE(r.why.empty());
            REQUIRE(!r.particles.empty());
            for (const corn_dag::BakeReading::Particle& p : r.particles) {
                REQUIRE(!p.orbit.empty());
                CHECK(p.orbit[0] != 0.0);
            }
        }
    u32 stars = 0;
    for (const corn_fit::LayerFit& l : fit.layers) {
        if (l.layer != "SilverStar2")
            continue;
        for (const cross::Sc2BakedSprite& s : l.sprites) {
            const f64 degrees = std::abs(s.orbit) * 180.0 / std::numbers::pi;
            const f64 arm = std::hypot(s.arm.x, s.arm.y);
            INFO("orbit " << degrees << " degrees a second, arm " << arm);
            CHECK(degrees > 79.0);
            CHECK(degrees < 121.0);
            CHECK(arm > 0.7);
            CHECK(arm < 1.0);
            ++stars;
        }
    }
    CHECK(stars > 0);
    bool trail = false;
    for (const corn_fit::LayerFit& l : fit.layers)
        for (const corn_fit::LayerFit::Ride& r : l.riding)
            if (l.layer == "FlareSimple01BW" && r.layer == "SilverStar2") {
                trail = true;
                // Left where it is born, not turned with the arm.
                for (const cross::Sc2ParticleSpec& spec : l.particles)
                    CHECK((spec.record.additionalFlags & m3::ParticleAdditionalFlag::WorldSpace) ==
                          m3::ParticleAdditionalFlag::WorldSpace);
            }
    CHECK(trail);
}

// Fix plan F8: the Tree of Ages' mortal stars. SilverStar lives 2 to 2.4 s,
// turned about the effect's z at 30 to 120 degrees a second off the clock
// read as its own age (`scene.time − sBirthTime`), 0.6 to 0.84 out, and
// rising on a curve. Its records ride bones spinning at its speeds, as few
// as keep each star within a twelfth of a turn of its own over its life,
// born round the ring and rising in the bone's frame (D§12.2).
TEST_CASE("corn_sc2: a star that circles its emitter crosses on bones spinning at its speeds",
          "[cornsc2][casc]") {
    std::string skip;
    const std::vector<u8> pkb = FromStorage("buildings/nightelf/treeoflife/treeofages.pkb", skip);
    if (!skip.empty())
        SKIP(skip);
    REQUIRE(!pkb.empty());
    const corn_read::ReadResult read = corn_read::ReadEffect(pkb);
    REQUIRE(read.model);
    corn_fit::FitOptions options;
    options.clips = {{30.0f}};
    const corn_fit::EffectFit fit = corn_fit::FitEffect(*read.model, options);
    std::string ledger;
    for (const corn_fit::LedgerLine& l : fit.ledger)
        if (l.layer == "SilverStar" || l.layer == "FlareSimpleBW2")
            ledger += "\n  " + l.layer + ": " + l.what;
    INFO("ledger:" << ledger);
    constexpr f64 kDeg = std::numbers::pi / 180.0;
    for (const char* name : {"SilverStar", "FlareSimpleBW2"}) {
        INFO("layer " << name);
        const corn_read::Layer* layer = nullptr;
        for (const corn_read::Layer& l : read.model->layers)
            if (l.name == name)
                layer = &l;
        REQUIRE(layer != nullptr);
        // The reading: a turn of each star's own, and in the frame turning
        // with it a rise the law follows to a fifth of its travel (it eases
        // in and out, which a launch under a drag and a gravity cannot).
        const corn_dag::LayerReading reading = corn_dag::Classify(*read.model, *layer);
        INFO("why: " << reading.motion.why);
        REQUIRE(reading.motion.classified);
        REQUIRE(!reading.motion.orbits.empty());
        CHECK(reading.motion.pathError <= 0.2);
        CHECK(reading.motion.gravity[2] > 0.0);
        // Its speeds, off their draw's ends by the curve's sideways wobble.
        const f64 fastest = std::string(name) == "SilverStar" ? 120.0 : 60.0;
        const f64 slowest = std::string(name) == "SilverStar" ? 30.0 : 20.0;
        for (const f64 w : reading.motion.orbits) {
            CHECK(std::abs(w) >= slowest * kDeg * 0.98);
            CHECK(std::abs(w) <= fastest * kDeg * 1.02);
        }
        // The fit: every record spins, every star within a twelfth of a turn
        // of a bone over its longest life.
        std::vector<f32> spins;
        u32 records = 0;
        for (const corn_fit::LayerFit& l : fit.layers) {
            if (l.layer != name)
                continue;
            for (const cross::Sc2ParticleSpec& spec : l.particles) {
                CHECK(spec.spin != 0.0f);
                if (std::find(spins.begin(), spins.end(), spec.spin) == spins.end())
                    spins.push_back(spec.spin);
                // Local to the bone, so it turns with it.
                CHECK((spec.record.additionalFlags & m3::ParticleAdditionalFlag::WorldSpace) !=
                      m3::ParticleAdditionalFlag::WorldSpace);
                CHECK(spec.record.emitterShape == m3::EmitterShape::Cylinder);
                CHECK(spec.record.outerRadius.initValue < 0.85f * (fastest == 120.0 ? 1.0f : 0.6f));
                CHECK(spec.record.innerRadius.initValue > 0.55f * (fastest == 120.0 ? 1.0f : 0.6f));
                ++records;
            }
        }
        CHECK(records > 0);
        CHECK(spins.size() >= 2);
        for (const f64 w : reading.motion.orbits) {
            f64 off = 1e300;
            for (const f32 s : spins)
                off = std::min(off, std::abs(w - s));
            CHECK(off * 2.4 <= std::numbers::pi / 6.0 + 1e-6);
        }
    }

    // The lib: records of one speed share a bone spinning on a global loop,
    // each on a child of it.
    cross::Sc2ParticleSpec spec;
    spec.record = cross::Sc2RestParticle();
    spec.look.texture = kProbeTextureSc2;
    spec.spin = static_cast<f32>(75.0 * kDeg);
    cross::Sc2ParticleSpec other = spec;
    other.offset = {0.0f, 0.0f, 0.5f};
    std::size_t crossings = 0;
    const std::vector<u8> bytes = ExportHost(SkeletonHost(), [&](const wem::Document& staged) {
        std::vector<cross::Sc2CornCrossing> out;
        for (u32 n = 0; n < staged.models[0].nodes.size(); ++n)
            if (staged.models[0].nodes.nodes[n].kind == wem::NodeKind::Wc3CornEmitter) {
                cross::Sc2CornCrossing c;
                c.node = n;
                c.particles = {spec, other};
                out.push_back(std::move(c));
            }
        crossings = out.size();
        return out;
    });
    const m3::Model m3read = m3::Parser().parse(std::span<const u8>(bytes));
    REQUIRE(m3read.particleEmitters.size() >= 2);
    std::vector<std::size_t> spinning;
    // Named for it, as its children are after it.
    const auto named = [&](std::size_t b) {
        return b < m3read.bones.size() && m3read.bones[b].name.find("_spin") != std::string::npos;
    };
    for (std::size_t b = 0; b < m3read.bones.size(); ++b)
        if (named(b) && !named(m3read.bones[b].parentIndex))
            spinning.push_back(b);
    // One bone for the speed in each crossing, its rotation keyed; each
    // record on it or on a child of it (the unmoved one's identity child
    // folds into it).
    REQUIRE(crossings > 0);
    REQUIRE(spinning.size() == crossings);
    const auto spins = [&](std::size_t b) {
        return std::find(spinning.begin(), spinning.end(), b) != spinning.end();
    };
    for (const std::size_t b : spinning)
        CHECK(m3read.bones[b].rotation.isAnimated());
    for (const m3::ParticleEmitter& p : m3read.particleEmitters) {
        REQUIRE(p.boneIndex < m3read.bones.size());
        INFO("on " << m3read.bones[p.boneIndex].name);
        CHECK((spins(p.boneIndex) || spins(m3read.bones[p.boneIndex].parentIndex)));
    }
}

// Fix plan F3 (the user's call, 2026-11-17): rays that live on bake as mesh,
// as a hero's glow does, the rule relaxed to axial quads. The Ancient of
// Lore's LightconeV is a spheroid on a fixed axis: each ray a quad on a bone
// billboarded about that axis (type 5), its height half the axis and a size.
TEST_CASE("corn_sc2: a spheroid that lives on bakes as a quad turning about its axis",
          "[cornsc2][casc]") {
    std::string skip;
    const std::vector<u8> pkb = FromStorage("buildings/nightelf/ancientoflore/aol_stand.pkb", skip);
    if (!skip.empty())
        SKIP(skip);
    REQUIRE(!pkb.empty());
    const corn_read::ReadResult read = corn_read::ReadEffect(pkb);
    REQUIRE(read.model);
    corn_fit::FitOptions options;
    options.clips = {{30.0f}};
    const corn_fit::EffectFit fit = corn_fit::FitEffect(*read.model, options);
    std::string ledger;
    for (const corn_fit::LedgerLine& l : fit.ledger)
        if (l.layer == "LightconeV")
            ledger += "\n  " + l.what;
    INFO("ledger:" << ledger);
    u32 rays = 0;
    for (const corn_fit::LayerFit& l : fit.layers) {
        if (l.layer != "LightconeV")
            continue;
        CHECK(l.particles.empty());
        for (const cross::Sc2BakedSprite& s : l.sprites) {
            CHECK(s.facing == cross::Sc2BakedSprite::Facing::Axis);
            REQUIRE(!s.turn.keys.empty());
            REQUIRE(!s.size.keys.empty());
            // Longer along the axis than across.
            CHECK(s.size.keys.front().y > s.size.keys.front().x);
            ++rays;
        }
    }
    CHECK(rays > 0);

    // The lib bills the facing bone about its own axis.
    cross::Sc2BakedSprite sprite;
    sprite.facing = cross::Sc2BakedSprite::Facing::Axis;
    sprite.position.keys = {{0.0f, 0.0f, 0.0f}};
    sprite.size.keys = {{0.1f, 0.5f}};
    sprite.rotation.keys = {0.0f};
    sprite.turn.keys = {{0.0f, 0.0f, 0.0f, 1.0f}};
    sprite.brightness.keys = {1.0f};
    sprite.alpha.keys = {1.0f};
    sprite.look.texture = kProbeTextureSc2;
    const std::vector<u8> bytes = ExportHost(SkeletonHost(), [&](const wem::Document& staged) {
        std::vector<cross::Sc2CornCrossing> out;
        for (u32 n = 0; n < staged.models[0].nodes.size(); ++n)
            if (staged.models[0].nodes.nodes[n].kind == wem::NodeKind::Wc3CornEmitter) {
                cross::Sc2CornCrossing c;
                c.node = n;
                c.sprites = {sprite};
                out.push_back(std::move(c));
            }
        return out;
    });
    const m3::Model m3read = m3::Parser().parse(std::span<const u8>(bytes));
    bool typed = false;
    for (const m3::BillboardBehavior& b : m3read.billboardBehaviors)
        typed = typed || (b.billboardType == 5 && b.cameraLookAt == 1);
    CHECK(typed);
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
TEST_CASE("corn_sc2: a spawner born late in its frame hands its children what is left",
          "[cornsc2][casc]") {
    // The albatross's blood: the timeline's event at 0.03125 s leaves its
    // spawner 1/16 of the frame, so the 0.01 s flare it kicks at the start of
    // that sixteenth lives a frame, and the splat spawners its death kicks
    // start the frame after (B2). Each layer's first births, fitted against
    // the runtime's.
    std::string skip;
    const std::vector<u8> pkb =
        FromStorage("objects/spawnmodels/critters/albatross/critterbloodalbatross.pkb", skip);
    if (!skip.empty())
        SKIP(skip);
    const corn_read::ReadResult read = corn_read::ReadEffect(pkb);
    REQUIRE(read.model);
    corn_fit::FitOptions options;
    options.clips = {{5.0f}};
    const corn_fit::EffectFit fit = corn_fit::FitEffect(*read.model, options);
    const std::optional<er::Recording> played = RecordStill(pkb, 1);
    REQUIRE(played);
    u32 compared = 0;
    for (const corn_fit::LayerFit& lf : fit.layers) {
        std::size_t layer = 0;
        while (layer < read.model->layers.size() && read.model->layers[layer].name != lf.layer)
            ++layer;
        REQUIRE(layer < played->layers.size());
        std::optional<u32> bornAt;
        for (std::size_t f = 0; f < played->frames.size() && !bornAt; ++f)
            if (played->frames[f].layers[layer].births > 0)
                bornAt = static_cast<u32>(f);
        if (!bornAt || lf.births.empty() || lf.births[0].squirts.empty())
            continue;
        INFO(lf.layer << ": the runtime's first births on frame " << *bornAt);
        // Squirted when they show, a frame after the frame they are born on (B4).
        CHECK(std::abs(lf.births[0].squirts[0].first - (*bornAt + 1) / 30.0) <= 1e-4);
        ++compared;
    }
    CHECK(compared >= 4u);
}

TEST_CASE("corn_sc2: a missile's impact is born as the effect stops", "[cornsc2][casc]") {
    // The acid bomb's impact: spawners its timer kicks as the effect stops,
    // which never run while it flies (D§7.3). Each impact layer crosses with
    // nothing while the effect runs and its burst as Death starts; the
    // runtime stopped at 3 s and the export changing to Death then agree.
    std::string skip;
    const std::vector<u8> pkb = FromStorage("abilities/spells/other/acidbomb/bottlemissile.pkb",
                                            skip, Wc3ArtTier::Reforged);
    if (!skip.empty())
        SKIP(skip);
    const corn_read::ReadResult read = corn_read::ReadEffect(pkb);
    REQUIRE(read.model);
    corn_fit::FitOptions options;
    corn_fit::ClipPlay death;
    death.seconds = 30.0f;
    death.on = death.starts = false;
    death.stops = true;
    options.clips = {{30.0f}, death};
    const corn_fit::EffectFit fit = corn_fit::FitEffect(*read.model, options);
    constexpr f32 kStopAt = 3.0f;
    const u32 stopFrame = static_cast<u32>(std::lround(kStopAt * 30.0f));
    const std::optional<er::Recording> source = RecordSource(pkb, 1, true, kStopAt);
    REQUIRE(source);
    // Every layer: what the fit squirts once the effect stops is what the
    // runtime births then (the flight's sprays, whose spawners the stop kills,
    // and the impact).
    for (const corn_fit::LayerFit& lf : fit.layers) {
        std::size_t layer = 0;
        while (layer < read.model->layers.size() && read.model->layers[layer].name != lf.layer)
            ++layer;
        REQUIRE(layer < source->layers.size());
        const std::vector<u32> born = source->BirthsPerFrame(layer);
        u64 after = 0;
        f64 squirted = 0.0;
        for (std::size_t f = stopFrame; f < born.size(); ++f)
            after += born[f];
        for (std::size_t k = 0; k < lf.births.size(); ++k)
            for (const auto& [at, n] : lf.births[k].stopped.squirts)
                squirted += n * ShareOf(lf, k);
        INFO(lf.layer << ": the runtime births " << after << " once it stops, the fit "
                      << squirted);
        CHECK(std::abs(squirted - static_cast<f64>(after)) <= 1.0);
    }
    u32 impacts = 0;
    for (const corn_fit::LayerFit& lf : fit.layers) {
        if (lf.layer != "WaveRingSoftBW" && lf.layer != "FlareSimpleBW3" &&
            lf.layer != "EnergyRingBlurBW" && lf.layer != "FBSmokeBW8x8" &&
            lf.layer != "LiquidBW2x2")
            continue;
        ++impacts;
        INFO(lf.layer);
        std::size_t layer = 0;
        while (layer < read.model->layers.size() && read.model->layers[layer].name != lf.layer)
            ++layer;
        REQUIRE(layer < source->layers.size());
        const std::vector<u32> born = source->BirthsPerFrame(layer);
        u64 before = 0, after = 0;
        for (std::size_t f = 0; f < born.size(); ++f)
            (f < stopFrame ? before : after) += born[f];
        CHECK(before == 0u);
        REQUIRE(after > 0u);
        // Nothing while it runs; the runtime's count once it stops, on the
        // stop's frame.
        f64 squirted = 0.0;
        for (std::size_t k = 0; k < lf.births.size(); ++k) {
            const corn_fit::Births& b = lf.births[k];
            CHECK(b.rate == 0.0f);
            CHECK(b.squirts.empty());
            for (const auto& [at, n] : b.stopped.squirts) {
                CHECK(at < 1.0 / 30.0);
                squirted += n * ShareOf(lf, k);
            }
        }
        CHECK(std::llround(squirted) == static_cast<long long>(after));
        // Crossed alone, it shows nothing in Stand and its burst as Death
        // starts, on the frame the runtime's does.
        cross::Sc2CornCrossing crossing;
        crossing.particles = lf.particles;
        const std::vector<u8> m3bytes =
            ExportHost(SkeletonHost(true), [&](const wem::Document& staged) {
                std::vector<cross::Sc2CornCrossing> out;
                for (u32 n = 0; n < staged.models[0].nodes.size(); ++n)
                    if (staged.models[0].nodes.nodes[n].kind == wem::NodeKind::Wc3CornEmitter) {
                        crossing.node = n;
                        out.push_back(crossing);
                    }
                return out;
            });
        const std::optional<er::Recording> exported = RecordExport(m3bytes, 1, kStopAt);
        REQUIRE(exported);
        u64 early = 0;
        f64 shown = 0.0;
        std::optional<std::size_t> first;
        REQUIRE(exported->layers.size() == lf.particles.size());
        for (std::size_t r = 0; r < exported->layers.size(); ++r) {
            const std::vector<u32> per = exported->BirthsPerFrame(r);
            for (std::size_t f = 0; f < per.size(); ++f) {
                if (f < stopFrame)
                    early += per[f];
                else
                    shown += per[f] * ShareOf(lf, r);
                if (per[f] > 0 && f >= stopFrame && (!first || f < *first))
                    first = f;
            }
        }
        CHECK(early == 0u);
        CHECK(std::llround(shown) == static_cast<long long>(after));
        REQUIRE(first);
        CHECK(*first == stopFrame);
    }
    CHECK(impacts == 5u);

    SECTION("an off clip that does not stop the effect keys none of it") {
        corn_fit::ClipPlay off = death;
        off.stops = false;
        for (const corn_fit::LayerFit& lf : fit.layers)
            for (std::size_t k = 0; k < lf.particles.size() && k < lf.births.size(); ++k) {
                if (lf.births[k].stopped.squirts.empty())
                    continue;
                cross::Sc2ParticleSpec spec = lf.particles[k];
                corn_fit::KeyBirths(spec, lf.births[k], {{30.0f}, off});
                for (const cross::Sc2Keyed& keyed : spec.keys)
                    for (const auto& [clip, track] : keyed)
                        if (clip == 1)
                            for (std::size_t i = 0; i < track.times.size(); ++i) {
                                u32 n = 0;
                                std::memcpy(&n, track.values.data() + i * sizeof n, sizeof n);
                                CHECK(n == 0u);
                            }
            }
    }
}

TEST_CASE("corn_sc2: an impact its heads fire as they die crosses as the stop's burst",
          "[cornsc2][casc]") {
    // The gryphon rider's hammer: the stop kills its heads (`self.kill`), and
    // the evolve the game gives each on its death, in that frame, fires the
    // impact (B1). Each impact layer crosses with nothing while the effect
    // runs and the runtime's burst on the stop's frame.
    std::string skip;
    const std::vector<u8> pkb =
        FromStorage("abilities/weapons/gryphonridermissile/gryphonridermissile.pkb", skip,
                    Wc3ArtTier::Reforged);
    if (!skip.empty())
        SKIP(skip);
    const corn_read::ReadResult read = corn_read::ReadEffect(pkb);
    REQUIRE(read.model);
    corn_fit::FitOptions options;
    corn_fit::ClipPlay death;
    death.seconds = 30.0f;
    death.on = death.starts = false;
    death.stops = true;
    options.clips = {{30.0f}, death};
    const corn_fit::EffectFit fit = corn_fit::FitEffect(*read.model, options);
    constexpr f32 kStopAt = 3.0f;
    const u32 stopFrame = static_cast<u32>(std::lround(kStopAt * 30.0f));
    const std::optional<er::Recording> source = RecordSource(pkb, 1, true, kStopAt);
    REQUIRE(source);
    u32 impacts = 0;
    for (const corn_fit::LayerFit& lf : fit.layers) {
        std::size_t layer = 0;
        while (layer < read.model->layers.size() && read.model->layers[layer].name != lf.layer)
            ++layer;
        REQUIRE(layer < source->layers.size());
        const std::vector<u32> born = source->BirthsPerFrame(layer);
        u64 before = 0, after = 0;
        for (std::size_t f = 0; f < born.size(); ++f)
            (f < stopFrame ? before : after) += born[f];
        if (before != 0 || after == 0)
            continue;
        ++impacts;
        INFO(lf.layer);
        // Its bursts (keyed half a frame into theirs) span the frames the
        // runtime's births do, give or take one (a count can be drawn), from
        // the stop's.
        f64 squirted = 0.0;
        std::size_t fitFirst = born.size(), fitLast = 0, ranFirst = born.size(), ranLast = 0;
        for (std::size_t k = 0; k < lf.births.size(); ++k) {
            const corn_fit::Births& b = lf.births[k];
            CHECK(b.rate == 0.0f);
            CHECK(b.squirts.empty());
            for (const auto& [at, n] : b.stopped.squirts) {
                const std::size_t f =
                    stopFrame + static_cast<std::size_t>(std::lround(at * 30.0 - 0.5));
                fitFirst = std::min(fitFirst, f);
                fitLast = std::max(fitLast, f);
                squirted += n * ShareOf(lf, k);
            }
        }
        for (std::size_t f = stopFrame; f < born.size(); ++f)
            if (born[f] > 0) {
                ranFirst = std::min(ranFirst, f);
                ranLast = f;
            }
        INFO("the runtime births " << after << " once it stops, frames " << ranFirst << " to "
                                   << ranLast << "; the fit " << squirted << ", frames "
                                   << fitFirst << " to " << fitLast);
        CHECK(std::llround(squirted) == static_cast<long long>(after));
        CHECK(fitFirst == stopFrame);
        CHECK(ranFirst == stopFrame);
        CHECK(fitLast + 1 >= ranLast);
        CHECK(ranLast + 1 >= fitLast);
        // Crossed alone, it shows nothing in Stand and its burst as Death
        // starts, on the frame the runtime's does.
        cross::Sc2CornCrossing crossing;
        crossing.particles = lf.particles;
        const std::vector<u8> m3bytes =
            ExportHost(SkeletonHost(true), [&](const wem::Document& staged) {
                std::vector<cross::Sc2CornCrossing> out;
                for (u32 n = 0; n < staged.models[0].nodes.size(); ++n)
                    if (staged.models[0].nodes.nodes[n].kind == wem::NodeKind::Wc3CornEmitter) {
                        crossing.node = n;
                        out.push_back(crossing);
                    }
                return out;
            });
        const std::optional<er::Recording> exported = RecordExport(m3bytes, 1, kStopAt);
        REQUIRE(exported);
        u64 early = 0;
        f64 shown = 0.0;
        std::optional<std::size_t> first;
        REQUIRE(exported->layers.size() == lf.particles.size());
        for (std::size_t r = 0; r < exported->layers.size(); ++r) {
            const std::vector<u32> per = exported->BirthsPerFrame(r);
            for (std::size_t f = 0; f < per.size(); ++f) {
                if (f < stopFrame)
                    early += per[f];
                else
                    shown += per[f] * ShareOf(lf, r);
                if (per[f] > 0 && f >= stopFrame && (!first || f < *first))
                    first = f;
            }
        }
        CHECK(early == 0u);
        CHECK(std::llround(shown) == static_cast<long long>(after));
        REQUIRE(first);
        CHECK(*first == stopFrame);
    }
    CHECK(impacts >= 4u);
}

TEST_CASE("corn_sc2: what moving heads lay as they fly crosses as their trail children",
          "[cornsc2][casc]") {
    // The Naxxramas laser's target: each rock it throws (StormRockDebrisDiff2
    // and 3) lays smoke as it flies (D§7.4, P2.5). The export lays the smoke
    // behind each rock with StarCraft II's trail link, so each puff is born
    // where a rock is, as the runtime's are; crossed alone, the smoke was
    // born over the rocks' paths at a rate of its own.
    std::string skip;
    const std::vector<u8> pkb = FromStorage(
        "cinematics/a3mic010_allisquiet/vfx/naxx_lasertarget.pkb", skip, Wc3ArtTier::Reforged);
    if (!skip.empty())
        SKIP(skip);
    const corn_read::ReadResult read = corn_read::ReadEffect(pkb);
    REQUIRE(read.model);
    const auto layerNamed = [&](const std::string& name) {
        for (std::size_t l = 0; l < read.model->layers.size(); ++l)
            if (read.model->layers[l].name == name)
                return l;
        FAIL("no layer " << name);
        return std::size_t{0};
    };
    const std::vector<std::size_t> rocks = {layerNamed("StormRockDebrisDiff2"),
                                            layerNamed("StormRockDebrisDiff3")};
    const std::vector<std::size_t> smoke = {layerNamed("FBWhispBW8x8"),
                                            layerNamed("FBWhispBW8x84")};

    // Exported as the export crosses a node's effect.
    mdx::Model host = SkeletonHost();
    host.cornEmitters[0].path = "naxx_lasertarget.pkb";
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
    std::vector<cross::Sc2CornCrossing> crossings;
    std::string said; // what the crossing says of the smoke
    options.crossCorn = [&](wem::Document& staged, wem::Diagnostics& out) {
        crossings = corn_fit::CrossCorn(
            staged, [&](const std::string&) { return std::optional<std::vector<u8>>(pkb); }, out);
        for (const wem::Diagnostic& d : out.all())
            if (d.message.find("FBWhispBW8x8") != std::string::npos)
                said += d.message + "\n";
        return crossings;
    };
    io::M3ExportResult result = io::ConvertWemToM3(document, options);
    INFO(result.error);
    REQUIRE(result.ok());
    REQUIRE(crossings.size() == 1);
    // The rocks' records lay the smoke's: two of each, linked. (They lay what
    // relays pass on of their kicks too, P3.3: an explosion and more smoke.)
    const std::vector<cross::Sc2ParticleSpec>& records = crossings[0].particles;
    std::vector<std::size_t> heads, trails;
    std::string links;
    for (std::size_t r = 0; r < records.size(); ++r)
        if (const i32 child = records[r].trailChild;
            child >= 0 && static_cast<std::size_t>(child) < records.size())
            links += std::to_string(r) + " lays " + std::to_string(child) + " (" +
                     records[static_cast<std::size_t>(child)].look.texture + ") at " +
                     std::to_string(records[r].record.trailEmissionRate.initValue) + "\n";
    INFO(links);
    for (std::size_t r = 0; r < records.size(); ++r) {
        const i32 child = records[r].trailChild;
        if (child < 0 || static_cast<std::size_t>(child) >= records.size() ||
            records[static_cast<std::size_t>(child)].look.texture.find("FB_Whisp_BW_8x8") ==
                std::string::npos)
            continue;
        REQUIRE(static_cast<std::size_t>(child) < records.size());
        const m3::ParticleEmitter& p = records[r].record;
        CHECK((p.flags & m3::ParticleFlag::SpawnTrailingParticles) != m3::ParticleFlag::None);
        CHECK(p.trailEmissionRate.initValue > 0.0f);
        CHECK(p.trailChance == 1.0f);
        // Born of the rocks alone, where they are.
        const cross::Sc2ParticleSpec& c = records[static_cast<std::size_t>(child)];
        CHECK(c.record.emissionRate.initValue == 0.0f);
        CHECK(c.offset.x == records[r].offset.x);
        CHECK(c.offset.y == records[r].offset.y);
        CHECK(c.offset.z == records[r].offset.z);
        heads.push_back(r);
        trails.push_back(static_cast<std::size_t>(child));
    }
    INFO(said);
    REQUIRE(heads.size() == 2);

    const std::optional<er::Recording> source = RecordSource(pkb, 1);
    const std::optional<er::Recording> exported =
        RecordExport(m3::Writer().write(*result.model), 1);
    REQUIRE(source);
    REQUIRE(exported);
    REQUIRE(exported->layers.size() >= records.size());
    // Each puff, as it first shows: how far it is from the nearest rock then.
    const auto apart = [](const er::Recording& r, const std::vector<std::size_t>& from,
                          const std::vector<std::size_t>& of) {
        std::vector<f64> out;
        std::vector<std::unordered_set<u64>> seen(r.layers.size());
        for (const er::Frame& f : r.frames) {
            std::vector<er::Lanes> at;
            for (const std::size_t h : from)
                for (const er::Particle& p : f.layers.at(h).particles)
                    at.push_back(p[er::Stream::Position]);
            for (const std::size_t k : of)
                for (const er::Particle& p : f.layers.at(k).particles) {
                    if (!seen[k].insert(p.id).second || at.empty())
                        continue;
                    f64 best = std::numeric_limits<f64>::infinity();
                    for (const er::Lanes& q : at) {
                        const er::Lanes& v = p[er::Stream::Position];
                        best = std::min(best, std::sqrt(f64(v[0] - q[0]) * (v[0] - q[0]) +
                                                        f64(v[1] - q[1]) * (v[1] - q[1]) +
                                                        f64(v[2] - q[2]) * (v[2] - q[2])));
                    }
                    out.push_back(best);
                }
        }
        return out;
    };
    // How far a rock moves a frame (the median), the measure's scale.
    std::vector<f64> steps;
    {
        std::unordered_map<u64, er::Lanes> last;
        for (const er::Frame& f : source->frames) {
            std::unordered_map<u64, er::Lanes> now;
            for (const std::size_t h : rocks)
                for (const er::Particle& p : f.layers.at(h).particles) {
                    const er::Lanes& v = p[er::Stream::Position];
                    if (const auto it = last.find(p.id); it != last.end())
                        steps.push_back(
                            std::sqrt(f64(v[0] - it->second[0]) * (v[0] - it->second[0]) +
                                      f64(v[1] - it->second[1]) * (v[1] - it->second[1]) +
                                      f64(v[2] - it->second[2]) * (v[2] - it->second[2])));
                    now.emplace(p.id, v);
                }
            last = std::move(now);
        }
    }
    const auto median = [](std::vector<f64> v) {
        if (v.empty())
            return std::numeric_limits<f64>::infinity();
        std::nth_element(v.begin(), v.begin() + v.size() / 2, v.end());
        return v[v.size() / 2];
    };
    const std::vector<f64> ran = apart(*source, rocks, smoke);
    const std::vector<f64> shown = apart(*exported, heads, trails);
    REQUIRE_FALSE(steps.empty());
    const f64 step = median(steps);
    // The rocks themselves, born and living as many frames.
    const auto lived = [](const er::Recording& r, const std::vector<std::size_t>& of) {
        std::unordered_map<u64, u32> frames;
        for (const er::Frame& f : r.frames)
            for (const std::size_t h : of)
                for (const er::Particle& p : f.layers.at(h).particles)
                    ++frames[p.id * 64 + h];
        u64 sum = 0;
        for (const auto& [id, n] : frames)
            sum += n;
        return std::pair<std::size_t, f64>(frames.size(),
                                           frames.empty() ? 0.0 : f64(sum) / frames.size());
    };
    const auto [ranRocks, ranLife] = lived(*source, rocks);
    const auto [shownRocks, shownLife] = lived(*exported, heads);
    INFO("rocks: the runtime's " << ranRocks << ", " << ranLife << " frames each; the export's "
                                 << shownRocks << ", " << shownLife);
    INFO("the runtime lays " << ran.size() << " puffs, " << median(ran)
                             << " from the nearest rock (median); the export " << shown.size()
                             << ", " << median(shown) << "; a rock moves " << step << " a frame");
    REQUIRE_FALSE(ran.empty());
    // As many, at their mean rate, within a fifth; each born at a rock, give
    // or take the frames a trail child takes to show.
    CHECK(static_cast<f64>(shown.size()) >= 0.8 * static_cast<f64>(ran.size()));
    CHECK(static_cast<f64>(shown.size()) <= 1.2 * static_cast<f64>(ran.size()));
    CHECK(median(shown) <= median(ran) + 2.0 * step);
    // Born anywhere among the rocks, a puff would stand further off: the rocks
    // alive at once spread many times that (the median frame's).
    std::vector<f64> spans;
    for (const er::Frame& f : source->frames) {
        std::array<f64, 3> lo{1e30, 1e30, 1e30}, hi{-1e30, -1e30, -1e30};
        u32 n = 0;
        for (const std::size_t h : rocks)
            for (const er::Particle& p : f.layers.at(h).particles) {
                ++n;
                for (std::size_t k = 0; k < 3; ++k) {
                    lo[k] = std::min<f64>(lo[k], p[er::Stream::Position][k]);
                    hi[k] = std::max<f64>(hi[k], p[er::Stream::Position][k]);
                }
            }
        if (n > 1)
            spans.push_back(std::sqrt((hi[0] - lo[0]) * (hi[0] - lo[0]) +
                                      (hi[1] - lo[1]) * (hi[1] - lo[1]) +
                                      (hi[2] - lo[2]) * (hi[2] - lo[2])));
    }
    INFO("the rocks alive at once spread " << median(spans));
    CHECK(median(spans) > 10.0 * (median(ran) + 2.0 * step));
}

/// What the stop alone does to the light of @p layers' particles alive the
/// frame before @p stop: each frame's light from them in @p stopped over
/// theirs in @p unstopped, the same run without it (the colour's mean times
/// the coverage, as they show: a linear source's colour sRGB-encoded, its
/// coverage too where @p additive shows rgb·α, which no clamp holds to 1). It
/// ends where they are all dead unstopped.
std::vector<f64> FadeOver(const er::Recording& stopped, const er::Recording& unstopped,
                          const std::vector<std::size_t>& layers, std::size_t stop, bool linear,
                          bool additive) {
    std::set<std::pair<std::size_t, u64>> alive;
    for (const std::size_t l : layers)
        for (const er::Particle& p : stopped.frames.at(stop - 1).layers.at(l).particles)
            alive.emplace(l, p.id);
    const auto light = [&](const er::Frame& f) {
        f64 sum = 0.0;
        for (const std::size_t l : layers)
            for (const er::Particle& p : f.layers.at(l).particles) {
                if (!alive.count({l, p.id}))
                    continue;
                const er::Lanes& c = p[er::Stream::Color];
                f64 rgb = 0.0;
                for (std::size_t k = 0; k < 3; ++k)
                    rgb += (linear ? EncodeSrgb(c[k]) : c[k]) / 3.0;
                const f64 a = additive ? std::max<f64>(c[3], 0.0) : std::clamp<f64>(c[3], 0.0, 1.0);
                sum += rgb * (linear && additive ? EncodeSrgb(a) : a);
            }
        return sum;
    };
    std::vector<f64> out;
    for (std::size_t f = stop; f < stopped.frames.size() && f < unstopped.frames.size(); ++f) {
        const f64 base = light(unstopped.frames[f]);
        if (base <= 1e-9)
            break;
        out.push_back(light(stopped.frames[f]) / base);
    }
    return out;
}

TEST_CASE("corn_sc2: a colour that fades as the effect stops fades its own material",
          "[cornsc2][casc]") {
    // Slow's waves fade as the effect stops (`color.fade_on_stop`, D§14.4)
    // and die faded. Crossed, each record's own material fades from Death's
    // start: what the stop does to what lives then is the same in the
    // runtime stopped at 3 s and the export changing to Death then, and a
    // record of the same look keeps its light.
    std::string skip;
    const std::vector<u8> pkb =
        FromStorage("abilities/spells/human/slow/slowtarget.pkb", skip, Wc3ArtTier::Reforged);
    if (!skip.empty())
        SKIP(skip);
    const corn_read::ReadResult read = corn_read::ReadEffect(pkb);
    REQUIRE(read.model);
    corn_fit::FitOptions options;
    corn_fit::ClipPlay death;
    death.seconds = 30.0f;
    death.on = death.starts = false;
    death.stops = true;
    options.clips = {{30.0f}, death};
    const corn_fit::EffectFit fit = corn_fit::FitEffect(*read.model, options);
    const corn_fit::LayerFit* faded = nullptr;
    for (const corn_fit::LayerFit& lf : fit.layers)
        for (const corn_fit::Fade& f : lf.fades)
            if (!f.colour.empty() || !f.coverage.empty())
                faded = &lf;
    REQUIRE(faded != nullptr);
    INFO(faded->layer);
    // From 1 at the stop to nothing.
    for (const corn_fit::Fade& f : faded->fades)
        for (const auto* keys : {&f.colour, &f.coverage}) {
            if (keys->empty())
                continue;
            CHECK(keys->front().first == 0.0);
            CHECK(keys->front().second == 1.0f);
            CHECK(keys->back().second < 0.01f);
        }
    std::size_t layer = 0;
    while (layer < read.model->layers.size() && read.model->layers[layer].name != faded->layer)
        ++layer;
    REQUIRE(layer < read.model->layers.size());
    const std::vector<corn_read::Renderer>& renderers = read.model->layers[layer].renderers;
    const bool additive = !renderers.empty() && renderers.front().blend == corn_read::Blend::Add;

    constexpr f32 kStopAt = 3.0f;
    const std::size_t stopFrame = static_cast<std::size_t>(std::lround(kStopAt * 30.0f));
    const std::optional<er::Recording> stopped = RecordSource(pkb, 1, true, kStopAt);
    const std::optional<er::Recording> running = RecordSource(pkb, 1, true);
    REQUIRE(stopped);
    REQUIRE(running);
    const std::vector<f64> source =
        FadeOver(*stopped, *running, {layer}, stopFrame, true, additive);
    // Its records crossed alone, each faded where @p keyed says, and recorded
    // changing to Death at the stop.
    const auto exported = [&](const std::vector<bool>& keyed) {
        cross::Sc2CornCrossing crossing;
        for (const bool k : keyed)
            for (std::size_t r = 0; r < faded->particles.size(); ++r) {
                cross::Sc2ParticleSpec spec = faded->particles[r];
                if (k)
                    corn_fit::KeyFade(spec, faded->fades[r], options.clips, true);
                crossing.particles.push_back(std::move(spec));
            }
        return ExportHost(SkeletonHost(true), [&](const wem::Document& staged) {
            std::vector<cross::Sc2CornCrossing> out;
            for (u32 n = 0; n < staged.models[0].nodes.size(); ++n)
                if (staged.models[0].nodes.nodes[n].kind == wem::NodeKind::Wc3CornEmitter) {
                    crossing.node = n;
                    out.push_back(crossing);
                }
            return out;
        });
    };
    const std::size_t n = faded->particles.size();
    std::vector<std::size_t> first, second;
    for (std::size_t r = 0; r < n; ++r) {
        first.push_back(r);
        second.push_back(n + r);
    }
    // Against the same model unfaded, which is the same run until the stop.
    const std::optional<er::Recording> keyed = RecordExport(exported({true}), 1, kStopAt);
    const std::optional<er::Recording> plain = RecordExport(exported({false}), 1, kStopAt);
    REQUIRE(keyed);
    REQUIRE(plain);
    const std::vector<f64> crossed = FadeOver(*keyed, *plain, first, stopFrame, false, false);
    std::string curves = "keys (colour; coverage):";
    for (const auto* keys : {&faded->fades.front().colour, &faded->fades.front().coverage}) {
        for (const auto& [t, v] : *keys) {
            char key[32];
            std::snprintf(key, sizeof key, " %.3f=%.3f", t, v);
            curves += key;
        }
        curves += ";";
    }
    f64 worst = 0.0, least = 1.0;
    const std::size_t frames = std::min(source.size(), crossed.size());
    for (std::size_t f = 0; f < frames; ++f) {
        worst = std::max(worst, std::abs(crossed[f] - source[f]));
        least = std::min(least, source[f]);
        char line[64];
        std::snprintf(line, sizeof line, "\n%2zu: source %.3f, crossed %.3f", f, source[f],
                      crossed[f]);
        curves += line;
    }
    INFO(curves);
    // It fades, and the crossing fades as it does on every frame both show.
    CHECK(frames >= 10u);
    CHECK(least < 0.1);
    CHECK(worst <= 0.05);

    SECTION("a record of the same look keeps its own material, unfaded") {
        const std::vector<u8> m3bytes = exported({true, false});
        const m3::Model written = m3::Parser().parse(std::span<const u8>(m3bytes));
        REQUIRE(written.particleEmitters.size() == 2 * n);
        // A material each faded record; the others share the look's.
        std::set<u32> fading, kept;
        for (std::size_t r = 0; r < n; ++r) {
            fading.insert(written.particleEmitters[r].materialIndex);
            kept.insert(written.particleEmitters[n + r].materialIndex);
        }
        CHECK(fading.size() == n);
        CHECK(kept.size() == 1u);
        for (const u32 m : kept)
            CHECK(fading.count(m) == 0u);
        // In the one model, against it unfaded: the first fade as the source
        // does, the others keep their light.
        const std::optional<er::Recording> both = RecordExport(m3bytes, 1, kStopAt);
        const std::optional<er::Recording> neither =
            RecordExport(exported({false, false}), 1, kStopAt);
        REQUIRE(both);
        REQUIRE(neither);
        const std::vector<f64> fades = FadeOver(*both, *neither, first, stopFrame, false, false);
        const std::vector<f64> keeps = FadeOver(*both, *neither, second, stopFrame, false, false);
        REQUIRE(keeps.size() >= 10u);
        for (std::size_t f = 0; f < fades.size() && f < source.size(); ++f)
            CHECK(std::abs(fades[f] - source[f]) <= 0.05);
        for (const f64 k : keeps)
            CHECK(std::abs(k - 1.0) <= 1e-3);
    }
}

TEST_CASE("corn_sc2: a spell with no Death of its own gains one for what it births as it stops",
          "[cornsc2][casc]") {
    // Resurrect's caster: no Death, and a guide that never turns its effect
    // off, so the game stops it as it removes the model (Q19, D§7.3).
    io::FileContentProvider provider;
    provider.SetGame(ProductId::Wc3);
    const std::string root = provider.GamePath(ProductId::Wc3);
    if (root.empty())
        SKIP("no Warcraft III install");
    provider.SetInstallPath(root);
    if (!provider.HasCasc())
        SKIP("no Warcraft III storage");
    provider.SetArtTier(Wc3ArtTier::Classic);
    const std::optional<std::vector<u8>> bytes =
        provider.ReadFile("abilities/spells/human/resurrect/resurrect.mdx");
    REQUIRE(bytes);
    const mdx::Model host = mdx::Parser().parse(std::span<const u8>(*bytes));
    bool death = false;
    for (const mdx::Sequence& s : host.sequences)
        death =
            death || (s.name.size() >= 5 &&
                      std::equal(s.name.begin(), s.name.begin() + 5, "death", [](char a, char b) {
                          return std::tolower(static_cast<unsigned char>(a)) == b;
                      }));
    REQUIRE_FALSE(death);
    wem::MdxConverter converter;
    auto imported = converter.fromMdx(host);
    REQUIRE(imported.ok());
    wem::Document d = std::move(*imported.value);
    wem::Diagnostics prepared;
    cross::PrepareWc3Effects(d, prepared, true);
    const std::size_t clips = d.clips.size();
    wem::Diagnostics diagnostics;
    const auto out = corn_fit::CrossCorn(
        d, [&](const std::string& path) { return provider.ReadFile(path); }, diagnostics);
    REQUIRE(d.clips.size() == clips + 1);
    const wem::Clip& added = d.clips.back();
    CHECK(added.name == "Death");
    CHECK_FALSE(added.looping);
    CHECK(added.duration > 1.0f);
    // What the effect births as it stops is keyed in it alone.
    const u32 at = static_cast<u32>(clips);
    u32 keyed = 0;
    for (const cross::Sc2CornCrossing& c : out)
        for (const cross::Sc2ParticleSpec& p : c.particles) {
            if (p.record.squirtAmount.animId == 0)
                continue;
            for (const auto& [clip, track] : p.keys.at(p.record.squirtAmount.animId - 1))
                if (clip == at)
                    for (std::size_t i = 0; i < track.times.size(); ++i) {
                        u32 n = 0;
                        std::memcpy(&n, track.values.data() + i * sizeof n, sizeof n);
                        keyed += n;
                    }
        }
    CHECK(keyed > 0u);
    // Every section of the model hidden in it.
    u32 sections = 0, hidden = 0;
    for (const auto& mesh : d.models[0].meshes)
        sections += static_cast<u32>(mesh.sections.size());
    for (const wem::SubTrack& t : added.containers.at(0).subTracks)
        if (const wem::AnimChannel* channel = d.models[0].animChannels.find(t.channel);
            channel != nullptr && channel->target.kind == wem::TrackTarget::Kind::Section)
            ++hidden;
    CHECK(hidden == sections);
}

TEST_CASE("corn_fit: how far apart a row of sprites may stand", "[cornsc2]") {
    // A row of sprites along a trail swings in light between them; Rule A
    // lets it swing a tenth of its peak (D§7.4, I10). A soft round sprite,
    // light falling as a normal curve a sixth of its width wide, reaches
    // that near 2.31 of its σ apart, where the swing's first harmonic,
    // 4·exp(−2π²σ²/s²), is a tenth; a flat disc, between its overlaps of 9
    // and 10 deep, near a ninth of its width; a sprite with no light, never.
    std::vector<f64> soft, disc(33, 1.0), dark(33, 0.0);
    for (int i = 0; i <= 32; ++i) {
        const f64 r = i / 64.0, sigma = 1.0 / 6.0;
        soft.push_back(std::exp(-r * r / (2.0 * sigma * sigma)));
    }
    const std::optional<f64> softApart = corn_fit::RippleSpacing(soft);
    const std::optional<f64> discApart = corn_fit::RippleSpacing(disc);
    REQUIRE(softApart);
    REQUIRE(discApart);
    INFO("soft " << *softApart << ", disc " << *discApart);
    CHECK(*softApart >= 0.36);
    CHECK(*softApart <= 0.40);
    CHECK(*discApart >= 0.09);
    CHECK(*discApart <= 0.12);
    CHECK_FALSE(corn_fit::RippleSpacing(dark));
}

TEST_CASE("corn_sc2: a missile's speeds come from the game's data", "[cornsc2][casc]") {
    // The arrow flies at 900 to 1,500 units a second, as each unit that
    // shoots it says; the storm bolt at 1,000; a model nothing shoots takes
    // the defaults (Q18).
    std::string skip;
    io::FileContentProvider* files = Wc3Files(skip);
    if (files == nullptr)
        SKIP(skip);
    const corn_fit::ReadFn read = [files](const std::string& path) {
        return files->ReadFile(path);
    };
    const corn_fit::TrailSpeed arrow = corn_fit::TrailSpeedOf(read, "ArrowMissile");
    INFO("arrow: " << arrow.named);
    CHECK(arrow.slowest == 900.0);
    CHECK(arrow.fastest == 1500.0);
    CHECK(arrow.nominal >= 900.0);
    CHECK_FALSE(arrow.named.empty());
    const corn_fit::TrailSpeed bolt = corn_fit::TrailSpeedOf(read, "stormboltmissile");
    INFO("storm bolt: " << bolt.named);
    CHECK(bolt.slowest == 1000.0);
    CHECK(bolt.nominal == 1000.0);
    CHECK(bolt.fastest == 1000.0);
    const corn_fit::TrailSpeed none = corn_fit::TrailSpeedOf(read, "skeleton");
    CHECK(none.named.empty());
    CHECK(none.nominal == 900.0);
    CHECK(none.slowest == 600.0);
    CHECK(none.fastest == 2000.0);
}

namespace {

/// What a runtime draws of a trail flown straight along x at @p speed sim
/// units a second, over frames [@p from, @p to) while it runs: births a
/// second, how far apart that sets them, the light of what lives over its
/// last ten frames (each particle's colour times its coverage times its
/// area, as it shows: a linear source's encoded, an added layer's coverage
/// too; a record's times its material's gain), and the narrowest drawn
/// where it shows (its light a tenth of the brightest's); and the most
/// alive at once over the whole run.
struct TrailDrawn {
    f64 perSecond = 0.0, spacing = 0.0, light = 0.0, narrowest = 0.0;
    u32 most = 0;
};

TrailDrawn DrawTrail(const er::Recording& r, const std::vector<std::size_t>& layers, f64 speed,
                     bool linear, bool additive, const std::vector<f64>& gains, std::size_t from,
                     std::size_t to) {
    TrailDrawn out;
    u64 born = 0;
    for (const std::size_t l : layers) {
        const std::vector<u32> per = r.BirthsPerFrame(l);
        for (std::size_t f = from; f < to && f < per.size(); ++f)
            born += per[f];
    }
    out.perSecond = born / ((to - from) / 30.0);
    out.spacing = out.perSecond > 0.0 ? speed / out.perSecond : 0.0;
    struct Seen {
        f64 light = 0.0, width = 0.0;
    };
    std::vector<Seen> seen;
    for (std::size_t f = 0; f < r.frames.size(); ++f) {
        u32 alive = 0;
        for (std::size_t i = 0; i < layers.size(); ++i)
            for (const er::Particle& p : r.frames[f].layers.at(layers[i]).particles) {
                ++alive;
                if (f + 10 < to || f >= to)
                    continue;
                const er::Lanes& c = p[er::Stream::Color];
                f64 rgb = 0.0;
                for (std::size_t k = 0; k < 3; ++k)
                    rgb += (linear ? EncodeSrgb(c[k]) : c[k]) / 3.0;
                const f64 a =
                    additive ? (linear ? EncodeSrgb(c[3]) : c[3]) : std::clamp<f64>(c[3], 0.0, 1.0);
                const f64 half = p[er::Stream::Size][0];
                const f64 shows = gains[i] * rgb * a * half * half;
                out.light += shows / 10.0;
                seen.push_back({shows, 2.0 * half});
            }
        out.most = std::max(out.most, alive);
    }
    f64 top = 0.0;
    for (const Seen& s : seen)
        top = std::max(top, s.light);
    out.narrowest = std::numeric_limits<f64>::infinity();
    for (const Seen& s : seen)
        if (s.light >= 0.1 * top)
            out.narrowest = std::min(out.narrowest, s.width);
    return out;
}

} // namespace

TEST_CASE("corn_sc2: a trail laid by distance crosses over its speeds", "[cornsc2][casc]") {
    // The arrow's trail births a sprite every unit its missile flies, for a
    // second (D§7.4); StarCraft II births by time. Its record is fitted at
    // 900 units a second to the fewest births that leave no gap at 2,000,
    // each particle showing as much less or more as the trail thickens or
    // thins (I10). Flown at 600, 900 and 2,000 in both runtimes: the
    // source's births stand as far apart at each, the export's come as many
    // a second; at 2,000 they stand no further apart than a soft round
    // sprite allows within Rule A; the trail draws as much light as one at
    // the source's own rate; and its pool never fills.
    std::string skip;
    const std::vector<u8> pkb =
        FromStorage("abilities/weapons/arrow/arrowmissile.pkb", skip, Wc3ArtTier::Reforged);
    if (!skip.empty())
        SKIP(skip);
    const corn_read::ReadResult read = corn_read::ReadEffect(pkb);
    REQUIRE(read.model);
    // The trail's records, fitted up to @p fastest units a second, and their
    // ledger.
    const auto fitted = [&](f64 fastest, std::string& lines) {
        corn_fit::FitOptions options;
        options.clips = {{30.0f}};
        options.trail.fastest = fastest;
        const corn_fit::EffectFit fit = corn_fit::FitEffect(*read.model, options);
        std::string layer;
        for (const corn_fit::LedgerLine& l : fit.ledger)
            if (l.what.rfind("spawn timing: a trail by distance", 0) == 0)
                layer = l.layer;
        lines = layer + ":";
        for (const corn_fit::LedgerLine& l : fit.ledger)
            if (l.layer == layer)
                lines += "\n" + l.what;
        for (const corn_fit::LayerFit& lf : fit.layers)
            if (lf.layer == layer)
                return std::pair{layer, lf.particles};
        return std::pair{layer, std::vector<cross::Sc2ParticleSpec>{}};
    };
    std::string lines;
    const auto [trailLayer, trail] = fitted(2000.0, lines);
    INFO(lines);
    REQUIRE_FALSE(trail.empty());
    std::size_t layer = 0;
    while (layer < read.model->layers.size() && read.model->layers[layer].name != trailLayer)
        ++layer;
    REQUIRE(layer < read.model->layers.size());
    const std::vector<corn_read::Renderer>& renderers = read.model->layers[layer].renderers;
    const bool additive = !renderers.empty() && renderers.front().blend == corn_read::Blend::Add;

    // A trail's records crossed alone: the model, the records' indices in
    // its recording, their gains and their rate.
    struct Crossed {
        std::vector<u8> m3;
        std::vector<std::size_t> records;
        std::vector<f64> gains;
        f64 rate = 0.0;
        u32 pool = 0;
    };
    const auto crossed = [](const std::vector<cross::Sc2ParticleSpec>& specs) {
        Crossed out;
        cross::Sc2CornCrossing crossing;
        crossing.particles = specs;
        for (std::size_t r = 0; r < specs.size(); ++r) {
            out.records.push_back(r);
            out.gains.push_back(specs[r].look.gain);
            out.rate += specs[r].record.emissionRate.initValue;
            out.pool += specs[r].record.maxParticles;
        }
        out.m3 = ExportHost(SkeletonHost(), [&](const wem::Document& staged) {
            std::vector<cross::Sc2CornCrossing> nodes;
            for (u32 n = 0; n < staged.models[0].nodes.size(); ++n)
                if (staged.models[0].nodes.nodes[n].kind == wem::NodeKind::Wc3CornEmitter) {
                    crossing.node = n;
                    nodes.push_back(crossing);
                }
            return nodes;
        });
        return out;
    };
    const Crossed thinned = crossed(trail);
    // Inside the one second it runs (from two frames in, B4), its tail
    // grown.
    const auto flown = [&](const Crossed& c, f32 speed) {
        er::Sc2RecordOptions e;
        e.seed = 1;
        e.frames = 90;
        e.path.velocity = {speed, 0.0f, 0.0f};
        std::string error;
        const std::optional<er::Recording> exported = er::RecordSc2(c.m3, e, error);
        INFO(error);
        REQUIRE(exported);
        return DrawTrail(*exported, c.records, speed, false, additive, c.gains, 4, 28);
    };
    std::map<f32, std::pair<TrailDrawn, TrailDrawn>> drawn;
    for (const f32 speed : {6.0f, 9.0f, 20.0f}) {
        er::CornRecordOptions o;
        o.seed = 1;
        o.frames = 90;
        o.path.start = {0.0f, 0.0f, kPivotZ};
        o.path.velocity = {speed, 0.0f, 0.0f};
        o.path.yaw = std::numbers::pi_v<f32> / 2.0f;
        std::string error;
        const std::optional<er::Recording> source = er::RecordCorn(pkb, o, error);
        INFO(error);
        REQUIRE(source);
        drawn[speed] = {DrawTrail(*source, {layer}, speed, true, additive, {1.0}, 4, 28),
                        flown(thinned, speed)};
    }
    // The same trail at the source's own rate at 900 (its gap as wide, the
    // top speed it reaches there), each particle as the source's.
    std::string plainLines;
    const auto [plainLayer, plainTrail] =
        fitted(2000.0 * drawn.at(9.0f).first.perSecond / thinned.rate, plainLines);
    REQUIRE_FALSE(plainTrail.empty());
    const Crossed plain = crossed(plainTrail);
    const TrailDrawn plainDrawn = flown(plain, 9.0f);

    // The sprite as the fit takes one it does not read: soft and round.
    std::vector<f64> soft;
    for (int i = 0; i <= 32; ++i) {
        const f64 r = i / 64.0, sigma = 1.0 / 6.0;
        soft.push_back(std::exp(-r * r / (2.0 * sigma * sigma)));
    }
    const f64 apart = corn_fit::RippleSpacing(soft).value_or(0.0);
    std::string table = "speed: source a second, apart, light | export a second, apart, light, "
                        "most, narrowest";
    for (const auto& [speed, d] : drawn) {
        char line[200];
        std::snprintf(line, sizeof line, "\n%.0f: %.1f, %.4f, %.4f | %.1f, %.4f, %.4f, %u, %.4f",
                      speed * 100.0, d.first.perSecond, d.first.spacing, d.first.light,
                      d.second.perSecond, d.second.spacing, d.second.light, d.second.most,
                      d.second.narrowest);
        table += line;
    }
    INFO(table << "\nfitted at " << thinned.rate << " a second, at the source's rate " << plain.rate
               << " (light " << plainDrawn.light << "); a soft sprite stands " << apart
               << " of its width apart");
    const auto& [slow, slowExport] = drawn.at(6.0f);
    const auto& [nominal, nominalExport] = drawn.at(9.0f);
    const auto& [fast, fastExport] = drawn.at(20.0f);
    // The source lays its births by distance; the export by time.
    for (const TrailDrawn* d : {&slow, &fast})
        CHECK(std::abs(d->spacing - nominal.spacing) <= 0.05 * nominal.spacing);
    for (const TrailDrawn* d : {&slowExport, &nominalExport, &fastExport})
        CHECK(std::abs(d->perSecond - thinned.rate) <= 0.05 * thinned.rate);
    CHECK(std::abs(plain.rate - nominal.perSecond) <= 0.05 * nominal.perSecond);
    // At the fastest no further apart than the sprite allows, or than the
    // source's own stand, within Rule A on its size; the light of the trail
    // at the source's rate.
    REQUIRE(fastExport.narrowest > 0.0);
    CHECK(fastExport.spacing <= std::max(apart * fastExport.narrowest, fast.spacing) * 1.1);
    CHECK(std::abs(nominalExport.light / plainDrawn.light - 1.0) <= 0.1);
    // The pool never fills.
    CHECK(fastExport.most < thinned.pool);
}

TEST_CASE("corn_sc2: a ray drawn off the point its velocity moves", "[cornsc2][casc]") {
    const auto fitted = [](const std::string& leaf, Wc3ArtTier tier, const std::string& layer) {
        std::string skip;
        const std::vector<u8> pkb = FromStorage(leaf, skip, tier);
        if (!skip.empty())
            SKIP(skip);
        const corn_read::ReadResult read = corn_read::ReadEffect(pkb);
        REQUIRE(read.model);
        corn_fit::FitOptions options;
        options.clips = {{30.0f}};
        const corn_fit::EffectFit fit = corn_fit::FitEffect(*read.model, options);
        for (const corn_fit::LayerFit& lf : fit.layers)
            if (lf.layer == layer)
                return lf.particles;
        return std::vector<cross::Sc2ParticleSpec>{};
    };

    SECTION("the Ascended Light's rays start at their emitter: a Trail from a point") {
        // Each axis quad stands about half its length behind the point
        // sVelocity moves, which starts at the emitter: StarCraft II's Trail
        // draws it from there, where a Tail centred it on a box of births and
        // turned it apart from where it stood.
        const auto records = fitted("sharedfx/ascendedlight/ascendedlightdim.pkb",
                                    Wc3ArtTier::Classic, "LightconeV");
        REQUIRE_FALSE(records.empty());
        for (const cross::Sc2ParticleSpec& r : records) {
            CHECK(r.record.instanceType == m3::ParticleInstanceType::Trail);
            CHECK(r.record.emitterShape == m3::EmitterShape::Point);
        }
    }

    SECTION("the priest's spheroids launch along their place: Radial, inward") {
        // Each flare stands on its velocity's line through the emitter, and
        // falls back along it; a random direction turned it off that line.
        const auto records = fitted("units/human/priest/priestattack.pkb", Wc3ArtTier::Definitive,
                                    "FlareSimple01BW");
        REQUIRE(records.size() >= 2u);
        for (const cross::Sc2ParticleSpec& r : records) {
            CHECK(r.record.instanceType == m3::ParticleInstanceType::Tail);
            CHECK(r.record.velocityType == 1u);
            CHECK(r.record.initialSpeed.initValue < 0.0f);
            CHECK(r.record.initialSpeedRandom.initValue < 0.0f);
        }
    }
}

TEST_CASE("corn_sc2: a beam standing on one end crosses as a quad pinned there",
          "[cornsc2][casc]") {
    // An axial quad drawn about a centre that keeps one end where it is born
    // while its axis grows on a curve of its own: no Tail's length follows it
    // (its length is its size's), and it crossed as a square facing the
    // camera. StarCraft II's Pinned quad spans a particle's birth place and
    // the particle: the far end is the particle, launched under a stiff drag.
    // Both recorded standing: each end's height and the quad's length over
    // life agree within Rule A, weighed by the alpha they show with; the same
    // records as squares do not.
    struct Beam {
        const char* leaf;
        const char* layer;
        bool caps;
    };
    // Starfall's beams hang from the sky and fall; the Necropolis's pillar
    // stands on the ground and rises.
    for (const Beam& beam :
         {Beam{"abilities/spells/nightelf/starfall/starfallcaster.pkb", "SoftBeamBW2", true},
          Beam{"buildings/undead/ubirth/pillaroflight_ubirth.pkb", "SpikeBeamGreen", true}})
        DYNAMIC_SECTION(beam.leaf << " | " << beam.layer) {
        std::string skip;
        const std::vector<u8> pkb = FromStorage(beam.leaf, skip, Wc3ArtTier::Reforged);
        if (!skip.empty())
            SKIP(skip);
        const corn_read::ReadResult read = corn_read::ReadEffect(pkb);
        REQUIRE(read.model);
        corn_fit::FitOptions options;
        options.clips = {{30.0f}};
        const corn_fit::EffectFit fit = corn_fit::FitEffect(*read.model, options);
        std::vector<cross::Sc2ParticleSpec> records;
        for (const corn_fit::LayerFit& lf : fit.layers)
            if (lf.layer == beam.layer)
                records = lf.particles;
        std::string lines;
        bool said = false;
        for (const corn_fit::LedgerLine& l : fit.ledger)
            if (l.layer == beam.layer) {
                lines += l.what + "\n";
                said = said || l.what.rfind("motion: a beam standing on one end", 0) == 0;
            }
        INFO(lines);
        REQUIRE_FALSE(records.empty());
        CHECK(said);
        for (const cross::Sc2ParticleSpec& r : records) {
            CHECK(r.record.instanceType == m3::ParticleInstanceType::Pinned);
            CHECK(r.record.instanceDistance == 1.0f);
        }
        std::size_t layer = 0;
        while (layer < read.model->layers.size() && read.model->layers[layer].name != beam.layer)
            ++layer;
        REQUIRE(layer < read.model->layers.size());

        // Each end's height above the node and the quad's length, over life.
        struct Ends {
            er::LifeCurve low, high, length;
        };
        const auto endsOf = [&](const er::Recording& r, const std::vector<std::size_t>& layers,
                                bool caps, f64 pivot) {
            std::vector<f64> life, lows, highs, lengths, shows;
            for (const er::Frame& f : r.frames)
                for (const std::size_t l : layers)
                    for (const er::Particle& p : f.layers[l].particles) {
                        const f64 size = p[er::Stream::Size][0];
                        // A quad with no axis is the square of its size.
                        f64 length = 2.0 * size, up = size;
                        if (p.Has(er::Stream::Axis0)) {
                            const auto& v = p[er::Stream::Axis0];
                            const f64 a = std::sqrt(f64(v[0]) * v[0] + f64(v[1]) * v[1] + f64(v[2]) * v[2]);
                            const f64 half = 0.5 + (caps && a > 0.0 ? size / a : 0.0);
                            length = 2.0 * half * a;
                            up = half * std::abs(v[2]);
                        }
                        const f64 z = p[er::Stream::Position][2] - f.emitter[2][3] - pivot;
                        life.push_back(p.lifeRatio);
                        lows.push_back(z - up);
                        highs.push_back(z + up);
                        lengths.push_back(length);
                        shows.push_back(std::max(0.0, f64(p[er::Stream::Color][3])));
                    }
            return Ends{er::BinByLife(life, lows, shows, 20), er::BinByLife(life, highs, shows, 20),
                        er::BinByLife(life, lengths, shows, 20)};
        };
        er::CornRecordOptions o;
        o.seed = 1;
        o.frames = 300;
        o.path.start = {0.0f, 0.0f, kPivotZ};
        o.path.yaw = std::numbers::pi_v<f32> / 2.0f;
        std::string error;
        const std::optional<er::Recording> source = er::RecordCorn(pkb, o, error);
        INFO(error);
        REQUIRE(source);
        const Ends drawn = endsOf(*source, {layer}, beam.caps, 0.0);
        const f64 peak = er::Peak(drawn.length);
        REQUIRE(peak > 1.0);

        // How far the records' ends and length stand off the source's, of its
        // longest.
        const auto off = [&](std::vector<cross::Sc2ParticleSpec> specs) {
            cross::Sc2CornCrossing crossing;
            crossing.particles = std::move(specs);
            std::vector<std::size_t> all;
            for (std::size_t r = 0; r < crossing.particles.size(); ++r)
                all.push_back(r);
            const std::vector<u8> m3bytes = ExportHost(SkeletonHost(), [&](const wem::Document& staged) {
                std::vector<cross::Sc2CornCrossing> nodes;
                for (u32 n = 0; n < staged.models[0].nodes.size(); ++n)
                    if (staged.models[0].nodes.nodes[n].kind == wem::NodeKind::Wc3CornEmitter) {
                        crossing.node = n;
                        nodes.push_back(crossing);
                    }
                return nodes;
            });
            er::Sc2RecordOptions e;
            e.seed = 1;
            e.frames = 300;
            std::string failed;
            const std::optional<er::Recording> exported = er::RecordSc2(m3bytes, e, failed);
            INFO(failed);
            REQUIRE(exported);
            const Ends crossed = endsOf(*exported, all, false, kPivotZ);
            return std::array<f64, 3>{er::RuleAError(drawn.low, crossed.low, peak),
                                      er::RuleAError(drawn.high, crossed.high, peak),
                                      er::RuleAError(drawn.length, crossed.length, peak)};
        };
        const std::array<f64, 3> pinned = off(records);
        INFO("pinned: low end " << pinned[0] << ", high end " << pinned[1] << ", length " << pinned[2]
                                << " of " << peak);
        for (const f64 miss : pinned)
            CHECK(miss <= 0.1);
        // As it crossed before: the camera's square.
        for (cross::Sc2ParticleSpec& r : records)
            r.record.instanceType = m3::ParticleInstanceType::Billboard;
        const std::array<f64, 3> square = off(records);
        INFO("as squares: low end " << square[0] << ", high end " << square[1] << ", length "
                                    << square[2]);
        CHECK(square[2] > 0.3);
        }
}

TEST_CASE("corn_sc2: a head that lays a trail as it circles or falls is slots its trail rides",
          "[cornsc2][casc]") {
    // StarCraft II's trail link hands a child its head's place in the head's
    // own space and lays what one step births in one place: behind a head on
    // a spinning bone the trail went straight down, in clumps. Such a head is
    // a few slots instead, each a bone keyed over one life, and its trail a
    // world-space rider the emitter's sweep lays along the way. Born at a
    // rate, the slots loop, a head that draws is their quads, and a rider
    // lays nothing as its bone flies back from where the head dies to where
    // it is born. Born once together, each is one life keyed per clip, a
    // head that draws a record seated at its bone, and a rider lays from the
    // head's birth to its death.
    struct Head {
        const char* leaf;
        const char* head;
        const char* trail;
        bool draws, turns, once;
    };
    // The Necropolis's falling stars circle, born at a rate; Starfall's are
    // born together, and its star draws nothing and falls one way, laying
    // rings.
    for (const Head& h : {Head{"buildings/undead/ubirth/pillaroflight_ubirth.pkb", "FlareSimpleBW",
                               "FlareSimple01BW", true, true, false},
                          Head{"abilities/spells/nightelf/starfall/starfalltarget.pkb",
                               "FlareSimpleBW", "FlareSimple01BW", true, true, true},
                          Head{"abilities/spells/nightelf/starfall/starfalltarget.pkb", "L5",
                               "CleanwaveSoftBW", false, false, true}})
        DYNAMIC_SECTION(h.leaf << " | " << h.head) {
        std::string skip;
        const std::vector<u8> pkb = FromStorage(h.leaf, skip, Wc3ArtTier::Reforged);
        if (!skip.empty())
            SKIP(skip);
        const corn_read::ReadResult read = corn_read::ReadEffect(pkb);
        REQUIRE(read.model);
        corn_fit::FitOptions options;
        options.clips = {{30.0f}};
        const corn_fit::EffectFit fit = corn_fit::FitEffect(*read.model, options);
        std::string lines;
        for (const corn_fit::LedgerLine& l : fit.ledger)
            if (l.layer == h.head || l.layer == h.trail)
                lines += l.layer + ": " + l.what + "\n";
        INFO(lines);
        const auto named = [&](const std::vector<corn_fit::LayerFit>& in,
                               const char* name) -> const corn_fit::LayerFit* {
            for (const corn_fit::LayerFit& lf : in)
                if (lf.layer == name)
                    return &lf;
            return nullptr;
        };
        // Its bones: quads where it draws at a rate, bones alone otherwise.
        const corn_fit::LayerFit* bones = named(h.draws && !h.once ? fit.layers : fit.heads, h.head);
        REQUIRE(bones != nullptr);
        REQUIRE_FALSE(bones->sprites.empty());
        CHECK(bones->particles.empty());
        // A way's fall and its turn about the z, from its birth to its death.
        const auto wayOf = [](const std::vector<Vector3f>& way, f64& fell, f64& turned) {
            fell = f64(way.front().z) - way.back().z;
            turned = 0.0;
            for (std::size_t k = 0; k + 1 < way.size(); ++k)
                turned += std::remainder(std::atan2(f64(way[k + 1].y), f64(way[k + 1].x)) -
                                             std::atan2(f64(way[k].y), f64(way[k].x)),
                                         2.0 * std::numbers::pi);
            turned = std::abs(turned);
        };
        for (std::size_t s = 0; s < bones->sprites.size(); ++s) {
            const cross::Sc2BakedSprite& sprite = bones->sprites[s];
            CHECK(sprite.draws == (h.draws && !h.once));
            std::vector<Vector3f> way;
            if (h.once) {
                // One life, keyed per clip from its one birth; no loop.
                REQUIRE(s < bones->lives.size());
                CHECK(bones->lives[s].births.squirts.size() == 1);
                CHECK(sprite.lays.keys.empty());
                way = bones->lives[s].places;
            } else {
                // A loop of several lives, each on draws of its own, that
                // its riders lay on but for two steps together a life, its
                // death's and its birth's.
                const std::vector<Vector3f>& keys = sprite.position.keys;
                const std::size_t frames = keys.size();
                CHECK(sprite.position.period > 0.0f);
                REQUIRE(sprite.lays.keys.size() == frames);
                CHECK(sprite.lays.period == sprite.position.period);
                std::size_t born = frames;
                u32 off = 0, lives = 0;
                for (std::size_t k = 0; k < frames; ++k) {
                    off += sprite.lays.keys[k] == 0.0f ? 1 : 0;
                    if (sprite.lays.keys[k] == 0.0f &&
                        sprite.lays.keys[(k + frames - 1) % frames] == 0.0f) {
                        born = k;
                        ++lives;
                    }
                }
                REQUIRE(lives > 1);
                CHECK(off == 2 * lives);
                REQUIRE(frames % lives == 0);
                // The loop lasts four seconds or more, and its lives differ.
                CHECK(sprite.position.period >= 4.0f);
                const std::size_t life = frames / lives;
                f64 apart = 0.0;
                for (std::size_t k = 0; k < life; ++k) {
                    const Vector3f &a = keys[(born + k) % frames],
                                   &b = keys[(born + life + k) % frames];
                    apart = std::max(apart, std::hypot(f64(a.x) - b.x, f64(a.y) - b.y));
                    way.push_back(a);
                }
                CHECK(apart > 0.05);
            }
            REQUIRE(way.size() > 2);
            f64 fell = 0.0, turned = 0.0;
            wayOf(way, fell, turned);
            CHECK(fell > 1.0);
            if (h.turns)
                CHECK(turned > std::numbers::pi / 6.0);
            else
                CHECK(turned < 1e-3);
        }
        // What it draws born once: one record seated at each bone.
        if (h.draws && h.once) {
            const corn_fit::LayerFit* own = named(fit.layers, h.head);
            REQUIRE(own != nullptr);
            REQUIRE(own->particles.size() == 1);
            CHECK(own->riding.size() == bones->sprites.size());
            const m3::ParticleEmitter& record = own->particles.front().record;
            CHECK(record.emitterShape == m3::EmitterShape::Point);
            CHECK(record.initialSpeed.initValue == 0.0f);
            CHECK(record.gravity == 0.0f);
            CHECK((record.additionalFlags & m3::ParticleAdditionalFlag::WorldSpace) ==
                  m3::ParticleAdditionalFlag::None);
            CHECK(own->particles.front().spin == 0.0f);
            for (const corn_fit::LayerFit::Ride& ride : own->riding) {
                REQUIRE(ride.births.size() == 1);
                REQUIRE(ride.births.front().squirts.size() == 1);
                CHECK(ride.births.front().squirts.front().second >= 1);
            }
        }
        // The trail: a rider a bone, left in the world, and no trail child.
        const corn_fit::LayerFit* trail = named(fit.layers, h.trail);
        for (const corn_fit::LayerFit& lf : fit.layers)
            for (const corn_fit::LayerFit::Trail& link : lf.trails)
                CHECK(link.layer != h.trail);
        REQUIRE(trail != nullptr);
        CHECK(trail->riding.size() == bones->sprites.size());
        REQUIRE_FALSE(trail->particles.empty());
        for (const cross::Sc2ParticleSpec& spec : trail->particles)
            CHECK((spec.record.additionalFlags & m3::ParticleAdditionalFlag::WorldSpace) !=
                  m3::ParticleAdditionalFlag::None);
        for (const corn_fit::LayerFit::Ride& ride : trail->riding) {
            CHECK(ride.layer == h.head);
            REQUIRE_FALSE(ride.births.empty());
            CHECK(ride.births.front().rate > 0.0f);
            // Laid while its head lives, where the head is born once.
            CHECK((ride.births.front().lasts > 0.0) == h.once);
        }
    }
}

TEST_CASE("corn_sc2: a colour that is a line per particle crosses, not as black",
          "[cornsc2][casc]") {
    // The captain's sacrifice's fire and smoke: a colour that holds, and an
    // alpha on a line of each particle's own over its life. The fit read such
    // a stream's lane 0 alone, left the record's keys at 0 and said "white":
    // both layers drew nothing (the P3 gate's G3 on rocks).
    std::string skip;
    const std::vector<u8> pkb = FromStorage("cinematics/a0m2c030_captainssacrifice/vfx/rocks.pkb",
                                            skip, Wc3ArtTier::Classic);
    if (!skip.empty())
        SKIP(skip);
    const corn_read::ReadResult read = corn_read::ReadEffect(pkb);
    REQUIRE(read.model);
    corn_fit::FitOptions options;
    options.clips = {{30.0f}};
    const corn_fit::EffectFit fit = corn_fit::FitEffect(*read.model, options);
    for (const char* name : {"Fadefire8x8", "TFXSmokeBlury8x8"}) {
        INFO(name);
        const corn_fit::LayerFit* layer = nullptr;
        for (const corn_fit::LayerFit& lf : fit.layers)
            if (lf.layer == name)
                layer = &lf;
        REQUIRE(layer != nullptr);
        REQUIRE_FALSE(layer->particles.empty());
        for (const cross::Sc2ParticleSpec& r : layer->particles) {
            const m3::ColorBGRA& mid = r.record.colorMid.initValue;
            CHECK(std::max({mid.r, mid.g, mid.b}) > 0);
            CHECK(mid.a > 0);
        }
        for (const corn_fit::LedgerLine& line : fit.ledger)
            if (line.layer == name)
                CHECK(line.what.find(": white") == std::string::npos);
    }
}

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

// A spawner aged by `self.invLife = inf` has a life of no length: its first
// step ends it, and what it kicks is its one burst. The small building death
// kicks its wood and sparks so, as each of three flashes dies; read as heads
// that never die, their riders were born 90 and 150 a second each for as long
// as the Death ran.
TEST_CASE("corn_sc2: a spawner its first step ends births its one burst", "[cornsc2][casc]") {
    std::string skip;
    const std::vector<u8> pkb =
        FromStorage("sharedfx/hubuildingdeath_small/hubuildingdeath_small.pkb", skip);
    if (!skip.empty())
        SKIP(skip);
    REQUIRE(!pkb.empty());
    const corn_read::ReadResult read = corn_read::ReadEffect(pkb);
    REQUIRE(read.model);
    corn_fit::FitOptions options;
    options.clips = {{30.0f}};
    const corn_fit::EffectFit fit = corn_fit::FitEffect(*read.model, options);
    const std::optional<er::Recording> played = RecordStill(pkb, 1);
    REQUIRE(played);
    for (const std::string name : {"WoodShrapnel2x2", "FlareSimpleBW6"}) {
        std::string ledger;
        for (const corn_fit::LedgerLine& l : fit.ledger)
            if (l.layer == name)
                ledger += "\n  " + l.what;
        INFO(name << ":" << ledger);
        const auto lf = std::find_if(fit.layers.begin(), fit.layers.end(),
                                     [&](const corn_fit::LayerFit& f) { return f.layer == name; });
        REQUIRE(lf != fit.layers.end());
        std::size_t layer = 0;
        while (layer < read.model->layers.size() && read.model->layers[layer].name != name)
            ++layer;
        REQUIRE(layer < played->layers.size());
        const std::vector<u32> source = played->BirthsPerFrame(layer);
        cross::Sc2CornCrossing crossing;
        crossing.particles = lf->particles;
        const std::vector<u8> m3bytes = ExportHost(SkeletonHost(), [&](const wem::Document& staged) {
            std::vector<cross::Sc2CornCrossing> out;
            for (u32 n = 0; n < staged.models[0].nodes.size(); ++n)
                if (staged.models[0].nodes.nodes[n].kind == wem::NodeKind::Wc3CornEmitter) {
                    crossing.node = n;
                    out.push_back(crossing);
                }
            return out;
        });
        const std::optional<er::Recording> exported = RecordStillExport(m3bytes, 1);
        REQUIRE(exported);
        // As many as the runtime's, and none once its bursts are over.
        u64 ran = 0;
        f64 shown = 0.0;
        std::size_t ranLast = 0, shownLast = 0;
        for (std::size_t f = 0; f < source.size(); ++f) {
            ran += source[f];
            ranLast = source[f] > 0 ? f : ranLast;
        }
        for (std::size_t r = 0; r < exported->layers.size(); ++r) {
            const std::vector<u32> per = exported->BirthsPerFrame(r);
            for (std::size_t f = 0; f < per.size(); ++f) {
                shown += per[f] * ShareOf(*lf, r);
                shownLast = per[f] > 0 ? std::max(shownLast, f) : shownLast;
            }
        }
        INFO("the runtime births " << ran << " to frame " << ranLast << ", the export " << shown
                                   << " to frame " << shownLast);
        REQUIRE(ran > 0u);
        CHECK(std::llround(shown) == static_cast<long long>(ran));
        CHECK(shownLast <= ranLast + 3);
    }
}

TEST_CASE("corn_sc2: what many spawners birth for a while crosses as that window",
          "[cornsc2][casc]") {
    // P2.5: the cavern dust's smoke is spawned through six spawners, 205 of
    // them, from 0.4 s for 3.6 s, its fire by every fourth of them (each
    // hands its running index, D§7.1) at the size they hand it; Resurrect's
    // flare by 70, from 0.3 s for 1.4 s. Each crosses as its mean rate keyed
    // on and off where the runtime's births start and stop, the export
    // still, as the runtime.
    struct Case {
        const char* path;
        const char* layer;
        Wc3ArtTier tier;
    };
    for (const Case c : {Case{"doodads/cinematic/caverndust/caverndust.pkb", "TFXSmokeBlury8x8",
                              Wc3ArtTier::Definitive},
                         Case{"doodads/cinematic/caverndust/caverndust.pkb", "Fadefire8x8",
                              Wc3ArtTier::Definitive},
                         Case{"abilities/spells/human/resurrect/resurrecttarget.pkb", "FlareBW",
                              Wc3ArtTier::Reforged}}) {
        DYNAMIC_SECTION(c.path << " | " << c.layer) {
            std::string skip;
            const std::vector<u8> pkb = FromStorage(c.path, skip, c.tier);
            if (!skip.empty())
                SKIP(skip);
            const corn_read::ReadResult read = corn_read::ReadEffect(pkb);
            REQUIRE(read.model);
            std::string names;
            for (const corn_read::Layer& l : read.model->layers)
                names += " " + l.name;
            INFO("layers:" << names);
            corn_fit::FitOptions options;
            options.clips = {{30.0f}};
            const corn_fit::EffectFit fit = corn_fit::FitEffect(*read.model, options);
            std::string ledger;
            for (const corn_fit::LedgerLine& l : fit.ledger)
                if (l.layer == c.layer)
                    ledger += "\n  " + l.what;
            INFO("ledger:" << ledger);
            const auto lf =
                std::find_if(fit.layers.begin(), fit.layers.end(),
                             [&](const corn_fit::LayerFit& f) { return f.layer == c.layer; });
            REQUIRE(lf != fit.layers.end());
            std::size_t layer = 0;
            while (layer < read.model->layers.size() && read.model->layers[layer].name != c.layer)
                ++layer;
            // The runtime's births, the mean of four seeds.
            constexpr u32 kSeeds = 4;
            std::vector<f64> source(kFrames, 0.0);
            for (u32 seed = 1; seed <= kSeeds; ++seed) {
                const std::optional<er::Recording> played = RecordStill(pkb, seed);
                REQUIRE(played);
                REQUIRE(layer < played->layers.size());
                const std::vector<u32> per = played->BirthsPerFrame(layer);
                for (std::size_t f = 0; f < per.size() && f < source.size(); ++f)
                    source[f] += per[f] / static_cast<f64>(kSeeds);
            }
            cross::Sc2CornCrossing crossing;
            crossing.particles = lf->particles;
            const std::vector<u8> m3bytes =
                ExportHost(SkeletonHost(), [&](const wem::Document& staged) {
                    std::vector<cross::Sc2CornCrossing> out;
                    for (u32 n = 0; n < staged.models[0].nodes.size(); ++n)
                        if (staged.models[0].nodes.nodes[n].kind == wem::NodeKind::Wc3CornEmitter) {
                            crossing.node = n;
                            out.push_back(crossing);
                        }
                    return out;
                });
            const std::optional<er::Recording> exported = RecordStillExport(m3bytes, 1);
            REQUIRE(exported);
            std::vector<f64> sc2(kFrames, 0.0);
            for (std::size_t r = 0; r < exported->layers.size(); ++r) {
                const std::vector<u32> per = exported->BirthsPerFrame(r);
                for (std::size_t f = 0; f < per.size() && f < sc2.size(); ++f)
                    sc2[f] += per[f];
            }
            // As many, and when: the largest gap between the shares born by
            // each frame (the KS distance of their birth times).
            const f64 sourceAll = std::accumulate(source.begin(), source.end(), 0.0);
            const f64 sc2All = std::accumulate(sc2.begin(), sc2.end(), 0.0);
            REQUIRE(sourceAll > 0.0);
            REQUIRE(sc2All > 0.0);
            f64 a = 0.0, b = 0.0, gap = 0.0;
            std::size_t sourceLast = 0, sc2Last = 0;
            for (std::size_t f = 0; f < source.size(); ++f) {
                a += source[f] / sourceAll;
                b += sc2[f] / sc2All;
                gap = std::max(gap, std::abs(a - b));
                sourceLast = source[f] > 0.0 ? f : sourceLast;
                sc2Last = sc2[f] > 0.0 ? f : sc2Last;
            }
            INFO("the runtime births " << sourceAll << " to frame " << sourceLast << ", the export "
                                       << sc2All << " to frame " << sc2Last
                                       << "; their times apart by " << gap);
            CHECK(std::abs(sc2All - sourceAll) <= 0.1 * sourceAll);
            CHECK(gap <= 0.15);
            // Nothing after the window.
            CHECK(sc2Last <= sourceLast + 3);
        }
    }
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

TEST_CASE("corn_fit: two added records summed draw a colour three keys miss", "[cornsc2]") {
    // Two flares, one early and one late: rising to 0.8 by a fifth of life
    // and falling to nothing at its end, and nothing until halfway then
    // rising to 0.8. Their sum dips between two peaks, which no three keys
    // hold; each is three keys of its own (P4.4, D§20.3 I8).
    std::vector<f64> at, weights;
    std::vector<corn_dag::Lanes> colour;
    for (u32 i = 0; i <= 40; ++i) {
        const f64 x = i / 40.0;
        at.push_back(x);
        const f64 early = x < 0.2 ? 0.8 * x / 0.2 : 0.8 * (1.0 - x) / 0.8;
        const f64 late = x < 0.5 ? 0.0 : 0.8 * (x - 0.5) / 0.5;
        colour.push_back({early + late, 0.0, 0.0, 0.0});
        weights.push_back(1.0);
    }
    const corn_dag::Lanes cost{1.0, 1.0, 1.0, 1.0};
    const corn_fit::Keys3 one = corn_fit::FitKeys3(at, colour, 1, false, &weights, cost);
    const std::vector<corn_fit::Keys3> two =
        corn_fit::FitSuperposed(at, colour, 1, 2, weights, cost);
    REQUIRE(two.size() == 2u);
    f64 summed = 0.0;
    for (std::size_t i = 0; i < at.size(); ++i)
        summed =
            std::max(summed, std::abs(two[0].At(at[i])[0] + two[1].At(at[i])[0] - colour[i][0]));
    INFO("three keys off by " << one.error << ", two records summed by " << summed);
    // Rule A's tolerance: three keys miss it, two records summed meet it.
    constexpr f64 kTau = 0.1;
    CHECK(one.error > kTau);
    CHECK(summed <= kTau);
    // Each record's keys as a byte holds them.
    for (const corn_fit::Keys3& keys : two)
        for (const corn_dag::Lanes& key : {keys.start, keys.mid, keys.end}) {
            CHECK(key[0] >= 0.0);
            CHECK(key[0] <= 1.0);
        }
}

TEST_CASE("corn_fit: a life flipbook draws a colour its keys miss", "[cornsc2]") {
    // Two pulses over life, red alone: a quick flash at a tenth of life and a
    // slow swell late. No three keys hold both; keys over them, and a
    // flipbook's cells walked over life each holding the share of the keys
    // that shows, do (P4.6, D§10.2).
    corn_fit::FlipbookTarget target;
    for (u32 i = 0; i <= 40; ++i) {
        const f64 x = i / 40.0;
        target.at.push_back(x);
        const f64 flash = std::max(0.0, 1.0 - std::abs(x - 0.1) / 0.08);
        const f64 swell = x < 0.5 ? 0.0 : 0.6 * std::sin((x - 0.5) / 0.5 * std::numbers::pi);
        target.drawn.push_back({flash + swell, 0.2, 0.0, 0.0});
        target.weights.push_back({1.0, 1.0, 1.0, 0.0});
        target.under.push_back(1.0);
    }
    target.cost = {1.0, 1.0, 1.0, 0.0};
    std::vector<corn_dag::Lanes> red;
    for (const corn_dag::Lanes& d : target.drawn)
        red.push_back({d[0], 0.0, 0.0, 0.0});
    const corn_fit::Keys3 alone = corn_fit::FitKeys3(target.at, red, 1);
    constexpr f64 kTau = 0.1;
    CHECK(alone.error > kTau);
    std::optional<corn_fit::FlipbookFit> passing;
    u32 cells = 0;
    for (const u32 n : {8u, 16u, 32u, 64u}) {
        corn_fit::FlipbookFit fit = corn_fit::FitFlipbook(target, n);
        INFO(n << " cells off by " << fit.error);
        REQUIRE(fit.multiply.size() == n);
        if (fit.error <= kTau) {
            passing = std::move(fit);
            cells = n;
            break;
        }
    }
    INFO("three keys off by " << alone.error);
    REQUIRE(passing);
    CHECK(cells <= 32u);
    // The keys stand over what is drawn, so no cell multiplies past 1.
    for (std::size_t i = 0; i < target.at.size(); ++i)
        for (std::size_t k = 0; k < 3; ++k)
            CHECK(passing->colour.At(target.at[i])[k] >= target.drawn[i][k] - 1e-9);
    for (const std::array<f32, 4>& m : passing->multiply)
        for (const f32 v : m) {
            CHECK(v >= 0.0f);
            CHECK(v <= 1.0f);
        }
    // The walk runs from the first cell to the last, and lands on each as
    // StarCraft II's flipbook does (but exactly halfway between two, where
    // how the arithmetic is contracted decides).
    const corn_fit::FlipbookWalk& walk = passing->walk;
    CHECK(walk.start == 0u);
    CHECK(walk.end == cells - 1);
    namespace sc2 = renderer::particle::sc2;
    sc2::QuadBatch batch;
    batch.flipbookMidKeyTime = static_cast<f32>(walk.midTime);
    batch.flipbookFrames = {static_cast<f32>(walk.start), static_cast<f32>(walk.mid),
                            static_cast<f32>(walk.end)};
    sc2::QuadFlags flags;
    flags.flipbookUv = true;
    for (u32 i = 0; i <= 100; ++i) {
        const f64 life = i / 100.0;
        const f64 along = life <= walk.midTime
                              ? (static_cast<f64>(walk.mid) - walk.start) * life / walk.midTime
                              : (static_cast<f64>(walk.end) - walk.mid) * (life - walk.midTime) /
                                    (1.0 - walk.midTime);
        constexpr f64 kHalfway = 1e-4;
        if (std::abs(along - std::floor(along) - 0.5) < kHalfway)
            continue;
        CHECK(static_cast<i32>(walk.At(life)) ==
              sc2::FlipbookCell(sc2::QuadInput{}, static_cast<f32>(life), batch, flags));
    }
}

TEST_CASE("corn_sc2: an added colour three keys miss crosses as records summed",
          "[cornsc2][casc]") {
    // A cinematic haze's flare: its colour as it shows (times its alpha and
    // area) is off by 0.16 in three keys, 0.08 as two records summed.
    std::string skip;
    const std::vector<u8> pkb =
        FromStorage("doodads/cinematic/haze/haze2.pkb", skip, Wc3ArtTier::Classic);
    if (!skip.empty())
        SKIP(skip);
    const corn_read::ReadResult read = corn_read::ReadEffect(pkb);
    REQUIRE(read.model);
    const auto wave = [&](bool sum) {
        corn_fit::FitOptions options;
        options.clips = {{30.0f}};
        options.sum = sum;
        // Against the keys alone, not the flipbook that takes what they miss.
        options.flipbook = false;
        corn_fit::EffectFit fit = corn_fit::FitEffect(*read.model, options);
        for (const corn_fit::LayerFit& lf : fit.layers)
            UNSCOPED_INFO("layer " << lf.layer << ": " << lf.particles.size() << " record(s)");
        std::vector<std::string> lines;
        for (const corn_fit::LedgerLine& l : fit.ledger)
            if (l.layer == "FlareSimple01BW" && l.what.rfind("colour:", 0) == 0)
                lines.push_back(l.what);
        for (corn_fit::LayerFit& lf : fit.layers)
            if (lf.layer == "FlareSimple01BW")
                return std::pair{std::move(lf), lines};
        return std::pair{corn_fit::LayerFit{}, lines};
    };
    const auto [one, oneSays] = wave(false);
    const auto [two, twoSays] = wave(true);
    REQUIRE(one.particles.size() == 1u);
    CHECK(one.summed.empty());
    CHECK(std::any_of(oneSays.begin(), oneSays.end(), [](const std::string& s) {
        return s.find("in three keys, off by") != std::string::npos;
    }));
    // Two records at the full rate, each born as the one was, each its own
    // colour; added, as summing is never chosen for a blend.
    REQUIRE(two.particles.size() == 2u);
    CHECK(two.summed == std::vector<u32>{2u, 2u});
    REQUIRE(two.births.size() == 2u);
    for (std::size_t r = 0; r < 2; ++r) {
        const m3::ParticleEmitter& e = two.particles[r].record;
        CHECK(two.particles[r].look.blend == m3::BlendMode::AlphaAdd);
        CHECK(e.emissionRate.initValue == one.particles[0].record.emissionRate.initValue);
        CHECK(e.maxParticles == one.particles[0].record.maxParticles);
        CHECK(two.births[r].rate == one.births[0].rate);
        CHECK(two.births[r].squirts == one.births[0].squirts);
    }
    const auto& a = two.particles[0].record;
    const auto& b = two.particles[1].record;
    CHECK((a.colorMid.initValue.r != b.colorMid.initValue.r ||
           a.colorMid.initValue.g != b.colorMid.initValue.g ||
           a.colorStart.initValue.r != b.colorStart.initValue.r ||
           a.colorEnd.initValue.r != b.colorEnd.initValue.r || a.colorMidTime != b.colorMidTime));
    CHECK(std::any_of(twoSays.begin(), twoSays.end(), [](const std::string& s) {
        return s.find("as 2 records summed at the full rate, off by 0.0") != std::string::npos;
    }));
}

TEST_CASE("corn_sc2: a burst's colour three keys miss goes on its material in clip time",
          "[cornsc2][casc]") {
    // The demon bolt's impact wave: every particle born in one frame at one
    // life, so each is at one life fraction with every other. Its colour as
    // it shows is off by 0.25 in three keys; a factor on its material keyed
    // from the burst on carries the rest (P4.5, D§20.3 I9).
    std::string skip;
    const std::vector<u8> pkb = FromStorage(
        "abilities/spells/demon/demonboltimpact/demonboltimpact.pkb", skip, Wc3ArtTier::Classic);
    if (!skip.empty())
        SKIP(skip);
    const corn_read::ReadResult read = corn_read::ReadEffect(pkb);
    REQUIRE(read.model);
    const auto wave = [&](bool residual) {
        corn_fit::FitOptions options;
        options.clips = {{30.0f}};
        options.residual = residual;
        // Against the keys alone, not the flipbook that takes what they miss.
        options.flipbook = false;
        corn_fit::EffectFit fit = corn_fit::FitEffect(*read.model, options);
        f64 off = -1.0;
        bool missed = false;
        for (const corn_fit::LedgerLine& l : fit.ledger)
            if (l.layer == "Shockwave01BW") {
                if (const std::size_t at = l.what.find("from the burst on, off by ");
                    at != std::string::npos)
                    off = std::strtod(l.what.c_str() + at + 26, nullptr);
                missed = missed || l.what.starts_with("colour: its curve in three keys, off by");
            }
        for (corn_fit::LayerFit& lf : fit.layers)
            if (lf.layer == "Shockwave01BW")
                return std::tuple{std::move(lf), off, missed};
        return std::tuple{corn_fit::LayerFit{}, off, missed};
    };
    const auto [plain, plainOff, plainMissed] = wave(false);
    const auto [carried, off, missed] = wave(true);
    REQUIRE_FALSE(plain.particles.empty());
    CHECK(plain.residuals.empty());
    CHECK(plain.particles[0].colourKeys.empty());
    // The residual's line takes the place of the line that said three keys
    // miss.
    CHECK(plainMissed);
    CHECK_FALSE(missed);
    INFO("off by " << off << " with its material keyed");
    // Rule A's tolerance on the displayed curve in clip time.
    constexpr f64 kTau = 0.1;
    CHECK(off >= 0.0);
    CHECK(off <= kTau);
    REQUIRE(carried.residuals.size() == carried.particles.size());
    REQUIRE(carried.births.size() == carried.particles.size());
    for (std::size_t r = 0; r < carried.particles.size(); ++r) {
        const corn_fit::Residual& residual = carried.residuals[r];
        REQUIRE_FALSE(residual.at.empty());
        CHECK(residual.colour.size() == residual.at.size());
        // Added: the colour's factor alone.
        CHECK(residual.coverage.empty());
        CHECK(residual.life > 0.0);
        // Keyed in the clip from the burst on, a key a life fraction, held to
        // its end.
        const cross::Sc2Keyed& keyed = carried.particles[r].colourKeys;
        REQUIRE(keyed.size() == 1u);
        const wem::SubTrack& track = keyed[0].second;
        REQUIRE_FALSE(carried.births[r].squirts.empty());
        const f64 burst = carried.births[r].squirts.front().first;
        const std::size_t mid = residual.at.size() / 2;
        const f32 when = static_cast<f32>(burst + residual.at[mid] * residual.life);
        const auto key = std::find_if(track.times.begin(), track.times.end(),
                                      [&](f32 t) { return std::abs(t - when) < 1e-4f; });
        REQUIRE(key != track.times.end());
        f32 value = 0.0f;
        std::memcpy(&value,
                    track.values.data() +
                        sizeof(f32) * static_cast<std::size_t>(key - track.times.begin()),
                    sizeof value);
        CHECK(value == residual.colour[mid]);
        CHECK(track.times.back() == 30.0f);
    }
}

// A missile's Stand after its short Birth: what the effect does once past the
// Birth plays in the Stand, that much earlier (the arrow's trail ran 33 ms).
TEST_CASE("corn_sc2: a Stand that follows a short Birth carries on what it started", "[cornsc2]") {
    corn_fit::Births births;
    births.rate = 900.0f;
    births.lasts = 1.0;
    births.squirts = {{0.0, 4}, {0.5, 6}};
    corn_fit::ClipPlay birth, stand, standing;
    birth.seconds = 0.25f;
    stand.seconds = standing.seconds = 1.5f;
    stand.starts = standing.starts = false;
    stand.after = 0.25f;
    cross::Sc2ParticleSpec spec;
    corn_fit::KeyBirths(spec, births, {birth, stand, standing});
    REQUIRE(spec.keys.size() == 2);
    const auto values = [](const wem::SubTrack& t) {
        std::vector<std::pair<f32, f32>> out;
        for (std::size_t k = 0; k < t.times.size(); ++k) {
            f32 v = 0.0f;
            std::memcpy(&v, t.values.data() + 4 * k, 4);
            out.emplace_back(t.times[k], v);
        }
        return out;
    };
    const auto clip = [](const cross::Sc2Keyed& keyed, u32 c) -> const wem::SubTrack* {
        for (const auto& [at, t] : keyed)
            if (at == c)
                return &t;
        return nullptr;
    };
    // The rate: on until 0.75 s in the Stand that follows; off in one that
    // does not.
    const cross::Sc2Keyed& rates = spec.keys[spec.record.emissionRate.animId - 1];
    REQUIRE(clip(rates, 1) != nullptr);
    const auto followed = values(*clip(rates, 1));
    REQUIRE(followed.size() >= 2);
    CHECK(followed[0] == std::pair{0.0f, 900.0f});
    CHECK(std::abs(followed[1].first - 0.75f) < 1e-4f);
    CHECK(followed[1].second == 0.0f);
    REQUIRE(clip(rates, 2) != nullptr);
    CHECK(values(*clip(rates, 2)).front().second == 0.0f);
    // The squirt at 0.5 s: at 0.25 s in it; the one at 0 stays in the Birth.
    const cross::Sc2Keyed& squirts = spec.keys[spec.record.squirtAmount.animId - 1];
    REQUIRE(clip(squirts, 1) != nullptr);
    const wem::SubTrack& later = *clip(squirts, 1);
    REQUIRE_FALSE(later.times.empty());
    CHECK(std::abs(later.times[0] - 0.25f) < 1e-4f);
    u32 n = 0;
    std::memcpy(&n, later.values.data(), 4);
    CHECK(n == 6);
    CHECK(clip(squirts, 2) == nullptr);
}

// A clip that starts the effect and ends before an endless rate begins (the
// rate comes a frame after its first birth, three frames in: B4): held on
// its last key it keeps the effect running, as the source's runs on whatever
// its host plays. Rejuvenation's Birth is two frames long, and held there the
// export births one puff and stopped. A rate with an end stays where it is.
TEST_CASE("corn_sc2: an endless rate that starts past a short clip's end starts on its last key",
          "[cornsc2]") {
    corn_fit::Births births;
    births.rate = 5.0f;
    births.delay = 0.1;
    births.lead = 2.0 / 30.0;
    births.squirts = {{2.0 / 30.0, 1}};
    births.first = true;
    corn_fit::ClipPlay birth, stand, longer;
    birth.seconds = 0.067f;
    stand.seconds = longer.seconds = 1.0f;
    stand.starts = false;
    const auto values = [](const wem::SubTrack& t) {
        std::vector<std::pair<f32, f32>> out;
        for (std::size_t k = 0; k < t.times.size(); ++k) {
            f32 v = 0.0f;
            std::memcpy(&v, t.values.data() + 4 * k, 4);
            out.emplace_back(t.times[k], v);
        }
        return out;
    };
    const auto clip = [](const cross::Sc2Keyed& keyed, u32 c) -> const wem::SubTrack* {
        for (const auto& [at, t] : keyed)
            if (at == c)
                return &t;
        return nullptr;
    };
    cross::Sc2ParticleSpec spec;
    corn_fit::KeyBirths(spec, births, {birth, stand, longer});
    REQUIRE(spec.record.emissionRate.animId != 0);
    const cross::Sc2Keyed& rates = spec.keys[spec.record.emissionRate.animId - 1];
    // The short Birth: off, and on from its last key.
    REQUIRE(clip(rates, 0) != nullptr);
    const auto inBirth = values(*clip(rates, 0));
    REQUIRE(inBirth.size() == 2);
    CHECK(inBirth[0] == std::pair{0.0f, 0.0f});
    CHECK(inBirth[1] == std::pair{0.067f, 5.0f});
    // The Stand it runs on through: on throughout.
    REQUIRE(clip(rates, 1) != nullptr);
    CHECK(values(*clip(rates, 1)).front() == std::pair{0.0f, 5.0f});
    // A clip the delay fits in: from the delay, as before.
    REQUIRE(clip(rates, 2) != nullptr);
    const auto inLonger = values(*clip(rates, 2));
    REQUIRE(inLonger.size() >= 2);
    CHECK(inLonger[0] == std::pair{0.0f, 0.0f});
    CHECK(std::abs(inLonger[1].first - 0.1f) < 1e-4f);
    CHECK(inLonger[1].second == 5.0f);
    // Its first birth is squirted in the Birth all the same.
    REQUIRE(spec.record.squirtAmount.animId != 0);
    CHECK(clip(spec.keys[spec.record.squirtAmount.animId - 1], 0) != nullptr);

    // A window that opens past the clip's end is not brought into it.
    births.lasts = 1.0;
    cross::Sc2ParticleSpec windowed;
    corn_fit::KeyBirths(windowed, births, {birth, stand, longer});
    REQUIRE(windowed.record.emissionRate.animId != 0);
    const cross::Sc2Keyed& window = windowed.keys[windowed.record.emissionRate.animId - 1];
    REQUIRE(clip(window, 0) != nullptr);
    for (const auto& [at, rate] : values(*clip(window, 0)))
        CHECK(rate == 0.0f);
}

// A spawn event object's effect, written into its host: it starts where the
// event fires in the Death, not with the clip, and plays on into the Decay
// from where the Death left it.
TEST_CASE("corn_sc2: a spawn's effect starts where it fires and plays on into the Decay",
          "[cornsc2]") {
    corn_fit::Births births;
    births.rate = 100.0f;
    births.squirts = {{0.0, 5}, {0.3, 2}};
    corn_fit::ClipPlay death, decay, stand;
    death.seconds = 1.0f;
    death.fires = {{0.5f, 1.0f, 0.0f}};
    decay.seconds = 2.0f;
    decay.fires = {{0.0f, 1.5f, 0.5f}};
    stand.seconds = 1.0f;
    stand.on = false;
    cross::Sc2ParticleSpec spec;
    corn_fit::KeyBirths(spec, births, {death, decay, stand});
    REQUIRE(spec.keys.size() == 2);
    const auto values = [](const wem::SubTrack& t) {
        std::vector<std::pair<f32, f32>> out;
        for (std::size_t k = 0; k < t.times.size(); ++k) {
            f32 v = 0.0f;
            std::memcpy(&v, t.values.data() + 4 * k, 4);
            out.emplace_back(t.times[k], v);
        }
        return out;
    };
    const auto clip = [](const cross::Sc2Keyed& keyed, u32 c) -> const wem::SubTrack* {
        for (const auto& [at, t] : keyed)
            if (at == c)
                return &t;
        return nullptr;
    };
    // The squirts from the fire, 0.5 s into the Death; the Decay goes on past
    // them.
    const cross::Sc2Keyed& squirts = spec.keys[spec.record.squirtAmount.animId - 1];
    REQUIRE(clip(squirts, 0) != nullptr);
    const wem::SubTrack& fired = *clip(squirts, 0);
    REQUIRE(fired.times.size() >= 2);
    CHECK(std::abs(fired.times[0] - 0.5f) < 1e-4f);
    CHECK(std::abs(fired.times[1] - 0.8f) < 1e-4f);
    u32 n = 0;
    std::memcpy(&n, fired.values.data(), 4);
    CHECK(n == 5);
    CHECK(clip(squirts, 1) == nullptr);
    CHECK(clip(squirts, 2) == nullptr);
    // The rate: off until the fire, on to the Death's end; on from the
    // Decay's start to its fire's end; off in the Stand.
    const cross::Sc2Keyed& rates = spec.keys[spec.record.emissionRate.animId - 1];
    REQUIRE(clip(rates, 0) != nullptr);
    const auto inDeath = values(*clip(rates, 0));
    REQUIRE(inDeath.size() >= 2);
    CHECK(inDeath[0] == std::pair{0.0f, 0.0f});
    CHECK(inDeath[1] == std::pair{0.5f, 100.0f});
    REQUIRE(clip(rates, 1) != nullptr);
    const auto inDecay = values(*clip(rates, 1));
    REQUIRE(inDecay.size() >= 2);
    CHECK(inDecay[0] == std::pair{0.0f, 100.0f});
    CHECK(inDecay[1] == std::pair{1.5f, 0.0f});
    REQUIRE(clip(rates, 2) != nullptr);
    CHECK(values(*clip(rates, 2)).front().second == 0.0f);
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
    SECTION("an upgrade's ordinal is written Stage<ordinal>, and the guide reads the WC3 name") {
        // StarCraft II holds a model at rest in a sequence named by a bare
        // ordinal; Blizzard's War3 conversions write StageFirst, StageSecond.
        wem::Document d = host({{"Stand", 0, 2000}, {"Stand Upgrade First", 3000, 5000},
                                {"Stand Upgrade Second", 6000, 8000}},
                               "Always=Off, Stand Upgrade First=On");
        wem::Diagnostics diagnostics;
        CHECK(RenameSequencesForSc2(d, diagnostics) == 2);
        CHECK(d.clips[1].name == "Stand Upgrade StageFirst");
        CHECK(d.clips[2].name == "Stand Upgrade StageSecond");
        const auto out = crossed(d, burst, diagnostics);
        REQUIRE(out.size() == 1);
        CHECK(squirtsIn(out[0].particles.at(0)) == std::vector<u32>{1});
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
        // Death squirts what the spawner the stop kills kicks on its last
        // frame (D§7.3).
        for (const u32 clip : squirtsIn(p))
            CHECK(clip == clipNamed(d, "Death"));
        CHECK(std::abs(rateAt(p, clipNamed(d, "Stand"), 0.0f) - 50.0f) <= 2.5f);
    }
    SECTION("a steady rate starts in a Birth that plays once: its first birth there") {
        wem::Document d = host({{"Birth", 0, 1000, true}, {"Stand", 2000, 4000}}, "");
        wem::Diagnostics diagnostics;
        const auto out = crossed(d, steady, diagnostics);
        REQUIRE(out.size() == 1);
        const cross::Sc2ParticleSpec& p = out[0].particles.at(0);
        // And the last frame's squirt in the Death added for the model's
        // removal, which stops it (Q19).
        CHECK(squirtsIn(p) == std::vector<u32>{clipNamed(d, "Birth"), clipNamed(d, "Death")});
        CHECK(std::abs(rateAt(p, clipNamed(d, "Stand"), 0.0f) - 50.0f) <= 2.5f);
    }
    SECTION("Q19: a host with no Death gains one, the model's removal, for what is born then") {
        // A geoset to hide as the game removes the model.
        mdx::Model model = SkeletonHost();
        model.sequences[0].intervalEnd = 2000;
        mdx::Sequence walk = model.sequences[0];
        walk.name = "Walk";
        walk.intervalStart = 3000;
        walk.intervalEnd = 4000;
        model.sequences.push_back(walk);
        mdx::Texture texture;
        texture.fileName = "textures/body.blp";
        model.textures.push_back(texture);
        mdx::Material material;
        mdx::Layer layer;
        layer.textureId = 0;
        layer.textureAnimationId = 0xFFFFFFFF;
        material.layers.push_back(layer);
        model.materials.push_back(material);
        mdx::Geoset geoset;
        geoset.vertexPositions = {Vector3f{0, 0, 0}, Vector3f{1, 0, 0}, Vector3f{1, 1, 0}};
        geoset.vertexNormals = {Vector3f{0, 0, 1}, Vector3f{0, 0, 1}, Vector3f{0, 0, 1}};
        geoset.textureCoordinateSets.push_back({Vector2f{0, 0}, Vector2f{1, 0}, Vector2f{1, 1}});
        geoset.faces = {0, 1, 2};
        geoset.vertexGroups = {0, 0, 0};
        geoset.matrixGroups = {1};
        geoset.matrixIndices = {0};
        model.geosets.push_back(geoset);
        model.cornEmitters[0].animVisibilityGuide = "Always=On";
        wem::MdxConverter converter;
        auto imported = converter.fromMdx(model);
        REQUIRE(imported.ok());
        wem::Document d = std::move(*imported.value);
        wem::Diagnostics diagnostics;
        const auto out = crossed(d, steady, diagnostics);
        REQUIRE(d.clips.size() == 3);
        const u32 death = clipNamed(d, "Death");
        REQUIRE(death == 2u);
        // Once, as long as the last frame's squirt lives; Stand and Walk kept.
        CHECK_FALSE(d.clips[death].looping);
        CHECK(d.clips[death].duration >= kLife);
        CHECK(d.clips[death].duration <= kLife + 0.1f);
        CHECK(d.clips[clipNamed(d, "Stand")].duration == 2.0f);
        REQUIRE(out.size() == 1);
        const cross::Sc2ParticleSpec& p = out[0].particles.at(0);
        CHECK(squirtsIn(p) == std::vector<u32>{death});
        CHECK(rateAt(p, death, 0.5f) == 0.0f);
        CHECK(std::abs(rateAt(p, clipNamed(d, "Walk"), 0.5f) - 50.0f) <= 2.5f);
        // The geoset is hidden there alone: a visibility of rest 1, 0 in it.
        u32 hidden = 0;
        for (u32 c = 0; c < d.clips.size(); ++c)
            for (const wem::SubTrackContainer& container : d.clips[c].containers)
                for (const wem::SubTrack& t : container.subTracks) {
                    const wem::AnimChannel* channel = d.models[0].animChannels.find(t.channel);
                    REQUIRE(channel != nullptr);
                    if (channel->target.kind != wem::TrackTarget::Kind::Section)
                        continue;
                    CHECK(c == death);
                    f32 v = 1.0f;
                    std::memcpy(&v, t.values.data(), sizeof v);
                    CHECK(v == 0.0f);
                    ++hidden;
                }
        CHECK(hidden == 1u);
        bool said = false;
        for (const wem::Diagnostic& line : diagnostics.all())
            said = said || line.message.find("a Death of") != std::string::npos;
        CHECK(said);

        // Written: the Death plays once, the geoset gated on a bone keyed in
        // it, and the runtime changing to it births what the source does
        // once it stops, on its frame.
        model.sequences.resize(1);
        model.sequences[0].intervalEnd = 30000;
        auto staged = converter.fromMdx(model);
        REQUIRE(staged.ok());
        wem::Document document = std::move(*staged.value);
        wem::Diagnostics prepared;
        cross::PrepareWc3Effects(document, prepared, true);
        io::M3ExportOptions options;
        options.profile = wem::ProfileId::Sc2;
        options.effectNodeBones = true;
        options.warcraftEmitters = cross::Wc3EmitterOptions{};
        options.crossCorn = [&](wem::Document& s, wem::Diagnostics& out) {
            return crossed(s, steady, out);
        };
        io::M3ExportResult result = io::ConvertWemToM3(document, options);
        INFO(result.error);
        REQUIRE(result.ok());
        const m3::Model& written = *result.model;
        REQUIRE(written.sequences.size() == 2);
        CHECK(written.sequences[1].name == "Death");
        CHECK((written.sequences[1].flags & m3::SequenceFlag::NotLooping) !=
              m3::SequenceFlag::None);
        REQUIRE_FALSE(written.divisions.empty());
        u32 gated = 0;
        for (const m3::Batch& batch : written.divisions[0].batches)
            if (batch.boneCount != 0xFFFFu) {
                REQUIRE(batch.boneCount < written.bones.size());
                CHECK(written.bones[batch.boneCount].visibility.animId != 0u);
                ++gated;
            }
        CHECK(gated == 1u);
        constexpr f32 kStopAt = 3.0f;
        const u32 stopFrame = static_cast<u32>(std::lround(kStopAt * 30.0f));
        const std::optional<er::Recording> source = RecordSource(steady, 1, true, kStopAt);
        const std::optional<er::Recording> exported =
            RecordExport(m3::Writer().write(written), 1, kStopAt);
        REQUIRE(source);
        REQUIRE(exported);
        u64 sourceAfter = 0, exportAfter = 0, late = 0;
        for (std::size_t l = 0; l < source->layers.size(); ++l) {
            const std::vector<u32> born = source->BirthsPerFrame(l);
            for (std::size_t f = stopFrame; f < born.size(); ++f)
                sourceAfter += born[f];
        }
        for (std::size_t l = 0; l < exported->layers.size(); ++l) {
            const std::vector<u32> born = exported->BirthsPerFrame(l);
            for (std::size_t f = stopFrame; f < born.size(); ++f) {
                exportAfter += born[f];
                late += f > stopFrame ? born[f] : 0;
            }
        }
        CHECK(sourceAfter > 0u);
        CHECK(exportAfter == sourceAfter);
        CHECK(late == 0u);
    }
    SECTION("a host's own Death is kept: one that leaves the effect on carries no stop") {
        wem::Document d = host(units, "Always=On");
        wem::Diagnostics diagnostics;
        const auto out = crossed(d, steady, diagnostics);
        CHECK(d.clips.size() == 3);
        REQUIRE(out.size() == 1);
        CHECK(squirtsIn(out[0].particles.at(0)).empty());
        bool said = false;
        for (const wem::Diagnostic& line : diagnostics.all())
            said = said || line.message.find("once its Death has played") != std::string::npos;
        CHECK(said);
    }
    SECTION("a host's own Death shorter than what is born then keeps its length, and says so") {
        wem::Document d =
            host({{"Stand", 0, 2000}, {"Death", 3000, 3100, true}}, "Always=On, Death=Off");
        wem::Diagnostics diagnostics;
        const auto out = crossed(d, steady, diagnostics);
        REQUIRE(d.clips.size() == 2);
        CHECK(std::abs(d.clips[clipNamed(d, "Death")].duration - 0.1f) < 1e-6f);
        REQUIRE(out.size() == 1);
        CHECK(squirtsIn(out[0].particles.at(0)) == std::vector<u32>{clipNamed(d, "Death")});
        bool said = false;
        for (const wem::Diagnostic& line : diagnostics.all())
            said = said || line.message.find("cut short there") != std::string::npos;
        CHECK(said);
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
    const char* env = std::getenv("WDX_TEST_CORN_FRAMES_MODEL");
    if (env == nullptr)
        SKIP("WDX_TEST_CORN_FRAMES_MODEL names the model");
    // `war3.w3mod:_de.w3mod:` before the path for Definitive art.
    std::string path = env;
    const bool de = path.find("_de.w3mod:") != std::string::npos;
    if (const std::size_t colon = path.rfind(':'); colon != std::string::npos && colon > 1)
        path = path.substr(colon + 1);
    io::FileContentProvider provider;
    provider.SetGame(ProductId::Wc3);
    provider.SetInstallPath(provider.GamePath(ProductId::Wc3));
    if (!provider.HasCasc())
        SKIP("no Warcraft III storage");
    provider.SetArtTier(de ? Wc3ArtTier::Definitive : Wc3ArtTier::Reforged);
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
        // WDX_TEST_CORN_FRAMES_CLIP=<index>: the clip read, 0 unset.
        const char* clipEnv = std::getenv("WDX_TEST_CORN_FRAMES_CLIP");
        const u32 clip = clipEnv != nullptr ? static_cast<u32>(std::atoi(clipEnv)) : 0u;
        REQUIRE(clip < staged.clips.size());
        const wem::ClipPose pose(staged, 0, clip);
        std::printf("[corn-frames] clip %u: %s\n", clip, staged.clips[clip].name.c_str());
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

// A probe of a model's CORN nodes for triage, in any tier (fix plan F0.1):
// WDX_TEST_CORN_NODES_MODEL=<path>, `war3.w3mod:_de.w3mod:` for Definitive art,
// a bare path for Reforged. Each node's effect, rest rotation and guide, each
// drawn layer's renderers and readings, then the crossing's ledger as the
// export says it.
TEST_CASE("corn_sc2: a model's CORN nodes as read and crossed", "[.corn-frames]") {
    const char* env = std::getenv("WDX_TEST_CORN_NODES_MODEL");
    if (env == nullptr)
        SKIP("WDX_TEST_CORN_NODES_MODEL names the model");
    std::string path = env;
    Wc3ArtTier tier = Wc3ArtTier::Reforged;
    if (path.find("_de.w3mod:") != std::string::npos)
        tier = Wc3ArtTier::Definitive;
    else if (path.find(".w3mod:") != std::string::npos && path.find("_hd.w3mod:") == std::string::npos)
        tier = Wc3ArtTier::Classic;
    if (const std::size_t colon = path.rfind(':'); colon != std::string::npos && colon > 1)
        path = path.substr(colon + 1);
    io::FileContentProvider provider;
    provider.SetGame(ProductId::Wc3);
    provider.SetInstallPath(provider.GamePath(ProductId::Wc3));
    if (!provider.HasCasc())
        SKIP("no Warcraft III storage");
    provider.SetArtTier(tier);
    const std::optional<std::vector<u8>> bytes = provider.ReadFile(path);
    REQUIRE(bytes);
    mdx::Parser parser(mdx::Parser::UpgradeMode::PreserveOriginal);
    const mdx::Model host = parser.parse(std::span<const u8>(*bytes));
    const corn_fit::ReadFn read = [&](const std::string& p) { return provider.ReadFile(p); };
    const auto lanes = [](const corn_dag::Lanes& l, u8 width) {
        std::string s = "(";
        char buf[32];
        for (u8 k = 0; k < width && k < 4; ++k) {
            std::snprintf(buf, sizeof buf, "%s%.4g", k ? " " : "", l[k]);
            s += buf;
        }
        return s + ")";
    };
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
    options.crossCorn = [&](wem::Document& staged, wem::Diagnostics& out) {
        const wem::Animator animator(staged, 0);
        wem::Mix still;
        still.globals = false;
        wem::Pose rest;
        animator.evaluate(still, rest);
        const auto& nodes = staged.models[0].nodes.nodes;
        std::set<std::string> shown;
        for (u32 n = 0; n < nodes.size(); ++n) {
            const auto* corn = std::get_if<wem::Wc3CornEmitterPayload>(&nodes[n].payload);
            if (nodes[n].kind != wem::NodeKind::Wc3CornEmitter || corn == nullptr)
                continue;
            const Quaternion r = wem::FromMatrix(rest.frame[n]).rotation;
            std::printf("[corn-nodes] node %s: %s, rest q (%.3f %.3f %.3f %.3f), parent %d, "
                        "colour (%.2f %.2f %.2f %.2f), rate %.2f, guide '%s'\n",
                        nodes[n].name.c_str(), corn->effect.path.c_str(), r.x, r.y, r.z, r.w,
                        static_cast<int>(nodes[n].parent), corn->color.x, corn->color.y,
                        corn->color.z, corn->alpha, corn->emissionRate,
                        corn->animVisibilityGuide.c_str());
            if (!shown.insert(corn->effect.path).second)
                continue;
            std::optional<std::vector<u8>> pkb = read(corn->effect.path);
            if (!pkb || pkb->empty())
                if (const std::size_t dot = corn->effect.path.find_last_of('.'); dot != std::string::npos)
                    pkb = read(corn->effect.path.substr(0, dot) + ".pkb");
            if (!pkb || pkb->empty()) {
                std::printf("[corn-nodes]   effect does not read\n");
                continue;
            }
            const corn_read::ReadResult effect = corn_read::ReadEffect(*pkb);
            if (!effect.model)
                continue;
            for (const corn_read::Layer& l : effect.model->layers) {
                if (!l.Drawn())
                    continue;
                std::printf("[corn-nodes]   layer %s (depth %d)\n", l.name.c_str(), l.depth);
                for (const corn_read::Renderer& rr : l.renderers) {
                    std::printf("[corn-nodes]     renderer class %u on %d blend %u distortion %d "
                                "billboard %u atlas %d (%ux%u) size2d %d soft %d (%.3g) lit %d "
                                "diffuse '%s' axis0 '%s' axis1 '%s'\n",
                                static_cast<u32>(rr.cls), rr.enabled ? 1 : 0,
                                static_cast<u32>(rr.blend), rr.distortion ? 1 : 0, rr.billboardMode,
                                rr.atlas ? 1 : 0, rr.atlasX, rr.atlasY, rr.size2d ? 1 : 0,
                                rr.softParticles ? 1 : 0, rr.softDistance, rr.lit ? 1 : 0,
                                rr.diffuse.c_str(), corn_dag::AxisField(rr, 0).c_str(),
                                corn_dag::AxisField(rr, 1).c_str());
                    for (const corn_read::RendererProperty& prop : rr.properties)
                        std::printf("[corn-nodes]       %s = %u %u %u %u '%s'\n", prop.name.c_str(),
                                    prop.bits[0], prop.bits[1], prop.bits[2], prop.bits[3],
                                    prop.text.c_str());
                    for (const corn_read::RendererInput& in : rr.inputs)
                        std::printf("[corn-nodes]       input %u <- %s\n", in.semantic, in.field.c_str());
                }
                const corn_dag::LayerReading reading = corn_dag::Classify(*effect.model, l);
                const corn_dag::MotionReading& m = reading.motion;
                std::printf("[corn-nodes]     life %s %.3g..%.3g; motion position %s velocity %s "
                            "drag %g gravity (%g %g %g) why '%s'\n",
                            reading.lifetime.infinite ? "infinite" : "", reading.lifetime.lo,
                            reading.lifetime.hi, m.position.c_str(), m.velocity.c_str(), m.drag,
                            m.gravity[0], m.gravity[1], m.gravity[2], m.why.c_str());
                for (const corn_dag::StreamReading& s : reading.streams) {
                    std::printf("[corn-nodes]     stream %s: %s lo %s hi %s", s.field.c_str(),
                                corn_dag::FormName(s.form), lanes(s.lo, s.width).c_str(),
                                lanes(s.hi, s.width).c_str());
                    if (!s.table.empty())
                        std::printf(" life %s..%s", lanes(s.table.front(), s.width).c_str(),
                                    lanes(s.table.back(), s.width).c_str());
                    if (s.held)
                        std::printf(" held %s", lanes(*s.held, s.width).c_str());
                    if (s.atRest)
                        std::printf(" at rest");
                    if (s.alongScale != 0.0 || s.alongLength != 0.0 || !s.alongBy.empty())
                        std::printf(" along v: scale %g length %g by '%s'%s ahead %g", s.alongScale,
                                    s.alongLength, s.alongBy.c_str(), s.alongBySpeed ? "·|v|" : "",
                                    s.ahead);
                    if (!s.why.empty())
                        std::printf(" why '%s'", s.why.c_str());
                    std::printf("\n");
                }
            }
        }
        std::vector<corn_fit::CornNodeFate> fates;
        auto crossings = corn_fit::CrossCorn(staged, read, out, {}, &fates,
                                             corn_fit::TrailSpeedOf(read, host.modelName));
        for (const corn_fit::CornNodeFate& f : fates)
            std::printf("[corn-nodes] fate %s: %u of %u drawn layers cross, %u records%s%s\n",
                        f.node.c_str(), f.crossed, f.drawn, f.records, f.stop.empty() ? "" : "; ",
                        f.stop.c_str());
        for (const wem::Diagnostic& d : out.all())
            std::printf("[corn-nodes] said: %s\n", d.message.c_str());
        return crossings;
    };
    io::M3ExportResult result = io::ConvertWemToM3(document, options);
    INFO(result.error);
    REQUIRE(result.ok());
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
        // How it draws (fix plan F0.2).
        const std::string parent =
            bone.parentIndex < read.bones.size() ? read.bones[bone.parentIndex].name : "-";
        std::printf("  parent %s; instance %u angle (%.2f %.2f %.2f) tail %.3f; sort %d world %d "
                    "trail link %d; flags 0x%x; life %.3g+%.3g; speed %.3g+%.3g; size (%.3g %.3g "
                    "%.3g); shape %u (%.3g %.3g %.3g); forces local 0x%x world 0x%x; noise %.3g\n",
                    parent.c_str(), static_cast<u32>(p.instanceType), p.instanceAngle.x,
                    p.instanceAngle.y, p.instanceAngle.z, p.tailLength,
                    (p.flags & m3::ParticleFlag::Sort) != m3::ParticleFlag::None ? 1 : 0,
                    (p.additionalFlags & m3::ParticleAdditionalFlag::WorldSpace) !=
                            m3::ParticleAdditionalFlag::None
                        ? 1
                        : 0,
                    p.trailLinkIndex, static_cast<u32>(p.flags), p.lifetime.initValue,
                    p.lifetimeRandom.initValue, p.initialSpeed.initValue,
                    p.initialSpeedRandom.initValue, p.sizeAnimation.initValue.x,
                    p.sizeAnimation.initValue.y, p.sizeAnimation.initValue.z,
                    static_cast<u32>(p.emitterShape), p.shapeOuter.initValue.x,
                    p.shapeOuter.initValue.y, p.shapeOuter.initValue.z, p.localForces,
                    p.worldForces, p.noiseAmplitude);
        std::printf("  colour start (%u %u %u %u) mid (%u %u %u %u) end (%u %u %u %u); flipbook "
                    "%ux%u cells %u..%u -> %u..%u\n",
                    p.colorStart.initValue.r, p.colorStart.initValue.g, p.colorStart.initValue.b,
                    p.colorStart.initValue.a, p.colorMid.initValue.r, p.colorMid.initValue.g,
                    p.colorMid.initValue.b, p.colorMid.initValue.a, p.colorEnd.initValue.r,
                    p.colorEnd.initValue.g, p.colorEnd.initValue.b, p.colorEnd.initValue.a,
                    p.flipbookColumns, p.flipbookRows, p.flipbookStartInitIndex,
                    p.flipbookStartStopIndex, p.flipbookEndInitIndex, p.flipbookEndStopIndex);
        if (p.materialIndex >= read.materialMaps.size())
            continue;
        const m3::MaterialMap& map = read.materialMaps[p.materialIndex];
        if (map.materialType != m3::MaterialType::Standard ||
            map.materialIndex >= read.standardMaterials.size()) {
            std::printf("  material %u: type %u\n", p.materialIndex,
                        static_cast<u32>(map.materialType));
            continue;
        }
        const m3::StandardMaterial& mat = read.standardMaterials[map.materialIndex];
        std::printf("  material %u '%s': blend %u flags 0x%x priority %d soft %.3g\n",
                    p.materialIndex, mat.name.c_str(), static_cast<u32>(mat.blendMode),
                    static_cast<u32>(mat.flags), mat.priority, mat.depthBlendFalloff);
        const std::pair<const char*, const std::optional<m3::TextureLayer>*> layers[] = {
            {"diffuse", &mat.diffuseLayer},     {"emissive1", &mat.emissiveLayer1},
            {"emissive2", &mat.emissiveLayer2}, {"alpha1", &mat.alphaLayer1},
            {"alpha2", &mat.alphaLayer2},       {"normal", &mat.normalLayer}};
        for (const auto& [slot, layer] : layers)
            if (*layer && !(*layer)->texturePath.empty())
                std::printf("    %s '%s': flags 0x%x mapping %u flipbook %ux%u tiling (%.3g %.3g) "
                            "offset (%.3g %.3g) angle %.3g, colour (%u %u %u %u)\n",
                            slot, (*layer)->texturePath.c_str(), static_cast<u32>((*layer)->flags),
                            static_cast<u32>((*layer)->uvMapping), (*layer)->flipbookColumns,
                            (*layer)->flipbookRows, (*layer)->uvTiling.initValue.x,
                            (*layer)->uvTiling.initValue.y, (*layer)->uvOffset.initValue.x,
                            (*layer)->uvOffset.initValue.y, (*layer)->uvAngle.initValue.z,
                            (*layer)->color.initValue.r, (*layer)->color.initValue.g,
                            (*layer)->color.initValue.b, (*layer)->color.initValue.a);
    }
    // Baked quads (P1.11): each facing bone and the sequences that hide it.
    for (const m3::Bone& b : read.bones) {
        std::string name = b.name; // a shipped string keeps its terminator
        while (!name.empty() && name.back() == '\0')
            name.pop_back();
        if (name.size() < 5 || name.compare(name.size() - 5, 5, "_face") != 0)
            continue;
        std::string hidden;
        for (std::size_t s = 0; s < read.sequences.size() && s < read.animationGroups.size(); ++s)
            for (const u32 stc : read.animationGroups[s].subtrackIndices)
                for (const u32 id : read.subTrackCollections.at(stc).animIds)
                    if (b.visibility.animId != 0 && id == b.visibility.animId)
                        hidden += " '" + std::string(read.sequences[s].name.c_str()) + "'";
        std::printf("[corn-frames] baked %s, hidden in%s\n", name.c_str(),
                    hidden.empty() ? " none" : hidden.c_str());
    }
}

// A probe of when an exported model's PAR_ are born (P1.18):
// WDX_TEST_CORN_ORBIT_M3=<.m3>. Each baked orbit's arm and each baked place,
// read back as WEM: its place in each global loop at a quarter of it apart
// (fix plan F8).
TEST_CASE("corn_sc2: an exported model's orbits", "[.corn-frames]") {
    const char* path = std::getenv("WDX_TEST_CORN_ORBIT_M3");
    if (path == nullptr)
        SKIP("WDX_TEST_CORN_ORBIT_M3 names the file");
    const std::vector<u8> bytes = ReadAll(path);
    REQUIRE(!bytes.empty());
    const m3::Model read = m3::Parser().parse(std::span<const u8>(bytes));
    wem::M3Converter converter;
    auto imported = converter.fromM3(read);
    REQUIRE(imported.ok());
    const wem::Document& doc = *imported.value;
    const auto& nodes = doc.models[0].nodes.nodes;
    for (u32 n = 0; n < nodes.size(); ++n) {
        std::string name = nodes[n].name;
        name.erase(std::find(name.begin(), name.end(), '\0'), name.end());
        const std::size_t bake = name.rfind("_bake");
        const bool place = bake != std::string::npos && bake + 5 < name.size() &&
                           name.find_first_not_of("0123456789", bake + 5) == std::string::npos;
        if (!place && (name.size() < 10 || name.compare(name.size() - 10, 10, "_orbit_arm") != 0))
            continue;
        for (u32 c = 0; c < doc.clips.size(); ++c) {
            const wem::Clip& clip = doc.clips[c];
            if (!wem::IsGlobalLoop(clip))
                continue;
            const wem::ClipPose pose(doc, 0, c);
            if (pose.empty())
                continue;
            std::string line;
            for (int q = 0; q < 4; ++q) {
                const Vector3f p = wem::FromMatrix(pose.frame(n, clip.duration * q / 4.0f)).translation;
                char at[64];
                std::snprintf(at, sizeof at, " (%.2f %.2f %.2f)", p.x, p.y, p.z);
                line += at;
            }
            std::printf("[corn-orbit] %s in %s (%.2f s):%s\n", name.c_str(), clip.name.c_str(),
                        clip.duration, line.c_str());
        }
    }
}

// Each head of one effect that draws nothing, as slots (D§12.3):
// WDX_TEST_CORN_SLOTS=<tier>:<effect path> (hd, de or sd). How many, for how
// many alive, their loops; or why it takes none.
TEST_CASE("corn_fit: one effect's heads as slots", "[.corn-slots]") {
    const char* env = std::getenv("WDX_TEST_CORN_SLOTS");
    if (env == nullptr)
        SKIP("WDX_TEST_CORN_SLOTS names the effect");
    std::string path = env;
    Wc3ArtTier tier = Wc3ArtTier::Definitive;
    if (path.rfind("hd:", 0) == 0)
        tier = Wc3ArtTier::Reforged;
    else if (path.rfind("sd:", 0) == 0)
        tier = Wc3ArtTier::Classic;
    if (const std::size_t colon = path.find(':'); colon == 2)
        path = path.substr(colon + 1);
    std::string skip;
    const std::vector<u8> pkb = FromStorage(path, skip, tier);
    if (!skip.empty())
        SKIP(skip);
    const corn_read::ReadResult read = corn_read::ReadEffect(pkb);
    REQUIRE(read.model);
    for (const corn_read::Layer& layer : read.model->layers) {
        if (layer.Drawn())
            continue;
        std::string why;
        const std::optional<corn_fit::BakePlan> plan =
            corn_fit::PlanSlots(*read.model, layer, 9.0, &why);
        if (!plan) {
            std::printf("[corn-slots] %s: none, %s\n", layer.name.c_str(), why.c_str());
            continue;
        }
        std::string loops;
        for (const corn_dag::BakeReading::Particle& slot : plan->reading.particles)
            loops += " " + std::to_string(slot.loops.empty() ? 0u : slot.loops[0]);
        std::printf("[corn-slots] %s: %u slot(s) for %.2f alive, place %s, loops (frames)%s\n",
                    layer.name.c_str(), plan->kept, plan->alive,
                    plan->places.empty() ? "-" : plan->places.front().c_str(), loops.c_str());
    }
    // The whole fit as the sweep fits it: what of the heads it says.
    corn_fit::FitOptions options;
    corn_fit::ClipPlay death;
    death.seconds = 30.0f;
    death.on = death.starts = false;
    death.stops = true;
    options.clips = {{30.0f}, death};
    options.trail.nominal = options.trail.slowest = options.trail.fastest = 100.0 * kFly;
    const corn_fit::EffectFit fit = corn_fit::FitEffect(*read.model, options);
    for (const corn_fit::LedgerLine& l : fit.ledger)
        if (l.what.find("slot") != std::string::npos ||
            l.what.find("its heads") != std::string::npos ||
            l.what.find("rides") != std::string::npos)
            std::printf("[corn-slots]   %s: %s\n", l.layer.c_str(), l.what.c_str());
}

// WDX_TEST_CORN_BIRTHS_M3=<.m3>. Each sequence, whether it loops, and each
// record's squirt and rate keys in it.
TEST_CASE("corn_sc2: an exported model's births per sequence", "[.corn-frames]") {
    const char* path = std::getenv("WDX_TEST_CORN_BIRTHS_M3");
    if (path == nullptr)
        SKIP("WDX_TEST_CORN_BIRTHS_M3 names the file");
    const std::vector<u8> bytes = ReadAll(path);
    REQUIRE(!bytes.empty());
    const m3::Model read = m3::Parser().parse(std::span<const u8>(bytes));
    // WDX_TEST_CORN_BIRTHS_PLAY=<sequence>: that sequence recorded, flown as
    // the sweep flies a host: each RIB_'s strip every ten frames.
    if (const char* play = std::getenv("WDX_TEST_CORN_BIRTHS_PLAY")) {
        er::Sc2RecordOptions o;
        o.frames = 60;
        o.sequence = std::atoi(play);
        o.path.velocity = {kFly, 0.0f, 0.0f};
        std::string error;
        const std::optional<er::Recording> rec = er::RecordSc2(bytes, o, error);
        INFO(error);
        REQUIRE(rec);
        for (std::size_t l = 0; l < rec->layers.size(); ++l) {
            if (rec->layers[l].name.rfind("RIB_", 0) != 0)
                continue;
            for (std::size_t f = 9; f < rec->frames.size(); f += 10) {
                const auto& ps = rec->frames[f].layers[l].particles;
                std::printf("[corn-births] %s f%zu: %zu nodes", rec->layers[l].name.c_str(), f,
                            ps.size());
                if (!ps.empty()) {
                    const auto& a = ps.front();
                    const auto& b = ps.back();
                    std::printf(", (%.2f %.2f %.2f) w %.3f v %.2f age %.2f c %.2f %.2f %.2f %.2f .. "
                                "(%.2f %.2f %.2f) w %.3f v %.2f age %.2f c %.2f %.2f %.2f %.2f",
                                a[er::Stream::Position][0], a[er::Stream::Position][1],
                                a[er::Stream::Position][2], a[er::Stream::Size][0],
                                a[er::Stream::TextureU][0], a.lifeRatio, a[er::Stream::Color][0],
                                a[er::Stream::Color][1], a[er::Stream::Color][2],
                                a[er::Stream::Color][3], b[er::Stream::Position][0],
                                b[er::Stream::Position][1], b[er::Stream::Position][2],
                                b[er::Stream::Size][0], b[er::Stream::TextureU][0], b.lifeRatio,
                                b[er::Stream::Color][0], b[er::Stream::Color][1],
                                b[er::Stream::Color][2], b[er::Stream::Color][3]);
                }
                std::printf("\n");
            }
        }
    }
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
                    else if ((word >> 16) == 11)
                        for (std::size_t k = 0; k < c.sdfg.at(word & 0xFFFF).keys.size(); ++k) {
                            const auto& b = c.sdfg.at(word & 0xFFFF);
                            std::snprintf(key, sizeof key, " %d:%u", b.timestamps[k],
                                          b.keys[k].value);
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
        for (std::size_t r = 0; r < read.ribbonEmitters.size(); ++r) {
            const m3::RibbonEmitter& e = read.ribbonEmitters[r];
            std::printf("[corn-births]   RIB_%zu %s: life %.2f, size %.3f %.3f %.3f, divisions %.1f, "
                        "flags 0x%x/0x%x, cull %u, shape %u, lod %u/%u | active %u%s\n",
                        r, read.bones.at(e.boneIndex).name.c_str(), e.lifetime.initValue,
                        e.sizeAnimation.initValue.x, e.sizeAnimation.initValue.y,
                        e.sizeAnimation.initValue.z, e.divisions, static_cast<u32>(e.flags),
                        static_cast<u32>(e.additionalFlags), static_cast<u32>(e.ribbonType),
                        e.emitterShape, e.lodReduce, e.lodCut, e.active.initValue,
                        keys(e.active.animId).c_str());
            const m3::ColorBGRA& c = e.colorStart.initValue;
            std::printf("[corn-births]     colour %u %u %u %u | %u %u %u %u\n", c.r, c.g, c.b, c.a,
                        e.colorMid.initValue.r, e.colorMid.initValue.g, e.colorMid.initValue.b,
                        e.colorMid.initValue.a);
            if (e.materialIndex < read.materialMaps.size()) {
                const m3::MaterialMap& map = read.materialMaps[e.materialIndex];
                if (map.materialType == m3::MaterialType::Standard &&
                    map.materialIndex < read.standardMaterials.size()) {
                    const m3::StandardMaterial& mat = read.standardMaterials[map.materialIndex];
                    std::printf("[corn-births]     material blend %u, flags 0x%x/0x%x, diffuse '%s' "
                                "x%.2f, turned %.2f\n",
                                static_cast<u32>(mat.blendMode), static_cast<u32>(mat.flags),
                                static_cast<u32>(mat.additionalFlags),
                                mat.diffuseLayer ? mat.diffuseLayer->texturePath.c_str() : "",
                                mat.diffuseLayer ? mat.diffuseLayer->rgbMultiply.initValue : 0.0f,
                                mat.diffuseLayer ? mat.diffuseLayer->uvAngle.initValue.z : 0.0f);
                }
            }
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

/// The census's hosts whose every node crosses every drawn layer; with
/// @p whole false, every host that draws.
std::vector<SweepHost> CoveredHosts(const std::string& path, bool whole = true) {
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
        if ((covered || !whole) && any && !h.host.empty())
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

/// A recorded layer's life flipbook (P4.6): each cell's multiply, by the
/// recorded layer that draws it.
using FlipbookCells = std::map<std::size_t, const std::vector<std::array<f32, 4>>*>;

/// @p layers of @p r as one layer: a layer's records, drawn apart. An added
/// colour summed over records (P4.4) is @p shares sets of them: @p layers
/// the first's, which bear its births, and @p later the others'; each
/// particle shows every share's light, its colour times their count. A
/// layer drawn by a life flipbook shows its colour times its cell's
/// multiply, @p cells.
er::Recording MergedLayers(const er::Recording& r, const std::vector<std::size_t>& layers,
                           const std::vector<std::size_t>& later = {}, u32 shares = 1,
                           const FlipbookCells& cells = {}) {
    er::Recording out;
    out.dt = r.dt;
    out.layers.push_back(layers.empty() ? er::LayerInfo{} : r.layers.at(layers.front()));
    for (const er::Frame& f : r.frames) {
        er::Frame g;
        g.time = f.time;
        g.emitter = f.emitter;
        g.layers.resize(1);
        for (const std::size_t l : layers)
            g.layers[0].births += f.layers.at(l).births;
        for (const std::vector<std::size_t>* set : {&layers, &later})
            for (const std::size_t l : *set)
                for (er::Particle p : f.layers.at(l).particles) {
                    p.id += static_cast<u64>(l) << 40;
                    er::Lanes& colour = p.v[static_cast<std::size_t>(er::Stream::Color)];
                    for (u32 k = 0; k < 3 && shares > 1; ++k)
                        colour[k] *= static_cast<f32>(shares);
                    if (const auto it = cells.find(l);
                        it != cells.end() && p.Has(er::Stream::TextureID) && !it->second->empty()) {
                        const std::size_t cell = std::min<std::size_t>(
                            static_cast<std::size_t>(std::max(0.0f, p[er::Stream::TextureID][0])),
                            it->second->size() - 1);
                        for (u32 k = 0; k < 4; ++k)
                            colour[k] *= (*it->second)[cell][k];
                    }
                    g.layers[0].particles.push_back(p);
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
/// Its strips' length each frame from @p from on: a strip's points share a
/// parent (PopcornFX's ParentID; a merged layer's, its layer), each to the
/// next in the order they were laid (by id).
std::vector<f64> StripLengths(const er::Recording& r, std::size_t l, std::size_t from) {
    std::vector<f64> out;
    for (std::size_t f = from; f < r.frames.size(); ++f) {
        std::vector<const er::Particle*> points;
        for (const er::Particle& p : r.frames[f].layers[l].particles)
            points.push_back(&p);
        const auto strip = [](const er::Particle* p) { return std::pair{p->parent, p->id >> 40}; };
        std::sort(points.begin(), points.end(), [&](const er::Particle* x, const er::Particle* y) {
            return strip(x) != strip(y) ? strip(x) < strip(y) : x->id < y->id;
        });
        f64 length = 0.0;
        for (std::size_t i = 1; i < points.size(); ++i) {
            if (strip(points[i - 1]) != strip(points[i]))
                continue;
            const auto& a = (*points[i - 1])[er::Stream::Position];
            const auto& b = (*points[i])[er::Stream::Position];
            length += std::sqrt(f64(a[0] - b[0]) * (a[0] - b[0]) + f64(a[1] - b[1]) * (a[1] - b[1]) +
                                f64(a[2] - b[2]) * (a[2] - b[2]));
        }
        out.push_back(length);
    }
    return out;
}

/// @p ribbon: the layer draws a strip through its points, which StarCraft II
/// lays by time where the source lays them as it likes: not their births, but
/// the strip's length.
std::map<std::string, std::pair<f64, f64>> LayerMetrics(const er::Recording& s, std::size_t a,
                                                        const er::Recording& c, bool sc2,
                                                        bool additive, bool nudged, bool capped,
                                                        bool ribbon = false, bool axialQuad = false) {
    std::map<std::string, std::pair<f64, f64>> m;
    if (ribbon) {
        // From the first second on, the mean gap over the source's longest.
        constexpr std::size_t kFrom = 30;
        const std::vector<f64> la = StripLengths(s, a, kFrom), lb = StripLengths(c, 0, kFrom);
        f64 gap = 0.0, peak = 1e-9;
        for (std::size_t f = 0; f < la.size() && f < lb.size(); ++f) {
            gap += std::abs(la[f] - lb[f]) / static_cast<f64>(std::min(la.size(), lb.size()));
            peak = std::max(peak, la[f]);
        }
        m["strip length"] = {gap / peak, 0.1};
        if (sc2 && std::getenv("WDX_TEST_CORN_SWEEP_SHOW") != nullptr) {
            for (std::size_t f = 0; f < la.size() && f < lb.size(); f += 15)
                std::printf("[corn-sweep]       strip length at %zu: source %.3f, export %.3f\n", f + kFrom,
                            la[f], lb[f]);
            // Each strip's newest point, its head, off the emitter.
            for (const auto& [name, rec, layer] : {std::tuple{"source", &s, a}, std::tuple{"export", &c, std::size_t{0}}})
                for (std::size_t f = kFrom; f < rec->frames.size(); f += 15) {
                    std::map<std::pair<u64, u64>, const er::Particle*> newest;
                    for (const er::Particle& p : rec->frames[f].layers[layer].particles) {
                        const auto key = std::pair{p.parent, p.id >> 40};
                        if (!newest.count(key) || p.lifeRatio < newest[key]->lifeRatio)
                            newest[key] = &p;
                    }
                    for (const auto& [key, p] : newest)
                        if ((key.second >> 8) == 0)
                            std::printf("[corn-sweep]       %s head %llu/%llu at %zu: %.2f %.2f %.2f\n", name,
                                        static_cast<unsigned long long>(key.first),
                                        static_cast<unsigned long long>(key.second & 0xFF), f,
                                        (*p)[er::Stream::Position][0] - rec->frames[f].emitter[0][3],
                                        (*p)[er::Stream::Position][1] - rec->frames[f].emitter[1][3],
                                        (*p)[er::Stream::Position][2] - rec->frames[f].emitter[2][3]);
                }
        }
    }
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
    if (!ribbon)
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
    // A quad along an axis (an axial billboard; StarCraft II's tail): its
    // length, and how near the emitter its nearer end stands, which tells a
    // ray that starts there from one that drifts off it. A spheroid's or a
    // capsule's caps reach a size past each end of its axis; a layer pushed
    // toward the camera is measured as the camera sees it. With @p square, a
    // quad drawn with no axis is the square of its size it is: an axial
    // source crossed as one is as far off its length as that.
    const auto axial = [&](const er::Recording& r, std::size_t l, f64 pivot, bool caps,
                           er::LifeCurve& length, er::LifeCurve& inner, bool square = false) {
        using V = std::array<f64, 3>;
        const auto dot = [](const V& x, const V& y) {
            return x[0] * y[0] + x[1] * y[1] + x[2] * y[2];
        };
        const V eye{er::kRecordEye[0], er::kRecordEye[1], er::kRecordEye[2]};
        const f64 e = std::sqrt(dot(eye, eye));
        const V forward{-eye[0] / e, -eye[1] / e, -eye[2] / e};
        std::vector<f64> lr, lengths, nears, w;
        for (const er::Frame& f : r.frames) {
            const V o{f.emitter[0][3], f.emitter[1][3], f.emitter[2][3] + pivot};
            // On the plane through the emitter square to the eye's ray; an end
            // at or behind the eye stays where it is.
            const auto seen = [&](V x) {
                const V at{x[0] - eye[0], x[1] - eye[1], x[2] - eye[2]};
                const V node{o[0] - eye[0], o[1] - eye[1], o[2] - eye[2]};
                if (!nudged || dot(at, forward) < 0.05 * dot(node, forward))
                    return x;
                const f64 k = dot(node, forward) / dot(at, forward);
                return V{eye[0] + at[0] * k, eye[1] + at[1] * k, eye[2] + at[2] * k};
            };
            for (const er::Particle& p : f.layers[l].particles) {
                if (!p.Has(er::Stream::Axis0)) {
                    if (!square)
                        continue;
                    const auto& x = p[er::Stream::Position];
                    const f64 half = p[er::Stream::Size][0];
                    const V d{x[0] - o[0], x[1] - o[1], x[2] - o[2]};
                    lr.push_back(p.lifeRatio);
                    lengths.push_back(2.0 * half);
                    nears.push_back(std::max(0.0, std::sqrt(dot(d, d)) - half));
                    w.push_back(1.0);
                    continue;
                }
                const auto& x = p[er::Stream::Position];
                const auto& v = p[er::Stream::Axis0];
                const f64 a = std::sqrt(f64(v[0]) * v[0] + f64(v[1]) * v[1] + f64(v[2]) * v[2]);
                const f64 cap = caps ? p[er::Stream::Size][0] : 0.0;
                const f64 half = a > 0.0 ? 0.5 + cap / a : 0.5;
                f64 nearest = 1e300;
                for (const f64 side : {-half, half}) {
                    const V end =
                        seen({x[0] + side * v[0], x[1] + side * v[1], x[2] + side * v[2]});
                    const V d{end[0] - o[0], end[1] - o[1], end[2] - o[2]};
                    nearest = std::min(nearest, std::sqrt(dot(d, d)));
                }
                lr.push_back(p.lifeRatio);
                lengths.push_back(a + 2.0 * cap);
                nears.push_back(nearest);
                w.push_back(1.0);
            }
        }
        length = er::BinByLife(lr, lengths, w, 20);
        inner = er::BinByLife(lr, nears, w, 20);
        return !lr.empty();
    };
    er::LifeCurve sLength, sInner, cLength, cInner;
    if (axial(s, a, 0.0, capped, sLength, sInner) &&
        axial(c, 0, sc2 ? kPivotZ : 0.0, capped && !sc2, cLength, cInner, sc2 && axialQuad)) {
        show("tail length", sLength, cLength);
        show("tail near", sInner, cInner);
        m["tail length"] = {er::RuleAError(sLength, cLength), 0.1};
        m["tail near"] = {
            er::RuleAError(sInner, cInner, std::max(er::Peak(sInner), er::Peak(sLength))), 0.1};
    }
    return m;
}

} // namespace

TEST_CASE("corn_sc2: the held-out sample through G3", "[.corn-sc2-sweep]") {
    const char* hostsPath = std::getenv("WDX_TEST_CORN_SWEEP_HOSTS");
    if (hostsPath == nullptr)
        SKIP("WDX_TEST_CORN_SWEEP_HOSTS names the census's hosts (WDX_TEST_CORN_FIT_HOSTS_OUT)");
    // WDX_TEST_CORN_SWEEP_EFFECT=<text>: only the effects whose path holds it,
    // judged on every host that draws them (a carrier's G3).
    const char* only = std::getenv("WDX_TEST_CORN_SWEEP_EFFECT");
    std::vector<SweepHost> hosts = CoveredHosts(hostsPath, only == nullptr);
    // WDX_TEST_CORN_SWEEP_BEFORE=<an earlier census's hosts>: the hosts covered
    // since, the ones a phase newly covers (§3).
    if (const char* before = std::getenv("WDX_TEST_CORN_SWEEP_BEFORE")) {
        std::set<std::string> earlier;
        for (const SweepHost& h : CoveredHosts(before))
            earlier.insert(h.tier + ":" + h.host);
        std::erase_if(hosts, [&](const SweepHost& h) { return earlier.count(h.tier + ":" + h.host) > 0; });
    }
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

    // WDX_TEST_CORN_SWEEP_SHARD=<i>/<n>: the effects whose bytes hash to i
    // modulo n, so n runs share the corpus, each effect judged in one (G5).
    u64 shard = 0, shards = 1;
    if (const char* s = std::getenv("WDX_TEST_CORN_SWEEP_SHARD")) {
        char* slash = nullptr;
        shard = std::strtoull(s, &slash, 10);
        if (slash != nullptr && *slash == '/')
            shards = std::max<u64>(1, std::strtoull(slash + 1, nullptr, 10));
    }
    struct Judged {
        u32 layers = 0, passed = 0, unmeasured = 0;
        std::vector<std::string> lines;
        std::string note;
        /// Each measured layer's worst metric as a share of its limit (G5).
        std::vector<f64> worst;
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
        // Stand, and a Death that stops the effect (D§7.3).
        corn_fit::FitOptions options;
        corn_fit::ClipPlay death;
        death.seconds = 30.0f;
        death.on = death.starts = false;
        death.stops = true;
        options.clips = {{30.0f}, death};
        // WDX_TEST_CORN_SWEEP_UNSUMMED: an added colour three keys miss
        // stays one record (P4.4's before).
        options.sum = std::getenv("WDX_TEST_CORN_SWEEP_UNSUMMED") == nullptr;
        // WDX_TEST_CORN_SWEEP_NO_RESIDUAL: a burst's colour is its keys alone
        // (P4.5's before).
        options.residual = std::getenv("WDX_TEST_CORN_SWEEP_NO_RESIDUAL") == nullptr;
        // WDX_TEST_CORN_SWEEP_FLIPBOOK=1 (0): a colour its keys miss by far
        // baked into a life flipbook (its keys alone); unset, as an export
        // does.
        if (const char* on = std::getenv("WDX_TEST_CORN_SWEEP_FLIPBOOK"))
            options.flipbook = std::string_view(on) != "0";
        // A trail is laid for the speed its host flies (D§7.4), here the
        // sweep's own.
        options.trail.nominal = options.trail.slowest = options.trail.fastest = 100.0 * kFly;
        const corn_fit::EffectFit fit = corn_fit::FitEffect(*read.model, options);
        // The node as CrossCorn assembles it: the records, the baked layers'
        // sprites, and the layers riding them on their sprites. The written
        // model holds the records' PAR_ first, then the riders' sprite by
        // sprite, and the recording each sprite after (`BAKE_`).
        cross::Sc2CornCrossing crossing;
        std::vector<cross::Sc2ParticleSpec>& records = crossing.particles;
        std::vector<std::size_t> recordLayer;
        std::map<std::string, std::size_t> firstSprite;
        std::vector<std::size_t> spriteLayer, ribbonLayer;
        // The trail links, as CrossCorn makes them (D§7.4).
        std::map<std::string, std::size_t> firstRecord;
        std::vector<std::pair<std::size_t, corn_fit::LayerFit::Trail>> links;
        // The heads that draw nothing first, which record nothing (D§12.3).
        for (const corn_fit::LayerFit& head : fit.heads) {
            firstSprite.emplace(head.layer, crossing.sprites.size());
            for (std::size_t k = 0; k < head.sprites.size(); ++k) {
                cross::Sc2BakedSprite sp = head.sprites[k];
                // One that lives and dies goes its way, as CrossCorn keys it.
                if (k < head.lives.size())
                    corn_fit::KeyLife(sp, head.lives[k], options.clips);
                crossing.sprites.push_back(std::move(sp));
            }
        }
        for (std::size_t l = 0; l < fit.layers.size(); ++l) {
            const corn_fit::LayerFit& lf = fit.layers[l];
            if (!lf.riding.empty())
                continue;
            firstRecord.emplace(lf.layer, records.size());
            for (std::size_t k = 0; k < lf.particles.size(); ++k) {
                const bool linked = k < lf.trails.size() && !lf.trails[k].layer.empty();
                if (linked)
                    links.emplace_back(records.size(), lf.trails[k]);
                records.push_back(lf.particles[k]);
                // A twin that lays its own layer's trail draws nothing: not
                // judged as the layer.
                recordLayer.push_back(linked && lf.trails[k].layer == lf.layer
                                          ? std::numeric_limits<std::size_t>::max()
                                          : l);
            }
            firstSprite.emplace(lf.layer, crossing.sprites.size());
            for (const cross::Sc2BakedSprite& sp : lf.sprites) {
                crossing.sprites.push_back(sp);
                spriteLayer.push_back(l);
            }
        }
        // Each layer's strips as CrossCorn makes them; a rider's ride its
        // sprites, and are written first, sprite by sprite.
        struct RiderStrip {
            std::size_t layer, sprite;
        };
        std::vector<RiderStrip> riderStrips;
        for (std::size_t l = 0; l < fit.layers.size(); ++l)
            for (const corn_fit::LayerFit::Ride& ride : fit.layers[l].riding) {
                const auto first = firstSprite.find(ride.layer);
                if (first == firstSprite.end())
                    continue;
                for (std::size_t k = 0; k < fit.layers[l].strips.size() && k < ride.strips.size(); ++k) {
                    cross::Sc2ParticleSpec spec = fit.layers[l].strips[k].record;
                    corn_fit::KeyBirths(spec, ride.strips[k], options.clips);
                    std::string why;
                    if (auto ribbon = corn_fit::RibbonOf(spec, why, [](std::string) {})) {
                        crossing.sprites[first->second + ride.sprite].ribbons.push_back(std::move(*ribbon));
                        riderStrips.push_back({l, first->second + ride.sprite});
                    }
                }
            }
        std::stable_sort(riderStrips.begin(), riderStrips.end(),
                         [](const RiderStrip& a, const RiderStrip& b) { return a.sprite < b.sprite; });
        for (const RiderStrip& rs : riderStrips)
            ribbonLayer.push_back(rs.layer);

        for (std::size_t l = 0; l < fit.layers.size(); ++l)
            for (const corn_fit::LayerFit::Strip& strip : fit.layers[l].strips) {
                if (!fit.layers[l].riding.empty())
                    break;
                cross::Sc2ParticleSpec spec = strip.record;
                corn_fit::KeyBirths(spec, strip.births, options.clips);
                std::string why;
                if (auto ribbon = corn_fit::RibbonOf(spec, why, [](std::string) {})) {
                    crossing.ribbons.push_back(std::move(*ribbon));
                    ribbonLayer.push_back(l);
                }
            }
        for (const auto& [at, trail] : links)
            if (const auto it = firstRecord.find(trail.layer); it != firstRecord.end())
                records[at].trailChild = static_cast<i32>(it->second + trail.record);
        // Each rider record by its layer, its sprite and its place among
        // that layer's records.
        struct RiderRecord {
            std::size_t layer, sprite, k;
        };
        std::vector<RiderRecord> riderRecords;
        for (std::size_t l = 0; l < fit.layers.size(); ++l)
            for (const corn_fit::LayerFit::Ride& ride : fit.layers[l].riding) {
                const auto first = firstSprite.find(ride.layer);
                if (first == firstSprite.end())
                    continue;
                for (std::size_t k = 0; k < fit.layers[l].particles.size(); ++k) {
                    cross::Sc2ParticleSpec spec = fit.layers[l].particles[k];
                    if (k < ride.births.size())
                        corn_fit::KeyBirths(spec, ride.births[k], options.clips);
                    crossing.sprites[first->second + ride.sprite].riders.push_back(std::move(spec));
                    riderRecords.push_back({l, first->second + ride.sprite, k});
                }
            }
        std::stable_sort(
            riderRecords.begin(), riderRecords.end(),
            [](const RiderRecord& a, const RiderRecord& b) { return a.sprite < b.sprite; });
        mdx::Model host = SkeletonHost(true);
        host.cornEmitters[0].path = "sweep.pkb";
        const std::vector<u8> m3bytes = ExportHost(host, [&](const wem::Document& staged) {
            std::vector<cross::Sc2CornCrossing> out;
            for (u32 n = 0; n < staged.models[0].nodes.size(); ++n)
                if (staged.models[0].nodes.nodes[n].kind == wem::NodeKind::Wc3CornEmitter) {
                    cross::Sc2CornCrossing c = crossing;
                    c.node = n;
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
        // Running throughout, or stopped at @p stopAt as the export changes
        // to its Death.
        struct Runs {
            std::optional<er::Recording> source, again, exported;
            u32 runs = 0;
        };
        const auto record = [&](f32 stopAt) {
            Runs out;
            std::optional<er::Recording> first = RecordSource(pkb, 1, true, stopAt);
            if (!first)
                return out;
            u64 fewest = 500;
            for (std::size_t l = 0; l < first->layers.size(); ++l)
                if (first->layers[l].drawn && first->Births(l) > 0)
                    fewest = std::min(fewest, first->Births(l));
            u64 most = 6;
            if (const char* cap = std::getenv("WDX_TEST_CORN_SWEEP_RUNS"))
                most = std::max<u64>(1, std::strtoul(cap, nullptr, 10));
            out.runs = static_cast<u32>(std::min<u64>(most, (500 + fewest - 1) / fewest));
            std::vector<er::Recording> sources{*first}, agains, exports;
            for (u32 k = 0; k < out.runs; ++k) {
                std::optional<er::Recording> s =
                    k == 0 ? first : RecordSource(pkb, 1 + k, true, stopAt);
                std::optional<er::Recording> f = RecordSource(pkb, 101 + k, true, stopAt);
                std::optional<er::Recording> e = RecordExport(m3bytes, 1 + k, stopAt);
                if (!s || !f || !e)
                    return Runs{};
                if (k > 0)
                    sources.push_back(std::move(*s));
                agains.push_back(std::move(*f));
                exports.push_back(std::move(*e));
            }
            out.source = Pooled(sources);
            out.again = Pooled(agains);
            out.exported = Pooled(exports);
            return out;
        };
        Runs running = record(std::numeric_limits<f32>::infinity());
        if (!running.source || !running.again || !running.exported) {
            j.note = "not recorded";
            return j;
        }
        const u32 runs = running.runs;
        const std::optional<er::Recording>& source = running.source;
        const std::optional<er::Recording>& again = running.again;
        const std::optional<er::Recording>& exported = running.exported;
        // Recorded once a layer the running effect never shows asks for it.
        std::optional<Runs> stopping;
        constexpr f32 kStopAt = 3.0f;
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
        const std::size_t riderBase = records.size(), bakeBase = riderBase + riderRecords.size();
        const std::size_t ribbonBase = bakeBase + spriteLayer.size();
        // Each record's life flipbook (P4.6), by the recorded layer it draws.
        FlipbookCells cells;
        const auto cellsOf = [&](std::size_t l, std::size_t k) {
            const corn_fit::LayerFit& lf = fit.layers[l];
            return k < lf.flipbooks.size() && lf.flipbooks[k].Cells() > 0
                       ? &lf.flipbooks[k].multiply
                       : nullptr;
        };
        for (std::size_t r = 0; r < records.size(); ++r)
            if (recordLayer[r] < fit.layers.size())
                if (const auto* own = cellsOf(recordLayer[r],
                                              r - firstRecord.at(fit.layers[recordLayer[r]].layer)))
                    cells[r] = own;
        for (std::size_t r = 0; r < riderRecords.size(); ++r)
            if (const auto* own = cellsOf(riderRecords[r].layer, riderRecords[r].k))
                cells[riderBase + r] = own;
        if (exported->layers.size() != ribbonBase + ribbonLayer.size() || drawnLayers.empty() ||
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
            // is a record set of its own, the first billboard's first. A
            // first renderer that is a ribbon is judged by its strip.
            std::size_t billboards = 0;
            bool ribbon = false;
            for (const corn_read::Renderer& rd : effectLayers[a].renderers) {
                if (rd.enabled && billboards == 0 && !ribbon)
                    ribbon = rd.cls == corn_read::RendererClass::Ribbon;
                billboards += rd.enabled && rd.cls == corn_read::RendererClass::Billboard ? 1 : 0;
            }
            // An added colour summed over records (P4.4): each billboard lays
            // one set a share, in turn; the first's shares after its first.
            const corn_fit::LayerFit& lf = fit.layers[l];
            std::size_t set = lf.particles.size() / std::max<std::size_t>(1, billboards);
            const u32 shares = lf.summed.empty() ? 1u : lf.summed.front();
            if (!lf.summed.empty()) {
                f64 sets = 0.0;
                for (const u32 k : lf.summed)
                    sets += 1.0 / static_cast<f64>(k);
                set = static_cast<std::size_t>(
                    std::llround(sets / static_cast<f64>(std::max<std::size_t>(1, billboards))));
                mine.resize(std::min(mine.size(), set * shares));
            } else if (billboards > 1 && mine.size() % billboards == 0) {
                mine.resize(mine.size() / billboards);
            }
            std::vector<std::size_t> later;
            if (shares > 1 && mine.size() > set) {
                later.assign(mine.begin() + static_cast<std::ptrdiff_t>(set), mine.end());
                mine.resize(set);
            }
            if (ribbon) {
                // Its first strip, or a rider's first on each head it rides.
                mine.clear();
                later.clear();
                std::set<std::size_t> heads;
                for (std::size_t r = 0; r < ribbonLayer.size(); ++r) {
                    if (ribbonLayer[r] != l)
                        continue;
                    if (r >= riderStrips.size()) {
                        mine.push_back(ribbonBase + r);
                        break;
                    }
                    if (heads.insert(riderStrips[r].sprite).second)
                        mine.push_back(ribbonBase + r);
                }
            }
            // A rider: its first billboard's records on every sprite it rides.
            const std::size_t perRide = set * shares;
            for (std::size_t r = 0; r < riderRecords.size(); ++r)
                if (riderRecords[r].layer == l &&
                    riderRecords[r].k < std::max<std::size_t>(1, perRide))
                    (riderRecords[r].k < std::max<std::size_t>(1, set) ? mine : later)
                        .push_back(riderBase + r);
            // A baked layer: its first billboard's sprites, a particle each.
            {
                std::vector<std::size_t> baked;
                for (std::size_t sp = 0; sp < spriteLayer.size(); ++sp)
                    if (spriteLayer[sp] == l)
                        baked.push_back(bakeBase + sp);
                if (billboards > 1 && baked.size() % billboards == 0)
                    baked.resize(baked.size() / billboards);
                mine.insert(mine.end(), baked.begin(), baked.end());
            }
            for (const cross::Sc2ParticleSpec& p : fit.layers[l].particles)
                additive = additive || p.look.blend == m3::BlendMode::AlphaAdd;
            for (const corn_fit::LayerFit::Strip& st : fit.layers[l].strips)
                additive = additive || st.record.look.blend == m3::BlendMode::AlphaAdd;
            for (const cross::Sc2BakedSprite& sp : fit.layers[l].sprites)
                additive = additive || sp.look.blend == m3::BlendMode::AlphaAdd;
            const er::Recording merged = MergedLayers(*exported, mine, later, shares, cells);
            if (std::getenv("WDX_TEST_CORN_SWEEP_SHOW") != nullptr) {
                // A baked layer's sprites: each stream's loop and keys.
                for (const cross::Sc2BakedSprite& sp : fit.layers[l].sprites) {
                    char line[256];
                    std::snprintf(
                        line, sizeof(line),
                        "    sprite: place %.2f s/%zu, size %.2f s/%zu, spin %.2f s/%zu, "
                        "colour %.2f s/%zu (brightness %.3f..%.3f, alpha %.3f..%.3f)",
                        sp.position.period, sp.position.keys.size(), sp.size.period,
                        sp.size.keys.size(), sp.rotation.period, sp.rotation.keys.size(),
                        sp.brightness.period, sp.brightness.keys.size(),
                        *std::min_element(sp.brightness.keys.begin(), sp.brightness.keys.end()),
                        *std::max_element(sp.brightness.keys.begin(), sp.brightness.keys.end()),
                        *std::min_element(sp.alpha.keys.begin(), sp.alpha.keys.end()),
                        *std::max_element(sp.alpha.keys.begin(), sp.alpha.keys.end()));
                    j.lines.push_back(line);
                }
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
                        if (r >= records.size())
                            continue;
                        const m3::ParticleEmitter& e = records[r].record;
                        std::snprintf(line, sizeof(line),
                                      "    velocity, record: type %u, yaw %.3f pitch %.3f, spread "
                                      "%.3f x %.3f, speed %.3f..%.3f, gravity %.3f, drag %.3f",
                                      static_cast<u32>(e.velocityType), e.initialYaw.initValue,
                                      e.initialPitch.initValue, e.initialHorizontal.initValue,
                                      e.initialVertical.initValue, e.initialSpeed.initValue,
                                      e.initialSpeedRandom.initValue, e.gravity, e.drag);
                        j.lines.push_back(line);
                        std::snprintf(line, sizeof(line),
                                      "    shape, record: %u, radius %.3f..%.3f, box %.3f %.3f "
                                      "%.3f, at (%.3g %.3g %.3g)",
                                      static_cast<u32>(e.emitterShape), e.innerRadius.initValue,
                                      e.outerRadius.initValue, e.shapeOuter.initValue.x,
                                      e.shapeOuter.initValue.y, e.shapeOuter.initValue.z,
                                      records[r].offset.x, records[r].offset.y,
                                      records[r].offset.z);
                        j.lines.push_back(line);
                        if (e.instanceType != m3::ParticleInstanceType::Billboard) {
                            std::snprintf(line, sizeof(line),
                                          "    quad, record: instance type %u, tail %.3f%s, size "
                                          "%.3f %.3f %.3f",
                                          static_cast<u32>(e.instanceType), e.tailLength,
                                          (e.flags & m3::ParticleFlag::FixTailLengthOnCreation) !=
                                                  m3::ParticleFlag::None
                                              ? " fixed"
                                              : "",
                                          e.sizeAnimation.initValue.x, e.sizeAnimation.initValue.y,
                                          e.sizeAnimation.initValue.z);
                            j.lines.push_back(line);
                        }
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
            // The recorded renderer's quad lies along an axis, and has caps
            // (a spheroid, a capsule).
            bool capped = false, axialQuad = false;
            for (const corn_read::Renderer& rd : effectLayers[a].renderers)
                if (rd.enabled && rd.cls == corn_read::RendererClass::Billboard) {
                    capped = rd.billboardMode == 3 || rd.billboardMode == 4;
                    axialQuad = capped || rd.billboardMode == 2;
                    break;
                }
            // Green only when every metric is measured and under its limit; a
            // pass over a floor above the limit is "not measured" (§3).
            struct Verdict {
                bool pass = true, measured = true;
                std::string failed, unmeasured;
                f64 worst = 0.0;
            };
            const auto verdictOf = [&](const Runs& r) {
                Verdict out;
                const auto metrics = LayerMetrics(
                    *r.source, a, MergedLayers(*r.exported, mine, later, shares, cells), true,
                    additive, nudged, capped, ribbon, axialQuad);
                const auto floors = LayerMetrics(*r.source, a, MergedLayers(*r.again, {a}), false,
                                                 additive, nudged, capped, ribbon, axialQuad);
                for (const auto& [name, value] : metrics) {
                    const auto f = floors.find(name);
                    const er::Verdict v = er::Judge(value.first, value.second,
                                                    f == floors.end() ? -1.0 : f->second.first);
                    out.measured = out.measured && v.measured;
                    if (v.measured && v.threshold > 0.0)
                        out.worst = std::max(out.worst, v.distance / v.threshold);
                    char line[160];
                    std::snprintf(line, sizeof(line), " %s %.3f/%.3f (floor %.3f)", name.c_str(),
                                  v.distance, v.threshold, v.floor);
                    if (!v.pass && v.measured) {
                        out.pass = false;
                        out.failed += line;
                    } else if (!v.measured) {
                        out.unmeasured += line;
                    }
                }
                return out;
            };
            Verdict verdict = verdictOf(running);
            // A layer the running effect never shows (an impact's), judged as
            // the effect stops at kStopAt and the export changes to its Death.
            std::string judged;
            if (verdict.pass && !verdict.measured && source->Births(a) == 0) {
                if (!stopping)
                    stopping = record(kStopAt);
                if (stopping->source && stopping->again && stopping->exported)
                    if (Verdict stopped = verdictOf(*stopping); stopped.measured || !stopped.pass) {
                        verdict = std::move(stopped);
                        judged = " (stopped)";
                        if (std::getenv("WDX_TEST_CORN_SWEEP_SHOW") != nullptr) {
                            const er::Recording m =
                                MergedLayers(*stopping->exported, mine, later, shares, cells);
                            for (const auto& [side, per] :
                                 {std::pair{"source", stopping->source->BirthsPerFrame(a)},
                                  std::pair{"export", m.BirthsPerFrame(0)}}) {
                                std::string first =
                                    std::string("    first births stopped, ") + side + ":";
                                u32 shown = 0;
                                for (std::size_t f = 0; f < per.size() && shown < 12; ++f)
                                    if (per[f] > 0) {
                                        first +=
                                            " " + std::to_string(per[f]) + "@f" + std::to_string(f);
                                        ++shown;
                                    }
                                j.lines.push_back(first);
                            }
                        }
                    }
            }
            const bool pass = verdict.pass, measured = verdict.measured;
            const std::string failed = judged + verdict.failed, unmeasuredOnes = verdict.unmeasured;
            ++j.layers;
            j.passed += pass && measured ? 1 : 0;
            j.unmeasured += pass && !measured ? 1 : 0;
            if (!pass || measured)
                j.worst.push_back(verdict.worst);
            std::string ledger;
            for (const corn_fit::LedgerLine& line : fit.ledger)
                if (line.layer == fit.layers[l].layer)
                    ledger += "\n      " + line.what;
            j.lines.push_back(!pass      ? "FAIL | " + fit.layers[l].layer + " |" + failed + ledger
                              : measured ? "pass | " + fit.layers[l].layer + judged
                                         : "n/m  | " + fit.layers[l].layer + " |" + unmeasuredOnes);
        }
        return j;
    };

    u32 layers = 0, passed = 0, unmeasured = 0;
    std::vector<f64> worst;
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
            if (static_cast<u64>(key) % shards != shard)
                continue;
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
            worst.insert(worst.end(), j.worst.begin(), j.worst.end());
        }
    }
    std::printf("[corn-sweep] layers %u, passing G3 %u (%.1f%%), not measured %u, failing %u\n",
                layers, passed, layers ? 100.0 * passed / layers : 0.0, unmeasured,
                layers - passed - unmeasured);
    // The score distribution (G5): each measured layer's worst metric as a
    // share of its limit, 1 the limit.
    constexpr f64 kBins[] = {0.25, 0.5, 0.75, 1.0, 1.5, 2.0, 3.0, 5.0};
    std::string bins = "[corn-sweep] worst metric / limit:";
    for (std::size_t b = 0; b <= std::size(kBins); ++b) {
        const f64 lo = b == 0 ? -1.0 : kBins[b - 1];
        const f64 hi = b == std::size(kBins) ? std::numeric_limits<f64>::infinity() : kBins[b];
        const auto n =
            std::count_if(worst.begin(), worst.end(), [&](f64 w) { return w > lo && w <= hi; });
        char cell[48];
        if (b == std::size(kBins))
            std::snprintf(cell, sizeof cell, " >%.2f %lld", lo, static_cast<long long>(n));
        else
            std::snprintf(cell, sizeof cell, " <=%.2f %lld", hi, static_cast<long long>(n));
        bins += cell;
    }
    std::printf("%s\n", bins.c_str());
}

// ---------------------------------------------------------------------------
// G7 (plan §3, §9 P5, D§17): round trips whose answers are known. A StarCraft
// II `PAR_` our SC2 export writes as a PopcornFX effect
// (SC2_CORN_EXPORT_DESIGN.md) is an effect of a known record: this converter
// must bring the record back, judged as G3 judges a carrier, and read its
// values. They bound the error; they do not prove the converter (I14): what
// the SC2 export writes is a small corner of what Reforged's effects do.
// ---------------------------------------------------------------------------

namespace {

/// A plain StarCraft II emitter's values (G7): a cone up, a rate, a life, a
/// size and colour over life, gravity and drag.
struct RoundTrip {
    f32 rate = 20.0f, life = 1.0f, speed = 2.0f, drag = 0.0f, gravity = -1.0f;
    std::array<f32, 3> size{0.5f, 0.5f, 0.5f};
    std::array<std::array<f32, 4>, 3> colour{
        {{1, 0.5f, 0.25f, 1}, {1, 0.5f, 0.25f, 1}, {1, 0.5f, 0.25f, 0}}};
    bool world = true;
};

/// @p t as our SC2 export writes it, built: the `.pkb`'s bytes.
std::vector<u8> Sc2MadeEffect(const RoundTrip& t, const std::string& name) {
    using P = wem::Sc2ParticleProperty;
    renderer::effects::Sc2ParticleEmitterConfig config;
    config.additionalFlags =
        t.world ? static_cast<u32>(m3::ParticleAdditionalFlag::WorldSpace) : 0u;
    config.drag = t.drag;
    config.mass = 1.0f;
    config.gravity3 = {0.0f, 0.0f, t.gravity};
    config.maxParticles = 1000;
    Sc2CornLanePlan lanes;
    const auto set = [&](P p, std::vector<f32> value) {
        Sc2CornRead read;
        read.components = static_cast<u32>(value.size());
        for (std::size_t c = 0; c < value.size(); ++c)
            read.value[c] = value[c];
        lanes.reads[wem::EmitterPropertySub(static_cast<u32>(p))] = read;
    };
    set(P::EmissionRate, {t.rate});
    set(P::Lifetime, {t.life});
    set(P::InitialSpeed, {t.speed});
    set(P::SizeAnimation, {t.size[0], t.size[1], t.size[2]});
    set(P::ColorStart, std::vector<f32>(t.colour[0].begin(), t.colour[0].end()));
    set(P::ColorMid, std::vector<f32>(t.colour[1].begin(), t.colour[1].end()));
    set(P::ColorEnd, std::vector<f32>(t.colour[2].begin(), t.colour[2].end()));
    Sc2CornEmitter e;
    e.desc = renderer::particle::DescFromSc2ParticleConfig(config, {});
    e.lanes = lanes;
    e.sheet.vertexColour = true;
    e.sheet.vertexAlpha = true;
    e.sheet.transparentType = "AlphaBlend";
    INFO(Sc2CornRefusal(e));
    REQUIRE(Sc2CornRefusal(e).empty());
    const Sc2CornBundleText text = WriteSc2CornBundle(e);
    std::vector<corn_sim::BundleFile> files;
    for (const CfxLibraryFile& lib : Sc2CfxLibrary())
        files.emplace_back("cfxlib/" + std::string(lib.path), std::string(lib.text));
    for (const auto& [file, body] : text.files)
        files.emplace_back(name + ".cfxb/" + file, body);
    const corn_sim::Built built = corn_sim::BuildBundle(files, name + ".cfxb");
    INFO(built.log);
    REQUIRE(built.ok);
    return ReadAll(built.pkb);
}

} // namespace

TEST_CASE("corn_sc2: G7, a StarCraft II emitter written as an effect comes back",
          "[cornsc2][roundtrip]") {
    // Plain emitters of drawn values, a fixed draw.
    std::mt19937 draw(0x67A7u);
    const auto in = [&](f32 lo, f32 hi) {
        return std::uniform_real_distribution<f32>(lo, hi)(draw);
    };
    std::vector<RoundTrip> trips(6);
    for (std::size_t i = 1; i < trips.size(); ++i) {
        RoundTrip& t = trips[i];
        t.rate = in(8.0f, 40.0f);
        t.life = in(0.5f, 2.5f);
        t.speed = in(0.5f, 3.0f);
        t.drag = i % 2 == 0 ? in(0.1f, 0.6f) : 0.0f;
        t.gravity = in(-2.0f, 0.0f);
        t.size = {in(0.2f, 1.0f), in(0.2f, 1.0f), in(0.2f, 1.0f)};
        for (auto& c : t.colour)
            c = {in(0.1f, 1.0f), in(0.1f, 1.0f), in(0.1f, 1.0f), 1.0f};
        t.colour[2][3] = 0.0f;
        t.world = i % 3 != 0;
    }
    for (std::size_t i = 0; i < trips.size(); ++i) {
        const RoundTrip& t = trips[i];
        INFO("emitter " << i << ": rate " << t.rate << ", life " << t.life << ", speed " << t.speed
                        << ", drag " << t.drag << ", gravity " << t.gravity << ", size "
                        << t.size[0] << " " << t.size[1] << " " << t.size[2]
                        << (t.world ? ", world" : ", local"));
        const std::vector<u8> pkb = Sc2MadeEffect(t, "trip" + std::to_string(i));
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
        REQUIRE_FALSE(fit.layers[0].particles.empty());
        // Its values, read back.
        const m3::ParticleEmitter& par = fit.layers[0].particles[0].record;
        INFO("back: rate " << par.emissionRate.initValue << ", life " << par.lifetime.initValue
                           << ".." << par.lifetimeRandom.initValue << ", speed "
                           << par.initialSpeed.initValue << ", size "
                           << par.sizeAnimation.initValue.x << " " << par.sizeAnimation.initValue.y
                           << " " << par.sizeAnimation.initValue.z << ", drag " << par.drag
                           << ", gravity " << par.gravity);
        CHECK_THAT(par.lifetime.initValue, Catch::Matchers::WithinRel(t.life, 0.1f));
        CHECK_THAT(par.emissionRate.initValue, Catch::Matchers::WithinRel(t.rate, 0.1f));
        CHECK_THAT(par.initialSpeed.initValue, Catch::Matchers::WithinRel(t.speed, 0.1f));
        // Its size, drawn through EnableSize2D's two extents (once read as
        // none, every such layer was drawn at size 0).
        CHECK_THAT(par.sizeAnimation.initValue.x, Catch::Matchers::WithinRel(t.size[0], 0.1f));
        CHECK_THAT(par.sizeAnimation.initValue.y, Catch::Matchers::WithinRel(t.size[1], 0.1f));
        CHECK_THAT(par.sizeAnimation.initValue.z, Catch::Matchers::WithinRel(t.size[2], 0.1f));
        // And as G3 judges a carrier, in world space.
        mdx::Model host = SkeletonHost();
        host.cornEmitters[0].path = "trip.pkb";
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
        INFO("G3:" << table);
        std::printf("[corn-g7] emitter %zu:%s\n", i, table.c_str());
        // Measured, not held (plan §14, P5): the SC2 library moves a particle
        // in closed form off its birth, which the classifier reads as still
        // (gravity and drag back as 0), and the first births come a frame or
        // two apart (B4, the user's U2).
        for (const auto& [k, e] : g.error) {
            if (k == "rise" || k == "births")
                continue;
            INFO(k);
            CHECK(e <= std::max(g.limit.at(k), floor.error.at(k)));
        }
    }
}

// The other way round (G7, D§17's second): a corpus effect crossed to `PAR_`,
// that model written back as a Reforged `.mdx` with its particles as
// PopcornFX (CORN′), and both effects played in cornflakes, so the runtime is
// one and the error is the two crossings'.
TEST_CASE("corn_sc2: G7, an effect crossed and written back as an effect plays alike",
          "[cornsc2][roundtrip][casc]") {
    for (const char* path : {"doodads/lordaeronsummer/props/smokesmudge/smokesmudge.pkb"}) {
        INFO(path);
        std::string skip;
        const std::vector<u8> pkb = FromStorage(path, skip);
        if (!skip.empty())
            SKIP(skip);
        const corn_read::ReadResult read = corn_read::ReadEffect(pkb);
        INFO(read.error);
        REQUIRE(read.model);
        corn_fit::FitOptions options;
        options.clips = {{30.0f}};
        const corn_fit::EffectFit fit = corn_fit::FitEffect(*read.model, options);
        REQUIRE(fit.layers.size() == 1);
        mdx::Model host = SkeletonHost();
        host.cornEmitters[0].path = "trip.pkb";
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
        // Back as PopcornFX through our StarCraft II export.
        const std::shared_ptr<io::M3ModelAdapter> m3 =
            io::M3ModelAdapter::Load(ContentRef::FromPath("trip.m3"), m3bytes);
        REQUIRE(m3);
        const std::filesystem::path dir =
            std::filesystem::temp_directory_path() /
            ("corn_g7_" +
             std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        std::filesystem::create_directories(dir);
        MdxExportRequest request;
        request.subject.source = m3.get();
        request.subject.outPath = dir / "trip.mdx";
        request.subject.modelName = "trip";
        request.options.profile = wem::ProfileId::Wc3Reforged;
        request.options.textures = false;
        request.options.particles = MdxParticles::PopcornFx;
        const MdxExportReport report = ExportModelAsMdx(request);
        INFO(report.error);
        REQUIRE(report.ok);
        const mdx::Model back = mdx::Parser().parse(io::PathToUtf8(request.subject.outPath));
        REQUIRE(back.cornEmitters.size() == 1);
        const mdx::CornEmitter& corn = back.cornEmitters[0];
        std::string file = corn.path;
        std::replace(file.begin(), file.end(), '\\', '/');
        const std::vector<u8> prime = ReadAll(dir / io::FsPathFromUtf8(file));
        std::filesystem::remove_all(dir);
        REQUIRE_FALSE(prime.empty());
        // CORN′ played as the game plays its node in its first clip: the
        // node's values sent, a keyed one's first key there (the export keys
        // its lanes in every clip).
        REQUIRE_FALSE(back.sequences.empty());
        // Each value at @p t seconds into the clip: the last key at or before
        // it (the export's lanes step), the node's own where none is keyed.
        const auto at = [&](const auto& track, auto value, f32 t) {
            const u32 when = back.sequences[0].intervalStart + static_cast<u32>(t * 1000.0f);
            for (std::size_t k = 0; track.isUsed && k < track.timestamps.size(); ++k)
                if (track.timestamps[k] >= back.sequences[0].intervalStart &&
                    track.timestamps[k] <= when)
                    value = track.keys_data[k];
            return value;
        };
        const auto send = [&](f32 t, std::vector<er::Attribute>& attributes) {
            for (er::Attribute& a : attributes)
                if (a.first == "Game.LifespanMultiplier")
                    a.second = {at(corn.lifeSpanTracks, corn.lifeSpan, t), 0, 0, 0};
                else if (a.first == "Game.EmissionRateMultiplier")
                    a.second = {at(corn.emissionRateTracks, corn.emissionRate, t), 0, 0, 0};
                else if (a.first == "Game.SpeedMultiplier")
                    a.second = {at(corn.speedTracks, corn.speed, t), 0, 0, 0};
                else if (a.first == "Game.ColorMultiplier") {
                    const Vector3f c = at(corn.colorTracks, corn.color, t);
                    a.second = {c.x, c.y, c.z, at(corn.alphaTracks, corn.alpha, t)};
                }
        };
        const f32 life = at(corn.lifeSpanTracks, corn.lifeSpan, 1.0f);
        const f32 rate = at(corn.emissionRateTracks, corn.emissionRate, 1.0f);
        const f32 speed = at(corn.speedTracks, corn.speed, 1.0f);
        const Vector3f colour = at(corn.colorTracks, corn.color, 1.0f);
        const f32 alpha = at(corn.alphaTracks, corn.alpha, 1.0f);
        const auto recordPrime = [&](u32 seed) {
            er::CornRecordOptions o;
            o.seed = seed;
            o.frames = kFrames;
            o.path.start = {0.0f, 0.0f, kPivotZ};
            o.path.velocity = {kFly, 0.0f, 0.0f};
            o.path.yaw = std::numbers::pi_v<f32> / 2.0f;
            o.path.yawRate = kTurn;
            send(0.0f, o.attributes);
            o.schedule = send;
            std::string error;
            auto r = er::RecordCorn(prime, o, error);
            INFO(error);
            return r;
        };
        const std::optional<er::Recording> source = RecordSource(pkb, 1);
        const std::optional<er::Recording> again = RecordSource(pkb, 2);
        const std::optional<er::Recording> twice = recordPrime(1);
        REQUIRE(source);
        REQUIRE(again);
        REQUIRE(twice);
        const CarrierG3 floor = JudgeCarrier(*source, *again, false);
        const CarrierG3 g = JudgeCarrier(*source, *twice, false);
        std::string table;
        for (const auto& [k, e] : g.error) {
            char row[160];
            std::snprintf(row, sizeof row, "\n  %-12s %.4f (floor %.4f) / %.4f", k.c_str(), e,
                          floor.error.at(k), g.limit.at(k));
            table += row;
        }
        INFO("source against CORN':" << table);
        // CORN′'s colour read as already sRGB: the SC2 export passes a
        // record's colour bytes through where this crossing encodes them
        // (Q8), so the two do not undo each other (plan §14, P5; open). Held
        // so, the plain reading printed.
        std::map<std::string, f64> asSrgb;
        {
            const std::size_t a = DrawnLayer(*source), b = DrawnLayer(*twice);
            f64 rgbPeak = 0.0;
            for (u32 k = 0; k < 3; ++k)
                rgbPeak = std::max(
                    rgbPeak, er::Peak(LaneOverLife(*source, a, er::Stream::Color, k, true, true)));
            for (u32 k = 0; k < 3; ++k) {
                const std::string name = std::string("colour ") + "rgb"[k];
                asSrgb[name] = er::RuleAError(
                    LaneOverLife(*source, a, er::Stream::Color, k, true, true),
                    LaneOverLife(*twice, b, er::Stream::Color, k, false, true), rgbPeak);
                table += "\n  " + name + " read as sRGB " + std::to_string(asSrgb[name]);
            }
        }
        const auto meanLife = [](const er::Recording& r) {
            const std::vector<f64> lives = er::Lifetimes(r, DrawnLayer(r));
            return lives.empty() ? 0.0
                                 : std::accumulate(lives.begin(), lives.end(), 0.0) / lives.size();
        };
        std::printf(
            "[corn-g7] %s, against CORN' (the record's gain %g; its node: life %g, rate %g, speed "
            "%g, "
            "colour %g %g %g %g; mean life %.3f against %.3f, births %llu against %llu):%s\n",
            path, fit.layers[0].particles[0].look.gain, life, rate, speed, colour.x, colour.y,
            colour.z, alpha, meanLife(*source), meanLife(*twice),
            static_cast<unsigned long long>(source->Births(DrawnLayer(*source))),
            static_cast<unsigned long long>(twice->Births(DrawnLayer(*twice))), table.c_str());
        for (const auto& [k, e] : g.error) {
            INFO(k);
            const auto srgb = asSrgb.find(k);
            CHECK((srgb != asSrgb.end() ? srgb->second : e) <=
                  std::max(g.limit.at(k), floor.error.at(k)));
        }
    }
}

// ---------------------------------------------------------------------------
// G5 (plan §3, §9 P5): every host the census lists, exported as the viewer
// exports it with its PopcornFX effects converted, up to the write (the
// dialog's Check). None may fail. WDX_TEST_CORN_G5_HOSTS=<the census's hosts,
// WDX_TEST_CORN_FIT_HOSTS_OUT>; WDX_TEST_CORN_G5_ONLY=<path fragment>;
// WDX_TEST_CORN_G5_THREADS=<n> (8); WDX_TEST_CORN_G5_OUT=<file>, a line a
// host; WDX_TEST_CORN_G5_LOSSES=<file>, every loss with its hosts and layers;
// WDX_TEST_CORN_G5_FLIPBOOK=1, each host crossed again with life flipbooks on,
// for the bytes they would take (an export keeps none while they are off).
// ---------------------------------------------------------------------------
TEST_CASE("corn_sc2: G5, every host exported with its effects converted", "[.corn-sc2-g5]") {
    const char* hostsPath = std::getenv("WDX_TEST_CORN_G5_HOSTS");
    if (hostsPath == nullptr)
        SKIP("WDX_TEST_CORN_G5_HOSTS names the census's hosts (WDX_TEST_CORN_FIT_HOSTS_OUT)");
    std::string skip;
    io::FileContentProvider* files = Wc3Files(skip);
    if (files == nullptr)
        SKIP(skip);
    const char* only = std::getenv("WDX_TEST_CORN_G5_ONLY");
    unsigned threads = 8;
    if (const char* n = std::getenv("WDX_TEST_CORN_G5_THREADS"))
        threads = std::max(1u, static_cast<unsigned>(std::strtoul(n, nullptr, 10)));
    const bool flipbooks = std::getenv("WDX_TEST_CORN_G5_FLIPBOOK") != nullptr;
    struct Host {
        std::string tier, host;
        bool ok = false;
        std::string error;
        f64 seconds = 0.0;
        int drawn = 0, crossed = 0, records = 0;
        std::vector<std::string> checks;
        std::vector<corn_fit::CornLoss> losses;
        u64 flipbookBytes = 0;
        std::size_t flipbookCount = 0;
    };
    std::vector<Host> hosts;
    {
        std::ifstream in(hostsPath, std::ios::binary);
        for (std::string line; std::getline(in, line);) {
            const auto field = [&](const char* key) {
                const std::string k = std::string("\"") + key + "\":\"";
                const std::size_t at = line.find(k);
                if (at == std::string::npos)
                    return std::string();
                const std::size_t from = at + k.size();
                return line.substr(from, line.find('"', from) - from);
            };
            Host h;
            h.tier = field("tier");
            h.host = field("host");
            if (!h.host.empty() && (only == nullptr || h.host.find(only) != std::string::npos))
                hosts.push_back(std::move(h));
        }
    }
    REQUIRE_FALSE(hosts.empty());
    std::printf("[corn-g5] %zu hosts\n", hosts.size());
    CornFlipbookTextures textures(*files);
    const corn_fit::ReadFn read = [&](const std::string& p) { return files->ReadFile(p); };
    const auto exportOne = [&](Host& h) {
        const auto start = std::chrono::steady_clock::now();
        const std::optional<std::vector<u8>> bytes = files->ReadFile(h.host);
        if (!bytes || bytes->empty()) {
            h.error = "the model does not read";
            return;
        }
        mdx::Parser parser(mdx::Parser::UpgradeMode::PreserveOriginal);
        io::MdxModelAdapter adapter(parser.parse(std::span<const u8>(*bytes)));
        const std::string stem = std::filesystem::path(h.host).stem().string();
        M3ExportRequest request;
        request.subject = {&adapter, files, std::filesystem::path(stem + ".m3"), stem};
        request.options.convertCornEffects = true;
        request.checkOnly = true;
        const M3ExportReport report = ExportModelAsM3(request);
        h.seconds = std::chrono::duration<f64>(std::chrono::steady_clock::now() - start).count();
        h.ok = report.ok;
        h.error = report.error;
        h.drawn = report.cornDrawn;
        h.crossed = report.cornCrossed;
        h.records = report.cornRecords;
        h.checks = report.checks;
        h.losses = report.cornLosses;
        if (!flipbooks || !report.ok || report.cornCrossed == 0)
            return;
        // The same crossing with life flipbooks kept, under the model's budget.
        auto imported = wem::MdxConverter{}.fromMdx(adapter.SourceModel());
        if (!imported.ok())
            return;
        wem::Document document = std::move(*imported.value);
        wem::Diagnostics prepared;
        cross::PrepareWc3Effects(document, prepared, true);
        io::M3ExportOptions options;
        options.profile = wem::ProfileId::Sc2;
        options.effectNodeBones = true;
        options.warcraftEmitters = cross::Wc3EmitterOptions{};
        corn_fit::CornFlipbooks kept;
        kept.bake = true;
        kept.size = [&](const std::string& p) { return textures.Size(p); };
        options.crossCorn = [&](wem::Document& staged, wem::Diagnostics& out) {
            return corn_fit::CrossCorn(staged, read, out, {}, nullptr,
                                       corn_fit::TrailSpeedOf(read, stem), {},
                                       corn_fit::WeatherOf(read, stem), &kept);
        };
        if (io::ConvertWemToM3(document, options).ok()) {
            h.flipbookBytes = kept.bytes;
            h.flipbookCount = kept.made.size();
        }
    };
    // This thread pumps the provider while the others export: a read off the
    // pump thread waits for it to (the viewer's host thread does).
    files->Pump();
    // A tier at a time: the provider reads through one.
    for (const auto& [tier, label] :
         {std::pair{Wc3ArtTier::Classic, "sd"}, std::pair{Wc3ArtTier::Reforged, "hd"},
          std::pair{Wc3ArtTier::Definitive, "de"}}) {
        std::vector<Host*> mine;
        for (Host& h : hosts)
            if (h.tier == label)
                mine.push_back(&h);
        files->SetArtTier(tier);
        std::atomic<std::size_t> next{0}, done{0};
        std::vector<std::thread> pool;
        for (unsigned t = 0; t < threads; ++t)
            pool.emplace_back([&] {
                for (std::size_t i = next++; i < mine.size(); i = next++) {
                    exportOne(*mine[i]);
                    if (const std::size_t d = ++done; d % 100 == 0)
                        std::printf("[corn-g5]   %s: %zu of %zu\n", label, d, mine.size());
                }
            });
        while (done < mine.size()) {
            files->Pump();
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        for (std::thread& t : pool)
            t.join();
    }
    files->SetArtTier(Wc3ArtTier::Definitive);

    u32 failed = 0, whole = 0, part = 0, none = 0, drawsNothing = 0, keeping = 0;
    std::vector<std::pair<f64, std::string>> seconds;
    std::vector<u64> bytes;
    std::map<std::string, std::set<std::string>> rules;
    struct Seen {
        std::string topic;
        bool stops = false;
        std::set<std::string> hosts, layers;
    };
    std::map<std::string, Seen> losses;
    for (const Host& h : hosts) {
        const std::string name = h.tier + ":" + h.host;
        if (!h.ok) {
            ++failed;
            std::printf("[corn-g5] FAIL %s: %s\n", name.c_str(), h.error.c_str());
            continue;
        }
        seconds.emplace_back(h.seconds, name);
        if (h.drawn == 0)
            ++drawsNothing;
        else if (h.crossed == h.drawn)
            ++whole;
        else if (h.crossed > 0)
            ++part;
        else
            ++none;
        for (const std::string& c : h.checks)
            rules[c.substr(0, c.find(':'))].insert(name);
        for (const corn_fit::CornLoss& l : h.losses) {
            Seen& s = losses[l.loss];
            s.topic = l.topic;
            s.stops = s.stops || l.stops;
            s.hosts.insert(name);
            for (const std::string& layer : l.layers)
                s.layers.insert(h.tier + " " + layer);
        }
        if (h.flipbookCount > 0) {
            ++keeping;
            bytes.push_back(h.flipbookBytes);
        }
    }
    const u32 converted = static_cast<u32>(hosts.size()) - failed;
    const u32 drawing = converted - drawsNothing;
    std::printf("[corn-g5] hosts %zu: converted %u, failed %u\n", hosts.size(), converted, failed);
    std::printf("[corn-g5]   drawing %u: every drawn layer crosses %u (%.1f%%), some %u, none %u; "
                "drawing nothing %u\n",
                drawing, whole, 100.0 * whole / std::max(1u, drawing), part, none, drawsNothing);
    if (!seconds.empty()) {
        std::sort(seconds.begin(), seconds.end());
        std::printf("[corn-g5]   seconds a host: median %.2f, slowest %.2f (%s)\n",
                    seconds[seconds.size() / 2].first, seconds.back().first,
                    seconds.back().second.c_str());
    }
    std::size_t broken = 0;
    for (const auto& [rule, on] : rules)
        broken += on.size();
    std::printf("[corn-g5] the game editor's rules broken: %zu time(s)\n", broken);
    for (const auto& [rule, on] : rules)
        std::printf("[corn-g5]   %5zu hosts  %s (first %s)\n", on.size(), rule.c_str(),
                    on.begin()->c_str());
    std::vector<std::pair<std::size_t, std::string>> byLayers;
    for (const auto& [loss, s] : losses)
        byLayers.emplace_back(s.layers.size(), loss);
    std::sort(byLayers.rbegin(), byLayers.rend());
    std::printf(
        "[corn-g5] losses: %zu, said on layers of the hosts' effects (a tier's effect once)\n",
        losses.size());
    for (std::size_t i = 0; i < byLayers.size() && i < 80; ++i) {
        const Seen& s = losses[byLayers[i].second];
        std::printf("[corn-g5]   %s %5zu layers %5zu hosts  %s\n", s.stops ? "stops" : "loses",
                    s.layers.size(), s.hosts.size(), byLayers[i].second.c_str());
    }
    if (flipbooks) {
        std::sort(bytes.begin(), bytes.end());
        u64 total = 0;
        for (const u64 b : bytes)
            total += b;
        std::printf(
            "[corn-g5] life flipbooks on: %u hosts keep some; bytes a model: median %llu, most "
            "%llu; %llu in all\n",
            keeping, static_cast<unsigned long long>(bytes.empty() ? 0 : bytes[bytes.size() / 2]),
            static_cast<unsigned long long>(bytes.empty() ? 0 : bytes.back()),
            static_cast<unsigned long long>(total));
    } else {
        std::printf("[corn-g5] life flipbooks: off as exported (corn_fit::kFlipbooksOn), no "
                    "texture written\n");
    }
    if (const char* out = std::getenv("WDX_TEST_CORN_G5_OUT"))
        if (std::FILE* f = std::fopen(out, "wb")) {
            for (const Host& h : hosts) {
                std::fprintf(f, "%s\t%s\t%s\t%.3f\t%d\t%d\t%d\t%zu\t%zu\t%llu\t%s\n",
                             h.tier.c_str(), h.host.c_str(), h.ok ? "ok" : "FAIL", h.seconds,
                             h.drawn, h.crossed, h.records, h.checks.size(), h.flipbookCount,
                             static_cast<unsigned long long>(h.flipbookBytes), h.error.c_str());
                for (const std::string& c : h.checks)
                    std::fprintf(f, "\tcheck\t%s\n", c.c_str());
            }
            std::fclose(f);
        }
    if (const char* out = std::getenv("WDX_TEST_CORN_G5_LOSSES"))
        if (std::FILE* f = std::fopen(out, "wb")) {
            for (const auto& [loss, s] : losses) {
                std::fprintf(f, "%s\t%zu\t%zu\t%s\n", s.stops ? "stops" : "loses", s.layers.size(),
                             s.hosts.size(), loss.c_str());
                for (const std::string& layer : s.layers)
                    std::fprintf(f, "\t%s\n", layer.c_str());
            }
            std::fclose(f);
        }
    CHECK(failed == 0);
}

TEST_CASE("corn_sc2: a ribbon laid off its emitter crosses as a RIB_", "[cornsc2][casc]") {
    // The searing arrow's trail (Definitive) lays a point every 0.192 units
    // its missile flies, each living 0.8 s, its half width falling to 0 over
    // its life (after a ramp over the effect's first 0.3 s), U along the
    // strip its age; two ribbon renderers draw it, a wide strip and a thin
    // one (D§13). Each becomes a world-space RIB_ laid by time: the points'
    // life, width and colour over their age, and as many divisions as the
    // flight at the trail's speed lays points over a life. Flown in both
    // runtimes, the strip is as long and as wide; its colour, three keys, is
    // within the ceiling the user accepted (2026-11-16).
    std::string skip;
    const std::vector<u8> pkb =
        FromStorage("abilities/weapons/searingarrow/searingarrowmissile.pkb", skip);
    if (!skip.empty())
        SKIP(skip);
    const corn_read::ReadResult read = corn_read::ReadEffect(pkb);
    REQUIRE(read.model);
    corn_fit::FitOptions options;
    corn_fit::ClipPlay death;
    death.seconds = 30.0f;
    death.on = death.starts = false;
    death.stops = true;
    options.clips = {{30.0f}, death};
    options.trail.nominal = options.trail.slowest = options.trail.fastest = 100.0 * kFly;
    const corn_fit::EffectFit fit = corn_fit::FitEffect(*read.model, options);
    constexpr const char* kTrail = "FlareShotTrail2";
    std::string lines;
    for (const corn_fit::LedgerLine& l : fit.ledger)
        if (l.layer == kTrail)
            lines += '\n' + l.what;
    INFO(lines);
    const corn_fit::LayerFit* trail = nullptr;
    for (const corn_fit::LayerFit& lf : fit.layers)
        if (lf.layer == kTrail)
            trail = &lf;
    REQUIRE(trail != nullptr);
    CHECK(trail->particles.empty());
    REQUIRE(trail->strips.size() == 2);
    cross::Sc2CornCrossing crossing;
    for (const corn_fit::LayerFit::Strip& strip : trail->strips) {
        cross::Sc2ParticleSpec spec = strip.record;
        corn_fit::KeyBirths(spec, strip.births, options.clips);
        std::string why;
        std::optional<cross::Sc2RibbonSpec> ribbon = corn_fit::RibbonOf(spec, why, [](std::string) {});
        INFO(why << "; births " << strip.births.rate << " a second, squirts "
                  << strip.births.squirts.size());
        REQUIRE(ribbon);
        const m3::RibbonEmitter& r = ribbon->record;
        CHECK(std::abs(r.lifetime.initValue - 0.8f) < 1e-3f);
        CHECK((r.additionalFlags & m3::RibbonAdditionalFlag::WorldSpace) ==
              m3::RibbonAdditionalFlag::WorldSpace);
        // A point every 0.192 units at the trail's 3 units a second, over 0.8 s.
        CHECK(std::abs(r.divisions - 0.8f * 3.0f / 0.192f) <= 0.5f);
        // It stops laying as the Death stops the effect.
        CHECK(r.active.animId != 0);
        crossing.ribbons.push_back(std::move(*ribbon));
    }
    const std::vector<u8> m3bytes = ExportHost(SkeletonHost(true), [&](const wem::Document& staged) {
        std::vector<cross::Sc2CornCrossing> out;
        for (u32 n = 0; n < staged.models[0].nodes.size(); ++n)
            if (staged.models[0].nodes.nodes[n].kind == wem::NodeKind::Wc3CornEmitter) {
                cross::Sc2CornCrossing c = crossing;
                c.node = n;
                out.push_back(std::move(c));
            }
        return out;
    });
    const std::optional<er::Recording> source = RecordSource(pkb, 1), again = RecordSource(pkb, 101),
                                       exported = RecordExport(m3bytes, 1);
    REQUIRE(source);
    REQUIRE(again);
    REQUIRE(exported);
    REQUIRE(exported->layers.size() == 2);
    std::size_t a = 0;
    while (a < read.model->layers.size() && read.model->layers[a].name != kTrail)
        ++a;
    REQUIRE(a < source->layers.size());
    const bool additive = trail->strips.front().record.look.blend == m3::BlendMode::AlphaAdd;
    const auto metrics =
        LayerMetrics(*source, a, MergedLayers(*exported, {0}), true, additive, false, false, true);
    const auto floors =
        LayerMetrics(*source, a, MergedLayers(*again, {a}), false, additive, false, false, true);
    REQUIRE(metrics.count("strip length") == 1);
    for (const auto& [name, value] : metrics) {
        const auto f = floors.find(name);
        const er::Verdict v =
            er::Judge(value.first, value.second, f == floors.end() ? -1.0 : f->second.first);
        INFO(name << " " << v.distance << " / " << v.threshold << " (floor " << v.floor << ")");
        if (name.rfind("colour", 0) == 0)
            CHECK(v.distance <= 0.15);
        else
            CHECK(v.pass);
    }
}

TEST_CASE("corn_sc2: strips laid by heads that draw nothing ride their keyed bones", "[cornsc2][casc]") {
    // The arcane portal's heads draw nothing and never die (D§12.3): L3 and L5
    // circle the ring 1.26 out at 120°/s either way, L12's two at 180°/s, each
    // laying a strip as it goes. Each head is baked as a bone keyed over a
    // global loop, and each strip rides it as a RIB_. Recorded in both
    // runtimes, the strips are as long, at the same height, as the source's.
    std::string skip;
    const std::vector<u8> pkb =
        FromStorage("doodads/cinematic/arcaneportal/arcaneportalblue.pkb", skip, Wc3ArtTier::Classic);
    if (!skip.empty())
        SKIP(skip);
    const corn_read::ReadResult read = corn_read::ReadEffect(pkb);
    REQUIRE(read.model);
    corn_fit::FitOptions options;
    corn_fit::ClipPlay death;
    death.seconds = 30.0f;
    death.on = death.starts = false;
    death.stops = true;
    options.clips = {{30.0f}, death};
    options.trail.nominal = options.trail.slowest = options.trail.fastest = 100.0 * kFly;
    const corn_fit::EffectFit fit = corn_fit::FitEffect(*read.model, options);
    std::map<std::string, std::size_t> heads;
    for (const corn_fit::LayerFit& h : fit.heads) {
        heads[h.layer] = h.sprites.size();
        for (const cross::Sc2BakedSprite& s : h.sprites) {
            CHECK_FALSE(s.draws);
            CHECK(s.position.keys.size() > 1);
        }
    }
    std::string counted;
    for (const auto& [name, n] : heads)
        counted += name + " " + std::to_string(n) + "; ";
    INFO(counted);
    // A sprite per place a head hands, a place per strip it lays: L3's and
    // L5's one head two each, L12's two heads two each.
    CHECK(heads == std::map<std::string, std::size_t>{{"L12", 4}, {"L3", 2}, {"L5", 2}});
    // The node as CrossCorn assembles it: the heads' sprites, each strip on
    // the heads that lay it.
    cross::Sc2CornCrossing crossing;
    std::map<std::string, std::size_t> first;
    for (const corn_fit::LayerFit& h : fit.heads) {
        first[h.layer] = crossing.sprites.size();
        crossing.sprites.insert(crossing.sprites.end(), h.sprites.begin(), h.sprites.end());
    }
    std::map<std::string, std::vector<std::size_t>> laid;
    for (const corn_fit::LayerFit& lf : fit.layers)
        for (const corn_fit::LayerFit::Ride& ride : lf.riding) {
            REQUIRE(first.count(ride.layer) == 1);
            for (std::size_t k = 0; k < lf.strips.size() && k < ride.strips.size(); ++k) {
                cross::Sc2ParticleSpec spec = lf.strips[k].record;
                corn_fit::KeyBirths(spec, ride.strips[k], options.clips);
                std::string why;
                std::optional<cross::Sc2RibbonSpec> ribbon = corn_fit::RibbonOf(spec, why, [](std::string) {});
                INFO(lf.layer << ": " << why);
                REQUIRE(ribbon);
                CHECK((ribbon->record.additionalFlags & m3::RibbonAdditionalFlag::WorldSpace) ==
                      m3::RibbonAdditionalFlag::WorldSpace);
                crossing.sprites[first[ride.layer] + ride.sprite].ribbons.push_back(std::move(*ribbon));
                laid[lf.layer].push_back(first[ride.layer] + ride.sprite);
            }
        }
    REQUIRE(laid.size() == 3);
    for (const auto& [layer, sprites] : laid)
        CHECK(sprites.size() == 2);
    const std::vector<u8> m3bytes = ExportHost(SkeletonHost(true), [&](const wem::Document& staged) {
        std::vector<cross::Sc2CornCrossing> out;
        for (u32 n = 0; n < staged.models[0].nodes.size(); ++n)
            if (staged.models[0].nodes.nodes[n].kind == wem::NodeKind::Wc3CornEmitter) {
                cross::Sc2CornCrossing c = crossing;
                c.node = n;
                out.push_back(std::move(c));
            }
        return out;
    });
    const std::optional<er::Recording> source = RecordSource(pkb, 1), again = RecordSource(pkb, 101),
                                       exported = RecordExport(m3bytes, 1);
    REQUIRE(source);
    REQUIRE(again);
    REQUIRE(exported);
    // The written RIB_ go sprite by sprite, as the sprites were filled.
    std::vector<std::pair<std::size_t, std::string>> order;
    for (const auto& [layer, sprites] : laid)
        for (const std::size_t s : sprites)
            order.emplace_back(s, layer);
    std::stable_sort(order.begin(), order.end(),
                     [](const auto& x, const auto& y) { return x.first < y.first; });
    REQUIRE(exported->layers.size() == order.size());
    for (const auto& [layer, sprites] : laid) {
        std::vector<std::size_t> mine;
        for (std::size_t r = 0; r < order.size(); ++r)
            if (order[r].second == layer)
                mine.push_back(r);
        std::size_t a = 0;
        while (a < read.model->layers.size() && read.model->layers[a].name != layer)
            ++a;
        REQUIRE(a < source->layers.size());
        const auto metrics =
            LayerMetrics(*source, a, MergedLayers(*exported, mine), true, true, false, false, true);
        const auto floors =
            LayerMetrics(*source, a, MergedLayers(*again, {a}), false, true, false, false, true);
        for (const std::string name : {"strip length", "rise", "size", "lifetime KS"}) {
            const auto m = metrics.find(name);
            if (m == metrics.end())
                continue;
            const auto f = floors.find(name);
            const er::Verdict v =
                er::Judge(m->second.first, m->second.second, f == floors.end() ? -1.0 : f->second.first);
            INFO(layer << " " << name << " " << v.distance << " / " << v.threshold << " (floor " << v.floor
                       << ")");
            CHECK(v.pass);
        }
        // Where its heads are, which length and rise alone do not see (a
        // turn about z puts them over 1 apart): each strip's newest point off
        // the emitter, every half second, the source's nearest the export's
        // within a third of the ring's 1.26, as each side's newest point
        // trails its head by up to a point's spacing (0.25 for L12's).
        const auto headsOf = [](const er::Recording& r, std::size_t l, std::size_t f, f64 pivot) {
            std::map<std::pair<u64, u64>, const er::Particle*> newest;
            for (const er::Particle& p : r.frames[f].layers[l].particles) {
                const auto key = std::pair{p.parent, p.id >> 40};
                if (newest.count(key) == 0 || p.lifeRatio < newest[key]->lifeRatio)
                    newest[key] = &p;
            }
            std::vector<std::array<f64, 3>> out;
            for (const auto& [key, p] : newest)
                out.push_back({(*p)[er::Stream::Position][0] - r.frames[f].emitter[0][3],
                               (*p)[er::Stream::Position][1] - r.frames[f].emitter[1][3],
                               (*p)[er::Stream::Position][2] - r.frames[f].emitter[2][3] - pivot});
            return out;
        };
        const er::Recording merged = MergedLayers(*exported, mine);
        f64 worst = 0.0;
        for (std::size_t f = 30; f < source->frames.size() && f < merged.frames.size(); f += 15) {
            const auto ours = headsOf(merged, 0, f, kPivotZ);
            for (const auto& s : headsOf(*source, a, f, 0.0)) {
                f64 nearest = 1e9;
                for (const auto& e : ours)
                    nearest = std::min(nearest, std::hypot(s[0] - e[0], s[1] - e[1], s[2] - e[2]));
                worst = std::max(worst, nearest);
            }
        }
        INFO(layer << " heads off by " << worst);
        CHECK(worst <= 0.42);
    }
}

// The DE Necropolis's ghosts (D§13, D§14.2): two heads that draw nothing
// circle its base for sixteen seconds, each laying a strip whose points a
// turbulence drifts a little. Nothing launches a strip's points, so that
// drift crosses as the RIB_'s own noise, where it used to stop the strip. The
// heads are born again every 30 s (every third of a spawner's children, at
// 0.1 a second, kicks them): each is a loop of 30 s, its strip laid for its
// 16 s life, under whatever clip plays, not one life squeezed into a clip.
// Its texture is turned (RotateTexture), so it lies along the strip unturned.
TEST_CASE("corn_sc2: strips whose points drift cross with the strip's noise, every 30 s",
          "[cornsc2][casc]") {
    std::string skip;
    const std::vector<u8> pkb =
        FromStorage("buildings/undead/necropolis/necropolis_spirit.pkb", skip);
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
    CHECK(ledger.find(": not carried") == std::string::npos);
    const renderer::sc2::NoiseTable& table = renderer::sc2::GlobalNoiseTable();
    for (const char* name : {"GhostTrailBW", "GhostTrailBW2"}) {
        const corn_fit::LayerFit* layer = nullptr;
        for (const corn_fit::LayerFit& l : fit.layers)
            if (l.layer == name)
                layer = &l;
        INFO(name);
        REQUIRE(layer != nullptr);
        REQUIRE(layer->strips.size() == 1);
        REQUIRE(layer->riding.size() == 1);
        const cross::Sc2ParticleSpec& spec = layer->strips.front().record;
        const m3::ParticleEmitter& particle = spec.record;
        REQUIRE(particle.noiseAmplitude > 0.0f);
        std::string why, said;
        const std::optional<cross::Sc2RibbonSpec> ribbon =
            corn_fit::RibbonOf(spec, why, [&](std::string line) { said += line + "; "; });
        INFO(why);
        REQUIRE(ribbon);
        CHECK(said.find("as the strip's noise") != std::string::npos);
        const m3::RibbonEmitter& strip = ribbon->record;
        const f32 life = particle.lifetime.initValue;
        REQUIRE(life > 0.0f);
        // A strip reads the table at its points' age over their life and on
        // its own clock in seconds; a particle at its seconds lived and its
        // age over its life.
        CHECK(std::abs(strip.noiseFrequency - particle.noiseFrequency * life) <=
              1e-5f * (1.0f + strip.noiseFrequency));
        CHECK(std::abs(strip.noiseCoherence * life - particle.noiseCoherence) <=
              1e-5f * (1.0f + particle.noiseCoherence));
        CHECK(strip.noiseEdge == particle.noiseEdge);
        REQUIRE(strip.noiseAmplitude > 0.0f);
        // As each runtime samples it, a point stands as far off its place
        // over its life (root mean square, over births the fit did not use).
        f64 asParticle = 0.0, asStrip = 0.0;
        for (int m = 0; m < 240; ++m) {
            const f64 born = 0.37 + 0.754877666 * m;
            for (int k = 1; k <= 24; ++k) {
                const f32 age = static_cast<f32>(k) / 24.0f;
                const f32 ramp = age < particle.noiseEdge ? age / particle.noiseEdge : 1.0f;
                f32 rows[3];
                table.Sample(age * life * particle.noiseFrequency,
                             age * particle.noiseCoherence +
                                 particle.noiseCoherence *
                                     static_cast<f32>(born - std::floor(born)),
                             rows);
                asParticle += std::pow(particle.noiseAmplitude * ramp, 2.0) *
                              (f64(rows[0]) * rows[0] + f64(rows[1]) * rows[1] +
                               f64(rows[2]) * rows[2]);
                const auto off = renderer::ribbon::sc2::NoiseDisplacement(
                    age, static_cast<f32>((born + age) * life), strip.noiseAmplitude,
                    strip.noiseFrequency, strip.noiseCoherence, strip.noiseEdge, false);
                asStrip += f64(off.x) * off.x + f64(off.y) * off.y + f64(off.z) * off.z;
            }
        }
        INFO("a point drifts " << std::sqrt(asParticle) << " as a particle, " << std::sqrt(asStrip)
                               << " on the strip (summed)");
        REQUIRE(asParticle > 0.0);
        CHECK(std::abs(std::sqrt(asStrip / asParticle) - 1.0) <= 0.15);
        // Points that fly are still no strip's.
        cross::Sc2ParticleSpec flown = spec;
        flown.record.gravity = 1.0f;
        CHECK_FALSE(corn_fit::RibbonOf(flown, why, [](std::string) {}));
        CHECK(why == "ribbon: its points move once laid");
    }

    // On a host whose guide turns the effect on in a looping clip alone.
    mdx::Model model = SkeletonHost();
    model.sequences.clear();
    const auto sequence = [&](const char* name, u32 start, u32 end, bool once) {
        mdx::Sequence s;
        s.name = name;
        s.intervalStart = start;
        s.intervalEnd = end;
        if (once)
            s.flags = mdx::Sequence::Flag::NonLooping;
        model.sequences.push_back(s);
    };
    sequence("Stand", 0, 2000, false);
    sequence("Stand Work", 3000, 9667, false);
    sequence("Death", 10000, 11000, true);
    model.cornEmitters[0].animVisibilityGuide = "Always=off, Stand Work=on";
    wem::MdxConverter converter;
    auto imported = converter.fromMdx(model);
    REQUIRE(imported.ok());
    wem::Document document = std::move(*imported.value);
    wem::Diagnostics diagnostics;
    const std::vector<cross::Sc2CornCrossing> crossed = corn_fit::CrossCorn(
        document, [&](const std::string&) { return std::optional<std::vector<u8>>(pkb); },
        diagnostics);
    REQUIRE(crossed.size() == 1);
    u32 stand = wem::kInvalidIndex, work = wem::kInvalidIndex;
    for (u32 c = 0; c < document.clips.size(); ++c) {
        if (document.clips[c].name == "Stand")
            stand = c;
        if (document.clips[c].name == "Stand Work")
            work = c;
    }
    REQUIRE(stand != wem::kInvalidIndex);
    REQUIRE(work != wem::kInvalidIndex);
    CHECK(document.clips[work].looping);
    // Whether @p ribbon lays @p at seconds into @p clip.
    const auto lays = [](const cross::Sc2RibbonSpec& ribbon, u32 clip, f32 at) {
        f32 on = ribbon.record.active.initValue != 0 ? 1.0f : 0.0f;
        if (ribbon.record.active.animId == 0)
            return on > 0.0f;
        for (const auto& [c, track] : ribbon.keys.at(ribbon.record.active.animId - 1))
            if (c == clip)
                for (std::size_t i = 0; i < track.times.size(); ++i)
                    if (track.times[i] <= at + 1e-4f)
                        std::memcpy(&on, track.values.data() + i * sizeof on, sizeof on);
        return on > 0.0f;
    };
    u32 strips = 0;
    for (const cross::Sc2BakedSprite& sprite : crossed.front().sprites) {
        if (sprite.ribbons.empty())
            continue;
        CHECK_FALSE(sprite.draws);
        // Its head's way on a loop of 30 s, not keyed per clip.
        CHECK(sprite.path.empty());
        CHECK(std::abs(sprite.position.period - 30.0f) < 0.05f);
        CHECK(sprite.position.keys.size() > 2);
        // Laid as the head lives, 16 s from its birth at the start, and not
        // on the step its bone flies back to its birth in.
        const auto laysAt = [&](f32 at) {
            const std::vector<f32>& keys = sprite.lays.keys;
            REQUIRE(sprite.lays.period > 0.0f);
            REQUIRE_FALSE(keys.empty());
            const std::size_t k =
                static_cast<std::size_t>(at / sprite.lays.period * static_cast<f32>(keys.size()));
            return keys[k % keys.size()] != 0.0f;
        };
        CHECK(std::abs(sprite.lays.period - 30.0f) < 0.05f);
        CHECK_FALSE(laysAt(0.0f));
        CHECK(laysAt(1.0f));
        CHECK(laysAt(15.5f));
        CHECK_FALSE(laysAt(16.5f));
        CHECK_FALSE(laysAt(29.0f));
        for (const cross::Sc2RibbonSpec& ribbon : sprite.ribbons) {
            ++strips;
            CHECK(ribbon.record.noiseAmplitude > 0.0f);
            // On where the guide has the effect on, its lap and all.
            CHECK(lays(ribbon, work, 1.0f));
            CHECK(lays(ribbon, work, 6.0f));
            CHECK_FALSE(lays(ribbon, stand, 1.0f));
            // The renderer turns its texture (RotateTexture): its V runs
            // along the strip from its tail, StarCraft II's from its head.
            CHECK(ribbon.textureTurns == 2);
        }
    }
    CHECK(strips == 2);
    // Its heads' births are no longer what the effect does once.
    bool laps = false;
    for (const wem::Diagnostic& line : diagnostics.all())
        laps = laps || line.message.find("plays on every lap of 'Stand Work'") != std::string::npos;
    CHECK_FALSE(laps);
}

TEST_CASE("corn_sc2: what a relay passes on of a falling star's kicks is laid behind it",
          "[cornsc2][casc]") {
    // Starfall's star (L5, which draws nothing) falls ten units in its second,
    // kicking a trail as it goes; every fifth kick spawns L22, which draws
    // nothing and, as it is born, passes the kick's place on to FlareBW2
    // (P3.3). The star is born once and falls one way: a bone keyed per clip
    // over its fall (D§12.3), and FlareBW2 rides it in the world at a fifth
    // of its kicks while it lives, so each puff is born down the fall where
    // the star is; read as bursts of its own, they stood near the fall's top.
    std::string skip;
    const std::vector<u8> pkb = FromStorage("abilities/spells/nightelf/starfall/starfalltarget.pkb",
                                            skip, Wc3ArtTier::Reforged);
    if (!skip.empty())
        SKIP(skip);
    const corn_read::ReadResult read = corn_read::ReadEffect(pkb);
    REQUIRE(read.model);
    const auto layerNamed = [&](const std::string& name) {
        for (std::size_t l = 0; l < read.model->layers.size(); ++l)
            if (read.model->layers[l].name == name)
                return l;
        FAIL("no layer " << name);
        return std::size_t{0};
    };
    corn_fit::FitOptions options;
    corn_fit::ClipPlay death;
    death.seconds = 30.0f;
    death.on = death.starts = false;
    death.stops = true;
    options.clips = {{30.0f}, death};
    options.trail.nominal = options.trail.slowest = options.trail.fastest = 100.0 * kFly;
    const corn_fit::EffectFit fit = corn_fit::FitEffect(*read.model, options);
    const corn_fit::LayerFit* puffs = nullptr;
    for (const corn_fit::LayerFit& lf : fit.layers)
        if (lf.layer == "FlareBW2")
            puffs = &lf;
    REQUIRE(puffs != nullptr);
    std::string said;
    for (const corn_fit::LedgerLine& line : fit.ledger)
        if (line.layer == "FlareBW2")
            said += line.what + "\n";
    INFO(said);
    CHECK(said.find("through L22") != std::string::npos);
    // The star's bone, and the puffs riding it: laid while it lives, their
    // records' rates a fifth of its kicks between them.
    const corn_fit::LayerFit* star = nullptr;
    for (const corn_fit::LayerFit& lf : fit.heads)
        if (lf.layer == "L5")
            star = &lf;
    REQUIRE(star != nullptr);
    REQUIRE(star->sprites.size() == 1);
    REQUIRE(star->lives.size() == 1);
    REQUIRE(puffs->riding.size() == 1);
    const corn_fit::LayerFit::Ride& ride = puffs->riding.front();
    CHECK(ride.layer == "L5");
    cross::Sc2CornCrossing crossing;
    crossing.sprites.push_back(star->sprites.front());
    corn_fit::KeyLife(crossing.sprites.front(), star->lives.front(), options.clips);
    std::vector<std::size_t> drawn;
    f32 rate = 0.0f;
    for (std::size_t k = 0; k < puffs->particles.size(); ++k) {
        cross::Sc2ParticleSpec spec = puffs->particles[k];
        REQUIRE(k < ride.births.size());
        rate += ride.births[k].rate;
        CHECK(ride.births[k].lasts > 0.9);
        corn_fit::KeyBirths(spec, ride.births[k], options.clips);
        crossing.sprites.front().riders.push_back(std::move(spec));
        drawn.push_back(k);
    }
    REQUIRE_FALSE(drawn.empty());
    CHECK(rate > 25.0f);
    CHECK(rate < 45.0f);
    const std::vector<u8> m3bytes = ExportHost(SkeletonHost(true), [&](const wem::Document& staged) {
        std::vector<cross::Sc2CornCrossing> out;
        for (u32 n = 0; n < staged.models[0].nodes.size(); ++n)
            if (staged.models[0].nodes.nodes[n].kind == wem::NodeKind::Wc3CornEmitter) {
                cross::Sc2CornCrossing c = crossing;
                c.node = n;
                out.push_back(std::move(c));
            }
        return out;
    });
    const std::optional<er::Recording> source = RecordSource(pkb, 1);
    const std::optional<er::Recording> exported = RecordExport(m3bytes, 1);
    REQUIRE(source);
    REQUIRE(exported);
    REQUIRE(exported->layers.size() == drawn.size());
    // Each puff's height over the emitter as it first shows, sorted (the
    // StarCraft II recorder's emitter is the model, kPivotZ below the node).
    // The star itself has no place of its own to record: it is what it hands.
    const auto heights = [](const er::Recording& r, const std::vector<std::size_t>& of, f64 pivot) {
        std::vector<f64> out;
        std::set<std::pair<std::size_t, u64>> seen;
        for (const er::Frame& f : r.frames)
            for (const std::size_t k : of)
                for (const er::Particle& p : f.layers.at(k).particles)
                    if (seen.insert({k, p.id}).second)
                        out.push_back(p[er::Stream::Position][2] - f.emitter[2][3] - pivot);
        std::sort(out.begin(), out.end());
        return out;
    };
    const auto quantile = [](const std::vector<f64>& v, f64 q) {
        return v.empty() ? std::numeric_limits<f64>::quiet_NaN()
                         : v[std::min(v.size() - 1, static_cast<std::size_t>(q * v.size()))];
    };
    const std::vector<f64> ran = heights(*source, {layerNamed("FlareBW2")}, 0.0);
    const std::vector<f64> shown = heights(*exported, drawn, kPivotZ);
    INFO("the runtime lays " << ran.size() << " puffs at heights " << quantile(ran, 0.25) << " / "
                             << quantile(ran, 0.5) << " / " << quantile(ran, 0.75)
                             << " (quartiles); the export " << shown.size() << " at "
                             << quantile(shown, 0.25) << " / " << quantile(shown, 0.5) << " / "
                             << quantile(shown, 0.75));
    REQUIRE(ran.size() >= 10);
    CHECK(static_cast<f64>(shown.size()) >= 0.8 * static_cast<f64>(ran.size()));
    CHECK(static_cast<f64>(shown.size()) <= 1.2 * static_cast<f64>(ran.size()));
    // Down the ten-unit fall as the source's, each quartile within a tenth of
    // it; read as bursts of their own they stood near its top (9.2 on average).
    for (const f64 q : {0.25, 0.5, 0.75})
        CHECK(std::abs(quantile(shown, q) - quantile(ran, q)) <= 1.0);
}

namespace {

// Lightning Shield's orbs (L2, L3, L4) draw nothing and circle the emitter
// 0.75 out, 0.6 up, in the world's axes; each files its place in a spatial
// layer under a key of its own. A share of @p orb's kicks spawns a relay,
// which draws nothing and passes the key on to @p sparksName, whose every
// step reads its orb's place by it (P3.3). The orbs are baked as heads, their
// places on children that undo the host's turn, and the sparks ride @p orb's
// in its space, so they go with it; read as a dropped query they stood at the
// emitter.
void CheckSparksOnTheirOrb(Wc3ArtTier tier, const std::string& sparksName, const std::string& orb) {
    std::string skip;
    const std::vector<u8> pkb =
        FromStorage("abilities/spells/orc/lightningshield/lightningshieldtarget.pkb", skip, tier);
    if (!skip.empty())
        SKIP(skip);
    const corn_read::ReadResult read = corn_read::ReadEffect(pkb);
    REQUIRE(read.model);
    corn_fit::FitOptions options;
    corn_fit::ClipPlay death;
    death.seconds = 30.0f;
    death.on = death.starts = false;
    death.stops = true;
    options.clips = {{30.0f}, death};
    options.trail.nominal = options.trail.slowest = options.trail.fastest = 100.0 * kFly;
    const corn_fit::EffectFit fit = corn_fit::FitEffect(*read.model, options);
    std::map<std::string, std::size_t> first;
    cross::Sc2CornCrossing crossing;
    for (const corn_fit::LayerFit& h : fit.heads) {
        first[h.layer] = crossing.sprites.size();
        for (const cross::Sc2BakedSprite& s : h.sprites) {
            CHECK_FALSE(s.draws);
            CHECK(s.worldAxes);
        }
        crossing.sprites.insert(crossing.sprites.end(), h.sprites.begin(), h.sprites.end());
    }
    CHECK(first.count("L2") == 1);
    CHECK(first.count("L3") == 1);
    CHECK(first.count("L4") == 1);
    const corn_fit::LayerFit* sparks = nullptr;
    for (const corn_fit::LayerFit& lf : fit.layers)
        if (lf.layer == sparksName)
            sparks = &lf;
    REQUIRE(sparks != nullptr);
    REQUIRE(sparks->riding.size() == 1);
    const corn_fit::LayerFit::Ride& ride = sparks->riding.front();
    CHECK(ride.layer == orb);
    REQUIRE(first.count(ride.layer) == 1);
    for (std::size_t k = 0; k < sparks->particles.size(); ++k) {
        cross::Sc2ParticleSpec spec = sparks->particles[k];
        CHECK((spec.record.additionalFlags & m3::ParticleAdditionalFlag::WorldSpace) ==
              m3::ParticleAdditionalFlag::None);
        if (k < ride.births.size())
            corn_fit::KeyBirths(spec, ride.births[k], options.clips);
        crossing.sprites[first[ride.layer] + ride.sprite].riders.push_back(std::move(spec));
    }
    const std::vector<u8> m3bytes = ExportHost(SkeletonHost(true), [&](const wem::Document& staged) {
        std::vector<cross::Sc2CornCrossing> out;
        for (u32 n = 0; n < staged.models[0].nodes.size(); ++n)
            if (staged.models[0].nodes.nodes[n].kind == wem::NodeKind::Wc3CornEmitter) {
                cross::Sc2CornCrossing c = crossing;
                c.node = n;
                out.push_back(std::move(c));
            }
        return out;
    });
    // Flown, not turned: a StarCraft II model's own facing turns every bone,
    // which only a node's keyed turn is undone of (ledgered).
    er::CornRecordOptions so;
    so.seed = 1;
    so.frames = kFrames;
    so.path.start = {0.0f, 0.0f, kPivotZ};
    so.path.velocity = {kFly, 0.0f, 0.0f};
    so.path.yaw = std::numbers::pi_v<f32> / 2.0f;
    er::Sc2RecordOptions eo;
    eo.seed = 1;
    eo.frames = kFrames;
    eo.path.velocity = {kFly, 0.0f, 0.0f};
    std::string error;
    const std::optional<er::Recording> source = er::RecordCorn(pkb, so, error);
    const std::optional<er::Recording> exported = er::RecordSc2(m3bytes, eo, error);
    INFO(error);
    REQUIRE(source);
    REQUIRE(exported);
    REQUIRE(exported->layers.size() == sparks->particles.size());
    std::size_t a = 0;
    while (a < read.model->layers.size() && read.model->layers[a].name != sparksName)
        ++a;
    REQUIRE(a < source->layers.size());
    std::vector<std::size_t> all(sparks->particles.size());
    std::iota(all.begin(), all.end(), std::size_t{0});
    const er::Recording merged = MergedLayers(*exported, all);
    // Each frame from the first second on, each source spark's distance to the
    // nearest exported one, off the emitter (the StarCraft II recorder's
    // emitter is the model, kPivotZ below the node).
    const auto at = [](const er::Recording& r, std::size_t l, std::size_t f, f64 pivot) {
        std::vector<std::array<f64, 3>> out;
        for (const er::Particle& p : r.frames[f].layers[l].particles) {
            const er::Lanes& v = p[er::Stream::Position];
            if (std::isfinite(v[0]) && std::isfinite(v[1]) && std::isfinite(v[2]))
                out.push_back({v[0] - r.frames[f].emitter[0][3], v[1] - r.frames[f].emitter[1][3],
                               v[2] - r.frames[f].emitter[2][3] - pivot});
        }
        return out;
    };
    std::vector<f64> apart;
    // And the mean of each source spark less its nearest exported one.
    std::array<f64, 3> off{};
    for (std::size_t f = 30; f < source->frames.size() && f < merged.frames.size(); ++f) {
        const auto ours = at(merged, 0, f, kPivotZ);
        if (ours.empty())
            continue;
        for (const auto& s : at(*source, a, f, 0.0)) {
            f64 nearest = std::numeric_limits<f64>::infinity();
            std::array<f64, 3> by{};
            for (const auto& e : ours)
                if (const f64 d = std::hypot(s[0] - e[0], s[1] - e[1], s[2] - e[2]); d < nearest) {
                    nearest = d;
                    by = {s[0] - e[0], s[1] - e[1], s[2] - e[2]};
                }
            apart.push_back(nearest);
            for (std::size_t l = 0; l < 3; ++l)
                off[l] += by[l];
        }
    }
    REQUIRE(apart.size() >= 50);
    for (f64& o : off)
        o /= static_cast<f64>(apart.size());
    std::sort(apart.begin(), apart.end());
    const f64 median = apart[apart.size() / 2], most = apart[apart.size() * 9 / 10];
    INFO(apart.size() << " sparks: the nearest exported one " << median << " off (median), " << most
                      << " (90th percentile), (" << off[0] << ", " << off[1] << ", " << off[2]
                      << ") on average");
    // Within a fifth of the orbit's 1.5 across, which a quarter turn of the
    // orbit or a spark left at the emitter (about 0.95 off) is not; Reforged's
    // orb's turbulence is dropped. The source's sparks trail the flying host
    // by the frame its spatial layer reads late (0.1 back, Definitive's whole
    // miss).
    CHECK(median <= 0.3);
    CHECK(most <= 0.5);
}

} // namespace

TEST_CASE("corn_sc2: sparks that find their orb in a spatial layer follow its keyed bone",
          "[cornsc2][casc]") {
    // Reforged's orbs hand their place as they kick.
    CheckSparksOnTheirOrb(Wc3ArtTier::Reforged, "ElecSparksBW2x2", "L4");
}

TEST_CASE("corn_sc2: sparks follow an orb baked from the place it files", "[cornsc2][casc]") {
    // Definitive's orbs keep no place and hand none, only the key: the bake
    // reads the place each files in the spatial layer, as the sparks find it
    // a frame later.
    CheckSparksOnTheirOrb(Wc3ArtTier::Definitive, "SparksBlue8x8", "L2");
}

TEST_CASE("corn_sc2: a quad baked in the world's axes circles where the source's does",
          "[cornsc2][casc]") {
    // The orb of slow's flare never dies and circles its emitter 0.17 out
    // once a second in the world's axes (the emitter's place plus a turned
    // offset). It bakes on a bone keyed over that second, which hangs on a
    // child undoing the host's turn, its keys brought into the effect's frame.
    // Recorded flown, not turned: kept in the effect's frame it ran a quarter
    // turn off (0.26).
    std::string skip;
    const std::vector<u8> pkb =
        FromStorage("abilities/spells/items/orbslow/orbslownew.pkb", skip, Wc3ArtTier::Reforged);
    if (!skip.empty())
        SKIP(skip);
    const corn_read::ReadResult read = corn_read::ReadEffect(pkb);
    REQUIRE(read.model);
    corn_fit::FitOptions options;
    options.clips = {{30.0f}};
    const corn_fit::EffectFit fit = corn_fit::FitEffect(*read.model, options);
    const corn_fit::LayerFit* flare = nullptr;
    for (const corn_fit::LayerFit& l : fit.layers)
        if (l.layer == "FlareSimple02BW")
            flare = &l;
    REQUIRE(flare != nullptr);
    REQUIRE_FALSE(flare->sprites.empty());
    for (const cross::Sc2BakedSprite& s : flare->sprites) {
        CHECK(s.worldAxes);
        CHECK(s.position.period > 0.0f);
    }
    // The bake as it was: in the effect's frame.
    const auto exportWith = [&](bool worldAxes) {
        std::vector<cross::Sc2BakedSprite> sprites = flare->sprites;
        for (cross::Sc2BakedSprite& s : sprites)
            if (!worldAxes) {
                s.worldAxes = false;
                s.arm = {-s.arm.y, s.arm.x, s.arm.z};
                for (Vector3f& k : s.position.keys)
                    k = {-k.y, k.x, k.z};
            }
        return ExportHost(SkeletonHost(true), [&](const wem::Document& staged) {
            std::vector<cross::Sc2CornCrossing> out;
            for (u32 n = 0; n < staged.models[0].nodes.size(); ++n)
                if (staged.models[0].nodes.nodes[n].kind == wem::NodeKind::Wc3CornEmitter) {
                    cross::Sc2CornCrossing c;
                    c.node = n;
                    c.sprites = sprites;
                    out.push_back(std::move(c));
                }
            return out;
        });
    };
    er::CornRecordOptions so;
    so.seed = 1;
    so.frames = kFrames;
    so.path.start = {0.0f, 0.0f, kPivotZ};
    so.path.velocity = {kFly, 0.0f, 0.0f};
    so.path.yaw = std::numbers::pi_v<f32> / 2.0f;
    er::Sc2RecordOptions eo;
    eo.seed = 1;
    eo.frames = kFrames;
    eo.path.velocity = {kFly, 0.0f, 0.0f};
    std::string error;
    const std::optional<er::Recording> source = er::RecordCorn(pkb, so, error);
    INFO(error);
    REQUIRE(source);
    std::size_t a = 0;
    while (a < read.model->layers.size() && read.model->layers[a].name != flare->layer)
        ++a;
    REQUIRE(a < source->layers.size());
    // The median distance, frame by frame, from the source flare to the first
    // quad (the source records its first renderer's place), off the emitter.
    const auto apart = [&](bool worldAxes) {
        const std::optional<er::Recording> exported =
            er::RecordSc2(exportWith(worldAxes), eo, error);
        INFO(error);
        REQUIRE(exported);
        REQUIRE(exported->layers.size() == flare->sprites.size());
        std::vector<f64> d;
        for (std::size_t f = 30; f < source->frames.size() && f < exported->frames.size(); ++f) {
            const auto& ps = source->frames[f].layers[a].particles;
            const auto& pc = exported->frames[f].layers[0].particles;
            if (ps.size() != 1 || pc.size() != 1)
                continue;
            const er::Lanes& s = ps[0][er::Stream::Position];
            const er::Lanes& c = pc[0][er::Stream::Position];
            const auto& fs = source->frames[f].emitter;
            const auto& fc = exported->frames[f].emitter;
            d.push_back(std::hypot(s[0] - fs[0][3] - (c[0] - fc[0][3]),
                                   s[1] - fs[1][3] - (c[1] - fc[1][3]),
                                   s[2] - fs[2][3] - (c[2] - fc[2][3] - kPivotZ)));
        }
        REQUIRE(d.size() >= 100);
        std::sort(d.begin(), d.end());
        return d[d.size() / 2];
    };
    const f64 kept = apart(true), turned = apart(false);
    INFO("in the world's axes " << kept << " off (median), in the effect's frame " << turned);
    CHECK(kept <= 0.05);
    CHECK(turned >= 0.15);
}

TEST_CASE("corn_sc2: a flash that finds its falling star rides its bone keyed per clip",
          "[cornsc2][casc]") {
    // Starfall's L6 draws nothing, falls ten units in its one second of life
    // and files its place in a spatial layer under a key; L18, born with it,
    // bursts two Flash01BW2 that find it there each step (P3.3). The star is
    // born at set times in each clip and falls the same way each time: a
    // bone keyed per clip over its life, the flashes riding it in its space.
    // Read as a dropped query they stood at the emitter.
    std::string skip;
    const std::vector<u8> pkb = FromStorage("abilities/spells/nightelf/starfall/starfalltarget.pkb",
                                            skip, Wc3ArtTier::Reforged);
    if (!skip.empty())
        SKIP(skip);
    const corn_read::ReadResult read = corn_read::ReadEffect(pkb);
    REQUIRE(read.model);
    corn_fit::FitOptions options;
    corn_fit::ClipPlay death;
    death.seconds = 30.0f;
    death.on = death.starts = false;
    death.stops = true;
    options.clips = {{30.0f}, death};
    options.trail.nominal = options.trail.slowest = options.trail.fastest = 100.0 * kFly;
    const corn_fit::EffectFit fit = corn_fit::FitEffect(*read.model, options);
    const corn_fit::LayerFit* star = nullptr;
    for (const corn_fit::LayerFit& h : fit.heads)
        if (h.layer == "L6")
            star = &h;
    REQUIRE(star != nullptr);
    REQUIRE(star->sprites.size() == 1);
    REQUIRE(star->lives.size() == 1);
    CHECK_FALSE(star->sprites.front().draws);
    // Keyed in Stand alone: Death births nothing.
    REQUIRE(star->sprites.front().path.size() == 1);
    CHECK(star->sprites.front().path.front().first == 0u);
    const corn_fit::LayerFit* flashes = nullptr;
    for (const corn_fit::LayerFit& lf : fit.layers)
        if (lf.layer == "Flash01BW2")
            flashes = &lf;
    REQUIRE(flashes != nullptr);
    REQUIRE(flashes->riding.size() == 1);
    CHECK(flashes->riding.front().layer == "L6");
    cross::Sc2CornCrossing crossing;
    crossing.sprites = star->sprites;
    for (std::size_t k = 0; k < flashes->particles.size(); ++k) {
        cross::Sc2ParticleSpec spec = flashes->particles[k];
        CHECK((spec.record.additionalFlags & m3::ParticleAdditionalFlag::WorldSpace) ==
              m3::ParticleAdditionalFlag::None);
        if (k < flashes->riding.front().births.size())
            corn_fit::KeyBirths(spec, flashes->riding.front().births[k], options.clips);
        crossing.sprites.front().riders.push_back(std::move(spec));
    }
    const std::vector<u8> m3bytes = ExportHost(SkeletonHost(true), [&](const wem::Document& staged) {
        std::vector<cross::Sc2CornCrossing> out;
        for (u32 n = 0; n < staged.models[0].nodes.size(); ++n)
            if (staged.models[0].nodes.nodes[n].kind == wem::NodeKind::Wc3CornEmitter) {
                cross::Sc2CornCrossing c = crossing;
                c.node = n;
                out.push_back(std::move(c));
            }
        return out;
    });
    const std::optional<er::Recording> source = RecordSource(pkb, 1);
    const std::optional<er::Recording> exported = RecordExport(m3bytes, 1);
    REQUIRE(source);
    REQUIRE(exported);
    REQUIRE(exported->layers.size() == flashes->particles.size());
    std::size_t a = 0;
    while (a < read.model->layers.size() && read.model->layers[a].name != "Flash01BW2")
        ++a;
    REQUIRE(a < source->layers.size());
    std::vector<std::size_t> all(flashes->particles.size());
    std::iota(all.begin(), all.end(), std::size_t{0});
    const er::Recording merged = MergedLayers(*exported, all);
    // Each frame both show flashes, their mean height over the emitter (the
    // StarCraft II recorder's emitter is the model, kPivotZ below the node).
    const auto height = [](const er::Recording& r, std::size_t l, std::size_t f, f64 pivot) {
        f64 sum = 0.0;
        u32 n = 0;
        for (const er::Particle& p : r.frames[f].layers[l].particles)
            if (const f64 z = p[er::Stream::Position][2]; std::isfinite(z)) {
                sum += z - r.frames[f].emitter[2][3] - pivot;
                ++n;
            }
        return n > 0 ? std::optional<f64>(sum / n) : std::nullopt;
    };
    std::vector<f64> apart;
    f64 lo = 1e9, hi = -1e9;
    for (std::size_t f = 0; f < source->frames.size() && f < merged.frames.size(); ++f) {
        const std::optional<f64> ran = height(*source, a, f, 0.0), shown = height(merged, 0, f, kPivotZ);
        if (!ran || !shown)
            continue;
        lo = std::min(lo, *ran);
        hi = std::max(hi, *ran);
        apart.push_back(std::abs(*ran - *shown));
    }
    REQUIRE(apart.size() >= 15);
    std::sort(apart.begin(), apart.end());
    const f64 median = apart[apart.size() / 2], most = apart[apart.size() * 9 / 10];
    INFO(apart.size() << " frames over a fall from " << hi << " to " << lo << ": heights " << median
                      << " apart (median), " << most << " (90th percentile)");
    // Down most of the ten-unit fall, within a step of it (a third of a unit
    // a frame); left at the emitter they were five apart on average.
    CHECK(hi - lo >= 6.0);
    CHECK(median <= 0.4);
    CHECK(most <= 0.8);
}

TEST_CASE("corn_sc2: wisps on a head drawn per instance show while it lives", "[cornsc2][casc]") {
    // The steam tank's impact head L1 lives a second, filing the emitter's
    // place plus a point drawn once on a ring 0.6 wide and 1 up; its wisps
    // find it there each step (P3.3). The bone keys the draws' mean. Once the
    // head is gone the game's query finds nothing (+inf) and every wisp draws
    // nowhere: crossed, their material shows them only while it lives.
    std::string skip;
    const std::vector<u8> pkb =
        FromStorage("abilities/weapons/steamtank/steamtankimpact.pkb", skip, Wc3ArtTier::Reforged);
    if (!skip.empty())
        SKIP(skip);
    const corn_read::ReadResult read = corn_read::ReadEffect(pkb);
    REQUIRE(read.model);
    corn_fit::FitOptions options;
    corn_fit::ClipPlay death;
    death.seconds = 30.0f;
    death.on = death.starts = false;
    death.stops = true;
    options.clips = {{30.0f}, death};
    const corn_fit::EffectFit fit = corn_fit::FitEffect(*read.model, options);
    const corn_fit::LayerFit* head = nullptr;
    for (const corn_fit::LayerFit& h : fit.heads)
        if (h.layer == "L1")
            head = &h;
    REQUIRE(head != nullptr);
    REQUIRE(head->sprites.size() == 1);
    REQUIRE(head->lives.size() == 1);
    const corn_fit::LayerFit::Life& life = head->lives.front();
    // The ring's centre: 1 up and the emitter's 0.2.
    const Vector3f& at = life.places.front();
    INFO("the bone at (" << at.x << " " << at.y << " " << at.z << ")");
    CHECK(std::hypot(at.x, at.y) <= 0.25f);
    CHECK(std::abs(at.z - 1.2f) <= 0.05f);
    const corn_fit::LayerFit* wisps = nullptr;
    for (const corn_fit::LayerFit& lf : fit.layers)
        if (lf.layer == "FBWhispBW8x8")
            wisps = &lf;
    REQUIRE(wisps != nullptr);
    REQUIRE(wisps->riding.size() == 1);
    CHECK(wisps->riding.front().layer == "L1");
    CHECK(wisps->riding.front().vanishes);
    std::size_t a = 0;
    while (a < read.model->layers.size() && read.model->layers[a].name != "FBWhispBW8x8")
        ++a;
    REQUIRE(a < read.model->layers.size());
    // Gone a step past its life, which starts at its birth.
    REQUIRE_FALSE(life.births.squirts.empty());
    const f64 gone =
        life.births.squirts.front().first + static_cast<f64>(life.places.size() + 1) * life.step;
    const auto exportWith = [&](bool vanish) {
        cross::Sc2CornCrossing crossing;
        crossing.sprites = head->sprites;
        for (std::size_t k = 0; k < wisps->particles.size(); ++k) {
            cross::Sc2ParticleSpec spec = wisps->particles[k];
            if (k < wisps->riding.front().births.size())
                corn_fit::KeyBirths(spec, wisps->riding.front().births[k], options.clips);
            if (vanish)
                corn_fit::KeyVanish(spec, life, options.clips);
            crossing.sprites.front().riders.push_back(std::move(spec));
        }
        return ExportHost(SkeletonHost(true), [&](const wem::Document& staged) {
            std::vector<cross::Sc2CornCrossing> out;
            for (u32 n = 0; n < staged.models[0].nodes.size(); ++n)
                if (staged.models[0].nodes.nodes[n].kind == wem::NodeKind::Wc3CornEmitter) {
                    cross::Sc2CornCrossing c = crossing;
                    c.node = n;
                    out.push_back(std::move(c));
                }
            return out;
        });
    };
    const std::vector<u8> kept = exportWith(true), lingering = exportWith(false);
    std::vector<std::size_t> all(wisps->particles.size());
    std::iota(all.begin(), all.end(), std::size_t{0});
    // Each frame's wisps that show: the source's where they draw, the
    // export's where their material leaves them light.
    const auto drawn = [](const er::Frame& f, std::size_t l, bool sc2) {
        u32 n = 0;
        for (const er::Particle& p : f.layers.at(l).particles) {
            const er::Lanes& c = p[er::Stream::Color];
            n += sc2 ? (c[0] + c[1] + c[2]) * std::max<f64>(c[3], 0.0) > 1e-4
                     : std::isfinite(p[er::Stream::Position][2]);
        }
        return n;
    };
    u32 before = 0, sourceAfter = 0, keptAfter = 0, lingeringAfter = 0;
    std::vector<f64> apart;
    for (u32 seed = 1; seed <= 6; ++seed) {
        const std::optional<er::Recording> source = RecordSource(pkb, seed);
        const std::optional<er::Recording> keptRun = RecordExport(kept, seed);
        const std::optional<er::Recording> lingeringRun = RecordExport(lingering, seed);
        REQUIRE(source);
        REQUIRE(keptRun);
        REQUIRE(lingeringRun);
        REQUIRE(a < source->layers.size());
        const er::Recording shown = MergedLayers(*keptRun, all),
                            stays = MergedLayers(*lingeringRun, all);
        for (std::size_t f = 0; f < source->frames.size() && f < shown.frames.size(); ++f) {
            const f64 t = static_cast<f64>(f) * source->dt;
            if (t < gone - 2.0 * life.step) {
                before += drawn(shown.frames[f], 0, true);
                // Their heights over the emitter where both show.
                f64 ran = 0.0, crossed = 0.0;
                u32 n = 0, m = 0;
                for (const er::Particle& p : source->frames[f].layers[a].particles)
                    if (const f64 z = p[er::Stream::Position][2]; std::isfinite(z)) {
                        ran += z - source->frames[f].emitter[2][3];
                        ++n;
                    }
                for (const er::Particle& p : shown.frames[f].layers[0].particles) {
                    crossed += p[er::Stream::Position][2] - shown.frames[f].emitter[2][3] - kPivotZ;
                    ++m;
                }
                if (n > 0 && m > 0)
                    apart.push_back(std::abs(ran / n - crossed / m));
            } else if (t > gone + 2.0 * life.step) {
                sourceAfter += drawn(source->frames[f], a, false);
                keptAfter += drawn(shown.frames[f], 0, true);
                lingeringAfter += drawn(stays.frames[f], 0, true);
            }
        }
    }
    REQUIRE(apart.size() >= 30);
    std::sort(apart.begin(), apart.end());
    const f64 median = apart[apart.size() / 2];
    INFO("gone at " << gone << " s; wisps shown before " << before << ", after: source "
                    << sourceAfter << ", crossed " << keptAfter << ", unkeyed " << lingeringAfter
                    << "; heights " << median << " apart (median, " << apart.size() << " frames)");
    // At the head's height (at the emitter they were 1.2 below), and gone
    // with it as the source's are, where unkeyed they live on.
    CHECK(median <= 0.25);
    CHECK(before > 0u);
    CHECK(sourceAfter == 0u);
    CHECK(keptAfter == 0u);
    CHECK(lingeringAfter > 0u);
}

// D§12.3, slots: the HD Necropolis's spirits rise circling the tower, each a
// head that draws nothing laying smoke behind it. StarCraft II's trail link
// hands a child its head's place in the head's own space, so laid off heads
// on spinning bones the smoke stood on lines out from the axis. Kept as
// slots that the smoke rides in the world, the place it is laid turns about
// the axis as the source's does.
TEST_CASE("corn_sc2: a head turning about the z lays its trail where it turns",
          "[cornsc2][casc]") {
    std::string skip;
    const std::vector<u8> pkb =
        FromStorage("buildings/undead/necropolis/necropolis_spirit.pkb", skip, Wc3ArtTier::Reforged);
    if (!skip.empty())
        SKIP(skip);
    REQUIRE_FALSE(pkb.empty());
    mdx::Model host = SkeletonHost();
    host.cornEmitters[0].path = "necropolis_spirit.pkb";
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
    std::vector<corn_fit::CornNodeFate> fates;
    options.crossCorn = [&](wem::Document& staged, wem::Diagnostics& out) {
        return corn_fit::CrossCorn(
            staged, [&](const std::string&) { return std::optional<std::vector<u8>>(pkb); }, out,
            {}, &fates);
    };
    io::M3ExportResult result = io::ConvertWemToM3(document, options);
    INFO(result.error);
    REQUIRE(result.ok());
    std::string ledger;
    for (const corn_fit::CornNodeFate& fate : fates)
        for (const corn_fit::LedgerLine& l : fate.ledger)
            ledger += "\n  " + l.layer + ": " + l.what;
    INFO("ledger:" << ledger);
    const std::vector<u8> m3bytes = m3::Writer().write(*result.model);
    // The smoke's records: those drawing its texture.
    const m3::Model written = m3::Parser().parse(std::span<const u8>(m3bytes));
    std::vector<std::size_t> smoke;
    for (std::size_t i = 0; i < written.particleEmitters.size(); ++i) {
        const u32 map = written.particleEmitters[i].materialIndex;
        if (map >= written.materialMaps.size() ||
            written.materialMaps[map].materialType != m3::MaterialType::Standard)
            continue;
        const m3::StandardMaterial& mat =
            written.standardMaterials.at(written.materialMaps[map].materialIndex);
        if (mat.diffuseLayer && mat.diffuseLayer->texturePath.find("ShockwaveWarp01_Blur") !=
                                    std::string::npos)
            smoke.push_back(i);
    }
    REQUIRE_FALSE(smoke.empty());
    const std::optional<er::Recording> source = RecordStill(pkb, 1);
    const std::optional<er::Recording> exported = RecordStillExport(m3bytes, 1);
    REQUIRE(source);
    REQUIRE(exported);
    // The source's layers as the reader numbers them.
    const corn_read::ReadResult read = corn_read::ReadEffect(pkb);
    REQUIRE(read.model);
    std::vector<std::size_t> sourceSmoke;
    for (std::size_t l = 0; l < read.model->layers.size(); ++l)
        if (read.model->layers[l].name == "ShockwaveWarp01BlurBW")
            sourceSmoke.push_back(l);
    REQUIRE(sourceSmoke.size() == 1);
    // How fast the place the smoke is laid turns about the axis, degrees a
    // second: each frame's newborns gathered by head (within a fifth of a
    // unit of a batch's first), each batch's middle against the nearest of
    // the frame before (within a third), the median.
    const auto turnRate = [](const er::Recording& r, const std::vector<std::size_t>& layers) {
        // Born within this of a frame, in frames; a head's batch, and its
        // match, within these, in units.
        constexpr f32 kNewborn = 1.5f, kBatch = 0.2f, kSameHead = 0.33f;
        using P3 = std::array<f32, 3>;
        const auto apart = [](const P3& a, const P3& b) {
            return std::hypot(a[0] - b[0], a[1] - b[1], a[2] - b[2]);
        };
        std::vector<f64> rates;
        std::vector<P3> last;
        for (const er::Frame& f : r.frames) {
            std::vector<P3> firsts, sums;
            std::vector<f32> counts;
            for (const std::size_t l : layers)
                if (l < f.layers.size())
                    for (const er::Particle& p : f.layers[l].particles) {
                        if (!std::isfinite(p.life) || p.lifeRatio * p.life >= kNewborn * r.dt)
                            continue;
                        const auto& q = p[er::Stream::Position];
                        const P3 b{q[0], q[1], q[2]};
                        std::size_t k = 0;
                        while (k < firsts.size() && apart(firsts[k], b) > kBatch)
                            ++k;
                        if (k == firsts.size()) {
                            firsts.push_back(b);
                            sums.push_back({0.0f, 0.0f, 0.0f});
                            counts.push_back(0.0f);
                        }
                        for (int a = 0; a < 3; ++a)
                            sums[k][a] += b[a];
                        counts[k] += 1.0f;
                    }
            std::vector<P3> born;
            for (std::size_t k = 0; k < sums.size(); ++k)
                born.push_back({sums[k][0] / counts[k], sums[k][1] / counts[k],
                                sums[k][2] / counts[k]});
            for (const P3& b : born) {
                f32 nearest = kSameHead;
                const P3* match = nullptr;
                for (const P3& a : last)
                    if (const f32 d = apart(a, b); d < nearest) {
                        nearest = d;
                        match = &a;
                    }
                if (match != nullptr && std::hypot(b[0], b[1]) > kSameHead)
                    rates.push_back(std::abs(std::remainder(
                                        std::atan2(b[1], b[0]) - std::atan2((*match)[1], (*match)[0]),
                                        2.0 * std::numbers::pi)) /
                                    r.dt * 180.0 / std::numbers::pi);
            }
            last = std::move(born);
        }
        if (rates.empty())
            return 0.0;
        std::nth_element(rates.begin(), rates.begin() + rates.size() / 2, rates.end());
        return rates[rates.size() / 2];
    };
    const f64 played = turnRate(*source, sourceSmoke), crossed = turnRate(*exported, smoke);
    INFO("the smoke is laid turning " << played << " degrees a second in the source, " << crossed
                                      << " crossed, over " << smoke.size() << " record(s)");
    // The spirits turn 50 to 100 degrees a second.
    CHECK(played > 30.0);
    CHECK(crossed > 0.5 * played);
    CHECK(crossed < 2.0 * played);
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

// ---------------------------------------------------------------------------
// The refactor gate (CORN_FIT_REDESIGN.md §7): every effect of the corpus
// fitted and crossed, and a hash of all each comes to on a line of
// WDX_TEST_CORN_FIT_DIGEST=<file>. Two trees that fit alike write the same
// file. WDX_TEST_CORN_FIT_DIGEST_ONLY=<path fragment> takes the effects that
// hold it; WDX_TEST_CORN_FIT_DIGEST_DETAIL=1 writes under each line what its
// hashes are of (each layer's hash, each ledger line, each record's), to find
// what changed; WDX_TEST_CORN_FIT_DIGEST_THREADS=<n> fits each effect on that
// many threads (1; 0: one per hardware thread).
// ---------------------------------------------------------------------------

namespace {

/// FNV-1a over what it is fed, each value by its bytes.
struct Digest {
    u64 h = 0xcbf29ce484222325ull;
    void Bytes(const void* p, std::size_t n) {
        const u8* b = static_cast<const u8*>(p);
        for (std::size_t i = 0; i < n; ++i)
            h = (h ^ b[i]) * 0x100000001b3ull;
    }
    template <class T>
        requires std::is_arithmetic_v<T> || std::is_enum_v<T>
    void operator()(T v) {
        Bytes(&v, sizeof v);
    }
    void operator()(const std::string& s) {
        (*this)(s.size());
        Bytes(s.data(), s.size());
    }
    void operator()(const Vector2f& v) {
        (*this)(v.x), (*this)(v.y);
    }
    void operator()(const Vector3f& v) {
        (*this)(v.x), (*this)(v.y), (*this)(v.z);
    }
    void operator()(const Vector4f& v) {
        (*this)(v.x), (*this)(v.y), (*this)(v.z), (*this)(v.w);
    }
    void operator()(const Quaternion& v) {
        (*this)(v.x), (*this)(v.y), (*this)(v.z), (*this)(v.w);
    }
    template <class A, class B>
    void operator()(const std::pair<A, B>& v) {
        (*this)(v.first), (*this)(v.second);
    }
    template <class T, std::size_t N>
    void operator()(const std::array<T, N>& v) {
        for (const T& x : v)
            (*this)(x);
    }
    template <class T>
    void operator()(const std::vector<T>& v) {
        (*this)(v.size());
        for (const T& x : v)
            (*this)(x);
    }
    void operator()(const wem::SubTrack& t) {
        (*this)(t.channel), (*this)(t.interp), (*this)(t.times), (*this)(t.values), (*this)(t.tcb);
    }
    void operator()(const cross::Sc2Look& l) {
        (*this)(l.texture), (*this)(l.blend), (*this)(l.unshaded), (*this)(l.unfogged);
        (*this)(l.twoSided), (*this)(l.priority), (*this)(l.wrap), (*this)(l.softness);
        (*this)(l.gain), (*this)(l.teamGlow), (*this)(l.uvTiling), (*this)(l.displace);
    }
    /// A record as the writer lays it out.
    void operator()(const m3::ParticleEmitter& record) {
        m3::Model model;
        model.particleEmitters.push_back(record);
        (*this)(m3::Writer().write(model));
    }
    void operator()(const m3::RibbonEmitter& record) {
        m3::Model model;
        model.ribbonEmitters.push_back(record);
        (*this)(m3::Writer().write(model));
    }
    void operator()(const cross::Sc2ParticleSpec& s) {
        (*this)(s.record), (*this)(s.keys), (*this)(s.look), (*this)(s.offset);
        (*this)(s.worldAxes), (*this)(s.coneTurns), (*this)(s.spin), (*this)(s.colourKeys);
        (*this)(s.coverageKeys), (*this)(s.trailChild);
    }
    void operator()(const cross::Sc2RibbonSpec& s) {
        (*this)(s.record), (*this)(s.keys), (*this)(s.look), (*this)(s.offset);
    }
    template <class T>
    void operator()(const cross::Sc2Loop<T>& l) {
        (*this)(l.period), (*this)(l.keys);
    }
    void operator()(const cross::Sc2BakedSprite& s) {
        (*this)(s.look), (*this)(s.facing), (*this)(s.position), (*this)(s.path);
        (*this)(s.orbit), (*this)(s.arm), (*this)(s.size), (*this)(s.rotation), (*this)(s.turn);
        (*this)(s.brightness), (*this)(s.alpha), (*this)(s.color), (*this)(s.cell);
        (*this)(s.hidden), (*this)(s.riders), (*this)(s.ribbons), (*this)(s.draws);
        (*this)(s.worldAxes);
    }
    void operator()(const corn_fit::Births& b) {
        (*this)(b.rate), (*this)(b.delay), (*this)(b.lasts), (*this)(b.lead), (*this)(b.squirts);
        (*this)(b.weight), (*this)(b.before), (*this)(b.period), (*this)(b.first);
        (*this)(b.stopped.squirts), (*this)(b.stopped.rate), (*this)(b.stopped.delay);
        (*this)(b.stopped.lasts), (*this)(b.rateReads), (*this)(b.squirtsRead);
    }
    void operator()(const corn_fit::Fade& f) {
        (*this)(f.colour), (*this)(f.coverage);
    }
    void operator()(const corn_fit::LayerFit::Life& l) {
        (*this)(l.places), (*this)(l.step), (*this)(l.births);
    }
    void operator()(const corn_fit::LayerFit::Strip& s) {
        (*this)(s.record), (*this)(s.births);
    }
    void operator()(const corn_fit::LayerFit::Ride& r) {
        (*this)(r.layer), (*this)(r.sprite), (*this)(r.births), (*this)(r.strips);
        (*this)(r.vanishes);
    }
    void operator()(const corn_fit::LayerFit::Trail& t) {
        (*this)(t.layer), (*this)(t.record);
    }
    void operator()(const corn_fit::LayerFit::Euler& e) {
        (*this)(e.on), (*this)(e.step), (*this)(e.drag), (*this)(e.gravity), (*this)(e.speed);
        (*this)(e.speedRandom), (*this)(e.before), (*this)(e.after);
    }
    void operator()(const corn_fit::LifeFlipbook& f) {
        (*this)(f.texture), (*this)(f.atlasColumns), (*this)(f.atlasRows), (*this)(f.columns);
        (*this)(f.rows), (*this)(f.from), (*this)(f.multiply), (*this)(f.error), (*this)(f.before);
        (*this)(f.name);
    }
    void operator()(const corn_fit::LayerFit& l) {
        (*this)(l.layer), (*this)(l.particles), (*this)(l.births), (*this)(l.fades);
        (*this)(l.sprites), (*this)(l.lives), (*this)(l.strips), (*this)(l.riding);
        (*this)(l.trails), (*this)(l.euler), (*this)(l.noise.on), (*this)(l.noise.error);
        (*this)(l.noise.rateError), (*this)(l.noise.source), (*this)(l.noise.ours);
        (*this)(l.noise.at), (*this)(l.noise.rms), (*this)(l.bornByMultiplier);
        // Only where there are any, so a layer without keeps its hash.
        if (!l.flipbooks.empty())
            (*this)(l.flipbooks);
    }
    void operator()(const corn_fit::LedgerLine& l) {
        (*this)(l.layer), (*this)(l.what);
    }
    void operator()(const corn_fit::EffectFit& f) {
        (*this)(f.layers), (*this)(f.heads), (*this)(f.ledger), (*this)(f.framed), (*this)(f.bySpeed);
    }
};

/// A host of a Birth, a Stand and a Death whose one `CORN` node plays an
/// effect through all but the Death; with @p gated, its emission rate keyed.
mdx::Model DigestHost(bool gated) {
    mdx::Model model = SkeletonHost();
    model.sequences.clear();
    const auto clip = [&](const char* name, u32 start, u32 end, bool once) {
        mdx::Sequence q;
        q.name = name;
        q.intervalStart = start;
        q.intervalEnd = end;
        if (once)
            q.flags = mdx::Sequence::Flag::NonLooping;
        model.sequences.push_back(q);
    };
    clip("Birth", 0, 1000, true);
    clip("Stand", 2000, 5000, false);
    clip("Death", 6000, 9000, true);
    model.cornEmitters[0].animVisibilityGuide = "Always=On, Death=Off";
    if (gated) {
        mdx::Track<f32> kppe;
        kppe.isUsed = true;
        kppe.interpolationType = mdx::InterpolationType::None;
        kppe.keyCount = 3;
        kppe.timestamps = {0, 2000, 3500};
        kppe.keys_data = {1.0f, 0.5f, 0.0f};
        model.cornEmitters[0].emissionRateTracks = kppe;
    }
    return model;
}

template <class T>
u64 DigestOf(const T& v) {
    Digest d;
    d(v);
    return d.h;
}

void Detail(std::string* to, const char* what, const std::string& of, u64 hash) {
    if (to == nullptr)
        return;
    char line[64];
    std::snprintf(line, sizeof line, " %016llx\n", static_cast<unsigned long long>(hash));
    *to += std::string("  ") + what + " " + of + line;
}

/// @p fit's hash; with @p detail, each part's under @p label.
u64 DigestFit(const corn_fit::EffectFit& fit, const char* label, std::string* detail) {
    if (detail != nullptr) {
        for (const corn_fit::LayerFit& l : fit.layers)
            Detail(detail, label, "layer " + l.layer, DigestOf(l));
        for (const corn_fit::LayerFit& l : fit.heads)
            Detail(detail, label, "head " + l.layer, DigestOf(l));
        for (const corn_fit::LedgerLine& l : fit.ledger)
            *detail += std::string("  ") + label + " ledger " + l.layer + ": " + l.what + "\n";
    }
    return DigestOf(fit);
}

/// @p pkb exported on `DigestHost` through `CrossCorn`: the model's bytes and
/// what the crossing reported.
u64 DigestExport(const std::vector<u8>& pkb, bool gated, const char* label, std::string* detail) {
    Digest d;
    wem::MdxConverter converter;
    auto imported = converter.fromMdx(DigestHost(gated));
    if (!imported.ok())
        return 0;
    wem::Document document = std::move(*imported.value);
    wem::Diagnostics prepared;
    cross::PrepareWc3Effects(document, prepared, true);
    io::M3ExportOptions options;
    options.profile = wem::ProfileId::Sc2;
    options.effectNodeBones = true;
    options.warcraftEmitters = cross::Wc3EmitterOptions{};
    corn_fit::TrailSpeed trail;
    if (gated)
        trail.named = "digest";
    options.crossCorn = [&](wem::Document& staged, wem::Diagnostics& out) {
        std::vector<corn_fit::CornNodeFate> fates;
        const std::size_t from = out.size();
        // Each texture a life flipbook tints taken as 64 x 64, as no texture
        // is read here: what the budget keeps, and what each draws with.
        corn_fit::CornFlipbooks flipbooks;
        flipbooks.size = [](const std::string&) { return std::array<u32, 2>{64, 64}; };
        auto crossings = corn_fit::CrossCorn(
            staged, [&](const std::string&) { return std::optional<std::vector<u8>>(pkb); }, out,
            {}, &fates, trail, {}, {}, &flipbooks);
        for (std::size_t i = from; i < out.size(); ++i) {
            d(out.all()[i].severity), d(out.all()[i].code), d(out.all()[i].message);
            if (detail != nullptr)
                *detail += std::string("  ") + label + " says " + out.all()[i].message + "\n";
        }
        for (const corn_fit::CornNodeFate& f : fates) {
            d(f.node), d(f.effect), d(f.drawn), d(f.crossed), d(f.records), d(f.stop);
        }
        d(staged.clips.size());
        for (const cross::Sc2CornCrossing& c : crossings) {
            for (std::size_t i = 0; i < c.particles.size(); ++i)
                Detail(detail, label, "record " + std::to_string(i), DigestOf(c.particles[i]));
            for (std::size_t i = 0; i < c.sprites.size(); ++i)
                Detail(detail, label, "sprite " + std::to_string(i), DigestOf(c.sprites[i]));
            for (std::size_t i = 0; i < c.ribbons.size(); ++i)
                Detail(detail, label, "ribbon " + std::to_string(i), DigestOf(c.ribbons[i]));
        }
        return crossings;
    };
    const io::M3ExportResult result = io::ConvertWemToM3(document, options);
    d(result.ok());
    if (result.ok())
        d(m3::Writer().write(*result.model));
    else
        d(result.error);
    return d.h;
}

} // namespace

TEST_CASE("corn_fit: every effect's fit and crossing, a hash each", "[.corn-fit-digest]") {
    const char* file = std::getenv("WDX_TEST_CORN_FIT_DIGEST");
    if (file == nullptr)
        SKIP("WDX_TEST_CORN_FIT_DIGEST names the file the hashes go to");
    const char* only = std::getenv("WDX_TEST_CORN_FIT_DIGEST_ONLY");
    const bool detailed = std::getenv("WDX_TEST_CORN_FIT_DIGEST_DETAIL") != nullptr;
    u32 fitThreads = 1; // the test runs its own
    if (const char* n = std::getenv("WDX_TEST_CORN_FIT_DIGEST_THREADS"))
        fitThreads = static_cast<u32>(std::strtoul(n, nullptr, 10));
    std::string skip;
    const std::vector<std::string>* pkbs = nullptr;
    io::FileContentProvider* files = Wc3Files(skip, &pkbs);
    if (files == nullptr)
        SKIP(skip);
    // Each effect once by its bytes, under the first tier and path that has it.
    std::vector<std::pair<std::string, std::vector<u8>>> effects;
    {
        std::set<std::vector<u8>> seen;
        const std::pair<Wc3ArtTier, const char*> tiers[] = {
            {Wc3ArtTier::Classic, "sd"}, {Wc3ArtTier::Reforged, "hd"}, {Wc3ArtTier::Definitive, "de"}};
        for (const auto& [tier, label] : tiers) {
            files->SetArtTier(tier);
            for (const std::string& path : *pkbs) {
                if (only != nullptr && path.find(only) == std::string::npos)
                    continue;
                std::optional<std::vector<u8>> bytes = files->ReadFile(path);
                if (bytes && !bytes->empty() && seen.insert(*bytes).second)
                    effects.emplace_back(std::string(label) + ":" + path, std::move(*bytes));
            }
        }
        files->SetArtTier(Wc3ArtTier::Definitive);
    }
    REQUIRE_FALSE(effects.empty());
    std::vector<std::string> lines(effects.size());
    std::atomic<std::size_t> next{0};
    std::vector<std::thread> pool;
    const unsigned threads = std::max(1u, std::min(12u, std::thread::hardware_concurrency()));
    for (unsigned t = 0; t < threads; ++t)
        pool.emplace_back([&] {
            for (std::size_t i = next++; i < effects.size(); i = next++) {
                const std::vector<u8>& pkb = effects[i].second;
                char line[160] = "unread";
                std::string detail;
                std::string* to = detailed ? &detail : nullptr;
                if (const corn_read::ReadResult read = corn_read::ReadEffect(pkb); read.model) {
                    // The fit alone: at rest on one clip, as the census fits
                    // it; and flying on a host that starts, runs on and stops
                    // it, its emission rate keyed.
                    corn_fit::FitOptions rest;
                    rest.clips = {{1.0f}};
                    rest.classify.seeds = 64;
                    rest.threads = fitThreads;
                    corn_fit::FitOptions played = rest;
                    played.clips = {{1.0f}, {3.0f, true, false, 1.0f}, {3.0f, false, false}};
                    played.clips[2].stops = true;
                    played.gated = true;
                    played.trail.named = "digest";
                    const u64 a = DigestFit(corn_fit::FitEffect(*read.model, rest), "rest", to);
                    const u64 b = DigestFit(corn_fit::FitEffect(*read.model, played), "played", to);
                    const u64 c = DigestExport(pkb, false, "export", to);
                    const u64 d = DigestExport(pkb, true, "gated", to);
                    std::snprintf(line, sizeof line, "%016llx %016llx %016llx %016llx",
                                  static_cast<unsigned long long>(a),
                                  static_cast<unsigned long long>(b),
                                  static_cast<unsigned long long>(c),
                                  static_cast<unsigned long long>(d));
                }
                lines[i] = effects[i].first + " " + line;
                if (!detail.empty())
                    lines[i] += "\n" + detail.substr(0, detail.size() - 1);
            }
        });
    for (std::thread& t : pool)
        t.join();
    std::ofstream out(file, std::ios::binary);
    REQUIRE(out);
    for (const std::string& line : lines)
        out << line << "\n";
    std::printf("[corn-digest] %zu effects to %s\n", lines.size(), file);
}

// ---------------------------------------------------------------------------
// The fit's parts, one at a time (CORN_FIT_REDESIGN.md §5.4): a stage is a
// function over a draft, a role and a source of births are objects, and a
// ledger line carries a code, so a test reaches each without a whole effect
// fitted around it.
// ---------------------------------------------------------------------------

TEST_CASE("corn_fit: a role says what the stages ask of a layer", "[cornsc2][fit]") {
    using corn_fit::Role;
    const corn_fit::LayerRole& drawn = corn_fit::RoleOf(Role::Drawn);
    const corn_fit::LayerRole& carrier = corn_fit::RoleOf(Role::Carrier);
    const corn_fit::LayerRole& trail = corn_fit::RoleOf(Role::Trail);
    // A drawn layer: its own renderers, its ribbons as strips, the bake and
    // the kept pool open to it.
    CHECK(drawn.DrawsItsOwn());
    CHECK(drawn.LaysStrips());
    CHECK(drawn.Bakes());
    CHECK(drawn.Persists());
    CHECK_FALSE(drawn.LaidByItsHeads());
    // Only a drawn layer's records may be drawn again, a share of an added
    // colour each: a trail is laid a record a billboard, a carrier lays it.
    CHECK(drawn.Repeats());
    CHECK_FALSE(carrier.Repeats());
    CHECK_FALSE(trail.Repeats());
    // A carrier draws nothing of its own, so nothing of it is a strip or a
    // baked quad.
    CHECK_FALSE(carrier.DrawsItsOwn());
    CHECK_FALSE(carrier.LaysStrips());
    CHECK_FALSE(carrier.Bakes());
    CHECK_FALSE(carrier.LaidByItsHeads());
    // A trail child: its billboards alone, mortal, born of the heads that lay
    // it.
    CHECK(trail.DrawsItsOwn());
    CHECK_FALSE(trail.LaysStrips());
    CHECK_FALSE(trail.Bakes());
    CHECK_FALSE(trail.Persists());
    CHECK(trail.LaidByItsHeads());
}

TEST_CASE("corn_fit: the ledger said by loss, as the export dialog lists it", "[cornsc2][fit]") {
    CHECK(
        corn_fit::LossOf("colour: its curve in three keys, off by 0.12 of its peak as it shows") ==
        "colour: its curve in three keys, off by # of its peak as it shows");
    // Up to its second colon; a third where the evaluator's operation is named.
    CHECK(corn_fit::LossOf("velocity: a cone: KS 0.04") == "velocity: a cone");
    CHECK(corn_fit::LossOf(
              "lifetime: the init program runs an operation this evaluator does not: not "
              "carried: Sampler#sample") ==
          "lifetime: the init program runs an operation this evaluator does not: not carried");
    corn_fit::CornNodeFate a, b, c;
    a.node = "A";
    a.effect = "fx/one.pkb";
    a.ledger = {{"Flare", "colour: its curve in three keys, off by 0.12 of its peak"},
                {"Smoke", "colour: its curve in three keys, off by 0.31 of its peak"},
                {"Smoke", "motion: the step reads the clock: not carried"}};
    b = a; // a second node playing the same effect: said once
    b.node = "B";
    c.node = "C";
    c.effect = "fx/two.pkb";
    c.stop = "its effect does not read: no such file";
    const std::vector<corn_fit::CornLoss> losses = corn_fit::GroupLosses({a, b, c});
    REQUIRE(losses.size() == 3);
    CHECK(losses[0].topic == "colour");
    CHECK(losses[0].layers.size() == 2);
    CHECK_FALSE(losses[0].stops);
    CHECK(losses[0].layers[0] ==
          "one.pkb: Flare: colour: its curve in three keys, off by 0.12 of its peak");
    const auto motion = std::find_if(losses.begin(), losses.end(), [](const corn_fit::CornLoss& l) {
        return l.topic == "motion";
    });
    REQUIRE(motion != losses.end());
    CHECK(motion->stops);
    const auto unread = std::find_if(losses.begin(), losses.end(), [](const corn_fit::CornLoss& l) {
        return l.topic == "its effect does not read";
    });
    REQUIRE(unread != losses.end());
    CHECK(unread->layers ==
          std::vector<std::string>{"two.pkb: its effect does not read: no such file"});
}

TEST_CASE("corn_fit: a ledger line carries what a later stage finds it by", "[cornsc2][fit]") {
    std::vector<corn_fit::LedgerLine> lines;
    const corn_fit::Ledger ledger(lines, "Sparks");
    ledger("size: held at its mean");
    // Whatever its words, the stage that acts on it reads the code.
    ledger("position: said some other way", corn_fit::Note::SpatialQueryDropped);
    REQUIRE(lines.size() == 2);
    CHECK(lines[0].layer == "Sparks");
    CHECK(lines[0].what == "size: held at its mean");
    CHECK(lines[0].note == corn_fit::Note::Other);
    CHECK(lines[1].layer == "Sparks");
    CHECK(lines[1].note == corn_fit::Note::SpatialQueryDropped);
}

TEST_CASE("corn_fit: a layer's stages run one at a time on a draft", "[cornsc2][fit]") {
    const corn_sim::Built built = corn_sim::BuildBundle(SkeletonBundle(), "skeleton.cfxb");
    INFO(built.log);
    REQUIRE(built.ok);
    const corn_read::ReadResult read = corn_read::ReadEffect(ReadAll(built.pkb));
    REQUIRE(read.model);
    corn_fit::FitOptions options;
    options.clips = {{30.0f}};
    options.threads = 1;
    // The plan first, as `FitEffect` makes it.
    corn_fit::EffectDraft fx(*read.model, options);
    corn_fit::PlanRelays(fx);
    corn_fit::PlanBakes(fx);
    corn_fit::PlanFlight(fx);
    REQUIRE_FALSE(fx.drawn.empty());
    CHECK_FALSE(fx.flies);
    const corn_read::Layer& layer = fx.model.layers[fx.drawn.front()];
    corn_fit::EffectFit own;
    corn_fit::LayerDraft d(fx, layer, own, corn_fit::Role::Drawn, true);
    REQUIRE(corn_fit::TakeRenderers(d));
    CHECK(d.billboards.size() == 1);
    CHECK(d.strips.empty());
    REQUIRE(corn_fit::FindParents(d));
    CHECK(d.parents.riders.empty());
    // Nothing baked spawns it: its births are its spawner's, where a trail
    // child's are its heads'.
    corn_fit::EffectFit other;
    corn_fit::LayerDraft trail(fx, layer, other, corn_fit::Role::Trail, true);
    CHECK(&corn_fit::BirthSourceOf(d) != &corn_fit::BirthSourceOf(trail));
    REQUIRE(corn_fit::ReadLayer(d));
    REQUIRE(corn_fit::PlanBirths(d));
    CHECK(d.births.spawn.steady);
    CHECK_THAT(d.births.spawn.rate, Catch::Matchers::WithinAbs(kRate, 0.5));
    CHECK(d.births.perUnit == 0.0);
    REQUIRE(corn_fit::PlanLife(d));
    CHECK_FALSE(d.lives.persist);
    CHECK_THAT(d.lives.lifeLo, Catch::Matchers::WithinAbs(kLife, 1e-3));
    CHECK_THAT(d.lives.lifeHi, Catch::Matchers::WithinAbs(kLife, 1e-3));
    // Nothing is committed until the last stage, and what the stages said is
    // the layer's.
    CHECK(own.layers.empty());
    for (const corn_fit::LedgerLine& line : own.ledger)
        CHECK(line.layer == layer.name);
    // The whole pipeline over the same layer gives what `FitEffect` gives.
    corn_fit::EffectFit whole;
    corn_fit::FitLayer(fx, layer, whole);
    const corn_fit::EffectFit fitted = corn_fit::FitEffect(*read.model, options);
    REQUIRE(whole.layers.size() == 1);
    REQUIRE(fitted.layers.size() == 1);
    CHECK(whole.layers[0].particles.size() == fitted.layers[0].particles.size());
    CHECK(whole.layers[0].births.size() == fitted.layers[0].births.size());
}

namespace {

/// The breath of fire's cone (Classic art): its glow's colour as it shows is
/// 0.40 off its peak in three keys, far past what a near miss is (P4.6).
constexpr const char* kBreathCone = "abilities/spells/other/breathoffire/breathoffirecone.pkb";
constexpr const char* kBreathGlow = "SecretfireGlow";

/// The cone fitted to a clip of 30 seconds with its flipbooks, and its glow.
const corn_fit::LayerFit* BreathGlow(corn_fit::EffectFit& fit, std::string& skip) {
    const std::vector<u8> pkb = FromStorage(kBreathCone, skip, Wc3ArtTier::Classic);
    if (!skip.empty())
        return nullptr;
    const corn_read::ReadResult read = corn_read::ReadEffect(pkb);
    if (!read.model)
        return nullptr;
    corn_fit::FitOptions options;
    options.clips = {{30.0f}};
    options.flipbook = true;
    fit = corn_fit::FitEffect(*read.model, options);
    for (const corn_fit::LayerFit& lf : fit.layers)
        if (lf.layer == kBreathGlow)
            return &lf;
    return nullptr;
}

/// What a host crossing the cone keeps of its flipbooks within @p budget, each
/// texture taken as 64 × 64; with @p bake off, crossed without them.
struct FlipbookCrossing {
    std::vector<cross::Sc2CornCrossing> crossings;
    corn_fit::CornFlipbooks flipbooks;
    std::vector<std::string> said;
};

FlipbookCrossing CrossBreathCone(u64 budget, bool bake, std::string& skip) {
    FlipbookCrossing out;
    const std::vector<u8> pkb = FromStorage(kBreathCone, skip, Wc3ArtTier::Classic);
    if (!skip.empty())
        return out;
    wem::MdxConverter converter;
    auto imported = converter.fromMdx(DigestHost(false));
    if (!imported.ok())
        return out;
    wem::Document document = std::move(*imported.value);
    wem::Diagnostics prepared;
    cross::PrepareWc3Effects(document, prepared, true);
    io::M3ExportOptions options;
    options.profile = wem::ProfileId::Sc2;
    options.effectNodeBones = true;
    options.warcraftEmitters = cross::Wc3EmitterOptions{};
    out.flipbooks.size = [](const std::string&) { return std::array<u32, 2>{64, 64}; };
    out.flipbooks.budget = budget;
    out.flipbooks.bake = bake;
    options.crossCorn = [&](wem::Document& staged, wem::Diagnostics& diagnostics) {
        const std::size_t from = diagnostics.size();
        out.crossings = corn_fit::CrossCorn(
            staged, [&](const std::string&) { return std::optional<std::vector<u8>>(pkb); },
            diagnostics, {}, nullptr, {}, {}, {}, &out.flipbooks);
        for (std::size_t i = from; i < diagnostics.size(); ++i)
            out.said.push_back(diagnostics.all()[i].message);
        return out.crossings;
    };
    io::ConvertWemToM3(document, options);
    return out;
}

} // namespace

TEST_CASE("corn_sc2: a colour its keys miss by far crosses as a life flipbook",
          "[cornsc2][casc]") {
    // The breath of fire's glow: its colour as it shows is 0.40 off in three
    // keys, under a tenth baked into cells walked over life (P4.6, D§10.2).
    // The model keeps the flipbook within its budget, named beside the texture
    // it tints; past the budget the crossing is the one without flipbooks.
    std::string skip;
    corn_fit::EffectFit fit;
    const corn_fit::LayerFit* glow = BreathGlow(fit, skip);
    if (!skip.empty())
        SKIP(skip);
    REQUIRE(glow != nullptr);
    REQUIRE(glow->flipbooks.size() == glow->particles.size());
    constexpr f64 kTau = 0.1;
    for (std::size_t k = 0; k < glow->particles.size(); ++k) {
        const corn_fit::LifeFlipbook& f = glow->flipbooks[k];
        const m3::ParticleEmitter& record = glow->particles[k].record;
        INFO("record " << k << ": " << f.Cells() << " cells, off by " << f.error << ", keys alone "
                       << f.before);
        REQUIRE(f.Cells() > 0);
        CHECK(f.error <= kTau);
        // Only a far miss is baked, and only where the flipbook halves it.
        CHECK(f.before > 0.2);
        CHECK(f.error <= 0.5 * f.before);
        CHECK(f.multiply.size() == f.Cells());
        CHECK(record.flipbookColumns == f.columns);
        CHECK(record.flipbookRows == f.rows);
        CHECK(record.flipbookStartInitIndex == 0);
        CHECK(record.flipbookEndInitIndex == f.Cells() - 1);
    }
    // Its ledger says the flipbook in place of the keys' miss.
    u32 baked = 0, missed = 0;
    for (const corn_fit::LedgerLine& l : fit.ledger)
        if (l.layer == glow->layer) {
            baked += l.note == corn_fit::Note::ColourBaked ? 1 : 0;
            missed += l.note == corn_fit::Note::ColourMissed ? 1 : 0;
        }
    CHECK(baked == 1u);
    CHECK(missed == 0u);
    // A near miss keeps its keys: no other layer of the cone is baked under
    // 0.2 of its peak.
    for (const corn_fit::LayerFit& lf : fit.layers)
        for (const corn_fit::LifeFlipbook& f : lf.flipbooks)
            if (f.Cells() > 0)
                CHECK(f.before > 0.2);

    const auto flipbooked = [](const FlipbookCrossing& x) {
        u32 n = 0;
        for (const cross::Sc2CornCrossing& c : x.crossings)
            for (const cross::Sc2ParticleSpec& p : c.particles)
                n += p.look.texture.find("_life") != std::string::npos ? 1 : 0;
        return n;
    };
    const FlipbookCrossing kept = CrossBreathCone(corn_fit::kFlipbookBudget, true, skip);
    REQUIRE_FALSE(kept.flipbooks.made.empty());
    const corn_fit::LifeFlipbook& made = kept.flipbooks.made.front();
    CHECK(made.name.ends_with("_life0.dds"));
    CHECK(kept.flipbooks.bytes >= corn_fit::FlipbookBytes(made, {64, 64}));
    CHECK(flipbooked(kept) > 0u);
    for (const cross::Sc2CornCrossing& c : kept.crossings)
        for (const cross::Sc2ParticleSpec& p : c.particles)
            if (p.look.texture == made.name)
                CHECK(p.record.flipbookColumns == made.columns);

    const FlipbookCrossing over = CrossBreathCone(1, true, skip);
    const FlipbookCrossing plain = CrossBreathCone(corn_fit::kFlipbookBudget, false, skip);
    CHECK(over.flipbooks.made.empty());
    CHECK(over.flipbooks.bytes == 0u);
    CHECK(flipbooked(over) == 0u);
    REQUIRE(over.crossings.size() == plain.crossings.size());
    for (std::size_t c = 0; c < over.crossings.size(); ++c) {
        const std::vector<cross::Sc2ParticleSpec>& a = over.crossings[c].particles;
        const std::vector<cross::Sc2ParticleSpec>& b = plain.crossings[c].particles;
        REQUIRE(a.size() == b.size());
        for (std::size_t i = 0; i < a.size(); ++i) {
            INFO("record " << i);
            CHECK(a[i].look.texture == b[i].look.texture);
            CHECK(a[i].record.flipbookColumns == b[i].record.flipbookColumns);
            CHECK(a[i].record.flipbookMidTime == b[i].record.flipbookMidTime);
            CHECK(a[i].record.colorMidTime == b[i].record.colorMidTime);
            for (const auto& [x, y] : {std::pair{a[i].record.colorStart, b[i].record.colorStart},
                                       std::pair{a[i].record.colorMid, b[i].record.colorMid},
                                       std::pair{a[i].record.colorEnd, b[i].record.colorEnd}}) {
                CHECK(x.initValue.r == y.initValue.r);
                CHECK(x.initValue.g == y.initValue.g);
                CHECK(x.initValue.b == y.initValue.b);
                CHECK(x.initValue.a == y.initValue.a);
            }
        }
    }
    // What it says is what the crossing without flipbooks says, and that the
    // budget took it.
    std::vector<std::string> said;
    bool saidOver = false;
    for (const std::string& s : over.said) {
        const bool budget = s.find("would pass the model's budget") != std::string::npos;
        saidOver = saidOver || budget;
        if (!budget)
            said.push_back(s);
    }
    CHECK(saidOver);
    CHECK(said == plain.said);
}

TEST_CASE("corn_sc2: a life flipbook's texture is its cells, each tinted", "[cornsc2][casc]") {
    // The glow's flipbook written as the export writes it: each cell the
    // texture (or the atlas cell) it tints, shrunk to the flipbook's cell,
    // times its multiply; its mips cell by cell; block compression moving no
    // cell's colour by more than a twentieth of the brightest's (I14).
    std::string skip;
    corn_fit::EffectFit fit;
    const corn_fit::LayerFit* glow = BreathGlow(fit, skip);
    if (!skip.empty())
        SKIP(skip);
    REQUIRE(glow != nullptr);
    REQUIRE_FALSE(glow->flipbooks.empty());
    const corn_fit::LifeFlipbook& f = glow->flipbooks.front();
    REQUIRE(f.Cells() > 0);
    io::FileContentProvider* files = Wc3Files(skip);
    REQUIRE(files != nullptr);
    CornFlipbookTextures textures(*files);
    const std::optional<std::array<u32, 2>> size = textures.Size(f.texture);
    REQUIRE(size);
    f64 drift = 1.0;
    const EncodedTexture written = textures.Write(f, drift);
    INFO(written.problem);
    REQUIRE(written);
    CHECK(drift < 0.05);
    std::optional<::whiteout::textures::Texture> back =
        ::whiteout::textures::dds::Parser().parse(std::span<const u8>(written.bytes));
    REQUIRE(back);
    const std::array<u32, 2> cell = corn_fit::FlipbookCellSize(f, *size);
    CHECK(back->width() == f.columns * cell[0]);
    CHECK(back->height() == f.rows * cell[1]);
    CHECK(back->mipCount() > 1u);
    back->format(::whiteout::textures::PixelFormat::RGBA8);
    // Every cell tints the same image here, so each cell's mean over the
    // brightest is its multiply over the brightest, lane by lane.
    REQUIRE(std::all_of(f.from.begin(), f.from.end(), [&](u32 c) { return c == f.from.front(); }));
    std::vector<std::array<f64, 4>> means(f.Cells(), std::array<f64, 4>{});
    const std::span<const u8> px = std::as_const(*back).mipData(0);
    for (u32 c = 0; c < f.Cells(); ++c)
        for (u32 y = 0; y < cell[1]; ++y)
            for (u32 x = 0; x < cell[0]; ++x) {
                const std::size_t at =
                    (static_cast<std::size_t>((c / f.columns) * cell[1] + y) * back->width() +
                     (c % f.columns) * cell[0] + x) *
                    4;
                for (std::size_t k = 0; k < 4; ++k)
                    means[c][k] += px[at + k];
            }
    for (std::size_t k = 0; k < 3; ++k) {
        f64 topMean = 0.0, topMultiply = 0.0;
        for (u32 c = 0; c < f.Cells(); ++c) {
            topMean = std::max(topMean, means[c][k]);
            topMultiply = std::max(topMultiply, static_cast<f64>(f.multiply[c][k]));
        }
        if (!(topMean > 0.0) || topMultiply < 0.1)
            continue;
        for (u32 c = 0; c < f.Cells(); ++c) {
            INFO("lane " << k << " cell " << c);
            CHECK_THAT(means[c][k] / topMean,
                       Catch::Matchers::WithinAbs(f.multiply[c][k] / topMultiply, 0.05));
        }
    }
}
