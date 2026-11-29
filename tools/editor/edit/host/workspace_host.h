#pragma once

// ============================================================================
// What EditService asks of a workspace (MAINTAINABILITY_REDESIGN.md §4.2):
// entering and leaving it, its share of each tick, what it wants of the actor
// and the pose it is fed. A host each, under host/hosts/; one with nothing to
// say is this class, which answers by the workspace's row of traits
// (documents/workspace_traits.h).
// ============================================================================

#include "documents/document.h"
#include "documents/workspace_traits.h"
#include "edit/anim_sample.h"
#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/profile.h>

#include <optional>
#include <span>

namespace whiteout::flakes {

namespace edit {
class DrawnFile;
}
class ClothHost;

/// What a hook is called on: the document's state, its session (null in
/// `Enter` and `Leave` of a document with no buffer), the actor on screen
/// (there may be none) and the tick's seconds.
struct HostFrame {
    DocumentState& state;
    edit::EditSession* session = nullptr;
    renderer::model::Actor* actor = nullptr;
    f32 dt = 0.0f;
};

/// What a workspace wants of the actor: told it every tick, and the new one a
/// rebuild makes.
struct ActorWants {
    bool restPose = false;
    /// Its cloth held, where no host deforms are what the view is for.
    bool holdCloth = false;
    /// Its own rigid stage waits for the editor's bodies.
    bool holdBodies = false;
    /// The drawn file's maps made at a rebuild.
    bool vertices = false;
    bool nodes = false;
    bool elements = false;
};

/// What of a workspace the actor is built with: views, so they move no
/// revision, and a rebuild is asked for when they differ from the last one's.
struct BuildView {
    /// Written as ▸ Classic (EDIT_MODE_SKIN_DESIGN.md §12.6).
    std::optional<::whiteout::models::wem::ProfileId> skinAs;
    /// Normals' clay.
    bool clay = false;
    /// The Workshop's preview the copy carries: its serial while one is up.
    u32 preview = 0;
};

/// Where a fed pose's soft bodies come from: `FeedSoftDeforms`' arguments.
struct SoftFeed {
    u32 clip = ~0u;
    f32 seconds = 0.0f;
    bool recorded = false;
};

/// What `FeedPose` hands the actor.
struct PoseFeed {
    /// In: the document's pose can be fed -- this numbering, and no game
    /// preview on screen.
    bool posable = false;
    std::optional<edit::NodePose> pose;
    /// The host wrote the actor's overrides itself; they stay without a pose.
    bool overridden = false;
    /// Without a pose, the soft bodies are still fed at the playhead.
    bool timed = false;
    /// With one, their source; none leaves the soft geosets skinned.
    std::optional<SoftFeed> soft;
};

/// The cloths `FeedClothDeforms` draws: a running host's, or the clip's
/// full-detail bake at @ref bakedSeconds; neither draws them skinned.
struct ClothFeed {
    const ClothHost* live = nullptr;
    std::span<const u8> active;
    std::optional<f32> bakedSeconds;
};

class WorkspaceHost {
public:
    explicit WorkspaceHost(Workspace workspace) : workspace_(workspace) {}
    virtual ~WorkspaceHost() = default;
    WorkspaceHost(const WorkspaceHost&) = delete;
    WorkspaceHost& operator=(const WorkspaceHost&) = delete;

    // ---- The switch ----
    /// Before the shared pause and rewind of a workspace that rests the model.
    virtual void Enter(HostFrame&) {}
    /// While the document still names this workspace, before what every
    /// resting one undoes and the rebuild.
    virtual void Leave(HostFrame&) {}

    // ---- The tick, with an actor, in this order ----
    /// Every tick, up or not, for the hosts that pin the actor's clocks: what
    /// was pinned for something no longer up is given back. Before `Tick`, so
    /// that a workspace which pins them there has the last word.
    virtual void Clocks(HostFrame&) {}
    /// The up workspace's share, before the pose feed.
    virtual void Tick(HostFrame&) {}
    /// After the feed, with or without an actor.
    virtual void AfterFeed(HostFrame&) {}

    // ---- What it asks ----
    virtual ActorWants Wants(const HostFrame&) const {
        ActorWants wants;
        wants.restPose = wants.holdCloth = TraitsOf(workspace_).restsModel;
        return wants;
    }
    virtual BuildView Builds(const DocumentState&) const {
        return {};
    }
    /// Its share of the pose feed. False when it wrote the actor itself.
    virtual bool Feed(HostFrame&, PoseFeed&) {
        return true;
    }
    virtual ClothFeed Cloth(const HostFrame&) const {
        return {};
    }

    // ---- A rebuild's new actor ----
    /// The renderer sequence it is to play, or -1 for the old actor's.
    virtual i32 Sequence(const HostFrame&) const {
        return -1;
    }
    virtual void Landed(HostFrame&) {}
    /// @p preview mapped for a view with nodes and meshes of its own, made
    /// from @p staged; cleared where there is none.
    virtual void MapPreview(const HostFrame&, const ::whiteout::models::wem::Document& staged,
                            edit::DrawnFile& preview) const;

protected:
    const Workspace workspace_;
};

} // namespace whiteout::flakes
