#include "harness/effect_stage_check.h"

#include "app/viewer_app.h"
#include "documents/document_manager.h"
#include "documents/playback_controller.h"
#include "edit/create_commit.h"
#include "edit/drawn_file.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/effect_clock.h"
#include "edit/effect_edits.h"
#include "edit/effect_stage_doc.h"
#include "edit/effect_view.h"
#include "edit/viewport_profile.h"
#include "io/m3/m3_model_adapter.h"
#include "io/wem/wem_export.h"
#include "io/wem/wem_import.h"
#include "renderer/assets/replaceable_texture_manager.h"
#include "renderer/frame_ticker.h"
#include "renderer/model/model_instance.h"
#include "renderer/model/model_loader.h"
#include "renderer/particle/base/particle2_emitter.h"
#include "renderer/particle/output/particle_draw.h"
#include "renderer/particle/output/particle_geometry.h"
#include "renderer/particle/particle_service.h"
#include "renderer/render_pipeline.h"
#include "renderer/render_service.h"
#include "renderer/render_settings.h"
#include "renderer/camera.h"
#include "ui/effect_stage.h"
#include "ui/viewer_ui.h"
#include "renderer/scene_manager.h"
#include "whiteout/flakes/util/path_utf8.h"

#include "gfx/gfx.h"

#include <whiteout/models/m3/parser.h>
#include <whiteout/models/m3/writer.h>
#include <whiteout/models/wem/converters.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <optional>
#include <string>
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
    char text[512];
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
            return edit::RuntimeFrame(s.stage.document.models[0].nodes, node,
                                      edit::PoseNodes(s.stage.document, 0, when, {}, false).frame[node]);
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
