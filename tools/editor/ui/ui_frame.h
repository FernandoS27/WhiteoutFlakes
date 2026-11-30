#pragma once

// ============================================================================
// What a phase of the UI frame is handed (MAINTAINABILITY_REDESIGN.md §4.3):
// three lifetimes, three structs. ViewerUI::BuildFrame makes them.
// ============================================================================

#include "documents/workspace.h"
#include "whiteout/flakes/types.h"

#include <memory>
#include <span>

namespace whiteout::flakes::renderer {
using SceneId = u32;
namespace model {
struct Actor;
}
} // namespace whiteout::flakes::renderer

namespace whiteout::flakes {

class ViewerApp;
class WorkspaceUi;
struct DocumentState;
namespace edit {
class EditSession;
}

/// The document as a phase finds it. All of it moves inside a frame: a click
/// on the rail, a tab or a panel's button switches the workspace or the
/// document at once; Enter, Apply, Make Active and a preview level rebuild the
/// actor at once; the modals can close the editor. So it is resolved again at
/// the start of every phase, and never kept across one.
struct DocFrame {
    DocumentState* state = nullptr;
    edit::EditSession* session = nullptr;
    renderer::model::Actor* actor = nullptr;
    /// Whose panels and views are up: Preview outside Edit mode.
    Workspace shown = Workspace::Preview;
};

/// Fixed for the frame, but for its document part.
struct UiFrame {
    ViewerApp& app;
    /// Every workspace's module, in the enum's order.
    std::span<const std::unique_ptr<WorkspaceUi>> workspaces;
    DocFrame doc;

    /// `doc` again, at the start of a phase.
    void Resolve();
    WorkspaceUi& Module(Workspace workspace) const {
        return *workspaces[static_cast<usize>(workspace)];
    }
};

/// The view phase's: built once everything that moves the camera has run --
/// the keys, the view cube, the view's bar, the timeline, Auto Camera.
struct ViewFrame {
    UiFrame& ui;
    /// The scene the view shows: the Effects stage's while it is up.
    renderer::SceneId scene = 0;
};

} // namespace whiteout::flakes
