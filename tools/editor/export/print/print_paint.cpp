// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026 Fernando Sahmkow

// Vertex colours and Filaments (PRINT_EXPORT_DESIGN.md §11): the placed
// surface split where its colour varies, then each corner given its print
// colour, or each face a filament from a palette found over the model.

#include "print_colour.h"
#include "print_draft.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <unordered_map>

namespace whiteout::flakes::print {

namespace {

constexpr u32 kNone = 0xFFFFFFFFu;
/// A change under this, per channel, is no reason for a smaller face.
constexpr f32 kColourStep = 4.0f / 255.0f;
/// The faces the split may leave at most, the whole surface.
constexpr usize kMostFaces = 2'000'000;
/// Filaments: a patch narrower than this joins its neighbour, two nozzle widths.
constexpr f32 kSmallestPatchMm = 0.8f;
/// How far a face's colour moves between two team colours for it to be the team's.
constexpr f32 kTeamShift = 0.08f;
/// A face lower than this over its longest edge, or than this share of the
/// model's reach, is not split: its children would round to no area, and the
/// mesh build drops them as holes.
constexpr f32 kThinnestSplitMm = 1e-3f;
constexpr f32 kThinnestSplitOfReach = 1e-5f;

struct Bary {
    f32 w[3] = {0.0f, 0.0f, 0.0f};
};

Bary Corner(u32 k) {
    Bary b;
    b.w[k] = 1.0f;
    return b;
}

Bary Middle(u32 a, u32 b) {
    Bary m;
    m.w[a] = 0.5f;
    m.w[b] = 0.5f;
    return m;
}

f32 Length(const Vector3f& v) {
    return std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z);
}

f32 FaceArea(const gp::Surface& s, u32 t) {
    return 0.5f * Length(s.areaNormal(t));
}

u64 EdgeKey(u32 a, u32 b) {
    return (static_cast<u64>(std::min(a, b)) << 32) | std::max(a, b);
}

std::array<u8, 4> ToBytes(const Vector3f& c) {
    const auto byte = [](f32 v) { return static_cast<u8>(std::lround(std::clamp(v, 0.0f, 1.0f) * 255.0f)); };
    return {byte(c.x), byte(c.y), byte(c.z), 255};
}

/// The print colour anywhere on the surface: each part's evaluator at the
/// corner values the barycentrics give, the base's colour where no part paints.
class Sampler {
public:
    explicit Sampler(PrintDraft& draft, std::optional<u32> team = std::nullopt)
        : textures_(TexturesOf(draft)), colours_(draft.parts.size()), base_(kPrintBaseColour) {
        for (u32 i = 0; i < draft.parts.size(); ++i)
            if (draft.parts[i].prints)
                colours_[i].emplace(PartColour(draft, i, textures_, team));
    }
    Sampler(const Sampler&) = delete;

    Vector3f at(const gp::Surface& s, u32 t, const Bary& b) const {
        const u32 part = s.part[t];
        const MaterialColour& colour = part < colours_.size() && colours_[part] ? *colours_[part] : base_;
        std::array<Vector2f, gp::kUvSets> uv{};
        u32 sets = 0;
        for (u32 set = 0; set < gp::kUvSets && s.hasUv(set); ++set, ++sets)
            uv[set] = s.uv[set][t * 3] * b.w[0] + s.uv[set][t * 3 + 1] * b.w[1] + s.uv[set][t * 3 + 2] * b.w[2];
        Vector4f tint{1.0f, 1.0f, 1.0f, 1.0f};
        if (!s.colour.empty()) {
            tint = {0.0f, 0.0f, 0.0f, 0.0f};
            for (u32 k = 0; k < 3; ++k) {
                const auto& c = s.colour[t * 3 + k];
                tint = tint + Vector4f{c[0] / 255.0f, c[1] / 255.0f, c[2] / 255.0f, c[3] / 255.0f} * b.w[k];
            }
        }
        const Vector4f c = colour.at(std::span<const Vector2f>(uv.data(), sets), tint);
        return {c.x, c.y, c.z};
    }

    /// Corners, edge middles and the centre of face @p t.
    std::array<Vector3f, 7> samples(const gp::Surface& s, u32 t) const {
        return {at(s, t, Corner(0)),   at(s, t, Corner(1)),   at(s, t, Corner(2)),  at(s, t, Middle(0, 1)),
                at(s, t, Middle(1, 2)), at(s, t, Middle(2, 0)), at(s, t, {{1.0f / 3.0f, 1.0f / 3.0f, 1.0f / 3.0f}})};
    }

private:
    std::vector<PrintTextures> textures_;
    std::vector<std::optional<MaterialColour>> colours_;
    MaterialColour base_;
};

bool Varies(const std::array<Vector3f, 7>& samples) {
    Vector3f low = samples[0];
    Vector3f high = samples[0];
    for (const Vector3f& c : samples) {
        low = {std::min(low.x, c.x), std::min(low.y, c.y), std::min(low.z, c.z)};
        high = {std::max(high.x, c.x), std::max(high.y, c.y), std::max(high.z, c.z)};
    }
    return std::max({high.x - low.x, high.y - low.y, high.z - low.z}) > kColourStep;
}

Vector3f Mean(const std::array<Vector3f, 7>& samples) {
    Vector3f sum{0.0f, 0.0f, 0.0f};
    for (const Vector3f& c : samples)
        sum = sum + c;
    return sum * (1.0f / 7.0f);
}

/// Appends to @p to a face of @p from's face @p t on @p v, its corner values
/// @p b of t's.
void AddFrom(gp::Surface& to, const gp::Surface& from, u32 t, const std::array<u32, 3>& v,
             const std::array<Bary, 3>& b) {
    to.triangles.push_back(v);
    to.part.push_back(from.part[t]);
    to.made.push_back(from.made[t]);
    for (u32 k = 0; k < 3; ++k) {
        const f32* w = b[k].w;
        for (u32 set = 0; set < gp::kUvSets; ++set)
            if (from.hasUv(set))
                to.uv[set].push_back(from.uv[set][t * 3] * w[0] + from.uv[set][t * 3 + 1] * w[1] +
                                     from.uv[set][t * 3 + 2] * w[2]);
        if (!from.colour.empty()) {
            std::array<u8, 4> c{};
            for (u32 i = 0; i < 4; ++i)
                c[i] = static_cast<u8>(std::clamp(std::lround(from.colour[t * 3][i] * w[0] + from.colour[t * 3 + 1][i] * w[1] +
                                                              from.colour[t * 3 + 2][i] * w[2]),
                                                  0l, 255l));
            to.colour.push_back(c);
        }
        if (!from.normal.empty()) {
            const Vector3f n = from.normal[t * 3] * w[0] + from.normal[t * 3 + 1] * w[1] + from.normal[t * 3 + 2] * w[2];
            const f32 length = Length(n);
            to.normal.push_back(length > 0.0f ? n * (1.0f / length) : n);
        }
    }
}

/// Splits every edge longer than @p detail of a face whose colour varies,
/// round after round, until none is. An edge is split for both its faces, so
/// the solid stays closed. Returns false when the face budget stopped it.
bool SplitWhereColourVaries(gp::Surface& s, const Sampler& sampler, f32 detail) {
    // A face that did not vary, or has no edge to split, is done, and so is
    // every face a neighbour's split makes of it.
    std::vector<u8> done(s.triangleCount(), 0);
    f32 reach = 0.0f;
    for (const Vector3f& p : s.points)
        reach = std::max({reach, std::fabs(p.x), std::fabs(p.y), std::fabs(p.z)});
    const f32 thinnest = std::max(kThinnestSplitMm, reach * kThinnestSplitOfReach);
    const auto thin = [&](u32 t) {
        const Vector3f& a = s.points[s.triangles[t][0]];
        const Vector3f& b = s.points[s.triangles[t][1]];
        const Vector3f& c = s.points[s.triangles[t][2]];
        const f32 longest = std::max({Length(b - a), Length(c - b), Length(a - c)});
        return 2.0f * FaceArea(s, t) <= thinnest * longest;
    };
    for (u32 round = 0; round < 24; ++round) {
        std::unordered_map<u64, u32> marked;
        for (u32 t = 0; t < s.triangleCount(); ++t) {
            if (done[t])
                continue;
            bool split = false;
            if (!thin(t) && Varies(sampler.samples(s, t)))
                for (u32 k = 0; k < 3; ++k) {
                    const u32 a = s.triangles[t][k];
                    const u32 b = s.triangles[t][(k + 1) % 3];
                    if (Length(s.points[b] - s.points[a]) > detail) {
                        marked.emplace(EdgeKey(a, b), kNone);
                        split = true;
                    }
                }
            done[t] = split ? 0 : 1;
        }
        // An edge is split for both its faces, so a thin face keeps its edges whole.
        for (u32 t = 0; t < s.triangleCount() && !marked.empty(); ++t)
            if (thin(t))
                for (u32 k = 0; k < 3; ++k)
                    marked.erase(EdgeKey(s.triangles[t][k], s.triangles[t][(k + 1) % 3]));
        if (marked.empty())
            return true;
        usize faces = 0;
        for (u32 t = 0; t < s.triangleCount(); ++t) {
            faces += 1;
            for (u32 k = 0; k < 3; ++k)
                faces += marked.contains(EdgeKey(s.triangles[t][k], s.triangles[t][(k + 1) % 3])) ? 1 : 0;
        }
        if (faces > kMostFaces)
            return false;

        gp::Surface next;
        next.points = s.points;
        for (auto& [key, middle] : marked) {
            middle = static_cast<u32>(next.points.size());
            next.points.push_back((s.points[static_cast<u32>(key >> 32)] + s.points[static_cast<u32>(key)]) * 0.5f);
        }
        std::vector<u8> nextDone;
        nextDone.reserve(faces);
        for (u32 t = 0; t < s.triangleCount(); ++t) {
            const std::array<u32, 3> v = s.triangles[t];
            u32 mid[3];
            u32 count = 0;
            for (u32 k = 0; k < 3; ++k) {
                const auto found = marked.find(EdgeKey(v[k], v[(k + 1) % 3]));
                mid[k] = found != marked.end() ? found->second : kNone;
                count += mid[k] != kNone ? 1 : 0;
            }
            const usize first = next.triangleCount();
            if (count == 0) {
                AddFrom(next, s, t, v, {Corner(0), Corner(1), Corner(2)});
            } else if (count == 3) {
                const Bary m01 = Middle(0, 1), m12 = Middle(1, 2), m20 = Middle(2, 0);
                AddFrom(next, s, t, {v[0], mid[0], mid[2]}, {Corner(0), m01, m20});
                AddFrom(next, s, t, {mid[0], v[1], mid[1]}, {m01, Corner(1), m12});
                AddFrom(next, s, t, {mid[2], mid[1], v[2]}, {m20, m12, Corner(2)});
                AddFrom(next, s, t, {mid[0], mid[1], mid[2]}, {m01, m12, m20});
            } else {
                // The ring with its middles, fanned from the first middle.
                std::vector<std::pair<u32, Bary>> ring;
                usize from = 0;
                bool found = false;
                for (u32 k = 0; k < 3; ++k) {
                    ring.push_back({v[k], Corner(k)});
                    if (mid[k] != kNone) {
                        if (!found)
                            from = ring.size();
                        found = true;
                        ring.push_back({mid[k], Middle(k, (k + 1) % 3)});
                    }
                }
                const usize n = ring.size();
                for (usize i = 1; i + 1 < n; ++i) {
                    const auto& a = ring[from];
                    const auto& b = ring[(from + i) % n];
                    const auto& c = ring[(from + i + 1) % n];
                    AddFrom(next, s, t, {a.first, b.first, c.first}, {a.second, b.second, c.second});
                }
            }
            nextDone.insert(nextDone.end(), next.triangleCount() - first, done[t]);
        }
        s = std::move(next);
        done = std::move(nextDone);
    }
    return true;
}

f32 Linear(f32 c) {
    return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
}

/// sRGB to CIELAB (D65): where distances are what an eye sees.
Vector3f ToLab(const Vector3f& srgb) {
    const f32 r = Linear(srgb.x), g = Linear(srgb.y), b = Linear(srgb.z);
    const f32 x = (0.4124f * r + 0.3576f * g + 0.1805f * b) / 0.95047f;
    const f32 y = 0.2126f * r + 0.7152f * g + 0.0722f * b;
    const f32 z = (0.0193f * r + 0.1192f * g + 0.9505f * b) / 1.08883f;
    const auto f = [](f32 t) { return t > 0.008856f ? std::cbrt(t) : 7.787f * t + 16.0f / 116.0f; };
    return {116.0f * f(y) - 16.0f, 500.0f * (f(x) - f(y)), 200.0f * (f(y) - f(z))};
}

f32 Distance2(const Vector3f& a, const Vector3f& b) {
    const Vector3f d = a - b;
    return d.x * d.x + d.y * d.y + d.z * d.z;
}

/// A colour of the model, weighted by the area it covers.
struct Swatch {
    Vector3f lab;
    Vector3f srgb;
    f32 weight = 0.0f;
};

/// @p count colours over @p swatches: median cut in CIELAB, refined by
/// k-means. Each is the weighted mean, in sRGB, of the swatches nearest it.
std::vector<Vector3f> FindPalette(const std::vector<Swatch>& swatches, u32 count) {
    std::vector<std::vector<u32>> boxes(1);
    for (u32 i = 0; i < swatches.size(); ++i)
        boxes[0].push_back(i);
    const auto spread = [&](const std::vector<u32>& box, u32& axis) {
        f32 low[3] = {1e9f, 1e9f, 1e9f}, high[3] = {-1e9f, -1e9f, -1e9f};
        f32 weight = 0.0f;
        for (const u32 i : box) {
            const f32 c[3] = {swatches[i].lab.x, swatches[i].lab.y, swatches[i].lab.z};
            for (u32 a = 0; a < 3; ++a) {
                low[a] = std::min(low[a], c[a]);
                high[a] = std::max(high[a], c[a]);
            }
            weight += swatches[i].weight;
        }
        axis = 0;
        for (u32 a = 1; a < 3; ++a)
            if (high[a] - low[a] > high[axis] - low[axis])
                axis = a;
        return (high[axis] - low[axis]) * std::sqrt(weight);
    };
    while (boxes.size() < count) {
        u32 widest = kNone, axis = 0;
        f32 best = 0.0f;
        for (u32 b = 0; b < boxes.size(); ++b) {
            u32 along = 0;
            const f32 size = boxes[b].size() > 1 ? spread(boxes[b], along) : 0.0f;
            if (size > best) {
                best = size;
                widest = b;
                axis = along;
            }
        }
        if (widest == kNone)
            break;
        std::vector<u32>& box = boxes[widest];
        const auto value = [&](u32 i) {
            const Vector3f& c = swatches[i].lab;
            return axis == 0 ? c.x : axis == 1 ? c.y : c.z;
        };
        std::sort(box.begin(), box.end(), [&](u32 a, u32 b) { return value(a) < value(b); });
        f32 total = 0.0f;
        for (const u32 i : box)
            total += swatches[i].weight;
        f32 run = 0.0f;
        usize cut = 1;
        for (; cut < box.size(); ++cut) {
            run += swatches[box[cut - 1]].weight;
            if (run >= total * 0.5f)
                break;
        }
        cut = std::clamp<usize>(cut, 1, box.size() - 1);
        std::vector<u32> upper(box.begin() + static_cast<std::ptrdiff_t>(cut), box.end());
        box.resize(cut);
        boxes.push_back(std::move(upper));
    }
    std::vector<Vector3f> centres;
    for (const std::vector<u32>& box : boxes) {
        Vector3f sum{0.0f, 0.0f, 0.0f};
        f32 weight = 0.0f;
        for (const u32 i : box) {
            sum = sum + swatches[i].lab * swatches[i].weight;
            weight += swatches[i].weight;
        }
        if (weight > 0.0f)
            centres.push_back(sum * (1.0f / weight));
    }
    std::vector<u32> nearest(swatches.size(), 0);
    for (u32 round = 0; round < 12; ++round) {
        for (u32 i = 0; i < swatches.size(); ++i) {
            f32 best = 1e30f;
            for (u32 c = 0; c < centres.size(); ++c)
                if (const f32 d = Distance2(swatches[i].lab, centres[c]); d < best) {
                    best = d;
                    nearest[i] = c;
                }
        }
        std::vector<Vector3f> sum(centres.size(), Vector3f{0.0f, 0.0f, 0.0f});
        std::vector<f32> weight(centres.size(), 0.0f);
        for (u32 i = 0; i < swatches.size(); ++i) {
            sum[nearest[i]] = sum[nearest[i]] + swatches[i].lab * swatches[i].weight;
            weight[nearest[i]] += swatches[i].weight;
        }
        for (u32 c = 0; c < centres.size(); ++c)
            if (weight[c] > 0.0f)
                centres[c] = sum[c] * (1.0f / weight[c]);
    }
    std::vector<Vector3f> srgb(centres.size(), Vector3f{0.0f, 0.0f, 0.0f});
    std::vector<f32> weight(centres.size(), 0.0f);
    for (u32 i = 0; i < swatches.size(); ++i) {
        srgb[nearest[i]] = srgb[nearest[i]] + swatches[i].srgb * swatches[i].weight;
        weight[nearest[i]] += swatches[i].weight;
    }
    std::vector<Vector3f> out;
    for (u32 c = 0; c < centres.size(); ++c)
        if (weight[c] > 0.0f)
            out.push_back(srgb[c] * (1.0f / weight[c]));
    return out;
}

/// `#RRGGBB` (or `RRGGBB`) as sRGB; none when it is not one.
std::optional<Vector3f> ParseColour(std::string text) {
    if (!text.empty() && text.front() == '#')
        text.erase(text.begin());
    if (text.size() != 6 || !std::all_of(text.begin(), text.end(), [](char c) { return std::isxdigit(static_cast<unsigned char>(c)); }))
        return std::nullopt;
    const u32 v = static_cast<u32>(std::strtoul(text.c_str(), nullptr, 16));
    return Vector3f{((v >> 16) & 0xFFu) / 255.0f, ((v >> 8) & 0xFFu) / 255.0f, (v & 0xFFu) / 255.0f};
}

/// Patches of one filament narrower than @p smallest join the neighbour they
/// share the longest border with. Returns the patches joined.
u32 JoinSmallPatches(const gp::Surface& s, std::vector<u32>& filamentOf, f32 smallest) {
    std::unordered_map<u64, std::array<u32, 2>> faces;
    for (u32 t = 0; t < s.triangleCount(); ++t)
        for (u32 k = 0; k < 3; ++k) {
            auto [it, fresh] = faces.try_emplace(EdgeKey(s.triangles[t][k], s.triangles[t][(k + 1) % 3]),
                                                 std::array<u32, 2>{t, kNone});
            if (!fresh && it->second[1] == kNone)
                it->second[1] = t;
        }
    u32 joined = 0;
    for (u32 round = 0; round < 4; ++round) {
        std::vector<u32> parent(s.triangleCount());
        for (u32 t = 0; t < parent.size(); ++t)
            parent[t] = t;
        const auto find = [&](u32 a) {
            while (parent[a] != a)
                a = parent[a] = parent[parent[a]];
            return a;
        };
        for (const auto& [key, pair] : faces)
            if (pair[1] != kNone && filamentOf[pair[0]] == filamentOf[pair[1]]) {
                const u32 a = find(pair[0]), b = find(pair[1]);
                if (a != b)
                    parent[std::max(a, b)] = std::min(a, b);
            }
        struct Patch {
            f32 area = 0.0f;
            f32 border = 0.0f;
            std::map<u32, f32> next; ///< Border shared with each other filament.
        };
        std::unordered_map<u32, Patch> patches;
        for (u32 t = 0; t < s.triangleCount(); ++t)
            patches[find(t)].area += FaceArea(s, t);
        for (const auto& [key, pair] : faces) {
            const f32 length = Length(s.points[static_cast<u32>(key >> 32)] - s.points[static_cast<u32>(key)]);
            const u32 a = find(pair[0]);
            if (pair[1] == kNone) {
                patches[a].border += length;
                continue;
            }
            const u32 b = find(pair[1]);
            if (a == b)
                continue;
            patches[a].border += length;
            patches[b].border += length;
            patches[a].next[filamentOf[pair[1]]] += length;
            patches[b].next[filamentOf[pair[0]]] += length;
        }
        std::unordered_map<u32, u32> becomes;
        for (const auto& [root, patch] : patches) {
            // A strip w wide: 2A / P is about w.
            if (patch.next.empty() || patch.border <= 0.0f || 2.0f * patch.area / patch.border >= smallest)
                continue;
            const auto widest = std::max_element(patch.next.begin(), patch.next.end(),
                                                 [](const auto& a, const auto& b) { return a.second < b.second; });
            becomes.emplace(root, widest->first);
        }
        if (becomes.empty())
            break;
        joined += static_cast<u32>(becomes.size());
        for (u32 t = 0; t < s.triangleCount(); ++t)
            if (const auto found = becomes.find(find(t)); found != becomes.end())
                filamentOf[t] = found->second;
    }
    return joined;
}

std::string Hex(const std::array<u8, 4>& c) {
    char text[8];
    std::snprintf(text, sizeof(text), "#%02X%02X%02X", c[0], c[1], c[2]);
    return text;
}

} // namespace

void PaintCorners(PrintDraft& draft, gp::Surface& surface) {
    const PrintExportOptions& options = draft.request.options;
    const Sampler sampler(draft);
    const f32 detail = std::max(options.colourDetailMm, 0.05f);
    const u32 before = surface.triangleCount();
    const bool whole = SplitWhereColourVaries(surface, sampler, detail);
    std::vector<std::array<u8, 4>> corners(static_cast<usize>(surface.triangleCount()) * 3);
    for (u32 t = 0; t < surface.triangleCount(); ++t)
        for (u32 k = 0; k < 3; ++k)
            corners[t * 3 + k] = ToBytes(sampler.at(surface, t, Corner(k)));
    surface.colour = std::move(corners);
    char line[160];
    std::snprintf(line, sizeof(line), "colour: vertex colours, %u faces split to %u for %.2f mm of detail", before,
                  surface.triangleCount(), static_cast<double>(detail));
    draft.report.diagnostics.info(wem::DiagCode::Unspecified, line);
    if (!whole)
        draft.report.diagnostics.warn(wem::DiagCode::Unspecified,
                                      "colour: the split stopped at two million faces; the finest colour is coarser");
}

void PaintFilaments(PrintDraft& draft, gp::Surface& surface, std::vector<u32>& filamentOf) {
    const PrintExportOptions& options = draft.request.options;
    auto& diagnostics = draft.report.diagnostics;
    const Sampler sampler(draft);
    if (!SplitWhereColourVaries(surface, sampler, kSmallestPatchMm))
        diagnostics.warn(wem::DiagCode::Unspecified,
                         "colour: the split stopped at two million faces; the finest colour is coarser");
    const u32 count = surface.triangleCount();
    std::vector<Vector3f> colour(count);
    for (u32 t = 0; t < count; ++t)
        colour[t] = Mean(sampler.samples(surface, t));

    // The team's faces: what changes when the team colour does (§11, step 4).
    std::vector<u8> team(count, 0);
    bool anyTeam = false;
    const u32 shown = draft.request.teamColor;
    if (options.teamFilament) {
        const Sampler other(draft, (~shown & 0x00FFFFFFu) | (shown & 0xFF000000u));
        for (u32 t = 0; t < count; ++t) {
            const Vector3f moved = Mean(other.samples(surface, t)) - colour[t];
            if (std::max({std::fabs(moved.x), std::fabs(moved.y), std::fabs(moved.z)}) > kTeamShift) {
                team[t] = 1;
                anyTeam = true;
            }
        }
    }

    std::vector<Vector3f> palette;
    for (const std::string& text : options.filamentColours) {
        if (const std::optional<Vector3f> c = ParseColour(text))
            palette.push_back(*c);
        else
            diagnostics.warn(wem::DiagCode::Unspecified, "filaments: '" + text + "' is not a #RRGGBB colour; skipped");
    }
    if (palette.empty()) {
        // Faces pooled by colour, 5 bits a channel, each weighted by its area.
        std::unordered_map<u32, Swatch> pooled;
        for (u32 t = 0; t < count; ++t) {
            if (team[t])
                continue;
            const std::array<u8, 4> c = ToBytes(colour[t]);
            Swatch& swatch = pooled[(c[0] >> 3) << 10 | (c[1] >> 3) << 5 | (c[2] >> 3)];
            const f32 area = FaceArea(surface, t);
            swatch.srgb = swatch.srgb + colour[t] * area;
            swatch.weight += area;
        }
        std::vector<Swatch> swatches;
        for (auto& [key, swatch] : pooled) {
            if (!(swatch.weight > 0.0f))
                continue;
            swatch.srgb = swatch.srgb * (1.0f / swatch.weight);
            swatch.lab = ToLab(swatch.srgb);
            swatches.push_back(swatch);
        }
        palette = FindPalette(swatches, std::clamp(options.filaments, 1u, 16u) - (anyTeam && options.filaments > 1 ? 1u : 0u));
    }
    if (palette.empty())
        palette.push_back({kPrintBaseColour.x, kPrintBaseColour.y, kPrintBaseColour.z});
    std::vector<Vector3f> lab;
    for (const Vector3f& c : palette)
        lab.push_back(ToLab(c));

    const u32 teamFilament = static_cast<u32>(palette.size());
    filamentOf.assign(count, 0);
    for (u32 t = 0; t < count; ++t) {
        if (team[t]) {
            filamentOf[t] = teamFilament;
            continue;
        }
        const Vector3f at = ToLab(colour[t]);
        f32 best = 1e30f;
        for (u32 c = 0; c < lab.size(); ++c)
            if (const f32 d = Distance2(at, lab[c]); d < best) {
                best = d;
                filamentOf[t] = c;
            }
    }
    if (anyTeam)
        palette.push_back({(shown & 0xFFu) / 255.0f, ((shown >> 8) & 0xFFu) / 255.0f, ((shown >> 16) & 0xFFu) / 255.0f});
    const u32 joined = JoinSmallPatches(surface, filamentOf, kSmallestPatchMm);

    draft.filaments.clear();
    for (const Vector3f& c : palette)
        draft.filaments.push_back(ToBytes(c));
    surface.colour.assign(static_cast<usize>(count) * 3, {});
    for (u32 t = 0; t < count; ++t)
        for (u32 k = 0; k < 3; ++k)
            surface.colour[t * 3 + k] = draft.filaments[filamentOf[t]];

    std::string note = "filaments: " + std::to_string(draft.filaments.size()) + " (";
    for (usize i = 0; i < draft.filaments.size(); ++i)
        note += (i ? " " : "") + Hex(draft.filaments[i]);
    note += anyTeam ? "; the last is the team's)" : ")";
    if (joined > 0)
        note += ", " + std::to_string(joined) + " patch(es) under 0.8 mm joined their neighbours";
    diagnostics.info(wem::DiagCode::Unspecified, note);
}

} // namespace whiteout::flakes::print
