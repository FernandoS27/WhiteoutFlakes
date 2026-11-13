#pragma once

// ============================================================================
// What a marquee or a lasso catches: anything with a part inside, as 3ds Max's
// Crossing selects, not only what lies wholly inside. Every workspace's drag
// asks this one region (the element levels, UV, Skin, Mesh), so they agree.
//
// 2D, in whatever plane the caller projected into (NDC, UV), and even-odd, so
// a lasso that crosses itself reads as the eye reads it. Device-free.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <span>
#include <vector>

namespace whiteout::flakes::edit {

class DragRegion {
public:
    /// @p outline is held, not copied.
    explicit DragRegion(std::span<const Vector2f> outline);

    /// Fewer than three corners: nothing is inside.
    bool Empty() const {
        return outline_.size() < 3;
    }
    Vector2f Low() const {
        return lo_;
    }
    Vector2f High() const {
        return hi_;
    }

    bool Contains(Vector2f p) const;
    /// Whether any point of the segment @p a – @p b is inside. With @p at, also
    /// where: the middle of the first stretch of it that is, as a fraction from @p a.
    bool MeetsSegment(Vector2f a, Vector2f b, f32* at = nullptr) const;
    /// Whether the closed polygon @p ring (a face, convex or not) shares a point
    /// with the region: a corner inside, a side across the outline, or the
    /// region wholly inside the ring.
    bool MeetsPolygon(std::span<const Vector2f> ring) const;

private:
    std::span<const Vector2f> outline_;
    Vector2f lo_{0, 0};
    Vector2f hi_{0, 0};
    mutable std::vector<f32> cuts_;
};

/// A point times the view's projection (row vectors), before the divide.
struct ClipPoint {
    f32 x = 0, y = 0, z = 0, w = 0;
};
ClipPoint ToClipPoint(const Matrix44f& toClip, const Vector3f& p);
/// @p c in NDC; false when it is behind the eye, or on it.
bool FrontPoint(const ClipPoint& c, Vector2f& ndc);

/// @p ring cut to what is in front of the eye, in NDC, into @p out: empty when
/// all of it is behind. A face the eye stands in still meets the region by the
/// part of it on screen.
void FrontNdc(std::span<const ClipPoint> ring, std::vector<Vector2f>& out);

/// A segment cut to what is in front of the eye.
struct FrontSegment {
    Vector2f a{0, 0}, b{0, 0}; ///< NDC.
    f32 t0 = 0.0f, t1 = 1.0f;  ///< Where its ends are along the 3D segment.
    f32 w0 = 1.0f, w1 = 1.0f;  ///< Their clip w.
    /// The fraction along the 3D segment of the point @p s of the way from `a`
    /// to `b` on screen: the divide by w undone.
    f32 Along(f32 s) const {
        const f32 u = s * w0 / ((1.0f - s) * w1 + s * w0);
        return t0 + (t1 - t0) * u;
    }
};
/// False when all of @p a – @p b is behind the eye.
bool CutToFront(const ClipPoint& a, const ClipPoint& b, FrontSegment& out);

} // namespace whiteout::flakes::edit
