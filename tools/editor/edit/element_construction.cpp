#include "edit/construction_preview.h"
#include "edit/element_edits_shared.h"

#include <whiteout/models/wem/geometry/ops.h>
#include <whiteout/models/wem/geometry/select.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <map>
#include <set>

namespace whiteout::flakes::edit {
namespace {
using namespace wem::geom;
using wem::Mesh;
using wem::skinning::BuildPointTable;
using Rail = std::vector<VertexId>;

ModelPlan Reject(ModelRefusal why = ModelRefusal::WouldFold) {
    ModelPlan plan;
    plan.refusal = why;
    return plan;
}

// Find the current child of the original face containing both ends.
bool Join(Mesh& mesh, ModelPlan& plan, VertexId a, VertexId b) {
    const auto& t = std::as_const(mesh).topology();
    for (auto h : t.voh(a)) {
        auto f = t.face(h);
        // The cap or bridge and all subsequent splits are appended in face order.
        if (!f.valid() || f.value() < plan.changedFaces.front())
            continue;
        for (auto k : t.fh(f)) {
            if (t.from(k) != b)
                continue;
            auto made = SplitFaceAt(mesh, h, k);
            if (!made.valid())
                return false;
            plan.changedFaces.push_back(made.value());
            plan.selection.faces.push_back(made.value());
            plan.touchedEdges.push_back(t.edge(t.findHalfedge(a, b)).value());
            ++plan.changed;
            return true;
        }
    }
    return false;
}

Rail DivideRail(Mesh& mesh, ModelPlan& plan, VertexId a, VertexId b, int parts) {
    Rail row{a};
    const auto& t = std::as_const(mesh).topology();
    for (int left = parts; left > 1; --left) {
        auto h = t.findHalfedge(row.back(), b);
        if (!h.valid())
            return {};
        auto e = t.edge(h);
        float fraction = 1.f / left;
        auto v = SplitEdge(mesh, e, t.halfedge(e, 0) == h ? fraction : 1.f - fraction);
        if (!v.valid())
            return {};
        plan.touchedEdges.push_back(t.edge(t.findHalfedge(row.back(), v)).value());
        row.push_back(v);
    }
    row.push_back(b);
    plan.touchedEdges.push_back(t.edge(t.findHalfedge(row[row.size() - 2], b)).value());
    return row;
}

ModelPlan Grid(Mesh& mesh, const ElementSet& set, const ConstructionSettings& s) {
    if (set.edges.empty())
        return Reject(ModelRefusal::EmptySelection);
    auto points = BuildPointTable(mesh);
    auto loop = BorderLoop(mesh, points, EdgeId(set.edges.front())).edges;
    std::sort(loop.begin(), loop.end());
    for (auto e : set.edges)
        if (!std::binary_search(loop.begin(), loop.end(), e))
            return Reject(ModelRefusal::NotOneFace);
    auto plan = PlanCap(mesh, points, EdgeId(set.edges.front()));
    if (plan.refused())
        return plan;
    Rail rim;
    for (auto v : std::as_const(mesh).topology().fv(FaceId(plan.changedFaces.front())))
        rim.push_back(v);
    int n = static_cast<int>(rim.size());
    if (n < 4 || n % 2 || n > 4096)
        return Reject();
    std::rotate(rim.begin(), rim.begin() + ((s.corner % n + n) % n), rim.end());
    int w = s.span ? std::clamp(s.span, 1, n / 2 - 1) : n / 4;
    int h = n / 2 - w;
    Rail previous(rim.begin(), rim.begin() + w + 1);
    for (int i = 1; i <= h; ++i) {
        Rail row;
        if (i == h) {
            for (int j = 0; j <= w; ++j)
                row.push_back(rim[n - h - j]);
        } else {
            if (!Join(mesh, plan, rim[n - i], rim[w + i]))
                return Reject();
            row = DivideRail(mesh, plan, rim[n - i], rim[w + i], w);
            if (row.empty())
                return Reject();
        }
        for (int j = 1; j < w; ++j)
            if (!Join(mesh, plan, previous[j], row[j]))
                return Reject();
        previous = std::move(row);
    }
    return plan;
}

// Walk selected boundary edges in their natural winding. Reverse the second
// chain so the faces on either side of the seam have opposite winding.
// Paired vertex by vertex in @p a and @p b, or a refusal.
ModelRefusal StitchRuns(const Mesh& mesh, const ElementSet& set, std::vector<u32>& a, std::vector<u32>& b) {
    const auto& t = mesh.topology();
    std::map<u32, u32> next;
    std::set<u32> incoming;
    for (auto e : set.edges) {
        auto h = t.halfedge(EdgeId(e), 0);
        if (!t.isBoundary(h))
            h = t.opposite(h);
        if (!t.isBoundary(h))
            return ModelRefusal::EmptySelection;
        next[t.from(h).value()] = t.to(h).value();
        incoming.insert(t.to(h).value());
    }
    std::vector<std::vector<u32>> runs;
    bool closed = false;
    while (!next.empty()) {
        auto first = std::find_if(next.begin(), next.end(),
                                  [&](auto entry) { return !incoming.contains(entry.first); });
        bool cycle = first == next.end();
        if (runs.size() == 2 || (!runs.empty() && closed != cycle))
            return ModelRefusal::NotAdjacent;
        closed = cycle;
        u32 v = (cycle ? next.begin() : first)->first;
        auto& run = runs.emplace_back();
        while (next.contains(v)) {
            run.push_back(v);
            auto to = next.at(v);
            next.erase(v);
            v = to;
        }
        if (!cycle)
            run.push_back(v);
    }
    if (runs.size() != 2 || runs[0].size() != runs[1].size())
        return ModelRefusal::NotAdjacent;
    a = std::move(runs[0]);
    b = std::move(runs[1]);
    std::reverse(b.begin(), b.end());
    auto pos = mesh.attributes.get<Vector3f>(names::kPosition, Domain::Vertex);
    if (closed) {
        float best = std::numeric_limits<float>::max();
        usize shift = 0;
        for (usize i = 0; i < b.size(); ++i) {
            float cost = 0;
            for (usize j = 0; j < a.size(); ++j)
                cost += (pos[a[j]] - pos[b[(i + j) % b.size()]]).length();
            if (cost < best) {
                best = cost;
                shift = i;
            }
        }
        std::rotate(b.begin(), b.begin() + shift, b.end());
    }
    return ModelRefusal::None;
}

ModelPlan Stitch(Mesh& mesh, const ElementSet& set, f32 meet) {
    std::vector<u32> a, b;
    if (auto why = StitchRuns(mesh, set, a, b); why != ModelRefusal::None)
        return Reject(why);
    auto pos = mesh.attributes.edit<Vector3f>(names::kPosition, Domain::Vertex);
    auto points = BuildPointTable(mesh);
    ElementSet vertices;
    for (usize i = 0; i < a.size(); ++i) {
        auto p = pos[a[i]], q = pos[b[i]];
        pos[a[i]] = pos[b[i]] = p + (q - p) * meet;
        vertices.vertices.push_back(a[i]);
        vertices.vertices.push_back(b[i]);
    }
    vertices.normalise();
    // Zero disables spatial matching. Match only the exact pairs placed above.
    auto plan = PlanWeld(mesh, points, vertices, std::numeric_limits<float>::min());
    if (!plan.refused() && plan.changed != a.size())
        return Reject(ModelRefusal::WouldPinch);
    return plan;
}

// Precompute the step once per instance, shared by the wire and the committed copies.
auto ArrayTransform(const ConstructionSettings& s, int i) {
    float angle = i * s.angle * element_detail::kDegrees;
    float c = std::cos(angle), sn = std::sin(angle);
    float scale = std::pow(s.scale, static_cast<float>(i));
    return [=](Vector3f p) {
        auto d = (p - s.pivot) * scale;
        return s.pivot + Vector3f{d.x * c - d.y * sn, d.x * sn + d.y * c, d.z} +
               s.offset * static_cast<float>(i);
    };
}

ModelPlan ArrayCopies(Mesh& mesh, const ElementSet& set, const ConstructionSettings& s) {
    ModelPlan result;
    int count = std::clamp(s.count, 2, 128);
    if (s.offset.length() == 0 && s.angle == 0 && s.scale == 1)
        return Reject(ModelRefusal::ZeroAmount);
    for (int i = 1; i < count; ++i) {
        auto copy = PlanDuplicate(mesh, set);
        if (copy.refused())
            return copy;
        auto pos = mesh.attributes.edit<Vector3f>(names::kPosition, Domain::Vertex);
        std::set<u32> ids;
        for (u32 f : copy.selection.faces)
            for (auto v : std::as_const(mesh).topology().fv(FaceId(f)))
                ids.insert(v.value());
        const auto transform = ArrayTransform(s, i);
        for (u32 v : ids) {
            pos[v] = transform(pos[v]);
            if (!std::isfinite(pos[v].length()))
                return Reject();
        }
        result.changed += copy.changed;
        for (auto f : copy.selection.faces) {
            result.selection.faces.push_back(f);
            result.changedFaces.push_back(f);
        }
        result.touchedEdges.insert(result.touchedEdges.end(), copy.touchedEdges.begin(),
                                   copy.touchedEdges.end());
    }
    return result;
}

/// Array's trim: the row, its original too, cut back to a plane and each cut
/// capped; what is left of the row and the caps are selected. A face tag
/// finds the row again after the cut renumbers it.
ModelPlan TrimRow(Mesh& mesh, const ElementSet& original, ModelPlan row, SliceParams trim) {
    static const std::string kRow = "flakes.array_row";
    ElementSet faces;
    {
        const auto tags = mesh.attributes.getOrCreate<u32>(kRow, Domain::Face, AttrType::U32);
        for (const std::vector<u32>* list : {&original.faces, static_cast<const std::vector<u32>*>(&row.selection.faces)})
            for (const u32 f : *list)
                if (f < tags.size() && tags[f] == 0) {
                    tags[f] = 1;
                    faces.faces.push_back(f);
                }
    }
    const auto untag = [&](ModelPlan plan) {
        mesh.attributes.remove(kRow, Domain::Face);
        return plan;
    };
    trim.mode = SliceMode::Remove;
    ModelPlan cut = PlanSlice(mesh, faces, trim);
    if (cut.refusal == ModelRefusal::NothingToSlice) {
        // The plane crosses none of it: the copies wholly past it go.
        const auto pos = mesh.attributes.get<const Vector3f>(names::kPosition, Domain::Vertex);
        const Vector3f normal = trim.normal.normalized();
        ElementSet gone;
        for (const u32 f : faces.faces) {
            f32 sum = 0;
            for (const VertexId v : std::as_const(mesh).topology().fv(FaceId(f)))
                sum += (pos[v.value()] - trim.origin).dot(normal);
            if (trim.keepPositive ? sum < 0 : sum > 0)
                gone.faces.push_back(f);
        }
        cut = gone.faces.empty() ? ModelPlan{} : PlanDelete(mesh, gone);
    }
    if (cut.refused())
        return untag(std::move(cut));
    ModelPlan caps;
    if (!cut.touchedEdges.empty())
        caps = element_detail::CapLoops(mesh, cut.touchedEdges, true);
    if (caps.refused())
        return untag(std::move(caps));
    row.changed += cut.changed + caps.changed;
    row.reshade.insert(row.reshade.end(), cut.reshade.begin(), cut.reshade.end());
    row.selection = {};
    row.changedFaces.clear();
    row.touchedEdges.clear();
    mesh.ensureConnectivity();
    const auto& t = std::as_const(mesh).topology();
    const auto tags = mesh.attributes.get<const u32>(kRow, Domain::Face);
    for (u32 f = 0; f < t.faceCount() && f < tags.size(); ++f)
        if (!t.isDeleted(FaceId(f)) && tags[f] != 0)
            row.selection.faces.push_back(f);
    row.selection.faces.insert(row.selection.faces.end(), caps.selection.faces.begin(), caps.selection.faces.end());
    row.selection.normalise();
    row.changedFaces = row.selection.faces;
    return untag(std::move(row));
}

Vector3f AreaVector(const Mesh& mesh, FaceId f) {
    auto pos = mesh.attributes.get<Vector3f>(names::kPosition, Domain::Vertex);
    const auto& t = mesh.topology();
    auto origin = pos[t.from(t.halfedge(f)).value()];
    Vector3f sum{0, 0, 0};
    for (auto h : t.fh(f))
        sum = sum + cross(pos[t.from(h).value()] - origin, pos[t.to(h).value()] - origin);
    return sum;
}

ModelPlan Bevel(Mesh& mesh, const ElementSet& set, const ConstructionSettings& s) {
    auto old = mesh.faceCount();
    auto plan = PlanInset(mesh, BuildPointTable(mesh), set, {.type = InsetType::ByPolygon});
    if (plan.refused())
        return plan;
    // No inset leaves walls straight up, as Extrude's, so only no height too refuses.
    const float inset = std::clamp(s.inset, 0.f, std::max(plan.amountMax, 0.f));
    if (s.inset < 0 || (inset == 0 && s.height == 0))
        return Reject(ModelRefusal::ZeroAmount);
    if (plan.motions.empty())
        return Reject();
    ApplyAmount(mesh, plan, inset);
    auto pos = mesh.attributes.edit<Vector3f>(names::kPosition, Domain::Vertex);
    for (auto f : plan.selection.faces) {
        auto normal = AreaVector(mesh, FaceId(f));
        if (normal.length() < 1e-10f)
            return Reject();
        auto delta = normal * (s.height / normal.length());
        for (auto v : std::as_const(mesh).topology().fv(FaceId(f)))
            pos[v.value()] = pos[v.value()] + delta;
    }
    if (s.autoUV)
        MapWalls(mesh, plan, old);
    return plan;
}
} // namespace

void SegmentBridge(wem::Mesh& mesh, wem::geom::ModelPlan& plan, const ConstructionSettings& s,
                   const wem::geom::BandRungs& rungs) {
    using namespace wem::geom;
    const auto& t = std::as_const(mesh).topology();
    const int parts = std::clamp(s.segments, 2, 64);
    auto band = plan.selection.faces;
    std::vector<Rail> rails;
    // Rails the taper leaves where they are.
    std::vector<bool> still;
    // An open band's own ends: where its sides meet, one point all the way; a
    // border edge that was there, a rail of the surface beside it.
    const auto end = [&](const std::array<u32, 2>& rung) {
        const VertexId a(rung[0]), b(rung[1]);
        if (a == b) {
            rails.emplace_back(parts + 1, a);
            still.push_back(true);
            return true;
        }
        const auto h = t.findHalfedge(a, b);
        if (!h.valid())
            return false;
        const auto old = [&](FaceId f) { return f.valid() && f.value() < band.front(); };
        still.push_back(old(t.face(h)) || old(t.face(t.opposite(h))));
        rails.push_back(DivideRail(mesh, plan, a, b, parts));
        return !rails.back().empty();
    };
    if (rungs.open && !end(rungs.start)) {
        plan = Reject();
        return;
    }
    // Successive faces share a rung even where unequal loops introduce triangles.
    for (usize i = 0; i + (rungs.open ? 1 : 0) < band.size(); ++i) {
        Rail rail;
        for (auto h : t.fh(FaceId(band[i]))) {
            if (t.face(t.opposite(h)) != FaceId(band[(i + 1) % band.size()]))
                continue;
            rail = DivideRail(mesh, plan, t.from(h), t.to(h), parts);
            break;
        }
        if (rail.empty()) {
            plan = Reject();
            return;
        }
        rails.push_back(std::move(rail));
        still.push_back(false);
    }
    if (rungs.open && !end(rungs.end)) {
        plan = Reject();
        return;
    }
    const auto pos = mesh.attributes.edit<Vector3f>(names::kPosition, Domain::Vertex);
    for (usize j = 1; j + 1 < rails.front().size(); ++j) {
        Vector3f center{0, 0, 0};
        for (auto& rail : rails)
            center = center + pos[rail[j].value()];
        center = center * (1.f / static_cast<float>(rails.size()));
        float u = static_cast<float>(j) / static_cast<float>(rails.front().size() - 1);
        for (usize i = 0; i < rails.size(); ++i) {
            auto v = rails[i][j];
            auto& p = pos[v.value()];
            if (!still[i])
                p = p + (p - center) * (4 * u * (1 - u) * s.taper);
            if (rungs.open && i + 1 == rails.size())
                break;
            if (!Join(mesh, plan, v, rails[(i + 1) % rails.size()][j])) {
                plan = Reject();
                return;
            }
        }
    }
}

ToolRefusal RunConstruction(const ElementScope& scope, MeshLevel level, Construction action,
                            const ConstructionSettings& s) {
    if (scope.pose && !scope.pose->Rest())
        return {.viewer = ViewerRefusal::Posed};
    return element_detail::PressOverSelection(
        scope, level, true, [&](wem::Mesh& mesh, const wem::geom::ElementSet& set) {
            if (action == Construction::Grid && level == MeshLevel::Border)
                return Grid(mesh, set, s);
            if (action == Construction::Stitch &&
                (level == MeshLevel::Edge || level == MeshLevel::Border))
                return Stitch(mesh, set, std::clamp(s.meet, 0.f, 1.f));
            if (action == Construction::Array && level == MeshLevel::Polygon) {
                ModelPlan row = ArrayCopies(mesh, set, s);
                if (row.refused() || !s.trim)
                    return row;
                return TrimRow(mesh, set, std::move(row), *s.trim);
            }
            if (action == Construction::Bevel && level == MeshLevel::Polygon)
                return Bevel(mesh, set, s);
            return Reject(wem::geom::ModelRefusal::EmptySelection);
        },
        // A row goes one way: the copies' would run into the source.
        action == Construction::Array ? element_detail::Twins::None : element_detail::Twins::AtSeam);
}

void MapWalls(wem::Mesh& mesh, const wem::geom::ModelPlan& plan, u32 oldFaces) {
    using namespace wem::geom;
    const auto& t = std::as_const(mesh).topology();
    if (t.faceCount() <= oldFaces || plan.refused())
        return;
    const auto name = names::uv(0);
    auto existing = mesh.attributes.get<Vector2f>(name, Domain::Halfedge);
    auto uv = mesh.attributes.getOrCreate<Vector2f>(name, Domain::Halfedge, AttrType::F32x2);
    if (uv.empty())
        return;
    auto pos = mesh.attributes.get<Vector3f>(names::kPosition, Domain::Vertex);
    if (existing.empty()) {
        auto vertex = mesh.attributes.get<Vector2f>(name, Domain::Vertex);
        if (!vertex.empty())
            for (u32 f = 0; f < oldFaces; ++f)
                for (auto h : t.fh(FaceId(f)))
                    uv[h.index()] = vertex[t.from(h).value()];
    }
    // Give each wall its own UV tile within the unit square.
    const auto side = static_cast<u32>(std::ceil(std::sqrt(t.faceCount() - oldFaces)));
    const float tile = 1.f / side;
    for (u32 f = oldFaces; f < t.faceCount(); ++f) {
        const auto corners = t.valence(FaceId(f));
        if (corners < 3)
            continue;
        auto h = t.halfedge(FaceId(f));
        if (corners != 4) {
            // A strip that slid round a concave corner: the wall laid flat on
            // its base edge, at one scale both ways.
            const auto from = pos[t.from(h).value()];
            const auto across = (pos[t.to(h).value()] - from).normalized();
            const auto up = ::whiteout::cross(AreaVector(mesh, FaceId(f)), across).normalized();
            Vector2f low{0, 0}, high{0, 0};
            for (auto c : t.fh(FaceId(f))) {
                const auto at = pos[t.from(c).value()] - from;
                const Vector2f flat{at.dot(across), at.dot(up)};
                uv[c.index()] = flat;
                low = {std::min(low.x, flat.x), std::min(low.y, flat.y)};
                high = {std::max(high.x, flat.x), std::max(high.y, flat.y)};
            }
            const float to = tile / std::max({high.x - low.x, high.y - low.y, 1e-12f});
            const float x = ((f - oldFaces) % side) * tile, y = ((f - oldFaces) / side) * tile;
            for (auto c : t.fh(FaceId(f))) {
                auto& at = uv[c.index()];
                at = {x + (at.x - low.x) * to, y + (at.y - low.y) * to};
            }
            continue;
        }
        auto length = [&](auto e) {
            return (pos[t.from(e).value()] - pos[t.to(e).value()]).length();
        };
        float w = length(h), height = length(t.next(h)), scale = std::max({w, height, 1e-12f});
        float x = ((f - oldFaces) % side) * tile, y = ((f - oldFaces) / side) * tile;
        float right = x + tile * w / scale, top = y + tile * height / scale;
        uv[h.index()] = {x, y};
        uv[t.next(h).index()] = {right, y};
        uv[t.next(t.next(h)).index()] = {right, top};
        uv[t.prev(h).index()] = {x, top};
    }
}

MeshIssues InspectMesh(const wem::Mesh& mesh) {
    using namespace wem::geom;
    MeshIssues out;
    const auto& t = mesh.topology();
    auto points = BuildPointTable(mesh);
    std::map<std::pair<u32, u32>, std::vector<u32>> edges;
    for (u32 e = 0; e < t.edgeCount(); ++e) {
        auto h = t.halfedge(EdgeId(e), 0);
        auto a = points.pointOf[t.from(h).value()], b = points.pointOf[t.to(h).value()];
        edges[std::minmax(a, b)].push_back(e);
    }
    for (auto& [key, group] : edges) {
        int uses = 0;
        for (auto e : group)
            uses += t.isBoundary(EdgeId(e)) ? 1 : 2;
        if (uses == 1)
            out.borders.push_back(group.front());
        if (uses > 2)
            out.nonManifold.insert(out.nonManifold.end(), group.begin(), group.end());
    }
    for (u32 v = 0; v < t.vertexCount(); ++v)
        if (!t.outgoing(VertexId(v)).valid())
            out.loose.push_back(v);
    std::set<std::vector<u32>> seen;
    for (u32 f = 0; f < t.faceCount(); ++f) {
        if (AreaVector(mesh, FaceId(f)).length() <= 1e-10f)
            out.degenerate.push_back(f);
        std::vector<u32> key;
        for (auto v : t.fv(FaceId(f)))
            key.push_back(points.pointOf[v.value()]);
        std::sort(key.begin(), key.end());
        if (!seen.insert(key).second)
            out.duplicates.push_back(f);
    }
    return out;
}
namespace {
bool Same(const ConstructionSettings& a, const ConstructionSettings& b) {
    return a.segments == b.segments && a.twist == b.twist && a.span == b.span && a.corner == b.corner &&
           a.count == b.count && a.taper == b.taper && a.height == b.height && a.inset == b.inset &&
           a.angle == b.angle && a.scale == b.scale && a.meet == b.meet && a.offset == b.offset &&
           a.pivot == b.pivot && a.autoUV == b.autoUV;
}

// The first selected mesh that holds a set at @p level, with its view.
const PreparedMesh* FirstSelected(const ElementScope& scope, MeshLevel level, u32& mesh, wem::geom::ElementSet& set) {
    for (auto m : SelectedMeshes(scope, level)) {
        auto* view = scope.views.Of(m);
        if (!view)
            continue;
        mesh = m;
        set = element_detail::SelectionSetOf(scope.session.ElementPicks(), m, level);
        return view;
    }
    return nullptr;
}
} // namespace

ConstructionSettings ConstructionOf(const ElementTools& tools, const Vector3f& pivot) {
    ConstructionSettings s;
    s.segments = static_cast<i32>(std::clamp<u32>(tools.bridgeSegments, 1, 64));
    s.twist = tools.bridgeTwist;
    s.taper = tools.bridgeTaper;
    s.span = static_cast<i32>(tools.gridSpan);
    s.corner = tools.gridOffset;
    s.meet = tools.stitchMeet;
    s.height = tools.bevelHeight;
    s.inset = tools.bevelOutline;
    s.count = static_cast<i32>(std::clamp<u32>(tools.arrayCount, 2, 128));
    s.offset = tools.arrayOffset;
    s.angle = tools.arrayRotation;
    s.scale = tools.arrayScale;
    s.pivot = pivot;
    s.autoUV = tools.mapWalls;
    return s;
}

bool StitchSides(const ElementScope& scope, MeshLevel level, Vector3f& first, Vector3f& second) {
    u32 mesh = 0;
    wem::geom::ElementSet set;
    auto* view = FirstSelected(scope, level, mesh, set);
    if (!view)
        return false;
    const auto& source = view->View(element_detail::ModelOf(scope.session), mesh);
    std::vector<u32> a, b;
    if (StitchRuns(source, set, a, b) != wem::geom::ModelRefusal::None)
        return false;
    auto pos = source.attributes.get<Vector3f>(wem::geom::names::kPosition, wem::geom::Domain::Vertex);
    first = second = Vector3f{0, 0, 0};
    for (usize i = 0; i < a.size(); ++i) {
        first = first + pos[a[i]];
        second = second + pos[b[i]];
    }
    first = first * (1.f / static_cast<float>(a.size()));
    second = second * (1.f / static_cast<float>(b.size()));
    return true;
}

u32 GridFillSpan(const ElementScope& scope, MeshLevel level) {
    u32 mesh = 0;
    wem::geom::ElementSet set;
    auto* view = level == MeshLevel::Border ? FirstSelected(scope, level, mesh, set) : nullptr;
    if (!view || set.edges.empty())
        return 0;
    const auto& source = view->View(element_detail::ModelOf(scope.session), mesh);
    const auto n = wem::geom::BorderLoop(source, view->points, wem::geom::EdgeId(set.edges.front())).edges.size();
    return n >= 4 && n % 2 == 0 ? static_cast<u32>(std::max<usize>(n / 4, 1)) : 0;
}

void ConstructionWire::Update(const ElementScope& scope, ConstructionPreview mode, const ConstructionSettings& s) {
    auto& session = scope.session;
    if (mode == ConstructionPreview::None || session.HasLive() ||
        (scope.pose && !scope.pose->Rest())) {
        shown = ConstructionPreview::None;
        lines.clear();
        return;
    }
    if (shown == mode && level == session.Level() && serial == session.SelectionSerial() &&
        revision == session.Revision() && std::ranges::equal(offered, scope.offered) && Same(settings, s))
        return;
    shown = mode;
    settings = s;
    offered.assign(scope.offered.begin(), scope.offered.end());
    revision = session.Revision();
    serial = session.SelectionSerial();
    level = session.Level();
    lines.clear();
    refusal = {};
    ++planned;
    const auto meshes = SelectedMeshes(scope, level);
    if (meshes.empty()) {
        refusal = {.model = wem::geom::ModelRefusal::EmptySelection};
        return;
    }
    if (mode == ConstructionPreview::Bridge && meshes.size() != 1) {
        refusal = {.model = wem::geom::ModelRefusal::DifferentMeshes};
        return;
    }
    const auto draw = [&](u32 m) {
        auto* view = scope.views.Of(m);
        if (!view)
            return true;
        auto set = element_detail::SelectionSetOf(session.ElementPicks(), m, level);
        const auto& source = view->View(element_detail::ModelOf(session), m);
        using namespace wem::geom;
        auto line = [&](Vector3f a, Vector3f b) {
            lines.push_back(a);
            lines.push_back(b);
            return lines.size() < 16000;
        };
        if (mode == ConstructionPreview::Array && level == MeshLevel::Polygon) {
            if (s.offset.length() == 0 && s.angle == 0 && s.scale == 1) {
                refusal = {.model = ModelRefusal::ZeroAmount};
                return false;
            }
            const auto& t = source.topology();
            auto pos = source.attributes.get<Vector3f>(names::kPosition, Domain::Vertex);
            std::set<u32> edges;
            for (auto f : set.faces)
                for (auto h : t.fh(FaceId(f)))
                    edges.insert(t.edge(h).value());
            for (int i = 1; i < s.count; ++i) {
                const auto transform = ArrayTransform(s, i);
                for (auto e : edges) {
                    auto h = t.halfedge(EdgeId(e), 0);
                    auto a = transform(pos[t.from(h).value()]);
                    auto b = transform(pos[t.to(h).value()]);
                    if (!std::isfinite(a.length()) || !std::isfinite(b.length()) || !line(a, b))
                        return false;
                }
            }
            return true;
        }
        if (mode == ConstructionPreview::Stitch) {
            // Each pair's way to where the two meet.
            std::vector<u32> a, b;
            if (auto why = StitchRuns(source, set, a, b); why != ModelRefusal::None) {
                refusal = {.model = why};
                return true;
            }
            auto pos = source.attributes.get<Vector3f>(names::kPosition, Domain::Vertex);
            const float meet = std::clamp(s.meet, 0.f, 1.f);
            for (usize i = 0; i < a.size(); ++i) {
                const auto p = pos[a[i]], q = pos[b[i]], at = p + (q - p) * meet;
                if (!line(p, at) || !line(q, at))
                    return false;
            }
            return true;
        }
        auto copy = source;
        ModelPlan plan;
        if (mode == ConstructionPreview::Bridge &&
            (level == MeshLevel::Edge || level == MeshLevel::Border || level == MeshLevel::Polygon)) {
            BridgeEnds ends;
            if (auto why = FindBridgeEnds(scope, level, m, ends); why.Refused()) {
                refusal = why;
                return true;
            }
            plan = BridgePlan(copy, level, ends, s);
        } else if (mode == ConstructionPreview::Grid && level == MeshLevel::Border)
            plan = Grid(copy, set, s);
        else if (mode == ConstructionPreview::Bevel && level == MeshLevel::Polygon)
            plan = Bevel(copy, set, s);
        else
            return true;
        if (plan.refused()) {
            refusal = {.model = plan.refusal};
            return true;
        }
        const auto& t = std::as_const(copy).topology();
        auto pos = copy.attributes.get<Vector3f>(names::kPosition, Domain::Vertex);
        std::set<u32> drawn;
        for (auto f : plan.changedFaces)
            for (auto h : t.fh(FaceId(f))) {
                if (!drawn.insert(t.edge(h).value()).second)
                    continue;
                if (!line(pos[t.from(h).value()], pos[t.to(h).value()]))
                    return false;
            }
        return true;
    };
    for (const u32 m : meshes) {
        const usize from = lines.size();
        const bool more = draw(m);
        // What Live Symmetry makes of them on its other sides.
        const wem::geom::SymmetryForm* form = SymmetryFormOf(session, m);
        const usize to = lines.size();
        for (u32 copy = 1; form && copy <= form->copies(); ++copy)
            for (usize i = from; i < to; ++i)
                lines.push_back(wem::geom::MirroredPlace(*form, copy, lines[i]));
        if (!more)
            return;
    }
}
} // namespace whiteout::flakes::edit
