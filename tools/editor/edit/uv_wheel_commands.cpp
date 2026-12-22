#include "edit/uv_wheel_commands.h"

#include <cstdio>
#include <utility>

namespace whiteout::flakes::edit {

namespace {

using C = UvWheelCommand;
using tools::WheelCheck;

/// Builds one ring's items with the state's lookup at hand.
struct Ring {
    const UvWheelState& state;
    UvWheelRing out;

    const char* T(const char* key) const {
        return state.tr(key);
    }
    UvWheelItem& Add(ui::Icon icon, const char* key, u32 id, bool enabled = true) {
        UvWheelItem item;
        item.icon = icon;
        item.label = T(key);
        item.id = id;
        item.enabled = enabled;
        out.items.push_back(std::move(item));
        return out.items.back();
    }
    /// A command, dim with one sentence when it acts on a selection and there
    /// is none.
    UvWheelItem& Command(ui::Icon icon, const char* key, C command, u32 arg = 0) {
        const bool needs = UvWheelNeedsSelection(command);
        UvWheelItem& item = Add(icon, key, PackUvWheel(command, arg), !needs || state.kind != UvRingKind::Nothing);
        if (!item.enabled)
            item.note = T("edit.uv.refused.empty_selection");
        return item;
    }
    UvWheelItem& Opens(ui::Icon icon, const char* key, UvSubmenu submenu) {
        UvWheelItem& item = Add(icon, key, 0);
        item.opens = submenu;
        return item;
    }
    UvWheelItem& Toggle(ui::Icon icon, const char* key, C command, bool on) {
        UvWheelItem& item = Add(icon, key, PackUvWheel(command));
        item.check = on ? WheelCheck::On : WheelCheck::Off;
        item.sticky = true;
        return item;
    }
    /// A direction this ring leaves empty, so the rest keep theirs.
    void Empty() {
        UvWheelItem item;
        item.enabled = false;
        out.items.push_back(std::move(item));
    }
    void EndSectors() {
        out.sectors = static_cast<i32>(out.items.size());
    }
};

/// The six directions every ring shares hold what they hold wherever they
/// are; @p ne, @p e and @p se fill the ring's own.
template <class Ne, class E, class Se>
void Sectors(Ring& r, Ne ne, E e, Se se) {
    UvWheelItem& unwrap = r.Command(ui::Icon::Unwrap, "uv.tool.unwrap", C::Unwrap);
    if (r.state.kind == UvRingKind::Nothing && !r.state.pending) {
        unwrap.enabled = false;
        unwrap.note = r.T("uv.wheel.unwrap.nothing");
    }
    ne();
    e();
    se();
    r.Opens(ui::Icon::PickIsland, "ribbon.group.level", UvSubmenu::Level);
    r.Command(ui::Icon::Pack, "uv.tool.pack", C::Pack);
    r.Opens(ui::Icon::Pointer, "ribbon.group.selection", UvSubmenu::Select);
    r.Opens(ui::Icon::Visible, "viewport.section.view", UvSubmenu::View);
    r.EndSectors();
}

const char* const kCheckRowKeys[kUvCheckRows] = {"uv.check.overlapping", "uv.check.flipped", "uv.check.stretched",
                                                 "uv.check.outside",     "uv.check.no_map",  "uv.check.rings",
                                                 "uv.check.density",     "uv.check.flat_colour"};

} // namespace

UvWheelItem UvWheelCentre(const UvWheelState& state, std::string again, bool needsSelection) {
    UvWheelItem item;
    item.label = std::move(again);
    item.enabled = !needsSelection || state.kind != UvRingKind::Nothing;
    if (!item.enabled)
        item.note = state.tr("edit.uv.refused.empty_selection");
    return item;
}

bool UvWheelNeedsSelection(UvWheelCommand command) {
    switch (command) {
    case C::Cut:
    case C::ClearSeam:
    case C::PathToHere:
    case C::Pin:
    case C::Relax:
    case C::Rotate:
    case C::Flip:
    case C::Align:
    case C::Straighten:
    case C::Rectangle:
    case C::Project:
    case C::StackMirrored:
    case C::Orient:
    case C::Lock:
    case C::MatchDensity:
    case C::ClearInside:
    case C::Grow:
    case C::Shrink:
    case C::Linked:
    case C::Loop:
    case C::Ring:
        return true;
    default:
        return false;
    }
}

bool UvWheelRepeatable(UvWheelCommand command) {
    switch (command) {
    case C::Unwrap:
    case C::Cut:
    case C::ClearSeam:
    case C::Pin:
    case C::Pack:
    case C::Relax:
    case C::Rotate:
    case C::Straighten:
    case C::Rectangle:
    case C::Project:
    case C::StackMirrored:
    case C::Orient:
    case C::Lock:
    case C::MatchDensity:
    case C::ClearInside:
    case C::SeamsFromSkeleton:
    case C::SeamsFromShape:
    case C::SeamsByAngle:
    case C::UnpinAll:
    case C::Flip:
    case C::Align:
        return true;
    default:
        return false;
    }
}

UvWheelRing BuildUvRing(const UvWheelState& state) {
    Ring r{state, {}};
    // N, NE, E, SE, S, SW, W, NW; then the list, most used first.
    switch (state.kind) {
    case UvRingKind::Edges:
        Sectors(
            r, [&] { r.Command(ui::Icon::SeamMark, "uv.tool.mark_seam", C::Cut); },
            [&] { r.Command(ui::Icon::SeamClear, "uv.tool.clear_seam", C::ClearSeam); },
            [&] {
                UvWheelItem& path = r.Command(ui::Icon::Curve, "uv.tool.path_to_here", C::PathToHere);
                if (!state.edgeAtPointer) {
                    path.enabled = false;
                    path.note = r.T("uv.wheel.path.no_edge");
                }
            });
        r.Command(ui::Icon::Straighten, "uv.tool.straighten", C::Straighten);
        r.Opens(ui::Icon::AutoSeams, "uv.tool.auto_seams", UvSubmenu::AutoSeams);
        r.Toggle(ui::Icon::Symmetry, "uv.tool.mirror", C::Mirror, state.mirror);
        r.Command(ui::Icon::Smooth, "uv.tool.relax", C::Relax);
        r.Command(ui::Icon::SeamBrush, "uv.tool.cut_brush", C::CutBrush);
        break;
    case UvRingKind::Faces:
        Sectors(
            r, [&] { r.Command(ui::Icon::SeamMark, "uv.tool.mark_seam", C::Cut); },
            [&] { r.Opens(ui::Icon::Project, "uv.tool.project", UvSubmenu::Project); },
            [&] { r.Command(ui::Icon::Smooth, "uv.tool.relax", C::Relax).sticky = true; });
        {
            UvWheelItem& straighten = r.Command(ui::Icon::Straighten, "uv.tool.straighten", C::Straighten);
            straighten.enabled = false;
            straighten.note = r.T("edit.uv.refused.needs_edges");
        }
        r.Command(ui::Icon::Rectify, "uv.tool.rectangle", C::Rectangle);
        r.Command(ui::Icon::Orient, "uv.tool.orient", C::Orient);
        r.Command(ui::Icon::Copy, "uv.tool.stack_mirrored", C::StackMirrored);
        r.Command(ui::Icon::Rotate, "uv.tool.rotate", C::Rotate, 0).sticky = true;
        r.Opens(ui::Icon::FlipIsland, "uv.tool.flip", UvSubmenu::Flip);
        r.Opens(ui::Icon::Align, "uv.tool.align", UvSubmenu::Align);
        r.Command(ui::Icon::DensityMatch, "uv.tool.density", C::MatchDensity);
        r.Command(ui::Icon::Frozen, "uv.tool.lock", C::Lock);
        r.Command(ui::Icon::SeamClear, "uv.tool.clear_inside", C::ClearInside);
        r.Opens(ui::Icon::Auto, "uv.tool.quick_unwrap", UvSubmenu::QuickUnwrap);
        r.Opens(ui::Icon::AutoSeams, "uv.tool.auto_seams", UvSubmenu::AutoSeams);
        break;
    case UvRingKind::Vertices:
        Sectors(
            r, [&] { r.Empty(); }, [&] { r.Command(ui::Icon::Pin, "uv.tool.pin", C::Pin); },
            [&] { r.Command(ui::Icon::Smooth, "uv.tool.relax", C::Relax).sticky = true; });
        r.Command(ui::Icon::UnlockPoints, "uv.tool.unpin_all", C::UnpinAll);
        r.Command(ui::Icon::Straighten, "uv.tool.straighten", C::Straighten);
        break;
    case UvRingKind::Nothing:
        Sectors(
            r, [&] { r.Opens(ui::Icon::Auto, "uv.tool.quick_unwrap", UvSubmenu::QuickUnwrap); },
            [&] { r.Opens(ui::Icon::ViewProblems, "uv.tool.problems", UvSubmenu::Problems); },
            [&] { r.Opens(ui::Icon::AutoSeams, "uv.tool.auto_seams", UvSubmenu::AutoSeams); });
        r.Command(ui::Icon::Restart, "uv.tool.start_over", C::StartOver);
        r.Toggle(ui::Icon::Loop, "uv.window.live", C::Live, state.live);
        r.Toggle(ui::Icon::Symmetry, "uv.tool.mirror", C::Mirror, state.mirror);
        r.Opens(ui::Icon::Texture, "ribbon.group.uv_sets", UvSubmenu::Sets);
        break;
    }
    return r.out;
}

UvWheelRing BuildUvSubmenu(UvSubmenu submenu, const UvWheelState& state) {
    Ring r{state, {}};
    switch (submenu) {
    case UvSubmenu::Level: {
        // Auto at N, then the four levels clockwise, then Mesh.
        UvWheelItem& automatic = r.Add(ui::Icon::Auto, "uv.level.auto", PackUvWheel(C::SetAuto));
        automatic.check = state.autoLevel && !state.meshLevel ? WheelCheck::On : WheelCheck::Off;
        struct Level {
            UvLevel level;
            ui::Icon icon;
            const char* key;
        };
        static constexpr Level kLevels[] = {
            {UvLevel::Vertex, ui::Icon::Vertex, "uv.level.vertex"},
            {UvLevel::Edge, ui::Icon::Edge, "uv.level.edge"},
            {UvLevel::Face, ui::Icon::Polygon, "uv.level.face"},
            {UvLevel::Island, ui::Icon::PickIsland, "uv.level.island"},
        };
        for (const Level& l : kLevels) {
            UvWheelItem& item = r.Add(l.icon, l.key, PackUvWheel(C::SetLevel, static_cast<u32>(l.level)));
            item.check =
                !state.meshLevel && !state.autoLevel && state.level == l.level ? WheelCheck::On : WheelCheck::Off;
        }
        UvWheelItem& mesh = r.Add(ui::Icon::MeshLevel, "uv.level.mesh", PackUvWheel(C::SetMesh));
        mesh.check = state.meshLevel ? WheelCheck::On : WheelCheck::Off;
        r.EndSectors();
        break;
    }
    case UvSubmenu::Select:
        r.Command(ui::Icon::SelectAll, "edit.select_all", C::SelectAll);
        r.Command(ui::Icon::Grow, "edit.mesh.select.grow", C::Grow).sticky = true;
        r.Command(ui::Icon::Shrink, "edit.mesh.select.shrink", C::Shrink).sticky = true;
        r.Command(ui::Icon::SelectNone, "edit.select_none", C::SelectNone);
        r.Command(ui::Icon::Islands, "edit.mesh.select.linked", C::Linked);
        r.Command(ui::Icon::SelectInvert, "edit.select_invert", C::SelectInvert);
        r.EndSectors();
        if (state.kind == UvRingKind::Edges) {
            r.Command(ui::Icon::SelectLoop, "edit.mesh.select.loop", C::Loop);
            r.Command(ui::Icon::SelectRing, "edit.mesh.select.ring", C::Ring);
        }
        r.Opens(ui::Icon::ViewProblems, "uv.wheel.select_problem", UvSubmenu::Problems);
        break;
    case UvSubmenu::View:
        r.Command(ui::Icon::FrameSelected, "uv.window.frame", C::Frame);
        r.Toggle(ui::Icon::Frames, "uv.window.backdrop.checker", C::Checker, state.checker);
        r.Toggle(ui::Icon::ViewStretch, "uv.window.stretch", C::Stretch, state.stretch);
        r.Toggle(ui::Icon::Loop, "uv.window.live", C::Live, state.live);
        if (state.window) {
            r.Toggle(ui::Icon::Overlaps, "uv.window.overlaps", C::Overlaps, state.overlaps);
            r.Toggle(ui::Icon::Magnet, "uv.window.snap", C::Snap, state.snap);
        }
        r.EndSectors();
        break;
    case UvSubmenu::Project: {
        // The last shape used at N, then the rest in their order.
        struct Shape {
            u32 arg;
            ui::Icon icon;
            const char* key;
        };
        static constexpr Shape kShapes[] = {
            {3, ui::Icon::Cube, "uv.panel.project.box"},         {0, ui::Icon::PickFace, "uv.panel.project.planar"},
            {1, ui::Icon::Cylinder, "uv.panel.project.cylinder"},  {2, ui::Icon::Sphere, "uv.panel.project.sphere"},
            {kProjectView, ui::Icon::Visible, "uv.panel.project.view"},
        };
        for (const Shape& s : kShapes)
            if (s.arg == state.lastProject)
                r.Command(s.icon, s.key, C::Project, s.arg);
        for (const Shape& s : kShapes)
            if (s.arg != state.lastProject)
                r.Command(s.icon, s.key, C::Project, s.arg);
        r.EndSectors();
        break;
    }
    case UvSubmenu::AutoSeams: {
        r.Command(ui::Icon::Skin, "uv.panel.seams.skeleton", C::SeamsFromSkeleton);
        UvWheelItem& shape = r.Command(ui::Icon::Mesh, "uv.panel.seams.shape", C::SeamsFromShape);
        if (!state.shapeCharts) {
            shape.enabled = false;
            shape.note = r.T("edit.uv.seams.from_shape.unavailable");
        }
        r.Command(ui::Icon::Extents, "uv.tool.by_angle", C::SeamsByAngle);
        r.EndSectors();
        break;
    }
    case UvSubmenu::QuickUnwrap: {
        static constexpr const char* kPresets[] = {"uv.preset.character", "uv.preset.prop", "uv.preset.hard_surface"};
        static constexpr ui::Icon kIcons[] = {ui::Icon::Skin, ui::Icon::Mesh, ui::Icon::Cube};
        for (u32 p = 0; p < 3; ++p) {
            UvWheelItem& item = r.Add(kIcons[p], kPresets[p], PackUvWheel(C::Preset, p));
            item.note = r.T(p == 0 ? "uv.preset.character.for" : p == 1 ? "uv.preset.prop.for" : "uv.preset.hard_surface.for");
            if (p == 1 && !state.shapeCharts) {
                item.enabled = false;
                item.note = r.T("edit.uv.seams.from_shape.unavailable");
            }
        }
        r.EndSectors();
        break;
    }
    case UvSubmenu::Problems:
        // One sector per row in §11's order, empty where a row counts none, so
        // Overlapping is always at the same angle.
        for (u32 row = 0; row < kUvCheckRows; ++row) {
            if (state.problems[row] == 0) {
                r.Empty();
                continue;
            }
            char label[128];
            std::snprintf(label, sizeof(label), "%s  %u", r.T(kCheckRowKeys[row]), state.problems[row]);
            UvWheelItem item;
            item.icon = ui::Icon::ViewProblems;
            item.label = label;
            item.id = PackUvWheel(C::SelectProblem, row);
            r.out.items.push_back(std::move(item));
        }
        r.EndSectors();
        break;
    case UvSubmenu::Sets: {
        for (u32 s = 0; s < state.sets; ++s) {
            char label[64];
            std::snprintf(label, sizeof(label), "%u", s);
            UvWheelItem item;
            item.icon = ui::Icon::Texture;
            item.label = label;
            item.id = PackUvWheel(C::SetActive, s);
            item.check = s == state.activeSet ? WheelCheck::On : WheelCheck::Off;
            // Grey past what the profile writes, and still a set to work on.
            if (s >= state.exportedSets)
                item.note = r.T("uv.wheel.set.authoring");
            r.out.items.push_back(std::move(item));
        }
        r.Command(ui::Icon::AddKey, "uv.panel.set.add", C::AddSet);
        r.Command(ui::Icon::Delete, "uv.panel.set.delete", C::DeleteSet);
        UvWheelItem& occlusion = r.Command(ui::Icon::Heat, "uv.panel.occlusion.run", C::Occlusion);
        if (!state.shapeCharts) {
            occlusion.enabled = false;
            occlusion.note = r.T("edit.uv.seams.from_shape.unavailable");
        }
        r.EndSectors();
        break;
    }
    case UvSubmenu::Flip:
        r.Command(ui::Icon::FlipIsland, "uv.tool.flip_u", C::Flip, 0);
        r.Command(ui::Icon::FlipIsland, "uv.tool.flip_v", C::Flip, 1);
        r.EndSectors();
        break;
    case UvSubmenu::Align: {
        static constexpr const char* kAlign[] = {"uv.tool.align.left",     "uv.tool.align.right",
                                                 "uv.tool.align.top",      "uv.tool.align.bottom",
                                                 "uv.tool.align.centre_u", "uv.tool.align.centre_v"};
        for (u32 a = 0; a < 6; ++a)
            r.Command(ui::Icon::Align, kAlign[a], C::Align, a);
        r.EndSectors();
        break;
    }
    case UvSubmenu::None:
        break;
    }
    return r.out;
}

} // namespace whiteout::flakes::edit
