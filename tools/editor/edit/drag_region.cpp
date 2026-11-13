#include "edit/drag_region.h"

#include <algorithm>
#include <limits>

namespace whiteout::flakes::edit {

namespace {

/// A clip w at or under this is behind the eye, or on it.
constexpr f32 kFrontW = 1e-6f;

f32 Cross(Vector2f u, Vector2f v) {
    return u.x * v.y - u.y * v.x;
}

bool EvenOdd(std::span<const Vector2f> ring, Vector2f p) {
    bool in = false;
    for (usize i = 0, j = ring.size() - 1; i < ring.size(); j = i++) {
        const Vector2f& a = ring[i];
        const Vector2f& b = ring[j];
        if ((a.y > p.y) != (b.y > p.y) && p.x < (b.x - a.x) * (p.y - a.y) / (b.y - a.y) + a.x)
            in = !in;
    }
    return in;
}

/// Each segment's ends on opposite sides of the other's line.
bool Cross(Vector2f a, Vector2f b, Vector2f p, Vector2f q) {
    return (Cross(q - p, a - p) > 0.0f) != (Cross(q - p, b - p) > 0.0f) &&
           (Cross(b - a, p - a) > 0.0f) != (Cross(b - a, q - a) > 0.0f);
}

ClipPoint Lerp(const ClipPoint& a, const ClipPoint& b, f32 t) {
    return {a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t, a.w + (b.w - a.w) * t};
}

Vector2f Ndc(const ClipPoint& c) {
    return {c.x / c.w, c.y / c.w};
}

} // namespace

DragRegion::DragRegion(std::span<const Vector2f> outline) : outline_(outline) {
    constexpr f32 kBig = std::numeric_limits<f32>::max();
    lo_ = {kBig, kBig};
    hi_ = {-kBig, -kBig};
    for (const Vector2f& p : outline_) {
        lo_ = {std::min(lo_.x, p.x), std::min(lo_.y, p.y)};
        hi_ = {std::max(hi_.x, p.x), std::max(hi_.y, p.y)};
    }
}

bool DragRegion::Contains(Vector2f p) const {
    if (Empty() || p.x < lo_.x || p.x > hi_.x || p.y < lo_.y || p.y > hi_.y)
        return false;
    return EvenOdd(outline_, p);
}

bool DragRegion::MeetsSegment(Vector2f a, Vector2f b, f32* at) const {
    if (Empty() || std::max(a.x, b.x) < lo_.x || std::min(a.x, b.x) > hi_.x || std::max(a.y, b.y) < lo_.y ||
        std::min(a.y, b.y) > hi_.y)
        return false;
    if (!at && (Contains(a) || Contains(b)))
        return true;
    // Where it crosses the outline, in order: the stretches between are wholly
    // in or wholly out, so each one's middle says which.
    cuts_.assign({0.0f, 1.0f});
    for (usize i = 0, j = outline_.size() - 1; i < outline_.size(); j = i++) {
        const Vector2f& p = outline_[j];
        const Vector2f& q = outline_[i];
        if (!Cross(a, b, p, q))
            continue;
        const f32 o1 = Cross(q - p, a - p), o2 = Cross(q - p, b - p);
        cuts_.push_back(o1 / (o1 - o2));
    }
    std::sort(cuts_.begin(), cuts_.end());
    for (usize k = 0; k + 1 < cuts_.size(); ++k) {
        if (!(cuts_[k + 1] > cuts_[k]))
            continue;
        const f32 mid = (cuts_[k] + cuts_[k + 1]) * 0.5f;
        if (Contains(a + (b - a) * mid)) {
            if (at)
                *at = mid;
            return true;
        }
    }
    return false;
}

bool DragRegion::MeetsPolygon(std::span<const Vector2f> ring) const {
    if (Empty() || ring.size() < 3)
        return false;
    Vector2f lo = ring.front(), hi = ring.front();
    for (const Vector2f& p : ring) {
        lo = {std::min(lo.x, p.x), std::min(lo.y, p.y)};
        hi = {std::max(hi.x, p.x), std::max(hi.y, p.y)};
    }
    if (hi.x < lo_.x || lo.x > hi_.x || hi.y < lo_.y || lo.y > hi_.y)
        return false;
    for (const Vector2f& p : ring)
        if (Contains(p))
            return true;
    for (usize i = 0, j = ring.size() - 1; i < ring.size(); j = i++)
        for (usize k = 0, l = outline_.size() - 1; k < outline_.size(); l = k++)
            if (Cross(ring[j], ring[i], outline_[l], outline_[k]))
                return true;
    return EvenOdd(ring, outline_.front());
}

ClipPoint ToClipPoint(const Matrix44f& toClip, const Vector3f& p) {
    const auto& c = toClip.data;
    return {p.x * c[0][0] + p.y * c[1][0] + p.z * c[2][0] + c[3][0],
            p.x * c[0][1] + p.y * c[1][1] + p.z * c[2][1] + c[3][1],
            p.x * c[0][2] + p.y * c[1][2] + p.z * c[2][2] + c[3][2],
            p.x * c[0][3] + p.y * c[1][3] + p.z * c[2][3] + c[3][3]};
}

bool FrontPoint(const ClipPoint& c, Vector2f& ndc) {
    if (!(c.w > kFrontW))
        return false;
    ndc = Ndc(c);
    return true;
}

void FrontNdc(std::span<const ClipPoint> ring, std::vector<Vector2f>& out) {
    out.clear();
    for (usize i = 0; i < ring.size(); ++i) {
        const ClipPoint& p = ring[i];
        const ClipPoint& q = ring[(i + 1) % ring.size()];
        const bool pIn = p.w > kFrontW, qIn = q.w > kFrontW;
        if (pIn)
            out.push_back(Ndc(p));
        if (pIn != qIn) {
            ClipPoint m = Lerp(p, q, (kFrontW - p.w) / (q.w - p.w));
            m.w = kFrontW;
            out.push_back(Ndc(m));
        }
    }
}

bool CutToFront(const ClipPoint& a, const ClipPoint& b, FrontSegment& out) {
    const bool aIn = a.w > kFrontW, bIn = b.w > kFrontW;
    if (!aIn && !bIn)
        return false;
    ClipPoint p = a, q = b;
    out.t0 = 0.0f;
    out.t1 = 1.0f;
    // Clip space is linear along the segment, so a fraction there is one in 3D.
    const f32 cut = aIn == bIn ? 0.0f : (kFrontW - a.w) / (b.w - a.w);
    if (!aIn) {
        p = Lerp(a, b, cut);
        p.w = kFrontW;
        out.t0 = cut;
    } else if (!bIn) {
        q = Lerp(a, b, cut);
        q.w = kFrontW;
        out.t1 = cut;
    }
    out.a = Ndc(p);
    out.b = Ndc(q);
    out.w0 = p.w;
    out.w1 = q.w;
    return true;
}

} // namespace whiteout::flakes::edit
