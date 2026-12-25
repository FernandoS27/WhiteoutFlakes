#include "edit/mesh_steps.h"

namespace whiteout::flakes::edit {

namespace {

constexpr u8 kMesh = 1u << 0;
constexpr u8 kVertex = 1u << 1;
constexpr u8 kEdge = 1u << 2;
constexpr u8 kBorder = 1u << 3;
constexpr u8 kPolygon = 1u << 4;

constexpr u8 Bit(MeshLevel level) {
    return static_cast<u8>(1u << static_cast<u8>(level));
}

// The shapes, named once. Most tools are one of these.
constexpr MeshStep kTargetOnly[] = {MeshStep::Target};
constexpr MeshStep kAmountOnly[] = {MeshStep::Amount};
constexpr MeshStep kTargetAmount[] = {MeshStep::Target, MeshStep::Amount};
constexpr MeshStep kTargetSegments[] = {MeshStep::Target, MeshStep::Segments};
constexpr MeshStep kTargetSegmentsSlide[] = {MeshStep::Target, MeshStep::Segments, MeshStep::Slide};
constexpr MeshStep kTargetSlide[] = {MeshStep::Target, MeshStep::Slide};
constexpr MeshStep kTargetSecond[] = {MeshStep::Target, MeshStep::Second};
constexpr MeshStep kTargetSecondAmount[] = {MeshStep::Target, MeshStep::Second, MeshStep::Amount};
constexpr MeshStep kChainOnly[] = {MeshStep::Chain};
// The construction tools: their picks, then what the drag or the wheel sets.
constexpr MeshStep kTargetSecondSegments[] = {MeshStep::Target, MeshStep::Second, MeshStep::Segments};
constexpr MeshStep kTargetSecondSlide[] = {MeshStep::Target, MeshStep::Second, MeshStep::Slide};
constexpr MeshStep kTargetAmountOutline[] = {MeshStep::Target, MeshStep::Amount, MeshStep::Outline};
constexpr MeshStep kTargetOffsetSegments[] = {MeshStep::Target, MeshStep::Offset, MeshStep::Segments};
// Extrude's and Inset's gesture, then what shapes it: a horn is a height, its
// rows, its taper, its twist and its curve; a panel an inset, its depth and
// its rounded corners. Apply finishes at any of them.
constexpr MeshStep kExtrudeSteps[] = {MeshStep::Target, MeshStep::Amount, MeshStep::Segments,
                                      MeshStep::Taper,  MeshStep::Twist,  MeshStep::Bend};
// An edge's strip is turned about the edge first, and rolls once it has rows.
constexpr MeshStep kEdgeExtrudeSteps[] = {MeshStep::Target, MeshStep::Amount, MeshStep::Angle, MeshStep::Segments,
                                          MeshStep::Curl,   MeshStep::Taper,  MeshStep::Twist, MeshStep::Bend};
constexpr MeshStep kInsetSteps[] = {MeshStep::Target, MeshStep::Amount, MeshStep::Depth, MeshStep::Segments};
// Along edges it is the rim's rows that are counted, for its corners are square.
// Poke's: the polygons, the spot on them its tip stands on (3ds Max's Insert
// Vertex), then Extrude's shaping of the spike.
constexpr MeshStep kPokeSteps[] = {MeshStep::Target, MeshStep::Where, MeshStep::Amount, MeshStep::Segments,
                                   MeshStep::Taper,  MeshStep::Twist, MeshStep::Bend};
// Create's five, which are the node editor's collision shapes with a plane and
// a cone added: place it, size its base, raise it. A shape with no height stops
// at its base, and a round one's base is a radius rather than two extents.
constexpr MeshStep kBoxSteps[] = {MeshStep::Where, MeshStep::Base, MeshStep::Rise};
constexpr MeshStep kFlatSteps[] = {MeshStep::Where, MeshStep::Base};
constexpr MeshStep kRoundSteps[] = {MeshStep::Where, MeshStep::Radius, MeshStep::Rise};
constexpr MeshStep kBallSteps[] = {MeshStep::Where, MeshStep::Radius};

/// The kind a level's own elements are, for the tools that work on what the
/// level selects. The Mesh level picks nothing: a whole-mesh tool runs over
/// every offered mesh and has no element step at all.
constexpr PickKind OfLevel(MeshLevel level) {
    switch (level) {
    case MeshLevel::Vertex:
        return PickKind::Vertex;
    case MeshLevel::Edge:
        return PickKind::Edge;
    case MeshLevel::Border:
        return PickKind::Border;
    case MeshLevel::Polygon:
        return PickKind::Polygon;
    case MeshLevel::Mesh:
        break;
    }
    return PickKind::None;
}

} // namespace

u8 LevelsOf(ToolId tool) {
    switch (tool) {
    case ToolId::Extrude:
    case ToolId::Hinge:
    case ToolId::EditTriangulation:
    case ToolId::LoopSegment:
    case ToolId::Detach:
    case ToolId::Flip:
    case ToolId::Duplicate:
    case ToolId::Bevel:
    case ToolId::Array:
    case ToolId::Poke:
    case ToolId::Solidify:
        return kPolygon;
    case ToolId::GridFill:
        return kBorder;
    case ToolId::Stitch:
        return static_cast<u8>(kEdge | kBorder);
    // A border is a closed loop with nothing beyond it: it has no two ends, and
    // no surface to run on into.
    case ToolId::SetFlow:
    case ToolId::Straighten:
        return static_cast<u8>(kVertex | kEdge);
    case ToolId::Relax:
    case ToolId::Conform:
    case ToolId::SpaceEvenly:
    case ToolId::Circularize:
        return static_cast<u8>(kVertex | kEdge | kBorder | kPolygon);
    // 3ds Max's Delete: a polygon, or every polygon a vertex or an edge is in.
    case ToolId::Delete:
        return static_cast<u8>(kVertex | kEdge | kBorder | kPolygon);
    case ToolId::Cap:
        return kBorder;
    // Whole loops at Border level, individual edges at Edge level.
    case ToolId::ExtrudeBorder:
        return static_cast<u8>(kEdge | kBorder);
    case ToolId::Divide:
    case ToolId::LoopCut:
    case ToolId::InsertVertex:
    case ToolId::Turn:
    case ToolId::Hard:
    case ToolId::Soft:
        return kEdge;
    case ToolId::Weld:
    case ToolId::TargetWeld:
        return static_cast<u8>(kVertex | kBorder);
    // Drawn a corner at a time from vertices, the surface and the space beside
    // it, at the levels 3ds Max's Create works at.
    case ToolId::CreatePolygon:
        return static_cast<u8>(kVertex | kBorder | kPolygon);
    // Chamfer cuts a vertex off as 3ds Max's does, as well as an edge.
    case ToolId::Chamfer:
    case ToolId::Connect:
    case ToolId::Remove:
        return static_cast<u8>(kVertex | kEdge);
    case ToolId::Collapse:
    case ToolId::MakePlanar:
        return static_cast<u8>(kVertex | kEdge | kPolygon);
    case ToolId::Cut:
        return static_cast<u8>(kVertex | kEdge | kPolygon);
    // An inset goes round polygons, or along edges: one side of them, or both.
    case ToolId::Inset:
    case ToolId::Bridge:
        return static_cast<u8>(kEdge | kBorder | kPolygon);
    // The whole-mesh ones, which the Mesh level runs over every offered mesh
    // and an element level over what is selected.
    case ToolId::Slice:
    case ToolId::Symmetrize:
    case ToolId::ToQuads:
    case ToolId::ToPolygons:
    case ToolId::Retriangulate:
    case ToolId::Triangulate:
    case ToolId::Primitive:
        return static_cast<u8>(kMesh | kPolygon);
    case ToolId::Mirror:
    case ToolId::Boolean:
        return kMesh;
    case ToolId::Symmetry:
    // The Control Gizmo bends whole meshes up there, and down here the vertices
    // the selection has, whatever kind it is.
    case ToolId::ControlGizmo:
        return static_cast<u8>(kMesh | kVertex | kEdge | kBorder | kPolygon);
    case ToolId::None:
    case ToolId::Count:
        break;
    }
    return 0;
}

bool RunsAt(ToolId tool, MeshLevel level) {
    return (LevelsOf(tool) & Bit(level)) != 0;
}

std::span<const MeshStep> StepsOf(ToolId tool, MeshLevel level, PrimitiveKind shape) {
    if (!RunsAt(tool, level))
        return {};
    const bool whole = level == MeshLevel::Mesh;
    switch (tool) {
    // ---- Aim, then go: the gestures with a distance (§6) ----
    case ToolId::Extrude:
        return kExtrudeSteps;
    case ToolId::Inset:
        return kInsetSteps;
    case ToolId::Poke:
        return kPokeSteps;
    case ToolId::ExtrudeBorder:
        return kEdgeExtrudeSteps;
    case ToolId::Chamfer:
    case ToolId::Weld:
    case ToolId::Relax:
    case ToolId::SetFlow:
    case ToolId::Straighten:
    case ToolId::SpaceEvenly:
    case ToolId::Circularize:
    case ToolId::Solidify:
        return kTargetAmount;
    // A join's angle is a distance in the same sense: move it and watch, close
    // it with a click. Over the whole mesh there is nothing to point at first.
    case ToolId::ToQuads:
    case ToolId::ToPolygons:
        return whole ? std::span<const MeshStep>(kAmountOnly)
                     : std::span<const MeshStep>(kTargetAmount);
    // The polygons, then the edge they swing on, then how far (§3.8): the one
    // amount tool with a pick of its own between its target and its amount.
    // Conform's is the mesh it lays on.
    case ToolId::Hinge:
    case ToolId::Conform:
        return kTargetSecondAmount;

    // ---- A count, and where the loops sit (§7.3) ----
    case ToolId::Divide:
        return kTargetSegments;
    case ToolId::Connect:
        // At the Vertex level Connect is a press over what is selected; at the
        // Edge level it cuts loops that then slide.
        return level == MeshLevel::Vertex ? std::span<const MeshStep>(kTargetOnly)
                                          : std::span<const MeshStep>(kTargetSegmentsSlide);
    case ToolId::LoopSegment:
    case ToolId::LoopCut:
        return kTargetSegmentsSlide;
    case ToolId::InsertVertex:
        return kTargetSlide;

    // ---- A plane, placed (§5.1, §5.2) ----
    // Each one's plane is up at once, where its caddy's choices put it, for
    // the gizmo to move and turn; Apply or Enter runs it. Make Planar asks for
    // what it flattens first, when nothing is selected.
    case ToolId::Slice:
        return {};
    // Live Symmetry takes every mesh the plane crosses when nothing is selected.
    case ToolId::Symmetry:
        return {};
    // Symmetrize mirrors whole meshes, the ones the selection is in: below the
    // Mesh level it asks for one when nothing is selected (SYM-7).
    case ToolId::Symmetrize:
        return whole ? std::span<const MeshStep>{} : std::span<const MeshStep>(kTargetOnly);
    case ToolId::MakePlanar:
        return kTargetOnly;

    // ---- Two picks ----
    case ToolId::TargetWeld:
    case ToolId::EditTriangulation:
        return kTargetSecond;

    // ---- Built from what is picked, then set by hand ----
    // Each shows what it will build from the first step that sets something,
    // and Apply builds it.
    case ToolId::Bridge:
        return kTargetSecondSegments;
    case ToolId::Stitch:
        return kTargetSecondSlide;
    case ToolId::GridFill:
        return kTargetSegments;
    case ToolId::Bevel:
        return kTargetAmountOutline;
    case ToolId::Array:
        return kTargetOffsetSegments;

    // ---- A chain, until a right click ----
    case ToolId::Cut:
    case ToolId::CreatePolygon:
        return kChainOnly;

    // ---- Made, rather than changed ----
    case ToolId::Primitive:
        switch (shape) {
        case PrimitiveKind::Plane:
            return kFlatSteps;
        case PrimitiveKind::Cylinder:
        case PrimitiveKind::Cone:
            return kRoundSteps;
        case PrimitiveKind::Sphere:
            return kBallSteps;
        case PrimitiveKind::Box:
            break;
        }
        return kBoxSteps;

    // ---- What it works on, and then it runs ----
    case ToolId::Retriangulate:
    case ToolId::Triangulate:
    // The lattice goes round what is selected and is worked by the gizmo from
    // then on, so all it asks is its target.
    case ToolId::ControlGizmo:
        // Nothing to ask over a whole mesh: the tool is finished the moment it
        // is started, which is what a press has always been.
        return whole ? std::span<const MeshStep>{} : std::span<const MeshStep>(kTargetOnly);
    // Its plane is up at once, at the pivot, for the gizmo to move and turn;
    // Apply or Enter mirrors, as Slice cuts.
    case ToolId::Mirror:
        return {};
    // The operands are its own pick, which never touches the selection, so
    // no step of the draft asks for them (EDIT_MODE_BOOLEAN_DESIGN.md §5.2).
    case ToolId::Boolean:
        return {};
    case ToolId::Detach:
    case ToolId::Delete:
    case ToolId::Flip:
    case ToolId::Duplicate:
    case ToolId::Turn:
    case ToolId::Hard:
    case ToolId::Soft:
    case ToolId::Cap:
    case ToolId::Remove:
    case ToolId::Collapse:
        return kTargetOnly;

    case ToolId::None:
    case ToolId::Count:
        break;
    }
    return {};
}

MeshStep StepAt(const MeshDraft& draft) {
    const std::span<const MeshStep> steps = StepsOf(draft.tool, draft.level, draft.shape);
    if (steps.empty() || draft.step >= steps.size())
        return MeshStep::Chain;
    return steps[draft.step];
}

bool Done(const MeshDraft& draft) {
    if (draft.tool == ToolId::None)
        return false;
    return draft.step >= StepsOf(draft.tool, draft.level, draft.shape).size();
}

bool AnsweredBySelection(ToolId tool, MeshStep step) {
    if (step != MeshStep::Target)
        return false; // a second pick, a distance and a plane are never on the table
    switch (tool) {
    // What must be pointed at, because the selection cannot say it: a ring is
    // found from one edge, a split is a place ON an edge, a diagonal is not a
    // selectable element at all, and a weld's source is one end of a pair.
    case ToolId::LoopCut:
    case ToolId::InsertVertex:
    case ToolId::Turn:
    case ToolId::TargetWeld:
    case ToolId::EditTriangulation:
        return false;
    default:
        return true;
    }
}

PickKind PickOf(ToolId tool, MeshStep step, MeshLevel level) {
    if (step == MeshStep::Chain)
        return tool == ToolId::Cut ? PickKind::VertexOrEdge : PickKind::None;
    if (step != MeshStep::Target && step != MeshStep::Second)
        return PickKind::None;
    switch (tool) {
    case ToolId::LoopCut:
        return PickKind::Ring;
    case ToolId::InsertVertex:
    case ToolId::Divide:
    case ToolId::Hard:
    case ToolId::Soft:
        return PickKind::Edge;
    case ToolId::Turn:
        return PickKind::Diagonal;
    // Both corners are vertices, and the level is Polygon — the one case where
    // publishing the hover through the session's level lights the wrong thing.
    case ToolId::EditTriangulation:
        return PickKind::Vertex;
    case ToolId::Cap:
        return PickKind::Border;
    case ToolId::ExtrudeBorder:
        return level == MeshLevel::Edge ? PickKind::Edge : PickKind::Border;
    // The polygons first, as any polygon tool; then the hinge, which is an
    // EDGE of them, picked at the Polygon level (§3.8).
    case ToolId::Hinge:
        return step == MeshStep::Second ? PickKind::Edge : PickKind::Polygon;
    case ToolId::Conform:
        return step == MeshStep::Second ? PickKind::Mesh : OfLevel(level);
    case ToolId::Extrude:
    case ToolId::Poke:
    case ToolId::Solidify:
    case ToolId::LoopSegment:
    case ToolId::Detach:
    case ToolId::Flip:
    case ToolId::Duplicate:
    case ToolId::ToQuads:
    case ToolId::ToPolygons:
    case ToolId::Retriangulate:
    case ToolId::Triangulate:
        return PickKind::Polygon;
    default:
        // Weld, Target Weld, Bridge, Inset, Connect, Remove, Collapse, Delete,
        // Create Polygon, Chamfer, Make Planar, Control Gizmo: the level's own
        // elements, which is how each already reads them.
        return OfLevel(level);
    }
}

bool PickAnswersTool(ToolId tool, MeshStep step) {
    return (tool == ToolId::Hinge || tool == ToolId::Conform) && step == MeshStep::Second;
}

MeshDraft BeginDraft(ToolId tool, MeshLevel level, bool haveSelection, PrimitiveKind shape) {
    MeshDraft draft;
    draft.tool = tool;
    draft.level = level;
    draft.shape = shape;
    const std::span<const MeshStep> steps = StepsOf(tool, level, shape);
    if (!steps.empty() && haveSelection && AnsweredBySelection(tool, steps[0])) {
        draft.step = 1;
        draft.fromSelection = true;
    }
    return draft;
}

bool Advance(MeshDraft& draft) {
    const std::span<const MeshStep> steps = StepsOf(draft.tool, draft.level, draft.shape);
    if (draft.step >= steps.size())
        return true;
    if (steps[draft.step] == MeshStep::Chain) {
        // A chain has no next step: each click lays another point down until
        // the tool is applied or put down.
        draft.chaining = true;
        return false;
    }
    return ++draft.step >= steps.size();
}

MeshBack Back(MeshDraft& draft) {
    // A chain has no step under it to go back to: one right click leaves.
    draft.chaining = false;
    if (draft.step == 0)
        return MeshBack::Tool;
    --draft.step;
    // Coming back to the Target step is how a different target is picked, so
    // the selection no longer owns it: the next click does.
    const MeshStep now = StepAt(draft);
    if (now == MeshStep::Target) {
        draft.fromSelection = false;
        draft.first = wem::kInvalidIndex;
        draft.second = wem::kInvalidIndex;
        draft.mesh = wem::kInvalidIndex;
    } else if (now == MeshStep::Second) {
        draft.second = wem::kInvalidIndex;
    }
    return MeshBack::Step;
}

const char* StepKey(const MeshDraft& draft) {
    const MeshStep step = StepAt(draft);
    switch (step) {
    case MeshStep::Target:
    case MeshStep::Second:
    case MeshStep::Chain: {
        // The two-pick tools name what the pick is FOR, because "click a
        // vertex" twice running says nothing about which vertex moves.
        if (draft.tool == ToolId::TargetWeld)
            return step == MeshStep::Second ? "edit.mesh.step.weld.onto" : "edit.mesh.step.weld.from";
        if (draft.tool == ToolId::Bridge && draft.level == MeshLevel::Edge)
            return step == MeshStep::Second ? "edit.mesh.step.bridge_edge.to" : "edit.mesh.step.bridge_edge.from";
        if (draft.tool == ToolId::Bridge)
            return step == MeshStep::Second ? "edit.mesh.step.bridge.to" : "edit.mesh.step.bridge.from";
        if (draft.tool == ToolId::Stitch)
            return step == MeshStep::Second ? "edit.mesh.step.stitch.to" : "edit.mesh.step.stitch.from";
        if (draft.tool == ToolId::EditTriangulation)
            return step == MeshStep::Second ? "edit.mesh.step.corner.to" : "edit.mesh.step.corner.from";
        if (draft.tool == ToolId::Cut)
            return draft.chaining ? "edit.mesh.step.cut.next" : "edit.mesh.step.cut.first";
        if (draft.tool == ToolId::CreatePolygon)
            return draft.chaining ? "edit.mesh.step.polygon.next" : "edit.mesh.step.polygon.first";
        if (draft.tool == ToolId::Hinge && step == MeshStep::Second)
            return "edit.mesh.step.hinge.edge";
        switch (PickOf(draft.tool, step, draft.level)) {
        case PickKind::Vertex:
            return "edit.mesh.step.pick.vertex";
        case PickKind::Edge:
            return "edit.mesh.step.pick.edge";
        case PickKind::Border:
            return "edit.mesh.step.pick.border";
        case PickKind::Polygon:
            return "edit.mesh.step.pick.polygon";
        case PickKind::Diagonal:
            return "edit.mesh.step.pick.diagonal";
        case PickKind::Ring:
            return "edit.mesh.step.pick.ring";
        case PickKind::VertexOrEdge:
            return "edit.mesh.step.pick.point";
        case PickKind::Mesh:
            return "edit.mesh.step.conform.to";
        case PickKind::None:
            break;
        }
        return "edit.mesh.step.pick.polygon";
    }
    case MeshStep::Amount:
        switch (draft.tool) {
        // A spike's height leads on to its shape, as a horn's does.
        case ToolId::Extrude:
        case ToolId::Poke:
            return "edit.mesh.step.height";
        // Outward in the surface, not up off it (§3.8): a distance, not a height.
        case ToolId::ExtrudeBorder:
            return "edit.mesh.step.distance";
        case ToolId::Inset:
            return draft.level == MeshLevel::Polygon ? "edit.mesh.step.inset" : "edit.mesh.step.inset_edge";
        case ToolId::Chamfer:
            return "edit.mesh.step.chamfer";
        case ToolId::Weld:
            return "edit.mesh.step.radius";
        case ToolId::Circularize:
            return "edit.mesh.step.circle";
        case ToolId::Relax:
        case ToolId::SetFlow:
            return "edit.mesh.step.strength.passes";
        case ToolId::Conform:
        case ToolId::Straighten:
        case ToolId::SpaceEvenly:
            return "edit.mesh.step.strength";
        case ToolId::Solidify:
            return "edit.mesh.step.thickness";
        case ToolId::ToQuads:
        case ToolId::ToPolygons:
        case ToolId::Hinge:
            return "edit.mesh.step.angle";
        // A click moves on to the inset, where Extrude's height is its last.
        case ToolId::Bevel:
            return "edit.mesh.step.bevel.height";
        default:
            return "edit.mesh.step.amount";
        }
    case MeshStep::Segments:
        if (draft.tool == ToolId::Extrude || draft.tool == ToolId::Poke)
            return "edit.mesh.step.extrude.segments";
        if (draft.tool == ToolId::ExtrudeBorder)
            return "edit.mesh.step.edge.segments";
        if (draft.tool == ToolId::Inset)
            return draft.level == MeshLevel::Polygon ? "edit.mesh.step.corners" : "edit.mesh.step.inset_edge.rows";
        return draft.tool == ToolId::GridFill ? "edit.mesh.step.grid_fill" : "edit.mesh.step.segments";
    // A spike has no top to widen: its taper swells or pinches its sides. A
    // strip has a far side rather than a top.
    case MeshStep::Taper:
        return draft.tool == ToolId::Poke            ? "edit.mesh.step.poke.taper"
               : draft.tool == ToolId::ExtrudeBorder ? "edit.mesh.step.edge.taper"
                                                     : "edit.mesh.step.taper";
    case MeshStep::Angle:
        return "edit.mesh.step.edge.angle";
    case MeshStep::Curl:
        return "edit.mesh.step.edge.curl";
    case MeshStep::Twist:
        return "edit.mesh.step.twist";
    case MeshStep::Bend:
        return "edit.mesh.step.bend";
    case MeshStep::Depth:
        return draft.level == MeshLevel::Polygon ? "edit.mesh.step.depth" : "edit.mesh.step.inset_edge.depth";
    case MeshStep::Slide:
        return draft.tool == ToolId::Stitch ? "edit.mesh.step.stitch.meet" : "edit.mesh.step.slide";
    case MeshStep::Outline:
        return "edit.mesh.step.bevel.inset";
    case MeshStep::Offset:
        return "edit.mesh.step.array.offset";
    case MeshStep::Where:
        if (draft.tool == ToolId::Poke)
            return "edit.mesh.step.poke.where";
        if (draft.tool == ToolId::Primitive)
            // A box and a plane are drawn corner to corner.
            return draft.shape == PrimitiveKind::Box || draft.shape == PrimitiveKind::Plane
                       ? "edit.mesh.step.corner"
                       : "edit.mesh.step.place";
        return "edit.mesh.step.plane.slice";
    case MeshStep::Aim:
        return "edit.mesh.step.aim.slice";
    case MeshStep::Base:
        return "edit.mesh.step.base";
    case MeshStep::Radius:
        return "edit.mesh.step.primitive.radius";
    case MeshStep::Rise:
        return "edit.mesh.step.rise";
    }
    return "edit.mesh.step.amount";
}

const char* RightClickKey(const MeshDraft& draft) {
    if (draft.chaining)
        return draft.tool == ToolId::CreatePolygon ? "edit.mesh.right.polygon" : "edit.mesh.right.chain";
    // Target Weld and Edit Triangulation are left at once too, a first pick held
    // or not.
    if (draft.step == 0 || draft.tool == ToolId::TargetWeld || draft.tool == ToolId::EditTriangulation)
        return "edit.mesh.right.exit";
    // Coming back to a Target the selection closed is the way to work on
    // something else, and it is worth saying so outright.
    MeshDraft back = draft;
    --back.step;
    if (draft.fromSelection && StepAt(back) == MeshStep::Target)
        return "edit.mesh.right.repick";
    return "edit.mesh.right.back";
}

u32 StepCount(const MeshDraft& draft) {
    return static_cast<u32>(StepsOf(draft.tool, draft.level, draft.shape).size());
}

u32 StepNumber(const MeshDraft& draft) {
    return Done(draft) ? 0u : draft.step + 1u;
}

namespace {

// Each level's sections and what is in them, both most used first: what makes
// new surface before what cuts it, what cuts it before what tidies it. Vertex
// opens on merging, which is what that level is for.
constexpr ToolId kMeshParts[] = {ToolId::Primitive, ToolId::Boolean};
constexpr ToolId kMeshShape[] = {ToolId::Symmetry, ToolId::Symmetrize, ToolId::Mirror, ToolId::ControlGizmo};
constexpr ToolId kMeshCut[] = {ToolId::Slice};
constexpr ToolId kMeshTopology[] = {ToolId::ToQuads, ToolId::ToPolygons, ToolId::Retriangulate, ToolId::Triangulate};
constexpr ToolSection kMeshSections[] = {{ToolGroup::Parts, kMeshParts},
                                         {ToolGroup::Shape, kMeshShape},
                                         {ToolGroup::Cut, kMeshCut},
                                         {ToolGroup::Topology, kMeshTopology}};

constexpr ToolId kVertexMerge[] = {ToolId::Weld, ToolId::TargetWeld, ToolId::Collapse, ToolId::Remove,
                                   ToolId::Delete};
constexpr ToolId kVertexCut[] = {ToolId::Connect, ToolId::Cut};
constexpr ToolId kVertexBuild[] = {ToolId::Chamfer, ToolId::CreatePolygon};
constexpr ToolId kVertexAlign[] = {ToolId::Relax,       ToolId::MakePlanar,  ToolId::SetFlow, ToolId::Straighten,
                                   ToolId::SpaceEvenly, ToolId::Circularize, ToolId::Conform};
constexpr ToolId kVertexShape[] = {ToolId::Symmetry, ToolId::ControlGizmo};
constexpr ToolSection kVertexSections[] = {{ToolGroup::Merge, kVertexMerge},
                                           {ToolGroup::Cut, kVertexCut},
                                           {ToolGroup::Build, kVertexBuild},
                                           {ToolGroup::Align, kVertexAlign},
                                           {ToolGroup::Shape, kVertexShape}};

constexpr ToolId kEdgeBuild[] = {ToolId::Chamfer, ToolId::ExtrudeBorder, ToolId::Inset, ToolId::Bridge};
constexpr ToolId kEdgeCut[] = {ToolId::LoopCut, ToolId::Connect, ToolId::Cut, ToolId::InsertVertex, ToolId::Divide};
constexpr ToolId kEdgeMerge[] = {ToolId::Collapse, ToolId::Remove, ToolId::Delete, ToolId::Stitch};
constexpr ToolId kEdgeShading[] = {ToolId::Hard, ToolId::Soft};
constexpr ToolId kEdgeAlign[] = {ToolId::Relax,       ToolId::SetFlow,    ToolId::Straighten, ToolId::Circularize,
                                 ToolId::SpaceEvenly, ToolId::MakePlanar, ToolId::Conform};
constexpr ToolId kEdgeShape[] = {ToolId::Symmetry, ToolId::ControlGizmo};
constexpr ToolId kEdgeTopology[] = {ToolId::Turn};
constexpr ToolSection kEdgeSections[] = {{ToolGroup::Build, kEdgeBuild},      {ToolGroup::Cut, kEdgeCut},
                                         {ToolGroup::Merge, kEdgeMerge},      {ToolGroup::Align, kEdgeAlign},
                                         {ToolGroup::Shading, kEdgeShading},  {ToolGroup::Shape, kEdgeShape},
                                         {ToolGroup::Topology, kEdgeTopology}};

constexpr ToolId kBorderBuild[] = {ToolId::ExtrudeBorder, ToolId::Inset,    ToolId::Cap,
                                   ToolId::Bridge,        ToolId::GridFill, ToolId::CreatePolygon};
constexpr ToolId kBorderMerge[] = {ToolId::Weld, ToolId::TargetWeld, ToolId::Stitch, ToolId::Delete};
constexpr ToolId kBorderAlign[] = {ToolId::Relax, ToolId::Circularize, ToolId::SpaceEvenly, ToolId::Conform};
constexpr ToolId kBorderShape[] = {ToolId::Symmetry, ToolId::ControlGizmo};
constexpr ToolSection kBorderSections[] = {{ToolGroup::Build, kBorderBuild},
                                           {ToolGroup::Merge, kBorderMerge},
                                           {ToolGroup::Align, kBorderAlign},
                                           {ToolGroup::Shape, kBorderShape}};

constexpr ToolId kPolygonBuild[] = {ToolId::Extrude, ToolId::Inset, ToolId::Bevel,    ToolId::Bridge,
                                    ToolId::Poke,    ToolId::Hinge, ToolId::Solidify, ToolId::CreatePolygon};
constexpr ToolId kPolygonCut[] = {ToolId::Cut, ToolId::LoopSegment, ToolId::Slice};
constexpr ToolId kPolygonMerge[] = {ToolId::Delete, ToolId::Collapse};
constexpr ToolId kPolygonParts[] = {ToolId::Duplicate, ToolId::Detach, ToolId::Array, ToolId::Primitive};
constexpr ToolId kPolygonAlign[] = {ToolId::Relax, ToolId::MakePlanar, ToolId::Circularize, ToolId::SpaceEvenly,
                                    ToolId::Conform};
constexpr ToolId kPolygonShape[] = {ToolId::Symmetry, ToolId::Symmetrize, ToolId::ControlGizmo};
constexpr ToolId kPolygonTopology[] = {ToolId::ToQuads,     ToolId::ToPolygons,        ToolId::Retriangulate,
                                       ToolId::Triangulate, ToolId::EditTriangulation, ToolId::Flip};
constexpr ToolSection kPolygonSections[] = {{ToolGroup::Build, kPolygonBuild}, {ToolGroup::Cut, kPolygonCut},
                                            {ToolGroup::Merge, kPolygonMerge}, {ToolGroup::Parts, kPolygonParts},
                                            {ToolGroup::Align, kPolygonAlign}, {ToolGroup::Shape, kPolygonShape},
                                            {ToolGroup::Topology, kPolygonTopology}};

} // namespace

std::span<const ToolSection> ToolSections(MeshLevel level) {
    switch (level) {
    case MeshLevel::Mesh:
        return kMeshSections;
    case MeshLevel::Vertex:
        return kVertexSections;
    case MeshLevel::Edge:
        return kEdgeSections;
    case MeshLevel::Border:
        return kBorderSections;
    case MeshLevel::Polygon:
        return kPolygonSections;
    }
    return {};
}

const char* ToolGroupKey(ToolGroup group) {
    switch (group) {
    case ToolGroup::Build:
        return "edit.mesh.group.build";
    case ToolGroup::Cut:
        return "edit.mesh.group.cut";
    case ToolGroup::Merge:
        return "edit.mesh.group.merge";
    case ToolGroup::Parts:
        return "ribbon.group.parts";
    case ToolGroup::Align:
        return "edit.mesh.group.align";
    case ToolGroup::Shape:
        return "edit.mesh.group.shape";
    case ToolGroup::Shading:
        return "edit.mesh.group.shading";
    case ToolGroup::Topology:
        return "edit.mesh.section.topology";
    case ToolGroup::Count:
        break;
    }
    return "";
}

bool WantsWheel(const MeshDraft& draft) {
    if (draft.tool == ToolId::None || Done(draft))
        return false;
    const MeshStep step = StepAt(draft);
    return step == MeshStep::Segments || (step == MeshStep::Amount && RunsInPasses(draft.tool));
}

bool RunsInPasses(ToolId tool) {
    return tool == ToolId::Relax || tool == ToolId::SetFlow;
}

} // namespace whiteout::flakes::edit
