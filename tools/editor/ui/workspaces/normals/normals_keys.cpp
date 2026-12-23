// The Normals workspace's keys: its section of `ViewerUI::HandleShortcuts`.

#include "ui/workspaces/normals/normals_workspace.h"

#include "documents/document.h"
#include "edit/element_selection.h"
#include "edit/normals_state.h"
#include "ui/hotkeys.h"
#include "ui/services/mesh_overlay.h"
#include "ui/shortcut_frame.h"
#include "ui/ui_layout.h"
#include "ui/workspaces/normals/normals_overlay.h"

#include <utility>

namespace whiteout::flakes {

using hotkeys::Hotkey;
using hotkeys::Pressed;

// The Normals workspace's keys (EDIT_MODE_NORMALS_DESIGN.md §12): the
// levels and Auto, the three tools, then the verbs, each through the
// overlay so what it says is the notice.
bool NormalsWorkspace::Keys(const ShortcutFrame& keys) {
    const DocumentState& state = keys.state;
    const bool editing = keys.editing;
    if (editing && state.workspace == Workspace::Normals && overlay_.Active()) {
        constexpr std::pair<Hotkey, edit::MeshLevel> kLevels[] = {
            {Hotkey::Level1, edit::MeshLevel::Vertex},
            {Hotkey::Level2, edit::MeshLevel::Edge},
            // Both the UV hand's key for faces and the Mesh hand's.
            {Hotkey::Level3, edit::MeshLevel::Polygon},
            {Hotkey::Level4, edit::MeshLevel::Polygon},
            {Hotkey::LevelMesh, edit::MeshLevel::Mesh},
        };
        for (const auto& [hotkey, level] : kLevels) {
            if (Pressed(hotkey)) {
                overlay_.SetLevel(level);
                return true;
            }
        }
        if (Pressed(Hotkey::NormalsLevelAuto)) {
            overlay_.SetAuto();
            return true;
        }
        constexpr std::pair<Hotkey, edit::NormalsTool> kTools[] = {
            {Hotkey::NormalsSelectTool, edit::NormalsTool::Select},
            {Hotkey::NormalsAim, edit::NormalsTool::Aim},
            {Hotkey::NormalsRotate, edit::NormalsTool::Rotate},
        };
        for (const auto& [hotkey, tool] : kTools) {
            if (Pressed(hotkey)) {
                overlay_.SetTool(tool);
                return true;
            }
        }
        if (Pressed(Hotkey::Hard)) {
            overlay_.Hard(true);
            return true;
        }
        if (Pressed(Hotkey::Soft)) {
            overlay_.Hard(false);
            return true;
        }
        if (Pressed(Hotkey::NormalsAutoSmooth)) {
            overlay_.AutoSmooth();
            return true;
        }
        if (Pressed(Hotkey::NormalsGroup)) {
            overlay_.Group();
            return true;
        }
        if (Pressed(Hotkey::NormalsFavor)) {
            overlay_.Favor();
            return true;
        }
        if (Pressed(Hotkey::NormalsReset)) {
            overlay_.Reset();
            return true;
        }
        if (Pressed(Hotkey::Flip)) {
            overlay_.Flip();
            return true;
        }
        if (Pressed(Hotkey::NormalsCopy)) {
            overlay_.Copy();
            return true;
        }
        if (Pressed(Hotkey::NormalsPaste)) {
            overlay_.Paste();
            return true;
        }
        if (Pressed(Hotkey::RepeatCommand)) {
            overlay_.RunLast();
            return true;
        }
        if (Pressed(Hotkey::Frame)) {
            if (!overlay_.FrameSelection())
                meshes_.FrameSelection();
            return true;
        }
        // Hide, Isolate and Unhide All, over the meshes that hold what is
        // selected: the view's hidden set, as in Mesh.
        if (Pressed(Hotkey::Hide)) {
            meshes_.HideMeshes(overlay_.MeshesInHand());
            return true;
        }
        if (Pressed(Hotkey::Isolate)) {
            meshes_.IsolateMeshes(overlay_.MeshesInHand());
            return true;
        }
        if (Pressed(Hotkey::ShowAll)) {
            meshes_.ShowAll();
            return true;
        }
        constexpr std::pair<Hotkey, edit::ElementCommand> kSelect[] = {
            {Hotkey::SelectLinked, edit::ElementCommand::Linked}, {Hotkey::SelectLoop, edit::ElementCommand::Loop},
            {Hotkey::SelectRing, edit::ElementCommand::Ring},
            {Hotkey::SelectAll, edit::ElementCommand::All},       {Hotkey::SelectNone, edit::ElementCommand::None},
            {Hotkey::SelectInvert, edit::ElementCommand::Invert}, {Hotkey::SelectGrow, edit::ElementCommand::Grow},
            {Hotkey::SelectShrink, edit::ElementCommand::Shrink},
        };
        for (const auto& [hotkey, command] : kSelect) {
            if (Pressed(hotkey)) {
                overlay_.Select(command);
                return true;
            }
        }
    }
    return false;
}

bool NormalsWorkspace::SelectionBounds(ui::WorldBox& box) {
    return ui::MeasureFrame(box, [this] {
        if (!overlay_.FrameSelection())
            meshes_.FramePicked();
    });
}

} // namespace whiteout::flakes
