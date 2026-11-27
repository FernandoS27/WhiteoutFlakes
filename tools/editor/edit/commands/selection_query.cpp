#include "edit/commands/selection_query.h"

#include "edit/commands/element_offer.h"

#include <whiteout/models/wem/geometry/select.h>

#include <algorithm>
#include <cmath>
#include <functional>

namespace whiteout::flakes::edit::commands {

namespace {

namespace geom = wem::geom;

constexpr u32 kMaxDepth = 16;

const char* NodeKindGroup(wem::NodeKind kind) {
    switch (kind) {
    case wem::NodeKind::Bone:
        return "bone";
    case wem::NodeKind::Helper:
        return "helper";
    case wem::NodeKind::Attachment:
        return "attachment";
    case wem::NodeKind::Light:
        return "light";
    case wem::NodeKind::Camera:
        return "camera";
    case wem::NodeKind::Event:
        return "event";
    case wem::NodeKind::CollisionShape:
        return "collision";
    case wem::NodeKind::Wc3FaceFx:
        return "facefx";
    case wem::NodeKind::Count:
        return "other";
    default:
        return static_cast<u8>(kind) >= static_cast<u8>(wem::NodeKind::ParticleEmitter) ? "emitter" : "other";
    }
}

const char* RoleName(wem::RigRole role) {
    static constexpr const char* kNames[] = {"none", "body", "spine", "neck",  "head", "clavicle", "upper", "lower",
                                             "hock", "end",  "toe",   "twist", "pad",  "prop",     "goal",  "pole",
                                             "digit"};
    const usize i = static_cast<usize>(role);
    return i < std::size(kNames) ? kNames[i] : "none";
}

/// Evaluates one clause over every item of a kind: @p leaf answers the
/// kind's own predicates, the combinators are shared.
template <class Leaf>
std::vector<u8> Evaluate(const json::Value& where, u32 count, Leaf& leaf, std::string& error, u32 depth) {
    std::vector<u8> out(count, 1);
    if (!error.empty())
        return out;
    if (depth > kMaxDepth) {
        error = "where nests deeper than " + std::to_string(kMaxDepth) + " levels";
        return out;
    }
    if (where.isNull())
        return out;
    if (!where.isObject()) {
        error = "where must be an object: {\"name\":\"L_*\"}, {\"all\":[...]}, ...";
        return out;
    }
    for (usize m = 0; m < where.size(); ++m) {
        const json::Member& member = where.memberAt(m);
        std::vector<u8> part(count, 0);
        if (member.key == "all" || member.key == "any") {
            const bool all = member.key == "all";
            if (!member.value.isArray()) {
                error = member.key + " must be a list of clauses";
                return out;
            }
            std::fill(part.begin(), part.end(), all ? 1 : 0);
            for (usize i = 0; i < member.value.size(); ++i) {
                const std::vector<u8> sub = Evaluate(member.value.at(i), count, leaf, error, depth + 1);
                for (u32 k = 0; k < count; ++k)
                    part[k] = all ? (part[k] & sub[k]) : (part[k] | sub[k]);
            }
        } else if (member.key == "not") {
            const std::vector<u8> sub = Evaluate(member.value, count, leaf, error, depth + 1);
            for (u32 k = 0; k < count; ++k)
                part[k] = sub[k] ? 0 : 1;
        } else if (!leaf(member.key, member.value, part, error)) {
            if (error.empty())
                error = "where: '" + member.key + "' is not a predicate here";
            return out;
        }
        // Several members of one object all have to hold.
        for (u32 k = 0; k < count; ++k)
            out[k] &= part[k];
    }
    return out;
}

/// `name` and `handles`, which every kind answers.
bool Common(const std::vector<std::string>& handles, HandleKind kind, const EditSession& session, const std::string& key,
            const json::Value& value, std::vector<u8>& part, std::string& error) {
    if (key == "name") {
        for (u32 i = 0; i < handles.size(); ++i)
            part[i] = GlobMatch(value.asString(), handles[i]) ? 1 : 0;
        return true;
    }
    if (key == "handles") {
        const json::Value list = value.isArray() ? value : [&] {
            json::Value one = json::Value::array();
            one.push(value);
            return one;
        }();
        for (usize i = 0; i < list.size(); ++i) {
            const HandleTable::Lookup found = session.Handles().Resolve(kind, list.at(i).asString());
            if (!found.Found()) {
                error = found.error;
                return true;
            }
            part[found.index] = 1;
        }
        return true;
    }
    return false;
}

std::vector<u32> Indices(const std::vector<u8>& mask) {
    std::vector<u32> out;
    for (u32 i = 0; i < mask.size(); ++i)
        if (mask[i])
            out.push_back(i);
    return out;
}

bool ReadVec(const json::Value* value, Vector3f& out) {
    if (!value || !value->isArray() || value->size() != 3)
        return false;
    out = Vector3f{value->at(0).asF32(), value->at(1).asF32(), value->at(2).asF32()};
    return true;
}

/// One mesh's view at one level, read once per query: every element's centre
/// and normal, what the predicates compare.
struct ElementSpace {
    const EditSession& session;
    const PreparedMesh& view;
    const wem::Mesh& mesh;
    MeshLevel level;
    u32 count = 0;
    std::vector<Vector3f> centre;
    std::vector<Vector3f> normal; ///< Area-weighted, not unit.
    std::vector<u8> eligible;     ///< A deleted face, an interior edge at the Border level: never chosen.

    ElementSpace(const EditSession& s, const PreparedMesh& v, u32 meshIndex, MeshLevel at)
        : session(s), view(v), mesh(v.View(s.Document().models[s.ModelIndex()], meshIndex)), level(at) {
        const ElementCast& cast = view.cast;
        const geom::Topology& topology = mesh.topology();
        const u32 vertices = static_cast<u32>(cast.positions.size());
        const u32 faces = topology.faceCount();
        std::vector<Vector3f> faceNormal(faces, Vector3f{0, 0, 0});
        std::vector<Vector3f> vertexNormal(vertices, Vector3f{0, 0, 0});
        for (u32 t = 0; t * 3 + 2 < cast.triangleVertex.size() && t < cast.triangleFace.size(); ++t) {
            const u32 a = cast.triangleVertex[t * 3], b = cast.triangleVertex[t * 3 + 1], c = cast.triangleVertex[t * 3 + 2];
            const Vector3f n = cross(cast.positions[b] - cast.positions[a], cast.positions[c] - cast.positions[a]);
            if (cast.triangleFace[t] < faces)
                faceNormal[cast.triangleFace[t]] = faceNormal[cast.triangleFace[t]] + n;
            for (const u32 corner : {a, b, c})
                vertexNormal[corner] = vertexNormal[corner] + n;
        }
        // A point's members share one normal: a seam or a hard edge splits the
        // vertex, never the surface's direction there.
        std::vector<Vector3f> pointNormal(view.points.pointCount, Vector3f{0, 0, 0});
        for (u32 v = 0; v < vertices; ++v)
            if (const u32 p = view.points.pointOfVertex(v); p < pointNormal.size())
                pointNormal[p] = pointNormal[p] + vertexNormal[v];
        switch (level) {
        case MeshLevel::Vertex:
            count = vertices;
            centre = cast.positions;
            normal.resize(count);
            eligible.assign(count, 1);
            for (u32 v = 0; v < vertices; ++v) {
                const u32 p = view.points.pointOfVertex(v);
                normal[v] = p < pointNormal.size() ? pointNormal[p] : vertexNormal[v];
            }
            break;
        case MeshLevel::Edge:
        case MeshLevel::Border:
            count = static_cast<u32>(cast.edgeVertex.size() / 2);
            centre.resize(count);
            normal.assign(count, Vector3f{0, 0, 0});
            eligible.assign(count, 1);
            for (u32 e = 0; e < count; ++e) {
                const Vector3f& p = cast.positions[cast.edgeVertex[e * 2]];
                const Vector3f& q = cast.positions[cast.edgeVertex[e * 2 + 1]];
                centre[e] = (p + q) * 0.5f;
                for (u32 side = 0; side < 2; ++side) {
                    const geom::FaceId f = topology.face(geom::Topology::halfedge(geom::EdgeId(e), side));
                    if (f.valid() && f.value() < faces)
                        normal[e] = normal[e] + faceNormal[f.value()];
                }
                if (level == MeshLevel::Border && (e >= cast.edgeBorder.size() || !cast.edgeBorder[e]))
                    eligible[e] = 0;
            }
            break;
        case MeshLevel::Polygon:
        case MeshLevel::Mesh:
            count = faces;
            centre.assign(count, Vector3f{0, 0, 0});
            normal = faceNormal;
            eligible.assign(count, 1);
            for (u32 f = 0; f < faces; ++f) {
                if (topology.isDeleted(geom::FaceId(f))) {
                    eligible[f] = 0;
                    continue;
                }
                u32 corners = 0;
                for (const geom::VertexId v : topology.fv(geom::FaceId(f))) {
                    centre[f] = centre[f] + cast.positions[v.value()];
                    ++corners;
                }
                if (corners)
                    centre[f] = centre[f] * (1.0f / static_cast<f32>(corners));
            }
            break;
        }
    }

    /// The vertices of element @p i.
    std::vector<u32> VerticesOf(u32 i) const {
        if (level == MeshLevel::Vertex)
            return {i};
        if (level == MeshLevel::Edge || level == MeshLevel::Border)
            return {view.cast.edgeVertex[i * 2], view.cast.edgeVertex[i * 2 + 1]};
        std::vector<u32> out;
        for (const geom::VertexId v : mesh.topology().fv(geom::FaceId(i)))
            out.push_back(v.value());
        return out;
    }
    /// The faces element @p i lies on.
    std::vector<u32> FacesOf(u32 i) const {
        const geom::Topology& topology = mesh.topology();
        std::vector<u32> out;
        if (level == MeshLevel::Polygon) {
            out.push_back(i);
        } else if (level == MeshLevel::Vertex) {
            for (const geom::FaceId f : topology.vf(geom::VertexId(i)))
                if (f.valid())
                    out.push_back(f.value());
        } else {
            for (u32 side = 0; side < 2; ++side) {
                const geom::FaceId f = topology.face(geom::Topology::halfedge(geom::EdgeId(i), side));
                if (f.valid())
                    out.push_back(f.value());
            }
        }
        return out;
    }
    /// The edge nearest @p at, among border edges at the Border level.
    u32 NearestEdge(const Vector3f& at) const {
        return NearestEdgeOf(view, at, level == MeshLevel::Border);
    }
    /// @p mask as the walkers' set, and their answer back as a mask.
    geom::ElementSet SetOf(const std::vector<u8>& mask) const {
        geom::ElementSet set;
        std::vector<u32>& list = level == MeshLevel::Vertex ? set.vertices
                                 : level == MeshLevel::Polygon ? set.faces
                                                               : set.edges;
        list = Indices(mask);
        return set;
    }
    std::vector<u8> MaskOf(const geom::ElementSet& set) const {
        const std::vector<u32>& list = level == MeshLevel::Vertex ? set.vertices
                                       : level == MeshLevel::Polygon ? set.faces
                                                                     : set.edges;
        std::vector<u8> mask(count, 0);
        for (const u32 i : list)
            if (i < count)
                mask[i] = 1;
        return mask;
    }
    /// Every member of a chosen vertex's point chosen with it.
    void WholePoints(std::vector<u8>& mask) const {
        if (level != MeshLevel::Vertex)
            return;
        std::vector<u8> points(view.points.pointCount, 0);
        for (u32 v = 0; v < count; ++v)
            if (mask[v])
                if (const u32 p = view.points.pointOfVertex(v); p < points.size())
                    points[p] = 1;
        for (u32 v = 0; v < count; ++v)
            if (const u32 p = view.points.pointOfVertex(v); p < points.size() && points[p])
                mask[v] = 1;
    }
};

const char* SideOf(f32 y, f32 tolerance) {
    return y > tolerance ? "left" : y < -tolerance ? "right" : "centre";
}

} // namespace

std::vector<u32> QueryNodes(const EditSession& session, const json::Value& where, std::string& error) {
    const wem::NodeTree* tree = session.Nodes();
    if (!tree)
        return {};
    const std::vector<std::string>& handles = session.Handles().Of(HandleKind::Node);
    auto leaf = [&](const std::string& key, const json::Value& value, std::vector<u8>& part, std::string& err) {
        if (Common(handles, HandleKind::Node, session, key, value, part, err))
            return true;
        const std::string& text = value.asString();
        for (u32 i = 0; i < tree->size(); ++i) {
            const wem::Node& node = tree->nodes[i];
            if (key == "kind")
                part[i] = text == NodeKindGroup(node.kind) ? 1 : 0;
            else if (key == "role")
                part[i] = text == RoleName(node.rig.role) ? 1 : 0;
            else if (key == "side")
                part[i] = text == (node.rig.side == wem::RigSide::Left    ? "left"
                                   : node.rig.side == wem::RigSide::Right ? "right"
                                                                          : "centre")
                              ? 1
                              : 0;
            else if (key == "limb")
                part[i] = text == (node.rig.limb == wem::RigLimb::Arm   ? "arm"
                                   : node.rig.limb == wem::RigLimb::Leg ? "leg"
                                                                        : "other")
                              ? 1
                              : 0;
            else
                return false;
        }
        return true;
    };
    std::vector<u8> mask = Evaluate(where, tree->size(), leaf, error, 0);
    for (u32 i = 0; i < tree->size(); ++i)
        if (tree->nodes[i].removed || session.PresenceOf(i) == wem::NodePresence::Absent)
            mask[i] = 0;
    return error.empty() ? Indices(mask) : std::vector<u32>{};
}

std::vector<u32> QueryMeshes(const EditSession& session, const json::Value& where, std::string& error) {
    const wem::Document& document = session.Document();
    if (session.ModelIndex() >= document.models.size())
        return {};
    const wem::Model& model = document.models[session.ModelIndex()];
    const std::vector<std::string>& handles = session.Handles().Of(HandleKind::Mesh);
    auto leaf = [&](const std::string& key, const json::Value& value, std::vector<u8>& part, std::string& err) {
        if (Common(handles, HandleKind::Mesh, session, key, value, part, err))
            return true;
        if (key != "material")
            return false;
        const HandleTable::Lookup slot = session.Handles().Resolve(HandleKind::Material, value.asString());
        if (!slot.Found()) {
            err = slot.error;
            return true;
        }
        for (u32 m = 0; m < model.meshes.size(); ++m)
            for (const wem::MeshSection& section : model.meshes[m].sections)
                part[m] |= section.materialSlot == slot.index ? 1 : 0;
        return true;
    };
    const std::vector<u8> mask = Evaluate(where, static_cast<u32>(model.meshes.size()), leaf, error, 0);
    return error.empty() ? Indices(mask) : std::vector<u32>{};
}

std::vector<u32> QueryElements(const EditSession& session, const PreparedMesh& view, u32 mesh, MeshLevel level,
                               const json::Value& where, std::string& error) {
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    if (level == MeshLevel::Mesh || !view.View(model, mesh).hasConnectivity()) {
        error = "elements are vertices, edges, borders or faces of a mesh with a built view";
        return {};
    }
    const ElementSpace space(session, view, mesh, level);
    const u32 count = space.count;
    const auto skin = [&](u32 vertex, u32 bone) {
        const wem::Mesh& m = space.mesh;
        if (m.skin.empty() || vertex >= m.skin.vertexCount())
            return 0.0f;
        for (const wem::geom::Influence& one : m.skin.forVertex(vertex))
            if (one.bone == bone)
                return one.weight;
        return 0.0f;
    };
    f32 extent = 0.0f;
    for (const Vector3f& p : view.cast.positions)
        extent = (std::max)(extent, (std::max)(std::abs(p.x), (std::max)(std::abs(p.y), std::abs(p.z))));
    const f32 tolerance = (std::max)(extent * 1e-4f, 1e-6f);

    std::function<bool(const std::string&, const json::Value&, std::vector<u8>&, std::string&)> leaf;
    const auto sub = [&](const json::Value& clause, std::string& err) {
        std::vector<u8> mask = Evaluate(clause, count, leaf, err, 1);
        for (u32 i = 0; i < count; ++i)
            mask[i] &= space.eligible[i];
        return mask;
    };
    leaf = [&](const std::string& key, const json::Value& value, std::vector<u8>& part, std::string& err) {
        if (key == "ids") {
            const json::Value list = value.isArray() ? value : [&] {
                json::Value one = json::Value::array();
                one.push(value);
                return one;
            }();
            for (usize i = 0; i < list.size(); ++i) {
                const u32 id = list.at(i).asU32(~0u);
                if (id >= count) {
                    err = "ids: " + std::to_string(id) + " is past this mesh's " + std::to_string(count) + " " +
                          (level == MeshLevel::Vertex ? "vertices" : level == MeshLevel::Polygon ? "faces" : "edges") +
                          "; query again for ids in the current numbering";
                    return true;
                }
                part[id] = 1;
            }
            space.WholePoints(part);
            return true;
        }
        if (key == "normal") {
            Vector3f dir;
            if (!ReadVec(value.find("dir"), dir) || dir.length() <= 0.0f) {
                err = "normal: {\"dir\":[x,y,z],\"within_deg\":20}";
                return true;
            }
            const f32 within = value.f32Of("within_deg", 20.0f) * 0.0174532925f;
            dir = dir.normalized();
            for (u32 i = 0; i < count; ++i) {
                const f32 len = space.normal[i].length();
                part[i] = len > 0.0f && std::acos(std::clamp(space.normal[i].dot(dir) / len, -1.0f, 1.0f)) <= within + 1e-5f;
            }
            return true;
        }
        if (key == "position") {
            const std::string& axis = value.stringOf("axis");
            const int a = axis == "x" ? 0 : axis == "y" ? 1 : axis == "z" ? 2 : -1;
            if (a < 0 || (!value.find("above") && !value.find("below"))) {
                err = "position: {\"axis\":\"x|y|z\",\"above\":v} or \"below\"";
                return true;
            }
            for (u32 i = 0; i < count; ++i) {
                const f32 c = a == 0 ? space.centre[i].x : a == 1 ? space.centre[i].y : space.centre[i].z;
                bool in = true;
                if (const json::Value* above = value.find("above"))
                    in = in && c >= above->asF32() - tolerance;
                if (const json::Value* below = value.find("below"))
                    in = in && c <= below->asF32() + tolerance;
                part[i] = in;
            }
            return true;
        }
        if (key == "in_box") {
            Vector3f lo, hi;
            if (!ReadVec(value.find("min"), lo) || !ReadVec(value.find("max"), hi)) {
                err = "in_box: {\"min\":[x,y,z],\"max\":[x,y,z]}";
                return true;
            }
            for (u32 i = 0; i < count; ++i) {
                const Vector3f& c = space.centre[i];
                part[i] = c.x >= lo.x - tolerance && c.y >= lo.y - tolerance && c.z >= lo.z - tolerance &&
                          c.x <= hi.x + tolerance && c.y <= hi.y + tolerance && c.z <= hi.z + tolerance;
            }
            return true;
        }
        if (key == "in_sphere") {
            Vector3f at;
            if (!ReadVec(value.find("center"), at) || !value.find("radius")) {
                err = "in_sphere: {\"center\":[x,y,z],\"radius\":r}";
                return true;
            }
            const f32 radius = value.f32Of("radius");
            for (u32 i = 0; i < count; ++i)
                part[i] = (space.centre[i] - at).length() <= radius + tolerance;
            return true;
        }
        if (key == "nearest") {
            Vector3f at;
            if (!ReadVec(value.find("point"), at)) {
                err = "nearest: {\"point\":[x,y,z],\"count\":1}";
                return true;
            }
            const u32 wanted = (std::max)(1u, value.u32Of("count", 1));
            // One face: the surface's own closest point, not the nearest centre,
            // which on a long face is far from where the point is.
            if (level == MeshLevel::Polygon && wanted == 1) {
                const geom::PointHit hit = view.cast.bvh.closestPoint(at);
                if (hit.hit() && hit.triangle < view.cast.triangleFace.size())
                    part[view.cast.triangleFace[hit.triangle]] = 1;
                return true;
            }
            // Ranked by point at the Vertex level, so a seam's twins count once.
            const auto first = [&](u32 v) {
                const u32 p = view.points.pointOfVertex(v);
                return p >= view.points.pointCount || view.points.membersOf(p).front() == v;
            };
            std::vector<u32> order;
            for (u32 i = 0; i < count; ++i)
                if (space.eligible[i] && (level != MeshLevel::Vertex || first(i)))
                    order.push_back(i);
            std::sort(order.begin(), order.end(), [&](u32 a, u32 b) {
                return (space.centre[a] - at).length_squared() < (space.centre[b] - at).length_squared();
            });
            for (u32 i = 0; i < order.size() && i < wanted; ++i)
                part[order[i]] = 1;
            space.WholePoints(part);
            return true;
        }
        if (key == "loop" || key == "ring") {
            Vector3f at;
            if (!ReadVec(value.find("near"), at)) {
                err = key + ": {\"near\":[x,y,z]}, the edge nearest the point";
                return true;
            }
            const u32 edge = space.NearestEdge(at);
            if (edge == wem::kInvalidIndex)
                return true;
            const geom::EdgeId id(edge);
            // Over the quads a triangulated mesh was cut from, as the keys walk it.
            const std::vector<u8> diagonals = geom::JoinDiagonals(space.mesh);
            geom::ElementSet walked;
            switch (level) {
            case MeshLevel::Border:
                walked = geom::BorderLoop(space.mesh, view.points, id);
                break;
            case MeshLevel::Polygon:
                walked = geom::FaceLoop(space.mesh, view.points, id, diagonals);
                break;
            default:
                walked = key == "loop" ? geom::EdgeLoop(space.mesh, view.points, id, diagonals)
                                       : geom::EdgeRing(space.mesh, view.points, id, diagonals);
                break;
            }
            if (level == MeshLevel::Vertex)
                for (const u32 e : walked.edges)
                    for (u32 side = 0; side < 2; ++side)
                        part[view.cast.edgeVertex[e * 2 + side]] = 1;
            else
                part = space.MaskOf(walked);
            space.WholePoints(part);
            return true;
        }
        if (key == "grow" || key == "shrink" || key == "connected") {
            const json::Value* of = key == "connected" ? &value : value.find("of");
            if (!of) {
                err = key + ": {\"by\":1,\"of\":{clause}}";
                return true;
            }
            std::vector<u8> mask = sub(*of, err);
            geom::ElementSet set = space.SetOf(mask);
            if (key == "connected") {
                set = geom::Linked(space.mesh, view.points, set, geom::LinkDelimit::None);
            } else {
                const u32 by = (std::min)(value.u32Of("by", 1), 64u);
                for (u32 i = 0; i < by; ++i)
                    set = key == "grow" ? geom::Grow(space.mesh, view.points, set)
                                        : geom::Shrink(space.mesh, view.points, set);
            }
            part = space.MaskOf(set);
            space.WholePoints(part);
            return true;
        }
        if (key == "material" || key == "section") {
            u32 wanted = 0;
            if (key == "material") {
                const HandleTable::Lookup slot = session.Handles().Resolve(HandleKind::Material, value.asString());
                if (!slot.Found()) {
                    err = slot.error;
                    return true;
                }
                wanted = slot.index;
            } else {
                wanted = value.asU32(~0u);
            }
            const std::span<const u32> sections = space.mesh.faceSections();
            for (u32 i = 0; i < count; ++i)
                for (const u32 f : space.FacesOf(i)) {
                    const u32 s = f < sections.size() ? sections[f] : 0u;
                    const u32 found = key == "section" ? s
                                      : s < space.mesh.sections.size() ? space.mesh.sections[s].materialSlot
                                                                       : wem::kInvalidIndex;
                    part[i] |= found == wanted ? 1 : 0;
                }
            return true;
        }
        if (key == "bone_weight") {
            const HandleTable::Lookup bone = session.Handles().Resolve(HandleKind::Node, value.stringOf("bone"));
            if (!bone.Found()) {
                err = bone.error;
                return true;
            }
            const f32 least = value.f32Of("min", 0.5f);
            // Every vertex of the element at least that much: a face of the arm
            // is one the arm holds everywhere.
            for (u32 i = 0; i < count; ++i) {
                bool all = true;
                for (const u32 v : space.VerticesOf(i))
                    all = all && skin(v, bone.index) >= least;
                part[i] = all;
            }
            return true;
        }
        if (key == "side") {
            const std::string& side = value.asString();
            if (side != "left" && side != "right" && side != "centre") {
                err = "side: left (+Y), right (-Y) or centre";
                return true;
            }
            for (u32 i = 0; i < count; ++i)
                part[i] = side == SideOf(space.centre[i].y, tolerance);
            return true;
        }
        if (key == "border") {
            const bool wanted = value.asBool(true);
            const geom::Topology& topology = space.mesh.topology();
            for (u32 i = 0; i < count; ++i) {
                bool on = false;
                if (level == MeshLevel::Vertex) {
                    on = topology.isBoundary(geom::VertexId(i));
                } else if (level == MeshLevel::Polygon) {
                    for (const geom::HalfedgeId h : topology.fh(geom::FaceId(i)))
                        on = on || topology.isBoundary(geom::Topology::edge(h));
                } else {
                    on = i < view.cast.edgeBorder.size() && view.cast.edgeBorder[i];
                }
                part[i] = on == wanted;
            }
            return true;
        }
        if (key == "selected") {
            const ElementSelection* picks = session.ElementPicks().Find(mesh);
            const bool wanted = value.asBool(true);
            for (u32 i = 0; i < count; ++i)
                part[i] = (picks && picks->At(level).Contains(i)) == wanted;
            return true;
        }
        return false;
    };
    std::vector<u8> mask = Evaluate(where, count, leaf, error, 0);
    for (u32 i = 0; i < count; ++i)
        mask[i] &= space.eligible[i];
    // The Border level selects whole loops, as its click does (MCP-1).
    if (level == MeshLevel::Border && error.empty()) {
        std::vector<u8> whole(count, 0);
        for (u32 i = 0; i < count; ++i)
            if (mask[i] && !whole[i] && space.mesh.hasConnectivity()) {
                whole[i] = 1;
                for (const u32 e : geom::BorderLoop(space.mesh, view.points, geom::EdgeId(i)).edges)
                    if (e < whole.size())
                        whole[e] = 1;
            }
        mask = std::move(whole);
    }
    return error.empty() ? Indices(mask) : std::vector<u32>{};
}

bool NamesElementIds(const json::Value& where) {
    if (where.isObject()) {
        for (usize i = 0; i < where.size(); ++i)
            if (where.memberAt(i).key == "ids" || NamesElementIds(where.memberAt(i).value))
                return true;
    } else if (where.isArray()) {
        for (usize i = 0; i < where.size(); ++i)
            if (NamesElementIds(where.at(i)))
                return true;
    }
    return false;
}

} // namespace whiteout::flakes::edit::commands
