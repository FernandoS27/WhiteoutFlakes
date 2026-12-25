// EditService's Physics workspace (WEM_PHYSICS_DESIGN.md §9): the Test and its report,
// Simulate and its recording, and the bake.

#include "edit/edit_document.h"

#include "documents/document_loader.h"
#include "documents/document_manager.h"
#include "documents/playback_controller.h"
#include "edit/anim_clip_read.h"
#include "edit/anim_sample.h"
#include "edit/derived_value.h"
#include "edit/drawn_file.h"
#include "edit/edit_session.h"
#include "edit/edit_units.h"
#include "edit/extents_tool.h"
#include "edit/facefx_edit.h"
#include "edit/host/physics_host.h"
#include "edit/host/feed_host.h"
#include "edit/host/edit_document_impl.h"
#include "edit/mesh_pose.h"
#include "edit/physics_edits.h"
#include "edit/physics_game_line.h"
#include "edit/physics_modes.h"
#include "edit/physics_test.h"
#include "edit/physics_tune.h"
#include "edit/profile_edits.h"
#include "edit/sc2_entry.h"
#include "edit/timeline_state.h"
#include "export/pose_stage_physics.h"
#include "io/wem/wem_import.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <optional>
#include <string>
#include <thread>
#include <utility>

namespace whiteout::flakes {

namespace {

namespace wem = ::whiteout::models::wem;

/// The Test's Report (EDIT_MODE_PHYSICS_MODES_PLAN.md P12) of one tab: pressed
/// for, so each press is a key of its own.
struct TestReport {
    struct Key {
        u32 generation = 0;
        u32 press = 0;
        bool operator==(const Key&) const = default;
    };
    edit::DerivedValue<Key, edit::TestMeasure> measure;
    u32 press = 0;
};

/// *In the game* (P12) of one tab.
struct GameLineKey {
    u32 generation = 0;
    wem::ProfileId profile = wem::ProfileId::Count;
    bool operator==(const GameLineKey&) const = default;
};
using GameLineValue = edit::DerivedValue<GameLineKey, edit::GameLine>;

} // namespace

void EditService::SetPhysicsPreview(bool playing) {
    impl_->physics->preview.playing = playing;
}

void EditService::ResetPhysicsPreview() {
    impl_->physics->preview.Reset();
    impl_->physics->preview.rest = {};
    impl_->feed->clothDraw.clear();
}

void EditService::BlastPhysics() {
    impl_->physics->preview.blastAt = impl_->physics->preview.time;
}

void EditService::MeasurePhysicsTest(f32 seconds) {
    edit::EditSession* session = Session();
    if (session == nullptr)
        return;
    TestReport& report = session->State<TestReport>();
    if (report.measure.Last({session->Generation(), report.press}).working)
        return;
    struct Input {
        wem::Document document;
        u32 model = 0;
        edit::PhysicsTestOptions test;
    };
    report.measure.Latest(
        {session->Generation(), ++report.press}, session->Workers(),
        [&] { return Input{session->Document(), session->ModelIndex(), session->PhysicsView().test}; },
        [seconds](const Input& input) { return edit::MeasureTest(input.document, input.model, input.test, seconds); });
}

EditService::PhysicsReport EditService::PhysicsTestReport() {
    edit::EditSession* session = Session();
    if (session == nullptr)
        return {};
    TestReport& report = session->State<TestReport>();
    const auto shown = report.measure.Last({session->Generation(), report.press});
    return {shown.value, shown && shown.key->generation == session->Generation(), shown.working};
}

EditService::PhysicsGameLineNow EditService::PhysicsGameLine() {
    edit::EditSession* session = Session();
    if (session == nullptr)
        return {};
    const GameLineKey key{session->Generation(), session->Profile()};
    const auto shown = session->State<GameLineValue>().Latest(
        key, session->Workers(), [&] { return std::pair(session->Document(), session->ModelIndex()); },
        [profile = key.profile](const std::pair<wem::Document, u32>& input) {
            return edit::GameLineOf(input.first, input.second, profile);
        });
    return {shown.value, shown.fresh};
}

void EditService::KickPhysics(u32 node, const Vector3f& point, const Vector3f& velocity) {
    if (impl_->physics->preview.solver)
        impl_->physics->preview.solver->Kick(node, point, velocity);
}

void EditService::AdvancePhysicsPreview(f32 seconds) {
    Document* doc = documents_.Active();
    constexpr f32 kStep = 1.0f / 60.0f;
    for (f32 t = 0.0f; doc && t < seconds; t += kStep)
        TickPhysicsPreview(doc->state, kStep);
}

void EditService::GrabPhysics(u32 node, const Vector3f& target) {
    if (impl_->physics->preview.solver)
        impl_->physics->preview.solver->Grab(node, target);
}

void EditService::ReleasePhysics() {
    if (impl_->physics->preview.solver)
        impl_->physics->preview.solver->Release();
}

void EditService::TickPhysicsPreview(DocumentState& state, f32 dt) {
    edit::EditSession* session = state.edit.get();
    if (state.mode != ViewerMode::Edit || state.workspace != Workspace::Physics || !session ||
        session->PhysicsView().mode == edit::PhysicsMode::Simulate)
        return;
    // Every edit, undo and tab starts it again from rest.
    if (impl_->physics->preview.session != session->Serial() || impl_->physics->preview.generation != session->Generation()) {
        ResetPhysicsPreview();
        impl_->physics->preview.session = session->Serial();
        impl_->physics->preview.generation = session->Generation();
    }
    const wem::Document& document = session->Document();
    const u32 model = session->ModelIndex();
    if (model >= document.models.size())
        return;
    if (!impl_->physics->preview.playing) {
        // Before a run, the rest with its constraints on, as Nodes shows it.
        if (impl_->physics->preview.rest.frame.empty() && edit::Constrained(document, model)) {
            edit::PoseTime rest;
            rest.globals = false;
            rest.bind = true;
            impl_->physics->preview.rest = edit::PoseNodes(document, model, rest);
        }
        return;
    }
    const edit::PhysicsTestOptions& test = session->PhysicsView().test;
    // The floor is the rigs' as they are built: another one starts again.
    if (impl_->physics->preview.solver && impl_->physics->preview.floor != test.floor)
        ResetPhysicsPreview();
    impl_->physics->preview.Step(document, model, test, dt);
}

// ---- Physics ▸ Simulate ----------------------------------------------------------------

bool EditService::PhysicsSimulating() const {
    const edit::EditSession* session = Session();
    const Document* doc = documents_.Active();
    return session && doc && doc->state.mode == ViewerMode::Edit && doc->state.workspace == Workspace::Physics &&
           session->PhysicsView().mode == edit::PhysicsMode::Simulate;
}

edit::PhysicsMode EditService::PhysicsModeNow() const {
    const edit::EditSession* session = Session();
    return session ? session->PhysicsView().mode : edit::PhysicsMode::Rig;
}

void EditService::SetPhysicsMode(edit::PhysicsMode mode) {
    Document* doc = documents_.Active();
    edit::EditSession* session = doc ? doc->state.edit.get() : nullptr;
    if (!session || session->PhysicsView().mode == mode)
        return;
    edit::PhysicsViewOptions& view = session->PhysicsView();
    const edit::ModeChange change = edit::ModeChangeOf(view.mode, mode);
    view.mode = mode;
    // The brush paints a cloth's pins, which only Cloth shows.
    if (change.clothDown || change.endRun)
        view.brush = edit::PhysicsViewOptions::Brush::None;
    if (!change.endRun)
        return;
    session->Settle();
    impl_->physics->preview.Stop();
    ResetPhysicsPreview();
    ReleasePhysics();
    view.sim.playing = false;
    impl_->physics->simulateRevision = ~0u;
    if (change.intoSimulate) {
        // The clip is the timeline's, as Animations resolves it (§3.1).
        ResolveTimelineClip(doc->state);
        view.sim.ms = static_cast<i32>(session->Timeline().ms);
    } else {
        impl_->physics->preview.pose = {};
        impl_->physics->simulateSwitches.clear();
    }
}

void EditService::SetSimulateClip(u32 clip) {
    edit::EditSession* session = Session();
    if (!session)
        return;
    SetTimelineClip(clip);
    session->PhysicsView().sim.ms = 0;
    session->PhysicsView().sim.playing = false;
}

void EditService::SeekSimulate(i32 ms) {
    edit::EditSession* session = Session();
    if (!session)
        return;
    edit::SimulateView& view = session->PhysicsView().sim;
    view.playing = false;
    const edit::TimelineState& timeline = session->Timeline();
    const wem::Document& document = session->Document();
    if (!edit::IsModelClip(document, session->ModelIndex(), timeline.clip))
        return;
    view.ms = std::clamp(ms, 0, static_cast<i32>(edit::ClipMs(document.clips[timeline.clip])));
    session->Timeline().ms = static_cast<u32>(view.ms);
}

void EditService::PlaySimulate(bool playing) {
    if (edit::EditSession* session = Session())
        session->PhysicsView().sim.playing = playing;
}

const wem::BakeRun* EditService::SimulateRecording() const {
    const edit::EditSession* session = Session();
    const wem::BakeRun* run = impl_->physics->recorder.Recording();
    return session && run && run->clip == session->Timeline().clip ? run : nullptr;
}

std::shared_ptr<const wem::BakeRun> EditService::SharedSimulateRecording() const {
    return SimulateRecording() != nullptr ? impl_->physics->recorder.Shared() : nullptr;
}

void EditService::WaitSimulateForShot() {
    Document* doc = documents_.Active();
    if (!doc)
        return;
    TickSimulate(doc->state, 0.0f);
    impl_->physics->recorder.Wait();
    TickSimulate(doc->state, 0.0f);
}

void EditService::StartBake(std::vector<u32> clips) {
    edit::EditSession* session = Session();
    if (!session || clips.empty())
        return;
    session->Settle();
    impl_->physics->lastBake = {};
    impl_->physics->baker.Start(session->Document(), session->ModelIndex(), std::move(clips), session->Serial(),
                 SharedSimulateRecording());
}

void EditService::WaitBakeForShot() {
    while (impl_->physics->baker.Running()) {
        PollBake();
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
}

void EditService::PollBake() {
    if (!impl_->physics->baker.Running())
        return;
    edit::EditSession* session = nullptr;
    for (i32 i = 0; i < documents_.Count(); ++i) {
        Document* doc = documents_.At(i);
        if (doc && doc->state.edit && doc->state.edit->Serial() == impl_->physics->baker.Session())
            session = doc->state.edit.get();
    }
    if (!session) {
        impl_->physics->baker.Cancel();
        impl_->physics->lastBake = {};
        return;
    }
    if (session->HasLive())
        return;
    edit::BakeWorker::Outcome outcome = impl_->physics->baker.Poll(session->Document());
    if (!outcome.done)
        return;
    impl_->physics->lastBake = {};
    impl_->physics->lastBake.session = session->Serial();
    impl_->physics->lastBake.refused = outcome.refused;
    impl_->physics->lastBake.error = outcome.error;
    for (const wem::BakeReport& report : outcome.reports) {
        ++impl_->physics->lastBake.clips;
        impl_->physics->lastBake.nodes += report.nodes;
        impl_->physics->lastBake.keys += report.keys;
        impl_->physics->lastBake.maxError = std::max(impl_->physics->lastBake.maxError, report.maxError);
        impl_->physics->lastBake.globalLoops += static_cast<u32>(report.globalLoops.size());
        for (const wem::BakeReport::ClothLine& line : report.cloths) {
            const auto same = std::find_if(impl_->physics->lastBake.cloths.begin(), impl_->physics->lastBake.cloths.end(),
                                           [&](const wem::BakeReport::ClothLine& had) { return had.cloth == line.cloth; });
            if (same == impl_->physics->lastBake.cloths.end())
                impl_->physics->lastBake.cloths.push_back(line);
            else
                same->fit = std::max(same->fit, line.fit);
        }
        for (const wem::BakeReport::SoftLine& line : report.soft) {
            const auto same = std::find_if(impl_->physics->lastBake.soft.begin(), impl_->physics->lastBake.soft.end(),
                                           [&](const wem::BakeReport::SoftLine& had) { return had.body == line.body; });
            if (same == impl_->physics->lastBake.soft.end()) {
                impl_->physics->lastBake.soft.push_back(line);
                continue;
            }
            same->lumps = std::max(same->lumps, line.lumps);
            same->keys += line.keys;
            same->within = std::max(same->within, line.within);
            same->follows = std::max(same->follows, line.follows);
            same->worst = std::max(same->worst, line.worst);
        }
    }
    if (!outcome.edit.empty())
        session->Commit(std::move(outcome.edit));
}

void EditService::TickSimulate(DocumentState& state, f32 dt) {
    edit::EditSession* session = state.edit.get();
    if (state.mode != ViewerMode::Edit || state.workspace != Workspace::Physics || !session ||
        session->PhysicsView().mode != edit::PhysicsMode::Simulate)
        return;
    edit::SimulateView& view = session->PhysicsView().sim;
    edit::TimelineState& timeline = session->Timeline();
    const wem::Document& document = session->Document();
    const u32 model = session->ModelIndex();
    if (!edit::IsModelClip(document, model, timeline.clip) || model >= document.models.size()) {
        impl_->physics->preview.pose = {};
        impl_->physics->preview.softDepartures.clear();
        impl_->physics->simulateSwitches.clear();
        return;
    }
    // Recorded again once an edit is released: a drag writes the document
    // every frame and commits once (§6).
    // Spans are named within their clip.
    if (timeline.clip != impl_->physics->simulateClip)
        session->PhysicsPicks().spans.clear();
    if (!session->HasLive() && (session->Serial() != impl_->physics->simulateSession || session->Revision() != impl_->physics->simulateRevision ||
                                timeline.clip != impl_->physics->simulateClip)) {
        impl_->physics->recorder.Want(document, model, timeline.clip, session->Serial(), /*soft=*/true);
        impl_->physics->simulateSession = session->Serial();
        impl_->physics->simulateRevision = session->Revision();
        impl_->physics->simulateClip = timeline.clip;
    }
    impl_->physics->recorder.Poll();
    const wem::BakeRun* run = SimulateRecording();
    const i32 end = static_cast<i32>(edit::ClipMs(document.clips[timeline.clip]));
    // Played on over the clip, looping, at the Test's speeds.
    if (view.playing && end > 0) {
        view.ms += static_cast<i32>(std::lround(dt * 1000.0f * view.speed));
        if (view.ms > end)
            view.ms = view.ms % end;
    }
    if (view.ms >= 0 && view.ms <= end)
        timeline.ms = static_cast<u32>(view.ms);

    // The pose at the playhead: the step's clip played there, with what the
    // run recorded laid over it; the clip alone before a run, or as its keys.
    const wem::Animator animator(document, model);
    wem::Pose pose;
    const bool recorded = run != nullptr && !view.showBaked && !run->times.empty();
    if (recorded) {
        const u32 step = run->stepAt(static_cast<f32>(view.ms) / 1000.0f);
        const u32 played = run->clipAt(step);
        const f32 local = step < run->localTimes.size() ? run->localTimes[step] : 0.0f;
        edit::RecordedStepPose(document, model, animator, *run, step, pose);
        // The soft bodies as the pass over the recording left them at this
        // step (soft design §10): fed with the pose, by `FeedSoftDeforms`.
        impl_->physics->preview.softDepartures = impl_->physics->recorder.SoftDepartures(document, model, step);
        const wem::BodySwitch* states = run->switchesAt(step);
        impl_->physics->simulateSwitches.assign(states, states + run->bodies);
        // The cloths where the run left them (§9.5), drawn where *Active* is on.
        const edit::SessionKey key = edit::AtGeneration(*session);
        if (!run->cloths.empty() &&
            (!impl_->physics->preview.clothBuilt || impl_->physics->preview.clothFor.Stale(key))) {
            impl_->physics->preview.cloth = std::make_unique<ClothHost>();
            impl_->physics->preview.cloth->Build(document, model);
            impl_->physics->preview.clothBuilt = true;
            impl_->physics->preview.clothFor.Mark(key);
        }
        if (impl_->physics->preview.cloth && impl_->physics->preview.cloth->Load(*run, step))
            impl_->physics->preview.clothActive = edit::ClothActiveAt(document, model, played, local, wem::SwitchScope::Simulate,
                                                       impl_->physics->preview.cloth->States(), played != run->clip);
        else
            impl_->physics->preview.clothActive.assign(impl_->physics->preview.cloth ? impl_->physics->preview.cloth->States().size() : 0, 0);
    } else {
        // Before a run, or as its keys: the faces their own skin.
        impl_->physics->preview.softDepartures.clear();
        impl_->physics->preview.clothActive.assign(impl_->physics->preview.cloth ? impl_->physics->preview.cloth->States().size() : 0, 0);
        wem::Mix mix;
        const f32 at = static_cast<f32>(std::clamp(view.ms, 0, end)) / 1000.0f;
        mix.plays.push_back(wem::Play{timeline.clip, at, 1.0f, false});
        mix.globals = false;
        animator.evaluate(mix, pose);
        wem::StageRunner(document, model).constrain(animator, mix, pose);
        wem::PhysicsSwitches(document, model, timeline.clip, at,
                             view.showBaked ? wem::SwitchScope::Clip : wem::SwitchScope::Simulate, {},
                             impl_->physics->simulateSwitches);
    }
    impl_->physics->preview.pose.skin = std::move(pose.skinning);
    impl_->physics->preview.pose.frame = std::move(pose.frame);
}

// ---- What the header's callers ask about the preview, the recorders and the bake ----

bool EditService::PhysicsPreviewPlaying() const {
    return impl_->physics->preview.playing;
}

std::span<const WorldForce> EditService::PhysicsWorldForces() const {
    return impl_->physics->preview.world;
}

std::span<const Matrix44f> EditService::PhysicsPreviewFrames() const {
    return impl_->physics->preview.pose.frame.empty() ? impl_->physics->preview.rest.frame : impl_->physics->preview.pose.frame;
}

bool EditService::PhysicsPreviewLive() const {
    return !impl_->physics->preview.pose.frame.empty();
}

std::span<const ClothState> EditService::PhysicsClothStates() const {
    return impl_->physics->preview.cloth && !impl_->physics->preview.pose.frame.empty() ? impl_->physics->preview.cloth->States()
                                                           : std::span<const ClothState>{};
}

bool EditService::SimulateRunning() const {
    return impl_->physics->recorder.Running();
}

f32 EditService::SimulateProgress() const {
    return impl_->physics->recorder.Progress();
}

bool EditService::Baking() const {
    return impl_->physics->baker.Running();
}

bool EditService::BakingIn(u64 session) const {
    return impl_->physics->baker.Running() && impl_->physics->baker.Session() == session;
}

f32 EditService::BakeShareDone() const {
    return impl_->physics->baker.Progress();
}

void EditService::CancelBake() {
    impl_->physics->baker.Cancel();
}

const EditService::BakeStatus& EditService::LastBake() const {
    return impl_->physics->lastBake;
}

bool EditService::SimulateOutOfDate() const {
    return impl_->physics->recorder.OutOfDate() || impl_->physics->recorder.Running();
}

std::span<const ::whiteout::models::wem::BodySwitch> EditService::SimulateSwitches() const {
    return impl_->physics->simulateSwitches;
}

} // namespace whiteout::flakes
