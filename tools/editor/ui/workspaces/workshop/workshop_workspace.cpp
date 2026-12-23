#include "ui/workspaces/workshop/workshop_workspace.h"

#include "app/viewer_app.h"
#include "documents/document_manager.h"
#include "documents/workshop_state.h"
#include "edit/edit_document.h"

namespace whiteout::flakes {

WorkshopWorkspace::WorkshopWorkspace(UiContext& ctx, ElementOverlay& elementOverlay)
    : WorkspaceUi(Workspace::Workshop), ctx_(ctx), sceneMergeOverlay_(ctx), sceneMergeWindow_(ctx),
      portraitOverlay_(ctx), fractureOverlay_(ctx), extentsOverlay_(ctx), stagePreviewOverlay_(ctx),
      softOverlay_(ctx, elementOverlay), layerStrip_(ctx), softStrip_(ctx), workshopPanel_(ctx, softOverlay_) {}

bool WorkshopWorkspace::WantsMouse() const {
    return sceneMergeOverlay_.WantsMouse() || portraitOverlay_.WantsMouse() || fractureOverlay_.WantsMouse() ||
           softOverlay_.WantsMouse() || stagePreviewOverlay_.WantsMouse();
}

bool WorkshopWorkspace::RenderOffscreen(f32 dt) {
    return sceneMergeWindow_.RenderOffscreen(dt);
}

void WorkshopWorkspace::Shutdown() {
    sceneMergeWindow_.Shutdown();
}

bool WorkshopWorkspace::Delete(edit::EditSession&) {
    const WorkshopState::Tool tool = ctx_.app.Documents().ActiveState().workshop->tool;
    // The panel's list first, while it was the last thing clicked; else what is
    // picked in the view.
    if (workshopPanel_.EraseSelected())
        return true;
    if (tool == WorkshopState::Tool::Fracture)
        return FractureOverlay::DeletePlanes(ctx_.app);
    return tool == WorkshopState::Tool::SoftBody && softOverlay_.DeleteSite(); // the picked site of a Drip
}

void WorkshopWorkspace::Panels(UiFrame&) {
    workshopPanel_.Build();
    layerStrip_.Build();
    softStrip_.Build();
}

void WorkshopWorkspace::Windows(UiFrame&) {
    // The Scene Merger's options float over the view, which stays usable.
    sceneMergeWindow_.Build();
    // The panel and the strip are drawn by now.
    ctx_.app.Edit().WatchWorkshop();
}

void WorkshopWorkspace::View(ViewFrame&) {
    // The Scene Merger, alone in its tool.
    sceneMergeOverlay_.Build();
    // And the Portrait Maker, which takes the camera the frame renders with.
    portraitOverlay_.Build();
    fractureOverlay_.Build();
    // The Extents tool's boxes.
    extentsOverlay_.Build();
    // The Pose Stages tool's test ground and aim point.
    stagePreviewOverlay_.Build();
    softOverlay_.Build();
}

} // namespace whiteout::flakes
