#include "ui/workspaces/effects/effect_stage.h"

#include "app/viewer_app.h"
#include "documents/document_manager.h"
#include "documents/playback_controller.h"
#include "edit/edit_document.h"
#include "edit/drawn_file.h"
#include "edit/edit_session.h"
#include "edit/edit_space.h"
#include "edit/edit_units.h"
#include "edit/effect_view.h"
#include "edit/ribbon_forecast_view.h"
#include "edit/work_time.h"
#include "io/m3/m3_model_adapter.h"
#include "io/wem/wem_import.h"
#include "renderer/camera.h"
#include "renderer/model/model_instance.h"
#include "renderer/model/model_loader.h"
#include "renderer/render_pipeline.h"
#include "renderer/render_service.h"
#include "renderer/render_settings.h"
#include "renderer/scene_manager.h"
#include "ui/ui_layout.h"

#include "gfx/gfx.h"

#include <imgui.h>

#include <whiteout/models/wem/native/mdx_native.h>

#include <algorithm>
#include <chrono>
#include <cmath>

namespace whiteout::flakes {

namespace {

namespace wem = ::whiteout::models::wem;
namespace native = ::whiteout::models::wem::native;

/// §3.11: past this, a catching-up rebuild follows edits on release only.
constexpr f32 kBudgetMs = 8.0f;
/// A warm start's longest look ahead (§3.9).
constexpr f32 kWarmCap = 5.0f;
/// Frames the stage's assets must stay quiet before its warm start: a
/// PopcornFX effect binds its samplers when its `.pkb` arrives (PLAN §1.1 12).
constexpr i32 kQuietFrames = 4;
/// The fixed seed every PopcornFX emitter of a stage spawns with, so Restart
/// shows the same film twice (E5).
constexpr u32 kCornSeed = 0x5EED5u;

f32 Lifespan(const wem::Node& node) {
    return edit::EffectLifespan(node, kWarmCap);
}

/// Warcraft III's floors in the document's units.
f32 Reach(const wem::Document& document, const wem::Node& node) {
    return edit::EffectReach(node, edit::EditSize(document, 1.0f));
}

/// Where @p node stands at rest: its pivot on a pivot rig, its bind frame on
/// an explicit one, whose pivots are zero.
Vector3f RestPoint(const wem::NodeTree& tree, u32 node) {
    return tree.rig == wem::RigConvention::PivotRelative ? tree.nodes[node].pivot : tree.worldBind(node).translation;
}

/// What a StarCraft material's blend does to the pixels under it.
edit::EffectBackdrop M3Backdrop(const wem::Document& document, u32 model, wem::ProfileId profile, u32 slot) {
    const wem::Material* material =
        slot != wem::kInvalidIndex ? wem::Resolve(document.models[model], slot, profile) : nullptr;
    const auto* block = material ? std::get_if<native::M3Material>(&material->Native()) : nullptr;
    const auto* standard = block ? std::get_if<native::M3Standard>(&block->body) : nullptr;
    if (!standard)
        return edit::EffectBackdrop::Dark;
    switch (standard->blendMode) {
    case native::M3BlendMode::Opaque:
    case native::M3BlendMode::AlphaBlend:
        return edit::EffectBackdrop::Checker;
    case native::M3BlendMode::Mod:
    case native::M3BlendMode::Mod2x:
        return edit::EffectBackdrop::Grey;
    default:
        return edit::EffectBackdrop::Dark;
    }
}

/// The backdrop Auto picks for what an effect's particles do to the pixels
/// under them (§3.7): light added wants dark, a darkening wants grey, an
/// opacity wants something to be judged against.
edit::EffectBackdrop AutoBackdrop(const wem::Document& document, u32 model, wem::ProfileId profile, const wem::Node& node) {
    if (const auto* sc2 = std::get_if<wem::Sc2ParticleEmitterPayload>(&node.payload))
        return M3Backdrop(document, model, profile, sc2->materialSlot);
    if (const auto* sc2 = std::get_if<wem::Sc2RibbonEmitterPayload>(&node.payload))
        return M3Backdrop(document, model, profile, sc2->materialSlot);
    if (const auto* pre2 = std::get_if<wem::Wc3ParticleEmitter2Payload>(&node.payload)) {
        switch (pre2->filter) {
        case wem::Wc3ParticleFilter::Blend:
        case wem::Wc3ParticleFilter::AlphaKey:
            return edit::EffectBackdrop::Checker;
        case wem::Wc3ParticleFilter::Modulate:
            return edit::EffectBackdrop::Grey;
        default:
            return edit::EffectBackdrop::Dark;
        }
    }
    if (const auto* ribbon = std::get_if<wem::Wc3RibbonEmitterPayload>(&node.payload)) {
        const wem::Material* material =
            ribbon->materialSlot != wem::kInvalidIndex ? wem::Resolve(document.models[model], ribbon->materialSlot, profile)
                                                       : nullptr;
        const auto* block = material ? std::get_if<native::MdxMaterial>(&material->Native()) : nullptr;
        if (block && !block->layers.empty()) {
            switch (block->layers.front().filterMode) {
            case native::MdxFilterMode::None:
            case native::MdxFilterMode::Transparent:
            case native::MdxFilterMode::Blend:
                return edit::EffectBackdrop::Checker;
            case native::MdxFilterMode::Modulate:
                return edit::EffectBackdrop::Grey;
            default:
                return edit::EffectBackdrop::Dark;
            }
        }
        return edit::EffectBackdrop::Dark;
    }
    if (std::holds_alternative<wem::Wc3ParticleEmitter1Payload>(node.payload))
        return edit::EffectBackdrop::Grey;
    return edit::EffectBackdrop::Dark;
}

} // namespace

struct EffectStage::State {
    renderer::SceneId document = 0;
    renderer::SceneId scene = 0;
    u32 actor = 0;
    u64 session = 0;
    u32 generation = ~0u;
    u32 effect = wem::kInvalidNode;
    wem::ProfileId profile = wem::ProfileId::Wc3Classic;
    edit::StageOptions options;
    edit::EffectBackdrop backdrop = edit::EffectBackdrop::Dark;
    edit::StageDocument stage;
    std::vector<u8> emits;
    /// Per clip, whether a ribbon's chain carries it there.
    std::vector<u8> moves;
    /// Hand's released stroke, as offsets from the emitter's rest.
    std::vector<Vector3f> stroke;
    i32 sequence = -1;
    /// A sequence the user picked, kept across rebuilds of the same effect.
    i32 picked = -1;
    f32 duration = 0.0f;
    edit::EffectClock clock;
    bool forcedAlways = false;
    bool loading = false;
    bool warming = false;
    bool framed = false;
    u64 lastActivity = ~0ull;
    i32 quiet = 0;
    f32 rebuildMs = 0.0f;
    bool overBudget = false;

    // ---- Hand ----
    bool handling = false;
    /// Where the steps start from and where the pointer is, in render space.
    Vector3f handFrom{0, 0, 0};
    Vector3f handTo{0, 0, 0};
    /// The stroke as drawn, one sample a step, in document units.
    std::vector<Vector3f> handStroke;
    bool restartNext = false;
    /// The released stroke reaches the stage as an edit does: kept running.
    bool keepNext = false;
    /// The checker box's half-side, sized when the effect was picked.
    f32 checkerRadius = 0.0f;
    /// The stage's own clock for its actor's global loops: 0 at a restart,
    /// carried through a respawn that keeps the effect running.
    i32 globalMs = 0;
};

EffectStage::EffectStage(ViewerApp& app) : app_(app) {}

EffectStage::~EffectStage() = default;

EffectStage::State* EffectStage::Active() {
    const Document* doc = app_.Documents().Active();
    if (!doc || doc->state.mode != ViewerMode::Edit || doc->state.workspace != Workspace::Effects ||
        !doc->state.edit)
        return nullptr;
    for (auto& state : states_)
        if (state->document == doc->scene)
            return state.get();
    states_.push_back(std::make_unique<State>());
    states_.back()->document = doc->scene;
    return states_.back().get();
}

const EffectStage::State* EffectStage::Active() const {
    const Document* doc = app_.Documents().Active();
    if (!doc || doc->state.mode != ViewerMode::Edit || doc->state.workspace != Workspace::Effects)
        return nullptr;
    for (const auto& state : states_)
        if (state->document == doc->scene)
            return state.get();
    return nullptr;
}

void EffectStage::KeepOnly() {
    const DocumentManager& documents = app_.Documents();
    bool waited = false;
    for (auto it = states_.begin(); it != states_.end();) {
        bool live = false;
        for (i32 i = 0; i < documents.Count(); ++i)
            if (const Document* doc = documents.At(i); doc && doc->state.edit && doc->scene == (*it)->document)
                live = true;
        if (live) {
            ++it;
            continue;
        }
        if (!waited) {
            if (auto* gfx = app_.Service().Pipeline().Gfx())
                gfx->WaitIdle();
            waited = true;
        }
        Destroy(**it);
        it = states_.erase(it);
    }
}

void EffectStage::Destroy(State& state) {
    if (state.scene)
        app_.Service().DestroyScene(state.scene);
    state.scene = 0;
    state.actor = 0;
}

void EffectStage::Shutdown() {
    if (states_.empty())
        return;
    if (auto* gfx = app_.Service().Pipeline().Gfx())
        gfx->WaitIdle();
    for (auto& state : states_)
        Destroy(*state);
    states_.clear();
}

void EffectStage::Setup(State& state, const Document& doc) {
    renderer::RenderService& service = app_.Service();
    state.scene = service.CreateScene();
    // A ribbon forecast starts mid-run from where the live trail stood
    // (EDIT_MODE_SC2_EFFECTS_PLAN.md X8): its whole longest window, at the
    // fastest tick.
    service.KeepRibbonHistory(state.scene, static_cast<u32>(edit::kForecastMaxSeconds * 120.0f) + 8u);
    renderer::SceneManager& scene = service.SceneAt(state.scene);
    // The document's provider, so every path resolves as it does for the
    // model, and no second storage opens.
    scene.SetContentProvider(doc.provider);
    // The day/night rig and the probes a lit ribbon and a lit layer read are
    // realised by a spawn or by this; per scene, because the rig is.
    service.SetActiveScene(state.scene);
    if (const edit::EditSession* session = app_.Edit().Session(); !session || wem::IsWc3(session->DrawnProfile()))
        service.EnsureWc3GameData();
    service.SetActiveScene(doc.scene);
    renderer::Camera& camera = scene.Camera();
    camera.SetOrbitalMode();
    camera.SetFovDiagonal(renderer::Camera::kDefaultFovDiagonal);
}

renderer::SceneId EffectStage::ViewScene() const {
    const State* state = Active();
    // The stage's scene from its first frame, effect or none: a model with no
    // effect gets an empty stage, its ground and the panel's sentence (§2.2).
    return state ? state->scene : 0;
}

renderer::Camera* EffectStage::ViewCamera() {
    const renderer::SceneId scene = ViewScene();
    return scene ? &app_.Service().SceneAt(scene).Camera() : nullptr;
}

bool EffectStage::Spawn(State& state, bool keep) {
    renderer::RenderService& service = app_.Service();
    io::WemDocument staged;
    staged.document = state.stage.document;
    staged.name = "effect stage";
    // The mode the profile draws in, and the document scene's art tier and
    // SD-HDR, as the material preview's cells take them.
    renderer::SceneManager& scene = service.SceneAt(state.scene);
    const renderer::SceneManager& document = service.SceneAt(state.document);
    scene.SetRenderMode(wem::IsWc3Hd(state.profile) ? RenderMode::HD : RenderMode::SD);
    scene.SetArtTier(document.EffectiveArtTier());
    if (const std::optional<bool> sdHdr = document.SceneHdrInSdOverride())
        scene.SetSceneHdrInSdOverride(*sdHdr);
    service.SetActiveScene(state.scene);
    renderer::model::Actor* actor =
        state.actor ? service.Loader().RespawnWemDocument(state.actor, staged, state.profile, Matrix44f::identity(), {},
                                                          /*oneSet=*/false, keep, kCornSeed)
                    : service.Loader().SpawnWemDocument(staged, state.profile, Matrix44f::identity(), {},
                                                        /*oneSet=*/false);
    service.SetActiveScene(state.document);
    state.actor = actor ? actor->handle : 0;
    if (!actor)
        return false;
    if (!keep)
        state.globalMs = 0;
    actor->globalClockMs = state.globalMs;
    // The model loops at the stage, whatever its sequence says: the stage plays
    // the effect, not the model's moment.
    actor->ignoreNonLooping = true;
    if (const renderer::model::Actor* focus = app_.Playback().FocusActor())
        actor->SetTeamColor(static_cast<u8>(focus->teamColor & 0xFF), static_cast<u8>((focus->teamColor >> 8) & 0xFF),
                            static_cast<u8>((focus->teamColor >> 16) & 0xFF));
    return true;
}

void EffectStage::PlayFrom(State& state, i32 ms) {
    renderer::model::Actor* actor = app_.Service().SceneAt(state.scene).Actors().Find(state.actor);
    if (actor && state.sequence >= 0)
        actor->animation.Play(state.sequence, ms);
}

void EffectStage::Replay(State& state, u64 steps) {
    if (!Spawn(state, /*keep=*/false))
        return;
    PlayFrom(state, 0);
    const std::vector<i32> ms = state.clock.ReplayTo(steps);
    Advance(state, ms, /*silent=*/true);
    app_.Service().SetActiveScene(state.document);
}

void EffectStage::Advance(State& state, std::span<const i32> steps, bool silent) {
    renderer::RenderService& service = app_.Service();
    renderer::RenderService::AdvanceOptions options;
    options.silent = silent;
    for (const i32 ms : steps) {
        state.globalMs += ms;
        if (renderer::model::Actor* actor = service.SceneAt(state.scene).Actors().Find(state.actor))
            actor->globalClockMs = state.globalMs;
        const i32 one[] = {ms};
        service.AdvanceScene(state.scene, one, options);
    }
}

void EffectStage::Rebuild(State& state, bool restart) {
    const edit::EditSession& session = *app_.Edit().Session();
    const wem::Document& source = session.Document();
    const u32 model = session.ModelIndex();
    const auto started = std::chrono::steady_clock::now();
    std::optional<edit::StageDocument> built =
        edit::BuildEffectStageDocument(source, model, state.profile, state.effect, state.options);
    if (!built)
        return;
    state.stage = std::move(*built);
    if (restart) {
        state.clock.Restart();
        state.warming = false;
        state.loading = true;
        state.quiet = 0;
        state.lastActivity = ~0ull;
        if (Spawn(state, /*keep=*/false))
            PlayFrom(state, 0);
        return;
    }
    // §3.10: playing, the edit reaches the running effect; paused, it replays
    // to the held time, so the held frame is the one the new values make.
    if (state.clock.Playing()) {
        const i32 at = static_cast<i32>(state.clock.TimeMs());
        if (Spawn(state, /*keep=*/true))
            PlayFrom(state, at);
    } else {
        Replay(state, state.clock.Steps());
    }
    state.rebuildMs = static_cast<f32>(edit::WorkSeconds(started) * 1000.0);
    state.overBudget = state.rebuildMs > kBudgetMs;
}

std::pair<Vector3f, Vector3f> EffectStage::RenderBox(const State& state, const Vector3f& centre, f32 reach) const {
    Matrix44f toRender = Matrix44f::identity();
    const edit::EditSession* session = app_.Edit().Session();
    if (const renderer::model::Actor* actor = app_.Service().SceneAt(state.scene).Actors().Find(state.actor);
        actor && session)
        toRender = edit::DocumentToRender(actor->worldTransform, actor->worldScale, session->Document().space);
    Vector3f lo{1e30f, 1e30f, 1e30f}, hi{-1e30f, -1e30f, -1e30f};
    for (int corner = 0; corner < 8; ++corner) {
        const Vector3f at = transform_point(
            centre + Vector3f{corner & 1 ? reach : -reach, corner & 2 ? reach : -reach, corner & 4 ? reach : -reach},
            toRender);
        lo = {std::min(lo.x, at.x), std::min(lo.y, at.y), std::min(lo.z, at.z)};
        hi = {std::max(hi.x, at.x), std::max(hi.y, at.y), std::max(hi.z, at.z)};
    }
    return {lo, hi};
}

/// What the stage frames before any particle is measured: a mesh emitter's
/// sources where its rest draws them (D§3.5) -- the runtime emits from the
/// model's frame, wherever its bone is -- else @p centre ± @p reach.
std::pair<Vector3f, Vector3f> EffectStage::FrameBox(const State& state, const Vector3f& centre, f32 reach) const {
    const wem::Model* model = state.stage.document.models.empty() ? nullptr : &state.stage.document.models[0];
    if (!model || state.stage.sourceMeshes.empty())
        return RenderBox(state, centre, reach);
    Vector3f lo{1e30f, 1e30f, 1e30f}, hi{-1e30f, -1e30f, -1e30f};
    Matrix44f toRender = Matrix44f::identity();
    const edit::EditSession* session = app_.Edit().Session();
    if (const renderer::model::Actor* actor = app_.Service().SceneAt(state.scene).Actors().Find(state.actor);
        actor && session)
        toRender = edit::DocumentToRender(actor->worldTransform, actor->worldScale, session->Document().space);
    // Where the stage's rest draws them: an explicit rig's rest is no identity.
    for (u32 m = 0; m < state.stage.sourceMeshes.size() && m < model->meshes.size(); ++m)
        for (const Vector3f& p : edit::SourceRest(state.stage, m)) {
            const Vector3f at = transform_point(p, toRender);
            lo = {std::min(lo.x, at.x), std::min(lo.y, at.y), std::min(lo.z, at.z)};
            hi = {std::max(hi.x, at.x), std::max(hi.y, at.y), std::max(hi.z, at.z)};
        }
    if (lo.x > hi.x)
        return RenderBox(state, centre, reach);
    return {lo, hi};
}

void EffectStage::FrameReach(State& state) {
    const edit::EditSession* session = app_.Edit().Session();
    if (!session || state.effect == wem::kInvalidNode || !state.scene)
        return;
    const wem::NodeTree& tree = session->Document().models[session->ModelIndex()].nodes;
    const f32 reach = Reach(session->Document(), tree.nodes[state.effect]);
    // Where the node stands at rest; under Still it stays there, and under As
    // in the model it is where the chain starts it.
    const auto [lo, hi] = FrameBox(state, RestPoint(tree, state.effect), reach);
    ui::FrameWorldBounds(app_, app_.Service().SceneAt(state.scene).Camera(), lo, hi, /*clearPreset=*/false);
    state.framed = true;
}

bool EffectStage::RenderOffscreen(f32 dt) {
    KeepOnly();
    State* state = Active();
    if (!state)
        return false;
    const Document* doc = app_.Documents().Active();
    edit::EditSession* session = app_.Edit().Session();
    if (!doc || !session)
        return false;
    if (!state->scene)
        Setup(*state, *doc);
    renderer::RenderService& service = app_.Service();
    const wem::Document& source = session->Document();
    const u32 model = session->ModelIndex();
    const edit::EffectViewOptions& view = session->EffectView();

    // The effect: the primary node when it is one, else the one shown, else
    // the first (the panel resolves the selection on entry, §2.2).
    u32 effect = session->Selection().Primary();
    const std::vector<u32> effects = edit::EffectNodes(source, model, session->DrawnProfile());
    if (std::find(effects.begin(), effects.end(), effect) == effects.end())
        effect = std::find(effects.begin(), effects.end(), state->effect) != effects.end()
                     ? state->effect
                     : (effects.empty() ? wem::kInvalidNode : effects.front());
    if (effect == wem::kInvalidNode) {
        // An empty stage: the ground, and the panel's sentence (§2.2).
        if (state->actor) {
            service.SetActiveScene(state->scene);
            service.Loader().DestroyActor(state->actor);
            service.SetActiveScene(doc->scene);
            state->actor = 0;
        }
        state->effect = wem::kInvalidNode;
        return true;
    }

    // What the stage is to show, by the options and the effect's kind.
    const wem::Node& node = source.models[model].nodes.nodes[effect];
    const bool ribbon = node.kind == wem::NodeKind::Wc3RibbonEmitter || node.kind == wem::NodeKind::Sc2RibbonEmitter;
    // A StarCraft II trail that launches its segments stands on a still bone as
    // a streamer (EDIT_MODE_SC2_EFFECTS_DESIGN.md §12.9): no animation need
    // carry it.
    const auto* sc2Ribbon = std::get_if<wem::Sc2RibbonEmitterPayload>(&node.payload);
    const bool launches =
        sc2Ribbon && sc2Ribbon->splinePoints.empty() && sc2Ribbon->initialSpeed.initValue != 0.0f;
    edit::StageOptions options;
    options.show = view.show;
    if (view.show == edit::EffectShow::Selected && session->Selection().Count() > 1)
        for (const u32 n : effects)
            if (n == effect || session->Selection().Contains(n))
                options.picked.push_back(n);
    if (options.picked.size() < 2)
        options.picked.clear();
    options.emit = view.emit;
    options.radius = view.radius;
    options.period = view.period;
    options.fullTurn = view.fullTurn;
    if (view.turn < 2)
        options.turn = view.turn != 0;
    options.stroke = state->stroke;
    // StarCraft II's world (X9): its fields come with it, the wind and blast
    // are the stage's own.
    options.withForces = view.withForces;
    options.windHeading = view.windHeading * (3.14159265358979323846f / 180.0f);
    options.windStrength = view.wind ? view.windStrength : 0.0f;
    options.blastStrength = view.blast ? view.blastStrength : 0.0f;

    // Selecting another effect the stage shows (a beacon) moves the gizmos
    // there and keeps the stage: the document does not depend on which (§3.6).
    if (effect != state->effect && session->Serial() == state->session && state->actor &&
        (state->options.show != edit::EffectShow::Selected || !options.picked.empty()) &&
        state->options.picked == options.picked)
        for (const edit::StageDocument::Emitter& e : state->stage.emitters)
            if (e.source == effect) {
                state->effect = effect;
                state->emits = edit::EmitsIn(source, model, effect);
                state->moves = ribbon ? edit::MovesIn(source, model, effect) : std::vector<u8>{};
                state->picked = state->forcedAlways ? -1 : state->sequence;
            }
    const bool effectChanged = effect != state->effect || session->Serial() != state->session;
    if (effectChanged) {
        state->emits = edit::EmitsIn(source, model, effect);
        state->moves = ribbon ? edit::MovesIn(source, model, effect) : std::vector<u8>{};
        state->picked = -1;
    }
    // Animation ▾: the user's pick, else the main view's animation when the
    // effect emits there, else the first it emits in; none means Always. A
    // ribbon's must also carry it, or it lays no trail of its own (§3.5).
    const auto fits = [&](u32 clip) {
        return clip < state->emits.size() && state->emits[clip] &&
               (!ribbon || launches || (clip < state->moves.size() && state->moves[clip]));
    };
    i32 sequence = state->picked;
    if (sequence < 0) {
        const i32 main = app_.Playback().ActiveSequence();
        if (fits(edit::ClipOfSequence(source, model, main)))
            sequence = main;
        for (u32 c = 0; c < state->emits.size() && sequence < 0; ++c)
            if (fits(c))
                sequence = edit::SequenceOfClip(source, model, c);
        // A ribbon that never moves: the first it emits in, on Orbit.
        for (u32 c = 0; c < state->emits.size() && sequence < 0 && ribbon; ++c)
            if (state->emits[c])
                sequence = edit::SequenceOfClip(source, model, c);
    }
    // Motion: the user's, else Still for particles; for a ribbon, As in the
    // model where its animation carries it, else Orbit (§3.4). A StarCraft II
    // ribbon off its animation: Still when it launches, else Line, the trail
    // of a model the game moves (EDIT_MODE_SC2_EFFECTS_DESIGN.md §12.9).
    const u32 pickedClip = edit::ClipOfSequence(source, model, sequence);
    const bool carried = pickedClip < state->moves.size() && state->moves[pickedClip];
    options.motion = view.motionSet ? view.motion
                     : !ribbon      ? edit::EffectMotion::Still
                     : carried      ? edit::EffectMotion::Model
                     : sc2Ribbon    ? (launches || !sc2Ribbon->splinePoints.empty() ? edit::EffectMotion::Still
                                                                                   : edit::EffectMotion::Line)
                                    : edit::EffectMotion::Orbit;
    // One carrier cannot place effects that hang from different bones.
    if (options.show == edit::EffectShow::All ||
        edit::HangApart(source.models[model].nodes, options.picked))
        options.motion = edit::EffectMotion::Model;
    state->forcedAlways = sequence < 0;
    if (state->forcedAlways) {
        options.emit = edit::EffectEmit::Always;
        sequence = 0;
    }
    const edit::EffectBackdrop backdrop =
        view.backdrop == edit::EffectBackdrop::Auto ? AutoBackdrop(source, model, session->DrawnProfile(), node)
                                                    : view.backdrop;
    // The box is sized once an effect: an edit reaches the running effect,
    // and an edit that resized the box would start it over.
    if (effectChanged || state->checkerRadius <= 0.0f)
        state->checkerRadius = std::max(Reach(source, node) * 4.0f, 256.0f * edit::EditSize(source, 1.0f));
    if (backdrop == edit::EffectBackdrop::Checker)
        options.checker = state->checkerRadius;

    // A new effect, new options or a new animation start the clock over (a
    // warm start); an edit reaches the running effect (§3.10).
    if (state->keepNext)
        state->options.stroke = options.stroke;
    const bool restart = state->restartNext || effectChanged || !state->actor || sequence != state->sequence ||
                         options.motion != state->options.motion || options.show != state->options.show ||
                         options.picked != state->options.picked ||
                         options.emit != state->options.emit || options.checker != state->options.checker ||
                         options.radius != state->options.radius || options.period != state->options.period ||
                         options.fullTurn != state->options.fullTurn || options.turn != state->options.turn ||
                         options.stroke.size() != state->options.stroke.size() ||
                         options.withForces != state->options.withForces ||
                         options.windHeading != state->options.windHeading ||
                         options.windStrength != state->options.windStrength ||
                         options.blastStrength != state->options.blastStrength ||
                         session->DrawnProfile() != state->profile;
    const bool edited = session->Generation() != state->generation || state->keepNext;
    // Past the budget, a drag catches up on release (§3.11): a gizmo's or a
    // form's, both of which hold the left button.
    const bool deferred = !restart && edited && state->overBudget && ImGui::GetIO().MouseDown[ImGuiMouseButton_Left] &&
                          !state->keepNext;
    state->restartNext = false;
    state->keepNext = false;
    if (restart || (edited && !deferred)) {
        state->effect = effect;
        state->session = session->Serial();
        state->generation = session->Generation();
        state->profile = session->DrawnProfile();
        state->options = options;
        state->backdrop = backdrop;
        state->sequence = sequence;
        const u32 clip = edit::ClipOfSequence(source, model, sequence);
        state->duration = clip < source.clips.size() ? source.clips[clip].duration : 0.0f;
        state->clock.SetRate(edit::kEffectTickRates[std::min<u32>(view.tick, 2u)]);
        if (effectChanged)
            state->framed = false;
        Rebuild(*state, restart);
    }
    if (!state->actor)
        return true;
    state->clock.SetRate(edit::kEffectTickRates[std::min<u32>(view.tick, 2u)]);
    state->clock.SetSpeed(edit::kEffectSpeeds[std::min<u32>(view.speed, 3u)]);
    // The map's gravity and the graphics quality reach the next tick (E-S2, E-S3).
    service.SetSceneWorldSc2(state->scene, view.gravityScale, static_cast<i32>(std::min(view.quality, 4u)));

    // The warm start waits for the stage's assets to settle, then looks ahead
    // to the effect's steady state without drawing (§3.9).
    if (state->loading) {
        const u64 activity = service.AssetActivityCounter();
        state->quiet = activity == state->lastActivity ? state->quiet + 1 : 0;
        state->lastActivity = activity;
        // Ticked at no time meanwhile, so what arrives is committed.
        const i32 zero[] = {0};
        Advance(*state, zero);
        if (state->quiet < kQuietFrames)
            return true;
        state->loading = false;
        if (view.warm && !state->handling) {
            const f32 ahead = std::min(Lifespan(node), kWarmCap);
            Replay(*state, edit::EffectStepsTo(state->clock.Rate(), static_cast<i64>(ahead * 1000.0f)));
            state->warming = true;
        }
        if (!state->framed)
            FrameReach(*state);
    }
    std::vector<i32> steps;
    state->clock.Owe(dt, steps);
    if (state->handling && !steps.empty()) {
        // Hand: a step at a time, the emitter placed along the pointer's way
        // between them, each place a sample of the stroke (§3.4).
        state->warming = false;
        for (usize i = 0; i < steps.size(); ++i) {
            const f32 u = static_cast<f32>(i + 1) / static_cast<f32>(steps.size());
            const Vector3f at = state->handFrom + (state->handTo - state->handFrom) * u;
            if (renderer::model::Actor* actor = service.SceneAt(state->scene).Actors().Find(state->actor)) {
                actor->worldTransform = Matrix44f::translation(at);
                const f32 scale = actor->worldScale > 0.0f ? actor->worldScale : 1.0f;
                state->handStroke.push_back(at * (1.0f / scale));
            }
            const i32 one[] = {steps[i]};
            Advance(*state, one);
        }
        state->handFrom = state->handTo;
    } else if (!steps.empty()) {
        state->warming = false;
        Advance(*state, steps);
    } else {
        // Held, a zero step: a respawn's geosets upload after the replay that
        // ticked them, and only a tick gives them their colour and alpha.
        const i32 zero[] = {0};
        Advance(*state, zero);
    }
    service.SetActiveScene(doc->scene);
    return true;
}

void EffectStage::BeginMainView() {
    const State* state = Active();
    if (!state || !state->scene || guarding_)
        return;
    // The view and the flags are the workspace's profile's
    // (edit/viewport_profile.h); the backdrop is this render's alone.
    renderer::RenderSettings& settings = app_.Service().Settings();
    savedBackground_ = settings.BackgroundColorRaw();
    guarding_ = true;
    switch (state->backdrop) {
    case edit::EffectBackdrop::Grey:
        settings.SetBackgroundColor(128, 128, 128);
        break;
    case edit::EffectBackdrop::Scene:
        break;
    default:
        // Dark, and the checker's surround.
        settings.SetBackgroundColor(12, 12, 14);
        break;
    }
}

void EffectStage::EndMainView() {
    if (!guarding_)
        return;
    renderer::RenderSettings& settings = app_.Service().Settings();
    settings.SetBackgroundColor(static_cast<u8>(savedBackground_ & 0xFF), static_cast<u8>((savedBackground_ >> 8) & 0xFF),
                                static_cast<u8>((savedBackground_ >> 16) & 0xFF));
    guarding_ = false;
}

u32 EffectStage::Effect() const {
    const State* state = Active();
    return state ? state->effect : wem::kInvalidNode;
}

bool EffectStage::AsInTheModel() const {
    const edit::EditSession* session = app_.Edit().Session();
    if (!session)
        return false;
    if (session->EffectView().show == edit::EffectShow::All)
        return true;
    const State* state = Active();
    return state && session->Nodes() && edit::HangApart(*session->Nodes(), state->options.picked);
}

bool EffectStage::Playing() const {
    const State* state = Active();
    return state && state->clock.Playing();
}

edit::EffectMotion EffectStage::Motion() const {
    const State* state = Active();
    return state ? state->options.motion : edit::EffectMotion::Still;
}

f32 EffectStage::PathRadius() const {
    const State* state = Active();
    return state ? state->stage.radius : 0.0f;
}

f32 EffectStage::PathPeriod() const {
    const State* state = Active();
    return state ? state->stage.period : 0.0f;
}

bool EffectStage::Travelling() const {
    const State* state = Active();
    return state && state->options.motion != edit::EffectMotion::Still;
}

void EffectStage::PlayPause() {
    if (State* state = Active())
        state->clock.SetPlaying(!state->clock.Playing());
}

void EffectStage::Step() {
    State* state = Active();
    if (!state || !state->actor || state->clock.Playing())
        return;
    const i32 ms[] = {state->clock.Step()};
    Advance(*state, ms);
    app_.Service().SetActiveScene(state->document);
}

void EffectStage::StepBack() {
    State* state = Active();
    if (!state || !state->actor || state->clock.Steps() == 0)
        return;
    state->clock.SetPlaying(false);
    Replay(*state, state->clock.Steps() - 1);
}

void EffectStage::Restart() {
    State* state = Active();
    if (!state || !state->actor)
        return;
    state->clock.Restart();
    state->loading = true;
    state->quiet = 0;
    state->lastActivity = ~0ull;
    if (Spawn(*state, /*keep=*/false))
        PlayFrom(*state, 0);
}

void EffectStage::Frame() {
    State* state = Active();
    const edit::EditSession* session = app_.Edit().Session();
    if (!state || !state->actor || !session || state->effect == wem::kInvalidNode)
        return;
    // The measured bounds join the estimate once there are any (§3.8).
    const wem::NodeTree& tree = session->Document().models[session->ModelIndex()].nodes;
    const wem::Node& node = tree.nodes[state->effect];
    const renderer::EffectKind kind = InspectKind(node.kind);
    const f32 reach = Reach(session->Document(), node);
    auto [lo, hi] = FrameBox(*state, RestPoint(tree, state->effect), reach);
    const i32 id = RuntimeId(state->effect);
    renderer::EffectInspect inspect;
    if (id >= 0 &&
        app_.Service().InspectEmitter(state->scene, state->actor, kind, id, Matrix44f::identity(),
                                      renderer::kInspectBounds, inspect) &&
        inspect.hasBounds) {
        lo = {std::min(lo.x, inspect.boundsMin.x), std::min(lo.y, inspect.boundsMin.y),
              std::min(lo.z, inspect.boundsMin.z)};
        hi = {std::max(hi.x, inspect.boundsMax.x), std::max(hi.y, inspect.boundsMax.y),
              std::max(hi.z, inspect.boundsMax.z)};
    }
    ui::FrameWorldBounds(app_, app_.Service().SceneAt(state->scene).Camera(), lo, hi, /*clearPreset=*/false);
    state->framed = true;
}

void EffectStage::SetSequence(i32 sequence) {
    if (State* state = Active())
        state->picked = sequence;
}

i32 EffectStage::Sequence() const {
    const State* state = Active();
    return state ? state->sequence : -1;
}

const std::vector<u8>& EffectStage::Emits() const {
    static const std::vector<u8> kNone;
    const State* state = Active();
    return state ? state->emits : kNone;
}

f32 EffectStage::TimeSeconds() const {
    const State* state = Active();
    return state ? static_cast<f32>(state->clock.TimeMs()) * 0.001f : 0.0f;
}

u64 EffectStage::Steps() const {
    const State* state = Active();
    return state ? state->clock.Steps() : 0;
}

u32 EffectStage::Rate() const {
    const State* state = Active();
    return state ? state->clock.Rate() : 60u;
}

f32 EffectStage::DurationSeconds() const {
    const State* state = Active();
    return state ? state->duration : 0.0f;
}

bool EffectStage::Loading() const {
    const State* state = Active();
    return state && state->loading;
}

bool EffectStage::Warming() const {
    const State* state = Active();
    return state && state->warming;
}

bool EffectStage::ForcedAlways() const {
    const State* state = Active();
    return state && state->forcedAlways;
}

f32 EffectStage::RebuildMs() const {
    const State* state = Active();
    return state ? state->rebuildMs : 0.0f;
}

bool EffectStage::OverBudget() const {
    const State* state = Active();
    return state && state->overBudget;
}

u32 EffectStage::Actor() const {
    const State* state = Active();
    return state ? state->actor : 0;
}

renderer::EffectKind EffectStage::InspectKind(wem::NodeKind kind) {
    switch (kind) {
    case wem::NodeKind::Wc3RibbonEmitter:
    case wem::NodeKind::Sc2RibbonEmitter:
        return renderer::EffectKind::Ribbon;
    case wem::NodeKind::Wc3CornEmitter:
        return renderer::EffectKind::Corn;
    case wem::NodeKind::Wc3ParticleEmitter1:
        return renderer::EffectKind::ModelParticle;
    default:
        return renderer::EffectKind::Particle;
    }
}

i32 EffectStage::RuntimeId(u32 effect) const {
    const State* state = Active();
    if (!state || state->stage.document.models.empty())
        return -1;
    const wem::NodeTree& tree = state->stage.document.models[0].nodes;
    u32 stageNode = wem::kInvalidNode;
    for (const edit::StageDocument::Emitter& e : state->stage.emitters)
        if (e.source == effect)
            stageNode = e.stage;
    return RuntimeIdOfStage(stageNode);
}

i32 EffectStage::LinkedRuntimeId(u32 effect, u32 child) const {
    const State* state = Active();
    if (!state || state->stage.document.models.empty())
        return -1;
    const edit::EditSession* session = app_.Edit().Session();
    if (!session || !session->Nodes() || effect >= session->Nodes()->size())
        return -1;
    u32 stageNode = wem::kInvalidNode;
    for (const edit::StageDocument::Emitter& e : state->stage.emitters)
        if (e.source == effect)
            stageNode = e.stage;
    const wem::NodeTree& tree = state->stage.document.models[0].nodes;
    if (stageNode >= tree.size())
        return -1;
    // The staged copy names its links in the source's order, under the stage's indices.
    std::vector<u32> from, to;
    wem::NodePayload source = session->Nodes()->nodes[effect].payload;
    wem::ForEachNodeLink(source, [&](u32& link, auto) { from.push_back(link); });
    wem::NodePayload staged = tree.nodes[stageNode].payload;
    wem::ForEachNodeLink(staged, [&](u32& link, auto) { to.push_back(link); });
    for (usize i = 0; i < from.size() && i < to.size(); ++i)
        if (from[i] == child && to[i] < tree.size())
            return RuntimeIdOfStage(to[i]);
    return -1;
}

i32 EffectStage::RuntimeIdOfStage(u32 stageNode) const {
    const State* state = Active();
    if (!state || state->stage.document.models.empty())
        return -1;
    const wem::NodeTree& tree = state->stage.document.models[0].nodes;
    if (stageNode >= tree.size())
        return -1;
    // An `.m3`'s emitters are numbered by its export: a PARC is a slot of its
    // source's PAR_, and a field is no emitter.
    if (const renderer::model::Actor* actor = app_.Service().SceneAt(state->scene).Actors().Find(state->actor))
        if (const auto* m3 = dynamic_cast<const io::M3ModelAdapter*>(actor->animation.Source().get())) {
            const u32 emitter = edit::M3DrawnEmitter(m3->DrawnMap().get(), stageNode);
            return emitter == wem::kInvalidIndex ? -1 : static_cast<i32>(emitter);
        }
    i32 id = 0;
    for (u32 n = 0; n < stageNode; ++n)
        id += tree.nodes[n].kind == tree.nodes[stageNode].kind ? 1 : 0;
    return id;
}

void EffectStage::HandBegin(const Vector3f& offset) {
    State* state = Active();
    if (!state)
        return;
    state->handling = true;
    state->handFrom = state->handTo = offset;
    state->handStroke.clear();
    // A new drag replaces the stroke and starts over at the pointer, so no
    // streak joins the old loop to it.
    state->stroke.clear();
    state->restartNext = true;
    state->clock.SetPlaying(true);
    if (renderer::model::Actor* actor = app_.Service().SceneAt(state->scene).Actors().Find(state->actor))
        actor->worldTransform = Matrix44f::translation(offset);
}

void EffectStage::HandMove(const Vector3f& offset) {
    if (State* state = Active(); state && state->handling)
        state->handTo = offset;
}

void EffectStage::HandEnd() {
    State* state = Active();
    if (!state || !state->handling)
        return;
    state->handling = false;
    state->stroke = std::move(state->handStroke);
    state->handStroke.clear();
    state->keepNext = state->stroke.size() > 1;
    // The loop starts at its first sample, the release point: no jump.
    state->globalMs = 0;
    if (renderer::model::Actor* actor = app_.Service().SceneAt(state->scene).Actors().Find(state->actor))
        actor->worldTransform = Matrix44f::identity();
}

bool EffectStage::Handling() const {
    const State* state = Active();
    return state && state->handling;
}

void EffectStage::AdvanceForShot(f32 seconds) {
    State* state = Active();
    if (!state || !state->actor)
        return;
    const edit::EditSession* session = app_.Edit().Session();
    const f32 warm = session && state->effect != wem::kInvalidNode && session->EffectView().warm
                         ? std::min(Lifespan(session->Document().models[session->ModelIndex()].nodes.nodes[state->effect]),
                                    kWarmCap)
                         : 0.0f;
    state->loading = false;
    state->warming = false;
    state->clock.SetPlaying(false);
    Replay(*state, edit::EffectStepsTo(state->clock.Rate(), static_cast<i64>((warm + seconds) * 1000.0f)));
    if (!state->framed)
        FrameReach(*state);
}

const edit::StageDocument* EffectStage::Stage() const {
    const State* state = Active();
    return state && state->actor ? &state->stage : nullptr;
}

} // namespace whiteout::flakes
