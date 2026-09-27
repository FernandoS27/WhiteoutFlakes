//===----------------------------------------------------------------------===//
// cloth_cook.cpp -- mesh -> ClothAsset (see cloth_cook.h). Not engine code: nothing here is
// bound to Domino's arithmetic, only to the record's layout rules.
//===----------------------------------------------------------------------===//
#include "snowball/cloth_cook.h"

#include <algorithm>
#include <cmath>
#include "snowball/alloc.h"

namespace snowball {
namespace {

using Pair = std::array<i32, 2>;

Pair Ordered(i32 a, i32 b) { return a < b ? Pair{a, b} : Pair{b, a}; }

f32 Distance(const Vec4& a, const Vec4& b) {
    const Vec4 d = a - b;
    return std::sqrt(Dot3(d, d));
}

Vec4 Normalized(const Vec4& v) {
    const f32 len2 = Dot3(v, v);
    return len2 > 0.0f ? v * (1.0f / std::sqrt(len2)) : Vec4{};
}

/// Greedy packing into quads of vertex-disjoint pairs; appends to the asset's pair arrays.
/// False once a batch would start past the record's 16-bit pair index.
bool Pack(const Vector<Pair>& pairs, ClothAsset& a, Vector<ClothBatch>& batches) {
    batches.clear();
    Vector<Pair> pending = pairs;
    while (!pending.empty()) {
        Vector<Pair> quad;
        Vector<Pair> rest;
        Set<i32> used;
        for (const Pair& p : pending) {
            if (quad.size() < 4 && !used.count(p[0]) && !used.count(p[1])) {
                quad.push_back(p);
                used.insert(p[0]);
                used.insert(p[1]);
            } else {
                rest.push_back(p);
            }
        }
        pending = std::move(rest);
        if (a.pairs.size() + 4 > 0xFFFF) {
            return false;
        }
        const auto start = static_cast<u16>(a.pairs.size());
        const auto real = static_cast<u16>(quad.size());
        while (quad.size() < 4) {
            quad.push_back(quad[0]);
        }
        for (const Pair& p : quad) {
            a.pairs.push_back({static_cast<i16>(p[0]), static_cast<i16>(p[1])});
            a.restLength.push_back(Distance(a.rest[p[0]], a.rest[p[1]]));
        }
        batches.push_back(ClothBatch{start, static_cast<u16>(start + real)});
    }
    return batches.size() <= 0x7FFF;
}

}  // namespace

bool CookCloth(const ClothMesh& mesh, ClothCooked& out) {
    // The record counts particles in i16 *after* padding to a multiple of four, and triangles
    // in i16 as well.
    if (mesh.vertices.size() > 32764 || mesh.triangles.size() > 0x7FFF) {
        return false;
    }
    const i32 n = static_cast<i32>(mesh.vertices.size());
    for (const ClothMeshVertex& v : mesh.vertices) {
        // A NaN passes both "pinned" and "live pair" tests below, and a constraint on it (or
        // on an infinite one) turns its partner NaN too.
        if (!std::isfinite(v.inverseMass)) {
            return false;
        }
    }
    for (const auto& t : mesh.triangles) {
        for (i32 v : t) {
            if (v < 0 || v >= n) {
                return false;
            }
        }
    }
    const auto pinned = [&](i32 v) {
        return mesh.vertices[v].pinned || mesh.vertices[v].inverseMass == 0.0f;
    };

    // Pinned vertices first, each group in vertex order.
    out.particleOf.assign(n, -1);
    Vector<i32> vertexOf;
    for (i32 pass = 0; pass < 2; ++pass) {
        for (i32 v = 0; v < n; ++v) {
            if (pinned(v) == (pass == 0)) {
                out.particleOf[v] = static_cast<i32>(vertexOf.size());
                vertexOf.push_back(v);
            }
        }
    }
    ClothAsset& a = out.asset;
    a = ClothAsset{};
    a.count = static_cast<i16>(n);
    a.padded = static_cast<i16>((n + 3) & ~3);
    const i32 np = a.padded;
    a.firstSimulated = static_cast<i16>(std::count_if(
        mesh.vertices.begin(), mesh.vertices.end(),
        [&](const ClothMeshVertex& v) { return v.pinned || v.inverseMass == 0.0f; }));
    a.rest.assign(np, Vec4{});
    a.weight.assign(np, 0.0f);
    a.pullWeight.assign(np, 0.0f);
    a.skinBlend.assign(np, 0.0f);
    a.skinWeights.assign(np, Vec4{1.0f, 0.0f, 0.0f, 0.0f});
    a.skinBones.assign(np, {});
    a.outputMap.assign(np, -1);
    for (i32 i = 0; i < n; ++i) {
        const ClothMeshVertex& v = mesh.vertices[vertexOf[i]];
        a.rest[i] = Vec4{v.position.x, v.position.y, v.position.z, 0.0f};
        a.weight[i] = i < a.firstSimulated ? 0.0f : v.inverseMass;
        a.pullWeight[i] = v.pullWeight;
        a.skinBlend[i] = v.skinBlend;
        a.skinWeights[i] = v.weights;
        a.skinBones[i] = v.bones;
        a.outputMap[i] = static_cast<i16>(vertexOf[i]);
    }
    for (const auto& t : mesh.triangles) {
        a.triangles.push_back({static_cast<i16>(out.particleOf[t[0]]),
                               static_cast<i16>(out.particleOf[t[1]]),
                               static_cast<i16>(out.particleOf[t[2]])});
    }

    // Edges, and for each edge the vertices opposite it.
    Map<Pair, Vector<i32>> opposite;
    for (const auto& t : a.triangles) {
        for (i32 k = 0; k < 3; ++k) {
            opposite[Ordered(t[k], t[(k + 1) % 3])].push_back(t[(k + 2) % 3]);
        }
    }
    Vector<Pair> structural;
    Set<Pair> seen;
    Vector<Vector<i32>> neighbours(n);
    for (const auto& [edge, opp] : opposite) {
        structural.push_back(edge);
        seen.insert(edge);
        neighbours[edge[0]].push_back(edge[1]);
        neighbours[edge[1]].push_back(edge[0]);
    }
    Vector<Pair> cross;
    for (const auto& [edge, opp] : opposite) {
        for (size_t x = 0; x < opp.size(); ++x) {
            for (size_t y = x + 1; y < opp.size(); ++y) {
                const Pair p = Ordered(opp[x], opp[y]);
                if (p[0] != p[1] && seen.insert(p).second) {
                    cross.push_back(p);
                }
            }
        }
    }
    // A pair between two immovable particles would divide by a zero weight sum.
    const auto live = [&](Vector<Pair> ps) {
        ps.erase(std::remove_if(ps.begin(), ps.end(),
                                [&](const Pair& p) {
                                    return a.weight[p[0]] + a.weight[p[1]] == 0.0f;
                                }),
                 ps.end());
        return ps;
    };
    if (!Pack(live(structural), a, a.phases[3]) || !Pack(live(cross), a, a.phases[2])) {
        return false;
    }

    // Breadth-first from the pins: level, parent, tether root and length.
    a.level.assign(np, 0);
    a.parent.assign(np, -1);
    a.tetherRoot.assign(np, -1);
    a.tetherLength.assign(np, 0.0f);
    Vector<i32> depth(n, -1);
    Deque<i32> queue;
    for (i32 i = 0; i < a.firstSimulated; ++i) {
        depth[i] = 0;
        queue.push_back(i);
    }
    i32 maxLevel = 0;
    while (!queue.empty()) {
        const i32 i = queue.front();
        queue.pop_front();
        Vector<i32> next = neighbours[i];
        std::sort(next.begin(), next.end());
        for (i32 j : next) {
            if (depth[j] != -1) {
                continue;
            }
            depth[j] = depth[i] + 1;
            maxLevel = std::max(maxLevel, depth[j]);
            a.parent[j] = static_cast<i16>(i);
            a.tetherRoot[j] = a.tetherRoot[i] == -1 ? static_cast<i16>(i) : a.tetherRoot[i];
            a.tetherLength[j] = a.tetherLength[i] + Distance(a.rest[i], a.rest[j]);
            queue.push_back(j);
        }
    }
    for (i32 i = 0; i < n; ++i) {
        a.level[i] = static_cast<i16>(std::max(depth[i], 0));
    }
    a.lutLevels = static_cast<i16>(maxLevel);

    // Rest frames: the solver's basis on the rest mesh, stored inverted.
    Vector<Vec4> normal(n);
    for (const auto& t : a.triangles) {
        const Vec4 nrm = Cross3(a.rest[t[1]] - a.rest[t[0]], a.rest[t[2]] - a.rest[t[0]]);
        for (i16 v : t) {
            normal[v] = normal[v] + nrm;
        }
    }
    a.frameNeighbour.assign(np, 0);
    a.attachNormal.assign(np, Vec4{});
    a.refFrame.assign(np, {Vec4{1.0f, 0.0f, 0.0f, 0.0f}, Vec4{0.0f, 1.0f, 0.0f, 0.0f},
                           Vec4{0.0f, 0.0f, 1.0f, 0.0f}, Vec4{0.0f, 0.0f, 0.0f, 1.0f}});
    for (i32 i = 0; i < n; ++i) {
        Vector<i32> next = neighbours[i];
        std::sort(next.begin(), next.end());
        // The far end of the longest edge, as SC2's authoring picks it: a short edge can
        // lie nearly along the normal, and the tangent projected off it then swings the
        // whole frame at the slightest fold.
        i32 far = i;
        f32 longest = 0.0f;
        for (i32 j : next) {
            const f32 len = Distance(a.rest[j], a.rest[i]);
            if (len > longest) {
                longest = len;
                far = j;
            }
        }
        a.frameNeighbour[i] = static_cast<i16>(far);
        const Vec4 nrm = Normalized(normal[i]);
        a.attachNormal[i] = nrm;
        const Vec4 v = a.rest[a.frameNeighbour[i]] - a.rest[i];
        const Vec4 tan = Normalized(v - nrm * Dot3(v, nrm));
        if (Dot3(nrm, nrm) == 0.0f || Dot3(tan, tan) == 0.0f) {
            continue;
        }
        const Vec4 bin = Cross3(nrm, tan);
        // out[row] = ref[row].x T + ref[row].y B + ref[row].z N is the identity when ref is
        // the transpose of {T, B, N}.
        a.refFrame[i] = {Vec4{tan.x, bin.x, nrm.x, 0.0f}, Vec4{tan.y, bin.y, nrm.y, 0.0f},
                         Vec4{tan.z, bin.z, nrm.z, 0.0f}, Vec4{0.0f, 0.0f, 0.0f, 1.0f}};
    }
    a.capsules = mesh.capsules;
    a.planes = mesh.planes;
    a.bind = mesh.bind;
    a.boneMap = mesh.boneMap;
    a.density = mesh.density;
    return true;
}

}  // namespace snowball
