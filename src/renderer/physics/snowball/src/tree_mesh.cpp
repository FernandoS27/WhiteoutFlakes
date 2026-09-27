#include "snowball/tree_mesh.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <numeric>
#include "snowball/alloc.h"
#include "snowball/shape_cast.h"

namespace snowball {
namespace {

Vec4 Lower(const MeshNode& n) { return {n.lower[0], n.lower[1], n.lower[2], 0.0f}; }
Vec4 Upper(const MeshNode& n) { return {n.upper[0], n.upper[1], n.upper[2], 0.0f}; }

Vec4 Min3(const Vec4& a, const Vec4& b) {
    return {std::min(a.x, b.x), std::min(a.y, b.y), std::min(a.z, b.z), 0.0f};
}

Vec4 Max3(const Vec4& a, const Vec4& b) {
    return {std::max(a.x, b.x), std::max(a.y, b.y), std::max(a.z, b.z), 0.0f};
}

Vec4 Abs3(const Vec4& v) { return {std::abs(v.x), std::abs(v.y), std::abs(v.z), 0.0f}; }

/// The engine's box overlap reads the sign bits of the gaps rather than comparing: a gap of -0
/// (a -0 bound against a +0 one) is apart, and a NaN gap goes by its sign.
bool Apart(const Vec4& gap) {
    return std::signbit(gap.x) || std::signbit(gap.y) || std::signbit(gap.z);
}

/// The projection radius of a box with half extents `e` onto the three axes `basis_i x u`.
Vec4 BoxReach(const Vec4& absU, const Vec4& e) {
    return {absU.z * e.y + e.z * absU.y, absU.x * e.z + e.x * absU.z,
            absU.y * e.x + e.y * absU.x, 0.0f};
}

/// One edge's three cross axes. The edge's two endpoints project to one value on every axis
/// perpendicular to it, so the triangle's interval there is spanned by the pair `sum`/`diff`
/// builds from an endpoint and the opposite corner.
bool EdgeSeparates(const Vec4& edge, const Vec4& sum, const Vec4& diff, const Vec4& e) {
    const Vec4 u = edge * (1.0f / std::sqrt(LengthSquared3(edge)));
    const Vec4 centre = Abs3(Cross3(u, sum)) * 0.5f;
    const Vec4 radius = Abs3(Cross3(u, diff)) * 0.5f;
    const Vec4 reach = BoxReach(Abs3(u), e);
    constexpr f32 kTolerance = 0.005f;
    return (centre.x - radius.x) - reach.x > kTolerance ||
           (centre.y - radius.y) - reach.y > kTolerance ||
           (centre.z - radius.z) - reach.z > kTolerance;
}

/// Modern Domino's triangle/box test, in mesh space: the box axes, the face normal, then the
/// nine edge-cross axes.
bool TriangleOverlapsBox(const Vec4& p0, const Vec4& p1, const Vec4& p2, const Vec4& centre,
                         const Vec4& half) {
    const Vec4 a = p0 - centre;
    const Vec4 b = p1 - centre;
    const Vec4 d = p2 - centre;
    const Vec4 lo = Min3(Min3(a, b), d);
    const Vec4 hi = Max3(Max3(a, b), d);
    if (std::max(lo.x - half.x, -half.x - hi.x) > 0.0f ||
        std::max(lo.y - half.y, -half.y - hi.y) > 0.0f ||
        std::max(lo.z - half.z, -half.z - hi.z) > 0.0f) {
        return false;
    }
    const Vec4 e01 = p1 - p0;
    const Vec4 e20 = p0 - p2;
    const Vec4 e12 = p2 - p1;
    const Vec4 n = Cross3(e01, e12);
    if (std::abs(Dot3(n, a)) - Dot3(Abs3(n), half) > 0.0f) {
        return false;
    }
    return !EdgeSeparates(e01, d + a, e20, half) && !EdgeSeparates(e12, b + a, e01, half) &&
           !EdgeSeparates(e20, d + b, e12, half);
}

bool IsValidMesh(const MeshData& data, f32 scale) {
    // A negative scale would mirror the mesh into inverted bounds that collide with nothing
    // (V10); mirroring is the host's job.
    if (!(scale > 0.0f) || !std::isfinite(scale)) {
        return false;
    }
    const i64 vertexCount = static_cast<i64>(data.vertices.size());
    const i64 triangleCount = static_cast<i64>(data.triangles.size());
    const i64 nodeCount = static_cast<i64>(data.nodes.size());
    if (triangleCount > std::numeric_limits<i32>::max() ||
        nodeCount > std::numeric_limits<i32>::max()) {
        return false;
    }
    for (const Vec4& v : data.vertices) {
        if (!std::isfinite(v.x) || !std::isfinite(v.y) || !std::isfinite(v.z)) {
            return false;
        }
    }
    // Adjacency below -1 is not an open edge: the capsule collider would read it as a real
    // neighbour folded back onto this triangle's own corner.
    for (const MeshTriangle& t : data.triangles) {
        for (i32 k = 0; k < 3; ++k) {
            if (t.vertex[k] < 0 || t.vertex[k] >= vertexCount || t.adjacent[k] < -1 ||
                t.adjacent[k] >= vertexCount) {
                return false;
            }
        }
    }
    // Children always sit at higher indices, so one forward pass bounds every node's depth; the
    // descent's stack holds at most depth + 1 entries of its fixed 128. It also refuses a child
    // with two parents (`payload == 1` names the left child twice): the walk would visit that
    // subtree once per path, which grows exponentially with depth.
    Vector<i32> depth(static_cast<usize>(nodeCount), 0);
    if (nodeCount > 0) {
        depth[0] = 1;
    }
    for (i64 i = 0; i < nodeCount; ++i) {
        const MeshNode& node = data.nodes[static_cast<usize>(i)];
        const i32 d = depth[static_cast<usize>(i)];
        if (d == 0) {
            continue;  // unreachable from the root
        }
        if (d >= 127) {
            return false;
        }
        if (node.IsLeaf()) {
            if (node.payload < 0 || node.payload + i64{node.triangleCount} > triangleCount) {
                return false;
            }
            continue;
        }
        if (node.payload < 1 || i + node.payload >= nodeCount || i + 1 >= nodeCount) {
            return false;
        }
        for (const i64 child : {i + 1, i + node.payload}) {
            if (depth[static_cast<usize>(child)] != 0) {
                return false;
            }
            depth[static_cast<usize>(child)] = d + 1;
        }
    }
    return true;
}

}  // namespace

bool TreeMesh::Create(const MeshData& data, f32 scale) {
    if (!IsValidMesh(data, scale)) {
        *this = TreeMesh{};
        return false;
    }
    data_ = data;
    scale_ = scale;
    inverseScale_ = 1.0f / scale;
    triangleCount_ = static_cast<i32>(data.triangles.size());
    return true;
}

void TreeMesh::ApplyScale(f32 scale) {
    const f32 scaled = scale_ * scale;
    if (!(scaled > 0.0f) || !std::isfinite(scaled)) {
        return;  // a scale Create would refuse
    }
    scale_ = scaled;
    inverseScale_ = 1.0f / scale_;
}

Triangle TreeMesh::GetTriangle(i32 index) const {
    Triangle t;
    if (index < 0 || index >= triangleCount_) {
        return t;
    }
    const MeshTriangle& source = data_.triangles[static_cast<usize>(index)];
    const auto place = [&](i32 vertex) {
        return data_.vertices[static_cast<usize>(vertex)] * scale_;
    };
    t.v1 = place(source.vertex[0]);
    t.v2 = place(source.vertex[1]);
    t.v3 = place(source.vertex[2]);
    return t;
}

Triangle TreeMesh::GetTriangleFull(i32 index) const {
    Triangle t = GetTriangle(index);
    if (index < 0 || index >= triangleCount_) {
        return t;
    }
    const MeshTriangle& source = data_.triangles[static_cast<usize>(index)];
    const Vec4 corner[3] = {t.v1, t.v2, t.v3};
    for (i32 k = 0; k < 3; ++k) {
        const i32 neighbour = source.adjacent[k];
        t.adjacentId[static_cast<usize>(k)] = neighbour;
        t.vertexId[static_cast<usize>(k)] = source.vertex[k];
        if (neighbour < 0) {
            // An open edge still gets a vertex written, and it is a corner of this triangle --
            // so the edge plane built from it degenerates rather than pointing somewhere
            // arbitrary. Which corner is not the obvious one: edge k falls back to corner k+2.
            t.adjacent[static_cast<usize>(k)] = corner[(k + 2) % 3];
            t.hasAdjacent[static_cast<usize>(k)] = false;
        } else {
            t.adjacent[static_cast<usize>(k)] =
                data_.vertices[static_cast<usize>(neighbour)] * scale_;
            t.hasAdjacent[static_cast<usize>(k)] = true;
        }
    }
    t.index = index;
    t.material = source.material;
    return t;
}

void TreeMesh::Query(const Aabb& bounds, u16 mask, Vector<i32>& out) const {
    if (data_.nodes.empty() || data_.treeDepth >= 128) {
        return;
    }
    // Into the mesh's own space once, rather than lifting every node out of it.
    const Vec4 queryLower = bounds.lower * inverseScale_;
    const Vec4 queryUpper = bounds.upper * inverseScale_;
    const Vec4 centre = (queryUpper + queryLower) * 0.5f;
    const Vec4 half = (queryUpper - queryLower) * 0.5f;

    const MeshNode* stack[128];
    i32 top = 0;
    stack[top++] = data_.nodes.data();

    while (top > 0) {
        const MeshNode* node = stack[--top];
        // dmTreeMesh::Query's node test (WoW 0x1434AA2C0), so a -0 or NaN bound meets the nodes
        // the engine's does.
        if ((mask & node->mask) == 0 || Apart(queryUpper - Lower(*node)) ||
            Apart(Upper(*node) - queryLower)) {
            continue;
        }
        if (!node->IsLeaf()) {
            // Right child below, left child on top: the left subtree is descended first.
            stack[top++] = node + node->payload;
            stack[top++] = node + 1;
            continue;
        }
        for (i32 i = 0; i < node->triangleCount; ++i) {
            const i32 index = node->payload + i;
            const MeshTriangle& source = data_.triangles[static_cast<usize>(index)];
            if ((mask & source.mask) == 0) {
                continue;
            }
            if (TriangleOverlapsBox(data_.vertices[static_cast<usize>(source.vertex[0])],
                                    data_.vertices[static_cast<usize>(source.vertex[1])],
                                    data_.vertices[static_cast<usize>(source.vertex[2])], centre,
                                    half)) {
                out.push_back(index);
            }
        }
    }
}

bool TreeMesh::RayCast(const RayCastInput& input, const Transform& xf,
                       RayCastOutput& out) const {
    const auto finite = [](const Vec4& v) {
        return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
    };
    if (!finite(input.p1) || !finite(input.p2) || !std::isfinite(input.maxFraction) ||
        !finite(xf.position) || !finite(xf.rotation) || !std::isfinite(xf.rotation.w)) {
        return false;
    }
    // The world cast's mesh walk with nothing swept, from the same local segment, so the two
    // answer alike to the bit.
    const Vec4& q = xf.rotation;
    const Vec4 conj{-q.x, -q.y, -q.z, q.w};
    const Vec4 inverse = Vec4::Splat(inverseScale_);
    CastInput local;
    local.p1 = inverse * QuatRotate(conj, input.p1 - xf.position);
    local.p2 = QuatRotate(conj, input.p2 - xf.position) * inverse;
    local.maxFraction = input.maxFraction;
    CastHit hit;
    i32 index = -1;
    if (!CastMesh(data_, local, Vec4{}, input.mask, hit, index)) {
        return false;
    }
    out.fraction = hit.fraction;
    out.normal = QuatRotate(q, hit.normal);
    out.triangle = index;
    out.material = data_.triangles[static_cast<usize>(index)].material;
    return true;
}

Aabb TreeMesh::GetAabb(const Transform& xf, f32 radius) const {
    // The root's box, carried as an oriented box: centre placed as dmFixture::GetAABB places a
    // point (WoW 0x14349C500), half extents through the absolute rotation. A mesh without nodes
    // is the zero box, as both modern engines read a null node pointer.
    Vec4 lower{};
    Vec4 upper{};
    if (!data_.nodes.empty()) {
        lower = Lower(data_.nodes.front()) * scale_;
        upper = Upper(data_.nodes.front()) * scale_;
    }
    const Vec4 half = (upper - lower) * 0.5f;
    const Mtx rotation = SolverRotation(xf.rotation);
    const Vec4 centre = PlacePoint(rotation, xf.position, (upper + lower) * 0.5f);
    const Vec4 reach = Abs3(rotation.c[0]) * half.x + Abs3(rotation.c[1]) * half.y +
                       Abs3(rotation.c[2]) * half.z;
    // The radius joins the reach, not the bounds: `centre + reach + 0` would turn a -0 bound +0.
    const Vec4 pad = reach + Vec4::Splat(radius);
    return Aabb{centre - pad, centre + pad};
}

namespace {

struct BuildContext {
    std::span<const Vec4> vertices;
    const Vector<MeshTriangle>* triangles;
    Vector<i32> order;
    Vector<MeshNode> nodes;
};

void BoundsOf(const BuildContext& ctx, i32 begin, i32 end, Vec4& lower, Vec4& upper,
              u16& mask) {
    lower = constants::kMaxFloat;
    upper = -constants::kMaxFloat;
    mask = 0;
    for (i32 i = begin; i < end; ++i) {
        const MeshTriangle& t =
            (*ctx.triangles)[static_cast<usize>(ctx.order[static_cast<usize>(i)])];
        mask = static_cast<u16>(mask | t.mask);
        for (i32 k = 0; k < 3; ++k) {
            const Vec4& p = ctx.vertices[static_cast<usize>(t.vertex[k])];
            lower = Min3(lower, p);
            upper = Max3(upper, p);
        }
    }
}

Vec4 CentroidOf(const BuildContext& ctx, i32 triangle) {
    const MeshTriangle& t = (*ctx.triangles)[static_cast<usize>(triangle)];
    const Vec4 sum = ctx.vertices[static_cast<usize>(t.vertex[0])] +
                     ctx.vertices[static_cast<usize>(t.vertex[1])] +
                     ctx.vertices[static_cast<usize>(t.vertex[2])];
    return sum * constants::kOneThird.x;
}

void SetBounds(MeshNode& node, const Vec4& lower, const Vec4& upper, u16 mask) {
    node.lower[0] = lower.x;
    node.lower[1] = lower.y;
    node.lower[2] = lower.z;
    node.upper[0] = upper.x;
    node.upper[1] = upper.y;
    node.upper[2] = upper.z;
    node.mask = mask;
}

/// Returns the index of the node it wrote. Children are emitted so that the left one is
/// immediately after its parent, which is what lets the encoding leave its index implicit.
i32 BuildRange(BuildContext& ctx, i32 begin, i32 end) {
    const i32 self = static_cast<i32>(ctx.nodes.size());
    ctx.nodes.emplace_back();

    Vec4 lower;
    Vec4 upper;
    u16 mask = 0;
    BoundsOf(ctx, begin, end, lower, upper, mask);

    const i32 count = end - begin;
    if (count <= kMaxLeafTriangles) {
        MeshNode& leaf = ctx.nodes[static_cast<usize>(self)];
        SetBounds(leaf, lower, upper, mask);
        leaf.payload = begin;
        leaf.triangleCount = static_cast<u8>(count);
        return self;
    }

    const Vec4 extent = upper - lower;
    const i32 axis = extent.x > extent.y ? (extent.x > extent.z ? 0 : 2)
                                        : (extent.y > extent.z ? 1 : 2);
    const auto key = [&](i32 triangle) {
        const Vec4 c = CentroidOf(ctx, triangle);
        return axis == 0 ? c.x : (axis == 1 ? c.y : c.z);
    };
    const i32 middle = begin + count / 2;
    std::nth_element(ctx.order.begin() + begin, ctx.order.begin() + middle,
                     ctx.order.begin() + end,
                     [&](i32 a, i32 b) { return key(a) < key(b); });

    BuildRange(ctx, begin, middle);
    const i32 right = BuildRange(ctx, middle, end);

    MeshNode& node = ctx.nodes[static_cast<usize>(self)];
    SetBounds(node, lower, upper, mask);
    node.payload = right - self;
    node.axis = static_cast<u8>(axis);
    node.triangleCount = 0;
    return self;
}

}  // namespace

Vector<MeshNode> BuildTree(std::span<const Vec4> vertices,
                                Vector<MeshTriangle>& triangles) {
    // Adjacency first. Each edge is keyed by direction, a -> b, and matches only its reverse,
    // b -> a: a link needs exactly one use of each, on two different triangles. Everything else
    // is open, whatever the input carried -- an edge nobody shares, one shared by three or more
    // faces (there is no single neighbour for the internal-edge fix to name), and one two faces
    // run the same way (a duplicate, or a neighbour wound the other way).
    struct EdgeUse {
        i32 triangle;
        i32 edge;
        i32 count;
    };
    const i32 count = static_cast<i32>(triangles.size());
    const auto key = [&](i32 i, i32 k) {
        const MeshTriangle& t = triangles[static_cast<usize>(i)];
        return std::pair<i32, i32>{t.vertex[k], t.vertex[(k + 1) % 3]};
    };
    Map<std::pair<i32, i32>, EdgeUse> uses;
    for (i32 i = 0; i < count; ++i) {
        for (i32 k = 0; k < 3; ++k) {
            ++uses.try_emplace(key(i, k), EdgeUse{i, k, 0}).first->second.count;
        }
    }
    for (i32 i = 0; i < count; ++i) {
        for (i32 k = 0; k < 3; ++k) {
            const auto [a, b] = key(i, k);
            const auto reverse = uses.find({b, a});
            const bool linked = a != b && uses.find({a, b})->second.count == 1 &&
                                reverse != uses.end() && reverse->second.count == 1 &&
                                reverse->second.triangle != i;
            // The neighbour's far corner: the vertex of the other triangle not on this edge.
            triangles[static_cast<usize>(i)].adjacent[k] =
                linked ? triangles[static_cast<usize>(reverse->second.triangle)]
                             .vertex[(reverse->second.edge + 2) % 3]
                       : -1;
        }
    }

    if (triangles.empty()) {
        return {};
    }

    BuildContext ctx;
    ctx.vertices = vertices;
    ctx.triangles = &triangles;
    ctx.order.resize(triangles.size());
    std::iota(ctx.order.begin(), ctx.order.end(), 0);

    BuildRange(ctx, 0, static_cast<i32>(triangles.size()));

    // Leaves index a contiguous run, so the triangles have to end up in the order the split
    // produced rather than the order they were authored in.
    Vector<MeshTriangle> reordered;
    reordered.reserve(triangles.size());
    for (i32 index : ctx.order) {
        reordered.push_back(triangles[static_cast<usize>(index)]);
    }
    // No index needs rewriting alongside: adjacency names *vertices*, not triangles, so moving a
    // triangle does not invalidate anyone's neighbour.
    triangles = std::move(reordered);
    return ctx.nodes;
}

}  // namespace snowball
