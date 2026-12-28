// `--draw-trace`: gate G1 — a deterministic record of every decision the draw
// path makes (REFACTOR_PLAN.md §2) — and G2, the raw readback of the last frame.
// Unlike --particle-diff this needs a device: the hooks sit inside the
// submission paths, after PSO resolve, so only draws really submitted count.
//
// The scene is pinned along every axis that reaches submit order or pixels:
// fixed step, camera pose, LOD, time of day and lighting mode. What pinning
// cannot cover is asset arrival — which frame a texture or child template lands
// on varies with core count and disk cache — so capture is preceded by a settle
// phase, and the capture fails rather than emitting a divergent trace if a new
// need appears (§1.1 #13).

#include "harness/draw_trace_scenario.h"
#include "harness/harness.h"
#include "harness/harness_common.h"

#include "io/wc3/replaceable_resolver.h"
#include "io/wem/wem_profiles.h"
#include "renderer/animation/clip_playlist.h"
#include "renderer/debug/draw_trace.h"
#include "renderer/dnc/dnc_service.h"
#include "renderer/frame_ticker.h"
#include "renderer/model/model_instance.h"
#include "renderer/model/model_loader.h"
#include "renderer/render_pipeline.h"
#include "renderer/render_service.h"
#include "renderer/scene_manager.h"
#include "renderer/shadow/shadow_service.h"
#if WDX_ENABLE_M2
#include "io/wow/wmo_model_adapter.h"
#include "renderer/profiles/wow/wmo_surface_table.h"
#include "renderer/profiles/wow/wow_light_buffer.h"
#include "renderer/profiles/wow/wow_shadow.h"
#endif
#include "renderer/viewport.h"
#include "whiteout/flakes/content_ref.h"
#include "whiteout/flakes/util/path_utf8.h"

#include "gfx/gfx.h"

#include <array>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <iostream>
#include <iterator>
#include <limits>
#include <set>
#include <vector>

namespace whiteout::flakes::harness {

namespace wem = ::whiteout::models::wem;

namespace {

namespace dbg = renderer::debug;
namespace model = renderer::model;

// The gate's camera is a fixed pose rather than a framed one (the defaults of
// `--draw-trace-camera-*`): FrameCameraToModel reads bounds the engine does not
// expose format-neutrally, and a framing rule that changed would silently
// re-baseline every golden.
constexpr f32 kTimeOfDay = 12.0f;
// Instances are spread along +X so the transparent back-to-front sort has real
// work and equal-depth ties are reachable.
constexpr f32 kInstanceSpacing = 120.0f;

void ApplyRenderArms(renderer::RenderService& renderer, const cli::DrawTraceOptions& o) {
    auto& settings = renderer.Settings();
    settings.SetRenderMode(o.hd ? renderer::RenderMode::HD : renderer::RenderMode::SD);
    if (o.noParticles || o.noGrid) {
        DisplayFlags flags = settings.GetDisplayFlags();
        if (o.noParticles) {
            flags.showParticles = false;
            flags.showRibbons = false;
        }
        if (o.noGrid)
            flags.showGrid = false;
        settings.SetDisplayFlags(flags);
    }
    i32 r = 0, g = 0, b = 0;
    if (!o.background.empty() && std::sscanf(o.background.c_str(), "%d,%d,%d", &r, &g, &b) != 3)
        std::cerr << "[dtrace] --draw-trace-background: not r,g,b: " << o.background << std::endl;
    settings.SetBackgroundColor(static_cast<u8>(std::clamp(r, 0, 255)), static_cast<u8>(std::clamp(g, 0, 255)),
                                static_cast<u8>(std::clamp(b, 0, 255)));
    // LOD 0 unless asked: a generated ladder is checked by drawing its levels.
    settings.SetLodOverride(o.lodOverride);
    settings.SetLightingMode(renderer::LightingMode::InGame);
    // The multi-model arm. On, every odd-indexed geoset is drawn by UnlitShading
    // instead of the WC3 model, so one frame exercises SurfacePass's open/close
    // transition and the key.model sort term. Off is what every byte-identical
    // baseline is recorded and checked with.
    settings.SetDebugUnlitOddGeosets(o.unlitOddGeosets);

    // The `.m2` streaming arm, and the reason it shares its baselines: deferring
    // the `.anim` reads has to leave the frame byte-identical, so the claim only
    // means something checked against the file the eager run recorded.
    settings.SetM2LazyAnimations(o.lazyAnim);
    settings.SetD3RetailProgramsEnabled(o.d3Retail);
    settings.SetWc3Antialiasing(o.wc3Aa);
    settings.SetWc3Supersampling(o.wc3Ss);
    if (o.wc3Ao >= 0) {
        settings.SetAoEnabled(o.wc3Ao != 3);
        settings.SetAoMethod(o.wc3Ao == 0 ? AoMethod::Gtao : AoMethod::Assao);
        settings.SetAoFullUpClose(o.wc3Ao == 2);
    }
    // The zone wind a bone-wind model sways to (RenderSettings::WowWindSettingsId).
    if (o.wowWindRow >= 0)
        settings.SetWowWindSettingsId(static_cast<u32>(o.wowWindRow));
    // The zone light and its time: a `Light` row moves the models to where the
    // row stands, whose light the zone blends there.
    if (o.wowLight >= 0) {
        settings.SetWowLightId(static_cast<u32>(o.wowLight));
#if WDX_ENABLE_M2
        auto& tables = renderer.Loader().WowLightTables();
        if (auto* provider = renderer.Scene().ActiveContentProvider(); provider && !tables.Loaded())
            tables.Load(*provider);
        if (const io::wow::LightRow* row = tables.FindLight(static_cast<u32>(o.wowLight)))
            settings.SetWowZonePlace(
                {row->continentId, row->gameCoords.x, row->gameCoords.y, row->gameCoords.z});
#endif
    }
    if (o.wowTime >= 0)
        settings.SetWowTimeOfDayMinutes(static_cast<u32>(o.wowTime));
#if WDX_ENABLE_M2
    if (o.wowShadows >= 0)
        settings.SetWowShadows(
            renderer::profiles::wow::WowShadowQuality(static_cast<u32>(o.wowShadows)));
    if (o.wowSsao >= 0)
        settings.SetWowSsao(static_cast<u32>(o.wowSsao));
    if (o.wowWaterDetail >= 0)
        settings.SetWowWaterDetail(static_cast<u32>(o.wowWaterDetail));
    if (o.wowGroundClutter >= 1) {
        // 12.1's preset table (`off_1439F3B80`): groundEffectDist, groundEffectDensity.
        static constexpr std::array<std::pair<f32, u32>, 10> kLevels = {{{40.0f, 16}, {55.0f, 16}, {70.0f, 16},
                                                                          {110.0f, 40}, {160.0f, 64}, {185.0f, 80},
                                                                          {200.0f, 80}, {260.0f, 128}, {300.0f, 128},
                                                                          {320.0f, 256}}};
        const auto& level = kLevels[static_cast<usize>(std::min(o.wowGroundClutter, 10) - 1)];
        auto g = settings.GetWowGroundEffect();
        g.dist = level.first;
        g.density = level.second;
        settings.SetWowGroundEffect(g);
    }
    if (o.wowArea >= 0) {
        auto state = settings.GetWowPlayerState();
        state.areaId = static_cast<u32>(o.wowArea);
        settings.SetWowPlayerState(state);
        // A trace's clock stands still, so the multiplier would never leave 1:
        // start it where the client's chase settles.
        auto& tables = renderer.Loader().WowLightTables();
        if (auto* provider = renderer.Scene().ActiveContentProvider(); provider && !tables.Loaded())
            tables.Load(*provider);
        if (const std::optional<f32> target =
                renderer::profiles::wow::WowCharacterAmbientTarget(tables, state.areaId))
            renderer.Scene().WowZoneState().characterAmbient = *target;
    }
#endif

    // WoW's refraction particles. With the pass off a refraction emitter draws
    // nothing — a golden recorded both ways is the only thing that can say the
    // pass reached pixels, the trace being identical either way.
    settings.SetRefractionEnabled(!o.noRefraction);
    settings.SetRefractionDebugMask(o.refractionMask);
    // Diablo III's distortion. Off is not "the same picture, cheaper": surfaces
    // whose only pass is phase 3 have no scene draw either.
    settings.SetD3DistortionEnabled(!o.noDistortion);
    settings.SetD3DistortionDebugBuffer(o.distortionBuffer);

    // WoW's multi-texture particles. With the combiner off the emitter still
    // draws its first layer at half brightness, so both arms produce an image
    // and it is the difference that says the other two layers reached pixels.
    settings.SetMultiTexParticlesEnabled(!o.noMultiTex);
    // WoW's depth copy: soft particles and material 0x1000 fade against it.
    settings.SetWowDepthEffects(!o.noDepthEffects);

    // The -Sc2Mat -DebugLight sub-arm: one scripted point light for the M3
    // DeferredLights pass, identical for every model. The values live HERE, not
    // in the script, so a baseline never depends on shell quoting. Renderer units
    // (post-WorldScale), well OFF the body: an SC2 infantry model is ~400 units
    // tall, and a light inside the silhouette faces away from every visible pixel.
    if (o.debugLight)
        settings.SetDebugPointLight(true, {250.0f, -250.0f, 320.0f}, {2.0f, 1.8f, 1.4f}, 900.0f);

    // Cascade shadows, off by default. Only the golden tells the arms apart.
    if (o.shadows) {
        if (auto* svc = renderer.GetShadowService())
            svc->SetEnabled(true);
    }

    if (const auto tileset = o.tileset.empty() ? std::nullopt : io::TilesetOfLetter(o.tileset[0]))
        renderer.SetTileset(*tileset);

    // One fixed fog per shader mode, sized to the gate's 350-unit camera so every
    // mode visibly moves the frame.
    if (o.fogMode > 0) {
        renderer::RenderSettings::WorldFog fog;
        fog.mode = o.fogMode;
        fog.color[0] = 90;
        fog.color[1] = 120;
        fog.color[2] = 160;
        fog.start = 200.0f;
        fog.end = 700.0f;
        // Modes 5 and 6 measure it over the whole start-to-end band, not a unit.
        fog.density = o.fogMode >= 5 ? 2.0f : 0.002f;
        fog.heightTop = 150.0f;
        fog.heightBottom = 0.0f;
        fog.radialInner = 50.0f;
        fog.radialOuter = 400.0f;
        fog.radialStrength = 0.6f;
        settings.SetWorldFog(fog);
    }
}

// More than one top-level actor on purpose: with a single actor BuildDrawLists
// iterates a one-entry map, and the hash-order dependence the perturbation arm
// is about cannot show up at all.
std::vector<model::Actor*> SpawnInstances(renderer::RenderService& renderer,
                                          renderer::SceneManager& scene,
                                          const std::filesystem::path& path, i32 instances,
                                          i32 perturbSeed, wem::ProfileId wemProfile,
                                          const io::D4PlayerDesc* d4Outfit) {
    std::vector<model::Actor*> spawned;
    const i32 copies = (instances < 1) ? 1 : instances;
    for (i32 n = 0; n < copies; ++n) {
        // Uneven gaps in the handle sequence, not a shifted start: with an
        // identity hash and consecutive ids a uniform shift keeps the bucket
        // *order* for small maps, and the arm would pass with the bug live.
        for (i32 burn = 0; perturbSeed > 0 && burn < ((perturbSeed >> (n & 7)) & 3) + 1; ++burn)
            (void)scene.AllocActorId();
        // A `.wem` through the WEM entry point, so `--wem-profile` reaches it:
        // SpawnUnit's own sniff opens it at the document's default.
        auto* a = io::LooksLikeWemPath(path)
                      ? renderer.Loader().SpawnWem(ContentRef::FromPath(io::PathToUtf8(path)), wemProfile)
                      : renderer.Loader().SpawnUnit(io::PathToUtf8(path), Matrix44f::identity(), d4Outfit);
        if (!a)
            break;
        spawned.push_back(a);
        a->worldTransform = Matrix44f::translation({static_cast<f32>(n) * kInstanceSpacing, 0.0f, 0.0f});
    }
    return spawned;
}

void PrintDrawCounts(const dbg::DrawTrace& trace, u32 unresolved) {
    usize totalDraws = 0;
    i32 kinds[5] = {0, 0, 0, 0, 0};
    // SC2_PARTICLE_PLAN X0: particle draws whose shading model is M3Standard —
    // the SC2 particle dialect. A carrier with a firing emitter moves it off zero.
    i32 sc2Particles = 0;
    for (const auto& fr : trace.frames) {
        totalDraws += fr.draws.size();
        for (const auto& d : fr.draws) {
            if (d.producer < 5)
                ++kinds[d.producer];
            if (d.producer == static_cast<decltype(d.producer)>(dbg::TraceProducer::Particle) &&
                d.shadingModel == static_cast<decltype(d.shadingModel)>(dbg::TraceShadingModel::M3Standard))
                ++sc2Particles;
        }
    }
    std::cout << "[dtrace] " << totalDraws << " draw(s) over " << trace.frames.size()
              << " frame(s); kinds geoset=" << kinds[0] << " particle=" << kinds[1]
              << " ribbon=" << kinds[2] << " corn=" << kinds[3] << " sc2par=" << sc2Particles
              << " sc2par_unresolved=" << unresolved << " splat=" << kinds[4] << std::endl;
}

// The readbacks of the frames `--draw-trace-golden-mean` asks for, summed.
struct GoldenMean {
    std::vector<u32> sum;
    u32 frames = 0;

    bool Add(renderer::RenderPipeline& pipe, renderer::RenderTargetId tid) {
        std::vector<u8> rgba;
        i32 cw = 0, ch = 0;
        if (!pipe.ReadbackTarget(tid, rgba, cw, ch) || cw != kTraceTargetSize || ch != kTraceTargetSize)
            return false;
        sum.resize(rgba.size(), 0);
        for (usize p = 0; p < rgba.size(); ++p)
            sum[p] += rgba[p];
        ++frames;
        return true;
    }

    std::vector<u8> Mean() const {
        std::vector<u8> out(sum.size());
        for (usize p = 0; p < sum.size(); ++p)
            out[p] = static_cast<u8>((sum[p] + frames / 2) / frames);
        return out;
    }
};

// G4's frames: the readback at 1/8 size, averaged in linear light and written
// sRGB-encoded. An HD frame reads back linear, an SD one encoded.
class FrameWriter {
public:
    static constexpr i32 kScale = 8;

    bool Open(const std::string& path) {
        out_.open(path, std::ios::binary);
        return static_cast<bool>(out_);
    }
    bool Add(renderer::RenderPipeline& pipe, renderer::RenderTargetId tid, bool linear) {
        std::vector<u8> rgba;
        i32 w = 0, h = 0;
        if (!pipe.ReadbackTarget(tid, rgba, w, h) || w % kScale != 0 || h % kScale != 0)
            return false;
        const auto decode = [](u8 v) {
            const f64 c = v / 255.0;
            return c <= 0.04045 ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4);
        };
        const auto encode = [](f64 c) {
            c = std::clamp(c, 0.0, 1.0);
            const f64 e = c <= 0.0031308 ? c * 12.92 : 1.055 * std::pow(c, 1.0 / 2.4) - 0.055;
            return static_cast<u8>(std::lround(e * 255.0));
        };
        const i32 ow = w / kScale, oh = h / kScale;
        std::vector<u8> small(static_cast<usize>(ow * oh * 4));
        for (i32 y = 0; y < oh; ++y)
            for (i32 x = 0; x < ow; ++x) {
                f64 sum[4] = {};
                for (i32 dy = 0; dy < kScale; ++dy)
                    for (i32 dx = 0; dx < kScale; ++dx) {
                        const u8* p = &rgba[static_cast<usize>(((y * kScale + dy) * w + x * kScale + dx) * 4)];
                        for (i32 c = 0; c < 3; ++c)
                            sum[c] += linear ? p[c] / 255.0 : decode(p[c]);
                        sum[3] += p[3] / 255.0;
                    }
                u8* q = &small[static_cast<usize>((y * ow + x) * 4)];
                for (i32 c = 0; c < 3; ++c)
                    q[c] = encode(sum[c] / (kScale * kScale));
                q[3] = static_cast<u8>(std::lround(sum[3] / (kScale * kScale) * 255.0));
            }
        out_.write(reinterpret_cast<const char*>(small.data()), static_cast<std::streamsize>(small.size()));
        return static_cast<bool>(out_);
    }

private:
    std::ofstream out_;
};

// G2: the raw readback, written or compared byte for byte. @p mean, when it
// holds frames, stands in for the last frame's.
bool RecordOrCheckGolden(renderer::RenderPipeline& pipe, renderer::RenderTargetId tid,
                         const cli::DrawTraceOptions& o, const GoldenMean& mean) {
    std::vector<u8> rgba;
    i32 cw = 0, ch = 0;
    if (mean.frames > 0) {
        rgba = mean.Mean();
        std::cout << "[dtrace] golden is the mean of " << mean.frames << " frame(s)" << std::endl;
    } else if (!pipe.ReadbackTarget(tid, rgba, cw, ch) || cw != kTraceTargetSize ||
               ch != kTraceTargetSize) {
        std::cerr << "[dtrace] golden: ReadbackTarget unavailable on this backend" << std::endl;
        return false;
    }
    if (!o.recordPath.empty()) {
        std::ofstream out(o.goldenPath, std::ios::binary);
        out.write(reinterpret_cast<const char*>(rgba.data()), static_cast<std::streamsize>(rgba.size()));
        std::cout << "[dtrace] golden recorded -> " << o.goldenPath << std::endl;
        return true;
    }
    std::ifstream in(o.goldenPath, std::ios::binary);
    const std::vector<u8> ref((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    // Byte-exact on the raw readback. Do NOT sRGB-encode first: that many-to-one
    // map collapses distinguishable bright values onto one byte, hiding
    // regressions exactly where additive and emissive bugs live.
    if (ref.size() != rgba.size()) {
        std::cerr << "[dtrace] golden size differs: " << ref.size() << " vs " << rgba.size() << std::endl;
        return false;
    }
    usize diff = 0;
    for (usize p = 0; p < ref.size(); ++p)
        diff += (ref[p] != rgba[p]) ? 1 : 0;
    if (diff) {
        std::cerr << "[dtrace] golden differs in " << diff << " of " << ref.size() << " bytes" << std::endl;
        return false;
    }
    std::cout << "[dtrace] golden MATCH" << std::endl;
    return true;
}

} // namespace

i32 RunDrawTrace(const GateContext& ctx, const cli::DrawTraceOptions& o,
                 std::span<const std::filesystem::path> attachAnims, wem::ProfileId wemProfile,
                 ProductId game) {
    auto& renderer = ctx.renderer;
    auto& scene = ctx.scene;
    const cli::AnimScenario& anim = o.anim;

    if (ctx.model.empty()) {
        std::cerr << "[dtrace] --draw-trace needs a model path" << std::endl;
        return exit_code::kUsage;
    }
    if (o.recordPath.empty() && o.checkPath.empty() && o.framesOut.empty() && !anim.list &&
        !anim.particleList && !anim.ribbonList) {
        std::cerr << "[dtrace] pass --draw-trace-record <file> or --draw-trace-check <file>" << std::endl;
        return exit_code::kUsage;
    }
    auto& pipe = renderer.Pipeline();
    if (!InitDevice(pipe, ctx.backend, "dtrace"))
        return exit_code::kDevice;

    // After InitDevice, never before: the product selection repoints the content
    // root, and the engine's own `.bls` shaders read through the same provider.
    if (game != ProductId::Neutral)
        scene.GetContentProvider().SetGame(game);
    // Heroes alone, both slots naming it: with StarCraft II open beside it, a
    // texture both games ship by one name would resolve to StarCraft II's.
    if (o.game == "heroes") {
        auto& provider = scene.GetContentProvider();
        const std::string root = provider.HotsPath();
        provider.SetInstallPath(root);
        provider.SetHotsInstallPath(root);
    }

    const renderer::RenderTargetId tid = pipe.CreateOffscreenTarget(kTraceTargetSize, kTraceTargetSize);
    if (!tid) {
        std::cerr << "[dtrace] CreateOffscreenTarget failed" << std::endl;
        return exit_code::kDevice;
    }
    pipe.SetPrimaryTarget(tid);
    // G2 reads back through ReadbackTarget, which applies no conversion. The
    // capture ring has a GPU-side sRGB flag, so leaving it on would let an
    // encoding change silently re-baseline the golden.
    pipe.EnableFrameCapture(false);
    ApplyRenderArms(renderer, o);

    // The perturbation arm: a different first handle puts every actor in a
    // different hash bucket. Before the first spawn.
    if (o.perturbSeed > 0)
        scene.SeedActorIds(static_cast<model::ActorId>(o.perturbSeed));

    // Also the provider's disk search root (SetPE1BasePath sets both), which is
    // why --content-root lands here rather than at startup: the model's own
    // folder would otherwise overwrite it.
    scene.SetPE1BasePath(ctx.contentRoot.empty() ? ctx.model.parent_path()
                                                 : io::FsPathFromUtf8(ctx.contentRoot));
    draw_trace::DressD2rUnit(renderer, anim, ctx.model);
    draw_trace::SetOwLook(renderer, anim);
    const auto d4Outfit = draw_trace::D4OutfitFor(renderer, anim, ctx.model);
    const std::vector<model::Actor*> spawned =
        SpawnInstances(renderer, scene, ctx.model, o.instances, o.perturbSeed, wemProfile, d4Outfit.get());
    if (spawned.empty()) {
        std::cerr << "[dtrace] SpawnUnit failed: " << io::PathToUtf8(ctx.model) << std::endl;
        return exit_code::kSpawn;
    }
    model::Actor& hero = *spawned.front();
    draw_trace::ApplyD3Outfit(renderer, scene, spawned, anim, ctx.model, ctx.contentRoot);
    draw_trace::ApplyD2rParts(renderer, spawned, anim, ctx.model);
    draw_trace::SetOwParts(renderer, spawned, anim);
    draw_trace::ApplyD4Dye(renderer, spawned, anim);
    draw_trace::ApplyWmoDoodadSets(renderer, spawned, anim);
    if (const auto failed = draw_trace::AttachAnimations(scene, spawned, attachAnims))
        return *failed;

    if (auto* dnc = renderer.GetDncService())
        dnc->SetTimeOfDay(kTimeOfDay);

    auto& cam = scene.Camera();
    cam.SetOrbitalMode();
    cam.SetTarget(o.cameraTargetX, o.cameraTargetY, o.cameraTargetZ);
    cam.SetPitch(o.cameraPitch);
    // 0.7 unless a caller walks the camera round: a billboard is only a
    // billboard when the view moves, so the war3-diff arm renders several.
    cam.SetYaw(o.cameraYaw);
    cam.SetDistance(static_cast<f32>(o.cameraDistance));
    // Past the orbit's clamp (a WMO's far LOD levels), the orbit's direction
    // posed directly at the distance asked for.
    if (o.cameraDistance > renderer::Camera::kMaxDistance) {
        const Vector3f target = cam.GetTarget();
        const Vector3f dir = (cam.GetSource() - target) / cam.GetDistance();
        cam.SetDirectPose(target + dir * static_cast<f32>(o.cameraDistance), target);
    }
    if (o.cameraFar > 0.0f)
        cam.SetClip(cam.GetNearZ(), o.cameraFar);

    const Settle settle = SettleAssets(renderer, scene);
    if (!settle.settled) {
        std::cerr << "[dtrace] assets never settled after " << settle.iterations << " iterations"
                  << std::endl;
        return exit_code::kTraceIo;
    }
    std::cout << "[dtrace] " << io::PathToUtf8(ctx.model.filename()) << ": settled in "
              << settle.iterations << " iteration(s), " << (o.hd ? "HD" : "SD") << ", " << ctx.frames
              << " frames" << std::endl;
#if WDX_ENABLE_M2
    // The zone's cloud layers fade in over seconds, longer than a capture: each
    // starts where its chase settles.
    for (auto& cloud : renderer.Scene().WowZoneState().clouds)
        cloud.intensity = cloud.target;
#endif

    // The mesh overlay's selection arm, after the settle when the geosets exist.
    if (o.selectStride > 0)
        draw_trace::SelectMeshElements(renderer, spawned, o.selectStride);
    if (!o.weightView.empty() && !draw_trace::SetWeightView(renderer, spawned, o.weightView)) {
        std::cerr << "[dtrace] --draw-trace-weights: not a view[:node]: " << o.weightView << "\n";
        return 2;
    }
    if (!o.markGeosets.empty() && !draw_trace::MarkGeosets(renderer, spawned, o.markGeosets)) {
        std::cerr << "[dtrace] --draw-trace-mark: not a list of geoset ids: " << o.markGeosets
                  << std::endl;
        return exit_code::kUsage;
    }
    if (!o.onlyGeosets.empty() && !draw_trace::ShowOnlyGeosets(renderer, spawned, o.onlyGeosets)) {
        std::cerr << "[dtrace] --draw-trace-only: not a list of geoset ids: " << o.onlyGeosets
                  << std::endl;
        return exit_code::kUsage;
    }
    if (o.ghosts)
        for (auto* a : spawned)
            renderer.SetGhostHiddenGeosets(a->handle, true);
    if ((!o.elementDisplay.empty() || o.facePairs || o.edgeSelectStride > 0 ||
         !o.hoverKind.empty()) &&
        !draw_trace::ApplyModellingOverlay(renderer, spawned, o.elementDisplay, o.facePairs,
                                           o.edgeSelectStride, o.hoverKind))
        return exit_code::kUsage;
    if (o.edgeMarkStride > 0)
        draw_trace::MarkUvEdges(renderer, spawned, o.edgeMarkStride);
    if (!o.team.empty()) {
        i32 r = 0, g = 0, b = 0;
        if (std::sscanf(o.team.c_str(), "%d,%d,%d", &r, &g, &b) != 3)
            std::cerr << "[dtrace] --draw-trace-team: not r,g,b: " << o.team << std::endl;
        for (auto* a : spawned)
            a->SetTeamColor(static_cast<u8>(std::clamp(r, 0, 255)),
                            static_cast<u8>(std::clamp(g, 0, 255)),
                            static_cast<u8>(std::clamp(b, 0, 255)));
    }
    // One draw of a random effect: every emitter seeded from the run's seed and
    // its own id, and every PopcornFX effect made again under its seed.
    if (o.particleSeed > 0)
        for (auto* a : spawned)
            renderer.SeedEffects(a->handle, static_cast<u32>(o.particleSeed));

    // G5's scenario. After the settle, not at spawn: the animation source arrives
    // with the template, so a sequence table asked for earlier is empty.
    const auto seqs = hero.animation.Sequences();
    if (draw_trace::PrintListing(renderer, hero, seqs, anim)) {
        pipe.Shutdown();
        return exit_code::kPass;
    }
    draw_trace::ApplyScenario(renderer, spawned, seqs, anim);
    const i32 switchSeq = draw_trace::ResolveSequenceSpec(seqs, anim.switchSequence);
    const i32 layerSeq = draw_trace::ResolveSequenceSpec(seqs, anim.layerSequence);
    if (anim.probe)
        draw_trace::PrintProbeSetup(hero);

    // ---- Capture ----
    renderer::Viewport vp;
    vp.target = tid;
    vp.camera = &cam;
    vp.edgedFaces = o.edges;
    vp.antialias = true;

    auto& rec = dbg::DrawTraceRecorder::Instance();
    rec.Clear();
    rec.Begin();
    GoldenMean goldenMean;
    FrameWriter frameWriter;
    if (!o.framesOut.empty() && !frameWriter.Open(o.framesOut)) {
        std::cerr << "[dtrace] --draw-trace-frames-out: cannot write " << o.framesOut << std::endl;
        return exit_code::kTraceIo;
    }
    const i32 meanFrom = o.goldenPath.empty() || o.goldenMeanFrames <= 0
                             ? ctx.frames
                             : std::max(0, ctx.frames - o.goldenMeanFrames);
    bool needAppeared = false;
    const u64 arrivalAtStart = renderer.AssetArrivalCounter();
    for (i32 i = 0; i < ctx.frames; ++i) {
        // Before the update, so the frame this fires on is the first to render
        // with it; applied afterwards it would land a frame late and put the
        // baseline's blend curve out of step with the plan.
        if (i == anim.switchFrame && switchSeq >= 0) {
            for (auto* a : spawned)
                a->animation.SetActiveSequenceIndex(switchSeq);
            std::cout << "[dtrace] scenario: frame " << i << " switch -> [" << switchSeq << "] "
                      << seqs[static_cast<usize>(switchSeq)].name << std::endl;
        }
        if (i == anim.layerFrame && layerSeq >= 0) {
            renderer::animation::PlayDesc d;
            d.sequence = layerSeq;
            d.weight = anim.layerWeight;
            d.blendInMs = anim.layerBlendInMs;
            d.subtrack = anim.layerSubtrack;
            d.persistent = true; // survives the covered-play cull for the capture
            for (auto* a : spawned)
                a->animation.Playlist().Play(d, a->cursor.actorTimeMs);
            std::cout << "[dtrace] scenario: frame " << i << " layer + [" << layerSeq << "] "
                      << seqs[static_cast<usize>(layerSeq)].name << " @w" << anim.layerWeight;
            if (anim.layerSubtrack >= 0)
                std::cout << " subtrack " << anim.layerSubtrack;
            std::cout << std::endl;
        }
        if (o.fly != 0.0f) {
            const f32 x = o.fly * kTraceStep * static_cast<f32>(i + 1);
            for (usize n = 0; n < spawned.size(); ++n)
                spawned[n]->worldTransform =
                    Matrix44f::translation({static_cast<f32>(n) * kInstanceSpacing + x, 0.0f, 0.0f});
            cam.SetTarget(o.cameraTargetX + x, o.cameraTargetY, o.cameraTargetZ);
        }
        scene.Update(kTraceStep);
        renderer.Ticker().Tick(kTraceStep);
        if (anim.attachList && i == 0)
            draw_trace::PrintAttachments(hero);
        if (anim.probe && (i % 20) == 0)
            draw_trace::PrintProbeFrame(hero, i);
        rec.BeginFrame(i);
        pipe.RenderViewport(vp);
        pipe.Present(tid);
        if (!o.framesOut.empty() && !frameWriter.Add(pipe, tid, o.hd || o.sdHdr)) {
            std::cerr << "[dtrace] frames: ReadbackTarget unavailable on this backend" << std::endl;
            return exit_code::kDevice;
        }
        if (i >= meanFrom && !goldenMean.Add(pipe, tid)) {
            std::cerr << "[dtrace] golden: ReadbackTarget unavailable on this backend" << std::endl;
            return exit_code::kDevice;
        }
        // Each frame retired before the next: a headless target never ends a
        // frame, so the backend's per-frame uploads would pile up for the whole
        // capture.
        pipe.Gfx()->WaitIdle();
        // Deliberately no pump: a need raised mid-capture is bytes the frame
        // wanted and did not have, and which frame they land on is a function of
        // the disk. Re-acquiring a resident path is fine — every PE1 birth does —
        // so this watches arrivals, not acquires.
        if (renderer.AssetArrivalCounter() != arrivalAtStart)
            needAppeared = true;
    }
    rec.End();
    pipe.Gfx()->WaitIdle();

    if (needAppeared) {
        // A Diablo III type-1 system spawns a whole `.acr` per emission, and its
        // assets legitimately arrive mid-capture. Still fatal for a trace; a
        // switch for someone who only wants to look at the picture.
        std::cerr << "[dtrace] a new asset need appeared mid-capture — the trace would be "
                     "timing-dependent; "
                  << (o.allowLateAssets ? "continuing anyway (--draw-trace-allow-late-assets)"
                                        : "aborting rather than recording it")
                  << std::endl;
        // Past the teardown the normal end skips too: an asset still held (a
        // corn Mesh renderer's model) would free itself after the device.
        if (!o.allowLateAssets) {
            pipe.Shutdown();
            Exit(exit_code::kLateAsset);
        }
    }

    const dbg::DrawTrace& trace = rec.Trace();
    PrintDrawCounts(trace, rec.Unresolved());
#if WDX_ENABLE_M2
    // Where the eye stood among the WMOs, which the camera-inside effects follow.
    if (const auto& cam = scene.WowCameraWmo(); cam.location.inside) {
        std::cerr << "[dtrace] wmo camera: groups " << cam.location.groups[0] << " "
                  << cam.location.groups[1] << ", exterior portal " << cam.portalDistance
                  << ", fog " << (cam.fog ? "yes" : "no") << std::endl;
    }
    // Each WMO's liquids: where they lie, in WMO space, and what they draw as.
    for (const auto& [handle, actor] : scene.Actors().All()) {
        const auto wmo = actor ? std::dynamic_pointer_cast<io::WmoModelAdapter>(actor->animation.Source()) : nullptr;
        if (!wmo)
            continue;
        // Its LOD: the placement's level, and how many groups draw each level.
        if (const auto* table = dynamic_cast<const renderer::profiles::wow::WmoSurfaceTable*>(
                actor->render.surfaceTable.get());
            table && table->Lod().context.maxLod != 0) {
            std::array<u32, 5> perLevel{};
            for (const u32 l : table->Lod().current)
                ++perLevel[std::min<u32>(l, 4)];
            std::cerr << "[dtrace] wmo lod: placement " << table->Lod().wmoLod << ", groups per level " << perLevel[0]
                      << " " << perLevel[1] << " " << perLevel[2] << " " << perLevel[3] << " " << perLevel[4]
                      << ", fade distance " << table->Lod().sdfd << std::endl;
        }
        // Its detail doodads: the runs, the kinds, and the instances generated.
        if (const auto& details = wmo->DetailDoodads(); !details.empty()) {
            std::set<u32> kinds;
            usize instances = 0;
            for (const auto& geo : actor->render.gpuGeosets)
                instances += geo.instanceCount;
            for (const io::WmoDetailRef& d : details)
                kinds.insert(d.doodad);
            std::cerr << "[dtrace] wmo detail doodads: " << details.size() << " batches, " << kinds.size()
                      << " kinds, " << instances << " instances" << std::endl;
        }
        for (const io::WmoLiquidRef& l : wmo->Liquids()) {
            const auto& g = wmo->SourceModel().groups[l.group];
            if (!g || !g->liquid)
                continue;
            const auto& q = *g->liquid;
            f32 lo = std::numeric_limits<f32>::max(), hi = std::numeric_limits<f32>::lowest();
            for (const auto& v : q.vertices) {
                lo = std::min(lo, v.height);
                hi = std::max(hi, v.height);
            }
            std::cerr << "[dtrace] wmo liquid: group " << l.group << ", type " << l.type
                      << (l.exterior ? " exterior" : " interior") << ", corner " << q.corner.x << " "
                      << q.corner.y << ", tiles " << q.xTiles << "x" << q.yTiles << ", heights " << lo
                      << " to " << hi << std::endl;
        }
    }
    // The local lights the buffer summed on the last frame, WMOs' and models'.
    if (const auto lights = renderer::profiles::wow::CollectWowPointLights(scene.Actors().All());
        !lights.empty()) {
        usize spots = 0;
        for (const auto& l : lights)
            spots += l.spot ? 1 : 0;
        std::cerr << "[dtrace] local lights: " << lights.size() << " (" << spots << " spot)" << std::endl;
    }
#endif

    bool pass = true;
    std::string err;
    if (!o.recordPath.empty()) {
        if (!dbg::WriteTrace(trace, o.recordPath, err)) {
            std::cerr << "[dtrace] " << err << std::endl;
            pipe.Shutdown();
            Exit(exit_code::kTraceIo);
        }
        std::cout << "[dtrace] recorded -> " << o.recordPath << std::endl;
    }
    if (!o.checkPath.empty()) {
        dbg::DrawTrace baseline;
        if (!dbg::ReadTrace(baseline, o.checkPath, err)) {
            std::cerr << "[dtrace] " << err << std::endl;
            pipe.Shutdown();
            Exit(exit_code::kTraceIo);
        }
        dbg::CompareTolerance tol;
        if (o.distanceTol > 0.0f) {
            tol.distance = o.distanceTol;
            tol.requireCbHash = false;
        }
        std::string report;
        pass = dbg::CompareTraces(baseline, trace, tol, report);
        std::cout << "[dtrace] " << (pass ? "MATCH" : "DIFF") << ": " << report << std::endl;
    }
    if (!o.goldenPath.empty() && !RecordOrCheckGolden(pipe, tid, o, goldenMean))
        pass = false;

    std::cout << "[dtrace] " << (pass ? "PASS" : "FAIL") << std::endl;
    pipe.Shutdown();
    Exit(pass ? exit_code::kPass : exit_code::kDrawTraceFail);
}

} // namespace whiteout::flakes::harness
