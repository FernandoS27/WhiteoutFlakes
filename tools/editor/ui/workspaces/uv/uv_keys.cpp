// The UV workspace's keys: its section of `ViewerUI::HandleShortcuts`.

#include "ui/workspaces/uv/uv_workspace.h"

#include "documents/document.h"
#include "edit/edit_session.h"
#include "edit/element_selection.h"
#include "edit/uv_edits.h"
#include "edit/uv_state.h"
#include "localization.h"
#include "ui/hotkeys.h"
#include "ui/services/mesh_overlay.h"
#include "ui/shortcut_frame.h"
#include "ui/ui_layout.h"
#include "ui/workspaces/uv/uv_overlay.h"
#include "ui/workspaces/uv/uv_window.h"

#include <utility>

namespace whiteout::flakes {

using hotkeys::Hotkey;
using hotkeys::Pressed;

// The UV workspace's keys (EDIT_MODE_UV_REDESIGN.md §14.7), each named in
// its button's tooltip: the levels, where the active one's key again, or
// Level None, is Auto (the Mesh levels' rule), and the Mesh level's key
// again goes back to the UVs; the two tools; the window's gizmo; then the
// commands. The path key is the overlay's, held.
bool UvWorkspace::Keys(const ShortcutFrame& keys) {
    edit::EditSession* session = keys.session;
    const DocumentState& state = keys.state;
    const bool editing = keys.editing;
    if (editing && state.workspace == Workspace::Uv && overlay_.Active()) {
        edit::UvViewOptions& uvView = session->UvView();
        // Named, as the ribbon runs them: the wheel's Again repeats a key's too.
        const auto run = [this](auto command, const char* key) { overlay_.Run(command, i18n::tr(key), true); };
        // The projector's own (EDIT_MODE_UV_AUDIT.md §4.1): Enter applies, Esc
        // cancels, and W, E, R pick its gizmo over the 3D view.
        if (overlay_.ProjectorOpen()) {
            if (Pressed(Hotkey::Apply)) {
                overlay_.ApplyProjector();
                return true;
            }
            if (Pressed(Hotkey::Cancel)) {
                overlay_.CancelProjector();
                return true;
            }
            if (!window_.Hovered()) {
                static constexpr std::pair<Hotkey, tools::GizmoMode> kModes[] = {
                    {Hotkey::Move, tools::GizmoMode::Move},
                    {Hotkey::Rotate, tools::GizmoMode::Rotate},
                    {Hotkey::Scale, tools::GizmoMode::Scale},
                };
                for (const auto& [hotkey, mode] : kModes)
                    if (Pressed(hotkey)) {
                        overlay_.SetProjectorMode(mode);
                        return true;
                    }
            }
        }
        constexpr std::pair<Hotkey, edit::UvLevel> kLevels[] = {
            {Hotkey::Level1, edit::UvLevel::Vertex},
            {Hotkey::Level2, edit::UvLevel::Edge},
            {Hotkey::Level3, edit::UvLevel::Face},
            {Hotkey::Level4, edit::UvLevel::Island},
        };
        for (const auto& [hotkey, level] : kLevels) {
            if (Pressed(hotkey)) {
                const bool again = !uvView.meshLevel && !uvView.autoLevel && uvView.level == level;
                uvView.autoLevel = again;
                if (!again)
                    edit::SetUvLevel(overlay_.Scope(*session), level);
                overlay_.SetMeshLevel(false);
                return true;
            }
        }
        if (Pressed(Hotkey::LevelNone)) {
            uvView.autoLevel = true;
            overlay_.SetMeshLevel(false);
            return true;
        }
        if (Pressed(Hotkey::LevelMesh)) {
            overlay_.SetMeshLevel(!uvView.meshLevel);
            return true;
        }
        if (Pressed(Hotkey::UvSelectTool)) {
            uvView.tool = edit::UvTool::Select;
            if (window_.Hovered())
                window_.SetGizmo(UvWindow::Gizmo::None);
            return true;
        }
        // `K` again, or Cancel, puts the brush down (a stroke in progress holds
        // the button, which keeps every key here away).
        if (Pressed(Hotkey::UvCutTool) || (uvView.tool == edit::UvTool::CutBrush && Pressed(Hotkey::Cancel))) {
            edit::ToggleCutBrush(uvView);
            return true;
        }
        if (window_.Hovered()) {
            // The strip's handles, which are the Select tool's: one of the
            // three alone, or with its key again all of them on the box.
            static constexpr std::pair<Hotkey, UvWindow::Gizmo> kGizmos[] = {
                {Hotkey::Move, UvWindow::Gizmo::Move},
                {Hotkey::Rotate, UvWindow::Gizmo::Rotate},
                {Hotkey::Scale, UvWindow::Gizmo::Scale},
            };
            for (const auto& [hotkey, gizmo] : kGizmos)
                if (Pressed(hotkey)) {
                    const bool again = uvView.tool == edit::UvTool::Select && window_.ActiveGizmo() == gizmo;
                    uvView.tool = edit::UvTool::Select;
                    window_.SetGizmo(again ? UvWindow::Gizmo::All : gizmo);
                }
            if (Pressed(Hotkey::FrameWindow))
                window_.Frame();
        }
        if (Pressed(Hotkey::RepeatCommand)) {
            overlay_.RunLast();
            return true;
        }
        if (Pressed(Hotkey::UvMarkSeam)) {
            run([](const edit::ElementScope& s) { return edit::MarkSelection(s, true); },
                "uv.tool.mark_seam");
            return true;
        }
        if (Pressed(Hotkey::UvClearSeam)) {
            run([](const edit::ElementScope& s) { return edit::MarkSelection(s, false); },
                "uv.tool.clear_seam");
            return true;
        }
        if (Pressed(Hotkey::UvUnwrap)) {
            overlay_.RunAdjustable(UvOverlay::Adjust::Unwrap);
            return true;
        }
        if (Pressed(Hotkey::UvResolve)) {
            overlay_.RunAdjustable(UvOverlay::Adjust::ReSolve);
            return true;
        }
        if (Pressed(Hotkey::UvRelax)) {
            const u32 passes = uvView.relaxPasses;
            run([passes](const edit::ElementScope& s) { return edit::RelaxCmd(s, passes); },
                "uv.tool.relax");
            return true;
        }
        if (Pressed(Hotkey::UvPin)) {
            run([](const edit::ElementScope& s) { return edit::Pin(s); },
                "uv.tool.pin");
            return true;
        }
        if (Pressed(Hotkey::UvPack)) {
            overlay_.RunAdjustable(UvOverlay::Adjust::Pack);
            return true;
        }
        if (Pressed(Hotkey::UvStackMirrored)) {
            run([](const edit::ElementScope& s) { return edit::StackMirroredCmd(s); },
                "uv.tool.stack_mirrored");
            return true;
        }
        if (Pressed(Hotkey::UvLock)) {
            run([](const edit::ElementScope& s) { return edit::LockCmd(s); },
                "uv.tool.lock");
            return true;
        }
        if (Pressed(Hotkey::UvMarkAround)) {
            run([](const edit::ElementScope& s) { return edit::MarkAroundCmd(s); },
                "uv.tool.around");
            return true;
        }
        if (Pressed(Hotkey::UvStraighten)) {
            run([](const edit::ElementScope& s) { return edit::StraightenCmd(s); },
                "uv.tool.straighten");
            return true;
        }
        if (Pressed(Hotkey::UvRectangle)) {
            run([](const edit::ElementScope& s) { return edit::RectangleCmd(s); },
                "uv.tool.rectangle");
            return true;
        }
        if (Pressed(Hotkey::UvOrient)) {
            run([](const edit::ElementScope& s) { return edit::OrientCmd(s); },
                "uv.tool.orient");
            return true;
        }
        if (Pressed(Hotkey::UvMatchDensity)) {
            const u32 r = uvView.packResolution;
            run([r](const edit::ElementScope& s) { return edit::MatchDensityCmd(s, r); },
                "uv.tool.density");
            return true;
        }
        if (Pressed(Hotkey::UvSetDensity)) {
            // The selection's own density, as the ribbon's button takes it.
            const u32 r = uvView.packResolution;
            overlay_.RunSetDensity(edit::SelectionDensity(overlay_.Scope(*session), r), r);
            return true;
        }
        if (Pressed(Hotkey::Frame)) {
            // Over the window, the window's own framing, and the 3D camera
            // stays; else the UV selection, or with none the meshes (S1).
            if (window_.Hovered())
                window_.Frame();
            else if (uvView.meshLevel || !overlay_.FrameSelection())
                meshes_.FrameSelection();
            return true;
        }
        // Hide, Isolate and Unhide All, over the meshes that hold what is
        // selected: the view's hidden set, as in Mesh.
        if (Pressed(Hotkey::Hide)) {
            meshes_.HideMeshes(overlay_.MeshesInHand());
            return true;
        }
        if (Pressed(Hotkey::Isolate)) {
            meshes_.IsolateMeshes(overlay_.MeshesInHand());
            return true;
        }
        if (Pressed(Hotkey::ShowAll)) {
            meshes_.ShowAll();
            return true;
        }
        constexpr std::pair<Hotkey, edit::ElementCommand> kSelect[] = {
            {Hotkey::SelectLinked, edit::ElementCommand::Linked},
            {Hotkey::SelectLoop, edit::ElementCommand::Loop},
            {Hotkey::SelectRing, edit::ElementCommand::Ring},
            {Hotkey::SelectAll, edit::ElementCommand::All},
            {Hotkey::SelectNone, edit::ElementCommand::None},
            {Hotkey::SelectInvert, edit::ElementCommand::Invert},
            {Hotkey::SelectGrow, edit::ElementCommand::Grow},
            {Hotkey::SelectShrink, edit::ElementCommand::Shrink},
        };
        for (const auto& [hotkey, command] : kSelect) {
            if (Pressed(hotkey)) {
                overlay_.Select(command);
                return true;
            }
        }
    }
    return false;
}

// The 3D view's, whatever the UV window frames.
bool UvWorkspace::SelectionBounds(ui::WorldBox& box) {
    return ui::MeasureFrame(box, [this] {
        if (!overlay_.FrameSelection())
            meshes_.FramePicked();
    });
}

} // namespace whiteout::flakes
