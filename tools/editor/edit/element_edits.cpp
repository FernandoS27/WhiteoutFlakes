#include "edit/element_edits.h"

#include "edit/element_edits_shared.h"
#include "edit/element_selection.h"
#include "edit/element_view.h"
#include "edit/geometry_edits.h"
#include "edit/mesh_pose.h"
#include "edit/normal_edits.h"
#include "edit/soft_selection.h"
#include "whiteout/flakes/types.h"
#include "whiteout/vector_types.h"

#include <whiteout/models/wem/converters.h>
#include <whiteout/models/wem/geometry/attributes.h>
#include <whiteout/models/wem/geometry/element_set.h>
#include <whiteout/models/wem/geometry/ids.h>
#include <whiteout/models/wem/geometry/fracture/cut.h>
#include <whiteout/models/wem/geometry/kernel.h>
#include <whiteout/models/wem/geometry/lattice.h>
#include <whiteout/models/wem/geometry/modelling.h>
#include <whiteout/models/wem/geometry/prepare.h>
#include <whiteout/models/wem/geometry/refine.h>
#include <whiteout/models/wem/geometry/select.h>
#include <whiteout/models/wem/geometry/shading.h>
#include <whiteout/models/wem/geometry/skin.h>
#include <whiteout/models/wem/geometry/topology.h>
#include <whiteout/models/wem/geometry/triangulation.h>
#include <whiteout/models/wem/model.h>
#include <whiteout/models/wem/nodes/node.h>
#include <whiteout/models/wem/profile.h>
#include <whiteout/models/wem/reflect_bytes.h>
#include <whiteout/models/wem/skinning/deform.h>
#include <whiteout/models/wem/skinning/points.h>

#include <algorithm>
#include <array>
#include <cfloat>
#include <cmath>
#include <limits>
#include <map>
#include <memory>
#include <numeric>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <queue>

namespace whiteout::flakes::edit {

namespace geom = ::whiteout::models::wem::geom;
namespace skinning = ::whiteout::models::wem::skinning;

using element_detail::ModelOf;
using element_detail::VerticesOf;
using element_detail::MovedMeshes;
using element_detail::FacesAround;
using element_detail::Restore;
using element_detail::CaptureAndWrite;
using element_detail::Press;
using element_detail::SelectionSetOf;
using element_detail::PressOver;
using element_detail::PressOverSelection;
using element_detail::PlanWithTwins;
using element_detail::Twins;
using element_detail::PlacesOf;
using element_detail::kDegrees;
using element_detail::Tally;

namespace element_detail {

wem::Model& ModelOf(EditSession& session) {
    return session.Document().models[session.ModelIndex()];
}

} // namespace element_detail

namespace {

std::vector<u32> SortedUnique(std::vector<u32> list) {
    std::sort(list.begin(), list.end());
    list.erase(std::unique(list.begin(), list.end()), list.end());
    return list;
}

} // namespace

namespace element_detail {

/// Every vertex of @p mesh's selection at @p level, whole points: what a move
/// takes and a weld merges.
std::vector<u32> VerticesOf(const ElementScope& scope, u32 mesh, MeshLevel level) {
    const PreparedMesh* view = scope.views.Of(mesh);
    if (!view)
        return {};
    // The Mesh level selects MESHES, so its "elements" are every vertex of one:
    // a gizmo up there moves the whole thing (§7.5).
    if (level == MeshLevel::Mesh) {
        const u32 count = view->View(ModelOf(scope.session), mesh).vertexCount();
        std::vector<u32> all(count);
        for (u32 v = 0; v < count; ++v)
            all[v] = v;
        return all;
    }
    const ElementSelection* picks = scope.session.ElementPicks().Find(mesh);
    if (!picks)
        return {};
    if (level == MeshLevel::Vertex)
        return picks->vertices.Items();
    ElementSelection copy = *picks;
    ConvertElementSelection(copy, level, MeshLevel::Vertex, false, view->View(ModelOf(scope.session), mesh),
                            view->points);
    return copy.vertices.Items();
}

/// The meshes a MOVE acts on: at an element level the ones with a selection at
/// it, and at the Mesh level the selected meshes themselves (§7.5). Only this
/// and `VerticesOf` know that the Mesh level has a selection at all; every
/// other command up there is the panel's or the Mesh overlay's.
std::vector<u32> MovedMeshes(const ElementScope& scope, MeshLevel level) {
    if (level != MeshLevel::Mesh)
        return SelectedMeshes(scope, level);
    std::vector<u32> meshes;
    for (const u32 m : scope.session.MeshPicks().Items())
        if (m < scope.offered.size() && scope.offered[m] != 0 && scope.views.Of(m) != nullptr)
            meshes.push_back(m);
    return meshes;
}

/// Every live face touching @p vertices.
std::vector<u32> FacesAround(const wem::Mesh& mesh, const std::vector<u32>& vertices) {
    std::vector<u32> faces;
    if (!mesh.hasConnectivity())
        return faces;
    const geom::Topology& topology = mesh.topology();
    for (const u32 v : vertices) {
        if (v >= topology.vertexCount() || topology.isDeleted(geom::VertexId(v)))
            continue;
        for (const geom::FaceId f : topology.vf(geom::VertexId(v)))
            if (f.valid() && !topology.isDeleted(f))
                faces.push_back(f.value());
    }
    return SortedUnique(std::move(faces));
}

} // namespace element_detail

namespace {

/// @p part's way out to @p pose and back (mesh_pose.h), from @p mesh's own
/// influences; nothing at rest. A matrix with nothing to undo -- a bone the
/// animation scales to a point -- is left out, and its vertex moves at rest.
void PosePart(MoveDrag::Part& part, const wem::Mesh& mesh, const ViewPose* pose) {
    if (!pose || pose->Rest())
        return;
    const std::vector<Matrix44f> skin = wem::skinning::VertexSkinMatrices(mesh, pose->skin);
    part.toPosed.reserve(part.vertices.size());
    part.toRest.reserve(part.vertices.size());
    for (const u32 v : part.vertices) {
        Matrix44f m = v < skin.size() ? skin[v] : Matrix44f::identity();
        const auto& d = m.data;
        const f32 det = d[0][0] * (d[1][1] * d[2][2] - d[1][2] * d[2][1]) -
                        d[0][1] * (d[1][0] * d[2][2] - d[1][2] * d[2][0]) +
                        d[0][2] * (d[1][0] * d[2][1] - d[1][1] * d[2][0]);
        if (!(std::abs(det) > 1e-9f))
            m = Matrix44f::identity();
        part.toPosed.push_back(m);
        part.toRest.push_back(Matrix44f::inverse(m));
    }
}

/// Whether @p delta is the identity, entry for entry.
bool Still(const Matrix44f& delta) {
    const Matrix44f one = Matrix44f::identity();
    for (usize r = 0; r < 4; ++r)
        for (usize c = 0; c < 4; ++c)
            if (delta.data[r][c] != one.data[r][c])
                return false;
    return true;
}

/// Where the view shows @p drag's primary: its base, posed where a pose is up.
void SeePrimary(MoveDrag& drag) {
    drag.primarySeen = drag.primaryBase;
    for (const MoveDrag::Part& part : drag.parts) {
        if (part.mesh != drag.primaryMesh || part.toPosed.empty())
            continue;
        for (usize i = 0; i < part.vertices.size(); ++i)
            if (part.vertices[i] == drag.primaryVertex) {
                drag.primarySeen = ::whiteout::transform_point(drag.primaryBase, part.toPosed[i]);
                return;
            }
    }
}

/// The custom normals of @p faces as they stand, a corner each: what a drag
/// turns from on every one of its frames.
std::vector<std::pair<u32, Vector3f>> HeldNormals(const wem::Mesh& mesh, const std::vector<u32>& faces) {
    std::vector<std::pair<u32, Vector3f>> held;
    const auto custom = mesh.attributes.get<const u8>(geom::names::kNormalCustom, geom::Domain::Halfedge);
    const auto normals = mesh.attributes.get<const Vector3f>(geom::names::kNormal, geom::Domain::Halfedge);
    if (custom.empty() || normals.empty() || !mesh.hasConnectivity())
        return held;
    const geom::Topology& topology = mesh.topology();
    for (const u32 f : faces) {
        if (f >= topology.faceCount() || topology.isDeleted(geom::FaceId(f)))
            continue;
        for (const geom::HalfedgeId h : topology.fh(geom::FaceId(f)))
            if (h.index() < custom.size() && custom[h.index()] != 0 && h.index() < normals.size())
                held.emplace_back(h.value(), normals[h.index()]);
    }
    return held;
}

/// @p around re-shaded where the points moved, as every frame of a move is.
/// A custom normal is not recomputed; it turns with its face: each of @p held
/// is put back as the drag found it and turned from @p base, where @p vertices
/// began, to where they are now.
void Reshade(wem::Mesh& mesh, const std::vector<u32>& around, const std::vector<u32>& vertices,
             const std::vector<Vector3f>& base, const std::vector<std::pair<u32, Vector3f>>& held) {
    if (!mesh.hasConnectivity())
        return;
    std::vector<geom::FaceId> faces;
    faces.reserve(around.size());
    for (const u32 f : around)
        faces.push_back(geom::FaceId(f));
    if (!held.empty()) {
        const std::span<Vector3f> normals = mesh.attributes.get<Vector3f>(geom::names::kNormal, geom::Domain::Halfedge);
        for (const auto& [h, normal] : held)
            if (h < normals.size())
                normals[h] = normal;
        const auto now = mesh.attributes.get<const Vector3f>(geom::names::kPosition, geom::Domain::Vertex);
        std::vector<Vector3f> before(now.begin(), now.end());
        for (usize i = 0; i < vertices.size() && i < base.size(); ++i)
            if (vertices[i] < before.size())
                before[vertices[i]] = base[i];
        geom::shading::TurnCustomNormals(mesh, faces, before);
    }
    geom::RecomputeNormals(mesh, faces, geom::ShadingAngle(mesh));
    if (mesh.attributes.has(geom::names::kTangent, geom::Domain::Halfedge))
        geom::RecomputeTangents(mesh, faces, 0);
}

/// @p part's corners split for a shape-keeping move (§4.5): the ones at points
/// whose every face moves whole, with their frames now, and the rest of the
/// points of its faces.
void PlanTurn(MoveDrag::Part& part, const wem::Mesh& mesh) {
    if (!mesh.hasConnectivity())
        return;
    const geom::Topology& topology = mesh.topology();
    std::vector<u8> moved(topology.vertexCount(), 0);
    for (const u32 v : part.vertices)
        if (v < moved.size())
            moved[v] = 1;
    const auto whole = [&](geom::FaceId f) {
        for (const geom::VertexId v : topology.fv(f))
            if (v.index() >= moved.size() || moved[v.index()] == 0)
                return false;
        return true;
    };
    std::vector<u8> interior(topology.vertexCount(), 0);
    for (const u32 v : part.vertices) {
        if (v >= interior.size() || interior[v] != 0)
            continue;
        bool any = false;
        bool all = true;
        for (const geom::HalfedgeId h : topology.voh(geom::VertexId(v))) {
            if (topology.isBoundary(h))
                continue;
            any = true;
            if (!whole(topology.face(h))) {
                all = false;
                break;
            }
        }
        interior[v] = any && all ? 1 : 0;
    }
    const auto normals = mesh.attributes.get<const Vector3f>(geom::names::kNormal, geom::Domain::Halfedge);
    const auto tangents = mesh.attributes.get<const Vector4f>(geom::names::kTangent, geom::Domain::Halfedge);
    std::vector<u8> seen(topology.vertexCount(), 0);
    for (const u32 v : part.vertices) {
        if (v >= interior.size() || interior[v] == 0 || seen[v] != 0)
            continue;
        seen[v] = 1;
        for (const geom::HalfedgeId h : topology.voh(geom::VertexId(v))) {
            if (topology.isBoundary(h))
                continue;
            part.turned.push_back(h.value());
            part.turnedNormals.push_back(h.index() < normals.size() ? normals[h.index()] : Vector3f{0, 0, 1});
            if (!tangents.empty())
                part.turnedTangents.push_back(h.index() < tangents.size() ? tangents[h.index()] : Vector4f{1, 0, 0, 1});
        }
    }
    for (const u32 f : part.faces) {
        if (f >= topology.faceCount() || topology.isDeleted(geom::FaceId(f)))
            continue;
        for (const geom::VertexId v : topology.fv(geom::FaceId(f)))
            if (v.index() < interior.size() && interior[v.index()] == 0 && seen[v.index()] == 0) {
                seen[v.index()] = 1;
                part.rim.push_back(v.value());
            }
    }
}

/// The scale of @p delta when it keeps every shape -- a rotation, with any
/// uniform scale -- which turns a face's frames as it turns the face. None
/// under a shear, a non-uniform scale or a mirror, whose frames a recompute
/// must find.
std::optional<f32> ShapeKeepingScale(const Matrix44f& delta) {
    const Vector3f rows[3] = {{delta.data[0][0], delta.data[0][1], delta.data[0][2]},
                              {delta.data[1][0], delta.data[1][1], delta.data[1][2]},
                              {delta.data[2][0], delta.data[2][1], delta.data[2][2]}};
    const f32 lengths[3] = {rows[0].length(), rows[1].length(), rows[2].length()};
    const f32 scale = (lengths[0] + lengths[1] + lengths[2]) / 3.0f;
    constexpr f32 kTolerance = 1e-5f;
    if (!(scale > 1e-12f))
        return std::nullopt;
    for (i32 a = 0; a < 3; ++a) {
        if (std::fabs(lengths[a] - scale) > kTolerance * scale)
            return std::nullopt;
        const Vector3f& u = rows[a];
        const Vector3f& w = rows[(a + 1) % 3];
        if (std::fabs(u.x * w.x + u.y * w.y + u.z * w.z) > kTolerance * scale * scale)
            return std::nullopt;
    }
    const Vector3f& r0 = rows[0];
    const Vector3f& r1 = rows[1];
    const Vector3f& r2 = rows[2];
    const f32 det = r0.x * (r1.y * r2.z - r1.z * r2.y) - r0.y * (r1.x * r2.z - r1.z * r2.x) +
                    r0.z * (r1.x * r2.y - r1.y * r2.x);
    if (!(det > 0.0f))
        return std::nullopt;
    return scale;
}

/// A shape-keeping move's re-shade (§4.5): the turned corners' frames from
/// `began`, turned by @p delta, and the rim shaded again as `Reshade` would.
void TurnFrames(wem::Mesh& mesh, const MoveDrag::Part& part, const Matrix44f& delta, f32 scale) {
    const std::span<Vector3f> normals = mesh.attributes.get<Vector3f>(geom::names::kNormal, geom::Domain::Halfedge);
    const std::span<Vector4f> tangents = mesh.attributes.get<Vector4f>(geom::names::kTangent, geom::Domain::Halfedge);
    // A tangent turns where a recompute would write one: on a mapped mesh.
    const bool mapped = mesh.attributes.has(geom::names::uv(0), geom::Domain::Halfedge);
    const f32 inverse = 1.0f / scale;
    const auto turn = [&](const Vector3f& v) {
        const Vector3f t = ::whiteout::transform_normal(v, delta);
        return Vector3f{t.x * inverse, t.y * inverse, t.z * inverse};
    };
    for (usize i = 0; i < part.turned.size(); ++i) {
        const u32 h = part.turned[i];
        if (h < normals.size() && i < part.turnedNormals.size())
            normals[h] = turn(part.turnedNormals[i]);
        if (mapped && h < tangents.size() && i < part.turnedTangents.size()) {
            const Vector4f& was = part.turnedTangents[i];
            const Vector3f axis = turn(Vector3f{was.x, was.y, was.z});
            tangents[h] = Vector4f{axis.x, axis.y, axis.z, was.w};
        }
    }
    if (part.rim.empty() || !mesh.hasConnectivity())
        return;
    std::vector<geom::VertexId> rim;
    rim.reserve(part.rim.size());
    for (const u32 v : part.rim)
        rim.push_back(geom::VertexId(v));
    geom::RecomputeNormalsAt(mesh, rim, geom::ShadingAngle(mesh));
    if (mesh.attributes.has(geom::names::kTangent, geom::Domain::Halfedge))
        geom::RecomputeTangentsAt(mesh, rim, 0);
}

} // namespace

namespace element_detail {

/// Every mesh of @p written back as it was: a refused command writes nothing.
void Restore(EditSession& session, const std::vector<MeshGeometryEdit::Change>& written) {
    wem::Model& model = ModelOf(session);
    for (const MeshGeometryEdit::Change& change : written)
        if (change.before && change.mesh < model.meshes.size())
            model.meshes[change.mesh] = *change.before;
}

/// A command's meshes captured and each one's view written on its first edit,
/// or nothing written and the refusal.
ToolRefusal CaptureAndWrite(const ElementScope& scope, const std::vector<u32>& meshes,
                            std::vector<MeshGeometryEdit::Change>& written) {
    for (const u32 m : meshes) {
        std::shared_ptr<const wem::Mesh> before = scope.session.CaptureMesh(m);
        const ToolRefusal refusal = WriteView(scope, m);
        if (refusal.Refused()) {
            Restore(scope.session, written);
            written.clear();
            return refusal;
        }
        wem::Mesh& wrote = ModelOf(scope.session).meshes[m];
        wrote.ensureConnectivity();
        // A first edit keeps what it wrote, for the commit to compare with.
        std::shared_ptr<const wem::Mesh> prepared =
            before && !geom::IsModelled(*before) ? std::make_shared<const wem::Mesh>(wrote) : nullptr;
        written.push_back({m, std::move(before), nullptr, std::move(prepared)});
    }
    return {};
}

} // namespace element_detail

ToolRefusal CaptureMeshes(const ElementScope& scope, const std::vector<u32>& meshes,
                          std::vector<MeshGeometryEdit::Change>& written) {
    return CaptureAndWrite(scope, meshes, written);
}

void RestoreMeshes(EditSession& session, const std::vector<MeshGeometryEdit::Change>& written) {
    Restore(session, written);
}

ToolRefusal AppliedOutcome(EditSession& session) {
    const LiveApplied& applied = session.State<LiveApplied>();
    if (applied.refused != wem::geom::ModelRefusal::None)
        return {.model = applied.refused};
    return {.unchanged = !applied.journalled};
}

namespace element_detail {

/// A press, journalled at once: the gesture opened and applied in one step,
/// so it is one entry with the same finish as a preview's Apply.
ToolRefusal Press(EditSession& session, LiveGesture gesture) {
    session.BeginLive(std::move(gesture), /*reshaped=*/true);
    session.ApplyLive();
    return AppliedOutcome(session);
}

} // namespace element_detail

namespace {

template <class T>
T ReadAt(std::span<const T> perCorner, std::span<const T> perVertex, geom::HalfedgeId h, u32 v, T fallback) {
    if (h.valid() && h.value() < perCorner.size())
        return perCorner[h.value()];
    if (v < perVertex.size())
        return perVertex[v];
    return fallback;
}

} // namespace

// ---- Refusals ------------------------------------------------------------------

const char* RefusalKey(wem::geom::ModelRefusal refusal) {
    using R = wem::geom::ModelRefusal;
    switch (refusal) {
    case R::None:
        return nullptr;
    case R::EmptySelection:
        return "edit.mesh.refused.empty_selection";
    case R::DifferentMeshes:
        return "edit.mesh.refused.different_meshes";
    case R::WouldPinch:
        return "edit.mesh.refused.would_pinch";
    case R::CrackNeedsWeld:
        return "edit.mesh.refused.crack_needs_weld";
    case R::NotAdjacent:
        return "edit.mesh.refused.not_adjacent";
    case R::BorderEdgeRemove:
        return "edit.mesh.refused.border_edge_remove";
    case R::BorderEdgeChamfer:
        return "edit.mesh.refused.border_edge_chamfer";
    case R::WouldRepeatVertex:
        return "edit.mesh.refused.would_repeat_vertex";
    case R::WouldDuplicateFace:
        return "edit.mesh.refused.would_duplicate_face";
    case R::WouldFold:
        return "edit.mesh.refused.would_fold";
    case R::CollapseIllegal:
        return "edit.mesh.refused.collapse_illegal";
    case R::TargetCollapseIllegal:
        return "edit.mesh.refused.target_collapse_illegal";
    case R::AllFaces:
        return "edit.mesh.refused.all_faces";
    case R::HingeNotOnBoundary:
        return "edit.mesh.refused.hinge_not_on_boundary";
    case R::ZeroAmount:
        return "edit.mesh.refused.zero_amount";
    case R::ConcaveTurn:
        return "edit.mesh.refused.concave_turn";
    case R::DiagonalOutside:
        return "edit.mesh.refused.diagonal_outside";
    case R::AdjacentCorners:
        return "edit.mesh.refused.adjacent_corners";
    case R::NotOneFace:
        return "edit.mesh.refused.not_one_face";
    case R::DiagonalExists:
        return "edit.mesh.refused.diagonal_exists";
    case R::CapTooShort:
        return "edit.mesh.refused.cap_too_short";
    case R::CrossesSection:
        return "edit.mesh.refused.crosses_section";
    case R::DissolveVertexIllegal:
        return "edit.mesh.refused.dissolve_vertex_illegal";
    case R::NothingToSlice:
        return "edit.mesh.refused.nothing_to_slice";
    case R::NoSourceSide:
        return "edit.mesh.refused.no_source_side";
    case R::WindingDisagrees:
        return "edit.mesh.refused.winding_disagrees";
    case R::LoopCountsDiffer:
        return "edit.mesh.refused.loop_counts_differ";
    case R::SameLoop:
        return "edit.mesh.refused.same_loop";
    case R::NotBuiltYet:
        return "edit.mesh.refused.not_built_yet";
    case R::NoPlane:
        return "edit.mesh.refused.no_plane";
    case R::PinnedBorders:
        return "edit.mesh.refused.pinned_borders";
    case R::NoConnectivity:
        return "edit.mesh.refused.no_connectivity";
    case R::InteriorEdges:
        return "edit.mesh.refused.interior_edges";
    case R::NeedsTwoRuns:
        return "edit.mesh.refused.needs_two_runs";
    case R::RunsCross:
        return "edit.mesh.refused.runs_cross";
    }
    return nullptr;
}

const char* RefusalKey(const ToolRefusal& refusal) {
    if (refusal.viewer == ViewerRefusal::MeshChanged)
        return "edit.mesh.refused.mesh_changed";
    if (refusal.viewer == ViewerRefusal::NeedsTwoPolygons)
        return "edit.mesh.refused.needs_two_polygons";
    if (refusal.viewer == ViewerRefusal::NeedsBorderEdges)
        return "edit.mesh.refused.needs_border_edges";
    if (refusal.viewer == ViewerRefusal::Posed)
        return "edit.mesh.refused.posed";
    if (refusal.viewer == ViewerRefusal::NoPlane)
        return "edit.mesh.refused.no_plane";
    if (refusal.viewer == ViewerRefusal::AlreadyFlat)
        return "edit.mesh.refused.already_flat";
    if (refusal.viewer == ViewerRefusal::AlreadyHard)
        return "edit.normals.refused.already_hard";
    if (refusal.viewer == ViewerRefusal::AlreadySoft)
        return "edit.normals.refused.already_soft";
    if (refusal.viewer == ViewerRefusal::InsetClosed)
        return "edit.mesh.refused.inset_closed";
    if (refusal.viewer == ViewerRefusal::NeedsTwoLoops)
        return "edit.mesh.refused.needs_two_loops";
    if (refusal.viewer == ViewerRefusal::NeedsSurface)
        return "edit.mesh.shape.surface_error";
    if (refusal.viewer == ViewerRefusal::NeedsSheet)
        return "edit.mesh.shape.sheet_error";
    if (refusal.viewer == ViewerRefusal::NeedsQuadStrip)
        return "edit.mesh.refused.quad_strip";
    return RefusalKey(refusal.model);
}

// ---- The meshes a command runs on -------------------------------------------------

std::vector<u32> SelectedMeshes(const ElementScope& scope, MeshLevel level) {
    std::vector<u32> meshes;
    if (level == MeshLevel::Mesh)
        return meshes;
    const ElementSelections& picks = scope.session.ElementPicks();
    for (u32 m = 0; m < scope.offered.size(); ++m) {
        const ElementSelection* selection = picks.Find(m);
        if (scope.offered[m] && scope.views.Of(m) && selection && !selection->At(level).Empty())
            meshes.push_back(m);
    }
    return meshes;
}

std::vector<u32> TopologyMeshes(const ElementScope& scope, MeshLevel level) {
    if (level != MeshLevel::Mesh)
        return SelectedMeshes(scope, level == MeshLevel::Polygon ? level : MeshLevel::Polygon);
    std::vector<u32> meshes;
    for (u32 m = 0; m < scope.offered.size(); ++m)
        if (scope.offered[m] && scope.views.Of(m))
            meshes.push_back(m);
    return meshes;
}

ToolRefusal WriteView(const ElementScope& scope, u32 mesh) {
    wem::Model& model = ModelOf(scope.session);
    if (mesh >= model.meshes.size())
        return {.model = wem::geom::ModelRefusal::EmptySelection};
    wem::Mesh& document = model.meshes[mesh];
    if (geom::IsModelled(document))
        return {};
    const PreparedMesh* view = scope.views.Of(mesh);
    if (!view || !view->copy)
        return {.viewer = ViewerRefusal::MeshChanged};
    // The prepare is deterministic, so the document mesh prepared now is the
    // view exactly, unless a key this design missed let the two part (§4.2).
    wem::Mesh prepared = document;
    geom::PrepareForModelling(prepared);
    if (!wem::SameReflected(prepared, *view->copy))
        return {.viewer = ViewerRefusal::MeshChanged};
    document = std::move(prepared);
    return {};
}

// ---- Move ------------------------------------------------------------------------

SelectionFrame FrameOfSelection(const ElementScope& scope, MeshLevel level, bool local) {
    SelectionFrame frame;
    // Kept for the radius: the centroid is not known until every mesh has been
    // walked, so the points it is measured from have to outlive the walk.
    std::vector<Vector3f> sampled;
    Vector3f sum{0, 0, 0};
    Vector3f normal{0, 0, 0};
    Vector3f longest{0, 0, 0};
    f32 longestLength = 0.0f;
    u32 points = 0;
    for (const u32 m : MovedMeshes(scope, level)) {
        const PreparedMesh& view = *scope.views.Of(m);
        const wem::Mesh& mesh = view.View(ModelOf(scope.session), m);
        const std::vector<u32> vertices = VerticesOf(scope, m, level);
        const std::vector<Vector3f>& at = view.cast.positions;
        // One sample per point, so a crease's twins do not count twice.
        std::vector<u32> seen;
        for (const u32 v : vertices) {
            const u32 p = view.points.pointOfVertex(v);
            if (v >= at.size() || std::find(seen.begin(), seen.end(), p) != seen.end())
                continue;
            seen.push_back(p);
            sum = sum + at[v];
            sampled.push_back(at[v]);
            ++points;
        }
        if (!local || !mesh.hasConnectivity())
            continue;
        const geom::Topology& topology = mesh.topology();
        for (const u32 f : FacesAround(mesh, vertices)) {
            // The face's Newell normal, area-weighted.
            Vector3f n{0, 0, 0};
            for (const geom::HalfedgeId h : topology.fh(geom::FaceId(f))) {
                const Vector3f& a = at[topology.from(h).value()];
                const Vector3f& b = at[topology.to(h).value()];
                n = n + Vector3f{(a.y - b.y) * (a.z + b.z), (a.z - b.z) * (a.x + b.x), (a.x - b.x) * (a.y + b.y)};
            }
            normal = normal + n;
        }
        for (u32 e = 0; e < topology.edgeCount(); ++e) {
            const geom::HalfedgeId h = geom::Topology::halfedge(geom::EdgeId(e), 0);
            if (topology.isDeleted(geom::EdgeId(e)))
                continue;
            const u32 a = topology.from(h).value(), b = topology.to(h).value();
            if (!std::binary_search(vertices.begin(), vertices.end(), a) ||
                !std::binary_search(vertices.begin(), vertices.end(), b))
                continue;
            const Vector3f d = at[b] - at[a];
            if (d.length() > longestLength) {
                longestLength = d.length();
                longest = d;
            }
        }
    }
    if (points == 0)
        return frame;
    frame.any = true;
    frame.origin = sum * (1.0f / static_cast<f32>(points));
    f32 reach = 0.0f;
    for (const Vector3f& p : sampled)
        reach += (p - frame.origin).length();
    frame.radius = reach / static_cast<f32>(sampled.size());
    if (!local || !(normal.length() > 1e-12f))
        return frame;
    const Vector3f z = normal.normalized();
    Vector3f x = longestLength > 0.0f ? longest : Vector3f{1, 0, 0};
    x = x - z * x.dot(z);
    if (!(x.length() > 1e-6f)) {
        x = Vector3f{0, 1, 0} - z * z.y;
        if (!(x.length() > 1e-6f))
            return frame;
    }
    x = x.normalized();
    frame.axis[0] = x;
    frame.axis[1] = cross(z, x);
    frame.axis[2] = z;
    return frame;
}

bool AlignToBone(const ElementScope& scope, MeshLevel level, SelectionFrame& frame) {
    const wem::Model& model = ModelOf(scope.session);
    std::vector<f32> pull(model.nodes.size(), 0.0f);
    for (const u32 m : MovedMeshes(scope, level)) {
        const PreparedMesh& view = *scope.views.Of(m);
        const wem::Mesh& mesh = view.View(model, m);
        const std::vector<u32> vertices = VerticesOf(scope, m, level);
        if (!mesh.skin.empty()) {
            for (const u32 v : vertices)
                if (v < mesh.skin.vertexCount())
                    for (const geom::Influence& influence : mesh.skin.forVertex(v))
                        if (influence.bone < pull.size())
                            pull[influence.bone] += influence.weight;
            continue;
        }
        // No skin: a rigid section binds every vertex of its faces to its node.
        const std::span<const u32> sectionOf =
            mesh.attributes.get<const u32>(geom::names::kSection, geom::Domain::Face);
        for (const u32 f : FacesAround(mesh, vertices)) {
            const u32 section = f < sectionOf.size() ? sectionOf[f] : 0u;
            if (section < mesh.sections.size() && mesh.sections[section].rigidNode &&
                *mesh.sections[section].rigidNode < pull.size())
                pull[*mesh.sections[section].rigidNode] += 1.0f;
        }
    }
    const auto most = std::max_element(pull.begin(), pull.end());
    if (most == pull.end() || !(*most > 0.0f))
        return false;
    const u32 bone = static_cast<u32>(most - pull.begin());
    Matrix44f bind = wem::ToMatrix(model.nodes.worldBind(bone));
    // Posed, the bone's frame is where the pose has it, as the view shows it
    // (POS-1): its bind carried by its skin matrix.
    if (scope.pose && !scope.pose->Rest() && bone < scope.pose->skin.size())
        bind = bind * scope.pose->skin[bone];
    for (i32 a = 0; a < 3; ++a) {
        const Vector3f axis{bind.data[a][0], bind.data[a][1], bind.data[a][2]};
        if (!(axis.length() > 1e-9f))
            return false;
        frame.axis[a] = axis.normalized();
    }
    return true;
}

namespace {

// Geometric points keep coincident UV copies together during deformation.
struct ShapeGraph {
    skinning::PointTable points;
    std::vector<std::vector<u32>> adjacent;
    std::vector<Vector3f> pos;
    std::vector<bool> border;

    explicit ShapeGraph(const wem::Mesh& mesh) : points(skinning::BuildPointTable(mesh)),
        adjacent(points.pointCount), pos(points.pointCount), border(points.pointCount) {
        const auto vertices = mesh.attributes.get<const Vector3f>(geom::names::kPosition, geom::Domain::Vertex);
        for (u32 p = 0; p < points.pointCount; ++p)
            pos[p] = vertices[points.membersOf(p).front()];
        const auto& top = mesh.topology();
        for (u32 e = 0; e < top.edgeCount(); ++e) {
            if (top.isDeleted(geom::EdgeId(e)))
                continue;
            const auto h = geom::Topology::halfedge(geom::EdgeId(e), 0);
            const auto a = points.pointOfVertex(top.from(h).value()), b = points.pointOfVertex(top.to(h).value());
            if (a == b)
                continue;
            adjacent[a].push_back(b);
            adjacent[b].push_back(a);
            if (top.isBoundary(geom::EdgeId(e)))
                border[a] = border[b] = true;
        }
        for (auto& row : adjacent)
            row = SortedUnique(std::move(row));
    }
};

/// What a move is weighed by: null and empty for one the whole selection takes
/// alike.
struct MoveWeights {
    std::shared_ptr<const SoftField> field;
    SoftWeights at;
    bool individual = false; ///< Each island of the selection turns about its own centre.
};

/// The meshes @p move takes: the @p selected ones, and any its reach is on.
std::vector<u32> ReachedMeshes(const std::vector<u32>& selected, const MoveWeights& move) {
    std::vector<u32> meshes = selected;
    if (move.field)
        for (const SoftField::Mesh& mesh : move.field->meshes)
            for (const u32 p : mesh.pointOf)
                if (move.at.weight[p] != 0.0f) {
                    meshes.push_back(mesh.mesh);
                    break;
                }
    return SortedUnique(std::move(meshes));
}

/// Every vertex @p move reaches past @p part's own, which are the selection's
/// and stay first for the primary snap point, and the share of each.
void AddReached(MoveDrag::Part& part, std::span<const Vector3f> positions, const MoveWeights& move,
                const Vector3f& origin) {
    if (!move.field || (move.at.reached == 0 && !move.individual))
        return;
    const auto mesh = std::find_if(move.field->meshes.begin(), move.field->meshes.end(),
                                   [&](const SoftField::Mesh& m) { return m.mesh == part.mesh; });
    if (mesh == move.field->meshes.end())
        return;
    std::vector<u8> selected(mesh->pointOf.size(), 0);
    for (const u32 v : part.vertices)
        if (v < selected.size())
            selected[v] = 1;
    for (u32 v = 0; v < selected.size() && v < positions.size(); ++v)
        if (!selected[v] && move.at.weight[mesh->pointOf[v]] != 0.0f) {
            part.vertices.push_back(v);
            part.base.push_back(positions[v]);
        }
    for (const u32 v : part.vertices) {
        const u32 p = v < mesh->pointOf.size() ? mesh->pointOf[v] : ~0u;
        part.influence.push_back(p < move.at.weight.size() ? move.at.weight[p] : 1.0f);
        if (!move.individual)
            continue;
        const u32 island = p < move.at.island.size() ? move.at.island[p] : ~0u;
        part.pivotOffset.push_back(island < move.field->centres.size() ? move.field->centres[island] - origin
                                                                       : Vector3f{0, 0, 0});
    }
}

/// Under Live Symmetry, @p part without the copies' points a soft influence
/// reached over a seam: they follow the source's.
void DropCopies(EditSession& session, MeshLevel level, MoveDrag::Part& part) {
    const geom::SymmetryLayout* layout = level == MeshLevel::Mesh ? nullptr : SymmetryLayoutOf(session, part.mesh);
    if (!layout)
        return;
    usize kept = 0;
    for (usize i = 0; i < part.vertices.size(); ++i) {
        if (part.vertices[i] >= layout->vertices)
            continue;
        part.vertices[kept] = part.vertices[i];
        part.base[kept] = part.base[i];
        if (i < part.influence.size())
            part.influence[kept] = part.influence[i];
        if (i < part.pivotOffset.size())
            part.pivotOffset[kept] = part.pivotOffset[i];
        ++kept;
    }
    part.vertices.resize(kept);
    part.base.resize(kept);
    part.influence.resize(std::min(kept, part.influence.size()));
    part.pivotOffset.resize(std::min(kept, part.pivotOffset.size()));
}

/// A clone's movers under Live Symmetry (`MoveDrag::Part::twins`): the copies'
/// taken out of @p part and paired with the source's by where they began.
void PairTwins(EditSession& session, const wem::Mesh& document, MoveDrag::Part& part) {
    const geom::SymmetryForm* form = SymmetryFormOf(session, part.mesh);
    if (!form)
        return;
    part.form = *form;
    const f32 tolerance = geom::CoincidenceTolerance(document);
    std::vector<u32> vertices;
    std::vector<Vector3f> base;
    std::vector<std::pair<u32, Vector3f>> copies; // the copy, and where its source began
    std::vector<u32> copyVertices;
    for (usize i = 0; i < part.vertices.size(); ++i) {
        const geom::SourcePlace source = geom::ToSource(*form, part.base[i], tolerance);
        if (source.copy != 0) {
            copies.emplace_back(source.copy, source.at);
            copyVertices.push_back(part.vertices[i]);
            continue;
        }
        vertices.push_back(part.vertices[i]);
        base.push_back(part.base[i]);
        part.seams.push_back(source.seams);
    }
    std::vector<u32> along(base.size());
    std::iota(along.begin(), along.end(), 0u);
    std::sort(along.begin(), along.end(), [&](u32 a, u32 b) { return base[a].x < base[b].x; });
    for (usize i = 0; i < copies.size(); ++i) {
        const Vector3f& at = copies[i].second;
        auto near = std::lower_bound(along.begin(), along.end(), at.x - tolerance,
                                     [&](u32 a, f32 x) { return base[a].x < x; });
        for (; near != along.end() && base[*near].x <= at.x + tolerance; ++near)
            if ((base[*near] - at).length() <= tolerance) {
                part.twins.push_back({copyVertices[i], *near, copies[i].first});
                break;
            }
    }
    part.vertices = std::move(vertices);
    part.base = std::move(base);
}

/// One frame of @p part's twins, after its own movers are written: a mover past
/// a side or on its seam is put on it, and each twin where its source's is.
void PlaceTwins(const MoveDrag::Part& part, std::span<Vector3f> positions) {
    for (usize i = 0; i < part.seams.size(); ++i) {
        Vector3f& at = positions[part.vertices[i]];
        at = geom::HeldPlace(*part.form, at, part.seams[i]);
    }
    for (const MoveDrag::Part::Twin& twin : part.twins)
        positions[twin.vertex] = geom::MirroredPlace(*part.form, twin.copy, positions[part.vertices[twin.of]]);
}

/// The clone of @p part picked at @p level: what @p plan selects of @p document,
/// less what is a copy's under Live Symmetry, which is drawn and not picked.
void PickClone(EditSession& session, MeshLevel level, const wem::Mesh& document, const geom::ModelPlan& plan,
               const MoveDrag::Part& part) {
    std::vector<u32> clones = level == MeshLevel::Polygon ? plan.selection.faces : plan.selection.edges;
    if (!part.twins.empty()) {
        std::set<u32> copies;
        for (const MoveDrag::Part::Twin& twin : part.twins)
            copies.insert(twin.vertex);
        const geom::Topology& topology = document.topology();
        const auto at = document.attributes.get<const Vector3f>(geom::names::kPosition, geom::Domain::Vertex);
        const f32 tolerance = geom::CoincidenceTolerance(document);
        std::erase_if(clones, [&](u32 id) {
            if (level != MeshLevel::Polygon) {
                const geom::HalfedgeId h = geom::Topology::halfedge(geom::EdgeId(id), 0);
                const u32 a = topology.from(h).value();
                const u32 b = topology.to(h).value();
                // A strip that slid ends on vertices the mesh had, too: those
                // are told by the side they stand on.
                return copies.contains(a) || copies.contains(b) ||
                       geom::ToSource(*part.form, (at[a] + at[b]) * 0.5f, tolerance).copy != 0;
            }
            for (const geom::VertexId v : topology.fv(geom::FaceId(id)))
                if (copies.contains(v.value()))
                    return true;
            return false;
        });
    }
    ElementSelection& selection = session.ElementPicksToChange().Of(part.mesh);
    selection.Clear();
    selection.At(level).SetAll(clones);
}

/// A clone's strip slid along the faces its concave corners meet, @p mesh's
/// movers standing where the drag has them. The mesh is made again from the
/// strip when a corner starts or stops sliding, or passes a vertex; between two
/// of those only places change.
void SlideCorners(EditSession& session, MeshLevel level, MoveDrag::Part& part, geom::ModelPlan& plan,
                  wem::Mesh& mesh, const std::vector<u32>& pinned) {
    if (!part.strip || !part.stripPlan)
        return;
    const auto at = std::as_const(mesh).attributes.get<const Vector3f>(geom::names::kPosition, geom::Domain::Vertex);
    const geom::StripSlides slides = geom::SlidesOf(*part.strip, *part.stripPlan, at, pinned);
    if (slides.shape != part.shape) {
        wem::Mesh next = *part.strip;
        const auto places = next.attributes.get<Vector3f>(geom::names::kPosition, geom::Domain::Vertex);
        std::copy(at.begin(), at.end(), places.begin());
        geom::ModelPlan made = *part.stripPlan;
        part.slid = geom::SlideStrip(next, made, slides);
        part.shape = slides.shape;
        mesh = std::move(next);
        plan = std::move(made);
        part.faces = FacesAround(mesh, part.vertices);
        PickClone(session, level, mesh, plan, part);
        session.NoteLiveReshape(part.mesh);
    }
    if (part.slid)
        geom::PlaceSlides(mesh, plan, slides);
}

/// @p mesh's part of a move, its @p selected vertices where they stand and
/// those @p move reaches: read on the document's mesh, before the first frame.
MoveDrag::Part PartOf(const ElementScope& scope, MeshLevel level, u32 m, const wem::Mesh& mesh,
                      const std::vector<u32>& selected, const MoveWeights& move, const Vector3f& origin) {
    const auto positions = mesh.attributes.get<const Vector3f>(geom::names::kPosition, geom::Domain::Vertex);
    MoveDrag::Part part;
    part.mesh = m;
    for (const u32 v : selected) {
        if (v >= positions.size())
            continue;
        part.vertices.push_back(v);
        part.base.push_back(positions[v]);
    }
    AddReached(part, positions, move, origin);
    DropCopies(scope.session, level, part);
    part.faces = FacesAround(mesh, part.vertices);
    part.held = HeldNormals(mesh, part.faces);
    PosePart(part, mesh, scope.pose);
    PlanTurn(part, mesh);
    return part;
}

/// A move's plan renumbers nothing; its finish keeps the rows of the faces it
/// bent valid (§5.3).
geom::ModelPlan PlanOf(const MoveDrag::Part& part) {
    geom::ModelPlan plan;
    plan.renumbers = false;
    plan.changedFaces = part.faces;
    return plan;
}

/// @p meshes the open move did not hold, captured and written as `BeginMove`'s
/// are and joined to its gesture, with an empty part each. One that cannot be
/// written is left out of the reach.
void JoinMove(const ElementScope& scope, LiveGesture& live, MoveDrag& drag, const std::vector<u32>& meshes) {
    for (const u32 m : meshes) {
        const auto at = std::lower_bound(live.captured.begin(), live.captured.end(), m,
                                         [](const MeshGeometryEdit::Change& c, u32 mesh) { return c.mesh < mesh; });
        if (at != live.captured.end() && at->mesh == m)
            continue;
        std::vector<MeshGeometryEdit::Change> written;
        if (CaptureAndWrite(scope, {m}, written).Refused())
            continue;
        const std::ptrdiff_t i = at - live.captured.begin();
        const bool first = written.front().prepared != nullptr;
        live.captured.insert(live.captured.begin() + i, std::move(written.front()));
        MoveDrag::Part part;
        part.mesh = m;
        live.plans.insert(live.plans.begin() + i, PlanOf(part));
        drag.parts.insert(drag.parts.begin() + i, std::move(part));
        if (first)
            scope.session.NoteLiveReshape(m);
        else
            scope.session.NoteLiveWrite(m);
    }
}

} // namespace

ToolRefusal BeginMove(const ElementScope& scope, MeshLevel level, MoveDrag& drag, u32 primaryMesh,
                      u32 primaryVertex) {
    return BeginMove(scope, level, drag, primaryMesh, primaryVertex, scope.session.State<SoftSelection>(),
                     scope.session.State<ShapeSettings>().individual);
}

ToolRefusal BeginMove(const ElementScope& scope, MeshLevel level, MoveDrag& drag, u32 primaryMesh,
                      u32 primaryVertex, const SoftSelection& soft, bool individual) {
    EditSession& session = scope.session;
    session.Settle();
    drag = {};
    const std::vector<u32> selected = MovedMeshes(scope, level);
    if (selected.empty())
        return {.model = wem::geom::ModelRefusal::EmptySelection};
    MoveWeights move;
    move.individual = individual && level != MeshLevel::Mesh;
    if (level != MeshLevel::Mesh && (individual || Reaches(soft))) {
        move.field = std::make_shared<const SoftField>(SoftFieldOf(scope, level, Reaches(soft) && soft.acrossMeshes));
        move.at = WeighSoft(*move.field, soft);
    }
    const std::vector<u32> meshes = ReachedMeshes(selected, move);
    // The points, in each view's numbering, read before anything is written:
    // a first edit's write is that numbering (§4.2).
    std::vector<std::vector<u32>> vertices;
    for (const u32 m : meshes)
        vertices.push_back(VerticesOf(scope, m, level));
    const Vector3f origin = move.individual ? FrameOfSelection(scope, level, false).origin : Vector3f{0, 0, 0};
    LiveGesture gesture;
    gesture.tool = LiveTool::Move;
    gesture.level = level;
    gesture.selectionBefore = session.ElementPicks();
    gesture.renumbers = false;
    gesture.planSelects = false;
    const ToolRefusal refusal = CaptureAndWrite(scope, meshes, gesture.captured);
    if (refusal.Refused())
        return refusal;
    wem::Model& model = ModelOf(session);
    for (usize i = 0; i < meshes.size(); ++i) {
        const wem::Mesh& mesh = model.meshes[meshes[i]];
        drag.parts.push_back(PartOf(scope, level, meshes[i], mesh, vertices[i], move, origin));
        gesture.plans.push_back(PlanOf(drag.parts.back()));
    }
    // Snap's primary: the one asked for, else the first point moved.
    for (const MoveDrag::Part& part : drag.parts) {
        const auto at = std::find(part.vertices.begin(), part.vertices.end(), primaryVertex);
        if (part.mesh == primaryMesh && at != part.vertices.end()) {
            drag.primaryMesh = part.mesh;
            drag.primaryVertex = primaryVertex;
            drag.primaryBase = part.base[static_cast<usize>(at - part.vertices.begin())];
        }
    }
    // Of a selected mesh: one only the soft reach is on may come before it.
    const auto first = std::find_if(drag.parts.begin(), drag.parts.end(), [&](const MoveDrag::Part& part) {
        return std::binary_search(selected.begin(), selected.end(), part.mesh);
    });
    if (drag.primaryMesh == wem::kInvalidIndex && first != drag.parts.end() && !first->vertices.empty()) {
        drag.primaryMesh = first->mesh;
        drag.primaryVertex = first->vertices.front();
        drag.primaryBase = first->base.front();
    }
    SeePrimary(drag);
    drag.field = std::move(move.field);
    session.BeginLive(std::move(gesture), /*reshaped=*/false);
    return {};
}

void ResizeInfluence(const ElementScope& scope, MoveDrag& drag, const Vector3f& origin) {
    EditSession& session = scope.session;
    LiveGesture* live = session.LiveToChange();
    if (!live || live->tool != LiveTool::Move || drag.kind != DragKind::Move || !drag.field ||
        live->plans.size() != drag.parts.size())
        return;
    // Everything back at its start first, what the new reach leaves out too.
    MoveTo(session, drag, Matrix44f::identity(), std::nullopt, session.ElementToolState().recomputeNormals);
    MoveWeights move{drag.field, WeighSoft(*drag.field, session.State<SoftSelection>()),
                     session.State<ShapeSettings>().individual};
    JoinMove(scope, *live, drag, ReachedMeshes({}, move));
    for (usize i = 0; i < drag.parts.size(); ++i) {
        const u32 m = drag.parts[i].mesh;
        drag.parts[i] = PartOf(scope, live->level, m, ModelOf(session).meshes[m], VerticesOf(scope, m, live->level),
                               move, origin);
        live->plans[i].changedFaces = drag.parts[i].faces;
    }
}

void MoveTo(EditSession& session, MoveDrag& drag, const Matrix44f& delta, const std::optional<Vector3f>& snapTo,
            bool reshade) {
    // An Undo or a settle that ended the move under a held button leaves its
    // drag nothing to write into: a frame after it would change the document
    // outside any entry (UND-2). The drag is let go, so no later move is its.
    LiveGesture* open = session.LiveToChange();
    if (!open || open->tool != LiveTool::Move) {
        drag = {};
        return;
    }
    wem::Model& model = ModelOf(session);
    drag.snapped = snapTo.has_value();
    for (usize p = 0; p < drag.parts.size(); ++p) {
        MoveDrag::Part& part = drag.parts[p];
        if (part.mesh >= model.meshes.size())
            continue;
        wem::Mesh& mesh = model.meshes[part.mesh];
        const std::span<Vector3f> positions = mesh.attributes.get<Vector3f>(geom::names::kPosition, geom::Domain::Vertex);
        // Under a pose the delta is the posed view's: each point goes out to
        // the pose through its own matrix, moves, and comes back to rest. A
        // still delta skips the trip, whose rounding would read as a move
        // (§5.3 rule 7).
        const bool posed =
            part.toPosed.size() == part.vertices.size() && part.toRest.size() == part.vertices.size();
        const bool still = Still(delta);
        std::vector<u32> landed; // the primary's members: a slide leaves them there
        for (usize i = 0; i < part.vertices.size(); ++i) {
            if (part.vertices[i] >= positions.size())
                continue;
            // The primary lands exactly: its point's members share its base,
            // since the prepare snapped a point to one position (§2.2).
            const bool primary = snapTo && part.mesh == drag.primaryMesh && part.base[i] == drag.primaryBase;
            if (primary) {
                positions[part.vertices[i]] =
                    posed ? ::whiteout::transform_point(*snapTo, part.toRest[i]) : *snapTo;
                landed.push_back(part.vertices[i]);
                for (const MoveDrag::Part::Twin& twin : part.twins)
                    if (twin.of == i)
                        landed.push_back(twin.vertex);
            } else if (!still && !part.influence.empty()) {
                const auto from = posed ? ::whiteout::transform_point(part.base[i], part.toPosed[i]) : part.base[i];
                const auto offset = part.pivotOffset.empty() ? Vector3f{0, 0, 0} : part.pivotOffset[i];
                const auto to = ::whiteout::transform_point(from - offset, delta) + offset;
                const auto blended = from + (to - from) * part.influence[i];
                positions[part.vertices[i]] = posed ? ::whiteout::transform_point(blended, part.toRest[i]) : blended;
            } else if (posed && !still)
                positions[part.vertices[i]] = ::whiteout::transform_point(
                    ::whiteout::transform_point(::whiteout::transform_point(part.base[i], part.toPosed[i]), delta),
                    part.toRest[i]);
            else
                positions[part.vertices[i]] = ::whiteout::transform_point(part.base[i], delta);
        }
        // Live Symmetry: the copies follow, and a seam's points stay on it.
        const geom::SymmetryLayout* layout = drag.kind == DragKind::Move && open->level != MeshLevel::Mesh
                                                 ? SymmetryLayoutOf(session, part.mesh)
                                                 : nullptr;
        const bool held = layout && geom::PlaceCopies(mesh, *layout);
        PlaceTwins(part, positions);
        if (p < open->plans.size())
            SlideCorners(session, open->level, part, open->plans[p], mesh, landed);
        if (reshade) {
            // A move that keeps every shape turns the frames it carries whole
            // and shades its rim; anything else, or a hand-set normal to keep,
            // shades every face it bent (§4.5).
            const std::optional<f32> scale = posed || snapTo || held || drag.kind != DragKind::Move ||
                                                     !part.held.empty() || !part.influence.empty()
                                                 ? std::nullopt
                                                 : ShapeKeepingScale(delta);
            if (scale)
                TurnFrames(mesh, part, delta, *scale);
            else
                Reshade(mesh, part.faces, part.vertices, part.base, part.held);
            if (drag.kind == DragKind::Clone && p < open->plans.size())
                geom::PreviewCreases(mesh, open->plans[p], open->creaseAngle);
            if (layout)
                geom::ShadeCopies(mesh, *layout);
        }
        session.NoteLiveWrite(part.mesh);
    }
}

/// Whether any point of @p drag stands anywhere but at its `began` position.
/// Bit for bit: an identity delta hands a position back unchanged, and a grid
/// snap that came back to zero lands on it exactly.
bool AnyMoved(EditSession& session, const MoveDrag& drag) {
    const wem::Model& model = ModelOf(session);
    for (const MoveDrag::Part& part : drag.parts) {
        if (part.mesh >= model.meshes.size())
            continue;
        const std::span<const Vector3f> positions =
            model.meshes[part.mesh].attributes.get<const Vector3f>(geom::names::kPosition, geom::Domain::Vertex);
        for (usize i = 0; i < part.vertices.size() && i < part.base.size(); ++i)
            if (part.vertices[i] < positions.size() && !(positions[part.vertices[i]] == part.base[i]))
                return true;
    }
    return false;
}

namespace {

/// Posed, two points meet where the view shows them, which is not where they
/// stand at rest: each moved point of @p part that the pose shows on a still
/// one takes that one's rest place, so the weld at rest finds them (WLD-7).
void MeetAsShown(wem::Mesh& mesh, const MoveDrag::Part& part, const ViewPose& pose) {
    const std::vector<Matrix44f> skin = wem::skinning::VertexSkinMatrices(mesh, pose.skin);
    const std::span<Vector3f> at = mesh.attributes.get<Vector3f>(geom::names::kPosition, geom::Domain::Vertex);
    const auto shown = [&](u32 v) { return v < skin.size() ? ::whiteout::transform_point(at[v], skin[v]) : at[v]; };
    std::vector<u8> moved(at.size(), 0);
    for (const u32 v : part.vertices)
        if (v < moved.size())
            moved[v] = 1;
    // The still points by their shown x, so each moved one looks at a window.
    std::vector<std::pair<f32, u32>> still;
    for (u32 v = 0; v < at.size(); ++v)
        if (!moved[v])
            still.emplace_back(shown(v).x, v);
    std::sort(still.begin(), still.end());
    const f32 reach = geom::CoincidenceTolerance(mesh);
    for (const u32 v : part.vertices) {
        if (v >= at.size())
            continue;
        const Vector3f p = shown(v);
        for (auto it = std::lower_bound(still.begin(), still.end(), std::pair<f32, u32>{p.x - reach, 0u});
             it != still.end() && it->first <= p.x + reach; ++it)
            if ((shown(it->second) - p).length() <= reach) {
                at[v] = at[it->second];
                break;
            }
    }
}

} // namespace

ToolRefusal EndMove(const ElementScope& scope, MoveDrag& drag, bool weld) {
    EditSession& session = scope.session;
    LiveGesture* gesture = session.LiveToChange();
    if (!gesture || gesture->tool != LiveTool::Move)
        return {};
    if (drag.kind != DragKind::Move) {
        // A clone the drag never took anywhere is taken back (§5.3 rule 7):
        // nothing journalled, and no zero-area walls left standing in the
        // mesh -- which `DropUnchanged` could not do for it, since the
        // topology DID change. And a clone never welds (rule 8): the weld
        // below replaces the gesture's plan, and this gesture's plan is the
        // tool itself.
        if (!AnyMoved(session, drag)) {
            session.CancelLive();
            drag = {};
            return {};
        }
        weld = false;
    }
    ToolRefusal refusal;
    if (weld) {
        wem::Model& model = ModelOf(session);
        // The moved selection where the drag left it, kept through the weld's
        // renumbering -- what landed on nothing as much as what welded (WLD-6).
        std::vector<SelectionPlaces> places(gesture->captured.size());
        bool welded = false;
        for (usize i = 0; i < drag.parts.size() && i < gesture->plans.size(); ++i) {
            const MoveDrag::Part& part = drag.parts[i];
            wem::Mesh& mesh = model.meshes[part.mesh];
            if (!mesh.hasConnectivity() && !mesh.ensureConnectivity().ok())
                continue;
            if (scope.pose && !scope.pose->Rest())
                MeetAsShown(mesh, part, *scope.pose);
            if (const ElementSelection* picks = session.ElementPicks().Find(part.mesh); picks && i < places.size())
                places[i] = PlacesOf(*picks, mesh);
            // Onto every point the drag did not move; one to one, within the
            // mesh's own coincidence (U5), so a crease the prepare kept apart
            // inside the selection survives the drag.
            geom::ElementSet sources;
            sources.vertices = SortedUnique(part.vertices);
            geom::ElementSet targets;
            const geom::SymmetryLayout* layout = SymmetryLayoutOf(session, part.mesh);
            for (u32 v = 0; v < (layout ? layout->vertices : mesh.vertexCount()); ++v)
                if (!std::binary_search(sources.vertices.begin(), sources.vertices.end(), v))
                    targets.vertices.push_back(v);
            wem::geom::ModelPlan plan =
                geom::PlanWeld(mesh, sources, targets, geom::CoincidenceTolerance(mesh));
            if (plan.refused()) {
                refusal.model = plan.refusal;
                continue;
            }
            if (plan.changed == 0)
                continue;
            // The move's bent faces keep valid rows too.
            plan.changedFaces.insert(plan.changedFaces.end(), gesture->plans[i].changedFaces.begin(),
                                     gesture->plans[i].changedFaces.end());
            plan.changedFaces = SortedUnique(std::move(plan.changedFaces));
            gesture->plans[i] = std::move(plan);
            gesture->renumbers = true;
            welded = true;
        }
        if (welded)
            gesture->places = std::move(places);
    }
    session.ApplyLive();
    drag = {};
    return refusal;
}

// ---- The Control Gizmo -------------------------------------------------------------

namespace {

/// @p divisions as the lattice's points: one more than cells along each axis.
void PointsOf(const u32 (&divisions)[3], u32 (&points)[3]) {
    for (u32 a = 0; a < 3; ++a)
        points[a] = std::clamp(divisions[a], 1u, geom::kMaxLatticePoints - 1) + 1;
}

/// @p drag's lattice fitted round every base, and each base placed in it.
void FitAround(LatticeDrag& drag, const Vector3f (&axes)[3], const u32 (&divisions)[3]) {
    std::vector<Vector3f> all;
    for (const LatticeDrag::Part& part : drag.parts)
        all.insert(all.end(), part.base.begin(), part.base.end());
    u32 points[3];
    PointsOf(divisions, points);
    drag.lattice = geom::FitLattice(all, axes, points);
    for (LatticeDrag::Part& part : drag.parts) {
        part.coordinates.resize(part.base.size());
        for (usize i = 0; i < part.base.size(); ++i)
            part.coordinates[i] = geom::LatticeCoordinates(drag.lattice, part.base[i]);
    }
}

} // namespace

ToolRefusal BeginLattice(const ElementScope& scope, MeshLevel level, LatticeDrag& drag, const Vector3f (&axes)[3],
                         const u32 (&divisions)[3]) {
    EditSession& session = scope.session;
    session.Settle();
    drag = {};
    if (level != MeshLevel::Mesh && level != MeshLevel::Polygon)
        return {.model = wem::geom::ModelRefusal::EmptySelection};
    const std::vector<u32> meshes = MovedMeshes(scope, level);
    if (meshes.empty())
        return {.model = wem::geom::ModelRefusal::EmptySelection};
    // The points in each view's numbering, read before a first edit writes the
    // view over the document's mesh, as a move reads them (§4.2).
    std::vector<std::vector<u32>> vertices;
    for (const u32 m : meshes)
        vertices.push_back(VerticesOf(scope, m, level));
    LiveGesture gesture;
    gesture.tool = LiveTool::Lattice;
    gesture.level = level;
    gesture.selectionBefore = session.ElementPicks();
    gesture.renumbers = false;
    gesture.planSelects = false;
    const ToolRefusal refusal = CaptureAndWrite(scope, meshes, gesture.captured);
    if (refusal.Refused())
        return refusal;
    wem::Model& model = ModelOf(session);
    for (usize i = 0; i < meshes.size(); ++i) {
        const wem::Mesh& mesh = model.meshes[meshes[i]];
        const std::span<const Vector3f> positions =
            mesh.attributes.get<const Vector3f>(geom::names::kPosition, geom::Domain::Vertex);
        LatticeDrag::Part part;
        part.mesh = meshes[i];
        for (const u32 v : vertices[i]) {
            if (v >= positions.size())
                continue;
            part.vertices.push_back(v);
            part.base.push_back(positions[v]);
        }
        part.faces = FacesAround(mesh, part.vertices);
        part.held = HeldNormals(mesh, part.faces);
        // Nothing renumbers, and the finish keeps the bent faces' rows valid.
        wem::geom::ModelPlan plan;
        plan.renumbers = false;
        plan.changedFaces = part.faces;
        gesture.plans.push_back(std::move(plan));
        drag.parts.push_back(std::move(part));
    }
    FitAround(drag, axes, divisions);
    session.BeginLive(std::move(gesture), /*reshaped=*/false);
    return {};
}

void DeformLattice(EditSession& session, const LatticeDrag& drag, bool reshade) {
    wem::Model& model = ModelOf(session);
    std::vector<Vector3f> placed;
    for (const LatticeDrag::Part& part : drag.parts) {
        if (part.mesh >= model.meshes.size())
            continue;
        wem::Mesh& mesh = model.meshes[part.mesh];
        const std::span<Vector3f> positions = mesh.attributes.get<Vector3f>(geom::names::kPosition, geom::Domain::Vertex);
        placed.resize(part.base.size());
        geom::DeformByLattice(drag.lattice, part.base, part.coordinates, placed);
        for (usize i = 0; i < part.vertices.size(); ++i)
            if (part.vertices[i] < positions.size())
                positions[part.vertices[i]] = placed[i];
        const geom::SymmetryLayout* layout = SymmetryLayoutOf(session, part.mesh);
        if (layout)
            geom::PlaceCopies(mesh, *layout);
        if (reshade)
            Reshade(mesh, part.faces, part.vertices, part.base, part.held);
        if (reshade && layout)
            geom::ShadeCopies(mesh, *layout);
        session.NoteLiveWrite(part.mesh);
    }
}

void RefitLattice(EditSession& session, LatticeDrag& drag, const u32 (&divisions)[3], bool reshade) {
    const Vector3f axes[3] = {drag.lattice.axis[0], drag.lattice.axis[1], drag.lattice.axis[2]};
    FitAround(drag, axes, divisions);
    DeformLattice(session, drag, reshade);
}

// ---- Presses ---------------------------------------------------------------------

std::vector<Vector3f> SelectedPointPositions(const ElementScope& scope, MeshLevel level) {
    std::vector<Vector3f> out;
    for (const u32 m : SelectedMeshes(scope, level)) {
        const PreparedMesh& view = *scope.views.Of(m);
        const std::vector<u32> vertices = VerticesOf(scope, m, level);
        std::vector<u32> seen;
        for (const u32 v : vertices) {
            const u32 p = view.points.pointOfVertex(v);
            if (v >= view.cast.positions.size() || std::find(seen.begin(), seen.end(), p) != seen.end())
                continue;
            seen.push_back(p);
            out.push_back(view.cast.positions[v]);
        }
    }
    return out;
}

WeldCount CountWeld(const ElementScope& scope, MeshLevel level, f32 threshold) {
    WeldCount count;
    count.used = threshold;
    for (const u32 m : SelectedMeshes(scope, level)) {
        const PreparedMesh& view = *scope.views.Of(m);
        const wem::Mesh& mesh = view.View(ModelOf(scope.session), m);
        // Zero is the mesh's own default, exactly as `RunWeld` resolves it, so
        // the number the ring shows is the number the press would make.
        const f32 limit = threshold > 0.0f ? threshold : geom::DefaultWeldThreshold(mesh);
        count.used = limit;
        std::vector<Vector3f> at;
        std::vector<u32> seen;
        for (const u32 v : VerticesOf(scope, m, level)) {
            const u32 p = view.points.pointOfVertex(v);
            if (v >= view.cast.positions.size() || std::find(seen.begin(), seen.end(), p) != seen.end())
                continue;
            seen.push_back(p);
            at.push_back(view.cast.positions[v]);
        }
        count.of += static_cast<u32>(at.size());
        // A selection large enough for the pairwise walk to be felt per frame
        // is counted as nothing rather than stalling the view: the ring still
        // draws, and Apply still welds.
        constexpr usize kTooMany = 3000;
        if (at.size() > kTooMany) {
            count.capped = true;
            continue;
        }
        // Union-find over the pairs within the limit: what Weld merges is a
        // cluster, not a pair, and counting pairs would say 2 where 5 points
        // become 1.
        std::vector<u32> parent(at.size());
        for (u32 i = 0; i < parent.size(); ++i)
            parent[i] = i;
        const auto find = [&](u32 i) {
            while (parent[i] != i) {
                parent[i] = parent[parent[i]];
                i = parent[i];
            }
            return i;
        };
        const f32 square = limit * limit;
        for (u32 i = 0; i < at.size(); ++i)
            for (u32 j = i + 1; j < at.size(); ++j)
                if ((at[i] - at[j]).length_squared() <= square) {
                    const u32 a = find(i);
                    const u32 b = find(j);
                    if (a != b)
                        parent[a] = b;
                }
        std::vector<u32> size(at.size(), 0);
        for (u32 i = 0; i < at.size(); ++i)
            ++size[find(i)];
        for (u32 i = 0; i < at.size(); ++i)
            if (parent[i] == i && size[i] > 1) {
                count.merging += size[i];
                ++count.into;
            }
    }
    return count;
}

ToolRefusal RunWeld(const ElementScope& scope, MeshLevel level, f32 threshold) {
    EditSession& session = scope.session;
    session.Settle();
    const std::vector<u32> meshes = SelectedMeshes(scope, level);
    if (meshes.empty())
        return {.model = wem::geom::ModelRefusal::EmptySelection};
    std::vector<std::vector<u32>> vertices;
    for (const u32 m : meshes)
        vertices.push_back(VerticesOf(scope, m, level));
    LiveGesture gesture;
    gesture.level = level;
    gesture.selectionBefore = session.ElementPicks();
    const ToolRefusal refusal = CaptureAndWrite(scope, meshes, gesture.captured);
    if (refusal.Refused())
        return refusal;
    wem::Model& model = ModelOf(session);
    Tally tally;
    for (usize i = 0; i < gesture.captured.size();) {
        const u32 m = gesture.captured[i].mesh;
        wem::Mesh& mesh = model.meshes[m];
        geom::ElementSet selection;
        selection.vertices = vertices[std::find(meshes.begin(), meshes.end(), m) - meshes.begin()];
        const f32 reach = threshold > 0.0f ? threshold : geom::DefaultWeldThreshold(mesh);
        wem::geom::ModelPlan plan = PlanWithTwins(
            session, m, mesh, selection, Twins::AtSeam, [&](wem::Mesh& target, const geom::ElementSet& set) {
                return geom::PlanWeld(target, skinning::BuildPointTable(target), set, reach);
            });
        if (plan.refused()) {
            tally.Leave(session, gesture.captured, i, plan.refusal);
            continue;
        }
        tally.Done(plan);
        gesture.plans.push_back(std::move(plan));
        ++i;
    }
    if (gesture.plans.empty())
        return {.model = tally.first};
    return tally.With(Press(session, std::move(gesture)));
}

wem::geom::ModelPlan PlanPointWeld(wem::Mesh& mesh, const wem::skinning::PointTable& points,
                                   u32 from, u32 onto) {
    auto plan = geom::PlanTargetWeld(mesh, points, geom::VertexId(from), geom::VertexId(onto));
    if (!plan.refused() || from == onto)
        return plan;
    // As for centre collapse, split opposite corners before merging, atomically.
    auto trial = mesh;
    geom::ElementSet pair;
    pair.vertices = {from, onto};
    const auto split = geom::PlanConnectVertices(trial, points, pair);
    if (split.refused() || !split.changed)
        return plan;
    auto merged = geom::PlanTargetWeld(trial, skinning::BuildPointTable(trial),
                                       geom::VertexId(from), geom::VertexId(onto));
    if (!merged.refused() && merged.changed)
        mesh = std::move(trial);
    return merged;
}

ToolRefusal RunTargetWeld(const ElementScope& scope, MeshLevel level, u32 mesh, u32 source, u32 target) {
    EditSession& session = scope.session;
    session.Settle();
    const PreparedMesh* view = scope.views.Of(mesh);
    if (!view || (level != MeshLevel::Vertex && level != MeshLevel::Border))
        return {.model = wem::geom::ModelRefusal::EmptySelection};
    // The clicks name points (Vertex) or edges (Border) of the view.
    u32 from = source, onto = target;
    if (level == MeshLevel::Vertex) {
        if (source >= view->points.pointCount || target >= view->points.pointCount)
            return {.model = wem::geom::ModelRefusal::EmptySelection};
        from = view->points.membersOf(source).front();
        onto = view->points.membersOf(target).front();
    }
    LiveGesture gesture;
    gesture.level = level;
    gesture.selectionBefore = session.ElementPicks();
    const ToolRefusal refusal = CaptureAndWrite(scope, {mesh}, gesture.captured);
    if (refusal.Refused())
        return refusal;
    wem::Mesh& document = ModelOf(session).meshes[mesh];
    const skinning::PointTable points = skinning::BuildPointTable(document);
    wem::geom::ModelPlan plan =
        level == MeshLevel::Vertex
            ? PlanPointWeld(document, points, from, onto)
            : geom::PlanTargetWeldEdges(document, geom::EdgeId(from), geom::EdgeId(onto));
    if (plan.refused()) {
        Restore(session, gesture.captured);
        return {.model = plan.refusal};
    }
    gesture.plans.push_back(std::move(plan));
    return Press(session, std::move(gesture));
}

// ---- To Quads ----------------------------------------------------------------------

wem::geom::JoinTrianglesParams JoinParamsOf(const ElementTools& tools) {
    wem::geom::JoinTrianglesParams params;
    params.faceAngle = tools.joinFaceAngle * kDegrees;
    params.shapeAngle = tools.joinShapeAngle * kDegrees;
    params.delimitFlagged = tools.joinFlagged;
    return params;
}

namespace {

/// The faces a Topology tool runs over in @p mesh: at the Mesh level all of
/// @p view's, else the selected polygons.
geom::ElementSet JoinFaces(const ElementSelections& picks, u32 mesh, MeshLevel level, const wem::Mesh& view) {
    geom::ElementSet faces;
    if (level == MeshLevel::Mesh) {
        if (!view.hasConnectivity())
            return faces;
        const geom::Topology& topology = view.topology();
        for (u32 f = 0; f < topology.faceCount(); ++f)
            if (!topology.isDeleted(geom::FaceId(f)))
                faces.faces.push_back(f);
        return faces;
    }
    if (const ElementSelection* selection = picks.Find(mesh))
        faces.faces = selection->polygons.Items();
    return faces;
}

u32 TrianglesAmong(const wem::Mesh& mesh, const std::vector<u32>& faces) {
    u32 triangles = 0;
    const geom::Topology& topology = mesh.topology();
    for (const u32 f : faces)
        if (f < topology.faceCount() && !topology.isDeleted(geom::FaceId(f)) &&
            topology.valence(geom::FaceId(f)) == 3)
            ++triangles;
    return triangles;
}

/// @p mesh joined over @p faces and finished, or the refusal; the level's
/// selection of it becomes the joined faces.
ToolRefusal JoinOne(EditSession& session, u32 mesh, wem::Mesh& document, const geom::ElementSet& faces,
                    const wem::geom::JoinTrianglesParams& params, wem::geom::ModelPlan& plan) {
    if (!document.hasConnectivity() && !document.ensureConnectivity().ok())
        return {.model = wem::geom::ModelRefusal::NoConnectivity};
    const std::optional<geom::SymmetryLayout> layout = SymmetryIn(session, mesh, document);
    plan = geom::PlanJoinTriangles(document, layout ? geom::WithCopies(document, *layout, faces) : faces, params);
    if (plan.refused())
        return {.model = plan.refusal};
    // Nothing joined: the mesh and its selection stand as they were, so an
    // Apply that journals nothing has nothing to give back (JQ-1).
    if (plan.changed == 0)
        return {};
    // Finished now: the preview shows the final mesh (`LiveGesture::finished`).
    geom::FinishTool(document, plan);
    ElementSelection& selection = session.ElementPicksToChange().Of(mesh);
    selection.Clear();
    selection.polygons.SetAll(SortedUnique(plan.selection.faces));
    return {};
}

} // namespace

CountInput TakeCountInput(const ElementScope& scope, MeshLevel level) {
    CountInput input;
    const wem::Model& model = ModelOf(scope.session);
    for (const u32 m : TopologyMeshes(scope, level)) {
        const PreparedMesh& view = *scope.views.Of(m);
        wem::Mesh copy = view.View(model, m);
        if (!copy.hasConnectivity() && !copy.ensureConnectivity().ok())
            continue;
        geom::ElementSet faces = JoinFaces(scope.session.ElementPicks(), m, level, copy);
        input.meshes.push_back({m, std::move(copy), std::move(faces)});
    }
    return input;
}

JoinCount CountToQuads(CountInput input, const wem::geom::JoinTrianglesParams& params) {
    JoinCount count;
    for (CountInput::Mesh& mesh : input.meshes) {
        count.of += TrianglesAmong(mesh.copy, mesh.faces.faces);
        wem::geom::ModelPlan plan = geom::PlanJoinTriangles(mesh.copy, mesh.faces, params);
        if (!plan.refused()) {
            count.joined += plan.changed * 2; // two triangles per quad
            // And WHICH edges it joined over, in the copy's numbering -- which is
            // the view's, since the copy is the view (UX §7.5).
            if (!plan.dissolvedEdges.empty())
                count.going.push_back({mesh.mesh, std::move(plan.dissolvedEdges)});
        }
    }
    return count;
}

JoinCount CountToQuads(const ElementScope& scope, MeshLevel level, const wem::geom::JoinTrianglesParams& params) {
    return CountToQuads(TakeCountInput(scope, level), params);
}

ToolRefusal BeginToQuads(const ElementScope& scope, MeshLevel level, const wem::geom::JoinTrianglesParams& params) {
    EditSession& session = scope.session;
    wem::Model& model = ModelOf(session);
    // A parameter moved under an open join: re-planned from the captured
    // meshes and the selection it started from, and rebuilt once (§5.4).
    if (LiveGesture* open = session.LiveToChange(); open && open->tool == LiveTool::ToQuads) {
        for (usize i = 0; i < open->captured.size(); ++i) {
            const u32 m = open->captured[i].mesh;
            wem::Mesh& document = model.meshes[m];
            document = *open->captured[i].before;
            if (!geom::IsModelled(document))
                geom::PrepareForModelling(document);
            document.ensureConnectivity();
            const ToolRefusal refusal = JoinOne(session, m, document,
                                                JoinFaces(open->selectionBefore, m, open->level, document), params,
                                                open->plans[i]);
            if (refusal.Refused()) {
                session.CancelLive();
                return refusal;
            }
            session.NoteLiveReshape(m);
        }
        return {};
    }
    session.Settle();
    if (level != MeshLevel::Polygon && level != MeshLevel::Mesh)
        return {.model = wem::geom::ModelRefusal::EmptySelection};
    const std::vector<u32> meshes = TopologyMeshes(scope, level);
    if (meshes.empty())
        return {.model = wem::geom::ModelRefusal::EmptySelection};
    LiveGesture gesture;
    gesture.tool = LiveTool::ToQuads;
    gesture.level = level;
    gesture.selectionBefore = session.ElementPicks();
    gesture.finished = true;
    gesture.planSelects = false; // the joined faces are selected already
    const ToolRefusal written = CaptureAndWrite(scope, meshes, gesture.captured);
    if (written.Refused())
        return written;
    for (const MeshGeometryEdit::Change& change : gesture.captured) {
        wem::geom::ModelPlan plan;
        wem::Mesh& document = model.meshes[change.mesh];
        const ToolRefusal refusal = JoinOne(session, change.mesh, document,
                                            JoinFaces(gesture.selectionBefore, change.mesh, level, document), params,
                                            plan);
        if (refusal.Refused()) {
            Restore(session, gesture.captured);
            session.ElementPicksToChange() = gesture.selectionBefore;
            return refusal;
        }
        gesture.plans.push_back(std::move(plan));
    }
    session.BeginLive(std::move(gesture), /*reshaped=*/true);
    return {};
}

// ---- Extrude, Border Extrude and Inset --------------------------------------------------

namespace element_detail {

/// The level's own selection of @p mesh, as the library's set.
geom::ElementSet SelectionSetOf(const ElementSelections& picks, u32 mesh, MeshLevel level) {
    geom::ElementSet out;
    const ElementSelection* selection = picks.Find(mesh);
    if (!selection)
        return out;
    if (level == MeshLevel::Vertex)
        out.vertices = selection->vertices.Items();
    else if (level == MeshLevel::Polygon)
        out.faces = selection->polygons.Items();
    else
        out.edges = selection->At(level).Items();
    return out;
}

} // namespace element_detail

namespace {

/// Whether every edge @p level has selected, in every mesh, is a border edge.
///
/// The view's cast already answers this per edge -- it is what lights a border
/// under the pointer -- so the check costs a lookup and no rebuilt topology. An
/// edge the cast cannot speak for (a view with no connectivity, or an id past
/// its end) counts as not a border: nothing here may assume a free side it has
/// not seen.
bool EveryEdgeIsBorder(const ElementScope& scope, MeshLevel level) {
    for (const u32 m : SelectedMeshes(scope, level)) {
        const std::vector<u8>& border = scope.views.Of(m)->cast.edgeBorder;
        for (const u32 e : SelectionSetOf(scope.session.ElementPicks(), m, level).edges)
            if (e >= border.size() || border[e] == 0)
                return false;
    }
    return true;
}

/// A tool with an amount, opened as a preview over the meshes with a selection
/// at @p level (§5.4 step 1), or re-planned when one of the same tool is
/// already open (step 3). A refusal writes nothing and cancels neither.
/// @p plan is handed the mesh, its index and the level's selection of it, which
/// is with its twins under Live Symmetry.
template <class Plan>
ToolRefusal OpenAmountTool(const ElementScope& scope, MeshLevel level, LiveTool tool, Plan&& plan,
                           Twins twins = Twins::Both) {
    EditSession& session = scope.session;
    wem::Model& model = ModelOf(session);
    const auto planned = [&](wem::Mesh& document, u32 mesh, const ElementSelections& picks) {
        return PlanWithTwins(session, mesh, document, SelectionSetOf(picks, mesh, level), twins,
                             [&](wem::Mesh& target, const geom::ElementSet& set) { return plan(target, mesh, set); });
    };
    if (LiveGesture* open = session.LiveToChange(); open && open->tool == tool) {
        // Planned over the captured meshes; a refusal puts back what the
        // preview showed, and the preview stays open at its amount (AMT-1).
        const f32 amount = open->amount;
        std::vector<wem::Mesh> shown;
        std::vector<wem::geom::ModelPlan> plans;
        for (const MeshGeometryEdit::Change& change : open->captured) {
            wem::Mesh& document = model.meshes[change.mesh];
            shown.push_back(document);
            document = *change.before;
            if (!geom::IsModelled(document))
                geom::PrepareForModelling(document);
            document.ensureConnectivity();
            wem::geom::ModelPlan made = planned(document, change.mesh, open->selectionBefore);
            if (made.refused()) {
                for (usize i = 0; i < shown.size(); ++i)
                    model.meshes[open->captured[i].mesh] = std::move(shown[i]);
                return {.model = made.refusal};
            }
            plans.push_back(std::move(made));
        }
        open->plans = std::move(plans);
        for (const MeshGeometryEdit::Change& change : open->captured)
            session.NoteLiveReshape(change.mesh);
        SetLiveAmount(session, amount);
        return {};
    }
    session.Settle();
    const std::vector<u32> meshes = SelectedMeshes(scope, level);
    if (meshes.empty())
        return {.model = wem::geom::ModelRefusal::EmptySelection};
    LiveGesture gesture;
    gesture.tool = tool;
    gesture.level = level;
    gesture.selectionBefore = session.ElementPicks();
    const ToolRefusal written = CaptureAndWrite(scope, meshes, gesture.captured);
    if (written.Refused())
        return written;
    Tally tally;
    for (usize i = 0; i < gesture.captured.size();) {
        const u32 mesh = gesture.captured[i].mesh;
        wem::geom::ModelPlan made = planned(model.meshes[mesh], mesh, gesture.selectionBefore);
        if (made.refused()) {
            tally.Leave(session, gesture.captured, i, made.refusal);
            continue;
        }
        tally.Done(made);
        gesture.plans.push_back(std::move(made));
        ++i;
    }
    if (gesture.plans.empty()) {
        session.ElementPicksToChange() = gesture.selectionBefore;
        return {.model = tally.first};
    }
    session.BeginLive(std::move(gesture), /*reshaped=*/true);
    return tally.said;
}

} // namespace

wem::geom::ExtrudeType ExtrudeTypeOf(const ElementTools& tools) {
    return tools.extrudeType == ExtrudeKind::LocalNormal ? wem::geom::ExtrudeType::LocalNormal
           : tools.extrudeType == ExtrudeKind::ByPolygon ? wem::geom::ExtrudeType::ByPolygon
                                                         : wem::geom::ExtrudeType::Group;
}

wem::geom::InsetType InsetTypeOf(const ElementTools& tools) {
    return tools.insetType == InsetKind::ByPolygon ? wem::geom::InsetType::ByPolygon
                                                   : wem::geom::InsetType::Group;
}

/// The direction an Extrude's aim stands for (0 its own normals, 1-3 an axis, 4
/// the picked one), zero for its own.
static Vector3f AimDirection(u32 aim, const Vector3f& picked) {
    const Vector3f kAxes[] = {{1.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f}, {0.0f, 0.0f, 1.0f}};
    return aim >= 1 && aim <= 3 ? kAxes[aim - 1] : aim == 4 ? picked : Vector3f{0.0f, 0.0f, 0.0f};
}

wem::geom::ExtrudeParams ExtrudeParamsOf(const ElementTools& tools) {
    wem::geom::ExtrudeParams params;
    params.type = ExtrudeTypeOf(tools);
    params.segments = std::clamp(tools.extrudeSegments, 1u, 64u);
    params.taper = tools.extrudeTaper;
    params.twist = tools.extrudeTwist;
    params.bend = tools.extrudeBend;
    params.bendToward = tools.extrudeBendToward;
    params.direction = AimDirection(tools.extrudeAim, tools.extrudePicked);
    params.evenThickness = tools.extrudeEven;
    params.wallUv = static_cast<wem::geom::WallUv>(std::min(tools.extrudeWallUv, 4u));
    params.projectAxis = std::min(tools.extrudeProjectAxis, 2u);
    return params;
}

wem::geom::EdgeExtrudeParams EdgeExtrudeParamsOf(const ElementTools& tools) {
    wem::geom::EdgeExtrudeParams params;
    params.type = static_cast<wem::geom::EdgeExtrudeType>(std::min(tools.edgeType, 2u));
    params.segments = std::clamp(tools.edgeSegments, 1u, 64u);
    params.direction = AimDirection(tools.edgeAim, tools.edgePicked);
    params.angle = tools.edgeAim == 0 ? tools.edgeAngle : 0.0f;
    params.curl = tools.edgeCurl;
    params.taper = tools.edgeTaper;
    params.twist = tools.edgeTwist;
    params.bend = tools.edgeBend;
    params.bendToward = tools.edgeBendToward;
    params.evenWidth = tools.edgeEven;
    params.levelEnd = tools.edgeLevel;
    params.end = static_cast<wem::geom::EdgeExtrudeEnd>(std::min(tools.edgeEnd, 2u));
    params.wallUv = static_cast<wem::geom::WallUv>(std::min(tools.edgeWallUv, 4u));
    params.projectAxis = std::min(tools.edgeProjectAxis, 2u);
    return params;
}

wem::geom::InsetParams InsetParamsOf(const ElementTools& tools) {
    wem::geom::InsetParams params;
    params.type = InsetTypeOf(tools);
    params.even = tools.insetEven;
    params.relative = tools.insetRelative;
    params.outset = tools.insetOutset && tools.insetType == InsetKind::Group;
    params.borders = !tools.insetKeepBorders;
    params.clamp = tools.insetClamp;
    params.depth = tools.insetDepth;
    params.cornerSegments = std::min(tools.insetCorners, 16u);
    return params;
}

ToolRefusal BeginExtrude(const ElementScope& scope, MeshLevel level, wem::geom::ExtrudeType type) {
    wem::geom::ExtrudeParams params;
    params.type = type;
    return BeginExtrude(scope, level, params);
}

ToolRefusal BeginExtrude(const ElementScope& scope, MeshLevel level, const wem::geom::ExtrudeParams& params) {
    if (level != MeshLevel::Polygon)
        return {.model = wem::geom::ModelRefusal::EmptySelection};
    return OpenAmountTool(scope, level, LiveTool::Extrude,
                          [&](wem::Mesh& mesh, u32, const geom::ElementSet& set) {
                              return geom::PlanExtrudeFaces(mesh, skinning::BuildPointTable(mesh), set, params);
                          });
}

/// The open strip's far side picked, in the preview's own numbering, as Apply
/// leaves it: its edges or, of a strip that ends in a point, those that meet
/// there. A cap leaves the Border level none.
static void PickStrip(EditSession& session, MeshLevel level) {
    const LiveGesture* open = session.Live();
    if (!open || open->tool != LiveTool::ExtrudeBorder)
        return;
    ElementSelections& picks = session.ElementPicksToChange();
    for (usize i = 0; i < open->plans.size(); ++i) {
        const u32 mesh = open->captured[i].mesh;
        const geom::Topology& topology = ModelOf(session).meshes[mesh].topology();
        const geom::ElementSet& output = open->plans[i].selection;
        std::vector<u32> edges = output.edges;
        if (edges.empty() && !output.vertices.empty()) {
            const std::set<u32> tips(output.vertices.begin(), output.vertices.end());
            for (u32 e = 0; e < topology.edgeCount(); ++e) {
                const geom::HalfedgeId h = geom::Topology::halfedge(geom::EdgeId(e), 0);
                if (!topology.isDeleted(geom::EdgeId(e)) &&
                    (tips.contains(topology.from(h).value()) || tips.contains(topology.to(h).value())))
                    edges.push_back(e);
            }
        }
        if (level == MeshLevel::Border)
            std::erase_if(edges, [&](u32 e) { return !topology.isBoundary(geom::EdgeId(e)); });
        ElementSelection& selection = picks.Of(mesh);
        selection.Clear();
        selection.At(level).SetAll(edges);
    }
}

ToolRefusal BeginExtrudeBorder(const ElementScope& scope, MeshLevel level,
                               const wem::geom::EdgeExtrudeParams& params) {
    if (level != MeshLevel::Border && level != MeshLevel::Edge)
        return {.model = wem::geom::ModelRefusal::EmptySelection};
    const auto extrude = level == MeshLevel::Edge ? geom::PlanExtrudeEdges : geom::PlanExtrudeBorder;
    const ToolRefusal opened = OpenAmountTool(scope, level, LiveTool::ExtrudeBorder,
                                              [&](wem::Mesh& mesh, u32, const geom::ElementSet& set) {
                                                  return extrude(mesh, skinning::BuildPointTable(mesh), set, params);
                                              });
    PickStrip(scope.session, level);
    return opened;
}

ToolRefusal BeginInset(const ElementScope& scope, MeshLevel level, wem::geom::InsetType type) {
    wem::geom::InsetParams params;
    params.type = type;
    return BeginInset(scope, level, params);
}

ToolRefusal BeginInset(const ElementScope& scope, MeshLevel level, const wem::geom::InsetParams& params) {
    if (level != MeshLevel::Polygon)
        return {.model = wem::geom::ModelRefusal::EmptySelection};
    const ToolRefusal opened = OpenAmountTool(scope, level, LiveTool::Inset,
                                              [&](wem::Mesh& mesh, u32, const geom::ElementSet& set) {
                                                  return geom::PlanInset(mesh, skinning::BuildPointTable(mesh), set,
                                                                         params);
                                              });
    // Regions that close round -- a whole box -- have no border to inset from,
    // and the kernel counts them left: all of them, and nothing is open (INS-5).
    const LiveGesture* open = scope.session.Live();
    if (opened.Refused() || !open || open->tool != LiveTool::Inset)
        return opened;
    for (const wem::geom::ModelPlan& plan : open->plans)
        if (plan.changed > 0 || !plan.motions.empty())
            return opened;
    scope.session.CancelLive();
    return {.viewer = ViewerRefusal::InsetClosed};
}

wem::geom::PokeParams PokeParamsOf(const ElementTools& tools) {
    wem::geom::PokeParams params;
    params.segments = std::clamp(tools.pokeSegments, 1u, 64u);
    params.taper = tools.pokeTaper;
    params.twist = tools.pokeTwist;
    params.bend = tools.pokeBend;
    params.bendToward = tools.pokeBendToward;
    params.offset = tools.pokeOffset;
    return params;
}

ToolRefusal BeginPoke(const ElementScope& scope, MeshLevel level, const wem::geom::PokeParams& params) {
    if (level != MeshLevel::Polygon)
        return {.model = wem::geom::ModelRefusal::EmptySelection};
    return OpenAmountTool(scope, level, LiveTool::Poke,
                          [&](wem::Mesh& mesh, u32, const geom::ElementSet& set) {
                              return geom::PlanPoke(mesh, set, params);
                          });
}

wem::geom::ChamferParams ChamferParamsOf(const ElementTools& tools, MeshLevel level) {
    wem::geom::ChamferParams params;
    params.open = level == MeshLevel::Vertex && tools.chamferOpen;
    params.profile = tools.chamferProfile;
    if (level == MeshLevel::Edge)
        params.segments = std::max(1u, tools.chamferSegments);
    return params;
}

// A border has only one side. Keep its outline and cut strips into the
// adjacent quads, using Connect's corner and skin interpolation.
static geom::ModelPlan ChamferBorder(wem::Mesh& mesh, const skinning::PointTable& points,
                                    const geom::ElementSet& set, u32 segments) {
    using Top = geom::Topology;
    const auto& top = std::as_const(mesh).topology();
    const geom::ModelPlan invalid{.refusal = geom::ModelRefusal::BorderEdgeChamfer};
    geom::ElementSet rails;
    std::set<u32> rim;
    for (u32 e : set.edges) {
        auto h = Top::halfedge(geom::EdgeId(e), 0);
        if (!top.face(h).valid())
            h = Top::opposite(h);
        if (!top.face(h).valid() || top.next(top.next(h)) == h ||
            top.next(top.next(top.next(top.next(h)))) != h)
            return invalid;
        rim.insert(top.from(h).value());
        rim.insert(top.to(h).value());
        rails.edges.push_back(Top::edge(top.prev(h)).value());
        rails.edges.push_back(Top::edge(top.next(h)).value());
    }
    rails.edges = SortedUnique(std::move(rails.edges));
    for (u32 e : rails.edges) {
        auto h = Top::halfedge(geom::EdgeId(e), 0);
        if (rim.contains(top.from(h).value()) == rim.contains(top.to(h).value()))
            return invalid;
    }
    // Connect cuts a rail's crack twins too (Q5), each in a run of its own that
    // starts at the rim's point on its side of the crack.
    std::set<u32> rimPoints;
    for (u32 v : rim)
        rimPoints.insert(points.pointOfVertex(v));
    const auto onRim = [&](u32 v) { return rimPoints.contains(points.pointOfVertex(v)); };
    const auto before = std::make_shared<wem::Mesh>(mesh);
    const u32 count = std::clamp(segments, 1u, 64u);
    auto plan = geom::PlanConnectEdges(mesh, points, rails, {.segments = count});
    if (plan.refused() || plan.changed != count * set.edges.size() ||
        plan.motions.size() < count * rails.edges.size() || plan.motions.size() % count != 0) {
        mesh = *before;
        return invalid;
    }
    plan.unchangedAtZero = before;
    plan.amountMin = 0;
    plan.amountMax = FLT_MAX;
    const auto& built = std::as_const(mesh).topology();
    const auto pos = mesh.attributes.get<const Vector3f>(geom::names::kPosition, geom::Domain::Vertex);
    for (usize i = 0; i < plan.motions.size(); i += count) {
        auto* run = plan.motions.data() + i;
        u32 start = ~0u;
        for (u32 k : {0u, count - 1})
            for (auto h : built.voh(geom::VertexId(run[k].vertex)))
                if (onRim(built.to(h).value()))
                    start = built.to(h).value();
        const f32 length = run->direction.length() * (count + 1);
        if (start == ~0u || length < 1e-7f) {
            mesh = *before;
            return invalid;
        }
        plan.amountMax = std::min(plan.amountMax, length * 0.99f);
        for (u32 j = 0; j < count; ++j) {
            run[j].direction = (run[j].base - pos[start]) * ((count + 1.f) / (count * length));
            run[j].base = pos[start];
        }
    }
    geom::ApplyAmount(mesh, plan, 0);
    return plan;
}

ToolRefusal BeginChamfer(const ElementScope& scope, MeshLevel level, const wem::geom::ChamferParams& params) {
    if (level != MeshLevel::Edge && level != MeshLevel::Vertex)
        return {.model = wem::geom::ModelRefusal::EmptySelection};
    return OpenAmountTool(scope, level, LiveTool::Chamfer,
                          [&](wem::Mesh& mesh, u32, const geom::ElementSet& set) {
                              const skinning::PointTable points = skinning::BuildPointTable(mesh);
                              if (level == MeshLevel::Vertex)
                                  return geom::PlanChamferVertices(mesh, points, set, params);
                              if (!set.edges.empty() && std::ranges::all_of(set.edges, [&](u32 e) {
                                      return std::as_const(mesh).topology().isBoundary(geom::EdgeId(e));
                                  }))
                                  return ChamferBorder(mesh, points, set, params.segments);
                              // A unit offset on both sides spans the difference
                              // between the inward unit vectors in the two face planes.
                              f32 width = 1.f;
                              if (scope.session.ElementToolState().chamferWidth) {
                                  const auto& topology = std::as_const(mesh).topology();
                                  const auto pos = mesh.attributes.get<const Vector3f>(
                                      geom::names::kPosition, geom::Domain::Vertex);
                                  for (u32 e : set.edges) {
                                      if (topology.isBoundary(geom::EdgeId(e)))
                                          continue;
                                      Vector3f across{0, 0, 0};
                                      for (u32 side = 0; side < 2; ++side) {
                                          auto h = geom::Topology::halfedge(geom::EdgeId(e), side);
                                          const auto a = pos[topology.from(h).value()];
                                          auto d = pos[topology.to(h).value()] - a;
                                          d = d * (1.f / std::max(1e-10f, d.length()));
                                          auto v = pos[topology.from(topology.prev(h)).value()] - a;
                                          v = v - d * v.dot(d);
                                          across = across + v * ((side ? -1.f : 1.f) / std::max(1e-10f, v.length()));
                                      }
                                      width = std::max(1e-4f, across.length());
                                      break;
                                  }
                              }
                              auto plan = geom::PlanChamferEdges(mesh, points, set, params);
                              if (!plan.refused() && width != 1.f) {
                                  for (auto& motion : plan.motions)
                                      motion.direction = motion.direction * (1.f / width);
                                  plan.amountMax *= width;
                              }
                              return plan;
                          });
}

std::pair<f32, f32> LiveAmountRange(const EditSession& session) {
    const LiveGesture* open = session.Live();
    if (!open || open->plans.empty())
        return {0.0f, 0.0f};
    f32 low = -FLT_MAX;
    f32 high = FLT_MAX;
    for (const wem::geom::ModelPlan& plan : open->plans) {
        low = std::max(low, plan.amountMin);
        high = std::min(high, plan.amountMax);
    }
    return {low, high};
}

ToolRefusal BeginHinge(const ElementScope& scope, MeshLevel level, u32 hingeMesh, u32 hingeEdge) {
    if (level != MeshLevel::Polygon)
        return {.model = wem::geom::ModelRefusal::EmptySelection};
    // One mesh, and the hinge's: a swing about an edge of one mesh has nothing
    // to say to polygons selected in another.
    const std::vector<u32> meshes = SelectedMeshes(scope, level);
    if (meshes.empty())
        return {.model = wem::geom::ModelRefusal::EmptySelection};
    if (meshes.size() != 1 || meshes.front() != hingeMesh)
        return {.model = wem::geom::ModelRefusal::DifferentMeshes};
    // One axis swings one side: the copies take the hinge when it lands.
    return OpenAmountTool(
        scope, level, LiveTool::Hinge,
        [&](wem::Mesh& mesh, u32, const geom::ElementSet& set) {
            return geom::PlanHingeFaces(mesh, skinning::BuildPointTable(mesh), set, hingeEdge);
        },
        Twins::None);
}

/// The Shift-transforms' one start (§5.3): a MOVE gesture whose plans are
/// @p plan's -- everything that treats a move as the gizmo's rather than a
/// caddy's is then already right for it, and its Apply finishes the plans and
/// selects their output as any tool's -- with @p drag holding the plans' movers
/// as its points and @p kind saying how the frames drive them.
template <class Plan>
ToolRefusal BeginCloneDrag(const ElementScope& scope, MeshLevel level, MoveDrag& drag, DragKind kind,
                           u32 primaryMesh, u32 primaryVertex, Plan&& plan, Twins twins = Twins::Both) {
    EditSession& session = scope.session;
    drag = {};
    session.Settle();
    const std::vector<u32> meshes = SelectedMeshes(scope, level);
    if (meshes.empty())
        return {.model = wem::geom::ModelRefusal::EmptySelection};
    LiveGesture gesture;
    gesture.tool = LiveTool::Move;
    gesture.mapWalls = kind == DragKind::Clone && session.ElementToolState().mapWalls;
    gesture.level = level;
    gesture.selectionBefore = session.ElementPicks();
    const ToolRefusal written = CaptureAndWrite(scope, meshes, gesture.captured);
    if (written.Refused())
        return written;
    wem::Model& model = ModelOf(session);
    for (const MeshGeometryEdit::Change& change : gesture.captured) {
        wem::Mesh& document = model.meshes[change.mesh];
        wem::geom::ModelPlan made = PlanWithTwins(
            session, change.mesh, document, SelectionSetOf(gesture.selectionBefore, change.mesh, level), twins,
            [&](wem::Mesh& target, const geom::ElementSet& set) { return plan(target, change.mesh, set); });
        if (made.refused()) {
            Restore(session, gesture.captured);
            session.ElementPicksToChange() = gesture.selectionBefore;
            return {.model = made.refusal};
        }
        // The drag's points are the plan's movers -- the clone, and nothing of
        // the base -- from the bases the plan recorded, which is where the
        // clone sits now. An amount-driven kind never reads them through
        // `MoveTo`, but the live write and the snap's exclusion list do.
        MoveDrag::Part part;
        part.mesh = change.mesh;
        for (const wem::geom::VertexMotion& motion : made.motions) {
            part.vertices.push_back(motion.vertex);
            part.base.push_back(motion.base);
        }
        part.faces = FacesAround(document, part.vertices);
        if (twins != Twins::None)
            PairTwins(session, document, part);
        // The clone's vertices carry their sources' skin, so they leave for
        // the pose and come back as those did.
        PosePart(part, document, scope.pose);
        if (kind == DragKind::Clone && level != MeshLevel::Polygon) {
            part.strip = std::make_shared<const wem::Mesh>(document);
            part.stripPlan = std::make_shared<const geom::ModelPlan>(made);
        }
        gesture.plans.push_back(std::move(made));
        drag.parts.push_back(std::move(part));
    }
    // Snap's primary, as a move's: the vertex asked for when it is a mover
    // (a region's inside vertex is), else its COPY, which stands on it -- a
    // copy's base is its source's position, bit for bit -- else the first
    // mover.
    for (const MoveDrag::Part& part : drag.parts) {
        if (part.mesh != primaryMesh || part.mesh >= model.meshes.size())
            continue;
        const std::span<const Vector3f> positions =
            model.meshes[part.mesh].attributes.get<const Vector3f>(geom::names::kPosition, geom::Domain::Vertex);
        const auto at = std::find(part.vertices.begin(), part.vertices.end(), primaryVertex);
        usize found = static_cast<usize>(at - part.vertices.begin());
        if (at == part.vertices.end() && primaryVertex < positions.size()) {
            const Vector3f source = positions[primaryVertex];
            for (usize i = 0; i < part.base.size() && found == part.vertices.size(); ++i)
                if (part.base[i] == source)
                    found = i;
        }
        if (found < part.vertices.size()) {
            drag.primaryMesh = part.mesh;
            drag.primaryVertex = part.vertices[found];
            drag.primaryBase = part.base[found];
        }
    }
    if (drag.primaryMesh == wem::kInvalidIndex && !drag.parts.empty() && !drag.parts.front().vertices.empty()) {
        drag.primaryMesh = drag.parts.front().mesh;
        drag.primaryVertex = drag.parts.front().vertices.front();
        drag.primaryBase = drag.parts.front().base.front();
    }
    SeePrimary(drag);
    drag.kind = kind;
    // The selection is the clone from the first frame (rule 6), in the plan's
    // own numbering, which the mesh keeps until Apply canonicalises it and
    // selects from the finished plan; Cancel puts `selectionBefore` back. For
    // faces these are the same ids, moved; for edges, the strip's far edges.
    for (usize i = 0; i < drag.parts.size() && i < gesture.plans.size(); ++i)
        PickClone(session, level, model.meshes[drag.parts[i].mesh], gesture.plans[i], drag.parts[i]);
    session.BeginLive(std::move(gesture), /*reshaped=*/true);
    return {};
}

ToolRefusal BeginExtrudeDrag(const ElementScope& scope, MeshLevel level, MoveDrag& drag, u32 primaryMesh,
                             u32 primaryVertex) {
    drag = {};
    // The levels with something to clone (§5.3 rule 5); the rest are the
    // caller's move.
    if (level != MeshLevel::Polygon && level != MeshLevel::Border && level != MeshLevel::Edge)
        return {.model = wem::geom::ModelRefusal::EmptySelection};
    const auto extrude = level == MeshLevel::Edge ? geom::PlanExtrudeEdges : geom::PlanExtrudeBorder;
    // Group, always (rule 2): the selection cloned as one block. The direction
    // the plan aims along goes unused -- the drag is the direction -- so its
    // Local Normal fallback changes nothing here.
    return BeginCloneDrag(scope, level, drag, DragKind::Clone, primaryMesh, primaryVertex,
                          [&](wem::Mesh& mesh, u32, const geom::ElementSet& chosen) {
                              return level == MeshLevel::Polygon
                                         ? geom::PlanExtrudeFaces(
                                               mesh, skinning::BuildPointTable(mesh), chosen,
                                               {.type = wem::geom::ExtrudeType::Group})
                                         : extrude(mesh, skinning::BuildPointTable(mesh), chosen, {});
                          });
}

ToolRefusal BeginHingeDrag(const ElementScope& scope, MeshLevel level, MoveDrag& drag, u32 hingeMesh, u32 hinge,
                           const Vector3f& axis, u32 primaryMesh, u32 primaryVertex) {
    drag = {};
    if (level != MeshLevel::Polygon && level != MeshLevel::Border && level != MeshLevel::Edge)
        return {.model = wem::geom::ModelRefusal::EmptySelection};
    if (level == MeshLevel::Edge && !EveryEdgeIsBorder(scope, level))
        return {.viewer = ViewerRefusal::NeedsBorderEdges};
    // A mesh that is not the hinge's has no hinge at all, and refuses: a swing
    // is about one edge of one mesh (rule 11).
    return BeginCloneDrag(scope, level, drag, DragKind::Hinge, primaryMesh, primaryVertex,
                          [&](wem::Mesh& mesh, u32 m, const geom::ElementSet& chosen) {
                              const u32 at = m == hingeMesh ? hinge : wem::kInvalidIndex;
                              return level == MeshLevel::Polygon
                                         ? geom::PlanHingeFaces(mesh, skinning::BuildPointTable(mesh), chosen, at)
                                         : geom::PlanHingeBorder(mesh, skinning::BuildPointTable(mesh), chosen,
                                                                 at, axis);
                          }, Twins::None);
}

bool HingeByTurn(const ElementScope& scope, const Matrix44f& turn, u32* mesh, u32* edge) {
    const wem::Model& model = ModelOf(scope.session);
    struct Side {
        u32 mesh;
        u32 edge;
        Vector3f middle;
    };
    std::vector<Side> sides;
    // Twice the selection's area along its normal (Newell's sum), so a large
    // face counts for more than a sliver; and twice its area, whatever way
    // each face looks.
    Vector3f normal{0, 0, 0};
    f32 area = 0.0f;
    for (const u32 m : SelectedMeshes(scope, MeshLevel::Polygon)) {
        const PreparedMesh* view = scope.views.Of(m);
        const ElementSelection* picks = scope.session.ElementPicks().Find(m);
        if (!view || !picks)
            continue;
        const wem::Mesh& viewed = view->View(model, m);
        if (!viewed.hasConnectivity())
            continue;
        const geom::Topology& topology = viewed.topology();
        const std::span<const Vector3f> pos = view->cast.positions;
        std::vector<u8> chosen(topology.faceCount(), 0);
        for (const u32 f : picks->polygons.Items())
            if (f < chosen.size())
                chosen[f] = 1;
        for (const u32 f : picks->polygons.Items()) {
            if (f >= chosen.size() || topology.isDeleted(geom::FaceId(f)))
                continue;
            Vector3f face{0, 0, 0};
            for (const geom::HalfedgeId h : topology.fh(geom::FaceId(f))) {
                const u32 a = topology.from(h).value();
                const u32 b = topology.to(h).value();
                if (a >= pos.size() || b >= pos.size())
                    continue;
                face = face + ::whiteout::cross(pos[a], pos[b]);
                const geom::FaceId across = topology.face(geom::Topology::opposite(h));
                if (!across.valid() || across.value() >= chosen.size() || chosen[across.value()] == 0)
                    sides.push_back({m, geom::Topology::edge(h).value(), (pos[a] + pos[b]) * 0.5f});
            }
            normal = normal + face;
            area += face.length();
        }
    }
    // A band round a limb looks every way at once: it has no outside to swing
    // out of.
    if (sides.empty() || !(normal.length() > 0.25f * area))
        return false;
    normal = normal.normalized();
    f32 deepest = std::numeric_limits<f32>::max();
    f32 highest = -std::numeric_limits<f32>::max();
    f32 farthest = 0.0f;
    usize at = 0;
    for (usize i = 0; i < sides.size(); ++i) {
        const Vector3f moved = ::whiteout::transform_point(sides[i].middle, turn) - sides[i].middle;
        const f32 lift = moved.dot(normal);
        if (lift < deepest) {
            deepest = lift;
            at = i;
        }
        highest = std::max(highest, lift);
        farthest = std::max(farthest, moved.length());
    }
    // A spin about the normal moves every side along the surface: no side is
    // taken in further than another, and none is the hinge.
    if (highest - deepest <= 0.1f * farthest)
        return false;
    *mesh = sides[at].mesh;
    *edge = sides[at].edge;
    return true;
}

ToolRefusal BeginInsetDrag(const ElementScope& scope, MeshLevel level, MoveDrag& drag, u32 primaryMesh,
                           u32 primaryVertex) {
    drag = {};
    if (level != MeshLevel::Polygon)
        return {.model = wem::geom::ModelRefusal::EmptySelection};
    return BeginCloneDrag(scope, level, drag, DragKind::Inset, primaryMesh, primaryVertex,
                          [&](wem::Mesh& mesh, u32, const geom::ElementSet& chosen) {
                              return geom::PlanInset(mesh, skinning::BuildPointTable(mesh), chosen,
                                                     {.type = wem::geom::InsetType::Group});
                          });
}

f32 SetLiveAmount(EditSession& session, f32 amount) {
    LiveGesture* open = session.LiveToChange();
    if (!open || open->plans.empty())
        return 0.0f;
    const auto [low, high] = LiveAmountRange(session);
    const f32 clamped = std::clamp(amount, low, high);
    wem::Model& model = ModelOf(session);
    for (usize i = 0; i < open->captured.size() && i < open->plans.size(); ++i) {
        const u32 mesh = open->captured[i].mesh;
        if (mesh >= model.meshes.size())
            continue;
        // Every amount is placed from the plan's own bases, so setting one is
        // the same whatever came before it.
        geom::ApplyAmount(model.meshes[mesh], open->plans[i], clamped);
        if (!open->finished)
            geom::PreviewCreases(model.meshes[mesh], open->plans[i], FinishAngle(session, *open));
        session.NoteLiveWrite(mesh);
    }
    open->amount = clamped;
    return clamped;
}

// ---- Collapse, Remove, Delete, Cap, Flip, Hard and Soft ---------------------------------

namespace {

/// A Topology press over `TopologyMeshes`: the level's faces of each.
template <class Plan>
ToolRefusal PressOverMeshes(const ElementScope& scope, MeshLevel level, bool renumbers, Plan&& plan) {
    scope.session.Settle();
    return PressOver(
        scope, level, TopologyMeshes(scope, level), renumbers,
        [&](const ElementSelections& picks, u32 mesh, wem::Mesh& document) {
            return JoinFaces(picks, mesh, level, document);
        },
        std::forward<Plan>(plan));
}

} // namespace

ToolRefusal RunCollapse(const ElementScope& scope, MeshLevel level) {
    return PressOverSelection(scope, level, true, [&](wem::Mesh& mesh, const wem::geom::ElementSet& set) {
        const auto points = skinning::BuildPointTable(mesh);
        auto plan = geom::PlanCollapse(mesh, points, set);
        // A pair across a gap has no selected edge. Weld just the pair, regardless of distance.
        if (level == MeshLevel::Vertex && !plan.refused() && plan.changed == 0 && set.vertices.size() == 2 &&
            points.pointOfVertex(set.vertices[0]) != points.pointOfVertex(set.vertices[1])) {
            // Opposite corners would pinch their shared polygon. Split it along
            // the pair first, and publish both steps only if the collapse succeeds.
            wem::Mesh trial = mesh;
            const auto split = geom::PlanConnectVertices(trial, points, set);
            if (!split.refused() && split.changed) {
                auto merged = geom::PlanCollapse(trial, skinning::BuildPointTable(trial), set);
                if (!merged.refused() && merged.changed)
                    mesh = std::move(trial);
                return merged;
            }
            return geom::PlanWeld(mesh, points, set, std::numeric_limits<f32>::max());
        }
        return plan;
    });
}

namespace {

// Walk geometric points so UV splits never pull a chain apart.
geom::ModelPlan ShapePoints(wem::Mesh& mesh, const geom::ElementSet& set, ChainTool tool,
                            const ElementTools& settings) {
    geom::ModelPlan plan;
    plan.renumbers = false;
    plan.refusal = geom::ModelRefusal::NotAdjacent;
    const auto points = skinning::BuildPointTable(mesh);
    const auto& topology = std::as_const(mesh).topology();
    std::map<u32, std::set<u32>> links;
    for (u32 v : set.vertices)
        links[points.pointOfVertex(v)];
    auto link = [&](u32 e, bool induced) {
        const auto h = geom::Topology::halfedge(geom::EdgeId(e), 0);
        const u32 a = points.pointOfVertex(topology.from(h).value());
        const u32 b = points.pointOfVertex(topology.to(h).value());
        if (a == b || (induced && (!links.contains(a) || !links.contains(b))))
            return;
        links[a].insert(b);
        links[b].insert(a);
    };
    if (!set.faces.empty()) {
        std::map<u32, u32> incidence;
        for (u32 face : set.faces)
            for (auto h : topology.fh(geom::FaceId(face)))
                ++incidence[geom::Topology::edge(h).value()];
        for (auto [edge, count] : incidence)
            if (count == 1)
                link(edge, false);
    } else if (!set.edges.empty()) {
        for (u32 edge : set.edges)
            link(edge, false);
    } else {
        for (u32 e = 0; e < topology.edgeCount(); ++e)
            if (!topology.isDeleted(geom::EdgeId(e)))
                link(e, true);
    }
    if (links.size() < 3)
        return plan;
    u32 start = links.begin()->first, ends = 0;
    for (const auto& [id, neighbours] : links) {
        if (neighbours.size() == 1) {
            start = id;
            ++ends;
        } else if (neighbours.size() != 2)
            return plan;
    }
    const bool closed = ends == 0;
    if ((!closed && ends != 2) || (closed && tool == ChainTool::Straighten) ||
        (!closed && tool == ChainTool::Circle))
        return plan;
    std::vector<u32> order;
    std::vector<Vector3f> path;
    const auto pos = mesh.attributes.get<const Vector3f>(geom::names::kPosition, geom::Domain::Vertex);
    u32 previous = ~0u, current = start;
    do {
        order.push_back(current);
        path.push_back(pos[points.membersOf(current).front()]);
        const auto& neighbours = links.at(current);
        const u32 next = *neighbours.begin() == previous ? *neighbours.rbegin() : *neighbours.begin();
        if (next == previous)
            break;
        previous = current;
        current = next;
    } while (current != start);
    if (order.size() != links.size())
        return plan;

    const usize n = order.size();
    auto target = path;
    if (tool == ChainTool::Circle) {
        Vector3f center, normal;
        if (!geom::FitPlane(path, &center, &normal))
            return plan;
        Vector3f x = path.front() - center;
        x = x - normal * x.dot(normal);
        if (x.length() < 1e-8f)
            return plan;
        x = x * (1.f / x.length());
        Vector3f y = cross(normal, x);
        f32 winding = 0, radius = 0;
        for (usize i = 0; i < n; ++i) {
            const auto d = path[i] - center;
            radius += (d - normal * d.dot(normal)).length();
            winding += cross(d, path[(i + 1) % n] - center).dot(normal);
        }
        if (winding < 0)
            y = y * -1.f;
        radius = settings.circleRadius > 0 ? settings.circleRadius : radius / static_cast<f32>(n);
        for (usize i = 0; i < n; ++i) {
            const f32 angle = 6.2831853f * (static_cast<f32>(i) / n + settings.circleRotation / 360.f);
            target[i] = center + (x * std::cos(angle) + y * std::sin(angle)) * radius;
            if (!settings.circleFlatten)
                target[i] = target[i] + normal * (path[i] - center).dot(normal);
        }
    } else {
        if (closed)
            path.push_back(path.front());
        std::vector<f32> distance(path.size());
        for (usize i = 1; i < path.size(); ++i)
            distance[i] = distance[i - 1] + (path[i] - path[i - 1]).length();
        if (distance.back() < 1e-8f)
            return plan;
        usize j = 1;
        for (usize i = 1; i + 1 < path.size(); ++i) {
            if (tool == ChainTool::Straighten) {
                target[i] = path.front() + (path.back() - path.front()) * (distance[i] / distance.back());
                continue;
            }
            const f32 at = distance.back() * static_cast<f32>(i) / (path.size() - 1);
            while (j + 1 < path.size() && distance[j] < at)
                ++j;
            const f32 t = (at - distance[j - 1]) / std::max(1e-12f, distance[j] - distance[j - 1]);
            target[i] = path[j - 1] + (path[j] - path[j - 1]) * t;
        }
    }
    plan.selection = set;
    for (usize i = 0; i < n; ++i) {
        const auto delta = target[i] - path[i];
        if (delta.length() < 1e-7f)
            continue;
        for (u32 v : points.membersOf(order[i])) {
            geom::VertexMotion motion;
            motion.vertex = v;
            motion.base = pos[v];
            motion.direction = delta;
            plan.motions.push_back(motion);
            for (auto h : topology.voh(geom::VertexId(v)))
                if (topology.face(h).valid())
                    plan.changedFaces.push_back(topology.face(h).value());
        }
    }
    plan.changedFaces = SortedUnique(std::move(plan.changedFaces));
    plan.changed = static_cast<u32>(plan.motions.size());
    plan.refusal = plan.changed ? geom::ModelRefusal::None : geom::ModelRefusal::ZeroAmount;
    geom::ApplyAmount(mesh, plan, settings.shapeStrength);
    return plan;
}

} // namespace

ToolRefusal RunChainTool(const ElementScope& scope, MeshLevel level, ChainTool tool) {
    const bool dissolve = tool == ChainTool::Dissolve;
    return PressOverSelection(scope, level, dissolve, [&](wem::Mesh& mesh, const geom::ElementSet& set) {
        if (!dissolve)
            return ShapePoints(mesh, set, tool, scope.session.ElementToolState());
        auto loop = set;
        const auto points = skinning::BuildPointTable(mesh);
        if (loop.edges.size() == 1)
            loop.edges = ElementsOfDoubleClick(MeshLevel::Edge, loop.edges.front(), mesh, points);
        return geom::PlanRemove(mesh, points, loop, {.cleanVertices = true});
    });
}

namespace {

// Reconstruct the across-loop curve from the flanking edges. A perfectly
// straight continuation reduces to the midpoint of the two neighbours.
Vector3f FlowTarget(const ShapeGraph& graph, const std::vector<bool>& selected, u32 p) {
    const auto& pos = graph.pos;
    std::vector<u32> sides;
    for (u32 q : graph.adjacent[p])
        if (!selected[q])
            sides.push_back(q);
    if (sides.size() < 2)
        return pos[p];
    u32 a = sides.front(), b = sides.back();
    f32 best = 0;
    for (u32 i : sides)
        for (u32 j : sides) {
            const auto x = pos[i] - pos[p], y = pos[j] - pos[p];
            const f32 score = -x.dot(y) / std::max(1e-12f, x.length() * y.length());
            if (score > best) {
                best = score;
                a = i;
                b = j;
            }
        }
    if (best == 0)
        return pos[p];
    const auto continuation = [&](u32 q, u32 other) {
        const auto out = pos[q] - pos[other];
        Vector3f tangent = out * 0.5f;
        f32 alignment = 0;
        for (u32 r : graph.adjacent[q]) {
            if (selected[r])
                continue;
            const auto d = pos[r] - pos[q];
            const f32 score = d.dot(out) / std::max(1e-12f, d.length());
            if (score > alignment) {
                alignment = score;
                tangent = d * (0.5f * out.length() / d.length());
            }
        }
        return tangent;
    };
    const auto fitted = (pos[a] + pos[b]) * 0.5f - (continuation(a, b) + continuation(b, a)) * 0.125f;
    // A triangulation diagonal can bias the tangent sideways. Keep the
    // original spacing along the surface when its local plane is known.
    std::vector<Vector3f> neighbours;
    for (u32 q : graph.adjacent[p])
        neighbours.push_back(pos[q]);
    Vector3f center, normal;
    if (geom::FitPlane(neighbours, &center, &normal))
        return pos[p] + normal * (fitted - pos[p]).dot(normal);
    return fitted;
}

} // namespace

ToolRefusal RunShape(const ElementScope& scope, MeshLevel level, ShapeAction action, const ShapeSettings& settings) {
    auto& session = scope.session;
    session.Settle();
    if (scope.pose && !scope.pose->Rest())
        return {.viewer = ViewerRefusal::Posed};
    const auto meshes = SelectedMeshes(scope, level);
    if (meshes.empty())
        return {.model = geom::ModelRefusal::EmptySelection};
    auto& model = ModelOf(session);
    if (action == ShapeAction::Solidify) {
        for (u32 m : meshes) {
            // Under Live Symmetry the source's side is all there is to select.
            const geom::SymmetryLayout* layout = SymmetryLayoutOf(session, m);
            const u32 faces = layout ? layout->faces : scope.views.Of(m)->View(model, m).faceCount();
            if (level != MeshLevel::Polygon || session.ElementPicks().Find(m)->polygons.Items().size() != faces)
                return {.viewer = ViewerRefusal::NeedsSheet};
        }
        auto result = PressOverSelection(scope, level, true, [&](wem::Mesh& mesh, const geom::ElementSet&) {
            geom::ModelPlan plan;
            plan.changed = geom::fracture::ThickenOpen(mesh, settings.thickness);
            if (!plan.changed)
                plan.refusal = geom::ModelRefusal::ZeroAmount;
            else
                for (u32 f = 0; f < mesh.faceCount(); ++f)
                    plan.selection.faces.push_back(f);
            return plan;
        });
        if (result.model == geom::ModelRefusal::ZeroAmount)
            return {.viewer = ViewerRefusal::NeedsSheet};
        return result;
    }
    PreparedMesh copy;
    const PreparedMesh* target = nullptr;
    if (action == ShapeAction::Conform) {
        const u32 id = static_cast<u32>(settings.target);
        if (id >= model.meshes.size() || std::find(meshes.begin(), meshes.end(), id) != meshes.end())
            return {.viewer = ViewerRefusal::NeedsSurface};
        target = scope.views.Of(id);
        if (!target) {
            copy = geom::IsModelled(model.meshes[id]) ? ModelledView(model.meshes[id], {}) : PrepareView(model.meshes[id], {});
            target = &copy;
        }
        if (target->cast.bvh.empty())
            return {.viewer = ViewerRefusal::NeedsSurface};
    }
    std::map<u32, std::vector<u32>> chosen;
    for (u32 m : meshes)
        chosen[m] = VerticesOf(scope, m, level);
    return PressOver(scope, level, meshes, false, [&](const ElementSelections&, u32 m, wem::Mesh&) {
        geom::ElementSet set;
        set.vertices = chosen.at(m);
        return set;
    }, [&](wem::Mesh& mesh, const geom::ElementSet& set) {
        ShapeGraph graph(mesh);
        std::vector<bool> selected(graph.pos.size());
        for (u32 v : set.vertices)
            selected[graph.points.pointOfVertex(v)] = true;
        const f32 strength = std::clamp(settings.strength, 0.f, 1.f);
        const i32 passes = target ? 1 : std::clamp(settings.iterations, 1, 50);
        for (i32 pass = 0; pass < passes; ++pass) {
            auto next = graph.pos;
            for (u32 p = 0; p < graph.pos.size(); ++p) {
                if (!selected[p] || (!target && settings.pinBorders && graph.border[p]))
                    continue;
                Vector3f to{0, 0, 0};
                if (target) {
                    const auto& cast = target->cast;
                    const auto hit = cast.bvh.closestPoint(graph.pos[p]);
                    if (!hit.hit())
                        continue;
                    const auto* ids = &cast.triangleVertex[3 * hit.triangle];
                    const auto a = cast.positions[ids[0]];
                    const auto normal = cross(cast.positions[ids[1]] - a, cast.positions[ids[2]] - a);
                    to = hit.position + normal * (settings.offset / std::max(normal.length(), 1e-12f));
                } else if (action == ShapeAction::Flow) {
                    to = FlowTarget(graph, selected, p);
                } else {
                    if (graph.adjacent[p].empty())
                        continue;
                    for (u32 q : graph.adjacent[p])
                        to = to + graph.pos[q];
                    to = to * (1.f / static_cast<f32>(graph.adjacent[p].size()));
                }
                next[p] = graph.pos[p] + (to - graph.pos[p]) * strength;
            }
            graph.pos.swap(next);
        }
        geom::ModelPlan plan;
        plan.renumbers = false;
        const auto pos = mesh.attributes.get<const Vector3f>(geom::names::kPosition, geom::Domain::Vertex);
        std::vector<u32> moved;
        for (u32 p = 0; p < selected.size(); ++p)
            if (selected[p])
                for (u32 v : graph.points.membersOf(p)) {
                    const auto delta = graph.pos[p] - pos[v];
                    if (delta.length() < 1e-7f)
                        continue;
                    geom::VertexMotion motion;
                    motion.vertex = v;
                    motion.base = pos[v];
                    motion.direction = delta;
                    plan.motions.push_back(motion);
                    moved.push_back(v);
                }
        plan.changed = static_cast<u32>(moved.size());
        if (!plan.changed)
            plan.refusal = geom::ModelRefusal::ZeroAmount;
        else {
            plan.changedFaces = FacesAround(mesh, moved);
            geom::ApplyAmount(mesh, plan, 1.f);
        }
        return plan;
    });
}

ToolRefusal RunRemove(const ElementScope& scope, MeshLevel level) {
    wem::geom::RemoveParams params;
    params.cleanVertices = scope.session.ElementToolState().cleanVertices;
    return PressOverSelection(scope, level, true, [&](wem::Mesh& mesh, const wem::geom::ElementSet& set) {
        return geom::PlanRemove(mesh, skinning::BuildPointTable(mesh), set, params);
    });
}

ToolRefusal RunDelete(const ElementScope& scope, MeshLevel level) {
    // Whole meshes go through the Mesh panel's question instead (§7.5).
    if (level == MeshLevel::Mesh)
        return {.model = wem::geom::ModelRefusal::EmptySelection};
    return PressOverSelection(scope, level, true, [&](wem::Mesh& mesh, const wem::geom::ElementSet& set) {
        return geom::PlanDelete(mesh, set);
    });
}

ToolRefusal RunFlip(const ElementScope& scope, MeshLevel level) {
    if (level != MeshLevel::Polygon)
        return {.model = wem::geom::ModelRefusal::EmptySelection};
    return PressOverSelection(scope, level, true, [&](wem::Mesh& mesh, const wem::geom::ElementSet& set) {
        return geom::PlanFlip(mesh, set);
    });
}

ToolRefusal RunSharpen(const ElementScope& scope, MeshLevel level, bool hard) {
    // One command for both workspaces (EDIT_MODE_NORMALS_DESIGN.md §7): every
    // level, a border with its partner, and only the fans it changed
    // recomputed. Every edge already as asked changes nothing, and says so (HS-1).
    const NormalsSaid said = RunHardSoft(scope, level == MeshLevel::Border ? MeshLevel::Edge : level, hard, /*mirrors=*/true);
    if (!said.Refused())
        return {};
    if (std::string_view(said.key) == "edit.normals.refused.empty")
        return {.model = wem::geom::ModelRefusal::EmptySelection};
    if (std::string_view(said.key) == "edit.normals.refused.already_hard")
        return {.viewer = ViewerRefusal::AlreadyHard};
    if (std::string_view(said.key) == "edit.normals.refused.already_soft")
        return {.viewer = ViewerRefusal::AlreadySoft};
    return {};
}

namespace element_detail {
geom::ModelPlan CapLoops(wem::Mesh& mesh, std::span<const u32> edges, bool wholeOnly) {
    wem::geom::ModelPlan made;
    const geom::Topology& topology = std::as_const(mesh).topology();
    std::vector<u8> given(topology.edgeCount(), 0);
    for (const u32 e : edges)
        if (e < given.size())
            given[e] = 1;
    // The caps renumber the edges, so every loop is held by one of its vertex
    // pairs and found again after the one before it.
    std::vector<std::pair<u32, u32>> loops;
    std::vector<u8> seen(topology.edgeCount(), 0);
    for (const u32 e : edges) {
        if (e >= topology.edgeCount() || topology.isDeleted(geom::EdgeId(e)) || seen[e] != 0)
            continue;
        const skinning::PointTable points = skinning::BuildPointTable(mesh);
        bool whole = true;
        for (const u32 other : geom::BorderLoop(mesh, points, geom::EdgeId(e)).edges)
            if (other < seen.size()) {
                seen[other] = 1;
                whole = whole && given[other] != 0;
            }
        if (whole || !wholeOnly) {
            const geom::HalfedgeId h = geom::Topology::halfedge(geom::EdgeId(e), 0);
            loops.emplace_back(topology.from(h).value(), topology.to(h).value());
        }
    }
    for (const auto& [a, b] : loops) {
        mesh.ensureConnectivity();
        const geom::HalfedgeId h = std::as_const(mesh).topology().findHalfedge(geom::VertexId(a), geom::VertexId(b));
        if (!h.valid())
            continue;
        const skinning::PointTable points = skinning::BuildPointTable(mesh);
        wem::geom::ModelPlan one = geom::PlanCap(mesh, points, geom::Topology::edge(h));
        if (one.refused())
            return one;
        made.changed += one.changed;
        made.changedFaces.insert(made.changedFaces.end(), one.changedFaces.begin(), one.changedFaces.end());
        made.selection.faces.insert(made.selection.faces.end(), one.selection.faces.begin(),
                                    one.selection.faces.end());
    }
    made.selection.normalise();
    return made;
}
} // namespace element_detail

ToolRefusal RunCap(const ElementScope& scope, MeshLevel level) {
    if (level != MeshLevel::Border)
        return {.model = wem::geom::ModelRefusal::EmptySelection};
    // A Border selection is whole loops, and each is capped in turn: the caps
    // renumber the edges, so every loop is held by one of its vertex pairs and
    // found again after the one before it.
    return PressOverSelection(scope, level, true, [&](wem::Mesh& mesh, const wem::geom::ElementSet& set) {
        return element_detail::CapLoops(mesh, set.edges, false);
    });
}

ToolRefusal RunInsertVertex(const ElementScope& scope, u32 mesh, u32 edge, f32 t) {
    EditSession& session = scope.session;
    session.Settle();
    LiveGesture gesture;
    gesture.level = MeshLevel::Edge;
    gesture.selectionBefore = session.ElementPicks();
    const ToolRefusal written = CaptureAndWrite(scope, {mesh}, gesture.captured);
    if (written.Refused())
        return written;
    wem::geom::ModelPlan plan = geom::PlanInsertVertex(ModelOf(session).meshes[mesh], geom::EdgeId(edge), t);
    if (plan.refused()) {
        Restore(session, gesture.captured);
        return {.model = plan.refusal};
    }
    gesture.plans.push_back(std::move(plan));
    return Press(session, std::move(gesture));
}

ToolRefusal RunDivide(const ElementScope& scope, MeshLevel level, u32 segments) {
    if (level != MeshLevel::Edge)
        return {.model = wem::geom::ModelRefusal::EmptySelection};
    return PressOverSelection(scope, level, true, [&](wem::Mesh& mesh, const geom::ElementSet& set) {
        return geom::PlanDivide(mesh, set, segments);
    });
}

namespace {

// Connect emits a contiguous run per rail, sorted by new vertex id. Each
// motion points one interval forward, including on rails created backwards.
geom::ModelPlan Distribute(wem::Mesh& mesh, geom::ModelPlan plan, u32 count, const ElementTools& tools) {
    if (plan.refused() || !count || plan.motions.size() % count ||
        (tools.loopPinch == 0 && tools.loopBias == 0 && tools.loopCurve == 0))
        return plan;
    const auto& topology = std::as_const(mesh).topology();
    const auto pos = mesh.attributes.get<const Vector3f>(geom::names::kPosition, geom::Domain::Vertex);
    // Use the continuation closest to the rail at each end. Missing or
    // perpendicular neighbours leave a straight tangent at that end.
    auto bend = [&](u32 v, Vector3f outward) {
        Vector3f result{0, 0, 0};
        if (tools.loopCurve == 0 || outward.length() < 1e-8f)
            return result;
        f32 best = 0.05f;
        for (auto h : topology.voh(geom::VertexId(v))) {
            const u32 end = topology.to(h).value();
            if (std::binary_search(plan.selection.vertices.begin(), plan.selection.vertices.end(), end))
                continue;
            if ((pos[end] - pos[v]).dot(outward) <= 0)
                continue;
            for (auto next : topology.voh(geom::VertexId(end))) {
                const u32 neighbour = topology.to(next).value();
                if (std::binary_search(plan.selection.vertices.begin(), plan.selection.vertices.end(), neighbour))
                    continue;
                const auto delta = pos[neighbour] - pos[end];
                const f32 length = delta.length();
                if (length < 1e-8f)
                    continue;
                const auto continuation = delta * (outward.length() / length);
                const f32 alignment = continuation.dot(outward) / outward.dot(outward);
                if (alignment > best) {
                    best = alignment;
                    result = (outward * alignment - continuation) * 0.5f;
                }
            }
        }
        return result;
    };
    // A crack's twin rails (Q5) run over the same places: the later one takes
    // the earlier one's rows, so a curve read from neighbours on one side of the
    // crack cannot open it.
    using Ends = std::array<f32, 6>;
    const auto endsOf = [&](const geom::VertexMotion* run) {
        const Vector3f& a = run->base;
        const Vector3f& b = run[count - 1].base;
        return std::min(Ends{a.x, a.y, a.z, b.x, b.y, b.z}, Ends{b.x, b.y, b.z, a.x, a.y, a.z});
    };
    std::map<Ends, usize> runAt;
    const f32 steps = static_cast<f32>(count + 1);
    for (usize first = 0; first < plan.motions.size(); first += count) {
        auto* run = plan.motions.data() + first;
        if (const auto [seen, added] = runAt.try_emplace(endsOf(run), first); !added) {
            const auto* twin = plan.motions.data() + seen->second;
            const bool same =
                (twin[count - 1].base - twin->base).dot(run[count - 1].base - run->base) >= 0;
            for (u32 i = 0; i < count; ++i) {
                const auto& from = twin[same ? i : count - 1 - i];
                run[i].base = from.base;
                run[i].direction = from.direction;
            }
            continue;
        }
        const auto rail = run->direction * steps;
        const bool reversed = (run[count - 1].base - run->base).dot(rail) < 0;
        auto at = [&](u32 i) -> auto& { return run[reversed ? count - 1 - i : i]; };
        const auto origin = at(0).base - at(0).direction;
        const auto left = bend(at(0).vertex, rail * -1.f);
        const auto right = bend(at(count - 1).vertex, rail);
        for (u32 i = 0; i < count; ++i) {
            f32 t = (i + 1) / steps;
            // A monotone remap keeps the rows ordered even at maximum bias.
            t += tools.loopPinch * t * (1.f - t) * (1.f - 2.f * t) * 1.8f;
            if (count > 1)
                t += tools.loopBias * t * (1.f - t);
            auto& motion = at(i);
            const auto curve = (left * (1.f - t) + right * t) * (tools.loopCurve * t * (1.f - t));
            motion.base = origin + rail * t + curve;
            if (i == 0)
                plan.amountMin = std::max(plan.amountMin, -0.99f * t * steps);
            if (i == count - 1)
                plan.amountMax = std::min(plan.amountMax, 0.99f * (1.f - t) * steps);
        }
    }
    geom::ApplyAmount(mesh, plan, 0);
    return plan;
}

// Shared sides give the direction around the band. At an open end continue
// across the opposite side of the last quad, without extending the ring.
geom::ModelPlan SegmentStrip(wem::Mesh& mesh, const geom::ElementSet& strip, const geom::ConnectParams& params) {
    const geom::ModelPlan invalid{.refusal = geom::ModelRefusal::NotAdjacent};
    if (strip.faces.size() < 2)
        return invalid;
    if (!mesh.hasConnectivity() && !mesh.ensureConnectivity().ok())
        return {.refusal = geom::ModelRefusal::NoConnectivity};
    const auto& topology = std::as_const(mesh).topology();
    std::vector<u8> selected(topology.faceCount());
    for (const u32 f : strip.faces) {
        if (f >= selected.size() || topology.isDeleted(geom::FaceId(f)))
            return invalid;
        selected[f] = 1;
    }
    geom::ElementSet rails;
    for (const u32 f : strip.faces) {
        u32 sides[4];
        u32 count = 0, shared = 0;
        for (const auto h : topology.fh(geom::FaceId(f))) {
            if (count == 4)
                return invalid;
            const auto across = topology.face(geom::Topology::opposite(h));
            if (across.valid() && selected[across.value()])
                shared |= 1u << count;
            sides[count++] = geom::Topology::edge(h).value();
        }
        const bool even = (shared & 0b0101) != 0;
        const bool odd = (shared & 0b1010) != 0;
        if (count != 4 || even == odd)
            return invalid; // isolated, turning or branching
        rails.edges.push_back(sides[odd ? 1 : 0]);
        rails.edges.push_back(sides[odd ? 3 : 2]);
    }
    rails.edges = SortedUnique(std::move(rails.edges));
    auto plan = geom::PlanConnectEdges(mesh, skinning::BuildPointTable(mesh), rails, params);
    if (plan.refused())
        return plan;
    if (plan.changed != strip.faces.size() * std::max(1u, params.segments))
        return invalid; // two open ends would cut an unselected face

    const auto& result = std::as_const(mesh).topology();
    for (const u32 e : plan.selection.edges)
        for (u32 side = 0; side < 2; ++side) {
            const auto face = result.face(geom::Topology::halfedge(geom::EdgeId(e), side));
            if (face.valid())
                plan.selection.faces.push_back(face.value());
        }
    plan.selection.faces = SortedUnique(std::move(plan.selection.faces));
    plan.selection.edges.clear();
    return plan;
}

/// @p ring of @p document, which is @p mesh, with the copies' under Live Symmetry.
geom::ElementSet RingWithTwins(EditSession& session, u32 mesh, const wem::Mesh& document, geom::ElementSet ring) {
    const std::optional<geom::SymmetryLayout> layout = SymmetryIn(session, mesh, document);
    return layout ? geom::WithCopies(document, *layout, ring) : ring;
}

} // namespace

ToolRefusal RunConnect(const ElementScope& scope, MeshLevel level,
                       const wem::geom::ConnectParams& params) {
    if (level == MeshLevel::Vertex) {
        return PressOverSelection(scope, level, true, [&](wem::Mesh& mesh, const geom::ElementSet& set) {
            return geom::PlanConnectVertices(mesh, skinning::BuildPointTable(mesh), set);
        });
    }
    if (level == MeshLevel::Polygon) {
        const auto result = OpenAmountTool(scope, level, LiveTool::Connect,
            [&](wem::Mesh& mesh, u32 m, const geom::ElementSet& set) {
                geom::ModelPlan plan = SegmentStrip(mesh, set, params);
                MirrorPlan(scope.session, m, mesh, plan);
                return Distribute(mesh, std::move(plan), params.segments, scope.session.ElementToolState());
            });
        if (result.model == geom::ModelRefusal::NotAdjacent || result.model == geom::ModelRefusal::EmptySelection)
            return {.viewer = ViewerRefusal::NeedsQuadStrip};
        return result;
    }
    if (level != MeshLevel::Edge)
        return {.model = wem::geom::ModelRefusal::EmptySelection};
    // At the Edge level the slide is an amount, so it is a preview.
    return OpenAmountTool(scope, level, LiveTool::Connect,
                          [&](wem::Mesh& mesh, u32 m, const geom::ElementSet& set) {
                              auto plan = geom::PlanConnectEdges(mesh, skinning::BuildPointTable(mesh), set, params);
                              MirrorPlan(scope.session, m, mesh, plan);
                              return Distribute(mesh, std::move(plan), params.segments, scope.session.ElementToolState());
                          });
}

ToolRefusal BeginLoopCut(const ElementScope& scope, u32 mesh, u32 edge,
                         const wem::geom::ConnectParams& params) {
    EditSession& session = scope.session;
    // The same ring again while one is open: re-plan it, as `OpenAmountTool`
    // does for the tools that go through it. The captured mesh goes back first,
    // so @p edge -- which was read off the view this gesture renumbered -- is
    // the id that is valid again.
    if (LiveGesture* open = session.LiveToChange(); open && open->tool == LiveTool::LoopCut &&
                                                    open->captured.size() == 1 &&
                                                    open->captured.front().mesh == mesh) {
        // A refusal puts back what the preview showed and leaves it open (AMT-1).
        const f32 amount = open->amount;
        wem::Mesh& document = ModelOf(session).meshes[mesh];
        wem::Mesh shown = document;
        document = *open->captured.front().before;
        if (!geom::IsModelled(document))
            geom::PrepareForModelling(document);
        document.ensureConnectivity();
        const skinning::PointTable points = skinning::BuildPointTable(document);
        const geom::ElementSet ring =
            RingWithTwins(session, mesh, document, geom::EdgeRing(document, points, geom::EdgeId(edge)));
        wem::geom::ModelPlan made = ring.edges.empty() ? wem::geom::ModelPlan{}
                                                       : geom::PlanConnectEdges(document, points, ring, params);
        MirrorPlan(session, mesh, document, made);
        if (ring.edges.empty())
            made.refusal = wem::geom::ModelRefusal::EmptySelection;
        if (made.refused()) {
            document = std::move(shown);
            return {.model = made.refusal};
        }
        open->plans[0] = Distribute(document, std::move(made), params.segments, session.ElementToolState());
        session.NoteLiveReshape(mesh);
        SetLiveAmount(session, amount);
        return {};
    }
    session.Settle();
    const PreparedMesh* view = scope.views.Of(mesh);
    if (!view)
        return {.viewer = ViewerRefusal::MeshChanged};
    // The ring the cut crosses, taken on the view before anything is written.
    const geom::ElementSet ring =
        geom::EdgeRing(view->View(ModelOf(session), mesh), view->points, geom::EdgeId(edge));
    if (ring.edges.empty())
        return {.model = wem::geom::ModelRefusal::EmptySelection};
    LiveGesture gesture;
    // Its own tool, not Connect: a Connect re-plans from the edge selection, and
    // this one is planned over the ring of the edge that was clicked.
    gesture.tool = LiveTool::LoopCut;
    gesture.level = MeshLevel::Edge;
    gesture.selectionBefore = session.ElementPicks();
    const ToolRefusal written = CaptureAndWrite(scope, {mesh}, gesture.captured);
    if (written.Refused())
        return written;
    wem::Mesh& document = ModelOf(session).meshes[mesh];
    wem::geom::ModelPlan plan = geom::PlanConnectEdges(document, skinning::BuildPointTable(document),
                                                       RingWithTwins(session, mesh, document, ring), params);
    MirrorPlan(session, mesh, document, plan);
    plan = Distribute(document, std::move(plan), params.segments, session.ElementToolState());
    if (plan.refused()) {
        Restore(session, gesture.captured);
        return {.model = plan.refusal};
    }
    gesture.plans.push_back(std::move(plan));
    session.BeginLive(std::move(gesture), /*reshaped=*/true);
    return {};
}

ToolRefusal RunSlice(const ElementScope& scope, MeshLevel level, const wem::geom::SliceParams& params, bool fill) {
    return PressOverMeshes(scope, level, true, [&](wem::Mesh& mesh, const geom::ElementSet& faces) {
        wem::geom::ModelPlan plan = geom::PlanSlice(mesh, faces, params);
        if (!fill || params.mode != geom::SliceMode::Remove || plan.refused() || plan.touchedEdges.empty())
            return plan;
        wem::geom::ModelPlan caps = element_detail::CapLoops(mesh, plan.touchedEdges, true);
        if (caps.refused())
            return caps;
        plan.changed += caps.changed;
        plan.changedFaces.insert(plan.changedFaces.end(), caps.changedFaces.begin(), caps.changedFaces.end());
        plan.selection = std::move(caps.selection);
        return plan;
    });
}

ToolRefusal BeginCut(const ElementScope& scope, u32 mesh) {
    EditSession& session = scope.session;
    session.Settle();
    LiveGesture gesture;
    gesture.tool = LiveTool::Cut;
    gesture.level = session.Level();
    gesture.selectionBefore = session.ElementPicks();
    // Each segment finishes itself as it is cut, so Apply only journals what
    // the chain left: one entry for the whole cut (§3.14).
    gesture.finished = true;
    gesture.planSelects = false;
    const ToolRefusal written = CaptureAndWrite(scope, {mesh}, gesture.captured);
    if (written.Refused())
        return written;
    // The segments renumber the mesh; Apply finds the selection again where it
    // stood before the first (CUT-6).
    if (const ElementSelection* picks = gesture.selectionBefore.Find(mesh))
        gesture.places.push_back(PlacesOf(*picks, ModelOf(session).meshes[mesh]));
    else
        gesture.places.emplace_back();
    session.BeginLive(std::move(gesture), /*reshaped=*/true);
    return {};
}

ToolRefusal ReplayCut(EditSession& session, u32 mesh, std::span<const CutStep> steps) {
    const auto* live = session.Live();
    if (!live || live->tool != LiveTool::Cut || live->captured.empty() ||
        live->captured.front().mesh != mesh)
        return {.model = wem::geom::ModelRefusal::EmptySelection};
    // Rebuild on a copy and publish only once. Each finish renumbers the next step's input.
    const auto& capture = live->captured.front();
    const auto& base = capture.prepared ? capture.prepared : capture.before;
    if (!base)
        return {.viewer = ViewerRefusal::MeshChanged};
    auto trial = *base;
    trial.ensureConnectivity();
    for (const auto& step : steps) {
        auto plan = geom::PlanCut(trial, step.from, step.to, step.plane);
        if (plan.refused())
            return {.model = plan.refusal};
        geom::FinishTool(trial, plan, session.ElementToolState().creaseAngle * kDegrees);
        // Each segment is mirrored as it is cut: the next one's ids are of that.
        Resymmetrize(session, mesh, trial);
    }
    ModelOf(session).meshes[mesh] = std::move(trial);
    session.NoteLiveReshape(mesh);
    return {};
}

ToolRefusal RunCutSegment(const ElementScope& scope, u32 mesh, const wem::geom::CutPoint& from,
                          const wem::geom::CutPoint& to, const Vector3f& plane, u32* end) {
    EditSession& session = scope.session;
    if (!session.HasLive())
        return {.model = wem::geom::ModelRefusal::EmptySelection};
    wem::Mesh& document = ModelOf(session).meshes[mesh];
    // On a copy: a cut can split the clicked edges before it finds it has
    // nothing to cut, and a refusal must leave the chain's mesh as it was.
    wem::Mesh cut = document;
    wem::geom::ModelPlan plan = geom::PlanCut(cut, from, to, plane);
    if (plan.refused())
        return {.model = plan.refusal};
    document = std::move(cut);
    // Finishing renumbers, and the plan's selection is renumbered with it.
    geom::FinishTool(document, plan, session.ElementToolState().creaseAngle * kDegrees);
    u32 reached = plan.selection.vertices.empty() ? wem::kInvalidIndex : plan.selection.vertices.front();
    // Live Symmetry mirrors the segment at once, and the chain goes on from
    // where it ended.
    ElementSelection at;
    if (reached != wem::kInvalidIndex)
        at.vertices.SetAll({reached});
    const SelectionPlaces place = PlacesOf(at, document);
    if (Resymmetrize(session, mesh, document)) {
        SelectAt(at, place, document);
        reached = at.vertices.Empty() ? wem::kInvalidIndex : at.vertices.Items().front();
    }
    session.NoteLiveReshape(mesh);
    if (end)
        *end = reached;
    return {};
}

// ---- The rest of the Topology group ---------------------------------------------------

wem::geom::LimitedDissolveParams DissolveParamsOf(const ElementTools& tools) {
    wem::geom::LimitedDissolveParams params;
    params.angle = tools.dissolveAngle * kDegrees;
    params.delimitFlagged = tools.dissolveFlagged;
    return params;
}

JoinCount CountToPolygons(CountInput input, const wem::geom::LimitedDissolveParams& params) {
    JoinCount count;
    for (CountInput::Mesh& mesh : input.meshes) {
        const std::vector<u32>& faces = mesh.faces.faces;
        // "of": the interior edges between two of the faces.
        const geom::Topology& topology = std::as_const(mesh.copy).topology();
        for (u32 e = 0; e < topology.edgeCount(); ++e) {
            if (topology.isDeleted(geom::EdgeId(e)) || topology.isBoundary(geom::EdgeId(e)))
                continue;
            const geom::HalfedgeId h = geom::Topology::halfedge(geom::EdgeId(e), 0);
            const u32 a = topology.face(h).value(), b = topology.face(geom::Topology::opposite(h)).value();
            if (std::binary_search(faces.begin(), faces.end(), a) && std::binary_search(faces.begin(), faces.end(), b))
                ++count.of;
        }
        wem::geom::ModelPlan plan = geom::PlanLimitedDissolve(mesh.copy, mesh.faces, params);
        if (!plan.refused()) {
            count.joined += plan.changed;
            if (!plan.dissolvedEdges.empty())
                count.going.push_back({mesh.mesh, std::move(plan.dissolvedEdges)});
        }
    }
    return count;
}

JoinCount CountToPolygons(const ElementScope& scope, MeshLevel level, const wem::geom::LimitedDissolveParams& params) {
    return CountToPolygons(TakeCountInput(scope, level), params);
}

ToolRefusal RunToPolygons(const ElementScope& scope, MeshLevel level, const wem::geom::LimitedDissolveParams& params) {
    return PressOverMeshes(scope, level, true, [&](wem::Mesh& mesh, const geom::ElementSet& faces) {
        return geom::PlanLimitedDissolve(mesh, faces, params);
    });
}

ToolRefusal RunRetriangulate(const ElementScope& scope, MeshLevel level) {
    return PressOverMeshes(scope, level, false, [&](wem::Mesh& mesh, const geom::ElementSet& faces) {
        return geom::PlanRetriangulate(mesh, faces);
    });
}

ToolRefusal RunSubdivide(const ElementScope& scope, MeshLevel level, const wem::geom::SubdivideParams& params) {
    if (level != MeshLevel::Mesh && level != MeshLevel::Polygon)
        return {.model = wem::geom::ModelRefusal::EmptySelection};
    return PressOverMeshes(scope, level, true, [&](wem::Mesh& mesh, const geom::ElementSet& faces) {
        return geom::PlanSubdivide(mesh, faces, params);
    });
}

ToolRefusal RunSmooth(const ElementScope& scope, MeshLevel level, const wem::geom::SmoothParams& params) {
    const auto plan = [&](wem::Mesh& mesh, const geom::ElementSet& set) { return geom::PlanSmooth(mesh, set, params); };
    if (level == MeshLevel::Vertex)
        return PressOverSelection(scope, level, false, plan);
    if (level != MeshLevel::Mesh && level != MeshLevel::Polygon)
        return {.model = wem::geom::ModelRefusal::EmptySelection};
    return PressOverMeshes(scope, level, false, plan);
}

ToolRefusal RunNormals(const ElementScope& scope, MeshLevel level, bool outside, f32 angle) {
    if (level != MeshLevel::Mesh && level != MeshLevel::Polygon)
        return {.model = wem::geom::ModelRefusal::EmptySelection};
    return PressOverMeshes(scope, level, outside, [&](wem::Mesh& mesh, const geom::ElementSet& faces) {
        wem::geom::ModelPlan plan;
        plan.renumbers = false;
        if (outside) {
            plan = geom::PlanOrientOutward(mesh, faces);
            if (plan.refused())
                return plan;
        }
        // Every face asked for is re-shaded, whether or not it turned.
        const geom::Topology& topology = std::as_const(mesh).topology();
        std::vector<u8> asked(topology.faceCount(), faces.faces.empty() ? 1 : 0);
        for (const u32 f : faces.faces)
            if (f < asked.size())
                asked[f] = 1;
        std::vector<geom::FaceId> shaded;
        for (u32 f = 0; f < topology.faceCount(); ++f)
            if (asked[f] && !topology.isDeleted(geom::FaceId(f)))
                shaded.push_back(geom::FaceId(f));
        // The angle is stated as flags on the edges between two asked faces,
        // or the next re-shade would forget it; then the flags shade.
        std::vector<geom::EdgeId> between;
        for (u32 e = 0; e < topology.edgeCount(); ++e) {
            const geom::HalfedgeId h = geom::Topology::halfedge(geom::EdgeId(e), 0);
            const geom::FaceId a = topology.face(h);
            const geom::FaceId b = topology.face(geom::Topology::opposite(h));
            if (a.valid() && b.valid() && asked[a.index()] && asked[b.index()])
                between.push_back(geom::EdgeId(e));
        }
        geom::MarkSharpByAngle(mesh, between, angle);
        geom::RecomputeNormals(mesh, shaded, geom::ShadingAngle(mesh));
        if (mesh.attributes.has(geom::names::kTangent, geom::Domain::Halfedge))
            geom::RecomputeTangents(mesh, shaded, 0);
        for (const geom::FaceId f : shaded)
            plan.changedFaces.push_back(f.value());
        std::sort(plan.changedFaces.begin(), plan.changedFaces.end());
        plan.changedFaces.erase(std::unique(plan.changedFaces.begin(), plan.changedFaces.end()), plan.changedFaces.end());
        return plan;
    });
}

ToolRefusal RunTriangulate(const ElementScope& scope, MeshLevel level) {
    return PressOverMeshes(scope, level, true, [&](wem::Mesh& mesh, const geom::ElementSet& faces) {
        return geom::PlanTriangulate(mesh, faces);
    });
}

ToolRefusal RunTurn(const ElementScope& scope, u32 mesh, u32 diagonal) {
    EditSession& session = scope.session;
    session.Settle();
    const PreparedMesh* view = scope.views.Of(mesh);
    if (!view || diagonal >= view->cast.diagonalFace.size())
        return {.model = wem::geom::ModelRefusal::EmptySelection};
    const u32 face = view->cast.diagonalFace[diagonal];
    const u32 a = view->cast.diagonalVertex[diagonal * 2], b = view->cast.diagonalVertex[diagonal * 2 + 1];
    LiveGesture gesture;
    gesture.level = session.Level();
    gesture.selectionBefore = session.ElementPicks();
    gesture.renumbers = false; // rows only (§7.2)
    const ToolRefusal written = CaptureAndWrite(scope, {mesh}, gesture.captured);
    if (written.Refused())
        return written;
    wem::geom::ModelPlan plan =
        geom::PlanTurn(ModelOf(session).meshes[mesh], geom::FaceId(face), geom::VertexId(a), geom::VertexId(b));
    if (plan.refused()) {
        Restore(session, gesture.captured);
        return {.model = plan.refusal};
    }
    gesture.plans.push_back(std::move(plan));
    return Press(session, std::move(gesture));
}

ToolRefusal RunEditTriangulation(const ElementScope& scope, u32 mesh, u32 a, u32 b) {
    EditSession& session = scope.session;
    session.Settle();
    const PreparedMesh* view = scope.views.Of(mesh);
    if (!view || a >= view->points.pointCount || b >= view->points.pointCount)
        return {.model = wem::geom::ModelRefusal::EmptySelection};
    // The polygon both corners are on: a member of each point, one face.
    const wem::Mesh& seen = view->View(ModelOf(session), mesh);
    const geom::Topology& topology = seen.topology();
    u32 face = wem::kInvalidIndex, va = wem::kInvalidIndex, vb = wem::kInvalidIndex;
    for (const u32 x : view->points.membersOf(a)) {
        for (const geom::FaceId f : topology.vf(geom::VertexId(x))) {
            if (!f.valid() || face != wem::kInvalidIndex)
                continue;
            for (const geom::HalfedgeId h : topology.fh(f)) {
                const u32 corner = topology.to(h).value();
                if (view->points.pointOfVertex(corner) == b) {
                    face = f.value();
                    va = x;
                    vb = corner;
                }
            }
        }
    }
    if (face == wem::kInvalidIndex)
        return {.model = wem::geom::ModelRefusal::NotOneFace};
    LiveGesture gesture;
    gesture.level = session.Level();
    gesture.selectionBefore = session.ElementPicks();
    gesture.renumbers = false; // rows only (§7.2)
    const ToolRefusal written = CaptureAndWrite(scope, {mesh}, gesture.captured);
    if (written.Refused())
        return written;
    wem::geom::ModelPlan plan = geom::PlanEditTriangulation(ModelOf(session).meshes[mesh], geom::FaceId(face),
                                                            geom::VertexId(va), geom::VertexId(vb));
    if (plan.refused()) {
        Restore(session, gesture.captured);
        return {.model = plan.refusal};
    }
    gesture.plans.push_back(std::move(plan));
    return Press(session, std::move(gesture));
}

// ---- The live write ------------------------------------------------------------------

LiveSpans FillLiveSpans(const wem::Mesh& mesh, const wem::DrawnElements& drawn, u32 secondSet) {
    LiveSpans out;
    const auto& attributes = mesh.attributes;
    const auto positions = attributes.get<const Vector3f>(geom::names::kPosition, geom::Domain::Vertex);
    const auto cornerNormals = attributes.get<const Vector3f>(geom::names::kNormal, geom::Domain::Halfedge);
    const auto vertexNormals = attributes.get<const Vector3f>(geom::names::kNormal, geom::Domain::Vertex);
    const auto cornerTangents = attributes.get<const Vector4f>(geom::names::kTangent, geom::Domain::Halfedge);
    const auto vertexTangents = attributes.get<const Vector4f>(geom::names::kTangent, geom::Domain::Vertex);
    const auto cornerUv0 = attributes.get<const Vector2f>(geom::names::uv(0), geom::Domain::Halfedge);
    const auto vertexUv0 = attributes.get<const Vector2f>(geom::names::uv(0), geom::Domain::Vertex);
    const auto cornerUv1 = attributes.get<const Vector2f>(geom::names::uv(secondSet), geom::Domain::Halfedge);
    const auto vertexUv1 = attributes.get<const Vector2f>(geom::names::uv(secondSet), geom::Domain::Vertex);
    const bool second = !cornerUv1.empty() || !vertexUv1.empty();
    const usize count = drawn.vertices.size();
    out.positions.resize(count);
    out.normals.resize(count);
    out.tangents.resize(count);
    out.uvs.resize(count);
    if (second)
        out.uvs1.resize(count);
    for (usize i = 0; i < count; ++i) {
        const u32 v = drawn.vertices[i];
        const geom::HalfedgeId h = i < drawn.halfedges.size() ? drawn.halfedges[i] : geom::HalfedgeId{};
        out.positions[i] = v < positions.size() ? positions[v] : Vector3f{0, 0, 0};
        out.normals[i] = ReadAt(cornerNormals, vertexNormals, h, v, Vector3f{0, 0, 1});
        out.tangents[i] = ReadAt(cornerTangents, vertexTangents, h, v, Vector4f{1, 0, 0, 1});
        out.uvs[i] = ReadAt(cornerUv0, vertexUv0, h, v, Vector2f{0, 0});
        if (second)
            out.uvs1[i] = ReadAt(cornerUv1, vertexUv1, h, v, Vector2f{0, 0});
    }
    return out;
}

LiveSpans FillEverySet(const wem::Mesh& mesh, const wem::DrawnElements& drawn, u32 sets) {
    LiveSpans out;
    const auto& attributes = mesh.attributes;
    const usize count = drawn.vertices.size();
    const auto corner = [&](usize i) {
        return i < drawn.halfedges.size() ? drawn.halfedges[i] : geom::HalfedgeId{};
    };
    // Each layer read through the drawn corners, or nothing where the mesh
    // has none.
    const auto read = [&]<class T>(std::vector<T>& into, const std::string& name) {
        const auto perCorner = attributes.get<const T>(name, geom::Domain::Halfedge);
        const auto perVertex = attributes.get<const T>(name, geom::Domain::Vertex);
        if (perCorner.empty() && perVertex.empty())
            return;
        into.resize(count);
        for (usize i = 0; i < count; ++i)
            into[i] = ReadAt(perCorner, perVertex, corner(i), drawn.vertices[i], T{});
    };
    const auto positions = attributes.get<const Vector3f>(geom::names::kPosition, geom::Domain::Vertex);
    out.positions.resize(count);
    for (usize i = 0; i < count; ++i)
        out.positions[i] = drawn.vertices[i] < positions.size() ? positions[drawn.vertices[i]] : Vector3f{0, 0, 0};
    read(out.normals, geom::names::kNormal);
    read(out.tangents, geom::names::kTangent);
    for (u32 set = 0; set < sets; ++set) {
        std::vector<Vector2f> values;
        read(values, geom::names::uv(set));
        if (set == 0)
            out.uvs = std::move(values);
        else if (set == 1)
            out.uvs1 = std::move(values);
        else
            out.laterUvs.push_back(std::move(values));
    }
    return out;
}

} // namespace whiteout::flakes::edit
