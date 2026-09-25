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
        UvWheelItem& item = Add(icon, key, PackUvWheel(command, arg), !needs || state.selection);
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
    void EndSectors() {
        out.sectors = static_cast<i32>(out.items.size());
    }
};

bool HasEdges(UvLevel level) {
    return level != UvLevel::Vertex;
}

bool HasIslands(UvLevel level) {
    return level == UvLevel::Face || level == UvLevel::Island;
}

} // namespace

bool UvWheelNeedsSelection(UvWheelCommand command) {
    switch (command) {
    case C::Cut:
    case C::Sew:
    case C::Pin:
    case C::Relax:
    case C::Rotate:
    case C::Flip:
    case C::Align:
    case C::Straighten:
    case C::Rectangle:
    case C::Project:
    case C::Stack:
    case C::FreeLock:
    case C::MatchDensity:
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

UvWheelRing BuildUvRing(const UvWheelState& state) {
    Ring r{state, {}};
    // N, NE, E, SE, S, SW, W, NW.
    r.Command(ui::Icon::Islands, "uv.tool.unwrap", C::Unwrap);
    if (HasEdges(state.level)) {
        r.Command(ui::Icon::Unlink, "uv.tool.cut", C::Cut);
        r.Command(ui::Icon::Link, "uv.tool.sew", C::Sew);
    } else {
        r.Command(ui::Icon::Smooth, "uv.tool.relax", C::Relax);
        r.Command(ui::Icon::Rotate, "uv.tool.rotate", C::Rotate);
    }
    r.Command(ui::Icon::PickPoint, "uv.tool.pin", C::Pin);
    r.Opens(ui::Icon::PickIsland, "ribbon.group.level", UvSubmenu::Level);
    r.Command(ui::Icon::Sets, "uv.tool.pack", C::Pack);
    r.Opens(ui::Icon::Pointer, "ribbon.group.selection", UvSubmenu::Select);
    r.Opens(ui::Icon::Visible, "viewport.section.view", UvSubmenu::View);
    r.EndSectors();

    // The list: what does not earn a direction.
    if (HasEdges(state.level))
        r.Command(ui::Icon::Smooth, "uv.tool.relax", C::Relax);
    if (state.level == UvLevel::Edge)
        r.Command(ui::Icon::Move, "uv.tool.straighten", C::Straighten);
    if (HasIslands(state.level)) {
        r.Command(ui::Icon::Extents, "uv.tool.rectangle", C::Rectangle);
        r.Opens(ui::Icon::Cube, "uv.tool.project", UvSubmenu::Project);
        r.Command(ui::Icon::Copy, "uv.tool.stack", C::Stack);
        r.Command(ui::Icon::Scale, "uv.tool.density", C::MatchDensity);
    }
    r.Command(ui::Icon::Frozen, "uv.tool.free", C::FreeLock);
    r.Opens(ui::Icon::Move, "uv.tool.arrange", UvSubmenu::Arrange);
    r.Opens(ui::Icon::Symmetry, "uv.tool.seams", UvSubmenu::Seams);
    r.Command(ui::Icon::UnlockPoints, "uv.tool.unpin_all", C::UnpinAll);
    r.Opens(ui::Icon::Texture, "ribbon.group.uv_sets", UvSubmenu::Sets);
    return r.out;
}

UvWheelRing BuildUvSubmenu(UvSubmenu submenu, const UvWheelState& state) {
    Ring r{state, {}};
    switch (submenu) {
    case UvSubmenu::Level: {
        struct Level {
            UvLevel level;
            ui::Icon icon;
            const char* key;
        };
        static constexpr Level kLevels[] = {
            {UvLevel::Vertex, ui::Icon::PickPoint, "uv.level.vertex"},
            {UvLevel::Edge, ui::Icon::Curve, "uv.level.edge"},
            {UvLevel::Face, ui::Icon::PickFace, "uv.level.face"},
            {UvLevel::Island, ui::Icon::PickIsland, "uv.level.island"},
        };
        for (const Level& l : kLevels) {
            UvWheelItem& item = r.Add(l.icon, l.key, PackUvWheel(C::SetLevel, static_cast<u32>(l.level)));
            item.check = state.level == l.level ? WheelCheck::On : WheelCheck::Off;
        }
        r.EndSectors();
        break;
    }
    case UvSubmenu::Select:
        r.Command(ui::Icon::SelectAll, "edit.select_all", C::SelectAll);
        r.Command(ui::Icon::Grow, "edit.mesh.select.grow", C::Grow);
        r.Command(ui::Icon::Shrink, "edit.mesh.select.shrink", C::Shrink);
        r.Command(ui::Icon::SelectNone, "edit.select_none", C::SelectNone);
        r.Command(ui::Icon::Islands, "edit.mesh.select.linked", C::Linked);
        r.Command(ui::Icon::SelectInvert, "edit.select_invert", C::SelectInvert);
        r.EndSectors();
        if (state.level == UvLevel::Edge) {
            r.Command(ui::Icon::Curve, "edit.mesh.select.loop", C::Loop);
            r.Command(ui::Icon::Curve, "edit.mesh.select.ring", C::Ring);
        }
        break;
    case UvSubmenu::View:
        r.Command(ui::Icon::FrameKeys, "uv.window.frame", C::Frame);
        r.Toggle(ui::Icon::Frames, "uv.window.backdrop.checker", C::Checker, state.checker);
        r.Toggle(ui::Icon::Heat, "uv.window.stretch", C::Stretch, state.stretch);
        r.Toggle(ui::Icon::Auto, "uv.window.live", C::Live, state.live);
        r.EndSectors();
        break;
    case UvSubmenu::Project:
        r.Command(ui::Icon::PickFace, "uv.panel.project.planar", C::Project, 0);
        r.Command(ui::Icon::Rotate, "uv.panel.project.cylinder", C::Project, 1);
        r.Command(ui::Icon::Cube, "uv.panel.project.sphere", C::Project, 2);
        r.EndSectors();
        break;
    case UvSubmenu::Seams: {
        r.Command(ui::Icon::Skin, "uv.panel.seams.skeleton", C::SeamsFromSkeleton);
        UvWheelItem& shape = r.Command(ui::Icon::Mesh, "uv.panel.seams.shape", C::SeamsFromShape);
        if (!state.shapeCharts) {
            shape.enabled = false;
            shape.note = r.T("edit.uv.seams.from_shape.unavailable");
        }
        r.Command(ui::Icon::Symmetry, "uv.panel.seams.mirror_marks", C::MirrorSeams);
        r.EndSectors();
        break;
    }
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
        r.Command(ui::Icon::Transfer, "uv.panel.transfer.run", C::Transfer);
        UvWheelItem& occlusion = r.Command(ui::Icon::Heat, "uv.panel.occlusion.run", C::Occlusion);
        if (!state.shapeCharts) {
            occlusion.enabled = false;
            occlusion.note = r.T("edit.uv.seams.from_shape.unavailable");
        }
        r.EndSectors();
        break;
    }
    case UvSubmenu::Arrange:
        // Flip and turn on the sectors; the six alignments in the list.
        r.Command(ui::Icon::Symmetry, "uv.tool.flip_u", C::Flip, 0);
        r.Command(ui::Icon::Rotate, "uv.tool.rotate.cw", C::Rotate, 0);
        r.Command(ui::Icon::Symmetry, "uv.tool.flip_v", C::Flip, 1);
        r.Command(ui::Icon::Rotate, "uv.tool.rotate.ccw", C::Rotate, 1);
        r.EndSectors();
        for (u32 a = 0; a < 6; ++a) {
            static constexpr const char* kAlign[] = {"uv.tool.align.left",   "uv.tool.align.right",
                                                     "uv.tool.align.top",    "uv.tool.align.bottom",
                                                     "uv.tool.align.centre_u", "uv.tool.align.centre_v"};
            r.Command(ui::Icon::Extents, kAlign[a], C::Align, a);
        }
        break;
    case UvSubmenu::None:
        break;
    }
    return r.out;
}

} // namespace whiteout::flakes::edit
