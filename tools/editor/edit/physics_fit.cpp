#include "edit/physics_fit.h"

#include "edit/physics_forces.h"

#include <whiteout/models/m3/physics_cook.h>
#include <whiteout/models/wem/anim/rests.h>
#include <whiteout/models/wem/geometry/attributes.h>
#include <whiteout/models/wem/geometry/fit.h>
#include <whiteout/models/wem/geometry/hull.h>
#include <whiteout/models/wem/physics/references.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <initializer_list>

namespace whiteout::flakes::edit::fit {

namespace geom = wem::geom;

Vector3f Origin(const Matrix44f& m) {
    return Vector3f{m.data[3][0], m.data[3][1], m.data[3][2]};
}

Vector3f Through(const Matrix44f& m, const Vector3f& p) {
    return Vector3f{p.x * m.data[0][0] + p.y * m.data[1][0] + p.z * m.data[2][0] + m.data[3][0],
                    p.x * m.data[0][1] + p.y * m.data[1][1] + p.z * m.data[2][1] + m.data[3][1],
                    p.x * m.data[0][2] + p.y * m.data[1][2] + p.z * m.data[2][2] + m.data[3][2]};
}

bool Live(const wem::NodeTree& tree, u32 node) {
    return node < tree.size() && !tree.nodes[node].removed;
}

Matrix44f NodeFrame(const wem::NodeTree& tree, u32 node) {
    return RestFrame(tree, node);
}

Vector3f TurnOf(const Matrix44f& m, const Vector3f& v) {
    return Through(m, v) - Origin(m);
}

Matrix44f FrameAlong(const Vector3f& origin, const Vector3f& along) {
    const f32 length = along.length();
    const Vector3f z = length > 1e-6f ? along * (1.0f / length) : Vector3f{0, 0, 1};
    const Vector3f helper = std::abs(z.z) < 0.9f ? Vector3f{0, 0, 1} : Vector3f{1, 0, 0};
    const Vector3f x = cross(helper, z).normalized();
    const Vector3f y = cross(z, x);
    Matrix44f frame = Matrix44f::identity();
    const std::array<Vector3f, 4> rows{x, y, z, origin};
    for (int r = 0; r < 4; ++r) {
        frame.data[r][0] = rows[r].x;
        frame.data[r][1] = rows[r].y;
        frame.data[r][2] = rows[r].z;
    }
    return frame;
}

f32 ScaleOf(const Matrix44f& frame) {
    f32 sum = 0.0f;
    for (int r = 0; r < 3; ++r)
        sum += Vector3f{frame.data[r][0], frame.data[r][1], frame.data[r][2]}.length();
    return sum > 1e-8f ? sum / 3.0f : 1.0f;
}

Vector3f PivotOf(const wem::NodeTree& tree, u32 node) {
    return Origin(NodeFrame(tree, node));
}

u32 DepthOf(const wem::NodeTree& tree, u32 node) {
    u32 depth = 0;
    for (u32 at = tree.nodes[node].parent; at < tree.size() && depth <= tree.size(); at = tree.nodes[at].parent)
        ++depth;
    return depth;
}

std::vector<u32> ParentsFirst(const wem::NodeTree& tree, std::vector<u32> nodes) {
    std::stable_sort(nodes.begin(), nodes.end(),
                     [&](u32 a, u32 b) { return DepthOf(tree, a) < DepthOf(tree, b); });
    return nodes;
}

std::optional<Vector3f> ChildOrigin(const wem::NodeTree& tree, u32 node) {
    const Vector3f at = PivotOf(tree, node);
    for (u32 child = 0; child < tree.size(); ++child) {
        if (!Live(tree, child) || tree.nodes[child].parent != node)
            continue;
        const Vector3f to = PivotOf(tree, child);
        if ((to - at).length() > 1e-4f)
            return to;
    }
    return std::nullopt;
}

Vector3f PrincipalAxis(std::span<const Vector3f> points) {
    Vector3f mean{0, 0, 0};
    for (const Vector3f& p : points)
        mean = mean + p;
    mean = mean * (1.0f / static_cast<f32>(points.size()));
    std::array<f32, 9> c{};
    for (const Vector3f& p : points) {
        const std::array<f32, 3> d{p.x - mean.x, p.y - mean.y, p.z - mean.z};
        for (int i = 0; i < 3; ++i)
            for (int j = 0; j < 3; ++j)
                c[i * 3 + j] += d[i] * d[j];
    }
    Vector3f axis{1, 1, 1};
    for (int step = 0; step < 32; ++step) {
        const Vector3f next{c[0] * axis.x + c[1] * axis.y + c[2] * axis.z,
                            c[3] * axis.x + c[4] * axis.y + c[5] * axis.z,
                            c[6] * axis.x + c[7] * axis.y + c[8] * axis.z};
        if (next.length() < 1e-12f)
            return Vector3f{1, 0, 0};
        axis = next.normalized();
    }
    return axis;
}

Vector3f MeanOf(std::span<const Vector3f> points) {
    Vector3f mean{0, 0, 0};
    for (const Vector3f& p : points)
        mean = mean + p;
    return points.empty() ? mean : mean * (1.0f / static_cast<f32>(points.size()));
}

bool RagdollRole(wem::RigRole role) {
    switch (role) {
    case wem::RigRole::Body:
    case wem::RigRole::Spine:
    case wem::RigRole::Neck:
    case wem::RigRole::Head:
    case wem::RigRole::Clavicle:
    case wem::RigRole::Upper:
    case wem::RigRole::Lower:
    case wem::RigRole::Hock:
    case wem::RigRole::End:
        return true;
    default:
        return false;
    }
}

int ChainRank(wem::RigRole parent, wem::RigRole child) {
    using R = wem::RigRole;
    const auto rank = [child](std::initializer_list<R> order) {
        int k = 0;
        for (const R r : order) {
            if (r == child)
                return k;
            ++k;
        }
        return -1;
    };
    switch (parent) {
    case R::Body:
    case R::Spine:
        return rank({R::Spine, R::Neck, R::Head});
    case R::Neck:
        return rank({R::Neck, R::Head});
    case R::Clavicle:
        return rank({R::Upper});
    case R::Upper:
        return rank({R::Lower, R::Hock, R::End});
    case R::Lower:
        return rank({R::Hock, R::End});
    case R::Hock:
        return rank({R::End});
    default:
        return -1;
    }
}

namespace {

/// Per vertex of @p mesh, whether a face drawn at rest uses it; empty for all
/// of them. A section an `.m3` gates on a node whose visibility rests off
/// draws nothing until a clip shows it -- Jaina's swing trail, metres across,
/// on a bone of its own -- so it is no part of the figure a fit reads.
std::vector<u8> DrawnAtRest(const wem::Model& model, const wem::Mesh& mesh) {
    std::vector<u8> gated(mesh.sections.size(), 0);
    bool any = false;
    for (u32 s = 0; s < mesh.sections.size(); ++s) {
        const i64 gate = mesh.sections[s].native.value(wem::kSectionVisibilityNode, -1);
        if (gate >= 0 && gate != wem::kSectionAlwaysDrawn && gate < static_cast<i64>(model.nodes.size()) &&
            wem::VisibilityRest(model, static_cast<u32>(gate)) < 0.5f) {
            gated[s] = 1;
            any = true;
        }
    }
    if (!any)
        return {};
    const geom::FaceSet& faces = mesh.faceSet();
    const std::span<const u32> sections = mesh.faceSections();
    std::vector<u8> drawn(faces.vertexCount, 0);
    std::size_t corner = 0;
    for (std::size_t f = 0; f < faces.faceValence.size(); ++f) {
        const u32 valence = faces.faceValence[f];
        if (f < sections.size() && (sections[f] >= gated.size() || gated[sections[f]] == 0))
            for (u32 c = 0; c < valence && corner + c < faces.cornerVertex.size(); ++c)
                if (const u32 v = faces.cornerVertex[corner + c]; v < drawn.size())
                    drawn[v] = 1;
        corner += valence;
    }
    return drawn;
}

} // namespace

std::vector<SkinPoint> SkinPoints(const wem::Model& model) {
    std::vector<SkinPoint> out;
    for (const wem::Mesh& mesh : model.meshes) {
        const std::span<const Vector3f> positions =
            mesh.attributes.get<Vector3f>(geom::names::kPosition, geom::Domain::Vertex);
        const u32 count = std::min<u32>(mesh.skin.vertexCount(), static_cast<u32>(positions.size()));
        const std::vector<u8> drawn = DrawnAtRest(model, mesh);
        for (u32 v = 0; v < count; ++v) {
            if (!drawn.empty() && (v >= drawn.size() || drawn[v] == 0))
                continue;
            const std::span<const geom::Influence> influences = mesh.skin.forVertex(v);
            if (!influences.empty() && influences.front().bone < model.nodes.size())
                out.push_back(SkinPoint{influences.front().bone, positions[v]});
        }
    }
    return out;
}

u32 LimbBoneOf(const wem::NodeTree& tree, u32 node) {
    const auto passenger = [&](u32 n) {
        const wem::Node& self = tree.nodes[n];
        if (self.rig.role == wem::RigRole::Twist || self.rig.role == wem::RigRole::Pad)
            return true;
        // A classic mesh piece: no role, nothing skinnable below it, under a
        // helper the rig names.
        if (self.rig.role != wem::RigRole::None || self.kind != wem::NodeKind::Bone || self.parent >= tree.size() ||
            tree.nodes[self.parent].kind != wem::NodeKind::Helper ||
            tree.nodes[self.parent].rig.role == wem::RigRole::None)
            return false;
        for (u32 c = 0; c < tree.size(); ++c)
            if (tree.nodes[c].parent == n && tree.nodes[c].kind == wem::NodeKind::Bone)
                return false;
        return true;
    };
    if (node >= tree.size() || !passenger(node))
        return node;
    for (u32 at = tree.nodes[node].parent, guard = 0; at < tree.size() && guard <= tree.size();
         at = tree.nodes[at].parent, ++guard)
        if (!passenger(at))
            return at;
    return node;
}

std::vector<u32> LimbBones(const wem::Model& model) {
    const wem::NodeTree& tree = model.nodes;
    const u32 count = tree.size();
    std::vector<u32> limb(count);
    for (u32 n = 0; n < count; ++n)
        limb[n] = LimbBoneOf(tree, n);
    // Which nodes are some vertex's heaviest, and how many bones and helpers
    // each has under it (an attachment is no limb).
    std::vector<u8> moves(count, 0);
    for (const SkinPoint& point : SkinPoints(model))
        moves[point.bone] = 1;
    std::vector<u32> under(count, 0);
    for (const wem::Node& node : tree.nodes)
        if (!node.removed && node.parent < count &&
            (node.kind == wem::NodeKind::Bone || node.kind == wem::NodeKind::Helper))
            ++under[node.parent];
    for (u32 n = 0; n < count; ++n) {
        const wem::Node& self = tree.nodes[n];
        if (limb[n] != n || self.removed || self.kind != wem::NodeKind::Bone || self.rig.role != wem::RigRole::None ||
            self.parent >= count)
            continue;
        const u32 above = self.parent;
        if (tree.nodes[above].rig.role != wem::RigRole::None && moves[above] == 0 && under[above] == 1)
            limb[n] = limb[above];
    }
    return limb;
}

std::vector<Vector3f> BoneCloud(const wem::Model& model, u32 bone, f32 influence) {
    std::vector<Vector3f> out;
    if (bone >= model.nodes.size())
        return out;
    const std::vector<u32> limb = LimbBones(model);
    std::vector<u8> mine(model.nodes.size(), 0);
    for (u32 n = 0; n < model.nodes.size(); ++n)
        mine[n] = limb[n] == bone ? 1 : 0;
    for (const wem::Mesh& mesh : model.meshes) {
        const std::span<const Vector3f> positions =
            mesh.attributes.get<Vector3f>(geom::names::kPosition, geom::Domain::Vertex);
        const u32 count = std::min<u32>(mesh.skin.vertexCount(), static_cast<u32>(positions.size()));
        const std::vector<u8> drawn = DrawnAtRest(model, mesh);
        for (u32 v = 0; v < count; ++v) {
            if (!drawn.empty() && (v >= drawn.size() || drawn[v] == 0))
                continue;
            f32 share = 0.0f, total = 0.0f;
            for (const geom::Influence& weight : mesh.skin.forVertex(v)) {
                total += weight.weight;
                if (weight.bone < mine.size() && mine[weight.bone] != 0)
                    share += weight.weight;
            }
            if (total > 0.0f && share / total >= influence - 1e-4f)
                out.push_back(positions[v]);
        }
    }
    return out;
}

std::vector<u32> CloudSizes(const wem::Model& model, f32 influence) {
    const u32 count = model.nodes.size();
    const std::vector<u32> limb = LimbBones(model);
    std::vector<u32> out(count, 0);
    // Each vertex's share per limb, its few influences summed by limb.
    std::vector<std::pair<u32, f32>> shares;
    for (const wem::Mesh& mesh : model.meshes) {
        const std::span<const Vector3f> positions =
            mesh.attributes.get<Vector3f>(geom::names::kPosition, geom::Domain::Vertex);
        const u32 vertices = std::min<u32>(mesh.skin.vertexCount(), static_cast<u32>(positions.size()));
        const std::vector<u8> drawn = DrawnAtRest(model, mesh);
        for (u32 v = 0; v < vertices; ++v) {
            if (!drawn.empty() && (v >= drawn.size() || drawn[v] == 0))
                continue;
            shares.clear();
            f32 total = 0.0f;
            for (const geom::Influence& weight : mesh.skin.forVertex(v)) {
                total += weight.weight;
                if (weight.bone >= count)
                    continue;
                const u32 of = limb[weight.bone];
                const auto at = std::find_if(shares.begin(), shares.end(), [&](const auto& s) { return s.first == of; });
                if (at != shares.end())
                    at->second += weight.weight;
                else
                    shares.push_back({of, weight.weight});
            }
            if (total > 0.0f)
                for (const auto& [of, share] : shares)
                    out[of] += share / total >= influence - 1e-4f ? 1u : 0u;
        }
    }
    return out;
}

Figure::Figure(const wem::Model& source) : model(source), tree(source.nodes), skin(SkinPoints(source)) {
    const u32 count = tree.size();
    std::vector<u8> chain(count, 0);
    for (u32 node = 0; node < count; ++node)
        chain[node] = Live(tree, node) && RagdollRole(Role(node)) ? 1 : 0;
    // A vertex makes the first chain node at or above its bone a driver.
    std::vector<u8> drives(count, 0);
    for (const SkinPoint& point : skin)
        for (u32 at = point.bone, guard = 0; at < count && guard <= count; at = tree.nodes[at].parent, ++guard)
            if (chain[at] != 0) {
                drives[at] = 1;
                break;
            }
    // Deepest first, so a node knows whether any figure node hangs below it.
    std::vector<u32> order(count);
    for (u32 node = 0; node < count; ++node)
        order[node] = node;
    std::stable_sort(order.begin(), order.end(),
                     [&](u32 a, u32 b) { return DepthOf(tree, a) > DepthOf(tree, b); });
    std::vector<u8> holds(count, 0);
    figure.assign(count, 0);
    for (const u32 node : order) {
        figure[node] = chain[node] != 0 && (drives[node] != 0 || holds[node] != 0) ? 1 : 0;
        const u32 parent = tree.nodes[node].parent;
        if (parent < count && (figure[node] != 0 || holds[node] != 0))
            holds[parent] = 1;
    }
    above.assign(count, wem::kInvalidNode);
    Vector3f low{0, 0, 0}, high{0, 0, 0};
    bool first = true;
    for (u32 node = 0; node < count; ++node) {
        for (u32 at = tree.nodes[node].parent, guard = 0; at < count && guard <= count;
             at = tree.nodes[at].parent, ++guard)
            if (figure[at] != 0) {
                above[node] = at;
                break;
            }
        if (figure[node] == 0)
            continue;
        const Vector3f p = PivotOf(tree, node);
        low = first ? p : Vector3f{std::min(low.x, p.x), std::min(low.y, p.y), std::min(low.z, p.z)};
        high = first ? p : Vector3f{std::max(high.x, p.x), std::max(high.y, p.y), std::max(high.z, p.z)};
        first = false;
    }
    height = std::max({high.x - low.x, high.y - low.y, high.z - low.z, 1e-3f});
}

u32 Figure::ChainChild(u32 node) const {
    u32 best = wem::kInvalidNode;
    int bestRank = 0;
    for (u32 m = 0; m < tree.size(); ++m) {
        if (above[m] != node || figure[m] == 0)
            continue;
        const int rank = ChainRank(Role(node), Role(m));
        if (rank >= 0 && (best == wem::kInvalidNode || rank < bestRank)) {
            best = m;
            bestRank = rank;
        }
    }
    return best;
}

std::optional<Vector3f> Figure::Toward(u32 node) const {
    const u32 next = ChainChild(node);
    if (next != wem::kInvalidNode && (PivotOf(tree, next) - PivotOf(tree, node)).length() > 1e-4f)
        return PivotOf(tree, next);
    return ChildOrigin(tree, node);
}

Owners OwnersOf(const wem::NodeTree& tree, std::span<const u8> linked) {
    Owners owners;
    owners.link.assign(tree.size(), wem::kInvalidNode);
    owners.stray.assign(tree.size(), wem::kInvalidNode);
    for (u32 node = 0; node < tree.size(); ++node) {
        u32 last = node;
        for (u32 at = node, guard = 0; at < tree.size() && guard <= tree.size(); at = tree.nodes[at].parent, ++guard) {
            if (linked[at] != 0) {
                owners.link[node] = at;
                break;
            }
            last = at;
            if (tree.nodes[at].rig.role == wem::RigRole::Prop || tree.nodes[at].rig.role == wem::RigRole::Pad)
                break;
        }
        if (owners.link[node] == wem::kInvalidNode && tree.nodes[last].rig.role != wem::RigRole::Pad)
            owners.stray[node] = last;
    }
    return owners;
}

std::vector<std::vector<Vector3f>> CloudsOf(const Figure& figure, std::span<const u32> owner) {
    std::vector<std::vector<Vector3f>> clouds(figure.tree.size());
    for (const SkinPoint& point : figure.skin)
        if (owner[point.bone] < clouds.size())
            clouds[owner[point.bone]].push_back(point.at);
    return clouds;
}

std::vector<u8> Bodied(const wem::Model& model, std::span<const u32> more) {
    std::vector<u8> linked(model.nodes.size(), 0);
    for (const wem::PhysicsBody& body : model.physics.bodies)
        if (body.node < linked.size())
            linked[body.node] = 1;
    for (const u32 node : more)
        if (node < linked.size())
            linked[node] = 1;
    return linked;
}

Capsule FitCapsule(const Vector3f& origin, std::span<const Vector3f> cloud, std::optional<Vector3f> toward,
                   f32 tightness, f32 thickness, f32 unit) {
    Vector3f axis = toward ? *toward - origin : Vector3f{0, 0, 0};
    const f32 reach = axis.length();
    if (reach > 1e-4f) {
        axis = axis * (1.0f / reach);
    } else {
        axis = cloud.size() >= 2 ? PrincipalAxis(cloud) : Vector3f{1, 0, 0};
        // Away from the joint, as a bone points.
        if ((MeanOf(cloud) - origin).dot(axis) < 0.0f)
            axis = axis * -1.0f;
    }
    if (cloud.empty()) {
        const f32 length = reach > 1e-4f ? reach : unit;
        return Capsule{origin, origin + axis * length, std::max(length * 0.15f, 0.01f * unit)};
    }
    // The axis through the skin's middle, square to the bone.
    Vector3f offset{0, 0, 0};
    for (const Vector3f& p : cloud) {
        const Vector3f d = p - origin;
        offset = offset + (d - axis * d.dot(axis));
    }
    const Vector3f centre = origin + offset * (1.0f / static_cast<f32>(cloud.size()));
    const Vector3f helper = std::abs(axis.z) < 0.9f ? Vector3f{0, 0, 1} : Vector3f{1, 0, 0};
    const Vector3f u = cross(helper, axis).normalized(), v = cross(axis, u);
    f32 suu = 0.0f, suv = 0.0f, svv = 0.0f;
    for (const Vector3f& p : cloud) {
        const Vector3f d = p - centre;
        suu += d.dot(u) * d.dot(u);
        suv += d.dot(u) * d.dot(v);
        svv += d.dot(v) * d.dot(v);
    }
    const f32 mean = (suu + svv) * 0.5f;
    const f32 spread = std::sqrt((suu - svv) * (suu - svv) * 0.25f + suv * suv);
    const f32 thin = mean - spread;
    const Vector3f side = std::abs(suv) > 1e-12f ? (u * suv + v * (thin - suu)).normalized()
                          : suu < svv          ? u
                                               : v;
    const Vector3f wideSide = cross(axis, side);
    // Flat by how three quarters of it lie each way, which a few far points
    // (a hand beside a spine) do not decide.
    const auto quarterOf = [](std::vector<f32>& values) {
        const auto at = values.begin() + static_cast<std::ptrdiff_t>((values.size() * 3) / 4);
        std::nth_element(values.begin(), at, values.end());
        return *at;
    };
    std::vector<f32> thinWay, wideWay;
    for (const Vector3f& p : cloud) {
        thinWay.push_back(std::abs((p - centre).dot(side)));
        wideWay.push_back(std::abs((p - centre).dot(wideSide)));
    }
    std::optional<Vector3f> thinSide;
    if (quarterOf(wideWay) > 3.0f * quarterOf(thinWay))
        thinSide = side;
    f32 low = 0.0f, high = 0.0f;
    std::vector<f32> across;
    across.reserve(cloud.size());
    bool first = true;
    for (const Vector3f& p : cloud) {
        const Vector3f d = p - centre;
        const f32 t = d.dot(axis);
        low = first ? t : std::min(low, t);
        high = first ? t : std::max(high, t);
        first = false;
        across.push_back(thinSide ? std::abs(d.dot(*thinSide)) : (d - axis * t).length());
    }
    // At least a tenth as thick as it is long: a needle is no body a solver
    // can turn (a loincloth's flap, flat and long).
    // The tightness share of the cloud: three quarters by default, which is
    // `quarterOf`'s element to the bit.
    const auto shareOf = [tightness](std::vector<f32>& values) {
        const std::size_t at = std::min(values.size() - 1,
                                        static_cast<std::size_t>(static_cast<f64>(values.size()) * tightness));
        std::nth_element(values.begin(), values.begin() + static_cast<std::ptrdiff_t>(at), values.end());
        return values[at];
    };
    const f32 radius = std::max({shareOf(across) * thickness, 0.1f * (high - low), 0.01f * unit});
    if (high - low <= 2.0f * radius) {
        const Vector3f mid = centre + axis * ((low + high) * 0.5f);
        return Capsule{mid, mid, radius};
    }
    return Capsule{centre + axis * (low + radius), centre + axis * (high - radius), radius};
}

wem::PhysicsShape CapsuleShape(const wem::NodeTree& tree, u32 node, const Capsule& capsule) {
    const Matrix44f frame = NodeFrame(tree, node);
    const Matrix44f toNode = wem::AffineInverse(frame);
    wem::PhysicsShape shape;
    shape.kind = wem::PhysicsShapeKind::Capsule;
    shape.points = {Through(toNode, capsule.a), Through(toNode, capsule.b)};
    shape.radius = capsule.radius / ScaleOf(frame);
    // Rougher than the default, so a fallen figure stops sliding.
    shape.material.friction = 0.6f;
    return shape;
}

namespace {

/// The determinant of @p m's turn: how it scales a volume.
f32 Determinant(const Matrix44f& m) {
    const auto& d = m.data;
    return d[0][0] * (d[1][1] * d[2][2] - d[1][2] * d[2][1]) - d[0][1] * (d[1][0] * d[2][2] - d[1][2] * d[2][0]) +
           d[0][2] * (d[1][0] * d[2][1] - d[1][1] * d[2][0]);
}

f32 RowLength(const Matrix44f& m, int r) {
    return Vector3f{m.data[r][0], m.data[r][1], m.data[r][2]}.length();
}

/// The volume inside @p points' hull, by tetrahedra from its middle.
f32 HullVolume(std::span<const Vector3f> points) {
    std::vector<std::array<u32, 3>> triangles;
    if (!m3::HullTriangles(points, triangles))
        return 0.0f;
    const Vector3f middle = MeanOf(points);
    f32 volume = 0.0f;
    for (const std::array<u32, 3>& t : triangles)
        volume += (points[t[0]] - middle).dot(cross(points[t[1]] - middle, points[t[2]] - middle)) / 6.0f;
    return std::abs(volume);
}

/// A frame at @p origin whose rows are @p axes.
Matrix44f FrameOf(const Vector3f& origin, const std::array<Vector3f, 3>& axes) {
    Matrix44f frame = Matrix44f::identity();
    const std::array<Vector3f, 4> rows{axes[0], axes[1], axes[2], origin};
    for (int r = 0; r < 4; ++r) {
        frame.data[r][0] = rows[r].x;
        frame.data[r][1] = rows[r].y;
        frame.data[r][2] = rows[r].z;
    }
    return frame;
}

Matrix44f At(const Vector3f& origin) {
    return FrameOf(origin, {Vector3f{1, 0, 0}, Vector3f{0, 1, 0}, Vector3f{0, 0, 1}});
}

/// The way a fit runs: to @p toward, else the way the cloud spreads, away from
/// the joint -- `FitCapsule`'s axis.
Vector3f FitAxis(const Vector3f& origin, std::span<const Vector3f> cloud, std::optional<Vector3f> toward) {
    const Vector3f along = toward ? *toward - origin : Vector3f{0, 0, 0};
    if (along.length() > 1e-4f)
        return along.normalized();
    Vector3f axis = cloud.size() >= 2 ? PrincipalAxis(cloud) : Vector3f{1, 0, 0};
    if ((MeanOf(cloud) - origin).dot(axis) < 0.0f)
        axis = axis * -1.0f;
    return axis;
}

/// A shape of @p kind, rough enough that a fallen figure stops sliding.
wem::PhysicsShape Blank(wem::PhysicsShapeKind kind) {
    wem::PhysicsShape shape;
    shape.kind = kind;
    shape.material.friction = 0.6f;
    return shape;
}

/// Points over the surface of a shape of @p kind with @p half its half-size in
/// its own frame (a capsule's caps round), for a hull or a mesh made of it.
std::vector<Vector3f> SurfaceOf(wem::PhysicsShapeKind kind, const Vector3f& half) {
    std::vector<Vector3f> out;
    if (kind == wem::PhysicsShapeKind::Box) {
        for (u32 k = 0; k < 8; ++k)
            out.push_back(Vector3f{(k & 1) ? half.x : -half.x, (k & 2) ? half.y : -half.y, (k & 4) ? half.z : -half.z});
        return out;
    }
    // Rings round +Z: the flat ends of a cylinder, and a capsule's or a
    // sphere's round ones, each cap to its pole.
    const f32 r = std::max(half.x, half.y);
    const bool round = kind != wem::PhysicsShapeKind::Cylinder;
    const f32 straight = round ? std::max(half.z - r, 0.0f) : half.z;
    const auto ring = [&](f32 z, f32 radius) {
        for (u32 k = 0; k < 8; ++k) {
            const f32 a = 6.2831853f * static_cast<f32>(k) / 8.0f;
            out.push_back(Vector3f{radius * std::cos(a), radius * std::sin(a), z});
        }
    };
    ring(straight, r);
    ring(-straight, r);
    if (round) {
        for (const f32 side : {1.0f, -1.0f}) {
            ring(side * (straight + r * 0.7071f), r * 0.7071f);
            out.push_back(Vector3f{0, 0, side * (straight + r)});
        }
    }
    return out;
}

/// A hull, or a mesh, of @p points on @p node, centred on their middle.
wem::PhysicsShape HullShape(wem::PhysicsShapeKind kind, std::span<const Vector3f> points, u32 budget,
                            const Matrix44f& toNode, f32 thickness) {
    wem::PhysicsShape shape = Blank(kind);
    std::vector<Vector3f> kept = geom::HullWithin(points, kind == wem::PhysicsShapeKind::TriangleMesh
                                                              ? std::max<u32>(budget, 32)
                                                              : budget);
    const Vector3f middle = MeanOf(kept);
    for (Vector3f& p : kept)
        p = (p - middle) * thickness;
    shape.transform = At(middle) * toNode;
    if (kind == wem::PhysicsShapeKind::ConvexHull) {
        shape.points = std::move(kept);
        return shape;
    }
    std::vector<std::array<u32, 3>> triangles;
    if (m3::HullTriangles(kept, triangles)) {
        shape.vertices = kept;
        for (const std::array<u32, 3>& t : triangles)
            shape.triangles.insert(shape.triangles.end(), {t[0], t[1], t[2]});
    }
    return shape;
}

} // namespace

wem::PhysicsShape FitShape(wem::PhysicsShapeKind kind, const wem::NodeTree& tree, u32 node,
                           std::span<const Vector3f> cloud, std::optional<Vector3f> toward, const FitParams& params) {
    const Vector3f origin = PivotOf(tree, node);
    const Matrix44f toNode = wem::AffineInverse(NodeFrame(tree, node));
    const Capsule capsule = FitCapsule(origin, cloud, toward, params.tightness, params.thickness, params.unit);
    const Vector3f middle = (capsule.a + capsule.b) * 0.5f;
    switch (kind) {
    case wem::PhysicsShapeKind::Sphere: {
        wem::PhysicsShape shape = Blank(kind);
        shape.transform = At(middle) * toNode;
        if (cloud.empty()) {
            shape.radius = std::max((capsule.b - capsule.a).length() * 0.5f, capsule.radius);
            return shape;
        }
        std::vector<f32> reach;
        for (const Vector3f& p : cloud)
            reach.push_back((p - middle).length());
        const std::size_t at = std::min(reach.size() - 1,
                                        static_cast<std::size_t>(static_cast<f64>(reach.size()) * params.tightness));
        std::nth_element(reach.begin(), reach.begin() + static_cast<std::ptrdiff_t>(at), reach.end());
        shape.radius = std::max(reach[at] * params.thickness, 0.01f * params.unit);
        return shape;
    }
    case wem::PhysicsShapeKind::Box: {
        const Vector3f axis = FitAxis(origin, cloud, toward);
        wem::PhysicsShape shape = Blank(kind);
        if (cloud.size() < 4) {
            const f32 length = std::max((capsule.b - capsule.a).length(), 0.01f * params.unit);
            const Matrix44f frame = FrameAlong(middle, axis);
            shape.transform = frame * toNode;
            shape.halfExtents = Vector3f{capsule.radius, capsule.radius, length * 0.5f};
            return shape;
        }
        const geom::OrientedBox box = geom::FitOrientedBox(cloud, axis, params.tightness);
        shape.transform = FrameOf(box.centre, box.axes) * toNode;
        shape.halfExtents = Vector3f{box.halfExtents.x * params.thickness, box.halfExtents.y * params.thickness,
                                     box.halfExtents.z};
        return shape;
    }
    case wem::PhysicsShapeKind::Cylinder: {
        const Vector3f along = capsule.b - capsule.a;
        const Vector3f axis = along.length() > 1e-6f ? along.normalized() : FitAxis(origin, cloud, toward);
        wem::PhysicsShape shape = Blank(kind);
        shape.transform = FrameAlong(middle, axis) * toNode;
        shape.radius = capsule.radius;
        shape.length = along.length() + 2.0f * capsule.radius;
        return shape;
    }
    case wem::PhysicsShapeKind::ConvexHull:
    case wem::PhysicsShapeKind::TriangleMesh: {
        if (cloud.size() >= 4)
            return HullShape(kind, cloud, params.hullPoints, toNode, params.thickness);
        // No skin to wrap: the capsule's own surface.
        const wem::PhysicsShape round = CapsuleShape(tree, node, capsule);
        wem::PhysicsShape shape = ChangeShapeKind(round, kind, params.hullPoints);
        shape.material = Blank(kind).material;
        return shape;
    }
    default:
        return CapsuleShape(tree, node, capsule);
    }
}

std::pair<Matrix44f, Vector3f> ShapeFrame(const wem::PhysicsShape& shape) {
    switch (shape.kind) {
    case wem::PhysicsShapeKind::Capsule: {
        const auto [a, b] = wem::CapsuleEnds(shape);
        f32 length = 0.0f;
        const Matrix44f frame = wem::CapsuleFrame(a, b, length);
        return {frame, Vector3f{shape.radius, shape.radius, length * 0.5f + shape.radius}};
    }
    case wem::PhysicsShapeKind::Sphere:
        return {shape.transform, Vector3f{shape.radius, shape.radius, shape.radius}};
    case wem::PhysicsShapeKind::Cylinder:
        return {shape.transform, Vector3f{shape.radius, shape.radius, shape.length * 0.5f}};
    case wem::PhysicsShapeKind::Box:
        return {shape.transform, shape.halfExtents};
    default: {
        // A hull's or a mesh's own box, about its middle.
        const std::vector<Vector3f>& points =
            shape.kind == wem::PhysicsShapeKind::ConvexHull ? shape.points : shape.vertices;
        if (points.empty())
            return {shape.transform, Vector3f{0, 0, 0}};
        Vector3f low = points[0], high = points[0];
        for (const Vector3f& p : points) {
            low = Vector3f{std::min(low.x, p.x), std::min(low.y, p.y), std::min(low.z, p.z)};
            high = Vector3f{std::max(high.x, p.x), std::max(high.y, p.y), std::max(high.z, p.z)};
        }
        return {At((low + high) * 0.5f) * shape.transform, (high - low) * 0.5f};
    }
    }
}

wem::PhysicsShape ChangeShapeKind(const wem::PhysicsShape& shape, wem::PhysicsShapeKind kind, u32 hullPoints) {
    if (shape.kind == kind)
        return shape;
    const auto [frame, half] = ShapeFrame(shape);
    const bool round = shape.kind == wem::PhysicsShapeKind::Capsule || shape.kind == wem::PhysicsShapeKind::Cylinder;
    const f32 radius = round ? shape.radius : std::max(half.x, half.y);
    wem::PhysicsShape out;
    out.kind = kind;
    out.material = shape.material;
    out.gameFlags = shape.gameFlags;
    switch (kind) {
    case wem::PhysicsShapeKind::Sphere:
        out.transform = frame;
        out.radius = std::max({half.x, half.y, half.z});
        return out;
    case wem::PhysicsShapeKind::Box:
        out.transform = frame;
        out.halfExtents = half;
        return out;
    case wem::PhysicsShapeKind::Cylinder:
        out.transform = frame;
        out.radius = radius;
        out.length = 2.0f * half.z;
        return out;
    case wem::PhysicsShapeKind::Capsule: {
        // Stated by its ends, as every capsule this editor makes is.
        const f32 straight = std::max(half.z - radius, 0.0f);
        out.points = {Through(frame, Vector3f{0, 0, -straight}), Through(frame, Vector3f{0, 0, straight})};
        out.radius = radius;
        return out;
    }
    default: {
        // Over the old surface, in the old frame.
        std::vector<Vector3f> surface;
        if (shape.kind == wem::PhysicsShapeKind::ConvexHull || shape.kind == wem::PhysicsShapeKind::TriangleMesh) {
            const std::vector<Vector3f>& points =
                shape.kind == wem::PhysicsShapeKind::ConvexHull ? shape.points : shape.vertices;
            const Vector3f middle = Origin(frame * wem::AffineInverse(shape.transform));
            for (const Vector3f& p : points)
                surface.push_back(p - middle);
        } else {
            surface = SurfaceOf(shape.kind, half);
        }
        wem::PhysicsShape made = HullShape(kind, surface, hullPoints, frame, 1.0f);
        made.material = shape.material;
        made.gameFlags = shape.gameFlags;
        return made;
    }
    }
}

f32 MassOf(const wem::NodeTree& tree, const wem::PhysicsBody& body) {
    const Matrix44f node = NodeFrame(tree, body.node);
    const f32 scale = ScaleOf(node);
    f32 mass = 0.0f;
    for (const wem::PhysicsShape& shape : body.shapes) {
        const Matrix44f frame = shape.transform * node;
        const f32 density = shape.material.density;
        switch (shape.kind) {
        case wem::PhysicsShapeKind::Capsule: {
            const auto [a, b] = wem::CapsuleEnds(shape);
            const f32 r = shape.radius * scale, length = (b - a).length() * scale;
            mass += shape.material.density * 3.14159265f * r * r * (length + r * 4.0f / 3.0f);
            break;
        }
        case wem::PhysicsShapeKind::Sphere: {
            const f32 r = shape.radius * ScaleOf(frame);
            mass += density * 4.18879020f * r * r * r;
            break;
        }
        case wem::PhysicsShapeKind::Box:
            mass += density * 8.0f * shape.halfExtents.x * shape.halfExtents.y * shape.halfExtents.z *
                    std::abs(Determinant(frame));
            break;
        case wem::PhysicsShapeKind::Cylinder: {
            const f32 r = shape.radius * ScaleOf(frame);
            mass += density * 3.14159265f * r * r * shape.length * RowLength(frame, 2);
            break;
        }
        case wem::PhysicsShapeKind::ConvexHull:
            mass += density * HullVolume(shape.points) * std::abs(Determinant(frame));
            break;
        default:
            break;
        }
    }
    return mass;
}

f32 VolumeOf(const wem::NodeTree& tree, u32 node, const wem::PhysicsShape& shape) {
    const Matrix44f at = NodeFrame(tree, node);
    const Matrix44f frame = shape.transform * at;
    switch (shape.kind) {
    case wem::PhysicsShapeKind::Capsule: {
        const auto [a, b] = wem::CapsuleEnds(shape);
        const f32 r = shape.radius * ScaleOf(at), length = (b - a).length() * ScaleOf(at);
        return 3.14159265f * r * r * (length + r * 4.0f / 3.0f);
    }
    case wem::PhysicsShapeKind::Sphere: {
        const f32 r = shape.radius * ScaleOf(frame);
        return 4.18879020f * r * r * r;
    }
    case wem::PhysicsShapeKind::Box:
        return 8.0f * shape.halfExtents.x * shape.halfExtents.y * shape.halfExtents.z * std::abs(Determinant(frame));
    case wem::PhysicsShapeKind::Cylinder: {
        const f32 r = shape.radius * ScaleOf(frame);
        return 3.14159265f * r * r * shape.length * RowLength(frame, 2);
    }
    case wem::PhysicsShapeKind::ConvexHull:
        return HullVolume(shape.points) * std::abs(Determinant(frame));
    default:
        return 0.0f;
    }
}

bool ShapeContains(const wem::Model& model, const wem::PhysicsBody& body, u32 index, const Vector3f& point) {
    if (index >= body.shapes.size() || body.node >= model.nodes.size())
        return false;
    const wem::PhysicsShape& shape = body.shapes[index];
    const Matrix44f node = NodeFrame(model.nodes, body.node);
    const Vector3f local = Through(Matrix44f::inverse(shape.transform * node), point);
    switch (shape.kind) {
    case wem::PhysicsShapeKind::Capsule: {
        // Its ends are in the node's frame.
        const auto [a, b] = wem::CapsuleEnds(shape);
        const Vector3f p = Through(Matrix44f::inverse(node), point);
        const auto [on, at] = Closest(a, b, p, p);
        (void)at;
        return (p - on).length() <= shape.radius * 1.001f;
    }
    case wem::PhysicsShapeKind::Sphere:
        return local.length() <= shape.radius * 1.001f;
    case wem::PhysicsShapeKind::Cylinder:
        return std::hypot(local.x, local.y) <= shape.radius * 1.001f && std::abs(local.z) <= 0.5005f * shape.length;
    case wem::PhysicsShapeKind::Box:
        return std::abs(local.x) <= shape.halfExtents.x * 1.001f && std::abs(local.y) <= shape.halfExtents.y * 1.001f &&
               std::abs(local.z) <= shape.halfExtents.z * 1.001f;
    default: {
        const auto [frame, half] = ShapeFrame(shape);
        const Vector3f in = Through(Matrix44f::inverse(frame * node), point);
        return std::abs(in.x) <= half.x * 1.001f && std::abs(in.y) <= half.y * 1.001f && std::abs(in.z) <= half.z * 1.001f;
    }
    }
}

wem::PhysicsBody NewBody(wem::PhysicsSet& physics, u32 node, wem::PhysicsShape shape) {
    wem::PhysicsBody body;
    body.id = physics.allocateId();
    body.node = node;
    body.motion = wem::BodyMotion::Dynamic;
    body.shapes = {std::move(shape)};
    // A little drag, so a limb does not swing for as long as StarCraft II's.
    body.linearDamping = 0.05f;
    body.angularDamping = 0.3f;
    body.forceChannels = kNewBodyChannels;
    return body;
}

const wem::PhysicsBody* AncestorBody(const wem::Model& model, u32 node) {
    const wem::NodeTree& tree = model.nodes;
    for (u32 at = tree.nodes[node].parent; at < tree.size(); at = tree.nodes[at].parent)
        if (const wem::PhysicsBody* body = model.physics.firstBodyOn(at))
            return body;
    return nullptr;
}

bool Joined(const wem::PhysicsSet& physics, u32 a, u32 b) {
    return std::any_of(physics.joints.begin(), physics.joints.end(), [&](const wem::PhysicsJoint& joint) {
        return (joint.bodyA == a && joint.bodyB == b) || (joint.bodyA == b && joint.bodyB == a);
    });
}

void PlaceJoint(wem::PhysicsJoint& joint, const wem::NodeTree& tree, const Matrix44f& frame, u32 a, u32 b) {
    joint.frameA = frame * wem::AffineInverse(NodeFrame(tree, a));
    joint.frameB = frame * wem::AffineInverse(NodeFrame(tree, b));
}

Matrix44f FrameAbout(const Vector3f& origin, const Vector3f& z, const Vector3f& toward) {
    const Vector3f axis = z.length() > 1e-6f ? z.normalized() : Vector3f{0, 0, 1};
    Vector3f x = toward - axis * toward.dot(axis);
    if (x.length() < 1e-6f)
        return FrameAlong(origin, axis);
    x = x.normalized();
    const Vector3f y = cross(axis, x);
    Matrix44f frame = Matrix44f::identity();
    const std::array<Vector3f, 4> rows{x, y, axis, origin};
    for (int r = 0; r < 4; ++r) {
        frame.data[r][0] = rows[r].x;
        frame.data[r][1] = rows[r].y;
        frame.data[r][2] = rows[r].z;
    }
    return frame;
}

Vector3f AlongBody(const wem::Model& model, const wem::PhysicsBody& body) {
    if (!body.shapes.empty() && body.shapes.front().kind == wem::PhysicsShapeKind::Capsule) {
        const auto [a, b] = wem::CapsuleEnds(body.shapes.front());
        const Matrix44f frame = NodeFrame(model.nodes, body.node);
        const Vector3f along = Through(frame, b) - Through(frame, a);
        if (along.length() > 1e-4f)
            return along;
    }
    const Vector3f origin = PivotOf(model.nodes, body.node);
    const std::optional<Vector3f> child = ChildOrigin(model.nodes, body.node);
    return child ? *child - origin : Vector3f{0, 0, 1};
}

Vector3f BoneOut(const Figure& figure, const wem::PhysicsBody& parent, const wem::PhysicsBody& child) {
    const Vector3f at = PivotOf(figure.tree, child.node);
    const u32 next = figure.ChainChild(child.node);
    if (next != wem::kInvalidNode && (PivotOf(figure.tree, next) - at).length() > 1e-4f)
        return PivotOf(figure.tree, next) - at;
    Vector3f along = AlongBody(figure.model, child);
    if (along.dot(at - PivotOf(figure.tree, parent.node)) < 0.0f)
        along = along * -1.0f;
    return along;
}

Hinge HingeOf(const Figure& figure, u32 parentNode, u32 childNode, const Vector3f& out) {
    const wem::NodeTree& tree = figure.tree;
    const wem::Node& node = tree.nodes[childNode];
    Hinge hinge;
    if (node.skin.joint && node.skin.joint->motion == wem::JointMotion::Bend) {
        const wem::Joint& joint = *node.skin.joint;
        Vector3f axis = joint.axis == wem::JointAxis::X   ? Vector3f{1, 0, 0}
                        : joint.axis == wem::JointAxis::Y ? Vector3f{0, 1, 0}
                        : joint.axis == wem::JointAxis::Z ? Vector3f{0, 0, 1}
                                                          : out;
        if (joint.parentSpace && joint.axis != wem::JointAxis::Along && node.parent < tree.size())
            axis = TurnOf(NodeFrame(tree, node.parent), axis);
        hinge.axis = axis.length() > 1e-6f ? axis.normalized() : Vector3f{0, 0, 1};
        hinge.lower = joint.low * kDegree;
        hinge.upper = joint.high * kDegree;
        return hinge;
    }
    constexpr f32 kClosed = 150.0f * kDegree;
    if (const f32 bent = RestBend(figure, parentNode, childNode, out); bent > 0.0f) {
        // Turning about in x out carries the bone further from the one above.
        hinge.axis = cross(PivotOf(tree, childNode) - PivotOf(tree, parentNode), out).normalized();
        hinge.lower = -bent;
        hinge.upper = std::max(kClosed - bent, 10.0f * kDegree);
        return hinge;
    }
    const bool back = node.rig.limb == wem::RigLimb::Leg && node.rig.role == wem::RigRole::Lower;
    const Vector3f d = out.length() > 1e-8f ? out.normalized() : Vector3f{0, 0, -1};
    Vector3f swing = back ? Vector3f{-1, 0, 0} : Vector3f{1, 0, 0};
    swing = swing - d * swing.dot(d);
    if (swing.length() < 1e-4f)
        swing = Vector3f{0, 1, 0} - d * d.y;
    hinge.axis = cross(d, swing.normalized()).normalized();
    hinge.lower = -2.0f * kDegree;
    hinge.upper = kClosed;
    return hinge;
}

f32 RestBend(const Figure& figure, u32 parentNode, u32 childNode, const Vector3f& out) {
    const wem::NodeTree& tree = figure.tree;
    const wem::Node& node = tree.nodes[childNode];
    if (node.skin.joint && node.skin.joint->motion == wem::JointMotion::Bend)
        return 0.0f;
    const Vector3f in = PivotOf(tree, childNode) - PivotOf(tree, parentNode);
    const Vector3f bend = cross(in, out);
    const f32 sine = in.length() * out.length() > 1e-8f ? bend.length() / (in.length() * out.length()) : 0.0f;
    return sine > std::sin(8.0f * kDegree) ? std::atan2(bend.length(), in.dot(out)) : 0.0f;
}

std::pair<f32, f32> ConeTwistFor(wem::RigRole role, wem::RigLimb limb) {
    const bool leg = limb == wem::RigLimb::Leg;
    switch (role) {
    case wem::RigRole::Body:
    case wem::RigRole::Spine:
        return {25.0f * kDegree, 15.0f * kDegree};
    case wem::RigRole::Neck:
    case wem::RigRole::Head:
        return {40.0f * kDegree, 35.0f * kDegree};
    case wem::RigRole::Clavicle:
        return {15.0f * kDegree, 10.0f * kDegree};
    case wem::RigRole::Upper:
        return leg ? std::pair{55.0f * kDegree, 20.0f * kDegree} : std::pair{75.0f * kDegree, 35.0f * kDegree};
    case wem::RigRole::End:
        return leg ? std::pair{30.0f * kDegree, 10.0f * kDegree} : std::pair{40.0f * kDegree, 25.0f * kDegree};
    default:
        return {30.0f * kDegree, 20.0f * kDegree};
    }
}

void ShapeJoint(wem::PhysicsJoint& joint, const Figure& figure, const wem::PhysicsBody& parent,
                const wem::PhysicsBody& child, wem::JointKind kind, const Vector3f& at) {
    const wem::NodeTree& tree = figure.tree;
    const wem::Node& node = tree.nodes[child.node];
    const Vector3f out = BoneOut(figure, parent, child);
    joint.kind = kind;
    joint.lower = joint.upper = joint.cone = 0.0f;
    joint.limitEnabled = false;
    switch (kind) {
    case wem::JointKind::Revolute: {
        const Hinge hinge = HingeOf(figure, parent.node, child.node, out);
        PlaceJoint(joint, tree, FrameAbout(at, hinge.axis, out), parent.node, child.node);
        joint.limitEnabled = true;
        joint.lower = hinge.lower;
        joint.upper = hinge.upper;
        return;
    }
    case wem::JointKind::ConeTwist: {
        PlaceJoint(joint, tree, FrameAlong(at, out), parent.node, child.node);
        const auto [cone, twist] = ConeTwistFor(node.rig.role, node.rig.limb);
        joint.limitEnabled = true;
        joint.cone = cone;
        joint.lower = -twist;
        joint.upper = twist;
        return;
    }
    case wem::JointKind::Weld: {
        Matrix44f frame = Matrix44f::identity();
        frame.data[3][0] = at.x;
        frame.data[3][1] = at.y;
        frame.data[3][2] = at.z;
        PlaceJoint(joint, tree, frame, parent.node, child.node);
        return;
    }
    default:
        PlaceJoint(joint, tree, FrameAlong(at, out), parent.node, child.node);
        return;
    }
}

wem::JointKind KindFor(wem::RigRole role) {
    switch (role) {
    case wem::RigRole::Lower:
    case wem::RigRole::Hock:
        return wem::JointKind::Revolute;
    case wem::RigRole::Prop:
        return wem::JointKind::Weld;
    default:
        return wem::JointKind::ConeTwist;
    }
}

wem::PhysicsJoint JointFor(wem::PhysicsSet& physics, const Figure& figure, const wem::PhysicsBody& parent,
                           const wem::PhysicsBody& child) {
    wem::PhysicsJoint out;
    out.id = physics.allocateId();
    out.bodyA = parent.id;
    out.bodyB = child.id;
    ShapeJoint(out, figure, parent, child, KindFor(figure.Role(child.node)), PivotOf(figure.tree, child.node));
    return out;
}

Vector3f JointOrigin(const wem::Model& model, const wem::PhysicsJoint& joint) {
    const wem::PhysicsBody* a = model.physics.body(joint.bodyA);
    return a != nullptr ? Origin(joint.frameA * NodeFrame(model.nodes, a->node)) : Origin(joint.frameA);
}

/// The closest points of segments @p p0 - @p p1 and @p q0 - @p q1.
std::pair<Vector3f, Vector3f> Closest(const Vector3f& p0, const Vector3f& p1, const Vector3f& q0, const Vector3f& q1) {
    const Vector3f d1 = p1 - p0, d2 = q1 - q0, r = p0 - q0;
    const f32 a = d1.dot(d1), e = d2.dot(d2), f = d2.dot(r);
    f32 s = 0.0f, t = 0.0f;
    if (a <= 1e-12f && e <= 1e-12f)
        return {p0, q0};
    if (a <= 1e-12f) {
        t = std::clamp(f / e, 0.0f, 1.0f);
    } else {
        const f32 c = d1.dot(r);
        if (e <= 1e-12f) {
            s = std::clamp(-c / a, 0.0f, 1.0f);
        } else {
            const f32 b = d1.dot(d2), denom = a * e - b * b;
            s = denom > 1e-12f ? std::clamp((b * f - c * e) / denom, 0.0f, 1.0f) : 0.0f;
            t = (b * s + f) / e;
            if (t < 0.0f) {
                t = 0.0f;
                s = std::clamp(-c / a, 0.0f, 1.0f);
            } else if (t > 1.0f) {
                t = 1.0f;
                s = std::clamp((b - c) / a, 0.0f, 1.0f);
            }
        }
    }
    return {p0 + d1 * s, q0 + d2 * t};
}

/// A shape's axis in model space at rest: a capsule's two ends, else its
/// middle twice.
std::pair<Vector3f, Vector3f> AxisOf(const wem::Model& model, const wem::PhysicsBody& body) {
    const Matrix44f node = NodeFrame(model.nodes, body.node);
    if (body.shapes.empty())
        return {Origin(node), Origin(node)};
    const wem::PhysicsShape& shape = body.shapes.front();
    if (shape.kind == wem::PhysicsShapeKind::Capsule) {
        const auto [a, b] = wem::CapsuleEnds(shape);
        return {Through(node, a), Through(node, b)};
    }
    if (shape.kind == wem::PhysicsShapeKind::Cylinder) {
        const f32 half = shape.length * 0.5f;
        return {Through(shape.transform * node, Vector3f{0, 0, -half}), Through(shape.transform * node, Vector3f{0, 0, half})};
    }
    const Vector3f middle = Origin(ShapeFrame(shape).first * node);
    return {middle, middle};
}

/// *Pivot at contact* (R§13.6).
Vector3f ContactPoint(const wem::Model& model, const wem::PhysicsBody& a, const wem::PhysicsBody& b) {
    const auto [a0, a1] = AxisOf(model, a);
    const auto [b0, b1] = AxisOf(model, b);
    const auto [p, q] = Closest(a0, a1, b0, b1);
    return (p + q) * 0.5f;
}

} // namespace whiteout::flakes::edit::fit
