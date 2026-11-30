// The Normals workspace's keys: its section of `ViewerUI::HandleShortcuts`.

#include "ui/viewer_ui.h"

#include "edit/element_selection.h"
#include "edit/normals_state.h"
#include "ui/hotkeys.h"
#include "ui/shortcut_frame.h"

#include <utility>

namespace whiteout::flakes {

using hotkeys::Hotkey;
using hotkeys::Pressed;

// The Normals workspace's keys (EDIT_MODE_NORMALS_DESIGN.md §12): the
// levels and Auto, the three tools, then the verbs, each through the
// overlay so what it says is the notice.
bool ViewerUI::NormalsKeys(const ShortcutFrame& keys) {
    const DocumentState& state = keys.state;
    const bool editing = keys.editing;
    if (editing && state.workspace == Workspace::Normals && normalsOverlay_.Active()) {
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
                normalsOverlay_.SetLevel(level);
                return true;
            }
        }
        if (Pressed(Hotkey::NormalsLevelAuto)) {
            normalsOverlay_.SetAuto();
            return true;
        }
        constexpr std::pair<Hotkey, edit::NormalsTool> kTools[] = {
            {Hotkey::NormalsSelectTool, edit::NormalsTool::Select},
            {Hotkey::NormalsAim, edit::NormalsTool::Aim},
            {Hotkey::NormalsRotate, edit::NormalsTool::Rotate},
        };
        for (const auto& [hotkey, tool] : kTools) {
            if (Pressed(hotkey)) {
                normalsOverlay_.SetTool(tool);
                return true;
            }
        }
        if (Pressed(Hotkey::Hard)) {
            normalsOverlay_.Hard(true);
            return true;
        }
        if (Pressed(Hotkey::Soft)) {
            normalsOverlay_.Hard(false);
            return true;
        }
        if (Pressed(Hotkey::NormalsAutoSmooth)) {
            normalsOverlay_.AutoSmooth();
            return true;
        }
        if (Pressed(Hotkey::NormalsGroup)) {
            normalsOverlay_.Group();
            return true;
        }
        if (Pressed(Hotkey::NormalsFavor)) {
            normalsOverlay_.Favor();
            return true;
        }
        if (Pressed(Hotkey::NormalsReset)) {
            normalsOverlay_.Reset();
            return true;
        }
        if (Pressed(Hotkey::Flip)) {
            normalsOverlay_.Flip();
            return true;
        }
        if (Pressed(Hotkey::Frame)) {
            if (!normalsOverlay_.FrameSelection())
                meshOverlay_.FrameSelection();
            return true;
        }
        constexpr std::pair<Hotkey, edit::ElementCommand> kSelect[] = {
            {Hotkey::SelectLinked, edit::ElementCommand::Linked}, {Hotkey::SelectLoop, edit::ElementCommand::Loop},
            {Hotkey::SelectAll, edit::ElementCommand::All},       {Hotkey::SelectNone, edit::ElementCommand::None},
            {Hotkey::SelectInvert, edit::ElementCommand::Invert}, {Hotkey::SelectGrow, edit::ElementCommand::Grow},
            {Hotkey::SelectShrink, edit::ElementCommand::Shrink},
        };
        for (const auto& [hotkey, command] : kSelect) {
            if (Pressed(hotkey)) {
                normalsOverlay_.Select(command);
                return true;
            }
        }
    }
    return false;
}

} // namespace whiteout::flakes
