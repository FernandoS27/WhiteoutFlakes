#include "edit/soft_selection.h"

#include "edit/element_edits.h"
#include "edit/element_edits_shared.h"
#include "edit/live_symmetry.h"

#include <whiteout/models/wem/geometry/attributes.h>

#include <algorithm>
#include <cmath>
#include <functional>
#include <limits>
#include <numeric>
#include <queue>
#include <utility>

namespace whiteout::flakes::edit {

namespace {

constexpr u32 kNone = ~0u;
constexpr f32 kSmallestRadius = 1e-4f;
constexpr f32 kLargestRadius = 1e6f;
constexpr f32 kReachStep = 1.1f;

f32 Along(const Vector3f& v, u32 axis) {
    return axis == 0 ? v.x : axis == 1 ? v.y : v.z;
}

/// A number in 0..1 that is always @p point's: a spread of its bits.
f32 DrawOf(u32 point) {
    u32 h = point * 0x9E3779B1u;
    h ^= h >> 15;
    h *= 0x85EBCA77u;
    h ^= h >> 13;
    h *= 0xC2B2AE3Du;
    h ^= h >> 16;
    return static_cast<f32>(h >> 8) / 16777215.0f;
}

/// The nearest of a set of places: the set halved about its middle along its
/// longest side, over and over.
class NearestPlace {
public:
    explicit NearestPlace(std::vector<Vector3f> places)
        : places_(std::move(places)), order_(places_.size()), axis_(places_.size(), 0) {
        std::iota(order_.begin(), order_.end(), 0u);
        Halve(0, static_cast<u32>(order_.size()));
    }

    /// The place nearest @p p and how far it is, or `kNone` when none is nearer
    /// than @p reach.
    u32 Of(const Vector3f& p, f32 reach, f32& distance) const {
        f32 best = reach * reach;
        u32 found = kNone;
        Search(0, static_cast<u32>(order_.size()), p, best, found);
        distance = std::sqrt(best);
        return found;
    }

private:
    static constexpr u32 kLeaf = 8;

    void Halve(u32 low, u32 high) {
        if (high - low <= kLeaf)
            return;
        Vector3f least = places_[order_[low]], most = least;
        for (u32 i = low; i < high; ++i) {
            const Vector3f& p = places_[order_[i]];
            least = {std::min(least.x, p.x), std::min(least.y, p.y), std::min(least.z, p.z)};
            most = {std::max(most.x, p.x), std::max(most.y, p.y), std::max(most.z, p.z)};
        }
        const Vector3f size = most - least;
        const u32 axis = size.x >= size.y && size.x >= size.z ? 0u : size.y >= size.z ? 1u : 2u;
        const u32 middle = low + (high - low) / 2;
        std::nth_element(order_.begin() + low, order_.begin() + middle, order_.begin() + high,
                         [&](u32 a, u32 b) { return Along(places_[a], axis) < Along(places_[b], axis); });
        axis_[middle] = static_cast<u8>(axis);
        Halve(low, middle);
        Halve(middle + 1, high);
    }

    void Take(u32 at, const Vector3f& p, f32& best, u32& found) const {
        const Vector3f d = places_[order_[at]] - p;
        const f32 square = d.dot(d);
        if (square < best) {
            best = square;
            found = order_[at];
        }
    }

    void Search(u32 low, u32 high, const Vector3f& p, f32& best, u32& found) const {
        if (high - low <= kLeaf) {
            for (u32 i = low; i < high; ++i)
                Take(i, p, best, found);
            return;
        }
        const u32 middle = low + (high - low) / 2;
        const f32 past = Along(p, axis_[middle]) - Along(places_[order_[middle]], axis_[middle]);
        Take(middle, p, best, found);
        if (past < 0.0f)
            Search(low, middle, p, best, found);
        else
            Search(middle + 1, high, p, best, found);
        if (past * past >= best)
            return;
        if (past < 0.0f)
            Search(middle + 1, high, p, best, found);
        else
            Search(low, middle, p, best, found);
    }

    std::vector<Vector3f> places_;
    std::vector<u32> order_;
    std::vector<u8> axis_; ///< Per middle: the axis its halves lie either side of.
};

/// How far each point is from the selection, and the selected point it is
/// nearest: `kNone` for one past the reach.
struct Reached {
    std::vector<f32> distance;
    std::vector<u32> seed;
};

/// The mesh of each point, as an index of `SoftField::meshes`.
std::vector<u32> OwnerOf(const SoftField& field) {
    std::vector<u32> owner(field.position.size(), 0);
    for (u32 m = 0; m < field.meshes.size(); ++m)
        std::fill(owner.begin() + field.meshes[m].first, owner.end(), m);
    return owner;
}

/// Along the surface from the selection, shortest way first: in lengths, over
/// the edges and across the polygons, or @p counted in edges.
void FollowEdges(const SoftField& field, f32 reach, bool counted, Reached& out) {
    using Entry = std::pair<f32, u32>;
    std::priority_queue<Entry, std::vector<Entry>, std::greater<Entry>> queue;
    for (const u32 p : field.seeds)
        queue.emplace(0.0f, p);
    const std::vector<u32> owner = counted ? OwnerOf(field) : std::vector<u32>{};
    while (!queue.empty()) {
        const auto [d, p] = queue.top();
        queue.pop();
        if (d > out.distance[p])
            continue;
        const auto step = [&](u32 q, f32 length) {
            const f32 next = d + length;
            if (next >= reach || next >= out.distance[q])
                return;
            out.distance[q] = next;
            out.seed[q] = out.seed[p];
            queue.emplace(next, q);
        };
        const auto apart = [&](u32 q) { return (field.position[p] - field.position[q]).length(); };
        for (u32 i = field.ringOffsets[p]; i < field.ringOffsets[p + 1]; ++i) {
            const u32 q = field.ring[i];
            // Stepping over to a mesh that touches is no edge.
            step(q, !counted ? apart(q) : owner[p] != owner[q] ? 0.0f : 1.0f);
        }
        if (!counted)
            for (u32 i = field.acrossOffsets[p]; i < field.acrossOffsets[p + 1]; ++i)
                step(field.across[i], apart(field.across[i]));
    }
}

/// Every point an edge joins to the selection, however far.
std::vector<u8> Joined(const SoftField& field) {
    std::vector<u8> joined(field.position.size(), 0);
    std::vector<u32> open = field.seeds;
    for (const u32 p : open)
        joined[p] = 1;
    while (!open.empty()) {
        const u32 p = open.back();
        open.pop_back();
        for (u32 i = field.ringOffsets[p]; i < field.ringOffsets[p + 1]; ++i)
            if (const u32 q = field.ring[i]; !joined[q]) {
                joined[q] = 1;
                open.push_back(q);
            }
    }
    return joined;
}

/// Straight to the nearest selected point, or, with @p across, only as far as
/// the two are apart in the picture.
void FollowAir(const SoftField& field, f32 reach, const Vector3f& across, bool connected, Reached& out) {
    const bool flat = across.length() > 1e-6f;
    const Vector3f sight = flat ? across.normalized() : Vector3f{0, 0, 0};
    const auto seen = [&](const Vector3f& p) { return flat ? p - sight * p.dot(sight) : p; };
    std::vector<Vector3f> places;
    places.reserve(field.seeds.size());
    for (const u32 p : field.seeds)
        places.push_back(seen(field.position[p]));
    const NearestPlace nearest(std::move(places));
    const std::vector<u8> joined = connected ? Joined(field) : std::vector<u8>{};
    for (u32 p = 0; p < field.position.size(); ++p) {
        if (out.seed[p] != kNone || (connected && !joined[p]))
            continue;
        f32 distance = 0.0f;
        const u32 at = nearest.Of(seen(field.position[p]), reach, distance);
        if (at == kNone)
            continue;
        out.distance[p] = distance;
        out.seed[p] = field.seeds[at];
    }
}

/// What joins @p entry's points: its edges into @p edges, and into @p across
/// the pairs of a polygon's corners that no edge of it joins. Both ways round.
void LinkPoints(const ElementCast& cast, const SoftField::Mesh& entry, std::vector<std::pair<u32, u32>>& edges,
                std::vector<std::pair<u32, u32>>& across) {
    const auto link = [&](std::vector<std::pair<u32, u32>>& into, u32 a, u32 b) {
        if (std::max(a, b) >= entry.pointOf.size() || entry.pointOf[a] == entry.pointOf[b])
            return;
        into.emplace_back(entry.pointOf[a], entry.pointOf[b]);
        into.emplace_back(entry.pointOf[b], entry.pointOf[a]);
    };
    for (usize e = 0; e + 1 < cast.edgeVertex.size(); e += 2)
        link(edges, cast.edgeVertex[e], cast.edgeVertex[e + 1]);
    // Every pair of a large cap's corners would be its square: that one is
    // crossed where it is cut.
    constexpr usize kMostCorners = 32;
    std::vector<u32> cut = cast.diagonalFace;
    std::sort(cut.begin(), cut.end());
    cut.erase(std::unique(cut.begin(), cut.end()), cut.end());
    std::vector<u32> corners;
    const auto roundOf = [&](u32 face) {
        corners.clear();
        if (face + 1 < cast.faceEdgeFirst.size())
            for (u32 i = cast.faceEdgeFirst[face]; i < cast.faceEdgeFirst[face + 1]; ++i)
                for (const u32 end : {cast.edgeVertex[cast.faceEdges[i] * 2], cast.edgeVertex[cast.faceEdges[i] * 2 + 1]})
                    corners.push_back(end);
        std::sort(corners.begin(), corners.end());
        corners.erase(std::unique(corners.begin(), corners.end()), corners.end());
    };
    for (const u32 face : cut) {
        roundOf(face);
        if (corners.size() > kMostCorners)
            continue;
        for (usize a = 0; a < corners.size(); ++a)
            for (usize b = a + 1; b < corners.size(); ++b)
                link(across, corners[a], corners[b]);
    }
    for (usize d = 0; d < cast.diagonalFace.size(); ++d)
        link(across, cast.diagonalVertex[d * 2], cast.diagonalVertex[d * 2 + 1]);
}

/// @p pairs as a row per point, each neighbour once.
void LayOut(u32 count, std::vector<std::pair<u32, u32>>& pairs, std::vector<u32>& offsets, std::vector<u32>& rows) {
    std::sort(pairs.begin(), pairs.end());
    pairs.erase(std::unique(pairs.begin(), pairs.end()), pairs.end());
    offsets.assign(count + 1, 0);
    rows.reserve(pairs.size());
    for (const auto& [from, to] : pairs) {
        ++offsets[from + 1];
        rows.push_back(to);
    }
    for (u32 p = 0; p < count; ++p)
        offsets[p + 1] += offsets[p];
}

/// Points of different meshes at one place, both ways round.
std::vector<std::pair<u32, u32>> TouchingPoints(const SoftField& field, f32 tolerance) {
    std::vector<std::pair<u32, u32>> links;
    if (field.meshes.size() < 2)
        return links;
    const std::vector<u32> owner = OwnerOf(field);
    std::vector<u32> order(field.position.size());
    std::iota(order.begin(), order.end(), 0u);
    std::sort(order.begin(), order.end(),
              [&](u32 a, u32 b) { return field.position[a].x < field.position[b].x; });
    for (usize i = 0; i < order.size(); ++i)
        for (usize j = i + 1; j < order.size(); ++j) {
            const u32 a = order[i], b = order[j];
            if (field.position[b].x - field.position[a].x > tolerance)
                break;
            if (owner[a] == owner[b] || (field.position[a] - field.position[b]).length() > tolerance)
                continue;
            links.emplace_back(a, b);
            links.emplace_back(b, a);
        }
    std::sort(links.begin(), links.end());
    return links;
}

/// The selection's runs of joined points, and each one's centre.
void FindIslands(SoftField& field) {
    field.island.assign(field.seeds.size(), kNone);
    const auto seedAt = [&](u32 p) -> u32 {
        const auto it = std::lower_bound(field.seeds.begin(), field.seeds.end(), p);
        return it != field.seeds.end() && *it == p ? static_cast<u32>(it - field.seeds.begin()) : kNone;
    };
    std::vector<u32> open;
    for (u32 s = 0; s < field.seeds.size(); ++s) {
        if (field.island[s] != kNone)
            continue;
        const u32 id = static_cast<u32>(field.centres.size());
        Vector3f sum{0, 0, 0};
        u32 count = 0;
        field.island[s] = id;
        open.assign(1, s);
        while (!open.empty()) {
            const u32 p = field.seeds[open.back()];
            open.pop_back();
            sum = sum + field.position[p];
            ++count;
            for (u32 i = field.ringOffsets[p]; i < field.ringOffsets[p + 1]; ++i)
                if (const u32 next = seedAt(field.ring[i]); next != kNone && field.island[next] == kNone) {
                    field.island[next] = id;
                    open.push_back(next);
                }
        }
        field.centres.push_back(sum * (1.0f / static_cast<f32>(count)));
    }
}

} // namespace

// ---- The setting -----------------------------------------------------------------

const char* SoftFalloffKey(SoftFalloff falloff) {
    switch (falloff) {
    case SoftFalloff::Smooth:
        return "edit.mesh.soft.falloff.smooth";
    case SoftFalloff::Sphere:
        return "edit.mesh.soft.falloff.sphere";
    case SoftFalloff::Root:
        return "edit.mesh.soft.falloff.root";
    case SoftFalloff::InverseSquare:
        return "edit.mesh.soft.falloff.inverse_square";
    case SoftFalloff::Sharp:
        return "edit.mesh.soft.falloff.sharp";
    case SoftFalloff::Linear:
        return "edit.mesh.soft.falloff.linear";
    case SoftFalloff::Constant:
        return "edit.mesh.soft.falloff.constant";
    case SoftFalloff::Random:
        return "edit.mesh.soft.falloff.random";
    case SoftFalloff::Custom:
    case SoftFalloff::Count:
        break;
    }
    return "edit.mesh.soft.falloff.custom";
}

const char* SoftDistanceKey(SoftDistance distance) {
    switch (distance) {
    case SoftDistance::Straight:
        return "edit.mesh.soft.distance.straight";
    case SoftDistance::View:
        return "edit.mesh.soft.distance.view";
    case SoftDistance::Edges:
        return "edit.mesh.soft.distance.edges";
    case SoftDistance::Surface:
    case SoftDistance::Count:
        break;
    }
    return "edit.mesh.soft.distance.surface";
}

f32 SoftWeight(const SoftSelection& settings, f32 t, u32 point) {
    if (t <= 0.0f)
        return 1.0f;
    if (t >= 1.0f)
        return 0.0f;
    const f32 s = 1.0f - t;
    switch (settings.falloff) {
    case SoftFalloff::Smooth:
        return s * s * (3.0f - 2.0f * s);
    case SoftFalloff::Sphere:
        return std::sqrt(s * (2.0f - s));
    case SoftFalloff::Root:
        return std::sqrt(s);
    case SoftFalloff::InverseSquare:
        return s * (2.0f - s);
    case SoftFalloff::Sharp:
        return s * s;
    case SoftFalloff::Linear:
        return s;
    case SoftFalloff::Constant:
        return 1.0f;
    case SoftFalloff::Random:
        return s * DrawOf(point);
    case SoftFalloff::Custom:
        // A cubic from 1 to 0 whose two inner heights are Pinch's and
        // Bubble's; at 0 and 0 it is Smooth.
        return s * s * s + 3.0f * s * s * t * (1.0f - settings.pinch) + 3.0f * s * t * t * settings.bubble;
    case SoftFalloff::Count:
        break;
    }
    return 0.0f;
}

bool Reaches(const SoftSelection& settings) {
    return settings.on && (settings.distance == SoftDistance::Edges ? settings.edges > 0 : settings.radius > 0.0f);
}

f32 SoftRadiusFor(const EditSession& session) {
    const wem::Document& document = session.Document();
    if (session.ModelIndex() >= document.models.size())
        return 1.0f;
    Vector3f least{0, 0, 0}, most{0, 0, 0};
    bool any = false;
    for (const wem::Mesh& mesh : document.models[session.ModelIndex()].meshes)
        for (const Vector3f& p :
             mesh.attributes.get<const Vector3f>(wem::geom::names::kPosition, wem::geom::Domain::Vertex)) {
            least = any ? Vector3f{std::min(least.x, p.x), std::min(least.y, p.y), std::min(least.z, p.z)} : p;
            most = any ? Vector3f{std::max(most.x, p.x), std::max(most.y, p.y), std::max(most.z, p.z)} : p;
            any = true;
        }
    const f32 want = (most - least).length() * 0.1f;
    if (!(want > kSmallestRadius) || !std::isfinite(want))
        return 1.0f;
    // The nearest of 1, 2 and 5 in its decade.
    const f32 decade = std::pow(10.0f, std::floor(std::log10(want)));
    const f32 lead = want / decade;
    return decade * (lead < 1.5f ? 1.0f : lead < 3.5f ? 2.0f : lead < 7.5f ? 5.0f : 10.0f);
}

void SwitchSoftSelection(EditSession& session, bool on) {
    SoftSelection& settings = session.State<SoftSelection>();
    settings.on = on;
    if (on && !(settings.radius > 0.0f))
        settings.radius = SoftRadiusFor(session);
}

void StepSoftReach(SoftSelection& settings, i32 steps) {
    if (settings.distance == SoftDistance::Edges)
        settings.edges = std::clamp(settings.edges + steps, 1, kSoftMostEdges);
    else
        settings.radius = std::clamp(settings.radius * std::pow(kReachStep, static_cast<f32>(steps)),
                                     kSmallestRadius, kLargestRadius);
}

// ---- The field --------------------------------------------------------------------

SoftField SoftFieldOf(const ElementScope& scope, MeshLevel level, bool acrossMeshes) {
    SoftField field;
    if (level == MeshLevel::Mesh)
        return field;
    const std::vector<u32> selected = SelectedMeshes(scope, level);
    if (selected.empty())
        return field;
    std::vector<u32> meshes = selected;
    if (acrossMeshes) {
        meshes.clear();
        for (u32 m = 0; m < scope.offered.size(); ++m)
            if (scope.offered[m] != 0 && scope.views.Of(m))
                meshes.push_back(m);
    }

    f32 tolerance = 0.0f;
    for (const u32 m : meshes) {
        const PreparedMesh& view = *scope.views.Of(m);
        const wem::skinning::PointTable& points = view.points;
        const std::vector<Vector3f>& at = view.cast.positions;
        SoftField::Mesh entry{m, static_cast<u32>(field.position.size()), points.pointOf};
        for (u32& p : entry.pointOf)
            p += entry.first;
        tolerance = std::max(tolerance, points.weldTolerance);
        const usize end = entry.first + points.pointCount;
        field.position.resize(end, Vector3f{0, 0, 0});
        field.normal.resize(end, Vector3f{0, 0, 0});
        field.held.resize(end, 0);
        const wem::geom::SymmetryLayout* layout = SymmetryLayoutOf(scope.session, m);
        const std::span<const u8> shown =
            m < scope.shownPoints.size() ? std::span<const u8>(scope.shownPoints[m]) : std::span<const u8>{};
        for (u32 p = 0; p < points.pointCount; ++p) {
            const std::span<const u32> members = points.membersOf(p);
            if (members.empty() || members.front() >= at.size())
                continue;
            field.position[entry.first + p] = at[members.front()];
            const bool copy = layout && std::all_of(members.begin(), members.end(),
                                                    [&](u32 v) { return v >= layout->vertices; });
            field.held[entry.first + p] = copy || (p < shown.size() && !shown[p]) ? 1 : 0;
        }
        const std::vector<u32>& corners = view.cast.triangleVertex;
        for (usize c = 0; c + 2 < corners.size(); c += 3) {
            if (std::max({corners[c], corners[c + 1], corners[c + 2]}) >= entry.pointOf.size())
                continue;
            const u32 p[3] = {entry.pointOf[corners[c]], entry.pointOf[corners[c + 1]], entry.pointOf[corners[c + 2]]};
            const Vector3f face = ::whiteout::cross(field.position[p[1]] - field.position[p[0]],
                                                    field.position[p[2]] - field.position[p[0]]);
            for (const u32 corner : p)
                field.normal[corner] = field.normal[corner] + face;
        }
        if (std::binary_search(selected.begin(), selected.end(), m))
            for (const u32 v : element_detail::VerticesOf(scope, m, level))
                if (v < entry.pointOf.size())
                    field.seeds.push_back(entry.pointOf[v]);
        field.meshes.push_back(std::move(entry));
    }
    for (Vector3f& n : field.normal)
        n = n.length() > 1e-20f ? n.normalized() : Vector3f{0, 0, 0};
    std::sort(field.seeds.begin(), field.seeds.end());
    field.seeds.erase(std::unique(field.seeds.begin(), field.seeds.end()), field.seeds.end());

    std::vector<std::pair<u32, u32>> links = TouchingPoints(field, tolerance);
    std::vector<std::pair<u32, u32>> across;
    for (const SoftField::Mesh& entry : field.meshes)
        LinkPoints(scope.views.Of(entry.mesh)->cast, entry, links, across);
    const u32 count = static_cast<u32>(field.position.size());
    LayOut(count, links, field.ringOffsets, field.ring);
    LayOut(count, across, field.acrossOffsets, field.across);
    FindIslands(field);
    return field;
}

SoftWeights WeighSoft(const SoftField& field, const SoftSelection& settings) {
    const usize count = field.position.size();
    SoftWeights out;
    out.weight.assign(count, 0.0f);
    out.island.assign(count, kNone);
    std::vector<u32> islandOf(count, kNone);
    Reached reached{std::vector<f32>(count, std::numeric_limits<f32>::max()), std::vector<u32>(count, kNone)};
    for (usize i = 0; i < field.seeds.size(); ++i) {
        const u32 p = field.seeds[i];
        reached.distance[p] = 0.0f;
        reached.seed[p] = p;
        islandOf[p] = field.island[i];
    }
    f32 reach = 1.0f;
    if (Reaches(settings) && !field.seeds.empty()) {
        const bool counted = settings.distance == SoftDistance::Edges;
        // The last edge counted still takes a share: the reach ends one past it.
        reach = counted ? static_cast<f32>(settings.edges + 1) : settings.radius;
        if (counted || settings.distance == SoftDistance::Surface)
            FollowEdges(field, reach, counted, reached);
        else
            FollowAir(field, reach, settings.distance == SoftDistance::View ? settings.sight : Vector3f{0, 0, 0},
                      settings.connected, reached);
    }
    for (const SoftField::Mesh& mesh : field.meshes) {
        const u32 end = &mesh == &field.meshes.back() ? static_cast<u32>(count) : (&mesh + 1)->first;
        for (u32 p = mesh.first; p < end; ++p) {
            const u32 seed = reached.seed[p];
            if (seed == kNone)
                continue;
            const bool selected = seed == p;
            if (!selected && (field.held[p] ||
                              (!settings.backfacing && field.normal[p].dot(field.normal[seed]) < 0.0f)))
                continue;
            // By the mesh's own point, so another mesh joining in moves no draw.
            const f32 weight =
                selected ? 1.0f : SoftWeight(settings, reached.distance[p] / reach, mesh.mesh * 0x01000193u + (p - mesh.first));
            if (weight == 0.0f)
                continue;
            out.weight[p] = weight;
            out.island[p] = islandOf[seed];
            out.reached += selected ? 0 : 1;
        }
    }
    return out;
}

std::vector<f32> VertexWeights(const SoftField::Mesh& mesh, const SoftWeights& weights) {
    std::vector<f32> out(mesh.pointOf.size(), 0.0f);
    bool any = false;
    for (usize v = 0; v < out.size(); ++v) {
        out[v] = mesh.pointOf[v] < weights.weight.size() ? weights.weight[mesh.pointOf[v]] : 0.0f;
        any = any || out[v] != 0.0f;
    }
    if (!any)
        out.clear();
    return out;
}

} // namespace whiteout::flakes::edit
