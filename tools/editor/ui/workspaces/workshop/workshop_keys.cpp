// The keys of the Workshop's tools that have their own: its module's `Keys`,
// called where `ViewerUI::HandleShortcuts` called the five sections.

#include "ui/workspaces/workshop/workshop_workspace.h"

#include "app/viewer_app.h"
#include "documents/playback_controller.h"
#include "documents/workshop_state.h"
#include "edit/edit_document.h"
#include "edit/element_selection.h"
#include "edit/edit_session.h"
#include "edit/fracture_draft.h"
#include "edit/soft_state.h"
#include "edit/transform_options.h"
#include "ui/hotkeys.h"
#include "ui/shortcut_frame.h"
#include "ui/ui_layout.h"
#include "ui/workspaces/workshop/anim_layers/layer_strip.h"
#include "ui/workspaces/workshop/fracture/fracture_overlay.h"
#include "ui/workspaces/workshop/portrait/portrait_overlay.h"
#include "ui/workspaces/workshop/scene_merge/scene_merge_overlay.h"
#include "ui/workspaces/workshop/soft_body/soft_overlay.h"
#include "ui/workspaces/workshop/soft_body/soft_strip.h"

#include <algorithm>

namespace whiteout::flakes {

using hotkeys::Hotkey;
using hotkeys::Pressed;

// In the order the shell called them. Each runs in its own tool alone, and
// none takes the frame's keys from the sections after it.
bool WorkshopWorkspace::Keys(const ShortcutFrame& keys) {
    // The main button at the panel's foot. The Merge Options has its own.
    if (keys.In(Workspace::Workshop) && !keys.asking && !keys.state.workshop->mergeOptions.open &&
        Pressed(Hotkey::Apply))
        workshopPanel_.PressMain();
    if (keys.In(Workspace::Workshop) && !keys.asking && Pressed(Hotkey::Rename))
        workshopPanel_.BeginRename();
    AnimationKeys(keys);
    SceneMergeToolKeys(keys);
    PortraitToolKeys(keys);
    SoftBodyToolKeys(keys);
    FractureToolKeys(keys);
    AnimLayersToolKeys(keys);
    return false;
}

// The animation the view plays, the one before or after: the ribbon's picker,
// or the strip's under Soft Body.
void WorkshopWorkspace::AnimationKeys(const ShortcutFrame& keys) {
    if (!keys.In(Workspace::Workshop) || keys.asking)
        return;
    const WorkshopState::Tool tool = keys.state.workshop->tool;
    const bool soft = tool == WorkshopState::Tool::SoftBody;
    if (!soft && !WorkshopState::PlaysTheModel(tool))
        return;
    const i32 step = Pressed(Hotkey::WorkshopPrevious, true) ? -1 : Pressed(Hotkey::WorkshopNext, true) ? 1 : 0;
    if (step == 0)
        return;
    if (soft) {
        softStrip_.StepClip(step);
        return;
    }
    PlaybackController& playback = ctx_.app.Playback();
    const i32 count = static_cast<i32>(playback.SequenceNames().size());
    const i32 next = playback.ActiveSequence() + step;
    if (next >= 0 && next < count)
        playback.SelectSequence(next);
}

// The Scene Merger's gizmo, its group's framing, and letting the group go.
void WorkshopWorkspace::SceneMergeToolKeys(const ShortcutFrame& keys) {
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
void WorkshopWorkspace::PortraitToolKeys(const ShortcutFrame& keys) {
    const DocumentState& state = keys.state;
    const bool editing = keys.editing;
    if (editing && state.workspace == Workspace::Workshop && state.workshop->tool == WorkshopState::Tool::Portrait &&
        Pressed(Hotkey::Frame))
        PortraitOverlay::FrameSubject(ctx_.app);
}

// Soft Body: its region framed, its tools taken up and put down.
void WorkshopWorkspace::SoftBodyToolKeys(const ShortcutFrame& keys) {
    const DocumentState& state = keys.state;
    const bool editing = keys.editing;
    if (editing && state.workspace == Workspace::Workshop && state.workshop->tool == WorkshopState::Tool::SoftBody) {
        WorkshopState::Soft& soft = ctx_.app.Edit().Workshop().soft;
        if (Pressed(Hotkey::Frame))
            softOverlay_.FrameRegion();
        else if (Pressed(Hotkey::Cancel)) {
            // The bake first: it is what is under way.
            if (EditService& edit = ctx_.app.Edit(); edit.BakingIn(state.edit->Serial()))
                edit.CancelBake();
            else
                softOverlay_.StepBack();
        } else if (Pressed(Hotkey::SoftChoose) && soft.body == 0)
            soft.choosing = !soft.choosing;
        else if (Pressed(Hotkey::SoftPaint) && soft.body != 0)
            soft.TogglePaint();
        else if (soft.painting) {
            // The brush by the steps Skin's takes, in the panel's own ranges.
            edit::SoftState& st = state.edit->State<edit::SoftState>();
            if (Pressed(Hotkey::SoftRadiusDown, true))
                st.brushPixels = std::clamp(st.brushPixels / 1.15f, 4.0f, 200.0f);
            else if (Pressed(Hotkey::SoftRadiusUp, true))
                st.brushPixels = std::clamp(st.brushPixels * 1.15f, 4.0f, 200.0f);
            else if (Pressed(Hotkey::SoftStrengthDown, true))
                st.brushStrength = std::clamp(st.brushStrength - 0.05f, 0.01f, 1.0f);
            else if (Pressed(Hotkey::SoftStrengthUp, true))
                st.brushStrength = std::clamp(st.brushStrength + 0.05f, 0.01f, 1.0f);
        }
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
void WorkshopWorkspace::FractureToolKeys(const ShortcutFrame& keys) {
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
        else if (Pressed(Hotkey::SelectAll))
            fractureOverlay_.Take(edit::ElementCommand::All);
        else if (Pressed(Hotkey::SelectNone))
            fractureOverlay_.Take(edit::ElementCommand::None);
        else if (Pressed(Hotkey::SelectInvert))
            fractureOverlay_.Take(edit::ElementCommand::Invert);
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
void WorkshopWorkspace::AnimLayersToolKeys(const ShortcutFrame& keys) {
    const DocumentState& state = keys.state;
    const bool editing = keys.editing;
    if (editing && state.workspace == Workspace::Workshop && state.workshop->tool == WorkshopState::Tool::AnimLayers) {
        if (Pressed(Hotkey::Cancel))
            workshopPanel_.StepBack();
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
