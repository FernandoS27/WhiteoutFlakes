#include "ui/workspaces/workshop/workshop_workspace.h"

#include "app/viewer_app.h"
#include "documents/document_manager.h"
#include "documents/workshop_state.h"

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
    if (tool == WorkshopState::Tool::Fracture)
        return FractureOverlay::DeletePlane(ctx_.app); // the picked plane
    if (tool == WorkshopState::Tool::SoftBody)
        return softOverlay_.DeleteSite(); // the picked site of a Drip
    return workshopPanel_.EraseSelected();
}

void WorkshopWorkspace::Panels(UiFrame&) {
    workshopPanel_.Build();
    layerStrip_.Build();
    softStrip_.Build();
}

void WorkshopWorkspace::Windows(UiFrame&) {
    // The Scene Merger's options float over the view, which stays usable.
    sceneMergeWindow_.Build();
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
