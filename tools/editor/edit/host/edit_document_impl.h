#pragma once

// ============================================================================
// What `EditService` holds behind its header (edit_document.h): the core's own
// members -- the entry's settings and the workspaces'
// hosts -- and each group's struct by name, defined in a header of its own
// (host/*_host.h). Included by the files that implement the service, and by
// nothing else.
// ============================================================================

#include "edit/edit_document.h"
#include "edit/host/workspace_host.h"
#include "io/wem/wem_import.h"
#include "settings_ini.h"

#include <array>
#include <memory>
#include <optional>

namespace whiteout::utils {
class SimpleThreadPool;
}

namespace whiteout::flakes {

// The groups, each in a header of its own: a file includes the ones it touches.
struct FeedHost;     // host/feed_host.h
struct PhysicsHost;  // host/physics_host.h
struct FractureHost; // host/fracture_host.h
struct TimelineHost; // host/timeline_host.h
struct SoftHost;     // host/soft_host.h
struct OffFrameHost; // host/off_frame_host.h
struct EntryHost;    // host/entry_host.h

struct EditService::Impl {
    Impl();
    ~Impl();

    ConversionOptimize optimize;
    /// Where every session's derived answers are worked out
    /// (`EditSession::Workers`). None in a scripted run, whose frames never
    /// hang on when a worker finishes.
    std::shared_ptr<utils::SimpleThreadPool> workers;
    /// A shipped StarCraft II or Heroes `.m3`'s own set (EDIT_MODE_SC2_RIG_REBUILD_PLAN.md R6).
    Sc2EntryChoices sc2Entry;

    // The groups, in the order they are made: they go in reverse.
    std::unique_ptr<FeedHost> feed;
    std::unique_ptr<PhysicsHost> physics;
    std::unique_ptr<FractureHost> fracture;
    std::unique_ptr<TimelineHost> timeline;
    std::unique_ptr<SoftHost> soft;
    std::unique_ptr<OffFrameHost> offFrame;
    std::unique_ptr<EntryHost> entry;

    // ---- The workspaces' hosts (host/workspace_host.h) ----
    /// What they are handed (host/hosts/workspace_hosts.cpp, shared for its
    /// type-erased deleter), and they, the i-th workspace i's.
    struct Drives;
    std::shared_ptr<Drives> drives;
    std::array<std::unique_ptr<WorkspaceHost>, kWorkspaceCount> hosts;
    /// Those that pin the actor's clocks, in the order their `Clocks` run.
    std::array<WorkspaceHost*, 2> clocks{};
    void MakeHosts(EditService& service);

    WorkspaceHost& HostOf(Workspace workspace) const {
        return *hosts[static_cast<u32>(workspace)];
    }
    /// The document's workspace up: Preview's while it is viewed.
    WorkspaceHost& HostOf(const DocumentState& state) const {
        return HostOf(state.mode == ViewerMode::Edit ? state.workspace : Workspace::Preview);
    }
};

} // namespace whiteout::flakes
