#pragma once

// The geometry over a map: what a material reads by another UV set, or by the
// way the surface faces, found from a place on a map of its first UV set. The
// exports compose their maps with it (d4_wem_maps.h, export/pbr_surface.h).

#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/materials/common.h>

#include <span>
#include <vector>

namespace whiteout::flakes::io {

/// @p uv through a static UV transform, as a shader applies it.
Vector2f ApplyUv(const ::whiteout::models::wem::Matrix3x2f& m, Vector2f uv);
/// Its inverse; the identity for one that has none.
::whiteout::models::wem::Matrix3x2f InverseUv(const ::whiteout::models::wem::Matrix3x2f& m);

/// A drawn corner: where it is on the map, by its first UV set, and what else a
/// material may read there.
struct UvCorner {
    Vector2f uv0;
    Vector2f uv1;
    Vector3f normal;
    Vector4f tangent;
};

/// Triangles laid out over the square a map covers, so that what depends on the
/// second UV set or on the surface's direction can go into a map of the first.
/// Where triangles share a texel the last one stands for all.
class UvRaster {
public:
    /// @p corners by threes, their first UV through @p toMap.
    UvRaster(std::span<const UvCorner> corners, const ::whiteout::models::wem::Matrix3x2f& toMap);

    bool empty() const {
        return corners_.empty();
    }
    /// The surface at @p at of the map; the nearest triangle's off them all.
    UvCorner At(Vector2f at) const;
    /// How much of what is covered is covered more than once.
    f32 shared() const {
        return shared_;
    }

private:
    static constexpr u32 kSize = 1024;
    std::vector<UvCorner> corners_;
    std::vector<Vector2f> places_; ///< Of each corner, on the map.
    std::vector<u32> owner_;       ///< By texel, its triangle.
    f32 shared_ = 0.0f;
};

} // namespace whiteout::flakes::io
