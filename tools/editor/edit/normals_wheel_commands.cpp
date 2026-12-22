#include "edit/normals_wheel_commands.h"

#include <array>
#include <utility>

namespace whiteout::flakes::edit {

namespace {

using C = NormalsWheelCommand;
using tools::WheelCheck;

/// Builds one ring's items with the state's lookup at hand.
struct Ring {
    const NormalsWheelState& state;
    NormalsWheelRing out;

    const char* T(const char* key) const {
        return state.tr(key);
    }
    NormalsWheelItem& Add(ui::Icon icon, const char* key, u32 id) {
        NormalsWheelItem item;
        item.icon = icon;
        item.label = T(key);
        item.id = id;
        out.items.push_back(std::move(item));
        return out.items.back();
    }
    /// A command, dim with the sentence it would be refused with.
    NormalsWheelItem& Command(ui::Icon icon, const char* key, C command, u32 arg = 0) {
        NormalsWheelItem& item = Add(icon, key, PackNormalsWheel(command, arg));
        if (const char* refusal = NormalsWheelRefusal(command, state)) {
            item.enabled = false;
            item.note = T(refusal);
        }
        return item;
    }
    NormalsWheelItem& Opens(ui::Icon icon, const char* key, NormalsSubmenu submenu) {
        NormalsWheelItem& item = Add(icon, key, 0);
        item.opens = submenu;
        return item;
    }
    /// A toggle: its pip, and it stays up so a second can follow.
    NormalsWheelItem& Toggle(ui::Icon icon, const char* key, C command, bool on) {
        NormalsWheelItem& item = Add(icon, key, PackNormalsWheel(command));
        item.check = on ? WheelCheck::On : WheelCheck::Off;
        item.sticky = true;
        return item;
    }
    /// Close the sectors: what follows is the list.
    void EndSectors() {
        out.sectors = static_cast<i32>(out.items.size());
    }
};

bool AtElements(MeshLevel level) {
    return level != MeshLevel::Mesh;
}

} // namespace

const char* NormalsWheelRefusal(NormalsWheelCommand command, const NormalsWheelState& state) {
    // With nothing picked the Mesh level names every mesh; an element level, nothing.
    const bool named = !AtElements(state.level) || state.selection;
    const bool polygons = state.level == MeshLevel::Polygon && state.selection;
    switch (command) {
    case C::Hard:
    case C::Soft:
    case C::Reset:
    case C::Keep:
    case C::Grow:
    case C::Shrink:
    case C::Linked:
    case C::Loop:
        return named ? nullptr : "edit.normals.refused.empty";
    case C::Group:
        return state.level == MeshLevel::Mesh || polygons ? nullptr : "edit.normals.refused.polygons";
    case C::Favor:
    case C::Flip:
    case C::SelectGroup:
        return polygons ? nullptr : "edit.normals.refused.polygons";
    default:
        return nullptr;
    }
}

NormalsWheelRing BuildNormalsRing(const NormalsWheelState& state) {
    Ring r{state, {}};
    r.Command(ui::Icon::Smooth, "edit.normals.auto_smooth", C::AutoSmooth);         // N
    r.Command(ui::Icon::Hard, "edit.mesh.tool.hard", C::Hard);                      // NE
    r.Command(ui::Icon::Soft, "edit.mesh.tool.soft", C::Soft);                      // E
    r.Command(ui::Icon::Islands, "edit.normals.group", C::Group);                   // SE
    r.Opens(ui::Icon::MeshLevel, "ribbon.group.level", NormalsSubmenu::Level);      // S
    r.Command(ui::Icon::Undo, "edit.normals.reset", C::Reset);                      // SW
    r.Opens(ui::Icon::Pointer, "ribbon.group.selection", NormalsSubmenu::Select);   // W
    r.Opens(ui::Icon::Visible, "viewport.section.view", NormalsSubmenu::View);      // NW
    r.EndSectors();
    r.Command(ui::Icon::PickFace, "edit.normals.favor", C::Favor);
    r.Command(ui::Icon::LockPoints, "edit.normals.keep", C::Keep);
    r.Command(ui::Icon::Flip, "edit.mesh.tool.flip", C::Flip);
    return std::move(r.out);
}

NormalsWheelRing BuildNormalsSubmenu(NormalsSubmenu submenu, const NormalsWheelState& state) {
    Ring r{state, {}};
    switch (submenu) {
    case NormalsSubmenu::Level: {
        // Auto first, then the levels in their keys' order. Under Auto the
        // level is whatever the last click took, so only Auto is checked.
        NormalsWheelItem& automatic = r.Add(ui::Icon::Auto, "edit.normals.level.auto", PackNormalsWheel(C::SetAuto));
        const bool underAuto = state.autoLevel && AtElements(state.level);
        automatic.check = underAuto ? WheelCheck::On : WheelCheck::Off;
        struct Row {
            MeshLevel level;
            ui::Icon icon;
            const char* key;
        };
        static constexpr std::array<Row, 4> kLevels = {{
            {MeshLevel::Vertex, ui::Icon::Vertex, "edit.mesh.level.vertex"},
            {MeshLevel::Edge, ui::Icon::Edge, "edit.mesh.level.edge"},
            {MeshLevel::Polygon, ui::Icon::Polygon, "edit.mesh.level.polygon"},
            {MeshLevel::Mesh, ui::Icon::MeshLevel, "edit.mesh.level.mesh"},
        }};
        for (const Row& row : kLevels) {
            NormalsWheelItem& item =
                r.Add(row.icon, row.key, PackNormalsWheel(C::SetLevel, static_cast<u32>(row.level)));
            item.check = !underAuto && state.level == row.level ? WheelCheck::On : WheelCheck::Off;
        }
        r.EndSectors();
        break;
    }
    case NormalsSubmenu::Select:
        // The four that work at every level are the ring; what belongs to an
        // element level is the list, there where a level has it and absent
        // where it does not, so no direction ever moves.
        r.Command(ui::Icon::SelectAll, "edit.select_all", C::SelectAll);
        r.Command(ui::Icon::SelectInvert, "edit.select_invert", C::SelectInvert);
        r.Command(ui::Icon::SelectNone, "edit.select_none", C::SelectNone);
        r.Command(ui::Icon::SelectSharp, "edit.normals.select.hard", C::SelectHard);
        r.EndSectors();
        if (AtElements(state.level)) {
            r.Command(ui::Icon::Grow, "edit.mesh.select.grow", C::Grow);
            r.Command(ui::Icon::Shrink, "edit.mesh.select.shrink", C::Shrink);
            r.Command(ui::Icon::Islands, "edit.mesh.select.linked", C::Linked);
        }
        if (state.level == MeshLevel::Edge || state.level == MeshLevel::Polygon)
            r.Command(ui::Icon::SelectLoop, "edit.mesh.select.loop", C::Loop);
        if (state.level == MeshLevel::Polygon)
            r.Command(ui::Icon::SelectSmooth, "edit.normals.select.group", C::SelectGroup);
        break;
    case NormalsSubmenu::View:
        r.Toggle(ui::Icon::Material, "edit.normals.view.clay", C::Clay, state.clay);
        r.Toggle(ui::Icon::Hard, "edit.normals.view.hard", C::HardEdges, state.hardEdges);
        r.Toggle(ui::Icon::Islands, "edit.normals.view.groups", C::Groups, state.groups);
        r.Toggle(ui::Icon::Curve, "edit.normals.view.lines", C::Lines, state.lines);
        r.EndSectors();
        r.Command(ui::Icon::Extents, "edit.wheel.frame", C::Frame);
        // The tangent display, one of three: "Tangents: Lines".
        for (u32 show = 0; show < 3; ++show) {
            constexpr const char* kShows[] = {"edit.normals.tangents.show.off", "edit.normals.tangents.show.lines",
                                              "edit.normals.tangents.show.mirrored"};
            constexpr ui::Icon kIcons[] = {ui::Icon::Hidden, ui::Icon::Curve, ui::Icon::Symmetry};
            NormalsWheelItem& item = r.Add(kIcons[show], kShows[show], PackNormalsWheel(C::Tangents, show));
            item.label = std::string(r.T("ribbon.group.normals_tangents")) + ": " + r.T(kShows[show]);
            item.check = state.tangents == show ? WheelCheck::On : WheelCheck::Off;
            item.sticky = true;
        }
        break;
    case NormalsSubmenu::None:
        break;
    }
    return std::move(r.out);
}

} // namespace whiteout::flakes::edit
