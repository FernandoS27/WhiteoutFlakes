//===----------------------------------------------------------------------===//
// shape_cast.cpp -- Diablo IV's per-shape cast routines (see shape_cast.h). Each follows the
// disassembly's association order; the float32 reference they were checked against sits with
// the spec in the review fix plan's F10 record.
//===----------------------------------------------------------------------===//
#include "snowball/shape_cast.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace snowball {
namespace {

constexpr f32 kTiny = 1.1754943508222875e-35f;   // 0x057A0000
constexpr f32 kEpsilon = 1.1920929e-07f;         // 0x34000000
constexpr f32 kRayRadius = 0.005f;               // at most this, a hull or triangle takes a ray
constexpr f32 kCastFloor = 0.0099999998f;        // the GJK cast's radius floor; a hull's radius

/// minps / maxps: the second operand on a tie or a NaN.
f32 MinPs(f32 a, f32 b) { return a < b ? a : b; }
f32 MaxPs(f32 a, f32 b) { return a > b ? a : b; }

f32 Rsq(f32 x) { return 1.0f / std::sqrt(x); }

/// A cast that starts inside: `p1`, `towards` normalised, fraction 0 -- or nothing.
bool Inside(const CastInput& in, const Vec4& towards, CastHit& out) {
    if (!in.reportInitialOverlap) {
        return false;
    }
    Vec4 n = towards;
    const f32 nn = Dot3(n, n);
    if (nn > kTiny) {
        n = n * Rsq(nn);
    }
    out = CastHit{in.p1, n, 0.0f};
    return true;
}

/// The input's shape through the GJK cast against `core` (radius `radius`) at `xf`. With no
/// vertices of its own the cast sweeps the point `p1`, placed at the origin.
bool CastConvex(std::span<const Vec4> core, f32 radius, const Transform& xf,
                const CastInput& in, CastHit& out) {
    const bool shaped = !in.vertices.empty();
    const Vec4 point[1] = {in.p1};
    Transform xfB;
    xfB.position = shaped ? in.p1 : Vec4{};
    xfB.rotation = shaped ? in.rotation : constants::kQuatIdentity;
    return GjkCast(core, radius, xf, shaped ? in.vertices : std::span<const Vec4>(point),
                   MaxPs(kCastFloor, in.radius), xfB, in.p2 - in.p1, in.maxFraction,
                   in.reportInitialOverlap, out);
}

/// Hulls and triangles take the plane or triple-product ray only for a bare ray.
bool RayOnly(const CastInput& in) { return in.radius <= kRayRadius && in.vertices.empty(); }

Vec4 MinPs3(const Vec4& a, const Vec4& b) {
    return {MinPs(a.x, b.x), MinPs(a.y, b.y), MinPs(a.z, b.z), 0.0f};
}

Vec4 MaxPs3(const Vec4& a, const Vec4& b) {
    return {MaxPs(a.x, b.x), MaxPs(a.y, b.y), MaxPs(a.z, b.z), 0.0f};
}

/// A cast's segment and its bounds up to the current fraction, re-bounded after every hit.
struct Segment {
    Vec4 p1{};
    Vec4 d{};
    Vec4 ad{};
    Vec4 lower{};
    Vec4 upper{};

    explicit Segment(const CastInput& in)
        : p1(in.p1), d(in.p2 - in.p1), ad{std::fabs(d.x), std::fabs(d.y), std::fabs(d.z), 0.0f} {
        Clip(in.maxFraction);
    }

    void Clip(f32 fraction) {
        const Vec4 end = d * fraction + p1;
        lower = MinPs3(p1, end);
        upper = MaxPs3(p1, end);
    }

    /// Does it reach a mesh node's or a height-field cell's box? Bounds first, then the three
    /// segment/box separating axes with no slop, where the world walk allows 0.005.
    bool Reaches(const Vec4& boxLower, const Vec4& boxUpper) const {
        const Vec4 a = upper - boxLower;
        const Vec4 b = boxUpper - lower;
        if (std::signbit(a.x) || std::signbit(a.y) || std::signbit(a.z) ||
            std::signbit(b.x) || std::signbit(b.y) || std::signbit(b.z)) {
            return false;
        }
        const Vec4 h = (boxUpper - boxLower) * 0.5f;
        const Vec4 cr = Cross3(p1 - (boxUpper + boxLower) * 0.5f, d);
        return !(0.0f < std::fabs(cr.x) - (h.y * ad.z + ad.y * h.z) ||
                 0.0f < std::fabs(cr.y) - (h.z * ad.x + ad.z * h.x) ||
                 0.0f < std::fabs(cr.z) - (h.x * ad.y + ad.x * h.y));
    }
};

/// How far off the grid, in cells, a height-field walk keeps stepping the way D4's does.
constexpr i32 kWalkMargin = 16384;

/// D4's float-to-cell conversion: cvttss2si, then one down for a negative fraction. Out of the
/// int range (NaN included) it is the instruction's INT_MIN.
i32 CellFloor(f32 v) {
    if (!(v >= -2147483648.0f && v < 2147483648.0f)) {
        return std::numeric_limits<i32>::min();
    }
    const i32 t = static_cast<i32>(v);
    return static_cast<f32>(t) == v || !(v < 0.0f) ? t : t - 1;
}

/// One axis of the height-field walk: the swept footprint's leading edge runs `lead` -> `end`
/// through cells `cell` -> `last`, entering the next one at fraction `next`, and each step
/// visits the strip back to the trailing edge, `width` behind.
struct FieldLane {
    f32 lead{0.0f};
    f32 end{0.0f};
    f32 width{0.0f};
    i32 cell{0};
    i32 last{0};
    i32 step{0};
    f32 next{constants::kMaxFloat.x};
    f32 delta{0.0f};
    i32 trailing{0};
};

FieldLane SetUpLane(f32 from, f32 to, f32 inflate, f32 grid, f32 inverse) {
    FieldLane l;
    const bool back = !(to - from >= 0.0f);
    l.lead = back ? from - inflate : from + inflate;
    l.end = back ? to - inflate : to + inflate;
    l.width = back ? inflate * -2.0f : inflate + inflate;
    l.cell = CellFloor(inverse * l.lead);
    l.last = CellFloor(inverse * l.end);
    if (l.cell != l.last) {
        const f32 k = 1.0f / std::fabs(l.end - l.lead);
        l.step = l.cell < l.last ? 1 : -1;
        l.next = (l.step > 0 ? static_cast<f32>(l.cell + 1) * grid - l.lead
                             : l.lead - static_cast<f32>(l.cell) * grid) *
                 k;
        l.delta = k * grid;
    }
    l.trailing = CellFloor((l.lead - l.width) * inverse);
    return l;
}

/// Step `lane` into its next cell. The other lane's strip restarts where the footprint's
/// trailing edge was at the crossing -- divided by the grid there, not multiplied by its inverse.
void StepLane(FieldLane& lane, FieldLane& other, f32 grid) {
    const f32 crossing = (other.end - other.lead) * lane.next + other.lead;
    lane.next = lane.next + lane.delta;
    lane.cell += lane.step;
    lane.trailing = lane.cell;
    other.trailing = other.width == 0.0f ? other.cell : CellFloor((crossing - other.width) / grid);
}

}  // namespace

bool CastSphere(const Vec4& centre, f32 radius, const Transform& xf, const CastInput& in,
                CastHit& out) {
    if (!in.vertices.empty()) {
        const Vec4 core[1] = {centre};
        return CastConvex(core, radius, xf, in, out);
    }
    const f32 rs = radius + in.radius;
    const f32 rr = rs * rs;
    const Vec4 m = QuatInvRotate(xf.rotation, in.p1 - xf.position) - centre;
    if (Dot3(m, m) < rr) {
        return Inside(in, in.p2 - in.p1, out);
    }
    const Vec4 d = QuatInvRotate(xf.rotation, in.p2 - in.p1);
    const f32 ll = Dot3(d, d);
    if (!(ll > kTiny)) {
        return false;
    }
    const f32 length = std::sqrt(ll);
    const Vec4 dir = d * (1.0f / length);
    const f32 nb = -Dot3(dir, m);
    const Vec4 closest = dir * nb + m;
    const f32 dist2 = Dot3(closest, closest);
    if (rr < dist2) {
        return false;
    }
    const f32 t = nb - std::sqrt(rr - dist2);
    if (t < 0.0f || length * in.maxFraction < t) {
        return false;
    }
    const Vec4 hit = dir * t + m;
    const f32 hh = Dot3(hit, hit);
    const Vec4 n = hh > kTiny ? hit * Rsq(hh) : -dir;
    out.point = QuatRotate(xf.rotation, n * radius + centre) + xf.position;
    out.normal = QuatRotate(xf.rotation, n);
    out.fraction = MinPs((kTiny < std::fabs(length) ? 1.0f / length : 0.0f) * t, in.maxFraction);
    return true;
}

bool CastCapsule(const Vec4& p1, const Vec4& p2, f32 radius, const Transform& xf,
                 const CastInput& in, CastHit& out) {
    if (!in.vertices.empty()) {
        const Vec4 core[2] = {p1, p2};
        return CastConvex(core, radius, xf, in, out);
    }
    const Vec4 axis = p2 - p1;
    const f32 aa = Dot3(axis, axis);
    if (!(aa > kTiny)) {
        return CastSphere((p1 + p2) * 0.5f, radius, xf, in, out);
    }
    const f32 length = std::sqrt(aa);
    const Vec4 u = axis * (1.0f / length);
    const f32 rs = radius + in.radius;
    const f32 rr = rs * rs;
    const Vec4 m = QuatInvRotate(xf.rotation, in.p1 - xf.position) - p1;
    const f32 s = Dot3(u, m);
    const Vec4 perp = m - u * s;
    if (Dot3(perp, perp) < rr) {
        // Inside the infinite cylinder: inside the capsule, or past a cap.
        const Vec4 clamped = u * MaxPs(0.0f, MinPs(s, length));
        const Vec4 mm = m - clamped;
        if (!(Dot3(mm, mm) < rr)) {
            return CastSphere(clamped + p1, radius, xf, in, out);
        }
        return Inside(in, in.p2 - in.p1, out);
    }
    const Vec4 d = QuatInvRotate(xf.rotation, in.p2 - in.p1);
    const f32 dd = Dot3(d, d);
    if (!(dd > kTiny)) {
        return false;
    }
    const f32 dl = std::sqrt(dd);
    const Vec4 dir = d * (1.0f / dl);
    const f32 e = Dot3(d * in.maxFraction + m, u);
    if (s < -rs && e < -rs) {
        return false;
    }
    const f32 top = rs + length;
    if (top < s && top < e) {
        return false;
    }
    const f32 k = Dot3(dir, u);
    const f32 den = 1.0f - k * k;
    if (den < kEpsilon) {
        return false;   // parallel: a ray outside the radius never reaches the side
    }
    const f32 b = Dot3(dir, m);
    const f32 inv = kTiny < std::fabs(den) ? 1.0f / den : 0.0f;
    const f32 tt = (k * s - b) * inv;
    const Vec4 w = (dir * tt + m) - u * ((s - b * k) * inv);
    const f32 dist2 = Dot3(w, w);
    if (rr < dist2) {
        return false;
    }
    const f32 th = tt - std::sqrt((rr - dist2) * inv);
    const f32 along = th * k + s;
    if (along < 0.0f) {
        return CastSphere(p1, radius, xf, in, out);
    }
    if (length < along) {
        return CastSphere(p2, radius, xf, in, out);
    }
    if (th < 0.0f || in.maxFraction * dl < th) {
        return false;
    }
    const Vec4 hit = dir * th + m;
    const Vec4 radial = hit - u * along;
    const f32 r2 = Dot3(radial, radial);
    const Vec4 n = r2 > kTiny ? radial * Rsq(r2) : -dir;
    out.point = QuatRotate(xf.rotation, (p1 + hit) - n * in.radius) + xf.position;
    out.normal = QuatRotate(xf.rotation, n);
    out.fraction = MinPs(th / dl, in.maxFraction);
    return true;
}

bool CastPolytope(const Polytope& polytope, const Transform& xf, const CastInput& in,
                  CastHit& out) {
    if (!RayOnly(in)) {
        return CastConvex(polytope.hull.vertices, kCastFloor, xf, in, out);
    }
    const Vec4 p1 = QuatInvRotate(xf.rotation, in.p1 - xf.position);
    const Vec4 d = QuatInvRotate(xf.rotation, in.p2 - xf.position) - p1;
    f32 lower = 0.0f;
    f32 upper = in.maxFraction;
    i32 entered = -1;
    for (usize i = 0; i < polytope.hull.faces.size(); ++i) {
        const HullFace& face = polytope.hull.faces[i];
        const f32 num = face.offset - Dot3(face.normal, p1);
        const f32 den = Dot3(face.normal, d);
        if ((den * den + den * den) + den * den > kTiny) {
            if (den < 0.0f && num < den * lower) {
                lower = num / den;
                entered = static_cast<i32>(i);
            } else if (0.0f < den && num < den * upper) {
                upper = num / den;
            }
        } else if (num < 0.0f) {
            return false;
        }
        if (upper < lower) {
            return false;
        }
    }
    if (entered < 0) {
        return Inside(in, in.p1 - in.p2, out);
    }
    out.point = (in.p2 - in.p1) * lower + in.p1;
    out.normal = QuatRotate(xf.rotation, polytope.hull.faces[static_cast<usize>(entered)].normal);
    out.fraction = lower;
    return true;
}

bool CastTriangle(const Vec4& v1, const Vec4& v2, const Vec4& v3, const CastInput& in,
                  CastHit& out) {
    if (!RayOnly(in)) {
        const Vec4 core[3] = {v1, v2, v3};
        return CastConvex(core, kCastFloor, Transform{}, in, out);
    }
    const Vec4 d = in.p2 - in.p1;
    const Vec4 e1 = v1 - in.p1;
    const Vec4 e2 = v2 - in.p1;
    const Vec4 e3 = v3 - in.p1;
    // The segment passes inside all three edges: one-sided, and before any division.
    const f32 a = Dot3(Cross3(e3, e2), d);
    const f32 b = Dot3(Cross3(e1, e3), d);
    const f32 c = Dot3(Cross3(e2, e1), d);
    if (MinPs(MinPs(a, b), c) < 0.0f) {
        return false;
    }
    const Vec4 n = Cross3(v2 - v1, v3 - v1);
    const f32 den = -Dot3(n, d);
    if (den < kEpsilon) {
        return false;
    }
    const f32 t = -Dot3(n, e1) / den;   // the divide first, then the range
    if (!(0.0f <= t) || !(t <= in.maxFraction)) {
        return false;
    }
    out.point = d * t + in.p1;
    out.normal = n * Rsq(Dot3(n, n));
    out.fraction = t;
    return true;
}

bool CastMesh(const MeshData& mesh, const CastInput& in, const Vec4& inflate, u16 mask,
              CastHit& out, i32& triangle) {
    if (mesh.nodes.empty() || mesh.treeDepth >= 128) {
        return false;
    }
    CastInput local = in;
    Segment segment(local);
    bool found = false;
    i32 stack[128];
    i32 top = 0;
    stack[top++] = 0;
    while (top > 0) {
        const i32 index = stack[--top];
        const MeshNode& node = mesh.nodes[static_cast<usize>(index)];
        if ((mask & node.mask) == 0) {
            continue;
        }
        const Vec4 lower = Vec4{node.lower[0], node.lower[1], node.lower[2], 0.0f} - inflate;
        const Vec4 upper = Vec4{node.upper[0], node.upper[1], node.upper[2], 0.0f} + inflate;
        if (!segment.Reaches(lower, upper)) {
            continue;
        }
        if (!node.IsLeaf()) {
            // The near child on top: the left one when the segment runs up the split axis.
            const f32 lane[3] = {segment.d.x, segment.d.y, segment.d.z};
            const bool forward = 0.0f < lane[node.axis % 3];
            stack[top++] = forward ? index + node.payload : index + 1;
            stack[top++] = forward ? index + 1 : index + node.payload;
            continue;
        }
        for (i32 j = 0; j < node.triangleCount; ++j) {
            const MeshTriangle& t = mesh.triangles[static_cast<usize>(node.payload + j)];
            CastHit hit;
            if ((mask & t.mask) == 0 ||
                !CastTriangle(mesh.vertices[static_cast<usize>(t.vertex[0])],
                              mesh.vertices[static_cast<usize>(t.vertex[1])],
                              mesh.vertices[static_cast<usize>(t.vertex[2])], local, hit)) {
                continue;
            }
            out = hit;
            triangle = node.payload + j;
            found = true;
            local.maxFraction = hit.fraction;
            segment.Clip(local.maxFraction);
        }
    }
    return found;
}

bool CastHeightField(const HeightField& field, const CastInput& in, const Vec4& inflate,
                     CastHit& out, i32& triangle) {
    if (!field.IsValid()) {
        return false;
    }
    const f32 grid = field.gridScale;
    const f32 inverse = 1.0f / grid;
    CastInput local = in;
    Segment segment(local);

    // D4 steps through every cell the footprint's edge crosses, on the grid or off it. Here the
    // walk is re-based on the stretch of the segment whose footprint comes within kWalkMargin
    // cells of the grid, so a segment reaching far past it costs no more than one across it. A
    // segment inside the margin walks exactly as D4's does: re-basing moves the rounding of the
    // walk's fractions, which decides the corner cell a ray through a lattice point visits.
    // `enter + t * span` takes the walk's fractions back to the cast's.
    f32 enter = 0.0f;
    f32 exit = 1.0f;
    const f32 from[2] = {in.p1.x, in.p1.y};
    const f32 delta[2] = {segment.d.x, segment.d.y};
    const f32 margin = static_cast<f32>(kWalkMargin) * grid;
    const f32 low[2] = {-(inflate.x + margin), -(inflate.y + margin)};
    const f32 high[2] = {static_cast<f32>(field.countX + kWalkMargin) * grid + inflate.x,
                         static_cast<f32>(field.countY + kWalkMargin) * grid + inflate.y};
    for (i32 a = 0; a < 2; ++a) {
        if (delta[a] == 0.0f) {
            if (!(low[a] <= from[a] && from[a] <= high[a])) {
                return false;
            }
            continue;
        }
        const f32 t0 = (low[a] - from[a]) / delta[a];
        const f32 t1 = (high[a] - from[a]) / delta[a];
        enter = std::max(enter, std::min(t0, t1));
        exit = std::min(exit, std::max(t0, t1));
    }
    if (!(enter <= exit)) {
        return false;
    }
    const Vec4 start = enter > 0.0f ? segment.d * enter + in.p1 : in.p1;
    const Vec4 finish = exit < 1.0f ? segment.d * exit + in.p1 : in.p2;
    const f32 span = exit - enter;
    // Cells are numbered in ints: a footprint billions of cells across is refused, not walked.
    constexpr f32 kMaxCells = 1073741824.0f;
    const f32 reach = std::max(std::max(std::fabs(start.x), std::fabs(finish.x)) + inflate.x,
                               std::max(std::fabs(start.y), std::fabs(finish.y)) + inflate.y);
    if (!(reach * inverse < kMaxCells)) {
        return false;
    }

    bool found = false;
    const auto cast = [&](const Vec4& v1, const Vec4& v2, const Vec4& v3, i32 index) {
        CastHit hit;
        if (!CastTriangle(v1, v2, v3, local, hit)) {
            return false;
        }
        out = hit;
        triangle = index;
        found = true;
        local.maxFraction = hit.fraction;
        return true;
    };
    // One cell (D4 0x141A5B3D0): the box of its corners grown by the reach, tested as a mesh
    // node is, then its two triangles, the first clipping the second.
    const auto cell = [&](i32 row, i32 column) {
        if (field.IsHoleAt(row, column)) {
            return;
        }
        const f32 x0 = static_cast<f32>(row) * grid;
        const f32 y0 = static_cast<f32>(column) * grid;
        const Vec4 c00{x0, y0, field.HeightAt(row, column), 0.0f};
        const Vec4 c10{grid + x0, y0, field.HeightAt(row + 1, column), 0.0f};
        const Vec4 c01{x0, grid + y0, field.HeightAt(row, column + 1), 0.0f};
        const Vec4 c11{grid + x0, grid + y0, field.HeightAt(row + 1, column + 1), 0.0f};
        if (!segment.Reaches(MinPs3(MinPs3(c00, c01), MinPs3(c10, c11)) - inflate,
                             MaxPs3(MaxPs3(c00, c01), MaxPs3(c10, c11)) + inflate)) {
            return;
        }
        const i32 base = 2 * (row * (field.countY - 1) + column);
        const bool split = field.SplitsLowHigh(row, column);
        const bool first = cast(c00, c10, split ? c11 : c01, base);
        const bool second = split ? cast(c00, c11, c01, base + 1) : cast(c10, c11, c01, base + 1);
        if (first || second) {
            segment.Clip(local.maxFraction);
        }
    };

    FieldLane row = SetUpLane(start.x, finish.x, inflate.x, grid, inverse);
    FieldLane column = SetUpLane(start.y, finish.y, inflate.y, grid, inverse);
    for (;;) {
        // The strip from the trailing edge to the leading one, cut to the grid's cells.
        const i32 rowLo = std::max(std::min(row.trailing, row.cell), 0);
        const i32 rowHi = std::min(std::max(row.trailing, row.cell), field.countX - 2);
        const i32 columnLo = std::max(std::min(column.trailing, column.cell), 0);
        const i32 columnHi = std::min(std::max(column.trailing, column.cell), field.countY - 2);
        for (i32 r = rowLo; r <= rowHi; ++r) {
            for (i32 c = columnLo; c <= columnHi; ++c) {
                cell(r, c);
            }
        }
        // A cell entered a hundredth past the fraction is still visited.
        const f32 limit = local.maxFraction + 0.01f;
        if (enter + row.next * span > limit && enter + column.next * span > limit) {
            break;
        }
        // Ties step along x.
        if (row.next > column.next) {
            if (column.cell == column.last) {
                break;
            }
            StepLane(column, row, grid);
        } else {
            if (row.cell == row.last) {
                break;
            }
            StepLane(row, column, grid);
        }
    }
    return found;
}

}  // namespace snowball
