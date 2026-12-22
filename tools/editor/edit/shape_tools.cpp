#include "edit/shape_tools.h"

#include "edit/element_edits_shared.h"
#include "edit/element_pick.h"
#include "edit/element_view.h"
#include "edit/geometry_edits.h"
#include "edit/tool_fields.h"
#include "whiteout/vector_types.h"

#include <whiteout/models/wem/geometry/attributes.h>
#include <whiteout/models/wem/geometry/fracture/cut.h>
#include <whiteout/models/wem/geometry/topology.h>

#include <algorithm>
#include <array>
#include <cfloat>
#include <cmath>
#include <map>
#include <memory>
#include <optional>
#include <queue>
#include <set>
#include <span>
#include <utility>
#include <vector>

namespace whiteout::flakes::edit {

namespace geom = ::whiteout::models::wem::geom;
namespace skinning = ::whiteout::models::wem::skinning;

using element_detail::FacesAround;
using element_detail::kDegrees;
using element_detail::ModelOf;
using element_detail::Twins;

namespace {

constexpr f32 kWhole = 100.0f; ///< Of a share: all the way.
constexpr f32 kStill = 1e-7f;  ///< A point nearer its place than this is there.

/// A mesh's points -- coincident UV copies are one -- and what joins them.
struct ShapeGraph {
    skinning::PointTable points;
    std::vector<Vector3f> pos;
    std::vector<std::vector<u32>> adjacent;
    std::vector<std::vector<u32>> alongBorder; ///< Empty off the border.

    explicit ShapeGraph(const wem::Mesh& mesh)
        : points(skinning::BuildPointTable(mesh)), pos(points.pointCount), adjacent(points.pointCount),
          alongBorder(points.pointCount) {
        const auto vertices = mesh.attributes.get<const Vector3f>(geom::names::kPosition, geom::Domain::Vertex);
        for (u32 p = 0; p < points.pointCount; ++p)
            pos[p] = vertices[points.membersOf(p).front()];
        const geom::Topology& topology = mesh.topology();
        for (u32 e = 0; e < topology.edgeCount(); ++e) {
            if (topology.isDeleted(geom::EdgeId(e)))
                continue;
            const auto h = geom::Topology::halfedge(geom::EdgeId(e), 0);
            const u32 a = points.pointOfVertex(topology.from(h).value());
            const u32 b = points.pointOfVertex(topology.to(h).value());
            if (a == b)
                continue;
            const auto join = [&](std::vector<std::vector<u32>>& rows) {
                rows[a].push_back(b);
                rows[b].push_back(a);
            };
            join(adjacent);
            if (topology.isBoundary(geom::EdgeId(e)))
                join(alongBorder);
        }
        const auto sort = [](std::vector<std::vector<u32>>& rows) {
            for (std::vector<u32>& row : rows) {
                std::sort(row.begin(), row.end());
                row.erase(std::unique(row.begin(), row.end()), row.end());
            }
        };
        sort(adjacent);
        sort(alongBorder);
    }

    bool OnBorder(u32 p) const {
        return !alongBorder[p].empty();
    }
};

/// Per point of @p mesh, whether @p set holds an element of it.
std::vector<u8> PointsOf(const wem::Mesh& mesh, const skinning::PointTable& points, const geom::ElementSet& set) {
    std::vector<u8> chosen(points.pointCount, 0);
    const geom::Topology& topology = mesh.topology();
    const auto take = [&](geom::VertexId v) { chosen[points.pointOfVertex(v.value())] = 1; };
    for (const u32 v : set.vertices)
        take(geom::VertexId(v));
    for (const u32 e : set.edges) {
        take(topology.from(geom::Topology::halfedge(geom::EdgeId(e), 0)));
        take(topology.to(geom::Topology::halfedge(geom::EdgeId(e), 0)));
    }
    for (const u32 f : set.faces)
        for (const auto h : topology.fh(geom::FaceId(f)))
            take(topology.from(h));
    return chosen;
}

struct PlaceLess {
    bool operator()(const Vector3f& a, const Vector3f& b) const {
        return std::array{a.x, a.y, a.z} < std::array{b.x, b.y, b.z};
    }
};

/// Per vertex of @p mesh, the normal of the surface where it stands, each face
/// weighed by its corner there; with @p even, as long as it takes to be 1 clear
/// of the faces round it. Vertices at one place share it, whatever they are cut
/// apart by.
std::vector<Vector3f> SurfaceNormals(const wem::Mesh& mesh, bool even) {
    const auto pos = mesh.attributes.get<const Vector3f>(geom::names::kPosition, geom::Domain::Vertex);
    const geom::Topology& topology = mesh.topology();
    struct Corner {
        Vector3f face;
        f32 angle;
    };
    std::map<Vector3f, std::vector<Corner>, PlaceLess> corners;
    for (u32 f = 0; f < topology.faceCount(); ++f) {
        if (topology.isDeleted(geom::FaceId(f)))
            continue;
        std::vector<Vector3f> loop;
        for (const auto h : topology.fh(geom::FaceId(f)))
            loop.push_back(pos[topology.from(h).value()]);
        Vector3f normal{0, 0, 0};
        for (usize i = 1; i + 1 < loop.size(); ++i)
            normal = normal + cross(loop[i] - loop[0], loop[i + 1] - loop[0]);
        if (!(normal.length() > 1e-20f))
            continue;
        normal = normal.normalized();
        for (usize i = 0; i < loop.size(); ++i) {
            const Vector3f in = loop[(i + loop.size() - 1) % loop.size()] - loop[i];
            const Vector3f out = loop[(i + 1) % loop.size()] - loop[i];
            const f32 lengths = in.length() * out.length();
            if (lengths > 1e-20f)
                corners[loop[i]].push_back({normal, std::acos(std::clamp(in.dot(out) / lengths, -1.0f, 1.0f))});
        }
    }
    std::vector<Vector3f> normals(pos.size(), Vector3f{0, 0, 0});
    for (u32 v = 0; v < pos.size(); ++v) {
        const auto at = corners.find(pos[v]);
        if (at == corners.end())
            continue;
        Vector3f sum{0, 0, 0};
        for (const Corner& corner : at->second)
            sum = sum + corner.face * corner.angle;
        if (!(sum.length() > 1e-9f))
            continue;
        const Vector3f unit = sum.normalized();
        f32 stretch = 0.0f, angles = 0.0f;
        for (const Corner& corner : at->second) {
            // A corner sharper than this would run off to a spike.
            stretch += corner.angle / std::max(unit.dot(corner.face), 0.25f);
            angles += corner.angle;
        }
        normals[v] = unit * (even && angles > 0.0f ? stretch / angles : 1.0f);
    }
    return normals;
}

/// What a plan comes back with: the plan, and why there is none where the
/// library has no word for it.
struct Shaped {
    geom::ModelPlan plan;
    ViewerRefusal why = ViewerRefusal::None;
};

Shaped Refused(ViewerRefusal why) {
    Shaped out;
    out.plan.refusal = geom::ModelRefusal::ZeroAmount;
    out.why = why;
    return out;
}

/// Every vertex of @p point taken to `base + amount * direction`.
void Take(geom::ModelPlan& plan, const skinning::PointTable& points, u32 point, const Vector3f& base,
          const Vector3f& direction) {
    for (const u32 v : points.membersOf(point)) {
        geom::VertexMotion motion;
        motion.vertex = v;
        motion.base = base;
        motion.direction = direction;
        plan.motions.push_back(motion);
    }
}

/// The plan of a tool that only moves points: the rows it touches.
void CloseMoves(const wem::Mesh& mesh, geom::ModelPlan& plan) {
    std::vector<u32> moved;
    for (const geom::VertexMotion& motion : plan.motions)
        moved.push_back(motion.vertex);
    plan.renumbers = false;
    plan.changedFaces = FacesAround(mesh, moved);
    plan.changed = static_cast<u32>(moved.size());
}

/// The points of @p graph taken from where they stand to @p to, by an amount
/// that is a share of the way.
Shaped ByShare(const wem::Mesh& mesh, const ShapeGraph& graph, std::span<const Vector3f> to) {
    Shaped out;
    for (u32 p = 0; p < to.size(); ++p)
        if ((to[p] - graph.pos[p]).length() >= kStill)
            Take(out.plan, graph.points, p, graph.pos[p], (to[p] - graph.pos[p]) * (1.0f / kWhole));
    if (out.plan.motions.empty())
        return Refused(ViewerRefusal::AlreadyShaped);
    out.plan.amountMin = 0.0f;
    out.plan.amountMax = kWhole;
    CloseMoves(mesh, out.plan);
    return out;
}

/// Whether holding the borders holds every one of the @p chosen points.
bool AllHeld(const ShapeGraph& graph, std::span<const u8> chosen, bool hold) {
    if (!hold)
        return false;
    for (u32 p = 0; p < chosen.size(); ++p)
        if (chosen[p] && !graph.OnBorder(p))
            return false;
    return true;
}

// ---- Relax ---------------------------------------------------------------------

Shaped PlanRelax(const wem::Mesh& mesh, const geom::ElementSet& set, const ShapeTools& settings, bool hold) {
    const ShapeGraph graph(mesh);
    const std::vector<u8> chosen = PointsOf(mesh, graph.points, set);
    if (AllHeld(graph, chosen, hold)) {
        Shaped out;
        out.plan.refusal = geom::ModelRefusal::PinnedBorders;
        return out;
    }
    const bool along = settings.relaxKind == RelaxKind::AlongSurface;
    std::vector<Vector3f> normals(along ? graph.pos.size() : 0);
    if (along) {
        const std::vector<Vector3f> ofVertex = SurfaceNormals(mesh, false);
        for (u32 p = 0; p < normals.size(); ++p)
            normals[p] = ofVertex[graph.points.membersOf(p).front()];
    }
    std::vector<Vector3f> pos = graph.pos;
    const auto step = [&](f32 share) {
        std::vector<Vector3f> next = pos;
        for (u32 p = 0; p < pos.size(); ++p) {
            const bool border = graph.OnBorder(p);
            // An open edge is smoothed along itself: its other neighbours would
            // draw it into the surface.
            const std::vector<u32>& round = border ? graph.alongBorder[p] : graph.adjacent[p];
            if (!chosen[p] || (hold && border) || round.empty())
                continue;
            Vector3f mean{0, 0, 0};
            for (const u32 q : round)
                mean = mean + pos[q];
            Vector3f by = mean * (1.0f / static_cast<f32>(round.size())) - pos[p];
            if (along)
                by = by - normals[p] * by.dot(normals[p]);
            next[p] = pos[p] + by * share;
        }
        pos = std::move(next);
    };
    const f32 share = std::clamp(settings.relaxStep, 0.0f, 1.0f);
    for (u32 pass = 0; pass < std::clamp(settings.relaxPasses, 1u, 50u) && share > 0.0f; ++pass) {
        step(share);
        // Taubin's second step, a little longer and the other way: what is wide
        // comes back, what is a bump does not.
        if (settings.relaxKind == RelaxKind::KeepVolume)
            step(1.0f / (0.1f - 1.0f / share));
    }
    if (along) {
        // Each pass went along the plane of a point, which a curved surface
        // leaves: back onto it.
        const ElementCast cast = BuildElementCast(mesh);
        for (u32 p = 0; p < pos.size(); ++p)
            if (chosen[p] && (pos[p] - graph.pos[p]).length() >= kStill)
                if (const auto hit = cast.bvh.closestPoint(pos[p]); hit.hit())
                    pos[p] = hit.position;
    }
    return ByShare(mesh, graph, pos);
}

// ---- Set Flow ------------------------------------------------------------------

/// Where @p p goes for the surface across the @p chosen loop to run on through
/// it, from the curve of the edges on either side: the middle of its two
/// neighbours where they run straight.
Vector3f FlowTarget(const ShapeGraph& graph, std::span<const Vector3f> pos, std::span<const u8> chosen, u32 p) {
    std::vector<u32> sides;
    for (const u32 q : graph.adjacent[p])
        if (!chosen[q])
            sides.push_back(q);
    if (sides.size() < 2)
        return pos[p];
    u32 a = sides.front(), b = sides.back();
    f32 best = 0;
    for (const u32 i : sides)
        for (const u32 j : sides) {
            const Vector3f x = pos[i] - pos[p], y = pos[j] - pos[p];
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
        const Vector3f out = pos[q] - pos[other];
        Vector3f tangent = out * 0.5f;
        f32 alignment = 0;
        for (const u32 r : graph.adjacent[q]) {
            if (chosen[r])
                continue;
            const Vector3f d = pos[r] - pos[q];
            const f32 score = d.dot(out) / std::max(1e-12f, d.length());
            if (score > alignment) {
                alignment = score;
                tangent = d * (0.5f * out.length() / d.length());
            }
        }
        return tangent;
    };
    const Vector3f fitted = (pos[a] + pos[b]) * 0.5f - (continuation(a, b) + continuation(b, a)) * 0.125f;
    // A triangulation diagonal can bias the tangent sideways. Keep the
    // original spacing along the surface when its local plane is known.
    std::vector<Vector3f> neighbours;
    for (const u32 q : graph.adjacent[p])
        neighbours.push_back(pos[q]);
    Vector3f center, normal;
    if (geom::FitPlane(neighbours, &center, &normal))
        return pos[p] + normal * (fitted - pos[p]).dot(normal);
    return fitted;
}

Shaped PlanFlow(const wem::Mesh& mesh, const geom::ElementSet& set, const ShapeTools& settings) {
    const ShapeGraph graph(mesh);
    const std::vector<u8> chosen = PointsOf(mesh, graph.points, set);
    if (AllHeld(graph, chosen, settings.flowHoldBorders)) {
        Shaped out;
        out.plan.refusal = geom::ModelRefusal::PinnedBorders;
        return out;
    }
    std::vector<Vector3f> pos = graph.pos;
    const f32 share = std::clamp(settings.flowStep, 0.0f, 1.0f);
    for (u32 pass = 0; pass < std::clamp(settings.flowPasses, 1u, 50u); ++pass) {
        std::vector<Vector3f> next = pos;
        for (u32 p = 0; p < pos.size(); ++p)
            if (chosen[p] && !(settings.flowHoldBorders && graph.OnBorder(p)))
                next[p] = pos[p] + (FlowTarget(graph, pos, chosen, p) - pos[p]) * share;
        pos = std::move(next);
    }
    return ByShare(mesh, graph, pos);
}

// ---- Conform -------------------------------------------------------------------

Shaped PlanConform(const wem::Mesh& mesh, const geom::ElementSet& set, const ShapeTools& settings,
                   const ElementCast& onto) {
    const ShapeGraph graph(mesh);
    const std::vector<u8> chosen = PointsOf(mesh, graph.points, set);
    const ConformWay way = settings.conformWay;
    const std::vector<Vector3f> normals =
        way == ConformWay::Normals ? SurfaceNormals(mesh, false) : std::vector<Vector3f>{};
    std::vector<Vector3f> to = graph.pos;
    u32 landed = 0;
    for (u32 p = 0; p < to.size(); ++p) {
        if (!chosen[p])
            continue;
        const Vector3f from = graph.pos[p];
        u32 triangle = wem::kInvalidIndex;
        Vector3f at{0, 0, 0};
        if (way == ConformWay::Nearest) {
            const auto hit = onto.bvh.closestPoint(from);
            triangle = hit.hit() ? hit.triangle : wem::kInvalidIndex;
            at = hit.position;
        } else {
            constexpr Vector3f kAxes[] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
            const Vector3f along = way == ConformWay::Normals
                                       ? normals[graph.points.membersOf(p).front()]
                                       : kAxes[static_cast<u32>(way) - static_cast<u32>(ConformWay::X)];
            if (!(along.length() > 1e-9f))
                continue;
            // Either way along the line, whichever meets the surface first.
            f32 nearest = FLT_MAX;
            for (const f32 sign : {1.0f, -1.0f}) {
                const auto hit = onto.bvh.raycast(from, along * sign);
                if (hit.hit() && hit.distance < nearest) {
                    nearest = hit.distance;
                    triangle = hit.triangle;
                    at = from + along * (sign * hit.distance);
                }
            }
        }
        if (triangle == wem::kInvalidIndex)
            continue;
        ++landed;
        const u32* ids = &onto.triangleVertex[3 * static_cast<usize>(triangle)];
        const Vector3f a = onto.positions[ids[0]];
        const Vector3f normal = cross(onto.positions[ids[1]] - a, onto.positions[ids[2]] - a);
        to[p] = at + normal * (settings.conformOffset / std::max(normal.length(), 1e-12f));
    }
    if (landed == 0)
        return Refused(ViewerRefusal::MissedSurface);
    return ByShare(mesh, graph, to);
}

// ---- Straighten, Space Evenly, Circularize ---------------------------------------

/// Points joined end to end, in order; a loop's first is not repeated.
struct Chain {
    std::vector<u32> points;
    bool closed = false;
};

/// The runs @p set makes: its edges, the outline of its polygons, or the edges
/// between its vertices. @p tangled counts the ones that branch or cross, which
/// have no order, and the ones too short to shape.
std::vector<Chain> ChainsOf(const wem::Mesh& mesh, const skinning::PointTable& points, const geom::ElementSet& set,
                            u32& tangled) {
    const geom::Topology& topology = mesh.topology();
    std::map<u32, std::set<u32>> links;
    for (const u32 v : set.vertices)
        links[points.pointOfVertex(v)];
    const auto link = [&](u32 e, bool among) {
        const auto h = geom::Topology::halfedge(geom::EdgeId(e), 0);
        const u32 a = points.pointOfVertex(topology.from(h).value());
        const u32 b = points.pointOfVertex(topology.to(h).value());
        if (a == b || (among && (!links.contains(a) || !links.contains(b))))
            return;
        links[a].insert(b);
        links[b].insert(a);
    };
    if (!set.faces.empty()) {
        std::map<u32, u32> sides;
        for (const u32 face : set.faces)
            for (const auto h : topology.fh(geom::FaceId(face)))
                ++sides[geom::Topology::edge(h).value()];
        for (const auto [edge, count] : sides)
            if (count == 1)
                link(edge, false);
    } else if (!set.edges.empty()) {
        for (const u32 edge : set.edges)
            link(edge, false);
    } else {
        for (u32 e = 0; e < topology.edgeCount(); ++e)
            if (!topology.isDeleted(geom::EdgeId(e)))
                link(e, true);
    }
    std::vector<Chain> chains;
    std::set<u32> seen;
    for (const auto& [first, unused] : links) {
        if (seen.contains(first))
            continue;
        std::vector<u32> part;
        std::queue<u32> open;
        open.push(first);
        seen.insert(first);
        bool simple = true;
        u32 start = first;
        while (!open.empty()) {
            const u32 at = open.front();
            open.pop();
            part.push_back(at);
            const std::set<u32>& next = links.at(at);
            simple = simple && (next.size() == 1 || next.size() == 2);
            if (next.size() == 1)
                start = at;
            for (const u32 q : next)
                if (seen.insert(q).second)
                    open.push(q);
        }
        if (!simple || part.size() < 3) {
            ++tangled;
            continue;
        }
        Chain chain;
        chain.closed = links.at(start).size() == 2;
        u32 previous = wem::kInvalidIndex, current = start;
        while (chain.points.size() < part.size()) {
            chain.points.push_back(current);
            const std::set<u32>& next = links.at(current);
            const u32 onward = *next.begin() == previous ? *next.rbegin() : *next.begin();
            previous = std::exchange(current, onward);
        }
        chains.push_back(std::move(chain));
    }
    return chains;
}

/// The points of @p path at even steps along it, or at @p along's share of it.
std::vector<Vector3f> SpacedAlong(std::span<const Vector3f> path, std::span<const f32> distance, bool straight,
                                  bool even) {
    std::vector<Vector3f> to(path.begin(), path.end());
    const usize last = path.size() - 1;
    usize j = 1;
    for (usize i = 1; i < last; ++i) {
        const f32 at = even ? distance[last] * static_cast<f32>(i) / static_cast<f32>(last) : distance[i];
        if (straight) {
            to[i] = path.front() + (path[last] - path.front()) * (at / distance[last]);
            continue;
        }
        while (j < last && distance[j] < at)
            ++j;
        const f32 t = (at - distance[j - 1]) / std::max(1e-12f, distance[j] - distance[j - 1]);
        to[i] = path[j - 1] + (path[j] - path[j - 1]) * t;
    }
    return to;
}

Shaped PlanLine(const wem::Mesh& mesh, const geom::ElementSet& set, bool straight, bool even) {
    const ShapeGraph graph(mesh);
    u32 left = 0;
    std::vector<Vector3f> to = graph.pos;
    u32 shaped = 0;
    for (const Chain& chain : ChainsOf(mesh, graph.points, set, left)) {
        std::vector<Vector3f> path;
        for (const u32 p : chain.points)
            path.push_back(graph.pos[p]);
        if (chain.closed)
            path.push_back(path.front());
        std::vector<f32> distance(path.size(), 0.0f);
        for (usize i = 1; i < path.size(); ++i)
            distance[i] = distance[i - 1] + (path[i] - path[i - 1]).length();
        if ((chain.closed && straight) || distance.back() < 1e-8f) {
            ++left;
            continue;
        }
        const std::vector<Vector3f> spaced = SpacedAlong(path, distance, straight, even);
        for (usize i = 0; i < chain.points.size(); ++i)
            to[chain.points[i]] = spaced[i];
        ++shaped;
    }
    if (shaped == 0)
        return Refused(straight ? ViewerRefusal::NeedsChain : ViewerRefusal::NeedsRun);
    Shaped out = ByShare(mesh, graph, to);
    out.plan.kept = left;
    out.plan.keptBecause = left ? geom::ModelRefusal::NotAdjacent : geom::ModelRefusal::None;
    return out;
}

/// @p fitted is the first loop's best radius, which the amount is: the others
/// keep their size against it. 0 until one is found, when @p first is its circle.
Shaped PlanCircle(const wem::Mesh& mesh, const geom::ElementSet& set, const ShapeTools& settings, f32& fitted,
                  ShapedCircle& first) {
    const ShapeGraph graph(mesh);
    Shaped out;
    u32 left = 0;
    const f32 share = std::clamp(settings.circleStrength, 0.0f, kWhole) / kWhole;
    for (const Chain& chain : ChainsOf(mesh, graph.points, set, left)) {
        std::vector<Vector3f> path;
        for (const u32 p : chain.points)
            path.push_back(graph.pos[p]);
        const usize n = path.size();
        Vector3f center, normal;
        if (!chain.closed || !geom::FitPlane(path, &center, &normal)) {
            ++left;
            continue;
        }
        const auto across = [&](const Vector3f& p) { return (p - center) - normal * (p - center).dot(normal); };
        Vector3f x = across(path.front());
        f32 radius = 0.0f, winding = 0.0f;
        for (usize i = 0; i < n; ++i) {
            radius += across(path[i]).length() / static_cast<f32>(n);
            winding += cross(path[i] - center, path[(i + 1) % n] - center).dot(normal);
        }
        if (x.length() < 1e-8f || radius < 1e-8f) {
            ++left;
            continue;
        }
        x = x.normalized();
        const Vector3f y = cross(normal, x) * (winding < 0.0f ? -1.0f : 1.0f);
        const f32 step = 360.0f * kDegrees / static_cast<f32>(n);
        std::vector<f32> angle(n);
        // Turned to stand nearest where the points already are.
        f32 sine = 0.0f, cosine = 0.0f;
        for (usize i = 0; i < n; ++i) {
            const Vector3f d = across(path[i]);
            angle[i] = std::atan2(d.dot(y), d.dot(x));
            sine += std::sin(angle[i] - step * static_cast<f32>(i));
            cosine += std::cos(angle[i] - step * static_cast<f32>(i));
        }
        const f32 turned = std::abs(sine) + std::abs(cosine) > 1e-6f ? std::atan2(sine, cosine) : 0.0f;
        if (fitted <= 0.0f) {
            fitted = radius;
            first = {center, normal};
        }
        const f32 size = radius / fitted;
        for (usize i = 0; i < n; ++i) {
            const f32 a = (settings.circleEven ? turned + step * static_cast<f32>(i) : angle[i]) +
                          settings.circleRotation * kDegrees;
            const Vector3f middle =
                settings.circleFlatten ? center : center + normal * (path[i] - center).dot(normal);
            Take(out.plan, graph.points, chain.points[i], path[i] * (1.0f - share) + middle * share,
                 (x * std::cos(a) + y * std::sin(a)) * (size * share));
        }
    }
    if (out.plan.motions.empty())
        return Refused(ViewerRefusal::NeedsLoop);
    out.plan.amountMin = fitted * 1e-3f; // short of a point
    out.plan.kept = left;
    out.plan.keptBecause = left ? geom::ModelRefusal::NotAdjacent : geom::ModelRefusal::None;
    CloseMoves(mesh, out.plan);
    return out;
}

// ---- Solidify --------------------------------------------------------------------

/// A copied sheet's edges marked as the ones they were copied from: the library
/// leaves what it made unmarked.
void MarkCopiedEdges(const wem::Mesh& before, wem::Mesh& mesh,
                     std::span<const geom::fracture::ThickenedVertex> made) {
    const geom::Topology& was = before.topology();
    const geom::Topology& topology = std::as_const(mesh).topology();
    for (const char* name : {geom::names::kSharp, geom::names::kSeam}) {
        const auto from = before.attributes.get<const u8>(name, geom::Domain::Edge);
        const auto to = mesh.attributes.get<u8>(name, geom::Domain::Edge);
        for (u32 e = 0; !from.empty() && e < topology.edgeCount() && e < to.size(); ++e) {
            const auto h = geom::Topology::halfedge(geom::EdgeId(e), 0);
            const auto &a = made[topology.from(h).value()], &b = made[topology.to(h).value()];
            if (!a.inner || !b.inner)
                continue;
            geom::HalfedgeId source = was.findHalfedge(geom::VertexId(a.from), geom::VertexId(b.from));
            if (!source.valid())
                source = was.findHalfedge(geom::VertexId(b.from), geom::VertexId(a.from));
            if (source.valid())
                to[e] = from[geom::Topology::edge(source).value()];
        }
    }
}

/// Every open part @p set is on made a slab, @p suggested a thickness for its
/// size where that is not one already.
Shaped PlanSolidify(wem::Mesh& mesh, const geom::ElementSet& set, const ShapeTools& settings, f32& suggested) {
    const auto before = std::make_shared<const wem::Mesh>(mesh);
    const auto pos = before->attributes.get<const Vector3f>(geom::names::kPosition, geom::Domain::Vertex);
    const std::vector<Vector3f> normals = SurfaceNormals(*before, settings.solidifyEven);
    const bool marked = before->attributes.has(geom::names::kFractureMade, geom::Domain::Face);
    std::vector<geom::fracture::ThickenedVertex> made;
    Shaped out;
    // The thickness here is any: the amount's, below, places every point.
    out.plan.changed = set.faces.empty() ? 0 : geom::fracture::ThickenOpen(mesh, 1.0, set.faces, &made);
    if (out.plan.changed == 0)
        return Refused(ViewerRefusal::NeedsSheet);
    if (!marked)
        mesh.attributes.remove(geom::names::kFractureMade, geom::Domain::Face);
    mesh.ensureConnectivity();
    MarkCopiedEdges(*before, mesh, made);
    const f32 outward = settings.solidifySide == SolidifySide::Inward ? 0.0f
                        : settings.solidifySide == SolidifySide::Both ? 0.5f
                                                                      : 1.0f;
    Vector3f low{FLT_MAX, FLT_MAX, FLT_MAX}, high{-FLT_MAX, -FLT_MAX, -FLT_MAX};
    for (u32 v = 0; v < made.size(); ++v) {
        if (made[v].from == wem::kInvalidIndex)
            continue;
        geom::VertexMotion motion;
        motion.vertex = v;
        motion.base = pos[made[v].from];
        motion.direction = normals[made[v].from] * (made[v].inner ? outward - 1.0f : outward);
        out.plan.motions.push_back(motion);
        low = {std::min(low.x, motion.base.x), std::min(low.y, motion.base.y), std::min(low.z, motion.base.z)};
        high = {std::max(high.x, motion.base.x), std::max(high.y, motion.base.y), std::max(high.z, motion.base.z)};
    }
    const geom::Topology& topology = std::as_const(mesh).topology();
    for (u32 f = 0; f < topology.faceCount(); ++f) {
        bool part = false, inner = false, outer = false;
        for (const auto h : topology.fh(geom::FaceId(f))) {
            const auto& vertex = made[topology.from(h).value()];
            part = part || vertex.from != wem::kInvalidIndex;
            (vertex.inner ? inner : outer) = true;
        }
        if (!part)
            continue;
        out.plan.selection.faces.push_back(f);
        out.plan.changedFaces.push_back(f);
        // The rim, whose edges the angle decides.
        if (inner && outer)
            for (const auto h : topology.fh(geom::FaceId(f)))
                out.plan.touchedEdges.push_back(geom::Topology::edge(h).value());
    }
    std::sort(out.plan.touchedEdges.begin(), out.plan.touchedEdges.end());
    out.plan.touchedEdges.erase(std::unique(out.plan.touchedEdges.begin(), out.plan.touchedEdges.end()),
                                out.plan.touchedEdges.end());
    out.plan.touchedAreNew = true;
    out.plan.amountMin = 0.0f;
    out.plan.unchangedAtZero = before;
    if (suggested <= 0.0f && high.x >= low.x) {
        // Two figures: it is read, and typed over, by a hand.
        const f32 of = (high - low).length() * 0.025f;
        const f32 unit = of > 0.0f ? std::pow(10.0f, std::floor(std::log10(of)) - 1.0f) : 1.0f;
        suggested = std::max(std::round(of / unit) * unit, unit);
    }
    return out;
}

// ---- Any of them -----------------------------------------------------------------

/// One run of a tool over its meshes: what its plans share, and why the first
/// of them that refused did.
class Shaper {
public:
    Shaper(const ElementScope& scope, MeshLevel level, LiveTool tool, const ShapeTools& settings)
        : scope_(scope), level_(level), tool_(tool), settings_(settings) {}

    /// Before anything is written: what only the viewer can refuse.
    ToolRefusal Ready() {
        if (scope_.pose && !scope_.pose->Rest())
            return {.viewer = ViewerRefusal::Posed};
        if (tool_ != LiveTool::Conform)
            return {};
        wem::Model& model = ModelOf(scope_.session);
        const u32 onto = settings_.conformTarget;
        const std::vector<u32> meshes = SelectedMeshes(scope_, level_);
        if (onto >= model.meshes.size() || std::find(meshes.begin(), meshes.end(), onto) != meshes.end())
            return {.viewer = ViewerRefusal::NeedsSurface};
        target_ = scope_.views.Of(onto);
        if (!target_) {
            copy_ = geom::IsModelled(model.meshes[onto]) ? ModelledView(model.meshes[onto], {})
                                                         : PrepareView(model.meshes[onto], {});
            target_ = &*copy_;
        }
        return target_->cast.bvh.empty() ? ToolRefusal{.viewer = ViewerRefusal::NeedsSurface} : ToolRefusal{};
    }

    geom::ModelPlan Plan(wem::Mesh& mesh, const geom::ElementSet& set) {
        mesh.ensureConnectivity();
        Shaped made = Make(mesh, set);
        if (made.plan.refused() && why_ == ViewerRefusal::None)
            why_ = made.why;
        return std::move(made.plan);
    }

    /// The amount it opens at.
    f32 Opening() const {
        switch (tool_) {
        case LiveTool::Relax:
            return settings_.relaxLast;
        case LiveTool::SetFlow:
            return settings_.flowLast;
        case LiveTool::Conform:
            return settings_.conformLast;
        case LiveTool::Straighten:
            return settings_.straightenLast;
        case LiveTool::SpaceEvenly:
            return settings_.spaceLast;
        case LiveTool::Circularize:
            return fitted_;
        case LiveTool::Solidify:
            return settings_.solidifyLast > 0.0f ? settings_.solidifyLast : suggested_;
        default:
            return 0.0f;
        }
    }

    const ShapedCircle& Circle() const {
        return circle_;
    }

    /// @p refusal in the tool's own words.
    ToolRefusal Said(ToolRefusal refusal) const {
        if (refusal.Refused() && why_ != ViewerRefusal::None)
            return {.viewer = why_};
        if (refusal.kept > 0 && refusal.keptKey) {
            const ViewerRefusal left = tool_ == LiveTool::Circularize ? ViewerRefusal::NeedsLoop
                                       : tool_ == LiveTool::Straighten ? ViewerRefusal::NeedsChain
                                       : tool_ == LiveTool::SpaceEvenly ? ViewerRefusal::NeedsRun
                                                                        : why_;
            if (left != ViewerRefusal::None)
                refusal.keptKey = RefusalKey(ToolRefusal{.viewer = left});
        }
        return refusal;
    }

private:
    Shaped Make(wem::Mesh& mesh, const geom::ElementSet& set) {
        switch (tool_) {
        case LiveTool::Relax:
            // At the Border level there is nothing but borders to move.
            return PlanRelax(mesh, set, settings_, settings_.relaxHoldBorders && level_ != MeshLevel::Border);
        case LiveTool::SetFlow:
            return PlanFlow(mesh, set, settings_);
        case LiveTool::Conform:
            return PlanConform(mesh, set, settings_, target_->cast);
        case LiveTool::Straighten:
            return PlanLine(mesh, set, true, settings_.straightenEven);
        case LiveTool::SpaceEvenly:
            return PlanLine(mesh, set, false, true);
        case LiveTool::Circularize:
            return PlanCircle(mesh, set, settings_, fitted_, circle_);
        case LiveTool::Solidify:
            return PlanSolidify(mesh, set, settings_, suggested_);
        default:
            return Refused(ViewerRefusal::None);
        }
    }

    const ElementScope& scope_;
    MeshLevel level_;
    LiveTool tool_;
    ShapeTools settings_;
    std::optional<PreparedMesh> copy_;
    const PreparedMesh* target_ = nullptr;
    ViewerRefusal why_ = ViewerRefusal::None;
    f32 fitted_ = 0.0f;
    ShapedCircle circle_;
    f32 suggested_ = 0.0f;
};

} // namespace

bool IsShapeTool(LiveTool tool) {
    return ShapesByShare(tool) || tool == LiveTool::Circularize || tool == LiveTool::Solidify;
}

bool ShapesByShare(LiveTool tool) {
    return tool == LiveTool::Relax || tool == LiveTool::SetFlow || tool == LiveTool::Conform ||
           tool == LiveTool::Straighten || tool == LiveTool::SpaceEvenly;
}

std::optional<LiveTool> ShapeOf(ToolId tool) {
    switch (tool) {
    case ToolId::Relax:
        return LiveTool::Relax;
    case ToolId::SetFlow:
        return LiveTool::SetFlow;
    case ToolId::Conform:
        return LiveTool::Conform;
    case ToolId::Straighten:
        return LiveTool::Straighten;
    case ToolId::SpaceEvenly:
        return LiveTool::SpaceEvenly;
    case ToolId::Circularize:
        return LiveTool::Circularize;
    case ToolId::Solidify:
        return LiveTool::Solidify;
    default:
        return std::nullopt;
    }
}

ThicknessArrow ThicknessArrowOf(const LiveGesture& open, const Vector3f& from) {
    ThicknessArrow arrow;
    f32 nearest = FLT_MAX;
    for (const geom::ModelPlan& plan : open.plans)
        for (const geom::VertexMotion& motion : plan.motions) {
            const f32 per = motion.direction.length();
            const f32 away = (motion.base - from).length();
            if (per < 1e-6f || !(away < nearest))
                continue;
            nearest = away;
            arrow = {motion.base, motion.direction * (1.0f / per), per};
        }
    return arrow;
}

ToolRefusal BeginShape(const ElementScope& scope, MeshLevel level, LiveTool tool, const ShapeTools& settings) {
    const LiveGesture* open = scope.session.Live();
    const bool again = open && open->tool == tool;
    if (!again)
        scope.session.Settle();
    Shaper shaper(scope, level, tool, settings);
    if (const ToolRefusal refusal = shaper.Ready(); refusal.Refused())
        return refusal;
    const ToolRefusal opened = element_detail::OpenAmountTool(
        scope, level, tool,
        [&](wem::Mesh& mesh, u32, const geom::ElementSet& set) { return shaper.Plan(mesh, set); });
    if (opened.Refused())
        return shaper.Said(opened);
    if (tool == LiveTool::Circularize)
        scope.session.State<ShapedCircle>() = shaper.Circle();
    if (LiveGesture* live = scope.session.LiveToChange(); live && live->tool == tool && !again) {
        live->renumbers = tool == LiveTool::Solidify;
        SetLiveAmount(scope.session, shaper.Opening());
    }
    return shaper.Said(opened);
}

ToolRefusal RunShape(const ElementScope& scope, MeshLevel level, LiveTool tool, const ShapeTools& settings,
                     f32 amount) {
    scope.session.Settle();
    Shaper shaper(scope, level, tool, settings);
    if (const ToolRefusal refusal = shaper.Ready(); refusal.Refused())
        return refusal;
    return shaper.Said(element_detail::PressOverSelection(
        scope, level, tool == LiveTool::Solidify, [&](wem::Mesh& mesh, const geom::ElementSet& set) {
            geom::ModelPlan plan = shaper.Plan(mesh, set);
            geom::ApplyAmount(mesh, plan, amount > 0.0f || tool != LiveTool::Circularize ? amount : shaper.Opening());
            return plan;
        }));
}

void KeepShapeAmount(ShapeTools& settings, LiveTool tool, f32 amount) {
    switch (tool) {
    case LiveTool::Relax:
        settings.relaxLast = amount;
        break;
    case LiveTool::SetFlow:
        settings.flowLast = amount;
        break;
    case LiveTool::Conform:
        settings.conformLast = amount;
        break;
    case LiveTool::Straighten:
        settings.straightenLast = amount;
        break;
    case LiveTool::SpaceEvenly:
        settings.spaceLast = amount;
        break;
    case LiveTool::Solidify:
        settings.solidifyLast = amount;
        break;
    // Its radius belongs to the loop it fitted.
    default:
        break;
    }
}

} // namespace whiteout::flakes::edit
