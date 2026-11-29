#pragma once

// ============================================================================
// The Normals wheel's rings (EDIT_MODE_NORMALS_DESIGN.md §12), device-free: the
// Mesh wheel's pattern (`mesh_wheel_commands.h`), kept simple. There is ONE
// first ring, whatever is selected, so each verb has one direction to learn:
//
//   N  Auto smooth;     NE Hard;     E  Soft;     SE Group;
//   S  Level >;         SW Reset;    W  Select >; NW View >.
//
// S, W and NW are where every wheel keeps Level, Select and View. A verb the
// selection refuses is dim with the sentence the command would say, and the
// three that did not earn a direction are the list under the ring.
// ============================================================================

#include "edit/element_selection.h"
#include "icon.h"
#include "wheel_check.h"
#include "whiteout/flakes/types.h"

#include <string>
#include <vector>

namespace whiteout::flakes::edit {

/// A second ring, in `WheelPopup`'s numbering: 0 is none.
enum class NormalsSubmenu : u8 { None = 0, Level, Select, View };

/// What an entry runs, one id space over every ring.
enum class NormalsWheelCommand : u8 {
    None = 0,
    AutoSmooth,
    Hard,
    Soft,
    Group,
    Reset,
    // The list.
    Favor,
    Keep,
    Flip,
    // Level >.
    SetLevel, ///< A `MeshLevel`.
    SetAuto,
    // Select >.
    SelectAll,
    SelectNone,
    SelectInvert,
    SelectHard,
    Grow,
    Shrink,
    Linked,
    Loop,
    SelectGroup,
    // View >.
    Clay,
    HardEdges,
    Groups,
    Lines,
    Tangents, ///< A `TangentShow`.
    Frame,
    Count,
};

constexpr u32 PackNormalsWheel(NormalsWheelCommand command, u32 arg = 0) {
    return (static_cast<u32>(command) << 24) | (arg & 0x00FFFFFFu);
}
constexpr NormalsWheelCommand NormalsWheelCommandOf(u32 id) {
    return static_cast<NormalsWheelCommand>(id >> 24);
}
constexpr u32 NormalsWheelArgOf(u32 id) {
    return id & 0x00FFFFFFu;
}

/// Everything a ring reads, so the test needs no ImGui and no session.
struct NormalsWheelState {
    const char* (*tr)(const char* key) = [](const char* key) { return key; };
    MeshLevel level = MeshLevel::Polygon;
    bool autoLevel = true;
    /// Anything selected at @ref level; at the Mesh level, any mesh picked.
    bool selection = false;
    bool clay = true;
    bool hardEdges = true;
    bool groups = false;
    bool lines = false;
    u8 tangents = 0; ///< A `TangentShow`.
};

struct NormalsWheelItem {
    ui::Icon icon = ui::Icon::None;
    std::string label;
    bool enabled = true;
    /// Said beside the pointer while hovered; empty when there is nothing.
    std::string note;
    tools::WheelCheck check = tools::WheelCheck::None;
    NormalsSubmenu opens = NormalsSubmenu::None;
    u32 id = 0;
    /// Fires without closing the ring: the View toggles.
    bool sticky = false;
};

struct NormalsWheelRing {
    std::vector<NormalsWheelItem> items;
    i32 sectors = 0;
};

NormalsWheelRing BuildNormalsRing(const NormalsWheelState& state);
NormalsWheelRing BuildNormalsSubmenu(NormalsSubmenu submenu, const NormalsWheelState& state);

/// The catalog key of the sentence @p command would be refused with as @p state
/// stands, or null when it would run: the commands' own tests (`normal_edits`),
/// asked before the click instead of after it.
const char* NormalsWheelRefusal(NormalsWheelCommand command, const NormalsWheelState& state);

} // namespace whiteout::flakes::edit
