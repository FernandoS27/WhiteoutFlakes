#pragma once

// ============================================================================
// What the harness hands a scenario that is not a member of ViewerUI
// (MAINTAINABILITY_REDESIGN.md §4.14): the app, and the workspaces' modules.
// A scenario reaches into its own module only, whose class names the
// scenario's type a friend.
// ============================================================================

#include "documents/workspace.h"
#include "whiteout/flakes/types.h"

#include <memory>
#include <span>

namespace whiteout::flakes {

class ViewerApp;
class WorkspaceUi;

namespace shots {

struct ShotHost {
    ViewerApp& app;
    std::span<const std::unique_ptr<WorkspaceUi>> workspaces;

    WorkspaceUi& Module(Workspace workspace) const {
        return *workspaces[static_cast<usize>(workspace)];
    }
};

} // namespace shots

} // namespace whiteout::flakes
