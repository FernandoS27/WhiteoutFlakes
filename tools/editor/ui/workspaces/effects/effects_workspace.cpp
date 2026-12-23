#include "ui/workspaces/effects/effects_workspace.h"

namespace whiteout::flakes {

EffectsWorkspace::EffectsWorkspace(UiContext& ctx, NodeInspector& inspector)
    : WorkspaceUi(Workspace::Effects), stage_(ctx.app), overlay_(ctx, stage_),
      panel_(ctx, stage_, inspector, overlay_.Report()), ribbon_(ctx, stage_, panel_), strip_(ctx, stage_) {}

void EffectsWorkspace::Ribbon(UiFrame&) {
    // Effect, Stage and Playback (EDIT_MODE_EFFECTS_DESIGN.md §2.4).
    ribbon_.Build();
}

void EffectsWorkspace::Panels(UiFrame&) {
    panel_.Build();
    // Under the view: the stage's playback strip.
    strip_.Build();
}

void EffectsWorkspace::View(ViewFrame&) {
    overlay_.Build();
}

void EffectsWorkspace::StandDown(UiFrame&) {
    overlay_.StandDown();
}

bool EffectsWorkspace::WantsMouse() const {
    return overlay_.WantsMouse();
}

bool EffectsWorkspace::RenderOffscreen(f32 dt) {
    // The aids' images, then the stage, which spawns and ticks here.
    const bool still = panel_.RenderOffscreen(dt);
    const bool stage = stage_.RenderOffscreen(dt);
    return still || stage;
}

void EffectsWorkspace::Shutdown() {
    panel_.Shutdown();
    stage_.Shutdown();
}

bool EffectsWorkspace::Delete(edit::EditSession&) {
    // The effects picked, as Nodes deletes nodes.
    return panel_.Delete();
}

} // namespace whiteout::flakes
