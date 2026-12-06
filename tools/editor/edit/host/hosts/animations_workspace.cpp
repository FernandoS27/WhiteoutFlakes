// Animations: the timeline (EDIT_MODE_ANIMATIONS_DESIGN.md), whose clip and playhead
// pose the actor.

#include "documents/playback_controller.h"
#include "edit/anim_clip_read.h"
#include "edit/anim_mix.h"
#include "edit/edit_session.h"
#include "edit/host/host_shared.h"
#include "edit/host/hosts/host_deps.h"
#include "edit/timeline_state.h"
#include "renderer/model/model_instance.h"

#include <whiteout/models/wem/anim/pose_stage.h>
#include <whiteout/models/wem/document.h>

#include <algorithm>
#include <memory>

namespace whiteout::flakes {

namespace {

namespace wem = ::whiteout::models::wem;

class Animations final : public WorkspaceHost {
public:
    explicit Animations(const HostDeps& deps)
        : WorkspaceHost(Workspace::Animations), playback_(deps.playback), timeline_(deps.timeline) {}

    /// The model stops at the playhead (§2.2): the transport is recorded as a
    /// resting workspace records it and paused, and `Tick` poses the actor.
    void Enter(HostFrame& frame) override {
        DocumentState& state = frame.state;
        state.restorePlaying = !playback_.IsPaused();
        playback_.SetPaused(true);
        timeline_.ResolveClip(state);
        state.timelinePose = {};
        state.timelineEffects = {};
        StampNodeMap(state);
    }

    void Leave(HostFrame& frame) override {
        DocumentState& state = frame.state;
        renderer::model::Actor* actor = frame.actor;
        if (actor) {
            actor->globalClockMs.reset();
            actor->globalClockHoldsEnd = false;
            actor->holdClothDeform = false;
            // The timeline's Loop was the actor's while the workspace was up; the
            // persisted policy is the user's, and every rebuild stamps it (§4.5).
            actor->ignoreNonLooping = playback_.LoopNonLooping();
        }
        state.timelinePose = {};
        if (state.edit)
            state.edit->Timeline().sequence = actor ? actor->animation.ActiveSequenceIndex() : -1;
        // Game preview is the timeline's: every other workspace poses the
        // document, and the rebuild puts it back on screen.
        if (state.edit && state.edit->Timeline().gamePreview) {
            state.edit->Timeline().gamePreview = false;
            state.edit->RequestRebuild();
        }
        if (state.restorePlaying)
            playback_.SetPaused(false);
    }

    void Tick(HostFrame& frame) override {
        timeline_.Tick(frame.state, *frame.actor);
    }

    /// Its cloth is held: a solver keeps stepping while the clock is paused (§2.2).
    ActorWants Wants(const HostFrame& frame) const override {
        ActorWants wants = WorkspaceHost::Wants(frame);
        wants.holdCloth = true;
        wants.nodes = true;
        return wants;
    }

    /// The timeline's clip at the playhead, and the mix beside it (§7.4).
    bool Feed(HostFrame& frame, PoseFeed& feed) override {
        const edit::EditSession& session = *frame.session;
        // Game preview plays the copy's own keys, on the timeline's clock.
        feed.timed = session.Timeline().gamePreview;
        if (!feed.posable)
            return true;
        const wem::Document& document = session.Document();
        const u32 model = session.ModelIndex();
        edit::PoseTime at = timeline_.Playhead();
        wem::Mix mix = edit::TimelineMix(document, model, session.Timeline(), at.ms, at.globalMs);
        // The physics path poses this mix itself, not through `MixOf`.
        mix.holdTrackEnds = at.holdTrackEnds;
        if (!session.Timeline().extra.empty())
            at.mix = &mix;
        const bool physics = std::any_of(document.models[model].poseStages.begin(),
                                         document.models[model].poseStages.end(), [](const wem::PoseStage& s) {
                                             return s.enabled && wem::IsPhysicsStage(s.kind);
                                         });
        feed.pose = physics ? timeline_.PoseWithPhysics(session, mix, at) : edit::PoseNodes(document, model, at);
        // A clip that holds a lump's baked track moves the soft geosets (soft plan P7).
        const u32 clip = session.Timeline().clip;
        if (edit::IsModelClip(document, model, clip) && !document.models[model].physics.soft.empty())
            feed.soft = SoftFeed{clip, static_cast<f32>(timeline_.Playhead().ms) / 1000.0f};
        return true;
    }

    /// A clip baked in full detail, through its drivers, at the playhead.
    ClothFeed Cloth(const HostFrame&) const override {
        ClothFeed feed;
        feed.bakedSeconds = static_cast<f32>(timeline_.Playhead().ms) / 1000.0f;
        return feed;
    }

    /// The sequence is the timeline clip's, through the export's own map: an
    /// animation added or deleted since the last build renumbers the renderer's
    /// list, so the old actor's index can name another one (§4.4).
    i32 Sequence(const HostFrame& frame) const override {
        return timeline_.Sequence(frame.state);
    }

    /// A rebuild would otherwise drop the model to frame 0 under a playhead that
    /// says otherwise: the next `Tick` poses the new actor there (§4.4).
    void Landed(HostFrame& frame) override {
        if (!playback_.IsPaused())
            timeline_.PoseAtPlayhead(frame.state, *frame.actor);
    }

private:
    PlaybackController& playback_;
    TimelineDrive& timeline_;
};

} // namespace

std::unique_ptr<WorkspaceHost> MakeAnimationsWorkspace(const HostDeps& deps) {
    return std::make_unique<Animations>(deps);
}

} // namespace whiteout::flakes
