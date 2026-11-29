// Physics: at rest, its Test and Simulate (EDIT_MODE_PHYSICS_MODES_REDESIGN.md §4)
// posing the bones and drawing the cloths.

#include "documents/playback_controller.h"
#include "edit/anim_clip_read.h"
#include "edit/drawn_file.h"
#include "edit/edit_session.h"
#include "edit/host/host_shared.h"
#include "edit/host/hosts/host_deps.h"
#include "edit/host/physics_preview.h"
#include "edit/physics_modes.h"
#include "edit/timeline_state.h"
#include "export/cloth_host.h"
#include "renderer/model/model_instance.h"

#include <whiteout/models/wem/document.h>

#include <memory>

namespace whiteout::flakes {

namespace {

namespace wem = ::whiteout::models::wem;

class Physics final : public WorkspaceHost {
public:
    explicit Physics(const HostDeps& deps)
        : WorkspaceHost(Workspace::Physics), physics_(deps.physics), preview_(deps.preview) {}

    /// The preview is posed through the drawn file's node map.
    void Enter(HostFrame& frame) override {
        StampNodeMap(frame.state);
    }

    /// The preview goes back to rest with the workspace.
    void Leave(HostFrame& frame) override {
        physics_.Stop();
        // The actor's own physics again, from the bones; the rebuild a body
        // edit owed is the one that follows.
        if (frame.actor) {
            frame.actor->pausedNativeStages = 0;
            frame.actor->hostClothWorld = {};
        }
    }

    void Tick(HostFrame& frame) override {
        physics_.Tick(frame.state, frame.dt);
    }

    /// An `.m3` actor's rigid stage waits while the editor simulates the bodies
    /// (EDIT_MODE_SC2_PHYSICS_PLAN.md U2); its cloth runs on.
    ActorWants Wants(const HostFrame& frame) const override {
        const DocumentState& state = frame.state;
        ActorWants wants = WorkspaceHost::Wants(frame);
        wants.holdBodies = state.edit && state.mode == ViewerMode::Edit && state.drawn->Arm() == edit::DrawnArm::M3;
        wants.nodes = true;
        return wants;
    }

    bool Feed(HostFrame& frame, PoseFeed& feed) override {
        if (!feed.posable)
            return true;
        if (!preview_.pose.frame.empty())
            feed.pose = preview_.pose;
        else if (!preview_.rest.frame.empty())
            feed.pose = preview_.rest;
        // Soft geosets move only in Simulate: with its recording, where the soft
        // pass ran over it, or as the keys a clip holds (soft plan P7).
        const edit::EditSession& session = *frame.session;
        const edit::PhysicsViewOptions& view = session.PhysicsView();
        if (view.mode != edit::PhysicsMode::Simulate)
            return true;
        const wem::Document& document = session.Document();
        const u32 model = session.ModelIndex();
        const u32 clip = session.Timeline().clip;
        if (!view.sim.showBaked && !preview_.softDepartures.empty())
            feed.soft = SoftFeed{wem::kInvalidIndex, 0.0f, /*recorded=*/true};
        else if (view.sim.showBaked && edit::IsModelClip(document, model, clip) &&
                 !document.models[model].physics.soft.empty())
            feed.soft = SoftFeed{clip, static_cast<f32>(view.sim.ms) / 1000.0f};
        return true;
    }

    /// The Test's or Simulate's host; Simulate shows a baked clip as its keys,
    /// as Animations plays it.
    ClothFeed Cloth(const HostFrame& frame) const override {
        const edit::PhysicsViewOptions& view = frame.session->PhysicsView();
        ClothFeed feed;
        if (view.mode == edit::PhysicsMode::Simulate && view.sim.showBaked) {
            feed.bakedSeconds = static_cast<f32>(view.sim.ms) / 1000.0f;
        } else if (preview_.cloth && !preview_.cloth->Empty() && !preview_.pose.frame.empty()) {
            // Where *Active* is off the cloth keeps stepping and stops drawing (§9.4).
            feed.live = preview_.cloth.get();
            feed.active = preview_.clothActive;
        }
        return feed;
    }

private:
    PhysicsDrive& physics_;
    const PhysicsPreview& preview_;
};

} // namespace

std::unique_ptr<WorkspaceHost> MakePhysicsWorkspace(const HostDeps& deps) {
    return std::make_unique<Physics>(deps);
}

} // namespace whiteout::flakes
