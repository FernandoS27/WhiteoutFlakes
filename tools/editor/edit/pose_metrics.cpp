#include "edit/pose_metrics.h"

#include "edit/physics_fit.h"

#include <whiteout/models/wem/rigging/limbs.h>
#include <whiteout/models/wem/skinning/deform.h>

#include <algorithm>
#include <cmath>

namespace whiteout::flakes::edit {

namespace {

namespace geom = ::whiteout::models::wem::geom;

constexpr f32 kDeg = 180.0f / 3.14159265358979f;

Vector3f OriginOf(const Matrix44f& m) {
    return Vector3f{m.data[3][0], m.data[3][1], m.data[3][2]};
}

/// @p v (a direction in the world) in the frame @p m stands in: row vectors,
/// so the inverse's linear rows.
Vector3f ToFrame(const Matrix44f& m, const Vector3f& v) {
    const Matrix44f inv = Matrix44f::inverse(m);
    return Vector3f{v.x * inv.data[0][0] + v.y * inv.data[1][0] + v.z * inv.data[2][0],
                    v.x * inv.data[0][1] + v.y * inv.data[1][1] + v.z * inv.data[2][1],
                    v.x * inv.data[0][2] + v.y * inv.data[1][2] + v.z * inv.data[2][2]};
}

Vector3f Row(const Matrix44f& m, int r) {
    return Vector3f{m.data[r][0], m.data[r][1], m.data[r][2]};
}

Vector3f Normalized(const Vector3f& v) {
    const f32 n = v.length();
    return n > 1e-12f ? v * (1.0f / n) : Vector3f{0, 0, 0};
}

/// @p v turned by @p angle (radians) about the unit @p axis (Rodrigues).
Vector3f TurnAbout(const Vector3f& v, const Vector3f& axis, f32 angle) {
    const f32 c = std::cos(angle), s = std::sin(angle);
    return v * c + ::whiteout::cross(axis, v) * s + axis * (axis.dot(v) * (1.0f - c));
}

f32 AngleBetween(const Vector3f& a, const Vector3f& b) {
    return std::atan2(::whiteout::cross(a, b).length(), a.dot(b));
}

/// The parent's frame, or the world's for a root.
Matrix44f ParentFrame(const wem::NodeTree& tree, const NodePose& pose, u32 node) {
    const u32 parent = tree.nodes[node].parent;
    return parent < pose.frame.size() ? pose.frame[parent] : Matrix44f::identity();
}

/// The squared distance from @p p to the triangle (Ericson's closest point).
f32 DistanceSquared(const Vector3f& p, const Triangle& t) {
    const Vector3f& a = t[0];
    const Vector3f& b = t[1];
    const Vector3f& c = t[2];
    const Vector3f ab = b - a, ac = c - a, ap = p - a;
    const f32 d1 = ab.dot(ap), d2 = ac.dot(ap);
    Vector3f closest;
    if (d1 <= 0 && d2 <= 0) {
        closest = a;
    } else {
        const Vector3f bp = p - b;
        const f32 d3 = ab.dot(bp), d4 = ac.dot(bp);
        const Vector3f cp = p - c;
        const f32 d5 = ab.dot(cp), d6 = ac.dot(cp);
        const f32 vc = d1 * d4 - d3 * d2, vb = d5 * d2 - d1 * d6, va = d3 * d6 - d5 * d4;
        if (d3 >= 0 && d4 <= d3)
            closest = b;
        else if (vc <= 0 && d1 >= 0 && d3 <= 0)
            closest = a + ab * (d1 / (d1 - d3));
        else if (d6 >= 0 && d5 <= d6)
            closest = c;
        else if (vb <= 0 && d2 >= 0 && d6 <= 0)
            closest = a + ac * (d2 / (d2 - d6));
        else if (va <= 0 && (d4 - d3) >= 0 && (d5 - d6) >= 0)
            closest = b + (c - b) * ((d4 - d3) / ((d4 - d3) + (d5 - d6)));
        else {
            const f32 denom = 1.0f / (va + vb + vc);
            closest = a + ab * (vb * denom) + ac * (vc * denom);
        }
    }
    const Vector3f d = p - closest;
    return d.dot(d);
}

/// Whether the ray from @p origin along @p dir crosses the triangle (Möller-Trumbore).
bool Crosses(const Vector3f& origin, const Vector3f& dir, const Triangle& t) {
    const Vector3f e1 = t[1] - t[0], e2 = t[2] - t[0];
    const Vector3f h = ::whiteout::cross(dir, e2);
    const f32 a = e1.dot(h);
    if (std::abs(a) < 1e-12f)
        return false;
    const f32 f = 1.0f / a;
    const Vector3f s = origin - t[0];
    const f32 u = f * s.dot(h);
    if (u < 0 || u > 1)
        return false;
    const Vector3f q = ::whiteout::cross(s, e1);
    const f32 v = f * dir.dot(q);
    if (v < 0 || u + v > 1)
        return false;
    return f * e2.dot(q) > 1e-6f;
}

bool BodyRole(wem::RigRole role) {
    return role == wem::RigRole::Body || role == wem::RigRole::Spine || role == wem::RigRole::Clavicle;
}

} // namespace

u32 BoneChild(const wem::Model& model, u32 node) {
    const wem::NodeTree& tree = model.nodes;
    if (node >= tree.size())
        return wem::kInvalidNode;
    if (wem::RigRole role = tree.nodes[node].rig.role; role != wem::RigRole::None) {
        const fit::Figure figure(model);
        const u32 chain = figure.ChainChild(node);
        if (chain < tree.size())
            return chain;
    }
    for (u32 n = 0; n < tree.size(); ++n)
        if (tree.nodes[n].parent == node && !tree.nodes[n].removed)
            return n;
    return wem::kInvalidNode;
}

std::optional<JointTurn> JointBendTwist(const wem::Model& model, const NodePose& rest, const NodePose& pose, u32 node,
                                        u32 child) {
    const wem::NodeTree& tree = model.nodes;
    if (child >= pose.frame.size() || node >= pose.frame.size())
        return std::nullopt;
    // The bone, and a direction across it the node carries, in the parent's frame.
    const auto bone = [&](const NodePose& p) {
        return Normalized(ToFrame(ParentFrame(tree, p, node), OriginOf(p.frame[child]) - OriginOf(p.frame[node])));
    };
    const Vector3f from = bone(rest);
    const Vector3f to = bone(pose);
    if (from.length() < 0.5f || to.length() < 0.5f)
        return std::nullopt;
    const auto across = [&](const NodePose& p, const Vector3f& along) {
        Vector3f r = Row(p.frame[node], 0);
        if (std::abs(Normalized(r).dot(Normalized(OriginOf(p.frame[child]) - OriginOf(p.frame[node])))) > 0.9f)
            r = Row(p.frame[node], 1);
        const Vector3f local = Normalized(ToFrame(ParentFrame(tree, p, node), r));
        return Normalized(local - along * local.dot(along));
    };
    JointTurn turn;
    const f32 bend = AngleBetween(from, to);
    turn.bendDeg = bend * kDeg;
    // The rest's cross direction carried by the swing, against today's.
    Vector3f swung = across(rest, from);
    const Vector3f axis = Normalized(::whiteout::cross(from, to));
    if (axis.length() > 0.5f)
        swung = TurnAbout(swung, axis, bend);
    const Vector3f now = across(pose, to);
    turn.twistDeg = std::atan2(to.dot(::whiteout::cross(swung, now)), swung.dot(now)) * kDeg;
    return turn;
}

std::optional<f32> LimbReach(const wem::NodeTree& tree, const NodePose& pose, u32 end) {
    const std::optional<wem::Limb> limb = wem::LimbOf(tree, end);
    if (!limb || limb->end != end || limb->upper >= pose.frame.size() || limb->lower >= pose.frame.size())
        return std::nullopt;
    const Vector3f upper = OriginOf(pose.frame[limb->upper]);
    const Vector3f lower = OriginOf(pose.frame[limb->lower]);
    const Vector3f at = OriginOf(pose.frame[end]);
    const f32 length = (lower - upper).length() + (at - lower).length();
    return length > 1e-6f ? std::optional<f32>((at - upper).length() / length) : std::nullopt;
}

namespace {

/// @p v's influences summing to one, as `GatherVertices` binds it: a rigid
/// section's vertex with no skin follows its node whole.
std::vector<geom::Influence> InfluencesOf(const wem::Mesh& mesh, u32 section, u32 v) {
    std::vector<geom::Influence> influences;
    f32 total = 0.0f;
    if (!mesh.skin.empty() && v < mesh.skin.vertexCount())
        for (const geom::Influence& influence : mesh.skin.forVertex(v))
            if (influence.weight > 0.0f) {
                influences.push_back(influence);
                total += influence.weight;
            }
    for (geom::Influence& influence : influences)
        influence.weight /= total;
    if (influences.empty() && section < mesh.sections.size() && mesh.sections[section].rigidNode)
        influences.push_back({*mesh.sections[section].rigidNode, 1.0f});
    return influences;
}

} // namespace

std::vector<Triangle> BodySurface(const wem::Model& model, const NodePose& pose) {
    std::vector<Triangle> surface;
    for (const wem::Mesh& mesh : model.meshes) {
        const auto positions = mesh.attributes.get<const Vector3f>(geom::names::kPosition, geom::Domain::Vertex);
        const auto sectionOf = mesh.faceSections();
        const geom::FaceSet& faces = mesh.faceSet();
        // Per section, how much of its skin goes to the body.
        std::vector<f32> body(mesh.sections.size(), 0.0f), all(mesh.sections.size(), 0.0f);
        std::vector<u8> posedYet(positions.size(), 0);
        std::vector<Vector3f> posed(positions.size());
        const auto at = [&](u32 section, u32 v) {
            if (!posedYet[v]) {
                posed[v] = wem::skinning::DeformPosition(positions[v], InfluencesOf(mesh, section, v), pose.skin);
                posedYet[v] = 1;
            }
            return posed[v];
        };
        usize cursor = 0;
        for (usize f = 0; f < faces.faceCount(); ++f) {
            const u32 section = f < sectionOf.size() ? sectionOf[f] : 0;
            for (u32 i = 0; i < faces.faceValence[f]; ++i)
                if (section < body.size())
                    for (const geom::Influence& influence : InfluencesOf(mesh, section, faces.cornerVertex[cursor + i])) {
                        all[section] += influence.weight;
                        if (influence.bone < model.nodes.size() && BodyRole(model.nodes.nodes[influence.bone].rig.role))
                            body[section] += influence.weight;
                    }
            cursor += faces.faceValence[f];
        }
        cursor = 0;
        for (usize f = 0; f < faces.faceCount(); ++f) {
            const u32 section = f < sectionOf.size() ? sectionOf[f] : 0;
            const u32 valence = faces.faceValence[f];
            if (section < body.size() && all[section] > 0.0f && body[section] >= 0.5f * all[section] && valence >= 3)
                for (u32 i = 1; i + 1 < valence; ++i) {
                    const u32 a = faces.cornerVertex[cursor], b = faces.cornerVertex[cursor + i],
                              c = faces.cornerVertex[cursor + i + 1];
                    if (a < positions.size() && b < positions.size() && c < positions.size())
                        surface.push_back({at(section, a), at(section, b), at(section, c)});
                }
            cursor += valence;
        }
    }
    return surface;
}

f32 SignedDistance(std::span<const Triangle> surface, const Vector3f& point) {
    if (surface.empty())
        return 0.0f;
    f32 nearest = 1e30f;
    u32 crossings = 0;
    // A direction no model's faces line up with.
    const Vector3f ray = Normalized(Vector3f{0.5773f, 0.5774f, 0.5772f});
    for (const Triangle& t : surface) {
        nearest = (std::min)(nearest, DistanceSquared(point, t));
        crossings += Crosses(point, ray, t) ? 1u : 0u;
    }
    const f32 distance = std::sqrt(nearest);
    return crossings % 2 == 1 ? -distance : distance;
}

BoneConventions ConventionsOf(const wem::Model& model, u32 node) {
    BoneConventions out;
    const wem::NodeTree& tree = model.nodes;
    if (node >= tree.size())
        return out;
    const auto point = [&](u32 n) {
        return tree.rig == wem::RigConvention::PivotRelative ? tree.nodes[n].pivot : tree.worldBind(n).translation;
    };
    const Quaternion rotation = tree.worldBind(node).rotation.normalized();
    const Quaternion back{-rotation.x, -rotation.y, -rotation.z, rotation.w};
    const auto own = [&](const Vector3f& v) {
        // v turned by the inverse of the node's rest rotation.
        const Vector3f u{back.x, back.y, back.z};
        return v + ::whiteout::cross(u, v) * (2.0f * back.w) + ::whiteout::cross(u, ::whiteout::cross(u, v)) * 2.0f;
    };
    const u32 child = BoneChild(model, node);
    if (child < tree.size()) {
        const Vector3f along = point(child) - point(node);
        out.length = along.length();
        if (out.length > 1e-6f)
            out.axis = Normalized(own(along));
    }
    // A weapon bone is often left unlabelled: it gets one too.
    if (tree.nodes[node].rig.role != wem::RigRole::Prop && tree.nodes[node].rig.role != wem::RigRole::None)
        return out;
    // The principal axis of what is skinned to it, by power iteration on the
    // spread, pointed toward its far end.
    std::vector<Vector3f> cloud;
    for (const wem::Mesh& mesh : model.meshes) {
        const auto positions = mesh.attributes.get<const Vector3f>(geom::names::kPosition, geom::Domain::Vertex);
        const auto sectionOf = mesh.faceSections();
        const geom::FaceSet& faces = mesh.faceSet();
        std::vector<u8> seen(positions.size(), 0);
        usize cursor = 0;
        for (usize f = 0; f < faces.faceCount(); ++f) {
            const u32 section = f < sectionOf.size() ? sectionOf[f] : 0;
            for (u32 i = 0; i < faces.faceValence[f]; ++i)
                if (const u32 v = faces.cornerVertex[cursor + i]; v < positions.size() && !seen[v]) {
                    seen[v] = 1;
                    for (const geom::Influence& influence : InfluencesOf(mesh, section, v))
                        if (influence.bone == node && influence.weight >= 0.5f)
                            cloud.push_back(own(positions[v] - point(node)));
                }
            cursor += faces.faceValence[f];
        }
    }
    if (cloud.size() < 2)
        return out;
    Vector3f mean{0, 0, 0};
    for (const Vector3f& p : cloud)
        mean = mean + p;
    mean = mean * (1.0f / static_cast<f32>(cloud.size()));
    f32 c[3][3] = {};
    for (const Vector3f& p : cloud) {
        const f32 d[3] = {p.x - mean.x, p.y - mean.y, p.z - mean.z};
        for (int r = 0; r < 3; ++r)
            for (int k = 0; k < 3; ++k)
                c[r][k] += d[r] * d[k];
    }
    Vector3f axis{1, 0.5f, 0.25f};
    for (int i = 0; i < 64; ++i)
        axis = Normalized(Vector3f{c[0][0] * axis.x + c[0][1] * axis.y + c[0][2] * axis.z,
                                   c[1][0] * axis.x + c[1][1] * axis.y + c[1][2] * axis.z,
                                   c[2][0] * axis.x + c[2][1] * axis.y + c[2][2] * axis.z});
    f32 far = 0.0f;
    for (const Vector3f& p : cloud)
        if (std::abs(p.dot(axis)) > std::abs(far))
            far = p.dot(axis);
    out.longAxis = far < 0.0f ? axis * -1.0f : axis;
    return out;
}

} // namespace whiteout::flakes::edit
