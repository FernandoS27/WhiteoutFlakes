#pragma once

// The Workshop workspace to the shell: its panel, Anim Layers' and Soft Body's
// strips under the view, the Scene Merger's window, its tools' overlays, and
// the keys of the tools that have their own. One module for its twelve tools
// until each is a module of its own (MAINTAINABILITY_REDESIGN_PLAN.md §5.3).

#include "ui/workspaces/workshop/anim_layers/layer_strip.h"
#include "ui/workspaces/workshop/extents/extents_overlay.h"
#include "ui/workspaces/workshop/fracture/fracture_overlay.h"
#include "ui/workspaces/workshop/portrait/portrait_overlay.h"
#include "ui/workspaces/workshop/pose_stages/game_stage_preview_overlay.h"
#include "ui/workspaces/workshop/scene_merge/scene_merge_overlay.h"
#include "ui/workspaces/workshop/scene_merge/scene_merge_window.h"
#include "ui/workspaces/workshop/soft_body/soft_overlay.h"
#include "ui/workspaces/workshop/soft_body/soft_strip.h"
#include "ui/workspaces/workshop/workshop_panel.h"
#include "ui/workspaces/workspace_ui.h"

#include <cstring>

namespace whiteout::flakes {

class ElementOverlay;
namespace shots {
struct WorkshopShots;
}

class WorkshopWorkspace final : public WorkspaceUi {
public:
    /// Soft Body's view chooses its points on the element levels' view (a
    /// service).
    WorkshopWorkspace(UiContext& ctx, ElementOverlay& elementOverlay);

    /// The Scene Merger's, the Portrait Maker's, Soft Body's, the Fracture's and
    /// Anim Layers', each in its own tool. None takes the frame's keys.
    bool Keys(const ShortcutFrame& keys) override;
    /// The Workshop group (workshop_ribbon.cpp).
    void Ribbon(UiFrame& frame) override;
    /// The panel, then Anim Layers' and Soft Body's strips.
    void Panels(UiFrame& frame) override;
    /// The Scene Merger's options.
    void Windows(UiFrame& frame) override;
    /// The tools' overlays.
    void View(ViewFrame& frame) override;
    bool WantsMouse() const override;
    /// The Merge Options' preview cell.
    bool RenderOffscreen(f32 dt) override;
    void Shutdown() override;
    /// The Fracture's picked plane, Soft Body's picked Drip site, else Anim
    /// Layers' selected weight keys.
    bool Delete(edit::EditSession& session) override;

    /// What the shell reads of the Portrait Maker by the module's type, until
    /// W2e: whether the view cube may turn the view, and the lighting the
    /// settings file keeps.
    const PortraitOverlay& Portrait() const {
        return portraitOverlay_;
    }

private:
    /// Its shot scenarios (harness/shots/shots_workshop.cpp).
    friend struct shots::WorkshopShots;

    void AnimationKeys(const ShortcutFrame& keys);
    void SceneMergeToolKeys(const ShortcutFrame& keys);
    void PortraitToolKeys(const ShortcutFrame& keys);
    void SoftBodyToolKeys(const ShortcutFrame& keys);
    void FractureToolKeys(const ShortcutFrame& keys);
    void AnimLayersToolKeys(const ShortcutFrame& keys);
    /// `--ui-shot`'s: the group's Tool menu held open, re-requested every
    /// frame, because a window appearing takes focus and closes popups.
    bool ShotHolds(const char* popupId) const {
        return shotPopup_ && std::strcmp(shotPopup_, popupId) == 0;
    }

    UiContext& ctx_;
    /// The Scene Merger's view: its groups picked and placed.
    SceneMergeOverlay sceneMergeOverlay_;
    /// Its Merge Options window, and the preview cell inside it.
    SceneMergeWindow sceneMergeWindow_;
    /// The Portrait Maker's view: the viewfinder through the portrait camera,
    /// and the portrait's lighting while it is up.
    PortraitOverlay portraitOverlay_;
    /// The Fracture's view: the meshes to break, then the draft's pieces.
    FractureOverlay fractureOverlay_;
    /// The Extents tool's view: the boxes the model states, around it.
    ExtentsOverlay extentsOverlay_;
    StagePreviewOverlay stagePreviewOverlay_;
    /// Soft Body's view: the points chosen, then the body's softness and its
    /// lumps. Before the panel, which reads it.
    SoftOverlay softOverlay_;
    LayerStrip layerStrip_;
    SoftStrip softStrip_;
    /// The panel: the tool, and under it the tool's own; Anim Transfer's is
    /// the donor and its equivalence tree.
    WorkshopPanel workshopPanel_;
    const char* shotPopup_ = nullptr;
};

} // namespace whiteout::flakes
