#include "ui/workspaces/normals/normals_workspace.h"

#include "edit/edit_session.h"
#include "edit/element_selection.h"
#include "edit/normals_state.h"
#include "ui/switch_bar.h"

namespace whiteout::flakes {

NormalsWorkspace::NormalsWorkspace(UiContext& ctx, ElementOverlay& elements, MeshOverlay& meshes)
    : WorkspaceUi(Workspace::Normals), overlay_(ctx, elements, meshes), panel_(ctx, overlay_), ribbon_(ctx, overlay_),
      wheel_(ctx, overlay_, meshes), meshes_(meshes) {}

void NormalsWorkspace::Ribbon(UiFrame&) {
    ribbon_.Build();
}

void NormalsWorkspace::Panels(UiFrame&) {
    panel_.Build();
}

void NormalsWorkspace::View(ViewFrame&) {
    overlay_.Build();
    // Last in the button's queue, for the node wheel's reason: it reads the
    // overlay's own claims on the button this frame rather than a frame late.
    wheel_.Build();
}

void NormalsWorkspace::StandDown(UiFrame&) {
    overlay_.StandDown();
    wheel_.StandDown();
}

bool NormalsWorkspace::WantsMouse() const {
    return overlay_.WantsMouse();
}

bool NormalsWorkspace::SwitchSquares(bool levels, edit::EditSession& session, std::vector<SwitchSquare>& out,
                                     i32* current) {
    using H = hotkeys::Hotkey;
    using I = ui::Icon;
    if (!overlay_.Active())
        return true;
    // Each square, and whether it is the one in use.
    const auto add = [&](I icon, const char* name, H runs, bool inUse) {
        if (inUse)
            *current = static_cast<i32>(out.size());
        out.push_back({icon, name, runs});
    };
    const edit::NormalsViewOptions& view = overlay_.Options(session);
    if (!levels) {
        add(I::Pointer, "edit.normals.tool.select", H::NormalsSelectTool, view.tool == edit::NormalsTool::Select);
        add(I::Move, "edit.normals.aim", H::NormalsAim, view.tool == edit::NormalsTool::Aim);
        add(I::Rotate, "edit.normals.rotate", H::NormalsRotate, view.tool == edit::NormalsTool::Rotate);
    } else {
        // Auto is lit with the kind it took, as the ribbon's is.
        const edit::MeshLevel level = session.Level();
        const bool automatic = view.autoLevel && level != edit::MeshLevel::Mesh && level != edit::MeshLevel::Vertex;
        add(I::MeshLevel, "edit.mesh.level.mesh", H::LevelMesh, level == edit::MeshLevel::Mesh);
        add(I::Auto, "edit.normals.level.auto", H::NormalsLevelAuto, automatic);
        add(I::Vertex, "edit.mesh.level.vertex", H::Level1, level == edit::MeshLevel::Vertex);
        add(I::Edge, "edit.mesh.level.edge", H::Level2, !automatic && level == edit::MeshLevel::Edge);
        add(I::Polygon, "edit.mesh.level.polygon", H::Level3, !automatic && level == edit::MeshLevel::Polygon);
    }
    return true;
}

} // namespace whiteout::flakes
