// The UV workspace's edits, the solve and its landing (uv_edits.h).

#include "edit/element_edits.h"
#include "edit/uv_edits.h"
#include "edit/uv_edits_shared.h"
#include "edit/uv_pick.h"
#include "whiteout/flakes/types.h"
#include "whiteout/vector_types.h"

#include <whiteout/models/wem/geometry/attributes.h>
#include <whiteout/models/wem/geometry/ids.h>
#include <whiteout/models/wem/geometry/mesh.h>
#include <whiteout/models/wem/geometry/topology.h>
#include <whiteout/models/wem/geometry/uv/flatten.h>
#include <whiteout/models/wem/geometry/uv/islands.h>
#include <whiteout/models/wem/geometry/uv/layout.h>
#include <whiteout/models/wem/profile.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <map>
#include <span>
#include <utility>
#include <vector>

namespace whiteout::flakes::edit {

namespace geom = ::whiteout::models::wem::geom;
namespace uv = ::whiteout::models::wem::geom::uv;

using uv_detail::Method;
using uv_detail::MethodOf;
using uv_detail::Solve;
using uv_detail::PartClosedMarks;
using uv_detail::Sorted;
using uv_detail::PartName;
using uv_detail::NewIslandDensity;
using uv_detail::ImageDensity;
using uv_detail::PlaceNew;
using uv_detail::Flatten;
using uv_detail::WeldAcross;
using uv_detail::StaleCuts;
using uv_detail::LiveResolve;
using uv_detail::LiveNotice;
using uv_detail::SewJoins;
using uv_detail::CloseCuts;
using uv_detail::kDefaultResolution;
using uv_detail::LiveLeft;

namespace {

// ---- The solve and its landing -------------------------------------------------------------

} // namespace

namespace uv_detail {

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

} // namespace uv_detail

namespace {

/// With nothing in the set mapped to take a density from, a new island fits the
/// tile instead: half a tile's area leaves a long one wider than the tile.
void FitTile(wem::Mesh& mesh, const uv::UvIslands& islands, u32 island, u32 set) {
    constexpr f32 kMost = 0.9f;
    const uv::UvBounds bounds = uv::BoundsOf(mesh, islands, island, set);
    const f32 extent = std::max(bounds.width(), bounds.height());
    if (!bounds.empty && extent > kMost)
        uv::TransformIsland(mesh, islands, island, set, kMost / extent, Vector2f{0.0f, 0.0f});
}

} // namespace

namespace uv_detail {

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
/// counted and left; a face of each island whose solve reached its cap
/// unsettled goes in @p unsettled (U6.2).
u32 Flatten(wem::Mesh& mesh, const uv::UvIslands& islands, std::span<const u32> list, u32 set, Method method,
            std::span<wem::Mesh> obstacles, std::vector<u32>* unsettled) {
    u32 closed = 0;
    f32 density = NewIslandDensity(mesh, islands, list, set);
    bool reference = uv::MedianDensity(mesh, islands, set, kDefaultResolution, false) > 0.0f;
    if (const f32 image = reference ? 0.0f : ImageDensity(obstacles, set); image > 0.0f) {
        density = image;
        reference = true;
    }
    std::vector<u32> unmapped;
    std::vector<u32> solved;
    // What "had a map" means is the model's to say (EDIT_MODE_UV_AUDIT.md U5):
    // an island under a sixteenth of the median density is a sliver -- a
    // plane seen edge-on, a squashed piece -- and lands as new, not at its size.
    const f32 median = uv::MedianDensity(mesh, islands, set, kDefaultResolution, false);
    for (const u32 island : list) {
        if (island < islands.closed.size() && islands.closed[island]) {
            ++closed;
            continue;
        }
        const f32 had = uv::TexelDensity(mesh, islands, island, set, kDefaultResolution);
        const bool hadMap = had > 0.0f && (median <= 0.0f || had >= median / 16.0f);
        if (const uv::FlattenResult result = Solve(mesh, islands, island, set, method); result.ok()) {
            solved.push_back(island);
            if (unsettled && result.capped)
                unsettled->push_back(islands.facesOf(island).front());
        }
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
    for (const u32 island : solved)
        PartClosedMarks(mesh, islands, island, set);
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
            if ((e < marks.size() && marks[e] != 0) || UvSidesAgree(mesh, set, e))
                continue;
            if (f < sections.size() && across.value() < sections.size() && sections[f] != sections[across.value()])
                continue;
            out.push_back(e);
        }
    return Sorted(std::move(out));
}

} // namespace uv_detail

namespace {

/// @p island re-solved in place, its stale cuts welded first.
void Resolve(wem::Mesh& mesh, u32 island, u32 set, Method method) {
    uv::UvIslands islands = uv::BuildUvIslands(mesh, set);
    const std::vector<u32> stale = StaleCuts(mesh, islands, island, set);
    if (!stale.empty()) {
        const u32 face = islands.facesOf(island).front();
        WeldAcross(mesh, islands, stale, set);
        islands = uv::BuildUvIslands(mesh, set);
        island = islands.islandOf(face);
    }
    const u32 one[] = {island};
    Flatten(mesh, islands, one, set, method);
}

/// The islands @p edges slit (R§4.5): the pending marks among them, cuts not yet
/// opened. An edge with two islands either side only separated them, and
/// nothing re-solves for it.
std::vector<u32> SlitIslands(const wem::Mesh& mesh, const uv::UvIslands& islands, std::span<const u32> edges, u32 set) {
    std::vector<u32> out;
    const geom::Topology& topology = mesh.topology();
    for (const u32 e : edges)
        if (UvMarkPending(mesh, islands, set, e))
            out.push_back(islands.islandOf(topology.face(geom::Topology::halfedge(geom::EdgeId(e), 0)).value()));
    return Sorted(std::move(out));
}

} // namespace

namespace uv_detail {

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
        Resolve(mesh, uv::BuildUvIslands(mesh, set).islandOf(face), set, MethodOf(scope));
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
u32 CloseCuts(wem::Mesh& mesh, std::span<const u32> edges, u32 set, Method method) {
    SewJoins(mesh, edges, set);
    const uv::UvIslands islands = uv::BuildUvIslands(mesh, set);
    const geom::Topology& topology = mesh.topology();
    // The slits, by island: an edge that still cuts with one island round it.
    std::map<u32, std::vector<u32>> slits;
    for (const u32 e : edges) {
        const geom::FaceId a = topology.face(geom::Topology::halfedge(geom::EdgeId(e), 0));
        const geom::FaceId b = topology.face(geom::Topology::halfedge(geom::EdgeId(e), 1));
        if (!a.valid() || !b.valid() || UvSidesAgree(mesh, set, e))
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
        Resolve(mesh, island, set, method);
    }
    return closedFace;
}

} // namespace uv_detail

} // namespace whiteout::flakes::edit
