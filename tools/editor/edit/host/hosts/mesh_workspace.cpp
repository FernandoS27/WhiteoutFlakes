// Mesh: at rest, or at the pose of the animation its bar names (edit/mesh_pose.h).

#include "documents/playback_controller.h"
#include "edit/anim_clip_read.h"
#include "edit/drawn_file.h"
#include "edit/edit_session.h"
#include "edit/element_selection.h"
#include "edit/host/host_shared.h"
#include "edit/host/hosts/host_deps.h"
#include "edit/mesh_pose.h"
#include "edit/skin_pose.h"
#include "renderer/model/model_instance.h"

#include <whiteout/models/wem/document.h>

#include <algorithm>
#include <memory>

namespace whiteout::flakes {

namespace {

namespace wem = ::whiteout::models::wem;

/// The workspace is up with an animation's pose chosen in its bar: the model
/// stands in that pose rather than at its bind.
bool Posed(DocumentState& state) {
    return state.edit && state.mode == ViewerMode::Edit && state.workspace == Workspace::Mesh &&
           edit::PoseShown(*state.edit, state.edit->State<edit::MeshPose>());
}

class Mesh final : public WorkspaceHost {
public:
    explicit Mesh(const HostDeps& deps) : WorkspaceHost(Workspace::Mesh), playback_(deps.playback) {}

    /// The element levels' map is this workspace's (EDIT_MODE_MODELLING_DESIGN.md §4.2).
    void Leave(HostFrame& frame) override {
        DocumentState& state = frame.state;
        if (!state.drawn->Elements().empty()) {
            state.drawn->ClearElements();
            state.drawn->TouchElements();
        }
    }

    /// The bar's pose gives the clock back once it is not shown, before a
    /// workspace's `Tick` pins it for itself.
    void Clocks(HostFrame& frame) override {
        DocumentState& state = frame.state;
        if (edit::MeshPose& left = state.edit->State<edit::MeshPose>(); left.pinned && !Posed(state)) {
            frame.actor->globalClockMs.reset();
            left.pinned = false;
        }
    }

    void Tick(HostFrame& frame) override {
        if (Posed(frame.state))
            Pose(frame.state, *frame.actor);
    }

    ActorWants Wants(const HostFrame& frame) const override {
        const bool posed = Posed(frame.state);
        ActorWants wants = WorkspaceHost::Wants(frame);
        wants.restPose = !posed;
        wants.nodes = posed;
        wants.elements = frame.session->Level() != edit::MeshLevel::Mesh;
        return wants;
    }

    /// The bar's animation, by the document's own sampler: the pose the element
    /// levels pick and map edits back through (mesh_pose.h).
    bool Feed(HostFrame& frame, PoseFeed& feed) override {
        if (!feed.posable || !Posed(frame.state))
            return true;
        const edit::MeshPose& chosen = frame.session->State<edit::MeshPose>();
        feed.pose = edit::PoseNodes(frame.session->Document(), frame.session->ModelIndex(),
                                    edit::PoseTime{chosen.clip, chosen.ms, static_cast<i32>(chosen.ms)});
        return true;
    }

private:
    /// An animation at a time, pinned as the Skin strip pins a still one. Rest
    /// is the actor's `restPose`; only a chosen pose comes here.
    void Pose(DocumentState& state, renderer::model::Actor& actor) {
        edit::EditSession& session = *state.edit;
        edit::MeshPose& pose = session.State<edit::MeshPose>();
        const wem::Document& document = session.Document();
        // The pose feed names renderer nodes through the build's map, which the
        // last rebuild may not have kept for this workspace.
        if (state.drawn->NodeNumbering() != session.Numbering() || state.drawn->NodeHandles().empty())
            StampNodeMap(state);
        // A still picture: the clock stays where the bar put it.
        if (!playback_.IsPaused())
            playback_.SetPaused(true);
        const wem::Clip& clip = document.clips[pose.clip];
        pose.ms = std::min(pose.ms, edit::ClipMs(clip));
        edit::PoseRequest request;
        request.sequence = edit::IsGlobalLoop(clip) ? -1
                                                    : state.drawn->Sequence(document, session.ModelIndex(),
                                                                            session.DrawnProfile(), pose.clip);
        request.globalLoop = edit::IsGlobalLoop(clip);
        request.ms = pose.ms;
        request.clock = edit::PoseRequest::Clock::Pin;
        edit::PoseActorAt(actor, request);
        pose.pinned = true;
    }

    PlaybackController& playback_;
};

} // namespace

std::unique_ptr<WorkspaceHost> MakeMeshWorkspace(const HostDeps& deps) {
    return std::make_unique<Mesh>(deps);
}

} // namespace whiteout::flakes
