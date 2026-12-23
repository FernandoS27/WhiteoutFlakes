// The Materials workspace's key: its section of `ViewerUI::HandleShortcuts`.

#include "ui/workspaces/materials/materials_workspace.h"

#include "ui/hotkeys.h"
#include "ui/shortcut_frame.h"
#include "ui/workspaces/materials/material_panel.h"

namespace whiteout::flakes {

using hotkeys::Hotkey;
using hotkeys::Pressed;

bool MaterialsWorkspace::Keys(const ShortcutFrame& keys) {
    const DocumentState& state = keys.state;
    const bool editing = keys.editing;
    if (editing && state.workspace == Workspace::Materials && Pressed(Hotkey::Rename)) {
        panel_.BeginRename();
        return true;
    }
    if (editing && state.workspace == Workspace::Materials && !keys.asking) {
        if (Pressed(Hotkey::LayerCopy)) {
            panel_.CopyLayers();
            return true;
        }
        if (Pressed(Hotkey::LayerPaste)) {
            panel_.PasteLayers();
            return true;
        }
    }
    return false;
}

} // namespace whiteout::flakes
