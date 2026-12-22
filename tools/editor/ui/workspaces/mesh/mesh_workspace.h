#pragma once

// The Mesh workspace to the shell (EDIT_MODE_MESH_DESIGN.md,
// EDIT_MODE_MODELLING_DESIGN.md): its panel, its wheel, and its keys. Its
// views are the mesh and element overlays, services UV, Normals and Physics
// share.

#include "ui/workspaces/mesh/mesh_panel.h"
#include "ui/workspaces/mesh/mesh_wheel.h"
#include "ui/workspaces/workspace_ui.h"

namespace whiteout::flakes {

class CurveEditor;
class ElementOverlay;
class MeshOverlay;
namespace edit {
enum class MeshLevel : u8;
}
namespace shots {
struct MeshShots;
}

class MeshWorkspace final : public WorkspaceUi {
public:
    /// Its keys run the element levels' tools and the mesh overlay's picks; its
    /// panel keys a mesh's animated fields in the Curve Editor (services all).
    MeshWorkspace(UiContext& ctx, ElementOverlay& elementOverlay, MeshOverlay& meshOverlay, CurveEditor& curveEditor);

    /// The keys a drag in flight answers: Cancel, which puts it back, and soft
    /// selection's, which change what it takes with it.
    bool HeldKeys(const DocumentState& state, const ImGuiIO& io) override;
    bool Keys(const ShortcutFrame& keys) override;
    bool SelectionBounds(ui::WorldBox& box) override;
    /// The Level group, then the level's own (mesh_ribbon.cpp,
    /// mesh_level_ribbon.cpp).
    void Ribbon(UiFrame& frame) override;
    void Panels(UiFrame& frame) override;
    /// Its wheel, after the element view's own claims on the button.
    void View(ViewFrame& frame) override;
    void StandDown(UiFrame& frame) override;
    /// The selected meshes at the Mesh level, after the question (§7.5).
    bool Delete(edit::EditSession& session) override;
    bool ShowAll() override;

private:
    /// Its shot scenarios (harness/shots/shots_mesh.cpp).
    friend struct shots::MeshShots;

    /// The modelling tools' keys (EDIT_MODE_MODELLING_DESIGN.md §5.2), true when
    /// one of them ran.
    bool ToolKeys(edit::EditSession& session);
    /// Soft selection's and snapping's keys (§5.8, §5.10), which answer mid-drag
    /// too.
    bool DragKeys(edit::EditSession& session);

    // ---- The Mesh level (EDIT_MODE_MESH_DESIGN.md §2.3) ----
    /// All, None, Invert and By Material, over meshes.
    void BuildMeshSelectionGroup();
    /// Merge, disabled with its refusal as the tooltip while one applies, and
    /// beside it Duplicate and Delete over the selected meshes (§7.5).
    void BuildMeshGroup();
    /// The Mesh level's gizmo: Move, Rotate, Scale, Space and the grid snap,
    /// over whole meshes (EDIT_MODE_MODELLING_UX_DESIGN.md §7.5).
    void BuildMeshTransformGroup();
    // ---- The levels (EDIT_MODE_MODELLING_DESIGN.md §5.1) ----
    /// Mesh, Vertex, Edge, Border and Polygon: five toggles, keys 5 and 1-4.
    void BuildMeshLevelGroup();
    /// The Mesh level's Create, Topology and LODs groups.
    void BuildMeshLevelExtras();
    /// An element level's Selection, Transform and own groups.
    void BuildElementLevelGroups(edit::MeshLevel level);
    void BuildElementSelectionGroup(edit::MeshLevel level);

    UiContext& ctx_;
    ElementOverlay& elementOverlay_;
    MeshOverlay& meshOverlay_;
    /// The right-edge panel.
    MeshPanel panel_;
    /// The quick right click (EDIT_MODE_MODELLING_DESIGN.md §5.7), holding the
    /// level's own tools.
    MeshWheel wheel_;
};

} // namespace whiteout::flakes
