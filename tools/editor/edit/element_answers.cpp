// What the view and the commands ask of an element selection: its vertices, its
// frame and its points, each kept until the selection or the shape moves.

#include "edit/element_edits.h"

#include "edit/derived_value.h"
#include "edit/element_edits_shared.h"
#include "edit/element_selection.h"
#include "edit/element_view.h"
#include "edit/mesh_pose.h"

#include <whiteout/models/wem/converters.h>
#include <whiteout/models/wem/geometry/attributes.h>
#include <whiteout/models/wem/geometry/topology.h>
#include <whiteout/models/wem/model.h>

#include <algorithm>

namespace whiteout::flakes::edit {

namespace element_detail {

namespace {

/// What an answer about one mesh's selection is made from: the elements
/// themselves, and the shape they are of.
struct PartKey {
    u32 mesh = wem::kInvalidIndex;
    MeshLevel level = MeshLevel::Mesh;
    u64 shape = 0;          ///< `ElementCast::stamp`.
    std::vector<u32> items; ///< None at the Mesh level, which takes every vertex.

    bool operator==(const PartKey&) const = default;
};

PartKey KeyOf(const ElementScope& scope, u32 mesh, MeshLevel level) {
    PartKey key{.mesh = mesh, .level = level, .shape = scope.views.Of(mesh)->cast.stamp};
    if (const ElementSelection* picks = scope.session.ElementPicks().Find(mesh); picks && level != MeshLevel::Mesh)
        key.items = picks->At(level).Items();
    return key;
}

/// What the view and the commands ask of a selection over and over
/// (`EditSession::State`).
struct SelectionAnswers {
    /// Per mesh, `VerticesOf`.
    std::vector<DerivedValue<PartKey, std::vector<u32>>> vertices;
    /// `FrameOfSelection` on World and on Local axes.
    DerivedValue<std::vector<PartKey>, SelectionFrame> frame[2];
};

} // namespace

std::vector<u32> OnePerPoint(const skinning::PointTable& points, std::span<const u32> vertices) {
    std::vector<u32> out;
    out.reserve(vertices.size());
    std::vector<bool> seen(points.pointCount);
    for (const u32 v : vertices) {
        const u32 p = points.pointOfVertex(v);
        if (p >= seen.size() || seen[p])
            continue;
        seen[p] = true;
        out.push_back(v);
    }
    return out;
}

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
    auto& kept = scope.session.State<SelectionAnswers>().vertices;
    if (mesh >= kept.size())
        kept.resize(static_cast<usize>(mesh) + 1);
    return kept[mesh].Now(KeyOf(scope, mesh, level), [&] {
        ElementSelection copy;
        copy.At(level) = picks->At(level);
        ConvertElementSelection(copy, level, MeshLevel::Vertex, false, view->View(ModelOf(scope.session), mesh),
                                view->points);
        return copy.vertices.Items();
    });
}

} // namespace element_detail

using namespace element_detail;

namespace {

/// `FrameOfSelection` over @p meshes, worked out.
SelectionFrame MakeFrame(const ElementScope& scope, const std::vector<u32>& meshes, MeshLevel level, bool local) {
    SelectionFrame frame;
    // Kept for the radius: the centroid is not known until every mesh has been
    // walked, so the points it is measured from have to outlive the walk.
    std::vector<Vector3f> sampled;
    Vector3f sum{0, 0, 0};
    Vector3f normal{0, 0, 0};
    Vector3f longest{0, 0, 0};
    f32 longestLength = 0.0f;
    u32 points = 0;
    for (const u32 m : meshes) {
        const PreparedMesh& view = *scope.views.Of(m);
        const wem::Mesh& mesh = view.View(ModelOf(scope.session), m);
        const std::vector<u32> vertices = VerticesOf(scope, m, level);
        const std::vector<Vector3f>& at = view.cast.positions;
        for (const u32 v : OnePerPoint(view.points, vertices)) {
            if (v >= at.size())
                continue;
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
        // The longest edge with both ends selected, from its first halfedge's
        // end; of equal ones the lowest.
        std::vector<bool> chosen(topology.vertexCount());
        for (const u32 v : vertices)
            if (v < chosen.size())
                chosen[v] = true;
        u32 lowest = 0;
        for (const u32 a : vertices) {
            if (a >= topology.vertexCount() || topology.isDeleted(geom::VertexId(a)) ||
                !topology.outgoing(geom::VertexId(a)).valid())
                continue;
            for (const geom::HalfedgeId h : topology.voh(geom::VertexId(a))) {
                const geom::EdgeId e = geom::Topology::edge(h);
                const u32 b = topology.to(h).value();
                if (h != geom::Topology::halfedge(e, 0) || !chosen[b])
                    continue;
                const Vector3f d = at[b] - at[a];
                const f32 length = d.length();
                if (length > longestLength || (length == longestLength && e.value() < lowest)) {
                    longestLength = length;
                    longest = d;
                    lowest = e.value();
                }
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

} // namespace

SelectionFrame FrameOfSelection(const ElementScope& scope, MeshLevel level, bool local) {
    const std::vector<u32> meshes = MovedMeshes(scope, level);
    std::vector<PartKey> key;
    key.reserve(meshes.size());
    for (const u32 m : meshes)
        key.push_back(KeyOf(scope, m, level));
    return scope.session.State<SelectionAnswers>().frame[local ? 1 : 0].Now(
        key, [&] { return MakeFrame(scope, meshes, level, local); });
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

std::vector<Vector3f> SelectedPointPositions(const ElementScope& scope, MeshLevel level) {
    std::vector<Vector3f> out;
    for (const u32 m : SelectedMeshes(scope, level)) {
        const PreparedMesh& view = *scope.views.Of(m);
        for (const u32 v : OnePerPoint(view.points, VerticesOf(scope, m, level)))
            if (v < view.cast.positions.size())
                out.push_back(view.cast.positions[v]);
    }
    return out;
}

} // namespace whiteout::flakes::edit
