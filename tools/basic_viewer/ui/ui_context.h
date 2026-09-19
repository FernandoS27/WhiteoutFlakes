#pragma once

// ============================================================================
// What every panel of the viewer's UI is handed: the app whose subsystems it
// drives, the frame's settings-changed flag, and the state the Animations
// workspace's panels share.
//
// A widget that changes a persisted setting marks the flag; ViewerUI writes the
// settings file once at the end of the frame when it is set, rather than every
// widget saving on its own.
// ============================================================================

#include "ui/live_mesh.h"
#include "ui/live_tint.h"

namespace whiteout::flakes {

class ViewerApp;

struct UiContext {
    ViewerApp& app;
    bool settingsDirty = false;
    /// File ▸ Close Editor was picked. Raised inside the ribbon's own popup and
    /// consumed by ViewerUI after the ribbon is built, because discarding the
    /// buffer reloads the document and a menu cannot do that from inside itself.
    bool closeEditorRequested = false;
    /// The live mesh every transform drag of the Animations workspace hands its
    /// nodes to: the gizmo's, the right panel's fields, a curve window's.
    LiveMesh liveMesh;
    /// The live tint the Mesh workspace's colour and alpha drags hand their
    /// meshes to.
    LiveTint liveTint;

    void MarkSettingsDirty() {
        settingsDirty = true;
    }
};

} // namespace whiteout::flakes
