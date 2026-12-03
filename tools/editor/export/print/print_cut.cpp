// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026 Fernando Sahmkow

// Cut out (PRINT_EXPORT_DESIGN.md §8): a part its picture keys or blends is
// cut where its coverage, smoothed over a disc one wall across, meets the
// part's threshold. The surface is in millimetres here, so the lattice the line
// is drawn on is half a wall apart, whatever the picture's resolution.

#include "print_colour.h"
#include "print_draft.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <limits>
#include <map>
#include <numbers>
#include <unordered_map>

namespace whiteout::flakes::print {

namespace {

constexpr u32 kNone = 0xFFFFFFFFu;
/// The lattice's spacing, in walls, and its steps along one edge at most.
constexpr f32 kStepInWalls = 0.5f;
constexpr u32 kMostSteps = 32;
/// A blended part whose coverage spans less than this is glass or a ghost.
constexpr f32 kEvenCoverage = 0.02f;
/// A crossing this close to a lattice point is that point: no sliver faces.
constexpr f32 kSnap = 1e-4f;
/// A blended part the cut leaves less of than this share is a glow.
constexpr f32 kGlowShare = 0.02f;

struct Bary {
    f32 w[3] = {0.0f, 0.0f, 0.0f};
};

Bary Lerp(const Bary& a, const Bary& b, f32 t) {
    return {{a.w[0] + (b.w[0] - a.w[0]) * t, a.w[1] + (b.w[1] - a.w[1]) * t, a.w[2] + (b.w[2] - a.w[2]) * t}};
}

/// The point @p along the way from corner @p a to corner @p b.
Bary OnEdge(u32 a, u32 b, f32 along) {
    Bary out;
    out.w[a] = 1.0f - along;
    out.w[b] = along;
    return out;
}

f32 Length(const Vector3f& v) {
    return std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z);
}

f32 Dot(const Vector3f& a, const Vector3f& b) {
    return a.x * b.x + a.y * b.y + a.z * b.z;
}

f32 Area(const Vector3f& a, const Vector3f& b, const Vector3f& c) {
    const Vector3f u = b - a;
    const Vector3f v = c - a;
    return 0.5f * Length({u.y * v.z - u.z * v.y, u.z * v.x - u.x * v.z, u.x * v.y - u.y * v.x});
}

/// Lattice point (i, j) of a triangle cut into @p n steps a side, i + j <= n.
u32 Local(u32 i, u32 j, u32 n) {
    return j * (n + 1) - j * (j - 1) / 2 + i;
}

/// The disc the coverage is averaged over, as offsets in a face's plane.
std::vector<Vector2f> DiscOffsets(f32 radius) {
    std::vector<Vector2f> out{{0.0f, 0.0f}};
    if (radius <= 0.0f)
        return out;
    constexpr f32 pi = std::numbers::pi_v<f32>;
    for (u32 k = 0; k < 6; ++k)
        out.push_back({std::cos(k * pi / 3.0f) * radius * 0.5f, std::sin(k * pi / 3.0f) * radius * 0.5f});
    for (u32 k = 0; k < 12; ++k)
        out.push_back({std::cos((k + 0.5f) * pi / 6.0f) * radius, std::sin((k + 0.5f) * pi / 6.0f) * radius});
    return out;
}

/// Union-find over point indices.
struct Sets {
    std::vector<u32> parent;
    explicit Sets(usize n) : parent(n) {
        for (usize i = 0; i < n; ++i)
            parent[i] = static_cast<u32>(i);
    }
    u32 find(u32 a) {
        while (parent[a] != a)
            a = parent[a] = parent[parent[a]];
        return a;
    }
    void join(u32 a, u32 b) {
        a = find(a);
        b = find(b);
        if (a != b)
            parent[std::max(a, b)] = std::min(a, b);
    }
};

/// Each point that lies on an earlier one, that one: a game mesh splits its
/// points at every UV seam and every section, and the cut must agree across.
std::vector<u32> Representatives(const gp::Surface& surface) {
    std::vector<u32> rep(surface.points.size(), kNone);
    const f32 tolerance = gp::WeldTolerance(surface);
    const f32 cell = tolerance * 2.0f;
    const auto key = [](i64 x, i64 y, i64 z) {
        return static_cast<u64>(x * 73856093) ^ static_cast<u64>(y * 19349663) ^ static_cast<u64>(z * 83492791);
    };
    std::unordered_map<u64, std::vector<u32>> grid;
    for (u32 p = 0; p < surface.points.size(); ++p) {
        const Vector3f& at = surface.points[p];
        const i64 c[3] = {static_cast<i64>(std::floor(at.x / cell)), static_cast<i64>(std::floor(at.y / cell)),
                          static_cast<i64>(std::floor(at.z / cell))};
        for (i64 dz = -1; dz <= 1 && rep[p] == kNone; ++dz)
            for (i64 dy = -1; dy <= 1 && rep[p] == kNone; ++dy)
                for (i64 dx = -1; dx <= 1 && rep[p] == kNone; ++dx) {
                    const auto found = grid.find(key(c[0] + dx, c[1] + dy, c[2] + dz));
                    if (found == grid.end())
                        continue;
                    for (const u32 q : found->second)
                        if (Length(surface.points[q] - at) <= tolerance) {
                            rep[p] = q;
                            break;
                        }
                }
        if (rep[p] == kNone) {
            rep[p] = p;
            grid[key(c[0], c[1], c[2])].push_back(p);
        }
    }
    return rep;
}

enum class Fate : u8 { Whole, Drop, Split };

/// What the cut makes of a part as a whole.
enum class PartCut : u8 { Untouched, Solid, Drop, Cut };

/// Every part a picture cuts, cut together: two sections that share an edge
/// must agree on the points along it, and so must a neighbour the cut leaves.
class Cutter {
public:
    Cutter(PrintDraft& draft, std::vector<std::optional<MaterialColour>>& colours, std::vector<u8>& keep)
        : draft_(draft), s_(draft.surface), colours_(colours), keep_(keep), parts_(draft.parts.size()) {
        wall_ = std::max(draft.request.options.wallMm, 0.05f);
    }

    void run() {
        rep_ = Representatives(s_);
        if (!lattice())
            return;
        evaluate();
        if (!decide())
            return;
        emit();
        dropScraps();
        report();
    }

private:
    struct Face {
        u32 t = 0;
        u32 part = 0;
        std::array<u32, 3> r{}; ///< The corners' representatives.
        u32 n = 1;
        u32 first = 0; ///< Its lattice ids in `ids_`, its own coverage in `local_`.
        Fate fate = Fate::Whole;
        bool cut = false; ///< Its part is cut.
    };
    struct Edge {
        u32 first = 0; ///< Lattice ids of steps 1 .. n - 1 from the lower representative.
        u32 n = 1;
        bool split = false;
    };
    struct Node {
        u32 id = 0;
        Bary b;
    };
    struct Tally {
        PartCut cut = PartCut::Untouched;
        f32 low = 1.0f;
        f32 high = 0.0f;
        f32 before = 0.0f;
        f32 after = 0.0f;
        u32 scraps = 0;
        f32 scrapArea = 0.0f;
    };

    f32 threshold(u32 part) const {
        return draft_.parts[part].cutAt;
    }
    f32 faceArea(u32 t) const {
        const auto& v = s_.triangles[t];
        return Area(s_.points[v[0]], s_.points[v[1]], s_.points[v[2]]);
    }
    u32 weld(u32 p) const {
        return p < rep_.size() ? rep_[p] : p;
    }
    static std::pair<u32, u32> Key(u32 a, u32 b) {
        return {std::min(a, b), std::max(a, b)};
    }

    /// Lattice points: a corner one per representative, an edge's shared by
    /// its faces, the inside a face's own.
    bool lattice() {
        for (u32 t = 0; t < s_.triangleCount(); ++t) {
            const u32 part = s_.part[t];
            if (part >= colours_.size() || !colours_[part] || s_.made[t] != gp::Made::Source)
                continue;
            Face face;
            face.t = t;
            face.part = part;
            for (u32 k = 0; k < 3; ++k)
                face.r[k] = weld(s_.triangles[t][k]);
            // A face that welds to a line has no area to cut: it goes.
            if (face.r[0] == face.r[1] || face.r[1] == face.r[2] || face.r[0] == face.r[2]) {
                keep_[t] = 0;
                continue;
            }
            faces_.push_back(face);
        }
        if (faces_.empty())
            return false;
        // One step count an island, so the faces either side of an edge agree on it.
        Sets islands(s_.points.size());
        for (const Face& face : faces_) {
            islands.join(face.r[0], face.r[1]);
            islands.join(face.r[0], face.r[2]);
        }
        std::unordered_map<u32, f32> longest;
        for (const Face& face : faces_) {
            f32& most = longest[islands.find(face.r[0])];
            for (u32 k = 0; k < 3; ++k)
                most = std::max(most, Length(s_.points[face.r[(k + 1) % 3]] - s_.points[face.r[k]]));
        }
        const f32 step = wall_ * kStepInWalls;
        for (Face& face : faces_) {
            const f32 most = longest[islands.find(face.r[0])];
            face.n = std::clamp(static_cast<u32>(std::ceil(most / step)), 1u, kMostSteps);
        }

        const auto cornerId = [&](u32 r) {
            const auto [it, fresh] = corner_.try_emplace(r, static_cast<u32>(pos_.size()));
            if (fresh) {
                pos_.push_back(s_.points[r]);
                point_.push_back(r);
            }
            return it->second;
        };
        const auto edgeId = [&](u32 ra, u32 rb, u32 step, u32 n) {
            const auto [lo, hi] = Key(ra, rb);
            const auto [it, fresh] = edges_.try_emplace({lo, hi});
            if (fresh) {
                it->second.first = static_cast<u32>(pos_.size());
                it->second.n = n;
                for (u32 k = 1; k < n; ++k) {
                    pos_.push_back(s_.points[lo] + (s_.points[hi] - s_.points[lo]) * (static_cast<f32>(k) / n));
                    point_.push_back(kNone);
                }
            }
            return it->second.first + (ra < rb ? step : n - step) - 1;
        };
        // The inside is keyed by the corners in order, so a two-sided pair (the
        // same points both ways round) shares it and is cut the same.
        std::map<std::array<u32, 5>, u32> inside;
        const auto insideId = [&](const Face& face, u32 i, u32 j) {
            const u32 n = face.n;
            const u32 steps[3] = {n - i - j, i, j};
            std::array<u32, 3> order{0, 1, 2};
            std::sort(order.begin(), order.end(), [&](u32 a, u32 b) { return face.r[a] < face.r[b]; });
            const auto [it, fresh] = inside.try_emplace(
                {face.r[order[0]], face.r[order[1]], face.r[order[2]], steps[order[1]], steps[order[2]]},
                static_cast<u32>(pos_.size()));
            if (fresh) {
                Vector3f at{0.0f, 0.0f, 0.0f};
                for (const u32 k : order)
                    at = at + s_.points[face.r[k]] * (static_cast<f32>(steps[k]) / n);
                pos_.push_back(at);
                point_.push_back(kNone);
            }
            return it->second;
        };
        for (Face& face : faces_) {
            const u32 n = face.n;
            face.first = static_cast<u32>(ids_.size());
            ids_.resize(ids_.size() + (n + 1) * (n + 2) / 2);
            for (u32 j = 0; j <= n; ++j)
                for (u32 i = 0; i + j <= n; ++i) {
                    u32 id;
                    if (i == 0 && j == 0)
                        id = cornerId(face.r[0]);
                    else if (i == n)
                        id = cornerId(face.r[1]);
                    else if (j == n)
                        id = cornerId(face.r[2]);
                    else if (j == 0)
                        id = edgeId(face.r[0], face.r[1], i, n);
                    else if (i == 0)
                        id = edgeId(face.r[0], face.r[2], j, n);
                    else if (i + j == n)
                        id = edgeId(face.r[1], face.r[2], j, n);
                    else
                        id = insideId(face, i, j);
                    ids_[face.first + Local(i, j, n)] = id;
                }
        }
        return true;
    }

    /// Each face's coverage at its lattice points: the mean over the disc.
    void evaluate() {
        const std::vector<Vector2f> disc = DiscOffsets(draft_.request.options.exactOutline ? 0.0f : wall_ * 0.5f);
        const u32 sets = s_.hasUv(1) ? 2u : 1u;
        local_.assign(ids_.size(), 0.0f);
        std::vector<std::array<f32, 2>> shift(disc.size());
        for (const Face& face : faces_) {
            const MaterialColour& colour = *colours_[face.part];
            const u32 t = face.t;
            const u32 n = face.n;
            // The disc in the face's plane, as a step in its barycentrics: the
            // same affine map carries every corner value past the face's edge.
            const Vector3f e1 = s_.points[face.r[1]] - s_.points[face.r[0]];
            const Vector3f e2 = s_.points[face.r[2]] - s_.points[face.r[0]];
            const f32 q1x = Length(e1);
            const Vector3f u = q1x > 0.0f ? e1 * (1.0f / q1x) : e1;
            const f32 q2x = Dot(e2, u);
            const f32 q2y = Length(e2 - u * q2x);
            const bool flat = q1x <= 1e-9f || q2y <= 1e-9f;
            for (usize d = 0; d < disc.size(); ++d) {
                const f32 dw2 = flat ? 0.0f : disc[d].y / q2y;
                const f32 dw1 = flat ? 0.0f : (disc[d].x - dw2 * q2x) / q1x;
                shift[d] = {dw1, dw2};
            }
            const usize samples = flat ? 1 : disc.size();
            for (u32 j = 0; j <= n; ++j)
                for (u32 i = 0; i + j <= n; ++i) {
                    const f32 w1 = static_cast<f32>(i) / n;
                    const f32 w2 = static_cast<f32>(j) / n;
                    const f32 w[3] = {1.0f - w1 - w2, w1, w2};
                    Vector4f tint{1.0f, 1.0f, 1.0f, 1.0f};
                    if (!s_.colour.empty()) {
                        tint = {0.0f, 0.0f, 0.0f, 0.0f};
                        for (u32 k = 0; k < 3; ++k) {
                            const auto& c = s_.colour[t * 3 + k];
                            tint = tint + Vector4f{c[0] / 255.0f, c[1] / 255.0f, c[2] / 255.0f, c[3] / 255.0f} * w[k];
                        }
                    }
                    f32 total = 0.0f;
                    for (usize d = 0; d < samples; ++d) {
                        const f32 a1 = w1 + shift[d][0];
                        const f32 a2 = w2 + shift[d][1];
                        const f32 a0 = 1.0f - a1 - a2;
                        std::array<Vector2f, gp::kUvSets> uv{};
                        for (u32 set = 0; set < sets; ++set)
                            uv[set] = s_.uv[set][t * 3] * a0 + s_.uv[set][t * 3 + 1] * a1 + s_.uv[set][t * 3 + 2] * a2;
                        total += colour.at(std::span<const Vector2f>(uv.data(), sets), tint).w;
                    }
                    local_[face.first + Local(i, j, n)] = total / static_cast<f32>(samples);
                }
        }
    }

    /// Each part's verdict from its coverage; then the margin over its
    /// threshold at each lattice point, averaged over the cut faces that hold
    /// it, so a seam's or a section border's two sides read one value.
    bool decide() {
        for (const Face& face : faces_) {
            Tally& tally = parts_[face.part];
            const u32 count = (face.n + 1) * (face.n + 2) / 2;
            for (u32 k = 0; k < count; ++k) {
                tally.low = std::min(tally.low, local_[face.first + k]);
                tally.high = std::max(tally.high, local_[face.first + k]);
            }
            tally.before += faceArea(face.t);
        }
        auto& diagnostics = draft_.report.diagnostics;
        bool any = false;
        for (u32 p = 0; p < parts_.size(); ++p) {
            Tally& tally = parts_[p];
            if (tally.before <= 0.0f)
                continue;
            const PrintPart& part = draft_.parts[p];
            if (part.softCut && tally.high - tally.low < kEvenCoverage) {
                tally.cut = PartCut::Solid;
                char line[96];
                std::snprintf(line, sizeof(line), " is see-through all over (coverage %.2f): printed solid", tally.high);
                diagnostics.info(wem::DiagCode::Unspecified, "'" + part.name + "'" + line);
            } else if (tally.high < part.cutAt) {
                tally.cut = PartCut::Drop;
                diagnostics.info(wem::DiagCode::Unspecified,
                                 "'" + part.name + "' is left out: its picture covers it nowhere it would print");
            } else if (tally.low >= part.cutAt) {
                tally.cut = PartCut::Untouched;
            } else {
                tally.cut = PartCut::Cut;
                any = true;
            }
        }
        for (Face& face : faces_) {
            face.cut = parts_[face.part].cut == PartCut::Cut;
            if (parts_[face.part].cut == PartCut::Drop)
                keep_[face.t] = 0;
        }
        if (!any)
            return false;
        std::vector<f32> sum(pos_.size(), 0.0f);
        std::vector<u32> count(pos_.size(), 0);
        for (const Face& face : faces_) {
            if (!face.cut)
                continue;
            const u32 lattice = (face.n + 1) * (face.n + 2) / 2;
            const f32 at = threshold(face.part);
            for (u32 k = 0; k < lattice; ++k) {
                sum[ids_[face.first + k]] += local_[face.first + k] - at;
                ++count[ids_[face.first + k]];
            }
        }
        value_.resize(pos_.size());
        for (usize id = 0; id < pos_.size(); ++id)
            value_[id] = count[id] > 0 ? sum[id] / static_cast<f32>(count[id]) : 0.0f;
        return true;
    }

    u32 pointOf(u32 id) {
        if (point_[id] == kNone) {
            point_[id] = static_cast<u32>(s_.points.size());
            s_.points.push_back(pos_[id]);
        }
        return point_[id];
    }

    /// Where the line crosses lattice edge a-b: its point and how far from a.
    std::pair<u32, f32> crossing(u32 a, u32 b) {
        const auto [lo, hi] = Key(a, b);
        const auto [it, fresh] = crossings_.try_emplace((static_cast<u64>(lo) << 32) | hi);
        if (fresh) {
            const f32 t = -value_[lo] / (value_[hi] - value_[lo]);
            if (t < kSnap)
                it->second = {pointOf(lo), 0.0f};
            else if (t > 1.0f - kSnap)
                it->second = {pointOf(hi), 1.0f};
            else {
                it->second = {static_cast<u32>(s_.points.size()), t};
                s_.points.push_back(pos_[lo] + (pos_[hi] - pos_[lo]) * t);
            }
        }
        const auto [point, t] = it->second;
        return {point, a == lo ? t : 1.0f - t};
    }

    /// A face of source face @p t on @p v, its corner values @p b of t's.
    void add(u32 t, const std::array<u32, 3>& v, const std::array<Bary, 3>& b) {
        if (v[0] == v[1] || v[1] == v[2] || v[0] == v[2])
            return;
        std::array<Vector2f, 3> uv[gp::kUvSets];
        std::array<std::array<u8, 4>, 3> colour{};
        std::array<Vector3f, 3> normal{};
        for (u32 k = 0; k < 3; ++k) {
            const f32* w = b[k].w;
            for (u32 set = 0; set < gp::kUvSets; ++set)
                if (s_.hasUv(set))
                    uv[set][k] = s_.uv[set][t * 3] * w[0] + s_.uv[set][t * 3 + 1] * w[1] + s_.uv[set][t * 3 + 2] * w[2];
            if (!s_.colour.empty())
                for (u32 c = 0; c < 4; ++c)
                    colour[k][c] = static_cast<u8>(std::clamp(
                        std::lround(s_.colour[t * 3][c] * w[0] + s_.colour[t * 3 + 1][c] * w[1] +
                                    s_.colour[t * 3 + 2][c] * w[2]),
                        0l, 255l));
            if (!s_.normal.empty()) {
                const Vector3f m = s_.normal[t * 3] * w[0] + s_.normal[t * 3 + 1] * w[1] + s_.normal[t * 3 + 2] * w[2];
                const f32 length = Length(m);
                normal[k] = length > 0.0f ? m * (1.0f / length) : m;
            }
        }
        const u32 part = s_.part[t];
        const gp::Made made = s_.made[t];
        s_.triangles.push_back(v);
        s_.part.push_back(part);
        s_.made.push_back(made);
        for (u32 set = 0; set < gp::kUvSets; ++set)
            if (!s_.uv[set].empty())
                s_.uv[set].insert(s_.uv[set].end(), uv[set].begin(), uv[set].end());
        if (!s_.colour.empty())
            s_.colour.insert(s_.colour.end(), colour.begin(), colour.end());
        if (!s_.normal.empty())
            s_.normal.insert(s_.normal.end(), normal.begin(), normal.end());
        keep_.push_back(1);
    }

    Node node(const Face& face, u32 i, u32 j) const {
        const f32 n = static_cast<f32>(face.n);
        return {ids_[face.first + Local(i, j, face.n)], {{1.0f - (i + j) / n, i / n, j / n}}};
    }

    /// The points strictly between representatives @p ra and @p rb where a
    /// cut face split that edge, in order from ra, each with how far along.
    std::vector<std::pair<u32, f32>> chain(u32 ra, u32 rb) {
        std::vector<std::pair<u32, f32>> out;
        const auto found = edges_.find(Key(ra, rb));
        if (found == edges_.end() || !found->second.split)
            return out;
        const Edge& edge = found->second;
        const u32 n = edge.n;
        const auto idAt = [&](u32 s) -> u32 { // step s from ra, 0 .. n
            if (s == 0)
                return corner_.at(ra);
            if (s == n)
                return corner_.at(rb);
            return edge.first + (ra < rb ? s : n - s) - 1;
        };
        for (u32 s = 0; s < n; ++s) {
            const u32 a = idAt(s);
            const u32 b = idAt(s + 1);
            const auto crossed = crossings_.find((static_cast<u64>(std::min(a, b)) << 32) | std::max(a, b));
            if (crossed != crossings_.end()) {
                const auto [point, t] = crossed->second;
                const f32 fromA = a < b ? t : 1.0f - t;
                if (point != point_[a] && point != point_[b])
                    out.push_back({point, (static_cast<f32>(s) + fromA) / n});
            }
            if (s + 1 < n)
                out.push_back({pointOf(b), static_cast<f32>(s + 1) / n});
        }
        return out;
    }

    /// Face @p t kept whole, fanned from its middle over the points a cut
    /// put on its edges; left as it is when none did.
    void stitch(u32 t) {
        const std::array<u32, 3> v = s_.triangles[t]; // add() grows the list
        const std::array<u32, 3> r{weld(v[0]), weld(v[1]), weld(v[2])};
        std::vector<std::pair<u32, Bary>> ring;
        bool any = false;
        for (u32 e = 0; e < 3; ++e) {
            const u32 b = (e + 1) % 3;
            Bary at;
            at.w[e] = 1.0f;
            ring.push_back({r[e], at});
            for (const auto& [point, along] : chain(r[e], r[b])) {
                ring.push_back({point, OnEdge(e, b, along)});
                any = true;
            }
        }
        if (!any)
            return;
        keep_[t] = 0;
        // One middle for a two-sided pair, so its two fans fold together.
        std::array<u32, 3> sorted = r;
        std::sort(sorted.begin(), sorted.end());
        const auto [it, fresh] = middles_.try_emplace(sorted, static_cast<u32>(s_.points.size()));
        if (fresh)
            s_.points.push_back((s_.points[sorted[0]] + s_.points[sorted[1]] + s_.points[sorted[2]]) * (1.0f / 3.0f));
        const u32 middle = it->second;
        const Bary mid{{1.0f / 3.0f, 1.0f / 3.0f, 1.0f / 3.0f}};
        for (usize k = 0; k < ring.size(); ++k) {
            const auto& [pa, ba] = ring[k];
            const auto& [pb, bb] = ring[(k + 1) % ring.size()];
            add(t, {middle, pa, pb}, {mid, ba, bb});
        }
    }

    void emit() {
        for (Face& face : faces_) {
            if (!face.cut)
                continue;
            f32 low = std::numeric_limits<f32>::max();
            f32 high = std::numeric_limits<f32>::lowest();
            const u32 count = (face.n + 1) * (face.n + 2) / 2;
            for (u32 k = 0; k < count; ++k) {
                low = std::min(low, value_[ids_[face.first + k]]);
                high = std::max(high, value_[ids_[face.first + k]]);
            }
            face.fate = low >= 0.0f ? Fate::Whole : high < 0.0f ? Fate::Drop : Fate::Split;
            if (face.fate == Fate::Split)
                for (u32 k = 0; k < 3; ++k)
                    edges_[Key(face.r[k], face.r[(k + 1) % 3])].split = true;
        }
        firstNew_ = s_.triangleCount();
        std::vector<u8> inCut(s_.triangleCount(), 0);
        for (const Face& face : faces_) {
            if (!face.cut)
                continue;
            inCut[face.t] = 1;
            if (face.fate == Fate::Drop) {
                keep_[face.t] = 0;
            } else if (face.fate == Fate::Split) {
                keep_[face.t] = 0;
                const u32 n = face.n;
                for (u32 j = 0; j < n; ++j)
                    for (u32 i = 0; i + j < n; ++i) {
                        clip(face.t, {node(face, i, j), node(face, i + 1, j), node(face, i, j + 1)});
                        if (i + j + 1 < n)
                            clip(face.t, {node(face, i + 1, j), node(face, i + 1, j + 1), node(face, i, j + 1)});
                    }
            }
        }
        // Whole faces of a cut part first, so their new faces count as the cut's;
        // then every other face that meets a cut edge (another section, an
        // uncut part).
        for (const Face& face : faces_)
            if (face.cut && face.fate == Fate::Whole)
                stitch(face.t);
        firstOther_ = s_.triangleCount();
        for (u32 t = 0; t < firstNew_; ++t)
            if (!inCut[t] && keep_[t])
                stitch(t);
    }

    /// The covered side of one lattice triangle: marching triangles.
    void clip(u32 t, const std::array<Node, 3>& c) {
        std::array<std::pair<u32, Bary>, 4> ring;
        u32 size = 0;
        for (u32 k = 0; k < 3; ++k) {
            const Node& a = c[k];
            const Node& b = c[(k + 1) % 3];
            const bool inA = value_[a.id] >= 0.0f;
            const bool inB = value_[b.id] >= 0.0f;
            if (inA)
                ring[size++] = {pointOf(a.id), a.b};
            if (inA != inB) {
                const auto [point, along] = crossing(a.id, b.id);
                ring[size++] = {point, Lerp(a.b, b.b, along)};
            }
        }
        // A quad's diagonal from its lowest point, so a two-sided pair's
        // copies split it alike.
        u32 from = 0;
        for (u32 k = 1; k < size; ++k)
            if (ring[k].first < ring[from].first)
                from = k;
        for (u32 k = 1; k + 1 < size; ++k) {
            const auto& a = ring[from];
            const auto& b = ring[(from + k) % size];
            const auto& c = ring[(from + k + 1) % size];
            add(t, {a.first, b.first, c.first}, {a.second, b.second, c.second});
        }
    }

    /// The cut parts' faces now: kept whole, or made by the cut.
    std::vector<u32> cutFaces() const {
        std::vector<u32> out;
        for (const Face& face : faces_)
            if (face.cut && keep_[face.t])
                out.push_back(face.t);
        for (u32 t = firstNew_; t < firstOther_; ++t)
            if (keep_[t])
                out.push_back(t);
        return out;
    }

    /// Pieces the cut left narrower than the wall go, counted (§8).
    void dropScraps() {
        const std::vector<u32> mine = cutFaces();
        Sets pieces(s_.points.size());
        for (const u32 t : mine) {
            const auto& v = s_.triangles[t];
            pieces.join(weld(v[0]), weld(v[1]));
            pieces.join(weld(v[0]), weld(v[2]));
        }
        struct Piece {
            f32 area = 0.0f;
            f32 border = 0.0f;
            bool cut = false;
            u32 part = 0;
            std::map<std::pair<u32, u32>, i32> edges;
        };
        std::unordered_map<u32, Piece> byRoot;
        for (const u32 t : mine) {
            const auto& v = s_.triangles[t];
            Piece& piece = byRoot[pieces.find(weld(v[0]))];
            piece.area += faceArea(t);
            piece.part = s_.part[t];
            piece.cut = piece.cut || t >= firstNew_;
            for (u32 k = 0; k < 3; ++k)
                ++piece.edges[Key(weld(v[k]), weld(v[(k + 1) % 3]))];
        }
        for (auto& [root, piece] : byRoot) {
            for (const auto& [edge, uses] : piece.edges)
                if (uses == 1)
                    piece.border += Length(s_.points[edge.second] - s_.points[edge.first]);
            // A strip w wide and l long: 2A / P = 2wl / (2l + 2w), about w.
            piece.cut = piece.cut && piece.border > 0.0f && 2.0f * piece.area / piece.border < wall_;
            if (piece.cut) {
                ++parts_[piece.part].scraps;
                parts_[piece.part].scrapArea += piece.area;
            }
        }
        for (const u32 t : mine)
            if (byRoot[pieces.find(weld(s_.triangles[t][0]))].cut)
                keep_[t] = 0;
    }

    void report() {
        const std::vector<u32> kept = cutFaces();
        for (const u32 t : kept)
            parts_[s_.part[t]].after += faceArea(t);
        auto& diagnostics = draft_.report.diagnostics;
        for (u32 p = 0; p < parts_.size(); ++p) {
            Tally& tally = parts_[p];
            if (tally.cut != PartCut::Cut)
                continue;
            const std::string& name = draft_.parts[p].name;
            // A blend that keeps a sliver of its card is a glow's bright core,
            // floating where no body is: left out as one that covers nothing.
            if (draft_.parts[p].softCut && tally.after > 0.0f && tally.after < kGlowShare * tally.before) {
                for (const u32 t : kept)
                    if (s_.part[t] == p)
                        keep_[t] = 0;
                tally.after = 0.0f;
                diagnostics.info(wem::DiagCode::Unspecified,
                                 "'" + name + "' is left out: its picture covers under 2 % of it, a glow and not a body");
                continue;
            }
            if (tally.after <= 0.0f) {
                diagnostics.info(wem::DiagCode::Unspecified,
                                 "'" + name + "' is left out: what its picture covers is narrower than the wall");
                continue;
            }
            char line[96];
            const f32 kept = 100.0f * tally.after / tally.before;
            if (kept < 1.0f)
                std::snprintf(line, sizeof(line), " is cut out along its picture: under 1 %% of its area kept");
            else
                std::snprintf(line, sizeof(line), " is cut out along its picture: %.0f %% of its area kept", kept);
            std::string note = "'" + name + "'" + line;
            if (tally.scraps > 0) {
                std::snprintf(line, sizeof(line), "; %u scrap(s) under the wall dropped, %.1f square mm", tally.scraps,
                              tally.scrapArea);
                note += line;
            }
            diagnostics.info(wem::DiagCode::Unspecified, note);
        }
    }

    PrintDraft& draft_;
    gp::Surface& s_;
    std::vector<std::optional<MaterialColour>>& colours_;
    std::vector<u8>& keep_;
    std::vector<Tally> parts_;
    f32 wall_ = 1.0f;

    std::vector<u32> rep_;
    std::vector<Face> faces_;
    std::vector<u32> ids_;
    std::vector<f32> local_;      ///< Per face lattice entry: its own coverage.
    std::vector<Vector3f> pos_;   ///< Per lattice id.
    std::vector<u32> point_;      ///< Per lattice id: its surface point, made when first used.
    std::vector<f32> value_;      ///< Per lattice id: the smoothed coverage less the threshold.
    std::unordered_map<u32, u32> corner_;
    std::map<std::array<u32, 3>, u32> middles_;
    std::map<std::pair<u32, u32>, Edge> edges_;
    std::unordered_map<u64, std::pair<u32, f32>> crossings_;
    u32 firstNew_ = 0;   ///< The cut parts' new faces start here,
    u32 firstOther_ = 0; ///< the other parts' stitched faces here.
};

} // namespace

bool CutForPrint(PrintDraft& draft) {
    gp::Surface& surface = draft.surface;
    std::vector<u8> cuts(draft.parts.size(), 0);
    bool any = false;
    for (u32 t = 0; t < surface.triangleCount(); ++t) {
        const u32 part = surface.part[t];
        if (part < draft.parts.size() && draft.parts[part].cutAt > 0.0f && surface.made[t] == gp::Made::Source) {
            cuts[part] = 1;
            any = true;
        }
    }
    if (!any)
        return true;
    std::vector<PrintTextures> textures = TexturesOf(draft);
    std::vector<std::optional<MaterialColour>> colours(draft.parts.size());
    for (u32 i = 0; i < draft.parts.size(); ++i)
        if (cuts[i])
            colours[i].emplace(PartColour(draft, i, textures));
    std::vector<u8> keep(surface.triangleCount(), 1);
    Cutter(draft, colours, keep).run();
    surface.keepTriangles(keep);
    surface.dropUnusedPoints();
    if (surface.triangles.empty()) {
        draft.report.error = "nothing prints: every part's picture cuts it away";
        return false;
    }
    // What was cut away may have been the top or the bottom: the height asked
    // for is the printed parts', so they are scaled to it again.
    f32 low = std::numeric_limits<f32>::max();
    f32 high = std::numeric_limits<f32>::lowest();
    for (const Vector3f& p : surface.points) {
        low = std::min(low, p.z);
        high = std::max(high, p.z);
    }
    const f32 asked = std::max(draft.request.options.heightMm, 1.0f);
    if (high > low && std::abs(high - low - asked) > asked * 1e-3f) {
        const f32 again = asked / (high - low);
        for (Vector3f& p : surface.points)
            p = p * again;
        draft.scale *= again;
        draft.report.modelCmPerMm = 1.0f / draft.scale;
    }
    return true;
}

} // namespace whiteout::flakes::print
