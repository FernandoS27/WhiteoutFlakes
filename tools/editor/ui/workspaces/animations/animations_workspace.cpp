#include "ui/workspaces/animations/animations_workspace.h"

#include "ui/services/animation_manager.h"
#include "ui/services/node_groups.h"
#include "ui/services/node_wheel.h"

namespace whiteout::flakes {

AnimationsWorkspace::AnimationsWorkspace(UiContext& ctx, const ExportWindow& exportWindow,
                                         AnimationManager& animationManager, KeyProperties& keyProperties,
                                         CurveEditor& curveEditor, NodeOverlay& nodeOverlay, NodeListWindow& nodeList,
                                         CreateKeyDialog& createKey, NodeWheel& nodeWheel)
    : WorkspaceUi(Workspace::Animations), ctx_(ctx), animationManager_(animationManager),
      keyProperties_(keyProperties), curveEditor_(curveEditor), nodeOverlay_(nodeOverlay), nodeList_(nodeList),
      createKey_(createKey), nodeWheel_(nodeWheel), panel_(ctx, keyProperties, curveEditor),
      timeline_(ctx, animationManager, keyProperties), camera_(ctx, exportWindow),
      tvAnim_(ctx, curveEditor, animationManager) {
    // The wheel's Pose ▸ Set Key, which is this workspace's (a verb of it, V1).
    nodeWheel_.SetTimeline(timeline_);
}

// Nodes' selection without Delete: here Del erases keys, and nodes are
// deleted in Nodes (EDIT_MODE_ANIMATIONS_DESIGN.md §2.3).
void AnimationsWorkspace::Ribbon(UiFrame&) {
    node_groups::BuildSelectionGroup(ctx_, nodeList_, false);
    node_groups::BuildTransformGroup(ctx_, Workspace::Animations);
}

void AnimationsWorkspace::Panels(UiFrame&) {
    panel_.Build();
    timeline_.Build();
}

void AnimationsWorkspace::SteerCamera(UiFrame&) {
    camera_.Build();
}

void AnimationsWorkspace::Windows(UiFrame&) {
    tvAnim_.Build();
}

bool AnimationsWorkspace::RenderOffscreen(f32) {
    tvAnim_.EndFrame();
    return false;
}

bool AnimationsWorkspace::Delete(edit::EditSession&) {
    if (animationManager_.HadFocus())
        animationManager_.RequestDelete(); // the picked sequences, asked first when they hold keys
    else
        timeline_.EraseSelectedKeys();
    return true;
}

} // namespace whiteout::flakes
