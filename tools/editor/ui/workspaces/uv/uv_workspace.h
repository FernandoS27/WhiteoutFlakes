#pragma once

// The UV workspace to the shell (EDIT_MODE_UV_DESIGN.md §10): its panel, its
// ribbon groups, the UV window over the view, its 3D view and wheel, and its
// keys.

#include "ui/workspaces/uv/uv_overlay.h"
#include "ui/workspaces/uv/uv_panel.h"
#include "ui/workspaces/uv/uv_ribbon.h"
#include "ui/workspaces/uv/uv_wheel.h"
#include "ui/workspaces/uv/uv_window.h"
#include "ui/workspaces/workspace_ui.h"

namespace whiteout::flakes {

class ElementOverlay;
class MaterialPanel;
class MeshOverlay;
namespace shots {
struct UvShots;
}

class UvWorkspace final : public WorkspaceUi {
public:
    /// Its view runs on the element views; its panel holds the Materials
    /// workspace's for a set's image (§10).
    UvWorkspace(UiContext& ctx, ElementOverlay& elements, MeshOverlay& meshes, MaterialPanel& materials);

    bool Keys(const ShortcutFrame& keys) override;
    void Ribbon(UiFrame& frame) override;
    void Panels(UiFrame& frame) override;
    void Windows(UiFrame& frame) override;
    void View(ViewFrame& frame) override;
    void StandDown(UiFrame& frame) override;
    bool WantsMouse() const override;
    bool RenderOffscreen(f32 dt) override;

private:
    /// Its shot scenarios (harness/shots/shots_uv.cpp).
    friend struct shots::UvShots;

    UvOverlay overlay_;
    UvWindow window_;
    UvPanel panel_;
    UvWheel wheel_;
    UvRibbon ribbon_;
    /// Frame falls back on it at the Mesh level, or with nothing selected.
    MeshOverlay& meshes_;
};

} // namespace whiteout::flakes
