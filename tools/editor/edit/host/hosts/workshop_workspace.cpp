// The Workshop: its open tool's share of the switch, the tick and the feed. Its
// tools are told apart here until each is a host of its own
// (MAINTAINABILITY_REDESIGN_PLAN.md W3).

#include "documents/workshop_state.h"
#include "edit/anim_layers.h"
#include "edit/anim_layers_cache.h"
#include "edit/drawn_file.h"
#include "edit/edit_session.h"
#include "edit/host/host_shared.h"
#include "edit/host/hosts/host_deps.h"
#include "renderer/model/model_instance.h"

#include <whiteout/models/wem/document.h>

#include <memory>

namespace whiteout::flakes {

namespace {

namespace wem = ::whiteout::models::wem;

class Workshop final : public WorkspaceHost {
public:
    explicit Workshop(const HostDeps& deps) : WorkspaceHost(Workspace::Workshop), workshop_(deps.workshop) {}

    /// Leaving needs nothing: the preview left up goes at the next tick, which
    /// sees it is no longer wanted.
    void Enter(HostFrame&) override {
        workshop_.TouchPreview();
    }

    BuildView Builds(const DocumentState& state) const override {
        BuildView view;
        view.preview = workshop_.WantedPreview(state);
        return view;
    }

    /// Anim Layers owns the actor's sequence and global clock while it is up;
    /// left, the scene's clock has them back. The Soft Body tool pins them in
    /// `Tick`, and gives them back the same way.
    void Clocks(HostFrame& frame) override {
        DocumentState& state = frame.state;
        renderer::model::Actor& actor = *frame.actor;
        const bool layering = state.mode == ViewerMode::Edit && state.workspace == Workspace::Workshop &&
                              state.workshop->tool == WorkshopState::Tool::AnimLayers;
        if (layering) {
            workshop_.TickLayers(state, actor, frame.dt);
        } else if (state.workshop->layersPinned) {
            actor.globalClockMs.reset();
            state.workshop->layersPinned = false;
        }
        if (!SoftToolUp(state) && state.workshop->soft.pinned) {
            actor.globalClockMs.reset();
            state.workshop->soft.pinned = false;
        }
        // Left mid-drag, the Scene Merger's drag is let go of too.
        if (state.workspace != Workspace::Workshop)
            workshop_.FeedSceneDrag(state, actor);
    }

    void Tick(HostFrame& frame) override {
        DocumentState& state = frame.state;
        workshop_.TickFracture(state, frame.dt);
        if (SoftToolUp(state)) {
            workshop_.TickSoftTool(state, *frame.actor, frame.dt);
            state.workshop->soft.pinned = true;
        }
    }

    /// The Soft Body tool rests the model on no clip, and the Fracture always:
    /// its picks, cells, planes and blast are placed at rest, and its draft is
    /// drawn there until Simulate plays the clip. The Fracture's preview,
    /// whose pieces are the editor's bodies, and the Soft Body tool, whose
    /// deform reads the document's pose, hold an `.m3` actor's rigid stage.
    ActorWants Wants(const HostFrame& frame) const override {
        const DocumentState& state = frame.state;
        const WorkshopState::Tool tool = state.workshop->tool;
        ActorWants wants = WorkspaceHost::Wants(frame);
        wants.restPose = SoftToolRests(state) || (state.mode == ViewerMode::Edit && tool == WorkshopState::Tool::Fracture);
        wants.holdBodies = state.edit && state.mode == ViewerMode::Edit && state.drawn->Arm() == edit::DrawnArm::M3 &&
                           ((tool == WorkshopState::Tool::Fracture && state.workshop->builtPreview != 0) ||
                            tool == WorkshopState::Tool::SoftBody);
        // Anim Layers' preview reads the node map.
        wants.nodes = tool == WorkshopState::Tool::AnimLayers;
        return wants;
    }

    bool Feed(HostFrame& frame, PoseFeed& feed) override {
        DocumentState& state = frame.state;
        // The Fracture's draft is posed through its own copy's numbering.
        if (workshop_.FeedFracture(state, *frame.actor))
            return false;
        if (feed.posable)
            Pose(state, *frame.session, feed);
        // Without a pose of a tool's, the Scene Merger's drag is the override.
        if (!feed.pose)
            feed.overridden = workshop_.FeedSceneDrag(state, *frame.actor);
        return true;
    }

    /// A preview with nodes and meshes of its own (the Fracture's draft) is
    /// posed and marked through the staged copy's numbering.
    void MapPreview(const HostFrame& frame, const wem::Document& staged, edit::DrawnFile& preview) const override {
        const WorkshopState& ws = *frame.state.workshop;
        if (ws.builtPreview != 0 && ws.tool == WorkshopState::Tool::Fracture)
            preview.Map(staged, frame.session->ModelIndex(), frame.session->DrawnProfile(), frame.actor);
        else
            preview.Clear();
    }

private:
    static void Pose(DocumentState& state, edit::EditSession& session, PoseFeed& feed) {
        const wem::Document& document = session.Document();
        const u32 model = session.ModelIndex();
        const WorkshopState& ws = *state.workshop;
        if (ws.tool == WorkshopState::Tool::AnimLayers) {
            // Anim Layers' output at its playhead, before it is baked.
            if (edit::IsLayerSource(document, model, ws.layering.main.clip)) {
                edit::LayerPoseCache& kept = session.State<edit::LayerPoseCache>();
                kept.Match((session.Serial() << 32) ^ session.Generation(), model, ws.layering);
                feed.pose = edit::PoseLayers(document, model, ws.layering, ws.layersMs, &kept);
            }
        } else if (SoftToolUp(state)) {
            feed.pose = edit::PoseNodes(document, model, SoftToolTime(state));
            feed.soft = SoftFeed{};
        }
    }

    WorkshopDrive& workshop_;
};

} // namespace

std::unique_ptr<WorkspaceHost> MakeWorkshopWorkspace(const HostDeps& deps) {
    return std::make_unique<Workshop>(deps);
}

} // namespace whiteout::flakes
