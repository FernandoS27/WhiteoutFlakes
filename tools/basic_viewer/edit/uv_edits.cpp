#include "edit/uv_edits.h"

#include "edit/uv_pick.h"
#include "export/uv_charts.h"

#include <whiteout/models/wem/geometry/attributes.h>
#include <whiteout/models/wem/geometry/modelling.h>
#include <whiteout/models/wem/geometry/ops.h>
#include <whiteout/models/wem/geometry/select.h>
#include <whiteout/models/wem/geometry/uv/layout.h>
#include <whiteout/models/wem/geometry/uv/seams.h>
#include <whiteout/models/wem/native/mdx_native.h>
#include <whiteout/models/wem/reflect_bytes.h>
#include <whiteout/models/wem/skinning/mirror.h>
#include <whiteout/models/wem/skinning/points.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <map>
#include <set>

namespace whiteout::flakes::edit {

namespace {

namespace geom = ::whiteout::models::wem::geom;
namespace uv = ::whiteout::models::wem::geom::uv;

/// The map Pack, density and new islands are measured against when nothing
/// else says: D§8.1's default.
constexpr u32 kDefaultResolution = 1024;

wem::Model& ModelOf(EditSession& session) {
    return session.Document().models[session.ModelIndex()];
}

u32 SetOf(const ElementScope& scope) {
    return scope.session.UvView().set;
}

UvLevel LevelOf(const ElementScope& scope) {
    return scope.session.UvView().level;
}

/// The mesh the command reads before it writes: the view (the prepared copy,
/// or the document mesh once it is modelled), in the selection's numbering.
const wem::Mesh* ViewMesh(const ElementScope& scope, u32 mesh) {
    const PreparedMesh* view = scope.views.Of(mesh);
    if (!view)
        return nullptr;
    const wem::Model& model = ModelOf(scope.session);
    return mesh < model.meshes.size() ? &view->View(model, mesh) : nullptr;
}

std::vector<u32> Sorted(std::vector<u32> items) {
    std::sort(items.begin(), items.end());
    items.erase(std::unique(items.begin(), items.end()), items.end());
    return items;
}

/// The faces a mesh's selection reaches at the active level: a corner's face,
/// a UV edge's face, a face.
std::vector<u32> SelectedFaces(const ElementScope& scope, u32 mesh, const wem::Mesh& view) {
    std::vector<u32> faces;
    const UvSelection* selection = scope.session.UvPicks().Find(mesh);
    if (!selection || !view.hasConnectivity())
        return faces;
    const geom::Topology& topology = view.topology();
    const UvLevel level = LevelOf(scope);
    if (level == UvLevel::Face || level == UvLevel::Island) {
        faces = selection->faces.Items();
    } else {
        for (const u32 h : selection->At(level).Items()) {
            if (h < topology.halfedgeCount()) {
                const geom::FaceId f = topology.face(geom::HalfedgeId(h));
                if (f.valid())
                    faces.push_back(f.value());
            }
        }
    }
    return Sorted(std::move(faces));
}

/// The islands those faces are in.
std::vector<u32> IslandsOfFaces(const uv::UvIslands& islands, std::span<const u32> faces) {
    std::vector<u32> out;
    for (const u32 f : faces) {
        const u32 island = islands.islandOf(f);
        if (island != wem::kInvalidIndex)
            out.push_back(island);
    }
    return Sorted(std::move(out));
}

/// The wedges the selection names, whatever the level: a wedge's corners, a UV
/// edge's two ends, a face's corners.
std::vector<u32> SelectedWedges(const ElementScope& scope, u32 mesh, const wem::Mesh& view,
                                const uv::UvIslands& islands) {
    std::vector<u32> wedges;
    const UvSelection* selection = scope.session.UvPicks().Find(mesh);
    if (!selection || !view.hasConnectivity())
        return wedges;
    const geom::Topology& topology = view.topology();
    const auto add = [&](geom::HalfedgeId h) {
        const u32 w = islands.wedgeOf(h);
        if (w != wem::kInvalidIndex)
            wedges.push_back(w);
    };
    switch (LevelOf(scope)) {
    case UvLevel::Vertex:
        for (const u32 h : selection->corners.Items())
            if (h < topology.halfedgeCount())
                add(geom::HalfedgeId(h));
        break;
    case UvLevel::Edge:
        for (const u32 h : selection->edges.Items()) {
            if (h >= topology.halfedgeCount())
                continue;
            add(geom::HalfedgeId(h));
            add(topology.next(geom::HalfedgeId(h)));
        }
        break;
    case UvLevel::Face:
    case UvLevel::Island:
        for (const u32 f : selection->faces.Items())
            if (f < topology.faceCount())
                for (const geom::HalfedgeId h : topology.fh(geom::FaceId(f)))
                    add(h);
        break;
    }
    return Sorted(std::move(wedges));
}

/// Every corner of @p wedges.
std::vector<u32> CornersOf(const uv::UvIslands& islands, std::span<const u32> wedges) {
    std::vector<u32> out;
    for (const u32 w : wedges)
        for (const u32 c : islands.cornersOf(w))
            out.push_back(c);
    return Sorted(std::move(out));
}

/// The mesh edges the selection names: a UV edge's, or at the Face and Island
/// levels the boundary of the selected faces.
std::vector<u32> SelectedMeshEdges(const ElementScope& scope, u32 mesh, const wem::Mesh& view) {
    std::vector<u32> edges;
    const UvSelection* selection = scope.session.UvPicks().Find(mesh);
    if (!selection || !view.hasConnectivity())
        return edges;
    const geom::Topology& topology = view.topology();
    const UvLevel level = LevelOf(scope);
    if (level == UvLevel::Edge) {
        for (const u32 h : selection->edges.Items())
            if (h < topology.halfedgeCount())
                edges.push_back(geom::Topology::edge(geom::HalfedgeId(h)).value());
        return Sorted(std::move(edges));
    }
    if (level == UvLevel::Vertex)
        return edges;
    // The faces' boundary: an edge with exactly one side selected. Cut at the
    // Island level marks the island's outline, which is what makes a merged
    // pair separable again (§5.1).
    const std::set<u32> faces(selection->faces.Items().begin(), selection->faces.Items().end());
    for (const u32 f : faces) {
        if (f >= topology.faceCount())
            continue;
        for (const geom::HalfedgeId h : topology.fh(geom::FaceId(f))) {
            const geom::FaceId across = topology.face(topology.opposite(h));
            if (across.valid() && faces.count(across.value()) == 0)
                edges.push_back(geom::Topology::edge(h).value());
        }
    }
    return Sorted(std::move(edges));
}

/// Per vertex of @p view, its mirror's vertex: the point mirror, with its
/// topology fallback, read through the first member of each point. Empty when
/// the mesh has no mirror.
std::vector<u32> VertexMirror(const wem::Mesh& view) {
    std::vector<u32> out;
    if (!view.hasConnectivity())
        return out;
    const wem::skinning::PointTable points = wem::skinning::BuildPointTable(view);
    const std::vector<u32> pointMirror = wem::skinning::BuildPointMirrorTopology(view, points);
    if (pointMirror.empty())
        return out;
    out.assign(view.topology().vertexCount(), wem::kInvalidIndex);
    for (u32 v = 0; v < out.size(); ++v) {
        const u32 p = points.pointOfVertex(v);
        if (p >= pointMirror.size() || pointMirror[p] == wem::kInvalidIndex)
            continue;
        const std::span<const u32> members = points.membersOf(pointMirror[p]);
        if (!members.empty())
            out[v] = members.front();
    }
    return out;
}

/// Whether the corners either side of interior edge @p e hold the same UVs at
/// both ends: a mark there has not yet been cut by a solve (§5.1's dashed).
bool SidesAgree(const wem::Mesh& mesh, u32 set, u32 e) {
    const geom::Topology& topology = mesh.topology();
    const std::span<const Vector2f> uvs =
        mesh.attributes.get<const Vector2f>(geom::names::uv(set), geom::Domain::Halfedge);
    const geom::HalfedgeId h0 = geom::Topology::halfedge(geom::EdgeId(e), 0);
    const geom::HalfedgeId h1 = geom::Topology::halfedge(geom::EdgeId(e), 1);
    if (!topology.face(h0).valid() || !topology.face(h1).valid())
        return false;
    const auto same = [&](geom::HalfedgeId a, geom::HalfedgeId b) {
        return a.index() < uvs.size() && b.index() < uvs.size() && uvs[a.index()].x == uvs[b.index()].x &&
               uvs[a.index()].y == uvs[b.index()].y;
    };
    return same(h0, topology.next(h1)) && same(topology.next(h0), h1);
}

/// The islands of @p set whose faces touch @p edges.
std::vector<u32> IslandsTouching(const wem::Mesh& mesh, const uv::UvIslands& islands,
                                 std::span<const u32> edges) {
    std::vector<u32> out;
    const geom::Topology& topology = mesh.topology();
    for (const u32 e : edges) {
        for (u32 side = 0; side < 2; ++side) {
            const geom::FaceId f = topology.face(geom::Topology::halfedge(geom::EdgeId(e), side));
            if (f.valid()) {
                const u32 island = islands.islandOf(f.value());
                if (island != wem::kInvalidIndex)
                    out.push_back(island);
            }
        }
    }
    return Sorted(std::move(out));
}

void SetFree(wem::Mesh& mesh, const uv::UvIslands& islands, std::span<const u32> list, u32 set, bool free) {
    const std::span<u8> flags =
        mesh.attributes.getOrCreate<u8>(geom::names::uvFree(set), geom::Domain::Face, geom::AttrType::Bool);
    for (const u32 island : list)
        for (const u32 f : islands.facesOf(island))
            if (f < flags.size())
                flags[f] = free ? 1 : 0;
}

/// The density a new island is born at (§6.1): the locked islands' median,
/// else every island's; and when nothing in the set has a map yet, the one
/// that lays @p list out over half the tile together, so a first unwrap or
/// projection is never left at the model's own scale -- hundreds of tiles wide.
f32 NewIslandDensity(const wem::Mesh& mesh, const uv::UvIslands& islands, std::span<const u32> list, u32 set) {
    f32 density = uv::MedianDensity(mesh, islands, set, kDefaultResolution, true);
    if (density <= 0.0f)
        density = uv::MedianDensity(mesh, islands, set, kDefaultResolution, false);
    if (density > 0.0f)
        return density;
    const std::span<const Vector3f> positions =
        mesh.attributes.get<const Vector3f>(geom::names::kPosition, geom::Domain::Vertex);
    const geom::Topology& topology = mesh.topology();
    f64 world = 0.0;
    for (const u32 island : list)
        for (const u32 f : islands.facesOf(island)) {
            std::vector<Vector3f> ring;
            for (const geom::HalfedgeId h : topology.fh(geom::FaceId(f)))
                if (topology.from(h).index() < positions.size())
                    ring.push_back(positions[topology.from(h).index()]);
            for (usize i = 1; i + 1 < ring.size(); ++i)
                world += 0.5 * cross(ring[i] - ring[0], ring[i + 1] - ring[0]).length();
        }
    return world > 0.0 ? static_cast<f32>(kDefaultResolution * std::sqrt(0.5 / world)) : 0.0f;
}

/// Flattens @p list (§6.1): an island that had a map lands where it was; one
/// that had none -- a degenerate map, a new island -- goes to the staging strip
/// at the model's median density. Frees what it remakes. The closed ones are
/// counted and left.
u32 Flatten(wem::Mesh& mesh, const uv::UvIslands& islands, std::span<const u32> list, u32 set) {
    u32 closed = 0;
    const f32 density = NewIslandDensity(mesh, islands, list, set);
    for (const u32 island : list) {
        if (island < islands.closed.size() && islands.closed[island]) {
            ++closed;
            continue;
        }
        const uv::UvBounds before = uv::BoundsOf(mesh, islands, island, set);
        const bool hadMap = !before.empty && (before.high.x - before.low.x) * (before.high.y - before.low.y) > 1e-12f;
        uv::Lscm(mesh, islands, island, set);
        if (!hadMap && density > 0.0f)
            uv::PlaceInStrip(mesh, islands, island, set, density, kDefaultResolution);
    }
    SetFree(mesh, islands, list, set, true);
    return closed;
}

/// How long Live may take over one gesture before it stands down for the rest
/// of it (the plan's P8): G-U1's number.
constexpr auto kLiveBudget = std::chrono::milliseconds(100);

/// Re-solves the free islands among @p touched (§6.1's Live): a locked one
/// keeps its map, and its new mark stays a mark until `U` frees it. True when
/// the budget ran out and some were left, dashed, for `U`.
bool LiveResolve(const ElementScope& scope, wem::Mesh& mesh, std::span<const u32> edges, u32 set) {
    if (!scope.session.UvView().live || edges.empty())
        return false;
    const auto started = std::chrono::steady_clock::now();
    const uv::UvIslands islands = uv::BuildUvIslands(mesh, set);
    std::vector<u32> free;
    for (const u32 island : IslandsTouching(mesh, islands, edges))
        if (uv::IslandIsFree(mesh, islands, island, set))
            free.push_back(island);
    for (const u32 island : free) {
        if (std::chrono::steady_clock::now() - started > kLiveBudget)
            return true;
        const u32 one[] = {island};
        Flatten(mesh, islands, one, set);
    }
    return false;
}

/// Every selected mesh: those with anything selected at the active level.
std::vector<u32> SelectedMeshes(const ElementScope& scope) {
    std::vector<u32> out;
    const UvLevel level = LevelOf(scope);
    for (const u32 m : UvMeshes(scope)) {
        const UvSelection* s = scope.session.UvPicks().Find(m);
        if (s && !s->At(level).Empty())
            out.push_back(m);
    }
    return out;
}

/// A command over the selected meshes: begun, @p body run on each document
/// mesh (welded, with connectivity), committed. @p body returns a refusal to
/// stop everything, restored.
template <class Body>
UvRefusal OverSelection(const ElementScope& scope, Body body, bool needSelection = true) {
    scope.session.Settle();
    const std::vector<u32> meshes = needSelection ? SelectedMeshes(scope) : UvMeshes(scope);
    if (meshes.empty())
        return {"edit.uv.refused.empty_selection"};
    UvEdit edit;
    if (const UvRefusal refused = BeginUvEdit(scope, meshes, edit); refused.Refused())
        return refused;
    wem::Model& model = ModelOf(scope.session);
    for (const u32 m : meshes) {
        const UvRefusal refused = body(m, model.meshes[m]);
        if (refused.Refused()) {
            for (const MeshGeometryEdit::Change& change : edit.changes)
                if (change.before)
                    model.meshes[change.mesh] = *change.before;
            return refused;
        }
    }
    CommitUvEdit(scope, edit);
    return {};
}

/// The corners of @p list's faces.
std::vector<u32> CornersOfIslands(const wem::Mesh& mesh, const uv::UvIslands& islands, std::span<const u32> list) {
    std::vector<u32> out;
    const geom::Topology& topology = mesh.topology();
    for (const u32 island : list)
        for (const u32 f : islands.facesOf(island))
            for (const geom::HalfedgeId h : topology.fh(geom::FaceId(f)))
                out.push_back(h.value());
    return Sorted(std::move(out));
}

/// The corners a transform, a flip or an align moves: the selected wedges'
/// at the Vertex and Edge levels, the islands' at the others.
std::vector<u32> MovedCorners(const ElementScope& scope, u32 m, const wem::Mesh& mesh,
                              const uv::UvIslands& islands) {
    const UvLevel level = LevelOf(scope);
    if (level == UvLevel::Face || level == UvLevel::Island) {
        const std::vector<u32> faces = SelectedFaces(scope, m, mesh);
        // A face moved alone would tear its island: the island moves.
        return CornersOfIslands(mesh, islands, IslandsOfFaces(islands, faces));
    }
    return CornersOf(islands, SelectedWedges(scope, m, mesh, islands));
}

struct Bounds2 {
    Vector2f low{1e30f, 1e30f};
    Vector2f high{-1e30f, -1e30f};
    bool empty() const {
        return low.x > high.x;
    }
    void add(const Vector2f& p) {
        low = {std::min(low.x, p.x), std::min(low.y, p.y)};
        high = {std::max(high.x, p.x), std::max(high.y, p.y)};
    }
    Vector2f centre() const {
        return {(low.x + high.x) * 0.5f, (low.y + high.y) * 0.5f};
    }
};

/// The selection's bounds across the selected meshes, as the views have it.
Bounds2 SelectionBounds(const ElementScope& scope, u32 set) {
    Bounds2 b;
    for (const u32 m : SelectedMeshes(scope)) {
        const wem::Mesh* view = ViewMesh(scope, m);
        if (!view)
            continue;
        const uv::UvIslands islands = uv::BuildUvIslands(*view, set);
        const std::span<const Vector2f> uvs =
            view->attributes.get<const Vector2f>(geom::names::uv(set), geom::Domain::Halfedge);
        for (const u32 c : MovedCorners(scope, m, *view, islands))
            if (c < uvs.size())
                b.add(uvs[c]);
    }
    return b;
}

/// Every selected corner moved through @p map, about the selection's bounds.
template <class Map>
UvRefusal MapSelection(const ElementScope& scope, Map map) {
    const u32 set = SetOf(scope);
    const Bounds2 bounds = SelectionBounds(scope, set);
    if (bounds.empty())
        return {"edit.uv.refused.empty_selection"};
    return OverSelection(scope, [&](u32 m, wem::Mesh& mesh) -> UvRefusal {
        const uv::UvIslands islands = uv::BuildUvIslands(mesh, set);
        const std::span<Vector2f> uvs =
            mesh.attributes.getOrCreate<Vector2f>(geom::names::uv(set), geom::Domain::Halfedge, geom::AttrType::F32x2);
        for (const u32 c : MovedCorners(scope, m, mesh, islands))
            if (c < uvs.size())
                uvs[c] = map(uvs[c], bounds);
        return {};
    });
}

bool SamplesNormal(const wem::Material& material, u32 layer) {
    if (const auto* mdx = std::get_if<wem::native::MdxMaterial>(&material.Native())) {
        if (layer >= mdx->layers.size())
            return false;
        for (const wem::native::MdxSubTexture& sub : mdx->layers[layer].subTextures)
            if (sub.slot == wem::native::MdxSlotType::NormalMap)
                return true;
        return false;
    }
    if (material.hasNative())
        return false;
    const auto* body = std::get_if<wem::CompositeBody>(&material.Common().body);
    return body && layer < body->layers.size() && body->layers[layer].target == wem::SurfaceChannel::Normal;
}

} // namespace

// ---- Reading the workspace ----------------------------------------------------------

std::vector<u32> UvMeshes(const ElementScope& scope) {
    std::vector<u32> out;
    for (u32 m = 0; m < scope.offered.size(); ++m)
        if (scope.offered[m] && scope.views.Of(m))
            out.push_back(m);
    return out;
}

uv::UvIslands IslandsOf(const ElementScope& scope, u32 mesh, u32 set) {
    const wem::Mesh* view = ViewMesh(scope, mesh);
    return view ? uv::BuildUvIslands(*view, set) : uv::UvIslands{};
}

std::vector<u32> NormalMapSets(const wem::Document& document, u32 model) {
    std::vector<u32> out;
    if (model >= document.models.size())
        return out;
    for (const wem::ProfileMaterialSet& set : document.models[model].profileSets)
        for (const wem::Material& material : set.materials)
            for (u32 layer = 0; layer < LayerCountOf(material); ++layer)
                if (SamplesNormal(material, layer))
                    if (const std::optional<u32> reads = LayerUvSet(material, layer))
                        out.push_back(*reads);
    return Sorted(std::move(out));
}

namespace {

/// The session's UV cache: per mesh, the target and what it was made at.
struct UvTargetCache {
    struct Entry {
        ViewKey key;
        u32 set = ~0u;
        u32 generation = ~0u;
        bool valid = false;
        UvPickTarget target;
    };
    std::vector<Entry> meshes;
};

} // namespace

const UvPickTarget* CachedUvTarget(const ElementScope& scope, u32 mesh) {
    const PreparedMesh* view = scope.views.Of(mesh);
    const wem::Mesh* at = ViewMesh(scope, mesh);
    if (!view || !at)
        return nullptr;
    OpaqueCache& opaque = scope.session.UvCache();
    UvTargetCache* cache = opaque.Get<UvTargetCache>();
    if (!cache)
        cache = &opaque.Set(new UvTargetCache());
    if (cache->meshes.size() <= mesh)
        cache->meshes.resize(static_cast<usize>(mesh) + 1);
    UvTargetCache::Entry& entry = cache->meshes[mesh];
    const u32 set = SetOf(scope);
    const u32 generation = scope.session.Generation();
    if (!entry.valid || !(entry.key == view->key) || entry.set != set || entry.generation != generation) {
        entry.target = MakeUvPickTarget(*at, set, mesh);
        entry.key = view->key;
        entry.set = set;
        entry.generation = generation;
        entry.valid = true;
    }
    return &entry.target;
}

void InvalidateUvTargets(EditSession& session) {
    if (UvTargetCache* cache = session.UvCache().Get<UvTargetCache>())
        for (UvTargetCache::Entry& entry : cache->meshes)
            entry.valid = false;
}

// ---- The chokepoint -------------------------------------------------------------------

UvRefusal BeginUvEdit(const ElementScope& scope, std::span<const u32> meshes, UvEdit& edit) {
    edit.set = SetOf(scope);
    edit.selectionBefore = scope.session.UvPicks();
    wem::Model& model = ModelOf(scope.session);
    for (const u32 m : meshes) {
        if (std::any_of(edit.changes.begin(), edit.changes.end(),
                        [m](const MeshGeometryEdit::Change& c) { return c.mesh == m; }))
            continue;
        std::shared_ptr<const wem::Mesh> before = scope.session.CaptureMesh(m);
        if (WriteView(scope, m).Refused()) {
            for (const MeshGeometryEdit::Change& change : edit.changes)
                if (change.before)
                    model.meshes[change.mesh] = *change.before;
            edit.changes.clear();
            return {"edit.mesh.refused.mesh_changed"};
        }
        model.meshes[m].ensureConnectivity();
        edit.changes.push_back({m, std::move(before), nullptr});
    }
    std::sort(edit.changes.begin(), edit.changes.end(),
              [](const MeshGeometryEdit::Change& a, const MeshGeometryEdit::Change& b) { return a.mesh < b.mesh; });
    return {};
}

bool CommitUvEdit(const ElementScope& scope, UvEdit& edit) {
    EditSession& session = scope.session;
    wem::Model& model = ModelOf(session);
    const std::vector<u32> normalSets = NormalMapSets(session.Document(), session.ModelIndex());
    const bool tangents = std::binary_search(normalSets.begin(), normalSets.end(), edit.set);
    std::vector<MeshGeometryEdit::Change> kept;
    for (MeshGeometryEdit::Change& change : edit.changes) {
        if (change.mesh >= model.meshes.size())
            continue;
        wem::Mesh& mesh = model.meshes[change.mesh];
        // The modelling tools stop where the UVs stop (§3): `seam` is what
        // Linked delimits by, and it follows every UV edit in the same commit.
        uv::MarkDelimitSeams(mesh);
        if (tangents)
            geom::RecomputeTangents(mesh, edit.set);
        // What it would have been with nothing done: the file's mesh prepared,
        // for a first edit, and the mesh itself otherwise. Equal is nothing to
        // journal, and nothing to leave welded either.
        wem::Mesh unchanged = change.before ? *change.before : mesh;
        if (!geom::IsModelled(unchanged))
            geom::PrepareForModelling(unchanged);
        unchanged.ensureConnectivity();
        uv::MarkDelimitSeams(unchanged);
        if (tangents)
            geom::RecomputeTangents(unchanged, edit.set);
        if (wem::SameReflected(unchanged, mesh)) {
            if (change.before)
                mesh = *change.before;
            continue;
        }
        change.after = std::make_shared<const wem::Mesh>(mesh);
        kept.push_back(std::move(change));
    }
    edit.changes = std::move(kept);
    edit.selectionAfter = session.UvPicks();
    if (edit.empty())
        return false;
    return session.Commit(EditStep(std::move(edit)));
}

// ---- Seams ------------------------------------------------------------------------------

namespace {

/// @p edges and, with Mirror on, each one's mirror (§5.1): the edge joining
/// its two ends' mirrors, found on @p document as the marks are written. Only
/// the edges asked for: the marks already made elsewhere stay one-sided.
std::vector<u32> WithMirrors(const ElementScope& scope, const wem::Mesh& document, std::span<const u32> edges) {
    std::vector<u32> all(edges.begin(), edges.end());
    if (!scope.session.UvView().mirror)
        return all;
    const std::vector<u32> mirror = VertexMirror(document);
    const geom::Topology& topology = document.topology();
    for (const u32 e : edges) {
        const geom::HalfedgeId h = geom::Topology::halfedge(geom::EdgeId(e), 0);
        const u32 a = topology.from(h).value();
        const u32 b = topology.to(h).value();
        if (a >= mirror.size() || b >= mirror.size() || mirror[a] == wem::kInvalidIndex ||
            mirror[b] == wem::kInvalidIndex)
            continue;
        const geom::HalfedgeId twin = topology.findHalfedge(geom::VertexId(mirror[a]), geom::VertexId(mirror[b]));
        if (twin.valid())
            all.push_back(geom::Topology::edge(twin).value());
    }
    return Sorted(std::move(all));
}

} // namespace

UvRefusal MarkEdges(const ElementScope& scope, u32 mesh, std::span<const u32> edges, bool mark) {
    if (edges.empty())
        return {"edit.uv.refused.empty_selection"};
    const u32 set = SetOf(scope);
    scope.session.Settle();
    UvEdit edit;
    const u32 meshes[] = {mesh};
    if (const UvRefusal refused = BeginUvEdit(scope, meshes, edit); refused.Refused())
        return refused;
    wem::Mesh& document = ModelOf(scope.session).meshes[mesh];
    const std::vector<u32> all = WithMirrors(scope, document, edges);
    std::vector<geom::EdgeId> ids;
    for (const u32 e : all)
        ids.push_back(geom::EdgeId(e));
    uv::EnsureUvSet(document, set);
    uv::ApplyMarks(document, set, ids, mark);
    const bool paused = LiveResolve(scope, document, all, set);
    CommitUvEdit(scope, edit);
    // Done, and said: the marks are in, and Live left some for `U`.
    return paused ? UvRefusal{"edit.uv.unwrap.live.paused"} : UvRefusal{};
}

UvRefusal MarkSelection(const ElementScope& scope, bool mark) {
    const std::vector<u32> meshes = SelectedMeshes(scope);
    if (meshes.empty())
        return {"edit.uv.refused.empty_selection"};
    // One entry for every mesh: each mesh's edges marked in turn inside one
    // edit, as the gate asks of every command.
    const u32 set = SetOf(scope);
    scope.session.Settle();
    std::vector<std::vector<u32>> edges;
    for (const u32 m : meshes) {
        const wem::Mesh* view = ViewMesh(scope, m);
        edges.push_back(view ? SelectedMeshEdges(scope, m, *view) : std::vector<u32>{});
    }
    UvEdit edit;
    if (const UvRefusal refused = BeginUvEdit(scope, meshes, edit); refused.Refused())
        return refused;
    bool any = false;
    bool paused = false;
    for (std::size_t i = 0; i < meshes.size(); ++i) {
        if (edges[i].empty())
            continue;
        any = true;
        wem::Mesh& document = ModelOf(scope.session).meshes[meshes[i]];
        const std::vector<u32> all = WithMirrors(scope, document, edges[i]);
        std::vector<geom::EdgeId> ids;
        for (const u32 e : all)
            ids.push_back(geom::EdgeId(e));
        uv::EnsureUvSet(document, set);
        uv::ApplyMarks(document, set, ids, mark);
        paused = LiveResolve(scope, document, all, set) || paused;
    }
    if (!any) {
        for (const MeshGeometryEdit::Change& change : edit.changes)
            if (change.before)
                ModelOf(scope.session).meshes[change.mesh] = *change.before;
        return {"edit.uv.refused.empty_selection"};
    }
    CommitUvEdit(scope, edit);
    return paused ? UvRefusal{"edit.uv.unwrap.live.paused"} : UvRefusal{};
}

std::vector<u32> LoopOf(const ElementScope& scope, u32 mesh, u32 edge) {
    const PreparedMesh* view = scope.views.Of(mesh);
    const wem::Mesh* at = ViewMesh(scope, mesh);
    if (!view || !at || !at->hasConnectivity())
        return {};
    return geom::EdgeLoop(*at, view->points, geom::EdgeId(edge)).edges;
}

std::vector<u32> PreviewPath(const ElementScope& scope, u32 mesh, u32 from, u32 to, const Vector3f& visible) {
    const PreparedMesh* view = scope.views.Of(mesh);
    const wem::Mesh* at = ViewMesh(scope, mesh);
    if (!view || !at || !at->hasConnectivity())
        return {};
    uv::SeamPathOptions options;
    options.visible = visible;
    const uv::SeamPath path = uv::FindSeamPath(*at, view->points, geom::EdgeId(from), geom::EdgeId(to), options);
    std::vector<u32> out;
    for (const geom::EdgeId e : path.edges)
        out.push_back(e.value());
    return out;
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
        // The two sides of each join, before it: which one is larger is read
        // from the islands the marks make now.
        const uv::UvIslands before = uv::BuildUvIslands(mesh, set);
        std::vector<std::pair<u32, u32>> joins;
        const geom::Topology& topology = mesh.topology();
        for (const u32 e : edges) {
            const geom::FaceId a = topology.face(geom::Topology::halfedge(geom::EdgeId(e), 0));
            const geom::FaceId b = topology.face(geom::Topology::halfedge(geom::EdgeId(e), 1));
            if (!a.valid() || !b.valid())
                continue;
            const u32 ia = before.islandOf(a.value());
            const u32 ib = before.islandOf(b.value());
            if (ia != ib && ia != wem::kInvalidIndex && ib != wem::kInvalidIndex)
                joins.emplace_back(ia, ib);
        }
        std::vector<geom::EdgeId> ids;
        for (const u32 e : edges)
            ids.push_back(geom::EdgeId(e));
        uv::ApplyMarks(mesh, set, ids, false);
        // The UVs across a cleared edge still disagree, so they still cut:
        // the smaller side's corners at the join take the larger side's, and
        // then the joined island is solved with the larger side pinned.
        const std::span<Vector2f> uvs =
            mesh.attributes.getOrCreate<Vector2f>(geom::names::uv(set), geom::Domain::Halfedge, geom::AttrType::F32x2);
        std::vector<u32> larger;
        for (const auto& [ia, ib] : joins) {
            const u32 big = before.facesOf(ia).size() >= before.facesOf(ib).size() ? ia : ib;
            larger.push_back(big);
            for (const u32 e : edges) {
                const geom::HalfedgeId h0 = geom::Topology::halfedge(geom::EdgeId(e), 0);
                const geom::HalfedgeId h1 = geom::Topology::halfedge(geom::EdgeId(e), 1);
                const geom::FaceId f0 = topology.face(h0);
                const geom::FaceId f1 = topology.face(h1);
                if (!f0.valid() || !f1.valid())
                    continue;
                const bool bigFirst = before.islandOf(f0.value()) == big;
                if (!bigFirst && before.islandOf(f1.value()) != big)
                    continue;
                const geom::HalfedgeId from = bigFirst ? h0 : h1;
                const geom::HalfedgeId into = bigFirst ? h1 : h0;
                // `from` runs a->b on its side and `into` b->a on the other, so
                // the ends pair as (from, next(into)) and (next(from), into).
                // The small side's whole wedge moves, not one corner, or the
                // small island would tear at every other face round the vertex.
                const std::pair<geom::HalfedgeId, geom::HalfedgeId> ends[2] = {
                    {from, topology.next(into)}, {topology.next(from), into}};
                for (const auto& [bigCorner, smallCorner] : ends) {
                    if (bigCorner.index() >= uvs.size())
                        continue;
                    const u32 wedge = before.wedgeOf(smallCorner);
                    if (wedge == wem::kInvalidIndex)
                        continue;
                    for (const u32 c : before.cornersOf(wedge))
                        if (c < uvs.size())
                            uvs[c] = uvs[bigCorner.index()];
                }
            }
        }
        const uv::UvIslands after = uv::BuildUvIslands(mesh, set);
        std::vector<u32> pinned;
        for (const u32 big : larger)
            for (const u32 f : before.facesOf(big))
                for (const geom::HalfedgeId h : topology.fh(geom::FaceId(f))) {
                    const u32 w = after.wedgeOf(h);
                    if (w != wem::kInvalidIndex)
                        pinned.push_back(w);
                }
        pinned = Sorted(std::move(pinned));
        std::vector<u32> joined;
        for (const u32 big : larger)
            if (!before.facesOf(big).empty())
                joined.push_back(after.islandOf(before.facesOf(big).front()));
        joined = Sorted(std::move(joined));
        for (const u32 island : joined) {
            uv::LscmOptions options;
            options.holdCurrent = true;
            uv::LscmPinning(mesh, after, island, set, pinned, options);
        }
        // A sew gives the joined island the larger side's flag (§7.2).
        for (const u32 big : larger) {
            const bool free = uv::IslandIsFree(mesh, before, big, set);
            const u32 island = after.islandOf(before.facesOf(big).front());
            const u32 list[] = {island};
            SetFree(mesh, after, list, set, free);
        }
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
    const bool selected = !scope.session.UvPicks().EmptyAt(LevelOf(scope));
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
            const std::vector<u32> mirror = VertexMirror(mesh);
            if (!mirror.empty())
                uv::MirrorMarks(mesh, set, mirror);
            return {};
        },
        false);
}

// ---- Unwrap -------------------------------------------------------------------------------

UvRefusal Unwrap(const ElementScope& scope) {
    const u32 set = SetOf(scope);
    const bool selected = !scope.session.UvPicks().EmptyAt(LevelOf(scope));
    u32 closed = 0;
    const UvRefusal refused = OverSelection(
        scope,
        [&](u32 m, wem::Mesh& mesh) -> UvRefusal {
            uv::EnsureUvSet(mesh, set);
            const uv::UvIslands islands = uv::BuildUvIslands(mesh, set);
            std::vector<u32> list;
            if (selected) {
                list = IslandsOfFaces(islands, SelectedFaces(scope, m, mesh));
            } else {
                // Every island a mark has not yet cut: a marked edge whose two
                // sides still agree -- the dashed mark (§5.1) -- is exactly an
                // edit Unwrap has not run over since it was made.
                const std::span<const u8> marks =
                    mesh.attributes.get<const u8>(geom::names::uvSeam(set), geom::Domain::Edge);
                std::vector<u32> pending;
                for (u32 e = 0; e < marks.size(); ++e)
                    if (marks[e] != 0 && SidesAgree(mesh, set, e))
                        pending.push_back(e);
                list = IslandsTouching(mesh, islands, pending);
                // And every island with no map at all -- new geometry, a
                // cleared set -- which no mark has to ask for.
                for (u32 island = 0; island < islands.count; ++island) {
                    const uv::UvBounds b = uv::BoundsOf(mesh, islands, island, set);
                    if (b.empty || (b.high.x - b.low.x) * (b.high.y - b.low.y) <= 1e-12f)
                        list.push_back(island);
                }
                list = Sorted(std::move(list));
            }
            closed += Flatten(mesh, islands, list, set);
            return {};
        },
        selected);
    if (refused.Refused())
        return refused;
    return closed != 0 ? UvRefusal{"edit.uv.refused.closed", closed} : UvRefusal{};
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
    });
}

UvRefusal ProjectCmd(const ElementScope& scope, uv::ProjectShape shape, const uv::ProjectFrame& frame) {
    const u32 set = SetOf(scope);
    return OverSelection(scope, [&](u32 m, wem::Mesh& mesh) -> UvRefusal {
        uv::EnsureUvSet(mesh, set);
        std::vector<geom::FaceId> faces;
        std::vector<u32> faceIds = SelectedFaces(scope, m, mesh);
        for (const u32 f : faceIds)
            faces.push_back(geom::FaceId(f));
        // The density is the model's before the projection replaces any of it.
        f32 density = 0.0f;
        {
            const uv::UvIslands before = uv::BuildUvIslands(mesh, set);
            density = NewIslandDensity(mesh, before, IslandsOfFaces(before, faceIds), set);
        }
        uv::Project(mesh, faces, set, shape, frame);
        // A projection is a new island (§6.2): at the median density, in the
        // strip, free.
        const uv::UvIslands islands = uv::BuildUvIslands(mesh, set);
        const std::vector<u32> list = IslandsOfFaces(islands, faceIds);
        if (density > 0.0f)
            for (const u32 island : list)
                uv::PlaceInStrip(mesh, islands, island, set, density, kDefaultResolution);
        SetFree(mesh, islands, list, set, true);
        return {};
    });
}

uv::ProjectFrame ProjectFrameOf(const ElementScope& scope, uv::ProjectShape shape, UvProjectAxis axis) {
    uv::ProjectFrame frame;
    const u32 set = SetOf(scope);
    (void)set;
    // The selected faces' vertices, once each.
    std::vector<Vector3f> points;
    for (const u32 m : SelectedMeshes(scope)) {
        const wem::Mesh* view = ViewMesh(scope, m);
        if (!view || !view->hasConnectivity())
            continue;
        const std::span<const Vector3f> positions =
            view->attributes.get<const Vector3f>(geom::names::kPosition, geom::Domain::Vertex);
        std::vector<u32> vertices;
        for (const u32 f : SelectedFaces(scope, m, *view))
            for (const geom::HalfedgeId h : view->topology().fh(geom::FaceId(f)))
                vertices.push_back(view->topology().from(h).value());
        for (const u32 v : Sorted(std::move(vertices)))
            if (v < positions.size())
                points.push_back(positions[v]);
    }
    if (points.empty())
        return frame;
    Vector3f centre{0, 0, 0};
    for (const Vector3f& p : points)
        centre = centre + p;
    centre = centre * (1.0f / static_cast<f32>(points.size()));
    frame.origin = centre;

    Vector3f n{0, 0, 1};
    if (axis == UvProjectAxis::X) {
        n = {1, 0, 0};
    } else if (axis == UvProjectAxis::Y) {
        n = {0, 1, 0};
    } else if (axis == UvProjectAxis::Z) {
        n = {0, 0, 1};
    } else {
        // The covariance, and its eigenvectors by Jacobi rotations: three by
        // three and symmetric, so a few sweeps settle it exactly enough.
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
        // The plane's normal is the least-variance axis; a cylinder's and a
        // sphere's pole the greatest.
        u32 pick = 0;
        for (u32 i = 1; i < 3; ++i) {
            const bool better = shape == uv::ProjectShape::Planar ? c[i][i] < c[pick][pick] : c[i][i] > c[pick][pick];
            if (better)
                pick = i;
        }
        n = Vector3f{static_cast<f32>(v[0][pick]), static_cast<f32>(v[1][pick]), static_cast<f32>(v[2][pick])};
    }
    const f32 length = n.length();
    n = length > 1e-12f ? n * (1.0f / length) : Vector3f{0, 0, 1};
    // Any two axes square to it: the one least along it, crossed twice.
    const Vector3f seed = std::abs(n.x) < 0.9f ? Vector3f{1, 0, 0} : Vector3f{0, 1, 0};
    Vector3f u = cross(seed, n);
    u = u * (1.0f / u.length());
    frame.axisN = n;
    frame.axisU = u;
    frame.axisV = cross(n, u);
    return frame;
}

UvRefusal StraightenCmd(const ElementScope& scope) {
    const u32 set = SetOf(scope);
    if (LevelOf(scope) != UvLevel::Edge)
        return {"edit.uv.refused.needs_edges"};
    return OverSelection(scope, [&](u32 m, wem::Mesh& mesh) -> UvRefusal {
        const uv::UvIslands islands = uv::BuildUvIslands(mesh, set);
        std::vector<geom::HalfedgeId> edges;
        if (const UvSelection* s = scope.session.UvPicks().Find(m))
            for (const u32 h : s->edges.Items())
                edges.push_back(geom::HalfedgeId(h));
        uv::Straighten(mesh, islands, edges, set);
        return {};
    });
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
    });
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
            for (const std::string& name : {geom::names::uvSeam(set), geom::names::uvPin(set)})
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

// ---- Arrange ----------------------------------------------------------------------------

UvRefusal BeginTransform(const ElementScope& scope, UvTransformGesture& gesture) {
    gesture = {};
    const u32 set = SetOf(scope);
    const Bounds2 bounds = SelectionBounds(scope, set);
    if (bounds.empty())
        return {"edit.uv.refused.empty_selection"};
    scope.session.Settle();
    const std::vector<u32> meshes = SelectedMeshes(scope);
    // The corners are found on the views before the weld: the weld keeps the
    // numbering, so the ids hold on the document mesh after it.
    std::vector<std::vector<u32>> corners;
    for (const u32 m : meshes) {
        const wem::Mesh* view = ViewMesh(scope, m);
        const uv::UvIslands islands = view ? uv::BuildUvIslands(*view, set) : uv::UvIslands{};
        corners.push_back(view ? MovedCorners(scope, m, *view, islands) : std::vector<u32>{});
    }
    if (const UvRefusal refused = BeginUvEdit(scope, meshes, gesture.edit); refused.Refused())
        return refused;
    wem::Model& model = ModelOf(scope.session);
    for (std::size_t i = 0; i < meshes.size(); ++i) {
        const std::span<const Vector2f> uvs =
            model.meshes[meshes[i]].attributes.get<const Vector2f>(geom::names::uv(set), geom::Domain::Halfedge);
        std::vector<Vector2f> start;
        for (const u32 c : corners[i])
            start.push_back(c < uvs.size() ? uvs[c] : Vector2f{0, 0});
        gesture.meshes.push_back(meshes[i]);
        gesture.corners.push_back(std::move(corners[i]));
        gesture.start.push_back(std::move(start));
    }
    gesture.pivot = bounds.centre();
    gesture.open = true;
    return {};
}

void TrackTransform(const ElementScope& scope, UvTransformGesture& gesture, const Vector2f& delta, f32 radians,
                    const Vector2f& scale) {
    if (!gesture.open)
        return;
    const u32 set = gesture.edit.set;
    const f32 c = std::cos(radians);
    const f32 s = std::sin(radians);
    wem::Model& model = ModelOf(scope.session);
    for (std::size_t i = 0; i < gesture.meshes.size(); ++i) {
        const std::span<Vector2f> uvs = model.meshes[gesture.meshes[i]].attributes.getOrCreate<Vector2f>(
            geom::names::uv(set), geom::Domain::Halfedge, geom::AttrType::F32x2);
        for (std::size_t k = 0; k < gesture.corners[i].size(); ++k) {
            const u32 corner = gesture.corners[i][k];
            if (corner >= uvs.size())
                continue;
            const Vector2f d = gesture.start[i][k] - gesture.pivot;
            const Vector2f scaled{d.x * scale.x, d.y * scale.y};
            uvs[corner] = gesture.pivot + Vector2f{scaled.x * c - scaled.y * s, scaled.x * s + scaled.y * c} + delta;
        }
    }
}

bool EndTransform(const ElementScope& scope, UvTransformGesture& gesture) {
    if (!gesture.open)
        return false;
    gesture.open = false;
    // A moved island that was locked stays locked (§7.1).
    return CommitUvEdit(scope, gesture.edit);
}

void CancelTransform(const ElementScope& scope, UvTransformGesture& gesture) {
    if (!gesture.open)
        return;
    gesture.open = false;
    wem::Model& model = ModelOf(scope.session);
    for (const MeshGeometryEdit::Change& change : gesture.edit.changes)
        if (change.before && change.mesh < model.meshes.size())
            model.meshes[change.mesh] = *change.before;
}

UvRefusal Flip(const ElementScope& scope, UvAxis axis) {
    return MapSelection(scope, [axis](const Vector2f& p, const Bounds2& b) {
        const Vector2f c = b.centre();
        return axis == UvAxis::U ? Vector2f{2.0f * c.x - p.x, p.y} : Vector2f{p.x, 2.0f * c.y - p.y};
    });
}

UvRefusal Rotate90(const ElementScope& scope, bool clockwise) {
    return MapSelection(scope, [clockwise](const Vector2f& p, const Bounds2& b) {
        const Vector2f c = b.centre();
        const Vector2f d = p - c;
        return clockwise ? c + Vector2f{d.y, -d.x} : c + Vector2f{-d.y, d.x};
    });
}

UvRefusal Align(const ElementScope& scope, UvAlign to) {
    // The edge (or centre line) of the selection's bounds that everything
    // aligns to.
    const auto target = [to](const Bounds2& b) {
        const Vector2f c = b.centre();
        switch (to) {
        case UvAlign::Left:
            return b.low.x;
        case UvAlign::Right:
            return b.high.x;
        case UvAlign::Top:
            return b.low.y;
        case UvAlign::Bottom:
            return b.high.y;
        case UvAlign::CentreU:
            return c.x;
        case UvAlign::CentreV:
            return c.y;
        }
        return 0.0f;
    };
    const bool alongU = to == UvAlign::Left || to == UvAlign::Right || to == UvAlign::CentreU;
    const UvLevel level = LevelOf(scope);
    if (level == UvLevel::Vertex || level == UvLevel::Edge) {
        // UV vertices line up on it.
        return MapSelection(scope, [&](const Vector2f& p, const Bounds2& b) {
            const f32 line = target(b);
            return alongU ? Vector2f{line, p.y} : Vector2f{p.x, line};
        });
    }
    // Islands move whole, each until its own edge meets the selection's.
    const u32 set = SetOf(scope);
    const Bounds2 bounds = SelectionBounds(scope, set);
    if (bounds.empty())
        return {"edit.uv.refused.empty_selection"};
    const f32 line = target(bounds);
    return OverSelection(scope, [&](u32 m, wem::Mesh& mesh) -> UvRefusal {
        const uv::UvIslands islands = uv::BuildUvIslands(mesh, set);
        const std::span<Vector2f> uvs =
            mesh.attributes.getOrCreate<Vector2f>(geom::names::uv(set), geom::Domain::Halfedge, geom::AttrType::F32x2);
        for (const u32 island : IslandsOfFaces(islands, SelectedFaces(scope, m, mesh))) {
            const u32 list[] = {island};
            Bounds2 own;
            for (const u32 c : CornersOfIslands(mesh, islands, list))
                if (c < uvs.size())
                    own.add(uvs[c]);
            if (own.empty())
                continue;
            const f32 at = target(own);
            const Vector2f delta = alongU ? Vector2f{line - at, 0.0f} : Vector2f{0.0f, line - at};
            for (const u32 c : CornersOfIslands(mesh, islands, list))
                if (c < uvs.size())
                    uvs[c] = uvs[c] + delta;
        }
        return {};
    });
}

UvRefusal FreeLock(const ElementScope& scope) {
    const u32 set = SetOf(scope);
    // All free when any was locked, across every selected mesh: one answer.
    bool anyLocked = false;
    for (const u32 m : SelectedMeshes(scope)) {
        const wem::Mesh* view = ViewMesh(scope, m);
        if (!view)
            continue;
        const uv::UvIslands islands = uv::BuildUvIslands(*view, set);
        for (const u32 island : IslandsOfFaces(islands, SelectedFaces(scope, m, *view)))
            anyLocked = anyLocked || !uv::IslandIsFree(*view, islands, island, set);
    }
    return OverSelection(scope, [&](u32 m, wem::Mesh& mesh) -> UvRefusal {
        uv::EnsureUvSet(mesh, set);
        const uv::UvIslands islands = uv::BuildUvIslands(mesh, set);
        SetFree(mesh, islands, IslandsOfFaces(islands, SelectedFaces(scope, m, mesh)), set, anyLocked);
        return {};
    });
}

UvRefusal StackCmd(const ElementScope& scope) {
    const u32 set = SetOf(scope);
    const UvSelections& picks = scope.session.UvPicks();
    if (picks.primaryMesh == wem::kInvalidIndex)
        return {"edit.uv.refused.empty_selection"};
    const std::vector<u32> meshes = SelectedMeshes(scope);
    if (meshes.size() > 1)
        return {"edit.mesh.refused.different_meshes"};
    UvRefusal shape;
    const UvRefusal refused = OverSelection(scope, [&](u32 m, wem::Mesh& mesh) -> UvRefusal {
        const uv::UvIslands islands = uv::BuildUvIslands(mesh, set);
        const std::vector<u32> list = IslandsOfFaces(islands, SelectedFaces(scope, m, mesh));
        if (list.size() < 2)
            return {"edit.uv.refused.empty_selection"};
        // The primary is the island of the last element clicked.
        u32 primary = list.front();
        if (picks.primaryMesh == m && picks.primaryElement != wem::kInvalidIndex) {
            const UvLevel level = LevelOf(scope);
            const geom::Topology& topology = mesh.topology();
            u32 face = picks.primaryElement;
            if (level == UvLevel::Vertex || level == UvLevel::Edge) {
                const geom::FaceId f = picks.primaryElement < topology.halfedgeCount()
                                           ? topology.face(geom::HalfedgeId(picks.primaryElement))
                                           : geom::FaceId();
                face = f.valid() ? f.value() : wem::kInvalidIndex;
            }
            const u32 island = islands.islandOf(face);
            if (island != wem::kInvalidIndex)
                primary = island;
        }
        const std::vector<u32> mirror = VertexMirror(mesh);
        for (const u32 other : list) {
            if (other == primary)
                continue;
            const uv::StackResult result = uv::Stack(mesh, islands, primary, other, set, mirror);
            if (!result.ok() && !shape.Refused())
                shape = {"edit.uv.refused.not_same_shape", static_cast<u32>(islands.facesOf(other).size()),
                         static_cast<u32>(islands.facesOf(primary).size())};
        }
        return {};
    });
    return refused.Refused() ? refused : shape;
}

UvRefusal MatchDensityCmd(const ElementScope& scope, u32 resolution) {
    const u32 set = SetOf(scope);
    const u32 at = resolution != 0 ? resolution : kDefaultResolution;
    return OverSelection(scope, [&](u32 m, wem::Mesh& mesh) -> UvRefusal {
        const uv::UvIslands islands = uv::BuildUvIslands(mesh, set);
        // The locked islands' median, or everyone's when none is locked.
        f32 density = uv::MedianDensity(mesh, islands, set, at, true);
        if (density <= 0.0f)
            density = uv::MedianDensity(mesh, islands, set, at, false);
        const std::vector<u32> list = IslandsOfFaces(islands, SelectedFaces(scope, m, mesh));
        uv::MatchDensity(mesh, islands, list, set, density, at);
        return {};
    });
}

UvRefusal PackCmd(const ElementScope& scope, const uv::PackOptions& options) {
    const u32 set = SetOf(scope);
    bool tiling = false;
    const UvRefusal refused = OverSelection(
        scope,
        [&](u32, wem::Mesh& mesh) -> UvRefusal {
            uv::EnsureUvSet(mesh, set);
            const uv::UvIslands islands = uv::BuildUvIslands(mesh, set);
            const uv::PackResult result = uv::Pack(mesh, islands, set, options);
            tiling = tiling || result.refusedTiling;
            return {};
        },
        false);
    if (refused.Refused())
        return refused;
    return tiling ? UvRefusal{"edit.uv.refused.tiling"} : UvRefusal{};
}

// ---- Sets --------------------------------------------------------------------------------

UvRefusal UnwrapForOcclusionCmd(const ElementScope& scope, u32 padding, f32 detail, f32* coverage) {
    if (!ShapeChartsAvailable())
        return {"edit.uv.seams.from_shape.unavailable"};
    EditSession& session = scope.session;
    session.Settle();
    wem::Model& model = ModelOf(session);
    UvSetEdit edit;
    // Set 1 where any mesh lacks it: a copy of set 0, as Add makes it.
    if (UvSetCount(model) < 2) {
        if (const std::optional<UvSetRefusal> refused = AddUvSet(scope, 0, edit))
            return {refused->key};
    }
    f32 least = 1.0f;
    for (const u32 m : UvMeshes(scope)) {
        wem::Mesh& mesh = model.meshes[m];
        auto found = std::find_if(edit.meshes.begin(), edit.meshes.end(),
                                  [m](const UvSetEdit::MeshChange& c) { return c.mesh == m; });
        std::shared_ptr<const wem::Mesh> before =
            found != edit.meshes.end() ? found->before : std::make_shared<const wem::Mesh>(mesh);
        if (!mesh.hasConnectivity())
            mesh.ensureConnectivity();
        const OcclusionResult result = UnwrapForOcclusion(mesh, 1, padding, detail);
        if (!result.ok()) {
            // Back as it was, every mesh: the button is one step or none.
            for (const UvSetEdit::MeshChange& change : edit.meshes)
                if (change.before)
                    model.meshes[change.mesh] = *change.before;
            if (found == edit.meshes.end())
                mesh = *before;
            // The one reason the unwrap gives is the charting's: no xatlas.
            return {"edit.uv.seams.from_shape.unavailable"};
        }
        least = std::min(least, result.coverage);
        const std::shared_ptr<const wem::Mesh> after = std::make_shared<const wem::Mesh>(mesh);
        if (found != edit.meshes.end())
            found->after = after;
        else
            edit.meshes.push_back({m, before, after});
    }
    std::sort(edit.meshes.begin(), edit.meshes.end(),
              [](const UvSetEdit::MeshChange& a, const UvSetEdit::MeshChange& b) { return a.mesh < b.mesh; });
    edit.activeAfter = 1;
    if (coverage)
        *coverage = least;
    session.Commit(EditStep(std::move(edit)));
    return {};
}

// ---- Selection ---------------------------------------------------------------------------

UvRefusal UvSelect(const ElementScope& scope, ElementCommand command) {
    const u32 set = SetOf(scope);
    const UvLevel level = LevelOf(scope);
    UvSelections& picks = scope.session.UvPicksToChange();
    for (const u32 m : UvMeshes(scope)) {
        const PreparedMesh* prepared = scope.views.Of(m);
        const wem::Mesh* view = ViewMesh(scope, m);
        if (!prepared || !view || !view->hasConnectivity())
            continue;
        const geom::Topology& topology = view->topology();
        const uv::UvIslands islands = uv::BuildUvIslands(*view, set);
        UvSelection& selection = picks.Of(m);
        IndexSelection& at = selection.At(level);

        // Every element of the level, for All and Invert.
        const auto everything = [&]() {
            std::vector<u32> all;
            if (level == UvLevel::Face || level == UvLevel::Island) {
                for (u32 f = 0; f < topology.faceCount(); ++f)
                    if (!topology.isDeleted(geom::FaceId(f)))
                        all.push_back(f);
            } else if (level == UvLevel::Vertex) {
                for (u32 h = 0; h < islands.wedgeOfCorner.size(); ++h)
                    if (islands.wedgeOfCorner[h] != wem::kInvalidIndex)
                        all.push_back(h);
            } else {
                // One side per UV edge, as the pick names them.
                for (u32 h = 0; h < topology.halfedgeCount(); ++h)
                    if (!topology.isDeleted(geom::HalfedgeId(h)) && topology.face(geom::HalfedgeId(h)).valid() &&
                        UvEdgeSide(*view, islands, h) == h)
                        all.push_back(h);
            }
            return all;
        };
        // The faces, and back to the level: through wedges for corners, through
        // their sides for UV edges.
        const auto toLevel = [&](const std::vector<u32>& faces) {
            std::vector<u32> out;
            if (level == UvLevel::Face || level == UvLevel::Island)
                return faces;
            for (const u32 f : faces)
                for (const geom::HalfedgeId h : topology.fh(geom::FaceId(f)))
                    out.push_back(level == UvLevel::Edge ? UvEdgeSide(*view, islands, h.value()) : h.value());
            return Sorted(std::move(out));
        };

        switch (command) {
        case ElementCommand::All:
            at.SetAll(everything());
            break;
        case ElementCommand::None:
            at.Clear();
            break;
        case ElementCommand::Invert: {
            std::vector<u32> inverted;
            for (const u32 e : everything())
                if (!at.Contains(e))
                    inverted.push_back(e);
            at.SetAll(inverted);
            break;
        }
        case ElementCommand::Linked: {
            // Linked in UV space is the island (§10.2).
            std::vector<u32> faces;
            for (const u32 island : IslandsOfFaces(islands, SelectedFaces(scope, m, *view)))
                for (const u32 f : islands.facesOf(island))
                    faces.push_back(f);
            at.SetAll(toLevel(Sorted(std::move(faces))));
            break;
        }
        case ElementCommand::Grow:
        case ElementCommand::Shrink: {
            geom::ElementSet faces;
            faces.faces = SelectedFaces(scope, m, *view);
            const geom::ElementSet moved = command == ElementCommand::Grow
                                               ? geom::Grow(*view, prepared->points, faces)
                                               : geom::Shrink(*view, prepared->points, faces);
            // Within the islands already selected: growing across a cut would
            // select UV space the selection does not touch.
            const std::vector<u32> within = IslandsOfFaces(islands, faces.faces);
            std::vector<u32> kept;
            for (const u32 f : moved.faces)
                if (std::binary_search(within.begin(), within.end(), islands.islandOf(f)))
                    kept.push_back(f);
            at.SetAll(toLevel(kept));
            break;
        }
        case ElementCommand::Loop:
        case ElementCommand::Ring: {
            if (level != UvLevel::Edge)
                break;
            std::vector<u32> out;
            for (const u32 h : selection.edges.Items()) {
                if (h >= topology.halfedgeCount())
                    continue;
                const geom::EdgeId edge = geom::Topology::edge(geom::HalfedgeId(h));
                const geom::ElementSet walked = command == ElementCommand::Loop
                                                    ? geom::EdgeLoop(*view, prepared->points, edge)
                                                    : geom::EdgeRing(*view, prepared->points, edge);
                for (const u32 e : walked.edges)
                    for (u32 side = 0; side < 2; ++side) {
                        const geom::HalfedgeId side_h = geom::Topology::halfedge(geom::EdgeId(e), side);
                        if (topology.face(side_h).valid())
                            out.push_back(UvEdgeSide(*view, islands, side_h.value()));
                    }
            }
            at.AddAll(Sorted(std::move(out)));
            break;
        }
        case ElementCommand::Sharp:
            break;
        }
    }
    return {};
}

} // namespace whiteout::flakes::edit
