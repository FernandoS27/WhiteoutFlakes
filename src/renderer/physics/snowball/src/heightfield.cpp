#include "snowball/heightfield.h"

#include <algorithm>
#include <cmath>
#include "snowball/alloc.h"

namespace snowball {
namespace {

/// Which cell a triangle index falls in, and which half of it.
struct Cell {
    i32 row{0};
    i32 column{0};
    bool second{false};
};

Cell CellOf(const HeightField& field, i32 index) {
    const i32 cell = index >> 1;
    // countY is the *column* count, so `countY - 1` cells fit across a row. Dividing by countX
    // instead transposes the whole field and still produces a plausible surface.
    return Cell{cell / (field.countY - 1), cell % (field.countY - 1), (index & 1) != 0};
}

/// The lattice coordinate `offset` grid steps from cell index `cell`, summed from the cell as the
/// engine sums it -- `c g + g`, `c g - g`, `(c g + g) + g` -- which rounds differently from
/// `(c + 1) g` whenever the grid scale is not a power of two (dmMesh::GetTriangleFull,
/// WoW 0x1434AAC70).
f32 Lattice(i32 cell, i32 offset, f32 g) {
    const f32 base = static_cast<f32>(cell) * g;
    switch (offset) {
        case -1: return base - g;
        case 1: return base + g;
        case 2: return (base + g) + g;
        default: return base;
    }
}

/// The vertex `dRow`, `dColumn` steps from the corner of cell (`row`, `column`).
Vec4 Corner(const HeightField& field, i32 row, i32 dRow, i32 column, i32 dColumn) {
    return Vec4{Lattice(row, dRow, field.gridScale), Lattice(column, dColumn, field.gridScale),
                field.HeightAt(row + dRow, column + dColumn), 0.0f};
}

/// A neighbour vertex: positioned where the lattice says, but sampled from the nearest cell that
/// exists. The two disagree only outside the grid, which is exactly the border case.
Vec4 Phantom(const HeightField& field, i32 row, i32 dRow, i32 column, i32 dColumn) {
    const i32 sampleRow = std::clamp(row + dRow, 0, field.countX - 1);
    const i32 sampleColumn = std::clamp(column + dColumn, 0, field.countY - 1);
    return Vec4{Lattice(row, dRow, field.gridScale), Lattice(column, dColumn, field.gridScale),
                field.HeightAt(sampleRow, sampleColumn), 0.0f};
}

/// Vertex identity in the lattice, offset by one row and one column so that the phantom
/// neighbours off the low edge stay non-negative and distinct.
i32 VertexId(const HeightField& field, i32 row, i32 column) {
    return (row + 1) * field.countY + column + 1;
}

bool InRange(const HeightField& field, i32 index) {
    return field.IsValid() && index >= 0 && index < field.TriangleCount();
}

/// In range and not a hole: the cells a triangle getter writes anything for.
bool Solid(const HeightField& field, i32 index) {
    if (!InRange(field, index)) {
        return false;
    }
    const i32 cell = index >> 1;
    return !field.IsHoleAt(cell / (field.countY - 1), cell % (field.countY - 1));
}

/// The fixed pad modern Domino puts on a height field's bounds -- linearSlop.
constexpr f32 kBoundsPad = 0.005f;

/// SSE's minps and maxps: the second operand wins a tie and a NaN. The tie decides the sign of
/// a zero bound, which `Apart` reads.
Vec4 MinPs(const Vec4& a, const Vec4& b) {
    return {a.x < b.x ? a.x : b.x, a.y < b.y ? a.y : b.y, a.z < b.z ? a.z : b.z, 0.0f};
}

Vec4 MaxPs(const Vec4& a, const Vec4& b) {
    return {a.x > b.x ? a.x : b.x, a.y > b.y ? a.y : b.y, a.z > b.z ? a.z : b.z, 0.0f};
}

/// The engine's overlap test reads the sign bits of the gaps rather than comparing: a gap of -0
/// (a -0 bound against a +0 edge) is apart, and a NaN gap goes by its sign.
bool Apart(const Vec4& gap) {
    return std::signbit(gap.x) || std::signbit(gap.y) || std::signbit(gap.z);
}

}  // namespace

bool HeightFieldIsFinite(const HeightField& field) {
    for (const HeightSample& s : field.samples) {
        if (!std::isfinite(s.height)) {
            return false;
        }
    }
    return true;
}

Triangle HeightFieldTriangle(const HeightField& field, i32 index) {
    Triangle t;
    if (!Solid(field, index)) {
        return t;
    }
    const Cell c = CellOf(field, index);
    const Vec4 a = Corner(field, c.row, 0, c.column, 0);
    const Vec4 b = Corner(field, c.row, 1, c.column, 0);
    const Vec4 d = Corner(field, c.row, 1, c.column, 1);
    const Vec4 e = Corner(field, c.row, 0, c.column, 1);

    if (field.SplitsLowHigh(c.row, c.column)) {
        // Split a-d: the diagonal runs from the cell's low corner to its high one.
        t.v1 = a;
        t.v2 = c.second ? d : b;
        t.v3 = c.second ? e : d;
    } else {
        // Split b-e, the other way, so neighbouring cells never share a diagonal direction.
        t.v1 = c.second ? b : a;
        t.v2 = c.second ? d : b;
        t.v3 = e;
    }
    return t;
}

Triangle HeightFieldTriangleFull(const HeightField& field, i32 index) {
    Triangle t = HeightFieldTriangle(field, index);
    if (!Solid(field, index)) {
        return t;
    }
    const Cell c = CellOf(field, index);
    const i32 r = c.row;
    const i32 k = c.column;

    // Edge k runs from vertex k to vertex k+1, and its neighbour is either the cell's other half
    // (across the shared diagonal) or the far corner of the cell over that edge.
    if (field.SplitsLowHigh(r, k)) {
        if (!c.second) {                                          // (a, b, d)
            t.adjacent = {Phantom(field, r, 1, k, -1), Phantom(field, r, 2, k, 0),
                          Corner(field, r, 0, k, 1)};
            t.adjacentId = {VertexId(field, r + 1, k - 1), VertexId(field, r + 2, k),
                            VertexId(field, r, k + 1)};
            t.vertexId = {VertexId(field, r, k), VertexId(field, r + 1, k),
                          VertexId(field, r + 1, k + 1)};
        } else {                                                  // (a, d, e)
            t.adjacent = {Corner(field, r, 1, k, 0), Phantom(field, r, 0, k, 2),
                          Phantom(field, r, -1, k, 1)};
            t.adjacentId = {VertexId(field, r + 1, k), VertexId(field, r, k + 2),
                            VertexId(field, r - 1, k + 1)};
            t.vertexId = {VertexId(field, r, k), VertexId(field, r + 1, k + 1),
                          VertexId(field, r, k + 1)};
        }
    } else {
        if (!c.second) {                                          // (a, b, e)
            t.adjacent = {Phantom(field, r, 0, k, -1), Corner(field, r, 1, k, 1),
                          Phantom(field, r, -1, k, 0)};
            t.adjacentId = {VertexId(field, r, k - 1), VertexId(field, r + 1, k + 1),
                            VertexId(field, r - 1, k)};
            t.vertexId = {VertexId(field, r, k), VertexId(field, r + 1, k),
                          VertexId(field, r, k + 1)};
        } else {                                                  // (b, d, e)
            t.adjacent = {Phantom(field, r, 2, k, 1), Phantom(field, r, 1, k, 2),
                          Corner(field, r, 0, k, 0)};
            t.adjacentId = {VertexId(field, r + 2, k + 1), VertexId(field, r + 1, k + 2),
                            VertexId(field, r, k)};
            t.vertexId = {VertexId(field, r + 1, k), VertexId(field, r + 1, k + 1),
                          VertexId(field, r, k + 1)};
        }
    }
    // Unconditional: a height field always answers with three neighbours, inventing them at the
    // border rather than reporting an open edge.
    t.hasAdjacent = {true, true, true};
    t.index = index;
    t.material = field.MaterialAt(r, k);
    return t;
}

i32 HeightFieldMaterial(const HeightField& field, i32 index) {
    if (!Solid(field, index)) {
        return -1;
    }
    const Cell c = CellOf(field, index);
    // Both halves of a cell carry the cell's material, taken from its low corner's sample.
    return field.MaterialAt(c.row, c.column);
}

void HeightFieldQuery(const HeightField& field, const Aabb& bounds, Vector<i32>& out) {
    if (!field.IsValid()) {
        return;
    }
    const f32 inverse = 1.0f / field.gridScale;
    // Clamped just past the grid: those cells are skipped anyway, and a huge or non-finite bound
    // must neither overflow the conversion nor walk billions of empty cells.
    const auto cell = [](f32 v, i32 count) {
        const f32 f = std::floor(v);
        return !(f > -1.0f) ? -1 : f < static_cast<f32>(count) ? static_cast<i32>(f) : count;
    };
    const i32 rowLo = cell(bounds.lower.x * inverse, field.countX);
    const i32 rowHi = cell(bounds.upper.x * inverse, field.countX);
    const i32 columnLo = cell(bounds.lower.y * inverse, field.countY);
    const i32 columnHi = cell(bounds.upper.y * inverse, field.countY);

    for (i32 row = rowLo; row <= rowHi; ++row) {
        if (row < 0 || row > field.countX - 2) {
            continue;
        }
        for (i32 column = columnLo; column <= columnHi; ++column) {
            if (column < 0 || column > field.countY - 2 || field.IsHoleAt(row, column)) {
                continue;
            }
            // The cell's full box, heights included, over its corners a (row, column),
            // e (row, column+1), b (row+1, column) and d (row+1, column+1), each min and max in
            // dmHeightField::Query's order (WoW 0x1434AB880).
            const f32 g = field.gridScale;
            const f32 x0 = static_cast<f32>(row) * g;
            const f32 y0 = static_cast<f32>(column) * g;
            const f32 x1 = g + x0;
            const f32 y1 = g + y0;
            const Vec4 a{x0, y0, field.HeightAt(row, column), 0.0f};
            const Vec4 e{x0, y1, field.HeightAt(row, column + 1), 0.0f};
            const Vec4 b{x1, y0, field.HeightAt(row + 1, column), 0.0f};
            const Vec4 d{x1, y1, field.HeightAt(row + 1, column + 1), 0.0f};
            const Vec4 low = MinPs(MinPs(a, e), MinPs(b, d));
            const Vec4 high = MaxPs(MaxPs(a, e), MaxPs(b, d));
            if (Apart(bounds.upper - low) || Apart(high - bounds.lower)) {
                continue;
            }
            const i32 base = 2 * (row * (field.countY - 1) + column);
            out.push_back(base);
            out.push_back(base + 1);
        }
    }
}

Aabb HeightFieldAabb(const HeightField& field, const Transform& xf, f32 radius) {
    Aabb bounds{constants::kMaxFloat, -constants::kMaxFloat};
    const Mtx rotation = SolverRotation(xf.rotation);
    // Unguarded on the counts, as the engine is, but never past the samples actually present.
    const bool readable = field.countX > 0 && field.countY > 0 &&
                          field.samples.size() >= static_cast<usize>(field.countX) *
                                                      static_cast<usize>(field.countY);
    for (i32 row = 0; readable && row < field.countX; ++row) {
        for (i32 column = 0; column < field.countY; ++column) {
            const Vec4 p = PlacePoint(rotation, xf.position, Corner(field, row, 0, column, 0));
            // dmShape::GetAABB (0x1434AB510): the new point wins a tie and a NaN.
            bounds.lower = MinPs(bounds.lower, p);
            bounds.upper = MaxPs(bounds.upper, p);
        }
    }
    bounds.lower = bounds.lower - Vec4::Splat(kBoundsPad + radius);
    bounds.upper = bounds.upper + Vec4::Splat(kBoundsPad + radius);
    return bounds;
}

}  // namespace snowball
