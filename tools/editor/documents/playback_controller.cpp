#include "documents/playback_controller.h"

#include "app/viewer_tuning.h"
#include "documents/document_manager.h"
#include "documents/repose_state.h"
#include "renderer/animation/clip_playlist.h"
#include "renderer/camera.h"
#include "renderer/effects/splat_service.h"
#include "renderer/model/corn_effect_source.h"
#include "renderer/model/model_instance.h"
#include "renderer/model/model_template.h"
#include "renderer/render_pipeline.h"
#include "renderer/render_service.h"
#include "renderer/scene_manager.h"
#include "string_util.h"
#include "thumbnail_framing.h"

#include <algorithm>
#include <iterator>
#include <string_view>
#include <utility>

namespace whiteout::flakes {

namespace model = renderer::model;
using renderer::Camera;

namespace {

// The main view's: the scene fills the window, under the panels.
f32 ViewAspect(const renderer::RenderService& service) {
    const f32 height = static_cast<f32>(service.Pipeline().Height());
    return height > 0.0f ? static_cast<f32>(service.Pipeline().Width()) / height : 1.0f;
}

} // namespace

PlaybackController::PlaybackController(renderer::RenderService& service, DocumentManager& documents)
    : service_(service), documents_(documents) {}

DocumentState& PlaybackController::State() {
    return documents_.ActiveState();
}

const DocumentState& PlaybackController::State() const {
    return documents_.ActiveState();
}

model::Actor* PlaybackController::FocusActor() const {
    return service_.Scene().Actors().Find(State().focusActor);
}

// ---- Transport ------------------------------------------------------------------
//
// On the ACTIVE document's scene, so each tab holds its own pause.

bool PlaybackController::IsPaused() const {
    return service_.SceneAt(documents_.ActiveScene()).IsPaused();
}

void PlaybackController::SetPaused(bool paused) {
    service_.SceneAt(documents_.ActiveScene())
        .SetPlaybackState(paused ? PlaybackState::Paused : PlaybackState::Playing);
}

void PlaybackController::RestartPlayback() {
    // RewindScene and the effect services it restarts resolve through the ACTIVE
    // scene, so publish this document's before asking.
    const renderer::SceneId scene = documents_.ActiveScene();
    service_.SetActiveScene(scene);
    service_.RewindScene();
    service_.SceneAt(scene).SetPlaybackState(PlaybackState::Playing);

    DocumentState& state = State();
    // The parent-clock delta is measured against this stamp; the pre-rewind
    // (larger) value would report one negative frame.
    state.lastParentTimeMs = 0;

    // Walk drift is an offset this host pushed the actor along by, not scene
    // state the rewind touches, so take it back off.
    if (state.walkDrift.accumulated != 0.0f) {
        if (auto* hero = FocusActor())
            hero->worldTransform.data[3][0] -= state.walkDrift.accumulated;
        Camera& cam = service_.SceneAt(scene).Camera();
        const auto t = cam.GetTarget();
        cam.SetTarget(t.x - state.walkDrift.accumulated, t.y, t.z);
        state.walkDrift.accumulated = 0.0f;
    }
    // One that ran out while its loop was off starts over with the rest.
    for (usize i = 0; i < state.tracks.size(); ++i)
        SetTrack(i, AnimTrackInfo(state.tracks[i].info));
}

// ---- Sequences ------------------------------------------------------------------

const std::vector<SequenceInfo>& PlaybackController::Sequences() const {
    return State().sequences;
}

const std::vector<std::string>& PlaybackController::SequenceNames() const {
    return State().sequenceNames;
}

i32 PlaybackController::ActiveSequence() const {
    const model::Actor* focus = FocusActor();
    return focus ? focus->animation.ActiveSequenceIndex() : 0;
}

void PlaybackController::SelectSequence(i32 index) {
    model::Actor* focus = FocusActor();
    if (!focus)
        return;
    const i32 previous = focus->animation.ActiveSequenceIndex();
    // The format blends a switch over the actor clock, which a pause stops: a
    // blend begun now would hold the old pose until playback resumed.
    if (IsPaused())
        focus->animation.CutToSequenceIndex(index);
    else
        focus->animation.SetActiveSequenceIndex(index);
    if (index == previous || index < 0 || index >= static_cast<i32>(SequenceNames().size()))
        return;
    FollowShotCamera(index);
    const std::string& name = SequenceNames()[static_cast<usize>(index)];
    const bool keepSplats = std::any_of(std::begin(tuning::kSplatKeepingSequenceTokens),
                                        std::end(tuning::kSplatKeepingSequenceTokens),
                                        [&](std::string_view t) { return name.find(t) != std::string::npos; });
    if (!keepSplats)
        service_.Splats().Clear();
}

void PlaybackController::RefreshSequences(DocumentState& state, model::Actor* hero, bool resetSelection) {
    if (!hero)
        return;
    state.sequences = hero->animation.Sequences();
    state.sequenceNames.clear();
    state.sequenceNames.reserve(state.sequences.size());
    for (const SequenceInfo& s : state.sequences)
        state.sequenceNames.push_back(s.name);

    if (resetSelection) {
        state.tracks.clear();
        state.silencedGlobals.clear();
    } else {
        ReassertTracks();
        PublishGlobalLoops();
    }

    if (state.sequences.empty())
        return;
    const i32 count = static_cast<i32>(state.sequences.size());
    const i32 current = hero->animation.ActiveSequenceIndex();
    if (resetSelection || current < 0 || current >= count) {
        // The one the model stands in, where the source names one.
        const auto& source = hero->animation.Source();
        const i32 rest = source ? source->RestSequence() : -1;
        hero->animation.CutToSequenceIndex(rest >= 0 && rest < count ? rest : 0);
    }
}

// ---- Layered plays --------------------------------------------------------------

const std::vector<AnimTrack>& PlaybackController::Tracks() const {
    return State().tracks;
}

bool PlaybackController::AddTrack() {
    model::Actor* hero = FocusActor();
    if (!hero || !hero->animation.HasSource())
        return false;
    DocumentState& state = State();
    AnimTrackInfo info;
    info.sequence = hero->animation.ActiveSequenceIndex();
    if (info.sequence < 0 || info.sequence >= static_cast<i32>(state.sequences.size()))
        info.sequence = 0;
    state.tracks.push_back({info, 0});
    SetTrack(state.tracks.size() - 1, info);
    return true;
}

void PlaybackController::SetTrack(usize index, const AnimTrackInfo& info) {
    DocumentState& state = State();
    if (index >= state.tracks.size())
        return;
    model::Actor* hero = FocusActor();
    if (!hero || !hero->animation.HasSource())
        return;
    auto& playlist = hero->animation.Playlist();
    AnimTrack& track = state.tracks[index];
    const AnimTrackInfo prev = track.info;
    track.info = info;

    const bool restart = prev.sequence != info.sequence || prev.subtrack != info.subtrack || track.handle == 0;
    if (!restart && playlist.Retune(track.handle, info.weight, info.speed, info.loop))
        return;

    // The animation itself changed, or the play is gone (it ran out, or a Bind
    // rebuilt the stack). Replace it outright.
    if (track.handle != 0)
        playlist.Stop(track.handle, 0, hero->cursor.actorTimeMs);
    renderer::animation::PlayDesc d;
    d.sequence = info.sequence;
    d.subtrack = info.subtrack.value_or(-1);
    d.weight = info.weight;
    d.speed = info.speed;
    d.loop = info.loop;
    // Persistent, like every host-started play: the covered-play cull exists to
    // drop what a sequence switch buried, and a track added by hand is not that.
    // It also keeps the dropdown working — the playlist treats a stack of
    // persistent plays as an empty foreground.
    d.persistent = true;
    track.handle = playlist.Play(d, hero->cursor.actorTimeMs);
}

void PlaybackController::RemoveTrack(usize index) {
    DocumentState& state = State();
    if (index >= state.tracks.size())
        return;
    if (model::Actor* hero = FocusActor(); hero && hero->animation.HasSource())
        hero->animation.Playlist().Stop(state.tracks[index].handle, 0, hero->cursor.actorTimeMs);
    state.tracks.erase(state.tracks.begin() + static_cast<std::ptrdiff_t>(index));
}

std::vector<PlaybackController::LivePlay> PlaybackController::LivePlays() const {
    std::vector<LivePlay> out;
    const model::Actor* hero = FocusActor();
    const DocumentState& state = State();
    if (!hero || !hero->animation.HasSource() || state.sequences.empty())
        return out;
    const i32 count = static_cast<i32>(state.sequences.size());
    for (const auto& p : hero->animation.Playlist().LivePlays()) {
        LivePlay play;
        play.sequence = ((p.sequence % count) + count) % count;
        if (p.subtrack >= 0)
            play.subtrack = p.subtrack;
        play.timeMs = p.frameMs - state.sequences[static_cast<usize>(play.sequence)].startMs;
        play.weight = p.weight;
        const auto track = std::find_if(state.tracks.begin(), state.tracks.end(),
                                        [&](const AnimTrack& t) { return t.handle == p.handle; });
        if (track != state.tracks.end()) {
            play.owner = LivePlay::Owner::Track;
            play.index = static_cast<usize>(track - state.tracks.begin());
        } else if (p.global) {
            play.owner = LivePlay::Owner::GlobalLoop;
            play.index = static_cast<usize>(play.sequence);
        } else if (!p.primary) {
            play.owner = LivePlay::Owner::Leaving;
        }
        out.push_back(play);
    }
    return out;
}

void PlaybackController::SeekPlay(LivePlay::Owner owner, usize index, i32 timeMs) {
    model::Actor* hero = FocusActor();
    const DocumentState& state = State();
    if (!hero || !hero->animation.HasSource() || state.sequences.empty())
        return;
    auto& playlist = hero->animation.Playlist();
    const i32 count = static_cast<i32>(state.sequences.size());
    const auto live = [&]() -> std::optional<renderer::animation::ClipPlaylist::LivePlay> {
        for (const auto& p : playlist.LivePlays()) {
            const bool same = owner == LivePlay::Owner::Main ? p.primary
                              : owner == LivePlay::Owner::Track
                                  ? index < state.tracks.size() && p.handle == state.tracks[index].handle
                                  : p.global && p.sequence == static_cast<i32>(index);
            if (same)
                return p;
        }
        return std::nullopt;
    };
    auto play = live();
    if (!play) {
        if (owner == LivePlay::Owner::Track)
            ReplayTrack(index);
        else if (owner == LivePlay::Owner::Main)
            RestartPlayback(); // the playlist brings it back on its next step
        play = live();
        if (!play)
            return;
    }
    const SequenceInfo& seq = state.sequences[static_cast<usize>(((play->sequence % count) + count) % count)];
    playlist.Seek(play->handle, std::clamp(seq.startMs + timeMs, seq.startMs, std::max(seq.startMs, seq.endMs)),
                  hero->cursor.actorTimeMs, state.sequences);
}

void PlaybackController::ReplayTrack(usize index) {
    DocumentState& state = State();
    if (index >= state.tracks.size())
        return;
    AnimTrack& track = state.tracks[index];
    if (model::Actor* hero = FocusActor(); hero && hero->animation.HasSource())
        hero->animation.Playlist().Stop(track.handle, 0, hero->cursor.actorTimeMs);
    track.handle = 0;
    SetTrack(index, AnimTrackInfo(track.info));
}

void PlaybackController::ReassertTracks() {
    DocumentState& state = State();
    for (AnimTrack& t : state.tracks)
        t.handle = 0; // forces SetTrack down its restart path
    for (usize i = 0; i < state.tracks.size(); ++i)
        SetTrack(i, AnimTrackInfo(state.tracks[i].info));
}

// ---- Global loops ---------------------------------------------------------------
//
// Sequences the model plays by itself, forever, over everything else —
// StarCraft II's `GLstand` / `GLbirth`. On by default because the engine does;
// switchable because a viewer is also for looking at one thing at a time.

std::vector<PlaybackController::GlobalLoop> PlaybackController::GlobalLoops() const {
    const DocumentState& state = State();
    std::vector<GlobalLoop> out;
    for (usize i = 0; i < state.sequences.size(); ++i) {
        if (!state.sequences[i].alwaysPlays)
            continue;
        const i32 seq = static_cast<i32>(i);
        const bool silenced = std::find(state.silencedGlobals.begin(), state.silencedGlobals.end(), seq) !=
                              state.silencedGlobals.end();
        out.push_back({seq, state.sequenceNames[i], !silenced});
    }
    return out;
}

void PlaybackController::SetGlobalLoopEnabled(i32 sequence, bool on) {
    auto& silenced = State().silencedGlobals;
    const auto it = std::find(silenced.begin(), silenced.end(), sequence);
    if (on == (it == silenced.end()))
        return;
    if (on)
        silenced.erase(it);
    else
        silenced.push_back(sequence);
    PublishGlobalLoops();
}

void PlaybackController::PublishGlobalLoops() {
    model::Actor* hero = FocusActor();
    if (!hero || !hero->animation.HasSource())
        return;
    // The whole set every time rather than a stop on one play: the playlist owns
    // the global plays and reconciles against this list, so a subset is the only
    // way to keep it from restarting the silenced one — and reconciling keeps
    // the survivors' clocks.
    const DocumentState& state = State();
    std::vector<i32> live;
    for (usize i = 0; i < state.sequences.size(); ++i) {
        if (!state.sequences[i].alwaysPlays)
            continue;
        const i32 seq = static_cast<i32>(i);
        if (std::find(state.silencedGlobals.begin(), state.silencedGlobals.end(), seq) ==
            state.silencedGlobals.end())
            live.push_back(seq);
    }
    hero->animation.Playlist().SetGlobalSequences(std::move(live));
}

// ---- Camera presets -------------------------------------------------------------

const std::vector<CameraPreset>& PlaybackController::CameraPresets() const {
    return State().camera.presets;
}

std::optional<i32> PlaybackController::ActiveCameraPreset() const {
    return State().camera.active;
}

bool PlaybackController::CameraLocked() const {
    return State().camera.locked;
}

namespace {

// The focus actor's time, the active sequence's range it is sampled against
// (open-ended when it has none), and the clock its global sequences run on,
// the frame ticker's for a top-level actor.
CameraPresetClock PresetClockOf(const model::Actor* focus, const std::vector<SequenceInfo>& sequences,
                                i32 sceneTimeMs) {
    CameraPresetClock clock;
    const i32 seqIdx = focus ? focus->animation.ActiveSequenceIndex() : 0;
    if (seqIdx >= 0 && seqIdx < static_cast<i32>(sequences.size())) {
        clock.seqStart = sequences[static_cast<usize>(seqIdx)].startMs;
        clock.seqEnd = sequences[static_cast<usize>(seqIdx)].endMs;
    }
    if (clock.seqStart == 0 && clock.seqEnd == 0)
        clock.seqEnd = tuning::kOpenEndedSequenceEndMs;
    clock.timeMs = focus ? focus->animation.TimeMs() : sceneTimeMs;
    if (focus)
        clock.globalTimeMs =
            focus->globalClockMs ? *focus->globalClockMs : sceneTimeMs - focus->animation.BirthTimeMs();
    return clock;
}

// Preset @p index as the frame drawn last posed it, for a model whose cameras
// ride its bones; null for one whose cameras are keyed on their own.
const FrameState::CameraPose* PosedCamera(const model::Actor* focus, const std::vector<CameraPreset>& presets,
                                          usize index) {
    if (!focus || focus->render.cameraPoses.size() != presets.size())
        return nullptr;
    return &focus->render.cameraPoses[index];
}

// Where an animated preset puts the camera at @p clock.
void SamplePresetPose(const CameraPreset& preset, const FrameState::CameraPose* posed,
                      const CameraPresetClock& clock, Vector3f& pos, Vector3f& target, f32& roll) {
    if (posed) {
        pos = posed->eye;
        target = posed->eye + posed->forward * preset.distance;
        roll = posed->roll;
        return;
    }
    pos = preset.position;
    target = preset.target;
    roll = preset.staticRoll;
    if (preset.animator)
        preset.animator(pos, target, roll, clock);
}

// The preset's visibility and depth of field at @p clock; one without a lens
// is always visible and leaves depth of field to the settings.
CameraPresetLens SamplePresetLens(const CameraPreset& preset, const CameraPresetClock& clock) {
    CameraPresetLens lens;
    if (preset.lensAnimator)
        preset.lensAnimator(lens, clock);
    return lens;
}

void ApplyPresetLens(Camera& cam, const CameraPreset& preset, const FrameState::CameraPose* posed,
                     const CameraPresetLens& lens) {
    if (posed) {
        cam.ClearDepthOfField();
        tools::ApplyPosedLens(cam, *posed);
        return;
    }
    if (preset.lensAnimator)
        cam.SetDepthOfField(lens.focusDistance, lens.focusScale);
    else
        cam.ClearDepthOfField();
}

} // namespace

void PlaybackController::ActivateCameraPreset(std::optional<i32> index) {
    CameraPresetState& camera = State().camera;
    auto& cam = service_.Scene().Camera();

    if (!index || *index < 0 || *index >= static_cast<i32>(camera.presets.size())) {
        // The free camera takes over where the model camera was looking, as a
        // perspective view does in Max: a scene opened through its own camera
        // is explored from there, not from the orbit it had before.
        const bool fromPreset = cam.GetMode() == Camera::Mode::Direct;
        const Vector3f eye = cam.GetSource();
        const Vector3f target = cam.GetTarget();
        camera.active.reset();
        camera.locked = false;
        cam.SetOrbitalMode();
        if (fromPreset)
            cam.SetOrbitFromPose(eye, target);
        cam.SetFovDiagonal(Camera::kDefaultFovDiagonal);
        tools::FitOrbitClip(cam);
        return;
    }

    camera.active = *index;
    const CameraPreset& preset = camera.presets[static_cast<usize>(*index)];
    // Every preset, not only a live one: a direct pose ignores the orbit, so a
    // drag would move the free camera unseen and the view would jump on the
    // way back to it.
    camera.locked = true;

    Vector3f pos;
    Vector3f tgt;
    f32 roll = 0.0f;
    const CameraPresetClock clock =
        PresetClockOf(FocusActor(), State().sequences, service_.Scene().GetAnimationTime());
    const FrameState::CameraPose* posed =
        PosedCamera(FocusActor(), camera.presets, static_cast<usize>(*index));
    SamplePresetPose(preset, posed, clock, pos, tgt, roll);
    cam.SetDirectPose(pos, tgt, roll);
    cam.SetFovDiagonal(preset.fovDiagonal > tuning::kPresetFovUnset ? preset.fovDiagonal
                                                                   : Camera::kDefaultFovDiagonal);
    if (preset.fovVertical > 0.0f)
        cam.SetFovVertical(preset.fovVertical);
    cam.SetClip(preset.zNear, preset.zFar);
    ApplyPresetLens(cam, preset, posed, SamplePresetLens(preset, clock));
}

namespace {

std::optional<i32> PresetNamed(const std::vector<CameraPreset>& presets, std::string_view name) {
    if (name.empty())
        return std::nullopt;
    for (usize i = 0; i < presets.size(); ++i)
        if (presets[i].name == name)
            return static_cast<i32>(i);
    return std::nullopt;
}

} // namespace

void PlaybackController::FollowShotCamera(i32 sequence) {
    // A Warcraft III 3.0 cinematic plays shot i as sequence i seen through the
    // i-th `CAM_` camera (`MdlReadCameras` keeps only those when any exist).
    const CameraPresetState& camera = State().camera;
    if (!camera.active || *camera.active < 0 || *camera.active >= static_cast<i32>(camera.presets.size()))
        return;
    const auto isShot = [](const CameraPreset& preset) { return preset.name.find("CAM_") != std::string::npos; };
    if (!isShot(camera.presets[static_cast<usize>(*camera.active)]))
        return;
    i32 ordinal = 0;
    for (usize i = 0; i < camera.presets.size(); ++i) {
        if (!isShot(camera.presets[i]))
            continue;
        if (ordinal++ == sequence) {
            if (static_cast<i32>(i) != *camera.active)
                ActivateCameraPreset(static_cast<i32>(i));
            return;
        }
    }
}

void PlaybackController::StickToCamera(std::string name) {
    CameraPresetState& camera = State().camera;
    if (const std::optional<i32> found = PresetNamed(camera.presets, name)) {
        camera.pending.clear();
        ActivateCameraPreset(found);
        return;
    }
    camera.pending = std::move(name);
}

void PlaybackController::RefreshCameraPresets(model::Actor* hero) {
    if (!hero)
        return;
    // An actor spawned straight from a live source, as every rebuild from the
    // buffer is, has no template: the source itself lists the cameras.
    auto* source = dynamic_cast<model::IModelSource*>(hero->animation.Source().get());
    if (!hero->sourceTemplate && !source)
        return;
    CameraPresetState& camera = State().camera;
    const std::string previous = camera.active && *camera.active >= 0 &&
                                         *camera.active < static_cast<i32>(camera.presets.size())
                                     ? camera.presets[static_cast<usize>(*camera.active)].name
                                     : std::string();
    camera.presets = tools::ModelCameraPresets(hero);
    // A camera waiting for this rebuild wins; one it did not bring (an undo took
    // it back first) is not coming.
    std::optional<i32> next = PresetNamed(camera.presets, camera.pending);
    camera.pending.clear();
    if (!next)
        next = PresetNamed(camera.presets, previous);
    if (next || !previous.empty())
        ActivateCameraPreset(next);
}

std::optional<PlaybackController::CameraSample> PlaybackController::SampleCamera(std::string_view name) const {
    const DocumentState& state = State();
    const std::optional<i32> found = PresetNamed(state.camera.presets, name);
    if (!found)
        return std::nullopt;
    const CameraPreset& preset = state.camera.presets[static_cast<usize>(*found)];
    CameraSample sample;
    sample.restEye = preset.position;
    sample.restTarget = preset.target;
    SamplePresetPose(preset, PosedCamera(FocusActor(), state.camera.presets, static_cast<usize>(*found)),
                     PresetClockOf(FocusActor(), state.sequences, service_.Scene().GetAnimationTime()),
                     sample.eye, sample.target, sample.roll);
    return sample;
}

void PlaybackController::UpdateCameraPresetAnimator() {
    // The frame's own step takes the hold; a recording's steps after it are not held.
    const bool held = std::exchange(cameraPoseHeld_, false);
    const DocumentState& state = State();
    const auto& active = state.camera.active;
    if (!active || *active < 0 || *active >= static_cast<i32>(state.camera.presets.size()))
        return;
    const CameraPreset& preset = state.camera.presets[static_cast<usize>(*active)];
    const FrameState::CameraPose* posed =
        PosedCamera(FocusActor(), state.camera.presets, static_cast<usize>(*active));
    if (!posed && !preset.animator && !preset.lensAnimator)
        return;
    const CameraPresetClock clock =
        PresetClockOf(FocusActor(), state.sequences, service_.Scene().GetAnimationTime());
    const CameraPresetLens lens = SamplePresetLens(preset, clock);
    // The game stops updating a hidden camera (`AnimateCamera`): it holds
    // its last pose and focus until it shows again.
    if (!lens.visible)
        return;
    Camera& cam = service_.Scene().Camera();
    if ((posed || preset.animator) && !held) {
        Vector3f pos;
        Vector3f tgt;
        f32 roll = 0.0f;
        SamplePresetPose(preset, posed, clock, pos, tgt, roll);
        cam.SetDirectPose(pos, tgt, roll);
    }
    ApplyPresetLens(cam, preset, posed, lens);
}

// ---- Host policy ----------------------------------------------------------------

void PlaybackController::SetLoopNonLooping(bool on) {
    loopNonLooping_ = on;
    for (auto& [h, mi] : service_.Scene().Actors().All()) {
        if (mi->IsChild())
            continue;
        mi->ignoreNonLooping = on;
    }
}

// ---- Load -----------------------------------------------------------------------

void PlaybackController::OnModelLoaded(DocumentState& state, model::Actor* hero,
                                       const std::filesystem::path& path) {
    if (!hero)
        return;
    state.focusActor = hero->handle;
    hero->ignoreNonLooping = loopNonLooping_;

    RefreshSequences(state, hero, /*resetSelection*/ true);
    // On the stand, whatever plays first: the pose the model is known by.
    tools::FrameCameraToModel(service_.Scene().Camera(), hero, ViewAspect(service_),
                              {.sequence = tools::PickStandSequenceIndex(hero)});

    state.camera = {};
    state.camera.presets = tools::ModelCameraPresets(hero);
    state.walkDrift = {};
    state.hiddenGeosets.clear();
    state.frozenGeosets.clear();
    state.seeThroughGeosets.clear();
    state.modelPath = path;
}

void PlaybackController::OnModelRestyled(model::Actor* hero, std::span<const i32> geosets) {
    if (!hero)
        return;
    DocumentState& state = State();
    state.focusActor = hero->handle;
    const std::vector<std::string> before = std::move(state.sequenceNames);
    state.sequences = hero->animation.Sequences();
    state.sequenceNames.clear();
    for (const SequenceInfo& s : state.sequences)
        state.sequenceNames.push_back(s.name);
    if (state.sequenceNames != before) {
        // -1 for one the new list does not have.
        const auto moved = [&](i32 was) {
            if (was < 0 || was >= static_cast<i32>(before.size()))
                return -1;
            const auto it = std::find(state.sequenceNames.begin(), state.sequenceNames.end(),
                                      before[static_cast<usize>(was)]);
            return it == state.sequenceNames.end() ? -1 : static_cast<i32>(it - state.sequenceNames.begin());
        };
        for (AnimTrack& track : state.tracks) {
            track.info.sequence = moved(track.info.sequence);
            track.handle = 0;
        }
        std::erase_if(state.tracks, [](const AnimTrack& t) { return t.info.sequence < 0; });
        for (i32& s : state.silencedGlobals)
            s = moved(s);
        std::erase(state.silencedGlobals, -1);
        // A walk still walks from where its drift had come; any other clip
        // takes the drift back, as a switch does.
        state.walkDrift.prevSequence = moved(state.walkDrift.prevSequence);
        ReassertTracks();
        PublishGlobalLoops();
    }
    RefreshCameraPresets(hero);

    for (std::vector<i32>* list : {&state.hiddenGeosets, &state.frozenGeosets, &state.seeThroughGeosets}) {
        for (i32& g : *list)
            g = g >= 0 && static_cast<usize>(g) < geosets.size() ? geosets[static_cast<usize>(g)] : -1;
        std::erase(*list, -1);
        std::sort(list->begin(), list->end());
    }
}

void PlaybackController::PublishHiddenGeosets() {
    const DocumentState& state = State();
    service_.SetGeosetsSeeThrough(state.focusActor, state.seeThroughGeosets);
    // Armed, the pose is judged on the figure, not on the gore a decay lays
    // round its feet (EDIT_MODE_REPOSING_DESIGN.md Q7). The user's own list is
    // never written: the union is what is drawn.
    const bool armed = state.mode == ViewerMode::Edit && state.workspace == Workspace::Nodes && state.repose->open;
    if (!armed || state.unseenAtStand.empty()) {
        service_.SetGeosetsViewHidden(state.focusActor, state.hiddenGeosets);
        return;
    }
    std::vector<i32> hidden = state.hiddenGeosets;
    hidden.insert(hidden.end(), state.unseenAtStand.begin(), state.unseenAtStand.end());
    std::sort(hidden.begin(), hidden.end());
    hidden.erase(std::unique(hidden.begin(), hidden.end()), hidden.end());
    service_.SetGeosetsViewHidden(state.focusActor, hidden);
}

void PlaybackController::OnEffectLoaded(DocumentState& state, model::Actor* hero) {
    if (!hero)
        return;
    state.focusActor = hero->handle;
    hero->ignoreNonLooping = loopNonLooping_;

    // The source exposes one placeholder "Effect" sequence; mirrored like a
    // model's so the sequence picker stays consistent.
    state.sequences = hero->animation.Sequences();
    state.sequenceNames.clear();
    for (const SequenceInfo& s : state.sequences)
        state.sequenceNames.push_back(s.name);
    if (!state.sequences.empty())
        hero->animation.CutToSequenceIndex(0);

    // No mesh bounds, and the PopcornFX extents are unknown until the sim has
    // run a few frames: a provisional pose now, the real framing once the cloud
    // develops (AdvanceEffectReframe).
    auto& cam = service_.Scene().Camera();
    cam.SetOrbitalMode();
    cam.SetTarget(Vector3f{0.0f, 0.0f, 0.0f});
    cam.SetYaw(Camera::kDefaultYaw - tuning::kEffectPreviewYawOffset);
    cam.SetPitch(tuning::kEffectPreviewPitch);
    // The last model's limits leave with it.
    cam.SetSubjectRadius(0.0f);
    cam.SetMaxDistance(Camera::kMaxDistance);
    cam.SetMinDistance(Camera::kMinDistance);
    cam.SetDistance(tuning::kEffectPreviewDistance);
    cam.SetFovDiagonal(Camera::kDefaultFovDiagonal);
    cam.SetClip(Camera::kDefaultNearZ, Camera::kDefaultFarZ);
    state.effectReframeTicks = 0;

    // Effects carry no camera presets.
    state.camera = {};
    state.walkDrift = {};
}

void PlaybackController::FrameFocusActor(bool keepView) {
    model::Actor* hero = FocusActor();
    if (!hero)
        return;
    ActivateCameraPreset(std::nullopt);
    Camera& cam = service_.Scene().Camera();
    // An effect has no box until its cloud exists, and then it is the cloud's.
    if (dynamic_cast<const model::CornEffectSource*>(hero->animation.Source().get())) {
        if (!keepView) {
            cam.SetYaw(Camera::kDefaultYaw - tuning::kEffectPreviewYawOffset);
            cam.SetPitch(tuning::kEffectPreviewPitch);
        }
        tools::FrameCameraToEffect(service_, cam, hero->handle);
        return;
    }
    tools::FrameCameraToModel(cam, hero, ViewAspect(service_), {.keepView = keepView});
}

// ---- Frame stages ---------------------------------------------------------------

void PlaybackController::AdvanceWalkDrift(f32 dt) {
    auto* hero = FocusActor();
    auto& scene = service_.Scene();
    if (!hero || scene.Camera().GetMode() != Camera::Mode::Orbital)
        return;
    DocumentState& state = State();
    const i32 idx = hero->animation.ActiveSequenceIndex();
    // A walk goes somewhere only where the model is watched play; a workspace
    // that works on it keeps it where its tools and the grid are.
    const bool drifts = state.mode != ViewerMode::Edit || state.workspace == Workspace::Preview;
    f32 delta = 0.0f;
    if (!drifts || idx != state.walkDrift.prevSequence) {
        delta = -state.walkDrift.accumulated;
        state.walkDrift.prevSequence = idx;
    } else if (idx >= 0 && idx < static_cast<i32>(state.sequences.size())) {
        const SequenceInfo& s = state.sequences[static_cast<usize>(idx)];
        if (tools::ContainsIgnoreCase(s.name, tuning::kWalkSequenceToken)) {
            const f32 speed = s.moveSpeed != 0.0f ? s.moveSpeed : tuning::kDefaultWalkSpeed;
            // The scene's dt, not the frame's: this drift IS the walk cycle moving
            // the model, so a pause stops it too. The unwind above stays on the raw
            // path — switching sequence while paused still snaps the model back.
            delta = speed * scene.EffectiveDt(dt);
        }
    }
    if (delta != 0.0f) {
        state.walkDrift.accumulated += delta;
        hero->worldTransform.data[3][0] += delta;
        const auto t = scene.Camera().GetTarget();
        scene.Camera().SetTarget(t.x + delta, t.y, t.z);
    }
}

f32 PlaybackController::ParentClockStep() {
    DocumentState& state = State();
    const i32 now = service_.Scene().GetAnimationTime();
    const i32 stepMs = std::clamp(now - state.lastParentTimeMs, 0, tuning::kMaxParentClockStepMs);
    state.lastParentTimeMs = now;
    return static_cast<f32>(stepMs) / 1000.0f;
}

void PlaybackController::AdvanceEffectReframe() {
    // A short warm-up so the bounds reflect the steady-state spread, then retry
    // until particles exist (some effects spawn on a delay), giving up after a
    // bounded window.
    auto& ticks = State().effectReframeTicks;
    if (!ticks)
        return;
    ++*ticks;
    if (*ticks < tuning::kEffectReframeWarmupTicks)
        return;
    if (tools::FrameCameraToEffect(service_, service_.Scene().Camera(), State().focusActor) ||
        *ticks >= tuning::kEffectReframeMaxTicks)
        ticks.reset();
}

} // namespace whiteout::flakes
