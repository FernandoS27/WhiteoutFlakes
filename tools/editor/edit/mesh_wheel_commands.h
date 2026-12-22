#pragma once

// ============================================================================
// The Mesh wheel's rings (EDIT_MODE_MODELLING_DESIGN.md §5.7), device-free.
//
// One ring per level, which is what the workspace is at any moment, so the ring
// a right click opens is the tools of the thing being edited and nothing else.
// The wiring (`ui/mesh_wheel`) turns each into a `WheelEntry` and runs what
// fires; this half is what the test drives, as `edit/skin_wheel_commands` is
// for the Skin wheel and `edit/wheel_commands` for the node wheel.
//
// Four directions mean the same in every ring, so they are learnt once and a
// hand can throw the pointer without reading:
//
//   N  the level's main verb -- Extrude where there are faces or a border to
//      lift, Chamfer on edges, Weld on vertices, To Quads on whole meshes;
//   W  Select >;
//   S  Level >, which is the one thing every ring needs and no ribbon trip
//      should cost;
//   NW View >, where the Skin wheel also keeps it.
//
// The four between them are the level's own, and what does not earn a direction
// goes in the list under the ring. A tool the level does not have is not in its
// ring at all -- never a dim sector -- so no direction moves between levels
// (EDIT_MODE_WHEEL_PLAN.md §6).
// ============================================================================

#include "edit/element_selection.h"
#include "icon.h"
#include "wheel_check.h"
#include "whiteout/flakes/types.h"

#include <string>
#include <vector>

namespace whiteout::flakes::edit {

/// A second ring, in `WheelPopup`'s numbering: 0 is none.
enum class MeshSubmenu : u8 { None = 0, Level, View, Select, Create, Detach, Planar, Symmetry, Align };

/// What an entry runs. One id space over every ring, so the dispatch can be
/// checked against all of it; the rows that name something -- a level, an axis,
/// a shape -- carry which one as the argument (@ref PackMeshWheel).
enum class MeshWheelCommand : u8 {
    None = 0,
    // The tools, each the same command the ribbon button of that name runs.
    Extrude,
    Inset,
    Hinge,
    Chamfer,
    Weld,
    TargetWeld,
    Collapse,
    Remove,
    Delete,
    Cap,
    Flip,
    Bridge,
    CreatePolygon,
    Cut,
    Connect,
    LoopCut,
    InsertVertex,
    Divide,
    Slice,
    Turn,
    Sharpen, ///< 1 hard, 0 soft.
    Duplicate,
    Detach,    ///< A `DetachTo`.
    Primitive, ///< A `PrimitiveKind`.
    Symmetrize,
    Symmetry,      ///< Live Symmetry, a toggle.
    MakePlanar,    ///< Which way its plane faces, as `ElementTools::planarAxis`.
    MirrorFlip,    ///< Which side Symmetrize keeps, a toggle.
    ToQuads,
    ToPolygons,
    Retriangulate,
    Triangulate,
    EditTriangulation,
    ControlGizmo,
    Mirror,
    Merge,
    Shape, ///< A shaping tool (edit/shape_tools.h), its `ToolId`.
    // Select >.
    SelectAll,
    SelectNone,
    SelectInvert,
    Grow,
    Shrink,
    Linked,
    Loop,
    Ring,
    Sharp,
    SoftSelection, ///< A toggle.
    // View >.
    Hide,
    Isolate,
    ShowAll,
    Freeze,
    UnfreezeAll,
    SeeThrough, ///< A toggle over the selected meshes.
    ClearSeeThrough,
    Frame,
    HiddenMeshes, ///< The ghosts of the meshes the model hides at rest.
    // Level >.
    SetLevel, ///< A `MeshLevel`.
    Count,
};

/// A command and its argument in one `WheelEntry::id`.
constexpr u32 PackMeshWheel(MeshWheelCommand command, u32 arg = 0) {
    return (static_cast<u32>(command) << 24) | (arg & 0x00FFFFFFu);
}
constexpr MeshWheelCommand MeshWheelCommandOf(u32 id) {
    return static_cast<MeshWheelCommand>(id >> 24);
}
constexpr u32 MeshWheelArgOf(u32 id) {
    return id & 0x00FFFFFFu;
}

/// Everything a ring reads, so the test needs no ImGui and no session.
struct MeshWheelState {
    /// Looks a catalog key up. The identity by default, which is what the test
    /// uses: it compares ids and states, never text.
    const char* (*tr)(const char* key) = [](const char* key) { return key; };

    MeshLevel level = MeshLevel::Mesh;
    /// Anything selected at @ref level (at the Mesh level, any mesh picked).
    bool selection = false;
    /// A mesh's geometry is hidden, so Show All has something to do.
    bool anyHidden = false;
    /// The same for Unfreeze All and Clear See-Through.
    bool anyFrozen = false;
    bool anySeeThrough = false;
    /// Every selected mesh is see-through already: the toggle's pip.
    bool selectionSeeThrough = false;
    /// `MeshViewOptions::hiddenMeshes`.
    bool hiddenMeshes = true;
    /// A tool's preview is open: the ring's tools would settle it, and say so.
    bool previewing = false;
    /// Merge would run (the panel's own check).
    bool canMerge = false;
    /// Symmetrize's side, the only control there has ever been for it.
    bool mirrorFromPositive = true;
    /// Live Symmetry is on for what the command would act on.
    bool symmetryOn = false;
    /// Soft selection is on.
    bool softOn = false;
};

/// One sector or row, finished: labels and notes already looked up.
struct MeshWheelItem {
    ui::Icon icon = ui::Icon::None;
    std::string label;
    bool enabled = true;
    /// Said beside the pointer while hovered; empty when there is nothing.
    std::string note;
    tools::WheelCheck check = tools::WheelCheck::None;
    MeshSubmenu opens = MeshSubmenu::None;
    u32 id = 0;
    bool sticky = false;
};

/// A ring: its sectors, then the list rows under it.
struct MeshWheelRing {
    std::vector<MeshWheelItem> items;
    i32 sectors = 0;
};

/// The ring @p state.level opens, and the second rings.
MeshWheelRing BuildMeshRing(const MeshWheelState& state);
MeshWheelRing BuildMeshSubmenu(MeshSubmenu submenu, const MeshWheelState& state);

/// Whether @p command acts on the selection, so a ring can refuse it with one
/// sentence when there is none rather than each caller checking.
bool MeshWheelNeedsSelection(MeshWheelCommand command);

} // namespace whiteout::flakes::edit
