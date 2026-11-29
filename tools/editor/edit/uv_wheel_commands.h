#pragma once

// ============================================================================
// The UV wheel's rings (EDIT_MODE_UV_REDESIGN.md §14.8), device-free: the Mesh
// wheel's pattern (`mesh_wheel_commands.h`), one ring per kind of selection --
// edges, faces, vertices, nothing -- chosen when it opens, as Skin's is.
//
// A verb keeps its direction in every ring it is in; a direction may hold
// another verb elsewhere, a verb never moves. Six are the same everywhere:
//
//   N  Unwrap;          NE Mark seam (empty with vertices, Quick unwrap > with
//                          nothing);
//   S  Level >;         SW Pack;
//   W  Select >;        NW View >.
//
// E and SE are the ring's own. A command the selection refuses is dim with its
// sentence; the list under the ring is ordered by use (§14.1), never by recency.
// ============================================================================

#include "edit/uv_edit.h"
#include "icon.h"
#include "wheel_check.h"
#include "whiteout/flakes/types.h"

#include <string>
#include <vector>

namespace whiteout::flakes::edit {

/// A second ring, in `WheelPopup`'s numbering: 0 is none.
enum class UvSubmenu : u8 {
    None = 0,
    Level,
    View,
    Select,
    Project,
    AutoSeams,
    Sets,
    Flip,
    Align,
    Problems,
    QuickUnwrap,
};

/// What an entry runs, one id space over every ring.
enum class UvWheelCommand : u8 {
    None = 0,
    Unwrap,
    Cut,       ///< Mark seam.
    ClearSeam, ///< Clear seam, which sews what it joins.
    PathToHere,
    Pin,
    Pack,
    Relax,
    Rotate, ///< 0 clockwise, 1 counter-clockwise.
    Straighten,
    Rectangle,
    Project, ///< A `geom::uv::ProjectShape`, or `kProjectView`.
    StackMirrored,
    Orient,
    Lock,
    MatchDensity,
    ClearInside,
    SeamsFromSkeleton,
    SeamsFromShape,
    SeamsByAngle,
    Mirror, ///< The toggle.
    UnpinAll,
    CutBrush,
    Preset, ///< A `UvPreset`.
    StartOver,
    SelectProblem, ///< A check row.
    // Sets >.
    SetActive, ///< The set.
    AddSet,
    DeleteSet,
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
    Snap,
    Overlaps,
    // Level >.
    SetLevel, ///< A `UvLevel`.
    SetAuto,
    SetMesh,
    // Flip > and Align >.
    Flip,  ///< A `UvAxis`.
    Align, ///< A `UvAlign`.
    Count,
};

/// Project's arg for From view: past the library's shapes.
inline constexpr u32 kProjectView = 16;

constexpr u32 PackUvWheel(UvWheelCommand command, u32 arg = 0) {
    return (static_cast<u32>(command) << 24) | (arg & 0x00FFFFFFu);
}
constexpr UvWheelCommand UvWheelCommandOf(u32 id) {
    return static_cast<UvWheelCommand>(id >> 24);
}
constexpr u32 UvWheelArgOf(u32 id) {
    return id & 0x00FFFFFFu;
}

/// The ring the selection opens (§14.8): the Face and Island levels are faces.
enum class UvRingKind : u8 { Nothing, Vertices, Edges, Faces };

/// The check rows, in §11's order: the Problems ring keeps a sector for each.
inline constexpr u32 kUvCheckRows = 8;

/// Everything a ring reads, so the test needs no ImGui and no session.
struct UvWheelState {
    const char* (*tr)(const char* key) = [](const char* key) { return key; };
    UvLevel level = UvLevel::Face;
    bool autoLevel = true;
    bool meshLevel = false;
    UvRingKind kind = UvRingKind::Nothing;
    /// An edge was under the pointer when the wheel opened: Path to here's aim.
    bool edgeAtPointer = false;
    /// Unwrap with nothing selected has something to do: a pending seam, or an
    /// island with no map.
    bool pending = true;
    /// Per check row, its count.
    u32 problems[kUvCheckRows] = {};
    u32 sets = 1;
    u32 activeSet = 0;
    /// The sets past this are not written by the session's profile.
    u32 exportedSets = 1;
    bool checker = false;
    bool stretch = false;
    bool live = true;
    bool mirror = true;
    bool snap = false;
    bool overlaps = false;
    /// Opened over the UV window, whose View ring has its own toggles.
    bool window = false;
    /// Charts by shape is in this build.
    bool shapeCharts = true;
    /// The last shape Project ran, at N of its ring.
    u32 lastProject = 0;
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

/// The centre (§14.8): the last named command, again -- @p again is its
/// sentence, already filled -- dim with the refusal's when it needs a selection
/// and the wheel opened on none.
UvWheelItem UvWheelCentre(const UvWheelState& state, std::string again, bool needsSelection);

/// Whether @p command acts on the selection.
bool UvWheelNeedsSelection(UvWheelCommand command);
/// Whether @p command may be repeated from the centre: not a toggle, a second
/// ring, a set switch or a selection command.
bool UvWheelRepeatable(UvWheelCommand command);

} // namespace whiteout::flakes::edit
