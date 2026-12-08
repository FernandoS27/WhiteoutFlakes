#pragma once

// The Normals workspace to the shell (EDIT_MODE_NORMALS_DESIGN.md): its panel,
// its ribbon groups, its view and wheel, and its keys.

#include "ui/workspaces/normals/normals_overlay.h"
#include "ui/workspaces/normals/normals_panel.h"
#include "ui/workspaces/normals/normals_ribbon.h"
#include "ui/workspaces/normals/normals_wheel.h"
#include "ui/workspaces/workspace_ui.h"

namespace whiteout::flakes {

class ElementOverlay;
class MeshOverlay;
namespace shots {
struct NormalsShots;
}

class NormalsWorkspace final : public WorkspaceUi {
public:
    /// Its view runs on the element views (EDIT_MODE_NORMALS_DESIGN.md §6),
    /// and hands the Mesh level to the Mesh overlay.
    NormalsWorkspace(UiContext& ctx, ElementOverlay& elements, MeshOverlay& meshes);

    bool Keys(const ShortcutFrame& keys) override;
    bool SelectionBounds(ui::WorldBox& box) override;
    void Ribbon(UiFrame& frame) override;
    void Panels(UiFrame& frame) override;
    void View(ViewFrame& frame) override;
    void StandDown(UiFrame& frame) override;
    bool WantsMouse() const override;
    bool SwitchSquares(bool levels, edit::EditSession& session, std::vector<SwitchSquare>& out,
                       i32* current) override;

private:
    /// Its shot scenarios (harness/shots/shots_normals.cpp).
    friend struct shots::NormalsShots;

    NormalsOverlay overlay_;
    NormalsPanel panel_;
    NormalsRibbon ribbon_;
    NormalsWheel wheel_;
    /// Frame falls back on it with nothing selected at an element level.
    MeshOverlay& meshes_;
};

} // namespace whiteout::flakes
