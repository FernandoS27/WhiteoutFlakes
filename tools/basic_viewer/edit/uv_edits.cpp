#include "edit/uv_edits.h"

#include "edit/uv_pick.h"
#include "export/uv_charts.h"

#include <whiteout/models/wem/geometry/attributes.h>
#include <whiteout/models/wem/geometry/modelling.h>
#include <whiteout/models/wem/geometry/ops.h>
#include <whiteout/models/wem/geometry/select.h>
#include <whiteout/models/wem/geometry/uv/checks.h>
#include <whiteout/models/wem/geometry/uv/layout.h>
#include <whiteout/models/wem/geometry/uv/seams.h>
#include <whiteout/models/wem/native/mdx_native.h>
#include <whiteout/models/wem/reflect_bytes.h>
#include <whiteout/models/wem/skinning/mirror.h>
#include <whiteout/models/wem/skinning/points.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <deque>
#include <map>
#include <optional>
#include <set>
#include <thread>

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
    const UvSelection* selection = ActiveUvPicks(scope.session).Find(mesh);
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
    const UvSelection* selection = ActiveUvPicks(scope.session).Find(mesh);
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
    const UvSelection* selection = ActiveUvPicks(scope.session).Find(mesh);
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

/// What a notice calls the part face @p f is on: its section's name, else the
/// mesh's.
std::string PartName(const wem::Mesh& mesh, u32 f) {
    const std::span<const u32> sections = mesh.faceSections();
    if (f < sections.size() && sections[f] < mesh.sections.size() && !mesh.sections[sections[f]].name.empty())
        return mesh.sections[sections[f]].name;
    return mesh.name;
}

/// Touched (R§4.1): every island of @p after with a face whose corner's UV or
/// pin differs from @p before's, bit for bit. The only writer of `uvFreeN`
/// inside an edit; @p before is the edit's start on the same welded numbering.
void MarkTouched(const wem::Mesh& before, wem::Mesh& after, u32 set) {
    if (!after.hasConnectivity())
        return;
    const geom::Topology& topology = after.topology();
    // A UV edit never changes topology; if one ever did, every face is touched.
    const bool same = before.hasConnectivity() && before.topology().halfedgeCount() == topology.halfedgeCount();
    const std::string uvName = geom::names::uv(set);
    const std::string pinName = geom::names::uvPin(set);
    const std::span<const Vector2f> uvBefore = before.attributes.get<const Vector2f>(uvName, geom::Domain::Halfedge);
    const std::span<const Vector2f> uvAfter = after.attributes.get<const Vector2f>(uvName, geom::Domain::Halfedge);
    const std::span<const u8> pinBefore = before.attributes.get<const u8>(pinName, geom::Domain::Halfedge);
    const std::span<const u8> pinAfter = after.attributes.get<const u8>(pinName, geom::Domain::Halfedge);
    // A missing layer reads as zeros, as `EnsureUvSet` would have made it.
    const auto uvAt = [](std::span<const Vector2f> uvs, u32 h) { return h < uvs.size() ? uvs[h] : Vector2f{0, 0}; };
    const auto pinAt = [](std::span<const u8> pins, u32 h) { return h < pins.size() ? pins[h] : u8{0}; };
    std::vector<u32> changed;
    for (u32 f = 0; f < topology.faceCount(); ++f) {
        if (topology.isDeleted(geom::FaceId(f)))
            continue;
        bool moved = !same;
        for (const geom::HalfedgeId h : topology.fh(geom::FaceId(f))) {
            if (moved)
                break;
            const Vector2f a = uvAt(uvBefore, h.value());
            const Vector2f b = uvAt(uvAfter, h.value());
            moved = std::memcmp(&a, &b, sizeof(Vector2f)) != 0 || pinAt(pinBefore, h.value()) != pinAt(pinAfter, h.value());
        }
        if (moved)
            changed.push_back(f);
    }
    if (changed.empty())
        return;
    const uv::UvIslands islands = uv::BuildUvIslands(after, set);
    const std::span<u8> flags =
        after.attributes.getOrCreate<u8>(geom::names::uvFree(set), geom::Domain::Face, geom::AttrType::Bool);
    for (const u32 island : IslandsOfFaces(islands, changed))
        for (const u32 f : islands.facesOf(island))
            if (f < flags.size())
                flags[f] = 1;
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

/// The median density of @p others -- the other meshes on the image -- or zero:
/// what a mesh with nothing mapped of its own is born at, as new geometry is.
f32 ImageDensity(std::span<wem::Mesh> others, u32 set) {
    std::vector<f32> theirs;
    for (const wem::Mesh& other : others)
        if (const f32 d = uv::MedianDensity(other, uv::BuildUvIslands(other, set), set, kDefaultResolution, false);
            d > 0.0f)
            theirs.push_back(d);
    if (theirs.empty())
        return 0.0f;
    std::sort(theirs.begin(), theirs.end());
    return theirs[theirs.size() / 2];
}

/// With nothing in the set mapped to take a density from, a new island fits the
/// tile instead: half a tile's area leaves a long one wider than the tile.
void FitTile(wem::Mesh& mesh, const uv::UvIslands& islands, u32 island, u32 set) {
    constexpr f32 kMost = 0.9f;
    const uv::UvBounds bounds = uv::BoundsOf(mesh, islands, island, set);
    const f32 extent = std::max(bounds.width(), bounds.height());
    if (!bounds.empty && extent > kMost)
        uv::TransformIsland(mesh, islands, island, set, kMost / extent, Vector2f{0.0f, 0.0f});
}

/// Lays @p list in the tile's free space (R§4.3), each at the size it has, with
/// every other island an obstacle -- @p obstacles' too, the other meshes that
/// draw the same image (R§10); what finds no room goes to the staging strip at
/// @p density. @p grouped lands them as one block.
void PlaceNew(wem::Mesh& mesh, const uv::UvIslands& islands, std::span<const u32> list, u32 set, f32 density,
              bool grouped, std::span<wem::Mesh> obstacles) {
    if (list.empty())
        return;
    std::vector<u8> movable(islands.count, 0);
    std::vector<u32> groupOf(grouped ? islands.count : 0, wem::kInvalidIndex);
    for (const u32 island : list) {
        movable[island] = 1;
        if (grouped)
            groupOf[island] = 0;
    }
    std::vector<u32> unplaced;
    if (obstacles.empty()) {
        unplaced = uv::PlaceInFreeSpace(mesh, islands, set, movable, groupOf, kDefaultResolution);
    } else {
        // PlaceInFreeSpace's rules over one map with the others fixed on it.
        std::vector<uv::UvIslands> fixedIslands;
        std::vector<std::vector<u8>> fixed;
        for (wem::Mesh& other : obstacles) {
            fixedIslands.push_back(uv::BuildUvIslands(other, set));
            fixed.emplace_back(fixedIslands.back().count, u8{0});
        }
        std::vector<uv::PackInput> inputs;
        inputs.push_back({&mesh, &islands, set, movable, groupOf});
        for (usize i = 0; i < obstacles.size(); ++i)
            inputs.push_back({&obstacles[i], &fixedIslands[i], set, fixed[i], {}});
        uv::PackOptions options;
        options.resolution = kDefaultResolution;
        options.allowScale = false;
        options.refuseTiling = false;
        options.keepStacks = false;
        unplaced = uv::PackMeshes(inputs, options).unplacedByInput.front();
    }
    for (const u32 island : unplaced)
        uv::PlaceInStrip(mesh, islands, island, set, density, kDefaultResolution);
}

/// Flattens @p list (R§4.3): an island that had a map is fitted back over it; one
/// that had none -- a degenerate map, a new island -- is brought to the model's
/// median density and laid in the tile's free space. The closed ones are
/// counted and left.
u32 Flatten(wem::Mesh& mesh, const uv::UvIslands& islands, std::span<const u32> list, u32 set,
            std::span<wem::Mesh> obstacles = {}) {
    u32 closed = 0;
    f32 density = NewIslandDensity(mesh, islands, list, set);
    bool reference = uv::MedianDensity(mesh, islands, set, kDefaultResolution, false) > 0.0f;
    if (const f32 image = reference ? 0.0f : ImageDensity(obstacles, set); image > 0.0f) {
        density = image;
        reference = true;
    }
    std::vector<u32> unmapped;
    for (const u32 island : list) {
        if (island < islands.closed.size() && islands.closed[island]) {
            ++closed;
            continue;
        }
        const uv::UvBounds before = uv::BoundsOf(mesh, islands, island, set);
        const bool hadMap = !before.empty && (before.high.x - before.low.x) * (before.high.y - before.low.y) > 1e-12f;
        uv::Lscm(mesh, islands, island, set);
        if (!hadMap && density > 0.0f) {
            const f32 now = uv::TexelDensity(mesh, islands, island, set, kDefaultResolution);
            if (now > 0.0f)
                uv::TransformIsland(mesh, islands, island, set, density / now, Vector2f{0.0f, 0.0f});
            if (!reference)
                FitTile(mesh, islands, island, set);
            unmapped.push_back(island);
        }
    }
    PlaceNew(mesh, islands, unmapped, set, density, false, obstacles);
    return closed;
}

/// The sides of @p e that disagree get side 0's UVs, a whole wedge at a time so
/// no face round either end tears: what makes a cleared mark stop cutting.
void WeldAcross(wem::Mesh& mesh, const uv::UvIslands& islands, std::span<const u32> edges, u32 set) {
    const geom::Topology& topology = mesh.topology();
    const std::span<Vector2f> uvs =
        mesh.attributes.getOrCreate<Vector2f>(geom::names::uv(set), geom::Domain::Halfedge, geom::AttrType::F32x2);
    for (const u32 e : edges) {
        const geom::HalfedgeId h0 = geom::Topology::halfedge(geom::EdgeId(e), 0);
        const geom::HalfedgeId h1 = geom::Topology::halfedge(geom::EdgeId(e), 1);
        if (!topology.face(h0).valid() || !topology.face(h1).valid())
            continue;
        // h0 runs a->b and h1 b->a, so the ends pair as (h0, next(h1)) and
        // (next(h0), h1).
        const std::pair<geom::HalfedgeId, geom::HalfedgeId> ends[2] = {{h0, topology.next(h1)},
                                                                        {topology.next(h0), h1}};
        for (const auto& [keep, move] : ends) {
            const u32 wedge = islands.wedgeOf(move);
            if (keep.index() >= uvs.size() || wedge == wem::kInvalidIndex)
                continue;
            const Vector2f value = uvs[keep.index()];
            for (const u32 c : islands.cornersOf(wedge))
                if (c < uvs.size())
                    uvs[c] = value;
        }
    }
}

/// The interior edges of @p island that still cut it though nothing marks them:
/// what a clear left open, which a re-solve closes first so the island is the
/// one its marks describe. Section borders cut on their own and stay.
std::vector<u32> StaleCuts(const wem::Mesh& mesh, const uv::UvIslands& islands, u32 island, u32 set) {
    std::vector<u32> out;
    const std::span<const u8> marks = mesh.attributes.get<const u8>(geom::names::uvSeam(set), geom::Domain::Edge);
    if (marks.empty())
        return out;
    const geom::Topology& topology = mesh.topology();
    const std::span<const u32> sections = mesh.faceSections();
    for (const u32 f : islands.facesOf(island))
        for (const geom::HalfedgeId h : topology.fh(geom::FaceId(f))) {
            const geom::FaceId across = topology.face(topology.opposite(h));
            const u32 e = geom::Topology::edge(h).value();
            if (!across.valid() || across.value() < f || islands.islandOf(across.value()) != island)
                continue;
            if ((e < marks.size() && marks[e] != 0) || SidesAgree(mesh, set, e))
                continue;
            if (f < sections.size() && across.value() < sections.size() && sections[f] != sections[across.value()])
                continue;
            out.push_back(e);
        }
    return Sorted(std::move(out));
}

/// @p island re-solved in place, its stale cuts welded first.
void Resolve(wem::Mesh& mesh, u32 island, u32 set) {
    uv::UvIslands islands = uv::BuildUvIslands(mesh, set);
    const std::vector<u32> stale = StaleCuts(mesh, islands, island, set);
    if (!stale.empty()) {
        const u32 face = islands.facesOf(island).front();
        WeldAcross(mesh, islands, stale, set);
        islands = uv::BuildUvIslands(mesh, set);
        island = islands.islandOf(face);
    }
    const u32 one[] = {island};
    Flatten(mesh, islands, one, set);
}

/// The islands @p edges slit (R§4.5): a marked edge with the same island on both
/// sides whose corners still agree -- a cut not yet opened. An edge with two
/// islands either side only separated them, and nothing re-solves for it.
std::vector<u32> SlitIslands(const wem::Mesh& mesh, const uv::UvIslands& islands, std::span<const u32> edges, u32 set) {
    std::vector<u32> out;
    const std::span<const u8> marks = mesh.attributes.get<const u8>(geom::names::uvSeam(set), geom::Domain::Edge);
    const geom::Topology& topology = mesh.topology();
    for (const u32 e : edges) {
        if (e >= marks.size() || marks[e] == 0)
            continue;
        const geom::FaceId a = topology.face(geom::Topology::halfedge(geom::EdgeId(e), 0));
        const geom::FaceId b = topology.face(geom::Topology::halfedge(geom::EdgeId(e), 1));
        if (!a.valid() || !b.valid())
            continue;
        const u32 island = islands.islandOf(a.value());
        if (island != wem::kInvalidIndex && island == islands.islandOf(b.value()) && SidesAgree(mesh, set, e))
            out.push_back(island);
    }
    return Sorted(std::move(out));
}

/// What Live left for later: islands the budget did not reach, and locked ones
/// a slit crossed, which wait for Unlock (R§4.2). One face of each.
struct LiveLeft {
    std::vector<u32> overBudget;
    std::vector<u32> locked;
};

/// Re-solves the islands @p edges slit, in place (§4.5's Live). A fully pinned
/// one keeps its map and its mark waits, dashed; past the budget the rest wait
/// for `U`.
LiveLeft LiveResolve(const ElementScope& scope, wem::Mesh& mesh, std::span<const u32> edges, u32 set) {
    LiveLeft left;
    if (!scope.session.UvView().live || edges.empty())
        return left;
    const auto started = std::chrono::steady_clock::now();
    const auto budget = std::chrono::milliseconds(scope.session.UvView().liveBudgetMs);
    const uv::UvIslands islands = uv::BuildUvIslands(mesh, set);
    // By a face each, since every re-solve renumbers what follows it.
    std::vector<u32> faces;
    for (const u32 island : SlitIslands(mesh, islands, edges, set)) {
        if (uv::IslandIsPinned(mesh, islands, island, set))
            left.locked.push_back(islands.facesOf(island).front());
        else
            faces.push_back(islands.facesOf(island).front());
    }
    for (const u32 face : faces) {
        if (std::chrono::steady_clock::now() - started >= budget) {
            left.overBudget.push_back(face);
            continue;
        }
        Resolve(mesh, uv::BuildUvIslands(mesh, set).islandOf(face), set);
    }
    return left;
}

/// The notice for what Live left, for mesh @p m: the locked islands first
/// (their Unlock is the only way on), then the budget's (`U`).
UvRefusal LiveNotice(u32 m, const wem::Mesh& mesh, const LiveLeft& left) {
    if (!left.locked.empty()) {
        UvRefusal out{"edit.uv.live.locked_waits", static_cast<u32>(left.locked.size()), 0,
                      PartName(mesh, left.locked.front())};
        out.next.kind = UvNextKind::Unlock;
        out.next.parts.push_back({m, {}, left.locked});
        return out;
    }
    if (!left.overBudget.empty()) {
        UvRefusal out{"edit.uv.unwrap.live.paused"};
        out.next.kind = UvNextKind::Unwrap;
        out.next.parts.push_back({m, {}, left.overBudget});
        return out;
    }
    return {};
}

/// Sew (D§7.3) over @p edges, whose marks are already cleared: at each edge
/// that parts two islands the smaller side's corners take the larger's, and
/// the joined island is solved with the larger side pinned.
void SewJoins(wem::Mesh& mesh, std::span<const u32> edges, u32 set) {
    // The UVs across a cleared edge still disagree, so they still cut: the
    // islands read now are the two sides.
    const uv::UvIslands before = uv::BuildUvIslands(mesh, set);
    const geom::Topology& topology = mesh.topology();
    std::vector<std::pair<u32, u32>> joins;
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
            const std::pair<geom::HalfedgeId, geom::HalfedgeId> ends[2] = {{from, topology.next(into)},
                                                                            {topology.next(from), into}};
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
}

/// A cleared mark is a cut undone (R§4.5): where @p edges still part two
/// islands the smaller comes to the larger, which is Sew; where they part one
/// island from itself the slit closes and the island re-solves -- unless that
/// would leave it closed, which keeps its coordinates and names one of its
/// faces in the return. The marks are already cleared.
u32 CloseCuts(wem::Mesh& mesh, std::span<const u32> edges, u32 set) {
    SewJoins(mesh, edges, set);
    const uv::UvIslands islands = uv::BuildUvIslands(mesh, set);
    const geom::Topology& topology = mesh.topology();
    // The slits, by island: an edge that still cuts with one island round it.
    std::map<u32, std::vector<u32>> slits;
    for (const u32 e : edges) {
        const geom::FaceId a = topology.face(geom::Topology::halfedge(geom::EdgeId(e), 0));
        const geom::FaceId b = topology.face(geom::Topology::halfedge(geom::EdgeId(e), 1));
        if (!a.valid() || !b.valid() || SidesAgree(mesh, set, e))
            continue;
        const u32 island = islands.islandOf(a.value());
        if (island != wem::kInvalidIndex && island == islands.islandOf(b.value()))
            slits[islands.facesOf(island).front()].push_back(e);
    }
    u32 closedFace = wem::kInvalidIndex;
    for (const auto& [face, cut] : slits) {
        // Tried on a copy first: a slit whose closing leaves no boundary at all
        // keeps what it has (Live never adds a seam; only `U` does).
        wem::Mesh trial = mesh;
        const uv::UvIslands now = uv::BuildUvIslands(trial, set);
        WeldAcross(trial, now, cut, set);
        const uv::UvIslands welded = uv::BuildUvIslands(trial, set);
        const u32 island = welded.islandOf(face);
        if (island != wem::kInvalidIndex && welded.closed[island]) {
            closedFace = face;
            continue;
        }
        mesh = std::move(trial);
        Resolve(mesh, island, set);
    }
    return closedFace;
}

/// Every selected mesh: those with anything selected at the active level.
std::vector<u32> SelectedMeshes(const ElementScope& scope) {
    std::vector<u32> out;
    const UvLevel level = LevelOf(scope);
    for (const u32 m : UvMeshes(scope)) {
        const UvSelection* s = ActiveUvPicks(scope.session).Find(m);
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

const UvSelections& ActiveUvPicks(const EditSession& session) {
    static const UvSelections kNone;
    return session.UvView().meshLevel ? kNone : session.UvPicks();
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
    /// The checks, and what they were made at.
    UvProblems problems;
    u32 problemsSet = ~0u;
    u32 problemsGeneration = ~0u;
    u64 problemsOptions = ~0ull;
    bool problemsValid = false;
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
    if (UvTargetCache* cache = session.UvCache().Get<UvTargetCache>()) {
        for (UvTargetCache::Entry& entry : cache->meshes)
            entry.valid = false;
        cache->problemsValid = false;
    }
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
        MarkTouched(unchanged, mesh, edit.set);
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
    } else if (scope.session.UvView().live) {
        const u32 closed = CloseCuts(document, all, set);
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

} // namespace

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

/// The marked edges of @p mesh both of whose faces the selection covers, read
/// on @p view.
std::vector<u32> SeamsInside(const ElementScope& scope, u32 mesh, const wem::Mesh& view) {
    std::vector<u32> out;
    if (!view.hasConnectivity())
        return out;
    const std::vector<u32> faces = SelectedFaces(scope, mesh, view);
    const std::span<const u8> marks =
        view.attributes.get<const u8>(geom::names::uvSeam(SetOf(scope)), geom::Domain::Edge);
    const geom::Topology& topology = view.topology();
    for (u32 e = 0; e < marks.size(); ++e) {
        if (marks[e] == 0)
            continue;
        const geom::FaceId a = topology.face(geom::Topology::halfedge(geom::EdgeId(e), 0));
        const geom::FaceId b = topology.face(geom::Topology::halfedge(geom::EdgeId(e), 1));
        if (a.valid() && b.valid() && std::binary_search(faces.begin(), faces.end(), a.value()) &&
            std::binary_search(faces.begin(), faces.end(), b.value()))
            out.push_back(e);
    }
    return out;
}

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
    for (const u32 m : meshes) {
        const wem::Mesh* view = ViewMesh(scope, m);
        edges.push_back(view ? SelectedMeshEdges(scope, m, *view) : std::vector<u32>{});
    }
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
            const std::vector<u32> mirror = VertexMirror(mesh);
            if (!mirror.empty())
                uv::MirrorMarks(mesh, set, mirror);
            return {};
        },
        false);
}

// ---- Unwrap -------------------------------------------------------------------------------

namespace {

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

/// The meshes besides @p m that draw its image: what a new island lands clear of.
std::vector<wem::Mesh> ObstaclesOf(const ElementScope& scope, u32 m, u32 set) {
    const u32 image = UvImageOf(scope.session.Document(), scope.session.ModelIndex(), scope.session.Profile(), m, set);
    const u32 skip[] = {m};
    return OthersOnImage(scope, skip, image, set);
}

/// Unwraps the islands @p faces are in (R§4.4): a closed one is opened first,
/// down its side away from the front (+X, the figure's), what a clear left
/// cutting is closed, and each is flattened and landed as §4.3 says. The
/// notice for an added seam goes in @p said, once. @p obstacles are the other
/// meshes on its image, which a new island lands clear of.
void UnwrapFaces(u32 m, wem::Mesh& mesh, std::span<const u32> faces, u32 set, UvRefusal& said,
                 std::span<wem::Mesh> obstacles = {}) {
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
        options.visible = Vector3f{1.0f, 0.0f, 0.0f};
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
    Flatten(mesh, islands, list, set, obstacles);
    if (closedFace != wem::kInvalidIndex && !said.Refused()) {
        said = {"edit.uv.unwrap.closing_seam", 0, 0, PartName(mesh, closedFace)};
        said.next.kind = UvNextKind::Select;
        UvNext::Part part{m, {}, {}};
        for (const geom::EdgeId e : added)
            part.edges.push_back(e.value());
        said.next.parts.push_back(std::move(part));
    }
}

} // namespace

UvRefusal Unwrap(const ElementScope& scope) {
    const u32 set = SetOf(scope);
    const UvLevel level = LevelOf(scope);
    const bool selected = !ActiveUvPicks(scope.session).EmptyAt(level);
    UvRefusal said;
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
                // Every island a mark has not yet cut: a marked edge whose two
                // sides still agree -- the dashed mark (§5.1) -- is exactly an
                // edit Unwrap has not run over since it was made.
                const std::span<const u8> marks =
                    mesh.attributes.get<const u8>(geom::names::uvSeam(set), geom::Domain::Edge);
                std::vector<u32> pending;
                for (u32 e = 0; e < marks.size(); ++e)
                    if (marks[e] != 0 && SidesAgree(mesh, set, e))
                        pending.push_back(e);
                std::vector<u32> list = IslandsTouching(mesh, islands, pending);
                // And every island with no map at all -- new geometry, a
                // cleared set -- which no mark has to ask for.
                for (u32 island = 0; island < islands.count; ++island) {
                    const uv::UvBounds b = uv::BoundsOf(mesh, islands, island, set);
                    if (b.empty || (b.high.x - b.low.x) * (b.high.y - b.low.y) <= 1e-12f)
                        list.push_back(island);
                }
                for (const u32 island : Sorted(std::move(list)))
                    faces.push_back(islands.facesOf(island).front());
            }
            std::vector<wem::Mesh> obstacles = ObstaclesOf(scope, m, set);
            UnwrapFaces(m, mesh, faces, set, said, obstacles);
            return {};
        },
        selected);
    return refused.Refused() ? refused : said;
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
        bool reference = false;
        std::vector<wem::Mesh> obstacles = ObstaclesOf(scope, m, set);
        {
            const uv::UvIslands before = uv::BuildUvIslands(mesh, set);
            density = NewIslandDensity(mesh, before, IslandsOfFaces(before, faceIds), set);
            reference = uv::MedianDensity(mesh, before, set, kDefaultResolution, false) > 0.0f;
        }
        if (const f32 image = reference ? 0.0f : ImageDensity(obstacles, set); image > 0.0f) {
            density = image;
            reference = true;
        }
        uv::Project(mesh, faces, set, shape, frame);
        // A projection is new islands (R§4.3): at the median density, laid
        // together in the tile's free space, the strip only when there is none.
        const uv::UvIslands islands = uv::BuildUvIslands(mesh, set);
        const std::vector<u32> list = IslandsOfFaces(islands, faceIds);
        if (density > 0.0f)
            uv::MatchDensity(mesh, islands, list, set, density, kDefaultResolution);
        if (!reference)
            for (const u32 island : list)
                FitTile(mesh, islands, island, set);
        // A projection's pieces land together; Box's six sides would land on
        // one another as a block, so each finds its own place.
        PlaceNew(mesh, islands, list, set, density, shape != uv::ProjectShape::Box, obstacles);
        return {};
    });
}

uv::ProjectFrame ProjectFrameOf(const ElementScope& scope, uv::ProjectShape shape, UvProjectAxis axis,
                                const UvProjectView& view) {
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
    const auto unit = [](const Vector3f& v) {
        const f32 length = v.length();
        return length > 1e-12f ? v * (1.0f / length) : Vector3f{0, 0, 1};
    };
    if (axis == UvProjectAxis::View) {
        // u along the screen's right and v down it: the window draws v
        // downwards, so the map reads the way the view does.
        const Vector3f look = unit(view.look);
        const Vector3f right = unit(cross(look, view.up));
        frame.axisU = right;
        frame.axisV = cross(look, right);
        frame.axisN = cross(frame.axisU, frame.axisV);
        return frame;
    }
    if (shape == uv::ProjectShape::Box && axis != UvProjectAxis::Fit) {
        // Box reads all six directions of its frame: the model's own axes.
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
        if (shape == uv::ProjectShape::Box) {
            // The three principal axes themselves, right-handed.
            frame.axisU = unit(Vector3f{static_cast<f32>(v[0][0]), static_cast<f32>(v[1][0]), static_cast<f32>(v[2][0])});
            frame.axisV = unit(Vector3f{static_cast<f32>(v[0][1]), static_cast<f32>(v[1][1]), static_cast<f32>(v[2][1])});
            frame.axisN = unit(cross(frame.axisU, frame.axisV));
            frame.axisV = cross(frame.axisN, frame.axisU);
            return frame;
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

UvRefusal SeamsByAngleCmd(const ElementScope& scope, f32 degrees) {
    const bool selected = !ActiveUvPicks(scope.session).EmptyAt(LevelOf(scope));
    UvRefusal said;
    const UvRefusal refused = OverSelection(
        scope,
        [&](u32 m, wem::Mesh& mesh) -> UvRefusal {
            const geom::ElementSet sharp = geom::SharpEdges(mesh, degrees * 0.01745329252f);
            std::vector<u32> edges;
            if (selected) {
                // Only among the selected faces: an edge with a selected face.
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
            } else {
                edges = sharp.edges;
            }
            if (edges.empty())
                return {};
            UvRefusal one = ApplySeams(scope, m, mesh, Sorted(std::move(edges)), true);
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
    // Moving an island touches it (R§4.1); the commit says so.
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

UvRefusal LockCmd(const ElementScope& scope) {
    const u32 set = SetOf(scope);
    // Unlocked when every selected island already was locked, and locked
    // otherwise, across every selected mesh: one answer.
    bool any = false;
    bool allLocked = true;
    for (const u32 m : SelectedMeshes(scope)) {
        const wem::Mesh* view = ViewMesh(scope, m);
        if (!view)
            continue;
        const uv::UvIslands islands = uv::BuildUvIslands(*view, set);
        for (const u32 island : IslandsOfFaces(islands, SelectedFaces(scope, m, *view))) {
            any = true;
            allLocked = allLocked && uv::IslandIsPinned(*view, islands, island, set);
        }
    }
    const bool unlock = any && allLocked;
    UvRefusal said;
    const UvRefusal refused = OverSelection(scope, [&](u32 m, wem::Mesh& mesh) -> UvRefusal {
        uv::EnsureUvSet(mesh, set);
        const uv::UvIslands islands = uv::BuildUvIslands(mesh, set);
        const geom::Topology& topology = mesh.topology();
        const std::span<u8> pins =
            mesh.attributes.getOrCreate<u8>(geom::names::uvPin(set), geom::Domain::Halfedge, geom::AttrType::Bool);
        const std::span<const u8> marks = mesh.attributes.get<const u8>(geom::names::uvSeam(set), geom::Domain::Edge);
        // Unlocking frees what a seam was waiting on (R§4.2): its marks whose
        // sides still agree are the dashed ones.
        std::vector<u32> waiting;
        for (const u32 island : IslandsOfFaces(islands, SelectedFaces(scope, m, mesh)))
            for (const u32 f : islands.facesOf(island))
                for (const geom::HalfedgeId h : topology.fh(geom::FaceId(f))) {
                    if (h.index() < pins.size())
                        pins[h.index()] = unlock ? 0 : 1;
                    const u32 e = geom::Topology::edge(h).value();
                    if (unlock && e < marks.size() && marks[e] != 0 && SidesAgree(mesh, set, e))
                        waiting.push_back(e);
                }
        if (unlock && !waiting.empty()) {
            UvRefusal left = LiveNotice(m, mesh, LiveResolve(scope, mesh, Sorted(std::move(waiting)), set));
            if (!said.Refused())
                said = std::move(left);
        }
        return {};
    });
    return refused.Refused() ? refused : said;
}

UvRefusal StackCmd(const ElementScope& scope) {
    const u32 set = SetOf(scope);
    const UvSelections& picks = ActiveUvPicks(scope.session);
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

namespace {

/// @p island's twin through @p mirror (per vertex, its mirror vertex): the
/// island most of its faces' mirror faces are in, or `kInvalidIndex` for none
/// or itself. A mirrored face runs the other way round, so each edge is found
/// backwards; a face votes through the first of its edges that has a mirror,
/// so a twin that split one of them (a grip, a strap) is still found.
u32 TwinOf(const wem::Mesh& mesh, const uv::UvIslands& islands, u32 island, std::span<const u32> mirror) {
    if (mirror.empty())
        return wem::kInvalidIndex;
    const geom::Topology& topology = mesh.topology();
    std::map<u32, u32> votes;
    for (const u32 f : islands.facesOf(island)) {
        for (const geom::HalfedgeId h : topology.fh(geom::FaceId(f))) {
            const u32 a = topology.from(h).value();
            const u32 b = topology.to(h).value();
            if (a >= mirror.size() || b >= mirror.size() || mirror[a] == wem::kInvalidIndex ||
                mirror[b] == wem::kInvalidIndex)
                continue;
            const geom::HalfedgeId back =
                topology.findHalfedge(geom::VertexId(mirror[b]), geom::VertexId(mirror[a]));
            if (!back.valid() || !topology.face(back).valid())
                continue;
            ++votes[islands.islandOf(topology.face(back).value())];
            break;
        }
    }
    u32 best = wem::kInvalidIndex;
    u32 most = 0;
    for (const auto& [twin, count] : votes)
        if (count > most) {
            most = count;
            best = twin;
        }
    // Half of its faces at least: a pairing that finds a few stray faces is
    // no pairing.
    if (best == island || most * 2 < islands.facesOf(island).size())
        return wem::kInvalidIndex;
    return best;
}

} // namespace

UvRefusal StackMirroredCmd(const ElementScope& scope) {
    const u32 set = SetOf(scope);
    const std::vector<u32> meshes = SelectedMeshes(scope);
    if (meshes.size() > 1)
        return {"edit.mesh.refused.different_meshes"};
    if (meshes.empty())
        return {"edit.uv.refused.empty_selection"};
    // With no twin anywhere in the selection, two or more islands are today's
    // Stack onto the primary.
    {
        const wem::Mesh* view = ViewMesh(scope, meshes.front());
        if (!view)
            return {"edit.uv.refused.empty_selection"};
        const uv::UvIslands islands = uv::BuildUvIslands(*view, set);
        const std::vector<u32> mirror = VertexMirror(*view);
        bool anyTwin = false;
        for (const u32 island : IslandsOfFaces(islands, SelectedFaces(scope, meshes.front(), *view)))
            anyTwin = anyTwin || TwinOf(*view, islands, island, mirror) != wem::kInvalidIndex;
        if (!anyTwin)
            return StackCmd(scope);
    }
    UvRefusal said;
    const UvRefusal refused = OverSelection(scope, [&](u32 m, wem::Mesh& mesh) -> UvRefusal {
        const uv::UvIslands islands = uv::BuildUvIslands(mesh, set);
        const std::vector<u32> mirror = VertexMirror(mesh);
        std::vector<u8> done(islands.count, 0);
        u32 tried = 0;
        u32 stacked = 0;
        u32 left = wem::kInvalidIndex;
        uv::StackResult why;
        for (const u32 island : IslandsOfFaces(islands, SelectedFaces(scope, m, mesh))) {
            if (done[island])
                continue;
            const u32 twin = TwinOf(mesh, islands, island, mirror);
            if (twin == wem::kInvalidIndex || done[twin])
                continue;
            done[island] = done[twin] = 1;
            ++tried;
            // The selected one holds; its twin is laid on it.
            const uv::StackResult result = uv::Stack(mesh, islands, island, twin, set, mirror);
            if (result.ok()) {
                ++stacked;
            } else if (left == wem::kInvalidIndex) {
                left = island;
                why = result;
            }
        }
        if (left != wem::kInvalidIndex) {
            said = {"edit.uv.stack.partial", stacked, tried, PartName(mesh, islands.facesOf(left).front())};
            said.next.kind = UvNextKind::Select;
            said.next.parts.push_back({m, {}, {islands.facesOf(left).front()}});
        }
        return {};
    });
    return refused.Refused() ? refused : said;
}

UvRefusal OrientCmd(const ElementScope& scope) {
    const u32 set = SetOf(scope);
    return OverSelection(scope, [&](u32 m, wem::Mesh& mesh) -> UvRefusal {
        const uv::UvIslands islands = uv::BuildUvIslands(mesh, set);
        for (const u32 island : IslandsOfFaces(islands, SelectedFaces(scope, m, mesh)))
            uv::OrientIsland(mesh, islands, island, set);
        return {};
    });
}

UvRefusal SetDensityCmd(const ElementScope& scope, f32 texelsPerUnit, u32 resolution) {
    const u32 set = SetOf(scope);
    const u32 at = resolution != 0 ? resolution : kDefaultResolution;
    if (texelsPerUnit <= 0.0f)
        return {"edit.uv.refused.empty_selection"};
    return OverSelection(scope, [&](u32 m, wem::Mesh& mesh) -> UvRefusal {
        const uv::UvIslands islands = uv::BuildUvIslands(mesh, set);
        uv::MatchDensity(mesh, islands, IslandsOfFaces(islands, SelectedFaces(scope, m, mesh)), set, texelsPerUnit,
                         at);
        return {};
    });
}

f32 SelectionDensity(const ElementScope& scope, u32 resolution) {
    const u32 set = SetOf(scope);
    const u32 at = resolution != 0 ? resolution : kDefaultResolution;
    std::vector<f32> values;
    for (const u32 m : SelectedMeshes(scope)) {
        const wem::Mesh* view = ViewMesh(scope, m);
        if (!view)
            continue;
        const uv::UvIslands islands = uv::BuildUvIslands(*view, set);
        for (const u32 island : IslandsOfFaces(islands, SelectedFaces(scope, m, *view)))
            if (const f32 d = uv::TexelDensity(*view, islands, island, set, at); d > 0.0f)
                values.push_back(d);
    }
    if (values.empty())
        return 0.0f;
    std::sort(values.begin(), values.end());
    return values[values.size() / 2];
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

uv::PackOptions PackOptionsOf(const UvViewOptions& view) {
    uv::PackOptions pack;
    pack.resolution = view.packResolution != 0 ? view.packResolution : kDefaultResolution;
    pack.padding = view.padding;
    pack.rotate = view.rotate;
    pack.leavePinned = view.leavePinned;
    return pack;
}

namespace {

/// Packs each image's map, one thread apiece: the maps share no mesh, and the
/// largest of them is what the wait comes to.
std::vector<uv::PackResult> PackImages(const std::vector<std::vector<uv::PackInput>>& maps,
                                       const uv::PackOptions& options) {
    std::vector<uv::PackResult> out(maps.size());
    std::vector<std::thread> threads;
    for (usize k = 1; k < maps.size(); ++k)
        threads.emplace_back([&, k] { out[k] = uv::PackMeshes(maps[k], options); });
    if (!maps.empty())
        out[0] = uv::PackMeshes(maps[0], options);
    for (std::thread& thread : threads)
        thread.join();
    return out;
}

/// One pack map per image (R§10) over @p meshes, with every other mesh that
/// draws the image on it too, fixed, so nothing is laid over a mesh the
/// window's list left out.
struct ImageMaps {
    std::vector<std::vector<uv::PackInput>> maps;
    /// The fixed meshes, and what the packer reads of them: held here, where
    /// the inputs' pointers stay put.
    std::deque<wem::Mesh> others;
    std::deque<uv::UvIslands> otherIslands;
    std::deque<std::vector<u8>> fixed;
};
void MapsOf(const ElementScope& scope, std::span<const u32> meshes, std::vector<uv::UvIslands>& islands,
            const std::vector<std::vector<u8>>& movable, u32 set, ImageMaps& out) {
    wem::Model& model = ModelOf(scope.session);
    std::map<u32, std::vector<usize>> byImage;
    for (usize i = 0; i < meshes.size(); ++i)
        byImage[UvImageOf(scope.session.Document(), scope.session.ModelIndex(), scope.session.Profile(), meshes[i],
                          set)]
            .push_back(i);
    for (const auto& [image, members] : byImage) {
        std::vector<uv::PackInput>& inputs = out.maps.emplace_back();
        for (const usize i : members)
            inputs.push_back({&model.meshes[meshes[i]], &islands[i], set, movable[i], {}});
        for (wem::Mesh& other : OthersOnImage(scope, meshes, image, set)) {
            out.others.push_back(std::move(other));
            out.otherIslands.push_back(uv::BuildUvIslands(out.others.back(), set));
            out.fixed.emplace_back(out.otherIslands.back().count, u8{0});
            inputs.push_back({&out.others.back(), &out.otherIslands.back(), set, out.fixed.back(), {}});
        }
    }
}

} // namespace

UvRefusal PackCmd(const ElementScope& scope, const uv::PackOptions& options, std::optional<UvPackScope> asked) {
    const u32 set = SetOf(scope);
    const UvViewOptions& view = scope.session.UvView();
    const UvLevel level = LevelOf(scope);
    // What moves (R§10): Auto takes the selection's islands at the Face and
    // Island levels and the touched ones otherwise.
    const bool facesSelected = (level == UvLevel::Face || level == UvLevel::Island) &&
                               !ActiveUvPicks(scope.session).EmptyAt(level);
    const UvPackScope chosen = asked.value_or(view.packScope);
    const UvPackScope what = chosen == UvPackScope::Auto
                                 ? (facesSelected ? UvPackScope::Selection : UvPackScope::Auto)
                                 : chosen;
    if (what == UvPackScope::Selection && ActiveUvPicks(scope.session).EmptyAt(level))
        return {"edit.uv.refused.empty_selection"};
    scope.session.Settle();
    const std::vector<u32> meshes = UvMeshes(scope);
    if (meshes.empty())
        return {"edit.uv.refused.empty_selection"};
    // The selection is read on the views, before the weld renumbers nothing.
    std::vector<std::vector<u32>> selectedFaces(meshes.size());
    if (what == UvPackScope::Selection)
        for (usize i = 0; i < meshes.size(); ++i)
            if (const wem::Mesh* v = ViewMesh(scope, meshes[i]))
                selectedFaces[i] = SelectedFaces(scope, meshes[i], *v);
    UvEdit edit;
    if (const UvRefusal refused = BeginUvEdit(scope, meshes, edit); refused.Refused())
        return refused;
    wem::Model& model = ModelOf(scope.session);
    std::vector<uv::UvIslands> islands(meshes.size());
    std::vector<std::vector<u8>> movable(meshes.size());
    for (usize i = 0; i < meshes.size(); ++i) {
        wem::Mesh& mesh = model.meshes[meshes[i]];
        uv::EnsureUvSet(mesh, set);
        islands[i] = uv::BuildUvIslands(mesh, set);
        if (what == UvPackScope::Auto)
            continue; // the touched ones: `Pack`'s own rule
        movable[i].assign(islands[i].count, what == UvPackScope::Everything ? 1 : 0);
        if (what == UvPackScope::Selection)
            for (const u32 island : IslandsOfFaces(islands[i], selectedFaces[i]))
                movable[i][island] = 1;
    }
    // One map per image: every mesh that draws the same one packs together.
    ImageMaps maps;
    MapsOf(scope, meshes, islands, movable, set, maps);
    bool tiling = false;
    for (const uv::PackResult& result : PackImages(maps.maps, options))
        tiling = result.refusedTiling || tiling;
    CommitUvEdit(scope, edit);
    return tiling ? UvRefusal{"edit.uv.refused.tiling"} : UvRefusal{};
}

u32 UvImageOf(const wem::Document& document, u32 modelIndex, wem::ProfileId profile, u32 mesh, u32 set) {
    if (modelIndex >= document.models.size())
        return wem::kInvalidIndex;
    const wem::Model& model = document.models[modelIndex];
    if (mesh >= model.meshes.size() || model.meshes[mesh].sections.empty())
        return wem::kInvalidIndex;
    const u32 slot = model.meshes[mesh].sections.front().materialSlot;
    const wem::ProfileMaterialSet* materials = model.setFor(profile);
    if (!materials || slot >= materials->slotBindings.size() || materials->slotBindings[slot].byLook.empty())
        return wem::kInvalidIndex;
    const std::vector<u32>& byLook = materials->slotBindings[slot].byLook;
    const u32 index = byLook[std::min<usize>(materials->defaultLook, byLook.size() - 1)];
    if (index >= materials->materials.size())
        return wem::kInvalidIndex;
    const wem::Material& material = materials->materials[index];
    const auto colourOf = [&](u32 layer) -> u32 {
        if (const auto* mdx = std::get_if<wem::native::MdxMaterial>(&material.Native())) {
            if (layer >= mdx->layers.size())
                return wem::kInvalidIndex;
            const wem::native::MdxLayer& l = mdx->layers[layer];
            for (const wem::native::MdxSubTexture& sub : l.subTextures)
                if (sub.slot == wem::native::MdxSlotType::DiffuseMap)
                    return sub.textureId;
            return l.subTextures.empty() ? l.textureId : wem::kInvalidIndex;
        }
        const auto* body = std::get_if<wem::CompositeBody>(&material.Common().body);
        return body && layer < body->layers.size() ? body->layers[layer].input.texture : wem::kInvalidIndex;
    };
    // The first layer that reads the set, else the first colour layer.
    u32 texture = wem::kInvalidIndex;
    const u32 layers = LayerCountOf(material);
    for (u32 l = 0; l < layers && texture == wem::kInvalidIndex; ++l)
        if (LayerUvSet(material, l) == std::optional<u32>(set))
            texture = colourOf(l);
    for (u32 l = 0; l < layers && texture == wem::kInvalidIndex; ++l)
        texture = colourOf(l);
    return texture < document.textures.size() ? texture : wem::kInvalidIndex;
}

// ---- Check -------------------------------------------------------------------------------

const UvProblems& CachedProblems(const ElementScope& scope) {
    static const UvProblems kNone;
    OpaqueCache& opaque = scope.session.UvCache();
    UvTargetCache* cache = opaque.Get<UvTargetCache>();
    if (!cache)
        cache = &opaque.Set(new UvTargetCache());
    const UvViewOptions& view = scope.session.UvView();
    const u32 set = SetOf(scope);
    const u32 generation = scope.session.Generation();
    const u32 resolution = view.packResolution != 0 ? view.packResolution : kDefaultResolution;
    const std::vector<u32> meshes = UvMeshes(scope);
    u64 options = (static_cast<u64>(resolution) << 32) ^ static_cast<u64>(view.stretchThreshold * 1000.0f) ^
                  (static_cast<u64>(meshes.size()) << 48);
    for (const u32 m : meshes)
        options = options * 1099511628211ull ^ m;
    if (cache->problemsValid && cache->problemsSet == set && cache->problemsGeneration == generation &&
        cache->problemsOptions == options)
        return cache->problems;
    // Every target first: the cache grows as it is asked.
    for (const u32 m : meshes)
        CachedUvTarget(scope, m);
    cache = opaque.Get<UvTargetCache>();
    if (!cache)
        return kNone;
    UvProblems out;
    out.islandOfFace.resize(scope.offered.size());
    const wem::Document& document = scope.session.Document();
    // One map per image, as Pack has it.
    std::map<u32, std::vector<u32>> byImage;
    for (const u32 m : meshes)
        byImage[UvImageOf(document, scope.session.ModelIndex(), scope.session.Profile(), m, set)].push_back(m);
    for (const auto& [image, members] : byImage) {
        std::vector<uv::UvCheckInput> inputs;
        std::vector<u32> meshOf;
        for (const u32 m : members) {
            const wem::Mesh* at = ViewMesh(scope, m);
            if (!at || m >= cache->meshes.size() || !cache->meshes[m].valid)
                continue;
            inputs.push_back({at, &cache->meshes[m].target.islands, set});
            meshOf.push_back(m);
            out.islandOfFace[m] = cache->meshes[m].target.islands.islandOfFace;
        }
        uv::UvCheckOptions check;
        check.resolution = resolution;
        check.stretchThreshold = view.stretchThreshold;
        // A texture that tiles has nothing outside it.
        if (image < document.textures.size())
            check.wraps = (document.textures[image].flags & 0x3u) != 0;
        uv::UvChecks result = uv::CheckUv(inputs, check);
        const auto refOf = [&](const uv::UvIslandRef& r) {
            const u32 m = meshOf[r.input];
            const uv::UvIslands& islands = cache->meshes[m].target.islands;
            const std::span<const u32> faces = islands.facesOf(r.island);
            return UvProblemRef{m, r.island, faces.empty() ? 0u : faces.front(),
                                uv::IslandIsFree(*inputs[r.input].mesh, islands, r.island, set)};
        };
        const std::pair<const std::vector<uv::UvIslandRef>*, UvCheckRow> rows[] = {
            {&result.overlapping, UvCheckRow::Overlapping}, {&result.flipped, UvCheckRow::Flipped},
            {&result.stretched, UvCheckRow::Stretched},     {&result.outside, UvCheckRow::Outside},
            {&result.noMap, UvCheckRow::NoMap},             {&result.rings, UvCheckRow::Rings},
            {&result.density, UvCheckRow::Density}};
        for (const auto& [refs, row] : rows)
            for (const uv::UvIslandRef& r : *refs)
                out.rows[static_cast<u32>(row)].push_back(refOf(r));
        for (const auto& [a, b] : result.overlapPairs)
            out.overlapPairs.emplace_back(refOf(a), refOf(b));
        out.stacks += result.stacks;
        if (!result.overlapTexels.empty())
            out.overlapMaps.push_back({resolution, std::move(result.overlapTexels)});
    }
    cache->problems = std::move(out);
    cache->problemsSet = set;
    cache->problemsGeneration = generation;
    cache->problemsOptions = options;
    cache->problemsValid = true;
    return cache->problems;
}

bool UnwrapHasWork(const ElementScope& scope) {
    if (!CachedProblems(scope).Row(UvCheckRow::NoMap).empty())
        return true;
    const u32 set = SetOf(scope);
    for (const u32 m : UvMeshes(scope)) {
        const wem::Mesh* view = ViewMesh(scope, m);
        if (!view || !view->hasConnectivity())
            continue;
        const std::span<const u8> marks = view->attributes.get<const u8>(geom::names::uvSeam(set), geom::Domain::Edge);
        for (u32 e = 0; e < marks.size(); ++e)
            if (marks[e] != 0 && SidesAgree(*view, set, e))
                return true;
    }
    return false;
}

namespace {

/// @p refs as a notice's parts: per mesh, one face of each island.
std::vector<UvNext::Part> PartsOf(std::span<const UvProblemRef> refs) {
    std::map<u32, std::vector<u32>> faces;
    for (const UvProblemRef& r : refs)
        faces[r.mesh].push_back(r.face);
    std::vector<UvNext::Part> out;
    for (auto& [mesh, list] : faces)
        out.push_back({mesh, {}, Sorted(std::move(list))});
    return out;
}

} // namespace

UvRefusal CutRingCmd(const ElementScope& scope) {
    const u32 set = SetOf(scope);
    UvRefusal said;
    const UvRefusal refused = OverSelection(scope, [&](u32 m, wem::Mesh& mesh) -> UvRefusal {
        const uv::UvIslands islands = uv::BuildUvIslands(mesh, set);
        const wem::skinning::PointTable points = wem::skinning::BuildPointTable(mesh);
        uv::SeamPathOptions options;
        options.visible = Vector3f{1.0f, 0.0f, 0.0f};
        std::vector<u32> cuts;
        for (const u32 island : IslandsOfFaces(islands, SelectedFaces(scope, m, mesh))) {
            if (island >= islands.loops.size() || islands.loops[island] < 2)
                continue;
            const uv::SeamPath path = uv::RingSeam(mesh, points, islands, island, options);
            for (const geom::EdgeId e : path.edges)
                cuts.push_back(e.value());
        }
        if (cuts.empty())
            return {};
        UvRefusal one = ApplySeams(scope, m, mesh, Sorted(std::move(cuts)), true);
        if (!said.Refused())
            said = std::move(one);
        return {};
    });
    return refused.Refused() ? refused : said;
}

UvRefusal FixCmd(const ElementScope& scope, UvCheckRow row, bool shipped) {
    const UvProblems problems = CachedProblems(scope);
    std::vector<UvProblemRef> islands;
    if (row == UvCheckRow::Overlapping) {
        // The touched side of each overlap; both sides only when neither was
        // touched and the file's own overlaps were asked for.
        for (const auto& [a, b] : problems.overlapPairs) {
            if (a.touched)
                islands.push_back(a);
            if (b.touched)
                islands.push_back(b);
            if (!a.touched && !b.touched && shipped) {
                islands.push_back(a);
                islands.push_back(b);
            }
        }
    } else {
        islands = problems.Row(row);
    }
    if (islands.empty())
        return {"edit.uv.refused.empty_selection"};
    UvNext next;
    next.kind = UvNextKind::Pack;
    next.parts = PartsOf(islands);
    SelectNext(scope, next);
    const UvViewOptions& view = scope.session.UvView();
    switch (row) {
    case UvCheckRow::Overlapping:
    case UvCheckRow::Outside:
        return PackCmd(scope, PackOptionsOf(view), UvPackScope::Selection);
    case UvCheckRow::Flipped:
    case UvCheckRow::Stretched:
        return RelaxCmd(scope, view.relaxPasses);
    case UvCheckRow::NoMap:
        return Unwrap(scope);
    case UvCheckRow::Rings:
        return CutRingCmd(scope);
    case UvCheckRow::Density:
    case UvCheckRow::Count:
        return MatchDensityCmd(scope, view.packResolution);
    }
    return {};
}

UvRefusal CheckNotice(const ElementScope& scope, const UvProblems& before) {
    const UvProblems& after = CachedProblems(scope);
    // Whether @p a and @p b, faces now, were islands that already overlapped.
    const auto islandBefore = [&](const UvProblemRef& r) {
        return r.mesh < before.islandOfFace.size() && r.face < before.islandOfFace[r.mesh].size()
                   ? before.islandOfFace[r.mesh][r.face]
                   : wem::kInvalidIndex;
    };
    const auto overlappedBefore = [&](const UvProblemRef& a, const UvProblemRef& b) {
        const u32 ia = islandBefore(a);
        const u32 ib = islandBefore(b);
        for (const auto& [x, y] : before.overlapPairs)
            if ((x.mesh == a.mesh && x.island == ia && y.mesh == b.mesh && y.island == ib) ||
                (x.mesh == b.mesh && x.island == ib && y.mesh == a.mesh && y.island == ia))
                return true;
        return false;
    };
    // An island the edit touched, newly on others: the first one found, and
    // how many it now lies on.
    std::vector<UvProblemRef> moved;
    u32 count = 0;
    for (const auto& [a, b] : after.overlapPairs) {
        if (!(a.touched || b.touched) || overlappedBefore(a, b))
            continue;
        const UvProblemRef& mine = a.touched ? a : b;
        if (moved.empty() || (moved.front().mesh == mine.mesh && moved.front().island == mine.island))
            ++count;
        if (std::none_of(moved.begin(), moved.end(),
                         [&](const UvProblemRef& r) { return r.mesh == mine.mesh && r.island == mine.island; }))
            moved.push_back(mine);
    }
    const wem::Model& model = ModelOf(scope.session);
    if (!moved.empty()) {
        UvRefusal out{"edit.uv.overlap.new", count, 0,
                      moved.front().mesh < model.meshes.size() ? PartName(model.meshes[moved.front().mesh], moved.front().face)
                                                               : std::string()};
        out.next.kind = UvNextKind::Pack;
        out.next.parts = PartsOf(moved);
        return out;
    }
    // A touched island that is newly a ring.
    std::vector<UvProblemRef> rings;
    for (const UvProblemRef& r : after.Row(UvCheckRow::Rings)) {
        if (!r.touched)
            continue;
        const u32 was = islandBefore(r);
        const std::vector<UvProblemRef>& old = before.Row(UvCheckRow::Rings);
        if (std::none_of(old.begin(), old.end(), [&](const UvProblemRef& o) { return o.mesh == r.mesh && o.island == was; }))
            rings.push_back(r);
    }
    if (!rings.empty()) {
        UvRefusal out{"edit.uv.ring.made", static_cast<u32>(rings.size()), 0,
                      rings.front().mesh < model.meshes.size() ? PartName(model.meshes[rings.front().mesh], rings.front().face)
                                                               : std::string()};
        out.next.kind = UvNextKind::CutRing;
        out.next.parts = PartsOf(rings);
        return out;
    }
    return {};
}

// ---- Quick unwrap ----------------------------------------------------------------------

u32 PresetReplaces(const ElementScope& scope) {
    const u32 set = SetOf(scope);
    u32 out = 0;
    for (const u32 m : UvMeshes(scope)) {
        const wem::Mesh* view = ViewMesh(scope, m);
        if (!view)
            continue;
        const uv::UvIslands islands = uv::BuildUvIslands(*view, set);
        for (u32 island = 0; island < islands.count; ++island) {
            const uv::UvBounds b = uv::BoundsOf(*view, islands, island, set);
            const bool mapped = !b.empty && b.width() * b.height() > 1e-12f;
            if (mapped && !uv::IslandIsFree(*view, islands, island, set))
                ++out;
        }
    }
    return out;
}

UvRefusal PresetCmd(const ElementScope& scope, UvPreset preset) {
    if (preset == UvPreset::Prop && !ShapeChartsAvailable())
        return {"edit.uv.seams.from_shape.unavailable"};
    const u32 set = SetOf(scope);
    const UvViewOptions& view = scope.session.UvView();
    const bool selected = !ActiveUvPicks(scope.session).EmptyAt(LevelOf(scope));
    scope.session.Settle();
    const std::vector<u32> meshes = selected ? SelectedMeshes(scope) : UvMeshes(scope);
    if (meshes.empty())
        return {"edit.uv.refused.empty_selection"};
    // The faces, read on the views before the weld: it keeps the numbering.
    std::vector<std::vector<u32>> faces(meshes.size());
    for (usize i = 0; i < meshes.size(); ++i) {
        const wem::Mesh* v = ViewMesh(scope, meshes[i]);
        if (!v || !v->hasConnectivity())
            continue;
        if (selected) {
            faces[i] = SelectedFaces(scope, meshes[i], *v);
        } else {
            for (u32 f = 0; f < v->topology().faceCount(); ++f)
                if (!v->topology().isDeleted(geom::FaceId(f)))
                    faces[i].push_back(f);
        }
    }
    UvEdit edit;
    if (const UvRefusal refused = BeginUvEdit(scope, meshes, edit); refused.Refused())
        return refused;
    wem::Model& model = ModelOf(scope.session);
    const auto restore = [&]() {
        for (const MeshGeometryEdit::Change& change : edit.changes)
            if (change.before)
                model.meshes[change.mesh] = *change.before;
    };
    constexpr u32 kResolution = kDefaultResolution;
    bool limbs = false;
    UvRefusal said;
    std::vector<uv::UvIslands> islands(meshes.size());
    std::vector<std::vector<u8>> movable(meshes.size());
    for (usize i = 0; i < meshes.size(); ++i) {
        wem::Mesh& mesh = model.meshes[meshes[i]];
        uv::EnsureUvSet(mesh, set);
        // 1. Seams, added to what is there.
        switch (preset) {
        case UvPreset::Character: {
            const uv::SkeletonSeams seams = uv::SeamsFromSkeleton(model, meshes[i], mesh, set, VertexMirror(mesh));
            limbs = limbs || seams.ok();
            break;
        }
        case UvPreset::Prop: {
            std::vector<geom::FaceId> ids;
            for (const u32 f : faces[i])
                ids.push_back(geom::FaceId(f));
            ChartsFromShape(mesh, ids, set, view.detail);
            break;
        }
        case UvPreset::HardSurface: {
            const geom::ElementSet sharp = geom::SharpEdges(mesh, view.seamAngle * 0.01745329252f);
            std::vector<geom::EdgeId> cuts;
            const geom::Topology& topology = mesh.topology();
            for (const u32 e : sharp.edges)
                for (u32 side = 0; side < 2; ++side) {
                    const geom::FaceId f = topology.face(geom::Topology::halfedge(geom::EdgeId(e), side));
                    if (f.valid() && std::binary_search(faces[i].begin(), faces[i].end(), f.value())) {
                        cuts.push_back(geom::EdgeId(e));
                        break;
                    }
                }
            uv::ApplyMarks(mesh, set, cuts, true);
            break;
        }
        }
        // 2. Unwrap every island the faces are in, a closed one opened first.
        UvRefusal one;
        UnwrapFaces(meshes[i], mesh, faces[i], set, one);
        islands[i] = uv::BuildUvIslands(mesh, set);
        const std::vector<u32> list = IslandsOfFaces(islands[i], faces[i]);
        // 3. Stacked through the mirror, or turned square.
        if (preset == UvPreset::Character) {
            const std::vector<u32> mirror = VertexMirror(mesh);
            std::vector<u8> done(islands[i].count, 0);
            for (const u32 island : list) {
                const u32 twin = TwinOf(mesh, islands[i], island, mirror);
                if (done[island] || twin == wem::kInvalidIndex || done[twin] ||
                    !std::binary_search(list.begin(), list.end(), twin))
                    continue;
                done[island] = done[twin] = 1;
                uv::Stack(mesh, islands[i], island, twin, set, mirror);
            }
        } else {
            for (const u32 island : list) {
                uv::OrientIsland(mesh, islands[i], island, set);
                if (preset == UvPreset::HardSurface)
                    uv::Rectangle(mesh, islands[i], island, set);
            }
        }
        // 4. One density over what was remade.
        const f32 density = uv::MedianDensity(mesh, islands[i], set, kResolution, false);
        if (density > 0.0f)
            uv::MatchDensity(mesh, islands[i], list, set, density, kResolution);
        movable[i].assign(islands[i].count, 0);
        for (const u32 island : list)
            movable[i][island] = 1;
    }
    if (preset == UvPreset::Character && !limbs) {
        restore();
        UvRefusal out{"edit.uv.refused.no_limbs"};
        out.next.kind = UvNextKind::Prop;
        return out;
    }
    // 5. Packed, one map per image, around everything the preset did not make.
    uv::PackOptions pack = PackOptionsOf(view);
    pack.refuseTiling = false;
    ImageMaps maps;
    MapsOf(scope, meshes, islands, movable, set, maps);
    PackImages(maps.maps, pack);
    CommitUvEdit(scope, edit);
    return said;
}

UvRefusal ClearSeamsInsideCmd(const ElementScope& scope) {
    const u32 set = SetOf(scope);
    const std::vector<u32> meshes = SelectedMeshes(scope);
    if (meshes.empty())
        return {"edit.uv.refused.empty_selection"};
    scope.session.Settle();
    // The marked edges both of whose faces are selected, read on the views.
    std::vector<std::vector<u32>> inside(meshes.size());
    for (usize i = 0; i < meshes.size(); ++i)
        if (const wem::Mesh* v = ViewMesh(scope, meshes[i]))
            inside[i] = SeamsInside(scope, meshes[i], *v);
    UvEdit edit;
    if (const UvRefusal refused = BeginUvEdit(scope, meshes, edit); refused.Refused())
        return refused;
    UvRefusal said;
    bool any = false;
    for (usize i = 0; i < meshes.size(); ++i) {
        if (inside[i].empty())
            continue;
        any = true;
        wem::Mesh& mesh = ModelOf(scope.session).meshes[meshes[i]];
        std::vector<geom::EdgeId> ids;
        for (const u32 e : inside[i])
            ids.push_back(geom::EdgeId(e));
        uv::ApplyMarks(mesh, set, ids, false);
        // Sewn whatever Live says: clearing inside is asking for one piece.
        const u32 closed = CloseCuts(mesh, inside[i], set);
        if (closed != wem::kInvalidIndex && !said.Refused())
            said = {"edit.uv.seam.left_closed", 0, 0, PartName(mesh, closed)};
    }
    if (!any) {
        for (const MeshGeometryEdit::Change& change : edit.changes)
            if (change.before)
                ModelOf(scope.session).meshes[change.mesh] = *change.before;
        return {"edit.uv.refused.no_seams_inside"};
    }
    CommitUvEdit(scope, edit);
    return said;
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
    // The Mesh level's selection is the meshes, which the overlay picks.
    if (scope.session.UvView().meshLevel)
        return {};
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

void SelectNext(const ElementScope& scope, const UvNext& next) {
    // Prop runs on what Character was asked of: the selection as it is.
    if (next.kind == UvNextKind::Prop)
        return;
    bool edges = false;
    for (const UvNext::Part& part : next.parts)
        edges = edges || !part.edges.empty();
    const UvLevel level = edges                            ? UvLevel::Edge
                          : next.kind == UvNextKind::Select ? UvLevel::Face
                                                           : UvLevel::Island;
    scope.session.UvView().level = level;
    scope.session.UvView().meshLevel = false;
    UvSelections& picks = scope.session.UvPicksToChange();
    picks.ClearAt(level);
    const u32 set = SetOf(scope);
    for (const UvNext::Part& part : next.parts) {
        const wem::Mesh* view = ViewMesh(scope, part.mesh);
        if (!view || !view->hasConnectivity())
            continue;
        const uv::UvIslands islands = uv::BuildUvIslands(*view, set);
        std::vector<u32> items;
        if (edges) {
            items = UvSidesOfEdges(*view, islands, part.edges);
        } else {
            for (const u32 island : IslandsOfFaces(islands, part.faces))
                for (const u32 f : islands.facesOf(island))
                    items.push_back(f);
            items = Sorted(std::move(items));
        }
        if (items.empty())
            continue;
        picks.Of(part.mesh).At(level).AddAll(items);
        picks.primaryMesh = part.mesh;
        picks.primaryElement = items.front();
    }
}

} // namespace whiteout::flakes::edit
