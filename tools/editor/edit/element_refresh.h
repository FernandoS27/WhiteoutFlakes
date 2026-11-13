#pragma once

// ============================================================================
// The element levels' views brought up to date (MCP_SERVER_PLAN.md M2.1, C2):
// one function, which the Mesh workspace's overlay and the MCP server both
// call on the session's own cache, so an element id an agent reads is the one
// the user's selection is numbered in.
//
// It owns the cache's rules (EDIT_MODE_MODELLING_DESIGN.md §4.2, §4.3): a mesh
// renumbering drops every view and selection; a view is made again when its
// key moves, and its mesh's selection survives only where `SelectionSurvives`
// says. What it does not own is preparing a large unmodelled view on a task:
// that needs the app, so it is handed back to the caller in `deferred`.
// ============================================================================

#include "edit/edit_session.h"
#include "edit/element_view.h"
#include "edit/mesh_pose.h"

#include <span>
#include <utility>
#include <vector>

namespace whiteout::flakes::edit {

struct RefreshOptions {
    /// Prepare every view now, whatever its size: a command, not a frame.
    bool prepareNow = false;
    /// Unmodelled meshes with at least this many faces are left for a task
    /// unless @ref prepareNow.
    u32 taskFaces = ~0u;
    /// The pose the casts are wanted at: the Mesh workspace's (mesh_pose.h),
    /// and rest -- null -- for everything else, an agent's command included.
    const ViewPose* pose = nullptr;
};

struct RefreshOutcome {
    /// A view was made again, or the numbering moved: what a drawer re-sends
    /// its maps for.
    bool changed = false;
    /// A view is still being prepared on a task, or was just handed back for one.
    bool preparing = false;
    /// Meshes to prepare on a task, at these keys; `pending` and `preparing`
    /// are already set for them.
    std::vector<std::pair<u32, ViewKey>> deferred;
    /// Views prepared here, on this call.
    u32 prepared = 0;
};

/// The views of every mesh @p offered marks, at the session's counters.
RefreshOutcome RefreshElementViews(EditSession& session, ElementViews& views, std::span<const u8> offered,
                                   const RefreshOptions& options);

/// A view a task prepared for @p mesh at @p key, taken in when that key is
/// still the wanted one; the selection follows §4.3. False when it was dropped.
bool AdoptPreparedView(EditSession& session, ElementViews& views, u32 mesh, const ViewKey& key,
                       PreparedMesh view);

/// The session's element views, made the first time they are asked for.
ElementViews& SessionElementViews(EditSession& session);

} // namespace whiteout::flakes::edit
