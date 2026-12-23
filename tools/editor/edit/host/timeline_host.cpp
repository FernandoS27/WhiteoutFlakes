// EditService's timeline (EDIT_MODE_ANIMATIONS_DESIGN.md §4): the clip, the playhead and
// the play, the pose there and the effects replayed up to it.

#include "edit/edit_document.h"

#include "documents/document_loader.h"
#include "documents/document_manager.h"
#include "documents/playback_controller.h"
#include "edit/anim_clip_read.h"
#include "edit/anim_mix.h"
#include "edit/anim_sample.h"
#include "edit/drawn_file.h"
#include "edit/edit_session.h"
#include "edit/edit_units.h"
#include "edit/effect_clock.h"
#include "edit/effect_stage_doc.h"
#include "edit/extents_tool.h"
#include "edit/facefx_edit.h"
#include "edit/host/timeline_host.h"
#include "edit/host/edit_document_impl.h"
#include "edit/mesh_pose.h"
#include "edit/profile_edits.h"
#include "edit/sc2_entry.h"
#include "edit/skin_pose.h"
#include "edit/timeline_range.h"
#include "edit/timeline_state.h"
#include "edit/work_time.h"
#include "renderer/model/model_instance.h"
#include "renderer/model/model_loader.h"
#include "renderer/render_service.h"
#include "renderer/scene_manager.h"
#include "settings_ini.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <optional>
#include <utility>

namespace whiteout::flakes {

namespace {

namespace model = renderer::model;
namespace wem = ::whiteout::models::wem;

/// The paused timeline's effects (EDIT_MODE_EFFECTS_DESIGN.md §3.9, §3.11):
/// the steps a second a replay takes, the longest it looks back, and the cost
/// — a frame — past which a scrub is replayed once the playhead rests.
constexpr u32 kTimelineEffectRate = 60;
constexpr f32 kTimelineEffectLookback = 5.0f;
constexpr f32 kTimelineEffectBudgetMs = 16.0f;

} // namespace

// ---- The Animations workspace's timeline ----------------------------------------

i32 EditService::TimelineSequence(const DocumentState& state) const {
    const edit::EditSession* session = state.edit.get();
    if (!session)
        return -1;
    const wem::Document& document = session->Document();
    const u32 clip = session->Timeline().clip;
    if (!edit::IsModelClip(document, session->ModelIndex(), clip) ||
        edit::IsGlobalLoop(document.clips[clip]))
        return -1;
    return state.drawn->Sequence(document, session->ModelIndex(), session->DrawnProfile(), clip);
}

void EditService::ResolveTimelineClip(DocumentState& state) {
    edit::EditSession* session = state.edit.get();
    if (!session)
        return;
    edit::TimelineState& timeline = session->Timeline();
    const wem::Document& document = session->Document();
    const u32 model = session->ModelIndex();
    model::Actor* actor = playback_.FocusActor();
    const i32 active = actor ? actor->animation.ActiveSequenceIndex() : -1;

    const bool kept = edit::IsModelClip(document, model, timeline.clip) && active == timeline.sequence;
    if (!kept) {
        timeline.keys.clear();
        timeline.ms = 0;
        const u32 playing =
            edit::ClipOfSequence(state.drawn->Sequences(document, model, session->DrawnProfile()), active);
        if (playing != wem::kInvalidIndex) {
            // The model stops where it was, so the playhead starts there.
            timeline.clip = playing;
            const std::vector<SequenceInfo> seqs = actor->animation.Sequences();
            if (active < static_cast<i32>(seqs.size())) {
                const i32 frame = actor->animation.TimeMs() - seqs[static_cast<usize>(active)].startMs;
                timeline.ms = static_cast<u32>(std::max(frame, 0));
            }
        } else {
            const edit::TimelineClips clips = edit::ListTimelineClips(document, model);
            timeline.clip = !clips.animations.empty()   ? clips.animations.front()
                            : !clips.globalLoops.empty() ? clips.globalLoops.front()
                                                         : wem::kInvalidIndex;
        }
    }
    if (edit::IsModelClip(document, model, timeline.clip))
        timeline.ms = std::min(timeline.ms, edit::ClipMs(document.clips[timeline.clip]));
    // The timeline's clip is the source and the active sequence follows it —
    // cut to, not blended into, as every timeline switch is: the pose on screen
    // is the one being keyed.
    const i32 sequence = TimelineSequence(state);
    if (actor && sequence >= 0)
        actor->animation.CutToSequenceIndex(sequence);
    timeline.sequence = actor ? actor->animation.ActiveSequenceIndex() : -1;
}

void EditService::SetTimelineClip(u32 clip) {
    Document* doc = documents_.Active();
    edit::EditSession* session = doc ? doc->state.edit.get() : nullptr;
    if (!session || !edit::IsModelClip(session->Document(), session->ModelIndex(), clip))
        return;
    if (TimelinePlaying())
        StopTimeline();
    edit::TimelineState& timeline = session->Timeline();
    if (timeline.clip != clip) {
        timeline.keys.clear();
        timeline.container = 0;
        // A range is a stretch of one animation, and so is what is zoomed in on.
        timeline.ranged = false;
        timeline.viewFrom = timeline.viewTo = 0.0f;
    }
    timeline.clip = clip;
    timeline.ms = 0;
    doc->state.timelinePose = {};
    model::Actor* actor = playback_.FocusActor();
    const i32 sequence = TimelineSequence(doc->state);
    if (actor && sequence >= 0)
        actor->animation.CutToSequenceIndex(sequence);
    timeline.sequence = actor ? actor->animation.ActiveSequenceIndex() : -1;
}

void EditService::SeekTimeline(u32 ms) {
    Document* doc = documents_.Active();
    edit::EditSession* session = doc ? doc->state.edit.get() : nullptr;
    if (!session)
        return;
    if (TimelinePlaying())
        StopTimeline();
    edit::TimelineState& timeline = session->Timeline();
    const wem::Document& document = session->Document();
    timeline.ms = edit::IsModelClip(document, session->ModelIndex(), timeline.clip)
                      ? std::min(ms, edit::ClipMs(document.clips[timeline.clip]))
                      : 0;
}

bool EditService::TimelinePlaying() const {
    return ActiveWorkspace() == Workspace::Animations && !playback_.IsPaused();
}

void EditService::PlayTimeline() {
    Document* doc = documents_.Active();
    edit::EditSession* session = doc ? doc->state.edit.get() : nullptr;
    if (!session || ActiveWorkspace() != Workspace::Animations || TimelinePlaying())
        return;
    // A posed model must come from the current buffer (EDIT_MODE_DESIGN.md §10).
    SyncIfStale();
    model::Actor* actor = playback_.FocusActor();
    if (!actor)
        return;
    edit::TimelineState& timeline = session->Timeline();
    const wem::Document& document = session->Document();
    // From the end, a play starts over rather than holding the last frame.
    if (edit::IsModelClip(document, session->ModelIndex(), timeline.clip) &&
        timeline.ms >= edit::ClipMs(document.clips[timeline.clip]))
        timeline.ms = 0;
    // And outside its range, from the range's start (T1).
    if (edit::HasRange(timeline))
        timeline.ms = edit::RangedStart(timeline.ms, timeline.rangeFrom, timeline.rangeTo);
    PoseAtPlayhead(doc->state, *actor);
    // The pose is a jump and the play it starts is not: what sits on the
    // playhead is still to come.
    actor->events.PlayFrom(actor->animation.TimeMs());
    actor->globalClockMs.reset();
    playback_.SetPaused(false);
}

void EditService::StopTimeline() {
    Document* doc = documents_.Active();
    if (!doc || !TimelinePlaying())
        return;
    // The playhead is where `Tick` last followed the play to; the next `Tick`
    // poses there and pins the global loops to it again.
    playback_.SetPaused(true);
    doc->state.timelinePose = {};
}

edit::PoseTime EditService::PlayheadTime() const {
    edit::PoseTime when;
    const edit::EditSession* session = Session();
    const model::Actor* actor = playback_.FocusActor();
    if (!session || !actor)
        return when;
    const edit::TimelineState& timeline = session->Timeline();
    const wem::Document& document = session->Document();
    const u32 model = session->ModelIndex();
    when.globalMs = actor->globalClockMs
                        ? *actor->globalClockMs
                        : service_.Scene().GetAnimationTime() - actor->animation.BirthTimeMs();
    // As the actor shows it: a paused playhead at a global loop's end.
    when.holdLoopEnds = actor->globalClockMs && actor->globalClockHoldsEnd;
    // A paused playhead on a track's last key shows that key, which a drag
    // there moves; a play wraps as the game does.
    when.holdTrackEnds = playback_.IsPaused();
    // The blocking preview (T2): pose to pose. Game preview plays the game's
    // own runtime, which has no such switch.
    when.held = timeline.stepped && !timeline.gamePreview;
    if (edit::IsModelClip(document, model, timeline.clip) &&
        !edit::IsGlobalLoop(document.clips[timeline.clip])) {
        when.clip = timeline.clip;
        when.ms = timeline.ms;
        return when;
    }
    // On a global loop's timeline the actor's own sequence stays where it
    // was, and the sequence channels are read there.
    const edit::PoseTime own = ActorTime(documents_.Active()->state, *actor);
    when.clip = own.clip;
    when.ms = own.ms;
    return when;
}

edit::PoseTime EditService::ActorTime(const DocumentState& state, const model::Actor& actor) const {
    const edit::EditSession& session = *state.edit;
    edit::PoseTime when;
    when.globalMs = actor.globalClockMs ? *actor.globalClockMs
                                        : service_.Scene().GetAnimationTime() - actor.animation.BirthTimeMs();
    when.holdLoopEnds = actor.globalClockMs && actor.globalClockHoldsEnd;
    edit::Keyed<std::vector<u32>>& clips = impl_->timeline->clipSequence;
    if (const edit::SessionKey key = edit::AtRevision(session, static_cast<u64>(session.DrawnProfile()));
        clips.mark.Stale(key)) {
        clips.mark.Mark(key);
        clips.value = state.drawn->Sequences(session.Document(), session.ModelIndex(), session.DrawnProfile());
    }
    const i32 sequence = actor.animation.ActiveSequenceIndex();
    when.clip = edit::ClipOfSequence(clips.value, sequence);
    const std::vector<SequenceInfo> seqs = actor.animation.Sequences();
    if (sequence >= 0 && sequence < static_cast<i32>(seqs.size()))
        when.ms = static_cast<u32>(
            std::max(actor.animation.TimeMs() - seqs[static_cast<usize>(sequence)].startMs, 0));
    return when;
}

void EditService::PoseAtPlayhead(DocumentState& state, model::Actor& actor) {
    const edit::TimelineState& timeline = state.edit->Timeline();
    state.timelinePose = {actor.handle, timeline.clip, timeline.ms};
    // The steps themselves are `PoseActorAt`, which the Skin workspace's pose
    // strip calls too (EDIT_MODE_SKIN_DESIGN.md §11.1). A global loop's time IS
    // the global clock, which the callers here pin themselves, so the clock is
    // left alone: `TickTimeline` re-asserts it every frame whether or not the
    // pose was re-run.
    edit::PoseRequest request;
    request.sequence = TimelineSequence(state);
    request.ms = timeline.ms;
    request.clock = edit::PoseRequest::Clock::Leave;
    edit::PoseActorAt(actor, request);
}

void EditService::ReplayTimelineEffects(DocumentState& state, model::Actor& actor) {
    edit::EditSession& session = *state.edit;
    const edit::TimelineState& timeline = session.Timeline();
    TimelineEffects& effects = state.timelineEffects;
    // An edit moves what the effects ride as much as the playhead does.
    const bool moving = effects.seenMs != timeline.ms || effects.seenGeneration != session.Generation();
    effects.seenMs = timeline.ms;
    effects.seenGeneration = session.Generation();
    const bool same = effects.actor == actor.handle && effects.clip == timeline.clip &&
                      effects.generation == session.Generation();
    if (same && effects.ms == timeline.ms && !effects.dropped)
        return;
    const wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    const auto settle = [&] {
        effects.actor = actor.handle;
        effects.clip = timeline.clip;
        effects.ms = timeline.ms;
        effects.generation = session.Generation();
        effects.dropped = false;
    };
    // What one particle or trail edge lives: nothing older is on screen at the
    // playhead, so no more than that is replayed.
    const wem::NodeTree& tree = document.models[model].nodes;
    f32 life = 0.0f;
    for (const u32 node : edit::EffectNodes(document, model, session.DrawnProfile()))
        life = std::max(life, edit::EffectLifespan(tree.nodes[node], kTimelineEffectLookback));
    const i32 sequence = TimelineSequence(state);
    const std::vector<SequenceInfo> seqs = actor.animation.Sequences();
    // A model with no effect has nothing to replay, and a global loop's
    // timeline leaves the actor's own sequence where it was.
    if (life <= 0.0f || sequence < 0 || sequence >= static_cast<i32>(seqs.size())) {
        settle();
        return;
    }
    const SequenceInfo& seq = seqs[static_cast<usize>(sequence)];
    const i32 duration = std::max(seq.endMs - seq.startMs, 0);
    const i32 now = std::min(static_cast<i32>(timeline.ms), duration);
    const i32 window = static_cast<i32>(std::ceil(std::min(life, kTimelineEffectLookback) * 1000.0f));
    const bool loops = duration > 0 && (actor.ignoreNonLooping || !seq.nonLooping);
    // A scrub onward continues what is there. Anything else starts over a
    // lifetime back — round the loop where the animation repeats, since the
    // game arrives at this moment with the last pass's particles in the air.
    const bool onward = same && !effects.dropped && effects.ms < timeline.ms &&
                        static_cast<i32>(timeline.ms - effects.ms) <= window;
    const renderer::SceneId id = documents_.ActiveScene();
    if (!onward && effects.replayMs > kTimelineEffectBudgetMs && moving) {
        // Past the budget the replay waits for the playhead to rest (§3.11),
        // and nothing of the moment it left is shown meanwhile.
        if (!effects.dropped) {
            service_.SetActiveScene(id);
            service_.DropTransientEffects();
            effects.dropped = true;
        }
        return;
    }
    i32 from = onward ? static_cast<i32>(effects.ms) : now - window;
    i32 span = now - from;
    if (from < 0 && loops) {
        from = ((from % duration) + duration) % duration;
    } else if (from < 0) {
        from = 0;
        span = now;
    }

    const auto started = std::chrono::steady_clock::now();
    renderer::SceneManager& scene = service_.SceneAt(id);
    service_.SetActiveScene(id);
    if (!onward)
        service_.DropTransientEffects();
    edit::PoseRequest request;
    request.sequence = sequence;
    request.ms = static_cast<u32>(from);
    request.clock = edit::PoseRequest::Clock::Leave;
    edit::PoseActorAt(actor, request);
    // A play from there: what sits on it is still to come.
    actor.events.PlayFrom(actor.animation.TimeMs());

    // The scene plays for the replay alone, and only this actor's clock runs.
    const PlaybackState wasState = scene.GetPlaybackState();
    const f32 wasScale = scene.GetTimeScale();
    std::vector<std::pair<u32, f32>> speeds;
    for (auto& [handle, other] : scene.Actors().All()) {
        if (other->role != model::ActorRole::Unit)
            continue;
        speeds.emplace_back(handle, other->playbackSpeed);
        other->playbackSpeed = other.get() == &actor ? 1.0f : 0.0f;
    }
    scene.SetPlaybackState(PlaybackState::Playing);
    scene.SetTimeScale(1.0f);

    // Fixed steps, as the stage takes them (effect_clock.h), the last one cut
    // to land on the playhead.
    std::vector<i32> steps;
    for (i32 left = span; left > 0;) {
        steps.push_back(std::min(edit::EffectStepMs(kTimelineEffectRate, steps.size()), left));
        left -= steps.back();
    }
    // The pose feed's bones for each step, where the actor's own tracks are
    // not what the timeline shows — keys it has not been rebuilt with, a
    // constraint, a mix — so a trail follows them. Otherwise it plays its own,
    // which is the same motion and the cheaper replay.
    const std::vector<wem::PoseStage>& stages = document.models[model].poseStages;
    const bool own = !session.Stale() && session.Generation() == state.builtGeneration && timeline.extra.empty() &&
                     std::none_of(stages.begin(), stages.end(), [](const wem::PoseStage& s) { return s.enabled; });
    const bool feeds = !own && !timeline.gamePreview && session.Numbering() == state.drawn->NodeNumbering();
    if (own)
        actor.hostOverrides.clear();
    const std::vector<i32> targets = feeds ? state.drawn->Targets(actor) : std::vector<i32>{};
    i32 elapsed = 0;
    renderer::RenderService::AdvanceOptions options;
    options.silent = true;
    options.beforeStep = [&](usize step) {
        elapsed += steps[step];
        const i32 at = loops ? (from + elapsed) % duration : std::min(from + elapsed, duration);
        // The global loops pinned to the moment, as the paused playhead pins them.
        actor.globalClockMs = at;
        if (!feeds)
            return;
        edit::PoseTime when{timeline.clip, static_cast<u32>(at), at};
        const wem::Mix mix = edit::TimelineMix(document, model, timeline, when.ms, when.globalMs);
        if (!timeline.extra.empty())
            when.mix = &mix;
        actor.hostOverrides =
            state.drawn->PoseOverrides(document, model, edit::PoseNodes(document, model, when), targets);
    };
    service_.AdvanceScene(id, steps, options);

    scene.SetPlaybackState(wasState);
    scene.SetTimeScale(wasScale);
    for (const auto& [handle, speed] : speeds)
        if (model::Actor* other = scene.Actors().Find(handle))
            other->playbackSpeed = speed;
    service_.SetActiveScene(id);
    // Exactly the playhead again, which the steps only arrive near on a wrap.
    actor.globalClockMs = static_cast<i32>(timeline.ms);
    PoseAtPlayhead(state, actor);
    settle();
    if (!onward)
        effects.replayMs = static_cast<f32>(edit::WorkSeconds(started) * 1000.0);
}

void EditService::SetGamePreview(bool on) {
    Document* doc = documents_.Active();
    edit::EditSession* session = doc ? doc->state.edit.get() : nullptr;
    if (!session || session->Timeline().gamePreview == on)
        return;
    session->Settle();
    session->Timeline().gamePreview = on;
    RebuildActor(*doc, /*forced=*/true);
}

void EditService::TickTimeline(DocumentState& state, model::Actor& actor) {
    edit::EditSession& session = *state.edit;
    edit::TimelineState& timeline = session.Timeline();
    const wem::Document& document = session.Document();
    // Re-asserted per frame, as the rest pose is: every rebuild stamps the
    // persisted policy onto the new actor (§4.5).
    actor.ignoreNonLooping = timeline.loop;
    if (!edit::IsModelClip(document, session.ModelIndex(), timeline.clip))
        ResolveTimelineClip(state);
    if (!edit::IsModelClip(document, session.ModelIndex(), timeline.clip)) {
        actor.globalClockMs = 0;
        actor.globalClockHoldsEnd = false;
        return;
    }
    const wem::Clip& clip = document.clips[timeline.clip];
    const u32 duration = edit::ClipMs(clip);

    if (!playback_.IsPaused()) {
        // Playing: the global loops run on the scene clock and the playhead
        // follows the play (§4.5).
        actor.globalClockMs.reset();
        actor.globalClockHoldsEnd = false;
        state.timelinePose = {};
        // The play simulates them as it goes: a stop keeps what it left.
        TimelineEffects& effects = state.timelineEffects;
        effects.actor = actor.handle;
        effects.clip = timeline.clip;
        effects.generation = session.Generation();
        effects.dropped = false;
        const auto follow = [&] { effects.ms = effects.seenMs = timeline.ms; };
        const bool ranged = edit::HasRange(timeline) && timeline.rangeTo <= duration;
        if (edit::IsGlobalLoop(clip)) {
            const i32 now = service_.Scene().GetAnimationTime() - actor.animation.BirthTimeMs();
            if (ranged) {
                // A loop's own count, wrapped onto the range, pins the clock.
                timeline.ms = edit::RangedLoopMs(now, timeline.rangeFrom, timeline.rangeTo);
                actor.globalClockMs = static_cast<i32>(timeline.ms);
            } else {
                timeline.ms = duration > 0 ? static_cast<u32>(std::max(now, 0)) % duration : 0;
            }
            follow();
            return;
        }
        const i32 sequence = TimelineSequence(state);
        const std::vector<SequenceInfo> seqs = actor.animation.Sequences();
        if (sequence >= 0 && sequence < static_cast<i32>(seqs.size())) {
            const i32 frame = actor.animation.TimeMs() - seqs[static_cast<usize>(sequence)].startMs;
            timeline.ms = std::min(static_cast<u32>(std::max(frame, 0)), duration);
        }
        if (ranged) {
            // Out of the range: back to its start, or, with Loop off, held at
            // its end and stopped (T1).
            const edit::RangedStep step =
                edit::RangedPlayhead(timeline.ms, timeline.rangeFrom, timeline.rangeTo, timeline.loop);
            timeline.ms = step.ms;
            if (step.stop) {
                playback_.SetPaused(true);
                state.timelinePose = {};
            } else if (step.seek) {
                PoseAtPlayhead(state, actor);
                actor.events.PlayFrom(actor.animation.TimeMs());
            }
        }
        follow();
        return;
    }

    // Paused: every global loop is pinned to the playhead, so a moment on the
    // timeline is one picture however long the scene has run (§4.1).
    timeline.ms = std::min(timeline.ms, duration);
    actor.globalClockMs = static_cast<i32>(timeline.ms);
    // A loop's own timeline ends on its last frame: the game's wrap would show
    // the first there, and a key on the end could not be seen or dragged.
    actor.globalClockHoldsEnd = edit::IsGlobalLoop(clip);
    const TimelinePose& posed = state.timelinePose;
    if (posed.actor != actor.handle || posed.clip != timeline.clip || posed.ms != timeline.ms)
        PoseAtPlayhead(state, actor);
    ReplayTimelineEffects(state, actor);
}

void EditService::ApplyTimelineSpeed(const Document* doc) {
    const f32 want = doc && doc->state.edit && TimelinePlaying() ? doc->state.edit->Timeline().speed : 1.0f;
    if (want == timelineScale_)
        return;
    service_.Scene().SetTimeScale(want);
    timelineScale_ = want;
}

} // namespace whiteout::flakes
