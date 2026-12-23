#pragma once

// ============================================================================
// What ViewerUI asks of a workspace (MAINTAINABILITY_REDESIGN.md §4.2): the
// panels, overlays, wheel and strips that are its alone, and its keys, behind
// one interface, called in the frame's order (ui/viewer_frame.cpp). What two
// or more workspaces use is a service (ui/services/), which the shell owns and
// hands to each workspace that uses it when it is made. A workspace with
// nothing of its own is this base class.
// ============================================================================

#include "documents/workspace.h"
#include "ui/ui_context.h"
#include "whiteout/flakes/types.h"

#include <vector>

struct ImGuiIO;

namespace whiteout::flakes::ui {
struct WorldBox; // ui/ui_layout.h
}

namespace whiteout::flakes {

namespace edit {
class EditSession;
}
struct DocumentState;
struct ShortcutFrame;
struct SwitchSquare;
struct UiFrame;
struct ViewFrame;

class WorkspaceUi {
public:
    explicit WorkspaceUi(Workspace workspace) : workspace_(workspace) {}
    virtual ~WorkspaceUi() = default;
    WorkspaceUi(const WorkspaceUi&) = delete;
    WorkspaceUi& operator=(const WorkspaceUi&) = delete;

    Workspace Id() const {
        return workspace_;
    }

    // ---- The frame, in its order ----
    /// Before the shell's guard on the keys: a held mode, a drag's Cancel.
    /// True when it took the frame's keys.
    virtual bool HeldKeys(const DocumentState&, const ImGuiIO&) {
        return false;
    }
    /// Its keys (ui/<name>_keys.cpp); true when one ran.
    virtual bool Keys(const ShortcutFrame&) {
        return false;
    }
    virtual void Ribbon(UiFrame&) {}
    /// Its docked panels, strips and timelines.
    virtual void Panels(UiFrame&) {}
    /// What steers the camera after the view's bar: Auto Camera.
    virtual void SteerCamera(UiFrame&) {}
    /// Its floating windows, among the shell's, before the tray.
    virtual void Windows(UiFrame&) {}
    /// Its overlays, then its wheel.
    virtual void View(ViewFrame&) {}
    /// Every frame it is not the one shown: what its views published goes.
    virtual void StandDown(UiFrame&) {}

    // ---- Asked by the shell ----
    virtual bool WantsMouse() const {
        return false;
    }
    virtual bool WantsScroll() const {
        return false;
    }
    /// Esc, after the tool in hand; true when it put something down.
    virtual bool Cancel() {
        return false;
    }
    /// Whether Frame All is this workspace's own where the pointer is, over a
    /// strip that frames itself; the view's, which every workspace has, if not.
    virtual bool OwnsFrameAll() const {
        return false;
    }
    /// Before Undo, Redo or a save: a live edit lands first.
    virtual void SettleLive() {}
    /// Last frame's go-to: show the object in its panel.
    virtual void Show(const UiContext::GoToRequest&) {}
    /// After the frame's draw data, before the main pass: true when it changed
    /// the active scene, which the host publishes again.
    virtual bool RenderOffscreen(f32) {
        return false;
    }
    /// What it holds on the device, freed while the device is alive.
    virtual void Shutdown() {}

    // ---- Interim, until the workspace's verbs (V1) ----
    /// The switch bar's squares (ui/switch_bar.h): Back's levels when the
    /// first argument is true, else Forward's tools, appended to the list,
    /// with the one in use written to the last (-1 for none). False where the
    /// bar still switches over the workspace by name.
    virtual bool SwitchSquares(bool, edit::EditSession&, std::vector<SwitchSquare>&, i32*) {
        return false;
    }
    /// The shell's Delete in this workspace, which the shell asks by its
    /// name: true when it took the key, false to let the sections after it run.
    virtual bool Delete(edit::EditSession&) {
        return false;
    }
    /// The view's bar's Show All, where the workspace keeps the hidden geosets
    /// itself: true when it showed them, false to let the bar clear the set.
    virtual bool ShowAll() {
        return false;
    }
    /// What Orbit Around Selection turns about: the box the workspace's Frame
    /// would frame for what is selected, measured through ui::MeasureFrame.
    /// False with nothing selected, where Frame would take in everything.
    virtual bool SelectionBounds(ui::WorldBox&) {
        return false;
    }

private:
    Workspace workspace_;
};

} // namespace whiteout::flakes
