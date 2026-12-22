#pragma once

// ============================================================================
// What a tool's controls ARE (EDIT_MODE_MODELLING_UX_DESIGN.md §3, §8): one
// description per tool, rendered twice -- by the caddy at the pointer and by
// the Mesh panel's Tool section -- so neither can grow a field the other lacks.
//
// Device-free: no ImGui, no session. A field names the `ElementTools` member it
// stands for and the widget it wants; the host binds the two. The description
// holds no pointer, so a test reads it with nothing built around it.
//
// `ToolId` names EVERY tool the Mesh workspace starts, because `mesh_steps.h`
// gives each one its steps and the panel a button; the ones with nothing to set
// simply have no fields. §3's rule is then one call rather than a membership:
// `ToolHasFields` false means no caddy, ever, and a press with nothing to set
// stays a press.
// ============================================================================

#include "edit/element_selection.h"
#include "whiteout/flakes/types.h"

#include <span>
#include <vector>

namespace whiteout::flakes::ui {
enum class Icon;
}

namespace whiteout::flakes::edit {

/// `geometry_edits.h`'s, named here so this header needs neither it nor the
/// journal's types.
enum class LiveTool : u8;

/// Every tool the Mesh workspace starts. The order is the rings': the gestures
/// with an amount, the re-plannable one, the presses whose parameters the panel
/// used to hold alone (§1.2), then the ones that take their own picks and the
/// ones with nothing to set at all.
enum class ToolId : u8 {
    None = 0,
    Extrude,
    ExtrudeBorder,
    Inset,
    Hinge,
    Chamfer,
    Connect,
    LoopCut,
    ToQuads,
    Weld,
    Remove,
    Divide,
    Slice,
    Symmetrize,
    /// Live Symmetry's plane: Symmetrize, and the mode from then on.
    Symmetry,
    MakePlanar,
    ToPolygons,
    Detach,
    Primitive,
    /// A lattice round the selection whose points bend it (3ds Max's FFD Box).
    ControlGizmo,
    /// The selected meshes reflected in a plane, in place or as copies.
    Mirror,
    /// Union, Intersect or Subtract of the selected meshes with operands
    /// (EDIT_MODE_BOOLEAN_DESIGN.md).
    Boolean,
    /// Two border loops or two polygons joined by a band, ring by ring.
    Bridge,
    /// The polygons inset, then raised (3ds Max's Bevel).
    Bevel,
    /// Copies of the polygons, each a step on from the last.
    Array,
    /// A closed border filled with a grid of quads (Blender's Grid Fill).
    GridFill,
    /// Two open or two closed border chains welded pairwise.
    Stitch,
    /// A vertex on each polygon where it is clicked, fanned to its corners and
    /// raised into a spike (Blender's Poke Faces, 3ds Max's Insert Vertex).
    Poke,
    /// The shaping tools (shape_tools.h).
    Relax,
    SetFlow,
    Conform,
    Straighten,
    SpaceEvenly,
    Circularize,
    Solidify,
    // ---- No fields of their own: steps and a name, and never a caddy. ----
    Cut,
    TargetWeld,
    Turn,
    EditTriangulation,
    InsertVertex,
    Cap,
    Flip,
    Delete,
    Collapse,
    Duplicate,
    CreatePolygon,
    Retriangulate,
    Triangulate,
    Hard,
    Soft,
    LoopSegment,
    Count,
};

/// Which control, and so which `ElementTools` member the host reads and writes.
/// The host switches on this; nothing here points at the state.
enum class ToolParam : u8 {
    None = 0,
    /// The open gesture's amount (§5.4), whose range is the plans' and not the
    /// field's: the host hands it in.
    Amount,
    ExtrudeType,
    InsetType,
    ExtrudeSegments,
    ExtrudeTaper,
    ExtrudeTwist,
    ExtrudeBend,
    /// Where it goes: the type's normals, an axis, or the picked direction.
    ExtrudeAim,
    /// Starts picking an edge or a polygon for the direction.
    ExtrudePick,
    ExtrudeEven,
    ExtrudeWallUv,
    ExtrudeProjectAxis,
    InsetDepth,
    InsetEven,
    InsetRelative,
    InsetOutset,
    InsetKeepBorders,
    InsetClamp,
    InsetCorners,
    // The Edge and Border levels' Inset.
    InsetSide,
    InsetRows,
    InsetEdgeDepth,
    WeldThreshold,
    CleanVertices,
    ConnectSegments,
    DivideSegments,
    ChamferSegments, ///< Strips across an edge (CHF-7).
    ChamferOpen,     ///< Built at the Vertex level, drawn disabled at the Edge level.
    SliceAxis,
    SliceMode,
    SliceKeep,
    /// Planes, or wedges round a line.
    SymmetryRadial,
    SymmetryPlanes,
    /// Per axis, whether its plane's + side is the source.
    SymmetryFromX,
    SymmetryFromY,
    SymmetryFromZ,
    SymmetryAround,
    SymmetryCount,
    SymmetryWedges,
    /// Where they start: the selection's centre, or the model's origin.
    SymmetryPivot,
    SymmetryWeld,
    SymmetryUvs,
    SymmetryBones,
    PlanarAxis,
    /// Where Make Planar's plane stands along its normal.
    PlanarThrough,
    PlanarEachPart,
    /// How far the points go toward it, in percent.
    PlanarStrength,
    PrimitiveSize, ///< Three numbers, as the shape's own `size` is.
    PrimitiveSides,
    PrimitiveSegments,
    PrimitiveTo,
    JoinFaceAngle,
    JoinShapeAngle,
    JoinFlagged,
    DissolveAngle,
    DissolveFlagged,
    DetachTo,
    /// The Control Gizmo's cells along each axis, three numbers.
    LatticeDivisions,
    /// Every control point back where the lattice was fitted.
    LatticeReset,
    MirrorAxis,
    /// Where the plane starts: the selection's centre, or the model's origin.
    MirrorPivot,
    MirrorCopy,
    /// The mirrored skin bound to the other side's bones (Left and Right).
    MirrorBones,
    BooleanOp,
    BooleanFaces,
    BooleanCloseCut,
    BooleanKeepOperands,
    BridgeSegments,
    BridgeTwist,
    BridgeTaper,
    BevelHeight,
    BevelOutline,
    ArrayCount,
    ArrayOffset, ///< Three numbers: one copy's step from the last.
    ArrayRotation,
    ArrayScale,
    ArrayPivot,
    GridSpan,
    GridOffset,
    StitchMeet,
    PokeSegments,
    PokeTaper,
    PokeTwist,
    PokeBend,
    PokeOffset, ///< Three numbers: where each tip stands off its polygon's middle.
    // The Border and Edge levels' Extrude. `EdgeAngle` is the way a strip
    // leaves its edge, `EdgeEnd` what closes its far side.
    EdgeType,
    EdgeSegments,
    EdgeAngle,
    EdgeCurl,
    EdgeTaper,
    EdgeTwist,
    EdgeBend,
    EdgeAim,
    EdgeEven,
    EdgeLevel,
    EdgeEnd,
    EdgeWallUv,
    EdgeProjectAxis,
    // The shaping tools' (`ShapeTools`).
    RelaxKind,
    RelaxPasses,
    RelaxHold,
    FlowPasses,
    FlowHold,
    ConformPick, ///< Starts picking the mesh laid on.
    ConformWay,
    ConformOffset,
    StraightenEven,
    CircleAxis,
    CirclePick,  ///< Starts picking an edge or a polygon for the axis.
    CircleReset, ///< The axis, the centre and the radius back to what fits.
    CircleFit,
    CircleOneAxis,
    CircleOneRadius,
    CircleStrength,
    CircleRotation,
    CircleFlatten,
    CircleEven,
    SolidifySide,
    SolidifyEven,
    Count,
};

/// The widget a field wants.
enum class FieldKind : u8 {
    Amount, ///< The gesture's amount: a slider inside the plans' range, a field outside it.
    Float,
    Float3, ///< Three numbers in one row: a size with an axis each (§3.16).
    Int,
    Int3, ///< Three counts in one row, one per axis.
    Bool,
    Choice,
    /// A button: pressing it is the edit, and nothing is read or written.
    Press,
};

/// One control of one tool.
struct ToolField {
    ToolParam param = ToolParam::None;
    FieldKind kind = FieldKind::Float;
    /// The catalog key of its label, and of its tip when it has one.
    const char* label = nullptr;
    const char* tip = nullptr;
    /// Float and Int: the ends. Amount takes the plans' instead.
    f32 low = 0.0f;
    f32 high = 0.0f;
    /// A drag's speed. Zero makes it a slider, which is what a bounded field
    /// wants; a threshold in the model's own units has no scale to slide on.
    f32 step = 0.0f;
    /// How the number reads. Null takes the kind's own: whole degrees on a
    /// slider, three places on a drag.
    const char* format = nullptr;
    /// Choice: the catalog keys, in value order.
    std::span<const char* const> choices;
    /// False for a control the kernel does not have yet (§3.9's Chamfer):
    /// drawn disabled, with `edit.mesh.refused.not_built_yet` as its tip. A
    /// field that was hidden instead would be a panel lying about the tool.
    bool built = true;
    /// A change re-plans the open gesture rather than only moving it (§5.4
    /// step 3), so the host runs the tool again rather than setting an amount.
    bool replans = false;
};

/// @p tool's controls at @p level, in the order they are drawn. @p tools is
/// read for the fields that depend on a value -- Slice's *Keep* is only asked
/// when the mode is Remove -- and for nothing else.
std::vector<ToolField> FieldsOf(ToolId tool, MeshLevel level, const ElementTools& tools);

/// Whether @p tool has any control at @p level. §3's rule in one call: false
/// means no caddy, ever.
bool ToolHasFields(ToolId tool, MeshLevel level, const ElementTools& tools);

/// The tools whose controls @p level's panel offers when nothing is running,
/// in the order it lists them (§7). The running tool's own fields replace the
/// lot while a gesture is open, because that is the one being adjusted.
std::span<const ToolId> ToolsAt(MeshLevel level);

/// The catalog key of @p tool's name, which is the caddy's title.
const char* ToolNameKey(ToolId tool);
/// @p tool's glyph: the panel's, beside its name. No two tools of one level
/// share one.
ui::Icon ToolIcon(ToolId tool);
/// The catalog key of the sentence saying what @p tool does at @p level, or
/// null for one whose name says it all.
const char* ToolTipKey(ToolId tool, MeshLevel level);

/// The tool an open gesture is running, or `None` for a move, a cut, and
/// anything that is not one.
ToolId ToolOf(LiveTool tool);
ToolId ToolOf(LiveTool tool, MeshLevel level);

} // namespace whiteout::flakes::edit
