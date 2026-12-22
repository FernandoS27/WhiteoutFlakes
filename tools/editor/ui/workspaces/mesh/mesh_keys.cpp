// The Mesh workspace's keys: its sections of `ViewerUI::HandleShortcuts`.

#include "ui/workspaces/mesh/mesh_workspace.h"

#include "app/viewer_app.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "ui/ui_layout.h"
#include "edit/element_selection.h"
#include "edit/soft_selection.h"
#include "edit/transform_options.h"
#include "ui/hotkeys.h"
#include "ui/services/element_overlay.h"
#include "ui/services/mesh_overlay.h"
#include "ui/shortcut_frame.h"

#include <imgui.h>

#include <utility>

namespace whiteout::flakes {

using hotkeys::Hotkey;
using hotkeys::Pressed;

bool MeshWorkspace::HeldKeys(const DocumentState& state, const ImGuiIO& io) {
    if (io.WantTextInput || !ImGui::IsMouseDown(ImGuiMouseButton_Left) || state.mode != ViewerMode::Edit ||
        state.workspace != Workspace::Mesh || !elementOverlay_.Moving())
        return false;
    if (Pressed(Hotkey::Cancel)) {
        elementOverlay_.Escape();
        return true;
    }
    edit::EditSession* session = ctx_.app.Edit().Session();
    return session && DragKeys(*session);
}

bool MeshWorkspace::DragKeys(edit::EditSession& session) {
    if (Pressed(Hotkey::MeshSoftSelection)) {
        elementOverlay_.SwitchSoft();
        return true;
    }
    // A move may start snapping, or stop, or snap to something else, half-way.
    if (Pressed(Hotkey::MeshSnap)) {
        elementOverlay_.SwitchSnap();
        return true;
    }
    if (Pressed(Hotkey::MeshSnapNext)) {
        elementOverlay_.NextSnapTarget();
        return true;
    }
    if (!session.State<edit::SoftSelection>().on)
        return false;
    if (Pressed(Hotkey::MeshSoftFalloff)) {
        elementOverlay_.NextSoftFalloff();
        return true;
    }
    if (Pressed(Hotkey::MeshSoftRadiusDown, true)) {
        elementOverlay_.StepSoft(-1);
        return true;
    }
    if (Pressed(Hotkey::MeshSoftRadiusUp, true)) {
        elementOverlay_.StepSoft(1);
        return true;
    }
    return false;
}

// The modelling tools' keys (EDIT_MODE_MODELLING_DESIGN.md §5.2), whose
// defaults are Blender's letters except where this viewer has already spent
// the letter and except Alt, which belongs to the orbit camera (hotkeys.cpp).
//
// The table is MeshToolKeys (element_overlay.h), which the tooltips read too.
bool MeshWorkspace::ToolKeys(edit::EditSession& session) {
    // Preview level draws meshes that are not the document's (§8.3), as the
    // level keys are also guarded.
    if (ctx_.app.Edit().LodPreviewing())
        return false;
    const u32 level = 1u << static_cast<u8>(session.Level());
    for (const MeshToolKey& k : MeshToolKeys()) {
        if ((k.levels & level) != 0 && Pressed(k.hotkey)) {
            // Its key again while it is open is the next axis.
            if (k.tool == edit::ToolId::Circularize && elementOverlay_.NextCircleAxis())
                return true;
            elementOverlay_.StartToolById(k.tool);
            return true;
        }
    }
    // Retopologize is a run, not a tool: where the Topology presses are.
    const bool topology = session.Level() == edit::MeshLevel::Mesh || session.Level() == edit::MeshLevel::Polygon;
    if (topology && Pressed(hotkeys::Hotkey::Retopologize)) {
        elementOverlay_.Retopologize();
        return true;
    }
    return false;
}

// The Mesh workspace (EDIT_MODE_MESH_DESIGN.md §2.4,
// EDIT_MODE_MODELLING_DESIGN.md §5.2): the gizmo, a tool's preview and
// click modes, the tools' own keys, then the view and the levels.
bool MeshWorkspace::Keys(const ShortcutFrame& keys) {
    edit::EditSession* session = keys.session;
    const DocumentState& state = keys.state;
    const bool asking = keys.asking;
    const bool editing = keys.editing;
    const bool meshes = editing && state.workspace == Workspace::Mesh;
    const bool atLevel = meshes && session->Level() != edit::MeshLevel::Mesh;
    // Copy and Paste, into this model or another (edit/node_clipboard.h):
    // meshes at the Mesh level, polygons at the Polygon level.
    if (meshes && !asking && Pressed(Hotkey::CopyMeshes)) {
        ctx_.clipCopyRequested = true;
        return true;
    }
    if (meshes && !asking && Pressed(Hotkey::PasteMeshes)) {
        ctx_.clipPasteRequested = true;
        return true;
    }
    // Move, Rotate and Scale pick the gizmo, which moves whole meshes at the
    // Mesh level (UX §7.5).
    if (meshes) {
        edit::TransformOptions& gizmo = session->Gizmo();
        if (Pressed(Hotkey::Move)) {
            gizmo.tool = edit::TransformTool::Move;
            return true;
        }
        if (Pressed(Hotkey::Rotate)) {
            gizmo.tool = edit::TransformTool::Rotate;
            return true;
        }
        if (Pressed(Hotkey::Scale)) {
            gizmo.tool = edit::TransformTool::Scale;
            return true;
        }
    }
    // At a level, Apply takes a tool's preview and Cancel ends a click mode or
    // cancels a drag or a preview.
    if (atLevel) {
        if (Pressed(Hotkey::Apply)) {
            // A preview, else an armed tool: Slice's plane, placed by the gizmo.
            if (session->HasLive()) {
                elementOverlay_.ApplyGesture();
                return true;
            }
            if (elementOverlay_.ToolArmed()) {
                elementOverlay_.ApplyArmedTool();
                return true;
            }
        }
        if (Pressed(Hotkey::Cancel) && elementOverlay_.Escape())
            return true;
        if (DragKeys(*session))
            return true;
        if (Pressed(Hotkey::MeshPivotNext)) {
            elementOverlay_.NextPivot();
            return true;
        }
        if (Pressed(Hotkey::MeshPivotPlace)) {
            elementOverlay_.PlacePivot();
            return true;
        }
    }
    // The tools' own keys, at every level including Mesh (To Quads there).
    // After the gizmo and the preview keys above, which are the ones a hand
    // reaches for mid-tool.
    if (meshes && ToolKeys(*session))
        return true;
    // Apply and Repeat takes a preview and starts the same tool again on its
    // output: 3ds Max's caddy "+" (§5.2).
    if (meshes && session->HasLive() && Pressed(Hotkey::ApplyRepeat)) {
        elementOverlay_.ApplyAndRepeat();
        return true;
    }
    if (meshes && !session->HasLive() && session->Level() >= edit::MeshLevel::Edge &&
        Pressed(Hotkey::RepeatExtrude)) {
        elementOverlay_.RepeatExtrude();
        return true;
    }
    if (meshes && !atLevel) {
        // Boolean's Apply and Cancel, as its caddy's (EDIT_MODE_BOOLEAN_DESIGN.md §5.2).
        if (elementOverlay_.BooleanOpen()) {
            if (Pressed(Hotkey::Apply)) {
                elementOverlay_.ApplyBoolean();
                return true;
            }
            if (Pressed(Hotkey::Cancel)) {
                elementOverlay_.CancelBoolean();
                return true;
            }
        }
        // Cancel puts down a shape being stepped out or cancels a move (UX
        // §7.6), because what is in the hand is what the key is nearest to.
        if (elementOverlay_.Grabbed() && Pressed(Hotkey::Cancel) && elementOverlay_.Escape())
            return true;
        // Mirror waits armed up here with its plane, as a plane tool waits at
        // a level: Apply mirrors, Cancel puts it down.
        if (elementOverlay_.ToolArmed() && !session->HasLive()) {
            if (Pressed(Hotkey::Apply)) {
                elementOverlay_.ApplyArmedTool();
                return true;
            }
            if (Pressed(Hotkey::Cancel) && elementOverlay_.Escape())
                return true;
        }
        // An open lattice's points take All, None and Invert, as its points
        // are what a click picks up here while it is open.
        constexpr std::pair<Hotkey, edit::ElementCommand> kLatticeKeys[] = {
            {Hotkey::SelectAll, edit::ElementCommand::All},
            {Hotkey::SelectNone, edit::ElementCommand::None},
            {Hotkey::SelectInvert, edit::ElementCommand::Invert},
        };
        for (const auto& [hotkey, command] : kLatticeKeys)
            if (Pressed(hotkey) && elementOverlay_.LatticeSelect(command))
                return true;
        // The Topology section opens a preview too (§5.5): Apply and Cancel
        // are its buttons there as well.
        if (session->HasLive()) {
            if (Pressed(Hotkey::Apply)) {
                elementOverlay_.ApplyGesture();
                return true;
            }
            if (Pressed(Hotkey::Cancel)) {
                elementOverlay_.CancelGesture();
                return true;
            }
        }
    }
    // The view keys edit the view's hidden set and the camera, not the model.
    if (meshes) {
        if (Pressed(Hotkey::Hide)) {
            if (!elementOverlay_.HideComponents(false))
                meshOverlay_.HideSelected();
            return true;
        }
        if (Pressed(Hotkey::Isolate)) {
            if (!elementOverlay_.HideComponents(true))
                meshOverlay_.IsolateSelected();
            return true;
        }
        if (Pressed(Hotkey::ShowAll)) {
            if (!elementOverlay_.ShowComponents())
                meshOverlay_.ShowAll();
            return true;
        }
        if (Pressed(Hotkey::Frame)) {
            // At a level, the selected elements; else, or with none, the meshes
            // (EDIT_MODE_MODELLING_DESIGN.md §5.2).
            if (!elementOverlay_.FrameSelection())
                meshOverlay_.FrameSelection();
            return true;
        }
    }
    // At an element level: All, None, Invert, Grow and Shrink, the keys Skin's
    // selection has (EDIT_MODE_MODELLING_DESIGN.md §5.2).
    if (atLevel) {
        constexpr std::pair<Hotkey, edit::ElementCommand> kSelectKeys[] = {
            {Hotkey::SelectAll, edit::ElementCommand::All},       {Hotkey::SelectNone, edit::ElementCommand::None},
            {Hotkey::SelectInvert, edit::ElementCommand::Invert}, {Hotkey::SelectGrow, edit::ElementCommand::Grow},
            {Hotkey::SelectShrink, edit::ElementCommand::Shrink}, {Hotkey::SelectLinked, edit::ElementCommand::Linked},
            {Hotkey::SelectLoop, edit::ElementCommand::Loop},     {Hotkey::SelectRing, edit::ElementCommand::Ring},
        };
        for (const auto& [hotkey, command] : kSelectKeys) {
            if (Pressed(hotkey)) {
                elementOverlay_.Run(command);
                return true;
            }
        }
    }
    // At the Mesh level the same three keys take whole meshes.
    if (meshes && !atLevel) {
        if (Pressed(Hotkey::SelectAll)) {
            meshOverlay_.SelectAll();
            return true;
        }
        if (Pressed(Hotkey::SelectNone)) {
            meshOverlay_.SelectNone();
            return true;
        }
        if (Pressed(Hotkey::SelectInvert)) {
            meshOverlay_.SelectInvert();
            return true;
        }
    }
    // The levels (EDIT_MODE_MODELLING_DESIGN.md §4.1): 1-4 are Vertex, Edge,
    // Border and Polygon, 3ds Max's sub-object keys, and the active level's
    // key again, or 5, goes back to Mesh. Skin's are its pick modes; each
    // workspace's tooltips say which.
    // Not while Preview level draws meshes that are not the document's (§8.3).
    if (meshes && !ctx_.app.Edit().LodPreviewing()) {
        constexpr std::pair<Hotkey, edit::MeshLevel> kLevelKeys[] = {
            {Hotkey::Level1, edit::MeshLevel::Vertex},
            {Hotkey::Level2, edit::MeshLevel::Edge},
            {Hotkey::Level3, edit::MeshLevel::Border},
            {Hotkey::Level4, edit::MeshLevel::Polygon},
        };
        for (const auto& [hotkey, level] : kLevelKeys) {
            if (Pressed(hotkey)) {
                session->SetLevel(session->Level() == level ? edit::MeshLevel::Mesh : level);
                return true;
            }
        }
        if (Pressed(Hotkey::LevelNone)) {
            session->SetLevel(edit::MeshLevel::Mesh);
            return true;
        }
    }
    return false;
}

// As Frame: the selected elements at a level, else the picked meshes.
bool MeshWorkspace::SelectionBounds(ui::WorldBox& box) {
    return ui::MeasureFrame(box, [this] {
        if (!elementOverlay_.FrameSelection())
            meshOverlay_.FramePicked();
    });
}

} // namespace whiteout::flakes
