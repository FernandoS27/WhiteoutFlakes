// An element level's ribbon groups in the Mesh workspace
// (EDIT_MODE_MODELLING_DESIGN.md §4.1, §5.1): Selection, Transform and the
// level's own.

#include "ui/workspaces/mesh/mesh_workspace.h"

#include "app/viewer_app.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/element_edits.h"
#include "edit/element_selection.h"
#include "edit/soft_selection.h"
#include "edit/transform_pivot.h"
#include "edit/transform_options.h"
#include "imgui_ribbon.h"
#include "localization.h"
#include "ui/ribbon_kit.h"
#include "ui/select_glyphs.h"
#include "ui/services/element_overlay.h"
#include "ui/services/transform_rows.h"
#include "ui/text_layout.h"
#include "ui/ui_context.h"
#include "ui/ui_frame.h"

#include <imgui.h>

#include <array>
#include <span>
#include <string>
#include "ui/workspaces/mesh/mesh_ribbon_shared.h"
#include "ui/workspaces/mesh/mesh_soft_section.h"
#include "ui/workspaces/mesh/mesh_transform_section.h"

namespace whiteout::flakes {

namespace {

namespace wem = ::whiteout::models::wem;

using hotkeys::Hotkey;
using mesh_ribbon::BuildPrimitiveMenu;
using mesh_ribbon::LevelGroup;
using mesh_ribbon::LevelNext;
using mesh_ribbon::LevelRow;
using mesh_ribbon::Previewing;
using ribbon_kit::LevelCommand;
using ribbon_kit::Live;
using ribbon_kit::Pressed;
using ribbon_kit::Tip;
using ribbon_kit::TipText;
using transform_rows::BuildMeshSpaceRows;

} // namespace

// Selection (§4.3): live from MV1.
void MeshWorkspace::BuildElementSelectionGroup(edit::MeshLevel level) {
    using L = edit::MeshLevel;
    edit::EditSession* session = ctx_.app.Edit().Session();
    ui::RibbonGroup(i18n::tr("ribbon.group.selection"), ui::Icon::Pointer, [&] {
        edit::ElementTools fallback;
        edit::ElementTools& tools = session ? session->ElementToolState() : fallback;
        const bool live = session != nullptr;
        using Press = ui::RibbonPress;
        const auto named = [](const char* nameKey, const char* tipKey, Hotkey hotkey = Hotkey::Count) {
            if (!ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                return;
            std::string text = i18n::tr(nameKey);
            if (tipKey)
                text = text + "\n" + i18n::tr(tipKey);
            ui::Tooltip(TipText(text.c_str(), hotkey).c_str());
        };
        // The rows every Selection group has (select_glyphs.h): the set
        // commands, then what connects, then how a drag picks and the tools
        // that select by their own clicks.
        ui::BeginRibbonRows(3, 0.0f);
        using V = ui::SelectVerb;
        struct Command {
            V verb;
            edit::ElementCommand command;
        };
        static constexpr std::array<Command, 5> kCommon = {{
            {V::All, edit::ElementCommand::All},
            {V::None, edit::ElementCommand::None},
            {V::Invert, edit::ElementCommand::Invert},
            {V::Grow, edit::ElementCommand::Grow},
            {V::Shrink, edit::ElementCommand::Shrink},
        }};
        for (usize i = 0; i < kCommon.size(); ++i)
            if (ui::SelectGlyph(i == 0, kCommon[i].verb, live) == Press::Main)
                elementOverlay_.Run(kCommon[i].command);
        // Linked ▾: the glyph runs it, the arrow says where it stops.
        const Press linked = ui::SelectGlyph(true, V::Linked, live, false, true);
        const ui::PopupAnchor linkedAnchor = ui::RibbonIconAnchor();
        if (linked == Press::Main)
            elementOverlay_.Run(edit::ElementCommand::Linked);
        if (linked == Press::Menu)
            ImGui::OpenPopup("##sel.linkedmenu");
        ui::SetNextPopupUnder(linkedAnchor);
        if (ImGui::BeginPopup("##sel.linkedmenu")) {
            struct Stop {
                const char* key;
                u8 bit;
            };
            static constexpr std::array<Stop, 4> kStops = {{{"edit.mesh.select.linked.seams", 1},
                                                            {"edit.mesh.select.linked.hard", 2},
                                                            {"edit.mesh.select.linked.sections", 4},
                                                            {"edit.mesh.select.linked.angle", 8}}};
            for (const Stop& stop : kStops) {
                bool on = (tools.linkStops & stop.bit) != 0;
                if (ImGui::MenuItem(i18n::tr(stop.key), nullptr, &on))
                    tools.linkStops = static_cast<u8>(on ? tools.linkStops | stop.bit : tools.linkStops & ~stop.bit);
            }
            ImGui::EndPopup();
        }
        if (level == L::Edge || level == L::Polygon)
            if (ui::SelectGlyph(false, V::Loop, live) == Press::Main)
                elementOverlay_.Run(edit::ElementCommand::Loop);
        if (level == L::Edge) {
            if (ui::SelectGlyph(false, V::Ring, live) == Press::Main)
                elementOverlay_.Run(edit::ElementCommand::Ring);
            static constexpr LevelCommand kSharp[] = {
                {"##sel.sharp", ui::Icon::SelectSharp, "edit.mesh.select.sharp", "edit.mesh.select.sharp.tip"}};
            ImGui::SameLine(0.0f, ui::RibbonIconGap());
            if (Live(true, kSharp[0], live) == ui::RibbonPress::Main)
                elementOverlay_.Run(edit::ElementCommand::Sharp);
        }
        // Convert ▾: to another level's elements, touching, or with Ctrl+Shift
        // enclosed (3ds Max's rule).
        const Press convert = Pressed(false, "##sel.convert", ui::Icon::Transfer, live, false, true);
        const ui::PopupAnchor convertAnchor = ui::RibbonIconAnchor();
        named("edit.mesh.select.convert", "edit.mesh.select.convert.tip");
        if (convert != Press::None)
            ImGui::OpenPopup("##sel.convertmenu");
        ui::SetNextPopupUnder(convertAnchor);
        if (ImGui::BeginPopup("##sel.convertmenu")) {
            struct To {
                const char* key;
                edit::MeshLevel level;
            };
            static constexpr std::array<To, 4> kTo = {{{"edit.mesh.select.convert.vertex", L::Vertex},
                                                       {"edit.mesh.select.convert.edge", L::Edge},
                                                       {"edit.mesh.select.convert.border", L::Border},
                                                       {"edit.mesh.select.convert.polygon", L::Polygon}}};
            const ImGuiIO& io = ImGui::GetIO();
            for (const To& to : kTo)
                if (to.level != level && ImGui::MenuItem(i18n::tr(to.key)))
                    elementOverlay_.Convert(to.level, io.KeyCtrl && io.KeyShift);
            ImGui::EndPopup();
        }
        ui::DragGlyphs(true, tools.lasso, &tools.through, live);
        if (level != L::Border &&
            ui::SelectGlyph(false, V::Path, live, elementOverlay_.PathArmed(false)) == Press::Main)
            elementOverlay_.Path(false);
        if (level == L::Edge &&
            ui::SelectGlyph(false, V::PartialLoop, live, elementOverlay_.PathArmed(true)) == Press::Main)
            elementOverlay_.Path(true);
        // Soft Selection ▾: the glyph switches it, the arrow picks its falloff,
        // which is also asking for it.
        edit::SoftSelection off;
        edit::SoftSelection& soft = session ? session->State<edit::SoftSelection>() : off;
        const Press softly = ui::SelectGlyph(false, V::Soft, live, soft.on, true);
        const ui::PopupAnchor softAnchor = ui::RibbonIconAnchor();
        if (softly == Press::Main)
            elementOverlay_.SwitchSoft();
        if (softly == Press::Menu)
            ImGui::OpenPopup("##sel.softmenu");
        ui::SetNextPopupUnder(softAnchor);
        if (ImGui::BeginPopup("##sel.softmenu")) {
            if (mesh_soft::FalloffRows(soft.falloff) && !soft.on)
                elementOverlay_.SwitchSoft();
            ImGui::EndPopup();
        }
        ui::EndRibbonRows();
    });
}

void MeshWorkspace::BuildElementLevelGroups(edit::MeshLevel level) {
    using L = edit::MeshLevel;
    edit::EditSession* session = ctx_.app.Edit().Session();
    BuildElementSelectionGroup(level);

    // ---- Transform (§5.3): the gizmo's tools, space and snaps, live from MV2 ----
    static constexpr LevelCommand kMove[] = {
        {"##xf.move", ui::Icon::Move, "edit.move", nullptr, false, Hotkey::Move},
        {"##xf.rotate", ui::Icon::Rotate, "edit.rotate", nullptr, false, Hotkey::Rotate},
        {"##xf.scale", ui::Icon::Scale, "edit.scale", nullptr, false, Hotkey::Scale},
        // Its caret picks what it snaps to (§5.10).
        {"##xf.snap", ui::Icon::SnapVertex, "edit.mesh.section.snap", "edit.mesh.section.snap.tip", true,
         Hotkey::MeshSnap},
    };
    static constexpr LevelCommand kLattice[] = {{"##xf.lattice", ui::Icon::Lattice, "edit.mesh.tool.lattice",
                                                 "edit.mesh.tool.lattice.elements.tip", false, Hotkey::ControlGizmo},
                                                {"##xf.lattice", ui::Icon::Lattice, "edit.mesh.tool.lattice",
                                                 "edit.mesh.tool.lattice.polygon.tip", false, Hotkey::ControlGizmo}};
    static constexpr LevelCommand kShape[] = {
        // No caret: it declared one that was never read, and the tool behind it
        // is not built either (§3.17).
        {"##xf.symmetry", ui::Icon::Symmetry, "edit.mesh.tool.symmetry", "edit.mesh.tool.symmetry.tip", false,
         Hotkey::Symmetry},
        {"##xf.preserve_uvs", ui::Icon::PreserveUvs, "edit.mesh.tool.preserve_uvs", "edit.mesh.tool.preserve_uvs.tip"},
        {"##xf.edge_slide", ui::Icon::EdgeSlide, "edit.mesh.tool.edge_slide", "edit.mesh.tool.edge_slide.tip"},
        {"##xf.make_planar", ui::Icon::MakePlanar, "edit.mesh.tool.make_planar", "edit.mesh.tool.make_planar.tip", true},
    };
    static constexpr LevelCommand kNormals = {"##xf.normals", ui::Icon::RecomputeNormals, "edit.mesh.transform.recompute_normals",
                                              "edit.mesh.transform.recompute_normals.tip"};
    ui::RibbonGroup(i18n::tr("ribbon.group.transform"), ui::Icon::Move, [&] {
        const bool live = session != nullptr;
        edit::TransformOptions fallbackGizmo;
        edit::TransformOptions& gizmo = session ? session->Gizmo() : fallbackGizmo;
        edit::ElementTools fallbackTools;
        edit::ElementTools& tools = session ? session->ElementToolState() : fallbackTools;
        using Press = ui::RibbonPress;
        ui::BeginRibbonRows(2, 0.0f);
        constexpr edit::TransformTool kTools[] = {edit::TransformTool::Move, edit::TransformTool::Rotate,
                                                  edit::TransformTool::Scale};
        for (usize i = 0; i < 3; ++i)
            if (Live(i == 0, kMove[i], live, gizmo.tool == kTools[i]) == Press::Main)
                elementOverlay_.PickGizmo(kTools[i]);
        // Snapping ▾: the glyph switches it, the arrow picks what it lands on,
        // which is also asking for it.
        edit::ElementSnap off;
        edit::ElementSnap& snap = session ? session->State<edit::ElementSnap>() : off;
        const Press snapping = Live(false, kMove[3], live, snap.on);
        const ui::PopupAnchor snapAnchor = ui::RibbonIconAnchor();
        if (snapping == Press::Main)
            elementOverlay_.SwitchSnap();
        if (snapping == Press::Menu)
            ImGui::OpenPopup("##xf.snapmenu");
        ui::SetNextPopupUnder(snapAnchor);
        if (ImGui::BeginPopup("##xf.snapmenu")) {
            if (mesh_transform::SnapRows(snap.to) && !snap.on)
                elementOverlay_.SwitchSnap();
            ImGui::Separator();
            ImGui::BeginDisabled(snap.to != edit::SnapFeature::Vertex);
            ImGui::MenuItem(i18n::tr("edit.mesh.transform.weld_on_snap"), nullptr, &snap.weld);
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                ui::Tooltip(i18n::tr("edit.mesh.transform.weld_on_snap.tip"));
            ImGui::EndDisabled();
            ImGui::EndPopup();
        }
        LevelRow({&kShape[1], 2});
        if (Live(false, kNormals, live, tools.recomputeNormals) == Press::Main)
            tools.recomputeNormals = !tools.recomputeNormals;
        // Live Symmetry: lit while it is on, and while its plane is placed.
        if (Live(false, kShape[0], live, elementOverlay_.SymmetryArmed() || elementOverlay_.SymmetryOn()) ==
            Press::Main)
            elementOverlay_.Symmetry();
        // Make Planar puts its plane up, and its caret picks which way the plane
        // faces (`ElementTools::planarAxis`); the caddy holds the rest.
        LevelCommand planarCommand = kShape[3];
        if (level != L::Border)
            planarCommand.hotkey = Hotkey::MakePlanar;
        // A border is no surface to flatten: the one level it is greyed at.
        const Press planar = Live(false, planarCommand, live && level != L::Border);
        const ui::PopupAnchor planarAnchor = ui::RibbonIconAnchor();
        if (planar == Press::Main)
            elementOverlay_.MakePlanar();
        if (planar == Press::Menu)
            ImGui::OpenPopup("##xf.planarmenu");
        ui::SetNextPopupUnder(planarAnchor);
        if (ImGui::BeginPopup("##xf.planarmenu")) {
            static constexpr std::array<const char*, 6> kPlanes = {
                "edit.mesh.wheel.plane_x",   "edit.mesh.wheel.plane_y",      "edit.mesh.wheel.plane_z",
                "edit.mesh.wheel.plane_fit", "edit.mesh.wheel.plane_normal", "edit.mesh.wheel.plane_view"};
            for (u32 plane = 0; plane < kPlanes.size(); ++plane)
                if (ImGui::MenuItem(i18n::tr(kPlanes[plane]), nullptr, tools.planarAxis == plane)) {
                    tools.planarAxis = plane;
                    elementOverlay_.MakePlanar();
                }
            ImGui::EndPopup();
        }
        // After the popup, so its anchor is Make Planar's.
        if (Live(false, kLattice[level == L::Polygon ? 1 : 0], live,
                 Previewing(session, edit::LiveTool::Lattice)) == Press::Main)
            elementOverlay_.ControlGizmo();
        ui::EndRibbonRows();
        BuildMeshSpaceRows(gizmo, live);
    });

    // ---- The level's own group ----
    const bool live = session != nullptr;
    edit::ElementTools fallbackTools;
    edit::ElementTools& tools = session ? session->ElementToolState() : fallbackTools;
    // A glyph runs its tool and its caret picks the type, which until now only
    // the panel had: the one parameter the commonest tool in the workspace
    // needed, and the only thing in its flow that made the pointer cross the
    // window. A change re-plans an open preview, as the panel's combo does, and
    // both write the same field so they cannot disagree.
    // The caller sets the anchor: `RibbonIconAnchor` answers for the item drawn
    // last, which by the time two popups are built is not this one's button.
    const auto typeMenu = [](const char* id, std::span<const char* const> keys, u32 kind, const auto& set) {
        if (!ImGui::BeginPopup(id))
            return;
        for (u32 i = 0; i < keys.size(); ++i)
            if (ImGui::MenuItem(i18n::tr(keys[i]), nullptr, i == kind) && i != kind)
                set(i);
        ImGui::EndPopup();
    };
    // Extrude at the Edge and Border levels.
    const auto stripExtrude = [&](bool first, const LevelCommand& command) {
        static constexpr const char* kKeys[] = {"edit.mesh.tool.extrude.local", "edit.mesh.tool.extrude.group",
                                                "edit.mesh.tool.extrude.edge"};
        const ui::RibbonPress press =
            Live(first, command, live, Previewing(session, edit::LiveTool::ExtrudeBorder));
        const ui::PopupAnchor anchor = ui::RibbonIconAnchor();
        if (press == ui::RibbonPress::Main)
            elementOverlay_.Extrude();
        if (press == ui::RibbonPress::Menu)
            ImGui::OpenPopup("##strip.extrudetype");
        ui::SetNextPopupUnder(anchor);
        typeMenu("##strip.extrudetype", kKeys, tools.edgeType, [&](u32 i) {
            tools.edgeType = i;
            if (Previewing(session, edit::LiveTool::ExtrudeBorder))
                elementOverlay_.Extrude();
        });
    };
    if (level == L::Vertex) {
        static constexpr LevelCommand kWelds[] = {
            {"##v.target_weld", ui::Icon::TargetWeld, "edit.mesh.tool.target_weld", "edit.mesh.tool.target_weld.tip",
             false, Hotkey::TargetWeld},
            {"##v.weld", ui::Icon::Weld, "edit.mesh.tool.weld", "edit.mesh.tool.weld.tip", false, Hotkey::Weld},
        };
        static constexpr LevelCommand kA[] = {
            {"##v.collapse", ui::Icon::Collapse, "edit.mesh.tool.collapse", "edit.mesh.tool.collapse.tip", false,
             Hotkey::Collapse},
            {"##v.remove", ui::Icon::Remove, "edit.mesh.tool.remove", "edit.mesh.tool.remove.tip", false,
             Hotkey::Remove},
            {"##v.delete", ui::Icon::Delete, "edit.mesh.tool.delete", "edit.mesh.tool.delete_vertex.tip", false,
             Hotkey::Delete},
        };
        static constexpr LevelCommand kB[] = {
            {"##v.chamfer", ui::Icon::Chamfer, "edit.mesh.tool.chamfer", "edit.mesh.tool.chamfer_vertex.tip", false,
             Hotkey::Chamfer},
            {"##v.connect", ui::Icon::Connect, "edit.mesh.tool.connect", "edit.mesh.tool.connect.tip", false,
             Hotkey::Connect},
            {"##v.create_polygon", ui::Icon::CreatePolygon, "edit.mesh.tool.create_polygon",
             "edit.mesh.tool.create_polygon.tip", false, Hotkey::MakeFace},
            {"##v.cut", ui::Icon::Cut, "edit.mesh.tool.cut", "edit.mesh.tool.cut.tip", false, Hotkey::Cut},
        };
        ui::RibbonGroup(i18n::tr("ribbon.group.vertex"), ui::Icon::Vertex, [&] {
            ui::BeginRibbonRows(2, 0.0f);
            // Target Weld is a click mode, lit while armed; Weld is a press.
            if (Live(true, kWelds[0], live, elementOverlay_.TargetWeldArmed()) == ui::RibbonPress::Main)
                elementOverlay_.ArmTargetWeld();
            if (Live(false, kWelds[1], live) == ui::RibbonPress::Main)
                elementOverlay_.Weld();
            ImGui::SameLine(0.0f, ui::RibbonIconGap());
            if (Live(true, kA[0], live) == ui::RibbonPress::Main)
                elementOverlay_.Collapse();
            if (Live(false, kA[1], live) == ui::RibbonPress::Main)
                elementOverlay_.Remove();
            if (Live(false, kA[2], live) == ui::RibbonPress::Main)
                elementOverlay_.Delete();
            // Chamfer first, as the Edge group has it: one verb at both levels.
            if (Live(true, kB[0], live, Previewing(session, edit::LiveTool::Chamfer)) == ui::RibbonPress::Main)
                elementOverlay_.Chamfer();
            if (Live(false, kB[1], live) == ui::RibbonPress::Main)
                elementOverlay_.Connect();
            if (Live(false, kB[2], live, elementOverlay_.PolygonArmed()) == ui::RibbonPress::Main)
                elementOverlay_.CreatePolygon();
            if (Live(false, kB[3], live, elementOverlay_.CutArmed()) == ui::RibbonPress::Main)
                elementOverlay_.ArmCut();
            ui::EndRibbonRows();
        });
    } else if (level == L::Edge) {
        static constexpr LevelCommand kA[] = {
            {"##e.chamfer", ui::Icon::Chamfer, "edit.mesh.tool.chamfer", "edit.mesh.tool.chamfer.tip", false,
             Hotkey::Chamfer},
            {"##e.connect", ui::Icon::Connect, "edit.mesh.tool.connect", "edit.mesh.tool.connect.tip", false,
             Hotkey::Connect},
            {"##e.loop_cut", ui::Icon::LoopCut, "edit.mesh.tool.loop_cut", "edit.mesh.tool.loop_cut.tip", false,
             Hotkey::LoopCut},
            {"##e.swift_loop", ui::Icon::SwiftLoop, "edit.mesh.swift", "edit.mesh.swift.tip"},
            {"##e.insert_vertex", ui::Icon::InsertVertex, "edit.mesh.tool.insert_vertex",
             "edit.mesh.tool.insert_vertex.tip", false, Hotkey::InsertVertex},
            {"##e.divide", ui::Icon::Divide, "edit.mesh.tool.divide", "edit.mesh.tool.divide.tip", false,
             Hotkey::Divide},
            {"##e.cut", ui::Icon::Cut, "edit.mesh.tool.cut", "edit.mesh.tool.cut.tip", false, Hotkey::Cut},
            {"##e.stitch", ui::Icon::Stitch, "edit.mesh.tool.stitch", "edit.mesh.tool.stitch.tip"},
            {"##e.bridge", ui::Icon::Bridge, "edit.mesh.tool.bridge", "edit.mesh.tool.bridge_edge.tip", false,
             Hotkey::Bridge},
        };
        static constexpr LevelCommand kB[] = {
            {"##e.collapse", ui::Icon::Collapse, "edit.mesh.tool.collapse", "edit.mesh.tool.collapse.tip", false,
             Hotkey::Collapse},
            {"##e.remove", ui::Icon::Remove, "edit.mesh.tool.remove", "edit.mesh.tool.remove.tip", false,
             Hotkey::Remove},
            {"##e.dissolve_loop", ui::Icon::DissolveLoop, "edit.mesh.dissolve_loop",
             "edit.mesh.dissolve_loop.tip"},
            {"##e.delete", ui::Icon::Delete, "edit.mesh.tool.delete", "edit.mesh.tool.delete_edge.tip", false,
             Hotkey::Delete},
        };
        static constexpr LevelCommand kTurn = {"##e.turn", ui::Icon::Turn, "edit.mesh.tool.turn", "edit.mesh.tool.turn.tip",
                                               false, Hotkey::Turn};
        static constexpr LevelCommand kC[] = {
            {"##e.hard", ui::Icon::Hard, "edit.mesh.tool.hard", nullptr, false, Hotkey::Hard},
            {"##e.soft", ui::Icon::Soft, "edit.mesh.tool.soft", nullptr, false, Hotkey::Soft},
            {"##e.extrude", ui::Icon::Extrude, "edit.mesh.tool.extrude", "edit.mesh.tool.extrude_edge.tip", true,
             Hotkey::Extrude},
            {"##e.inset", ui::Icon::Inset, "edit.mesh.tool.inset", "edit.mesh.tool.inset_edge.tip", true,
             Hotkey::Inset},
        };
        ui::RibbonGroup(i18n::tr("ribbon.group.edge"), ui::Icon::Edge, [&] {
            ui::BeginRibbonRows(2, 0.0f);
            if (Live(true, kA[0], live, Previewing(session, edit::LiveTool::Chamfer)) ==
                ui::RibbonPress::Main)
                elementOverlay_.Chamfer();
            if (Live(false, kA[1], live, Previewing(session, edit::LiveTool::Connect)) ==
                ui::RibbonPress::Main)
                elementOverlay_.Connect();
            // Swift Loop is Loop Cut's click mode too: only one of the two is lit.
            const bool swift = elementOverlay_.SwiftArmed();
            if (Live(false, kA[2], live,
                     (elementOverlay_.LoopCutArmed() && !swift) || Previewing(session, edit::LiveTool::LoopCut)) ==
                ui::RibbonPress::Main)
                elementOverlay_.ArmLoopCut();
            if (Live(false, kA[3], live, swift) == ui::RibbonPress::Main)
                elementOverlay_.ArmSwiftLoop();
            if (Live(false, kA[4], live, elementOverlay_.InsertVertexArmed()) == ui::RibbonPress::Main)
                elementOverlay_.ArmInsertVertex();
            if (Live(false, kA[5], live) == ui::RibbonPress::Main)
                elementOverlay_.Divide();
            if (Live(false, kA[6], live, elementOverlay_.CutArmed()) == ui::RibbonPress::Main)
                elementOverlay_.ArmCut();
            if (Live(false, kA[7], live, elementOverlay_.Draft().tool == edit::ToolId::Stitch) ==
                ui::RibbonPress::Main)
                elementOverlay_.StartToolById(edit::ToolId::Stitch);
            if (Live(false, kA[8], live, elementOverlay_.Draft().tool == edit::ToolId::Bridge) ==
                ui::RibbonPress::Main)
                elementOverlay_.Bridge();
            if (Live(true, kB[0], live) == ui::RibbonPress::Main)
                elementOverlay_.Collapse();
            if (Live(false, kB[1], live) == ui::RibbonPress::Main)
                elementOverlay_.Remove();
            if (Live(false, kB[2], live) == ui::RibbonPress::Main)
                elementOverlay_.DissolveLoop();
            if (Live(false, kB[3], live) == ui::RibbonPress::Main)
                elementOverlay_.Delete();
            // Turn is a click mode on the drawn diagonals (§3.4), lit while armed.
            ImGui::SameLine(0.0f, ui::RibbonIconGap());
            if (Live(false, kTurn, live, elementOverlay_.TurnArmed()) == ui::RibbonPress::Main)
                elementOverlay_.ArmTurn();
            ImGui::SameLine(0.0f, ui::RibbonIconGap());
            if (Live(true, kC[0], live) == ui::RibbonPress::Main)
                elementOverlay_.Sharpen(true);
            if (Live(false, kC[1], live) == ui::RibbonPress::Main)
                elementOverlay_.Sharpen(false);
            stripExtrude(false, kC[2]);
            // Inset, its caret the side it goes to.
            static constexpr const char* kSides[] = {"edit.mesh.tool.inset.side.inside",
                                                     "edit.mesh.tool.inset.side.outside",
                                                     "edit.mesh.tool.inset.side.both"};
            const bool insetting = Previewing(session, edit::LiveTool::Inset);
            const ui::RibbonPress inset = Live(false, kC[3], live, insetting);
            const ui::PopupAnchor insetAnchor = ui::RibbonIconAnchor();
            if (inset == ui::RibbonPress::Main)
                elementOverlay_.Inset();
            if (inset == ui::RibbonPress::Menu)
                ImGui::OpenPopup("##e.insetside");
            ui::SetNextPopupUnder(insetAnchor);
            typeMenu("##e.insetside", kSides, tools.insetSide, [&](u32 i) {
                tools.insetSide = i;
                if (insetting)
                    elementOverlay_.Inset();
            });
            ui::EndRibbonRows();
        });
    } else if (level == L::Border) {
        static constexpr LevelCommand kA[] = {
            {"##b.extrude", ui::Icon::Extrude, "edit.mesh.tool.extrude", "edit.mesh.tool.extrude_border.tip", true,
             Hotkey::Extrude},
            {"##b.cap", ui::Icon::Cap, "edit.mesh.tool.cap", "edit.mesh.tool.cap.tip", false, Hotkey::MakeFace},
            {"##b.bridge", ui::Icon::Bridge, "edit.mesh.tool.bridge", "edit.mesh.tool.bridge.tip", false,
             Hotkey::Bridge},
        };
        static constexpr LevelCommand kB[] = {
            {"##b.create_polygon", ui::Icon::CreatePolygon, "edit.mesh.tool.create_polygon",
             "edit.mesh.tool.create_polygon.tip"},
            {"##b.inset", ui::Icon::Inset, "edit.mesh.tool.inset", "edit.mesh.tool.inset_border.tip", false,
             Hotkey::Inset},
        };
        static constexpr LevelCommand kWelds[] = {
            {"##b.target_weld", ui::Icon::TargetWeld, "edit.mesh.tool.target_weld",
             "edit.mesh.tool.target_weld_edge.tip", false, Hotkey::TargetWeld},
            {"##b.weld", ui::Icon::Weld, "edit.mesh.tool.weld", "edit.mesh.tool.weld.tip", false, Hotkey::Weld},
        };
        static constexpr LevelCommand kDelete = {"##b.delete", ui::Icon::Delete, "edit.mesh.tool.delete",
                                                 "edit.mesh.tool.delete_edge.tip", false, Hotkey::Delete};
        ui::RibbonGroup(i18n::tr("ribbon.group.border"), ui::Icon::Border, [&] {
            ui::BeginRibbonRows(2, 0.0f);
            stripExtrude(true, kA[0]);
            if (Live(false, kA[1], live) == ui::RibbonPress::Main)
                elementOverlay_.Cap();
            if (Live(false, kA[2], live) == ui::RibbonPress::Main)
                elementOverlay_.Bridge();
            if (Live(false, kDelete, live) == ui::RibbonPress::Main)
                elementOverlay_.Delete();
            if (Live(true, kB[0], live, elementOverlay_.PolygonArmed()) == ui::RibbonPress::Main)
                elementOverlay_.CreatePolygon();
            if (Live(false, kB[1], live, Previewing(session, edit::LiveTool::Inset)) == ui::RibbonPress::Main)
                elementOverlay_.Inset();
            ImGui::SameLine(0.0f, ui::RibbonIconGap());
            if (Live(false, kWelds[0], live, elementOverlay_.TargetWeldArmed()) == ui::RibbonPress::Main)
                elementOverlay_.ArmTargetWeld();
            if (Live(false, kWelds[1], live) == ui::RibbonPress::Main)
                elementOverlay_.Weld();
            ui::EndRibbonRows();
        });
    } else if (level == L::Polygon) {
        static constexpr LevelCommand kA[] = {
            {"##p.extrude", ui::Icon::Extrude, "edit.mesh.tool.extrude", "edit.mesh.tool.extrude.tip", true,
             Hotkey::Extrude},
            {"##p.inset", ui::Icon::Inset, "edit.mesh.tool.inset", "edit.mesh.tool.inset.tip", true, Hotkey::Inset},
            {"##p.hinge", ui::Icon::Hinge, "edit.mesh.tool.hinge", "edit.mesh.tool.hinge.tip", false, Hotkey::Hinge},
            {"##p.bridge", ui::Icon::Bridge, "edit.mesh.tool.bridge", "edit.mesh.tool.bridge.tip", false,
             Hotkey::Bridge},
            {"##p.collapse", ui::Icon::Collapse, "edit.mesh.tool.collapse", "edit.mesh.tool.collapse.tip", false,
             Hotkey::Collapse},
        };
        static constexpr LevelCommand kB[] = {
            {"##p.delete", ui::Icon::Delete, "edit.mesh.tool.delete", "edit.mesh.tool.delete.tip", false,
             Hotkey::Remove},
            {"##p.flip", ui::Icon::Flip, "edit.mesh.tool.flip", "edit.mesh.tool.flip.tip", false, Hotkey::Flip},
            {"##p.cut", ui::Icon::Cut, "edit.mesh.tool.cut", "edit.mesh.tool.cut.tip", false, Hotkey::Cut},
            {"##p.loop_segment", ui::Icon::LoopSegment, "edit.mesh.tool.loop_segment",
             "edit.mesh.tool.loop_segment.tip", false, Hotkey::Count},
            {"##p.slice", ui::Icon::Slice, "edit.mesh.tool.slice", "edit.mesh.tool.slice.tip", false, Hotkey::Slice},
        };
        ui::RibbonGroup(i18n::tr("ribbon.group.polygon"), ui::Icon::Polygon, [&] {
            ui::BeginRibbonRows(2, 0.0f);
            static constexpr const char* kExtrudeKeys[] = {"edit.mesh.tool.extrude.group",
                                                           "edit.mesh.tool.extrude.local",
                                                           "edit.mesh.tool.extrude.polygon"};
            static constexpr const char* kInsetKeys[] = {"edit.mesh.tool.inset.group",
                                                         "edit.mesh.tool.inset.polygon"};
            const ui::RibbonPress extrude =
                Live(true, kA[0], live, Previewing(session, edit::LiveTool::Extrude));
            const ui::PopupAnchor extrudeAnchor = ui::RibbonIconAnchor();
            if (extrude == ui::RibbonPress::Main)
                elementOverlay_.Extrude();
            if (extrude == ui::RibbonPress::Menu)
                ImGui::OpenPopup("##p.extrudetype");
            const ui::RibbonPress inset =
                Live(false, kA[1], live, Previewing(session, edit::LiveTool::Inset));
            const ui::PopupAnchor insetAnchor = ui::RibbonIconAnchor();
            if (inset == ui::RibbonPress::Main)
                elementOverlay_.Inset();
            if (inset == ui::RibbonPress::Menu)
                ImGui::OpenPopup("##p.insettype");
            // Both popups after both buttons, so neither anchor is the other's.
            ui::SetNextPopupUnder(extrudeAnchor);
            typeMenu("##p.extrudetype", kExtrudeKeys, static_cast<u32>(tools.extrudeType), [&](u32 i) {
                tools.extrudeType = static_cast<edit::ExtrudeKind>(i);
                if (Previewing(session, edit::LiveTool::Extrude))
                    elementOverlay_.Extrude();
            });
            ui::SetNextPopupUnder(insetAnchor);
            typeMenu("##p.insettype", kInsetKeys, static_cast<u32>(tools.insetType), [&](u32 i) {
                tools.insetType = static_cast<edit::InsetKind>(i);
                if (Previewing(session, edit::LiveTool::Inset))
                    elementOverlay_.Inset();
            });
            // The third amount tool of the group (§3.8), after its two popups
            // so neither anchor is this one's button.
            if (Live(false, kA[2], live, Previewing(session, edit::LiveTool::Hinge)) == ui::RibbonPress::Main)
                elementOverlay_.Hinge();
            if (Live(false, kA[3], live) == ui::RibbonPress::Main)
                elementOverlay_.Bridge();
            if (Live(false, kA[4], live) == ui::RibbonPress::Main)
                elementOverlay_.Collapse();
            if (Live(true, kB[0], live) == ui::RibbonPress::Main)
                elementOverlay_.Delete();
            if (Live(false, kB[1], live) == ui::RibbonPress::Main)
                elementOverlay_.Flip();
            if (Live(false, kB[2], live, elementOverlay_.CutArmed()) == ui::RibbonPress::Main)
                elementOverlay_.ArmCut();
            if (Live(false, kB[3], live, Previewing(session, edit::LiveTool::Connect)) == ui::RibbonPress::Main)
                elementOverlay_.Connect();
            if (Live(false, kB[4], live) == ui::RibbonPress::Main)
                elementOverlay_.Slice();
            ui::EndRibbonRows();
        });
        static constexpr LevelCommand kParts[] = {
            {"##p.detach", ui::Icon::Detach, "edit.mesh.tool.detach", "edit.mesh.tool.detach.tip", true,
             Hotkey::Detach},
            {"##p.duplicate", ui::Icon::Duplicate, "edit.mesh.tool.duplicate", "edit.mesh.tool.duplicate.tip", false,
             Hotkey::Duplicate},
        };
        static constexpr LevelCommand kParts2[] = {
            {"##p.symmetrize", ui::Icon::Symmetrize, "edit.mesh.tool.symmetrize", "edit.mesh.tool.symmetrize.tip", false,
             Hotkey::Symmetrize},
            {"##p.primitive", ui::Icon::Primitive, "edit.mesh.tool.primitive", nullptr, true, Hotkey::Primitive},
        };
        ui::RibbonGroup(i18n::tr("ribbon.group.parts"), ui::Icon::Detach, [&] {
            ui::BeginRibbonRows(2, 0.0f);
            // Detach's three ways are its menu; its button is the first of
            // them, as 3ds Max's is.
            const ui::RibbonPress detach = Live(true, kParts[0], live);
            const ui::PopupAnchor detachAnchor = ui::RibbonIconAnchor();
            if (detach == ui::RibbonPress::Main)
                elementOverlay_.Detach(edit::DetachTo::NewMesh);
            if (detach == ui::RibbonPress::Menu)
                ImGui::OpenPopup("##p.detachmenu");
            ui::SetNextPopupUnder(detachAnchor);
            if (ImGui::BeginPopup("##p.detachmenu")) {
                if (ImGui::MenuItem(i18n::tr("edit.mesh.tool.detach.new")))
                    elementOverlay_.Detach(edit::DetachTo::NewMesh);
                if (ImGui::MenuItem(i18n::tr("edit.mesh.tool.detach.clone")))
                    elementOverlay_.Detach(edit::DetachTo::Clone);
                if (ImGui::MenuItem(i18n::tr("edit.mesh.tool.detach.element")))
                    elementOverlay_.Detach(edit::DetachTo::Element);
                ImGui::EndPopup();
            }
            if (Live(false, kParts[1], live) == ui::RibbonPress::Main)
                elementOverlay_.Duplicate();
            if (Live(true, kParts2[0], live) == ui::RibbonPress::Main)
                elementOverlay_.Symmetrize();
            BuildPrimitiveMenu(false, kParts2[1], live, &elementOverlay_, "##p.primitivemenu");
            ui::EndRibbonRows();
        });
        static constexpr LevelCommand kTopo[] = {
            {"##p.to_quads", ui::Icon::ToQuads, "edit.mesh.tool.to_quads", "edit.mesh.tool.to_quads.tip", false,
             Hotkey::ToQuads},
            {"##p.to_polygons", ui::Icon::ToPolygons, "edit.mesh.tool.to_polygons", "edit.mesh.tool.to_polygons.tip",
             false, Hotkey::ToPolygons},
            {"##p.edit_triangulation", ui::Icon::EditTriangulation, "edit.mesh.tool.edit_triangulation",
             "edit.mesh.tool.edit_triangulation.tip", false, Hotkey::EditTriangulation},
            {"##p.retriangulate", ui::Icon::Retriangulate, "edit.mesh.tool.retriangulate",
             "edit.mesh.tool.retriangulate.tip", false, Hotkey::Retriangulate},
            {"##p.triangulate", ui::Icon::Triangulate, "edit.mesh.tool.triangulate", "edit.mesh.tool.triangulate.tip",
             false, Hotkey::Triangulate},
        };
        ui::RibbonGroup(i18n::tr("ribbon.group.topology"), ui::Icon::ToQuads, [&] {
            ui::BeginRibbonRows(2, 0.0f);
            // To Quads, the first gesture client (§5.4), lit while its
            // preview is up; To Polygons, Retriangulate and Triangulate are
            // presses; Edit Triangulation is a click mode. Their parameters
            // and counts are the tool's caddy.
            const edit::LiveGesture* open = session ? session->Live() : nullptr;
            const bool joining = open && open->tool == edit::LiveTool::ToQuads;
            if (Live(true, kTopo[0], live, joining) == ui::RibbonPress::Main)
                elementOverlay_.ToQuads();
            if (Live(false, kTopo[1], live) == ui::RibbonPress::Main)
                elementOverlay_.ToPolygons();
            if (Live(false, kTopo[2], live, elementOverlay_.EditTriangulationArmed()) == ui::RibbonPress::Main)
                elementOverlay_.ArmEditTriangulation();
            if (Live(true, kTopo[3], live) == ui::RibbonPress::Main)
                elementOverlay_.Retriangulate();
            if (Live(false, kTopo[4], live) == ui::RibbonPress::Main)
                elementOverlay_.Triangulate();
            ui::EndRibbonRows();
        });
    }
}

} // namespace whiteout::flakes
