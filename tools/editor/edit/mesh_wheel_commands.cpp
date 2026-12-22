#include "edit/mesh_wheel_commands.h"

#include "edit/mesh_steps.h"
#include "edit/tool_fields.h"

#include <array>
#include <utility>

namespace whiteout::flakes::edit {

namespace {

using C = MeshWheelCommand;
using tools::WheelCheck;

/// Builds one ring's items with the state's lookup at hand.
struct Ring {
    const MeshWheelState& state;
    MeshWheelRing out;

    const char* T(const char* key) const {
        return state.tr(key);
    }
    MeshWheelItem& Add(ui::Icon icon, const char* key, u32 id, bool enabled = true) {
        MeshWheelItem item;
        item.icon = icon;
        item.label = T(key);
        item.id = id;
        item.enabled = enabled;
        out.items.push_back(std::move(item));
        return out.items.back();
    }
    /// A command, refused with one sentence when it acts on a selection and
    /// there is none: the sector stays where it is, as the wheel plan asks.
    MeshWheelItem& Command(ui::Icon icon, const char* key, C command, u32 arg = 0) {
        const bool needs = MeshWheelNeedsSelection(command);
        MeshWheelItem& item = Add(icon, key, PackMeshWheel(command, arg), !needs || state.selection);
        if (!item.enabled)
            item.note = T("edit.mesh.refused.empty_selection");
        return item;
    }
    MeshWheelItem& Opens(ui::Icon icon, const char* key, MeshSubmenu submenu) {
        MeshWheelItem& item = Add(icon, key, 0);
        item.opens = submenu;
        return item;
    }
    /// A toggle: its pip, and it stays up so a second can follow.
    MeshWheelItem& Toggle(ui::Icon icon, const char* key, C command, bool on, u32 arg = 0) {
        MeshWheelItem& item = Add(icon, key, PackMeshWheel(command, arg));
        item.check = on ? WheelCheck::On : WheelCheck::Off;
        item.sticky = true;
        return item;
    }
    /// Close the sectors: what follows is the list.
    void EndSectors() {
        out.sectors = static_cast<i32>(out.items.size());
    }
};

} // namespace

bool MeshWheelNeedsSelection(MeshWheelCommand command) {
    switch (command) {
    // The tools that act on whole meshes, or on nothing: at the Mesh level they
    // run over every offered mesh, and a level change or a view command never
    // wanted a selection in the first place.
    case C::ToQuads:
    case C::ToPolygons:
    case C::Retriangulate:
    case C::Triangulate:
    case C::Merge:
    case C::Primitive:
    case C::Symmetrize:
    case C::Symmetry:
    case C::MirrorFlip:
    case C::SetLevel:
    case C::ShowAll:
    case C::UnfreezeAll:
    case C::ClearSeeThrough:
    case C::Frame:
    case C::HiddenMeshes:
    case C::SelectAll:
    case C::SelectNone:
    case C::SelectInvert:
    case C::SoftSelection:
    // The click modes arm on nothing and take their own picks.
    case C::Cut:
    case C::TargetWeld:
    case C::LoopCut:
    case C::InsertVertex:
    case C::Turn:
    case C::EditTriangulation:
    case C::None:
    case C::Count:
        return false;
    default:
        return true;
    }
}

MeshWheelRing BuildMeshRing(const MeshWheelState& state) {
    Ring r{state, {}};
    switch (state.level) {
    case MeshLevel::Mesh:
        // Whole meshes: the Topology verbs, what makes a mesh, and Merge.
        r.Command(ui::Icon::ToQuads, "edit.mesh.tool.to_quads", C::ToQuads);
        r.Command(ui::Icon::ToPolygons, "edit.mesh.tool.to_polygons", C::ToPolygons);
        r.Command(ui::Icon::Retriangulate, "edit.mesh.tool.retriangulate", C::Retriangulate);
        r.Opens(ui::Icon::Primitive, "edit.wheel.create", MeshSubmenu::Create);
        r.Opens(ui::Icon::MeshLevel, "ribbon.group.level", MeshSubmenu::Level);
        r.Opens(ui::Icon::Symmetrize, "edit.mesh.tool.symmetrize", MeshSubmenu::Symmetry);
        r.Add(ui::Icon::Merge, "edit.mesh.merge", PackMeshWheel(C::Merge), state.canMerge);
        r.Opens(ui::Icon::Visible, "viewport.section.view", MeshSubmenu::View);
        r.EndSectors();
        r.Command(ui::Icon::Triangulate, "edit.mesh.tool.triangulate", C::Triangulate);
        r.Command(ui::Icon::Lattice, "edit.mesh.tool.lattice", C::ControlGizmo);
        r.Command(ui::Icon::Mirror, "edit.mesh.tool.mirror", C::Mirror);
        break;
    case MeshLevel::Vertex:
        r.Command(ui::Icon::Weld, "edit.mesh.tool.weld", C::Weld);
        r.Command(ui::Icon::TargetWeld, "edit.mesh.tool.target_weld", C::TargetWeld);
        r.Command(ui::Icon::Connect, "edit.mesh.tool.connect", C::Connect);
        r.Command(ui::Icon::Cut, "edit.mesh.tool.cut", C::Cut);
        r.Opens(ui::Icon::MeshLevel, "ribbon.group.level", MeshSubmenu::Level);
        r.Command(ui::Icon::Collapse, "edit.mesh.tool.collapse", C::Collapse);
        r.Opens(ui::Icon::Pointer, "ribbon.group.selection", MeshSubmenu::Select);
        r.Opens(ui::Icon::Visible, "viewport.section.view", MeshSubmenu::View);
        r.EndSectors();
        r.Command(ui::Icon::Remove, "edit.mesh.tool.remove", C::Remove);
        r.Command(ui::Icon::Delete, "edit.mesh.tool.delete", C::Delete);
        r.Command(ui::Icon::CreatePolygon, "edit.mesh.tool.create_polygon", C::CreatePolygon);
        r.Command(ui::Icon::Chamfer, "edit.mesh.tool.chamfer", C::Chamfer);
        r.Opens(ui::Icon::Smooth, "edit.mesh.group.align", MeshSubmenu::Align);
        r.Opens(ui::Icon::MakePlanar, "edit.mesh.tool.make_planar", MeshSubmenu::Planar);
        r.Command(ui::Icon::Lattice, "edit.mesh.tool.lattice", C::ControlGizmo);
        break;
    case MeshLevel::Edge:
        r.Command(ui::Icon::Chamfer, "edit.mesh.tool.chamfer", C::Chamfer);
        r.Command(ui::Icon::Connect, "edit.mesh.tool.connect", C::Connect);
        r.Command(ui::Icon::LoopCut, "edit.mesh.tool.loop_cut", C::LoopCut);
        r.Command(ui::Icon::Cut, "edit.mesh.tool.cut", C::Cut);
        r.Opens(ui::Icon::MeshLevel, "ribbon.group.level", MeshSubmenu::Level);
        // A SECTOR, not a row below: Extrude is a sector at the Border and
        // Polygon levels and it is the same verb here (§3.8), so burying it in
        // the list would be the one level where the wheel hid it. Collapse
        // takes its place in the list, which is where the Polygon ring keeps
        // Collapse too.
        r.Command(ui::Icon::Extrude, "edit.mesh.tool.extrude", C::Extrude);
        r.Opens(ui::Icon::Pointer, "ribbon.group.selection", MeshSubmenu::Select);
        r.Opens(ui::Icon::Visible, "viewport.section.view", MeshSubmenu::View);
        r.EndSectors();
        r.Command(ui::Icon::Inset, "edit.mesh.tool.inset", C::Inset);
        r.Command(ui::Icon::Bridge, "edit.mesh.tool.bridge", C::Bridge);
        r.Command(ui::Icon::Collapse, "edit.mesh.tool.collapse", C::Collapse);
        r.Command(ui::Icon::Remove, "edit.mesh.tool.remove", C::Remove);
        r.Command(ui::Icon::Delete, "edit.mesh.tool.delete", C::Delete);
        r.Command(ui::Icon::InsertVertex, "edit.mesh.tool.insert_vertex", C::InsertVertex);
        r.Command(ui::Icon::Divide, "edit.mesh.tool.divide", C::Divide);
        r.Command(ui::Icon::Turn, "edit.mesh.tool.turn", C::Turn);
        r.Command(ui::Icon::Hard, "edit.mesh.tool.hard", C::Sharpen, 1);
        r.Command(ui::Icon::Soft, "edit.mesh.tool.soft", C::Sharpen, 0);
        r.Opens(ui::Icon::Smooth, "edit.mesh.group.align", MeshSubmenu::Align);
        r.Opens(ui::Icon::MakePlanar, "edit.mesh.tool.make_planar", MeshSubmenu::Planar);
        r.Command(ui::Icon::Lattice, "edit.mesh.tool.lattice", C::ControlGizmo);
        break;
    case MeshLevel::Border:
        r.Command(ui::Icon::Extrude, "edit.mesh.tool.extrude", C::Extrude);
        r.Command(ui::Icon::Cap, "edit.mesh.tool.cap", C::Cap);
        r.Command(ui::Icon::Bridge, "edit.mesh.tool.bridge", C::Bridge);
        r.Command(ui::Icon::CreatePolygon, "edit.mesh.tool.create_polygon", C::CreatePolygon);
        r.Opens(ui::Icon::MeshLevel, "ribbon.group.level", MeshSubmenu::Level);
        r.Command(ui::Icon::Weld, "edit.mesh.tool.weld", C::Weld);
        r.Opens(ui::Icon::Pointer, "ribbon.group.selection", MeshSubmenu::Select);
        r.Opens(ui::Icon::Visible, "viewport.section.view", MeshSubmenu::View);
        r.EndSectors();
        r.Command(ui::Icon::Inset, "edit.mesh.tool.inset", C::Inset);
        r.Command(ui::Icon::TargetWeld, "edit.mesh.tool.target_weld", C::TargetWeld);
        r.Command(ui::Icon::Delete, "edit.mesh.tool.delete", C::Delete);
        r.Opens(ui::Icon::Smooth, "edit.mesh.group.align", MeshSubmenu::Align);
        r.Command(ui::Icon::Lattice, "edit.mesh.tool.lattice", C::ControlGizmo);
        break;
    case MeshLevel::Polygon:
        r.Command(ui::Icon::Extrude, "edit.mesh.tool.extrude", C::Extrude);
        r.Command(ui::Icon::Inset, "edit.mesh.tool.inset", C::Inset);
        r.Command(ui::Icon::Bridge, "edit.mesh.tool.bridge", C::Bridge);
        r.Command(ui::Icon::Cut, "edit.mesh.tool.cut", C::Cut);
        r.Opens(ui::Icon::MeshLevel, "ribbon.group.level", MeshSubmenu::Level);
        r.Command(ui::Icon::Delete, "edit.mesh.tool.delete", C::Delete);
        r.Opens(ui::Icon::Pointer, "ribbon.group.selection", MeshSubmenu::Select);
        r.Opens(ui::Icon::Visible, "viewport.section.view", MeshSubmenu::View);
        r.EndSectors();
        // First of the list, under Extrude and Inset's sectors: the third of
        // the Polygon group's amount tools (§3.8), and Shift+Rotate's.
        r.Command(ui::Icon::Hinge, "edit.mesh.tool.hinge", C::Hinge);
        r.Command(ui::Icon::Solidify, "edit.mesh.tool.solidify", C::Shape, static_cast<u32>(ToolId::Solidify));
        r.Command(ui::Icon::Collapse, "edit.mesh.tool.collapse", C::Collapse);
        r.Command(ui::Icon::Flip, "edit.mesh.tool.flip", C::Flip);
        r.Command(ui::Icon::Slice, "edit.mesh.tool.slice", C::Slice);
        r.Command(ui::Icon::Duplicate, "edit.mesh.tool.duplicate", C::Duplicate);
        r.Opens(ui::Icon::Detach, "edit.mesh.tool.detach", MeshSubmenu::Detach);
        r.Opens(ui::Icon::Smooth, "edit.mesh.group.align", MeshSubmenu::Align);
        r.Opens(ui::Icon::MakePlanar, "edit.mesh.tool.make_planar", MeshSubmenu::Planar);
        r.Command(ui::Icon::Lattice, "edit.mesh.tool.lattice", C::ControlGizmo);
        r.Opens(ui::Icon::Symmetrize, "edit.mesh.tool.symmetrize", MeshSubmenu::Symmetry);
        r.Command(ui::Icon::ToQuads, "edit.mesh.tool.to_quads", C::ToQuads);
        r.Command(ui::Icon::EditTriangulation, "edit.mesh.tool.edit_triangulation", C::EditTriangulation);
        break;
    }
    return std::move(r.out);
}

MeshWheelRing BuildMeshSubmenu(MeshSubmenu submenu, const MeshWheelState& state) {
    Ring r{state, {}};
    switch (submenu) {
    case MeshSubmenu::Level: {
        // Every level, the one it is on checked: the one thing every ring needs,
        // and the one the ribbon always charged a trip for.
        struct Row {
            MeshLevel level;
            ui::Icon icon;
            const char* key;
        };
        static constexpr std::array<Row, 5> kLevels = {{
            {MeshLevel::Mesh, ui::Icon::MeshLevel, "edit.mesh.level.mesh"},
            {MeshLevel::Vertex, ui::Icon::Vertex, "edit.mesh.level.vertex"},
            {MeshLevel::Edge, ui::Icon::Edge, "edit.mesh.level.edge"},
            {MeshLevel::Border, ui::Icon::Border, "edit.mesh.level.border"},
            {MeshLevel::Polygon, ui::Icon::Polygon, "edit.mesh.level.polygon"},
        }};
        for (const Row& row : kLevels) {
            MeshWheelItem& item =
                r.Add(row.icon, row.key, PackMeshWheel(C::SetLevel, static_cast<u32>(row.level)));
            item.check = state.level == row.level ? WheelCheck::On : WheelCheck::Off;
        }
        r.EndSectors();
        break;
    }
    case MeshSubmenu::View: {
        // What 3ds Max's Display panel does to whole meshes, each verb across
        // the ring from its undoing: Hide and Unhide All, Freeze and Unfreeze
        // All, See-Through and Clear, Isolate and Frame.
        r.Command(ui::Icon::Hidden, "edit.wheel.hide", C::Hide);
        r.Command(ui::Icon::Frozen, "edit.wheel.freeze", C::Freeze);
        MeshWheelItem& through = r.Command(ui::Icon::SeeThrough, "edit.wheel.see_through", C::SeeThrough);
        through.check = state.selectionSeeThrough ? WheelCheck::On : WheelCheck::Off;
        r.Command(ui::Icon::Isolate, "edit.wheel.isolate", C::Isolate);
        r.Add(ui::Icon::Visible, "edit.wheel.unhide_all", PackMeshWheel(C::ShowAll), state.anyHidden);
        r.Add(ui::Icon::Frozen, "edit.wheel.unfreeze_all", PackMeshWheel(C::UnfreezeAll), state.anyFrozen);
        r.Add(ui::Icon::SeeThrough, "edit.wheel.clear_see_through", PackMeshWheel(C::ClearSeeThrough),
              state.anySeeThrough);
        r.Command(ui::Icon::Extents, "edit.wheel.frame", C::Frame);
        r.EndSectors();
        // The viewport bar's Show row, at the pointer too.
        r.Toggle(ui::Icon::None, "viewport.show.hidden_meshes", C::HiddenMeshes, state.hiddenMeshes);
        break;
    }
    case MeshSubmenu::Select:
        r.Command(ui::Icon::SelectAll, "edit.select_all", C::SelectAll);
        r.Command(ui::Icon::SelectNone, "edit.select_none", C::SelectNone);
        r.Command(ui::Icon::SelectInvert, "edit.select_invert", C::SelectInvert);
        r.Command(ui::Icon::Grow, "edit.mesh.select.grow", C::Grow);
        r.Command(ui::Icon::Shrink, "edit.mesh.select.shrink", C::Shrink);
        r.Command(ui::Icon::Islands, "edit.mesh.select.linked", C::Linked);
        r.EndSectors();
        // Loop, Ring and Sharp belong to an edge and a face, so they are in the
        // list where a level has them and absent where it does not.
        if (state.level == MeshLevel::Edge || state.level == MeshLevel::Polygon)
            r.Command(ui::Icon::SelectLoop, "edit.mesh.select.loop", C::Loop);
        if (state.level == MeshLevel::Edge) {
            r.Command(ui::Icon::SelectRing, "edit.mesh.select.ring", C::Ring);
            r.Command(ui::Icon::SelectSharp, "edit.mesh.select.sharp", C::Sharp);
        }
        if (state.level != MeshLevel::Mesh)
            r.Toggle(ui::Icon::SoftSelection, "edit.mesh.section.soft", C::SoftSelection, state.softOn);
        break;
    case MeshSubmenu::Create: {
        struct Shape {
            const char* key;
            u32 kind;
        };
        // In `PrimitiveKind`'s own order.
        static constexpr std::array<Shape, 5> kShapes = {{{"edit.mesh.tool.primitive.box", 0},
                                                          {"edit.mesh.tool.primitive.plane", 1},
                                                          {"edit.mesh.tool.primitive.cylinder", 2},
                                                          {"edit.mesh.tool.primitive.cone", 3},
                                                          {"edit.mesh.tool.primitive.sphere", 4}}};
        for (const Shape& shape : kShapes)
            r.Command(ui::Icon::Primitive, shape.key, C::Primitive, shape.kind);
        r.EndSectors();
        break;
    }
    case MeshSubmenu::Detach:
        // In `DetachTo`'s own order.
        r.Command(ui::Icon::Detach, "edit.mesh.tool.detach.new", C::Detach, 0);
        r.Command(ui::Icon::Duplicate, "edit.mesh.tool.detach.clone", C::Detach, 1);
        r.Command(ui::Icon::Islands, "edit.mesh.tool.detach.element", C::Detach, 2);
        r.EndSectors();
        break;
    case MeshSubmenu::Planar:
        // Which way the plane faces, as `ElementTools::planarAxis`: the three
        // axes, the fit, the faces' mean normal and the view. That is where the
        // placed plane STARTS: the caddy and the gizmo move it from there (UX 5.2).
        r.Command(ui::Icon::MakePlanar, "edit.mesh.wheel.plane_x", C::MakePlanar, 0);
        r.Command(ui::Icon::MakePlanar, "edit.mesh.wheel.plane_y", C::MakePlanar, 1);
        r.Command(ui::Icon::MakePlanar, "edit.mesh.wheel.plane_z", C::MakePlanar, 2);
        r.Command(ui::Icon::MakePlanar, "edit.mesh.wheel.plane_fit", C::MakePlanar, 3);
        r.Command(ui::Icon::MakePlanar, "edit.mesh.wheel.plane_normal", C::MakePlanar, 4);
        r.Command(ui::Icon::MakePlanar, "edit.mesh.wheel.plane_view", C::MakePlanar, 5);
        r.EndSectors();
        break;
    case MeshSubmenu::Symmetry:
        // Likewise Symmetrize's axis, or its wedges, and which side is kept.
        r.Command(ui::Icon::Symmetrize, "edit.wheel.copy.mirror_x", C::Symmetrize, 0);
        r.Command(ui::Icon::Symmetrize, "edit.wheel.copy.mirror_y", C::Symmetrize, 1);
        r.Command(ui::Icon::Symmetrize, "edit.wheel.copy.mirror_z", C::Symmetrize, 2);
        r.Command(ui::Icon::Radial, "edit.mesh.tool.symmetry.radial", C::Symmetrize, 3);
        r.EndSectors();
        r.Toggle(ui::Icon::Symmetry, "edit.mesh.tool.symmetry", C::Symmetry, state.symmetryOn);
        r.Toggle(ui::Icon::Symmetrize, "edit.mesh.wheel.mirror_side", C::MirrorFlip, state.mirrorFromPositive);
        break;
    case MeshSubmenu::Align:
        // The panel's section of that name, but for Make Planar, whose ring
        // stands beside this one.
        for (const ToolSection& section : ToolSections(state.level))
            if (section.group == ToolGroup::Align)
                for (const ToolId tool : section.tools)
                    if (tool != ToolId::MakePlanar)
                        r.Command(ToolIcon(tool), ToolNameKey(tool), C::Shape, static_cast<u32>(tool));
        r.EndSectors();
        break;
    case MeshSubmenu::None:
        break;
    }
    return std::move(r.out);
}

} // namespace whiteout::flakes::edit
