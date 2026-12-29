#include "card_atlas.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <numeric>

namespace whiteout::flakes::card_atlas {

namespace {

constexpr f32 kDegenerateArea = 1e-10f;
/// Texels inside a cell kept clear of the chart on every side.
constexpr u32 kGutter = 2;
/// Resolution of the grid a chart is rasterised into to find overlaps.
constexpr u32 kOverlapGrid = 64;

f32 SignedArea(const Vector2f& a, const Vector2f& b, const Vector2f& c) {
    return 0.5f * ((b.x - a.x) * (c.y - a.y) - (c.x - a.x) * (b.y - a.y));
}

/// Barycentrics of @p p in (a, b, c); false for a degenerate triangle.
bool Barycentric(const Vector2f& a, const Vector2f& b, const Vector2f& c, const Vector2f& p,
                 std::array<f32, 3>& l) {
    const f32 den = (b.x - a.x) * (c.y - a.y) - (c.x - a.x) * (b.y - a.y);
    if (std::abs(den) < 1e-20f) {
        return false;
    }
    l[1] = ((p.x - a.x) * (c.y - a.y) - (c.x - a.x) * (p.y - a.y)) / den;
    l[2] = ((b.x - a.x) * (p.y - a.y) - (p.x - a.x) * (b.y - a.y)) / den;
    l[0] = 1.0f - l[1] - l[2];
    return true;
}

struct Box {
    Vector2f lo{1e30f, 1e30f};
    Vector2f hi{-1e30f, -1e30f};
    void add(const Vector2f& p) {
        lo = {std::min(lo.x, p.x), std::min(lo.y, p.y)};
        hi = {std::max(hi.x, p.x), std::max(hi.y, p.y)};
    }
    f32 w() const { return hi.x - lo.x; }
    f32 h() const { return hi.y - lo.y; }
};

struct Card {
    std::vector<u32> triangles; ///< triangle indices (not vertex indices)
    u32 set = 0;                ///< the fold-free set it is parameterised by
    Box box;                    ///< in that set
    /// No set gives it any area: every corner samples one point, so the whole
    /// chart takes its cell's centre.
    bool collapsed = false;
    /// Its box's width runs down the cell and its height across.
    bool rotated = false;
    u32 cellW = 0, cellH = 0;
    u32 cellX = 0, cellY = 0;
    u32 cell = 0;               ///< which card's cell it draws in (itself unless a duplicate)
};

/// Where a point of @p card's chart lands in its cell, in texels from the
/// cell's inner corner (inside the gutter), @p inner being that inner size.
Vector2f CellPoint(const Card& card, const Vector2f& p, const Vector2f& inner) {
    const f32 s = (p.x - card.box.lo.x) / card.box.w();
    const f32 t = (p.y - card.box.lo.y) / card.box.h();
    return card.rotated ? Vector2f{t * inner.x, s * inner.y} : Vector2f{s * inner.x, t * inner.y};
}

/// The chart point at @p texel of the cell (texels from its inner corner).
Vector2f ChartPoint(const Card& card, const Vector2f& texel, const Vector2f& inner) {
    const f32 a = texel.x / inner.x;
    const f32 b = texel.y / inner.y;
    const f32 s = card.rotated ? b : a;
    const f32 t = card.rotated ? a : b;
    return {card.box.lo.x + s * card.box.w(), card.box.lo.y + t * card.box.h()};
}

std::vector<Card> Components(const Cards& cards) {
    const std::size_t vertexCount = cards.uvSets.empty() ? 0 : cards.uvSets[0].size();
    std::vector<u32> parent(vertexCount);
    std::iota(parent.begin(), parent.end(), 0u);
    const auto find = [&](u32 v) {
        while (parent[v] != v) {
            parent[v] = parent[parent[v]];
            v = parent[v];
        }
        return v;
    };
    const std::size_t triangleCount = cards.triangles.size() / 3;
    for (std::size_t t = 0; t < triangleCount; ++t) {
        const u32 root = find(cards.triangles[t * 3]);
        parent[find(cards.triangles[t * 3 + 1])] = root;
        parent[find(cards.triangles[t * 3 + 2])] = root;
    }
    std::map<u32, std::size_t> slot;
    std::vector<Card> out;
    for (std::size_t t = 0; t < triangleCount; ++t) {
        const u32 root = find(cards.triangles[t * 3]);
        auto [it, fresh] = slot.emplace(root, out.size());
        if (fresh) {
            out.emplace_back();
        }
        out[it->second].triangles.push_back(static_cast<u32>(t));
    }
    return out;
}

const Vector2f& Corner(const Cards& cards, u32 set, u32 triangle, u32 corner) {
    return cards.uvSets[set][cards.triangles[triangle * 3 + corner]];
}

/// The winding of triangle @p t in @p set: +1, -1, or 0 where it has no area.
int Winding(const Cards& cards, u32 set, u32 t) {
    const f32 a =
        SignedArea(Corner(cards, set, t, 0), Corner(cards, set, t, 1), Corner(cards, set, t, 2));
    return std::abs(a) < kDegenerateArea ? 0 : (a > 0.0f ? 1 : -1);
}

/// Calls @p claim with every cell of a coarse raster over @p box whose centre
/// lies inside triangle @p t of @p set, until it returns false. Strictly inside,
/// so neighbours sharing an edge never both claim a cell.
template <class Claim>
bool RasterCells(const Cards& cards, u32 set, u32 t, const Box& box, Claim&& claim) {
    const Vector2f& a = Corner(cards, set, t, 0);
    const Vector2f& b = Corner(cards, set, t, 1);
    const Vector2f& c = Corner(cards, set, t, 2);
    const auto cellOf = [](f32 v, f32 lo, f32 extent) {
        return std::clamp(static_cast<i32>(std::floor((v - lo) / extent * kOverlapGrid)), 0,
                          static_cast<i32>(kOverlapGrid) - 1);
    };
    const i32 x0 = cellOf(std::min({a.x, b.x, c.x}), box.lo.x, box.w());
    const i32 x1 = cellOf(std::max({a.x, b.x, c.x}), box.lo.x, box.w());
    const i32 y0 = cellOf(std::min({a.y, b.y, c.y}), box.lo.y, box.h());
    const i32 y1 = cellOf(std::max({a.y, b.y, c.y}), box.lo.y, box.h());
    for (i32 y = y0; y <= y1; ++y) {
        for (i32 x = x0; x <= x1; ++x) {
            const Vector2f p{box.lo.x + (x + 0.5f) / kOverlapGrid * box.w(),
                             box.lo.y + (y + 0.5f) / kOverlapGrid * box.h()};
            std::array<f32, 3> l;
            if (Barycentric(a, b, c, p, l) && l[0] > 1e-4f && l[1] > 1e-4f && l[2] > 1e-4f &&
                !claim(static_cast<u32>(y) * kOverlapGrid + static_cast<u32>(x))) {
                return false;
            }
        }
    }
    return true;
}

/// Where @p triangles lie in @p set, over the ones with area.
Box BoxOf(const Cards& cards, const std::vector<u32>& triangles, u32 set) {
    Box box;
    for (u32 t : triangles) {
        if (Winding(cards, set, t) != 0) {
            for (u32 c = 0; c < 3; ++c) {
                box.add(Corner(cards, set, t, c));
            }
        }
    }
    return box;
}

/// Whether @p triangles map one-to-one through @p set: every live triangle
/// winds the same way and no cell of a coarse raster is claimed twice.
bool FoldFree(const Cards& cards, const std::vector<u32>& triangles, u32 set, Box& box,
              f32& area) {
    int sign = 0;
    area = 0.0f;
    for (u32 t : triangles) {
        const int s = Winding(cards, set, t);
        if (s == 0) {
            continue;
        }
        if (sign != 0 && s != sign) {
            return false;
        }
        sign = s;
        area += std::abs(SignedArea(Corner(cards, set, t, 0), Corner(cards, set, t, 1),
                                    Corner(cards, set, t, 2)));
    }
    box = BoxOf(cards, triangles, set);
    if (sign == 0 || box.w() <= 0.0f || box.h() <= 0.0f) {
        return false;
    }
    std::vector<u8> claims(kOverlapGrid * kOverlapGrid, 0);
    for (u32 t : triangles) {
        if (Winding(cards, set, t) != 0 &&
            !RasterCells(cards, set, t, box, [&](u32 cell) { return ++claims[cell] == 1; })) {
            return false;
        }
    }
    return true;
}

/// Cuts @p triangles into charts @p set maps one-to-one. Each grows across
/// shared edges from a seed polygon, taking the next while it winds the same
/// way and claims no raster cell the chart already holds; a polygon with no
/// area joins a neighbouring chart. The raster spans the whole piece, so it can
/// miss an overlap finer than a cell: a chart that then fails the check over
/// its own, smaller box is cut again.
void CutCharts(const Cards& cards, const std::vector<u32>& triangles, u32 set,
               std::vector<Card>& out) {
    // Polygons, each the triangles one face was cut into.
    std::vector<std::vector<u32>> units;
    std::map<u32, std::size_t> unitOfFace;
    for (u32 t : triangles) {
        const u32 face = cards.faces.empty() ? t : cards.faces[t];
        const auto [it, fresh] = unitOfFace.emplace(face, units.size());
        if (fresh) {
            units.emplace_back();
        }
        units[it->second].push_back(t);
    }
    // +1 or -1; 0 with no area; 2 for a polygon that folds over itself.
    std::vector<int> winding(units.size(), 0);
    for (std::size_t u = 0; u < units.size(); ++u) {
        for (u32 t : units[u]) {
            const int s = Winding(cards, set, t);
            if (s != 0) {
                winding[u] = winding[u] == 0 || winding[u] == s ? s : 2;
            }
        }
    }
    std::map<std::pair<u32, u32>, std::vector<u32>> byEdge;
    for (std::size_t u = 0; u < units.size(); ++u) {
        for (u32 t : units[u]) {
            for (u32 k = 0; k < 3; ++k) {
                const u32 v0 = cards.triangles[t * 3 + k];
                const u32 v1 = cards.triangles[t * 3 + (k + 1) % 3];
                byEdge[{std::min(v0, v1), std::max(v0, v1)}].push_back(static_cast<u32>(u));
            }
        }
    }
    std::vector<std::vector<u32>> next(units.size());
    for (const auto& [edge, sharing] : byEdge) {
        for (u32 a : sharing) {
            for (u32 b : sharing) {
                if (a != b) {
                    next[a].push_back(b);
                }
            }
        }
    }

    const Box box = BoxOf(cards, triangles, set);
    std::vector<i32> chartOf(units.size(), -1);
    std::vector<std::vector<u32>> charts;
    for (u32 seed = 0; seed < units.size(); ++seed) {
        if (chartOf[seed] >= 0 || winding[seed] == 0) {
            continue;
        }
        const i32 chart = static_cast<i32>(charts.size());
        charts.emplace_back();
        std::vector<u8> claims(kOverlapGrid * kOverlapGrid, 0);
        std::vector<u32> queue{seed};
        for (std::size_t q = 0; q < queue.size(); ++q) {
            const u32 u = queue[q];
            if (chartOf[u] >= 0 ||
                (u != seed && (winding[u] != winding[seed] || winding[seed] == 2))) {
                continue;
            }
            std::vector<u32> cells;
            bool fits = true;
            for (u32 t : units[u]) {
                if (Winding(cards, set, t) == 0) {
                    continue;
                }
                fits = RasterCells(cards, set, t, box, [&](u32 cell) {
                    cells.push_back(cell);
                    return claims[cell] == 0;
                });
                if (!fits) {
                    break;
                }
            }
            if (!fits && u != seed) {
                continue;
            }
            for (u32 cell : cells) {
                claims[cell] = 1;
            }
            chartOf[u] = chart;
            charts[static_cast<std::size_t>(chart)].push_back(u);
            for (u32 n : next[u]) {
                if (chartOf[n] < 0) {
                    queue.push_back(n);
                }
            }
        }
    }
    for (bool grew = true; grew;) {
        grew = false;
        for (u32 u = 0; u < units.size(); ++u) {
            if (chartOf[u] >= 0) {
                continue;
            }
            for (u32 n : next[u]) {
                if (chartOf[n] >= 0) {
                    chartOf[u] = chartOf[n];
                    charts[static_cast<std::size_t>(chartOf[n])].push_back(u);
                    grew = true;
                    break;
                }
            }
        }
    }
    for (u32 u = 0; u < units.size(); ++u) {
        if (chartOf[u] < 0) {
            chartOf[u] = static_cast<i32>(charts.size());
            charts.push_back({u});
        }
    }

    for (const std::vector<u32>& chart : charts) {
        Card card;
        for (u32 u : chart) {
            card.triangles.insert(card.triangles.end(), units[u].begin(), units[u].end());
        }
        f32 area = 0.0f;
        if (FoldFree(cards, card.triangles, set, card.box, area)) {
            card.set = set;
            out.push_back(std::move(card));
        } else if (card.triangles.size() < triangles.size()) {
            CutCharts(cards, card.triangles, set, out);
        } else {
            // No smaller cut exists: a polygon that folds over itself keeps
            // the overlap, and one with no area in any set is a single point.
            card.set = set;
            card.box = BoxOf(cards, card.triangles, set);
            card.collapsed = card.box.w() <= 0.0f || card.box.h() <= 0.0f;
            out.push_back(std::move(card));
        }
    }
}

/// Texels the most detailed sampled set runs through across @p card's box, along
/// each of its axes: the mean over the chart of how fast the set's own UVs move
/// there. Each axis on its own, as a set can cross in one what the chart's set
/// barely moves in: an azerite shell is a sliver 0.05 wide of its first texture
/// and a whole tile of its second.
Vector2f DetailTexels(const Cards& cards, const Card& card, const Options& options) {
    Vector2f best{0.0f, 0.0f};
    for (u32 set = 0; set < cards.uvSets.size() && set < options.texelsPerSet.size(); ++set) {
        const auto [w, h] = options.texelsPerSet[set];
        if (w == 0 || h == 0) {
            continue;
        }
        Vector2f along{0.0f, 0.0f};
        f32 area = 0.0f;
        for (u32 t : card.triangles) {
            const Vector2f& a = Corner(cards, card.set, t, 0);
            const Vector2f& b = Corner(cards, card.set, t, 1);
            const Vector2f& c = Corner(cards, card.set, t, 2);
            const f32 twice = 2.0f * SignedArea(a, b, c);
            if (Winding(cards, card.set, t) == 0) {
                continue;
            }
            const Vector2f& p = Corner(cards, set, t, 0);
            const Vector2f& q = Corner(cards, set, t, 1);
            const Vector2f& r = Corner(cards, set, t, 2);
            const Vector2f d1{(q.x - p.x) * static_cast<f32>(w), (q.y - p.y) * static_cast<f32>(h)};
            const Vector2f d2{(r.x - p.x) * static_cast<f32>(w), (r.y - p.y) * static_cast<f32>(h)};
            // The texel gradient along each chart axis, times twice the area.
            const Vector2f alongX{d1.x * (c.y - a.y) - d2.x * (b.y - a.y),
                                  d1.y * (c.y - a.y) - d2.y * (b.y - a.y)};
            const Vector2f alongY{d2.x * (b.x - a.x) - d1.x * (c.x - a.x),
                                  d2.y * (b.x - a.x) - d1.y * (c.x - a.x)};
            along.x += std::hypot(alongX.x, alongX.y);
            along.y += std::hypot(alongY.x, alongY.y);
            area += std::abs(twice);
        }
        if (area > 0.0f) {
            best.x = std::max(best.x, along.x / area * card.box.w());
            best.y = std::max(best.y, along.y / area * card.box.h());
        }
    }
    return best;
}

/// Identical in every set, corner for corner: such cards draw the same pixels.
bool SameCard(const Cards& cards, const Card& a, const Card& b) {
    if (a.triangles.size() != b.triangles.size()) {
        return false;
    }
    for (std::size_t i = 0; i < a.triangles.size(); ++i) {
        for (u32 set = 0; set < cards.uvSets.size(); ++set) {
            for (u32 c = 0; c < 3; ++c) {
                const Vector2f& p = Corner(cards, set, a.triangles[i], c);
                const Vector2f& q = Corner(cards, set, b.triangles[i], c);
                if (std::abs(p.x - q.x) > 1e-5f || std::abs(p.y - q.y) > 1e-5f) {
                    return false;
                }
            }
        }
    }
    return true;
}

u32 RoundUp4(f32 v) {
    return (static_cast<u32>(std::ceil(std::max(v, 1.0f))) + 3u) & ~3u;
}

u32 NextPow2(u32 v) {
    u32 p = 1;
    while (p < v) {
        p <<= 1;
    }
    return p;
}

} // namespace

std::optional<Layout> Build(const Cards& cards, const Options& options, std::string& whyNot) {
    if (cards.uvSets.empty() || cards.triangles.size() < 3) {
        whyNot = "no geometry";
        return std::nullopt;
    }
    // What a cell keeps clear of its chart on each side.
    const u32 gutterX = kGutter + options.marginX;
    const u32 gutterY = kGutter + options.marginY;
    const std::vector<Card> components = Components(cards);
    std::vector<Card> list;
    for (Card card : components) {
        // Of the fold-free sets, the one whose chart fills its box best wastes the fewest texels.
        f32 bestFill = -1.0f;
        for (u32 set = 0; set < cards.uvSets.size(); ++set) {
            Box box;
            f32 area = 0.0f;
            if (FoldFree(cards, card.triangles, set, box, area) &&
                area / (box.w() * box.h()) > bestFill) {
                bestFill = area / (box.w() * box.h());
                card.set = set;
                card.box = box;
            }
        }
        if (bestFill >= 0.0f) {
            list.push_back(std::move(card));
            continue;
        }
        // None is: cut it along the set that gives it the most area.
        u32 cutSet = 0;
        f32 mostArea = -1.0f;
        for (u32 set = 0; set < cards.uvSets.size(); ++set) {
            f32 area = 0.0f;
            for (u32 t : card.triangles) {
                area += std::abs(SignedArea(Corner(cards, set, t, 0), Corner(cards, set, t, 1),
                                            Corner(cards, set, t, 2)));
            }
            if (area > mostArea) {
                mostArea = area;
                cutSet = set;
            }
        }
        CutCharts(cards, card.triangles, cutSet, list);
    }

    for (std::size_t i = 0; i < list.size(); ++i) {
        Card& card = list[i];
        card.cell = static_cast<u32>(i);
        for (std::size_t j = 0; j < i; ++j) {
            if (list[j].cell == j && SameCard(cards, list[j], card)) {
                card.cell = static_cast<u32>(j);
                break;
            }
        }
        if (card.cell != i) {
            continue;
        }
        if (card.collapsed) {
            card.cellW = RoundUp4(static_cast<f32>(options.minCellSide + 2 * gutterX));
            card.cellH = RoundUp4(static_cast<f32>(options.minCellSide + 2 * gutterY));
            continue;
        }

        const Vector2f detail = DetailTexels(cards, card, options);
        const u32 gutter = std::max(gutterX, gutterY);
        const f32 side = static_cast<f32>(std::max(options.maxCellSide, 4 * gutter) - 2 * gutter);
        const f32 across = static_cast<f32>(
            std::max(std::min(options.maxCellSide, options.maxWidth), 4 * gutterX) - 2 * gutterX);
        const f32 floor = static_cast<f32>(options.minCellSide);
        f32 w = std::clamp(detail.x * options.scale, floor, side);
        f32 h = std::clamp(detail.y * options.scale, floor, side);
        card.rotated = w > h;
        if (card.rotated) {
            std::swap(w, h);
        }
        w = std::min(w, across);
        card.cellW = RoundUp4(w + 2 * gutterX);
        card.cellH = RoundUp4(h + 2 * gutterY);
    }

    // Shelf packing, tallest first, into the power-of-two width that leaves
    // the smallest power-of-two atlas.
    std::vector<std::size_t> order;
    u32 widest = 0;
    for (std::size_t i = 0; i < list.size(); ++i) {
        if (list[i].cell == i) {
            order.push_back(i);
            widest = std::max(widest, list[i].cellW);
        }
    }
    std::sort(order.begin(), order.end(),
              [&](std::size_t a, std::size_t b) { return list[a].cellH > list[b].cellH; });
    const auto pack = [&](u32 width, bool place) {
        u32 x = 0, y = 0, shelf = 0;
        for (std::size_t i : order) {
            Card& card = list[i];
            if (x + card.cellW > width) {
                x = 0;
                y += shelf;
                shelf = 0;
            }
            if (place) {
                card.cellX = x;
                card.cellY = y;
            }
            x += card.cellW;
            shelf = std::max(shelf, card.cellH);
        }
        return NextPow2(y + shelf);
    };
    const u32 widthLimit = std::min(options.maxWidth, options.maxAtlasSide);
    u32 width = 0, height = 0;
    for (u32 candidate = NextPow2(widest); candidate <= widthLimit; candidate *= 2) {
        const u32 tall = pack(candidate, false);
        const u64 area = static_cast<u64>(candidate) * tall;
        // Equal areas: the squarer one.
        if (tall <= options.maxAtlasSide &&
            (width == 0 || area < static_cast<u64>(width) * height ||
             (area == static_cast<u64>(width) * height && candidate <= tall))) {
            width = candidate;
            height = tall;
        }
    }
    if (width == 0) {
        const u32 narrowest = std::max(NextPow2(widest), 1u);
        whyNot = "the cards need a " + std::to_string(narrowest) + "x" +
                 std::to_string(pack(std::min(narrowest, widthLimit), false)) +
                 " atlas, past the " + std::to_string(widthLimit) + "x" +
                 std::to_string(options.maxAtlasSide) + " limit";
        return std::nullopt;
    }
    pack(width, true);

    Layout layout;
    layout.width = width;
    layout.height = height;
    layout.cards = static_cast<u32>(components.size());
    layout.charts = static_cast<u32>(list.size());
    layout.cells = static_cast<u32>(order.size());
    layout.cornerUv.assign(cards.triangles.size(), Vector2f{0.0f, 0.0f});
    layout.covered.assign(static_cast<std::size_t>(width) * height, 0);
    layout.texelUv.assign(cards.uvSets.size(),
                          std::vector<Vector2f>(layout.covered.size(), Vector2f{0.0f, 0.0f}));

    for (Card& card : list) {
        const Card& cell = list[card.cell];
        // Chart → atlas texels, inside the cell's gutter. A duplicate shares
        // its original's cell and, being identical, its original's mapping.
        const Vector2f inner{static_cast<f32>(cell.cellW - 2 * gutterX),
                             static_cast<f32>(cell.cellH - 2 * gutterY)};
        const auto toTexel = [&](const Vector2f& p) {
            if (cell.collapsed) {
                return Vector2f{cell.cellX + cell.cellW * 0.5f, cell.cellY + cell.cellH * 0.5f};
            }
            const Vector2f at = CellPoint(cell, p, inner);
            return Vector2f{cell.cellX + gutterX + at.x, cell.cellY + gutterY + at.y};
        };
        for (u32 t : card.triangles) {
            for (u32 c = 0; c < 3; ++c) {
                const Vector2f texel = toTexel(Corner(cards, cell.set, t, c));
                layout.cornerUv[t * 3 + c] = {texel.x / width, texel.y / height};
            }
        }
    }

    // Every covered texel's UVs, per original cell.
    std::vector<u32> ownerOf(options.marginX + options.marginY > 0 ? layout.covered.size() : 0, 0);
    for (std::size_t i : order) {
        const Card& card = list[i];
        const Vector2f inner{static_cast<f32>(card.cellW - 2 * gutterX),
                             static_cast<f32>(card.cellH - 2 * gutterY)};
        const auto texelAt = [&](u32 tx, u32 ty) {
            return static_cast<std::size_t>(card.cellY + ty) * width + card.cellX + tx;
        };
        if (card.collapsed) {
            // One point, held across the cell.
            for (u32 ty = 0; ty < card.cellH; ++ty) {
                for (u32 tx = 0; tx < card.cellW; ++tx) {
                    const std::size_t at = texelAt(tx, ty);
                    layout.covered[at] = 1;
                    for (u32 set = 0; set < cards.uvSets.size(); ++set) {
                        layout.texelUv[set][at] = Corner(cards, set, card.triangles.front(), 0);
                    }
                }
            }
            continue;
        }
        // The UVs triangle @p t gives a texel, inside it or past its rim.
        const auto barycentric = [&](u32 t, u32 tx, u32 ty, std::array<f32, 3>& l) {
            const Vector2f texel{tx + 0.5f - gutterX, ty + 0.5f - gutterY};
            return Barycentric(Corner(cards, card.set, t, 0), Corner(cards, card.set, t, 1),
                               Corner(cards, card.set, t, 2), ChartPoint(card, texel, inner), l);
        };
        const auto cover = [&](std::size_t at, u32 t, const std::array<f32, 3>& l) {
            layout.covered[at] = 1;
            if (!ownerOf.empty()) {
                ownerOf[at] = t;
            }
            for (u32 set = 0; set < cards.uvSets.size(); ++set) {
                const Vector2f& a = Corner(cards, set, t, 0);
                const Vector2f& b = Corner(cards, set, t, 1);
                const Vector2f& c = Corner(cards, set, t, 2);
                layout.texelUv[set][at] = {l[0] * a.x + l[1] * b.x + l[2] * c.x,
                                           l[0] * a.y + l[1] * b.y + l[2] * c.y};
            }
        };
        // Each triangle over the texels its box takes in, a texel two of them
        // touch staying the first's.
        for (u32 t : card.triangles) {
            Box texels;
            for (u32 c = 0; c < 3; ++c) {
                texels.add(CellPoint(card, Corner(cards, card.set, t, c), inner));
            }
            const auto clampTo = [](f32 v, u32 gutter, u32 side) {
                return static_cast<u32>(std::clamp(v + gutter, 0.0f, static_cast<f32>(side)));
            };
            const u32 x1 = clampTo(texels.hi.x + 2.0f, gutterX, card.cellW);
            const u32 y1 = clampTo(texels.hi.y + 2.0f, gutterY, card.cellH);
            for (u32 ty = clampTo(texels.lo.y - 1.0f, gutterY, card.cellH); ty < y1; ++ty) {
                for (u32 tx = clampTo(texels.lo.x - 1.0f, gutterX, card.cellW); tx < x1; ++tx) {
                    const std::size_t at = texelAt(tx, ty);
                    std::array<f32, 3> l;
                    if (layout.covered[at] || !barycentric(t, tx, ty, l) || l[0] < -1e-4f ||
                        l[1] < -1e-4f || l[2] < -1e-4f) {
                        continue;
                    }
                    cover(at, t, l);
                }
            }
        }
        // The margin: each texel past the rim goes on as the covered one it is
        // reached from does, a ring of texels at a time.
        std::vector<std::pair<u32, u32>> rim;
        for (u32 ring = 0; ring < std::max(options.marginX, options.marginY); ++ring) {
            rim.clear();
            for (u32 ty = 0; ty < card.cellH; ++ty) {
                for (u32 tx = 0; tx < card.cellW; ++tx) {
                    if (layout.covered[texelAt(tx, ty)]) {
                        continue;
                    }
                    const auto from = [&](i32 dx, i32 dy) {
                        const u32 nx = tx + dx, ny = ty + dy;
                        return nx < card.cellW && ny < card.cellH && layout.covered[texelAt(nx, ny)];
                    };
                    const bool across = ring < options.marginX;
                    const bool down = ring < options.marginY;
                    const i32 dx = across && from(-1, 0) ? -1 : across && from(1, 0) ? 1 : 0;
                    const i32 dy = dx != 0 ? 0 : down && from(0, -1) ? -1 : down && from(0, 1) ? 1 : 0;
                    if (dx != 0 || dy != 0) {
                        ownerOf[texelAt(tx, ty)] = ownerOf[texelAt(tx + dx, ty + dy)];
                        rim.emplace_back(tx, ty);
                    }
                }
            }
            for (const auto& [tx, ty] : rim) {
                const std::size_t at = texelAt(tx, ty);
                std::array<f32, 3> l;
                if (barycentric(ownerOf[at], tx, ty, l)) {
                    cover(at, ownerOf[at], l);
                }
            }
        }
    }
    return layout;
}

void Dilate(std::vector<f32>& rgba, const Layout& layout, u32 texels) {
    std::vector<u8> filled = layout.covered;
    const i32 w = static_cast<i32>(layout.width);
    const i32 h = static_cast<i32>(layout.height);
    for (u32 pass = 0; pass < texels; ++pass) {
        std::vector<u8> next = filled;
        for (i32 y = 0; y < h; ++y) {
            for (i32 x = 0; x < w; ++x) {
                const std::size_t at = static_cast<std::size_t>(y) * w + x;
                if (filled[at]) {
                    continue;
                }
                f32 sum[4] = {0, 0, 0, 0};
                int n = 0;
                for (int dy = -1; dy <= 1; ++dy) {
                    for (int dx = -1; dx <= 1; ++dx) {
                        const i32 nx = x + dx, ny = y + dy;
                        if (nx < 0 || ny < 0 || nx >= w || ny >= h) {
                            continue;
                        }
                        const std::size_t from = static_cast<std::size_t>(ny) * w + nx;
                        if (!filled[from]) {
                            continue;
                        }
                        for (int c = 0; c < 4; ++c) {
                            sum[c] += rgba[from * 4 + c];
                        }
                        ++n;
                    }
                }
                if (n > 0) {
                    for (int c = 0; c < 4; ++c) {
                        rgba[at * 4 + c] = sum[c] / static_cast<f32>(n);
                    }
                    next[at] = 1;
                }
            }
        }
        filled = std::move(next);
    }
}

} // namespace whiteout::flakes::card_atlas
