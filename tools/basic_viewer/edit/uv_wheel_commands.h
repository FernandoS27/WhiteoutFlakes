#pragma once

// ============================================================================
// The UV wheel's rings (EDIT_MODE_UV_DESIGN.md §10.5), device-free: the Mesh
// wheel's pattern (`mesh_wheel_commands.h`), one ring per level.
//
// Four directions mean the same in every ring, as the Mesh wheel's do:
//
//   N  Unwrap, the workspace's main verb;
//   S  Level >;
//   W  Select >;
//   NW View >.
//
// SE is Pin and SW Pack in every ring too. NE and E are the level's own: Cut
// and Sew where there are edges to cut -- the Edge, Face and Island levels,
// where a face's outline is its edges -- and Relax and Rotate at the Vertex
// level, which has no edge to cut. A tool the level lacks is absent; one the
// selection refuses is dim with its sentence.
// ============================================================================

#include "edit/uv_edit.h"
#include "imgui_wheel.h"
#include "whiteout/flakes/types.h"

#include <string>
#include <vector>

namespace whiteout::flakes::edit {

/// A second ring, in `WheelPopup`'s numbering: 0 is none.
enum class UvSubmenu : u8 { None = 0, Level, View, Select, Project, Seams, Sets, Arrange };

/// What an entry runs, one id space over every ring.
enum class UvWheelCommand : u8 {
    None = 0,
    Unwrap,
    Cut,
    Sew,
    Pin,
    Pack,
    Relax,
    Rotate, ///< 0 clockwise, 1 counter-clockwise.
    Straighten,
    Rectangle,
    Project, ///< A `geom::uv::ProjectShape`.
    Stack,
    FreeLock,
    MatchDensity,
    SeamsFromSkeleton,
    SeamsFromShape,
    MirrorSeams,
    UnpinAll,
    // Sets >.
    SetActive, ///< The set.
    AddSet,
    DeleteSet,
    Transfer,
    Occlusion,
    // Select >.
    SelectAll,
    SelectNone,
    SelectInvert,
    Grow,
    Shrink,
    Linked,
    Loop,
    Ring,
    // View >.
    Frame,
    Checker,
    Stretch,
    Live,
    // Level >.
    SetLevel, ///< A `UvLevel`.
    // Arrange >.
    Flip,  ///< A `UvAxis`.
    Align, ///< A `UvAlign`.
    Count,
};

constexpr u32 PackUvWheel(UvWheelCommand command, u32 arg = 0) {
    return (static_cast<u32>(command) << 24) | (arg & 0x00FFFFFFu);
}
constexpr UvWheelCommand UvWheelCommandOf(u32 id) {
    return static_cast<UvWheelCommand>(id >> 24);
}
constexpr u32 UvWheelArgOf(u32 id) {
    return id & 0x00FFFFFFu;
}

/// Everything a ring reads, so the test needs no ImGui and no session.
struct UvWheelState {
    const char* (*tr)(const char* key) = [](const char* key) { return key; };
    UvLevel level = UvLevel::Vertex;
    /// Anything selected at @ref level.
    bool selection = false;
    u32 sets = 1;
    u32 activeSet = 0;
    /// The sets past this are not written by the session's profile.
    u32 exportedSets = 1;
    bool checker = false;
    bool stretch = false;
    bool live = true;
    /// Charts by shape is in this build.
    bool shapeCharts = true;
};

struct UvWheelItem {
    ui::Icon icon = ui::Icon::None;
    std::string label;
    bool enabled = true;
    std::string note;
    tools::WheelCheck check = tools::WheelCheck::None;
    UvSubmenu opens = UvSubmenu::None;
    u32 id = 0;
    bool sticky = false;
};

struct UvWheelRing {
    std::vector<UvWheelItem> items;
    i32 sectors = 0;
};

UvWheelRing BuildUvRing(const UvWheelState& state);
UvWheelRing BuildUvSubmenu(UvSubmenu submenu, const UvWheelState& state);

/// Whether @p command acts on the selection.
bool UvWheelNeedsSelection(UvWheelCommand command);

} // namespace whiteout::flakes::edit
