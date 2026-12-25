#include "edit/effect_mesh_source.h"

#include "edit/edit_session.h"
#include "edit/geometry_edits.h"
#include "edit/node_edits.h"

#include <whiteout/models/wem/geometry/modelling.h>

#include <algorithm>
#include <cstring>

namespace whiteout::flakes::edit {

namespace geom = wem::geom;

namespace {

const geom::AttrLayer* ColourOf(const wem::Mesh& mesh) {
    return mesh.attributes.layer(geom::names::color(0), geom::Domain::Halfedge);
}

/// Each face's section, from the authoritative `section` layer.
u32 SectionOf(const wem::Mesh& mesh, u32 face) {
    const geom::AttrLayer* layer = mesh.attributes.layer(geom::names::kSection, geom::Domain::Face);
    if (!layer || (face + 1) * sizeof(u32) > layer->data.size())
        return 0;
    u32 section = 0;
    std::memcpy(&section, layer->data.data() + face * sizeof(u32), sizeof(u32));
    return section;
}

/// Each face's corners as the Halfedge domain numbers them -- its halfedge
/// and the vertex it leaves -- in the face's order, as `BuildRenderMesh` walks
/// them: from the mesh's connectivity, or a local build of it.
struct FaceWalk {
    std::vector<u32> start; ///< Into `corners`, one past the faces.
    std::vector<std::pair<u32, u32>> corners;
    u32 halfedges = 0;
};

FaceWalk WalkFaces(const wem::Mesh& mesh) {
    FaceWalk walk;
    geom::Topology local;
    const geom::Topology* topology = &local;
    if (mesh.hasConnectivity())
        topology = &mesh.topology();
    else if (!local.build(mesh.faceSet()).ok())
        return walk;
    walk.halfedges = topology->halfedgeCount();
    for (u32 f = 0; f < topology->faceCount(); ++f) {
        walk.start.push_back(static_cast<u32>(walk.corners.size()));
        if (topology->isDeleted(geom::FaceId(f)))
            continue;
        for (const geom::HalfedgeId h : topology->fh(geom::FaceId(f)))
            walk.corners.push_back({h.index(), topology->from(h).index()});
    }
    walk.start.push_back(static_cast<u32>(walk.corners.size()));
    return walk;
}

/// The meshes @p entries name, each once, in their order.
std::vector<u32> MeshesOf(const wem::Model& model, std::span<const u32> entries) {
    std::vector<u32> out;
    for (const u32 entry : entries)
        if (const u32 m = wem::Sc2ShapeSectionMesh(entry);
            m < model.meshes.size() && std::find(out.begin(), out.end(), m) == out.end())
            out.push_back(m);
    return out;
}

} // namespace

std::vector<SourceFace> SourceFaces(const wem::Model& model, std::span<const u32> entries) {
    std::vector<SourceFace> out;
    for (const u32 entry : entries) {
        const u32 m = wem::Sc2ShapeSectionMesh(entry), s = wem::Sc2ShapeSectionIndex(entry);
        if (m >= model.meshes.size())
            continue;
        const wem::Mesh& mesh = model.meshes[m];
        const FaceWalk walk = WalkFaces(mesh);
        for (u32 f = 0; f + 1 < walk.start.size(); ++f) {
            const u32 first = walk.start[f], count = walk.start[f + 1] - first;
            if (SectionOf(mesh, f) != s)
                continue;
            for (u32 k = 1; k + 1 < count; ++k) {
                SourceFace face;
                face.mesh = m;
                face.section = s;
                face.face = f;
                const u32 at[3] = {first, first + k, first + k + 1};
                for (int c = 0; c < 3; ++c) {
                    face.corner[c] = walk.corners[at[c]].first;
                    face.vertex[c] = walk.corners[at[c]].second;
                }
                out.push_back(face);
            }
        }
    }
    return out;
}

std::vector<Vector3f> PosedPositions(const wem::Mesh& mesh, std::span<const Matrix44f> skin) {
    const std::span<const Vector3f> rest = mesh.attributes.get<const Vector3f>(geom::names::kPosition, geom::Domain::Vertex);
    std::vector<Vector3f> out(rest.begin(), rest.end());
    if (skin.empty())
        return out;
    for (u32 v = 0; v < rest.size() && v < mesh.skin.vertexCount(); ++v) {
        Vector3f sum{0, 0, 0};
        f32 total = 0.0f;
        for (const geom::Influence& in : mesh.skin.forVertex(v))
            if (in.bone < skin.size()) {
                sum = sum + transform_point(rest[v], skin[in.bone]) * in.weight;
                total += in.weight;
            }
        if (total > 0.0f)
            out[v] = sum * (1.0f / total);
    }
    return out;
}

bool SourcesColoured(const wem::Model& model, std::span<const u32> entries) {
    for (const u32 m : MeshesOf(model, entries))
        if (!ColourOf(model.meshes[m]))
            return false;
    return true;
}

u8 CornerRed(const wem::Mesh& mesh, u32 corner) {
    const geom::AttrLayer* colour = ColourOf(mesh);
    if (!colour || (corner + 1) * 4 > colour->data.size())
        return 255;
    return colour->data[corner * 4];
}

std::vector<SpawnTriangle> SpawnTrianglesOf(const wem::Model& model, std::span<const SourceFace> faces,
                                            std::span<const std::vector<Vector3f>> posed) {
    std::vector<u32> entries;
    for (const SourceFace& face : faces)
        entries.push_back(wem::Sc2ShapeSection(face.mesh, face.section));
    const bool coloured = SourcesColoured(model, entries);
    std::vector<SpawnTriangle> out;
    out.reserve(faces.size());
    for (const SourceFace& face : faces) {
        const wem::Mesh& mesh = model.meshes[face.mesh];
        const std::span<const Vector3f> rest = mesh.attributes.get<const Vector3f>(geom::names::kPosition, geom::Domain::Vertex);
        const std::vector<Vector3f>* moved = face.mesh < posed.size() && !posed[face.mesh].empty() ? &posed[face.mesh] : nullptr;
        SpawnTriangle t;
        for (int c = 0; c < 3; ++c) {
            const u32 v = face.vertex[c];
            t.p[c] = moved && v < moved->size() ? (*moved)[v] : v < rest.size() ? rest[v] : Vector3f{};
            t.red[c] = coloured ? CornerRed(mesh, face.corner[c]) : u8{255};
        }
        out.push_back(t);
    }
    return out;
}

bool WhitenColour(wem::Mesh& mesh) {
    if (ColourOf(mesh))
        return false;
    // The whole domain, a boundary's halfedges as well as the faces'.
    const u32 corners = std::max(mesh.attributes.domainCount(geom::Domain::Halfedge), WalkFaces(mesh).halfedges);
    geom::AttrLayer& layer =
        mesh.attributes.create(geom::names::color(0), geom::Domain::Halfedge, geom::AttrType::U8x4);
    layer.data.assign(static_cast<usize>(corners) * 4, 255);
    return true;
}

std::vector<f32> VertexRed(const wem::Mesh& mesh) {
    const u32 vertices = mesh.faceSet().vertexCount;
    std::vector<f32> sum(vertices, 0.0f);
    std::vector<u32> count(vertices, 0);
    for (const auto& [halfedge, v] : WalkFaces(mesh).corners) {
        if (v >= sum.size())
            continue;
        sum[v] += CornerRed(mesh, halfedge);
        ++count[v];
    }
    for (u32 v = 0; v < sum.size(); ++v)
        sum[v] = count[v] ? sum[v] / static_cast<f32>(count[v]) : 255.0f;
    return sum;
}

void PaintRed(wem::Mesh& mesh, std::span<const u32> vertices, std::span<const f32> strength, WeightPaint mode,
              f32 value) {
    geom::AttrLayer* colour = mesh.attributes.layer(geom::names::color(0), geom::Domain::Halfedge);
    if (!colour)
        return;
    const u32 count = mesh.faceSet().vertexCount;
    const FaceWalk walk = WalkFaces(mesh);
    // Each painted vertex's strength, and for Smooth the mean of its neighbours.
    std::vector<f32> weight(count, 0.0f);
    for (usize i = 0; i < vertices.size() && i < strength.size(); ++i)
        if (vertices[i] < weight.size())
            weight[vertices[i]] = std::clamp(strength[i], 0.0f, 1.0f);
    std::vector<f32> target(count, value);
    if (mode == WeightPaint::Smooth) {
        const std::vector<f32> red = VertexRed(mesh);
        std::vector<f32> sum(count, 0.0f);
        std::vector<u32> seen(count, 0);
        for (u32 f = 0; f + 1 < walk.start.size(); ++f) {
            const u32 first = walk.start[f], valence = walk.start[f + 1] - first;
            for (u32 k = 0; k < valence; ++k) {
                const u32 v = walk.corners[first + k].second;
                const u32 next = walk.corners[first + (k + 1) % valence].second;
                const u32 prev = walk.corners[first + (k + valence - 1) % valence].second;
                if (v < sum.size() && next < red.size() && prev < red.size()) {
                    sum[v] += red[next] + red[prev];
                    seen[v] += 2;
                }
            }
        }
        for (u32 v = 0; v < target.size(); ++v)
            target[v] = seen[v] ? sum[v] / static_cast<f32>(seen[v]) : red[v];
    }
    for (const auto& [halfedge, v] : walk.corners) {
        if (v >= weight.size() || weight[v] <= 0.0f || (halfedge + 1) * 4 > colour->data.size())
            continue;
        const f32 was = colour->data[halfedge * 4];
        const f32 to = mode == WeightPaint::Add ? 255.0f : mode == WeightPaint::Subtract ? 0.0f : target[v];
        colour->data.set(halfedge * 4, static_cast<u8>(std::clamp(std::round(was + (to - was) * weight[v]), 0.0f, 255.0f)));
    }
}

WeightStroke::WeightStroke(EditSession& session, u32 node) : session_(session) {
    const wem::Model& model = session_.Document().models[session_.ModelIndex()];
    if (node < model.nodes.size())
        if (const auto* p = std::get_if<wem::Sc2ParticleEmitterPayload>(&model.nodes.nodes[node].payload))
            meshes_ = MeshesOf(model, p->shapeSections);
    for (const u32 m : meshes_)
        before_.push_back(std::make_shared<const wem::Mesh>(model.meshes[m]));
}

WeightStroke::~WeightStroke() = default;
WeightStroke::WeightStroke(WeightStroke&&) noexcept = default;

void WeightStroke::Dab(u32 mesh, std::span<const u32> vertices, std::span<const f32> strength, WeightPaint mode,
                       f32 value) {
    wem::Model& model = session_.Document().models[session_.ModelIndex()];
    // The view drops every source's red while one has none: the first dab
    // gives each a white stream, in this stroke's entry.
    if (!whitened_) {
        for (const u32 m : meshes_)
            WhitenColour(model.meshes[m]);
        whitened_ = true;
    }
    if (mesh < model.meshes.size())
        PaintRed(model.meshes[mesh], vertices, strength, mode, value);
    session_.MarkWritten();
}

void WeightStroke::Commit() {
    const wem::Model& model = session_.Document().models[session_.ModelIndex()];
    MeshGeometryEdit edit;
    edit.renumbers = false;
    for (usize i = 0; i < meshes_.size(); ++i)
        edit.changes.push_back({meshes_[i], before_[i], std::make_shared<const wem::Mesh>(model.meshes[meshes_[i]])});
    session_.Commit(std::move(edit));
}

void WeightStroke::Cancel() {
    wem::Model& model = session_.Document().models[session_.ModelIndex()];
    for (usize i = 0; i < meshes_.size(); ++i)
        model.meshes[meshes_[i]] = *before_[i];
    session_.MarkWritten();
}

std::optional<u32> PaintOnCopy(EditSession& session, u32 node, u32 entry) {
    wem::Model& model = session.Document().models[session.ModelIndex()];
    auto* p = node < model.nodes.size() ? std::get_if<wem::Sc2ParticleEmitterPayload>(&model.nodes.nodes[node].payload)
                                        : nullptr;
    const u32 m = wem::Sc2ShapeSectionMesh(entry), s = wem::Sc2ShapeSectionIndex(entry);
    if (!p || m >= model.meshes.size() || std::find(p->shapeSections.begin(), p->shapeSections.end(), entry) ==
                                              p->shapeSections.end())
        return std::nullopt;
    // The section's faces lifted into a mesh of their own, the source kept;
    // a section that is its whole mesh is the mesh copied.
    wem::Mesh work = model.meshes[m];
    geom::ElementSet faces;
    const geom::FaceSet& set = work.faceSet();
    for (u32 f = 0; f < set.faceCount(); ++f)
        if (SectionOf(work, f) == s)
            faces.faces.push_back(f);
    if (faces.faces.empty())
        return std::nullopt;
    wem::Mesh made;
    const geom::ModelPlan plan = geom::PlanDetach(work, faces, made, /*keep=*/true);
    if (plan.refusal == geom::ModelRefusal::AllFaces)
        made = model.meshes[m];
    else if (plan.refused())
        return std::nullopt;
    made.name = model.meshes[m].name + " weight";
    // Emitted from, never drawn: M3's batch bit.
    for (wem::MeshSection& section : made.sections)
        section.flags = section.flags | wem::SectionFlags::Hidden;

    // One step, inside a caller's when one is open.
    const bool group = !session.GroupOpen();
    if (group)
        session.BeginGroup("Paint on a copy");
    MeshGeometryEdit add;
    const u32 at = static_cast<u32>(model.meshes.size());
    model.meshes.push_back(std::move(made));
    add.changes.push_back({at, nullptr, std::make_shared<const wem::Mesh>(model.meshes.back())});
    session.Commit(std::move(add));
    wem::NodeTree& tree = *session.Nodes();
    NodeProps props = CaptureNodeProps(tree, node);
    const u32 copy = wem::Sc2ShapeSection(at, s);
    auto& par = std::get<wem::Sc2ParticleEmitterPayload>(props.payload);
    std::replace(par.shapeSections.begin(), par.shapeSections.end(), entry, copy);
    if (NodePropsEdit edit = SetNodeProps(tree, node, std::move(props)); !edit.empty())
        session.Commit(std::move(edit));
    if (group)
        session.EndGroup();
    return copy;
}

} // namespace whiteout::flakes::edit
