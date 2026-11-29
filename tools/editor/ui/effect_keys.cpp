// The Effects workspace's keys: its section of `ViewerUI::HandleShortcuts`.

#include "ui/viewer_ui.h"

#include "app/viewer_app.h"
#include "edit/edit_session.h"
#include "edit/effect_view.h"
#include "ui/hotkeys.h"
#include "ui/shortcut_frame.h"

#include <algorithm>

namespace whiteout::flakes {

using hotkeys::Hotkey;
using hotkeys::Pressed;

// The Effects workspace (EDIT_MODE_EFFECTS_DESIGN.md §2.6): the stage's
// transport, the list's walk and the stage's speed.
bool ViewerUI::EffectKeys(const ShortcutFrame& keys) {
    edit::EditSession* session = keys.session;
    const DocumentState& state = keys.state;
    const bool editing = keys.editing;
    if (editing && state.workspace == Workspace::Effects) {
        edit::EffectViewOptions& view = session->EffectView();
        bool ran = true;
        if (Pressed(Hotkey::Rename))
            effectPanel_.BeginRename();
        else if (Pressed(Hotkey::PlayPause))
            effectStage_.PlayPause();
        else if (Pressed(Hotkey::GoToStart))
            effectStage_.Restart();
        else if (Pressed(Hotkey::StepBack, true))
            effectStage_.StepBack();
        else if (Pressed(Hotkey::StepForward, true))
            effectStage_.Step();
        else if (Pressed(Hotkey::Frame))
            effectStage_.Frame();
        else if (Pressed(Hotkey::EffectsPrevious, true))
            effectPanel_.SelectAdjacent(-1);
        else if (Pressed(Hotkey::EffectsNext, true))
            effectPanel_.SelectAdjacent(1);
        else if (Pressed(Hotkey::EffectsSlower))
            view.speed = view.speed > 0 ? view.speed - 1 : 0;
        else if (Pressed(Hotkey::EffectsFaster))
            view.speed = std::min(view.speed + 1, 3u);
        else if (Pressed(Hotkey::EffectsTool1))
            view.tool = 0;
        else if (Pressed(Hotkey::EffectsTool2))
            view.tool = 1;
        else if (Pressed(Hotkey::EffectsTool3))
            view.tool = 2;
        else if (Pressed(Hotkey::EffectsTool4))
            view.tool = 3;
        else if (Pressed(Hotkey::EffectsTool5))
            view.tool = 4;
        else if (Pressed(Hotkey::EffectsTool6))
            view.tool = 5;
        else
            ran = false;
        if (ran)
            return true;
    }
    return false;
}

} // namespace whiteout::flakes
