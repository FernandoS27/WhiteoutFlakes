#include "edit/fracture_edits.h"

#include "edit/material_edits.h"
#include "edit/node_edits.h"
#include "edit/physics_edits.h"
#include "edit/physics_fit.h"
#include "edit/physics_forces.h"
#include "edit/physics_simulate.h"
#include "edit/physics_tune.h"

#include <whiteout/models/m3/physics_cook.h>
#include <whiteout/models/wem/anim/animator.h>
#include <whiteout/models/wem/anim/stages.h>
#include <whiteout/models/wem/anim/track_read.h>
#include <whiteout/models/wem/geometry/fracture/cells.h>
#include <whiteout/models/wem/geometry/fracture/seeds.h>
#include <whiteout/models/wem/geometry/hull.h>
#include <whiteout/models/wem/meshes/remove.h>
#include <whiteout/models/wem/native/m3_material.h>
#include <whiteout/models/wem/physics/bake.h>
#include <whiteout/models/wem/physics/cloth_cage.h>
#include <whiteout/models/wem/physics/crossing.h>
#include <whiteout/models/wem/physics/switches.h>
#include <whiteout/models/wem/physics/references.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <map>
#include <set>

namespace whiteout::flakes::edit {

namespace {

namespace geom = wem::geom;
namespace fr = wem::geom::fracture;

/// The engine's polytope margin (Snowball `polytope.h`), metres.
constexpr f32 kMarginMetres = 0.01f;
/// A piece whose hull holds more than this share of its volume is split (§9.3).
constexpr f64 kHollow = 1.5;
constexpr u32 kMostHulls = 4;
/// The blast clip Create adds when the model has no Death (§8.2).
constexpr f32 kDeathSeconds = 3.0f;

Matrix44f At(const Vector3f& origin) {
    Matrix44f m = Matrix44f::identity();
    m.data[3][0] = origin.x;
    m.data[3][1] = origin.y;
    m.data[3][2] = origin.z;
    return m;
}

struct Hull {
    std::vector<Vector3f> points;
    f64 volume = 0.0;
    bool beyond = false; ///< Asked to keep within planes none of it was inside.
};

/// The hull of at most @p budget of @p points, shrunk about its middle by
/// @p loosen, its planes moved in by @p margin when it is thick enough to
/// keep a volume. It is cut to @p within as well, each moved in likewise;
/// `beyond` says none of it was inside them, and it is left uncut.
Hull HullOf(std::span<const Vector3f> points, u32 budget, f32 margin, f32 loosen,
            std::span<const fr::HalfSpace> within = {}) {
    Hull out;
    out.points = geom::HullWithin(points, std::max<u32>(budget, 4));
    // Loosened, the pieces no longer lock together: a stacked mass slumps.
    if (loosen > 0.0f) {
        const Vector3f middle = fit::MeanOf(out.points);
        for (Vector3f& q : out.points)
            q = middle + (q - middle) * (1.0f - std::min(loosen, 0.9f));
    }
    std::vector<std::array<u32, 3>> triangles;
    if (!m3::HullTriangles(out.points, triangles))
        return out;
    const Vector3f middle = fit::MeanOf(out.points);
    std::vector<fr::HalfSpace> planes;
    Vector3d low(1e30, 1e30, 1e30), high(-1e30, -1e30, -1e30);
    for (const Vector3f& p : out.points) {
        low = Vector3d(std::min<f64>(low.x, p.x), std::min<f64>(low.y, p.y), std::min<f64>(low.z, p.z));
        high = Vector3d(std::max<f64>(high.x, p.x), std::max<f64>(high.y, p.y), std::max<f64>(high.z, p.z));
    }
    for (const std::array<u32, 3>& t : triangles) {
        const Vector3d a(out.points[t[0]].x, out.points[t[0]].y, out.points[t[0]].z);
        const Vector3d b(out.points[t[1]].x, out.points[t[1]].y, out.points[t[1]].z);
        const Vector3d c(out.points[t[2]].x, out.points[t[2]].y, out.points[t[2]].z);
        Vector3d n = cross(b - a, c - a);
        const f64 length = std::sqrt(n.x * n.x + n.y * n.y + n.z * n.z);
        if (!(length > 0.0))
            continue;
        n = n * (1.0 / length);
        fr::HalfSpace plane{n, n.x * a.x + n.y * a.y + n.z * a.z};
        // Outward: the hull's middle on the inside.
        if (plane.distance(Vector3d(middle.x, middle.y, middle.z)) > 0.0) {
            plane.normal = n * -1.0;
            plane.offset = -plane.offset;
        }
        planes.push_back(plane);
    }
    // Its volume, by its triangles round the middle.
    for (const std::array<u32, 3>& t : triangles) {
        const Vector3f a = out.points[t[0]] - middle;
        const Vector3f b = out.points[t[1]] - middle;
        const Vector3f c = out.points[t[2]] - middle;
        out.volume += std::abs(static_cast<f64>(a.dot(cross(b, c)))) / 6.0;
    }
    planes.insert(planes.end(), within.begin(), within.end());
    if (margin > 0.0f || !within.empty()) {
        const Vector3d grow(1.0, 1.0, 1.0);
        const std::vector<Vector3d> inset = fr::InsetConvex(planes, margin, low - grow, high + grow);
        out.beyond = !within.empty() && inset.size() < 4;
        if (inset.size() >= 4) {
            out.points.clear();
            for (const Vector3d& p : inset)
                out.points.push_back(Vector3f(static_cast<f32>(p.x), static_cast<f32>(p.y), static_cast<f32>(p.z)));
            // A cut corner is a point more: back within the budget.
            if (!within.empty() && out.points.size() > std::max<u32>(budget, 4))
                out.points = geom::HullWithin(out.points, std::max<u32>(budget, 4));
        }
    }
    return out;
}

/// @p points split into @p k clusters by k-means from far-apart starts.
std::vector<std::vector<Vector3f>> Clusters(std::span<const Vector3f> points, u32 k) {
    std::vector<Vector3f> centres;
    const Vector3f mean = fit::MeanOf(points);
    // The first start is the point farthest from the mean, each next the
    // point farthest from the starts so far.
    Vector3f far = points.front();
    for (const Vector3f& p : points)
        if ((p - mean).length() > (far - mean).length())
            far = p;
    centres.push_back(far);
    while (centres.size() < k) {
        Vector3f next = points.front();
        f32 best = -1.0f;
        for (const Vector3f& p : points) {
            f32 nearest = 1e30f;
            for (const Vector3f& c : centres)
                nearest = std::min(nearest, (p - c).length());
            if (nearest > best) {
                best = nearest;
                next = p;
            }
        }
        centres.push_back(next);
    }
    std::vector<std::vector<Vector3f>> out(k);
    for (u32 round = 0; round < 6; ++round) {
        for (auto& cluster : out)
            cluster.clear();
        for (const Vector3f& p : points) {
            u32 best = 0;
            for (u32 c = 1; c < k; ++c)
                if ((p - centres[c]).length() < (p - centres[best]).length())
                    best = c;
            out[best].push_back(p);
        }
        for (u32 c = 0; c < k; ++c)
            if (!out[c].empty())
                centres[c] = fit::MeanOf(out[c]);
    }
    return out;
}

/// Each piece's points: the vertices of the made meshes bound to its bone, or
/// to a bone of its cut skeleton. With @p pose, each where the pose puts it,
/// as its piece's own bone would carry it there: the piece's shape then, in
/// the terms a body on that bone is given its shape in. @p skip, per made mesh
/// and vertex, leaves out the points something else carries.
std::vector<std::vector<Vector3f>> PiecePoints(const wem::Model& owner, const fr::FractureResult& broken,
                                               const wem::Pose* pose = nullptr,
                                               const std::vector<std::vector<u8>>* skip = nullptr) {
    const std::vector<u32> pieceOf = fr::PieceOfNode(broken, owner.nodes.size());
    // From where the pose has a point to where the bone's rest frame would
    // hold it: a body's shape is given in that frame, and carried by the bone.
    std::vector<Matrix44f> back(broken.pieces.size(), Matrix44f::identity());
    if (pose != nullptr)
        for (u32 p = 0; p < broken.pieces.size(); ++p)
            if (broken.pieces[p].node < pose->frame.size())
                back[p] = wem::AffineInverse(pose->frame[broken.pieces[p].node]) *
                          fit::NodeFrame(owner.nodes, broken.pieces[p].node);
    std::vector<std::vector<Vector3f>> points(broken.pieces.size());
    for (u32 slot = 0; slot < broken.made.size(); ++slot) {
        const u32 mesh = broken.made[slot];
        if (mesh >= owner.meshes.size())
            continue;
        const wem::Mesh& m = owner.meshes[mesh];
        const auto positions = m.attributes.get<Vector3f>(geom::names::kPosition, geom::Domain::Vertex);
        for (u32 v = 0; v < positions.size() && v < m.skin.vertexCount(); ++v) {
            if (skip != nullptr && slot < skip->size() && v < (*skip)[slot].size() && (*skip)[slot][v] != 0)
                continue;
            const auto list = m.skin.forVertex(v);
            if (list.empty() || list.front().bone >= pieceOf.size())
                continue;
            const u32 piece = pieceOf[list.front().bone];
            if (piece >= points.size())
                continue;
            Vector3f at = positions[v];
            if (pose != nullptr) {
                Vector3f posed{0, 0, 0};
                f32 total = 0.0f;
                for (const geom::Influence& influence : list)
                    if (influence.bone < pose->skinning.size()) {
                        posed += transform_point(at, pose->skinning[influence.bone]) * influence.weight;
                        total += influence.weight;
                    }
                if (total > 0.0f)
                    at = transform_point(posed * (1.0f / total), back[piece]);
            }
            points[piece].push_back(at);
        }
    }
    return points;
}

/// The node @p section is drawn behind, or none.
u32 GateOf(const wem::MeshSection& section) {
    const i64 gate = section.native.value(wem::kSectionVisibilityNode, -1);
    return gate < 0 || gate == wem::kSectionAlwaysDrawn ? wem::kInvalidNode : static_cast<u32>(gate);
}

void ClearGate(wem::MeshSection& section) {
    std::erase_if(section.native.entries,
                  [](const auto& entry) { return entry.name == wem::kSectionVisibilityNode; });
}

/// A body's own switch.
SwitchRow BodyRow(u32 id) {
    SwitchRow row;
    row.kind = SwitchRow::Kind::Body;
    row.record = id;
    return row;
}

wem::PhysicsShape HullShape(const Hull& hull, const Matrix44f& toNode) {
    wem::PhysicsShape shape;
    shape.kind = wem::PhysicsShapeKind::ConvexHull;
    const Vector3f middle = fit::MeanOf(hull.points);
    shape.transform = At(middle) * toNode;
    for (const Vector3f& p : hull.points)
        shape.points.push_back(p - middle);
    return shape;
}

/// The volume of the hull of @p points, or 0 when they span none.
f64 HullVolume(std::span<const Vector3f> points) {
    std::vector<std::array<u32, 3>> triangles;
    if (points.size() < 4 || !m3::HullTriangles(points, triangles))
        return 0.0;
    const Vector3f middle = fit::MeanOf(points);
    f64 volume = 0.0;
    for (const std::array<u32, 3>& t : triangles) {
        const Vector3f a = points[t[0]] - middle;
        const Vector3f b = points[t[1]] - middle;
        const Vector3f c = points[t[2]] - middle;
        volume += std::abs(static_cast<f64>(a.dot(cross(b, c)))) / 6.0;
    }
    return volume;
}

/// The ways a round shape is sampled: along each axis, each face's diagonals
/// and each corner, 26 of them.
std::vector<Vector3f> RoundWays() {
    std::vector<Vector3f> ways;
    for (i32 x = -1; x <= 1; ++x)
        for (i32 y = -1; y <= 1; ++y)
            for (i32 z = -1; z <= 1; ++z)
                if (x != 0 || y != 0 || z != 0)
                    ways.push_back(
                        Vector3f(static_cast<f32>(x), static_cast<f32>(y), static_cast<f32>(z)).normalized());
    return ways;
}

/// @p shape of a body whose node stands at @p node, as points round it in
/// model space: a box's corners, a hull's or a mesh's points, a cylinder's
/// prism, and a sphere or a capsule sampled on its surface.
std::vector<Vector3f> ShapeCloud(const wem::PhysicsShape& shape, const Matrix44f& node) {
    std::vector<Vector3f> cloud;
    const Matrix44f frame = shape.transform * node;
    switch (shape.kind) {
    case wem::PhysicsShapeKind::Box:
        for (const f32 x : {-1.0f, 1.0f})
            for (const f32 y : {-1.0f, 1.0f})
                for (const f32 z : {-1.0f, 1.0f})
                    cloud.push_back(fit::Through(frame, Vector3f(shape.halfExtents.x * x, shape.halfExtents.y * y,
                                                                 shape.halfExtents.z * z)));
        break;
    case wem::PhysicsShapeKind::Sphere: {
        const Vector3f centre = fit::Through(frame, Vector3f{0, 0, 0});
        const f32 radius = shape.radius * fit::ScaleOf(frame);
        for (const Vector3f& way : RoundWays())
            cloud.push_back(centre + way * radius);
        break;
    }
    case wem::PhysicsShapeKind::Capsule: {
        // Its ends are in the node's frame.
        const auto [a, b] = wem::CapsuleEnds(shape);
        const f32 radius = shape.radius * fit::ScaleOf(node);
        for (const Vector3f& end : {fit::Through(node, a), fit::Through(node, b)})
            for (const Vector3f& way : RoundWays())
                cloud.push_back(end + way * radius);
        break;
    }
    case wem::PhysicsShapeKind::Cylinder:
        for (const Vector3f& p : wem::CylinderPrism(shape))
            cloud.push_back(fit::Through(frame, p));
        break;
    case wem::PhysicsShapeKind::ConvexHull:
        for (const Vector3f& p : shape.points)
            cloud.push_back(fit::Through(frame, p));
        break;
    case wem::PhysicsShapeKind::TriangleMesh:
        for (const Vector3f& p : shape.vertices)
            cloud.push_back(fit::Through(frame, p));
        break;
    default:
        break;
    }
    return cloud;
}

} // namespace

f32 PolytopeMargin(const wem::Document& document) {
    return kMarginMetres * wem::UnitsPerMetre(wem::GameOf(document.defaultProfile));
}

u8 FreeLocalChannel(const wem::Model& model) {
    u32 used = 0;
    for (const wem::Node& node : model.nodes.nodes)
        if (const auto* field = std::get_if<wem::ForceFieldPayload>(&node.payload))
            used |= field->channels;
    for (u8 bit = 0; bit < kLocalChannels; ++bit)
        if ((used & (1u << bit)) == 0)
            return bit;
    return 0;
}

namespace {

/// A shape with less than this share of it left on a piece's side is dropped.
constexpr f64 kSliver = 0.05;
/// A round shape cut by a plane is a hull of at least this many points.
constexpr u32 kCutRoundPoints = 24;

/// A plane the skin a body carries stops at, and the side that skin is on.
struct CutSide {
    const fr::SlicePlane* plane = nullptr;
    Vector3f normal{0, 0, 1}; ///< Unit.
    f32 offset = 0.0f;
    f32 sign = 1.0f;          ///< The skin is where `sign * (normal · x - offset)` is not negative.

    f32 distance(const Vector3f& p) const {
        return sign * (normal.dot(p) - offset);
    }
    /// Whether @p p, past the plane, is where the plane cuts: inside its
    /// rectangle, or anywhere for a plane with no size.
    bool reaches(const Vector3f& p) const {
        if (!(plane->width > 0.0f) || !(plane->height > 0.0f) || !(plane->along.length() > 1e-6f))
            return true;
        const Vector3f along = plane->along.normalized();
        const Vector3f across = cross(normal, along);
        const Vector3f from = p - plane->centre;
        return std::abs(from.dot(along)) <= plane->width && std::abs(from.dot(across)) <= plane->height;
    }
};

} // namespace

RagdollCut CutRagdoll(wem::Document& document, u32 model, const fr::FractureResult& broken,
                      const FracturePhysics& physics, u8 channel) {
    RagdollCut out;
    if (model >= document.models.size())
        return out;
    wem::Model& owner = document.models[model];
    const wem::NodeTree& tree = owner.nodes;
    const u32 pieces = static_cast<u32>(broken.pieces.size());
    out.rooted.assign(pieces, 0);
    out.stands.resize(pieces);
    out.carried.resize(broken.made.size());

    // The model's own bodies that can move, by node: members of a rig that is
    // no fracture's and not *Never*, or bodies that switch themselves, as
    // StarCraft II's do with no rig at all.
    const wem::Game game = wem::GameOf(document.defaultProfile);
    std::vector<std::vector<u32>> on(tree.size());
    bool any = false;
    for (u32 b = 0; b < owner.physics.bodies.size(); ++b) {
        const wem::PhysicsBody& body = owner.physics.bodies[b];
        if (body.motion == wem::BodyMotion::Static || body.shapes.empty() || body.node >= tree.size())
            continue;
        bool runs = false;
        bool piece = false;
        for (const wem::PhysicsRig& rig : owner.physics.rigs)
            if (std::find(rig.bodies.begin(), rig.bodies.end(), body.id) != rig.bodies.end()) {
                piece = piece || rig.fracture.has_value();
                runs = runs || rig.start != wem::RigStart::Never;
            }
        if ((runs || SwitchesItself(owner.physics, body, game)) && !piece) {
            on[body.node].push_back(b);
            any = true;
        }
    }
    if (!any)
        return out;
    // What moves the skin on each node: the nearest node at or above it with a body.
    std::vector<u32> holder(tree.size(), wem::kInvalidNode);
    for (u32 n = 0; n < tree.size(); ++n) {
        u32 at = n;
        for (u32 guard = 0; at < tree.size() && on[at].empty() && guard <= tree.size(); ++guard)
            at = tree.nodes[at].parent;
        if (at < tree.size() && !on[at].empty())
            holder[n] = at;
    }
    // Each copy's source, and each piece's copy of a node.
    std::vector<u32> sourceOf(tree.size(), wem::kInvalidNode);
    std::vector<std::map<u32, u32>> copyOf(pieces);
    for (u32 p = 0; p < pieces; ++p) {
        const fr::FracturePiece& piece = broken.pieces[p];
        if (piece.node < tree.size() && piece.carrier < tree.size()) {
            sourceOf[piece.node] = piece.carrier;
            copyOf[p][piece.carrier] = piece.node;
        }
        for (u32 k = 0; k < piece.bones.size() && k < piece.sources.size(); ++k)
            if (piece.bones[k] < tree.size() && piece.sources[k] < tree.size()) {
                sourceOf[piece.bones[k]] = piece.sources[k];
                copyOf[p][piece.sources[k]] = piece.bones[k];
            }
    }

    // The planes that parted something.
    std::vector<CutSide> planes;
    for (u32 k = 0; k < broken.planes.size(); ++k) {
        const f32 length = broken.planes[k].normal.length();
        if ((k < broken.planeParts.size() && broken.planeParts[k] == 0) || !(length > 1e-12f))
            continue;
        CutSide side;
        side.plane = &broken.planes[k];
        side.normal = broken.planes[k].normal * (1.0f / length);
        side.offset = broken.planes[k].offset / length;
        planes.push_back(side);
    }

    // The skin each body carries of each piece, by piece and the body's node:
    // a point is carried by the body that moved the bone it rides most. And
    // how far each piece reaches either side of each plane.
    const std::vector<u32> pieceOf = fr::PieceOfNode(broken, tree.size());
    using Key = std::pair<u32, u32>;
    std::map<Key, std::vector<Vector3f>> skin;
    std::vector<std::vector<Key>> keyOf(broken.made.size());
    std::vector<std::vector<std::pair<f32, f32>>> reach(
        pieces, std::vector<std::pair<f32, f32>>(planes.size(), {1e30f, -1e30f}));
    Vector3f low{0, 0, 0};
    Vector3f high{0, 0, 0};
    bool boxed = false;
    for (u32 slot = 0; slot < broken.made.size(); ++slot) {
        const u32 mesh = broken.made[slot];
        if (mesh >= owner.meshes.size())
            continue;
        const wem::Mesh& m = owner.meshes[mesh];
        const auto positions = m.attributes.get<Vector3f>(geom::names::kPosition, geom::Domain::Vertex);
        keyOf[slot].assign(positions.size(), Key{wem::kInvalidIndex, wem::kInvalidNode});
        out.carried[slot].assign(positions.size(), 0);
        for (u32 v = 0; v < positions.size() && v < m.skin.vertexCount(); ++v) {
            const Vector3f& at = positions[v];
            low = boxed ? Vector3f(std::min(low.x, at.x), std::min(low.y, at.y), std::min(low.z, at.z)) : at;
            high = boxed ? Vector3f(std::max(high.x, at.x), std::max(high.y, at.y), std::max(high.z, at.z)) : at;
            boxed = true;
            const auto list = m.skin.forVertex(v);
            if (list.empty() || list.front().bone >= tree.size())
                continue;
            const u32 piece = pieceOf[list.front().bone];
            if (piece >= pieces)
                continue;
            for (u32 k = 0; k < planes.size(); ++k) {
                const f32 d = planes[k].distance(at);
                reach[piece][k] = {std::min(reach[piece][k].first, d), std::max(reach[piece][k].second, d)};
            }
            const u32 source = sourceOf[list.front().bone];
            if (source >= tree.size() || holder[source] >= tree.size())
                continue;
            keyOf[slot][v] = Key{piece, holder[source]};
            skin[keyOf[slot][v]].push_back(at);
        }
    }
    if (skin.empty())
        return out;

    const f32 margin = PolytopeMargin(document);
    const f32 slack = 1e-3f * (high - low).length();
    const u32 channels = (1u << channel) | (1u << (kFirstWorldChannel + kExplosionChannel));
    // The planes each skin stops at: all of it on one side. Skin that lies on
    // a plane, the rim of a cut, is on its piece's side of it.
    std::map<Key, std::vector<CutSide>> sidesOf;
    for (const auto& [key, points] : skin) {
        std::vector<CutSide>& sides = sidesOf[key];
        for (u32 k = 0; k < planes.size(); ++k) {
            f32 least = 1e30f;
            f32 most = -1e30f;
            for (const Vector3f& q : points) {
                least = std::min(least, planes[k].distance(q));
                most = std::max(most, planes[k].distance(q));
            }
            if (least >= -slack && most <= slack) {
                least = reach[key.first][k].first;
                most = reach[key.first][k].second;
            }
            CutSide side = planes[k];
            if (least >= -slack && most > slack) {
                sides.push_back(side);
            } else if (most <= slack && least < -slack) {
                side.sign = -1.0f;
                sides.push_back(side);
            }
        }
    }
    // Whether @p q is on the side of the cut the skin of @p key is on.
    const auto onSide = [&](const Key& key, const Vector3f& q) {
        const auto sides = sidesOf.find(key);
        return sides != sidesOf.end() &&
               std::none_of(sides->second.begin(), sides->second.end(), [&](const CutSide& side) {
                   return side.distance(q) < -slack && side.reaches(q);
               });
    };
    // Where each joint between two of those bodies turns, at rest, and the
    // nodes of the bodies it joins: a joint is where its pivot is.
    struct Pivot {
        u32 joint = 0;
        u32 bodyA = 0;
        u32 bodyB = 0;
        u32 nodeA = wem::kInvalidNode;
        u32 nodeB = wem::kInvalidNode;
        Vector3f at{0, 0, 0};
    };
    std::vector<Pivot> pivots;
    const auto own = [&](const wem::PhysicsBody* body) {
        return body != nullptr && body->node < tree.size() &&
               std::find(on[body->node].begin(), on[body->node].end(),
                         static_cast<u32>(body - owner.physics.bodies.data())) != on[body->node].end();
    };
    for (const wem::PhysicsJoint& joint : owner.physics.joints) {
        const wem::PhysicsBody* a = owner.physics.body(joint.bodyA);
        const wem::PhysicsBody* b = owner.physics.body(joint.bodyB);
        if (own(a) && own(b))
            pivots.push_back(Pivot{joint.id, a->id, b->id, a->node, b->node,
                                   fit::Origin(joint.frameA * fit::NodeFrame(tree, a->node))});
    }
    for (u32 p = 0; p < pieces; ++p)
        for (const Pivot& pivot : pivots) {
            const Key a{p, pivot.nodeA};
            const Key b{p, pivot.nodeB};
            if (skin.count(a) != 0 && skin.count(b) != 0 && onSide(a, pivot.at) && onSide(b, pivot.at))
                out.wanted.emplace_back(p, pivot.joint);
        }

    std::map<Key, u32> partOf; // By piece and the source body's id.
    std::set<Key> held;        // By piece and the source body's node: a part was made.
    std::vector<wem::PhysicsBody> bodies;
    for (const auto& [key, points] : skin) {
        const u32 p = key.first;
        const u32 bone = key.second;
        const auto copy = copyOf[p].find(bone);
        // A bone above what the piece copied: the piece is a fragment of what
        // its body carried, and the piece's own hull is that fragment's shape.
        if (copy == copyOf[p].end()) {
            for (const u32 b : on[bone])
                out.stands[p].push_back(owner.physics.bodies[b].id);
            continue;
        }
        const u32 node = copy->second;
        if (node >= tree.size())
            continue;
        const Matrix44f from = fit::NodeFrame(tree, bone);
        const Matrix44f toNode = wem::AffineInverse(fit::NodeFrame(tree, node));
        const std::vector<CutSide>& sides = sidesOf[key];
        for (const u32 b : on[bone]) {
            const wem::PhysicsBody& source = owner.physics.bodies[b];
            // Held from this side, or by nothing: the body's part. Held from
            // across the cut, this skin is a stub: a body only where it holds
            // something on its own side, else rigid with the piece.
            bool joined = false;
            bool attached = false;
            bool holds = false;
            for (const Pivot& pivot : pivots) {
                if (pivot.bodyB == source.id) {
                    joined = true;
                    attached = attached || onSide(key, pivot.at);
                }
                if (pivot.bodyA == source.id && onSide(key, pivot.at) && skin.count(Key{p, pivot.nodeB}) != 0)
                    holds = true;
            }
            const bool stub = joined && !attached;
            if (stub && !holds)
                continue;
            wem::PhysicsBody part = source;
            part.shapes.clear();
            for (const wem::PhysicsShape& shape : source.shapes) {
                const std::vector<Vector3f> cloud = ShapeCloud(shape, from);
                std::vector<fr::HalfSpace> within;
                for (const CutSide& side : sides) {
                    const bool past = std::any_of(cloud.begin(), cloud.end(), [&](const Vector3f& q) {
                        return side.distance(q) < -slack && side.reaches(q);
                    });
                    if (past) {
                        const Vector3d n(side.normal.x, side.normal.y, side.normal.z);
                        within.push_back(fr::HalfSpace{n * static_cast<f64>(-side.sign),
                                                       static_cast<f64>(-side.sign * side.offset)});
                    }
                }
                // All of it on the skin's side: the shape as it was.
                if (within.empty() || cloud.size() < 4) {
                    part.shapes.push_back(shape);
                    continue;
                }
                const bool round = shape.kind == wem::PhysicsShapeKind::Sphere ||
                                   shape.kind == wem::PhysicsShapeKind::Capsule;
                const u32 budget = round ? std::max(physics.hullPoints, kCutRoundPoints) : physics.hullPoints;
                const Hull hull = HullOf(cloud, budget, margin, 0.0f, within);
                if (hull.beyond || hull.points.size() < 4 || !(HullVolume(hull.points) > kSliver * hull.volume))
                    continue;
                wem::PhysicsShape cut = HullShape(hull, toNode);
                cut.material = shape.material;
                cut.gameFlags = shape.gameFlags;
                part.shapes.push_back(std::move(cut));
            }
            // A stub the shape barely reaches is the skin itself.
            if (part.shapes.empty() && stub && points.size() >= 4) {
                const Hull hull = HullOf(points, physics.hullPoints, margin, 0.0f);
                if (hull.points.size() >= 4 && HullVolume(hull.points) > 0.0) {
                    wem::PhysicsShape skinned = HullShape(hull, toNode);
                    skinned.material = source.shapes.front().material;
                    skinned.gameFlags = source.shapes.front().gameFlags;
                    part.shapes.push_back(std::move(skinned));
                }
            }
            if (part.shapes.empty())
                continue;
            part.id = owner.physics.allocateId();
            part.node = node;
            SetBodyState(part, BodyState::Follows);
            part.exemptFromRagdoll = p < physics.statics.size() && physics.statics[p] != 0;
            part.forceChannels = source.forceChannels | channels;
            partOf[Key{p, source.id}] = part.id;
            held.insert(key);
            out.parts.push_back(part.id);
            out.pieces.push_back(p);
            out.sources.push_back(source.id);
            if (node == broken.pieces[p].node && out.rooted[p] == 0)
                out.rooted[p] = part.id;
            bodies.push_back(std::move(part));
        }
    }

    // A piece is one thing: the parts its own bone's body holds by joints, and
    // no others. A part the cut left nothing to hold to that body, a forearm
    // whose upper arm went with the other side, has no body: its skin rides
    // its bones, rigid with the piece. Where the piece's own bone has no body
    // the parts that carry most of it are the ones kept.
    {
        std::vector<u32> up;
        const auto add = [&] {
            up.push_back(static_cast<u32>(up.size()));
            return up.back();
        };
        const auto find = [&](u32 x) {
            while (up[x] != x) {
                up[x] = up[up[x]];
                x = up[x];
            }
            return x;
        };
        std::map<Key, u32> standing; // By piece and the source body's id.
        std::vector<u32> root(pieces, wem::kInvalidIndex);
        std::vector<u32> of(out.parts.size());
        for (u32 k = 0; k < out.parts.size(); ++k) {
            of[k] = add();
            standing[Key{out.pieces[k], out.sources[k]}] = of[k];
            if (out.rooted[out.pieces[k]] == out.parts[k])
                root[out.pieces[k]] = of[k];
        }
        // A piece's hull stands in for every body above its own bone.
        for (u32 p = 0; p < pieces; ++p)
            for (const u32 source : out.stands[p]) {
                if (root[p] == wem::kInvalidIndex)
                    root[p] = add();
                standing[Key{p, source}] = root[p];
            }
        for (const auto& [p, id] : out.wanted)
            for (const Pivot& pivot : pivots) {
                if (pivot.joint != id)
                    continue;
                const auto a = standing.find(Key{p, pivot.bodyA});
                const auto b = standing.find(Key{p, pivot.bodyB});
                if (a != standing.end() && b != standing.end())
                    up[std::max(find(a->second), find(b->second))] = std::min(find(a->second), find(b->second));
            }
        // How much of its piece each joined set carries.
        const auto node = [&](u32 source) {
            const wem::PhysicsBody* body = owner.physics.body(source);
            return body != nullptr ? body->node : wem::kInvalidNode;
        };
        std::map<u32, std::size_t> weight;
        for (u32 k = 0; k < out.parts.size(); ++k)
            if (const auto carried = skin.find(Key{out.pieces[k], node(out.sources[k])}); carried != skin.end())
                weight[find(of[k])] += carried->second.size();
        std::vector<u32> kept(pieces, wem::kInvalidIndex);
        for (u32 p = 0; p < pieces; ++p)
            if (root[p] != wem::kInvalidIndex)
                kept[p] = find(root[p]);
        for (u32 k = 0; k < out.parts.size(); ++k) {
            const u32 p = out.pieces[k];
            if (root[p] != wem::kInvalidIndex)
                continue;
            if (kept[p] == wem::kInvalidIndex || weight[find(of[k])] > weight[kept[p]])
                kept[p] = find(of[k]);
        }
        RagdollCut left;
        std::vector<wem::PhysicsBody> stay;
        partOf.clear();
        held.clear();
        for (u32 k = 0; k < out.parts.size(); ++k) {
            const u32 p = out.pieces[k];
            if (find(of[k]) != kept[p])
                continue;
            left.parts.push_back(out.parts[k]);
            left.pieces.push_back(p);
            left.sources.push_back(out.sources[k]);
            partOf[Key{p, out.sources[k]}] = out.parts[k];
            held.insert(Key{p, node(out.sources[k])});
            stay.push_back(std::move(bodies[k]));
        }
        out.parts = std::move(left.parts);
        out.pieces = std::move(left.pieces);
        out.sources = std::move(left.sources);
        bodies = std::move(stay);
    }
    for (u32 slot = 0; slot < keyOf.size(); ++slot)
        for (u32 v = 0; v < keyOf[slot].size(); ++v)
            out.carried[slot][v] = held.count(keyOf[slot][v]) != 0 ? 1 : 0;

    // World of Warcraft's parent of a part is that body's part in the same piece.
    for (u32 k = 0; k < bodies.size(); ++k)
        if (bodies[k].wow && bodies[k].wow->parent != 0) {
            const auto parent = partOf.find(Key{out.pieces[k], bodies[k].wow->parent});
            bodies[k].wow->parent = parent != partOf.end() ? parent->second : 0;
        }
    for (wem::PhysicsBody& body : bodies)
        owner.physics.bodies.push_back(std::move(body));
    return out;
}

void JoinRagdoll(wem::Document& document, u32 model, std::span<const u32> bodies, RagdollCut& cut) {
    if (model >= document.models.size())
        return;
    wem::Model& owner = document.models[model];
    const wem::NodeTree& tree = owner.nodes;
    // What stands for each of the model's bodies in each piece: its part
    // there, or the piece's hull, which is on another bone than the body's.
    struct Stand {
        u32 id = 0;
        u32 node = wem::kInvalidNode;
        bool hull = false;
    };
    using Key = std::pair<u32, u32>;
    std::map<Key, Stand> standOf;
    for (u32 k = 0; k < cut.parts.size() && k < cut.pieces.size() && k < cut.sources.size(); ++k)
        if (const wem::PhysicsBody* part = owner.physics.body(cut.parts[k]))
            standOf[Key{cut.pieces[k], cut.sources[k]}] = Stand{part->id, part->node, false};
    for (u32 p = 0; p < cut.stands.size() && p < bodies.size(); ++p) {
        wem::PhysicsBody* hull = bodies[p] != 0 ? owner.physics.body(bodies[p]) : nullptr;
        if (hull == nullptr || cut.stands[p].empty())
            continue;
        for (const u32 source : cut.stands[p])
            standOf[Key{p, source}] = Stand{hull->id, hull->node, true};
        // The fragment is the body's stuff, not the fracture's preset.
        if (const wem::PhysicsBody* source = owner.physics.body(cut.stands[p].front())) {
            hull->linearDamping = source->linearDamping;
            hull->angularDamping = source->angularDamping;
            if (!source->shapes.empty())
                for (wem::PhysicsShape& shape : hull->shapes)
                    shape.material = source->shapes.front().material;
        }
    }
    if (standOf.empty())
        return;
    // Each joint a piece holds, where the piece has both its bodies.
    std::vector<wem::PhysicsJoint> joints;
    std::set<u32> stated;
    for (const auto& [p, id] : cut.wanted) {
        const wem::PhysicsJoint* joint = owner.physics.joint(id);
        const wem::PhysicsBody* a = joint != nullptr ? owner.physics.body(joint->bodyA) : nullptr;
        const wem::PhysicsBody* b = joint != nullptr ? owner.physics.body(joint->bodyB) : nullptr;
        if (a == nullptr || b == nullptr)
            continue;
        const auto standA = standOf.find(Key{p, joint->bodyA});
        const auto standB = standOf.find(Key{p, joint->bodyB});
        // One hull for both ends is one body: nothing to join.
        if (standA == standOf.end() || standB == standOf.end() || standA->second.id == standB->second.id)
            continue;
        wem::PhysicsJoint copy = *joint;
        copy.id = owner.physics.allocateId();
        copy.bodyA = standA->second.id;
        copy.bodyB = standB->second.id;
        // A hull is on the piece's own bone: it holds the joint where the body did.
        if (standA->second.hull)
            copy.frameA = joint->frameA * fit::NodeFrame(tree, a->node) *
                          wem::AffineInverse(fit::NodeFrame(tree, standA->second.node));
        if (standB->second.hull)
            copy.frameB = joint->frameB * fit::NodeFrame(tree, b->node) *
                          wem::AffineInverse(fit::NodeFrame(tree, standB->second.node));
        cut.joints.push_back(copy.id);
        joints.push_back(std::move(copy));
        stated.insert(id);
    }
    // A joint both of whose bodies stand somewhere, and that no piece holds,
    // is parted by the cut.
    std::set<u32> standing;
    for (const auto& [key, stand] : standOf)
        standing.insert(key.second);
    for (const wem::PhysicsJoint& joint : owner.physics.joints)
        if (stated.count(joint.id) == 0 && standing.count(joint.bodyA) != 0 && standing.count(joint.bodyB) != 0)
            ++cut.severed;
    for (wem::PhysicsJoint& joint : joints)
        owner.physics.joints.push_back(std::move(joint));
}

std::vector<u32> FractureBodies(wem::Document& document, u32 model, const fr::FractureResult& broken,
                                const FracturePhysics& physics, u8 channel, u32 clip, const RagdollCut* cut) {
    std::vector<u32> ids;
    if (model >= document.models.size())
        return ids;
    // A piece that kept its skin is the shape it has when it lets go.
    wem::Pose pose;
    const bool skinned = clip < document.clips.size() &&
                         std::any_of(broken.pieces.begin(), broken.pieces.end(),
                                     [](const fr::FracturePiece& piece) { return !piece.bones.empty(); });
    if (skinned) {
        wem::Mix mix;
        mix.plays = {wem::Play{clip, static_cast<f32>(FractureStartMs(document, clip, physics)) / 1000.0f, 1.0f, false}};
        wem::Animator(document, model).evaluate(mix, pose);
    }
    wem::Model& owner = document.models[model];
    // What a part of the model's ragdoll carries is that part's, not a hull's.
    const std::vector<std::vector<Vector3f>> points =
        PiecePoints(owner, broken, skinned ? &pose : nullptr, cut != nullptr ? &cut->carried : nullptr);
    const f32 margin = PolytopeMargin(document);
    const u32 channels = (1u << channel) | (1u << (kFirstWorldChannel + kExplosionChannel));
    for (u32 p = 0; p < broken.pieces.size(); ++p) {
        const fr::FracturePiece& piece = broken.pieces[p];
        // A part on the piece's own bone moves all of it: no hull beside it.
        if (cut != nullptr && p < cut->rooted.size() && cut->rooted[p] != 0) {
            ids.push_back(cut->rooted[p]);
            continue;
        }
        if (points[p].size() < 4 || piece.node >= owner.nodes.size()) {
            ids.push_back(0);
            continue;
        }
        const Matrix44f toNode = wem::AffineInverse(fit::NodeFrame(owner.nodes, piece.node));
        // A rigid piece's hull is inside its region already. One that kept its
        // skin is hulled as the clip has it, an arm swung down past the cut:
        // its hull keeps to the piece's side of each plane, as the plane was
        // at rest, so two halves do not start inside each other.
        std::vector<fr::HalfSpace> within;
        if (skinned)
            for (const fr::SlicePlane& plane : broken.planes) {
                const Vector3d n(plane.normal.x, plane.normal.y, plane.normal.z);
                i32 side = 0;
                bool both = false;
                for (const u32 cell : piece.cells) {
                    if (cell >= broken.seeds.size())
                        continue;
                    const Vector3f& middle = broken.seeds[cell];
                    const i32 at = n.x * middle.x + n.y * middle.y + n.z * middle.z > plane.offset ? 1 : -1;
                    both = both || (side != 0 && side != at);
                    side = at;
                }
                const f64 length = std::sqrt(n.x * n.x + n.y * n.y + n.z * n.z);
                if (side == 0 || both || !(length > 0.0))
                    continue;
                const f64 sign = side > 0 ? -1.0 : 1.0;
                within.push_back(fr::HalfSpace{n * (sign / length), sign * plane.offset / length});
            }
        std::vector<Hull> hulls{HullOf(points[p], physics.hullPoints, margin, physics.loosen, within)};
        // A hollow piece, an arch's corner or an L, is held by up to four hulls.
        if (physics.splitHollow && piece.solid && piece.volume > 0.0f &&
            hulls.front().volume > kHollow * piece.volume) {
            for (u32 k = 2; k <= kMostHulls; ++k) {
                std::vector<Hull> split;
                f64 total = 0.0;
                for (const std::vector<Vector3f>& cluster : Clusters(points[p], k)) {
                    if (cluster.size() < 4)
                        continue;
                    Hull hull = HullOf(cluster, physics.hullPoints, margin, physics.loosen, within);
                    // All of it past a plane, a hand hanging under the cut:
                    // the piece's other hulls carry it.
                    if (hull.beyond)
                        continue;
                    split.push_back(std::move(hull));
                    total += split.back().volume;
                }
                if (split.size() < 2)
                    break;
                hulls = std::move(split);
                if (total <= kHollow * piece.volume)
                    break;
            }
        }
        wem::PhysicsBody body = fit::NewBody(owner.physics, piece.node, HullShape(hulls.front(), toNode));
        for (std::size_t h = 1; h < hulls.size(); ++h)
            body.shapes.push_back(HullShape(hulls[h], toNode));
        ApplyPreset(body, physics.material);
        SetBodyState(body, BodyState::Follows);
        body.exemptFromRagdoll = p < physics.statics.size() && physics.statics[p] != 0;
        body.forceChannels = channels;
        if (!body.sc2)
            body.sc2 = wem::Sc2BodyExtension{};
        body.sc2->stackable = true;
        ids.push_back(body.id);
        owner.physics.bodies.push_back(std::move(body));
    }
    return ids;
}

u32 FractureRig(wem::Document& document, u32 model, std::span<const u32> bodies, const std::string& name) {
    if (model >= document.models.size())
        return 0;
    wem::PhysicsSet& physics = document.models[model].physics;
    wem::PhysicsRig rig;
    rig.id = physics.allocateId();
    rig.name = name;
    rig.start = wem::RigStart::Animated;
    for (const u32 id : bodies)
        if (id != 0)
            rig.bodies.push_back(id);
    physics.rigs.push_back(rig);
    return rig.id;
}

u32 FractureField(wem::Document& document, u32 model, const FracturePhysics& physics, u8 channel) {
    if (model >= document.models.size() || physics.push == FracturePush::None)
        return wem::kInvalidNode;
    wem::ForceFieldPayload field = NewForceField(wem::ForceKind::Radial, wem::ForceVolume::Sphere, 0.0f);
    field.falloff = true;
    field.channels = 1u << channel;
    field.width = physics.radius;
    field.height = physics.radius;
    field.length = physics.radius;
    field.transform = At(physics.centre);
    u32 made = wem::kInvalidNode;
    AddForceField(document, model, wem::kInvalidNode, field, &made);
    if (made != wem::kInvalidNode) {
        wem::NodeTree& tree = document.models[model].nodes;
        const std::string name = physics.name + "_Blast";
        const bool taken = std::any_of(tree.nodes.begin(), tree.nodes.end(),
                                       [&](const wem::Node& node) { return node.name == name; });
        tree.nodes[made].name = taken ? UniqueNodeName(tree, name) : name;
    }
    return made;
}

u32 FractureClip(wem::Document& document, u32 model, const FracturePhysics& physics, bool* made) {
    if (made != nullptr)
        *made = false;
    u32 found = wem::kInvalidIndex;
    if (physics.clip < document.clips.size() && document.clips[physics.clip].model == model)
        found = physics.clip;
    for (u32 c = 0; c < document.clips.size() && found == wem::kInvalidIndex; ++c)
        if (document.clips[c].model == model && wem::IsDeathClipName(document.clips[c].name))
            found = c;
    if (found == wem::kInvalidIndex) {
        wem::Clip clip;
        clip.name = "Death";
        clip.model = model;
        clip.duration = kDeathSeconds;
        clip.containers.emplace_back();
        clip.containers.back().name = "Death";
        document.clips.push_back(std::move(clip));
        if (made != nullptr)
            *made = true;
        found = static_cast<u32>(document.clips.size() - 1);
    }
    if (physics.clipSeconds > document.clips[found].duration)
        document.clips[found].duration = physics.clipSeconds;
    return found;
}

std::vector<f32> ReleaseTimes(const wem::Document& document, u32 model, const fr::FractureResult& broken,
                              const FracturePhysics& physics) {
    const u32 count = static_cast<u32>(broken.pieces.size());
    std::vector<f32> times(count, 0.0f);
    if (physics.release == FractureRelease::AllAtOnce || model >= document.models.size() || !(physics.over > 0.0f))
        return times;
    // Each dynamic piece's place in the order: the supports first, the top
    // first, or the nearest to the centre first.
    const std::vector<std::vector<Vector3f>> points = PiecePoints(document.models[model], broken);
    std::vector<f32> order(count, 0.0f);
    f32 first = 0.0f;
    f32 last = 0.0f;
    bool any = false;
    for (u32 p = 0; p < count; ++p) {
        if (p < physics.statics.size() && physics.statics[p] != 0)
            continue;
        f32 low = broken.pieces[p].centroid.z;
        f32 high = low;
        for (const Vector3f& q : points[p]) {
            low = std::min(low, q.z);
            high = std::max(high, q.z);
        }
        order[p] = physics.release == FractureRelease::BottomUp  ? low
                   : physics.release == FractureRelease::TopDown ? -high
                                                                 : (broken.pieces[p].centroid - physics.centre).length();
        first = any ? std::min(first, order[p]) : order[p];
        last = any ? std::max(last, order[p]) : order[p];
        any = true;
    }
    if (!(last > first))
        return times;
    for (u32 p = 0; p < count; ++p)
        if (!(p < physics.statics.size() && physics.statics[p] != 0))
            times[p] = physics.over * (order[p] - first) / (last - first);
    return times;
}

f32 FractureTimeScale(const wem::Document& document, const FracturePhysics& physics) {
    if (wem::Profile(document.defaultProfile).physics.switches)
        return 1.0f;
    return std::clamp(physics.timeScale, kFractureTimeScaleMin, kFractureTimeScaleMax);
}

u32 FractureStartMs(const wem::Document& document, u32 clip, const FracturePhysics& physics) {
    if (clip >= document.clips.size())
        return 0;
    return std::min(wem::ClipMs(document.clips[clip]),
                    std::max(kFractureFirstMs, static_cast<u32>(std::lround(std::max(physics.at, 0.0f) * 1000.0f))));
}

void FractureKeys(wem::Document& document, u32 model, u32 clip, u32 rig, u32 field, std::span<const u32> bodies,
                  std::span<const f32> releases, const FracturePhysics& physics, std::span<const u32> parts,
                  std::span<const u32> partPieces) {
    if (model >= document.models.size() || clip >= document.clips.size())
        return;
    const u32 end = wem::ClipMs(document.clips[clip]);
    const u32 at = FractureStartMs(document, clip, physics);
    // The pieces' seconds, in the clip's: a slow motion stretches them.
    const f32 clipPer = 1.0f / FractureTimeScale(document, physics);
    // A game that switches each body itself (StarCraft II) reads no rig's
    // drop where its own file is drawn: there every piece is keyed on its own,
    // all at the start (a release *All at once* has every time 0).
    const bool staggered =
        physics.release != FractureRelease::AllAtOnce || wem::Profile(document.defaultProfile).physics.switches;
    u32 lastRelease = at;
    if (!staggered) {
        // The rig drops at the start and stays down to the clip's end.
        SwitchRow row;
        row.kind = SwitchRow::Kind::Rig;
        row.record = rig;
        WriteSpans(document, model, clip, row, OnFrom({}, at, end));
    } else {
        // Each dynamic piece lets go at its own time: a body's own key starts
        // it inside the rig, which never drops.
        for (u32 p = 0; p < bodies.size(); ++p) {
            if (bodies[p] == 0 || (p < physics.statics.size() && physics.statics[p] != 0))
                continue;
            const f32 after = p < releases.size() ? std::max(releases[p], 0.0f) : 0.0f;
            const u32 from = std::min(end, at + static_cast<u32>(std::lround(after * clipPer * 1000.0f)));
            lastRelease = std::max(lastRelease, from);
            WriteSpans(document, model, clip, BodyRow(bodies[p]), OnFrom({}, from, end));
        }
        // And each part of the model's ragdoll with its piece.
        for (u32 k = 0; k < parts.size() && k < partPieces.size(); ++k) {
            const u32 p = partPieces[k];
            if (parts[k] == 0 || (p < bodies.size() && bodies[p] == parts[k]) ||
                (p < physics.statics.size() && physics.statics[p] != 0))
                continue;
            const f32 after = p < releases.size() ? std::max(releases[p], 0.0f) : 0.0f;
            const u32 from = std::min(end, at + static_cast<u32>(std::lround(after * clipPer * 1000.0f)));
            lastRelease = std::max(lastRelease, from);
            WriteSpans(document, model, clip, BodyRow(parts[k]), OnFrom({}, from, end));
        }
    }
    // The pulse holds the strength its keys say; at rest it pushes nothing. It
    // pulls for *Implode*, and lasts until the last piece has let go.
    wem::NodeTree& tree = document.models[model].nodes;
    if (field < tree.size())
        if (auto* payload = std::get_if<wem::ForceFieldPayload>(&tree.nodes[field].payload)) {
            const f32 sign = physics.push == FracturePush::Implode ? -1.0f : 1.0f;
            payload->strength = sign * physics.strength * OneG(document);
            const u32 length = std::max(1u, static_cast<u32>(std::lround(physics.length * clipPer * 1000.0f)));
            WriteFieldSpans(document, model, clip, field, {FieldSpan{at, std::min(lastRelease + length, end), 1, 1}});
            std::get<wem::ForceFieldPayload>(tree.nodes[field].payload).strength = 0.0f;
        }
    // Set up for the bake, unless the clip already says how.
    wem::Clip& played = document.clips[clip];
    if (!played.physics) {
        wem::ClipPhysics settings;
        settings.plays = wem::BakePlays::Once;
        settings.comesFrom = wem::BakeFrom::Auto;
        settings.floor = wem::BakeFloor::Grid;
        settings.stepRate = 60;
        played.physics = settings;
    }
    // Debris stays down in the Decay clips: they come from the blast's.
    if (physics.decayFollows) {
        const std::string from = played.name;
        for (wem::Clip& other : document.clips) {
            if (other.model != model || &other == &played || !wem::IsDecayClipName(other.name))
                continue;
            if (!other.physics)
                other.physics.emplace();
            other.physics->comesFrom = wem::BakeFrom::Clip;
            other.physics->comesFromClip = from;
        }
    }
}

std::vector<u32> FractureBakeClips(const wem::Document& document, u32 model, u32 clip) {
    if (clip >= document.clips.size())
        return {};
    std::vector<u32> clips = {clip};
    for (u32 c = 0; c < document.clips.size(); ++c) {
        const wem::Clip& other = document.clips[c];
        if (c != clip && other.model == model && other.physics && other.physics->comesFrom == wem::BakeFrom::Clip &&
            other.physics->comesFromClip == document.clips[clip].name)
            clips.push_back(c);
    }
    return wem::BakeOrder(document, std::move(clips));
}

bool SkinnedAcross(const wem::Mesh& mesh) {
    u32 first = wem::kInvalidNode;
    for (u32 v = 0; v < mesh.skin.vertexCount(); ++v)
        for (const wem::geom::Influence& influence : mesh.skin.forVertex(v)) {
            if (!(influence.weight > 0.0f))
                continue;
            if (first == wem::kInvalidNode)
                first = influence.bone;
            else if (influence.bone != first)
                return true;
        }
    return false;
}

bool GatesWritten(const wem::Document& document) {
    const wem::Game game = wem::GameOf(document.defaultProfile);
    return game == wem::Game::Warcraft || game == wem::Game::StarCraft;
}

bool WholeBefore(const wem::Document& document, u32 model, const FractureSettings& settings) {
    if (!GatesWritten(document) || model >= document.models.size())
        return false;
    if (settings.before != FractureBefore::Auto)
        return settings.before == FractureBefore::Whole;
    const wem::Model& owner = document.models[model];
    return std::any_of(settings.targets.begin(), settings.targets.end(), [&](const FractureTargetRow& row) {
        return row.mesh < owner.meshes.size() && SkinnedAcross(owner.meshes[row.mesh]);
    });
}

void FractureSwap(wem::Document& document, u32 model, const fr::FractureResult& broken, u32 clip,
                  const FracturePhysics& physics, FracturePhysicsMade& made) {
    if (!physics.wholeBefore || model >= document.models.size() || clip >= document.clips.size())
        return;
    wem::Model& owner = document.models[model];
    // The one gate every section of @p mesh is drawn behind: none, a node, or
    // `kMixed`.
    constexpr u32 kMixed = wem::kInvalidNode - 1;
    const auto gateOf = [](const wem::Mesh& mesh) {
        u32 found = mesh.sections.empty() ? wem::kInvalidNode : GateOf(mesh.sections.front());
        for (const wem::MeshSection& section : mesh.sections)
            if (GateOf(section) != found)
                return kMixed;
        return found;
    };
    // StarCraft hides a bone's subtree with it, so the pair hangs under the
    // gate the targets already have and a target its model hides stays hidden
    // (an `.m3` gates nearly every batch). Warcraft III has one gate a geoset:
    // a gated target is left as it is.
    u32 under = wem::kInvalidNode;
    if (wem::GameOf(document.defaultProfile) == wem::Game::StarCraft) {
        std::map<u32, u32> shared;
        for (u32 t = 0; t < broken.sources.size() && t * 2 < broken.made.size(); ++t)
            if (broken.made[t * 2] < owner.meshes.size())
                if (const u32 at = gateOf(owner.meshes[broken.made[t * 2]]); at != kMixed)
                    ++shared[at];
        u32 most = 0;
        for (const auto& [at, count] : shared)
            if (count > most && (at == wem::kInvalidNode || at < owner.nodes.size())) {
                most = count;
                under = at;
            }
    }
    std::vector<u32> targets;
    for (u32 t = 0; t < broken.sources.size() && t * 2 < broken.made.size(); ++t) {
        const u32 whole = broken.sources[t];
        const u32 outside = broken.made[t * 2];
        if (whole < owner.meshes.size() && outside < owner.meshes.size() && gateOf(owner.meshes[outside]) == under)
            targets.push_back(t);
    }
    if (targets.empty())
        return;

    // A gate: a helper whose visibility rests at @p rest, which is what every
    // clip that does not key it plays.
    const auto gate = [&](const char* suffix, f32 rest, u32& channel) {
        wem::Node node;
        const std::string name = physics.name + suffix;
        const bool taken = std::any_of(owner.nodes.nodes.begin(), owner.nodes.nodes.end(),
                                       [&](const wem::Node& each) { return each.name == name; });
        node.name = taken ? UniqueNodeName(owner.nodes, name) : name;
        node.kind = wem::NodeKind::Helper;
        node.parent = under;
        const u32 index = AddNode(owner.nodes, std::move(node)).node;
        wem::AnimChannel visible;
        visible.id = owner.animChannels.nextFreeId();
        visible.target.kind = wem::TrackTarget::Kind::Node;
        visible.target.node = index;
        visible.target.channel = wem::Channel::Visibility;
        visible.valueType = geom::AttrType::F32;
        visible.initValue.resize(sizeof rest);
        std::memcpy(visible.initValue.data(), &rest, sizeof rest);
        owner.animChannels.add(visible);
        channel = visible.id;
        return index;
    };
    u32 wholeChannel = 0;
    u32 piecesChannel = 0;
    made.wholeGate = gate("_Whole", 1.0f, wholeChannel);
    made.piecesGate = gate("_Pieces", 0.0f, piecesChannel);
    if (made.wholeGate == wem::kInvalidNode || made.piecesGate == wem::kInvalidNode)
        return;

    for (const u32 t : targets) {
        // The whole mesh is drawn again, where its pieces are.
        const wem::Mesh& outside = owner.meshes[broken.made[t * 2]];
        wem::Mesh& whole = owner.meshes[broken.sources[t]];
        for (u32 s = 0; s < whole.sections.size() && !outside.sections.empty(); ++s) {
            whole.sections[s].profiles = outside.sections[std::min<std::size_t>(s, outside.sections.size() - 1)].profiles;
            whole.sections[s].native.set(wem::kSectionVisibilityNode, made.wholeGate);
        }
        for (const u32 mesh : {broken.made[t * 2], t * 2 + 1 < broken.made.size() ? broken.made[t * 2 + 1] : wem::kInvalidIndex})
            if (mesh < owner.meshes.size())
                for (wem::MeshSection& section : owner.meshes[mesh].sections)
                    section.native.set(wem::kSectionVisibilityNode, made.piecesGate);
    }

    // They change hands at the start, and the clips that come from this one
    // (the debris staying down) are the pieces' from end to end.
    const u32 at = FractureStartMs(document, clip, physics);
    using Keys = std::vector<std::pair<u32, f32>>;
    SetTrack(document.clips[clip], wholeChannel, wem::Interpolation::Step,
             at > 0 ? Keys{{0, 1.0f}, {at, 0.0f}} : Keys{{0, 0.0f}});
    SetTrack(document.clips[clip], piecesChannel, wem::Interpolation::Step,
             at > 0 ? Keys{{0, 0.0f}, {at, 1.0f}} : Keys{{0, 1.0f}});
    for (const u32 after : FractureBakeClips(document, model, clip)) {
        if (after == clip || after >= document.clips.size())
            continue;
        SetTrack(document.clips[after], wholeChannel, wem::Interpolation::Step, Keys{{0, 0.0f}});
        SetTrack(document.clips[after], piecesChannel, wem::Interpolation::Step, Keys{{0, 1.0f}});
    }
}

u32 BodiesOnTargets(const wem::Document& document, u32 model, const FractureSettings& settings) {
    if (model >= document.models.size())
        return 0;
    const wem::Model& owner = document.models[model];
    std::vector<u8> ridden(owner.nodes.size(), 0);
    for (const FractureTargetRow& row : settings.targets) {
        if (row.mesh >= owner.meshes.size())
            continue;
        const wem::Mesh& mesh = owner.meshes[row.mesh];
        // A fracture's own pieces ride its copies: what they were cut from rode these.
        if (const u32 rig = FractureOfMesh(owner, row.mesh); rig != wem::kInvalidIndex)
            for (const u32 node : owner.physics.rigs[rig].fracture->skinNodes)
                if (node < ridden.size())
                    ridden[node] = 1;
        for (const wem::MeshSection& section : mesh.sections)
            if (section.rigidNode && *section.rigidNode < ridden.size())
                ridden[*section.rigidNode] = 1;
        for (u32 v = 0; v < mesh.skin.vertexCount(); ++v)
            for (const geom::Influence& influence : mesh.skin.forVertex(v))
                if (influence.weight > 0.0f && influence.bone < ridden.size())
                    ridden[influence.bone] = 1;
    }
    std::vector<u32> pieces;
    for (const wem::PhysicsRig& rig : owner.physics.rigs)
        if (rig.fracture)
            pieces.insert(pieces.end(), rig.bodies.begin(), rig.bodies.end());
    u32 count = 0;
    for (const wem::PhysicsBody& body : owner.physics.bodies)
        if (body.node < ridden.size() && ridden[body.node] != 0 &&
            std::find(pieces.begin(), pieces.end(), body.id) == pieces.end())
            ++count;
    return count;
}

std::vector<Vector3f> PiecePlaces(const fr::FractureResult& broken, u32 piece, bool sliced) {
    std::vector<Vector3f> places;
    if (piece >= broken.pieces.size())
        return places;
    if (!sliced)
        for (const u32 cell : broken.pieces[piece].cells)
            if (cell < broken.seeds.size())
                places.push_back(broken.seeds[cell]);
    if (places.empty())
        places.push_back(broken.pieces[piece].centroid);
    return places;
}

fr::SlicePlane SliceOf(const FracturePlane& plane) {
    fr::SlicePlane out;
    out.normal = plane.normal;
    out.offset = plane.normal.dot(plane.centre);
    out.centre = plane.centre;
    out.along = plane.along;
    out.width = plane.width;
    out.height = plane.height;
    return out;
}

namespace {

/// A plane's row from its normal and offset, across the box.
FracturePlane RowOf(const Vector3f& normal, f32 offset, const Vector3f& low, const Vector3f& high) {
    FracturePlane row;
    const f32 length = normal.length();
    row.normal = length > 1e-12f ? normal * (1.0f / length) : Vector3f{0, 0, 1};
    const Vector3f middle = (low + high) * 0.5f;
    row.centre = middle + row.normal * ((length > 1e-12f ? offset / length : 0.0f) - middle.dot(row.normal));
    const Vector3f axis = std::abs(row.normal.x) < 0.6f ? Vector3f{1, 0, 0} : Vector3f{0, 1, 0};
    row.along = cross(axis, row.normal).normalized();
    // Past the box's corners, whichever way it faces.
    row.width = row.height = 0.6f * (high - low).length();
    return row;
}

} // namespace

FracturePlane PlaneAcross(const Vector3f& low, const Vector3f& high, const Vector3f& normal) {
    return RowOf(normal, normal.dot((low + high) * 0.5f), low, high);
}

void ReachAcross(FracturePlane& plane, const Vector3f& low, const Vector3f& high, bool width, bool height) {
    const Vector3f across = plane.Across();
    f32 along = 0.0f;
    f32 over = 0.0f;
    for (u32 k = 0; k < 8; ++k) {
        const Vector3f corner((k & 1) != 0 ? high.x : low.x, (k & 2) != 0 ? high.y : low.y, (k & 4) != 0 ? high.z : low.z);
        along = std::max(along, std::abs((corner - plane.centre).dot(plane.along)));
        over = std::max(over, std::abs((corner - plane.centre).dot(across)));
    }
    // Past the box, which the break grows a little.
    const f32 past = 0.1f * (high - low).length();
    if (width)
        plane.width = along + past;
    if (height)
        plane.height = over + past;
}

std::vector<FracturePlane> SpreadPlanes(const Vector3f& low, const Vector3f& high, const Vector3f& normal, u32 count,
                                        f32 jitter, f32 tilt, u32 seed) {
    fr::SliceSet set;
    set.direction = normal;
    set.count = static_cast<u16>(std::min<u32>(count, 64));
    set.jitter = jitter;
    set.tilt = tilt;
    std::vector<FracturePlane> rows;
    for (const fr::SlicePlane& plane : fr::SlicePlanes(std::span<const fr::SliceSet>(&set, 1), seed, low, high))
        rows.push_back(RowOf(plane.normal, plane.offset, low, high));
    return rows;
}

u32 MakeFillingMaterial(wem::Document& document, u32 model, const FractureSettings& settings) {
    if (model >= document.models.size() || settings.filling == 0)
        return wem::kInvalidIndex;
    MaterialAddEdit made;
    if (settings.filling == 2) {
        made = AddMaterial(document, model, settings.fillingTexture);
    } else {
        // The outside's: what the first target's first section wears.
        const wem::Model& owner = document.models[model];
        u32 slot = wem::kInvalidIndex;
        for (const FractureTargetRow& row : settings.targets) {
            if (row.mesh >= owner.meshes.size())
                continue;
            for (const wem::MeshSection& section : owner.meshes[row.mesh].sections)
                if (slot == wem::kInvalidIndex && section.materialSlot < owner.materialSlots.size())
                    slot = section.materialSlot;
        }
        made = CopyMaterial(document, model, slot);
    }
    if (made.empty())
        return wem::kInvalidIndex;
    // Named for the fracture, numbered when that name is taken.
    const std::string base = (settings.name.empty() ? std::string("Fracture") : settings.name) + " Filling";
    std::string name = base;
    for (u32 n = 2; CheckMaterialName(document.models[model], made.slot, name) != NameProblem::None && n < 1000; ++n)
        name = base + " " + std::to_string(n);
    RenameMaterial(document, model, made.slot, name);
    return made.slot;
}

u32 AddPlainPieceMaterial(wem::Document& document, u32 model, wem::ProfileId profile) {
    // The particle default is the Art Tools' SC2 Color layer, white: drawn lit,
    // opaque and shadowed here.
    const MaterialAddEdit added = AddMaterial(document, model, wem::kInvalidIndex, MaterialUse::Particles);
    const wem::ProfileMaterialSet* set = added.empty() ? nullptr : document.models[model].setFor(profile);
    if (!set || added.slot >= set->slotBindings.size() || set->slotBindings[added.slot].byLook.empty())
        return wem::kInvalidIndex;
    const u32 material = set->slotBindings[added.slot].byLook[0];
    const auto* found = std::get_if<wem::native::M3Material>(&set->materials[material].Native());
    if (!found || !std::holds_alternative<wem::native::M3Standard>(found->body))
        return wem::kInvalidIndex;
    wem::native::M3Material block = *found;
    auto& standard = std::get<wem::native::M3Standard>(block.body);
    using MaterialFlag = wem::native::M3MaterialFlag;
    standard.blendMode = wem::native::M3BlendMode::Opaque;
    standard.flags = static_cast<wem::native::M3MaterialFlag>(
        static_cast<u32>(standard.flags) &
        ~(static_cast<u32>(MaterialFlag::Unshaded) | static_cast<u32>(MaterialFlag::NoShadowsCast) |
          static_cast<u32>(MaterialFlag::NoShadowsReceive)));
    ApplyM3MaterialBlock(document, model, profile, material, block);
    return added.slot;
}

bool DropFillingMaterial(wem::Document& document, u32 model, u32 slot) {
    if (model >= document.models.size() || slot >= document.models[model].materialSlots.size())
        return false;
    if (UsersOfSlot(document.models[model], slot).count() != 0)
        return false;
    const MaterialRemoveEdit removed = RemoveMaterialSlots(document, model, {slot}, wem::kInvalidIndex);
    if (removed.empty())
        return false;
    // The other fractures' fillings, in the new numbering.
    for (wem::PhysicsRig& rig : document.models[model].physics.rigs)
        if (rig.fracture && rig.fracture->inside < removed.remap.size())
            rig.fracture->inside = removed.remap[rig.fracture->inside];
    return true;
}

u32 FractureOfMesh(const wem::Model& model, u32 mesh) {
    for (u32 r = 0; r < model.physics.rigs.size(); ++r) {
        const std::optional<wem::FractureRecipe>& recipe = model.physics.rigs[r].fracture;
        if (recipe && (std::find(recipe->made.begin(), recipe->made.end(), mesh) != recipe->made.end() ||
                       std::find(recipe->sources.begin(), recipe->sources.end(), mesh) != recipe->sources.end()))
            return r;
    }
    return wem::kInvalidIndex;
}

u32 FractureOfNode(const wem::Model& model, u32 node) {
    for (u32 r = 0; r < model.physics.rigs.size(); ++r) {
        const wem::PhysicsRig& rig = model.physics.rigs[r];
        if (!rig.fracture)
            continue;
        if (rig.fracture->helper == node || rig.fracture->field == node ||
            std::find(rig.fracture->bones.begin(), rig.fracture->bones.end(), node) != rig.fracture->bones.end())
            return r;
        for (const wem::PhysicsBody& body : model.physics.bodies)
            if (body.node == node && std::find(rig.bodies.begin(), rig.bodies.end(), body.id) != rig.bodies.end())
                return r;
    }
    return wem::kInvalidIndex;
}

bool Unfracture(wem::Document& document, u32 model, u32 rig, bool keepFilling) {
    if (model >= document.models.size() || rig >= document.models[model].physics.rigs.size() ||
        !document.models[model].physics.rigs[rig].fracture)
        return false;
    // A copy: what follows renumbers the records, nodes and meshes it names.
    const wem::PhysicsRig made = document.models[model].physics.rigs[rig];
    const wem::FractureRecipe& recipe = *made.fracture;
    SwitchRow row;
    row.kind = SwitchRow::Kind::Rig;
    row.record = made.id;

    // The start's keys out of every clip they are in, and what those clips
    // baked undone, with the Decay clips that came from them.
    for (u32 c = 0; c < document.clips.size(); ++c) {
        if (document.clips[c].model != model)
            continue;
        bool rigKeyed = false;
        bool fieldKeyed = false;
        KeyedSpans(document, model, c, row, &rigKeyed);
        if (recipe.field < document.models[model].nodes.size())
            KeyedFieldSpans(document, model, c, recipe.field, &fieldKeyed);
        // A staggered release's keys are the pieces' own.
        std::vector<u32> piecesKeyed;
        for (const u32 body : made.bodies) {
            bool keyed = false;
            KeyedSpans(document, model, c, BodyRow(body), &keyed);
            if (keyed)
                piecesKeyed.push_back(body);
        }
        if (!rigKeyed && !fieldKeyed && piecesKeyed.empty())
            continue;
        for (const u32 baked : FractureBakeClips(document, model, c))
            if (document.clips[baked].physics && document.clips[baked].physics->baked)
                wem::UnbakeClip(document, baked);
        if (rigKeyed)
            ClearSpans(document, model, c, row);
        if (fieldKeyed)
            ClearFieldSpans(document, model, c, recipe.field);
        for (const u32 body : piecesKeyed)
            ClearSpans(document, model, c, BodyRow(body));
    }

    // Each target back in its own place: its whole mesh, or its pieces rejoined.
    wem::Model& owner = document.models[model];
    // The swap's gates first: off every mesh they stand before, their keys gone.
    std::vector<u32> gates;
    for (const u32 gate : {recipe.wholeGate, recipe.piecesGate})
        if (gate < owner.nodes.size())
            gates.push_back(gate);
    if (!gates.empty()) {
        std::vector<u32> meshes = recipe.made;
        meshes.insert(meshes.end(), recipe.sources.begin(), recipe.sources.end());
        // A pair hung under a gate the meshes had (StarCraft) gives it back.
        for (const u32 mesh : meshes)
            if (mesh < owner.meshes.size())
                for (wem::MeshSection& section : owner.meshes[mesh].sections)
                    if (const u32 was = GateOf(section); std::find(gates.begin(), gates.end(), was) != gates.end()) {
                        ClearGate(section);
                        if (const u32 parent = owner.nodes.nodes[was].parent; parent < owner.nodes.size())
                            section.native.set(wem::kSectionVisibilityNode, static_cast<i64>(parent));
                    }
        std::vector<u32> channels;
        for (const wem::AnimChannel& channel : owner.animChannels.channels)
            if (channel.target.kind == wem::TrackTarget::Kind::Node &&
                channel.target.channel == wem::Channel::Visibility &&
                std::find(gates.begin(), gates.end(), channel.target.node) != gates.end())
                channels.push_back(channel.id);
        wem::EraseChannels(document, model, channels);
    }
    std::vector<u8> drop(owner.meshes.size(), 0);
    for (u32 t = 0; t * 2 + 1 < recipe.made.size(); ++t) {
        const u32 outside = recipe.made[t * 2];
        const u32 inside = recipe.made[t * 2 + 1];
        const u32 whole = t < recipe.sources.size() ? recipe.sources[t] : wem::kInvalidIndex;
        if (outside >= owner.meshes.size())
            continue;
        // Read before the mesh goes: the sections the break added to keep each
        // within a file's 16-bit indices, which leave with their tracks.
        const std::vector<u32> sections = fr::SectionsBefore(owner.meshes[outside]);
        if (recipe.keepWhole && whole < owner.meshes.size()) {
            fr::RestoreSource(owner.meshes[whole], owner.meshes[outside]);
            owner.meshes[outside] = owner.meshes[whole];
            drop[whole] = 1;
        } else {
            fr::RejoinPieces(owner.meshes[outside], recipe.skinNodes);
        }
        if (std::find(sections.begin(), sections.end(), wem::kInvalidIndex) != sections.end()) {
            wem::Diagnostics said;
            wem::FollowSectionRemap(document, model, outside, sections, said);
        }
        if (inside < owner.meshes.size() && inside != outside)
            drop[inside] = 1;
    }

    // What it made: the bodies' bones, the helper and the field, after the
    // rejoin has read the skin's nodes.
    std::vector<u32> nodes;
    std::vector<u32> records = {made.id};
    for (const wem::PhysicsBody& body : owner.physics.bodies)
        if (std::find(made.bodies.begin(), made.bodies.end(), body.id) != made.bodies.end()) {
            records.push_back(body.id);
            nodes.push_back(body.node);
        }
    for (const u32 node : {recipe.helper, recipe.field, recipe.wholeGate, recipe.piecesGate})
        if (node < owner.nodes.size())
            nodes.push_back(node);
    // The skeleton cut's copies, and the tracks stated again for them and for
    // the pieces' own bones: none of them is the model's.
    if (recipe.cutSkeleton) {
        std::vector<u32> copies = nodes;
        for (const u32 node : recipe.bones)
            if (node < owner.nodes.size()) {
                nodes.push_back(node);
                copies.push_back(node);
            }
        std::vector<u32> channels;
        for (const wem::AnimChannel& channel : owner.animChannels.channels)
            if (channel.target.kind == wem::TrackTarget::Kind::Node &&
                std::find(copies.begin(), copies.end(), channel.target.node) != copies.end())
                channels.push_back(channel.id);
        wem::EraseChannels(document, model, channels);
    }
    std::sort(nodes.begin(), nodes.end());
    nodes.erase(std::unique(nodes.begin(), nodes.end()), nodes.end());
    RemoveRecords(document, model, records);
    wem::Diagnostics ignored;
    wem::RemoveMeshes(document, model, drop, ignored);
    RemoveNodes(document, model, nodes);
    // The filling's material it made, once its inside meshes are gone.
    if (recipe.fillingMade && !keepFilling)
        DropFillingMaterial(document, model, recipe.inside);
    return true;
}

FractureSettings SettingsOfFracture(const wem::Document& document, u32 model, u32 rig) {
    FractureSettings out;
    if (model >= document.models.size() || rig >= document.models[model].physics.rigs.size() ||
        !document.models[model].physics.rigs[rig].fracture)
        return out;
    const wem::Model& owner = document.models[model];
    const wem::PhysicsRig& made = owner.physics.rigs[rig];
    const wem::FractureRecipe& recipe = *made.fracture;
    out.name = made.name;
    // `Unfracture` puts each target back at its outside's index. A count is the
    // target's own when it was pinned, and in every recipe from before totals.
    for (u32 t = 0; t * 2 < recipe.made.size(); ++t) {
        const bool pinned = recipe.total == 0 || (t < recipe.pinned.size() && recipe.pinned[t] != 0);
        out.targets.push_back({recipe.made[t * 2], pinned && t < recipe.pieces.size() ? recipe.pieces[t] : u16{0}});
    }
    out.method = recipe.method;
    if (recipe.total != 0)
        out.total = recipe.total;
    // The planes it was cut along. One with no reach, and every plane of a
    // recipe from before they had one, crosses all of its pieces.
    {
        Vector3f low{0, 0, 0};
        Vector3f high{0, 0, 0};
        bool any = false;
        for (const u32 mesh : recipe.made) {
            if (mesh >= owner.meshes.size())
                continue;
            for (const Vector3f& p :
                 owner.meshes[mesh].attributes.get<Vector3f>(geom::names::kPosition, geom::Domain::Vertex)) {
                low = any ? Vector3f(std::min(low.x, p.x), std::min(low.y, p.y), std::min(low.z, p.z)) : p;
                high = any ? Vector3f(std::max(high.x, p.x), std::max(high.y, p.y), std::max(high.z, p.z)) : p;
                any = true;
            }
        }
        for (u32 k = 0; k < recipe.planeNormals.size() && k < recipe.planeOffsets.size(); ++k) {
            FracturePlane row = RowOf(recipe.planeNormals[k], recipe.planeOffsets[k], low, high);
            const bool reach = k < recipe.planeCentres.size() && k < recipe.planeAlongs.size() &&
                               k < recipe.planeWidths.size() && k < recipe.planeHeights.size() &&
                               recipe.planeWidths[k] > 0.0f && recipe.planeHeights[k] > 0.0f;
            if (reach) {
                row.normal = recipe.planeNormals[k];
                row.centre = recipe.planeCentres[k];
                row.along = recipe.planeAlongs[k];
                row.width = recipe.planeWidths[k];
                row.height = recipe.planeHeights[k];
            }
            out.planes.push_back(row);
        }
    }
    out.cutSkeleton = recipe.cutSkeleton;
    // One cut before the ragdoll could be taken left it as it was.
    out.cutRagdoll = !recipe.cutSkeleton || recipe.cutRagdoll;
    out.seed = recipe.seed;
    out.nearBlast = recipe.nearBlast;
    out.even = recipe.even;
    out.grain = recipe.grain;
    out.stretch = recipe.stretch;
    out.smallest = recipe.smallest;
    out.openParts = recipe.openParts;
    out.thickness = recipe.thickness;
    out.inside = recipe.inside;
    // The material it made is the model's now: Update breaks into it again.
    out.insideMade = recipe.fillingMade;
    out.fillingUvs = recipe.fillingUvs;
    out.mapSize = recipe.mapSize;
    out.uvScale = recipe.uvScale;
    out.keepWhole = recipe.keepWhole;
    out.material = recipe.material;
    out.hullPoints = recipe.hullPoints;
    out.splitHollow = recipe.splitHollow;
    // The static pieces' seeds, the rest free (§7.3).
    out.staticPlaces = recipe.statics;
    for (const Vector3f& seed : recipe.seeds)
        if (std::find(recipe.statics.begin(), recipe.statics.end(), seed) == recipe.statics.end())
            out.freePlaces.push_back(seed);
    if (out.staticPlaces.empty())
        out.freePlaces.clear();
    out.before = static_cast<FractureBefore>(std::min<u8>(recipe.before, 2));
    out.clip = FractureStartClip(document, model, rig);
    if (out.clip != wem::kInvalidIndex)
        out.decayFollows = FractureBakeClips(document, model, out.clip).size() > 1;
    // The start, as the recipe keeps it: a *None* push leaves no field to read.
    const bool kept = recipe.radius > 0.0f;
    if (kept) {
        out.push = static_cast<FracturePush>(std::min<u8>(recipe.push, 2));
        out.release = static_cast<FractureRelease>(std::min<u8>(recipe.release, 3));
        out.over = recipe.over;
        out.loosen = recipe.loosen;
        out.blastSet = true;
        out.blastCentre = recipe.centre;
        out.blastRadius = recipe.radius;
        out.strength = recipe.strength;
        out.length = recipe.length;
        out.at = recipe.at;
        out.timeScale = recipe.timeScale;
    }
    // Then what its field and keys say now: they may have been edited by hand
    // in Physics, and an older recipe keeps the blast nowhere else.
    const u32 field = recipe.field;
    const auto* payload = field < owner.nodes.size()
                              ? std::get_if<wem::ForceFieldPayload>(&owner.nodes.nodes[field].payload)
                              : nullptr;
    if (payload == nullptr)
        return out;
    out.blastSet = true;
    // Where the field stands at rest, which its node holds, not its payload.
    const Matrix44f frame = ForceFrame(owner, field, {});
    out.blastCentre = Vector3f(frame.data[3][0], frame.data[3][1], frame.data[3][2]);
    out.blastRadius = payload->width;
    const f32 g = OneG(document);
    bool keyed = false;
    const std::vector<FieldSpan> spans =
        out.clip != wem::kInvalidIndex ? KeyedFieldSpans(document, model, out.clip, field, &keyed) : std::vector<FieldSpan>{};
    if (keyed && !spans.empty()) {
        out.strength = g > 0.0f ? std::abs(FieldPeak(document, model, out.clip, field)) / g : out.strength;
        // A staggered release stretches the pulse: its own length is the recipe's.
        if (!kept) {
            out.at = static_cast<f32>(spans.front().startMs) / 1000.0f;
            out.length = static_cast<f32>(spans.front().endMs - spans.front().startMs) / 1000.0f;
        }
    }
    return out;
}

FracturePhysicsMade BuildFracturePhysics(wem::Document& document, u32 model, const fr::FractureSpec& spec,
                                         const fr::FractureResult& broken, const FracturePhysics& physics) {
    FracturePhysicsMade made;
    if (model >= document.models.size() || !broken.ok())
        return made;
    made.channel = FreeLocalChannel(document.models[model]);
    // The clip first: a piece that kept its skin is hulled as it stands at the start.
    made.clip = FractureClip(document, model, physics, &made.clipMade);
    // The model's own ragdoll first: a piece it holds needs no hull.
    RagdollCut cut;
    if (spec.cutSkeleton && physics.cutRagdoll)
        cut = CutRagdoll(document, model, broken, physics, made.channel);
    made.bodies = FractureBodies(document, model, broken, physics, made.channel, made.clip, &cut);
    JoinRagdoll(document, model, made.bodies, cut);
    made.parts = cut.parts;
    made.partPieces = cut.pieces;
    made.joints = cut.joints;
    made.severed = cut.severed;
    std::vector<u32> members = made.bodies;
    for (const u32 part : made.parts)
        if (std::find(members.begin(), members.end(), part) == members.end())
            members.push_back(part);
    made.rig = FractureRig(document, model, members, physics.name);
    made.field = FractureField(document, model, physics, made.channel);
    made.releases = ReleaseTimes(document, model, broken, physics);
    FractureKeys(document, model, made.clip, made.rig, made.field, made.bodies, made.releases, physics, made.parts,
                 made.partPieces);
    FractureSwap(document, model, broken, made.clip, physics, made);

    // The recipe, so the fracture can be broken again or put back (§13.1).
    wem::FractureRecipe recipe;
    recipe.keepWhole = spec.keepWhole;
    recipe.sources = broken.sources;
    recipe.made = broken.made;
    // Each target's count as it was broken: its own, or its share.
    for (u32 t = 0; t < spec.targets.size(); ++t) {
        recipe.pieces.push_back(t < broken.shares.size() && broken.shares[t] != 0 ? broken.shares[t]
                                                                                  : spec.targets[t].pieces);
        recipe.pinned.push_back(spec.targets[t].pieces != 0 ? 1 : 0);
    }
    recipe.method = static_cast<u8>(spec.method);
    recipe.total = spec.total;
    for (const fr::SlicePlane& plane : broken.planes) {
        recipe.planeNormals.push_back(plane.normal);
        recipe.planeOffsets.push_back(plane.offset);
        recipe.planeCentres.push_back(plane.centre);
        recipe.planeAlongs.push_back(plane.along);
        recipe.planeWidths.push_back(plane.width);
        recipe.planeHeights.push_back(plane.height);
    }
    recipe.cutSkeleton = spec.cutSkeleton;
    recipe.cutRagdoll = spec.cutSkeleton && physics.cutRagdoll;
    for (const fr::FracturePiece& piece : broken.pieces)
        recipe.bones.insert(recipe.bones.end(), piece.bones.begin(), piece.bones.end());
    recipe.push = static_cast<u8>(physics.push);
    recipe.release = static_cast<u8>(physics.release);
    recipe.over = physics.over;
    recipe.loosen = physics.loosen;
    recipe.centre = physics.centre;
    recipe.radius = physics.radius;
    recipe.strength = physics.strength;
    recipe.length = physics.length;
    recipe.at = physics.at;
    recipe.timeScale = physics.timeScale;
    recipe.fillingUvs = static_cast<u8>(spec.fillingUvs);
    recipe.mapSize = spec.mapSize;
    recipe.fillingMade = physics.fillingMade && spec.inside != wem::kInvalidIndex;
    recipe.before = static_cast<u8>(physics.before);
    recipe.wholeGate = made.wholeGate;
    recipe.piecesGate = made.piecesGate;
    recipe.skinNodes = broken.skinNodes;
    recipe.seed = spec.seed;
    recipe.nearBlast = spec.nearBlast;
    recipe.even = spec.even;
    recipe.grain = static_cast<u8>(spec.grain);
    recipe.stretch = spec.stretch;
    recipe.smallest = spec.smallest;
    recipe.openParts = static_cast<u8>(spec.openParts);
    recipe.thickness = spec.thickness;
    recipe.inside = spec.inside;
    recipe.uvScale = spec.uvScale;
    recipe.hullPoints = static_cast<u8>(std::clamp<u32>(physics.hullPoints, 4, 64));
    recipe.splitHollow = physics.splitHollow;
    recipe.material = physics.material;
    recipe.helper = broken.helper;
    recipe.field = made.field;
    recipe.channel = made.channel;
    // Every piece's place, and the static pieces' (§7.3): its seeds, or for a
    // sliced piece its own middle.
    const bool sliced = spec.method == fr::Method::Slices;
    recipe.seeds = broken.seeds;
    if (sliced) {
        recipe.seeds.clear();
        for (u32 p = 0; p < broken.pieces.size(); ++p)
            recipe.seeds.push_back(broken.pieces[p].centroid);
    }
    for (u32 p = 0; p < broken.pieces.size() && p < physics.statics.size(); ++p)
        if (physics.statics[p] != 0)
            for (const Vector3f& place : PiecePlaces(broken, p, sliced))
                recipe.statics.push_back(place);
    for (wem::PhysicsRig& rig : document.models[model].physics.rigs)
        if (rig.id == made.rig)
            rig.fracture = std::move(recipe);
    return made;
}

} // namespace whiteout::flakes::edit
