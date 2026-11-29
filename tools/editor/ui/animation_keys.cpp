// The Animations workspace's keys: its sections of `ViewerUI::HandleShortcuts`.

#include "ui/viewer_ui.h"

#include "edit/edit_session.h"
#include "edit/timeline_state.h"
#include "edit/transform_options.h"
#include "ui/hotkeys.h"
#include "ui/shortcut_frame.h"

namespace whiteout::flakes {

using hotkeys::Hotkey;
using hotkeys::Pressed;

bool ViewerUI::AnimationManagerKeys(const ShortcutFrame& keys) {
    const DocumentState& state = keys.state;
    const bool editing = keys.editing;
    if (editing && state.workspace == Workspace::Animations && animationManager_.HadFocus() &&
        Pressed(Hotkey::SelectAll)) {
        animationManager_.PickAll();
        return true;
    }
    return false;
}

// The timeline's keys (EDIT_MODE_ANIMATIONS_DESIGN.md §2.4), in Animations
// only. The transport's defaults are characters, so each works wherever
// the layout puts it, and the OS repeats a held one.
void ViewerUI::TimelineKeys(const ShortcutFrame& keys) {
    edit::EditSession* session = keys.session;
    const bool animations = keys.In(Workspace::Animations);
    if (animations) {
        if (Pressed(Hotkey::SetKey))
            animationTimeline_.SetKey();
        // Where the timeline's button is lit: with nodes selected.
        if (Pressed(Hotkey::CopyKey) && !session->Selection().Empty())
            ctx_.createKeyRequested = true;
        if (Pressed(Hotkey::MulticopyKeys) && !session->Selection().Empty())
            ctx_.multicopyKeysRequested = true;
        if (Pressed(Hotkey::Tween) && !session->Selection().Empty())
            ctx_.tweenRequested = true;
        if (Pressed(Hotkey::MirrorDrag))
            session->Gizmo().mirrorDrag = !session->Gizmo().mirrorDrag;
        if (Pressed(Hotkey::SteppedPreview))
            session->Timeline().stepped = !session->Timeline().stepped;
        if (Pressed(Hotkey::GoToStart))
            animationTimeline_.GoToStart();
        else if (Pressed(Hotkey::GoToEnd))
            animationTimeline_.GoToEnd();
        if (Pressed(Hotkey::PlayPause))
            animationTimeline_.TogglePlay();
        if (Pressed(Hotkey::StepBack, true))
            animationTimeline_.Step(-1);
        if (Pressed(Hotkey::StepForward, true))
            animationTimeline_.Step(1);
        if (Pressed(Hotkey::PreviousKey, true))
            animationTimeline_.SeekAdjacentKey(-1);
        if (Pressed(Hotkey::NextKey, true))
            animationTimeline_.SeekAdjacentKey(1);
    }
}

} // namespace whiteout::flakes
