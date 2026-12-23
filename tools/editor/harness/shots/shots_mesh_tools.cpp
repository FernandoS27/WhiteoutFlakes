// The Mesh workspace's shots of a tool open on what it acts on.

#include "app/viewer_app.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/element_selection.h"
#include "edit/transform_options.h"
#include "harness/shots/shots_common.h"
#include "harness/shots/shots_mesh.h"
#include "ui/services/element_overlay.h"
#include "ui/workspaces/mesh/mesh_workspace.h"

namespace whiteout::flakes {

using shots::SelectMeshesForShot;

bool shots::MeshShots::OpenTool(ViewerApp& app, MeshWorkspace& ws, std::string_view panel,
                                const std::vector<u32>& drawn) {
    edit::EditSession* session = app.Edit().Session();
    edit::MeshSelection& picks = session->MeshPicks();
    if (panel == "edit-mesh-shell") {
        // A primitive made INTO the selected mesh rather than as a mesh of its
        // own (§3.16), with the box drawn at its own three extents.
        session->SetLevel(edit::MeshLevel::Polygon);
        picks.Clear();
        picks.Set(drawn.front());
        ws.elementOverlay_.ShellForShot(edit::PrimitiveKind::Cylinder);
        return true;
    }
    if (panel == "edit-mesh-connect") {
        // The loop's edges connected, the slide's grip riding one of them
        // (EDIT_MODE_MODELLING_UX_DESIGN.md §7.3).
        session->SetLevel(edit::MeshLevel::Edge);
        picks.Clear();
        picks.Set(drawn.front());
        ws.elementOverlay_.SelectLoopForShot();
        ws.elementOverlay_.ConnectForShot(0.4f, 2);
        return true;
    }
    if (panel == "edit-mesh-chamfer-vertex") {
        // The same loop's vertices cut off, 3ds Max's vertex chamfer, the
        // preview open.
        session->SetLevel(edit::MeshLevel::Edge);
        picks.Clear();
        picks.Set(drawn.front());
        ws.elementOverlay_.SelectLoopForShot();
        ws.elementOverlay_.ChamferVertexForShot();
        return true;
    }
    if (panel == "edit-mesh-chamfer") {
        // The loop's edges cut into strips, the preview open (MV6).
        session->SetLevel(edit::MeshLevel::Edge);
        picks.Clear();
        picks.Set(drawn.front());
        ws.elementOverlay_.SelectLoopForShot();
        ws.elementOverlay_.ChamferForShot(2.0f);
        return true;
    }
    if (panel == "edit-mesh-hinge-fast" || panel == "edit-mesh-hinge-fast-drop" ||
        panel == "edit-mesh-inset-fast" || panel == "edit-mesh-inset-fast-drop") {
        // The Polygon level's loop under the Rotate or the Scale gizmo, and
        // nothing started: `--ui-shot-hold shift` and a drag on a ring or on
        // the centre cube are what make the Fast Hinge and the Fast Inset
        // (§5.3), mid-flight and then dropped. A caddy in either picture is
        // the Shift-drag having gone back to the amount tool.
        session->SetLevel(edit::MeshLevel::Polygon);
        session->Gizmo().tool = panel.rfind("edit-mesh-hinge", 0) == 0 ? edit::TransformTool::Rotate
                                                                        : edit::TransformTool::Scale;
        picks.Clear();
        ws.elementOverlay_.SelectLoopForShot();
        return true;
    }
    if (panel == "edit-mesh-hinge") {
        // The same band hinged on one of its boundary edges, the preview open
        // at 45 degrees (§3.8): the flap standing off the body on walls that
        // are triangles at the hinge, the caddy's Angle beside it.
        session->SetLevel(edit::MeshLevel::Edge);
        picks.Clear();
        picks.Set(drawn.front());
        ws.elementOverlay_.SelectLoopForShot();
        ws.elementOverlay_.HingeForShot(45.0f);
        return true;
    }
    if (panel == "edit-mesh-extrude" || panel == "edit-mesh-extruded" || panel == "edit-mesh-extruded-rebuilt") {
        // A band of the body lifted, the preview open at half its height (MV5);
        // or applied, its mesh redrawn in place, and that held against the
        // whole actor rebuilt (EDIT_MODE_LIVE_GEOMETRY_DESIGN.md §4.3).
        session->SetLevel(edit::MeshLevel::Edge);
        picks.Clear();
        picks.Set(drawn.front());
        ws.elementOverlay_.SelectLoopForShot();
        ws.elementOverlay_.ExtrudeForShot(8.0f, panel == "edit-mesh-extruded"           ? 1
                                             : panel == "edit-mesh-extruded-rebuilt" ? 2
                                                                                     : 0);
        return true;
    }
    if (panel == "edit-mesh-edge-border") {
        // The same run of border edges, selected and left alone: the state the
        // Edge level's Extrude acts on, with nothing started. Driven with
        // `--ui-shot-key shift+e` it is what proves the key reaches the tool.
        session->SetLevel(edit::MeshLevel::Border);
        picks.Clear();
        picks.Set(drawn.front());
        ws.elementOverlay_.SelectLoopForShot();
        ws.elementOverlay_.SelectBorderRunForShot();
        return true;
    }
    if (panel == "edit-mesh-extrude-edge") {
        // The Edge level's own extrude (§3.8): a strip grown from a run of
        // border edges, one quad each. The Border level is set so the shot's
        // loop hunt finds a border to begin with; the overlay then holds those
        // same edges at the Edge level, which is where the tool runs.
        session->SetLevel(edit::MeshLevel::Border);
        picks.Clear();
        picks.Set(drawn.front());
        ws.elementOverlay_.SelectLoopForShot();
        ws.elementOverlay_.ExtrudeEdgeForShot(6.0f);
        return true;
    }
    if (panel == "edit-mesh-retopo") {
        // Retopologize over the first drawn mesh (EDIT_MODE_RETOPOLOGY_DESIGN.md
        // §3): the task lands during the settle, and the rebuild that shows it
        // is `EditAfterSettleForShot`'s.
        session->SetLevel(edit::MeshLevel::Mesh);
        picks.Clear();
        SelectMeshesForShot(app, {drawn.front()});
        ws.elementOverlay_.Retopologize();
        return true;
    }
    if (panel == "edit-mesh-toquads" || panel == "edit-mesh-quads") {
        // The preview, and the same join applied: the cage of quads (MV3).
        session->SetLevel(edit::MeshLevel::Polygon);
        picks.Clear();
        picks.Set(drawn.front());
        ws.elementOverlay_.SelectLoopForShot();
        ws.elementOverlay_.ToQuadsForShot(panel == "edit-mesh-quads");
        return true;
    }
    return false;
}

} // namespace whiteout::flakes
