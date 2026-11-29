// The Materials workspace's key: its section of `ViewerUI::HandleShortcuts`.

#include "ui/viewer_ui.h"

#include "ui/hotkeys.h"
#include "ui/shortcut_frame.h"

namespace whiteout::flakes {

using hotkeys::Hotkey;
using hotkeys::Pressed;

bool ViewerUI::MaterialKeys(const ShortcutFrame& keys) {
    const DocumentState& state = keys.state;
    const bool editing = keys.editing;
    if (editing && state.workspace == Workspace::Materials && Pressed(Hotkey::Rename)) {
        materialPanel_.BeginRename();
        return true;
    }
    return false;
}

} // namespace whiteout::flakes
