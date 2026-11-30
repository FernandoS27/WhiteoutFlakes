#include "harness/effect_stage_check.h"

#include "app/viewer_app.h"
#include "documents/document_manager.h"
#include "documents/playback_controller.h"
#include "edit/anim_channels.h"
#include "edit/create_commit.h"
#include "edit/drawn_file.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/edit_space.h"
#include "edit/edit_units.h"
#include "edit/effect_clock.h"
#include "edit/effect_edits.h"
#include "edit/effect_gizmo_math.h"
#include "edit/effect_life.h"
#include "edit/effect_look.h"
#include "edit/effect_stage_doc.h"
#include "edit/effect_view.h"
#include "edit/ribbon_forecast_view.h"
#include "edit/viewport_profile.h"
#include "io/m3/m3_model_adapter.h"
#include "io/wem/wem_export.h"
#include "io/wem/wem_import.h"
#include "renderer/assets/replaceable_texture_manager.h"
#include "renderer/camera.h"
#include "renderer/frame_ticker.h"
#include "renderer/model/model_instance.h"
#include "renderer/model/model_loader.h"
#include "renderer/particle/base/particle2_emitter.h"
#include "renderer/particle/output/particle_draw.h"
#include "renderer/particle/output/particle_geometry.h"
#include "renderer/particle/particle_service.h"
#include "renderer/particle/sc2/sc2_compose.h"
#include "renderer/render_pipeline.h"
#include "renderer/render_service.h"
#include "renderer/render_settings.h"
#include "renderer/ribbon/ribbon_emitter.h"
#include "renderer/ribbon/ribbon_forecast.h"
#include "renderer/ribbon/ribbon_service.h"
#include "renderer/sc2/sc2_constants.h"
#include "renderer/scene_manager.h"
#include "ui/viewer_ui.h"
#include "ui/workspaces/effects/effect_stage.h"
#include "whiteout/flakes/util/path_utf8.h"

#include "gfx/gfx.h"

#include <whiteout/models/m3/parser.h>
#include <whiteout/models/m3/writer.h>
#include <whiteout/models/wem/anim/track_read.h>
#include <whiteout/models/wem/converters.h>

#include <algorithm>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace whiteout::flakes {

namespace {

namespace wem = ::whiteout::models::wem;
using renderer::EffectInspect;
using renderer::EffectKind;

enum class Verdict : u8 { Pass, Fail, Skip };

struct Outcome {
    Verdict verdict = Verdict::Pass;
    std::string detail;
};

Outcome Say(Verdict verdict, const char* format, ...) {
    char text[4096];
    va_list args;
    va_start(args, format);
    std::vsnprintf(text, sizeof(text), format, args);
    va_end(args);
    return {verdict, text};
}

struct Ctx {
    ViewerApp& app;
    renderer::RenderService& service;
    const Document& doc;
    std::string modelPath;
    const edit::EditSession* session = nullptr;
};

void WaitIdle(renderer::RenderService& service) {
    if (auto* gfx = service.Pipeline().Gfx())
        gfx->WaitIdle();
}

/// The first effect of @p kind in the session's model, in tree order.
u32 FirstEffect(const Ctx& c, wem::NodeKind kind) {
    if (!c.session)
        return wem::kInvalidNode;
    const wem::Document& document = c.session->Document();
    const u32 model = c.session->ModelIndex();
    for (const u32 n : edit::EffectNodes(document, model, c.session->DrawnProfile()))
        if (document.models[model].nodes.nodes[n].kind == kind)
            return n;
    return wem::kInvalidNode;
}

/// The id the stage gives @p effect: its index among the stage's effects of its
/// kind, which is the order `toMdx` writes them.
i32 StageId(const edit::StageDocument& stage, u32 effect) {
    const wem::NodeTree& tree = stage.document.models[0].nodes;
    wem::NodeKind kind = wem::NodeKind::Helper;
    for (const edit::StageDocument::Emitter& e : stage.emitters)
        if (e.source == effect)
            kind = tree.nodes[e.stage].kind;
    i32 id = 0;
    for (u32 n = 0; n < tree.size(); ++n) {
        if (tree.nodes[n].kind != kind)
            continue;
        for (const edit::StageDocument::Emitter& e : stage.emitters)
            if (e.stage == n && e.source == effect)
                return id;
        ++id;
    }
    return -1;
}

/// A scene of the check's own holding one stage document: the stage's recipe
/// without its UI.
struct StageScene {
    Ctx& c;
    renderer::SceneId id = 0;
    u32 actor = 0;
    wem::ProfileId profile = wem::ProfileId::Wc3Classic;
    edit::StageDocument stage;
    i32 sequence = -1;
    /// The global loops' clock, pinned as the workspace's stage pins it.
    i32 globalMs = 0;

    explicit StageScene(Ctx& ctx) : c(ctx) {}
    ~StageScene() {
        if (!id)
            return;
        WaitIdle(c.service);
        c.service.DestroyScene(id);
        c.service.SetActiveScene(c.doc.scene);
    }
    StageScene(const StageScene&) = delete;
    StageScene& operator=(const StageScene&) = delete;

    bool Build(u32 effect, const edit::StageOptions& options, const wem::Document* source = nullptr) {
        const wem::Document& from = source ? *source : c.session->Document();
        profile = c.session->DrawnProfile();
        std::optional<edit::StageDocument> built =
            edit::BuildEffectStageDocument(from, c.session->ModelIndex(), profile, effect, options);
        if (!built)
            return false;
        stage = std::move(*built);
        // The first animation it emits in, as the stage's pick does.
        sequence = -1;
        const std::vector<u8> emits = edit::EmitsIn(from, c.session->ModelIndex(), effect);
        for (u32 clip = 0; clip < emits.size() && sequence < 0; ++clip)
            if (emits[clip])
                sequence = edit::SequenceOfClip(from, c.session->ModelIndex(), clip);
        if (!id) {
            id = c.service.CreateScene();
            // As the Effects stage keeps it: a ribbon forecast starts mid-run.
            c.service.KeepRibbonHistory(id, static_cast<u32>(edit::kForecastMaxSeconds * 120.0f) + 8u);
            renderer::SceneManager& scene = c.service.SceneAt(id);
            scene.SetContentProvider(c.doc.provider);
            scene.SetRenderMode(wem::IsWc3Hd(profile) ? RenderMode::HD : RenderMode::SD);
            c.service.SetActiveScene(id);
            c.service.EnsureWc3GameData();
            c.service.SetActiveScene(c.doc.scene);
        }
        return true;
    }

    renderer::model::Actor* Spawn(bool keep = false, std::optional<u32> cornSeed = std::nullopt) {
        io::WemDocument staged;
        staged.document = stage.document;
        staged.name = "effect stage";
        c.service.SetActiveScene(id);
        renderer::model::Actor* spawned =
            actor ? c.service.Loader().RespawnWemDocument(actor, staged, profile, Matrix44f::identity(), {},
                                                          /*oneSet=*/false, keep, cornSeed)
                  : c.service.Loader().SpawnWemDocument(staged, profile, Matrix44f::identity(), {},
                                                        /*oneSet=*/false);
        c.service.SetActiveScene(c.doc.scene);
        if (!spawned)
            return nullptr;
        actor = spawned->handle;
        if (!keep)
            globalMs = 0;
        spawned->globalClockMs = globalMs;
        if (sequence >= 0)
            spawned->animation.Play(sequence, 0);
        return spawned;
    }

    renderer::model::Actor* Actor() {
        return c.service.SceneAt(id).Actors().Find(actor);
    }

    /// Until the stage's assets go quiet: a PopcornFX effect binds when its
    /// `.pkb` arrives.
    void Settle() {
        u64 last = ~0ull;
        i32 quiet = 0;
        for (i32 i = 0; i < 2000 && quiet < 16; ++i) {
            c.service.SetActiveScene(id);
            if (auto* cp = c.service.SceneAt(id).ActiveContentProvider())
                cp->Pump();
            c.service.PumpAssetsViaProvider();
            c.service.Ticker().Tick(c.service.SceneAt(id), 0.0f);
            c.service.SetActiveScene(id);
            c.service.Loader().CommitPendingUploads();
            const u64 activity = c.service.AssetActivityCounter();
            quiet = activity == last ? quiet + 1 : 0;
            last = activity;
        }
        c.service.SetActiveScene(c.doc.scene);
    }

    static std::vector<i32> Steps(f32 seconds) {
        std::vector<i32> ms;
        const u64 steps = edit::EffectStepsTo(60, static_cast<i64>(seconds * 1000.0f));
        for (u64 i = 0; i < steps; ++i)
            ms.push_back(edit::EffectStepMs(60, i));
        return ms;
    }

    void Advance(f32 seconds) {
        AdvanceSteps(Steps(seconds));
    }

    /// One step at a time, the global loops on the stage's clock.
    void AdvanceSteps(const std::vector<i32>& steps) {
        renderer::RenderService::AdvanceOptions options;
        options.silent = true;
        for (const i32 ms : steps) {
            globalMs += ms;
            if (renderer::model::Actor* a = Actor())
                a->globalClockMs = globalMs;
            const i32 one[] = {ms};
            c.service.AdvanceScene(id, one, options);
        }
    }

    bool Inspect(EffectKind kind, i32 emitter, EffectInspect& out, u32 what = renderer::kInspectAll) {
        const Matrix44f view = c.service.SceneAt(id).Camera().GetViewMatrix();
        return c.service.InspectEmitter(id, actor, kind, emitter, view, what, out);
    }

    /// What the live PopcornFX instance has spawned, and which instance it is.
    EffectInspect Corn(i32 emitter) {
        EffectInspect out;
        Inspect(EffectKind::Corn, emitter, out, renderer::kInspectBounds);
        return out;
    }

    /// One zero-length step: a frame that renders without the clock moving.
    void Hold() {
        const i32 zero[] = {0};
        c.service.AdvanceScene(id, zero);
    }
};

bool SamePositions(const EffectInspect& a, const EffectInspect& b, f32 tolerance = 0.0f) {
    if (a.particles.size() != b.particles.size())
        return false;
    for (usize i = 0; i < a.particles.size(); ++i) {
        const Vector3f d = a.particles[i].position - b.particles[i].position;
        if (std::abs(d.x) > tolerance || std::abs(d.y) > tolerance || std::abs(d.z) > tolerance)
            return false;
    }
    return true;
}

/// Half a particle's life, at most a second: when an emitter's particles are
/// surely in the air.
f32 Midlife(const Ctx& c, u32 effect) {
    const auto& node = c.session->Document().models[c.session->ModelIndex()].nodes.nodes[effect];
    if (const auto* pre2 = std::get_if<wem::Wc3ParticleEmitter2Payload>(&node.payload))
        return std::clamp(pre2->lifespan * 0.5f, 0.05f, 1.0f);
    if (const auto* sc2 = std::get_if<wem::Sc2ParticleEmitterPayload>(&node.payload))
        return std::clamp(sc2->lifetime.initValue * 0.5f, 0.05f, 1.0f);
    return 1.0f;
}

edit::StageOptions Always() {
    edit::StageOptions options;
    options.emit = edit::EffectEmit::Always;
    return options;
}

// ---- E0 ---------------------------------------------------------------------------

/// The replaceable registry is service-wide and handles are per scene: an actor
/// of a second scene under the document actor's handle must not take the
/// document actor's entry, or the document actor's team colour stops re-baking
/// once the other scene goes.
Outcome ReplaceablesPerScene(Ctx& c) {
    renderer::model::Actor* actor = c.app.Playback().FocusActor();
    if (!actor)
        return Say(Verdict::Skip, "no focus actor");
    i32 texture = -1;
    for (const auto& [id, staged] : actor->render.stagedTextures)
        if (staged.replaceableId == 1 && (texture < 0 || id < texture))
            texture = id;
    if (texture < 0)
        return Say(Verdict::Skip, "the model has no team-colour texture");

    renderer::RenderService& rs = c.service;
    const renderer::SceneId other = rs.CreateScene();
    rs.SceneAt(other).SetContentProvider(c.doc.provider);
    rs.SceneAt(other).SeedActorIds(actor->handle);
    rs.SetActiveScene(other);
    const renderer::model::Actor* twin = rs.Loader().SpawnUnit(c.modelPath);
    rs.SetActiveScene(c.doc.scene);
    const u32 twinHandle = twin ? twin->handle : 0;

    const u32 before = actor->teamColor;
    actor->SetTeamColor(0, 255, 0);
    WaitIdle(rs);
    rs.DestroyScene(other);
    rs.Replaceables().RebakeDirtyActors();
    const renderer::model::StagedTexture& staged = actor->render.stagedTextures[texture];
    const bool green = staged.pixels.size() >= 4 && staged.pixels[0] == 0 && staged.pixels[1] == 255 &&
                       staged.pixels[2] == 0;
    actor->SetTeamColor(static_cast<u8>(before & 0xFF), static_cast<u8>((before >> 8) & 0xFF),
                        static_cast<u8>((before >> 16) & 0xFF));
    rs.Replaceables().RebakeDirtyActors();

    if (twinHandle != actor->handle)
        return Say(Verdict::Fail, "the second scene's actor took handle %u, not the document's %u", twinHandle,
                   actor->handle);
    if (!green)
        return Say(Verdict::Fail, "texture %d of actor %u kept its old colour after the other scene went", texture,
                   actor->handle);
    return Say(Verdict::Pass, "texture %d of actor %u re-baked green after scene %u went", texture,
               actor->handle, other);
}

// ---- E4 ---------------------------------------------------------------------------

/// Ticks add up and the simulate takes them: two ticks before one simulate
/// advance as far as two steps, and a second simulate of no tick advances
/// nothing more.
Outcome CornPendingDt(Ctx& c) {
    const u32 effect = FirstEffect(c, wem::NodeKind::Wc3CornEmitter);
    if (effect == wem::kInvalidNode)
        return Say(Verdict::Skip, "no PopcornFX emitter");
    StageScene a(c);
    StageScene b(c);
    if (!a.Build(effect, Always()) || !b.Build(effect, Always()) || !a.Spawn(false, 7u) || !b.Spawn(false, 7u))
        return Say(Verdict::Fail, "the stage did not spawn");
    a.Settle();
    b.Settle();
    a.Advance(0.5f);
    b.Advance(0.5f);
    const i32 id = StageId(a.stage, effect);
    // A: two ticks of 17 ms, then one zero step simulates what they left, then
    // another simulates nothing.
    renderer::SceneManager& scene = c.service.SceneAt(a.id);
    for (int i = 0; i < 2; ++i) {
        scene.Update(0.017f);
        c.service.Ticker().Tick(scene, 0.017f);
    }
    a.Hold();
    const u64 once = a.Corn(id).spawned;
    a.Hold();
    const u64 twice = a.Corn(id).spawned;
    // B: the same 34 ms as two steps.
    const i32 steps[] = {17, 17};
    c.service.AdvanceScene(b.id, steps);
    c.service.SetActiveScene(c.doc.scene);
    const u64 stepped = b.Corn(id).spawned;
    if (once != stepped)
        return Say(Verdict::Fail, "spawned %llu after two ticks and one simulate, %llu stepped twice",
                   static_cast<unsigned long long>(once), static_cast<unsigned long long>(stepped));
    if (twice != once)
        return Say(Verdict::Fail, "a simulate of no tick spawned %llu more", static_cast<unsigned long long>(twice - once));
    return Say(Verdict::Pass, "spawned %llu both ways, nothing more after a second simulate",
               static_cast<unsigned long long>(once));
}

/// A paused effect renders any number of zero steps, and none of them may
/// finish it.
Outcome CornPausedSurvives(Ctx& c) {
    const u32 effect = FirstEffect(c, wem::NodeKind::Wc3CornEmitter);
    if (effect == wem::kInvalidNode)
        return Say(Verdict::Skip, "no PopcornFX emitter");
    StageScene s(c);
    if (!s.Build(effect, Always()) || !s.Spawn(false, 7u))
        return Say(Verdict::Fail, "the stage did not spawn");
    s.Settle();
    s.Advance(1.0f);
    const i32 id = StageId(s.stage, effect);
    const bool liveBefore = s.Corn(id).instance != 0;
    for (int i = 0; i < 600; ++i)
        s.Hold();
    const bool liveAfter = s.Corn(id).instance != 0;
    if (!liveBefore)
        return Say(Verdict::Fail, "no live instance after a second of play");
    if (!liveAfter)
        return Say(Verdict::Fail, "600 zero steps finished the instance");
    return Say(Verdict::Pass, "the instance is live after 600 zero steps");
}

// ---- E2 ---------------------------------------------------------------------------

/// AdvanceScene's steps are the frame loop's: the same document under the same
/// handle, advanced by AdvanceScene in one scene and by Update + Tick per step
/// in another, holds the same particles.
Outcome AdvanceEqualsFrames(Ctx& c) {
    const u32 effect = FirstEffect(c, wem::NodeKind::Wc3ParticleEmitter2);
    if (effect == wem::kInvalidNode)
        return Say(Verdict::Skip, "no particle emitter 2");
    StageScene a(c);
    StageScene b(c);
    if (!a.Build(effect, Always()) || !b.Build(effect, Always()) || !a.Spawn() || !b.Spawn())
        return Say(Verdict::Fail, "the stage did not spawn");
    if (a.actor != b.actor)
        return Say(Verdict::Fail, "the two stages took handles %u and %u", a.actor, b.actor);
    a.Settle();
    b.Settle();
    const std::vector<i32> steps = StageScene::Steps(Midlife(c, effect));
    c.service.AdvanceScene(a.id, steps);
    renderer::SceneManager& scene = c.service.SceneAt(b.id);
    for (const i32 ms : steps) {
        scene.Update(static_cast<f32>(ms) * 0.001f);
        c.service.Ticker().Tick(scene, static_cast<f32>(ms) * 0.001f);
    }
    c.service.SetActiveScene(c.doc.scene);
    const i32 id = StageId(a.stage, effect);
    EffectInspect ia, ib;
    if (!a.Inspect(EffectKind::Particle, id, ia) || !b.Inspect(EffectKind::Particle, id, ib))
        return Say(Verdict::Fail, "emitter %d is not in the stage", id);
    if (ia.particles.empty())
        return Say(Verdict::Fail, "no particle at midlife, at the largest rate");
    if (!SamePositions(ia, ib))
        return Say(Verdict::Fail, "%zu particles stepped against %zu framed, positions differ", ia.particles.size(),
                   ib.particles.size());
    return Say(Verdict::Pass, "%zu particles at identical positions after %zu steps", ia.particles.size(),
               steps.size());
}

/// The caller's active scene comes back, not the default one.
Outcome AdvanceRestoresScene(Ctx& c) {
    const u32 effect = FirstEffect(c, wem::NodeKind::Wc3ParticleEmitter2);
    if (effect == wem::kInvalidNode)
        return Say(Verdict::Skip, "no particle emitter 2");
    StageScene s(c);
    if (!s.Build(effect, Always()) || !s.Spawn())
        return Say(Verdict::Fail, "the stage did not spawn");
    const renderer::SceneId third = c.service.CreateScene();
    c.service.SetActiveScene(third);
    s.Advance(0.1f);
    const renderer::SceneId after = c.service.ActiveSceneId();
    c.service.SetActiveScene(c.doc.scene);
    WaitIdle(c.service);
    c.service.DestroyScene(third);
    if (after != third)
        return Say(Verdict::Fail, "scene %u was active after AdvanceScene, not the caller's %u", after, third);
    return Say(Verdict::Pass, "the caller's scene %u is active again", third);
}

/// A scene nothing has rendered still runs its PopcornFX effect.
Outcome AdvanceRunsCorn(Ctx& c) {
    const u32 effect = FirstEffect(c, wem::NodeKind::Wc3CornEmitter);
    if (effect == wem::kInvalidNode)
        return Say(Verdict::Skip, "no PopcornFX emitter");
    StageScene s(c);
    if (!s.Build(effect, Always()) || !s.Spawn())
        return Say(Verdict::Fail, "the stage did not spawn");
    s.Settle();
    s.Advance(2.0f);
    EffectInspect inspect;
    const i32 id = StageId(s.stage, effect);
    const bool found = s.Inspect(EffectKind::Corn, id, inspect);
    const u64 spawned = inspect.spawned;
    if (!found)
        return Say(Verdict::Fail, "emitter %d is not in the stage", id);
    if (spawned == 0)
        return Say(Verdict::Fail, "nothing spawned in two seconds");
    const bool finite = !inspect.hasBounds || (std::isfinite(inspect.boundsMin.x) && std::isfinite(inspect.boundsMax.z));
    if (!finite)
        return Say(Verdict::Fail, "the effect's bounds are not finite");
    return Say(Verdict::Pass, "spawned %llu, %d alive, in a scene never rendered",
               static_cast<unsigned long long>(spawned), inspect.alive);
}

// ---- E1 ---------------------------------------------------------------------------

/// A speed change mid-flight respawns keeping the pool: the live count never
/// reaches 0 and the particles in flight hold their positions in that frame.
Outcome RespawnKeepsParticles(Ctx& c) {
    const u32 effect = FirstEffect(c, wem::NodeKind::Wc3ParticleEmitter2);
    if (effect == wem::kInvalidNode)
        return Say(Verdict::Skip, "no particle emitter 2");
    StageScene s(c);
    if (!s.Build(effect, Always()) || !s.Spawn())
        return Say(Verdict::Fail, "the stage did not spawn");
    s.Settle();
    s.Advance(Midlife(c, effect));
    const i32 id = StageId(s.stage, effect);
    EffectInspect before;
    s.Inspect(EffectKind::Particle, id, before);

    wem::Document edited = c.session->Document();
    auto& node = edited.models[c.session->ModelIndex()].nodes.nodes[effect];
    if (auto* pre2 = std::get_if<wem::Wc3ParticleEmitter2Payload>(&node.payload))
        pre2->speed = pre2->speed * 2.0f + 10.0f;
    if (!s.Build(effect, Always(), &edited) || !s.Spawn(/*keep=*/true))
        return Say(Verdict::Fail, "the respawn failed");
    EffectInspect after;
    s.Inspect(EffectKind::Particle, id, after);
    s.Advance(Midlife(c, effect) * 0.1f);
    EffectInspect later;
    s.Inspect(EffectKind::Particle, id, later);
    if (before.particles.empty())
        return Say(Verdict::Fail, "no particle before the edit");
    if (!SamePositions(before, after))
        return Say(Verdict::Fail, "%zu particles before the respawn, %zu after, or they moved",
                   before.particles.size(), after.particles.size());
    if (later.particles.empty())
        return Say(Verdict::Fail, "the live count reached 0 after the edit");
    return Say(Verdict::Pass, "%zu particles kept in place across the respawn, %zu a tenth later",
               before.particles.size(), later.particles.size());
}

/// A ribbon's edges survive a respawn that keeps state.
Outcome RespawnKeepsEdges(Ctx& c) {
    const u32 effect = FirstEffect(c, wem::NodeKind::Wc3RibbonEmitter);
    if (effect == wem::kInvalidNode)
        return Say(Verdict::Skip, "no ribbon emitter");
    edit::StageOptions options = Always();
    options.motion = edit::EffectMotion::Model;
    StageScene s(c);
    if (!s.Build(effect, options) || !s.Spawn())
        return Say(Verdict::Fail, "the stage did not spawn");
    s.Settle();
    s.Advance(0.5f);
    const i32 id = StageId(s.stage, effect);
    EffectInspect before;
    s.Inspect(EffectKind::Ribbon, id, before);
    if (!s.Spawn(/*keep=*/true))
        return Say(Verdict::Fail, "the respawn failed");
    EffectInspect after;
    s.Inspect(EffectKind::Ribbon, id, after);
    if (before.edges.empty())
        return Say(Verdict::Skip, "the ribbon laid no edge in its first emitting animation");
    if (after.edges.size() != before.edges.size())
        return Say(Verdict::Fail, "%zu edges before the respawn, %zu after", before.edges.size(), after.edges.size());
    return Say(Verdict::Pass, "%zu edges kept across the respawn", after.edges.size());
}

/// A PopcornFX runtime survives a respawn that changes nothing it was made from.
Outcome RespawnKeepsCorn(Ctx& c) {
    const u32 effect = FirstEffect(c, wem::NodeKind::Wc3CornEmitter);
    if (effect == wem::kInvalidNode)
        return Say(Verdict::Skip, "no PopcornFX emitter");
    StageScene s(c);
    if (!s.Build(effect, Always()) || !s.Spawn())
        return Say(Verdict::Fail, "the stage did not spawn");
    s.Settle();
    s.Advance(1.0f);
    const i32 id = StageId(s.stage, effect);
    const EffectInspect before = s.Corn(id);
    if (!s.Spawn(/*keep=*/true))
        return Say(Verdict::Fail, "the respawn failed");
    const EffectInspect after = s.Corn(id);
    const u64 runtimeBefore = before.instance, runtimeAfter = after.instance;
    const u64 spawnedBefore = before.spawned, spawnedAfter = after.spawned;
    if (!runtimeBefore)
        return Say(Verdict::Fail, "no live instance before the respawn");
    if (runtimeAfter != runtimeBefore || spawnedAfter != spawnedBefore)
        return Say(Verdict::Fail, "the runtime was replaced (spawned %llu before, %llu after)",
                   static_cast<unsigned long long>(spawnedBefore), static_cast<unsigned long long>(spawnedAfter));
    return Say(Verdict::Pass, "the same runtime, %llu spawned, across the respawn",
               static_cast<unsigned long long>(spawnedAfter));
}

/// A hundred respawns hold nothing: replaceable slots, asset slots and actors
/// are where they were.
Outcome RespawnLeaksNothing(Ctx& c) {
    const wem::Document& document = c.session->Document();
    const std::vector<u32> effects =
        edit::EffectNodes(document, c.session->ModelIndex(), c.session->DrawnProfile());
    if (effects.empty())
        return Say(Verdict::Skip, "no effect");
    StageScene s(c);
    if (!s.Build(effects.front(), Always()) || !s.Spawn())
        return Say(Verdict::Fail, "the stage did not spawn");
    s.Settle();
    s.Advance(0.2f);
    const auto replaceables = c.service.Replaceables().DebugSnapshot();
    const auto topLevel = [&] {
        usize n = 0;
        for (const auto& [h, a] : c.service.SceneAt(s.id).Actors().All())
            n += a->parent == 0 ? 1u : 0u;
        return n;
    };
    const usize actors = topLevel();
    for (int i = 0; i < 100; ++i) {
        if (!s.Spawn(/*keep=*/i % 2 == 0))
            return Say(Verdict::Fail, "respawn %d failed", i);
        s.Advance(0.017f);
    }
    s.Settle();
    const auto replaceablesAfter = c.service.Replaceables().DebugSnapshot();
    const usize actorsAfter = topLevel();
    if (replaceablesAfter.models != replaceables.models || replaceablesAfter.slots != replaceables.slots)
        return Say(Verdict::Fail, "replaceables %zu/%zu before, %zu/%zu after", replaceables.models,
                   replaceables.slots, replaceablesAfter.models, replaceablesAfter.slots);
    if (actorsAfter != actors)
        return Say(Verdict::Fail, "%zu actors in the stage before, %zu after", actors, actorsAfter);
    return Say(Verdict::Pass, "100 respawns: replaceables %zu/%zu and %zu actors unchanged", replaceables.models,
               replaceables.slots, actors);
}

// ---- E3 ---------------------------------------------------------------------------

Outcome InspectUnknownScene(Ctx& c) {
    EffectInspect out;
    const bool found = c.service.InspectEmitter(0xFFFFFF0u, 1, EffectKind::Particle, 0, Matrix44f::identity(),
                                                renderer::kInspectAll, out);
    return found ? Say(Verdict::Fail, "an unknown scene answered") : Say(Verdict::Pass, "an unknown scene is a miss");
}

/// The quads E3 hands back are the build's: the service's own geometry for
/// the same camera, the emitter's slice of it.
Outcome InspectQuadsAreBuilt(Ctx& c) {
    const u32 effect = FirstEffect(c, wem::NodeKind::Wc3ParticleEmitter2);
    if (effect == wem::kInvalidNode)
        return Say(Verdict::Skip, "no particle emitter 2");
    StageScene s(c);
    if (!s.Build(effect, Always()) || !s.Spawn())
        return Say(Verdict::Fail, "the stage did not spawn");
    s.Settle();
    s.Advance(Midlife(c, effect));
    const i32 id = StageId(s.stage, effect);
    EffectInspect inspect;
    s.Inspect(EffectKind::Particle, id, inspect);
    const Matrix44f view = c.service.SceneAt(s.id).Camera().GetViewMatrix();
    c.service.SetActiveScene(s.id);
    std::vector<renderer::Vertex> verts;
    std::vector<renderer::particle::EmitterDrawList> draws;
    c.service.Particles().BuildGeometry(view, {verts, draws});
    c.service.SetActiveScene(c.doc.scene);
    i32 offset = -1, count = 0;
    for (const auto& dl : draws)
        if (dl.model == s.actor && dl.emitterId == id) {
            offset = dl.vertexOffset;
            count = dl.vertexCount;
        }
    if (inspect.quads.empty() || offset < 0)
        return Say(Verdict::Fail, "%zu inspected vertices; the build drew %d", inspect.quads.size(), count);
    if (static_cast<i32>(inspect.quads.size()) != count ||
        std::memcmp(inspect.quads.data(), verts.data() + offset, sizeof(renderer::Vertex) * static_cast<usize>(count)) != 0)
        return Say(Verdict::Fail, "%zu inspected vertices differ from the build's %d", inspect.quads.size(), count);
    return Say(Verdict::Pass, "%d vertices, identical to the build's", count);
}

/// Every particle the pool holds is handed back, with the edges' tick bit set
/// on the edges the tick laid.
Outcome InspectCounts(Ctx& c) {
    const u32 ribbon = FirstEffect(c, wem::NodeKind::Wc3RibbonEmitter);
    if (ribbon == wem::kInvalidNode)
        return Say(Verdict::Skip, "no ribbon emitter");
    edit::StageOptions options = Always();
    options.motion = edit::EffectMotion::Model;
    StageScene s(c);
    if (!s.Build(ribbon, options) || !s.Spawn())
        return Say(Verdict::Fail, "the stage did not spawn");
    s.Settle();
    s.Advance(0.5f);
    EffectInspect inspect;
    s.Inspect(EffectKind::Ribbon, StageId(s.stage, ribbon), inspect);
    u32 ticked = 0;
    for (const EffectInspect::Edge& e : inspect.edges)
        ticked += e.byTick ? 1u : 0u;
    if (inspect.edges.empty())
        return Say(Verdict::Skip, "the ribbon laid no edge");
    if (ticked == 0)
        return Say(Verdict::Fail, "%zu edges, none laid by the tick", inspect.edges.size());
    if (ticked > StageScene::Steps(0.5f).size())
        return Say(Verdict::Fail, "%u tick edges in %zu ticks", ticked, StageScene::Steps(0.5f).size());
    return Say(Verdict::Pass, "%zu edges, %u by the tick, trail life %.2f s", inspect.edges.size(), ticked,
               static_cast<double>(inspect.trailLife));
}

// ---- E5 ---------------------------------------------------------------------------

/// Two restarts with one fixed seed play the same effect.
Outcome CornSeedReplays(Ctx& c) {
    const u32 effect = FirstEffect(c, wem::NodeKind::Wc3CornEmitter);
    if (effect == wem::kInvalidNode)
        return Say(Verdict::Skip, "no PopcornFX emitter");
    StageScene s(c);
    if (!s.Build(effect, Always()) || !s.Spawn(false, 1234u))
        return Say(Verdict::Fail, "the stage did not spawn");
    s.Settle();
    const i32 id = StageId(s.stage, effect);
    EffectInspect runs[2];
    for (int run = 0; run < 2; ++run) {
        if (!s.Spawn(false, 1234u))
            return Say(Verdict::Fail, "restart %d failed", run);
        s.Settle();
        s.Advance(3.0f);
        runs[run] = s.Corn(id);
    }
    if (runs[0].spawned == 0)
        return Say(Verdict::Fail, "nothing spawned in three seconds");
    if (runs[0].spawned != runs[1].spawned || runs[0].alive != runs[1].alive)
        return Say(Verdict::Fail, "spawned %llu (%d alive) then %llu (%d alive)",
                   static_cast<unsigned long long>(runs[0].spawned), runs[0].alive,
                   static_cast<unsigned long long>(runs[1].spawned), runs[1].alive);
    const bool sameBounds = runs[0].boundsMin.x == runs[1].boundsMin.x && runs[0].boundsMax.z == runs[1].boundsMax.z;
    if (!sameBounds)
        return Say(Verdict::Fail, "the same counts in different places");
    return Say(Verdict::Pass, "two restarts: %llu spawned and %d alive both times, in the same bounds",
               static_cast<unsigned long long>(runs[0].spawned), runs[0].alive);
}

// ---- P1 ---------------------------------------------------------------------------

/// G8: a trip through Effects leaves the main view as it found it — the
/// document's camera, the debug view a user had up, the display flags, the
/// background and the model's team colour — while the stage drew its own.
Outcome MainViewUntouched(Ctx& c) {
    if (edit::EffectNodes(c.session->Document(), c.session->ModelIndex(), c.session->DrawnProfile()).empty())
        return Say(Verdict::Skip, "no effect");
    renderer::RenderSettings& settings = c.service.Settings();
    edit::ViewportStates& viewport = c.app.Views();
    const edit::ViewportStates userViewport = viewport;
    const u32 userBackground = settings.BackgroundColorRaw();
    // What the workspace it returns to has up meanwhile: an ORM view, no
    // grid, a colour. The view is each workspace's own (edit/viewport_profile.h),
    // and the app's writer is what tells the renderer.
    c.app.Edit().SetWorkspace(Workspace::Nodes);
    viewport.Of(Workspace::Nodes).view = DebugView::Roughness;
    viewport.SetShown(Workspace::Nodes, edit::kShowGrid, false);
    c.app.ApplyViewport();
    settings.SetBackgroundColor(12, 34, 56);
    const DebugView view = settings.GetDebugView();
    const DisplayFlags held = settings.GetDisplayFlags();
    const u32 background = settings.BackgroundColorRaw();
    const renderer::Camera& camera = c.service.SceneAt(c.doc.scene).Camera();
    const Vector3f eye = camera.GetSource();
    const Vector3f target = camera.GetTarget();
    const renderer::model::Actor* actor = c.app.Playback().FocusActor();
    const u32 team = actor ? actor->teamColor : 0;

    c.app.Edit().SetWorkspace(Workspace::Effects);
    EffectStage& stage = c.app.Ui().Effects();
    bool drewStage = false;
    for (int frame = 0; frame < 30; ++frame) {
        stage.RenderOffscreen(1.0f / 60.0f);
        const bool up = stage.ViewScene() != 0 && stage.ViewScene() != c.doc.scene;
        drewStage = drewStage || up;
        // The frame's writer, then the main render's bracket: what the stage
        // sets, it takes back.
        c.app.ApplyViewport();
        stage.BeginMainView();
        const bool stageView = settings.GetDebugView() == DebugView::Off && settings.ShowParticles();
        stage.EndMainView();
        if (up && !stageView) {
            viewport = userViewport;
            return Say(Verdict::Fail, "the stage drew under another workspace's view");
        }
    }
    c.app.Edit().SetWorkspace(Workspace::Nodes);
    c.app.ApplyViewport();

    const DisplayFlags after = settings.GetDisplayFlags();
    const bool sameFlags = after.showGrid == held.showGrid && after.showParticles == held.showParticles &&
                           after.showRibbons == held.showRibbons;
    const bool sameView = settings.GetDebugView() == view && view == DebugView::Roughness;
    const bool sameBackground = settings.BackgroundColorRaw() == background;
    const Vector3f eyeAfter = c.service.SceneAt(c.doc.scene).Camera().GetSource();
    const Vector3f targetAfter = c.service.SceneAt(c.doc.scene).Camera().GetTarget();
    const bool sameCamera = eyeAfter.x == eye.x && eyeAfter.y == eye.y && eyeAfter.z == eye.z &&
                            targetAfter.x == target.x && targetAfter.y == target.y && targetAfter.z == target.z;
    const renderer::model::Actor* actorAfter = c.app.Playback().FocusActor();
    const bool sameTeam = !actorAfter || actorAfter->teamColor == team;
    viewport = userViewport;
    c.app.ApplyViewport();
    settings.SetBackgroundColor(static_cast<u8>(userBackground & 0xFF), static_cast<u8>((userBackground >> 8) & 0xFF),
                                static_cast<u8>((userBackground >> 16) & 0xFF));
    if (!drewStage)
        return Say(Verdict::Fail, "the view never showed the stage");
    if (!sameView || !sameFlags || !sameBackground)
        return Say(Verdict::Fail, "the main view's settings moved: view %d flags %d background %d", sameView ? 1 : 0,
                   sameFlags ? 1 : 0, sameBackground ? 1 : 0);
    if (!sameCamera)
        return Say(Verdict::Fail, "the document's camera moved");
    if (!sameTeam)
        return Say(Verdict::Fail, "the model's team colour moved");
    return Say(Verdict::Pass, "the stage drew; view, flags, background, camera and team colour as they were");
}

// ---- P2 ---------------------------------------------------------------------------

/// Every stage emitter of @p nodeKind answers under its id: the ids the stage
/// gives are the ones the runtime has.
bool IdsAnswer(StageScene& s, EffectKind kind, wem::NodeKind nodeKind) {
    for (const edit::StageDocument::Emitter& e : s.stage.emitters) {
        if (s.stage.document.models[0].nodes.nodes[e.stage].kind != nodeKind)
            continue;
        EffectInspect inspect;
        if (!s.Inspect(kind, StageId(s.stage, e.source), inspect, renderer::kInspectBounds))
            return false;
    }
    return true;
}

/// G3, the viewer's arm: 100 random payload edits through a respawn that
/// keeps state change no emitter id, and a scripted speed drag never empties
/// the emitter.
Outcome RespawnIdsStable(Ctx& c) {
    const u32 effect = FirstEffect(c, wem::NodeKind::Wc3ParticleEmitter2);
    if (effect == wem::kInvalidNode)
        return Say(Verdict::Skip, "no particle emitter 2");
    edit::StageOptions options = Always();
    options.show = edit::EffectShow::All;
    StageScene s(c);
    if (!s.Build(effect, options) || !s.Spawn())
        return Say(Verdict::Fail, "the stage did not spawn");
    s.Settle();
    s.Advance(Midlife(c, effect));
    const std::vector<edit::StageDocument::Emitter> ids = s.stage.emitters;

    wem::Document edited = c.session->Document();
    const u32 model = c.session->ModelIndex();
    std::vector<u32> pre2;
    for (const u32 n : edit::EffectNodes(edited, model, c.session->DrawnProfile()))
        if (edited.models[model].nodes.nodes[n].kind == wem::NodeKind::Wc3ParticleEmitter2)
            pre2.push_back(n);
    std::vector<const edit::EffectField*> fields;
    for (const edit::EffectField& field : edit::EffectFields())
        if (field.kind == wem::NodeKind::Wc3ParticleEmitter2)
            fields.push_back(&field);
    u32 seed = 0x5EED;
    const auto next = [&seed] {
        seed = seed * 1664525u + 1013904223u;
        return seed >> 8;
    };
    for (int i = 0; i < 100; ++i) {
        wem::Node& node = edited.models[model].nodes.nodes[pre2[next() % pre2.size()]];
        const edit::EffectField& field = *fields[next() % fields.size()];
        const f32 unit = static_cast<f32>(next() % 1000) / 1000.0f;
        *field.ref(node) = field.max < 1e29f ? field.min + unit * (field.max - field.min) : unit * 50.0f;
        if (!s.Build(effect, options, &edited) || !s.Spawn(/*keep=*/true))
            return Say(Verdict::Fail, "edit %d (%s): the respawn failed", i, field.name);
        s.Advance(1.0f / 60.0f);
        if (s.stage.emitters.size() != ids.size())
            return Say(Verdict::Fail, "edit %d (%s): %zu emitters, %zu before", i, field.name, s.stage.emitters.size(),
                       ids.size());
        for (usize e = 0; e < ids.size(); ++e)
            if (s.stage.emitters[e].source != ids[e].source || s.stage.emitters[e].stage != ids[e].stage)
                return Say(Verdict::Fail, "edit %d (%s): emitter %zu moved", i, field.name, e);
        if (!IdsAnswer(s, EffectKind::Particle, wem::NodeKind::Wc3ParticleEmitter2))
            return Say(Verdict::Fail, "edit %d (%s): an emitter id no longer answers", i, field.name);
    }

    // A speed drag, frame by frame: the live count never reaches 0 while an
    // undragged twin still has particles (a squirt's one burst empties both).
    StageScene d(c);
    StageScene twin(c);
    if (!d.Build(effect, Always()) || !d.Spawn() || !twin.Build(effect, Always()) || !twin.Spawn())
        return Say(Verdict::Fail, "the drag stage did not spawn");
    d.Settle();
    twin.Settle();
    d.Advance(Midlife(c, effect));
    twin.Advance(Midlife(c, effect));
    const i32 id = StageId(d.stage, effect);
    wem::Document dragged = c.session->Document();
    auto& payload = std::get<wem::Wc3ParticleEmitter2Payload>(dragged.models[model].nodes.nodes[effect].payload);
    const f32 speed = payload.speed;
    usize fewest = ~usize{0};
    for (int frame = 0; frame < 40; ++frame) {
        payload.speed = speed + static_cast<f32>(frame) * 4.0f;
        if (!d.Build(effect, Always(), &dragged) || !d.Spawn(/*keep=*/true))
            return Say(Verdict::Fail, "drag frame %d: the respawn failed", frame);
        d.Advance(1.0f / 60.0f);
        twin.Advance(1.0f / 60.0f);
        EffectInspect live, still;
        d.Inspect(EffectKind::Particle, id, live, 0);
        twin.Inspect(EffectKind::Particle, id, still, 0);
        if (still.alive == 0)
            continue;
        fewest = std::min(fewest, static_cast<usize>(live.alive));
        if (live.alive == 0)
            return Say(Verdict::Fail, "drag frame %d: the live count reached 0, the undragged twin has %d", frame,
                       still.alive);
    }
    if (fewest == ~usize{0})
        fewest = 0;
    return Say(Verdict::Pass, "%zu emitter ids stable over 100 edits; a 40-frame speed drag kept at least %zu alive",
               ids.size(), fewest);
}

/// G7: a restart replays the same effect: two restarts, the same particles
/// at the same places and the same quads.
Outcome RestartsReplay(Ctx& c) {
    const u32 effect = FirstEffect(c, wem::NodeKind::Wc3ParticleEmitter2);
    if (effect == wem::kInvalidNode)
        return Say(Verdict::Skip, "no particle emitter 2");
    StageScene s(c);
    if (!s.Build(effect, Always()) || !s.Spawn())
        return Say(Verdict::Fail, "the stage did not spawn");
    s.Settle();
    const i32 id = StageId(s.stage, effect);
    EffectInspect runs[2];
    for (EffectInspect& run : runs) {
        if (!s.Spawn())
            return Say(Verdict::Fail, "the restart failed");
        s.Advance(Midlife(c, effect));
        s.Inspect(EffectKind::Particle, id, run);
    }
    if (runs[0].particles.empty())
        return Say(Verdict::Fail, "no particle at midlife");
    if (!SamePositions(runs[0], runs[1]) || runs[0].quads.size() != runs[1].quads.size())
        return Say(Verdict::Fail, "%zu particles then %zu, or at other places", runs[0].particles.size(),
                   runs[1].particles.size());
    for (usize q = 0; q < runs[0].quads.size(); ++q)
        if (std::memcmp(&runs[0].quads[q], &runs[1].quads[q], sizeof(runs[0].quads[q])) != 0)
            return Say(Verdict::Fail, "quad vertex %zu differs", q);
    return Say(Verdict::Pass, "two restarts: %zu particles, %zu quad vertices, identical", runs[0].particles.size(),
               runs[0].quads.size());
}

/// G12: an edit while the stage is held replays to the held time, so the
/// held frame is what a restart with the edit, played to that time, shows.
/// The workspace's own stage, against a scene the check makes.
/// G12 for one effect: what the held frame and the restart hold.
struct Replayed {
    bool ok = false;
    const char* why = "";
    EffectInspect held;
    EffectInspect restart;
    u64 steps = 0;
};

Replayed PausedEditOf(Ctx& c, u32 effect) {
    Replayed out;
    edit::EditSession& session = *c.app.Edit().Session();
    session.Selection().Set(effect);
    EffectStage& stage = c.app.Ui().Effects();
    for (int frame = 0; frame < 400 && (frame < 2 || stage.Loading()); ++frame)
        stage.RenderOffscreen(1.0f / 60.0f);
    if (stage.Effect() != effect || !stage.Stage()) {
        out.why = "the stage is not on the effect";
        return out;
    }
    if (stage.Playing())
        stage.PlayPause();
    for (int i = 0; i < 20; ++i)
        stage.Step();
    stage.RenderOffscreen(1.0f / 60.0f);

    // The edit, as a gizmo writes it, and the frame after it.
    auto& payload = std::get<wem::Wc3ParticleEmitter2Payload>(session.Nodes()->nodes[effect].payload);
    const f32 speed = payload.speed;
    payload.speed = speed * 1.5f + 20.0f;
    session.MarkWritten();
    stage.RenderOffscreen(1.0f / 60.0f);
    out.steps = edit::EffectStepsTo(60, static_cast<i64>(std::lround(stage.TimeSeconds() * 1000.0)));
    const i32 id = stage.RuntimeId(effect);
    const bool inspected = c.service.InspectEmitter(stage.ViewScene(), stage.Actor(), EffectKind::Particle, id,
                                                    Matrix44f::identity(), renderer::kInspectAll, out.held);
    const edit::StageDocument staged = *stage.Stage();
    const i32 sequence = stage.Sequence();
    const u32 handle = stage.Actor();
    payload.speed = speed;
    session.MarkWritten();
    stage.RenderOffscreen(1.0f / 60.0f);
    if (!inspected) {
        out.why = "the emitter is not on the stage";
        return out;
    }

    // The same staged document, fresh, played to the same step.
    StageScene b(c);
    if (!b.Build(effect, Always())) {
        out.why = "no scene";
        return out;
    }
    b.stage = staged;
    b.sequence = sequence;
    c.service.SceneAt(b.id).SeedActorIds(handle);
    if (!b.Spawn()) {
        out.why = "the restart did not spawn";
        return out;
    }
    // From its spawn, as a replay steps: no settling first.
    std::vector<i32> ms;
    for (u64 i = 0; i < out.steps; ++i)
        ms.push_back(edit::EffectStepMs(60, i));
    b.AdvanceSteps(ms);
    c.service.InspectEmitter(b.id, b.actor, EffectKind::Particle, id, Matrix44f::identity(), renderer::kInspectAll,
                             out.restart);
    out.ok = true;
    return out;
}

/// G12: an edit while the stage is held replays to the held time, so the
/// held frame is what a restart with the edit, played to that time, shows.
/// The workspace's own stage, against a scene the check makes, for every
/// particle emitter 2; at least one must have particles to compare.
Outcome PausedEditReplays(Ctx& c) {
    std::vector<u32> pre2;
    for (const u32 n : edit::EffectNodes(c.session->Document(), c.session->ModelIndex(), c.session->DrawnProfile()))
        if (c.session->Document().models[c.session->ModelIndex()].nodes.nodes[n].kind ==
            wem::NodeKind::Wc3ParticleEmitter2)
            pre2.push_back(n);
    if (pre2.empty())
        return Say(Verdict::Skip, "no particle emitter 2");
    // Held early, with no warm start: a squirt's one burst is still alive.
    edit::EffectViewOptions& view = c.app.Edit().Session()->EffectView();
    const bool warm = view.warm;
    const edit::EffectEmit emit = view.emit;
    view.warm = false;
    view.emit = edit::EffectEmit::Always;
    c.app.Edit().SetWorkspace(Workspace::Effects);
    usize compared = 0, particles = 0;
    for (const u32 effect : pre2) {
        const Replayed r = PausedEditOf(c, effect);
        if (!r.ok) {
            c.app.Edit().SetWorkspace(Workspace::Nodes);
            view.warm = warm;
            view.emit = emit;
            return Say(Verdict::Fail, "node %u: %s", effect, r.why);
        }
        if (!SamePositions(r.held, r.restart)) {
            c.app.Edit().SetWorkspace(Workspace::Nodes);
            view.warm = warm;
            view.emit = emit;
            return Say(Verdict::Fail, "node %u: held %zu particles, the restart %zu, or at other places, after %llu steps",
                       effect, r.held.particles.size(), r.restart.particles.size(),
                       static_cast<unsigned long long>(r.steps));
        }
        compared += r.held.particles.empty() ? 0 : 1;
        particles += r.held.particles.size();
    }
    c.app.Edit().SetWorkspace(Workspace::Nodes);
    view.warm = warm;
    view.emit = emit;
    if (compared == 0)
        return Say(Verdict::Fail, "no emitter had a particle on its held frame");
    return Say(Verdict::Pass, "%zu of %zu emitters' held frames are the restart's, %zu particles in all", compared,
               pre2.size(), particles);
}

// ---- P5 ---------------------------------------------------------------------------

bool SameEdges(const EffectInspect& a, const EffectInspect& b) {
    if (a.edges.size() != b.edges.size())
        return false;
    for (usize e = 0; e < a.edges.size(); ++e) {
        const Vector3f dt = a.edges[e].top - b.edges[e].top;
        const Vector3f db = a.edges[e].bottom - b.edges[e].bottom;
        if (dt.x != 0 || dt.y != 0 || dt.z != 0 || db.x != 0 || db.y != 0 || db.z != 0)
            return false;
    }
    return true;
}

/// The first ribbon a clip of the model both lays (visible, rate above 0) and
/// carries (its chain moves): the clip As in the model plays.
std::pair<u32, i32> CarriedRibbon(Ctx& c, wem::NodeKind kind = wem::NodeKind::Wc3RibbonEmitter) {
    const wem::Document& document = c.session->Document();
    const u32 model = c.session->ModelIndex();
    for (const u32 n : edit::EffectNodes(document, model, c.session->DrawnProfile())) {
        if (document.models[model].nodes.nodes[n].kind != kind)
            continue;
        const std::vector<u8> emits = edit::EmitsIn(document, model, n);
        const std::vector<u8> moves = edit::MovesIn(document, model, n);
        for (u32 clip = 0; clip < emits.size(); ++clip)
            if (emits[clip] && clip < moves.size() && moves[clip])
                return {n, edit::SequenceOfClip(document, model, clip)};
    }
    return {wem::kInvalidNode, -1};
}

/// G2, the ribbon's arm: As in the model draws the trail the model does, the
/// whole model played the same clip in a scene of its own: edge counts and
/// bounds within 3 %.
Outcome RibbonAsInModel(Ctx& c) {
    const auto [ribbon, sequence] = CarriedRibbon(c);
    if (ribbon == wem::kInvalidNode)
        return Say(Verdict::Skip, "no ribbon a clip carries");
    edit::StageOptions options;
    options.motion = edit::EffectMotion::Model;
    StageScene s(c);
    if (!s.Build(ribbon, options))
        return Say(Verdict::Fail, "no stage");
    s.sequence = sequence;
    if (!s.Spawn())
        return Say(Verdict::Fail, "the stage did not spawn");
    // The whole model, the same clip, the same steps.
    StageScene m(c);
    if (!m.Build(ribbon, options))
        return Say(Verdict::Fail, "no scene");
    m.stage.document = c.session->Document();
    m.stage.document.models = {c.session->Document().models[c.session->ModelIndex()]};
    m.sequence = sequence;
    for (wem::Clip& clip : m.stage.document.clips)
        clip.model = clip.model == c.session->ModelIndex() ? 0 : wem::kInvalidIndex;
    if (!m.Spawn())
        return Say(Verdict::Fail, "the model did not spawn");
    s.Settle();
    m.Settle();
    s.Advance(1.0f);
    m.Advance(1.0f);
    // The model's id for it: its index among the model's ribbons.
    i32 modelId = 0;
    for (const u32 n : edit::EffectNodes(c.session->Document(), c.session->ModelIndex(), c.session->DrawnProfile()))
        if (n < ribbon && c.session->Document().models[c.session->ModelIndex()].nodes.nodes[n].kind ==
                              wem::NodeKind::Wc3RibbonEmitter)
            ++modelId;
    EffectInspect a, b;
    if (!s.Inspect(EffectKind::Ribbon, StageId(s.stage, ribbon), a, renderer::kInspectEdges | renderer::kInspectBounds) ||
        !m.Inspect(EffectKind::Ribbon, modelId, b, renderer::kInspectEdges | renderer::kInspectBounds))
        return Say(Verdict::Fail, "the ribbon is not in one of the scenes");
    if (b.edges.empty())
        return Say(Verdict::Skip, "the model laid no edge in a second of sequence %d", sequence);
    const f32 counts = std::abs(static_cast<f32>(a.edges.size()) - static_cast<f32>(b.edges.size())) /
                       static_cast<f32>(b.edges.size());
    const Vector3f size = b.boundsMax - b.boundsMin;
    const f32 scale = std::max({size.x, size.y, size.z, 1.0f});
    const f32 bounds = std::max((a.boundsMin - b.boundsMin).length(), (a.boundsMax - b.boundsMax).length()) / scale;
    if (counts > 0.03f || bounds > 0.03f)
        return Say(Verdict::Fail, "stage %zu edges against the model's %zu; bounds off by %.1f %%", a.edges.size(),
                   b.edges.size(), static_cast<double>(bounds * 100.0f));
    return Say(Verdict::Pass, "%zu edges against %zu, bounds within %.2f %% (sequence %d)", a.edges.size(),
               b.edges.size(), static_cast<double>(bounds * 100.0f), sequence);
}

/// G12, the ribbon's arm: a held trail, edited, replays to the edge list a
/// restart with the edit played to the same step lays.
Outcome RibbonHeldReplays(Ctx& c) {
    const u32 ribbon = FirstEffect(c, wem::NodeKind::Wc3RibbonEmitter);
    if (ribbon == wem::kInvalidNode)
        return Say(Verdict::Skip, "no ribbon emitter");
    edit::EditSession& session = *c.app.Edit().Session();
    session.Selection().Set(ribbon);
    c.app.Edit().SetWorkspace(Workspace::Effects);
    EffectStage& stage = c.app.Ui().Effects();
    for (int frame = 0; frame < 400 && (frame < 2 || stage.Loading()); ++frame)
        stage.RenderOffscreen(1.0f / 60.0f);
    if (stage.Effect() != ribbon || !stage.Stage()) {
        c.app.Edit().SetWorkspace(Workspace::Nodes);
        return Say(Verdict::Fail, "the stage is not on the ribbon");
    }
    if (stage.Playing())
        stage.PlayPause();
    for (int i = 0; i < 30; ++i)
        stage.Step();
    stage.RenderOffscreen(1.0f / 60.0f);
    auto& payload = std::get<wem::Wc3RibbonEmitterPayload>(session.Nodes()->nodes[ribbon].payload);
    const f32 above = payload.heightAbove;
    payload.heightAbove = above * 1.5f + 5.0f;
    session.MarkWritten();
    stage.RenderOffscreen(1.0f / 60.0f);
    const u64 steps = edit::EffectStepsTo(60, static_cast<i64>(std::lround(stage.TimeSeconds() * 1000.0)));
    const i32 id = stage.RuntimeId(ribbon);
    EffectInspect held;
    const bool inspected = c.service.InspectEmitter(stage.ViewScene(), stage.Actor(), EffectKind::Ribbon, id,
                                                    Matrix44f::identity(), renderer::kInspectEdges, held);
    const edit::StageDocument staged = *stage.Stage();
    const i32 sequence = stage.Sequence();
    const u32 handle = stage.Actor();
    payload.heightAbove = above;
    session.MarkWritten();
    stage.RenderOffscreen(1.0f / 60.0f);
    c.app.Edit().SetWorkspace(Workspace::Nodes);
    if (!inspected)
        return Say(Verdict::Fail, "the ribbon is not on the stage");

    StageScene b(c);
    if (!b.Build(ribbon, Always()))
        return Say(Verdict::Fail, "no scene");
    b.stage = staged;
    b.sequence = sequence;
    c.service.SceneAt(b.id).SeedActorIds(handle);
    if (!b.Spawn())
        return Say(Verdict::Fail, "the restart did not spawn");
    // From its spawn, as a replay steps: no settling first.
    std::vector<i32> ms;
    for (u64 i = 0; i < steps; ++i)
        ms.push_back(edit::EffectStepMs(60, i));
    b.AdvanceSteps(ms);
    EffectInspect restart;
    c.service.InspectEmitter(b.id, b.actor, EffectKind::Ribbon, id, Matrix44f::identity(), renderer::kInspectEdges,
                             restart);
    if (held.edges.empty())
        return Say(Verdict::Skip, "the held trail has no edge");
    if (!SameEdges(held, restart))
        return Say(Verdict::Fail, "held %zu edges, the restart %zu, or at other places, at step %llu",
                   held.edges.size(), restart.edges.size(), static_cast<unsigned long long>(steps));
    return Say(Verdict::Pass, "the held trail after the edit is the restart's: %zu edges at step %llu",
               held.edges.size(), static_cast<unsigned long long>(steps));
}

/// A released Hand stroke is a path like the others: two restarts lay the
/// same edges.
Outcome HandReplays(Ctx& c) {
    const u32 ribbon = FirstEffect(c, wem::NodeKind::Wc3RibbonEmitter);
    if (ribbon == wem::kInvalidNode)
        return Say(Verdict::Skip, "no ribbon emitter");
    edit::StageOptions options = Always();
    options.motion = edit::EffectMotion::Hand;
    for (int i = 0; i < 40; ++i) {
        const f32 a = 0.08f * static_cast<f32>(i);
        options.stroke.push_back({90.0f * std::sin(a), 60.0f * std::sin(2.0f * a), 10.0f * a});
    }
    StageScene s(c);
    if (!s.Build(ribbon, options) || !s.Spawn())
        return Say(Verdict::Fail, "the stage did not spawn");
    s.Settle();
    const i32 id = StageId(s.stage, ribbon);
    EffectInspect runs[2];
    for (EffectInspect& run : runs) {
        if (!s.Spawn())
            return Say(Verdict::Fail, "the restart failed");
        s.Advance(1.0f);
        s.Inspect(EffectKind::Ribbon, id, run, renderer::kInspectEdges);
    }
    if (runs[0].edges.size() < 2)
        return Say(Verdict::Fail, "the stroke laid %zu edges", runs[0].edges.size());
    if (!SameEdges(runs[0], runs[1]))
        return Say(Verdict::Fail, "%zu edges then %zu, or at other places", runs[0].edges.size(), runs[1].edges.size());
    return Say(Verdict::Pass, "two restarts of the stroke: %zu identical edges", runs[0].edges.size());
}

/// G5, the ribbon's arm (§5.4): what the ribbon tools draw is where the
/// runtime lays the strip. On Orbit, with a span of 30 over 10 and, the second
/// time, a gravity: the head edge lies along the node's +Y, Above up and Below
/// down; the oldest live edge sits where the route was its age ago, within one
/// step's travel; and it has fallen g·age² along world −Z.
Outcome RibbonToolsMatch(Ctx& c) {
    const u32 ribbon = FirstEffect(c, wem::NodeKind::Wc3RibbonEmitter);
    if (ribbon == wem::kInvalidNode)
        return Say(Verdict::Skip, "no ribbon emitter");
    std::string detail;
    for (const f32 gravity : {0.0f, 40.0f}) {
        wem::Document edited = c.session->Document();
        auto& payload =
            std::get<wem::Wc3RibbonEmitterPayload>(edited.models[c.session->ModelIndex()].nodes.nodes[ribbon].payload);
        payload.heightAbove = 30.0f;
        payload.heightBelow = 10.0f;
        payload.lifespan = 0.5f;
        payload.gravity = gravity;
        edit::StageOptions options = Always();
        options.motion = edit::EffectMotion::Orbit;
        options.radius = 120.0f;
        options.period = 2.0f;
        StageScene s(c);
        if (!s.Build(ribbon, options, &edited))
            return Say(Verdict::Fail, "no stage");
        // Emitting in none, the stage plays the first, as the workspace's does.
        if (s.sequence < 0)
            s.sequence = 0;
        if (!s.Spawn())
            return Say(Verdict::Fail, "the stage did not spawn");
        s.Settle();
        s.Advance(1.0f);
        EffectInspect inspect;
        if (!s.Inspect(EffectKind::Ribbon, StageId(s.stage, ribbon), inspect, renderer::kInspectEdges) ||
            inspect.edges.size() < 4)
            return Say(Verdict::Fail, "%zu edges", inspect.edges.size());
        // The node's frame now, by the host sampler: its +Y is the span.
        u32 node = wem::kInvalidNode;
        for (const edit::StageDocument::Emitter& e : s.stage.emitters)
            if (e.source == ribbon)
                node = e.stage;
        // At the playhead: the node's own tracks play on the stage too.
        const u32 clip = edit::ClipOfSequence(s.stage.document, 0, s.sequence);
        const i32 clipMs = clip < s.stage.document.clips.size()
                               ? static_cast<i32>(s.stage.document.clips[clip].duration * 1000.0f)
                               : 0;
        const auto frameAt = [&](i32 ms) {
            edit::PoseTime when;
            when.clip = clip;
            when.ms = static_cast<u32>(clipMs > 0 ? ((ms % clipMs) + clipMs) % clipMs : 0);
            when.globalMs = ms;
            return edit::RuntimeFrame(s.stage.document, 0, node,
                                      edit::PoseNodes(s.stage.document, 0, when, {}, false).frame[node], s.profile);
        };
        const i32 now = s.globalMs;
        const Matrix44f head = frameAt(now);
        const Vector3f origin{head.data[3][0], head.data[3][1], head.data[3][2]};
        const Vector3f y = Vector3f{head.data[1][0], head.data[1][1], head.data[1][2]}.normalized();
        const auto byAge = [](const EffectInspect::Edge& l, const EffectInspect::Edge& r) { return l.age < r.age; };
        const EffectInspect::Edge& newest = *std::min_element(inspect.edges.begin(), inspect.edges.end(), byAge);
        const Vector3f top = newest.top - origin, bottom = newest.bottom - origin;
        // Laid at the last tick, so within one step's travel of the frame now.
        const f32 step = 2.0f * 3.14159265f * 120.0f / 2.0f / 60.0f + 1.0f;
        if (std::abs(top.dot(y) - 30.0f) > step || std::abs(bottom.dot(y) + 10.0f) > step)
            return Say(Verdict::Fail, "g %.0f: the head edge is %.1f up and %.1f down the node's Y, not 30 and 10",
                       static_cast<double>(gravity), static_cast<double>(top.dot(y)), static_cast<double>(-bottom.dot(y)));
        // The oldest edge: where the route was its age ago, fallen g·age².
        const EffectInspect::Edge& oldest = *std::max_element(inspect.edges.begin(), inspect.edges.end(), byAge);
        const Matrix44f then = frameAt(now - static_cast<i32>(std::lround(oldest.age * 1000.0f)));
        const Vector3f laid{then.data[3][0], then.data[3][1], then.data[3][2]};
        const Vector3f mid = (oldest.top + oldest.bottom) * 0.5f;
        const Vector3f thenY = Vector3f{then.data[1][0], then.data[1][1], then.data[1][2]}.normalized();
        const Vector3f centre = laid + thenY * 10.0f; // the middle of 30 up and 10 down
        const Vector3f fall = Vector3f{0, 0, -1} * (gravity * oldest.age * oldest.age);
        const f32 off = (mid - (centre + fall)).length();
        if (off > step)
            return Say(Verdict::Fail, "g %.0f: the oldest edge (age %.3f) is %.1f from the route's point fallen g*t^2",
                       static_cast<double>(gravity), static_cast<double>(oldest.age), static_cast<double>(off));
        char line[160];
        std::snprintf(line, sizeof(line), "g %.0f: %zu edges, oldest %.2f s within %.2f; ", static_cast<double>(gravity),
                      inspect.edges.size(), static_cast<double>(oldest.age), static_cast<double>(off));
        detail += line;
    }
    return Say(Verdict::Pass, "%s", detail.c_str());
}

// ---- P6 ---------------------------------------------------------------------------

/// G2, the PopcornFX arm: As in the model, the effect spawns what the whole
/// model playing the same clip spawns, within 3 % over 3 s, on one seed.
Outcome CornAsInModel(Ctx& c) {
    const u32 effect = FirstEffect(c, wem::NodeKind::Wc3CornEmitter);
    if (effect == wem::kInvalidNode)
        return Say(Verdict::Skip, "no PopcornFX emitter");
    edit::StageOptions options;
    options.motion = edit::EffectMotion::Model;
    StageScene s(c);
    StageScene m(c);
    if (!s.Build(effect, options) || !m.Build(effect, options))
        return Say(Verdict::Fail, "no stage");
    if (s.sequence < 0)
        s.sequence = 0;
    m.stage.document = c.session->Document();
    m.stage.document.models = {c.session->Document().models[c.session->ModelIndex()]};
    for (wem::Clip& clip : m.stage.document.clips)
        clip.model = clip.model == c.session->ModelIndex() ? 0 : wem::kInvalidIndex;
    m.sequence = s.sequence;
    if (!s.Spawn(false, 7u) || !m.Spawn(false, 7u))
        return Say(Verdict::Fail, "did not spawn");
    s.Settle();
    m.Settle();
    s.Advance(3.0f);
    m.Advance(3.0f);
    i32 modelId = 0;
    for (const u32 n : edit::EffectNodes(c.session->Document(), c.session->ModelIndex(), c.session->DrawnProfile()))
        if (n < effect && c.session->Document().models[c.session->ModelIndex()].nodes.nodes[n].kind ==
                              wem::NodeKind::Wc3CornEmitter)
            ++modelId;
    const EffectInspect a = s.Corn(StageId(s.stage, effect));
    const EffectInspect b = m.Corn(modelId);
    if (b.spawned == 0)
        return Say(Verdict::Skip, "the model spawned nothing in 3 s of sequence %d", s.sequence);
    const f64 off = std::abs(static_cast<f64>(a.spawned) - static_cast<f64>(b.spawned)) / static_cast<f64>(b.spawned);
    if (off > 0.03)
        return Say(Verdict::Fail, "the stage spawned %llu, the model %llu (%.1f %%)",
                   static_cast<unsigned long long>(a.spawned), static_cast<unsigned long long>(b.spawned), off * 100.0);
    return Say(Verdict::Pass, "the stage spawned %llu, the model %llu, over 3 s (sequence %d)",
               static_cast<unsigned long long>(a.spawned), static_cast<unsigned long long>(b.spawned), s.sequence);
}

/// Which lanes each PopcornFX effect of the model reads, and its layers: what
/// the panel says, for a person to hold against the effect.
Outcome CornReads(Ctx& c) {
    std::string detail;
    for (const u32 effect : edit::EffectNodes(c.session->Document(), c.session->ModelIndex(), c.session->DrawnProfile())) {
        if (c.session->Document().models[c.session->ModelIndex()].nodes.nodes[effect].kind != wem::NodeKind::Wc3CornEmitter)
            continue;
        StageScene s(c);
        if (!s.Build(effect, Always()) || !s.Spawn(false, 7u))
            return Say(Verdict::Fail, "node %u did not spawn", effect);
        s.Settle();
        s.Advance(0.5f);
        EffectInspect inspect;
        s.Inspect(EffectKind::Corn, StageId(s.stage, effect), inspect, renderer::kInspectLayers | renderer::kInspectParticles);
        usize points = 0;
        for (const EffectInspect::CornLayer& layer : inspect.layers)
            points += layer.points.size();
        char line[192];
        std::snprintf(line, sizeof(line), "node %u reads 0x%x, %zu layers, %zu points, %d alive; ", effect,
                      inspect.cornReads, inspect.layers.size(), points, inspect.alive);
        detail += line;
    }
    if (detail.empty())
        return Say(Verdict::Skip, "no PopcornFX emitter");
    return Say(Verdict::Pass, "%s", detail.c_str());
}

// ---- P7 ---------------------------------------------------------------------------

/// G2, one particle arm: As in the model, the first effect of @p kind that
/// emits holds the particles the whole model playing the same clip holds,
/// read every 0.1 s over 3 s, since a death or a squirt is over before then:
/// the summed live count, the mean age and the union of the bounds within
/// 3 % (a few particles within 1 a reading). Seeds differ by handle, so this
/// is statistical.
Verdict ParticleArm(Ctx& c, wem::NodeKind kind, std::string& detail) {
    const wem::Document& document = c.session->Document();
    const u32 model = c.session->ModelIndex();
    u32 effect = wem::kInvalidNode;
    for (const u32 n : edit::EffectNodes(document, model, c.session->DrawnProfile())) {
        if (document.models[model].nodes.nodes[n].kind != kind)
            continue;
        const std::vector<u8> emits = edit::EmitsIn(document, model, n);
        if (std::find(emits.begin(), emits.end(), u8{1}) != emits.end()) {
            effect = n;
            break;
        }
    }
    const char* name = kind == wem::NodeKind::Wc3ParticleEmitter1 ? "PREM" : "PRE2";
    if (effect == wem::kInvalidNode)
        return Verdict::Skip;
    edit::StageOptions options;
    options.motion = edit::EffectMotion::Model;
    StageScene s(c);
    StageScene m(c);
    if (!s.Build(effect, options) || !m.Build(effect, options)) {
        detail += std::string(name) + ": no stage; ";
        return Verdict::Fail;
    }
    m.stage.document = document;
    m.stage.document.models = {document.models[model]};
    for (wem::Clip& clip : m.stage.document.clips)
        clip.model = clip.model == model ? 0 : wem::kInvalidIndex;
    m.sequence = s.sequence;
    if (!s.Spawn() || !m.Spawn()) {
        detail += std::string(name) + ": did not spawn; ";
        return Verdict::Fail;
    }
    s.Settle();
    m.Settle();
    i32 modelId = 0;
    for (const u32 n : edit::EffectNodes(document, model, c.session->DrawnProfile()))
        if (n < effect && document.models[model].nodes.nodes[n].kind == kind)
            ++modelId;
    const EffectKind inspectKind = EffectStage::InspectKind(kind);
    const u32 what = renderer::kInspectParticles | renderer::kInspectBounds;
    struct Tally {
        i64 alive = 0;
        f64 age = 0.0;
        bool hasBounds = false;
        Vector3f lo{0, 0, 0}, hi{0, 0, 0};
        void Add(const EffectInspect& in) {
            alive += in.alive;
            for (const EffectInspect::Particle& p : in.particles)
                age += p.age;
            if (!in.hasBounds)
                return;
            lo = hasBounds ? Vector3f{std::min(lo.x, in.boundsMin.x), std::min(lo.y, in.boundsMin.y),
                                      std::min(lo.z, in.boundsMin.z)}
                           : in.boundsMin;
            hi = hasBounds ? Vector3f{std::max(hi.x, in.boundsMax.x), std::max(hi.y, in.boundsMax.y),
                                      std::max(hi.z, in.boundsMax.z)}
                           : in.boundsMax;
            hasBounds = true;
        }
        f64 MeanAge() const {
            return alive > 0 ? age / static_cast<f64>(alive) : 0.0;
        }
    };
    Tally ta, tb;
    constexpr i32 kReadings = 30;
    for (i32 r = 0; r < kReadings; ++r) {
        s.Advance(0.1f);
        m.Advance(0.1f);
        EffectInspect a, b;
        if (!s.Inspect(inspectKind, StageId(s.stage, effect), a, what) || !m.Inspect(inspectKind, modelId, b, what)) {
            detail += std::string(name) + ": not in one of the scenes; ";
            return Verdict::Fail;
        }
        ta.Add(a);
        tb.Add(b);
    }
    char line[256];
    if (tb.alive == 0) {
        std::snprintf(line, sizeof(line), "%s node %u: the model held nothing over 3 s of sequence %d; ", name,
                      effect, s.sequence);
        detail += line;
        return Verdict::Skip;
    }
    const f64 countOff = std::abs(static_cast<f64>(ta.alive - tb.alive));
    const f64 ageA = ta.MeanAge(), ageB = tb.MeanAge();
    const f64 ageOff = std::abs(ageA - ageB) / std::max(ageB, 1e-3);
    const Vector3f size = tb.hi - tb.lo;
    const f32 scale = std::max({size.x, size.y, size.z, 1.0f});
    const f32 bounds = std::max((ta.lo - tb.lo).length(), (ta.hi - tb.hi).length()) / scale;
    const bool pass =
        countOff <= std::max(0.03 * static_cast<f64>(tb.alive), 1.0 * kReadings) && ageOff <= 0.03 && bounds <= 0.03f;
    std::snprintf(line, sizeof(line),
                  "%s node %u: %lld particle-readings against %lld, mean age %.3f against %.3f s, bounds %.2f %% "
                  "(sequence %d); ",
                  name, effect, static_cast<long long>(ta.alive), static_cast<long long>(tb.alive), ageA, ageB,
                  static_cast<double>(bounds * 100.0f), s.sequence);
    detail += line;
    if (!pass) {
        std::snprintf(line, sizeof(line), "stage box (%.1f %.1f %.1f)-(%.1f %.1f %.1f), model's (%.1f %.1f %.1f)-(%.1f %.1f %.1f); ",
                      ta.lo.x, ta.lo.y, ta.lo.z, ta.hi.x, ta.hi.y, ta.hi.z, tb.lo.x, tb.lo.y, tb.lo.z, tb.hi.x, tb.hi.y,
                      tb.hi.z);
        detail += line;
    }
    return pass ? Verdict::Pass : Verdict::Fail;
}

/// G2, the particle arms: a `PRE2`'s and a `PREM`'s.
Outcome ParticlesAsInModel(Ctx& c) {
    std::string detail;
    const Verdict pre2 = ParticleArm(c, wem::NodeKind::Wc3ParticleEmitter2, detail);
    const Verdict prem = ParticleArm(c, wem::NodeKind::Wc3ParticleEmitter1, detail);
    if (pre2 == Verdict::Fail || prem == Verdict::Fail)
        return Say(Verdict::Fail, "%s", detail.c_str());
    if (pre2 == Verdict::Skip && prem == Verdict::Skip)
        return Say(Verdict::Skip, "%s", detail.empty() ? "no particle emitter that emits" : detail.c_str());
    return Say(Verdict::Pass, "%s", detail.c_str());
}

/// G4: the catching-up rebuild (the stage document built, the actor respawned
/// keeping state, as the stage times it) over 20 runs, the tick that takes it
/// up, and a paused edit's replay (a restart played to 2 s) over 5, on each
/// kind's first effect: printed, and the rebuild held under the 8 ms budget
/// (§3.11). The tick is the effect's own cost, paid every frame anyway; a
/// replay past the budget falls back to kept state (§3.10).
Outcome Budget(Ctx& c) {
    using Clock = std::chrono::steady_clock;
    const auto ms = [](Clock::time_point from) {
        return std::chrono::duration<f64, std::milli>(Clock::now() - from).count();
    };
    std::string detail;
    bool over = false;
    for (const wem::NodeKind kind : {wem::NodeKind::Wc3ParticleEmitter2, wem::NodeKind::Wc3RibbonEmitter,
                                     wem::NodeKind::Wc3CornEmitter, wem::NodeKind::Wc3ParticleEmitter1}) {
        const u32 effect = FirstEffect(c, kind);
        if (effect == wem::kInvalidNode)
            continue;
        StageScene s(c);
        if (!s.Build(effect, Always()) || !s.Spawn(false, 7u))
            return Say(Verdict::Fail, "node %u did not spawn", effect);
        s.Settle();
        s.Advance(1.0f);
        f64 total = 0.0, worst = 0.0, tick = 0.0;
        constexpr int kRebuilds = 20;
        for (int i = 0; i < kRebuilds; ++i) {
            Clock::time_point from = Clock::now();
            s.Build(effect, Always());
            s.Spawn(true, 7u);
            const f64 took = ms(from);
            total += took;
            worst = std::max(worst, took);
            from = Clock::now();
            s.Hold();
            tick += ms(from);
        }
        f64 replay = 0.0;
        constexpr int kReplays = 5;
        for (int i = 0; i < kReplays; ++i) {
            const Clock::time_point from = Clock::now();
            s.Spawn(false, 7u);
            s.Advance(2.0f);
            replay += ms(from);
        }
        const f64 mean = total / kRebuilds;
        over = over || mean > 8.0;
        char line[192];
        std::snprintf(line, sizeof(line),
                      "node %u (kind %d): rebuild %.2f ms (worst %.2f), its tick %.2f ms, replay to 2 s %.1f ms; ",
                      effect, static_cast<int>(kind), mean, worst, tick / kRebuilds, replay / kReplays);
        detail += line;
    }
    if (detail.empty())
        return Say(Verdict::Skip, "no effect");
    return Say(over ? Verdict::Fail : Verdict::Pass, "%s", detail.c_str());
}

// ---- S5: StarCraft II (EDIT_MODE_SC2_PROFILE_PLAN.md S5) -----------------------------

/// The runtime id the `.m3` a scene draws gives @p node of its document: the
/// export's emitter index, a `PARC` its source's (S3.2). -1 for none.
i32 M3Id(StageScene& s, u32 node) {
    renderer::model::Actor* actor = s.Actor();
    const auto* m3 = actor ? dynamic_cast<const io::M3ModelAdapter*>(actor->animation.Source().get()) : nullptr;
    if (!m3)
        return -1;
    const u32 emitter = edit::M3DrawnEmitter(m3->DrawnMap().get(), node);
    return emitter == wem::kInvalidIndex ? -1 : static_cast<i32>(emitter);
}

u32 StageNodeOf(const StageScene& s, u32 effect) {
    for (const edit::StageDocument::Emitter& e : s.stage.emitters)
        if (e.source == effect)
            return e.stage;
    return wem::kInvalidNode;
}

/// The first `PAR_` of the model, or its first `PARC` when @p copy.
u32 FirstSc2Particle(const Ctx& c, bool copy) {
    const wem::Document& document = c.session->Document();
    const u32 model = c.session->ModelIndex();
    for (const u32 n : edit::EffectNodes(document, model, c.session->DrawnProfile()))
        if (const auto* p = std::get_if<wem::Sc2ParticleEmitterPayload>(&document.models[model].nodes.nodes[n].payload))
            if (p->isCopy() == copy)
                return n;
    return wem::kInvalidNode;
}

/// S5's E1 on an `.m3`: a stage respawned with an edit keeps its particles.
Outcome RespawnKeepsParticlesM3(Ctx& c) {
    const u32 effect = FirstSc2Particle(c, false);
    if (effect == wem::kInvalidNode)
        return Say(Verdict::Skip, "no StarCraft II particle system");
    StageScene s(c);
    if (!s.Build(effect, Always()) || !s.Spawn())
        return Say(Verdict::Fail, "the stage did not spawn");
    s.Settle();
    s.Advance(1.0f);
    const i32 id = M3Id(s, StageNodeOf(s, effect));
    if (id < 0)
        return Say(Verdict::Fail, "the stage's .m3 numbers no emitter for it");
    EffectInspect before;
    s.Inspect(EffectKind::Particle, id, before);

    wem::Document edited = c.session->Document();
    auto& node = edited.models[c.session->ModelIndex()].nodes.nodes[effect];
    if (auto* p = std::get_if<wem::Sc2ParticleEmitterPayload>(&node.payload))
        p->initialSpeed.initValue = p->initialSpeed.initValue * 2.0f + 1.0f;
    if (!s.Build(effect, Always(), &edited) || !s.Spawn(/*keep=*/true))
        return Say(Verdict::Fail, "the respawn failed");
    EffectInspect after;
    s.Inspect(EffectKind::Particle, id, after);
    s.Advance(0.1f);
    EffectInspect later;
    s.Inspect(EffectKind::Particle, id, later);
    if (before.particles.empty())
        return Say(Verdict::Fail, "no particle before the edit (emitter %d)", id);
    if (!SamePositions(before, after))
        return Say(Verdict::Fail, "%zu particles before the respawn, %zu after, or they moved",
                   before.particles.size(), after.particles.size());
    if (later.particles.empty())
        return Say(Verdict::Fail, "the live count reached 0 after the edit");
    return Say(Verdict::Pass, "%zu particles kept in place across the respawn, %zu a tenth later",
               before.particles.size(), later.particles.size());
}

/// S5.3: a `PARC` is a slot of its source's system: the runtime id its stage
/// gives it is its source's, and that system emits.
Outcome ParcIsASlot(Ctx& c) {
    const u32 copy = FirstSc2Particle(c, true);
    if (copy == wem::kInvalidNode)
        return Say(Verdict::Skip, "no PARC");
    StageScene s(c);
    if (!s.Build(copy, Always()) || !s.Spawn())
        return Say(Verdict::Fail, "the stage did not spawn");
    s.Settle();
    const u32 stageCopy = StageNodeOf(s, copy);
    const auto* staged = std::get_if<wem::Sc2ParticleEmitterPayload>(
        &s.stage.document.models[0].nodes.nodes[stageCopy].payload);
    if (!staged || !staged->isCopy())
        return Say(Verdict::Fail, "the stage's copy names no source");
    const i32 copyId = M3Id(s, stageCopy);
    const i32 sourceId = M3Id(s, staged->copyOf);
    if (copyId < 0 || copyId != sourceId)
        return Say(Verdict::Fail, "the copy is emitter %d, its source %d", copyId, sourceId);
    const std::vector<u8> emits = edit::EmitsIn(c.session->Document(), c.session->ModelIndex(), copy);
    if (std::find(emits.begin(), emits.end(), u8{1}) == emits.end())
        return Say(Verdict::Skip, "the copy is its source's emitter %d, and emits in no animation", copyId);
    // A copy that only squirts bursts where its clip keys it: the most seen
    // over the clip, a tenth at a time.
    usize most = 0;
    for (i32 tenth = 0; tenth < 60; ++tenth) {
        s.Advance(0.1f);
        EffectInspect seen;
        if (s.Inspect(EffectKind::Particle, copyId, seen))
            most = std::max(most, seen.particles.size());
    }
    if (most == 0)
        return Say(Verdict::Fail, "emitter %d drew no particle in six seconds (the copy rests at rate %g, squirt %u)",
                   copyId, static_cast<double>(staged->emissionRate.initValue), staged->squirtAmount.initValue);
    return Say(Verdict::Pass, "the copy is its source's emitter %d, up to %zu particles", copyId, most);
}

/// S5's G2 on an `.m3`: As in the model draws the ribbon the whole model does.
Outcome RibbonAsInModelM3(Ctx& c) {
    const auto [ribbon, sequence] = CarriedRibbon(c, wem::NodeKind::Sc2RibbonEmitter);
    if (ribbon == wem::kInvalidNode)
        return Say(Verdict::Skip, "no StarCraft II ribbon a clip carries");
    edit::StageOptions options;
    options.motion = edit::EffectMotion::Model;
    StageScene s(c);
    if (!s.Build(ribbon, options))
        return Say(Verdict::Fail, "no stage");
    s.sequence = sequence;
    if (!s.Spawn())
        return Say(Verdict::Fail, "the stage did not spawn");
    StageScene m(c);
    if (!m.Build(ribbon, options))
        return Say(Verdict::Fail, "no scene");
    m.stage.document = c.session->Document();
    m.stage.document.models = {c.session->Document().models[c.session->ModelIndex()]};
    m.sequence = sequence;
    for (wem::Clip& clip : m.stage.document.clips)
        clip.model = clip.model == c.session->ModelIndex() ? 0 : wem::kInvalidIndex;
    if (!m.Spawn())
        return Say(Verdict::Fail, "the model did not spawn");
    s.Settle();
    m.Settle();
    s.Advance(1.0f);
    m.Advance(1.0f);
    EffectInspect a, b;
    const i32 stageId = M3Id(s, StageNodeOf(s, ribbon)), modelId = M3Id(m, ribbon);
    if (!s.Inspect(EffectKind::Ribbon, stageId, a, renderer::kInspectEdges | renderer::kInspectBounds) ||
        !m.Inspect(EffectKind::Ribbon, modelId, b, renderer::kInspectEdges | renderer::kInspectBounds))
        return Say(Verdict::Fail, "the ribbon is not in one of the scenes (ids %d, %d)", stageId, modelId);
    if (b.edges.empty())
        return Say(Verdict::Skip, "the model laid no edge in a second of sequence %d (ribbon %d; the stage's %d laid %zu)",
                   sequence, modelId, stageId, a.edges.size());
    const f32 counts = std::abs(static_cast<f32>(a.edges.size()) - static_cast<f32>(b.edges.size())) /
                       static_cast<f32>(b.edges.size());
    const Vector3f size = b.boundsMax - b.boundsMin;
    const f32 scale = std::max({size.x, size.y, size.z, 1e-3f});
    const f32 bounds = std::max((a.boundsMin - b.boundsMin).length(), (a.boundsMax - b.boundsMax).length()) / scale;
    if (counts > 0.03f || bounds > 0.03f)
        return Say(Verdict::Fail, "stage %zu edges against the model's %zu; bounds off by %.1f %%", a.edges.size(),
                   b.edges.size(), static_cast<double>(bounds * 100.0f));
    return Say(Verdict::Pass, "%zu edges against %zu, bounds within %.2f %% (sequence %d)", a.edges.size(),
               b.edges.size(), static_cast<double>(bounds * 100.0f), sequence);
}

/// S5.6: a particle system Create makes plays on the stage, crosses the export
/// with its numbers and its material, and one undo takes both.
Outcome CreatedEmitterPlays(Ctx& c) {
    if (!wem::IsStarCraft(c.session->DrawnProfile()))
        return Say(Verdict::Skip, "not a StarCraft model");
    edit::EditSession& session = *c.app.Edit().Session();
    const u32 model = session.ModelIndex();
    u32 bone = wem::kInvalidNode;
    for (u32 n = 0; n < session.Nodes()->size() && bone == wem::kInvalidNode; ++n)
        if (session.Nodes()->nodes[n].kind == wem::NodeKind::Bone)
            bone = n;
    const usize nodesBefore = session.Nodes()->size();
    const usize slotsBefore = session.Document().models[model].materialSlots.size();
    const u32 made = edit::CommitCreated(
        session, edit::EffectDraft(*session.Nodes(), edit::CreateTool::Sc2Particle, bone), "created emitter");
    if (made == wem::kInvalidNode)
        return Say(Verdict::Fail, "Create made no particle system");
    const wem::Sc2ParticleEmitterPayload created =
        std::get<wem::Sc2ParticleEmitterPayload>(session.Nodes()->nodes[made].payload);
    const usize slots = session.Document().models[model].materialSlots.size();

    // The stage plays it.
    usize drawn = 0;
    {
        StageScene s(c);
        if (!s.Build(made, Always()) || !s.Spawn()) {
            session.Undo();
            return Say(Verdict::Fail, "the stage did not spawn");
        }
        s.Settle();
        s.Advance(1.0f);
        EffectInspect seen;
        const i32 id = M3Id(s, StageNodeOf(s, made));
        if (id >= 0)
            s.Inspect(EffectKind::Particle, id, seen);
        drawn = seen.particles.size();
    }

    // Exported as Export writes it, read back: the same numbers, a material.
    io::M3ExportOptions exportOptions;
    exportOptions.profile = session.DrawnProfile();
    const io::M3ExportResult exported = io::ConvertWemToM3(session.Document(), exportOptions);
    std::string crossed = "the export failed";
    if (exported.ok()) {
        const std::vector<u8> bytes = m3::Writer().write(*exported.model);
        m3::Parser parser;
        const m3::Model back = parser.parse(std::span<const u8>(bytes.data(), bytes.size()));
        const auto document = wem::M3Converter{}.fromM3(back, session.DrawnProfile());
        crossed = document.ok() ? "no particle system read back at its rate" : "the export did not read back";
        if (document.ok())
            for (const wem::Node& node : document->models.front().nodes.nodes) {
                const auto* p = std::get_if<wem::Sc2ParticleEmitterPayload>(&node.payload);
                if (!p || p->isCopy() || p->emissionRate.initValue != created.emissionRate.initValue)
                    continue;
                char why[256];
                std::snprintf(why, sizeof why,
                              "read back: lifetime %g, speed %g, size %g, max %u, material %u of %zu",
                              static_cast<double>(p->lifetime.initValue), static_cast<double>(p->initialSpeed.initValue),
                              static_cast<double>(p->sizeAnimation.initValue.x), p->maxParticles, p->materialSlot,
                              document->models.front().materialSlots.size());
                crossed = why;
                if (p->lifetime.initValue == created.lifetime.initValue &&
                    p->initialSpeed.initValue == created.initialSpeed.initValue &&
                    p->maxParticles == created.maxParticles &&
                    p->sizeAnimation.initValue.x == created.sizeAnimation.initValue.x &&
                    p->materialSlot < document->models.front().materialSlots.size()) {
                    crossed.clear();
                    break;
                }
            }
    }

    session.Undo();
    const bool undone = session.Nodes()->size() == nodesBefore &&
                        session.Document().models[model].materialSlots.size() == slotsBefore;
    if (slots != slotsBefore + 1 || created.materialSlot != slotsBefore)
        return Say(Verdict::Fail, "it made %zu material slots, and draws with slot %u", slots - slotsBefore,
                   created.materialSlot);
    if (!undone)
        return Say(Verdict::Fail, "one undo left %zu nodes and %zu slots", session.Nodes()->size(),
                   session.Document().models[model].materialSlots.size());
    if (!crossed.empty())
        return Say(Verdict::Fail, "%s", crossed.c_str());
    if (drawn == 0)
        return Say(Verdict::Fail, "the stage drew no particle of it in a second");
    return Say(Verdict::Pass, "%zu particles a second in; it crossed the export; one undo took it and its material",
               drawn);
}


// ---- X0: StarCraft II effects (EDIT_MODE_SC2_EFFECTS_PLAN.md X0) ----------------------

/// The frame the overlay draws @p stageNode's gizmos in at the stage's clock:
/// `RuntimeFrame` of the host sampler's pose, in render space, as
/// `EffectOverlay::Build` makes it.
Matrix44f OverlayFrame(StageScene& s, u32 stageNode) {
    renderer::model::Actor* actor = s.Actor();
    const u32 clip = edit::ClipOfSequence(s.stage.document, 0, s.sequence);
    const f32 duration = clip < s.stage.document.clips.size() ? s.stage.document.clips[clip].duration : 0.0f;
    const f32 time = static_cast<f32>(s.globalMs) * 0.001f;
    edit::PoseTime when;
    when.clip = clip;
    when.ms = static_cast<u32>((duration > 0.0f ? std::fmod(time, duration) : 0.0f) * 1000.0f);
    when.globalMs = s.globalMs;
    const edit::NodePose pose = edit::PoseNodes(s.stage.document, 0, when, {}, /*constrain=*/false);
    const Matrix44f toRender =
        edit::DocumentToRender(actor->worldTransform, actor->worldScale, s.stage.document.space);
    return edit::RuntimeFrame(s.stage.document, 0, stageNode, pose.frame[stageNode], s.profile) * toRender;
}

/// How far two frames part: the origins' distance over the frame's scale, the
/// largest angle between their axes in degrees, and the largest ratio of
/// their axes' lengths.
struct FrameGap {
    f32 offset = 0.0f;
    f32 degrees = 0.0f;
    f32 scale = 0.0f;
};

FrameGap GapOf(const Matrix44f& drawn, const Matrix44f& runtime) {
    FrameGap gap;
    f32 unit = 0.0f;
    for (int r = 0; r < 3; ++r) {
        const Vector3f a{drawn.data[r][0], drawn.data[r][1], drawn.data[r][2]};
        const Vector3f b{runtime.data[r][0], runtime.data[r][1], runtime.data[r][2]};
        unit = std::max(unit, b.length());
        const f32 la = a.length(), lb = b.length();
        if (la > 1e-9f && lb > 1e-9f) {
            const f32 cosine = std::clamp(a.dot(b) / (la * lb), -1.0f, 1.0f);
            gap.degrees = std::max(gap.degrees, std::acos(cosine) * 57.2957795f);
        }
        gap.scale = std::max(gap.scale, std::abs(la - lb) / std::max(lb, 1e-9f));
    }
    const Vector3f oa{drawn.data[3][0], drawn.data[3][1], drawn.data[3][2]};
    const Vector3f ob{runtime.data[3][0], runtime.data[3][1], runtime.data[3][2]};
    gap.offset = (oa - ob).length() / std::max(unit, 1e-6f);
    return gap;
}

/// The nodes of @p stageNode's chain whose transform the playing clip leaves
/// unkeyed and whose rest differs from their stored value (an `.m3`'s BONE
/// values), which both sides should pose at the value: WEM's `RestsPlayed`
/// posed them at the bind until it read StarCraft II's `initValue`. Empty when
/// there is none.
std::string RestsUnkeyed(StageScene& s, u32 stageNode) {
    const wem::Model& model = s.stage.document.models[0];
    const u32 clip = edit::ClipOfSequence(s.stage.document, 0, s.sequence);
    std::string found;
    for (u32 n = stageNode; n < model.nodes.size(); n = model.nodes.nodes[n].parent) {
        const wem::Transform& local = model.nodes.nodes[n].local;
        for (const wem::AnimChannel& channel : model.animChannels.channels) {
            if (channel.target.kind != wem::TrackTarget::Kind::Node || channel.target.node != n ||
                !channel.hasInitValue())
                continue;
            const wem::Channel which = channel.target.channel;
            if (which != wem::Channel::Translation && which != wem::Channel::Rotation && which != wem::Channel::Scale)
                continue;
            if (clip < s.stage.document.clips.size()) {
                const wem::SubTrack* track = wem::FindSubTrack(s.stage.document.clips[clip], channel.id);
                if (track && !track->times.empty())
                    continue;
            }
            f32 v[4] = {0, 0, 0, 0};
            std::memcpy(v, channel.initValue.data(), std::min<usize>(channel.initValue.size(), sizeof v));
            const f32* rest = which == wem::Channel::Translation ? &local.translation.x
                            : which == wem::Channel::Scale       ? &local.scale.x
                                                                 : &local.rotation.x;
            const int count = which == wem::Channel::Rotation ? 4 : 3;
            f32 gap = 0.0f;
            for (int k = 0; k < count; ++k)
                gap = std::max(gap, std::abs(v[k] - rest[k]));
            if (gap > 1e-3f)
                found += " '" + model.nodes.nodes[n].name + "' " + wem::ToString(which);
        }
        if (model.nodes.nodes[n].parent >= model.nodes.size() || model.nodes.nodes[n].parent == n)
            break;
    }
    return found.empty() ? std::string{}
                         : "unkeyed in the clip and resting off their stored value:" + found + "; ";
}

/// G-X0: the overlay draws in the matrix the emitter received, at rest and
/// mid-clip: the model's first `PAR_` (a Mesh one when it has one) and its
/// first ribbon.
Outcome FrameIsRuntime(Ctx& c) {
    const wem::Document& document = c.session->Document();
    const u32 model = c.session->ModelIndex();
    u32 particle = wem::kInvalidNode, mesh = wem::kInvalidNode, ribbon = wem::kInvalidNode;
    for (const u32 n : edit::EffectNodes(document, model, c.session->DrawnProfile())) {
        const wem::Node& node = document.models[model].nodes.nodes[n];
        if (const auto* p = std::get_if<wem::Sc2ParticleEmitterPayload>(&node.payload); p && !p->isCopy()) {
            if (particle == wem::kInvalidNode)
                particle = n;
            if (mesh == wem::kInvalidNode && p->emitterShape == wem::Sc2EmitterShape::Mesh)
                mesh = n;
        }
        if (node.kind == wem::NodeKind::Sc2RibbonEmitter && ribbon == wem::kInvalidNode)
            ribbon = n;
    }
    std::vector<u32> effects;
    for (const u32 n : {mesh != wem::kInvalidNode ? mesh : particle, ribbon})
        if (n != wem::kInvalidNode)
            effects.push_back(n);
    if (effects.empty())
        return Say(Verdict::Skip, "no StarCraft II particle system or ribbon");
    std::string detail;
    bool failed = false;
    for (const u32 effect : effects) {
        const bool isRibbon = document.models[model].nodes.nodes[effect].kind == wem::NodeKind::Sc2RibbonEmitter;
        StageScene s(c);
        if (!s.Build(effect, Always()) || !s.Spawn())
            return Say(Verdict::Fail, "the stage did not spawn node %u", effect);
        s.Settle();
        const u32 stageNode = StageNodeOf(s, effect);
        const i32 id = M3Id(s, stageNode);
        const u32 clip = edit::ClipOfSequence(s.stage.document, 0, s.sequence);
        const f32 duration = clip < s.stage.document.clips.size() ? s.stage.document.clips[clip].duration : 0.0f;
        for (int at = 0; at < 2; ++at) {
            if (at == 1)
                s.Advance(duration > 0.0f ? duration * 0.5f : 1.0f);
            EffectInspect inspect;
            bool found = s.Inspect(isRibbon ? EffectKind::Ribbon : EffectKind::Particle, id, inspect,
                                   renderer::kInspectBounds);
            if (!found && !isRibbon)
                found = s.Inspect(EffectKind::ModelParticle, id, inspect, renderer::kInspectBounds);
            if (!found)
                return Say(Verdict::Fail, "node %u: the runtime holds no emitter %d", effect, id);
            const Matrix44f drawn = OverlayFrame(s, stageNode);
            const FrameGap gap = GapOf(drawn, inspect.emitterWorld);
            const bool off = gap.offset > 1e-3f || gap.degrees > 0.05f || gap.scale > 1e-3f;
            if (off && !failed) {
                // The first miss in full: which part of the frame parts.
                const auto rows = [](const Matrix44f& m) {
                    char text[320];
                    std::snprintf(text, sizeof text, "[%.3f %.3f %.3f | %.3f %.3f %.3f | %.3f %.3f %.3f | %.3f %.3f %.3f]",
                                  m.data[0][0], m.data[0][1], m.data[0][2], m.data[1][0], m.data[1][1], m.data[1][2],
                                  m.data[2][0], m.data[2][1], m.data[2][2], m.data[3][0], m.data[3][1], m.data[3][2]);
                    return std::string(text);
                };
                detail += "drawn " + rows(drawn) + " runtime " + rows(inspect.emitterWorld) + "; ";
                detail += RestsUnkeyed(s, stageNode);
            }
            failed = failed || off;
            char line[200];
            std::snprintf(line, sizeof line, "%s node %u %s: origin %.4f, axes %.3f deg, scale %.4f; ",
                          isRibbon ? "ribbon" : "particles", effect, at == 0 ? "at rest" : "mid-clip",
                          static_cast<double>(gap.offset), static_cast<double>(gap.degrees),
                          static_cast<double>(gap.scale));
            detail += line;
        }
    }
    return Say(failed ? Verdict::Fail : Verdict::Pass, "%s", detail.c_str());
}

/// The model's `PAR_`s drawn as billboards, whose quads are centred on them.
std::vector<u32> BillboardSystems(const Ctx& c) {
    std::vector<u32> out;
    const wem::Document& document = c.session->Document();
    const u32 model = c.session->ModelIndex();
    for (const u32 n : edit::EffectNodes(document, model, c.session->DrawnProfile()))
        if (const auto* p = std::get_if<wem::Sc2ParticleEmitterPayload>(&document.models[model].nodes.nodes[n].payload))
            if (!p->isCopy() && static_cast<u32>(p->instanceType) == 0u)
                out.push_back(n);
    return out;
}

/// E-S1: each particle's resolved position is the centre of its built quad, on
/// the first billboard system that holds particles a second in.
Outcome InspectSc2Positions(Ctx& c) {
    const std::vector<u32> systems = BillboardSystems(c);
    if (systems.empty())
        return Say(Verdict::Skip, "no StarCraft II billboard system");
    for (const u32 effect : systems) {
        StageScene s(c);
        if (!s.Build(effect, Always()) || !s.Spawn())
            return Say(Verdict::Fail, "the stage did not spawn node %u", effect);
        s.Settle();
        s.Advance(1.0f);
        EffectInspect inspect;
        const i32 id = M3Id(s, StageNodeOf(s, effect));
        if (!s.Inspect(EffectKind::Particle, id, inspect))
            return Say(Verdict::Fail, "node %u: no emitter %d", effect, id);
        if (inspect.particles.empty())
            continue;
        if (inspect.quads.size() != inspect.particles.size() * 6)
            return Say(Verdict::Fail, "node %u: %zu particles, %zu quad vertices", effect, inspect.particles.size(),
                       inspect.quads.size());
        f32 worst = 0.0f, size = 0.0f;
        for (usize i = 0; i < inspect.particles.size(); ++i) {
            const renderer::Vertex* q = inspect.quads.data() + 6 * i;
            const Vector3f centre = (q[0].position + q[1].position + q[2].position + q[3].position) * 0.25f;
            worst = std::max(worst, (centre - inspect.particles[i].position).length() /
                                        std::max(inspect.particles[i].size, 1e-4f));
            size = std::max(size, inspect.particles[i].size);
        }
        if (worst > 1e-3f)
            return Say(Verdict::Fail, "node %u: a particle sits %.4f of its size off its quad's centre", effect,
                       static_cast<double>(worst));
        return Say(Verdict::Pass, "node %u: %zu particles on their quads' centres (worst %.2e of a size, largest %.3f)",
                   effect, inspect.particles.size(), static_cast<double>(worst), static_cast<double>(size));
    }
    return Say(Verdict::Skip, "no billboard system holds a particle a second in");
}

/// E-S1: the quads are the live build's for the same camera.
Outcome InspectSc2Quads(Ctx& c) {
    const u32 effect = FirstSc2Particle(c, false);
    if (effect == wem::kInvalidNode)
        return Say(Verdict::Skip, "no StarCraft II particle system");
    StageScene s(c);
    if (!s.Build(effect, Always()) || !s.Spawn())
        return Say(Verdict::Fail, "the stage did not spawn");
    s.Settle();
    s.Advance(1.0f);
    const i32 id = M3Id(s, StageNodeOf(s, effect));
    EffectInspect inspect;
    s.Inspect(EffectKind::Particle, id, inspect);
    const Matrix44f view = c.service.SceneAt(s.id).Camera().GetViewMatrix();
    c.service.SetActiveScene(s.id);
    std::vector<renderer::Vertex> verts;
    std::vector<renderer::particle::EmitterDrawList> draws;
    c.service.Particles().BuildGeometry(view, {verts, draws});
    c.service.SetActiveScene(c.doc.scene);
    i32 offset = -1, count = 0;
    for (const auto& dl : draws)
        if (dl.model == s.actor && dl.emitterId == id) {
            offset = dl.vertexOffset;
            count = dl.vertexCount;
        }
    if (inspect.quads.empty() || offset < 0)
        return Say(Verdict::Fail, "%zu inspected vertices; the build drew %d", inspect.quads.size(), count);
    if (static_cast<i32>(inspect.quads.size()) != count ||
        std::memcmp(inspect.quads.data(), verts.data() + offset, sizeof(renderer::Vertex) * static_cast<usize>(count)) != 0)
        return Say(Verdict::Fail, "%zu inspected vertices differ from the build's %d", inspect.quads.size(), count);
    return Say(Verdict::Pass, "%d vertices, identical to the build's", count);
}

/// E-S1: a trail's nodes are the strip the build makes: each flat row's two
/// edges, or each tube ring's centre and radius.
Outcome InspectSc2Nodes(Ctx& c) {
    const wem::Document& document = c.session->Document();
    const u32 model = c.session->ModelIndex();
    std::vector<u32> trails;
    for (const u32 n : edit::EffectNodes(document, model, c.session->DrawnProfile()))
        if (const auto* r = std::get_if<wem::Sc2RibbonEmitterPayload>(&document.models[model].nodes.nodes[n].payload))
            if (r->splinePoints.empty())
                trails.push_back(n);
    if (trails.empty())
        return Say(Verdict::Skip, "no StarCraft II trail");
    // The first trail that lays a strip in its first second.
    for (const u32 effect : trails) {
        StageScene s(c);
        if (!s.Build(effect, Always()) || !s.Spawn())
            return Say(Verdict::Fail, "the stage did not spawn node %u", effect);
        s.Settle();
        s.Advance(1.0f);
        const i32 id = M3Id(s, StageNodeOf(s, effect));
        EffectInspect inspect;
        if (!s.Inspect(EffectKind::Ribbon, id, inspect, renderer::kInspectEdges))
            return Say(Verdict::Fail, "node %u: no ribbon %d", effect, id);
        if (inspect.ribbonNodes.size() < 2)
            continue;

        const Matrix44f view = c.service.SceneAt(s.id).Camera().GetViewMatrix();
        c.service.SetActiveScene(s.id);
        const renderer::ribbon::RibbonEmitter* live = c.service.Ribbons().GetEmitter(s.actor, id);
        renderer::ribbon::RibbonBuildContext ctx;
        ctx.cameraDir = renderer::particle::sc2::CameraFromView(view).direction;
        std::vector<renderer::Vertex> flat;
        std::vector<renderer::ribbon::RibbonDrawList> draws;
        std::vector<renderer::sc2::M3WorldVertex> strip;
        if (live)
            live->BuildStage(ctx, flat, draws, &strip);
        c.service.SetActiveScene(c.doc.scene);
        if (!live || strip.empty())
            return Say(Verdict::Fail, "the build made no strip of ribbon %d", id);

        const auto& desc = live->Desc().sc2;
        const renderer::ribbon::Sc2Section section =
            renderer::ribbon::Sc2SectionFor(desc, renderer::ribbon::UsesSmoothFrame(desc.simTechnique, false));
        const usize nodes = inspect.ribbonNodes.size();
        const usize perSegment = section.tube ? 6u * static_cast<usize>(section.ringEdges) : 6u;
        if (strip.size() != (nodes - 1) * perSegment)
            return Say(Verdict::Fail, "%zu nodes, but the strip holds %zu vertices (%zu a segment)", nodes, strip.size(),
                       perSegment);
        f32 worst = 0.0f;
        for (usize i = 0; i < nodes; ++i) {
            const EffectInspect::RibbonNode& n = inspect.ribbonNodes[i];
            const usize segment = i + 1 < nodes ? i : i - 1;
            const usize corner = i + 1 < nodes ? 0u : 2u; // a0, or the last ring's b0
            const f32 width = std::max(n.halfWidth, 1e-4f);
            if (!section.tube) {
                const Vector3f top = strip[segment * 6 + corner].position;
                const Vector3f bottom = strip[segment * 6 + corner + 1 + (corner ? 1 : 0)].position;
                worst = std::max({worst, (top - inspect.edges[i].top).length() / width,
                                  (bottom - inspect.edges[i].bottom).length() / width});
            } else {
                Vector3f centre{0, 0, 0};
                for (i32 k = 0; k < section.ringEdges; ++k)
                    centre = centre + strip[(segment * section.ringEdges + k) * 6 + corner].position;
                centre = centre * (1.0f / static_cast<f32>(section.ringEdges));
                const f32 radius = (strip[(segment * section.ringEdges + 1) * 6 + corner].position - n.position).length();
                worst = std::max({worst, (centre - n.position).length() / width, std::abs(radius - n.halfWidth) / width});
            }
        }
        if (worst > 1e-3f)
            return Say(Verdict::Fail, "node %u: a node is %.4f of its half width off the strip", effect,
                       static_cast<double>(worst));
        return Say(Verdict::Pass, "node %u: %zu nodes on the strip (%s, worst %.2e of a half width)", effect, nodes,
                   section.tube ? "tube" : "flat", static_cast<double>(worst));
    }
    return Say(Verdict::Skip, "no trail lays a strip in its first second");
}

/// X1: on the closed form, the Paths lens's flight is where the particle goes.
/// A flight read once, then three later moments, each a whole number of
/// milliseconds on and landing on one of its samples; the emitter holds still,
/// so what is read now stays true.
Outcome PathsMatchLive(Ctx& c) {
    const wem::Document& document = c.session->Document();
    const u32 model = c.session->ModelIndex();
    for (const u32 effect : edit::EffectNodes(document, model, c.session->DrawnProfile())) {
        const auto* p = std::get_if<wem::Sc2ParticleEmitterPayload>(&document.models[model].nodes.nodes[effect].payload);
        if (!p || p->isCopy())
            continue;
        StageScene s(c);
        if (!s.Build(effect, Always()))
            return Say(Verdict::Fail, "the stage did not build node %u", effect);
        s.sequence = -1;
        if (!s.Spawn())
            return Say(Verdict::Fail, "the stage did not spawn node %u", effect);
        s.Settle();
        s.Advance(Midlife(c, effect));
        const i32 id = M3Id(s, StageNodeOf(s, effect));
        EffectInspect before;
        if (!s.Inspect(EffectKind::Particle, id, before, renderer::kInspectParticles | renderer::kInspectPaths) ||
            before.pathSamples < 2 || before.particles.empty())
            continue;
        // The moments: a particle's sample a whole millisecond ahead, short
        // of its death.
        struct Mark {
            i32 ms;
            usize particle;
            usize sample;
            /// Seconds the whole millisecond lands past the sample.
            f32 past;
        };
        std::vector<Mark> marks;
        const usize n = before.pathSamples;
        for (usize i = 0; i < before.particles.size(); ++i) {
            const EffectInspect::Particle& q = before.particles[i];
            for (usize k = 1; k + 1 < n; ++k) {
                const f32 ms = (q.lifetime * static_cast<f32>(k) / static_cast<f32>(n - 1) - q.age) * 1000.0f;
                if (ms >= 20.0f && std::abs(ms - std::round(ms)) <= 0.02f)
                    marks.push_back({static_cast<i32>(std::lround(ms)), i, k, (std::round(ms) - ms) * 0.001f});
            }
        }
        std::sort(marks.begin(), marks.end(), [](const Mark& a, const Mark& b) { return a.ms < b.ms; });
        std::vector<Mark> chosen;
        for (const Mark& mark : marks)
            if (chosen.size() < 3 && (chosen.empty() || mark.ms > chosen.back().ms))
                chosen.push_back(mark);
        if (chosen.size() < 3)
            continue;
        i32 at = 0;
        f32 worst = 0.0f, moved = 0.0f;
        std::string detail;
        for (const Mark& mark : chosen) {
            std::vector<i32> steps;
            for (i32 left = mark.ms - at; left > 0; left -= 16)
                steps.push_back(std::min(left, 16));
            s.AdvanceSteps(steps);
            at = mark.ms;
            EffectInspect later;
            s.Inspect(EffectKind::Particle, id, later, renderer::kInspectParticles);
            const u64 key = before.particles[mark.particle].key;
            const auto found = std::find_if(later.particles.begin(), later.particles.end(),
                                            [&](const EffectInspect::Particle& q) { return q.key == key; });
            if (found == later.particles.end())
                return Say(Verdict::Fail, "node %u: the particle followed is gone %d ms on, short of its death",
                           effect, mark.ms);
            // The sample, carried along the flight's own tangent to where the
            // whole millisecond lands.
            const Vector3f* flight = before.paths.data() + mark.particle * n;
            const f32 step = before.particles[mark.particle].lifetime / static_cast<f32>(n - 1);
            const Vector3f tangent = (flight[mark.sample + 1] - flight[mark.sample - 1]) * (0.5f / step);
            const f32 gap = (found->position - (flight[mark.sample] + tangent * mark.past)).length();
            const f32 went = (found->position - before.particles[mark.particle].position).length();
            worst = std::max(worst, gap);
            moved = std::max(moved, went);
            char line[96];
            std::snprintf(line, sizeof line, "%d ms on: %.2e off, %.3f flown; ", mark.ms, static_cast<double>(gap),
                          static_cast<double>(went));
            detail += line;
        }
        // A flight that goes nowhere holds any path: look further.
        if (moved <= 1e-2f)
            continue;
        return Say(worst <= 1e-3f ? Verdict::Pass : Verdict::Fail, "node %u: %s(%zu particles, %zu samples a flight)",
                   effect, detail.c_str(), before.particles.size(), n);
    }
    return Say(Verdict::Skip, "no StarCraft II system on the closed form holds particles");
}

/// G-X14 on the stage: restarted, run for twice the window and held, the
/// stage's trails are their forecasts, node for node -- E-S1's nodes against
/// the forecast's true strip, within 1e-4 of its length.
Outcome ForecastIsLive(Ctx& c) {
    const wem::Document& document = c.session->Document();
    const u32 model = c.session->ModelIndex();
    std::string detail;
    bool failed = false;
    u32 compared = 0;
    for (const u32 effect : edit::EffectNodes(document, model, c.session->DrawnProfile())) {
        const auto* ribbon =
            std::get_if<wem::Sc2RibbonEmitterPayload>(&document.models[model].nodes.nodes[effect].payload);
        if (!ribbon || !ribbon->splinePoints.empty())
            continue;
        StageScene s(c);
        if (!s.Build(effect, Always()) || !s.Spawn())
            return Say(Verdict::Fail, "the stage did not spawn node %u", effect);
        s.Settle();
        const bool lengthEnded = ribbon->cullMethod == wem::Sc2RibbonCull::Length;
        const f32 window = edit::ForecastWindowSeconds(lengthEnded, ribbon->lifetime.initValue,
                                                       ribbon->maxLength.initValue, ribbon->initialSpeed.initValue, 0.0f);
        const i64 ranMs = static_cast<i64>(2.0f * window * 1000.0f);
        s.Advance(2.0f * window);
        const i32 id = M3Id(s, StageNodeOf(s, effect));
        renderer::ribbon::ForecastRequest request;
        request.steps = edit::ForecastSteps(60, edit::EffectStepsTo(60, ranMs), window, false);
        renderer::ribbon::RibbonForecast forecast;
        if (!c.service.ForecastRibbon(s.id, s.actor, id, request, forecast))
            return Say(Verdict::Fail, "node %u: no forecast of ribbon %d", effect, id);
        EffectInspect inspect;
        if (!s.Inspect(EffectKind::Ribbon, id, inspect, renderer::kInspectEdges))
            return Say(Verdict::Fail, "node %u: no ribbon %d", effect, id);
        std::vector<Vector3f> live;
        for (const EffectInspect::RibbonNode& n : inspect.ribbonNodes)
            live.push_back(n.position);
        std::vector<Vector3f> drawn;
        for (const auto& n : forecast.nodes)
            if (!n.extended)
                drawn.push_back(n.position);
        f32 length = 0.0f, worst = 0.0f;
        for (usize i = 1; i < live.size(); ++i)
            length += (live[i] - live[i - 1]).length();
        const bool same = drawn.size() == live.size();
        if (same)
            for (usize i = 0; i < live.size(); ++i)
                worst = std::max(worst, (drawn[i] - live[i]).length() / std::max(length, 1e-3f));
        const bool off = !same || worst > 1e-4f;
        failed = failed || off;
        ++compared;
        char line[200];
        std::snprintf(line, sizeof line, "node %u: %zu live, %zu forecast (%zu with the extension), worst %.2e; ",
                      effect, live.size(), drawn.size(), forecast.nodes.size(), static_cast<double>(worst));
        detail += line;
    }
    if (compared == 0)
        return Say(Verdict::Skip, "no StarCraft II trail");
    return Say(failed ? Verdict::Fail : Verdict::Pass, "%s", detail.c_str());
}

/// A trail's stage run for twice its window and held, and its forecast then.
struct HeldForecast {
    renderer::ribbon::RibbonForecast forecast;
    f32 rowScale = 1.0f;
    bool ok = false;
    /// As the overlay solves in them: the emitter's frame, render units per
    /// the record's, and the camera's axis.
    edit::Basis frame;
    f32 unit = 1.0f;
    Vector3f forward{0, 0, 1};
    /// How far the emitter's frame turned, in degrees, and moved, over the
    /// window: a streamer's stands still.
    f32 turned = 0.0f, moved = 0.0f;
    /// The matrix the runtime turned the launches by.
    Matrix44f emitterWorld = Matrix44f::identity();
};

/// The stage camera's looking direction, as the runtime takes it from the view
/// (`CameraFromView`): what a drag plane faces, and what BUILD widens toward.
Vector3f CameraAxis(Ctx& c, renderer::SceneId scene) {
    const Matrix44f& v = c.service.SceneAt(scene).Camera().GetViewMatrix();
    const Vector3f axis{-v.data[0][2], -v.data[1][2], -v.data[2][2]};
    const f32 length = axis.length();
    return length > 1e-6f ? axis * (1.0f / length) : Vector3f{0, 0, 1};
}

/// @p runSeconds, when given, is how long the stage runs: one moment of its
/// animation for every run compared, whatever window each one forecasts.
HeldForecast ForecastHeld(Ctx& c, u32 effect, const wem::Document& source, bool held = false, f32 runSeconds = 0.0f,
                          f32 extension = 2.0f) {
    HeldForecast out;
    const auto& ribbon = std::get<wem::Sc2RibbonEmitterPayload>(
        source.models[c.session->ModelIndex()].nodes.nodes[effect].payload);
    StageScene s(c);
    if (!s.Build(effect, Always(), &source) || !s.Spawn())
        return out;
    s.Settle();
    const bool lengthEnded = ribbon.cullMethod == wem::Sc2RibbonCull::Length;
    // A longer extension needs a window that laid it.
    const f32 window = edit::ForecastWindowSeconds(lengthEnded, ribbon.lifetime.initValue, ribbon.maxLength.initValue,
                                                   ribbon.initialSpeed.initValue, 0.0f) *
                       extension / 2.0f;
    const f32 run = std::max(runSeconds > 0.0f ? runSeconds : 2.0f * window, window);
    s.Advance(run);
    const i32 id = M3Id(s, StageNodeOf(s, effect));
    renderer::ribbon::ForecastRequest request;
    request.extension = extension;
    request.steps = edit::ForecastSteps(60, edit::EffectStepsTo(60, static_cast<i64>(run * 1000.0f)), window, held);
    out.ok = c.service.ForecastRibbon(s.id, s.actor, id, request, out.forecast);
    EffectInspect inspect;
    if (s.Inspect(EffectKind::Ribbon, id, inspect, 0)) {
        out.rowScale = std::max(renderer::ribbon::MaxRowLength(inspect.emitterWorld), 1e-6f);
        out.emitterWorld = inspect.emitterWorld;
    }
    out.frame = edit::BasisOf(OverlayFrame(s, StageNodeOf(s, effect)));
    // The frame back over the window, a few times: how much it turned and moved.
    const i32 now = s.globalMs;
    for (int k = 1; k <= 4; ++k) {
        s.globalMs = now - static_cast<i32>(window * 250.0f * static_cast<f32>(k));
        const edit::Basis then = edit::BasisOf(OverlayFrame(s, StageNodeOf(s, effect)));
        const f32 x = std::clamp(then.x.dot(out.frame.x), -1.0f, 1.0f);
        const f32 z = std::clamp(then.z.dot(out.frame.z), -1.0f, 1.0f);
        out.turned = std::max(out.turned, std::max(std::acos(x), std::acos(z)) * 57.2957795f);
        out.moved = std::max(out.moved, (then.origin - out.frame.origin).length());
    }
    s.globalMs = now;
    renderer::model::Actor* actor = s.Actor();
    const Matrix44f toRender = edit::DocumentToRender(actor->worldTransform, actor->worldScale, s.stage.document.space);
    out.unit = Vector3f{toRender.data[0][0], toRender.data[0][1], toRender.data[0][2]}.length();
    out.forward = CameraAxis(c, s.id);
    return out;
}

/// A ray onto @p at across the strip's run @p along there, as a camera would
/// look at a handle: never down the strip.
std::pair<Vector3f, Vector3f> RayOnto(const Vector3f& at, const Vector3f& along) {
    const Vector3f run = along * (1.0f / std::max(along.length(), 1e-6f));
    const Vector3f axis = std::abs(run.z) < 0.9f ? Vector3f{0, 0, 1} : Vector3f{1, 0, 0};
    Vector3f dir = cross(run, axis);
    dir = dir * (1.0f / std::max(dir.length(), 1e-6f));
    return {at - dir * 50.0f, dir};
}

/// The true strip's end: the cut, or its oldest node.
Vector3f TrueEnd(const renderer::ribbon::RibbonForecast& f) {
    if (f.cut >= 0)
        return f.cutPoint;
    for (const auto& n : f.nodes)
        if (!n.extended)
            return n.position;
    return f.nodes.empty() ? Vector3f{0, 0, 0} : f.nodes.back().position;
}

/// G-X11, X8's part: Shape's Tail dragged to a node lands there once the
/// forecast refreshes, within a segment; Spacing's period within 2 %.
Outcome RibbonHandlesLand(Ctx& c) {
    const wem::Document& document = c.session->Document();
    const u32 model = c.session->ModelIndex();
    std::string skipped;
    for (const u32 effect : edit::EffectNodes(document, model, c.session->DrawnProfile())) {
        const auto* ribbon =
            std::get_if<wem::Sc2RibbonEmitterPayload>(&document.models[model].nodes.nodes[effect].payload);
        if (!ribbon || !ribbon->splinePoints.empty())
            continue;
        // A keyed field is dragged as its whole track; this drives the rest.
        const auto keyed = [&](wem::Sc2RibbonProperty property) {
            const u32 channel = edit::PropertyChannel(document.models[model], effect, static_cast<u32>(property));
            return channel != edit::kNoChannel && edit::ClipsKeying(document, model, channel).Keyed();
        };
        if (keyed(wem::Sc2RibbonProperty::Lifetime) || keyed(wem::Sc2RibbonProperty::MaxLength))
            continue;
        // A pre-rolled trail's spawn runs ahead by a time its length bounds: a
        // new length moves its clock, and every wave's phase with it, so the
        // game lays another strip, not this one cut elsewhere.
        if ((ribbon->flags & 0x800u) != 0) {
            skipped += "node " + std::to_string(effect) + " pre-rolls; ";
            continue;
        }
        const bool lengthEnded = ribbon->cullMethod == wem::Sc2RibbonCull::Length;
        // Every run stands at one moment of the clip.
        const f32 run = 2.0f * edit::ForecastWindowSeconds(lengthEnded, ribbon->lifetime.initValue,
                                                           ribbon->maxLength.initValue, ribbon->initialSpeed.initValue, 0.0f);
        const HeldForecast before = ForecastHeld(c, effect, document, false, run);
        if (!before.ok)
            return Say(Verdict::Fail, "node %u: no forecast", effect);
        const auto& f = before.forecast;
        std::vector<usize> live;
        for (usize i = 0; i < f.nodes.size(); ++i)
            if (!f.nodes[i].extended)
                live.push_back(i);
        if (live.size() < 6)
            continue;
        // Tail: down onto the node two thirds of the way from the head.
        const usize at = live[live.size() / 3];
        const Vector3f target = f.nodes[at].position;
        const auto [tailFrom, tailDir] = RayOnto(target, f.nodes[at + 1].position - f.nodes[at].position);
        const i32 nearest = edit::NearestForecastNode(f, tailFrom, tailDir);
        if (nearest < 0)
            return Say(Verdict::Fail, "node %u: the tail's solve found no node", effect);
        wem::Document copy = document;
        auto& edited = std::get<wem::Sc2RibbonEmitterPayload>(copy.models[model].nodes.nodes[effect].payload);
        // As a pointer held still: each drag frame solves on the forecast the
        // last one made (a length sets the period too, so the strip's sampling
        // moves with it). The node under it is the one nearest the aimed point:
        // a ray across a curled strip passes near its other loops too, which
        // the user, who sees the strip, does not mean.
        HeldForecast after;
        const Vector3f aimed = f.nodes[static_cast<usize>(nearest)].position;
        const renderer::ribbon::RibbonForecast* on = &f;
        std::string frames;
        for (int frame = 0; frame < 4; ++frame) {
            i32 under = -1;
            f32 best = 1e30f;
            for (usize i = 0; i < on->nodes.size(); ++i)
                if (const f32 d = (on->nodes[i].position - aimed).length(); d < best) {
                    best = d;
                    under = static_cast<i32>(i);
                }
            char step[96];
            std::snprintf(step, sizeof step, "[%d of %zu, %.3f off] ", under, on->nodes.size(),
                          under >= 0 ? static_cast<double>((on->nodes[static_cast<usize>(under)].position - aimed).length())
                                     : -1.0);
            frames += step;
            if (under < 0)
                return Say(Verdict::Fail, "node %u: the tail's solve found no node", effect);
            if (lengthEnded)
                edited.maxLength.initValue = edit::ForecastArc(*on, static_cast<usize>(under)) / before.rowScale;
            else
                edited.lifetime.initValue = edit::ForecastAge(*on, static_cast<usize>(under));
            after = ForecastHeld(c, effect, copy, false, run);
            if (!after.ok)
                return Say(Verdict::Fail, "node %u: no forecast after the tail's edit", effect);
            on = &after.forecast;
        }
        // Where the solve put it: the node under the pointer, as the user sees it.
        const usize picked = static_cast<usize>(nearest);
        const f32 segment = (f.nodes[std::min(picked + 1, f.nodes.size() - 1)].position - f.nodes[picked].position).length();
        const f32 tailGap = (TrueEnd(after.forecast) - aimed).length();

        // Spacing: the first tick behind the head, dragged a fifth of the way
        // toward it; the age there is the new period.
        wem::Document spaced = document;
        auto& density = std::get<wem::Sc2RibbonEmitterPayload>(spaced.models[model].nodes.nodes[effect].payload);
        const usize head = f.nodes.size() - 1;
        const i32 tick = edit::FirstTickBehindHead(f);
        if (tick < 0)
            return Say(Verdict::Fail, "node %u: no tick behind the head", effect);
        const Vector3f first = f.nodes[static_cast<usize>(tick)].position;
        const Vector3f dragged = first + (f.nodes[head].position - first) * 0.2f;
        const auto [spaceFrom, spaceDir] = RayOnto(dragged, f.nodes[head].position - first);
        const std::optional<f32> solved = edit::ForecastAgeAt(f, spaceFrom, spaceDir);
        if (!solved || *solved <= 1e-4f)
            return Say(Verdict::Fail, "node %u: the spacing's solve found no age (%.4f; the head's last ages %.4f %.4f %.4f %.4f)",
                       effect, static_cast<double>(solved.value_or(-1.0f)), static_cast<double>(edit::ForecastAge(f, head)),
                       static_cast<double>(edit::ForecastAge(f, head - 1)), static_cast<double>(edit::ForecastAge(f, head - 2)),
                       static_cast<double>(edit::ForecastAge(f, head - 3)));
        const f32 period = *solved;
        const f32 p = lengthEnded ? ribbon->maxLength.initValue : ribbon->lifetime.initValue;
        density.divisions = p / period;
        const HeldForecast respaced = ForecastHeld(c, effect, spaced, false, run, 8.0f);
        if (!respaced.ok)
            return Say(Verdict::Fail, "node %u: no forecast after the spacing's edit", effect);
        // The laid period: the replayed strip's age span over its gaps, from
        // the first tick behind the head. A segment lands on the sub-step
        // grid, so the span is up to a sub-step off; an extension of eight,
        // laid on the same clock, spreads that over eight times the gaps.
        const auto& g = respaced.forecast;
        const i32 newest = edit::FirstTickBehindHead(g);
        const usize oldest = 0;
        const usize gaps = newest > 0 && oldest < static_cast<usize>(newest) ? static_cast<usize>(newest) - oldest : 0;
        const f32 laid = gaps ? (edit::ForecastAge(g, oldest) - edit::ForecastAge(g, static_cast<usize>(newest))) /
                                    static_cast<f32>(gaps)
                              : 0.0f;
        const f32 spacingGap = period > 0.0f ? std::abs(laid - period) / period : 1.0f;
        const bool ok = tailGap <= segment * 1.0001f + 1e-5f && spacingGap <= 0.02f;
        return Say(ok ? Verdict::Pass : Verdict::Fail,
                   "node %u (%s): the tail lands %.4f from where it was dragged (a segment is %.4f; node %d of %zu, cut "
                   "%d then %d, length %.3f to %.3f at a scale of %.3f; frames %s); the period %.4f s asked, %.4f s laid "
                   "(%.2f %%)",
                   effect, lengthEnded ? "length-ended" : "time-ended", static_cast<double>(tailGap),
                   static_cast<double>(segment), nearest, f.nodes.size(), f.cut, after.forecast.cut,
                   static_cast<double>(ribbon->maxLength.initValue), static_cast<double>(edited.maxLength.initValue),
                   static_cast<double>(before.rowScale), frames.c_str(), static_cast<double>(period), static_cast<double>(laid),
                   static_cast<double>(100.0f * spacingGap));
    }
    return Say(Verdict::Skip, "no StarCraft II trail with an unkeyed life and length lays six segments; %s",
               skipped.c_str());
}

/// G-X14's budget: a held handle's forecast (33 ms steps), timed, each trail
/// alone and on Show ▸ All's stage; the median alone under 1 ms, and the 99th
/// percentile of every one under 4 ms.
Outcome ForecastBudget(Ctx& c) {
    const wem::Document& document = c.session->Document();
    const u32 model = c.session->ModelIndex();
    std::vector<f64> times, alone;
    std::string detail;
    for (const u32 effect : edit::EffectNodes(document, model, c.session->DrawnProfile())) {
        const auto* ribbon =
            std::get_if<wem::Sc2RibbonEmitterPayload>(&document.models[model].nodes.nodes[effect].payload);
        if (!ribbon || !ribbon->splinePoints.empty())
            continue;
        for (const edit::EffectShow show : {edit::EffectShow::Selected, edit::EffectShow::All}) {
            StageScene s(c);
            edit::StageOptions options = Always();
            options.show = show;
            if (!s.Build(effect, options) || !s.Spawn())
                return Say(Verdict::Fail, "the stage did not spawn node %u", effect);
            s.Settle();
            const bool lengthEnded = ribbon->cullMethod == wem::Sc2RibbonCull::Length;
            const f32 window = edit::ForecastWindowSeconds(lengthEnded, ribbon->lifetime.initValue,
                                                           ribbon->maxLength.initValue, ribbon->initialSpeed.initValue,
                                                           0.0f);
            s.Advance(2.0f * window);
            const i32 id = M3Id(s, StageNodeOf(s, effect));
            renderer::ribbon::ForecastRequest request;
            request.steps = edit::ForecastSteps(60, 0, window, true);
            for (int run = 0; run < 40; ++run) {
                renderer::ribbon::RibbonForecast forecast;
                const auto t0 = std::chrono::steady_clock::now();
                c.service.ForecastRibbon(s.id, s.actor, id, request, forecast);
                times.push_back(std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - t0).count());
                if (show == edit::EffectShow::Selected)
                    alone.push_back(times.back());
            }
            // What the flights cost of it, said beside.
            renderer::ribbon::ForecastRequest bare = request;
            bare.flightLines = 0;
            f64 flightless = 0.0;
            for (int run = 0; run < 10; ++run) {
                renderer::ribbon::RibbonForecast forecast;
                const auto t0 = std::chrono::steady_clock::now();
                c.service.ForecastRibbon(s.id, s.actor, id, bare, forecast);
                flightless += std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - t0).count();
            }
            char line[160];
            std::snprintf(line, sizeof line, "node %u %s: %zu steps, %.3f ms without the flights; ", effect,
                          show == edit::EffectShow::All ? "all" : "alone", request.steps.size(), flightless / 10.0);
            detail += line;
        }
    }
    if (times.empty())
        return Say(Verdict::Skip, "no StarCraft II trail");
    std::sort(times.begin(), times.end());
    std::sort(alone.begin(), alone.end());
    const f64 median = alone[alone.size() / 2];
    const f64 p99 = times[std::min(times.size() - 1, times.size() * 99 / 100)];
    return Say(median < 1.0 && p99 < 4.0 ? Verdict::Pass : Verdict::Fail,
               "%zu forecasts at the 33 ms step: median alone %.3f ms, p99 of all %.3f ms, worst %.3f ms; %s",
               times.size(), median, p99, times.back(), detail.c_str());
}

// ---- X8b: a StarCraft II trail's waves and findings (EDIT_MODE_SC2_EFFECTS_PLAN.md X8b) ----

/// The forecast point born at @p birth, between the two nodes either side of
/// it, and the strip's run there; none when the forecast does not reach it.
std::optional<std::pair<Vector3f, Vector3f>> PointBorn(const renderer::ribbon::RibbonForecast& f, f32 birth) {
    for (usize i = 0; i + 1 < f.nodes.size(); ++i) {
        const f32 a = f.nodes[i].birthU, b = f.nodes[i + 1].birthU;
        if (a <= birth && birth <= b && b > a) {
            const f32 u = (birth - a) / (b - a);
            const Vector3f run = f.nodes[i + 1].position - f.nodes[i].position;
            return std::pair{f.nodes[i].position + run * u, run};
        }
    }
    return std::nullopt;
}

/// The crest Waves draws on @p wave, and what its handle solves on.
struct CrestOn {
    usize node = 0;
    edit::WaveCrestGrab grab;
};
std::optional<CrestOn> CrestOf(const HeldForecast& held, const wem::Sc2RibbonEmitterPayload& ribbon,
                               const edit::TrailWave& wave) {
    const renderer::ribbon::RibbonForecast& f = held.forecast;
    const std::vector<usize> crests = edit::WaveCrests(f, wave);
    const std::optional<usize> handled = edit::HandleCrest(f, crests);
    if (!handled)
        return std::nullopt;
    CrestOn out;
    out.node = *handled;
    const auto segment = std::find_if(f.segments.begin(), f.segments.end(), [&](const auto& g) {
        return g.birthU == f.nodes[out.node].birthU;
    });
    if (segment == f.segments.end())
        return std::nullopt;
    out.grab.birth = segment->birth;
    out.grab.age = f.headU - segment->birthU;
    out.grab.curve = edit::Sc2WaveCurveAt(wave.type, wave.frequency, wave.phase, segment->birthU);
    out.grab.yaw = ribbon.initialYaw.initValue;
    out.grab.pitch = ribbon.initialPitch.initValue;
    out.grab.swap = (ribbon.flags & 0x8000u) != 0;
    out.grab.mass = ribbon.mass > 0.0f ? ribbon.mass : 1.0f;
    out.grab.drag = std::max(ribbon.drag, 0.01f);
    out.grab.gravity = ribbon.gravity;
    out.grab.unit = held.unit;
    out.grab.toLocal = Matrix44f::inverse(held.emitterWorld);
    return out;
}

/// The amplitude the crest segment of @p held flies at: its flight from its
/// birth, its fall taken off, back to the wave's angle over its curve.
f32 CrestReads(const HeldForecast& held, const CrestOn& crest, bool pitchChannel) {
    const edit::WaveCrestGrab& g = crest.grab;
    const Vector3f fall =
        Vector3f{0, 0, -1} * (edit::RibbonDropPerGravity(g.age, g.mass, g.drag, g.unit) * g.gravity);
    const Vector3f d = held.forecast.nodes[crest.node].position - g.birth - fall;
    return edit::Sc2WaveSwing(transform_normal(d, g.toLocal), g.yaw, g.pitch, g.swap, pitchChannel) / g.curve;
}

/// G-X11's trail cases (X8b): once the forecast refreshes, a crest dragged to
/// 20° reads 20° within 0.5°, a period dragged to 0.8 s reads within 2 %, and
/// Phase moves the crest to the pointer within one segment.
Outcome WaveHandlesLand(Ctx& c) {
    const wem::Document& document = c.session->Document();
    const u32 model = c.session->ModelIndex();
    std::string detail, skipped;
    bool failed = false;
    u32 tried = 0;
    for (const u32 effect : edit::EffectNodes(document, model, c.session->DrawnProfile())) {
        const auto* ribbon =
            std::get_if<wem::Sc2RibbonEmitterPayload>(&document.models[model].nodes.nodes[effect].payload);
        if (!ribbon || !ribbon->splinePoints.empty())
            continue;
        const bool pitchChannel = !edit::Sc2WavePeriodic(ribbon->yaw.type);
        const wem::Sc2Variation& wave = pitchChannel ? ribbon->pitch : ribbon->yaw;
        if (!edit::Sc2WavePeriodic(wave.type)) {
            skipped += "node " + std::to_string(effect) + " waves yaw " + std::to_string(static_cast<u32>(ribbon->yaw.type)) +
                       ", pitch " + std::to_string(static_cast<u32>(ribbon->pitch.type)) + "; ";
            continue;
        }
        // A keyed field is dragged as its whole track; this drives the rest.
        const auto keyed = [&](wem::Sc2RibbonProperty property) {
            const u32 channel = edit::PropertyChannel(document.models[model], effect, static_cast<u32>(property));
            return channel != edit::kNoChannel && edit::ClipsKeying(document, model, channel).Keyed();
        };
        using SR = wem::Sc2RibbonProperty;
        const SR amplitudeOf = pitchChannel ? SR::PitchAmplitude : SR::YawAmplitude;
        const SR frequencyOf = pitchChannel ? SR::PitchFrequency : SR::YawFrequency;
        if (keyed(amplitudeOf) || keyed(frequencyOf) || keyed(SR::Overlay) || keyed(SR::InitialYaw) ||
            keyed(SR::InitialPitch) || keyed(SR::InitialSpeed)) {
            skipped += "node " + std::to_string(effect) + " keys its wave; ";
            continue;
        }
        const bool lengthEnded = ribbon->cullMethod == wem::Sc2RibbonCull::Length;
        const f32 run = 2.0f * edit::ForecastWindowSeconds(lengthEnded, ribbon->lifetime.initValue,
                                                           ribbon->maxLength.initValue, ribbon->initialSpeed.initValue,
                                                           0.0f);
        const HeldForecast before = ForecastHeld(c, effect, document, false, run);
        if (!before.ok)
            return Say(Verdict::Fail, "node %u: no forecast", effect);
        const renderer::ribbon::RibbonForecast& f = before.forecast;
        // A stepped trail flies by forces, noise or collision, which the
        // closed form leaves out: the refreshed forecast shows the truth.
        if (f.technique == renderer::ribbon::SimTechnique::Legacy) {
            skipped += "node " + std::to_string(effect) + " is stepped; ";
            continue;
        }
        // The solve is in the emitter's frame as it stands: a streamer's, whose
        // segments are all born at one point. A moving emitter's turn at each
        // birth the solve leaves out, and the refreshed forecast shows.
        if (before.turned > 0.05f || before.moved > 1e-3f * before.unit) {
            char moved[120];
            std::snprintf(moved, sizeof moved, "node %u's emitter moves (%.2f\xC2\xB0, %.3f over the window); ",
                          effect, static_cast<double>(before.turned), static_cast<double>(before.moved / before.unit));
            skipped += moved;
            continue;
        }
        const edit::TrailWave w{wave.type, wave.amplitude.initValue, wave.frequency.initValue, ribbon->overlay.initValue};
        const std::optional<CrestOn> crest = CrestOf(before, *ribbon, w);
        if (!crest) {
            skipped += "node " + std::to_string(effect) + " shows no crest; ";
            continue;
        }
        ++tried;
        const Vector3f at = f.nodes[crest->node].position;
        const Vector3f forward = before.forward;
        char line[400];

        // Crest: the pointer where the crest segment flies at 20°, dragged in
        // the plane the crest swings in, as one looks at a wave from its side.
        constexpr f32 kAimDeg = 20.0f;
        const edit::WaveCrestGrab& g = crest->grab;
        const auto launchAt = [&](f32 amplitudeDeg) {
            const f32 swing = amplitudeDeg * g.curve;
            const Vector3f l = edit::RibbonLaunchDir(pitchChannel ? g.yaw : g.yaw + swing,
                                                     pitchChannel ? g.pitch + swing : g.pitch, g.swap);
            const Vector3f d = transform_normal(l, before.emitterWorld);
            return d * (1.0f / std::max(d.length(), 1e-6f));
        };
        const Vector3f dir = launchAt(kAimDeg);
        Vector3f swingNormal = cross(launchAt(std::abs(w.amplitude - kAimDeg) > 1.0f ? w.amplitude : kAimDeg + 5.0f), dir);
        if (swingNormal.length() < 1e-5f)
            return Say(Verdict::Fail, "node %u: the crest swings in no plane", effect);
        swingNormal = swingNormal * (1.0f / swingNormal.length());
        const Vector3f from =
            g.birth + Vector3f{0, 0, -1} * (edit::RibbonDropPerGravity(g.age, g.mass, g.drag, g.unit) * g.gravity);
        const Vector3f target = from + dir * (at - from).length();
        const std::optional<f32> amplitude =
            edit::SolveWaveCrest(g, pitchChannel, at, swingNormal, target - swingNormal * 50.0f, swingNormal);
        if (!amplitude)
            return Say(Verdict::Fail, "node %u: the crest's solve found nothing", effect);
        wem::Document crested = document;
        auto& c1 = std::get<wem::Sc2RibbonEmitterPayload>(crested.models[model].nodes.nodes[effect].payload);
        (pitchChannel ? c1.pitch : c1.yaw).amplitude.initValue = *amplitude;
        const HeldForecast afterCrest = ForecastHeld(c, effect, crested, false, run);
        edit::TrailWave w1 = w;
        w1.amplitude = *amplitude;
        const std::optional<CrestOn> crest1 = afterCrest.ok ? CrestOf(afterCrest, c1, w1) : std::nullopt;
        const f32 reads = crest1 ? CrestReads(afterCrest, *crest1, pitchChannel) : 1e9f;
        const bool crestOk = std::abs(reads - kAimDeg) <= 0.5f;

        // Period: the ruler's end on the strip's point 0.8 s before the crest
        // (0.4 s on a ruler to the trough), or as far as the strip reaches.
        const std::optional<edit::WaveRuler> ruler = edit::WaveRulerFrom(f, w, std::vector<usize>{crest->node});
        const bool half = !ruler || ruler->half || edit::WaveCrests(f, w).size() < 2;
        f32 aimPeriod = 0.8f;
        const f32 reach = f.nodes[crest->node].birthU - f.nodes.front().birthU;
        if ((half ? 0.5f : 1.0f) * aimPeriod > 0.9f * reach)
            aimPeriod = 0.9f * reach / (half ? 0.5f : 1.0f);
        bool periodOk = false;
        f32 readPeriod = 0.0f;
        if (const auto p = PointBorn(f, f.nodes[crest->node].birthU - (half ? 0.5f : 1.0f) * aimPeriod)) {
            const auto [o, d] = RayOnto(p->first, p->second);
            if (const std::optional<f32> frequency =
                    edit::SolveWavePeriod(f, f.nodes[crest->node].birthU, half, w.type, w.frequency, o, d)) {
                readPeriod = edit::Sc2WavePeriod(w.type, *frequency);
                periodOk = std::abs(readPeriod - aimPeriod) <= 0.02f * aimPeriod;
            }
        }

        // Phase: the crest dragged with Alt half a period older, to a trough,
        // or as far as the strip holds a crest.
        bool phaseOk = false;
        f32 phaseOff = 1e9f, segmentGap = 0.0f;
        const f32 period = edit::Sc2WavePeriod(w.type, w.frequency);
        const f32 pointerBirth = f.nodes[crest->node].birthU - std::min(0.5f * period, 0.7f * reach);
        if (const auto p = PointBorn(f, pointerBirth)) {
            const auto [o, d] = RayOnto(p->first, p->second);
            if (const std::optional<f32> phase =
                    edit::SolveWavePhase(f, f.nodes[crest->node].birthU, w.phase, w.frequency, o, d)) {
                wem::Document phased = document;
                auto& c2 = std::get<wem::Sc2RibbonEmitterPayload>(phased.models[model].nodes.nodes[effect].payload);
                c2.overlay.initValue = *phase;
                const HeldForecast afterPhase = ForecastHeld(c, effect, phased, false, run);
                edit::TrailWave w2 = w;
                w2.phase = *phase;
                if (afterPhase.ok)
                    for (const usize k : edit::WaveCrests(afterPhase.forecast, w2)) {
                        const auto& nodes = afterPhase.forecast.nodes;
                        phaseOff = std::min(phaseOff, std::abs(nodes[k].birthU - pointerBirth));
                        if (k > 0)
                            segmentGap = std::max(segmentGap, nodes[k].birthU - nodes[k - 1].birthU);
                    }
                phaseOk = phaseOff <= segmentGap * 1.0001f + 1e-5f;
            }
        }
        const bool ok = crestOk && periodOk && phaseOk;
        failed = failed || !ok;
        std::snprintf(line, sizeof line,
                      "%snode %u %s (technique %d%s): crest %.2f\xC2\xB0, period %.3f of %.3f s%s, phase %.3f of %.3f s; ",
                      ok ? "" : "FAILS ", effect, pitchChannel ? "pitch" : "yaw", static_cast<int>(f.technique),
                      (ribbon->flags & 0x10u) != 0 ? ", inherits" : "", static_cast<double>(reads),
                      static_cast<double>(readPeriod), static_cast<double>(aimPeriod), half ? " (half)" : "",
                      static_cast<double>(phaseOff), static_cast<double>(segmentGap));
        detail = ok ? detail + line : line + detail;
    }
    if (tried == 0)
        return Say(Verdict::Skip, "no StarCraft II trail with an unkeyed periodic yaw or pitch wave; %s", skipped.c_str());
    return Say(failed ? Verdict::Fail : Verdict::Pass, "%s%s", detail.c_str(), skipped.c_str());
}

/// G-X14's edge-on arm (X8b): the forecast finds a strip edge-on where E-S1's
/// live quads stand under half their drawn width across the strip, over a
/// quarter of its length or more, and Accurate GPU Tangents clears it. Half is
/// the width a segment flying 60° off the strip leaves, the finding's own
/// test; a fifth (the plan's word) is 78°, a stricter strip than it names.
Outcome EdgeOnIsLive(Ctx& c) {
    const wem::Document& document = c.session->Document();
    const u32 model = c.session->ModelIndex();
    std::string detail;
    bool failed = false;
    u32 found = 0;
    for (const u32 effect : edit::EffectNodes(document, model, c.session->DrawnProfile())) {
        const auto* ribbon =
            std::get_if<wem::Sc2RibbonEmitterPayload>(&document.models[model].nodes.nodes[effect].payload);
        if (!ribbon || !ribbon->splinePoints.empty())
            continue;
        StageScene s(c);
        if (!s.Build(effect, Always()) || !s.Spawn())
            return Say(Verdict::Fail, "the stage did not spawn node %u", effect);
        s.Settle();
        const bool lengthEnded = ribbon->cullMethod == wem::Sc2RibbonCull::Length;
        const f32 window = edit::ForecastWindowSeconds(lengthEnded, ribbon->lifetime.initValue,
                                                       ribbon->maxLength.initValue, ribbon->initialSpeed.initValue, 0.0f);
        const i64 ranMs = static_cast<i64>(2.0f * window * 1000.0f);
        s.Advance(2.0f * window);
        const i32 id = M3Id(s, StageNodeOf(s, effect));
        renderer::ribbon::ForecastRequest request;
        request.steps = edit::ForecastSteps(60, edit::EffectStepsTo(60, ranMs), window, false);
        renderer::ribbon::RibbonForecast forecast;
        if (!c.service.ForecastRibbon(s.id, s.actor, id, request, forecast))
            return Say(Verdict::Fail, "node %u: no forecast of ribbon %d", effect, id);
        // Seen from the stage's camera, as the workspace finds it.
        const Vector3f axis = CameraAxis(c, s.id);
        edit::TrailFacts facts;
        facts.view = axis;
        const std::vector<edit::TrailFinding> findings = edit::FindTrail(forecast, facts);
        const auto edgeOn = std::find_if(findings.begin(), findings.end(), [](const edit::TrailFinding& x) {
            return x.kind == edit::TrailFindingKind::EdgeOn;
        });
        if (edgeOn == findings.end())
            continue;
        ++found;
        // The live quads, for the stage's camera, seen in its view plane: how
        // wide each stands across the strip's run, against how wide it is drawn.
        EffectInspect inspect;
        if (!s.Inspect(EffectKind::Ribbon, id, inspect, renderer::kInspectEdges) ||
            inspect.edges.size() != inspect.ribbonNodes.size())
            return Say(Verdict::Fail, "node %u: no live quads", effect);
        const auto flat = [&](const Vector3f& v) { return v - axis * v.dot(axis); };
        f32 total = 0.0f, thin = 0.0f, halved = 0.0f;
        for (usize i = 0; i + 1 < inspect.ribbonNodes.size(); ++i) {
            const Vector3f run = flat(inspect.ribbonNodes[i + 1].position - inspect.ribbonNodes[i].position);
            const f32 length = run.length();
            const Vector3f wide = flat(inspect.edges[i].top - inspect.edges[i].bottom);
            const f32 drawn = (inspect.edges[i].top - inspect.edges[i].bottom).length();
            if (length <= 1e-6f || drawn <= 1e-6f)
                continue;
            const Vector3f along = run * (1.0f / length);
            const f32 across = (wide - along * wide.dot(along)).length();
            total += length;
            if (across < 0.2f * drawn)
                thin += length;
            if (across < 0.5f * drawn)
                halved += length;
        }
        const f32 share = total > 0.0f ? halved / total : 0.0f;
        // Accurate GPU Tangents: the width follows the strip, and it is found no more.
        wem::Document fixed = document;
        std::get<wem::Sc2RibbonEmitterPayload>(fixed.models[model].nodes.nodes[effect].payload).flags |=
            edit::kAccurateTangents;
        const HeldForecast after = ForecastHeld(c, effect, fixed);
        bool cleared = after.ok;
        for (const edit::TrailFinding& x : after.ok ? edit::FindTrail(after.forecast, facts) : findings)
            cleared = cleared && x.kind != edit::TrailFindingKind::EdgeOn;
        const bool ok = share >= 0.25f && cleared;
        failed = failed || !ok;
        char line[256];
        std::snprintf(line, sizeof line,
                      "node %u: found edge-on over %.0f %%, the live quads under half their width over %.0f %% (a "
                      "fifth over %.0f %%), %s with 0x2000; ",
                      effect, static_cast<double>(100.0f * edgeOn->measure), static_cast<double>(100.0f * share),
                      static_cast<double>(total > 0.0f ? 100.0f * thin / total : 0.0f),
                      cleared ? "cleared" : "NOT cleared");
        detail += line;
    }
    if (found == 0)
        return Say(Verdict::Skip, "no StarCraft II trail the forecast finds edge-on");
    return Say(failed ? Verdict::Fail : Verdict::Pass, "%s", detail.c_str());
}

/// G-X12's cone part (X8c): over two seconds of the stage, every live control
/// point a wave turns lies inside the cone the forecast draws for it, within
/// the cone grid's spacing there.
Outcome ConesBoundTheCurve(Ctx& c) {
    const wem::Document& document = c.session->Document();
    const u32 model = c.session->ModelIndex();
    std::string detail;
    bool failed = false;
    u32 bounded = 0;
    for (const u32 effect : edit::EffectNodes(document, model, c.session->DrawnProfile())) {
        const auto* ribbon =
            std::get_if<wem::Sc2RibbonEmitterPayload>(&document.models[model].nodes.nodes[effect].payload);
        if (!ribbon || ribbon->splinePoints.empty())
            continue;
        StageScene s(c);
        if (!s.Build(effect, Always()) || !s.Spawn())
            return Say(Verdict::Fail, "the stage did not spawn node %u", effect);
        s.Settle();
        const i32 id = M3Id(s, StageNodeOf(s, effect));
        constexpr int kMoments = 40;
        f32 worst[3] = {0.0f, 0.0f, 0.0f};
        u32 seen[3] = {0, 0, 0};
        for (int moment = 0; moment < kMoments; ++moment) {
            s.Advance(2.0f / kMoments);
            EffectInspect inspect;
            if (!s.Inspect(EffectKind::Ribbon, id, inspect, 0) || !inspect.hasSplineControl)
                return Say(Verdict::Fail, "node %u: no live curve", effect);
            renderer::ribbon::ForecastRequest request;
            request.cones = true;
            request.coneGrid = true;
            renderer::ribbon::RibbonForecast forecast;
            if (!c.service.ForecastRibbon(s.id, s.actor, id, request, forecast))
                return Say(Verdict::Fail, "node %u: no forecast", effect);
            for (int k = 0; k < 3; ++k) {
                const std::vector<Vector3f>& grid = forecast.cones[k].grid;
                constexpr int kGrid = 21;
                if (grid.size() != kGrid * kGrid)
                    continue;
                const Vector3f live = inspect.splineControl[k + 1];
                usize nearest = 0;
                for (usize g = 1; g < grid.size(); ++g)
                    if ((grid[g] - live).length() < (grid[nearest] - live).length())
                        nearest = g;
                // The spacing there: the farthest of the nearest point's neighbours.
                const int i = static_cast<int>(nearest) / kGrid, j = static_cast<int>(nearest) % kGrid;
                f32 spacing = 1e-4f;
                for (const auto [di, dj] : {std::pair{-1, 0}, std::pair{1, 0}, std::pair{0, -1}, std::pair{0, 1}}) {
                    const int ni = i + di, nj = j + dj;
                    if (ni >= 0 && ni < kGrid && nj >= 0 && nj < kGrid)
                        spacing = std::max(spacing, (grid[static_cast<usize>(ni * kGrid + nj)] - grid[nearest]).length());
                }
                worst[k] = std::max(worst[k], (grid[nearest] - live).length() / spacing);
                ++seen[k];
            }
        }
        if (seen[0] + seen[1] + seen[2] == 0)
            continue;
        ++bounded;
        char line[192];
        std::snprintf(line, sizeof line, "node %u: off its cone by %.2f / %.2f / %.2f of the grid's spacing (C1 / C2 / C3); ",
                      effect, static_cast<double>(worst[0]), static_cast<double>(worst[1]),
                      static_cast<double>(worst[2]));
        detail += line;
        for (const f32 w : worst)
            failed = failed || w > 1.0f;
    }
    if (bounded == 0)
        return Say(Verdict::Skip, "no StarCraft II spline ribbon a wave turns");
    return Say(failed ? Verdict::Fail : Verdict::Pass, "%s", detail.c_str());
}

// ---- X4: Flight's band and Field's kill sphere (EDIT_MODE_SC2_EFFECTS_PLAN.md X4) ----

/// A particle as itself across reads: a kill swap-removes, so its store slot
/// (the key's high word) moves; its birth and where it was born do not.
u64 Itself(const EffectInspect::Particle& q) {
    const u64 place = (static_cast<u64>(std::bit_cast<u32>(q.spawnOrigin.x)) << 32) ^
                      (static_cast<u64>(std::bit_cast<u32>(q.spawnOrigin.y)) << 16) ^ std::bit_cast<u32>(q.spawnOrigin.z);
    return place ^ ((q.key & 0xFFFFFFFFull) * 0x9E3779B97F4A7C15ull);
}

/// Render units per the record's on @p s's stage, as the overlay takes them.
f32 StageUnit(StageScene& s) {
    renderer::model::Actor* actor = s.Actor();
    if (!actor)
        return 1.0f;
    const Matrix44f toRender = edit::DocumentToRender(actor->worldTransform, actor->worldScale, s.stage.document.space);
    return Vector3f{toRender.data[0][0], toRender.data[0][1], toRender.data[0][2]}.length();
}

/// A particle's launch in render space: its stored velocity, which a
/// local system keeps in the emitter's frame.
Vector3f LaunchOf(const EffectInspect::Particle& q, const EffectInspect& in, bool worldSpace) {
    const Vector3f& v = q.velocity;
    if (worldSpace)
        return v;
    const Matrix44f& m = in.emitterWorld;
    return Vector3f{m.data[0][0], m.data[0][1], m.data[0][2]} * v.x + Vector3f{m.data[1][0], m.data[1][1], m.data[1][2]} * v.y +
           Vector3f{m.data[2][0], m.data[2][1], m.data[2][2]} * v.z;
}

/// G-X3: over 5 s of each system on the closed form, every live particle lies
/// in Flight's band at its age, turned to its own launch, and the two end dots
/// bracket every life.
Outcome BandHolds(Ctx& c) {
    using SP = wem::Sc2ParticleProperty;
    const wem::Document& document = c.session->Document();
    const u32 model = c.session->ModelIndex();
    std::string detail;
    bool failed = false;
    u32 held = 0;
    for (const u32 effect : edit::EffectNodes(document, model, c.session->DrawnProfile())) {
        const auto* p = std::get_if<wem::Sc2ParticleEmitterPayload>(&document.models[model].nodes.nodes[effect].payload);
        if (!p || p->isCopy())
            continue;
        // The band is drawn from the values that play: a launch keyed over the
        // clip gives each particle the value at its birth.
        bool keyed = false;
        for (const SP property : {SP::InitialSpeed, SP::InitialSpeedRandom, SP::Lifetime, SP::LifetimeRandom})
            keyed = keyed || edit::PropertyKeyed(document, model, effect, static_cast<u32>(property));
        if (keyed)
            continue;
        StageScene s(c);
        if (!s.Build(effect, Always()) || !s.Spawn())
            return Say(Verdict::Fail, "the stage did not spawn node %u", effect);
        s.Settle();
        const i32 id = M3Id(s, StageNodeOf(s, effect));
        const f32 u = StageUnit(s);
        const bool worldSpace = (p->additionalFlags & edit::kSc2WorldSpace) != 0;
        const auto rangesAt = [&](const edit::Sc2FlightUnits& units) {
            return edit::Sc2RangesOf(*p, p->initialSpeed.initValue, p->initialSpeedRandom.initValue,
                                     p->lifetime.initValue, p->lifetimeRandom.initValue, units.launch);
        };
        const edit::Sc2FlightRanges rest = rangesAt({});
        const f32 lo = std::min(rest.life[0], rest.life[1]), hi = std::max(rest.life[0], rest.life[1]);
        f32 worst = 0.0f, reach = 0.0f, lifeOff = 0.0f, frameScale = 0.0f, rowLo = 1e30f, rowHi = 0.0f;
        u32 seen = 0;
        bool closed = true;
        // The frame's scale after each step: a particle launched through the
        // emitter's matrix took the bone's scale at its birth.
        std::vector<std::pair<f32, f32>> scales;
        f32 now = 0.0f;
        const std::vector<i32> steps = StageScene::Steps(5.0f);
        for (usize k = 0; k < steps.size() && closed; ++k) {
            s.AdvanceSteps({steps[k]});
            now += static_cast<f32>(steps[k]) * 0.001f;
            EffectInspect placed;
            if (!s.Inspect(EffectKind::Particle, id, placed, 0)) {
                closed = false;
                break;
            }
            scales.push_back({now, edit::Sc2FrameScale(placed.emitterWorld)});
            if ((k + 1) % 15 != 0)
                continue;
            EffectInspect in;
            if (!s.Inspect(EffectKind::Particle, id, in, renderer::kInspectParticles | renderer::kInspectPaths)) {
                closed = false;
                break;
            }
            if (in.particles.empty())
                continue;
            if (in.pathSamples == 0) {
                closed = false;
                break;
            }
            const edit::Basis b = edit::BasisOf(in.emitterWorld);
            frameScale = edit::Sc2FrameScale(in.emitterWorld) / u;
            for (int r = 0; r < 3; ++r) {
                const f32 row = Vector3f{in.emitterWorld.data[r][0], in.emitterWorld.data[r][1], in.emitterWorld.data[r][2]}.length() / u;
                rowLo = std::min(rowLo, row);
                rowHi = std::max(rowHi, row);
            }
            for (usize i = 0; i < in.particles.size(); ++i) {
                const EffectInspect::Particle& q = in.particles[i];
                const Vector3f launch = LaunchOf(q, in, worldSpace);
                if (launch.length() < 1e-6f)
                    continue;
                // As the overlay draws it, with the frame's scale at the birth
                // where the runtime takes the emitter's matrix.
                f32 bornScale = scales.back().second;
                for (const auto& [at, scale] : scales)
                    if (at >= now - q.age - 1e-4f) {
                        bornScale = scale;
                        break;
                    }
                const edit::Sc2FlightUnits units = edit::Sc2FlightUnitsOf(*p, bornScale, u);
                const edit::Sc2FlightRanges ranges = rangesAt(units);
                edit::Sc2Flight flight;
                flight.zG = edit::GravityAxis(b, !worldSpace);
                flight.speed = ranges.speed[0];
                flight.gravity = p->gravity * units.gravity;
                flight.mass = p->mass;
                flight.drag = p->drag;
                flight.lifetime = ranges.life[0];
                const Vector3f birth = in.paths[i * in.pathSamples];
                const Vector3f offset = q.position - birth;
                // The closed form runs on past the life until the particle is
                // retired: its own clock, unclamped.
                const f32 t = std::max(q.age, 0.0f);
                worst = std::max(worst, edit::Sc2BandMiss(b, flight, ranges, launch * (1.0f / launch.length()), t, offset));
                reach = std::max(reach, offset.length());
                lifeOff = std::max({lifeOff, lo - q.lifetime, q.lifetime - hi});
                ++seen;
            }
        }
        if (!closed || seen == 0)
            continue;
        ++held;
        const bool off = worst > 2e-3f * std::max(reach, 1e-3f) || lifeOff > 1e-4f * std::max(hi, 1e-3f);
        failed = failed || off;
        char line[200];
        std::snprintf(line, sizeof line,
                      "node %u (%s, its frame %.3f of the unit, rows %.3f to %.3f): %u reads, %.2e outside the band "
                      "(flown %.3f), lives %.2e past the ends; ",
                      effect, worldSpace ? "world" : "local", static_cast<double>(frameScale), static_cast<double>(rowLo),
                      static_cast<double>(rowHi), seen,
                      static_cast<double>(worst), static_cast<double>(reach), static_cast<double>(std::max(lifeOff, 0.0f)));
        detail += line;
    }
    if (held == 0)
        return Say(Verdict::Skip, "no StarCraft II system on the closed form holds particles");
    return Say(failed ? Verdict::Fail : Verdict::Pass, "%s", detail.c_str());
}

/// G-X7: with a kill sphere halfway out, a particle that crosses the sphere
/// Field draws is gone within a step, one born past it lives a frame (the Art
/// Tools say so), and each killed before its life ends was within a step of it.
Outcome KillSphere(Ctx& c) {
    const wem::Document& document = c.session->Document();
    const u32 model = c.session->ModelIndex();
    for (const u32 effect : edit::EffectNodes(document, model, c.session->DrawnProfile())) {
        const auto* p = std::get_if<wem::Sc2ParticleEmitterPayload>(&document.models[model].nodes.nodes[effect].payload);
        // The kill test reads where a particle is, which the noise moves off
        // where it is drawn; a collision kills too.
        if (!p || p->isCopy() || p->noiseAmplitude > 0.0f || (p->flags & 0x6u) != 0)
            continue;
        // How far its particles fly, without a sphere, and the stage's unit.
        f32 farthest = 0.0f, flown = 0.0f, u = 1.0f, killUnit = 1.0f;
        {
            StageScene s(c);
            if (!s.Build(effect, Always()) || !s.Spawn())
                return Say(Verdict::Fail, "the stage did not spawn node %u", effect);
            s.Settle();
            u = StageUnit(s);
            const i32 id = M3Id(s, StageNodeOf(s, effect));
            EffectInspect placed;
            if (s.Inspect(EffectKind::Particle, id, placed, 0))
                killUnit = edit::Sc2FlightUnitsOf(*p, edit::Sc2FrameScale(placed.emitterWorld), u).kill;
            s.Advance(0.75f);
            EffectInspect before, in;
            s.Inspect(EffectKind::Particle, id, before, renderer::kInspectParticles);
            s.Advance(0.25f);
            if (!s.Inspect(EffectKind::Particle, id, in, renderer::kInspectParticles))
                continue;
            const Vector3f origin{in.emitterWorld.data[3][0], in.emitterWorld.data[3][1], in.emitterWorld.data[3][2]};
            for (const EffectInspect::Particle& q : in.particles) {
                farthest = std::max(farthest, (q.position - origin).length());
                for (const EffectInspect::Particle& b : before.particles)
                    if (b.key == q.key)
                        flown = std::max(flown, (q.position - b.position).length());
            }
        }
        // A system whose particles stand still crosses no sphere.
        if (farthest <= 1e-3f || flown <= 1e-3f * farthest)
            continue;
        // The sphere halfway out, as Field's handle writes it: the square of
        // the radius it draws, in the record's units.
        wem::Document copy = document;
        auto& par = std::get<wem::Sc2ParticleEmitterPayload>(copy.models[model].nodes.nodes[effect].payload);
        // The kill sphere's unit: the world's, or the frame's for a local system.
        const f32 record = 0.5f * farthest / killUnit;
        par.killRadius = record * record;
        StageScene s(c);
        if (!s.Build(effect, Always(), &copy) || !s.Spawn())
            return Say(Verdict::Fail, "the stage did not spawn node %u with a kill sphere", effect);
        s.Settle();
        const i32 id = M3Id(s, StageNodeOf(s, effect));
        const f32 drawn = edit::Sc2KillSphereRadius(par.killRadius) * killUnit;
        struct Seen {
            f32 distance = 0.0f;
            /// Its last two moves out: the runtime sub-steps, so a read in
            /// between finds it where it was.
            f32 travel = 0.0f;
            f32 travelBefore = 0.0f;
            f32 age = 0.0f;
            f32 lifetime = 0.0f;
            bool wasInside = false;
            u32 outsideReads = 0;
        };
        std::unordered_map<u64, Seen> last;
        f32 outside = 0.0f, early = 0.0f, frameScale = 0.0f;
        u32 killed = 0, reads = 0, bornOutside = 0;
        const std::vector<i32> steps = StageScene::Steps(2.0f);
        for (const i32 ms : steps) {
            s.AdvanceSteps({ms});
            EffectInspect in;
            if (!s.Inspect(EffectKind::Particle, id, in, renderer::kInspectParticles))
                return Say(Verdict::Fail, "node %u: no emitter %d", effect, id);
            const Vector3f origin{in.emitterWorld.data[3][0], in.emitterWorld.data[3][1], in.emitterWorld.data[3][2]};
            frameScale = Vector3f{in.emitterWorld.data[0][0], in.emitterWorld.data[0][1], in.emitterWorld.data[0][2]}.length() / u;
            std::unordered_map<u64, Seen> now;
            for (const EffectInspect::Particle& q : in.particles) {
                const f32 d = (q.position - origin).length();
                const auto before = last.find(Itself(q));
                Seen seen = before != last.end() ? before->second : Seen{};
                if (const f32 moved = before != last.end() ? std::abs(d - seen.distance) : 0.0f; moved > 1e-6f) {
                    seen.travelBefore = seen.travel;
                    seen.travel = moved;
                }
                seen.distance = d;
                seen.age = q.age;
                seen.lifetime = q.lifetime;
                if (d <= drawn * (1.0f + 1e-4f)) {
                    seen.wasInside = true;
                } else {
                    ++seen.outsideReads;
                    bornOutside += !seen.wasInside && seen.outsideReads == 1 ? 1u : 0u;
                    // Crossed and still alive, or past it longer than its frame.
                    if (seen.wasInside || seen.outsideReads > 2)
                        outside = std::max(outside, d - drawn);
                }
                now[Itself(q)] = seen;
                ++reads;
            }
            // Gone before its life's end: killed, so it stood within a step of it.
            for (const auto& [key, was] : last)
                if (!now.count(key) && was.age + 2.0f * static_cast<f32>(ms) * 0.001f < was.lifetime &&
                    was.outsideReads == 0) {
                    ++killed;
                    early = std::max(early, drawn - (was.distance + 1.25f * std::max(was.travel, was.travelBefore)));
                }
            last = std::move(now);
        }
        if (reads == 0)
            continue;
        const f32 tolerance = 1e-3f * drawn;
        return Say(outside > tolerance || early > tolerance ? Verdict::Fail : Verdict::Pass,
                   "node %u (%s, its frame %.3f of the unit): sphere %.4f drawn (stored %.5f); %u reads, %u born past "
                   "it; worst %.2e outside it alive past its frame, %u killed crossing, the farthest-in of them %.2e "
                   "short of it",
                   effect, (p->additionalFlags & edit::kSc2WorldSpace) ? "world" : "local",
                   static_cast<double>(frameScale), static_cast<double>(drawn), static_cast<double>(par.killRadius), reads,
                   bornOutside, static_cast<double>(std::max(outside, 0.0f)), killed,
                   static_cast<double>(std::max(early, 0.0f)));
    }
    return Say(Verdict::Skip, "no StarCraft II particle system flies");
}

// ---- X5: Look's model particles (EDIT_MODE_SC2_EFFECTS_PLAN.md X5) ----

/// G-X5 (`x5-model-pose`): each live model particle, placed by Look's own
/// `Sc2ModelPlacement` from the element E-S1 hands back, stands where E-S1 says
/// its child stands: the same axes, the same scale, the same place.
Outcome ModelPoseIsLook(Ctx& c) {
    using SP = wem::Sc2ParticleProperty;
    const wem::Document& document = c.session->Document();
    const u32 model = c.session->ModelIndex();
    std::string detail;
    bool failed = false;
    u32 posed = 0;
    for (const u32 effect : edit::EffectNodes(document, model, c.session->DrawnProfile())) {
        const auto* p = std::get_if<wem::Sc2ParticleEmitterPayload>(&document.models[model].nodes.nodes[effect].payload);
        if (!p || p->isCopy() || !(p->flags & edit::kSc2ModelParticles) || p->models.empty())
            continue;
        // Look draws the rest: a key over the clip poses each by its moment.
        bool keyed = false;
        for (const SP property : {SP::SizeAnimation, SP::RotationAnimation, SP::ColorStart, SP::ColorMid, SP::ColorEnd})
            keyed = keyed || edit::PropertyKeyed(document, model, effect, static_cast<u32>(property));
        if (keyed)
            continue;
        StageScene s(c);
        if (!s.Build(effect, Always()) || !s.Spawn())
            return Say(Verdict::Fail, "the stage did not spawn node %u", effect);
        s.Settle();
        s.Advance(1.0f);
        const u32 stageNode = StageNodeOf(s, effect);
        const i32 id = M3Id(s, stageNode);
        EffectInspect in;
        if (!s.Inspect(EffectKind::ModelParticle, id, in, renderer::kInspectParticles))
            return Say(Verdict::Fail, "node %u: no model emitter %d", effect, id);
        if (in.particles.empty())
            continue;
        const auto& staged = std::get<wem::Sc2ParticleEmitterPayload>(s.stage.document.models[0].nodes.nodes[stageNode].payload);
        const f32 u = StageUnit(s);
        f32 worstAxis = 0.0f, worstPlace = 0.0f;
        for (const EffectInspect::Particle& q : in.particles) {
            edit::Sc2ModelState state;
            state.position = q.element;
            state.velocity = q.velocity;
            state.orientVec = q.orientVec;
            state.spawnOrigin = q.spawnOrigin;
            state.spinAxis = q.spinAxis;
            state.birthTime = std::bit_cast<f32>(static_cast<u32>(q.key & 0xFFFFFFFFull));
            state.deathTime = state.birthTime + q.lifetime;
            state.emitterTime = state.birthTime + q.age;
            const Matrix44f look = edit::Sc2ModelPlacement(staged, in.emitterWorld, u, state);
            for (int r = 0; r < 3; ++r) {
                const Vector3f a{look.data[r][0], look.data[r][1], look.data[r][2]};
                const Vector3f b{q.instance.data[r][0], q.instance.data[r][1], q.instance.data[r][2]};
                worstAxis = std::max(worstAxis, (a - b).length() / std::max(b.length(), 1e-6f));
            }
            const Vector3f at{look.data[3][0], look.data[3][1], look.data[3][2]};
            const Vector3f was{q.instance.data[3][0], q.instance.data[3][1], q.instance.data[3][2]};
            worstPlace = std::max(worstPlace, (at - was).length() / std::max(u, 1e-6f));
        }
        ++posed;
        failed = failed || worstAxis > 1e-3f || worstPlace > 1e-3f;
        char line[200];
        std::snprintf(line, sizeof line, "node %u: %zu models, axes %.2e apart, places %.2e of a unit apart; ", effect,
                      in.particles.size(), static_cast<double>(worstAxis), static_cast<double>(worstPlace));
        detail += line;
    }
    if (posed == 0)
        return Say(Verdict::Skip, "no StarCraft II model particle flies");
    return Say(failed ? Verdict::Fail : Verdict::Pass, "%s", detail.c_str());
}

/// G-X6: the flipbook pane's status is whether E-S1's particles show a cell,
/// and its Start, Mid and End are the cells the runtime walks: birth to Mid at
/// the flipbook's mid time, then to End, each step rounded as the build rounds.
Outcome FlipbookStatusIsLive(Ctx& c) {
    const wem::Document& document = c.session->Document();
    const u32 model = c.session->ModelIndex();
    std::string detail;
    bool failed = false;
    u32 checked = 0, playing = 0;
    for (const u32 effect : edit::EffectNodes(document, model, c.session->DrawnProfile())) {
        const auto* p = std::get_if<wem::Sc2ParticleEmitterPayload>(&document.models[model].nodes.nodes[effect].payload);
        if (!p || p->isCopy() || (p->flags & edit::kSc2ModelParticles))
            continue;
        const edit::Sc2FlipbookStatus status = edit::Sc2FlipbookOf(document, model, c.session->Profile(), *p);
        if (!status.grid && !status.mapped)
            continue;
        StageScene s(c);
        if (!s.Build(effect, Always()) || !s.Spawn())
            return Say(Verdict::Fail, "the stage did not spawn node %u", effect);
        s.Settle();
        s.Advance(1.0f);
        const u32 stageNode = StageNodeOf(s, effect);
        const i32 id = M3Id(s, stageNode);
        EffectInspect in;
        if (!s.Inspect(EffectKind::Particle, id, in, renderer::kInspectParticles))
            return Say(Verdict::Fail, "node %u: no emitter %d", effect, id);
        if (in.particles.empty())
            continue;
        usize shown = 0;
        for (const EffectInspect::Particle& q : in.particles)
            shown += q.headCell >= 0 ? 1 : 0;
        char line[240];
        if ((shown > 0) != status.Plays() || (shown > 0 && shown != in.particles.size())) {
            failed = true;
            std::snprintf(line, sizeof line, "node %u: the pane says %s, %zu of %zu particles show a cell; ", effect,
                          status.Plays() ? "it plays" : "it does not play", shown, in.particles.size());
            detail += line;
            continue;
        }
        ++checked;
        if (shown == 0) {
            std::snprintf(line, sizeof line, "node %u: %s, no cell; ", effect, status.grid ? "unmapped" : "no grid");
            detail += line;
            continue;
        }
        ++playing;
        // The walk as authored; then, staged from a copy, three distinct cells
        // as the pane writes them, which shipped walks (Mid = End) never show.
        const auto offWalk = [&](const wem::Sc2ParticleEmitterPayload& staged, const edit::Sc2FlipbookWalk& walk,
                                 const EffectInspect& seen, usize& edges) {
            const f32 mid = std::min(staged.flipbookMidTime, renderer::sc2::kMidTimeCeil);
            const bool random = (staged.flags & 0x10000u) != 0;
            const i32 cells = static_cast<i32>(staged.flipbookColumns) * static_cast<i32>(staged.flipbookRows);
            usize wrong = 0;
            for (const EffectInspect::Particle& q : seen.particles) {
            const f32 a = std::clamp(q.age / q.lifetime, 0.0f, 1.0f);
            const bool first = a <= mid;
            const f32 from = static_cast<f32>(first ? walk.start : walk.mid);
            const f32 to = static_cast<f32>(first ? walk.mid : walk.end);
            const f32 x = (to - from) * (first ? a / mid : (a - mid) / (1.0f - mid)) + 0.5f;
            const i32 want = static_cast<i32>(from + std::floor(x));
            const i32 off = q.headCell - want;
            // A step's rounding edge, where the age's last bit decides.
            const f32 frac = x - std::floor(x);
            const bool edge = frac < 1e-3f || frac > 1.0f - 1e-3f;
            edges += edge ? 1 : 0;
            if (random ? (off < 0 || off > cells) : (off != 0 && !(edge && std::abs(off) <= 1)))
                ++wrong;
            }
            return wrong;
        };
        const auto& staged =
            std::get<wem::Sc2ParticleEmitterPayload>(s.stage.document.models[0].nodes.nodes[stageNode].payload);
        usize edges = 0;
        const edit::Sc2FlipbookWalk shipped = edit::Sc2WalkOf(staged);
        const usize wrong = offWalk(staged, shipped, in, edges);
        std::snprintf(line, sizeof line, "node %u: walks %u, %u, %u%s; %zu particles, %zu off the walk (%zu on an edge)",
                      effect, shipped.start + 1, shipped.mid + 1, shipped.end + 1,
                      (staged.flags & 0x10000u) ? " from a random start" : "", in.particles.size(), wrong, edges);
        detail += line;
        failed = failed || wrong > 0;
        const u32 cells = static_cast<u32>(staged.flipbookColumns) * staged.flipbookRows;
        if (playing == 1 && cells >= 3) {
            wem::Document written = document;
            auto& w = std::get<wem::Sc2ParticleEmitterPayload>(written.models[model].nodes.nodes[effect].payload);
            const edit::Sc2FlipbookWalk wrote{0, cells / 2, cells - 1};
            edit::SetSc2Walk(w, wrote);
            // Early, so a second in some particles walk each half.
            constexpr f32 kWrittenMid = 0.2f;
            w.flipbookMidTime = kWrittenMid;
            w.flags &= ~0x10000u;
            StageScene t(c);
            EffectInspect seen;
            if (!t.Build(effect, Always(), &written) || !t.Spawn())
                return Say(Verdict::Fail, "the stage did not spawn node %u's written walk", effect);
            t.Settle();
            t.Advance(1.0f);
            const u32 node = StageNodeOf(t, effect);
            t.Inspect(EffectKind::Particle, M3Id(t, node), seen, renderer::kInspectParticles);
            const auto& back =
                std::get<wem::Sc2ParticleEmitterPayload>(t.stage.document.models[0].nodes.nodes[node].payload);
            usize writtenEdges = 0;
            const usize writtenWrong = offWalk(back, wrote, seen, writtenEdges);
            usize late = 0;
            for (const EffectInspect::Particle& q : seen.particles)
                late += q.age > kWrittenMid * q.lifetime ? 1 : 0;
            // And the pane reads back the three it wrote.
            const edit::Sc2FlipbookWalk read = edit::Sc2WalkOf(back);
            const bool readBack = read.start == wrote.start && read.mid == wrote.mid && read.end == wrote.end;
            failed = failed || writtenWrong > 0 || late == 0 || late == seen.particles.size() || !readBack;
            std::snprintf(line, sizeof line, "; written 1, %u, %u: %zu particles (%zu past mid), %zu off, read %u, %u, %u",
                          cells / 2 + 1, cells, seen.particles.size(), late, writtenWrong, read.start + 1, read.mid + 1,
                          read.end + 1);
            detail += line;
        }
        detail += "; ";
    }
    if (checked == 0)
        return Say(Verdict::Skip, "no StarCraft II system with a flipbook grid or mapping flies");
    if (playing == 0 && !failed)
        detail += "(none plays) ";
    return Say(failed ? Verdict::Fail : Verdict::Pass, "%s", detail.c_str());
}

/// G-X7 (`x7-collisions-seen`): every child a collision spawned stands on a
/// contact its parent's ring holds, made within 1 ms of its birth. A child
/// born before the ring's oldest contact, or one its own rate may have made,
/// is not asked.
Outcome CollisionsSeen(Ctx& c) {
    const wem::Document& document = c.session->Document();
    const u32 model = c.session->ModelIndex();
    const wem::NodeTree& tree = document.models[model].nodes;
    std::string detail;
    bool failed = false;
    u32 checked = 0;
    for (const u32 effect : edit::EffectNodes(document, model, c.session->DrawnProfile())) {
        const auto* p = std::get_if<wem::Sc2ParticleEmitterPayload>(&tree.nodes[effect].payload);
        if (!p || p->isCopy() || p->collisionSpawn >= tree.size() || !(p->flags & edit::kSc2CollideTerrain))
            continue;
        const auto* child = std::get_if<wem::Sc2ParticleEmitterPayload>(&tree.nodes[p->collisionSpawn].payload);
        if (!child)
            continue;
        // As in the model: at its bone's height, where its launches reach the ground.
        edit::StageOptions options = Always();
        options.motion = edit::EffectMotion::Model;
        StageScene s(c);
        if (!s.Build(effect, options) || !s.Spawn())
            return Say(Verdict::Fail, "the stage did not spawn node %u", effect);
        s.Settle();
        s.Advance(2.0f);
        EffectInspect parent, born;
        const u32 stageParent = StageNodeOf(s, effect);
        // The child is copied as a node the parent names, under the stage's own index.
        const u32 stageChild =
            stageParent < s.stage.document.models[0].nodes.size()
                ? std::get<wem::Sc2ParticleEmitterPayload>(s.stage.document.models[0].nodes.nodes[stageParent].payload)
                      .collisionSpawn
                : wem::kInvalidNode;
        if (!s.Inspect(EffectKind::Particle, M3Id(s, stageParent), parent, renderer::kInspectImpacts) ||
            !s.Inspect(EffectKind::Particle, M3Id(s, stageChild), born, renderer::kInspectParticles))
            return Say(Verdict::Fail, "node %u: its stage emitters were not found", effect);
        // A child placed by its own shape stands that far off the contact.
        const f32 u = StageUnit(s);
        const f32 shape = std::max({child->outerRadius.initValue, child->shapeOuter.initValue.x,
                                    child->shapeOuter.initValue.y, child->shapeOuter.initValue.z, 0.0f});
        const f32 reach = (shape + 1e-3f) * u;
        const bool ownRate = child->emissionRate.initValue > 0.0f || child->squirtAmount.initValue > 0;
        const f32 oldest = parent.impacts.empty() ? 0.0f : parent.impacts.back().age;
        usize asked = 0, unmatched = 0, spawning = 0;
        f32 lo = 1e30f, hi = -1e30f;
        for (const EffectInspect::Impact& i : parent.impacts)
            spawning += i.spawned ? 1 : 0;
        for (const EffectInspect::Particle& q : born.particles) {
            if (q.age > oldest)
                continue;
            const Vector3f at = q.spawnOrigin * u;
            f32 best = 1e30f, gap = 0.0f;
            for (const EffectInspect::Impact& i : parent.impacts) {
                if (!i.spawned)
                    continue;
                const f32 d = (i.position - at).length();
                if (d <= reach && std::abs(i.age - q.age) < best) {
                    best = std::abs(i.age - q.age);
                    gap = i.age - q.age;
                }
            }
            ++asked;
            if (best > 1e29f) {
                unmatched += ownRate ? 0 : 1;
                continue;
            }
            lo = std::min(lo, gap);
            hi = std::max(hi, gap);
            if (std::abs(gap) > 1e-3f)
                ++unmatched;
        }
        ++checked;
        failed = failed || unmatched > 0 || (asked == 0 && spawning > 0);
        char line[260];
        std::snprintf(line, sizeof line,
                      "node %u -> %u: %zu contacts (%zu spawning), %zu children asked, %zu without their contact, "
                      "contact to birth %.4f..%.4f s%s; ",
                      effect, p->collisionSpawn, parent.impacts.size(), spawning, asked, unmatched,
                      static_cast<double>(lo <= hi ? lo : 0.0f), static_cast<double>(lo <= hi ? hi : 0.0f),
                      ownRate ? " (it emits too)" : "");
        detail += line;
    }
    if (checked == 0)
        return Say(Verdict::Skip, "no StarCraft II system spawns on a collision");
    return Say(failed ? Verdict::Fail : Verdict::Pass, "%s", detail.c_str());
}

// ---- X9: forces, the world (EDIT_MODE_SC2_EFFECTS_PLAN.md X9) ---------------------

/// @p node's `PAR_` as an export of @p document writes it: what the runtime of
/// the drawn file reads, the derived fallback pair included (L6).
std::optional<m3::ParticleEmitter> ExportedParticle(const wem::Document& document, u32 node, wem::ProfileId profile) {
    io::M3ExportOptions options;
    options.profile = profile;
    const io::M3ExportResult exported = io::ConvertWemToM3(document, options);
    if (!exported.ok() || node >= exported.map.nodeEmitter.size())
        return std::nullopt;
    const u32 record = exported.map.nodeEmitter[node];
    if (record >= exported.model->particleEmitters.size())
        return std::nullopt;
    return exported.model->particleEmitters[record];
}

/// Where each live particle of @p effect stands after @p seconds of a stage
/// built from @p source (the session's when null) with @p options, by its
/// birth: two stages of one effect draw the same particles, so the same keys.
std::map<u64, Vector3f> StagedPositions(Ctx& c, u32 effect, const edit::StageOptions& options, f32 seconds,
                                        const wem::Document* source = nullptr, f32 gravityScale = 1.0f,
                                        i32 quality = renderer::sc2::kViewerQuality, bool* closedForm = nullptr) {
    std::map<u64, Vector3f> out;
    StageScene s(c);
    if (!s.Build(effect, options, source))
        return out;
    // The scene's map gravity and quality, as the stage hands them (E-S2, E-S3).
    c.service.SetSceneWorldSc2(s.id, gravityScale, quality);
    if (!s.Spawn())
        return out;
    s.Settle();
    s.Advance(seconds);
    EffectInspect in;
    const u32 what = renderer::kInspectParticles | (closedForm ? renderer::kInspectPaths : 0u);
    if (!s.Inspect(EffectKind::Particle, M3Id(s, StageNodeOf(s, effect)), in, what))
        return out;
    if (closedForm)
        *closedForm = in.pathSamples > 1;
    for (const EffectInspect::Particle& q : in.particles)
        out[q.key] = q.position;
    return out;
}

/// How many particles two stagings share, and how many of those stand apart.
std::pair<usize, usize> Moved(const std::map<u64, Vector3f>& a, const std::map<u64, Vector3f>& b, f32 tolerance) {
    usize shared = 0, moved = 0;
    for (const auto& [key, at] : a)
        if (const auto other = b.find(key); other != b.end()) {
            ++shared;
            moved += (at - other->second).length() > tolerance ? 1 : 0;
        }
    return {shared, moved};
}

/// The first StarCraft II system that emits under Always (its largest rate),
/// not a copy.
u32 EmittingSc2System(const Ctx& c) {
    const wem::Document& document = c.session->Document();
    const u32 model = c.session->ModelIndex();
    for (const u32 n : edit::EffectNodes(document, model, c.session->DrawnProfile()))
        if (const auto* p = std::get_if<wem::Sc2ParticleEmitterPayload>(&document.models[model].nodes.nodes[n].payload);
            p && !p->isCopy() && edit::LargestRate(document, model, n) > 0.0f)
            return n;
    return wem::kInvalidNode;
}

/// G-X8 (a): With forces brings the model's fields, so the stage's export
/// derives each system's fallback pair as the whole document's does (what the
/// runtime collects with), and the fields push its particles.
Outcome FieldsAsInModel(Ctx& c) {
    const wem::Document& document = c.session->Document();
    const u32 model = c.session->ModelIndex();
    const wem::ProfileId profile = c.session->DrawnProfile();
    std::string detail;
    bool failed = false;
    u32 checked = 0, pushed = 0;
    for (const u32 effect : edit::EffectNodes(document, model, profile)) {
        const auto* p = std::get_if<wem::Sc2ParticleEmitterPayload>(&document.models[model].nodes.nodes[effect].payload);
        if (!p || p->isCopy())
            continue;
        const std::optional<m3::ParticleEmitter> whole = ExportedParticle(document, effect, profile);
        if (!whole || (whole->localForcesFallback == 0 && whole->worldForcesFallback == 0))
            continue;
        edit::StageOptions with = Always();
        with.motion = edit::EffectMotion::Model;
        std::optional<edit::StageDocument> stage =
            edit::BuildEffectStageDocument(document, model, profile, effect, with);
        if (!stage)
            return Say(Verdict::Fail, "node %u: no stage", effect);
        // A system only another model's fields reach (its World channels) has
        // none of its own to bring.
        if (stage->fields.empty())
            continue;
        u32 stageNode = wem::kInvalidNode;
        for (const edit::StageDocument::Emitter& e : stage->emitters)
            if (e.source == effect)
                stageNode = e.stage;
        const std::optional<m3::ParticleEmitter> staged = ExportedParticle(stage->document, stageNode, profile);
        const bool same = staged && staged->localForcesFallback == whole->localForcesFallback &&
                          staged->worldForcesFallback == whole->worldForcesFallback;
        // And the push itself: the same stage without its fields.
        edit::StageOptions without = with;
        without.withForces = false;
        const auto [shared, moved] =
            Moved(StagedPositions(c, effect, with, 2.0f), StagedPositions(c, effect, without, 2.0f),
                  1e-3f * edit::EditSize(document, 1.0f));
        ++checked;
        pushed += moved > 0 ? 1 : 0;
        failed = failed || !same;
        char line[260];
        std::snprintf(line, sizeof line,
                      "node %u: %zu fields brought, fallback %04X/%04X in the model and %04X/%04X on the stage, "
                      "%zu of %zu particles pushed at 2 s; ",
                      effect, stage->fields.size(), whole->localForcesFallback, whole->worldForcesFallback,
                      staged ? staged->localForcesFallback : 0u, staged ? staged->worldForcesFallback : 0u, moved,
                      shared);
        detail += line;
    }
    if (checked == 0)
        return Say(Verdict::Skip, "no StarCraft II system the model's own fields reach");
    failed = failed || pushed == 0;
    return Say(failed ? Verdict::Fail : Verdict::Pass, "%s", detail.c_str());
}

/// G-X8 (b): the stage's blast, on World Explosion, pushes a system that takes
/// that channel and not one that takes Local 1 alone.
Outcome BlastWorldOnly(Ctx& c) {
    const wem::Document& document = c.session->Document();
    const u32 model = c.session->ModelIndex();
    edit::StageOptions off = Always();
    off.withForces = false;
    edit::StageOptions on = off;
    on.blastStrength = 400.0f;
    // The first system with particles in the blast while it fires: the same
    // system taking World Explosion, then Local 1 alone.
    for (const u32 effect : edit::EffectNodes(document, model, c.session->DrawnProfile())) {
        const auto* found = std::get_if<wem::Sc2ParticleEmitterPayload>(&document.models[model].nodes.nodes[effect].payload);
        if (!found || found->isCopy() || edit::LargestRate(document, model, effect) <= 0.0f)
            continue;
        std::string detail;
        usize movedWorld = 0, movedLocal = 0;
        for (const bool world : {true, false}) {
            wem::Document copy = document;
            auto& p = std::get<wem::Sc2ParticleEmitterPayload>(copy.models[model].nodes.nodes[effect].payload);
            // World Explosion is the second World channel; Local 1 the first local.
            p.worldForces = world ? 0x2u : 0u;
            p.localForces = world ? 0u : 0x1u;
            const auto [shared, moved] = Moved(StagedPositions(c, effect, on, 1.0f, &copy),
                                               StagedPositions(c, effect, off, 1.0f, &copy),
                                               1e-3f * edit::EditSize(copy, 1.0f));
            (world ? movedWorld : movedLocal) = moved;
            char line[160];
            std::snprintf(line, sizeof line, "%s: %zu of %zu particles moved by the blast; ",
                          world ? "on World Explosion" : "on Local 1", moved, shared);
            detail += line;
        }
        if (movedWorld == 0 && movedLocal == 0)
            continue;
        return Say(movedWorld > 0 && movedLocal == 0 ? Verdict::Pass : Verdict::Fail, "node %u, %s", effect,
                   detail.c_str());
    }
    return Say(Verdict::Skip, "no StarCraft II system has particles in the blast while it fires");
}

/// G-X8 (c), L6: a field added on Local 1 (or, where the model's own fields
/// take it, the first local channel they leave free) under a system that takes
/// it is in its exported record's derived local pair, and pushes on the stage.
Outcome LocalFieldExported(Ctx& c) {
    const u32 effect = EmittingSc2System(c);
    if (effect == wem::kInvalidNode)
        return Say(Verdict::Skip, "no StarCraft II system that emits");
    const u32 model = c.session->ModelIndex();
    const wem::ProfileId profile = c.session->DrawnProfile();
    wem::Document bare = c.session->Document();
    u32 taken = 0;
    for (const wem::Node& n : bare.models[model].nodes.nodes)
        if (const auto* f = std::get_if<wem::ForceFieldPayload>(&n.payload); f && !n.removed)
            taken |= f->channels;
    u32 channel = 0;
    while (channel < 16 && (taken & (1u << channel)))
        ++channel;
    if (channel == 16)
        return Say(Verdict::Skip, "node %u: the model's fields take every local channel", effect);
    const u32 bit = 1u << channel;
    auto& p = std::get<wem::Sc2ParticleEmitterPayload>(bare.models[model].nodes.nodes[effect].payload);
    p.localForces = static_cast<u16>(p.localForces | bit);
    wem::Document fielded = bare;
    wem::NodeTree& tree = fielded.models[model].nodes;
    wem::Node node;
    node.name = "x9 local field";
    node.kind = wem::NodeKind::ForceField;
    node.parent = tree.nodes[effect].parent;
    wem::ForceFieldPayload field;
    field.kind = wem::ForceKind::Directional;
    field.volume = wem::ForceVolume::Sphere;
    field.unbounded = true;
    field.affectsBodies = false;
    field.channels = bit;
    field.strength = 50.0f;
    field.width = 1000.0f * edit::EditSize(fielded, 1.0f);
    node.payload = field;
    tree.add(std::move(node));
    const std::optional<m3::ParticleEmitter> without = ExportedParticle(bare, effect, profile);
    const std::optional<m3::ParticleEmitter> with = ExportedParticle(fielded, effect, profile);
    if (!without || !with)
        return Say(Verdict::Fail, "node %u: no record exported", effect);
    edit::StageOptions options = Always();
    const auto [shared, moved] = Moved(StagedPositions(c, effect, options, 1.0f, &fielded),
                                       StagedPositions(c, effect, options, 1.0f, &bare),
                                       1e-3f * edit::EditSize(bare, 1.0f));
    const bool derived = (with->localForcesFallback & bit) != 0 && (without->localForcesFallback & bit) == 0;
    return Say(derived && moved > 0 ? Verdict::Pass : Verdict::Fail,
               "node %u, Local %u: local fallback %04X without the field, %04X with it; %zu of %zu particles pushed",
               effect, channel + 1, without->localForcesFallback, with->localForcesFallback, moved, shared);
}

/// E-S2: the scene's map gravity scales a falling system's gravity on the
/// closed form whatever its flags, and on Euler steps only under 0x20000, as
/// the game's two paths do (SC2_PARTICLE_RE.md §15.6, OP11b; OP9).
Outcome GravityScale(Ctx& c) {
    const wem::Document& document = c.session->Document();
    const u32 model = c.session->ModelIndex();
    std::string detail;
    bool failed = false;
    u32 checked = 0;
    for (const u32 effect : edit::EffectNodes(document, model, c.session->DrawnProfile())) {
        const auto* p = std::get_if<wem::Sc2ParticleEmitterPayload>(&document.models[model].nodes.nodes[effect].payload);
        if (!p || p->isCopy() || p->gravity == 0.0f || edit::LargestRate(document, model, effect) <= 0.0f)
            continue;
        edit::StageOptions options = Always();
        options.withForces = false;
        bool closed = false;
        const std::map<u64, Vector3f> one = StagedPositions(c, effect, options, 1.0f, nullptr, 1.0f,
                                                            renderer::sc2::kViewerQuality, &closed);
        const std::map<u64, Vector3f> quarter = StagedPositions(c, effect, options, 1.0f, nullptr, 0.25f);
        const auto [shared, moved] = Moved(one, quarter, 1e-3f * edit::EditSize(document, 1.0f));
        if (shared == 0)
            continue;
        const bool flagged = (p->flags & 0x20000u) != 0;
        const bool expected = closed || flagged;
        ++checked;
        failed = failed || (moved > 0) != expected;
        char line[200];
        std::snprintf(line, sizeof line, "node %u (%s%s): %zu of %zu particles moved at a quarter's gravity; ", effect,
                      closed ? "closed form" : "Euler", flagged ? ", 0x20000" : "", moved, shared);
        detail += line;
    }
    if (checked == 0)
        return Say(Verdict::Skip, "no StarCraft II system with gravity emits");
    return Say(failed ? Verdict::Fail : Verdict::Pass, "%s", detail.c_str());
}

/// E-S3: at the lowest quality a system with an LOD row emits less, or
/// nothing where its cut row cuts it; at the viewer's it emits as it did.
Outcome QualityCuts(Ctx& c) {
    const wem::Document& document = c.session->Document();
    const u32 model = c.session->ModelIndex();
    std::string detail;
    bool failed = false;
    u32 checked = 0;
    for (const u32 effect : edit::EffectNodes(document, model, c.session->DrawnProfile())) {
        const auto* p = std::get_if<wem::Sc2ParticleEmitterPayload>(&document.models[model].nodes.nodes[effect].payload);
        if (!p || p->isCopy() || (p->lodCut == 0 && p->lodReduce == 0) || edit::LargestRate(document, model, effect) <= 0.0f)
            continue;
        edit::StageOptions options = Always();
        options.withForces = false;
        const usize ultra = StagedPositions(c, effect, options, 1.0f).size();
        const usize low = StagedPositions(c, effect, options, 1.0f, nullptr, 1.0f, 0).size();
        if (ultra == 0)
            continue;
        ++checked;
        const bool cut = p->lodCut != 0;
        failed = failed || (cut ? low != 0 : low >= ultra);
        char line[160];
        std::snprintf(line, sizeof line, "node %u (cut row %u, reduce row %u): %zu at the viewer's, %zu at the lowest; ",
                      effect, p->lodCut, p->lodReduce, ultra, low);
        detail += line;
    }
    if (checked == 0)
        return Say(Verdict::Skip, "no StarCraft II system with an LOD row emits");
    return Say(failed ? Verdict::Fail : Verdict::Pass, "%s", detail.c_str());
}

struct Case {
    const char* name;
    Outcome (*run)(Ctx&);
};

constexpr Case kCases[] = {
    {"e0-replaceables-per-scene", ReplaceablesPerScene},
    {"e4-corn-pending-dt", CornPendingDt},
    {"e4-corn-paused-survives", CornPausedSurvives},
    {"e2-advance-equals-frames", AdvanceEqualsFrames},
    {"e2-advance-restores-scene", AdvanceRestoresScene},
    {"e2-advance-runs-corn", AdvanceRunsCorn},
    {"e1-respawn-keeps-particles", RespawnKeepsParticles},
    {"e1-respawn-keeps-edges", RespawnKeepsEdges},
    {"e1-respawn-keeps-corn", RespawnKeepsCorn},
    {"e1-respawn-leaks-nothing", RespawnLeaksNothing},
    {"e3-inspect-unknown-scene", InspectUnknownScene},
    {"e3-inspect-quads-are-built", InspectQuadsAreBuilt},
    {"e3-inspect-ribbon-ticks", InspectCounts},
    {"e5-corn-seed-replays", CornSeedReplays},
    {"p1-main-view-untouched", MainViewUntouched},
    {"p2-respawn-ids-stable", RespawnIdsStable},
    {"p2-restarts-replay", RestartsReplay},
    {"p2-paused-edit-replays", PausedEditReplays},
    {"p5-ribbon-as-in-model", RibbonAsInModel},
    {"p5-ribbon-held-replays", RibbonHeldReplays},
    {"p5-hand-replays", HandReplays},
    {"p5-ribbon-tools-match", RibbonToolsMatch},
    {"p6-corn-as-in-model", CornAsInModel},
    {"p6-corn-reads", CornReads},
    {"p7-particles-as-in-model", ParticlesAsInModel},
    {"g4-budget", Budget},
    {"s1-respawn-keeps-particles-m3", RespawnKeepsParticlesM3},
    {"s2-parc-is-a-slot", ParcIsASlot},
    {"s3-ribbon-as-in-model-m3", RibbonAsInModelM3},
    {"s4-created-emitter-plays", CreatedEmitterPlays},
    {"x0-frame-is-runtime", FrameIsRuntime},
    {"x0-inspect-sc2-positions", InspectSc2Positions},
    {"x0-inspect-sc2-quads", InspectSc2Quads},
    {"x0-inspect-sc2-nodes", InspectSc2Nodes},
    {"x1-paths-match-live", PathsMatchLive},
    {"x8-forecast-is-live", ForecastIsLive},
    {"x8-ribbon-handles-land", RibbonHandlesLand},
    {"x8-forecast-budget", ForecastBudget},
    {"x8b-ribbon-handles-land", WaveHandlesLand},
    {"x8b-edge-on-is-live", EdgeOnIsLive},
    {"x8c-cones-bound-the-curve", ConesBoundTheCurve},
    {"x4-band-holds", BandHolds},
    {"x4-kill-sphere", KillSphere},
    {"x5-model-pose", ModelPoseIsLook},
    {"x6-flipbook-status", FlipbookStatusIsLive},
    {"x7-collisions-seen", CollisionsSeen},
    {"x9-fields-as-in-model", FieldsAsInModel},
    {"x9-blast-world-only", BlastWorldOnly},
    {"x9-local-field-exported", LocalFieldExported},
    {"x9-gravity-scale", GravityScale},
    {"x9-quality", QualityCuts},
};

} // namespace

i32 RunEffectStageCheck(ViewerApp& app, const std::string& only) {
    const Document* doc = app.Documents().Active();
    if (!doc) {
        std::fprintf(stderr, "[effcheck] no document\n");
        return 2;
    }
    Ctx c{app, app.Service(), *doc, PathToUtf8(doc->state.modelPath)};
    // The E0 case runs on the model as loaded; the rest on its edit session.
    i32 ran = 0;
    i32 failed = 0;
    for (const Case& test : kCases) {
        if (!only.empty() && std::string(test.name).find(only) == std::string::npos)
            continue;
        if (test.run != ReplaceablesPerScene && !c.session) {
            if (!app.Edit().Enter()) {
                std::fprintf(stderr, "[effcheck] the model cannot enter Edit Mode\n");
                return 2;
            }
            c.session = app.Edit().Session();
        }
        const Outcome outcome = test.run(c);
        c.service.SetActiveScene(doc->scene);
        static constexpr const char* kWords[] = {"PASS", "FAIL", "SKIP"};
        std::printf("[effcheck] %s: %s  %s\n", test.name, kWords[static_cast<u8>(outcome.verdict)],
                    outcome.detail.c_str());
        std::fflush(stdout);
        ran += outcome.verdict != Verdict::Skip ? 1 : 0;
        failed += outcome.verdict == Verdict::Fail ? 1 : 0;
    }
    if (ran == 0)
        return 2;
    return failed == 0 ? 0 : 1;
}

} // namespace whiteout::flakes
