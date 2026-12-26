#pragma once

// ============================================================================
// The Mesh workspace's element levels and their selections
// (EDIT_MODE_MODELLING_DESIGN.md §4.1, §4.3). Device-free. It includes neither
// `select_combine.h` nor `edit_session.h`, so the session and the element
// edits can both include it (plan C44).
// ============================================================================

#include "edit/index_selection.h"
#include "edit/opaque_cache.h"
#include "edit/shape_settings.h"
#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/profile.h>

#include <span>
#include <utility>
#include <vector>

namespace whiteout::models::wem {
class Mesh;
namespace skinning {
struct PointTable;
}
} // namespace whiteout::models::wem

namespace whiteout::flakes::edit {

/// What the Mesh workspace edits: whole meshes, or one of the four element
/// levels of the meshes it offers. Per document; leaving the workspace keeps it
/// for the next visit.
enum class MeshLevel : u8 { Mesh, Vertex, Edge, Border, Polygon };

/// One mesh's selection at each element level (§4.3), in its prepared view's
/// numbering. Each level keeps its own, as 3ds Max's do.
struct ElementSelection {
    IndexSelection vertices; ///< Points: a vertex selects every member of its point.
    IndexSelection edges;
    IndexSelection borders; ///< Border edges, whole loops.
    IndexSelection polygons;

    IndexSelection& At(MeshLevel level) {
        return level == MeshLevel::Edge     ? edges
               : level == MeshLevel::Border ? borders
               : level == MeshLevel::Polygon ? polygons
                                             : vertices;
    }
    const IndexSelection& At(MeshLevel level) const {
        return const_cast<ElementSelection*>(this)->At(level);
    }
    void Clear() {
        vertices.Clear();
        edges.Clear();
        borders.Clear();
        polygons.Clear();
    }
};

/// Every mesh's, and the primary. Journalled as the node selection is; the session moves its
/// `SelectionSerial()` for every change, so a publisher can tell.
struct ElementSelections {
    std::vector<ElementSelection> meshes;
    u32 primaryMesh = ::whiteout::models::wem::kInvalidIndex;    ///< The mesh of Snap's primary point.
    u32 primaryElement = ::whiteout::models::wem::kInvalidIndex; ///< The last element clicked, at the active level.

    ElementSelection& Of(u32 mesh) {
        if (mesh >= meshes.size())
            meshes.resize(static_cast<usize>(mesh) + 1);
        return meshes[mesh];
    }
    const ElementSelection* Find(u32 mesh) const {
        return mesh < meshes.size() ? &meshes[mesh] : nullptr;
    }
    /// How many elements, and in how many meshes, at @p level.
    std::pair<usize, u32> CountAt(MeshLevel level) const {
        usize elements = 0;
        u32 in = 0;
        for (const ElementSelection& s : meshes) {
            elements += s.At(level).Count();
            in += s.At(level).Empty() ? 0u : 1u;
        }
        return {elements, in};
    }
    bool EmptyAt(MeshLevel level) const {
        return CountAt(level).first == 0;
    }
    void ClearAt(MeshLevel level) {
        for (ElementSelection& s : meshes)
            s.At(level).Clear();
        primaryElement = ::whiteout::models::wem::kInvalidIndex;
    }
};

// ---- The commands (§4.3), over a prepared view --------------------------------

/// `select_combine.h`'s rule, declared here so this header needs neither it nor
/// the session's.
enum class SelectCombine : u8;

/// The level's own commands over one mesh's selection. Loop and Ring are the
/// Edge level's (Loop also the Polygon level's: a face loop).
enum class ElementCommand : u8 { All, None, Invert, Grow, Shrink, Linked, Loop, Ring, Sharp };

/// Where Linked stops, as `geom::LinkDelimit`'s flags: seam 1, sharp 2,
/// section 4, angle 8.
using LinkStops = u8;

/// Extrude's three ways of aiming what it moves (§3.8), and Inset's two,
/// mirrored here so this header need not pull in the library's tools;
/// `ExtrudeTypeOf` and `InsetTypeOf` map them across.
enum class ExtrudeKind : u8 { Group, LocalNormal, ByPolygon };
enum class InsetKind : u8 { Group, ByPolygon };
/// Where an Extrude goes: its type's own ways, along an axis of the model, or
/// along a direction given it, by the rings in the view or a pick.
enum class ExtrudeAim : u8 { Normal, PlusX, MinusX, PlusY, MinusY, PlusZ, MinusZ, Custom };

/// The shapes Create makes (§3.16), beside the tool state that sizes them:
/// the step sequencer asks a shape for its steps and cannot reach
/// `element_edits.h` to do it.
enum class PrimitiveKind : u8 { Box, Plane, Cylinder, Cone, Sphere };

/// Where Create puts what it made (§3.16).
enum class PrimitiveTo : u8 {
    NewMesh, ///< A mesh of its own, appended after the model's last.
    Shell,   ///< Into the selected mesh, as a shell of its own.
};

/// The shortest way over the surface from the nearest of @p from to @p to, by
/// length, both ends included: what a Shift-click and Shortest Path select.
/// Between equal ways, the one with fewer turns. Vertices, edges or faces, a
/// vertex with every member of its point, ascending; empty where nothing joins
/// them, and at the Mesh and Border levels. It goes round what @p barred flags (`Unpickable`,
/// empty for nothing), and @p partialLoop keeps it to the edge loop of @p from.
std::vector<u32> ShortestPath(MeshLevel level, std::span<const u32> from, u32 to,
                              const ::whiteout::models::wem::Mesh& view,
                              const ::whiteout::models::wem::skinning::PointTable& points,
                              std::span<const u8> barred = {}, bool partialLoop = false);

/// Two selected elements, and no others, replaced by the shortest path between them.
bool SelectPath(ElementSelection& selection, MeshLevel level,
                const ::whiteout::models::wem::Mesh& view,
                const ::whiteout::models::wem::skinning::PointTable& points, bool partialLoop,
                std::span<const u8> barred = {});

/// The element levels' options (§4.3, §4.4, §5.3), per document: what a drag
/// draws, Select Through, where Linked stops, and the tools' settings.
struct ElementTools {
    bool lasso = false;
    /// On by default, as 3ds Max's Ignore Backfacing is off: a drag takes the
    /// back of the mesh too.
    bool through = true;
    LinkStops linkStops = 0;
    /// Re-shade the faces around what moved; off keeps the file's normals.
    bool recomputeNormals = true;
    /// Weld's threshold in the model's units; 0 is the mesh's own default
    /// (`DefaultWeldThreshold`).
    f32 weldThreshold = 0.0f;
    /// To Quads' parameters (§3.2), in degrees as the panel shows them.
    f32 joinFaceAngle = 40.0f;
    f32 joinShapeAngle = 40.0f;
    bool joinFlagged = true;
    /// To Polygons' (§3.3).
    f32 dissolveAngle = 5.0f;
    bool dissolveFlagged = true;
    /// Retopologize's (EDIT_MODE_RETOPOLOGY_DESIGN.md §3): the quads wanted for
    /// all the meshes it takes, 0 for half their triangles, and what the quads
    /// keep to.
    u32 retopoQuads = 0;
    /// The patch layout instead of the field method's even quads (§6).
    bool retopoLayout = false;
    f32 retopoAdaptivity = 0.0f;
    bool retopoSharp = true;
    bool retopoSeams = true;
    bool retopoCollapse = true;
    /// Remove's Clean vertices (§3.7): the valence-2 vertices a dissolve left.
    bool cleanVertices = false;
    /// The Shading section (§5.5): the angle an edge a tool makes shades hard
    /// at, in degrees (`kDefaultShadingAngle` is 60).
    f32 creaseAngle = 60.0f;
    /// Extrude's and Inset's types (§3.8): a change under an open preview
    /// re-plans it.
    ExtrudeKind extrudeType = ExtrudeKind::Group;
    InsetKind insetType = InsetKind::Group;
    /// Extrude past its type: rows up the walls, the top's size (1 + taper) and
    /// turn in degrees, a bend in degrees toward `extrudeBendToward`, where it
    /// goes (`extrudePicked` is `Custom`'s), and Local Normal's
    /// even thickness. `extrudeLast` is the last applied height, for Repeat.
    u32 extrudeSegments = 1;
    f32 extrudeTaper = 0.0f;
    f32 extrudeTwist = 0.0f;
    f32 extrudeBend = 0.0f;
    Vector3f extrudeBendToward{1.0f, 0.0f, 0.0f};
    ExtrudeAim extrudeAim = ExtrudeAim::Normal;
    Vector3f extrudePicked{0.0f, 0.0f, 1.0f};
    bool extrudeEven = false;
    f32 extrudeLast = 0.0f;
    /// The walls' UVs, as `wem::geom::WallUv` (Automatic unless changed), and
    /// Project's axis.
    u32 extrudeWallUv = 4;
    u32 extrudeProjectAxis = 2;
    /// The Border and Edge levels' Extrude, set apart from the polygons'
    /// (`wem::geom::EdgeExtrudeParams`): its type, Extrude's shape and aim, and
    /// what only a strip has -- the angle it leaves its edge at, the curl it
    /// rolls into, an even width, a level end, and what closes that end
    /// (`EdgeExtrudeEnd`).
    u32 edgeType = 0;
    u32 edgeSegments = 1;
    f32 edgeAngle = 0.0f;
    f32 edgeCurl = 0.0f;
    f32 edgeTaper = 0.0f;
    f32 edgeTwist = 0.0f;
    f32 edgeBend = 0.0f;
    Vector3f edgeBendToward{1.0f, 0.0f, 0.0f};
    ExtrudeAim edgeAim = ExtrudeAim::Normal;
    Vector3f edgePicked{0.0f, 0.0f, 1.0f};
    bool edgeEven = false;
    bool edgeLevel = false;
    u32 edgeEnd = 0;
    u32 edgeWallUv = 4;
    u32 edgeProjectAxis = 2;
    f32 edgeLast = 0.0f;
    /// Poke's spike (`wem::geom::PokeParams`): rows up it, its profile (0 a
    /// straight cone), its turn and bend in degrees toward `pokeBendToward`,
    /// and where each tip stands off its polygon's middle, in the document.
    u32 pokeSegments = 1;
    f32 pokeTaper = 0.0f;
    f32 pokeTwist = 0.0f;
    f32 pokeBend = 0.0f;
    Vector3f pokeBendToward{1.0f, 0.0f, 0.0f};
    Vector3f pokeOffset{0.0f, 0.0f, 0.0f};
    /// Inset past its type (Blender's options): the inner faces raised or sunk
    /// by `insetDepth`, and convex corners rounded into `insetCorners` arcs.
    bool insetEven = true;
    bool insetRelative = false;
    bool insetOutset = false;
    bool insetKeepBorders = false;
    bool insetClamp = true;
    f32 insetDepth = 0.0f;
    u32 insetCorners = 0;
    /// The Edge and Border levels' Inset (`wem::geom::EdgeInsetParams`), which
    /// shares the three switches above and keeps the rest apart: which side of
    /// the edges it goes to (`InsetSide`), its rows, and its depth.
    u32 insetSide = 0;
    u32 insetRows = 1;
    f32 insetEdgeDepth = 0.0f;
    /// Symmetrize and Live Symmetry (§3.15, edit/symmetry_tool.h). The planes
    /// (0-2 square to one axis, 3 X and Y, 4 Y and Z, 5 X and Z, 6 all three)
    /// and per axis whether its + side is the source; or, radial, the axis
    /// turned round, how many wedges, and whether each is mirrored too. Then
    /// where they start (0 the selection's centre, 1 the model's origin), the
    /// seam's weld in percent of the mesh's size, the copies' UVs
    /// (`wem::geom::CopyUvs`), and whether their skin crosses to the other
    /// side's bones.
    u32 symmetryPlanes = 1;
    bool symmetryFrom[3] = {true, true, true};
    bool symmetryRadial = false;
    u32 symmetryAround = 2;
    u32 symmetryCount = 6;
    bool symmetryWedges = true;
    u32 symmetryPivot = 1;
    f32 symmetryWeld = 0.5f;
    u32 symmetryUvs = 0;
    bool symmetryBones = true;
    /// Make Planar (§3.17): which way its plane faces (0-2 square to an axis, 3
    /// the fit, 4 the faces' mean normal, 5 the view), where it stands along
    /// that (0 the centre, 1 the lowest point, 2 the highest, 3 the model's
    /// origin), each connected part on a plane of its own, and how far the
    /// points go, in percent.
    u32 planarAxis = 3;
    u32 planarThrough = 0;
    bool planarEachPart = false;
    f32 planarStrength = 100.0f;
    /// Chamfer at the Vertex level (§3.9): a hole where each vertex was.
    bool chamferOpen = false;
    /// Chamfer at the Edge level: the strips across each edge (CHF-7).
    u32 chamferSegments = 1;
    f32 chamferProfile = 0.5f;
    bool chamferWidth = false, chamferHard = false;
    f32 loopPinch = 0, loopBias = 0, loopCurve = 0;
    /// Relax, Set Flow, Conform, Straighten, Space Evenly, Circularize and
    /// Solidify (§5.9).
    ShapeTools shape;
    /// What Create builds (§3.16): how big, how round and how finely cut, and
    /// whether it becomes a mesh or a shell in the selected one.
    ///
    /// The size is per axis, as `PrimitiveParams::size` is: half-extents for a
    /// box and a plane, x the radius and z the height for the round ones. One
    /// number fanned into three made every cylinder exactly as tall as it was
    /// wide, and a drag cannot say a rectangle with it either.
    Vector3f primitiveSize{10.0f, 10.0f, 10.0f};
    u32 primitiveSides = 12;
    u32 primitiveSegments = 1;
    u32 primitiveTo = 0; ///< A `PrimitiveTo`: 0 a new mesh, 1 a shell.
    /// Connect's and Divide's counts (§3.14).
    u32 connectSegments = 1;
    u32 divideSegments = 2;
    /// Detach's way (§3.16), as a `DetachTo`: the caddy's choice, and what the
    /// plain button takes. Its menu still names one outright.
    u32 detachTo = 0;
    /// Slice's plane and what it does with the cut: the gizmo frame's axis,
    /// whether that frame is the local one, and 0 Cut, 1 Split, 2 Remove.
    u32 sliceAxis = 2;
    bool sliceLocal = false;
    u8 sliceMode = 0;
    bool sliceKeepPositive = true;
    /// The Control Gizmo's cells per axis; one more point than cells, so the
    /// default is 3ds Max's FFD 4x4x4.
    u32 latticeDivisions[3] = {3, 3, 3};
    /// Mirror: the axis its plane is square to, where the plane starts (0 the
    /// selection's centre, 1 the model's origin), whether it mirrors copies,
    /// and whether the skin crosses to the other side's bones.
    u32 mirrorAxis = 1;
    u32 mirrorPivot = 0;
    bool mirrorCopy = false;
    bool mirrorBones = false;
    /// Boolean (EDIT_MODE_BOOLEAN_DESIGN.md §5.3): 0 Union, 1 Intersect, 2
    /// Subtract; where the operands' faces go (0 by their material, 1 into the
    /// target, 2 a mesh of their own); whether the cut is closed; whether the
    /// operands are kept as they were.
    u32 booleanOp = 2;
    u32 booleanFaces = 0;
    bool booleanCloseCut = true;
    bool booleanKeepOperands = false;
    /// Bridge: the rings across the band, the turn of its pairing in corners
    /// and how far the middle rings pull in (negative) or bulge out.
    u32 bridgeSegments = 1;
    i32 bridgeTwist = 0;
    f32 bridgeTaper = 0.0f;
    /// Bevel: how far the polygons rise, then how far they are inset.
    f32 bevelHeight = 0.0f;
    f32 bevelOutline = 0.0f;
    /// Array: the copies, the original among them; each one's step from the
    /// last; its turn about Z in degrees and its scale, about the selection's
    /// centre (0) or the model's origin (1).
    u32 arrayCount = 3;
    Vector3f arrayOffset{10.0f, 0.0f, 0.0f};
    f32 arrayRotation = 0.0f;
    f32 arrayScale = 1.0f;
    u32 arrayPivot = 0;
    /// Grid Fill: the grid's width in edges, and which border corner it
    /// starts at. The width is the border's balanced one when the tool starts.
    u32 gridSpan = 0;
    i32 gridOffset = 0;
    /// Stitch: where the two chains meet, 0 at the first and 1 at the second.
    f32 stitchMeet = 0.5f;
    /// UV0 tiles on the walls Bevel and a Shift-drag build. Extrude has its
    /// own wall UVs.
    bool mapWalls = false;
};

/// Runs @p command on @p selection at @p level over @p view (with its
/// connectivity) and @p points. False when nothing changed.
bool RunElementCommand(ElementSelection& selection, MeshLevel level, ElementCommand command,
                       const ::whiteout::models::wem::Mesh& view,
                       const ::whiteout::models::wem::skinning::PointTable& points, LinkStops stops = 0,
                       f32 angle = 1.047197551f);

/// Convert (§4.3): the selection at @p from as @p to's elements, replacing
/// @p to's; `enclosed` is Ctrl+Shift's rule. False when nothing changed.
bool ConvertElementSelection(ElementSelection& selection, MeshLevel from, MeshLevel to, bool enclosed,
                             const ::whiteout::models::wem::Mesh& view,
                             const ::whiteout::models::wem::skinning::PointTable& points);

/// What a pick of @p element selects at @p level: a point's members, one
/// edge, a border edge's whole loop, one face. Sorted.
std::vector<u32> ElementsOfPick(MeshLevel level, u32 element, const ::whiteout::models::wem::Mesh& view,
                                const ::whiteout::models::wem::skinning::PointTable& points);
/// What a double-click on @p element selects: the edge's loop at the Edge
/// level, the border's loop at the Border level, the connected part at the
/// Vertex and Polygon levels. Sorted.
std::vector<u32> ElementsOfDoubleClick(MeshLevel level, u32 element, const ::whiteout::models::wem::Mesh& view,
                                       const ::whiteout::models::wem::skinning::PointTable& points);
/// @p elements into @p selection at @p level as one thing, through the
/// editor's rule. Returns whether they are selected afterwards.
bool CombineElements(ElementSelection& selection, MeshLevel level, SelectCombine combine,
                     const std::vector<u32>& elements);

} // namespace whiteout::flakes::edit
