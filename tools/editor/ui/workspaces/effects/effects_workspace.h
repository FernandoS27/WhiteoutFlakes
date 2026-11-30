#pragma once

// The Effects workspace to the shell (EDIT_MODE_EFFECTS_DESIGN.md): its stage,
// which the main view shows in place of the document's while it is up, its
// panel and the playback strip under the view, its ribbon groups, the gizmos on
// the stage, and its keys.

#include "ui/workspaces/effects/effect_overlay.h"
#include "ui/workspaces/effects/effect_panel.h"
#include "ui/workspaces/effects/effect_ribbon.h"
#include "ui/workspaces/effects/effect_stage.h"
#include "ui/workspaces/effects/effect_strip.h"
#include "ui/workspaces/workspace_ui.h"

namespace whiteout::flakes {

class NodeInspector;
namespace shots {
struct EffectsShots;
}

class EffectsWorkspace final : public WorkspaceUi {
public:
    /// Its panel embeds the node inspector's payload form (a service).
    EffectsWorkspace(UiContext& ctx, NodeInspector& inspector);

    bool Keys(const ShortcutFrame& keys) override;
    void Ribbon(UiFrame& frame) override;
    void Panels(UiFrame& frame) override;
    void View(ViewFrame& frame) override;
    void StandDown(UiFrame& frame) override;
    bool WantsMouse() const override;
    bool RenderOffscreen(f32 dt) override;
    void Shutdown() override;
    bool Delete(edit::EditSession& session) override;

    // ---- Asked by name, until W2e ----
    /// The stage: the scene the app's main view shows, the camera the view cube
    /// and the mouse steer, the sequence the Curve Editor reads.
    EffectStage& Stage() {
        return stage_;
    }
    /// Nodes' half of the overlay (EDIT_MODE_SC2_EFFECTS_DESIGN.md §16.2): a
    /// StarCraft II system's Shape handles, and their claim on the node overlay.
    bool ClaimsNodes() const {
        return overlay_.ClaimsNodes();
    }
    void BuildNodes(const EffectOverlay::NodesView* view) {
        overlay_.BuildNodes(view);
    }

private:
    /// Its shot scenarios (harness/shots/shots_effects.cpp).
    friend struct shots::EffectsShots;

    EffectStage stage_;
    EffectOverlay overlay_;
    EffectPanel panel_;
    EffectRibbon ribbon_;
    EffectStrip strip_;
};

} // namespace whiteout::flakes
