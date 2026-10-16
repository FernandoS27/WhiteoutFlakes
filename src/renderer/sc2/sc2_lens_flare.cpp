#include "sc2_lens_flare.h"

#include <algorithm>
#include <cmath>

namespace whiteout::flakes::renderer::sc2 {

namespace {
// The manager's constants: sprite sizes are in 1/1920ths of the viewport
// width, and an offset scales by how far the light is along the screen's
// diagonal, -1 at one corner to 1 at the other.
constexpr f32 kSizeUnit = 1.0f / 1920.0f;
constexpr f32 kOffsetGain = 1.4144272f;
constexpr f32 kMinDepth = 0.01f;
} // namespace

u32 BuildSc2LensFlare(const Sc2LensFlareDesc& desc, const Sc2LensFlareFrame& frame,
                      std::vector<Sc2FlareVertex>& out) {
    const f32 x = frame.ndcX;
    const f32 y = frame.ndcY;
    // The light's distance from the centre, in the manager's metric.
    const f32 d = std::max(std::abs(x), std::abs(y));
    f32 fade = 1.0f;
    if (desc.distanceFade > 0.0f) {
        const f32 depth = std::max(frame.viewDepth, kMinDepth);
        fade = std::min(1.0f, desc.distanceFade / (depth * depth));
    }
    const f32 hdrScale = frame.hdr * frame.intensity;
    const f32 ux = x * 0.5f + 0.5f;
    const f32 uy = y * 0.5f + 0.5f;
    const f32 offsetScale = std::sqrt(ux * ux + uy * uy) * kOffsetGain - 1.0f;
    const f32 len = std::sqrt(x * x + y * y);
    const Vector2f dir = len > 0.0f ? Vector2f{x / len, y / len} : Vector2f{1.0f, 0.0f};
    const f32 cols = static_cast<f32>(std::max(desc.columns, 1u));
    const f32 rows = static_cast<f32>(std::max(desc.rows, 1u));

    const u32 before = static_cast<u32>(out.size());
    for (const Sc2LensFlareSprite& s : desc.sprites) {
        f32 t = 1.0f;
        if (s.fadeIn.y != 0.0f) {
            const f32 a = (d - s.fadeIn.x) * s.fadeIn.y;
            t = a < 0.0f ? 0.0f : std::min(a, 1.0f);
        }
        if (s.fadeOut.y != 0.0f) {
            const f32 b = (d - s.fadeOut.x) * s.fadeOut.y;
            t *= b < 0.0f ? 1.0f : 1.0f - std::min(b, 1.0f);
        }
        const f32 alpha = t * fade * s.color.w;
        if (alpha <= 0.0f)
            continue;
        const f32 sx = ((s.size.x - s.sizeFaded.x) * t + s.sizeFaded.x) * frame.size;
        const f32 sy = ((s.size.y - s.sizeFaded.y) * t + s.sizeFaded.y) * frame.size;
        const Vector2f ax = s.faceCenter ? dir : Vector2f{1.0f, 0.0f};
        const Vector2f ay = s.faceCenter ? Vector2f{-dir.y, dir.x} : Vector2f{0.0f, 1.0f};
        const f32 cx = s.position * x + s.offset.x * offsetScale;
        const f32 cy = s.position * y + s.offset.y * offsetScale;
        const f32 kx = kSizeUnit;
        const f32 ky = kSizeUnit * frame.aspect;

        const f32 col = static_cast<f32>(s.cell % std::max(desc.columns, 1u));
        const f32 row = static_cast<f32>(s.cell / std::max(desc.columns, 1u));
        const f32 u0 = col / cols, u1 = (col + 1.0f) / cols;
        const f32 v0 = row / rows, v1 = (row + 1.0f) / rows;

        const f32 r = frame.color.x * s.color.x * hdrScale;
        const f32 g = frame.color.y * s.color.y * hdrScale;
        const f32 bl = frame.color.z * s.color.z * hdrScale;
        const f32 al = alpha * hdrScale;
        const auto corner = [&](f32 a, f32 b, f32 u, f32 v) {
            Sc2FlareVertex vtx;
            vtx.x = cx + (a * sx * ax.x + b * sy * ay.x) * kx;
            vtx.y = cy + (a * sx * ax.y + b * sy * ay.y) * ky;
            vtx.u = u;
            vtx.v = v;
            vtx.r = r;
            vtx.g = g;
            vtx.b = bl;
            vtx.a = al;
            return vtx;
        };
        // The manager's quad: (-X-Y) (u0,v0), (X-Y) (u1,v0), (Y-X) (u0,v1),
        // (X+Y) (u1,v1), two triangles.
        const Sc2FlareVertex c0 = corner(-1.0f, -1.0f, u0, v0);
        const Sc2FlareVertex c1 = corner(1.0f, -1.0f, u1, v0);
        const Sc2FlareVertex c2 = corner(-1.0f, 1.0f, u0, v1);
        const Sc2FlareVertex c3 = corner(1.0f, 1.0f, u1, v1);
        out.insert(out.end(), {c0, c1, c2, c2, c1, c3});
    }
    return static_cast<u32>(out.size()) - before;
}

} // namespace whiteout::flakes::renderer::sc2
