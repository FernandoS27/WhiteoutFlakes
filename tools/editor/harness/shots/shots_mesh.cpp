// ViewerUI's shot scenarios for the Mesh workspace.

#include "harness/shots/shot_host.h"
#include "documents/document_manager.h"
#include "edit/anim_clip_read.h"
#include "edit/transform_options.h"
#include "harness/shots/shot_table.h"
#include "harness/shots/shots_common.h"

#include "app/viewer_app.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/material_edits.h"
#include "edit/mesh_edits.h"
#include "edit/mesh_pick.h"
#include "edit/mesh_pose.h"
#include "edit/mesh_view.h"
#include "edit/profile_mask.h"
#include "imgui_ribbon.h"
#include "io/wem/wem_profiles.h"
#include "localization.h"
#include "renderer/render_service.h"
#include "ui/services/element_overlay.h"
#include "ui/services/mesh_overlay.h"
#include "ui/workspaces/mesh/mesh_panel.h"
#include "ui/workspaces/mesh/mesh_wheel.h"
#include "ui/workspaces/mesh/mesh_workspace.h"

#include <imgui.h>

#include <algorithm>
#include <cctype>
#include <utility>

namespace whiteout::flakes {

namespace wem = ::whiteout::models::wem;
using shots::AddSiblingProfileForShot;
using shots::SelectMeshesForShot;

namespace shots {

/// What MeshWorkspace and its panel name a friend.
struct MeshShots {
    static bool Open(const ShotHost& host, std::string_view panel);
    static bool AfterSettle(const ShotHost& host, std::string_view panel);
};

} // namespace shots

namespace {

MeshWorkspace& MeshOf(const shots::ShotHost& host) {
    return static_cast<MeshWorkspace&>(host.Module(Workspace::Mesh));
}

} // namespace

// The Mesh workspace (EDIT_MODE_MESH_DESIGN.md §14, G20). The harness has no
// pointer, so the selection and the hover are set here. `edit-mesh` — and
// `-hd` on a Reforged model, `-wire` in Wireframe — selects the biggest mesh
// the view draws at rest and hovers the next; `-multi` selects three, wearing
// different materials where the model has them; `-hidden` draws the meshes
// the model hides as ghosts, first hiding the biggest when it hides none;
// `-merge` opens the popup over the first two meshes Merge accepts, preferring
// two it has something to say about.
bool shots::MeshShots::Open(const ShotHost& host, std::string_view panel) {
    ViewerApp& app = host.app;
    MeshWorkspace& ws = MeshOf(host);
    if (!app.Edit().Enter())
        return false;
    app.Edit().SetWorkspace(Workspace::Mesh);
    edit::EditSession* session = app.Edit().Session();
    if (!session)
        return false;
    const u32 model = session->ModelIndex();
    const wem::Model& source = session->Document().models[model];
    // Every mesh (a document holds LOD 0 alone), and of those the ones the view
    // draws at rest, biggest first.
    std::vector<u32> shown;
    std::vector<u32> drawn;
    for (u32 m = 0; m < source.meshes.size(); ++m) {
        shown.push_back(m);
        if (edit::MeshDrawnAtRest(source, m, session->Profile()))
            drawn.push_back(m);
    }
    std::stable_sort(drawn.begin(), drawn.end(), [&](u32 a, u32 b) {
        return source.meshes[a].faceCount() > source.meshes[b].faceCount();
    });
    if (drawn.empty())
        return false;
    edit::MeshSelection& picks = session->MeshPicks();

    // A mesh left out of the drawn profile: its row greyed and out of reach,
    // and the picked one's Profiles boxes, the other Warcraft III profile
    // added so there are two. `-off` is the same, for a click on the drawn
    // profile's box: the pick leaves the profile under the form showing it.
    if (panel == "edit-mesh-mask" || panel == "edit-mesh-mask-off") {
        if (drawn.size() < 2 || !AddSiblingProfileForShot(*session))
            return false;
        const wem::ProfileMask bits = edit::ProfileMaskBits(session->Document(), session->Profile()) |
                                      wem::ProfileBit(session->DrawnProfile());
        const std::vector<u32> out = {drawn[1]};
        if (!session->Commit(edit::SetMeshProfiles(session->Document(), model, out, bits, false)))
            return false;
        SelectMeshesForShot(app, {drawn.front()});
        return app.Edit().Apply();
    }
    // A material in one profile (§6.1): the other Warcraft III profile added,
    // a second material made, and the picked mesh wearing it there alone, so
    // the form's two rows read differently.
    if (panel == "edit-mesh-material-profile") {
        const wem::ProfileId other = session->Profile() == wem::ProfileId::Wc3Classic ? wem::ProfileId::Wc3Reforged
                                                                                      : wem::ProfileId::Wc3Classic;
        if (!AddSiblingProfileForShot(*session) || !session->Document().carries(other))
            return false;
        edit::MaterialAddEdit made = edit::AddMaterial(session->Document(), model, 0);
        const u32 slot = made.slot;
        if (!session->Commit(std::move(made)))
            return false;
        std::vector<edit::SectionRef> sections;
        for (u32 s = 0; s < source.meshes[drawn.front()].sections.size(); ++s)
            sections.push_back({drawn.front(), s});
        session->BeginGroup("material in one profile");
        for (edit::ProfileMaterialEdit& one :
             edit::SetSectionMaterialsIn(session->Document(), model, sections, other, slot)) {
            session->Commit(std::move(one.own));
            session->Commit(std::move(one.block));
            session->Commit(std::move(one.sections));
        }
        session->EndGroup();
        SelectMeshesForShot(app, {drawn.front()});
        return app.Edit().Apply();
    }
    if (panel == "edit-mesh-hidden") {
        session->MeshView().hiddenMeshes = true;
        if (drawn.size() == shown.size()) {
            wem::Model& target = session->Document().models[model];
            const std::vector<u32> biggest = {drawn.front()};
            auto before = edit::CaptureMeshPropsOf(target, biggest);
            edit::WriteMeshProps(target, biggest, [](edit::MeshProps& p) { p.tint.hidden = true; });
            if (!session->Commit(edit::MakeMeshPropsEdit(target, std::move(before))))
                return false;
            // The shot harness settles at dt = 0, so Edit Mode's auto-rebuild
            // timer never reaches its delay and the capture would sit over the
            // actor this commit just made stale — drawn, where the ghosts this
            // shot is for want it hidden. Apply what a quarter second would.
            return app.Edit().Apply();
        }
        return true;
    }
    if (panel == "edit-mesh-multi") {
        std::vector<u32> three;
        std::vector<u32> slots;
        const auto slotOf = [&](u32 m) {
            return source.meshes[m].sections.empty() ? 0u : source.meshes[m].sections.front().materialSlot;
        };
        for (const u32 m : drawn) {
            if (three.size() < 3 && std::find(slots.begin(), slots.end(), slotOf(m)) == slots.end()) {
                three.push_back(m);
                slots.push_back(slotOf(m));
            }
        }
        for (const u32 m : drawn)
            if (three.size() < 3 && std::find(three.begin(), three.end(), m) == three.end())
                three.push_back(m);
        if (three.size() < 3)
            return false;
        SelectMeshesForShot(app, three);
        return true;
    }
    // The panel's Create tab (§3.16): the five primitives and the shape they
    // are made with, at the Mesh level, where Create makes a new mesh.
    if (panel == "edit-mesh-create") {
        session->SetLevel(edit::MeshLevel::Mesh);
        ws.panel_.shotTab_ = 1;
        return true;
    }
    // The element levels (EDIT_MODE_MODELLING_PLAN.md MV0, MV1): the level's
    // chrome, every drawn mesh offered, and a loop selected once the views
    // are up.
    constexpr std::pair<std::string_view, edit::MeshLevel> kLevelShots[] = {
        {"edit-mesh-vertex", edit::MeshLevel::Vertex},
        {"edit-mesh-edge", edit::MeshLevel::Edge},
        {"edit-mesh-border", edit::MeshLevel::Border},
        {"edit-mesh-polygon", edit::MeshLevel::Polygon},
        // Fast Extrude's two (§5.3): the Polygon level's loop, and nothing
        // started -- `--ui-shot-hold shift` and a drag on the gizmo's arrow do
        // the rest, mid-flight and then dropped. A picture of these with a
        // caddy in it is the Shift-drag having gone back to the amount tool.
        {"edit-mesh-extrude-fast", edit::MeshLevel::Polygon},
        {"edit-mesh-extrude-fast-drop", edit::MeshLevel::Polygon},
        // Soft Selection (§5.8): the loop's reach coloured before a move.
        {"edit-mesh-soft", edit::MeshLevel::Polygon},
    };
    for (const auto& [name, level] : kLevelShots) {
        if (panel == name) {
            session->SetLevel(level);
            picks.Clear();
            ws.elementOverlay_.SelectLoopForShot();
            if (panel == "edit-mesh-soft")
                ws.elementOverlay_.SwitchSoft();
            return true;
        }
    }
    // The Mesh wheel (§5.7): the Polygon ring with a loop selected, and the
    // three second rings worth looking at. Away from the middle, where the
    // gizmo is (reference_ui_shot_pointer_gizmo).
    constexpr std::pair<std::string_view, edit::MeshSubmenu> kWheelShots[] = {
        {"edit-mesh-wheel", edit::MeshSubmenu::None},
        {"edit-mesh-wheel-level", edit::MeshSubmenu::Level},
        {"edit-mesh-wheel-select", edit::MeshSubmenu::Select},
        {"edit-mesh-wheel-planar", edit::MeshSubmenu::Planar},
        {"edit-mesh-wheel-align", edit::MeshSubmenu::Align},
        {"edit-mesh-wheel-view", edit::MeshSubmenu::View},
    };
    for (const auto& [name, submenu] : kWheelShots) {
        if (panel == name) {
            session->SetLevel(edit::MeshLevel::Polygon);
            picks.Clear();
            ws.elementOverlay_.SelectLoopForShot();
            ws.wheel_.HoldOpenForShot(submenu, ImVec2(420.0f, 300.0f));
            return true;
        }
    }
    if (panel == "edit-mesh-see-through") {
        // The wheel's View ▸ (EDIT_MODE_MESH_DESIGN.md §2.5): the biggest mesh
        // see-through, the next frozen and dim, at the Mesh level.
        if (drawn.size() < 2)
            return false;
        session->SetLevel(edit::MeshLevel::Mesh);
        ws.meshOverlay_.LookForShot(drawn[0], drawn[1]);
        return true;
    }
    if (panel == "edit-mesh-posed") {
        // The bar's pose (EDIT_MODE_MODELLING_DESIGN.md §4.6): the Polygon
        // level's loop, in a death clip half-way through -- the actor posed,
        // the cage and the gizmo with it, and the bar naming the clip.
        session->SetLevel(edit::MeshLevel::Polygon);
        picks.Clear();
        ws.elementOverlay_.SelectLoopForShot();
        const wem::Document& document = session->Document();
        edit::MeshPose& pose = session->State<edit::MeshPose>();
        for (u32 c = 0; c < document.clips.size(); ++c) {
            if (document.clips[c].model != model)
                continue;
            std::string name = document.clips[c].name;
            std::transform(name.begin(), name.end(), name.begin(),
                           [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
            if (pose.rest || name.find("death") != std::string::npos) {
                pose.clip = c;
                pose.rest = false;
                if (name.find("death") != std::string::npos)
                    break;
            }
        }
        if (pose.rest)
            return false;
        pose.ms = edit::ClipMs(document.clips[pose.clip]) / 2;
        return true;
    }
    // The side buttons' bars (ui/switch_bar.h) over the Polygon level's loop:
    // Forward's tools and Back's levels.
    if (panel == "edit-mesh-switch-tools" || panel == "edit-mesh-switch-levels") {
        session->SetLevel(edit::MeshLevel::Polygon);
        picks.Clear();
        ws.elementOverlay_.SelectLoopForShot();
        // The bar itself is the shell's, which holds it open.
        return true;
    }
    if (panel == "edit-mesh-wheel-edge") {
        // The EDGE level's ring, which the shots above cannot show: they all
        // stand at the Polygon level. Extrude is a sector of it (§3.8), and
        // this is the picture that says so.
        session->SetLevel(edit::MeshLevel::Edge);
        picks.Clear();
        ws.elementOverlay_.SelectLoopForShot();
        ws.wheel_.HoldOpenForShot(edit::MeshSubmenu::None, ImVec2(420.0f, 300.0f));
        return true;
    }
    // The element levels' tools (MV2), driven as a drag would drive them: a
    // patch moved and left open (its live write on screen), the same move
    // journalled (the rebuild on screen), a point snapped onto its neighbour
    // with Weld on Snap, and To Quads' preview over the body.
    if (panel == "edit-mesh-move" || panel == "edit-mesh-moved" || panel == "edit-mesh-weld") {
        const bool weld = panel == "edit-mesh-weld";
        session->SetLevel(weld ? edit::MeshLevel::Vertex : edit::MeshLevel::Vertex);
        picks.Clear();
        ws.elementOverlay_.SelectLoopForShot();
        ws.elementOverlay_.MoveForShot(Vector3f{0.0f, 0.0f, 12.0f}, panel != "edit-mesh-move", weld);
        return true;
    }
    // The same move made twice: the second release keeps the actor
    // (EDIT_MODE_LIVE_GEOMETRY_DESIGN.md §4.3), and its picture is the one
    // the rebuild draws.
    if (panel == "edit-mesh-moved-twice" || panel == "edit-mesh-moved-twice-rebuilt") {
        session->SetLevel(edit::MeshLevel::Vertex);
        picks.Clear();
        ws.elementOverlay_.SelectLoopForShot();
        ws.elementOverlay_.MoveForShot(Vector3f{0.0f, 0.0f, 6.0f}, true, false, 2,
                                    panel == "edit-mesh-moved-twice-rebuilt");
        return true;
    }
    if (panel == "edit-mesh-divide") {
        // Divide's cuts as ticks on the edges they land on (UX §6).
        session->SetLevel(edit::MeshLevel::Edge);
        picks.Clear();
        picks.Set(drawn.front());
        ws.elementOverlay_.SelectLoopForShot();
        ws.elementOverlay_.DivideForShot(4);
        return true;
    }
    if (panel == "edit-mesh-primitive") {
        // What Create will make, at the size it will make it (UX §7.6).
        session->SetLevel(edit::MeshLevel::Mesh);
        ws.elementOverlay_.Primitive(edit::PrimitiveKind::Box);
        return true;
    }
    if (panel == "edit-mesh-weld-ring") {
        // Weld's threshold as rings, with the count of what would merge
        // (EDIT_MODE_MODELLING_UX_DESIGN.md §5.3).
        session->SetLevel(edit::MeshLevel::Vertex);
        picks.Clear();
        picks.Set(drawn.front());
        ws.elementOverlay_.WeldRingForShot(3.0f);
        return true;
    }
    if (panel == "edit-mesh-hold") {
        // The gesture AFTER the drag is let go, which is the thing that had no
        // gate and broke: with `--ui-shot-drag ... --ui-shot-drop` the button
        // goes down, the amount is dragged out and the button comes UP -- and
        // the picture must still show the preview standing and the caddy open
        // on it, because Apply is what commits and the hand has to be able to
        // reach it. A release that applied left this picture with no caddy.
        // The same band as `edit-mesh-extrude`, but opened at NO amount: the
        // drag is what sets it, so the picture is of a gesture the hand made
        // and then let go of, not one the harness typed a number into.
        session->SetLevel(edit::MeshLevel::Edge);
        picks.Clear();
        picks.Set(drawn.front());
        ws.elementOverlay_.SelectLoopForShot();
        ws.elementOverlay_.ExtrudeForShot(0.0f);
        return true;
    }
    if (panel == "edit-mesh-step-pick") {
        // A tool started with NOTHING selected: it asks for the faces it works
        // on rather than refusing, and the line beside the pointer says so
        // (UX §2). Needs `--ui-shot-pointer` over the model to have a pointer
        // to say it beside.
        session->SetLevel(edit::MeshLevel::Polygon);
        picks.Clear();
        ws.elementOverlay_.Extrude();
        return true;
    }
    if (panel == "edit-mesh-step-aim") {
        // Slice's second step: the plane placed, and the pointer turning it.
        session->SetLevel(edit::MeshLevel::Polygon);
        picks.Clear();
        picks.Set(drawn.front());
        ws.elementOverlay_.SliceForShot();
        return true;
    }
    if (panel == "edit-mesh-slice") {
        // The plane a Slice will cut on, its gizmo, and the cut line where it
        // meets the surface (EDIT_MODE_MODELLING_UX_DESIGN.md §5.1).
        session->SetLevel(edit::MeshLevel::Polygon);
        picks.Clear();
        picks.Set(drawn.front());
        ws.elementOverlay_.SliceForShot();
        return true;
    }
    if (panel == "edit-mesh-mirror") {
        // Symmetrize's plane, placed off the origin, with the source side shaded
        // and the mirrored half drawn (UX §5.2). Before this the plane could
        // only ever be the origin's, because the kernel took an axis.
        session->SetLevel(edit::MeshLevel::Polygon);
        picks.Clear();
        picks.Set(drawn.front());
        ws.elementOverlay_.MirrorForShot(0); // across X, which halves a body
        return true;
    }
    if (panel == "edit-mesh-symmetry-planes" || panel == "edit-mesh-symmetry-radial") {
        // Mirrored in two planes at once, and in wedges round the vertical.
        session->SetLevel(edit::MeshLevel::Polygon);
        picks.Clear();
        ws.elementOverlay_.SymmetryForShot(panel == "edit-mesh-symmetry-radial" ? 7 : 3, false);
        return true;
    }
    if (panel == "edit-mesh-symmetry" || panel == "edit-mesh-symmetry-move") {
        // Live Symmetry: its plane being placed, the model already showing what
        // it makes; and on, a patch of the source moved with its copy following.
        const bool move = panel == "edit-mesh-symmetry-move";
        session->SetLevel(move ? edit::MeshLevel::Vertex : edit::MeshLevel::Polygon);
        picks.Clear();
        ws.elementOverlay_.SymmetryForShot(1, move);
        if (move) {
            ws.elementOverlay_.SelectLoopForShot();
            ws.elementOverlay_.MoveForShot(Vector3f{0.0f, 25.0f, 0.0f}, false, false);
        }
        return true;
    }
    if (panel == "edit-mesh-planar") {
        // Make Planar's own plane -- the FITTED one, which nothing could draw
        // before `FitPlane` -- and the way each point travels onto it (UX §5.2).
        session->SetLevel(edit::MeshLevel::Polygon);
        picks.Clear();
        picks.Set(drawn.front());
        ws.elementOverlay_.PlanarForShot(3);
        return true;
    }
    if (panel == "edit-mesh-dissolve") {
        // The edges To Polygons would take away, lit where they are (UX §7.5):
        // the counts line says how many and this says which.
        session->SetLevel(edit::MeshLevel::Polygon);
        picks.Clear();
        picks.Set(drawn.front());
        ws.elementOverlay_.DissolveForShot(edit::ToolId::ToPolygons);
        return true;
    }
    if (panel == "edit-mesh-bridge") {
        // §3.16's Polygon form: two polygons a way apart, replaced by a band of
        // quads between their rims.
        session->SetLevel(edit::MeshLevel::Polygon);
        picks.Clear();
        picks.Set(drawn.front());
        ws.elementOverlay_.BridgeFacesForShot();
        return true;
    }
    if (panel == "edit-mesh-gizmo") {
        // The Mesh level's own gizmo, standing on the selected mesh: it moves
        // every vertex of it, which is what that level is about (UX §7.5).
        session->SetLevel(edit::MeshLevel::Mesh);
        picks.Clear();
        picks.Set(drawn.front());
        session->Gizmo().tool = edit::TransformTool::Move;
        return true;
    }
    if (panel == "edit-mesh-space") {
        // The Polygon level's loop with the gizmo in Parent space: the bone the
        // loop hangs from turns the gizmo, and the ribbon's Space row says so.
        session->SetLevel(edit::MeshLevel::Polygon);
        picks.Clear();
        ws.elementOverlay_.SelectLoopForShot();
        session->Gizmo().space = edit::TransformSpace::Parent;
        // The group collapses at the shot's 1280 px; held open, the rows show.
        ui::HoldGroupOpen(i18n::tr("ribbon.group.transform"));
        return true;
    }
    if (panel == "edit-mesh-lattice" || panel == "edit-mesh-lattice-mesh") {
        // The Control Gizmo: a 4x4x4 lattice round a patch of polygons, or round
        // a whole mesh, its far top corner pulled out so the bend is on screen.
        const bool whole = panel == "edit-mesh-lattice-mesh";
        session->SetLevel(whole ? edit::MeshLevel::Mesh : edit::MeshLevel::Polygon);
        picks.Clear();
        if (whole)
            picks.Set(drawn.front());
        else
            ws.elementOverlay_.SelectLoopForShot();
        ws.elementOverlay_.LatticeForShot(3, Vector3f{0.25f, 0.25f, 0.35f});
        return true;
    }
    if (panel == "edit-mesh-mirror-tool" || panel == "edit-mesh-mirrored") {
        // Mirror armed over one mesh across X from its own centre, the
        // reflection drawn; and the same applied as a copy.
        session->SetLevel(edit::MeshLevel::Mesh);
        picks.Clear();
        picks.Set(drawn.front());
        ws.elementOverlay_.MirrorToolForShot(0, panel == "edit-mesh-mirrored", true);
        return true;
    }
    if (panel == "edit-mesh-delete") {
        // And the question Delete asks before it takes one away (§7.5).
        session->SetLevel(edit::MeshLevel::Mesh);
        SelectMeshesForShot(app, {drawn.front()});
        ws.panel_.deleteRequested_ = true;
        return true;
    }
    if (panel == "edit-mesh-created") {
        // The mesh a Create MAKES: a box of its own, wearing no material, which
        // is what a new mesh wears until one is chosen for it (§6.1). The
        // selection and the rebuild are `EditAfterSettleForShot`'s, because the
        // mesh does not exist until the overlay has run.
        session->SetLevel(edit::MeshLevel::Mesh);
        picks.Clear();
        ws.elementOverlay_.CreateNowForShot(edit::PrimitiveKind::Box);
        return true;
    }
    if (panel == "edit-mesh-create-mesh") {
        // The same steps at the MESH level, which is where a new mesh is most
        // often made and where Create was a press for a round too long: the
        // shape follows the pointer and waits for the click that places it.
        session->SetLevel(edit::MeshLevel::Mesh);
        ws.panel_.shotTab_ = 1; // the tab the button was pressed on
        ws.elementOverlay_.CreateStepForShot(edit::PrimitiveKind::Box);
        return true;
    }
    if (panel == "edit-mesh-create-place" || panel == "edit-mesh-create-base") {
        // Create armed, on its first step (UX §7.6). With a pointer alone the
        // shot is the shape following it, waiting to be placed; with
        // `--ui-shot-drag` the press places it and the move sizes its base, so
        // the two shots are the two halves of the same gesture.
        session->SetLevel(edit::MeshLevel::Polygon);
        picks.Clear();
        picks.Set(drawn.front());
        ws.elementOverlay_.CreateStepForShot(edit::PrimitiveKind::Box);
        return true;
    }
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
    if (panel == "edit-mesh-lods-preview") {
        // The same section with Preview level on (§8.3): the actor is the
        // ladder's level 2, and the element levels are off.
        wem::LodExport lods = source.lodExport;
        lods.generate = true;
        session->Commit(edit::SetLodExport(session->Document(), model, lods));
        std::vector<u32> biggest(drawn.begin(), drawn.begin() + std::min<usize>(drawn.size(), 3));
        SelectMeshesForShot(app, biggest);
        ws.panel_.lodsShot_ = true;
        ws.panel_.lodsScroll_ = true;
        app.Edit().SetLodPreview(2);
        return true;
    }
    if (panel == "edit-mesh-lod-bar") {
        // The viewport bar's LOD row over the same ladder: generation on,
        // level 2 picked, and the Shading plate open on it.
        wem::LodExport lods = source.lodExport;
        lods.generate = true;
        session->Commit(edit::SetLodExport(session->Document(), model, lods));
        app.Edit().SetLodPreview(2);
        // The bar itself is the shell's, which holds the plate open.
        return true;
    }
    if (panel == "edit-mesh-lods") {
        // EDIT_MODE_MODELLING_PLAN.md MX2: generation on, the three biggest
        // drawn meshes selected, and the section open with its counts.
        wem::LodExport lods = source.lodExport;
        lods.generate = true;
        session->Commit(edit::SetLodExport(session->Document(), model, lods));
        std::vector<u32> biggest(drawn.begin(), drawn.begin() + std::min<usize>(drawn.size(), 3));
        SelectMeshesForShot(app, biggest);
        ws.panel_.lodsShot_ = true;
        ws.panel_.lodsScroll_ = true;
        return true;
    }
    if (panel == "edit-mesh-merge") {
        std::vector<u32> best;
        bool telling = false;
        for (usize a = 0; a < drawn.size() && !telling; ++a) {
            for (usize b = a + 1; b < drawn.size() && !telling; ++b) {
                edit::MeshSelection pair;
                pair.SetAll({drawn[a], drawn[b]});
                pair.Add(drawn[a]);
                if (edit::CanMerge(session->Document(), model, pair, session->DrawnProfile(),
                                   io::MdxVersionForWemProfile(session->DrawnProfile()))
                        .refusal != edit::MergeRefusal::None)
                    continue;
                if (best.empty())
                    best = {drawn[a], drawn[b]};
                if (!edit::MergeDifferences(session->Document(), model, pair).empty()) {
                    best = {drawn[a], drawn[b]};
                    telling = true;
                }
            }
        }
        if (best.empty())
            return false;
        SelectMeshesForShot(app, best);
        ws.panel_.mergeRequested_ = true;
        return true;
    }

    if (panel == "edit-mesh-wire") {
        // The wireframe: See-Through with Edges (VIEWPORT_MENU_REDESIGN.md §5.2).
        app.Views().Of(Workspace::Mesh).view = DebugView::SeeThrough;
        app.Views().Of(Workspace::Mesh).edges = true;
    }
    picks.Set(drawn.front());
    if (drawn.size() > 1)
        ws.meshOverlay_.HoverForShot(drawn[1]);
    return true;
}

// The mesh Create made during the settle: selected, so the form under the list
// shows its material -- none -- and the actor rebuilt, because the shot ticks
// dt = 0 and the auto-rebuild's timer never reaches its delay.
bool shots::MeshShots::AfterSettle(const ShotHost& host, std::string_view panel) {
    if (panel == "edit-mesh-retopo") {
        // Unselected, so the shot shows the textures across the new quads.
        ViewerApp& app = host.app;
        if (edit::EditSession* session = app.Edit().Session())
            session->MeshPicks().Clear();
        app.Service().SetActiveScene(app.Documents().ActiveScene());
        return app.Edit().Apply();
    }
    if (panel == "edit-mesh-created") {
        ViewerApp& app = host.app;
        edit::EditSession* session = app.Edit().Session();
        if (!session)
            return false;
        const wem::Model& model = session->Document().models[session->ModelIndex()];
        if (model.meshes.empty())
            return false;
        SelectMeshesForShot(app, {static_cast<u32>(model.meshes.size() - 1)});
        app.Service().SetActiveScene(app.Documents().ActiveScene());
        return app.Edit().Apply();
    }
    return false;
}

namespace shots {

namespace {

// The shots this file takes, as scripts/ui-shots.ps1 runs them (shot_table.h).
constexpr ShotInstance kRows[] = {
    {.name = "edit-mesh"},

    // The bars the side buttons open: Forward's tools, Back's levels, and Back's spaces in Nodes.
    {.name = "edit-mesh-switch-tools"},
    {.name = "edit-mesh-switch-levels"},
    {.name = "edit-mesh-hd"},
    {.name = "edit-mesh-wire"},
    {.name = "edit-mesh-multi"},
    {.name = "edit-mesh-hidden"},
    {.name = "edit-mesh-mask"},

    // A click on the drawn profile's box, at (979, 456) on edit-mesh-mask.png:
    // the picked mesh leaves the profile and the selection while its form is up.
    {.name = "edit-mesh-mask-off", .args = "--ui-shot-drag 979 456 979 456 --ui-shot-drop"},
    {.name = "edit-mesh-material-profile"},
    {.name = "edit-mesh-merge"},
    {.name = "edit-mesh-create"},
    {.name = "edit-mesh-lods"},
    {.name = "edit-mesh-lods-preview"},
    {.name = "edit-mesh-lod-bar"},
    {.name = "edit-mesh-vertex"},
    {.name = "edit-mesh-edge"},
    {.name = "edit-mesh-border"},
    {.name = "edit-mesh-polygon"},
    {.name = "edit-mesh-soft"},
    {.name = "edit-mesh-move"},
    {.name = "edit-mesh-moved"},
    {.name = "edit-mesh-weld"},
    {.name = "edit-mesh-weld-ring"},
    {.name = "edit-mesh-toquads"},
    {.name = "edit-mesh-quads"},
    {.name = "edit-mesh-retopo"},
    {.name = "edit-mesh-dissolve"},
    {.name = "edit-mesh-extrude"},

    // The same verb at the Edge level: one quad per selected border edge, which
    // only runs when every selected edge IS a border.
    {.name = "edit-mesh-extrude-edge"},

    // Hinge (§3.8): the same band swung 45 degrees about one of its boundary
    // edges, the caddy open on its Angle.
    {.name = "edit-mesh-hinge"},

    // And the SHORTCUT reaching it: the same run of border edges selected and
    // nothing started, with Shift+E driven into it. A picture with no caddy in
    // it is the key having stopped working.
    {.name = "edit-mesh-edge-border", .args = "--ui-shot-key shift+e"},

    // Fast Extrude (§5.3): Shift held as a gizmo drag begins clones the
    // selection out of its base and the drag moves the clone, with no caddy.
    // Mid-flight first -- the walls stretching behind the clone and NO caddy in
    // the picture -- then dropped: one entry (the Undo lamp lit), the selection
    // on the clone, the gizmo standing where it went. The drag runs up the
    // gizmo's up arrow at the Polygon level's loop, measured on Kael'thas's
    // edit-mesh-polygon.png at 1280 (reference_ui_shot_pointer_gizmo): the
    // origin is at (585, 467) and the arrow's tip at (582, 370).
    {.name = "edit-mesh-extrude-fast",
     .args = "--ui-shot-hold shift --ui-shot-drag 583 405 582 315"},
    {.name = "edit-mesh-extrude-fast-drop",
     .args = "--ui-shot-hold shift --ui-shot-drag 583 405 582 315 --ui-shot-drop"},

    // Its siblings (§5.3): Shift as a ROTATE drag begins is a Fast Hinge, the
    // band swung about the boundary edge nearest the press -- the drag runs
    // along the grey view ring from its top, measured on edit-mesh-hinge-fast
    // with no drag (centre (585, 468), radius 127) -- and Shift as a SCALE
    // drag begins is a Fast Inset, the drag on the gizmo's centre cube down
    // and to the left, which is the direction that shrinks. Dropped, each is
    // one entry with the polygon count up by the walls or the ring; a caddy in
    // any of the four is the Shift-drag having gone back to the amount tool.
    {.name = "edit-mesh-hinge-fast", .args = "--ui-shot-hold shift --ui-shot-drag 585 341 655 361"},
    {.name = "edit-mesh-hinge-fast-drop",
     .args = "--ui-shot-hold shift --ui-shot-drag 585 341 655 361 --ui-shot-drop"},
    {.name = "edit-mesh-inset-fast", .args = "--ui-shot-hold shift --ui-shot-drag 585 467 555 497"},
    {.name = "edit-mesh-inset-fast-drop",
     .args = "--ui-shot-hold shift --ui-shot-drag 585 467 555 497 --ui-shot-drop"},
    {.name = "edit-mesh-chamfer"},
    {.name = "edit-mesh-chamfer-vertex"},
    {.name = "edit-mesh-connect"},
    {.name = "edit-mesh-divide"},
    {.name = "edit-mesh-slice"},
    {.name = "edit-mesh-mirror"},
    {.name = "edit-mesh-symmetry"},
    {.name = "edit-mesh-symmetry-move"},
    {.name = "edit-mesh-symmetry-planes"},
    {.name = "edit-mesh-symmetry-radial"},
    {.name = "edit-mesh-planar"},
    {.name = "edit-mesh-bridge"},
    {.name = "edit-mesh-shell"},
    {.name = "edit-mesh-primitive"},

    // Create, stepped out the way the node editor steps a collision shape
    // (UX 7.6): the shape following the pointer before it is placed, and the
    // base being sized after the press that placed it.
    {.name = "edit-mesh-create-place", .args = "--ui-shot-pointer 560 430"},
    {.name = "edit-mesh-create-base", .args = "--ui-shot-drag 560 430 680 480"},

    // And the same at the MESH level, which is the one that was still a press.
    {.name = "edit-mesh-create-mesh", .args = "--ui-shot-pointer 560 430"},

    // And the mesh it MAKES: white, because it wears no material yet.
    {.name = "edit-mesh-created"},

    // The Mesh level's gizmo and its Delete question.
    {.name = "edit-mesh-gizmo"},
    {.name = "edit-mesh-delete"},

    // The steps (EDIT_MODE_MODELLING_UX_DESIGN.md §2): a tool waiting for the
    // click that says what it works on, and a plane being placed.
    {.name = "edit-mesh-step-pick", .args = "--ui-shot-pointer 500 450"},
    {.name = "edit-mesh-step-aim", .args = "--ui-shot-pointer 620 400"},

    // A gesture that was DRAGGED AND LET GO, which gates the two halves nothing
    // else could: the button comes up and the preview has to still be STANDING
    // with its caddy on it (Apply is what commits), and the amount the drag set
    // has to be ON THE MODEL. Every other amount shot sets its amount in the
    // same frame the tool opens, so the rebuild that follows bakes it in and the
    // picture is right whether or not anything is written live -- which is how a
    // preview that only ever arrived on Apply passed 37 of them.
    {.name = "edit-mesh-hold", .args = "--ui-shot-drag 400 800 400 650 --ui-shot-drop"},
    {.name = "edit-mesh-wheel"},

    // The Edge level's ring, the one with Extrude in it; every other wheel shot
    // stands at the Polygon level.
    {.name = "edit-mesh-wheel-edge"},
    {.name = "edit-mesh-wheel-level"},
    {.name = "edit-mesh-wheel-select"},
    {.name = "edit-mesh-wheel-planar"},
    {.name = "edit-mesh-wheel-align"},

    // The Mesh workspace's (EDIT_MODE_LIVE_GEOMETRY_DESIGN.md §4.3): an extrude
    // applied and a move made twice, each as redrawn in place and as the whole
    // actor rebuilt, which must agree.
    {.name = "edit-mesh-extruded"},
    {.name = "edit-mesh-extruded-rebuilt"},
    {.name = "edit-mesh-moved-twice"},
    {.name = "edit-mesh-moved-twice-rebuilt"},

    // The Control Gizmo round a patch and round a mesh; Mirror armed and
    // applied; the loop's gizmo in Parent space; the wheel's View ring and the
    // look it sets.
    {.name = "edit-mesh-lattice"},
    {.name = "edit-mesh-lattice-mesh"},
    {.name = "edit-mesh-mirror-tool"},
    {.name = "edit-mesh-mirrored"},
    {.name = "edit-mesh-space"},
    {.name = "edit-mesh-wheel-view"},
    {.name = "edit-mesh-see-through"},

    // Posed half-way through a death clip, which Kael'thas lacks (it falls back
    // to Stand): the knight sample's Death 1.
    {.name = "edit-mesh-posed", .model = "$SAMPLES/two_handed_obsidian_knight.wem"},

    // Walks (`--ui-shot-steps`, the files in shot-walks/): a use case with real
    // input, each holding one of the plan's G2 fixes. Their points are of the
    // picture at their own scale, so none is named for a workspace the scale
    // set (-Filter edit-mesh, edit-skin, edit-nodes) runs at another.
    {.id = "walk-target-weld-band",
     .name = "edit-mesh-vertex",
     .args = "--ui-shot-scale 1.25 --ui-shot-steps $WALKS/walk-target-weld-band.txt"},
};

} // namespace

const ShotScenario kMeshShots{"mesh", kRows, &MeshShots::Open, &MeshShots::AfterSettle};

} // namespace shots

} // namespace whiteout::flakes
