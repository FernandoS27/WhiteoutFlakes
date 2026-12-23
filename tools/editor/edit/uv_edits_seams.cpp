// The UV workspace's edits, seams (uv_edits.h).

#include "edit/element_edits.h"
#include "edit/element_view.h"
#include "edit/geometry_edits.h"
#include "edit/uv_edit.h"
#include "edit/uv_edits.h"
#include "edit/uv_edits_shared.h"
#include "edit/uv_pick.h"
#include "edit/uv_state.h"
#include "export/uv_charts.h"
#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/geometry/attributes.h>
#include <whiteout/models/wem/geometry/ids.h>
#include <whiteout/models/wem/geometry/mesh.h>
#include <whiteout/models/wem/geometry/select.h>
#include <whiteout/models/wem/geometry/topology.h>
#include <whiteout/models/wem/geometry/uv/islands.h>
#include <whiteout/models/wem/geometry/uv/seams.h>
#include <whiteout/models/wem/profile.h>

#include <algorithm>
#include <cstring>
#include <set>
#include <span>
#include <utility>
#include <vector>

namespace whiteout::flakes::edit {

namespace geom = ::whiteout::models::wem::geom;
namespace uv = ::whiteout::models::wem::geom::uv;

using uv_detail::ModelOf;
using uv_detail::SetOf;
using uv_detail::MethodOf;
using uv_detail::LevelOf;
using uv_detail::ViewMesh;
using uv_detail::Sorted;
using uv_detail::SelectedFaces;
using uv_detail::SelectedMeshEdges;
using uv_detail::VertexMirror;
using uv_detail::PartName;
using uv_detail::LiveResolve;
using uv_detail::LiveNotice;
using uv_detail::SewJoins;
using uv_detail::CloseCuts;
using uv_detail::SelectedMeshes;
using uv_detail::OverSelection;
using uv_detail::ApplySeams;
using uv_detail::SeamsInside;

// ---- Seams ------------------------------------------------------------------------------

namespace {

/// @p edges and, with Mirror on, each one's mirror (§5.1): the edge joining
/// its two ends' mirrors, found on @p document as the marks are written. Only
/// the edges asked for: the marks already made elsewhere stay one-sided.
/// @p missing counts those with no twin, on a mesh that has a mirror at all.
std::vector<u32> WithMirrors(const ElementScope& scope, const wem::Mesh& document, std::span<const u32> edges,
                             u32& missing) {
    std::vector<u32> all(edges.begin(), edges.end());
    missing = 0;
    if (!scope.session.UvView().mirror)
        return all;
    const std::vector<u32> mirror = VertexMirror(document);
    if (mirror.empty())
        return all;
    const geom::Topology& topology = document.topology();
    for (const u32 e : edges) {
        const geom::HalfedgeId h = geom::Topology::halfedge(geom::EdgeId(e), 0);
        const u32 a = topology.from(h).value();
        const u32 b = topology.to(h).value();
        geom::HalfedgeId twin;
        if (a < mirror.size() && b < mirror.size() && mirror[a] != wem::kInvalidIndex &&
            mirror[b] != wem::kInvalidIndex)
            twin = topology.findHalfedge(geom::VertexId(mirror[a]), geom::VertexId(mirror[b]));
        if (twin.valid())
            all.push_back(geom::Topology::edge(twin).value());
        else
            ++missing;
    }
    return Sorted(std::move(all));
}

} // namespace

namespace uv_detail {

std::vector<u32> MarkedWith(const ElementScope& scope, const wem::Mesh& mesh, std::span<const u32> edges) {
    u32 missing = 0;
    return WithMirrors(scope, mesh, edges, missing);
}

/// Every mark and clear, one body: @p edges and their mirrors marked or
/// cleared on @p document, then Live's answer to it (R§4.5).
UvRefusal ApplySeams(const ElementScope& scope, u32 m, wem::Mesh& document, std::span<const u32> edges, bool mark) {
    const u32 set = SetOf(scope);
    u32 missing = 0;
    const std::vector<u32> all = WithMirrors(scope, document, edges, missing);
    std::vector<geom::EdgeId> ids;
    for (const u32 e : all)
        ids.push_back(geom::EdgeId(e));
    uv::EnsureUvSet(document, set);
    uv::ApplyMarks(document, set, ids, mark);
    UvRefusal said;
    if (mark) {
        said = LiveNotice(m, document, LiveResolve(scope, document, all, set));
    } else {
        // A clear sews whatever Live says (R§4.5, W17): the cut is what both
        // views draw, so a clear that left it would look like nothing done.
        const u32 closed = CloseCuts(document, all, set, MethodOf(scope));
        if (closed != wem::kInvalidIndex)
            said = {"edit.uv.seam.left_closed", 0, 0, PartName(document, closed)};
    }
    // What Live left waits on a button; a gap in the mirror is only said
    // (R§13 W11): the artist finishes the other side by hand.
    if (!said.Refused() && missing != 0) {
        const u32 asked = static_cast<u32>(edges.size());
        said = {"edit.uv.mirror.partial", asked - missing, asked};
    }
    return said;
}

} // namespace uv_detail

UvRefusal MarkEdges(const ElementScope& scope, u32 mesh, std::span<const u32> edges, bool mark) {
    if (edges.empty())
        return {"edit.uv.refused.empty_selection"};
    scope.session.Settle();
    UvEdit edit;
    const u32 meshes[] = {mesh};
    if (const UvRefusal refused = BeginUvEdit(scope, meshes, edit); refused.Refused())
        return refused;
    wem::Mesh& document = ModelOf(scope.session).meshes[mesh];
    const UvRefusal said = ApplySeams(scope, mesh, document, edges, mark);
    CommitUvEdit(scope, edit);
    // Done, and said: the marks are in, and Live left some for later.
    return said;
}

namespace {

/// A seam as the views draw one: marked, or a cut the two faces' corners
/// disagree across -- the file's own, or one whose mark a clear took and that
/// closing would have left closed.
bool IsSeam(const wem::Mesh& view, u32 set, u32 e) {
    const std::span<const u8> marks = view.attributes.get<const u8>(geom::names::uvSeam(set), geom::Domain::Edge);
    if (e < marks.size() && marks[e] != 0)
        return true;
    const geom::Topology& topology = view.topology();
    return topology.face(geom::Topology::halfedge(geom::EdgeId(e), 0)).valid() &&
           topology.face(geom::Topology::halfedge(geom::EdgeId(e), 1)).valid() &&
           view.attributes.has(geom::names::uv(set), geom::Domain::Halfedge) && !UvSidesAgree(view, set, e);
}

} // namespace

namespace uv_detail {

/// The seams of @p mesh both of whose faces the selection covers, read on
/// @p view.
std::vector<u32> SeamsInside(const ElementScope& scope, u32 mesh, const wem::Mesh& view) {
    std::vector<u32> out;
    if (!view.hasConnectivity())
        return out;
    const std::vector<u32> faces = SelectedFaces(scope, mesh, view);
    const u32 set = SetOf(scope);
    const geom::Topology& topology = view.topology();
    for (u32 e = 0; e < topology.edgeCount(); ++e) {
        if (topology.isDeleted(geom::EdgeId(e)))
            continue;
        const geom::FaceId a = topology.face(geom::Topology::halfedge(geom::EdgeId(e), 0));
        const geom::FaceId b = topology.face(geom::Topology::halfedge(geom::EdgeId(e), 1));
        if (a.valid() && b.valid() && std::binary_search(faces.begin(), faces.end(), a.value()) &&
            std::binary_search(faces.begin(), faces.end(), b.value()) && IsSeam(view, set, e))
            out.push_back(e);
    }
    return out;
}

} // namespace uv_detail

namespace {

/// Marks or clears @p edges of each of @p meshes, one entry for all of them:
/// each mesh's edges in turn inside one edit, as the gate asks of every command.
UvRefusal SeamsOnMeshes(const ElementScope& scope, std::span<const u32> meshes,
                        const std::vector<std::vector<u32>>& edges, bool mark) {
    UvEdit edit;
    if (const UvRefusal refused = BeginUvEdit(scope, meshes, edit); refused.Refused())
        return refused;
    bool any = false;
    UvRefusal said;
    for (std::size_t i = 0; i < meshes.size(); ++i) {
        if (edges[i].empty())
            continue;
        any = true;
        wem::Mesh& document = ModelOf(scope.session).meshes[meshes[i]];
        UvRefusal one = ApplySeams(scope, meshes[i], document, edges[i], mark);
        if (!said.Refused())
            said = std::move(one);
    }
    if (!any) {
        for (const MeshGeometryEdit::Change& change : edit.changes)
            if (change.before)
                ModelOf(scope.session).meshes[change.mesh] = *change.before;
        return {"edit.uv.refused.empty_selection"};
    }
    CommitUvEdit(scope, edit);
    return said;
}

} // namespace

UvRefusal MarkSelection(const ElementScope& scope, bool mark) {
    const std::vector<u32> meshes = SelectedMeshes(scope);
    if (meshes.empty())
        return {"edit.uv.refused.empty_selection"};
    scope.session.Settle();
    // Clearing on faces means the seams inside them; their border, which
    // would sew them to what is round them, only when none is.
    const UvLevel level = LevelOf(scope);
    if (!mark && (level == UvLevel::Face || level == UvLevel::Island)) {
        std::vector<std::vector<u32>> inside;
        bool any = false;
        for (const u32 m : meshes) {
            const wem::Mesh* view = ViewMesh(scope, m);
            inside.push_back(view ? SeamsInside(scope, m, *view) : std::vector<u32>{});
            any = any || !inside.back().empty();
        }
        if (any)
            return SeamsOnMeshes(scope, meshes, inside, false);
    }
    std::vector<std::vector<u32>> edges;
    bool seams = false;
    for (const u32 m : meshes) {
        const wem::Mesh* view = ViewMesh(scope, m);
        edges.push_back(view ? SelectedMeshEdges(scope, m, *view) : std::vector<u32>{});
        // A clear takes the seams among them, and says so when there are none:
        // something is selected, so "select something" would be wrong.
        if (!mark && view)
            std::erase_if(edges.back(), [&](u32 e) { return !IsSeam(*view, SetOf(scope), e); });
        seams = seams || !edges.back().empty();
    }
    if (!mark && !seams)
        return {"edit.uv.refused.no_seams"};
    return SeamsOnMeshes(scope, meshes, edges, mark);
}

UvRefusal MarkAroundCmd(const ElementScope& scope) {
    const std::vector<u32> meshes = SelectedMeshes(scope);
    if (meshes.empty())
        return {"edit.uv.refused.empty_selection"};
    scope.session.Settle();
    // The border of the faces the selection covers, whatever the level: an
    // edge with one side among them and one side not.
    std::vector<std::vector<u32>> edges;
    for (const u32 m : meshes) {
        std::vector<u32> border;
        if (const wem::Mesh* view = ViewMesh(scope, m); view && view->hasConnectivity()) {
            const std::vector<u32> faces = SelectedFaces(scope, m, *view);
            const geom::Topology& topology = view->topology();
            for (const u32 f : faces)
                for (const geom::HalfedgeId h : topology.fh(geom::FaceId(f))) {
                    const geom::FaceId across = topology.face(topology.opposite(h));
                    if (across.valid() && !std::binary_search(faces.begin(), faces.end(), across.value()))
                        border.push_back(geom::Topology::edge(h).value());
                }
        }
        edges.push_back(Sorted(std::move(border)));
    }
    return SeamsOnMeshes(scope, meshes, edges, true);
}

std::vector<u32> LoopOf(const ElementScope& scope, u32 mesh, u32 edge) {
    const PreparedMesh* view = scope.views.Of(mesh);
    const wem::Mesh* at = ViewMesh(scope, mesh);
    if (!view || !at || !at->hasConnectivity())
        return {};
    return geom::EdgeLoop(*at, view->points, geom::EdgeId(edge), geom::JoinDiagonals(*at)).edges;
}

std::vector<u32> PreviewPath(const ElementScope& scope, u32 mesh, u32 from, u32 to, const Vector3f& visible) {
    const PreparedMesh* view = scope.views.Of(mesh);
    const wem::Mesh* at = ViewMesh(scope, mesh);
    if (!view || !at || !at->hasConnectivity())
        return {};
    uv::SeamPathOptions options;
    options.visible = visible;
    const uv::SeamPath path = uv::FindSeamPath(*at, view->points, geom::EdgeId(from), geom::EdgeId(to), options);
    if (path.stopped)
        return {};
    // The library walks between the two; the edge it walks to is the path's
    // too, and a neighbour of @p from is a path of one.
    std::vector<u32> out;
    for (const geom::EdgeId e : path.edges)
        out.push_back(e.value());
    if (std::find(out.begin(), out.end(), to) == out.end())
        out.push_back(to);
    return out;
}

std::vector<u32> UvPathTo(const ElementScope& scope, UvLevel level, u32 mesh, u32 to, const Vector3f& visible) {
    const UvSelections& picks = scope.session.UvPicks();
    const UvSelection* held = picks.Find(mesh);
    const PreparedMesh* prepared = scope.views.Of(mesh);
    const wem::Mesh* view = ViewMesh(scope, mesh);
    const UvPickTarget* target = held ? CachedUvTarget(scope, mesh) : nullptr;
    if (!target || !prepared || !view || !view->hasConnectivity() || held->At(level).Items().empty())
        return {};
    const geom::Topology& topology = view->topology();
    if (level == UvLevel::Face)
        return to < topology.faceCount()
                   ? ShortestPath(MeshLevel::Polygon, held->faces.Items(), to, *view, prepared->points)
                   : std::vector<u32>{};
    if (level == UvLevel::Island || to >= topology.halfedgeCount())
        return {};
    if (level == UvLevel::Edge) {
        const std::vector<u32>& sides = held->edges.Items();
        const bool primary = picks.primaryMesh == mesh && held->edges.Contains(picks.primaryElement);
        const u32 from = primary ? picks.primaryElement : sides.back();
        if (from >= topology.halfedgeCount())
            return {};
        const std::vector<u32> path = PreviewPath(scope, mesh, geom::Topology::edge(geom::HalfedgeId(from)).value(),
                                                  geom::Topology::edge(geom::HalfedgeId(to)).value(), visible);
        return UvSidesOfEdges(*view, target->islands, path);
    }
    // Vertices: over the mesh's own, and back as corners of the islands the
    // two ends are in, so a path along a seam stays on the side it was picked.
    const auto islandOf = [&](u32 corner) {
        const geom::FaceId face = topology.face(geom::HalfedgeId(corner));
        return face.valid() ? target->islands.islandOf(face.value()) : wem::kInvalidIndex;
    };
    std::vector<u32> from;
    std::set<u32> ends{islandOf(to)};
    for (const u32 corner : held->corners.Items())
        if (corner < topology.halfedgeCount()) {
            from.push_back(topology.from(geom::HalfedgeId(corner)).value());
            ends.insert(islandOf(corner));
        }
    std::vector<u32> out;
    for (const u32 v : ShortestPath(MeshLevel::Vertex, from, topology.from(geom::HalfedgeId(to)).value(), *view,
                                    prepared->points)) {
        std::vector<u32> here;
        std::vector<u32> every;
        for (const geom::HalfedgeId h : topology.voh(geom::VertexId(v))) {
            if (!topology.face(h).valid())
                continue;
            every.push_back(h.value());
            if (ends.count(islandOf(h.value())))
                here.push_back(h.value());
        }
        const std::vector<u32>& taken = here.empty() ? every : here;
        out.insert(out.end(), taken.begin(), taken.end());
    }
    return Sorted(std::move(out));
}

UvRefusal Sew(const ElementScope& scope) {
    const std::vector<u32> meshes = SelectedMeshes(scope);
    if (meshes.size() > 1)
        return {"edit.mesh.refused.different_meshes"};
    if (meshes.empty())
        return {"edit.uv.refused.empty_selection"};
    const u32 set = SetOf(scope);
    return OverSelection(scope, [&](u32 m, wem::Mesh& mesh) -> UvRefusal {
        const std::vector<u32> edges = SelectedMeshEdges(scope, m, mesh);
        if (edges.empty())
            return {"edit.uv.refused.empty_selection"};
        uv::EnsureUvSet(mesh, set);
        std::vector<geom::EdgeId> ids;
        for (const u32 e : edges)
            ids.push_back(geom::EdgeId(e));
        uv::ApplyMarks(mesh, set, ids, false);
        SewJoins(mesh, edges, set);
        return {};
    });
}

UvRefusal SeamsFromSkeletonCmd(const ElementScope& scope) {
    const u32 set = SetOf(scope);
    u32 made = 0;
    const UvRefusal refused = OverSelection(
        scope,
        [&](u32 m, wem::Mesh& mesh) -> UvRefusal {
            uv::EnsureUvSet(mesh, set);
            const std::vector<u32> mirror = VertexMirror(mesh);
            const uv::SkeletonSeams seams =
                uv::SeamsFromSkeleton(ModelOf(scope.session), m, mesh, set, mirror);
            if (seams.refusal == uv::SkeletonSeams::Refusal::None)
                ++made;
            return {};
        },
        false);
    if (refused.Refused())
        return refused;
    return made == 0 ? UvRefusal{"edit.uv.refused.no_limbs"} : UvRefusal{};
}

UvRefusal SeamsFromShapeCmd(const ElementScope& scope, f32 detail) {
    if (!ShapeChartsAvailable())
        return {"edit.uv.seams.from_shape.unavailable"};
    const u32 set = SetOf(scope);
    const bool selected = !ActiveUvPicks(scope.session).EmptyAt(LevelOf(scope));
    const char* why = nullptr;
    const UvRefusal refused = OverSelection(
        scope,
        [&](u32 m, wem::Mesh& mesh) -> UvRefusal {
            uv::EnsureUvSet(mesh, set);
            std::vector<geom::FaceId> faces;
            if (selected) {
                for (const u32 f : SelectedFaces(scope, m, mesh))
                    faces.push_back(geom::FaceId(f));
            } else {
                for (u32 f = 0; f < mesh.topology().faceCount(); ++f)
                    if (!mesh.topology().isDeleted(geom::FaceId(f)))
                        faces.push_back(geom::FaceId(f));
            }
            const ChartsResult charts = ChartsFromShape(mesh, faces, set, detail);
            if (!charts.ok())
                why = "edit.uv.seams.from_shape.unavailable";
            return {};
        },
        selected);
    if (refused.Refused())
        return refused;
    return why ? UvRefusal{why} : UvRefusal{};
}

UvRefusal MirrorMarksCmd(const ElementScope& scope) {
    const u32 set = SetOf(scope);
    return OverSelection(
        scope,
        [&](u32, wem::Mesh& mesh) -> UvRefusal {
            uv::EnsureUvSet(mesh, set);
            const std::vector<u32> mirror = VertexMirror(mesh);
            if (!mirror.empty())
                uv::MirrorMarks(mesh, set, mirror);
            return {};
        },
        false);
}

} // namespace whiteout::flakes::edit
