#include "edit/physics_edits.h"

#include <whiteout/models/wem/geometry/modelling.h>
#include <whiteout/models/wem/geometry/select.h>
#include <whiteout/models/wem/physics/references.h>
#include <whiteout/models/wem/reflect_bytes.h>
#include <whiteout/models/wem/rigging/record.h>
#include <whiteout/models/wem/skinning/setup.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <initializer_list>
#include <map>
#include <set>

namespace whiteout::flakes::edit {

namespace {

namespace geom = wem::geom;

Vector3f Origin(const Matrix44f& m) {
    return Vector3f{m.data[3][0], m.data[3][1], m.data[3][2]};
}

/// @p p through the row-vector matrix @p m.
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

/// @p v turned by @p m, its translation left out.
Vector3f TurnOf(const Matrix44f& m, const Vector3f& v) {
    return Through(m, v) - Origin(m);
}

/// A frame at @p origin whose +Z runs along @p along: the axis a cone-twist
/// twists about and a capsule lies along.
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

/// The mean of @p frame's row lengths: how much its node scales a radius.
f32 ScaleOf(const Matrix44f& frame) {
    f32 sum = 0.0f;
    for (int r = 0; r < 3; ++r)
        sum += Vector3f{frame.data[r][0], frame.data[r][1], frame.data[r][2]}.length();
    return sum > 1e-8f ? sum / 3.0f : 1.0f;
}

/// Where @p node stands at rest, model space.
Vector3f PivotOf(const wem::NodeTree& tree, u32 node) {
    return Origin(NodeFrame(tree, node));
}

/// How many parents stand above @p node.
u32 DepthOf(const wem::NodeTree& tree, u32 node) {
    u32 depth = 0;
    for (u32 at = tree.nodes[node].parent; at < tree.size() && depth <= tree.size(); at = tree.nodes[at].parent)
        ++depth;
    return depth;
}

/// @p nodes ordered parents first.
std::vector<u32> ParentsFirst(const wem::NodeTree& tree, std::vector<u32> nodes) {
    std::stable_sort(nodes.begin(), nodes.end(),
                     [&](u32 a, u32 b) { return DepthOf(tree, a) < DepthOf(tree, b); });
    return nodes;
}

/// @p node's first live child's origin, when it has one away from its own.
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

/// The direction @p points spread furthest along, by power iteration on their
/// scatter.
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

/// Whether a node of @p role is part of a ragdoll's chain. A clavicle is, but
/// folds into the chest (§9.1).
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

/// How well a node of @p child's role continues a chain at one of @p
/// parent's: 0 best, -1 not at all.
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

/// Each vertex's heaviest bone, with its model-space position.
struct SkinPoint {
    u32 bone = wem::kInvalidNode;
    Vector3f at{0, 0, 0};
};

std::vector<SkinPoint> SkinPoints(const wem::Model& model) {
    std::vector<SkinPoint> out;
    for (const wem::Mesh& mesh : model.meshes) {
        const std::span<const Vector3f> positions =
            mesh.attributes.get<Vector3f>(geom::names::kPosition, geom::Domain::Vertex);
        const u32 count = std::min<u32>(mesh.skin.vertexCount(), static_cast<u32>(positions.size()));
        for (u32 v = 0; v < count; ++v) {
            const std::span<const geom::Influence> influences = mesh.skin.forVertex(v);
            if (!influences.empty() && influences.front().bone < model.nodes.size())
                out.push_back(SkinPoint{influences.front().bone, positions[v]});
        }
    }
    return out;
}

/// The figure a model's rig describes (§9.1), worked out once per verb.
struct Figure {
    explicit Figure(const wem::Model& source);

    wem::RigRole Role(u32 node) const {
        return tree.nodes[node].rig.role;
    }
    /// The node that continues @p node's chain: the best-ranked figure node
    /// first met below it, twist bones and pads passed through.
    u32 ChainChild(u32 node) const;
    /// Where @p node's bone points to: its chain child, else its first child.
    std::optional<Vector3f> Toward(u32 node) const;

    const wem::Model& model;
    const wem::NodeTree& tree;
    std::vector<SkinPoint> skin;
    /// Per node, whether it is part of the figure: a chain role, and skin of
    /// its own or a figure node below. A marker the detector gave a limb's
    /// role (a knee reference, another game's physics bone) is not.
    std::vector<u8> figure;
    /// Per node, the nearest figure node above it, or `kInvalidNode`.
    std::vector<u32> above;
    /// The figure's largest extent: what a short link is short of.
    f32 height = 1.0f;
};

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

/// Per node, whose body its skin goes to (§9.1): the nearest node at or above
/// it that @p linked marks. A Prop met first, or no such node at all, leaves
/// the skin to `stray`: that Prop, or the root the walk reached. A Pad's is
/// no one's: a pauldron would make a ball of the chest.
struct Owners {
    std::vector<u32> link;
    std::vector<u32> stray;
};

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

/// Per node, the vertices whose heaviest bone @p owner hands to it.
std::vector<std::vector<Vector3f>> CloudsOf(const Figure& figure, std::span<const u32> owner) {
    std::vector<std::vector<Vector3f>> clouds(figure.tree.size());
    for (const SkinPoint& point : figure.skin)
        if (owner[point.bone] < clouds.size())
            clouds[owner[point.bone]].push_back(point.at);
    return clouds;
}

/// The nodes that carry a body, one byte each, and @p more beside them.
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

/// A capsule in model space: its two cap centres and its radius.
struct Capsule {
    Vector3f a;
    Vector3f b;
    f32 radius = 0.0f;
};

/// The capsule over @p cloud: along the bone from @p origin to @p toward, or
/// the way the cloud spreads, through the cloud's middle and as thick as
/// three quarters of it lies, so a pauldron or a plume does not blow it up. A
/// flat cloud -- a wing's membrane -- is as thick as its thin side, not as
/// wide as it spreads. With no cloud, the bone's length at three twentieths of
/// it thick.
Capsule FitCapsule(const Vector3f& origin, std::span<const Vector3f> cloud, std::optional<Vector3f> toward) {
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
        const f32 length = reach > 1e-4f ? reach : 1.0f;
        return Capsule{origin, origin + axis * length, std::max(length * 0.15f, 0.01f)};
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
    const f32 radius = std::max({quarterOf(across), 0.1f * (high - low), 0.01f});
    if (high - low <= 2.0f * radius) {
        const Vector3f mid = centre + axis * ((low + high) * 0.5f);
        return Capsule{mid, mid, radius};
    }
    return Capsule{centre + axis * (low + radius), centre + axis * (high - radius), radius};
}

/// @p capsule on @p node, stated by its ends in the node's frame.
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

/// @p body's mass at rest: its capsules' volumes by their density.
f32 MassOf(const wem::NodeTree& tree, const wem::PhysicsBody& body) {
    const f32 scale = ScaleOf(NodeFrame(tree, body.node));
    f32 mass = 0.0f;
    for (const wem::PhysicsShape& shape : body.shapes) {
        if (shape.kind != wem::PhysicsShapeKind::Capsule)
            continue;
        const auto [a, b] = wem::CapsuleEnds(shape);
        const f32 r = shape.radius * scale, length = (b - a).length() * scale;
        mass += shape.material.density * 3.14159265f * r * r * (length + r * 4.0f / 3.0f);
    }
    return mass;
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
    return body;
}

/// The body on the nearest ancestor of @p node that carries one.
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

/// @p frame restated in @p a's and @p b's node frames: the joint's two
/// frames, which meet at rest.
void PlaceJoint(wem::PhysicsJoint& joint, const wem::NodeTree& tree, const Matrix44f& frame, u32 a, u32 b) {
    joint.frameA = frame * wem::AffineInverse(NodeFrame(tree, a));
    joint.frameB = frame * wem::AffineInverse(NodeFrame(tree, b));
}

/// A frame at @p origin whose +Z is @p z and whose +X is @p toward made square
/// to it: a hinge's, with its angle 0 along the bone.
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

/// The way @p body's first capsule runs in model space, else @p node's bone.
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

/// Where @p child's bone runs from its joint: to its chain child, else along
/// its body, turned away from @p parent's.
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

constexpr f32 kDegree = 0.017453293f;

/// A hinge at @p child's joint: its axis and its range, radians from rest.
struct Hinge {
    Vector3f axis{0, 0, 1};
    f32 lower = 0.0f;
    f32 upper = 0.0f;
};

/// The hinge a knee or an elbow bends about (§9.1). A bone's skin joint names
/// it when it bends; else the rest pose's bend, which the animation bends
/// further; else a leg's lower bone swings back and an arm's forward (+X is
/// the figure's front). It opens as far as straight and closes to 150°.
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
    const Vector3f in = PivotOf(tree, childNode) - PivotOf(tree, parentNode);
    const Vector3f bend = cross(in, out);
    const f32 sine = in.length() * out.length() > 1e-8f ? bend.length() / (in.length() * out.length()) : 0.0f;
    if (sine > std::sin(8.0f * kDegree)) {
        // Turning about in x out carries the bone further from the one above.
        const f32 bent = std::atan2(bend.length(), in.dot(out));
        hinge.axis = bend.normalized();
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

/// A cone-twist's swing and twist for a joint whose child has @p role.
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

/// @p joint's kind, frame and range as the rig says a figure moves (§9.1),
/// at @p at (model space): a knee or an elbow a hinge, everything else a
/// cone-twist along the bone, a prop welded. Its id, bodies, friction and
/// motor stay.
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

/// The kind the rig gives the joint above a node of @p role.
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

/// A new joint hanging @p child from @p parent at the child's node, shaped as
/// the rig says.
wem::PhysicsJoint JointFor(wem::PhysicsSet& physics, const Figure& figure, const wem::PhysicsBody& parent,
                           const wem::PhysicsBody& child) {
    wem::PhysicsJoint out;
    out.id = physics.allocateId();
    out.bodyA = parent.id;
    out.bodyB = child.id;
    ShapeJoint(out, figure, parent, child, KindFor(figure.Role(child.node)), PivotOf(figure.tree, child.node));
    return out;
}

/// Where @p joint stands at rest, model space.
Vector3f JointOrigin(const wem::Model& model, const wem::PhysicsJoint& joint) {
    const wem::PhysicsBody* a = model.physics.body(joint.bodyA);
    return a != nullptr ? Origin(joint.frameA * NodeFrame(model.nodes, a->node)) : Origin(joint.frameA);
}

/// The vertices a face of @p section uses, one byte each.
std::vector<u8> SectionVertices(const wem::Mesh& mesh, u32 section) {
    const geom::FaceSet& faces = mesh.faceSet();
    const std::span<const u32> sections = mesh.faceSections();
    std::vector<u8> used(faces.vertexCount, 0);
    std::size_t corner = 0;
    for (std::size_t f = 0; f < faces.faceValence.size(); ++f) {
        for (u32 k = 0; k < faces.faceValence[f]; ++k)
            if (f < sections.size() && sections[f] == section)
                used[faces.cornerVertex[corner + k]] = 1;
        corner += faces.faceValence[f];
    }
    return used;
}

bool SameLayer(const std::optional<geom::AttrLayer>& a, const std::optional<geom::AttrLayer>& b) {
    if (a.has_value() != b.has_value())
        return false;
    return !a || (a->type == b->type && a->storage == b->storage && a->data == b->data);
}

/// The reflection across the plane square to @p axis.
Matrix44f Reflection(wem::skinning::MirrorAxis axis) {
    Matrix44f s = Matrix44f::identity();
    const int k = static_cast<int>(axis);
    s.data[k][k] = -1.0f;
    return s;
}

template <class Record>
Record* FindRecord(std::vector<Record>& records, u32 id) {
    const auto found =
        std::find_if(records.begin(), records.end(), [id](const Record& record) { return record.id == id; });
    return found == records.end() ? nullptr : &*found;
}

template <class Record>
PhysicsEdit SetRecord(wem::Document& document, u32 model, std::vector<Record> wem::PhysicsSet::*list,
                      const Record& value) {
    if (model >= document.models.size())
        return {};
    PhysicsState before = CapturePhysics(document, model);
    Record* record = FindRecord(document.models[model].physics.*list, value.id);
    if (record == nullptr)
        return {};
    *record = value;
    return FinishPhysics(document, model, std::move(before));
}

} // namespace

Matrix44f RestFrame(const wem::NodeTree& tree, u32 node) {
    if (node >= tree.size())
        return Matrix44f::identity();
    if (tree.rig != wem::RigConvention::PivotRelative)
        return wem::ToMatrix(tree.worldBind(node));
    Matrix44f frame = Matrix44f::identity();
    frame.data[3][0] = tree.nodes[node].pivot.x;
    frame.data[3][1] = tree.nodes[node].pivot.y;
    frame.data[3][2] = tree.nodes[node].pivot.z;
    return frame;
}

PhysicsState CapturePhysics(const wem::Document& document, u32 model, bool pins, bool meshes) {
    PhysicsState state;
    if (model >= document.models.size())
        return state;
    const wem::Model& owner = document.models[model];
    state.physics = owner.physics;
    state.channels = owner.animChannels;
    state.stages = owner.poseStages;
    state.keepsPins = pins;
    if (pins) {
        std::set<u32> cages;
        for (const wem::Cloth& cloth : owner.physics.cloths)
            if (cloth.cage.mesh < owner.meshes.size())
                cages.insert(cloth.cage.mesh);
        for (const u32 mesh : cages) {
            MovableLayer layer;
            layer.mesh = mesh;
            if (const geom::AttrLayer* found =
                    owner.meshes[mesh].attributes.layer(geom::names::kClothMovable, geom::Domain::Vertex))
                layer.layer = *found;
            state.pins.push_back(std::move(layer));
        }
    }
    state.keepsMeshes = meshes;
    if (meshes)
        state.meshes = owner.meshes;
    return state;
}

PhysicsEdit FinishPhysics(const wem::Document& document, u32 model, PhysicsState before) {
    PhysicsEdit edit;
    edit.after = CapturePhysics(document, model, before.keepsPins, before.keepsMeshes);
    edit.changed = before.keepsMeshes || wem::ReflectBytes(edit.after.physics) != wem::ReflectBytes(before.physics) ||
                   wem::ReflectBytes(edit.after.channels) != wem::ReflectBytes(before.channels) ||
                   edit.after.stages.size() != before.stages.size() ||
                   edit.after.pins.size() != before.pins.size();
    for (usize i = 0; !edit.changed && i < before.stages.size(); ++i)
        edit.changed = wem::ReflectBytes(before.stages[i]) != wem::ReflectBytes(edit.after.stages[i]);
    for (usize i = 0; !edit.changed && i < before.pins.size(); ++i)
        edit.changed = !SameLayer(before.pins[i].layer, edit.after.pins[i].layer);
    edit.before = std::move(before);
    return edit;
}

const char* CanAddBodies(const wem::Document& document, u32 model, std::span<const u32> nodes) {
    if (model >= document.models.size() || nodes.empty())
        return "physics.refused.no_nodes";
    const wem::Model& owner = document.models[model];
    const bool any = std::any_of(nodes.begin(), nodes.end(), [&](u32 node) {
        return Live(owner.nodes, node) && owner.physics.firstBodyOn(node) == nullptr;
    });
    return any ? nullptr : "physics.refused.bodied";
}

const char* CanRagdollFromRig(const wem::Document& document, u32 model) {
    if (model >= document.models.size())
        return "physics.refused.no_roles";
    const wem::NodeTree& tree = document.models[model].nodes;
    for (u32 node = 0; node < tree.size(); ++node)
        if (Live(tree, node) && RagdollRole(tree.nodes[node].rig.role))
            return nullptr;
    return "physics.refused.no_roles";
}

const char* CanRigFromStage(const wem::Document& document, u32 model, u32 stage) {
    if (model >= document.models.size() || stage >= document.models[model].poseStages.size())
        return "physics.refused.no_stage";
    const wem::PoseStage& picked = document.models[model].poseStages[stage];
    if (picked.kind != wem::StageKind::Ragdoll || picked.driven.empty())
        return "physics.refused.no_stage";
    if (picked.rig != 0)
        return "physics.refused.stage_rigged";
    return nullptr;
}

const char* CanMakeCloth(const wem::Document& document, u32 model, u32 mesh, u32 section) {
    if (model >= document.models.size() || mesh >= document.models[model].meshes.size() ||
        section >= document.models[model].meshes[mesh].sections.size())
        return "physics.refused.no_section";
    const wem::Model& owner = document.models[model];
    const wem::MeshSection& picked = owner.meshes[mesh].sections[section];
    if (wem::hasFlag(picked.flags, wem::SectionFlags::ClothSimulated) ||
        wem::hasFlag(picked.flags, wem::SectionFlags::ClothInfluenced))
        return "physics.refused.cloth_section";
    const std::vector<u8> used = SectionVertices(owner.meshes[mesh], section);
    if (std::count(used.begin(), used.end(), u8{1}) < 3)
        return "physics.refused.no_section";
    return nullptr;
}

const char* CanConnect(const wem::Document& document, u32 model, std::span<const u32> picked) {
    if (model >= document.models.size())
        return "physics.refused.two_bodies";
    const wem::PhysicsSet& physics = document.models[model].physics;
    std::vector<u32> bodies;
    for (const u32 id : picked)
        if (physics.body(id) != nullptr && std::find(bodies.begin(), bodies.end(), id) == bodies.end())
            bodies.push_back(id);
    if (bodies.size() < 2)
        return "physics.refused.two_bodies";
    return Joined(physics, bodies[bodies.size() - 2], bodies.back()) ? "physics.refused.joined" : nullptr;
}

PhysicsEdit AddBodies(wem::Document& document, u32 model, std::span<const u32> nodes, std::vector<u32>* made) {
    if (CanAddBodies(document, model, nodes) != nullptr)
        return {};
    PhysicsState before = CapturePhysics(document, model);
    wem::Model& owner = document.models[model];
    std::vector<u32> wanted;
    for (const u32 node : nodes)
        if (Live(owner.nodes, node) && owner.physics.firstBodyOn(node) == nullptr &&
            std::find(wanted.begin(), wanted.end(), node) == wanted.end())
            wanted.push_back(node);
    const Figure figure(owner);
    const std::vector<u8> linked = Bodied(owner, wanted);
    const std::vector<std::vector<Vector3f>> clouds = CloudsOf(figure, OwnersOf(owner.nodes, linked).link);
    // Parents first, so each finds the body above it already made.
    for (const u32 node : ParentsFirst(owner.nodes, wanted)) {
        owner.physics.bodies.push_back(NewBody(
            owner.physics, node,
            CapsuleShape(owner.nodes, node, FitCapsule(PivotOf(owner.nodes, node), clouds[node], figure.Toward(node)))));
        const wem::PhysicsBody body = owner.physics.bodies.back();
        if (made)
            made->push_back(body.id);
        if (const wem::PhysicsBody* parent = AncestorBody(owner, node)) {
            const wem::PhysicsBody held = *parent;
            owner.physics.joints.push_back(JointFor(owner.physics, figure, held, body));
            if (made)
                made->push_back(owner.physics.joints.back().id);
        }
    }
    return FinishPhysics(document, model, std::move(before));
}

PhysicsEdit FitShapes(wem::Document& document, u32 model, std::span<const u32> ids) {
    if (model >= document.models.size())
        return {};
    PhysicsState before = CapturePhysics(document, model);
    wem::Model& owner = document.models[model];
    const Figure figure(owner);
    const std::vector<std::vector<Vector3f>> clouds = CloudsOf(figure, OwnersOf(owner.nodes, Bodied(owner, {})).link);
    for (const u32 id : ids) {
        wem::PhysicsBody* body = owner.physics.body(id);
        if (body == nullptr || !Live(owner.nodes, body->node))
            continue;
        const wem::PhysicsMaterial material =
            body->shapes.empty() ? wem::PhysicsMaterial{} : body->shapes.front().material;
        wem::PhysicsShape shape = CapsuleShape(
            owner.nodes, body->node,
            FitCapsule(PivotOf(owner.nodes, body->node), clouds[body->node], figure.Toward(body->node)));
        shape.material = material;
        body->shapes = {std::move(shape)};
    }
    // A joint goes back to what the rig says, where its child's bone starts.
    for (const u32 id : ids) {
        wem::PhysicsJoint* joint = FindRecord(owner.physics.joints, id);
        const wem::PhysicsBody* a = joint ? owner.physics.body(joint->bodyA) : nullptr;
        const wem::PhysicsBody* b = joint ? owner.physics.body(joint->bodyB) : nullptr;
        if (a == nullptr || b == nullptr || !Live(owner.nodes, a->node) || !Live(owner.nodes, b->node))
            continue;
        ShapeJoint(*joint, figure, *a, *b, KindFor(figure.Role(b->node)), PivotOf(owner.nodes, b->node));
    }
    return FinishPhysics(document, model, std::move(before));
}

PhysicsEdit RagdollFromRig(wem::Document& document, u32 model, const char* rigName, std::vector<u32>* made) {
    if (CanRagdollFromRig(document, model) != nullptr)
        return {};
    PhysicsState before = CapturePhysics(document, model);
    wem::Model& owner = document.models[model];
    const wem::NodeTree& tree = owner.nodes;
    const Figure figure(owner);
    wem::PhysicsRig rig;
    rig.id = owner.physics.allocateId();
    rig.name = rigName;
    rig.start = wem::RigStart::OnDeath;

    // The links: every figure node but a clavicle, and a spine or neck bone
    // shorter than an eighth of the figure, which fold into the link above.
    // A short link between two heavy ones is what a solver cannot hold.
    constexpr f32 kShortLink = 0.12f;
    std::vector<u32> links;
    for (u32 node = 0; node < tree.size(); ++node) {
        if (figure.figure[node] == 0)
            continue;
        const wem::RigRole role = figure.Role(node);
        const u32 next = figure.ChainChild(node);
        const bool torso = role == wem::RigRole::Body || role == wem::RigRole::Spine || role == wem::RigRole::Neck;
        const bool shortLink = next != wem::kInvalidNode &&
                               (PivotOf(tree, next) - PivotOf(tree, node)).length() < kShortLink * figure.height;
        const bool folds = role == wem::RigRole::Clavicle ||
                           (figure.above[node] != wem::kInvalidNode && torso && shortLink);
        if (!folds)
            links.push_back(node);
    }
    const std::vector<u8> linked = Bodied(owner, links);
    const Owners owners = OwnersOf(tree, linked);
    const std::vector<std::vector<Vector3f>> clouds = CloudsOf(figure, owners.link);
    const auto bodyOn = [&](u32 node, const Capsule& capsule) {
        if (const wem::PhysicsBody* existing = owner.physics.firstBodyOn(node))
            return existing->id;
        owner.physics.bodies.push_back(NewBody(owner.physics, node, CapsuleShape(tree, node, capsule)));
        if (made)
            made->push_back(owner.physics.bodies.back().id);
        return owner.physics.bodies.back().id;
    };
    for (const u32 node : ParentsFirst(tree, links)) {
        const u32 id = bodyOn(node, FitCapsule(PivotOf(tree, node), clouds[node], figure.Toward(node)));
        rig.bodies.push_back(id);
        const wem::PhysicsBody body = *owner.physics.body(id);
        const wem::PhysicsBody* parent = AncestorBody(owner, node);
        if (parent == nullptr || Joined(owner.physics, parent->id, body.id))
            continue;
        const wem::PhysicsBody held = *parent;
        owner.physics.joints.push_back(JointFor(owner.physics, figure, held, body));
        if (made)
            made->push_back(owner.physics.joints.back().id);
    }

    // What the figure carries outside its bones -- a sword or a flask on a
    // root of its own -- welded to what holds it, so it falls with the figure
    // instead of hanging where the animation left it. Skin as heavy as half
    // the figure is another figure (a mount), and a root at the origin that
    // rides nothing holds a scene, not a prop (a gib pile); both stay.
    const std::vector<std::vector<Vector3f>> strays = CloudsOf(figure, owners.stray);
    usize figureSkin = 0;
    for (const std::vector<Vector3f>& cloud : clouds)
        figureSkin += cloud.size();
    const std::vector<u32> rigLinks = rig.bodies;
    for (u32 node = 0; node < tree.size(); ++node) {
        const std::vector<Vector3f>& cloud = strays[node];
        const u32 rides = tree.nodes[node].rig.ridesWith;
        if (cloud.size() < 8 || cloud.size() * 2 > figureSkin || !Live(tree, node) || rigLinks.empty() ||
            (rides >= tree.size() && PivotOf(tree, node).length() < 1e-3f * figure.height))
            continue;
        // What it rides by the rig, else what it hangs from, else the link
        // nearest its pivot, where it is held, within a quarter of the figure.
        u32 holder = wem::kInvalidNode;
        if (rides < tree.size())
            holder = owners.link[rides];
        if (holder == wem::kInvalidNode && tree.nodes[node].parent < tree.size())
            holder = owners.link[tree.nodes[node].parent];
        if (holder == wem::kInvalidNode) {
            const Vector3f centre = PivotOf(tree, node);
            f32 nearest = 0.25f * figure.height;
            for (const u32 id : rigLinks) {
                const wem::PhysicsBody* body = owner.physics.body(id);
                if (body == nullptr || body->shapes.empty() || body->shapes.front().kind != wem::PhysicsShapeKind::Capsule)
                    continue;
                const Matrix44f frame = NodeFrame(tree, body->node);
                const auto [a, b] = wem::CapsuleEnds(body->shapes.front());
                const Vector3f pa = Through(frame, a), pb = Through(frame, b);
                const Vector3f ab = pb - pa;
                const f32 t = ab.length() > 1e-6f ? std::clamp((centre - pa).dot(ab) / ab.dot(ab), 0.0f, 1.0f) : 0.0f;
                const f32 d = std::max((centre - (pa + ab * t)).length() - body->shapes.front().radius * ScaleOf(frame), 0.0f);
                if (d <= nearest) {
                    nearest = d;
                    holder = body->node;
                }
            }
        }
        const wem::PhysicsBody* held = holder < tree.size() ? owner.physics.firstBodyOn(holder) : nullptr;
        if (held == nullptr)
            continue;
        // A copy before the prop's body is made, which may move the list.
        const wem::PhysicsBody heldBody = *held;
        const usize had = owner.physics.bodies.size();
        const u32 id = bodyOn(node, FitCapsule(PivotOf(tree, node), cloud, std::nullopt));
        rig.bodies.push_back(id);
        // No heavier than what holds it: a greatsword on a hand is a lever
        // no joint holds.
        if (owner.physics.bodies.size() > had) {
            wem::PhysicsBody& fresh = *owner.physics.body(id);
            const f32 carried = MassOf(tree, fresh), holding = MassOf(tree, heldBody);
            if (carried > holding && holding > 0.0f)
                for (wem::PhysicsShape& shape : fresh.shapes)
                    shape.material.density *= holding / carried;
        }
        const wem::PhysicsBody prop = *owner.physics.body(id);
        if (Joined(owner.physics, heldBody.id, prop.id))
            continue;
        wem::PhysicsJoint weld;
        weld.id = owner.physics.allocateId();
        weld.bodyA = heldBody.id;
        weld.bodyB = prop.id;
        ShapeJoint(weld, figure, heldBody, prop, wem::JointKind::Weld, PivotOf(tree, node));
        owner.physics.joints.push_back(weld);
        if (made)
            made->push_back(weld.id);
    }
    if (made)
        made->push_back(rig.id);
    owner.physics.rigs.push_back(std::move(rig));
    return FinishPhysics(document, model, std::move(before));
}

PhysicsEdit ConnectBodies(wem::Document& document, u32 model, std::span<const u32> picked, std::vector<u32>* made) {
    if (CanConnect(document, model, picked) != nullptr)
        return {};
    PhysicsState before = CapturePhysics(document, model);
    wem::Model& owner = document.models[model];
    std::vector<u32> bodies;
    for (const u32 id : picked)
        if (owner.physics.body(id) != nullptr && std::find(bodies.begin(), bodies.end(), id) == bodies.end())
            bodies.push_back(id);
    wem::PhysicsBody parent = *owner.physics.body(bodies[bodies.size() - 2]);
    wem::PhysicsBody child = *owner.physics.body(bodies.back());
    // The one higher in the tree holds the other, whichever was picked first.
    const auto over = [&](u32 high, u32 low) {
        for (u32 at = owner.nodes.nodes[low].parent; at < owner.nodes.size(); at = owner.nodes.nodes[at].parent)
            if (at == high)
                return true;
        return false;
    };
    if (over(child.node, parent.node))
        std::swap(parent, child);
    const Figure figure(owner);
    owner.physics.joints.push_back(JointFor(owner.physics, figure, parent, child));
    if (made)
        made->push_back(owner.physics.joints.back().id);
    return FinishPhysics(document, model, std::move(before));
}

PhysicsEdit RetypeJoint(wem::Document& document, u32 model, u32 id, wem::JointKind kind) {
    if (model >= document.models.size())
        return {};
    wem::Model& owner = document.models[model];
    const wem::PhysicsJoint* found = owner.physics.joint(id);
    const wem::PhysicsBody* a = found ? owner.physics.body(found->bodyA) : nullptr;
    const wem::PhysicsBody* b = found ? owner.physics.body(found->bodyB) : nullptr;
    if (a == nullptr || b == nullptr || !Live(owner.nodes, a->node) || !Live(owner.nodes, b->node) ||
        found->kind == kind)
        return {};
    PhysicsState before = CapturePhysics(document, model);
    const Figure figure(owner);
    wem::PhysicsJoint& joint = *FindRecord(owner.physics.joints, id);
    // Where it stands stays; its frame turns to what the kind moves about.
    ShapeJoint(joint, figure, *a, *b, kind, JointOrigin(owner, joint));
    return FinishPhysics(document, model, std::move(before));
}

PhysicsEdit MirrorRecords(wem::Document& document, u32 model, std::span<const u32> ids,
                          wem::skinning::MirrorAxis axis, std::vector<u32>* made) {
    if (model >= document.models.size() || ids.empty())
        return {};
    PhysicsState before = CapturePhysics(document, model);
    wem::Model& owner = document.models[model];
    wem::PhysicsSet& physics = owner.physics;
    const wem::NodeTree& tree = owner.nodes;
    const std::vector<wem::skinning::BoneMirror> mirror = wem::skinning::BuildBoneMirror(tree, axis);
    const Matrix44f s = Reflection(axis);
    const auto partner = [&](u32 node) {
        return node < mirror.size() && mirror[node].source != wem::skinning::MirrorSource::None
                   ? mirror[node].node
                   : wem::kInvalidNode;
    };
    // A frame on @p from restated on @p to, reflected, its own handedness kept.
    const auto across = [&](const Matrix44f& frame, u32 from, u32 to) {
        return s * frame * NodeFrame(tree, from) * s * wem::AffineInverse(NodeFrame(tree, to));
    };
    const std::set<u32> picked(ids.begin(), ids.end());

    // Bodies first: what the joints and rigs then map through.
    std::map<u32, u32> bodyOf;
    const std::vector<wem::PhysicsBody> sources = physics.bodies;
    for (const wem::PhysicsBody& source : sources) {
        const u32 to = partner(source.node);
        if (picked.count(source.id) == 0 || !Live(tree, to) || to == source.node)
            continue;
        wem::PhysicsBody copy = source;
        const Matrix44f point = NodeFrame(tree, source.node) * s * wem::AffineInverse(NodeFrame(tree, to));
        for (wem::PhysicsShape& shape : copy.shapes) {
            if (shape.kind == wem::PhysicsShapeKind::Capsule && shape.points.size() == 2) {
                const Matrix44f full = shape.transform * point;
                shape.points = {Through(full, shape.points[0]), Through(full, shape.points[1])};
                shape.transform = Matrix44f::identity();
                continue;
            }
            shape.transform = across(shape.transform, source.node, to);
            for (Vector3f& p : shape.points)
                p = Through(s, p);
            for (Vector3f& v : shape.vertices)
                v = Through(s, v);
            for (usize t = 0; t + 2 < shape.triangles.size(); t += 3)
                std::swap(shape.triangles[t + 1], shape.triangles[t + 2]);
        }
        copy.node = to;
        if (const wem::PhysicsBody* there = physics.firstBodyOn(to)) {
            copy.id = there->id;
            *physics.body(there->id) = copy;
        } else {
            copy.id = physics.allocateId();
            physics.bodies.push_back(copy);
            if (made)
                made->push_back(copy.id);
        }
        bodyOf[source.id] = copy.id;
    }
    // A body's mirror: the one just made, itself on the plane, or what its
    // node's mirror already carries.
    const auto mapped = [&](u32 id) {
        if (const auto found = bodyOf.find(id); found != bodyOf.end())
            return found->second;
        const wem::PhysicsBody* body = physics.body(id);
        if (body == nullptr)
            return 0u;
        const u32 to = partner(body->node);
        if (to == body->node)
            return id;
        const wem::PhysicsBody* there = Live(tree, to) ? physics.firstBodyOn(to) : nullptr;
        return there != nullptr ? there->id : 0u;
    };

    const std::vector<wem::PhysicsJoint> joints = physics.joints;
    for (const wem::PhysicsJoint& source : joints) {
        const bool wanted = picked.count(source.id) != 0 || bodyOf.count(source.bodyA) != 0 ||
                            bodyOf.count(source.bodyB) != 0;
        const u32 a = mapped(source.bodyA), b = mapped(source.bodyB);
        const wem::PhysicsBody* fromA = physics.body(source.bodyA);
        const wem::PhysicsBody* fromB = physics.body(source.bodyB);
        const wem::PhysicsBody* toA = physics.body(a);
        const wem::PhysicsBody* toB = physics.body(b);
        if (!wanted || !fromA || !fromB || !toA || !toB || (a == source.bodyA && b == source.bodyB))
            continue;
        wem::PhysicsJoint copy = source;
        copy.bodyA = a;
        copy.bodyB = b;
        copy.frameA = across(source.frameA, fromA->node, toA->node);
        copy.frameB = across(source.frameB, fromB->node, toB->node);
        // The reflection turns a twist round.
        copy.lower = -source.upper;
        copy.upper = -source.lower;
        const auto there = std::find_if(physics.joints.begin(), physics.joints.end(), [&](const wem::PhysicsJoint& j) {
            return j.bodyA == a && j.bodyB == b;
        });
        if (there != physics.joints.end()) {
            copy.id = there->id;
            *there = copy;
        } else {
            copy.id = physics.allocateId();
            physics.joints.push_back(copy);
            if (made)
                made->push_back(copy.id);
        }
    }

    const std::vector<wem::ClothCollider> colliders = physics.colliders;
    for (const wem::ClothCollider& source : colliders) {
        const u32 to = partner(source.node);
        if (picked.count(source.id) == 0 || !Live(tree, source.node) || !Live(tree, to) || to == source.node)
            continue;
        wem::ClothCollider copy = source;
        copy.id = physics.allocateId();
        copy.node = to;
        copy.transform = across(source.transform, source.node, to);
        physics.colliders.push_back(copy);
        for (wem::Cloth& cloth : physics.cloths)
            if (std::find(cloth.colliders.begin(), cloth.colliders.end(), source.id) != cloth.colliders.end())
                cloth.colliders.push_back(copy.id);
        if (made)
            made->push_back(copy.id);
    }

    for (wem::PhysicsRig& rig : physics.rigs) {
        const std::vector<u32> members = rig.bodies;
        for (const u32 id : members)
            if (const auto found = bodyOf.find(id);
                found != bodyOf.end() && std::find(rig.bodies.begin(), rig.bodies.end(), found->second) == rig.bodies.end())
                rig.bodies.push_back(found->second);
    }
    return FinishPhysics(document, model, std::move(before));
}

PhysicsEdit RigFromStage(wem::Document& document, u32 model, u32 stage, std::vector<u32>* made) {
    if (CanRigFromStage(document, model, stage) != nullptr)
        return {};
    PhysicsState before = CapturePhysics(document, model);
    wem::Model& owner = document.models[model];
    const wem::NodeTree& tree = owner.nodes;
    const std::vector<u32> driven = owner.poseStages[stage].driven;
    for (const u32 node : driven)
        if (!Live(tree, node))
            return {};

    wem::PhysicsRig rig;
    rig.id = owner.physics.allocateId();
    rig.name = owner.poseStages[stage].name;
    rig.start = wem::RigStart::Animated;
    const Figure figure(owner);
    const u32 parent = tree.nodes[driven.front()].parent;
    std::vector<u32> hung = driven;
    if (Live(tree, parent))
        hung.push_back(parent);
    const std::vector<std::vector<Vector3f>> clouds = CloudsOf(figure, OwnersOf(tree, Bodied(owner, hung)).link);
    const auto bodyOn = [&](u32 node, const Capsule& capsule, wem::BodyMotion motion) {
        if (const wem::PhysicsBody* existing = owner.physics.firstBodyOn(node))
            return existing->id;
        wem::PhysicsBody body = NewBody(owner.physics, node, CapsuleShape(tree, node, capsule));
        body.motion = motion;
        owner.physics.bodies.push_back(body);
        if (made)
            made->push_back(body.id);
        return body.id;
    };
    // The stage's chain: each bone to the next, the last along its own bone.
    std::vector<u32> chain;
    for (usize k = 0; k < driven.size(); ++k) {
        std::optional<Vector3f> toward;
        if (k + 1 < driven.size())
            toward = PivotOf(tree, driven[k + 1]);
        chain.push_back(bodyOn(driven[k], FitCapsule(PivotOf(tree, driven[k]), clouds[driven[k]], toward),
                               wem::BodyMotion::Dynamic));
    }
    rig.bodies = chain;
    // Hung from what the chain's parent does in the animation.
    std::vector<u32> hangs = chain;
    if (Live(tree, parent)) {
        Capsule small = FitCapsule(PivotOf(tree, driven.front()), clouds[driven.front()], std::nullopt);
        small.radius *= 0.5f;
        small.a = small.b = PivotOf(tree, parent);
        hangs.insert(hangs.begin(), bodyOn(parent, small, wem::BodyMotion::Kinematic));
    }
    for (usize k = 1; k < hangs.size(); ++k) {
        const wem::PhysicsBody a = *owner.physics.body(hangs[k - 1]);
        const wem::PhysicsBody b = *owner.physics.body(hangs[k]);
        if (Joined(owner.physics, a.id, b.id))
            continue;
        wem::PhysicsJoint joint;
        joint.id = owner.physics.allocateId();
        joint.bodyA = a.id;
        joint.bodyB = b.id;
        ShapeJoint(joint, figure, a, b, wem::JointKind::Spherical, PivotOf(tree, b.node));
        owner.physics.joints.push_back(joint);
        if (made)
            made->push_back(joint.id);
    }
    owner.poseStages[stage].rig = rig.id;
    if (made)
        made->push_back(rig.id);
    owner.physics.rigs.push_back(std::move(rig));
    return FinishPhysics(document, model, std::move(before));
}

PhysicsEdit AddColliders(wem::Document& document, u32 model, std::span<const u32> nodes, std::vector<u32>* made) {
    if (model >= document.models.size())
        return {};
    PhysicsState before = CapturePhysics(document, model);
    wem::Model& owner = document.models[model];
    const Figure figure(owner);
    const std::vector<std::vector<Vector3f>> clouds = CloudsOf(figure, OwnersOf(owner.nodes, Bodied(owner, nodes)).link);
    for (const u32 node : nodes) {
        if (!Live(owner.nodes, node))
            continue;
        const wem::PhysicsShape shape =
            CapsuleShape(owner.nodes, node, FitCapsule(PivotOf(owner.nodes, node), clouds[node], figure.Toward(node)));
        wem::ClothCollider collider;
        collider.id = owner.physics.allocateId();
        collider.node = node;
        collider.kind = wem::ClothColliderKind::Capsule;
        collider.transform = wem::CapsuleFrame(shape.points[0], shape.points[1], collider.length);
        collider.radius = shape.radius;
        owner.physics.colliders.push_back(collider);
        for (wem::Cloth& cloth : owner.physics.cloths)
            cloth.colliders.push_back(collider.id);
        if (made)
            made->push_back(collider.id);
    }
    return FinishPhysics(document, model, std::move(before));
}

PhysicsEdit MakeCloth(wem::Document& document, u32 model, u32 mesh, u32 section, std::vector<u32>* made) {
    if (CanMakeCloth(document, model, mesh, section) != nullptr)
        return {};
    PhysicsState before = CapturePhysics(document, model, false, true);
    wem::Model& owner = document.models[model];
    wem::Mesh& target = owner.meshes[mesh];
    if (!target.ensureConnectivity().ok())
        return {};

    // The section's faces, by the positions of their corners in order: how a
    // copy finds the face it was copied from once the finish has renumbered.
    const auto faceKey = [&](const geom::FaceSet& faces, std::span<const Vector3f> positions, std::size_t corner,
                             u32 valence) {
        std::vector<f32> key;
        for (u32 k = 0; k < valence; ++k) {
            const Vector3f& p = positions[faces.cornerVertex[corner + k]];
            key.insert(key.end(), {p.x, p.y, p.z});
        }
        return key;
    };
    geom::ElementSet set;
    {
        const std::span<const u32> sections = target.faceSections();
        for (u32 f = 0; f < sections.size(); ++f)
            if (sections[f] == section)
                set.faces.push_back(f);
    }
    geom::ModelPlan plan = geom::PlanDuplicate(target, set);
    if (plan.refused())
        return {};
    geom::FinishTool(target, plan);

    const u32 cageSection = static_cast<u32>(target.sections.size());
    // The section's material and profiles, none of its format's own data.
    wem::MeshSection cage = target.sections[section];
    cage.name += " cage";
    cage.native = {};
    cage.flags = wem::SectionFlags::Hidden | wem::SectionFlags::ClothSimulated;
    target.sections.push_back(cage);
    target.sections[section].flags |= wem::SectionFlags::ClothInfluenced;
    const std::set<u32> copies(plan.selection.faces.begin(), plan.selection.faces.end());
    {
        const std::span<u32> sections = target.faceSections();
        for (const u32 f : copies)
            sections[f] = cageSection;
    }

    const geom::FaceSet& faces = target.faceSet();
    const std::span<const Vector3f> positions =
        target.attributes.get<Vector3f>(geom::names::kPosition, geom::Domain::Vertex);
    const std::span<const u32> sections = target.faceSections();
    std::map<std::vector<f32>, std::vector<std::size_t>> originals;
    std::vector<std::size_t> firstCorner(faces.faceValence.size());
    for (std::size_t f = 0, corner = 0; f < faces.faceValence.size(); corner += faces.faceValence[f], ++f) {
        firstCorner[f] = corner;
        if (sections[f] == section)
            originals[faceKey(faces, positions, corner, faces.faceValence[f])].push_back(f);
    }
    std::vector<u32> copyOf(faces.vertexCount, geom::kInvalidId);
    for (const u32 f : copies) {
        auto found = originals.find(faceKey(faces, positions, firstCorner[f], faces.faceValence[f]));
        if (found == originals.end() || found->second.empty())
            continue;
        const std::size_t source = found->second.back();
        found->second.pop_back();
        for (u32 k = 0; k < faces.faceValence[f]; ++k)
            copyOf[faces.cornerVertex[firstCorner[source] + k]] = faces.cornerVertex[firstCorner[f] + k];
    }

    // Each drawn vertex follows its copy, whole.
    const bool fresh = !target.attributes.has(geom::names::kClothBindVertex, geom::Domain::Vertex);
    const std::span<std::array<u32, 4>> lanes = target.attributes.getOrCreate<std::array<u32, 4>>(
        geom::names::kClothBindVertex, geom::Domain::Vertex, geom::AttrType::U32x4);
    const std::span<std::array<f32, 4>> weights = target.attributes.getOrCreate<std::array<f32, 4>>(
        geom::names::kClothBindWeight, geom::Domain::Vertex, geom::AttrType::F32x4);
    constexpr std::array<u32, 4> kUnbound{geom::kInvalidId, geom::kInvalidId, geom::kInvalidId, geom::kInvalidId};
    if (fresh)
        std::fill(lanes.begin(), lanes.end(), kUnbound);
    for (u32 v = 0; v < copyOf.size() && v < lanes.size(); ++v) {
        if (copyOf[v] == geom::kInvalidId)
            continue;
        lanes[v] = kUnbound;
        lanes[v][0] = copyOf[v];
        weights[v] = {1.0f, 0.0f, 0.0f, 0.0f};
    }

    // The top tenth of the cage holds on; the rest hangs.
    const std::vector<u8> used = SectionVertices(target, cageSection);
    f32 low = 0.0f, high = 0.0f;
    bool first = true;
    for (u32 v = 0; v < used.size(); ++v) {
        if (used[v] == 0)
            continue;
        low = first ? positions[v].z : std::min(low, positions[v].z);
        high = first ? positions[v].z : std::max(high, positions[v].z);
        first = false;
    }
    const std::span<u8> movable =
        target.attributes.getOrCreate<u8>(geom::names::kClothMovable, geom::Domain::Vertex, geom::AttrType::Bool);
    for (u32 v = 0; v < used.size() && v < movable.size(); ++v)
        if (used[v] != 0)
            movable[v] = positions[v].z >= high - (high - low) * 0.1f ? 0 : 1;

    wem::Cloth cloth;
    cloth.id = owner.physics.allocateId();
    cloth.cage = wem::SectionRef{mesh, cageSection};
    cloth.bindings.push_back(wem::ClothBinding{wem::SectionRef{mesh, section}});
    for (const wem::ClothCollider& collider : owner.physics.colliders)
        cloth.colliders.push_back(collider.id);
    // The medians of the 378 shipped StarCraft II cloths.
    cloth.density = 2.0f;
    cloth.damping = 0.1f;
    cloth.stretchStiffness = 0.3f;
    cloth.bendStiffness = 0.2f;
    wem::Sc2ClothParams sc2;
    sc2.tracking = 0.2f;
    sc2.horizontalStiffness = 0.2f;
    sc2.shearStiffness = 0.05f;
    sc2.explosionScale = 1.0f;
    sc2.windScale = 1.0f;
    sc2.dragFactor = 0.5f;
    sc2.liftFactor = 0.4f;
    cloth.sc2 = sc2;
    if (made)
        made->push_back(cloth.id);
    owner.physics.cloths.push_back(std::move(cloth));
    return FinishPhysics(document, model, std::move(before));
}

PhysicsEdit RemoveRecords(wem::Document& document, u32 model, std::span<const u32> ids) {
    if (model >= document.models.size() || ids.empty())
        return {};
    PhysicsState before = CapturePhysics(document, model);
    wem::Model& owner = document.models[model];
    wem::PhysicsSet& physics = owner.physics;
    const std::set<u32> gone(ids.begin(), ids.end());
    std::vector<u32> bodies;
    for (const wem::PhysicsBody& body : physics.bodies)
        if (gone.count(body.id) != 0)
            bodies.push_back(body.id);
    std::vector<u32> removed = wem::RemovePhysicsBodies(physics, bodies);
    const auto drop = [&](auto& records) {
        std::erase_if(records, [&](const auto& record) {
            if (gone.count(record.id) == 0)
                return false;
            removed.push_back(record.id);
            return true;
        });
    };
    drop(physics.joints);
    drop(physics.colliders);
    drop(physics.cloths);
    drop(physics.rigs);
    for (wem::Cloth& cloth : physics.cloths)
        std::erase_if(cloth.colliders, [&](u32 id) { return gone.count(id) != 0; });
    wem::Diagnostics ignored;
    wem::InvalidatePhysicsChannels(owner.animChannels, removed, ignored);
    wem::DetachPoseStages(owner.poseStages, removed);
    return FinishPhysics(document, model, std::move(before));
}

PhysicsEdit SetBody(wem::Document& document, u32 model, const wem::PhysicsBody& value) {
    return SetRecord(document, model, &wem::PhysicsSet::bodies, value);
}

PhysicsEdit SetJoint(wem::Document& document, u32 model, const wem::PhysicsJoint& value) {
    return SetRecord(document, model, &wem::PhysicsSet::joints, value);
}

PhysicsEdit SetCollider(wem::Document& document, u32 model, const wem::ClothCollider& value) {
    return SetRecord(document, model, &wem::PhysicsSet::colliders, value);
}

PhysicsEdit SetCloth(wem::Document& document, u32 model, const wem::Cloth& value) {
    return SetRecord(document, model, &wem::PhysicsSet::cloths, value);
}

PhysicsEdit SetRig(wem::Document& document, u32 model, const wem::PhysicsRig& value) {
    return SetRecord(document, model, &wem::PhysicsSet::rigs, value);
}

u32 WritePins(wem::Model& model, u32 mesh, std::span<const u32> vertices, bool movable) {
    if (mesh >= model.meshes.size())
        return 0;
    const std::span<u8> layer = model.meshes[mesh].attributes.getOrCreate<u8>(
        geom::names::kClothMovable, geom::Domain::Vertex, geom::AttrType::Bool);
    const u8 value = movable ? 1 : 0;
    u32 changed = 0;
    for (const u32 v : vertices) {
        if (v >= layer.size() || layer[v] == value)
            continue;
        layer[v] = value;
        ++changed;
    }
    return changed;
}

std::vector<u8> CageVertices(const wem::Model& model, const wem::Cloth& cloth) {
    if (cloth.cage.mesh >= model.meshes.size())
        return {};
    return SectionVertices(model.meshes[cloth.cage.mesh], cloth.cage.section);
}

} // namespace whiteout::flakes::edit
