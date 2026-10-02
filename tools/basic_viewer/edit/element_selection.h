#pragma once

// ============================================================================
// The Mesh workspace's element levels and their selections
// (EDIT_MODE_MODELLING_DESIGN.md §4.1, §4.3). Device-free. It includes neither
// `select_combine.h` nor `edit_session.h`, so the session and the element
// edits can both include it (plan C44).
// ============================================================================

#include "edit/index_selection.h"
#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/profile.h>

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

/// A cache the session holds and never looks into (plan C56): the session
/// calls no element code, so the code that makes the object says how it goes.
class OpaqueCache {
public:
    OpaqueCache() = default;
    OpaqueCache(const OpaqueCache&) = delete;
    OpaqueCache& operator=(const OpaqueCache&) = delete;
    OpaqueCache(OpaqueCache&& other) noexcept {
        *this = std::move(other);
    }
    OpaqueCache& operator=(OpaqueCache&& other) noexcept {
        if (this != &other) {
            Reset();
            object_ = other.object_;
            destroy_ = other.destroy_;
            other.object_ = nullptr;
            other.destroy_ = nullptr;
        }
        return *this;
    }
    ~OpaqueCache() {
        Reset();
    }

    /// The object, typed by the one caller that made it; null when none.
    template <class T>
    T* Get() const {
        return static_cast<T*>(object_);
    }
    /// Take @p object, freed with `delete` when replaced or when the session goes.
    template <class T>
    T& Set(T* object) {
        Reset();
        object_ = object;
        destroy_ = [](void* p) { delete static_cast<T*>(p); };
        return *object;
    }
    void Reset() {
        if (object_ && destroy_)
            destroy_(object_);
        object_ = nullptr;
        destroy_ = nullptr;
    }

private:
    void* object_ = nullptr;
    void (*destroy_)(void*) = nullptr;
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

/// The shapes Create makes (§3.16), beside the tool state that sizes them:
/// the step sequencer asks a shape for its steps and cannot reach
/// `element_edits.h` to do it.
enum class PrimitiveKind : u8 { Box, Plane, Cylinder, Cone, Sphere };

/// Where Create puts what it made (§3.16).
enum class PrimitiveTo : u8 {
    NewMesh, ///< A mesh of its own, appended after the model's last.
    Shell,   ///< Into the selected mesh, as a shell of its own.
};

/// The element levels' options (§4.3, §4.4, §5.3), per document: what a drag
/// draws, Select Through, where Linked stops, and the tools' settings.
struct ElementTools {
    bool lasso = false;
    bool through = false;
    LinkStops linkStops = 0;
    /// Snap to Vertex, and Weld on Snap beside it (§5.3).
    bool snapVertex = false;
    bool weldOnSnap = false;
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
    /// Symmetry (§3.15): the plane, which side is the source, and whether
    /// editing is mirrored. Make Planar's plane is 0-2 for an axis and 3 for
    /// the fit (§3.17).
    u32 symmetryAxis = 1;
    bool symmetryFromPositive = true;
    bool symmetry = false;
    u32 planarAxis = 3;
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
