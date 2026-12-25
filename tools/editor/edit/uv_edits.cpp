#include "edit/uv_edits.h"

#include "edit/edit_session.h"
#include "edit/element_edits.h"
#include "edit/element_view.h"
#include "edit/geometry_edits.h"
#include "edit/opaque_cache.h"
#include "edit/uv_edit.h"
#include "edit/uv_edits_shared.h"
#include "edit/uv_pick.h"
#include "edit/uv_sets.h"
#include "edit/uv_state.h"
#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/document.h>
#include <whiteout/models/wem/geometry/attributes.h>
#include <whiteout/models/wem/geometry/ids.h>
#include <whiteout/models/wem/geometry/kernel.h>
#include <whiteout/models/wem/geometry/mesh.h>
#include <whiteout/models/wem/geometry/prepare.h>
#include <whiteout/models/wem/geometry/topology.h>
#include <whiteout/models/wem/geometry/uv/flatten.h>
#include <whiteout/models/wem/geometry/uv/islands.h>
#include <whiteout/models/wem/geometry/uv/layout.h>
#include <whiteout/models/wem/model.h>
#include <whiteout/models/wem/profile.h>
#include <whiteout/models/wem/reflect_bytes.h>
#include <whiteout/models/wem/skinning/mirror.h>
#include <whiteout/models/wem/skinning/points.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <limits>
#include <map>
#include <memory>
#include <set>
#include <span>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace whiteout::flakes::edit {

namespace geom = ::whiteout::models::wem::geom;
namespace uv = ::whiteout::models::wem::geom::uv;

using uv_detail::ModelOf;
using uv_detail::SetOf;
using uv_detail::Method;
using uv_detail::MethodOf;
using uv_detail::Solve;
using uv_detail::PartClosedMarks;
using uv_detail::LevelOf;
using uv_detail::ViewMesh;
using uv_detail::Sorted;
using uv_detail::SelectedFaces;
using uv_detail::IslandsOfFaces;
using uv_detail::SelectedWedges;
using uv_detail::CornersOf;
using uv_detail::SelectedMeshEdges;
using uv_detail::VertexMirror;
using uv_detail::IslandsTouching;
using uv_detail::PartName;
using uv_detail::SelectedMeshes;
using uv_detail::CornersOfIslands;
using uv_detail::MovedCorners;
using uv_detail::Bounds2;
using uv_detail::SelectionBounds;
using uv_detail::UvTargetCache;

namespace {

// ---- Selections and islands ----------------------------------------------------------------

} // namespace

namespace uv_detail {

wem::Model& ModelOf(EditSession& session) {
    return session.Document().models[session.ModelIndex()];
}

u32 SetOf(const ElementScope& scope) {
    return scope.session.UvView().set;
}

Method MethodOf(const ElementScope& scope) {
    return scope.session.UvView().unwrapMethod == 1 ? Method::MinimumStretch : Method::Conformal;
}

uv::FlattenResult Solve(wem::Mesh& mesh, const uv::UvIslands& islands, u32 island, u32 set, Method method) {
    return method == Method::MinimumStretch ? uv::MinimumStretch(mesh, islands, island, set)
                                            : uv::Lscm(mesh, islands, island, set);
}

/// A mark a solve left closed -- flat geometry opens a slit by nothing --
/// would read pending for ever (U4), so one side is parted by an ulp. After
/// the landing, whose arithmetic would round a gap that small shut again, and
/// on a side no pin holds: a pin is held to the bit, and a locked island's
/// mark waits for Unlock.
void PartClosedMarks(wem::Mesh& mesh, const uv::UvIslands& islands, u32 island, u32 set) {
    const std::span<const u8> marks =
        std::as_const(mesh).attributes.get<const u8>(geom::names::uvSeam(set), geom::Domain::Edge);
    if (marks.empty())
        return;
    const geom::Topology& topology = std::as_const(mesh).topology();
    const std::span<const u8> pins =
        std::as_const(mesh).attributes.get<const u8>(geom::names::uvPin(set), geom::Domain::Halfedge);
    const auto pinned = [&](u32 wedge) {
        for (const u32 corner : islands.cornersOf(wedge))
            if (corner < pins.size() && pins[corner] != 0)
                return true;
        return false;
    };
    const auto uvs =
        mesh.attributes.getOrCreate<Vector2f>(geom::names::uv(set), geom::Domain::Halfedge, geom::AttrType::F32x2);
    // The island's wedges by vertex, made when the first closed mark needs it.
    std::unordered_map<u32, std::vector<u32>> wedgesAt;
    const auto part = [&](u32 wedge) {
        if (wedgesAt.empty())
            for (const u32 face : islands.facesOf(island))
                for (const geom::HalfedgeId h : topology.fh(geom::FaceId(face))) {
                    std::vector<u32>& round = wedgesAt[topology.from(h).value()];
                    if (std::find(round.begin(), round.end(), islands.wedgeOf(h)) == round.end())
                        round.push_back(islands.wedgeOf(h));
                }
        const std::span<const u32> corners = islands.cornersOf(wedge);
        Vector2f p = uvs[corners.front()];
        // Up an ulp at a time to a place no other wedge at the vertex holds:
        // where three marks meet, parting one must not close one parted before.
        const std::vector<u32>& round = wedgesAt[islands.wedgeVertex[wedge]];
        const auto taken = [&]() {
            return std::any_of(round.begin(), round.end(), [&](u32 w) {
                const Vector2f q = uvs[islands.cornersOf(w).front()];
                return w != wedge && q.x == p.x && q.y == p.y;
            });
        };
        do {
            p.x = std::nextafter(p.x, std::numeric_limits<f32>::infinity());
        } while (taken());
        for (const u32 corner : corners)
            uvs[corner] = p;
    };
    for (const u32 face : islands.facesOf(island))
        for (const geom::HalfedgeId h : topology.fh(geom::FaceId(face))) {
            const u32 e = geom::Topology::edge(h).value();
            const geom::HalfedgeId o = geom::Topology::opposite(h);
            if (e >= marks.size() || marks[e] == 0 || o.index() < h.index() || !topology.face(o).valid() ||
                islands.islandOf(topology.face(o).value()) != island || !UvSidesAgree(mesh, set, e))
                continue;
            // The side's wedge that is not the other side's too (a slit's tip is).
            for (const auto& [mine, theirs] : {std::pair{o, topology.next(h)}, std::pair{topology.next(o), h}}) {
                const u32 wedge = islands.wedgeOf(mine);
                if (wedge == geom::kInvalidId || wedge == islands.wedgeOf(theirs) || pinned(wedge))
                    continue;
                part(wedge);
                break;
            }
        }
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

/// The mesh edges the selection names: a UV edge's, at the Vertex level those
/// with both ends held, or at the Face and Island levels the boundary of the
/// selected faces.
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
    if (level == UvLevel::Vertex) {
        // A corner is its halfedge's `from`; either side of a cut holds the end.
        std::vector<u8> held(topology.vertexCount(), 0);
        for (const u32 c : selection->corners.Items())
            if (c < topology.halfedgeCount())
                held[topology.from(geom::HalfedgeId(c)).value()] = 1;
        for (u32 e = 0; e < topology.edgeCount(); ++e) {
            const geom::HalfedgeId h = geom::Topology::halfedge(geom::EdgeId(e), 0);
            if (!topology.isDeleted(geom::EdgeId(e)) && held[topology.from(h).value()] && held[topology.to(h).value()])
                edges.push_back(e);
        }
        return edges;
    }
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

} // namespace uv_detail

namespace {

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
    const auto flags =
        after.attributes.getOrCreate<u8>(geom::names::uvFree(set), geom::Domain::Face, geom::AttrType::Bool);
    for (const u32 island : IslandsOfFaces(islands, changed))
        for (const u32 f : islands.facesOf(island))
            if (f < flags.size())
                flags[f] = 1;
}

// ---- A command over the selection ----------------------------------------------------------

} // namespace

namespace uv_detail {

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

} // namespace uv_detail

std::vector<UvHeldStack> UvHeldStacks(const ElementScope& scope, std::span<const u32> meshes) {
    std::vector<UvHeldStack> out;
    for (const u32 m : meshes) {
        const wem::Mesh* view = ViewMesh(scope, m);
        const UvPickTarget* target = CachedUvTarget(scope, m);
        if (!view || !target)
            continue;
        const uv::UvIslands& islands = target->islands;
        std::vector<u32> first(islands.count, wem::kInvalidIndex);
        for (const u32 f : SelectedFaces(scope, m, *view))
            if (const u32 island = islands.islandOf(f); island < islands.count && first[island] == wem::kInvalidIndex)
                first[island] = f;
        std::map<u32, std::vector<u32>> stacks;
        for (u32 island = 0; island < islands.count && island < target->stackOf.size(); ++island)
            stacks[target->stackOf[island]].push_back(island);
        for (const auto& [lead, members] : stacks) {
            if (members.size() < 2 || std::any_of(members.begin(), members.end(),
                                                  [&](u32 i) { return first[i] == wem::kInvalidIndex; }))
                continue;
            UvHeldStack held{m, first[lead], {}};
            const std::vector<u32> ring = UvTwinRing(*target, UvLevel::Face, first[lead]);
            for (const u32 other : members) {
                if (other == lead)
                    continue;
                const auto twin = std::find_if(ring.begin(), ring.end(), [&](u32 f) { return islands.islandOf(f) == other; });
                held.others.push_back(twin != ring.end() ? *twin : first[other]);
            }
            out.push_back(std::move(held));
        }
    }
    return out;
}

void UvRestack(wem::Model& model, std::span<const UvHeldStack> held, u32 set) {
    u32 mesh = wem::kInvalidIndex;
    std::vector<u32> mirror;
    for (const UvHeldStack& stack : held) {
        if (stack.mesh >= model.meshes.size())
            continue;
        wem::Mesh& target = model.meshes[stack.mesh];
        if (stack.mesh != mesh) {
            mesh = stack.mesh;
            mirror = VertexMirror(target);
        }
        const uv::UvIslands islands = uv::BuildUvIslands(target, set);
        const u32 lead = islands.islandOf(stack.lead);
        for (const u32 face : stack.others)
            if (const u32 other = islands.islandOf(face); other != wem::kInvalidIndex && lead != wem::kInvalidIndex &&
                                                          other != lead)
                uv::Stack(target, islands, lead, other, set, mirror);
    }
}

namespace {

// ---- The corners and boxes a transform moves -----------------------------------------------

} // namespace

namespace uv_detail {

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

/// The selection's bounds across the selected meshes, as the views have it.
Bounds2 SelectionBounds(const ElementScope& scope, u32 set) {
    Bounds2 b;
    for (const u32 m : SelectedMeshes(scope)) {
        const wem::Mesh* view = ViewMesh(scope, m);
        const UvPickTarget* target = CachedUvTarget(scope, m);
        if (!view || !target)
            continue;
        const std::span<const Vector2f> uvs =
            view->attributes.get<const Vector2f>(geom::names::uv(set), geom::Domain::Halfedge);
        for (const u32 c : MovedCorners(scope, m, *view, target->islands))
            if (c < uvs.size())
                b.add(uvs[c]);
    }
    return b;
}

} // namespace uv_detail

// ---- Reading the workspace ----------------------------------------------------------

Vector3f UvFrontOf(const wem::Document& document) {
    return document.space == wem::CoordSpace::Sc2 ? Vector3f{0.0f, -1.0f, 0.0f} : Vector3f{1.0f, 0.0f, 0.0f};
}

Vector3f UvUpOf(const wem::Document&) {
    return {0.0f, 0.0f, 1.0f};
}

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

namespace {

/// Counted over every session, so one document's target is never taken for
/// another's.
u64 NextTargetSerial() {
    static std::atomic<u64> built{0};
    return ++built;
}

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
    if (!entry.IsOf(view->key, set, generation)) {
        entry.target = MakeUvPickTarget(*at, set, mesh);
        entry.target.serial = entry.target.made = NextTargetSerial();
        entry.key = view->key;
        entry.set = set;
        entry.generation = generation;
        entry.valid = true;
    }
    return &entry.target;
}

std::vector<const UvPickTarget*> CachedUvTargets(const ElementScope& scope) {
    const std::vector<u32> meshes = UvMeshes(scope);
    for (const u32 m : meshes)
        CachedUvTarget(scope, m);
    std::vector<const UvPickTarget*> out;
    for (const u32 m : meshes)
        if (const UvPickTarget* target = CachedUvTarget(scope, m))
            out.push_back(target);
    return out;
}

void InvalidateUvTargets(EditSession& session) {
    if (UvTargetCache* cache = session.UvCache().Get<UvTargetCache>())
        for (UvTargetCache::Entry& entry : cache->meshes)
            entry.valid = false;
}

void InvalidateUvTargets(EditSession& session, std::span<const u32> meshes) {
    if (UvTargetCache* cache = session.UvCache().Get<UvTargetCache>())
        for (const u32 m : meshes)
            if (m < cache->meshes.size())
                cache->meshes[m].valid = false;
}

void MoveUvTargets(const ElementScope& scope, std::span<const u32> meshes,
                   std::span<const std::vector<u32>> corners) {
    UvTargetCache* cache = scope.session.UvCache().Get<UvTargetCache>();
    for (usize i = 0; cache && i < meshes.size() && i < corners.size(); ++i) {
        const u32 m = meshes[i];
        if (m >= cache->meshes.size())
            continue;
        UvTargetCache::Entry& entry = cache->meshes[m];
        const PreparedMesh* view = scope.views.Of(m);
        const wem::Mesh* at = ViewMesh(scope, m);
        entry.valid = view && at && entry.IsOf(view->key, SetOf(scope), scope.session.Generation()) &&
                      MoveUvPickTarget(entry.target, *at, corners[i]);
        if (entry.valid)
            entry.target.serial = NextTargetSerial();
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
        std::shared_ptr<const wem::Mesh> prepared =
            before && !geom::IsModelled(*before) ? std::make_shared<const wem::Mesh>(model.meshes[m]) : nullptr;
        edit.changes.push_back({m, std::move(before), nullptr, std::move(prepared)});
    }
    std::sort(edit.changes.begin(), edit.changes.end(),
              [](const MeshGeometryEdit::Change& a, const MeshGeometryEdit::Change& b) { return a.mesh < b.mesh; });
    return {};
}

bool CommitUvEdit(EditSession& session, UvEdit& edit) {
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
        // What it would have been with nothing done. Equal is nothing to
        // journal, and nothing to leave welded either.
        wem::Mesh unchanged = change.prepared ? *change.prepared : UntouchedMesh(change.before ? *change.before : mesh);
        unchanged.ensureConnectivity();
        // A first visit writes the file's layout as layers (§4) and changes
        // nothing: made on both sides, it never counts as an edit.
        if (mesh.attributes.has(geom::names::uvSeam(edit.set), geom::Domain::Edge) &&
            !unchanged.attributes.has(geom::names::uvSeam(edit.set), geom::Domain::Edge))
            uv::EnsureUvSet(unchanged, edit.set);
        uv::MarkDelimitSeams(unchanged);
        if (tangents)
            geom::RecomputeTangents(unchanged, edit.set);
        MarkTouched(unchanged, mesh, edit.set);
        if (wem::SameReflected(unchanged, mesh)) {
            if (change.before) {
                const wem::Mesh was = std::exchange(mesh, *change.before);
                if (!geom::IsModelled(mesh))
                    session.NoteWritten(change.mesh, was);
            }
            continue;
        }
        change.after = std::make_shared<const wem::Mesh>(mesh);
        kept.push_back(std::move(change));
    }
    edit.changes = std::move(kept);
    edit.selectionAfter = session.UvPicks();
    if (edit.empty())
        return false;
    return session.Commit(std::move(edit));
}

void GiveBackUvEdit(EditSession& session, const UvEdit& edit) {
    wem::Model& model = ModelOf(session);
    for (const MeshGeometryEdit::Change& change : edit.changes)
        if (change.before && change.mesh < model.meshes.size()) {
            const wem::Mesh was = std::exchange(model.meshes[change.mesh], *change.before);
            session.NoteWritten(change.mesh, was);
        }
}

} // namespace whiteout::flakes::edit
