// The keys of the Workshop's tools that have their own: their sections of
// `ViewerUI::HandleShortcuts`.

#include "ui/viewer_ui.h"

#include "app/viewer_app.h"
#include "documents/workshop_state.h"
#include "edit/edit_document.h"
#include "edit/fracture_draft.h"
#include "edit/transform_options.h"
#include "ui/hotkeys.h"
#include "ui/shortcut_frame.h"
#include "ui/ui_layout.h"

#include <algorithm>

namespace whiteout::flakes {

using hotkeys::Hotkey;
using hotkeys::Pressed;

// The Scene Merger's gizmo, its group's framing, and letting the group go.
void ViewerUI::SceneMergeToolKeys(const ShortcutFrame& keys) {
    const DocumentState& state = keys.state;
    const bool editing = keys.editing;
    if (editing && state.workspace == Workspace::Workshop && state.workshop->tool == WorkshopState::Tool::SceneMerge) {
        WorkshopState& ws = ctx_.app.Edit().Workshop();
        if (Pressed(Hotkey::Move))
            ws.mergeTool = edit::TransformTool::Move;
        else if (Pressed(Hotkey::Rotate))
            ws.mergeTool = edit::TransformTool::Rotate;
        else if (Pressed(Hotkey::Scale))
            ws.mergeTool = edit::TransformTool::Scale;
        else if (Pressed(Hotkey::Frame))
            SceneMergeOverlay::FrameGroup(ctx_.app);
        else if (Pressed(Hotkey::Cancel) && !ws.mergeDragging)
            ws.group.clear();
    }
}

// The Portrait Maker's camera, aimed at the subject again.
void ViewerUI::PortraitToolKeys(const ShortcutFrame& keys) {
    const DocumentState& state = keys.state;
    const bool editing = keys.editing;
    if (editing && state.workspace == Workspace::Workshop && state.workshop->tool == WorkshopState::Tool::Portrait &&
        Pressed(Hotkey::Frame))
        PortraitOverlay::FrameSubject(ctx_.app);
}

// Soft Body: its region framed, its tools taken up and put down.
void ViewerUI::SoftBodyToolKeys(const ShortcutFrame& keys) {
    const DocumentState& state = keys.state;
    const bool editing = keys.editing;
    if (editing && state.workspace == Workspace::Workshop && state.workshop->tool == WorkshopState::Tool::SoftBody) {
        WorkshopState::Soft& soft = ctx_.app.Edit().Workshop().soft;
        if (Pressed(Hotkey::Frame))
            softOverlay_.FrameRegion();
        else if (Pressed(Hotkey::Cancel))
            softOverlay_.StepBack();
        else if (Pressed(Hotkey::SoftChoose) && soft.body == 0)
            soft.choosing = !soft.choosing;
        else if (Pressed(Hotkey::SoftPaint) && soft.body != 0)
            soft.TogglePaint();
        // Its strip's transport, on the timeline's own keys.
        if (ui::SoftStripUp(ctx_.app)) {
            if (Pressed(Hotkey::GoToStart))
                softStrip_.GoToStart();
            else if (Pressed(Hotkey::GoToEnd))
                softStrip_.GoToEnd();
            if (Pressed(Hotkey::PlayPause))
                softStrip_.TogglePlay();
            if (Pressed(Hotkey::StepBack, true))
                softStrip_.Step(-1);
            if (Pressed(Hotkey::StepForward, true))
                softStrip_.Step(1);
        }
    }
}

// The Fracture's targets framed, and its picked pieces let go.
void ViewerUI::FractureToolKeys(const ShortcutFrame& keys) {
    const DocumentState& state = keys.state;
    const bool editing = keys.editing;
    if (editing && state.workspace == Workspace::Workshop && state.workshop->tool == WorkshopState::Tool::Fracture) {
        if (Pressed(Hotkey::Frame))
            FractureOverlay::FrameTargets(ctx_.app);
        else if (Pressed(Hotkey::Cancel))
            FractureOverlay::StepBack(ctx_.app);
        else if (const bool move = Pressed(Hotkey::Move), turn = Pressed(Hotkey::Rotate);
                 move || turn || Pressed(Hotkey::Scale)) {
            // In Slices, with the start closed, the gizmo is the picked
            // plane's: W moves it, E turns it and R sizes it. Else W shows
            // the start.
            WorkshopState::Fracture& fracture = ctx_.app.Edit().Workshop().fracture;
            if (fracture.settings.method != 0 && !fracture.blastShown)
                fracture.planeTool = move ? 0 : turn ? 1 : 2;
            else if (move)
                fracture.blastShown = true;
        } else if (Pressed(Hotkey::FractureStatic))
            ctx_.app.Edit().SetFracturePicksStatic(true);
        else if (Pressed(Hotkey::FractureDynamic))
            ctx_.app.Edit().SetFracturePicksStatic(false);
        else if (Pressed(Hotkey::FracturePickMeshes))
            ctx_.app.Edit().Workshop().fracture.picking = true;
        else if (Pressed(Hotkey::FracturePickPieces))
            ctx_.app.Edit().Workshop().fracture.picking = false;
        // Simulate's transport, while it is open.
        WorkshopState::Fracture& f = ctx_.app.Edit().Workshop().fracture;
        if (f.simulate && f.draft && f.draft->made.clip < f.draft->document.clips.size()) {
            const f32 end = f.draft->document.clips[f.draft->made.clip].duration;
            const f32 step = f.recording ? f.recording->dt : 1.0f / 60.0f;
            if (Pressed(Hotkey::PlayPause))
                f.playing = !f.playing;
            else if (Pressed(Hotkey::GoToStart))
                f.playhead = 0.0f;
            else if (Pressed(Hotkey::GoToEnd))
                f.playhead = end;
            else if (Pressed(Hotkey::StepBack, true) || Pressed(Hotkey::StepForward, true)) {
                f.playing = false;
                f.playhead = std::clamp(f.playhead + (Pressed(Hotkey::StepBack, true) ? -step : step), 0.0f, end);
            }
        }
    }
}

// The same transport keys drive Anim Layers' strip, while it is up.
void ViewerUI::AnimLayersToolKeys(const ShortcutFrame& keys) {
    const DocumentState& state = keys.state;
    const bool editing = keys.editing;
    if (editing && state.workspace == Workspace::Workshop && state.workshop->tool == WorkshopState::Tool::AnimLayers) {
        if (Pressed(Hotkey::GoToStart))
            layerStrip_.GoToStart();
        else if (Pressed(Hotkey::GoToEnd))
            layerStrip_.GoToEnd();
        if (Pressed(Hotkey::PlayPause))
            layerStrip_.TogglePlay();
        if (Pressed(Hotkey::StepBack, true))
            layerStrip_.Step(-1);
        if (Pressed(Hotkey::StepForward, true))
            layerStrip_.Step(1);
    }
}

} // namespace whiteout::flakes
