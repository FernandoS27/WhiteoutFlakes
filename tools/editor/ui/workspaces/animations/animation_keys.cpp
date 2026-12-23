// The Animations workspace's keys: the animation manager's, the TVAnim
// Editor's, the timeline's, and the gizmo's and the view's it shares with Nodes.

#include "ui/workspaces/animations/animations_workspace.h"

#include "app/viewer_app.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/timeline_state.h"
#include "edit/transform_options.h"
#include "ui/hotkeys.h"
#include "ui/services/animation_manager.h"
#include "ui/services/node_keys.h"
#include "ui/services/node_overlay.h"
#include "ui/shortcut_frame.h"
#include "ui/ui_layout.h"
#include "ui/workspaces/animations/animation_timeline.h"
#include "ui/workspaces/animations/tvanim_window.h"

namespace whiteout::flakes {

using hotkeys::Hotkey;
using hotkeys::Pressed;

bool AnimationsWorkspace::ManagerKeys(const ShortcutFrame& keys) {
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
void AnimationsWorkspace::TimelineKeys(const ShortcutFrame& keys) {
    edit::EditSession* session = keys.session;
    const bool animations = keys.In(Workspace::Animations);
    if (animations) {
        if (Pressed(Hotkey::SetKey))
            timeline_.SetKey();
        // Where the timeline's button is lit: with nodes selected.
        if (Pressed(Hotkey::CopyKey) && !session->Selection().Empty())
            ctx_.createKeyRequested = true;
        if (Pressed(Hotkey::MulticopyKeys) && !session->Selection().Empty())
            ctx_.multicopyKeysRequested = true;
        if (!keys.asking && Pressed(Hotkey::KeysCopy))
            timeline_.CopyKeys();
        else if (!keys.asking && Pressed(Hotkey::KeysPaste))
            timeline_.PasteKeys();
        if (Pressed(Hotkey::Tween) && !session->Selection().Empty())
            ctx_.tweenRequested = true;
        if (Pressed(Hotkey::MirrorDrag))
            session->Gizmo().mirrorDrag = !session->Gizmo().mirrorDrag;
        if (Pressed(Hotkey::SteppedPreview))
            session->Timeline().stepped = !session->Timeline().stepped;
        if (Pressed(Hotkey::GoToStart))
            timeline_.GoToStart();
        else if (Pressed(Hotkey::GoToEnd))
            timeline_.GoToEnd();
        if (Pressed(Hotkey::PlayPause))
            timeline_.TogglePlay();
        if (Pressed(Hotkey::StepBack, true))
            timeline_.Step(-1);
        if (Pressed(Hotkey::StepForward, true))
            timeline_.Step(1);
        if (Pressed(Hotkey::PreviousKey, true))
            timeline_.SeekAdjacentKey(-1);
        if (Pressed(Hotkey::NextKey, true))
            timeline_.SeekAdjacentKey(1);
    }
}

// In the order they ran when Materials', Effects', Physics' and the Workshop's
// sat between them, which take nothing here: the animation manager's, the
// TVAnim Editor's strip, the gizmo's, the timeline's, then the view's.
bool AnimationsWorkspace::Keys(const ShortcutFrame& keys) {
    if (!keys.In(Workspace::Animations))
        return false;
    if (ManagerKeys(keys))
        return true;
    // The TVAnim Editor's strip, the window's own while the pointer is over
    // its canvas (EDIT_MODE_TVANIM_DESIGN.md §2.2), as the UV window's is.
    if (tvAnim_.Hovered() && tvAnim_.HandleKeys())
        return true;
    // Over the timeline the view's two frame keys are its own: what is picked on
    // it, and the whole animation.
    if (timeline_.Hovered()) {
        const bool framed = Pressed(Hotkey::Frame);
        if (framed || Pressed(Hotkey::FrameAll)) {
            framed ? timeline_.FrameKeys() : timeline_.ShowWhole();
            return true;
        }
    }
    if (Pressed(Hotkey::TvAnimOpen))
        ctx_.ToggleTvAnim();
    node_keys::ToolKeys(keys, ctx_);
    TimelineKeys(keys);
    return node_keys::ViewKeys(keys, ctx_, nodeOverlay_, nodeList_);
}

bool AnimationsWorkspace::OwnsFrameAll() const {
    return timeline_.Hovered();
}

bool AnimationsWorkspace::SelectionBounds(ui::WorldBox& box) {
    const edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session || !session->Nodes() || session->Selection().Empty())
        return false;
    return ui::MeasureFrame(box, [this] { nodeOverlay_.FrameSelection(); });
}

} // namespace whiteout::flakes
