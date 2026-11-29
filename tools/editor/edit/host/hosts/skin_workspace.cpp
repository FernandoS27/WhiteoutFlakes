// Skin: the pose strip (EDIT_MODE_SKIN_DESIGN.md §11.1), the weight view and the live
// skin the brush writes.

#include "documents/playback_controller.h"
#include "edit/anim_clip_read.h"
#include "edit/drawn_file.h"
#include "edit/edit_session.h"
#include "edit/host/hosts/host_deps.h"
#include "edit/skin_pose.h"
#include "edit/skin_state.h"
#include "renderer/core/weight_slots.h"
#include "renderer/model/model_instance.h"
#include "renderer/render_service.h"
#include "renderer/scene_manager.h"

#include <whiteout/models/wem/document.h>

#include <algorithm>
#include <memory>
#include <vector>

namespace whiteout::flakes {

namespace {

namespace wem = ::whiteout::models::wem;

class Skin final : public WorkspaceHost {
public:
    explicit Skin(const HostDeps& deps)
        : WorkspaceHost(Workspace::Skin), service_(deps.service), playback_(deps.playback) {}

    /// The rig Skin draws is its own (`SkinViewOptions::bones`, `depth`):
    /// bones in x-ray, with the node view Nodes and Animations share left as
    /// they have it.
    void Enter(HostFrame& frame) override {
        if (!frame.state.edit)
            return;
        DocumentState& state = frame.state;
        edit::EditSession& session = *state.edit;
        const wem::Model& model = session.Document().models[session.ModelIndex()];
        session.SkinPicks().Resize(static_cast<u32>(model.meshes.size()));
        // At rest, whatever an undo stepped in another workspace put back.
        edit::SetTestPose(session.PoseStrip(), edit::TestPoseState{});
        // The Bone view needs a bone, and the first one is as good an opening as
        // the list's own first row (EDIT_MODE_SKIN_DESIGN.md §5.2).
        if (session.PrimaryBone() == wem::kInvalidNode) {
            for (u32 n = 0; n < model.nodes.nodes.size(); ++n) {
                if (model.nodes.nodes[n].kind == wem::NodeKind::Bone) {
                    session.SetPrimaryBone(n);
                    break;
                }
            }
        }
        // The map's vertex and node halves, for the actor that is already up: a
        // rebuild fills them again, and entering does not always cause one.
        state.drawn->MapVertices(session.Document(), session.ModelIndex(), session.DrawnProfile());
        state.drawn->MapNodes(session.Document(), session.ModelIndex(), session.DrawnProfile());
        // And the actor's bone streams become writable, so a command shows before
        // its rebuild (§11.6). A refusal is not an error: the picture then simply
        // waits the rebuild out, which is what every other workspace does.
        if (const renderer::model::Actor* hero = playback_.FocusActor())
            service_.EnableLiveSkin(hero->handle);
    }

    void Leave(HostFrame& frame) override {
        DocumentState& state = frame.state;
        // The weight view and the element states are this workspace's, and
        // every other one draws the model as it is (§2.2).
        if (renderer::model::Actor* actor = frame.actor) {
            service_.SetWeightView(actor->handle, renderer::core::WeightView{});
            service_.ClearMeshElementFlags(actor->handle, renderer::core::kMeshElementSelected |
                                                              renderer::core::kMeshElementHovered |
                                                              renderer::core::kMeshElementLocked |
                                                              renderer::core::kMeshElementFlagged);
        }
        // A render view per mesh is not worth holding for a workspace that is
        // not up (§12.4).
        state.drawn->ClearVertices();
        state.drawn->SetNodes({});
        // The hand pose was this workspace's and the actor carries it; so
        // was Written as ▸ Classic, which built the actor from the classic
        // file (§11.2, §12.6). Both go with the workspace, and the rebuild
        // is what puts the session's own file back on screen.
        if (state.edit) {
            edit::PoseStripState& pose = state.edit->PoseStrip();
            const bool posed = !pose.deltas.empty();
            // A stress test running as the workspace goes put Stretch up;
            // the view the user had goes back with it, as its Stop does.
            if (pose.stress.restore)
                state.edit->SkinView().view = pose.stress.viewBefore;
            pose.stress = {};
            edit::SetTestPose(pose, edit::TestPoseState{});
            // The overrides themselves are the overlay's to take back: its
            // next `Build` sees the workspace is gone and removes ITS
            // entries, which is not the same as emptying the vector (C23).
            if (posed || state.edit->SkinView().writtenAsClassic)
                state.edit->MarkWritten();
        }
    }

    /// The strip's pose, asserted per frame. Rest is the actor's own
    /// `restPose`, so there is nothing to do for it but stop the clock;
    /// Animation is the same recipe Animations uses.
    void Tick(HostFrame& frame) override {
        DocumentState& state = frame.state;
        renderer::model::Actor& actor = *frame.actor;
        edit::EditSession& session = *state.edit;
        edit::PoseStripState& pose = session.PoseStrip();
        const wem::Document& document = session.Document();
        // The strip owns the clock in this workspace: entering it paused playback
        // (the rest pose is the point), and ▶ is what starts it again.
        const bool wantPlaying = !pose.rest && pose.playing;
        if (playback_.IsPaused() == wantPlaying)
            playback_.SetPaused(!wantPlaying);
        if (pose.rest) {
            actor.globalClockMs = 0;
            return;
        }
        if (!edit::IsModelClip(document, session.ModelIndex(), pose.clip)) {
            // A clip deleted since is no clip: the strip falls back to Rest rather
            // than to a pose nobody asked for.
            pose.rest = true;
            pose.playing = false;
            return;
        }
        const wem::Clip& clip = document.clips[pose.clip];
        const u32 duration = edit::ClipMs(clip);
        const i32 sequence =
            edit::IsGlobalLoop(clip)
                ? -1
                : state.drawn->Sequence(document, session.ModelIndex(), session.DrawnProfile(), pose.clip);

        edit::PoseRequest request;
        request.sequence = sequence;
        request.globalLoop = edit::IsGlobalLoop(clip);
        if (pose.playing) {
            // Playing: the scene's clock drives it, and the strip's slider follows
            // the play rather than driving it.
            request.clock = edit::PoseRequest::Clock::Free;
            actor.globalClockMs.reset();
            if (request.globalLoop) {
                const i32 now = service_.Scene().GetAnimationTime() - actor.animation.BirthTimeMs();
                pose.ms = duration > 0 ? static_cast<u32>(std::max(now, 0)) % duration : 0;
                return;
            }
            const std::vector<SequenceInfo> seqs = actor.animation.Sequences();
            if (sequence >= 0 && sequence < static_cast<i32>(seqs.size())) {
                const i32 at = actor.animation.TimeMs() - seqs[static_cast<usize>(sequence)].startMs;
                pose.ms = std::min(static_cast<u32>(std::max(at, 0)), duration);
            }
            return;
        }
        pose.ms = std::min(pose.ms, duration);
        request.ms = pose.ms;
        request.clock = edit::PoseRequest::Clock::Pin;
        edit::PoseActorAt(actor, request);
    }

    /// Rest only while the strip says so: the Animation pose is the whole point
    /// of the other radio (§11.1). The vertex map builds every mesh's render
    /// view: asked for at a rebuild, and only where it is read (§12.4).
    ActorWants Wants(const HostFrame& frame) const override {
        ActorWants wants = WorkspaceHost::Wants(frame);
        wants.restPose = frame.session->PoseStrip().rest;
        wants.vertices = true;
        wants.nodes = true;
        return wants;
    }

    /// Written as ▸ Classic, where the session is not already showing the
    /// classic file: a Classic session's item is greyed (§12.6).
    BuildView Builds(const DocumentState& state) const override {
        BuildView view;
        if (state.edit && state.edit->DrawnProfile() != wem::ProfileId::Wc3Classic &&
            state.edit->SkinView().writtenAsClassic)
            view.skinAs = wem::ProfileId::Wc3Classic;
        return view;
    }

    bool Feed(HostFrame& frame, PoseFeed& feed) override {
        if (!feed.posable)
            return true;
        const edit::PoseStripState& strip = frame.session->PoseStrip();
        const edit::PoseTime at =
            strip.rest ? edit::PoseTime{} : edit::PoseTime{strip.clip, strip.ms, static_cast<i32>(strip.ms)};
        if (!strip.rest || !strip.deltas.empty())
            feed.pose = edit::PoseNodes(frame.session->Document(), frame.session->ModelIndex(), at, strip.deltas);
        return true;
    }

    /// A rebuild replaces the actor, and the new one is baked like any other
    /// until it is told otherwise (§11.6).
    void Landed(HostFrame& frame) override {
        service_.EnableLiveSkin(frame.actor->handle);
    }

private:
    renderer::RenderService& service_;
    PlaybackController& playback_;
};

} // namespace

std::unique_ptr<WorkspaceHost> MakeSkinWorkspace(const HostDeps& deps) {
    return std::make_unique<Skin>(deps);
}

} // namespace whiteout::flakes
