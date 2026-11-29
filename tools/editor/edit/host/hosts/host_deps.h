#pragma once

// ============================================================================
// What a workspace's host is handed when it is made (host/workspace_host.h):
// the groups of EditService it drives, and the renderer and transport. A host
// keeps what it takes and reaches nothing else. Each drive is implemented over
// the service in workspace_hosts.cpp.
// ============================================================================

#include "edit/anim_sample.h"
#include "edit/host/workspace_host.h"
#include "whiteout/flakes/types.h"

#include <memory>

namespace whiteout::models::wem {
struct Mix;
}
namespace whiteout::flakes::renderer {
class RenderService;
}

namespace whiteout::flakes {

class PlaybackController;
struct PhysicsPreview; // host/physics_preview.h

/// The timeline group (host/timeline_host.cpp), and the feed's stepped stages.
class TimelineDrive {
public:
    virtual void ResolveClip(DocumentState& state) = 0;
    virtual void Tick(DocumentState& state, renderer::model::Actor& actor) = 0;
    virtual i32 Sequence(const DocumentState& state) const = 0;
    virtual void PoseAtPlayhead(DocumentState& state, renderer::model::Actor& actor) = 0;
    virtual edit::PoseTime Playhead() const = 0;
    virtual edit::NodePose PoseWithPhysics(const edit::EditSession& session,
                                           const ::whiteout::models::wem::Mix& mix, const edit::PoseTime& at) = 0;

protected:
    ~TimelineDrive() = default;
};

/// The physics group (host/physics_host.cpp).
class PhysicsDrive {
public:
    /// The run held, the preview back to rest and a grab let go.
    virtual void Stop() = 0;
    /// The Test's step, or Simulate's; each knows its own mode.
    virtual void Tick(DocumentState& state, f32 dt) = 0;

protected:
    ~PhysicsDrive() = default;
};

/// The Workshop's, Fracture's and Soft Body's groups.
class WorkshopDrive {
public:
    virtual void TouchPreview() = 0;
    /// The preview a rebuild should carry: 0 for none.
    virtual u32 WantedPreview(const DocumentState& state) const = 0;
    virtual void TickLayers(DocumentState& state, renderer::model::Actor& actor, f32 dt) = 0;
    virtual void TickFracture(DocumentState& state, f32 dt) = 0;
    virtual bool FeedFracture(DocumentState& state, renderer::model::Actor& actor) = 0;
    virtual void TickSoftTool(DocumentState& state, renderer::model::Actor& actor, f32 dt) = 0;
    virtual bool FeedSceneDrag(DocumentState& state, renderer::model::Actor& actor) = 0;

protected:
    ~WorkshopDrive() = default;
};

/// Reposing (host/reposing_host.cpp).
class ReposeDrive {
public:
    /// What the panel shows of the pending repose, brought up to date.
    virtual void Refresh() = 0;

protected:
    ~ReposeDrive() = default;
};

struct HostDeps {
    renderer::RenderService& service;
    PlaybackController& playback;
    TimelineDrive& timeline;
    PhysicsDrive& physics;
    /// The preview the Physics host's feed reads.
    const PhysicsPreview& preview;
    WorkshopDrive& workshop;
    ReposeDrive& repose;
};

// The hosts with something of their own to say, each in its file.
std::unique_ptr<WorkspaceHost> MakeNodesWorkspace(const HostDeps& deps);
std::unique_ptr<WorkspaceHost> MakeAnimationsWorkspace(const HostDeps& deps);
std::unique_ptr<WorkspaceHost> MakeMeshWorkspace(const HostDeps& deps);
std::unique_ptr<WorkspaceHost> MakeSkinWorkspace(const HostDeps& deps);
std::unique_ptr<WorkspaceHost> MakeUvWorkspace(const HostDeps& deps);
std::unique_ptr<WorkspaceHost> MakeWorkshopWorkspace(const HostDeps& deps);
std::unique_ptr<WorkspaceHost> MakePhysicsWorkspace(const HostDeps& deps);
std::unique_ptr<WorkspaceHost> MakeEffectsWorkspace(const HostDeps& deps);
std::unique_ptr<WorkspaceHost> MakeNormalsWorkspace(const HostDeps& deps);

} // namespace whiteout::flakes
