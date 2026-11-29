// The twelve workspace hosts, made in EditService's constructor, and what each is handed:
// the one place that names every workspace on this side.

#include "edit/edit_document.h"

#include "edit/drawn_file.h"
#include "edit/host/edit_document_impl.h"
#include "edit/host/hosts/host_deps.h"
#include "edit/host/physics_host.h"

#include <array>
#include <memory>

namespace whiteout::flakes {

namespace wem = ::whiteout::models::wem;

void WorkspaceHost::MapPreview(const HostFrame&, const wem::Document&, edit::DrawnFile& preview) const {
    preview.Clear();
}

/// The drives over the service. A member of `Impl`, so of the service: what a
/// host is handed is these, and not it.
struct EditService::Impl::Drives final : TimelineDrive, PhysicsDrive, WorkshopDrive, ReposeDrive {
    explicit Drives(EditService& owner) : service(owner) {}

    void ResolveClip(DocumentState& state) override {
        service.ResolveTimelineClip(state);
    }
    void Tick(DocumentState& state, renderer::model::Actor& actor) override {
        service.TickTimeline(state, actor);
    }
    i32 Sequence(const DocumentState& state) const override {
        return service.TimelineSequence(state);
    }
    void PoseAtPlayhead(DocumentState& state, renderer::model::Actor& actor) override {
        service.PoseAtPlayhead(state, actor);
    }
    edit::PoseTime Playhead() const override {
        return service.PlayheadTime();
    }
    edit::NodePose PoseWithPhysics(const edit::EditSession& session, const wem::Mix& mix,
                                   const edit::PoseTime& at) override {
        return service.PoseWithPhysics(session, mix, at);
    }

    void Stop() override {
        service.impl_->physics->preview.Stop();
        service.ResetPhysicsPreview();
        service.ReleasePhysics();
    }
    void Tick(DocumentState& state, f32 dt) override {
        service.TickPhysicsPreview(state, dt);
        service.TickSimulate(state, dt);
    }

    void TouchPreview() override {
        service.TouchWorkshop();
    }
    u32 WantedPreview(const DocumentState& state) const override {
        return service.WantedWorkshopPreview(state);
    }
    void TickLayers(DocumentState& state, renderer::model::Actor& actor, f32 dt) override {
        service.TickWorkshopLayers(state, actor, dt);
    }
    void TickFracture(DocumentState& state, f32 dt) override {
        service.TickFracture(state, dt);
    }
    bool FeedFracture(DocumentState& state, renderer::model::Actor& actor) override {
        return service.FeedFracture(state, actor);
    }
    void TickSoftTool(DocumentState& state, renderer::model::Actor& actor, f32 dt) override {
        service.TickSoftTool(state, actor, dt);
    }
    bool FeedSceneDrag(DocumentState& state, renderer::model::Actor& actor) override {
        return service.FeedSceneDrag(state, actor);
    }

    void Refresh() override {
        service.RefreshTPoseTool();
        service.RefreshReposeReport();
    }

    EditService& service;
};

namespace {

/// A host with nothing to say of its own.
template <Workspace W>
std::unique_ptr<WorkspaceHost> MakePlain(const HostDeps&) {
    return std::make_unique<WorkspaceHost>(W);
}

struct HostRow {
    Workspace workspace;
    std::unique_ptr<WorkspaceHost> (*make)(const HostDeps&);
};

/// In the enum's order.
constexpr std::array<HostRow, kWorkspaceCount> kHosts{{
    {Workspace::Preview, &MakePlain<Workspace::Preview>},
    {Workspace::Nodes, &MakeNodesWorkspace},
    // Materials animate and Profiles judges a set as it draws: neither stops
    // nor rests the model.
    {Workspace::Materials, &MakePlain<Workspace::Materials>},
    {Workspace::Animations, &MakeAnimationsWorkspace},
    {Workspace::Mesh, &MakeMeshWorkspace},
    {Workspace::Skin, &MakeSkinWorkspace},
    {Workspace::Profiles, &MakePlain<Workspace::Profiles>},
    {Workspace::Uv, &MakeUvWorkspace},
    {Workspace::Workshop, &MakeWorkshopWorkspace},
    {Workspace::Physics, &MakePhysicsWorkspace},
    {Workspace::Effects, &MakeEffectsWorkspace},
    {Workspace::Normals, &MakeNormalsWorkspace},
}};

static_assert(
    [] {
        for (u32 i = 0; i < kWorkspaceCount; ++i)
            if (static_cast<u32>(kHosts[i].workspace) != i)
                return false;
        return true;
    }(),
    "kHosts: a host a workspace, in the enum's order");

} // namespace

void EditService::Impl::MakeHosts(EditService& service) {
    drives = std::make_shared<Drives>(service);
    const HostDeps deps{service.service_, service.playback_, *drives, *drives, physics->preview, *drives, *drives};
    for (u32 i = 0; i < kWorkspaceCount; ++i)
        hosts[i] = kHosts[i].make(deps);
    // The Workshop first: Anim Layers plays before the Mesh bar gives the
    // clock back.
    clocks = {&HostOf(Workspace::Workshop), &HostOf(Workspace::Mesh)};
}

} // namespace whiteout::flakes
