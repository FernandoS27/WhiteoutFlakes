// The world casts, included at the end of scene.h: the traversal is templated on the
// callback, so it lives in the header.
#pragma once

#include <cmath>
#include "snowball/alloc.h"

namespace snowball {

template <typename Callback>
void Scene::RayCast(const Vec4& p1, const Vec4& p2, f32 maxFraction, u32 treeMask,
                    const QueryFilter& filter, Callback&& callback) const {
    ShapeCast(p1, p2, maxFraction, treeMask, filter, CastShape{}, std::forward<Callback>(callback));
}

template <typename Callback>
void Scene::ShapeCast(const Vec4& p1, const Vec4& p2, f32 maxFraction, u32 treeMask,
                      const QueryFilter& filter, const CastShape& shape,
                      Callback&& callback) const {
    if (shape.vertices.size() > static_cast<usize>(kMaxCastVertices)) {
        return;
    }
    // A non-finite input casts nothing (V11): D4 answers it with hits that are not there.
    const auto finite = [](const Vec4& v) {
        return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
    };
    if (!finite(p1) || !finite(p2) || !finite(p2 - p1) || !std::isfinite(maxFraction) ||
        !std::isfinite(shape.radius) || !finite(shape.rotation) ||
        !std::isfinite(shape.rotation.w)) {
        return;
    }
    for (const Vec4& v : shape.vertices) {
        if (!finite(v)) {
            return;
        }
    }
    const auto minps = [](const Vec4& a, const Vec4& b) {
        return Vec4{a.x < b.x ? a.x : b.x, a.y < b.y ? a.y : b.y, a.z < b.z ? a.z : b.z,
                    a.w < b.w ? a.w : b.w};
    };
    const auto maxps = [](const Vec4& a, const Vec4& b) {
        return Vec4{a.x > b.x ? a.x : b.x, a.y > b.y ? a.y : b.y, a.z > b.z ? a.z : b.z,
                    a.w > b.w ? a.w : b.w};
    };
    // The walk culls with the swept shape's rotated box: its centre moves along the segment
    // and its half extents, plus the radius, inflate every node (D4 0x141A40050).
    Vec4 a = p1;
    Vec4 b = p2;
    Vec4 extent = Vec4::Splat(shape.radius);
    if (!shape.vertices.empty()) {
        const Mtx cols = SolverRotation(shape.rotation);
        const auto offset = [&](const Vec4& v) {
            return (cols.c[0] * v.x + cols.c[1] * v.y) + cols.c[2] * v.z;
        };
        Vec4 lo = offset(shape.vertices[0]);
        Vec4 hi = lo;
        for (usize i = 1; i < shape.vertices.size(); ++i) {
            const Vec4 w = offset(shape.vertices[i]);
            lo = minps(lo, w);
            hi = maxps(hi, w);
        }
        const Vec4 centre = (hi + lo) * 0.5f;
        a = p1 + centre;
        b = p2 + centre;
        extent = (hi - lo) * 0.5f + Vec4::Splat(shape.radius);
    }
    const Vec4 d = b - a;
    const Vec4 absD{std::abs(d.x) + 1.1920929e-7f, std::abs(d.y) + 1.1920929e-7f,
                    std::abs(d.z) + 1.1920929e-7f, 0.0f};
    CastInput in;
    in.p1 = p1;
    in.p2 = p2;
    in.vertices = shape.vertices;
    in.rotation = shape.rotation;
    in.radius = shape.radius;
    in.reportInitialOverlap = shape.reportInitialOverlap;
    f32 fraction = maxFraction;  // a clip carries into every later tree
    Vector<i32> stack;
    // The callback may not restructure the scene under the walk (see IsLocked); restored, not
    // cleared, so a cast from inside a callback leaves the outer one locked.
    const bool wasLocked = locked_;
    locked_ = true;
    for (i32 t = 0; t < kProxyTreeCount; ++t) {
        if (((treeMask >> t) & 1u) == 0) {
            continue;
        }
        const AabbTree& tree = broadphase_.Tree(static_cast<ProxyTree>(t));
        if (tree.Root() == kNullNode) {
            continue;
        }
        f32 treeFraction = fraction;
        Vec4 end = a + d * treeFraction;
        Vec4 segmentLower = minps(a, end);
        Vec4 segmentUpper = maxps(a, end);
        stack.clear();
        stack.push_back(tree.Root());
        bool stop = false;
        while (!stack.empty() && !stop) {
            const i32 index = stack.back();
            stack.pop_back();
            const TreeNode& node = tree.Nodes()[static_cast<usize>(index)];
            const Vec4 lo = node.aabb.lower - extent;
            const Vec4 hi = extent + node.aabb.upper;
            const Vec4 over1 = segmentUpper - lo;
            const Vec4 over2 = hi - segmentLower;
            if (std::signbit(over1.x) || std::signbit(over1.y) || std::signbit(over1.z) ||
                std::signbit(over2.x) || std::signbit(over2.y) || std::signbit(over2.z)) {
                continue;
            }
            // Segment/box separating axes: the three cross products of the segment with the box's.
            const Vec4 half = (hi - lo) * 0.5f;
            const Vec4 arm = a - (hi + lo) * 0.5f;
            const Vec4 cross = Cross3(arm, d);
            const f32 reachX = absD.y * half.z + half.y * absD.z;
            const f32 reachY = absD.z * half.x + half.z * absD.x;
            const f32 reachZ = absD.x * half.y + half.x * absD.y;
            if (0.005f < std::abs(cross.x) - reachX || 0.005f < std::abs(cross.y) - reachY ||
                0.005f < std::abs(cross.z) - reachZ) {
                continue;
            }
            if (!node.IsLeaf()) {
                stack.push_back(node.child1);
                stack.push_back(node.child2);
                continue;
            }
            const FixtureId fixture = static_cast<FixtureId>(node.userData);
            if (!PassesQueryFilter(fixtures_[static_cast<usize>(fixture)], filter)) {
                continue;
            }
            in.maxFraction = treeFraction;
            RayHit hit;
            if (!CastFixture(fixture, in, filter.categoryBits, hit)) {
                continue;
            }
            const i32 code = callback(hit);
            if (code == kRayClip) {
                fraction = fraction < hit.fraction ? fraction : hit.fraction;
                if (hit.fraction < treeFraction) {
                    treeFraction = hit.fraction;
                    end = a + d * treeFraction;
                    segmentLower = minps(a, end);
                    segmentUpper = maxps(a, end);
                }
            } else if (code == kRayStop) {
                stop = true;
            }
        }
    }
    locked_ = wasLocked;
}

}  // namespace snowball
