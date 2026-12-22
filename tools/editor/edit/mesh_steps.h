#pragma once

// ============================================================================
// What a mesh tool asks for, step by step (EDIT_MODE_MODELLING_UX_DESIGN.md
// §2, §6) — the Mesh workspace's counterpart of `edit/node_create.h`, and
// deliberately the same shape, because the two workspaces must not teach the
// hand two different things.
//
// The contract is the node editor's, unchanged: a LEFT CLICK closes the step
// it is on and opens the next, closing the last one commits; a RIGHT CLICK
// takes the last step back, ends a repeating step, or puts the tool down; Esc
// drops it. A step whose answer is already on the table -- the selection, for
// the elements a tool works on -- closes at once, so the tool opens on the step
// that still needs the hand.
//
// A left click therefore always goes FORWARD, at every step, which is what
// makes the tools learnable: there is one button to press and it never means
// two things. Picking a different target is the right click, which reopens the
// step the selection closed -- and that, not a click that sometimes finishes
// and sometimes re-picks, is how you are never stuck with the wrong target.
//
// This half is the SEQUENCE, and it is device-free: which steps a tool takes at
// a level, which kind of element each picking step picks, what the pointer is
// being asked for and what a click does next. It holds no ImGui, no session and
// no geometry, so `mesh_steps_test` drives a whole tool's click order with
// nothing built around it.
//
// It is a sequencer, not a second implementation. Turning an answered step into
// an edit is the overlay's, through the `Begin…`/`Run…` entries of
// `element_edits.h` it already calls: Extrude's Amount step still runs
// `BeginExtrude`, Symmetrize's plane still ends in `BeginSymmetry`.
// ============================================================================

#include "edit/element_selection.h"
#include "edit/tool_fields.h"
#include "whiteout/flakes/types.h"

#include <span>

namespace whiteout::flakes::edit {

namespace wem = ::whiteout::models::wem;

/// What one step of a tool asks the pointer for.
enum class MeshStep : u8 {
    /// The elements the tool works on. The selection answers it when there is
    /// one; a click always re-picks.
    Target,
    /// A second element, in the same mesh: Target Weld's target, Bridge's far
    /// loop, Edit Triangulation's opposite corner.
    Second,
    /// A distance, measured by moving and closed by a click: Extrude's height,
    /// Inset's inward reach, Chamfer's width, Weld's radius, a join's angle.
    Amount,
    /// A small count, set by the wheel while the step is open (§7.3): Connect's
    /// and Loop Cut's loops, Divide's parts.
    Segments,
    /// Along a rail, in [0, 1]: where the new loop sits, where an edge splits.
    Slide,
    /// A point on the surface: where a plane stands, where a primitive goes.
    Where,
    /// Turning the plane about that point.
    Aim,
    /// A primitive's base, out from where it was placed: the two extents across
    /// the ground plane.
    Base,
    /// A round primitive's base instead, which is one number.
    Radius,
    /// Out of the plane: a primitive's height, after its base.
    Rise,
    /// A second distance, after an Amount: how far Bevel insets what it raised.
    Outline,
    /// One copy's step from the last, dragged out in the view: Array's.
    Offset,
    /// Extrude's shape after its height: the top's size, its turn, and the
    /// curve its path takes, each dragged in the view.
    Taper,
    Twist,
    Bend,
    /// An edge's strip alone: the angle it leaves its edge at, and how far it
    /// has rolled by its far side.
    Angle,
    Curl,
    /// How far Inset raises or sinks what it ringed.
    Depth,
    /// Repeats until a right click: Cut's chain of points.
    Chain,
};

/// What a picking step picks — which is NOT always the level the tool was armed
/// at. Edit Triangulation picks corners at the Polygon level, Turn picks
/// diagonals at the Edge level, Cut takes a vertex or an edge at any of three.
/// Carrying it here is what lets the overlay paint and publish the hover as the
/// kind it actually is.
enum class PickKind : u8 {
    None,
    Vertex,
    Edge,
    Border,
    Polygon,
    Diagonal,
    /// A vertex if the pointer is on one, else the edge under it: Cut's order.
    VertexOrEdge,
    /// An edge, shown and taken as the whole ring across it: Loop Cut's.
    Ring,
    /// A mesh with nothing selected in it: what Conform lays on.
    Mesh,
};

/// One tool being run, step by step. It holds the ANSWERS, not the geometry.
struct MeshDraft {
    ToolId tool = ToolId::None;
    /// The level it was armed at, which decides its steps and its picks.
    MeshLevel level = MeshLevel::Polygon;
    /// Into `StepsOf(tool, level)`; equal to its size when the tool is finished.
    u32 step = 0;
    /// The mesh every pick of this run must land in. A tool that reaches across
    /// two meshes is refused, and this is what the overlay tests against.
    u32 mesh = wem::kInvalidIndex;
    /// What the picking steps answered, in the prepared view's numbering.
    u32 first = wem::kInvalidIndex;
    u32 second = wem::kInvalidIndex;
    /// A `Chain` step has laid at least one point down, so a right click ends
    /// the chain rather than putting the tool down.
    bool chaining = false;
    /// The selection answered the `Target` step rather than a click. The step
    /// is closed either way; this is what tells the pointer's line to say that
    /// a right click comes back here to pick something else.
    bool fromSelection = false;
    /// Which shape Create is making, which decides its steps: a box is sized by
    /// a base and a height, a sphere by one radius. Nothing else reads it.
    PrimitiveKind shape = PrimitiveKind::Box;
};

/// The levels @p tool runs at, as bits `1u << MeshLevel`.
u8 LevelsOf(ToolId tool);

/// Whether @p tool runs at @p level at all. This is the guard before arming:
/// a tool CAN run with no steps — a whole-mesh press over everything offered,
/// which is finished the moment it starts — so an empty step list does not mean
/// "not offered here".
bool RunsAt(ToolId tool, MeshLevel level);

/// @p tool's steps at @p level, in order. Empty both for a tool that does not
/// run there and for one with nothing to ask; `RunsAt` tells them apart.
///
/// @p shape is read for Create alone, whose five shapes take different steps --
/// the same table the node editor's collision shapes take, because a box is a
/// base and a height and a sphere is a radius wherever it is made.
std::span<const MeshStep> StepsOf(ToolId tool, MeshLevel level,
                                  PrimitiveKind shape = PrimitiveKind::Box);

/// The step @p draft is on, or `Chain` for a finished draft (nothing reads it).
MeshStep StepAt(const MeshDraft& draft);

/// Every step is closed: the tool is ready to commit. True at once for a tool
/// with no steps, which is how a press stays a press.
bool Done(const MeshDraft& draft);

/// Whether @p tool's @p step is one the selection can answer outright. True for
/// every `Target` step of a tool that works on what is selected, and false for
/// the ones that must be pointed at — Loop Cut's ring, Insert Vertex's edge,
/// Turn's diagonal, Cut's first point.
bool AnsweredBySelection(ToolId tool, MeshStep step);

/// Which kind @p tool's @p step picks at @p level, or `None` when the step is
/// not a picking one.
PickKind PickOf(ToolId tool, MeshStep step, MeshLevel level);

/// Whether the pick @p tool's @p step takes answers the TOOL rather than the
/// selection: Hinge's edge (§3.8) is a parameter of the swing, picked at the
/// Polygon level where an edge is no element of the selection at all, and the
/// polygons stay exactly as they were. So is the mesh Conform lays on, which is
/// never the one worked on. Every other pick selects.
bool PickAnswersTool(ToolId tool, MeshStep step);

/// A draft of @p tool at @p level. @p haveSelection closes the first step when
/// the selection can answer it, so the tool opens on the step that still needs
/// the hand. @p shape is Create's, and only Create's.
MeshDraft BeginDraft(ToolId tool, MeshLevel level, bool haveSelection,
                     PrimitiveKind shape = PrimitiveKind::Box);

/// Close the current step and open the next. True when that was the last one —
/// `draft` is then finished and the overlay commits.
///
/// A `Chain` step does not advance: it is closed only by the right click that
/// ends it, which is `Back`.
bool Advance(MeshDraft& draft);

/// What a right click does now.
enum class MeshBack : u8 {
    Step,  ///< Took the last step back; the tool is still in hand.
    Chain, ///< Ended a repeating step; the tool is still in hand.
    Tool,  ///< Nothing left to take back: the tool is put down.
};

/// Take the last step back. The draft is left on the step the click reopens;
/// the caller puts the tool down on `Tool`.
MeshBack Back(MeshDraft& draft);

/// The sentence beside the pointer: what the next left click will do.
const char* StepKey(const MeshDraft& draft);

/// The quieter line under it: what a right click will do.
const char* RightClickKey(const MeshDraft& draft);

/// Which step of how many, 1-based, for a panel that says "Step 2 of 2". Zero
/// for a tool that is finished or has no steps at all.
u32 StepNumber(const MeshDraft& draft);
u32 StepCount(const MeshDraft& draft);

/// What a tool is reached for: the panel's subsections.
enum class ToolGroup : u8 {
    Build,    ///< New surface out of what is there.
    Cut,      ///< More edges across it.
    Merge,    ///< Fewer elements.
    Parts,    ///< Pieces and meshes of their own.
    Align,    ///< The same surface, its points evened out or put in line.
    Shape,    ///< The points moved as a whole, or mirrored.
    Shading,  ///< Hard and smooth edges.
    Topology, ///< The same surface, its polygons drawn otherwise.
    Count,
};

struct ToolSection {
    ToolGroup group = ToolGroup::Count;
    std::span<const ToolId> tools;
};

/// The tools @p level offers, as the panel lists them: its sections most used
/// first, and each one's tools the same way. Every one of them runs at that
/// level, and is in one section.
std::span<const ToolSection> ToolSections(MeshLevel level);

/// The catalog key of @p group's title.
const char* ToolGroupKey(ToolGroup group);

/// Whether the wheel belongs to @p draft this frame rather than to the camera's
/// zoom (§7.3) — true on a `Segments` step, and while a tool that runs in passes
/// is set.
bool WantsWheel(const MeshDraft& draft);
/// Whether @p tool runs in passes, which the wheel then counts: Relax and Set
/// Flow (shape_tools.h).
bool RunsInPasses(ToolId tool);

} // namespace whiteout::flakes::edit
