// The UV workspace's keys: its section of `ViewerUI::HandleShortcuts`.

#include "ui/viewer_ui.h"

#include "edit/edit_session.h"
#include "edit/element_selection.h"
#include "edit/uv_edits.h"
#include "edit/uv_state.h"
#include "ui/hotkeys.h"
#include "ui/shortcut_frame.h"

#include <utility>

namespace whiteout::flakes {

using hotkeys::Hotkey;
using hotkeys::Pressed;

// The UV workspace's keys (EDIT_MODE_UV_REDESIGN.md §14.7), each named in
// its button's tooltip: the levels, where the active one's key again, or
// Level None, is Auto (the Mesh levels' rule), and the Mesh level's key
// again goes back to the UVs; the two tools; the window's gizmo; then the
// commands. The path key is the overlay's, held.
bool ViewerUI::UvKeys(const ShortcutFrame& keys) {
    edit::EditSession* session = keys.session;
    const DocumentState& state = keys.state;
    const bool editing = keys.editing;
    if (editing && state.workspace == Workspace::Uv && uvOverlay_.Active()) {
        edit::UvViewOptions& uvView = session->UvView();
        const auto run = [this](auto command) { uvOverlay_.Run(command); };
        // The projector's own (EDIT_MODE_UV_AUDIT.md §4.1): Enter applies, Esc
        // cancels, and W, E, R pick its gizmo over the 3D view.
        if (uvOverlay_.ProjectorOpen()) {
            if (Pressed(Hotkey::Apply)) {
                uvOverlay_.ApplyProjector();
                return true;
            }
            if (Pressed(Hotkey::Cancel)) {
                uvOverlay_.CancelProjector();
                return true;
            }
            if (!uvWindow_.Hovered()) {
                static constexpr std::pair<Hotkey, tools::GizmoMode> kModes[] = {
                    {Hotkey::Move, tools::GizmoMode::Move},
                    {Hotkey::Rotate, tools::GizmoMode::Rotate},
                    {Hotkey::Scale, tools::GizmoMode::Scale},
                };
                for (const auto& [hotkey, mode] : kModes)
                    if (Pressed(hotkey)) {
                        uvOverlay_.SetProjectorMode(mode);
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
                    edit::SetUvLevel(uvOverlay_.Scope(*session), level);
                uvOverlay_.SetMeshLevel(false);
                return true;
            }
        }
        if (Pressed(Hotkey::LevelNone)) {
            uvView.autoLevel = true;
            uvOverlay_.SetMeshLevel(false);
            return true;
        }
        if (Pressed(Hotkey::LevelMesh)) {
            uvOverlay_.SetMeshLevel(!uvView.meshLevel);
            return true;
        }
        if (Pressed(Hotkey::UvSelectTool)) {
            uvView.tool = edit::UvTool::Select;
            if (uvWindow_.Hovered())
                uvWindow_.SetGizmo(UvWindow::Gizmo::None);
            return true;
        }
        // `K` again, or Cancel, puts the brush down (a stroke in progress holds
        // the button, which keeps every key here away).
        if (Pressed(Hotkey::UvCutTool) || (uvView.tool == edit::UvTool::CutBrush && Pressed(Hotkey::Cancel))) {
            edit::ToggleCutBrush(uvView);
            return true;
        }
        if (uvWindow_.Hovered()) {
            // The strip's handles, which are the Select tool's: one of the
            // three alone, or with its key again all of them on the box.
            static constexpr std::pair<Hotkey, UvWindow::Gizmo> kGizmos[] = {
                {Hotkey::Move, UvWindow::Gizmo::Move},
                {Hotkey::Rotate, UvWindow::Gizmo::Rotate},
                {Hotkey::Scale, UvWindow::Gizmo::Scale},
            };
            for (const auto& [hotkey, gizmo] : kGizmos)
                if (Pressed(hotkey)) {
                    const bool again = uvView.tool == edit::UvTool::Select && uvWindow_.ActiveGizmo() == gizmo;
                    uvView.tool = edit::UvTool::Select;
                    uvWindow_.SetGizmo(again ? UvWindow::Gizmo::All : gizmo);
                }
            if (Pressed(Hotkey::FrameWindow))
                uvWindow_.Frame();
        }
        if (Pressed(Hotkey::UvMarkSeam)) {
            run([](const edit::ElementScope& s) { return edit::MarkSelection(s, true); });
            return true;
        }
        if (Pressed(Hotkey::UvClearSeam)) {
            run([](const edit::ElementScope& s) { return edit::MarkSelection(s, false); });
            return true;
        }
        if (Pressed(Hotkey::UvUnwrap)) {
            uvOverlay_.RunAdjustable(UvOverlay::Adjust::Unwrap);
            return true;
        }
        if (Pressed(Hotkey::UvResolve)) {
            uvOverlay_.RunAdjustable(UvOverlay::Adjust::ReSolve);
            return true;
        }
        if (Pressed(Hotkey::UvRelax)) {
            const u32 passes = uvView.relaxPasses;
            run([passes](const edit::ElementScope& s) { return edit::RelaxCmd(s, passes); });
            return true;
        }
        if (Pressed(Hotkey::UvPin)) {
            run([](const edit::ElementScope& s) { return edit::Pin(s); });
            return true;
        }
        if (Pressed(Hotkey::UvPack)) {
            uvOverlay_.RunAdjustable(UvOverlay::Adjust::Pack);
            return true;
        }
        if (Pressed(Hotkey::UvStackMirrored)) {
            run([](const edit::ElementScope& s) { return edit::StackMirroredCmd(s); });
            return true;
        }
        if (Pressed(Hotkey::UvLock)) {
            run([](const edit::ElementScope& s) { return edit::LockCmd(s); });
            return true;
        }
        if (Pressed(Hotkey::UvMarkAround)) {
            run([](const edit::ElementScope& s) { return edit::MarkAroundCmd(s); });
            return true;
        }
        if (Pressed(Hotkey::UvStraighten)) {
            run([](const edit::ElementScope& s) { return edit::StraightenCmd(s); });
            return true;
        }
        if (Pressed(Hotkey::UvRectangle)) {
            run([](const edit::ElementScope& s) { return edit::RectangleCmd(s); });
            return true;
        }
        if (Pressed(Hotkey::UvOrient)) {
            run([](const edit::ElementScope& s) { return edit::OrientCmd(s); });
            return true;
        }
        if (Pressed(Hotkey::UvMatchDensity)) {
            const u32 r = uvView.packResolution;
            run([r](const edit::ElementScope& s) { return edit::MatchDensityCmd(s, r); });
            return true;
        }
        if (Pressed(Hotkey::UvSetDensity)) {
            // The selection's own density, as the ribbon's button takes it.
            const u32 r = uvView.packResolution;
            uvOverlay_.RunSetDensity(edit::SelectionDensity(uvOverlay_.Scope(*session), r), r);
            return true;
        }
        if (Pressed(Hotkey::Frame)) {
            // Over the window, the window's own framing, and the 3D camera
            // stays; else the UV selection, or with none the meshes (S1).
            if (uvWindow_.Hovered())
                uvWindow_.Frame();
            else if (uvView.meshLevel || !uvOverlay_.FrameSelection())
                meshOverlay_.FrameSelection();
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
                uvOverlay_.Select(command);
                return true;
            }
        }
    }
    return false;
}

} // namespace whiteout::flakes
