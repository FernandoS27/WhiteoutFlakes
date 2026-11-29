// UV, Effects and Normals: a little each.

#include "documents/playback_controller.h"
#include "edit/edit_session.h"
#include "edit/effect_edits.h"
#include "edit/host/hosts/host_deps.h"
#include "edit/uv_state.h"
#include "renderer/model/model_instance.h"
#include "renderer/render_service.h"

#include <memory>

namespace whiteout::flakes {

namespace {

namespace wem = ::whiteout::models::wem;

class Uv final : public WorkspaceHost {
public:
    explicit Uv(const HostDeps& deps) : WorkspaceHost(Workspace::Uv), service_(deps.service) {}

    void Leave(HostFrame& frame) override {
        DocumentState& state = frame.state;
        // The set the UV workspace was drawing goes back to 0: an authoring
        // set drawn in another workspace would be drawing the wrong thing
        // (EDIT_MODE_UV_DESIGN.md §9.1).
        if (state.edit && state.edit->UvView().set != 0) {
            state.edit->UvView().set = 0;
            state.edit->RequestRebuild();
        }
        if (frame.actor)
            service_.ClearMeshElementFlags(frame.actor->handle, renderer::core::kMeshElementSelected |
                                                                    renderer::core::kMeshElementHovered |
                                                                    renderer::core::kMeshElementSeam |
                                                                    renderer::core::kMeshElementMark |
                                                                    renderer::core::kMeshElementFlagged);
    }

    ActorWants Wants(const HostFrame& frame) const override {
        ActorWants wants = WorkspaceHost::Wants(frame);
        wants.elements = true;
        return wants;
    }

private:
    renderer::RenderService& service_;
};

/// The view shows the stage, not the model (EDIT_MODE_EFFECTS_DESIGN.md §2.2):
/// the model's clock stops, its rebuilds wait for the way out, and the
/// selection resolves to an effect.
class Effects final : public WorkspaceHost {
public:
    explicit Effects(const HostDeps& deps) : WorkspaceHost(Workspace::Effects), playback_(deps.playback) {}

    void Enter(HostFrame& frame) override {
        DocumentState& state = frame.state;
        state.restorePlaying = !playback_.IsPaused();
        playback_.SetPaused(true);
        if (frame.actor)
            frame.actor->holdClothDeform = true;
        if (state.edit) {
            edit::EditSession& session = *state.edit;
            const u32 primary = session.Selection().Primary();
            const u32 effect = edit::ResolveEffect(session.Document(), session.ModelIndex(), session.DrawnProfile(),
                                                   primary);
            if (effect != wem::kInvalidNode && effect != primary)
                session.FollowSelection(effect);
        }
    }

    /// The stage stops with the workspace; the model plays again, and the
    /// rebuild that follows catches it up with every edit made there (§2.3).
    void Leave(HostFrame& frame) override {
        if (frame.actor)
            frame.actor->holdClothDeform = false;
        if (frame.state.restorePlaying)
            playback_.SetPaused(false);
    }

private:
    PlaybackController& playback_;
};

/// Picks as Mesh and UV do, and shows what the vertex normals alone do.
class Normals final : public WorkspaceHost {
public:
    Normals() : WorkspaceHost(Workspace::Normals) {}

    ActorWants Wants(const HostFrame& frame) const override {
        ActorWants wants = WorkspaceHost::Wants(frame);
        wants.elements = true;
        return wants;
    }

    BuildView Builds(const DocumentState& state) const override {
        BuildView view;
        view.clay = state.mode == ViewerMode::Edit && state.clay;
        return view;
    }
};

} // namespace

std::unique_ptr<WorkspaceHost> MakeUvWorkspace(const HostDeps& deps) {
    return std::make_unique<Uv>(deps);
}

std::unique_ptr<WorkspaceHost> MakeEffectsWorkspace(const HostDeps& deps) {
    return std::make_unique<Effects>(deps);
}

std::unique_ptr<WorkspaceHost> MakeNormalsWorkspace(const HostDeps&) {
    return std::make_unique<Normals>();
}

} // namespace whiteout::flakes
