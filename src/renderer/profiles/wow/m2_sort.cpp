#include "m2_sort.h"

#include <cmath>

namespace whiteout::flakes::renderer::profiles::wow {
namespace {

using render_detail::M2SortKey;

Vector3f Sub(const Vector3f& a, const Vector3f& b) {
    return {a.x - b.x, a.y - b.y, a.z - b.z};
}

f32 Dot(const Vector3f& a, const Vector3f& b) {
    return a.x * b.x + a.y * b.y + a.z * b.z;
}

// BeginDraw normalises the view-space centre only above this length², in yards.
constexpr f32 kNormaliseEpsilon = 2.3841858e-7f;

} // namespace

f32 M2PointSortKey(const Vector3f& worldPoint, const render_detail::M2SortCamera& camera) {
    const Vector3f c = Sub(worldPoint, camera.position);
    return Dot(c, c);
}

void M2BatchSortKeys(const M2Surface& surface, u32 batchIndex, const Matrix44f& bone,
                     const Matrix44f& world, f32 unitScale, bool sortAsOneUnit,
                     const render_detail::M2SortInputs& in, M2SortKey& key) {
    const bool decal = surface.projection != M2Projection::None;
    key.kind = decal ? M2SortKey::Decal : M2SortKey::Batch;
    key.layer = surface.batchLayer;
    key.boneCombo = surface.boneCombo;
    key.blend = static_cast<u8>(surface.blend);
    key.matFlags = static_cast<u8>(surface.materialFlags & 0x1Fu);
    key.textureCount = surface.textureCount;
    for (u32 u = 0; u < kM2MaxTextureUnits; ++u)
        key.texture[u] = surface.textureId[u];
    key.additive = M2BlendIsAdditive(surface.blend);
    key.index = batchIndex;

    // c = (sortCenter · bone) · MV, kept in world space: the view is rigid, so
    // lengths agree, and `forward` stands in for the view's z.
    Vector3f c = Sub(whiteout::transform_point(whiteout::transform_point(surface.sortCenter, bone),
                                               world),
                     in.camera.position);
    f32 key2 = Dot(c, c);
    if (sortAsOneUnit) {
        key.key1 = in.modelDist;
        key.key2 = key2;
        return;
    }
    if (surface.sortPush != 0) {
        Vector3f n = c;
        if (key2 > kNormaliseEpsilon * unitScale * unitScale) {
            const f32 inv = 1.0f / std::sqrt(key2);
            n = {c.x * inv, c.y * inv, c.z * inv};
        }
        // Scaled by the bone and not by the model: the client measures the
        // radius in the bone's row, then adds it in view space.
        const f32 row0 = std::sqrt(bone.data[0][0] * bone.data[0][0] +
                                   bone.data[0][1] * bone.data[0][1] +
                                   bone.data[0][2] * bone.data[0][2]);
        const f32 r = row0 * surface.sortRadius * unitScale * ((surface.sortPush & 1) ? -1.0f : 1.0f);
        c = {c.x + n.x * r, c.y + n.y * r, c.z + n.z * r};
        key2 = Dot(c, c);
        if (Dot(c, in.camera.forward) < 0.0f)
            key2 = -key2;
    }
    key.key2 = key2;
    key.key1 = (!decal && (surface.materialFlags & kM2NoDepthWrite) == 0) ? in.modelDist : key2;
}

} // namespace whiteout::flakes::renderer::profiles::wow
