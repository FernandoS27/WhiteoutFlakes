// The UV workspace's edits, unwrap (uv_edits.h).

#include "edit/element_edits.h"
#include "edit/uv_edit.h"
#include "edit/uv_edits.h"
#include "edit/uv_edits_shared.h"
#include "edit/uv_pick.h"
#include "edit/uv_state.h"
#include "whiteout/flakes/types.h"
#include "whiteout/vector_types.h"

#include <whiteout/models/wem/document.h>
#include <whiteout/models/wem/geometry/attributes.h>
#include <whiteout/models/wem/geometry/element_set.h>
#include <whiteout/models/wem/geometry/ids.h>
#include <whiteout/models/wem/geometry/mesh.h>
#include <whiteout/models/wem/geometry/select.h>
#include <whiteout/models/wem/geometry/topology.h>
#include <whiteout/models/wem/geometry/uv/checks.h>
#include <whiteout/models/wem/geometry/uv/flatten.h>
#include <whiteout/models/wem/geometry/uv/islands.h>
#include <whiteout/models/wem/geometry/uv/layout.h>
#include <whiteout/models/wem/geometry/uv/seams.h>
#include <whiteout/models/wem/model.h>
#include <whiteout/models/wem/profile.h>
#include <whiteout/models/wem/skinning/points.h>

#include <algorithm>
#include <cmath>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace whiteout::flakes::edit {

namespace geom = ::whiteout::models::wem::geom;
namespace uv = ::whiteout::models::wem::geom::uv;

using uv_detail::ModelOf;
using uv_detail::SetOf;
using uv_detail::Method;
using uv_detail::MethodOf;
using uv_detail::LevelOf;
using uv_detail::ViewMesh;
using uv_detail::Sorted;
using uv_detail::SelectedFaces;
using uv_detail::IslandsOfFaces;
using uv_detail::SelectedWedges;
using uv_detail::CornersOf;
using uv_detail::SelectedMeshEdges;
using uv_detail::IslandsTouching;
using uv_detail::PartName;
using uv_detail::NewIslandDensity;
using uv_detail::ImageDensity;
using uv_detail::PlaceNew;
using uv_detail::Flatten;
using uv_detail::WeldAcross;
using uv_detail::StaleCuts;
using uv_detail::SelectedMeshes;
using uv_detail::OverSelection;
using uv_detail::Bounds2;
using uv_detail::ApplySeams;
using uv_detail::OthersOnImage;
using uv_detail::UnwrapFaces;
using uv_detail::kDefaultResolution;

// ---- Unwrap -------------------------------------------------------------------------------

namespace uv_detail {

/// The model's meshes besides @p skip that draw @p image (R§10), offered or
/// not -- the window's mesh list narrows what is worked on, never what shares
/// the texture, and a mesh hidden at rest still has its place on it: copies,
/// as they stand in this edit, else in their views, else joined up here, for
/// what is laid out to keep clear of.
std::vector<wem::Mesh> OthersOnImage(const ElementScope& scope, std::span<const u32> skip, u32 image, u32 set) {
    std::vector<wem::Mesh> out;
    const wem::Document& document = scope.session.Document();
    const u32 model = scope.session.ModelIndex();
    const wem::Model& held = ModelOf(scope.session);
    for (u32 o = 0; o < held.meshes.size(); ++o) {
        if (std::find(skip.begin(), skip.end(), o) != skip.end())
            continue;
        if (UvImageOf(document, model, scope.session.Profile(), o, set) != image)
            continue;
        if (held.meshes[o].hasConnectivity()) {
            out.push_back(held.meshes[o]);
        } else if (const wem::Mesh* view = ViewMesh(scope, o)) {
            out.push_back(*view);
        } else {
            wem::Mesh copy = held.meshes[o];
            if (copy.ensureConnectivity().ok())
                out.push_back(std::move(copy));
        }
    }
    return out;
}

} // namespace uv_detail

namespace {

/// The meshes besides @p m that draw its image: what a new island lands clear of.
std::vector<wem::Mesh> ObstaclesOf(const ElementScope& scope, u32 m, u32 set) {
    const u32 image = UvImageOf(scope.session.Document(), scope.session.ModelIndex(), scope.session.Profile(), m, set);
    const u32 skip[] = {m};
    return OthersOnImage(scope, skip, image, set);
}

} // namespace

namespace uv_detail {

/// Unwraps the islands @p faces are in (R§4.4): a closed one is opened first,
/// down its side away from @p front, what a clear left
/// cutting is closed, and each is flattened and landed as §4.3 says. The
/// notice for an added seam goes in @p said, once. @p obstacles are the other
/// meshes on its image, which a new island lands clear of.
void UnwrapFaces(u32 m, wem::Mesh& mesh, std::span<const u32> faces, u32 set, Method method, const Vector3f& front,
                 UvRefusal& said,
                 std::span<wem::Mesh> obstacles) {
    uv::UvIslands islands = uv::BuildUvIslands(mesh, set);
    std::vector<u32> list = IslandsOfFaces(islands, faces);

    std::vector<geom::EdgeId> added;
    u32 closedFace = wem::kInvalidIndex;
    std::optional<wem::skinning::PointTable> points;
    for (const u32 island : list) {
        if (island >= islands.closed.size() || !islands.closed[island])
            continue;
        if (!points)
            points = wem::skinning::BuildPointTable(mesh);
        std::vector<geom::FaceId> region;
        for (const u32 f : islands.facesOf(island))
            region.push_back(geom::FaceId(f));
        uv::SeamPathOptions options;
        options.visible = front;
        const uv::SeamPath path = uv::ClosingSeam(mesh, *points, region, options);
        if (path.stopped)
            continue;
        added.insert(added.end(), path.edges.begin(), path.edges.end());
        if (closedFace == wem::kInvalidIndex)
            closedFace = islands.facesOf(island).front();
    }
    if (!added.empty()) {
        uv::ApplyMarks(mesh, set, added, true);
        islands = uv::BuildUvIslands(mesh, set);
        list = IslandsOfFaces(islands, faces);
    }
    // What a clear left cutting is closed first, so each island is the
    // one its marks describe.
    std::vector<u32> firsts;
    for (const u32 island : list)
        firsts.push_back(islands.facesOf(island).front());
    for (const u32 face : firsts) {
        const uv::UvIslands now = uv::BuildUvIslands(mesh, set);
        const std::vector<u32> stale = StaleCuts(mesh, now, now.islandOf(face), set);
        if (!stale.empty())
            WeldAcross(mesh, now, stale, set);
    }
    islands = uv::BuildUvIslands(mesh, set);
    list = IslandsOfFaces(islands, faces);
    std::vector<u32> unsettled;
    Flatten(mesh, islands, list, set, method, obstacles, &unsettled);
    if (closedFace != wem::kInvalidIndex && !said.Refused()) {
        said = {"edit.uv.unwrap.closing_seam", 0, 0, PartName(mesh, closedFace)};
        said.next.kind = UvNextKind::Select;
        UvNext::Part part{m, {}, {}};
        for (const geom::EdgeId e : added)
            part.edges.push_back(e.value());
        said.next.parts.push_back(std::move(part));
    }
    // Named, since a map the solve did not finish may hold a fold (U6.2).
    if (!unsettled.empty() && !said.Refused()) {
        said = {"edit.uv.unwrap.unsettled", static_cast<u32>(unsettled.size()), 0, PartName(mesh, unsettled.front())};
        said.next.kind = UvNextKind::Select;
        said.next.parts.push_back({m, {}, unsettled});
    }
}

} // namespace uv_detail

u32 ClearFileSeamsInside(wem::Mesh& mesh, std::span<const u32> faces, u32 set) {
    if (!mesh.attributes.has(geom::names::uvFileSeam(set), geom::Domain::Edge))
        return 0;
    const std::span<const u8> file = mesh.attributes.get<const u8>(geom::names::uvFileSeam(set), geom::Domain::Edge);
    const geom::Topology& topology = std::as_const(mesh).topology();
    std::vector<geom::EdgeId> inside;
    for (u32 e = 0; e < file.size() && e < topology.edgeCount(); ++e) {
        if (file[e] == 0)
            continue;
        const geom::FaceId a = topology.face(geom::Topology::halfedge(geom::EdgeId(e), 0));
        const geom::FaceId b = topology.face(geom::Topology::halfedge(geom::EdgeId(e), 1));
        if (a.valid() && b.valid() && std::binary_search(faces.begin(), faces.end(), a.value()) &&
            std::binary_search(faces.begin(), faces.end(), b.value()))
            inside.push_back(geom::EdgeId(e));
    }
    uv::ApplyMarks(mesh, set, inside, false);
    return static_cast<u32>(inside.size());
}

namespace {

/// U on faces (§4.3 U1): new pieces, where Re-solve keeps the old ones.
UvRefusal UnwrapPieces(const ElementScope& scope) {
    const u32 set = SetOf(scope);
    UvRefusal said;
    u32 cleared = 0;
    u32 pieces = 0;
    const UvRefusal refused = OverSelection(
        scope,
        [&](u32 m, wem::Mesh& mesh) -> UvRefusal {
            uv::EnsureUvSet(mesh, set);
            const std::vector<u32> faces = SelectedFaces(scope, m, mesh);
            cleared += ClearFileSeamsInside(mesh, faces, set);
            std::vector<geom::EdgeId> border;
            for (const u32 e : SelectedMeshEdges(scope, m, mesh))
                border.push_back(geom::EdgeId(e));
            uv::ApplyMarks(mesh, set, border, true);
            // Their old map goes: every corner at the origin, so the marks
            // alone cut them, and the spot they held is free for them. A piece
            // with a pin keeps its map, and is solved round its pins where
            // they are, as a pin has always held through Unwrap.
            const std::span<Vector2f> uvs = mesh.attributes.getOrCreate<Vector2f>(
                geom::names::uv(set), geom::Domain::Halfedge, geom::AttrType::F32x2);
            const std::span<const u8> pins =
                mesh.attributes.get<const u8>(geom::names::uvPin(set), geom::Domain::Halfedge);
            const geom::Topology& topology = std::as_const(mesh).topology();
            const uv::UvIslands pieces0 = uv::BuildUvIslands(mesh, set);
            std::vector<u8> held(pieces0.count, 0);
            for (const u32 f : faces)
                for (const geom::HalfedgeId h : topology.fh(geom::FaceId(f)))
                    if (h.index() < pins.size() && pins[h.index()] != 0 && pieces0.islandOf(f) < held.size())
                        held[pieces0.islandOf(f)] = 1;
            for (const u32 f : faces)
                if (const u32 piece = pieces0.islandOf(f); piece >= held.size() || !held[piece])
                    for (const geom::HalfedgeId h : topology.fh(geom::FaceId(f)))
                        uvs[h.index()] = Vector2f{0.0f, 0.0f};
            std::vector<wem::Mesh> obstacles = ObstaclesOf(scope, m, set);
            UnwrapFaces(m, mesh, faces, set, MethodOf(scope), UvFrontOf(scope.session.Document()), said, obstacles);
            pieces += static_cast<u32>(IslandsOfFaces(uv::BuildUvIslands(mesh, set), faces).size());
            return {};
        },
        true, true);
    if (refused.Refused())
        return refused;
    // The closing seam first: its button selects it.
    if (said.Refused() || cleared == 0)
        return said;
    return {"edit.uv.unwrap.cleared", pieces, cleared};
}

} // namespace

UvRefusal Unwrap(const ElementScope& scope) {
    const UvLevel level = LevelOf(scope);
    if ((level == UvLevel::Face || level == UvLevel::Island) && !ActiveUvPicks(scope.session).EmptyAt(level))
        return UnwrapPieces(scope);
    return ReSolve(scope);
}

UvRefusal ReSolve(const ElementScope& scope) {
    const u32 set = SetOf(scope);
    const UvLevel level = LevelOf(scope);
    const bool selected = !ActiveUvPicks(scope.session).EmptyAt(level);
    UvRefusal said;
    bool worked = false;
    const UvRefusal refused = OverSelection(
        scope,
        [&](u32 m, wem::Mesh& mesh) -> UvRefusal {
            uv::EnsureUvSet(mesh, set);
            // The faces whose islands unwrap: faces stay put while seams go in,
            // islands do not.
            std::vector<u32> faces;
            if (selected) {
                faces = SelectedFaces(scope, m, mesh);
                if (level == UvLevel::Face) {
                    // Exactly the selected faces: their border is cut in the same
                    // step, so the region comes out as its own island (R§4.4).
                    std::vector<geom::EdgeId> border;
                    for (const u32 e : SelectedMeshEdges(scope, m, mesh))
                        border.push_back(geom::EdgeId(e));
                    uv::ApplyMarks(mesh, set, border, true);
                }
            } else {
                const uv::UvIslands islands = uv::BuildUvIslands(mesh, set);
                // Every island a mark has not yet cut: a slit whose two sides
                // still agree -- the dashed mark (§5.1) -- is exactly an edit
                // Unwrap has not run over since it was made.
                std::vector<u32> pending;
                for (u32 e = 0; e < mesh.topology().edgeCount(); ++e)
                    if (UvMarkPending(mesh, islands, set, e))
                        pending.push_back(e);
                std::vector<u32> list = IslandsTouching(mesh, islands, pending);
                // And every island with no map at all -- new geometry, a
                // cleared set -- which no mark has to ask for. A flat colour
                // is laid out on purpose, and waits to be asked (U3).
                for (u32 island = 0; island < islands.count; ++island)
                    if (uv::IslandHasNoMap(mesh, islands, island, set))
                        list.push_back(island);
                for (const u32 island : Sorted(std::move(list)))
                    faces.push_back(islands.facesOf(island).front());
            }
            if (faces.empty())
                return {};
            worked = true;
            std::vector<wem::Mesh> obstacles = ObstaclesOf(scope, m, set);
            UnwrapFaces(m, mesh, faces, set, MethodOf(scope), UvFrontOf(scope.session.Document()), said, obstacles);
            return {};
        },
        selected, true);
    if (refused.Refused())
        return refused;
    // Nothing selected, no mark waiting and nothing unmapped: said, and nothing
    // journalled, since the commit found every mesh as it was.
    return worked ? said : UvRefusal{"edit.uv.unwrap.nothing"};
}

UvRefusal RelaxCmd(const ElementScope& scope, u32 passes) {
    const u32 set = SetOf(scope);
    return OverSelection(scope, [&](u32 m, wem::Mesh& mesh) -> UvRefusal {
        const uv::UvIslands islands = uv::BuildUvIslands(mesh, set);
        std::vector<u32> wedges;
        const UvLevel level = LevelOf(scope);
        if (level == UvLevel::Face || level == UvLevel::Island) {
            for (const u32 island : IslandsOfFaces(islands, SelectedFaces(scope, m, mesh)))
                for (const u32 w : uv::IslandWedges(islands, mesh, island))
                    wedges.push_back(w);
            wedges = Sorted(std::move(wedges));
        } else {
            wedges = SelectedWedges(scope, m, mesh, islands);
        }
        uv::RelaxOptions options;
        options.passes = passes;
        uv::Relax(mesh, islands, wedges, set, options);
        return {};
    }, true, true);
}

UvLandingDensity ProjectionDensity(const ElementScope& scope, u32 m, const wem::Mesh& mesh,
                                   std::span<const u32> faces, u32 set) {
    UvLandingDensity out;
    const uv::UvIslands before = uv::BuildUvIslands(mesh, set);
    out.density = NewIslandDensity(mesh, before, IslandsOfFaces(before, faces), set);
    out.reference = uv::MedianDensity(mesh, before, set, kDefaultResolution, false) > 0.0f;
    if (!out.reference) {
        std::vector<wem::Mesh> obstacles = ObstaclesOf(scope, m, set);
        if (const f32 image = ImageDensity(obstacles, set); image > 0.0f) {
            out.density = image;
            out.reference = true;
        }
    }
    return out;
}

void ScaleProjection(wem::Mesh& mesh, std::span<const u32> faces, u32 set, const UvLandingDensity& density) {
    // One factor for the whole projection, about its own centre: its pieces --
    // a wrap's two halves, Box's sides -- keep their places relative to one
    // another, which a factor per island about each island's centre would
    // not, leaving the gaps between them at the world's scale.
    const geom::Topology& topology = std::as_const(mesh).topology();
    const std::span<const Vector3f> positions =
        std::as_const(mesh).attributes.get<const Vector3f>(geom::names::kPosition, geom::Domain::Vertex);
    const std::span<Vector2f> uvs =
        mesh.attributes.getOrCreate<Vector2f>(geom::names::uv(set), geom::Domain::Halfedge, geom::AttrType::F32x2);
    f64 world = 0.0;
    f64 area = 0.0;
    Bounds2 bounds;
    for (const u32 f : faces) {
        if (f >= topology.faceCount() || topology.isDeleted(geom::FaceId(f)))
            continue;
        std::vector<geom::HalfedgeId> ring;
        for (const geom::HalfedgeId h : topology.fh(geom::FaceId(f))) {
            ring.push_back(h);
            bounds.add(uvs[h.index()]);
        }
        for (usize i = 1; i + 1 < ring.size(); ++i) {
            const Vector3f& a = positions[topology.from(ring[0]).index()];
            world += 0.5 * cross(positions[topology.from(ring[i]).index()] - a,
                                 positions[topology.from(ring[i + 1]).index()] - a)
                               .length();
            const Vector2f p = uvs[ring[i].index()] - uvs[ring[0].index()];
            const Vector2f q = uvs[ring[i + 1].index()] - uvs[ring[0].index()];
            area += 0.5 * std::abs(static_cast<f64>(p.x) * q.y - static_cast<f64>(p.y) * q.x);
        }
    }
    if (bounds.empty() || world <= 0.0 || area <= 0.0)
        return;
    f32 scale = 1.0f;
    if (density.density > 0.0f)
        scale = density.density / static_cast<f32>(kDefaultResolution * std::sqrt(area / world));
    // With nothing to take a density from, the whole of it fits the tile.
    const f32 extent = std::max(bounds.high.x - bounds.low.x, bounds.high.y - bounds.low.y) * scale;
    if (!density.reference && extent > 0.9f)
        scale *= 0.9f / extent;
    const Vector2f centre = bounds.centre();
    for (const u32 f : faces)
        if (f < topology.faceCount() && !topology.isDeleted(geom::FaceId(f)))
            for (const geom::HalfedgeId h : topology.fh(geom::FaceId(f)))
                uvs[h.index()] = centre + (uvs[h.index()] - centre) * scale;
}

void PlaceProjection(const ElementScope& scope, u32 m, wem::Mesh& mesh, std::span<const u32> faces, u32 set,
                     uv::ProjectShape shape, const UvLandingDensity& density) {
    std::vector<wem::Mesh> obstacles = ObstaclesOf(scope, m, set);
    const uv::UvIslands islands = uv::BuildUvIslands(mesh, set);
    // A projection's pieces land together; Box's six sides would land on one
    // another as a block, so each finds its own place.
    PlaceNew(mesh, islands, IslandsOfFaces(islands, faces), set, density.density, shape != uv::ProjectShape::Box,
             obstacles);
}

UvRefusal ProjectCmd(const ElementScope& scope, uv::ProjectShape shape, const uv::ProjectFrame& frame) {
    const u32 set = SetOf(scope);
    return OverSelection(scope, [&](u32 m, wem::Mesh& mesh) -> UvRefusal {
        uv::EnsureUvSet(mesh, set);
        const std::vector<u32> faceIds = SelectedFaces(scope, m, mesh);
        std::vector<geom::FaceId> faces;
        for (const u32 f : faceIds)
            faces.push_back(geom::FaceId(f));
        // A projection is one new map: the file's splits inside it go, as U's
        // do, and the artist's stay (§4.3 U1).
        ClearFileSeamsInside(mesh, faceIds, set);
        const UvLandingDensity density = ProjectionDensity(scope, m, mesh, faceIds, set);
        uv::Project(mesh, faces, set, shape, frame);
        // A projection is new islands (R§4.3): at the median density, laid in
        // the tile's free space, the strip only when there is none.
        ScaleProjection(mesh, faceIds, set, density);
        PlaceProjection(scope, m, mesh, faceIds, set, shape, density);
        return {};
    }, true, true);
}

uv::ProjectFrame ProjectFrameOf(const ElementScope& scope, uv::ProjectShape shape, UvProjectAxis axis,
                                const UvProjectView& view) {
    const std::vector<u32> meshes = SelectedMeshes(scope);
    std::vector<std::vector<u32>> faces;
    for (const u32 m : meshes) {
        const wem::Mesh* mesh = ViewMesh(scope, m);
        faces.push_back(mesh ? SelectedFaces(scope, m, *mesh) : std::vector<u32>{});
    }
    return ProjectFrameOfFaces(scope, meshes, faces, shape, axis, view);
}

uv::ProjectFrame ProjectFrameOfFaces(const ElementScope& scope, std::span<const u32> meshes,
                                     std::span<const std::vector<u32>> selected, uv::ProjectShape shape,
                                     UvProjectAxis axis, const UvProjectView& view) {
    const wem::Document& document = scope.session.Document();
    const Vector3f up = UvUpOf(document);
    const Vector3f front = UvFrontOf(document);
    // The faces' vertices, once each, and their summed normal: the side of
    // them a planar map reads from.
    std::vector<Vector3f> points;
    Vector3f outward{0, 0, 0};
    for (usize i = 0; i < meshes.size() && i < selected.size(); ++i) {
        const u32 m = meshes[i];
        const wem::Mesh* mesh = ViewMesh(scope, m);
        if (!mesh || !mesh->hasConnectivity())
            continue;
        const std::span<const Vector3f> positions =
            mesh->attributes.get<const Vector3f>(geom::names::kPosition, geom::Domain::Vertex);
        const geom::Topology& topology = mesh->topology();
        std::vector<u32> vertices;
        for (const u32 f : selected[i]) {
            if (f >= topology.faceCount() || topology.isDeleted(geom::FaceId(f)))
                continue;
            for (const geom::HalfedgeId h : topology.fh(geom::FaceId(f))) {
                vertices.push_back(topology.from(h).value());
                const u32 a = topology.from(h).value();
                const u32 b = topology.to(h).value();
                if (a < positions.size() && b < positions.size())
                    outward = outward + cross(positions[a], positions[b]);
            }
        }
        for (const u32 v : Sorted(std::move(vertices)))
            if (v < positions.size())
                points.push_back(positions[v]);
    }
    if (points.empty())
        return uv::UprightFrame(Vector3f{0, 0, 0}, front * -1.0f, up, front);
    Vector3f centre{0, 0, 0};
    for (const Vector3f& p : points)
        centre = centre + p;
    centre = centre * (1.0f / static_cast<f32>(points.size()));
    if (axis == UvProjectAxis::View)
        return uv::UprightFrame(centre, view.look, view.up, front);

    // The principal axes, by Jacobi rotations of the covariance: three by
    // three and symmetric, so a few sweeps settle it exactly enough.
    Vector3f principal[3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
    f64 variance[3] = {0, 0, 0};
    if (axis == UvProjectAxis::Fit) {
        f64 c[3][3] = {};
        for (const Vector3f& p : points) {
            const f64 d[3] = {p.x - centre.x, p.y - centre.y, p.z - centre.z};
            for (u32 i = 0; i < 3; ++i)
                for (u32 j = 0; j < 3; ++j)
                    c[i][j] += d[i] * d[j];
        }
        f64 v[3][3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
        for (u32 sweep = 0; sweep < 16; ++sweep) {
            for (u32 p = 0; p < 2; ++p) {
                for (u32 q = p + 1; q < 3; ++q) {
                    if (std::abs(c[p][q]) < 1e-18)
                        continue;
                    const f64 theta = 0.5 * std::atan2(2.0 * c[p][q], c[q][q] - c[p][p]);
                    const f64 cs = std::cos(theta);
                    const f64 sn = std::sin(theta);
                    for (u32 k = 0; k < 3; ++k) {
                        const f64 a = c[k][p];
                        const f64 b = c[k][q];
                        c[k][p] = cs * a - sn * b;
                        c[k][q] = sn * a + cs * b;
                    }
                    for (u32 k = 0; k < 3; ++k) {
                        const f64 a = c[p][k];
                        const f64 b = c[q][k];
                        c[p][k] = cs * a - sn * b;
                        c[q][k] = sn * a + cs * b;
                    }
                    for (u32 k = 0; k < 3; ++k) {
                        const f64 a = v[k][p];
                        const f64 b = v[k][q];
                        v[k][p] = cs * a - sn * b;
                        v[k][q] = sn * a + cs * b;
                    }
                }
            }
        }
        for (u32 i = 0; i < 3; ++i) {
            principal[i] = Vector3f{static_cast<f32>(v[0][i]), static_cast<f32>(v[1][i]), static_cast<f32>(v[2][i])};
            variance[i] = c[i][i];
        }
    }
    if (shape == uv::ProjectShape::Box) {
        // Its six directions are the model's own axes, or with Fit the
        // selection's principal ones: -V the one nearest up, -N of the other
        // two the one nearest the front, so each side reads upright.
        const auto nearest = [&](const Vector3f& to, u32 skip) {
            u32 best = skip == 0 ? 1 : 0;
            for (u32 i = 0; i < 3; ++i)
                if (i != skip && std::abs(principal[i].dot(to)) > std::abs(principal[best].dot(to)))
                    best = i;
            return best;
        };
        const u32 vertical = nearest(up, 3);
        const u32 ahead = nearest(front, vertical);
        uv::ProjectFrame frame;
        frame.origin = centre;
        frame.axisV = principal[vertical] * (principal[vertical].dot(up) > 0.0f ? -1.0f : 1.0f);
        frame.axisN = principal[ahead] * (principal[ahead].dot(front) > 0.0f ? -1.0f : 1.0f);
        frame.axisU = cross(frame.axisV, frame.axisN);
        return frame;
    }
    Vector3f n{0, 0, 1};
    if (axis == UvProjectAxis::X) {
        n = {1, 0, 0};
    } else if (axis == UvProjectAxis::Y) {
        n = {0, 1, 0};
    } else if (axis == UvProjectAxis::Z) {
        n = {0, 0, 1};
    } else {
        // The plane's normal is the least-variance axis; a cylinder's and a
        // sphere's pole the greatest.
        u32 pick = 0;
        for (u32 i = 1; i < 3; ++i) {
            const bool better = shape == uv::ProjectShape::Planar ? variance[i] < variance[pick]
                                                                  : variance[i] > variance[pick];
            if (better)
                pick = i;
        }
        n = principal[pick];
    }
    if (shape == uv::ProjectShape::Planar) {
        // Looked at from outside: from the side the faces face.
        if (n.dot(outward) < 0.0f)
            n = n * -1.0f;
        return uv::UprightFrame(centre, n * -1.0f, up, front);
    }
    return uv::PoleFrame(centre, n, up, front);
}

namespace {

/// The edges of @p mesh whose faces meet at more than @p degrees; with
/// @p selected, those of a selected face alone.
std::vector<u32> EdgesByAngle(const ElementScope& scope, u32 m, const wem::Mesh& mesh, f32 degrees, bool selected) {
    const geom::ElementSet sharp = geom::SharpEdges(mesh, degrees * 0.01745329252f);
    if (!selected)
        return Sorted(sharp.edges);
    std::vector<u32> edges;
    const std::vector<u32> faces = SelectedFaces(scope, m, mesh);
    const geom::Topology& topology = mesh.topology();
    for (const u32 e : sharp.edges)
        for (u32 side = 0; side < 2; ++side) {
            const geom::FaceId f = topology.face(geom::Topology::halfedge(geom::EdgeId(e), side));
            if (f.valid() && std::binary_search(faces.begin(), faces.end(), f.value())) {
                edges.push_back(e);
                break;
            }
        }
    return Sorted(std::move(edges));
}

/// As many faces as the angle's preview looks through while it is dragged.
constexpr u64 kMostPreviewFaces = 150000;

} // namespace

bool PreviewSeamsByAngle(const ElementScope& scope, f32 degrees, std::vector<std::vector<u32>>& edges) {
    edges.assign(scope.offered.size(), {});
    const bool selected = !ActiveUvPicks(scope.session).EmptyAt(LevelOf(scope));
    const std::vector<u32> meshes = selected ? uv_detail::SelectedMeshes(scope) : UvMeshes(scope);
    u64 faces = 0;
    for (const u32 m : meshes)
        if (const wem::Mesh* view = ViewMesh(scope, m); view && view->hasConnectivity())
            faces += view->topology().faceCount();
    if (faces > kMostPreviewFaces)
        return false;
    for (const u32 m : meshes)
        if (const wem::Mesh* view = ViewMesh(scope, m); view && view->hasConnectivity() && m < edges.size())
            edges[m] = uv_detail::MarkedWith(scope, *view, EdgesByAngle(scope, m, *view, degrees, selected));
    return true;
}

UvRefusal SeamsByAngleCmd(const ElementScope& scope, f32 degrees) {
    const bool selected = !ActiveUvPicks(scope.session).EmptyAt(LevelOf(scope));
    UvRefusal said;
    const UvRefusal refused = OverSelection(
        scope,
        [&](u32 m, wem::Mesh& mesh) -> UvRefusal {
            const std::vector<u32> edges = EdgesByAngle(scope, m, mesh, degrees, selected);
            if (edges.empty())
                return {};
            UvRefusal one = ApplySeams(scope, m, mesh, edges, true);
            if (!said.Refused())
                said = std::move(one);
            return {};
        },
        selected);
    return refused.Refused() ? refused : said;
}

UvRefusal StraightenCmd(const ElementScope& scope) {
    const u32 set = SetOf(scope);
    if (LevelOf(scope) != UvLevel::Edge)
        return {"edit.uv.refused.needs_edges"};
    return OverSelection(scope, [&](u32 m, wem::Mesh& mesh) -> UvRefusal {
        const uv::UvIslands islands = uv::BuildUvIslands(mesh, set);
        std::vector<geom::HalfedgeId> edges;
        if (const UvSelection* s = ActiveUvPicks(scope.session).Find(m))
            for (const u32 h : s->edges.Items())
                edges.push_back(geom::HalfedgeId(h));
        uv::Straighten(mesh, islands, edges, set);
        return {};
    }, true, true);
}

UvRefusal RectangleCmd(const ElementScope& scope) {
    const u32 set = SetOf(scope);
    UvRefusal corners;
    const UvRefusal refused = OverSelection(scope, [&](u32 m, wem::Mesh& mesh) -> UvRefusal {
        const uv::UvIslands islands = uv::BuildUvIslands(mesh, set);
        for (const u32 island : IslandsOfFaces(islands, SelectedFaces(scope, m, mesh))) {
            const uv::RectangleResult result = uv::Rectangle(mesh, islands, island, set);
            if (!result.ok() && !corners.Refused())
                corners = {"edit.uv.refused.corners", result.corners};
        }
        return {};
    }, true, true);
    return refused.Refused() ? refused : corners;
}

UvRefusal Pin(const ElementScope& scope) {
    const u32 set = SetOf(scope);
    return OverSelection(scope, [&](u32 m, wem::Mesh& mesh) -> UvRefusal {
        uv::EnsureUvSet(mesh, set);
        const uv::UvIslands islands = uv::BuildUvIslands(mesh, set);
        const std::vector<u32> corners = CornersOf(islands, SelectedWedges(scope, m, mesh, islands));
        const std::span<u8> pins = mesh.attributes.getOrCreate<u8>(geom::names::uvPin(set), geom::Domain::Halfedge,
                                                                   geom::AttrType::Bool);
        // A toggle over the whole selection: pinned when any was not.
        bool all = true;
        for (const u32 c : corners)
            all = all && c < pins.size() && pins[c] != 0;
        for (const u32 c : corners)
            if (c < pins.size())
                pins[c] = all ? 0 : 1;
        return {};
    });
}

UvRefusal UnpinAll(const ElementScope& scope) {
    const u32 set = SetOf(scope);
    return OverSelection(
        scope,
        [&](u32, wem::Mesh& mesh) -> UvRefusal {
            if (mesh.attributes.has(geom::names::uvPin(set), geom::Domain::Halfedge)) {
                const std::span<u8> pins = mesh.attributes.get<u8>(geom::names::uvPin(set), geom::Domain::Halfedge);
                std::fill(pins.begin(), pins.end(), static_cast<u8>(0));
            }
            return {};
        },
        false);
}

UvRefusal ClearSetCmd(const ElementScope& scope) {
    const u32 set = SetOf(scope);
    const UvRefusal refused = OverSelection(
        scope,
        [&](u32, wem::Mesh& mesh) -> UvRefusal {
            uv::EnsureUvSet(mesh, set);
            for (const std::string& name :
                 {geom::names::uvSeam(set), geom::names::uvPin(set), geom::names::uvFileSeam(set)})
                for (const geom::Domain domain : {geom::Domain::Edge, geom::Domain::Halfedge})
                    if (mesh.attributes.has(name, domain)) {
                        const std::span<u8> bits = mesh.attributes.get<u8>(name, domain);
                        std::fill(bits.begin(), bits.end(), static_cast<u8>(0));
                    }
            const std::span<Vector2f> uvs = mesh.attributes.getOrCreate<Vector2f>(
                geom::names::uv(set), geom::Domain::Halfedge, geom::AttrType::F32x2);
            std::fill(uvs.begin(), uvs.end(), Vector2f{0.0f, 0.0f});
            const std::span<u8> free =
                mesh.attributes.getOrCreate<u8>(geom::names::uvFree(set), geom::Domain::Face, geom::AttrType::Bool);
            std::fill(free.begin(), free.end(), static_cast<u8>(1));
            return {};
        },
        false);
    // The corners and edges picked named wedges the clear welded away.
    if (!refused.Refused())
        scope.session.UvPicksToChange().KeepFacesOnly();
    return refused;
}

} // namespace whiteout::flakes::edit
