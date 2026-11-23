// Warcraft III's distortion as StarCraft II's (fix plan F5), and an axial
// quad's tiling (F1).

#include "fit_common.h"

namespace whiteout::flakes::corn_fit {

// Warcraft III's game camera, `CAMERA_FIELD_TARGET_DISTANCE` and
// `CAMERA_FIELD_FIELD_OF_VIEW` at their defaults.
constexpr f64 kWc3CameraDistance = 1650.0;

constexpr f64 kWc3CameraFov = 70.0 * std::numbers::pi / 180.0;

// The composite (`distortion\perm_000.hlsl`) moves the scene by the buffer's
// (2b - 1) times 0.01 to 0.0175 of the screen, a pair of taps a channel: green's
// mean is 0.01375. The particle pass (`popcornMotionPassBody`) writes
// 0.5 + 0.5 (2t - 1) sqrt(1000 / z) vc.xy vc.w at alpha vc.w over the buffer's
// 0.5, so the buffer holds 0.5 + 0.5 m vc.w.
f64 Wc3DistortionPull(f64 depth) {
    constexpr f64 kGreenMeanPull = 0.01375;
    constexpr f64 kWholeDepth = 1000.0;
    return kGreenMeanPull * std::sqrt(kWholeDepth / depth);
}

// `CDisplacementMaterial_ApplyForDraw` pulls by the DIS_ strength times 0.1
// game units at the surface (`DisplaceParams`); the export writes the model
// at a hundredth of Warcraft III's units.
f64 Sc2DistortionPull(f64 strength, f64 depth, f64 fov) {
    constexpr f64 kUnitsPerStrength = 0.1;
    const f64 units = strength * kUnitsPerStrength * kWc3Units;
    return units / (2.0 * depth * std::tan(0.5 * fov));
}

f64 DistortionStrength(f64 colour) {
    const f64 z = kWc3CameraDistance;
    return colour * Wc3DistortionPull(z) / Sc2DistortionPull(1.0, z, kWc3CameraFov);
}

// The source puts V = 0 at +Axis0 and runs U across (p - eye) × Axis0
// (`TAxialBillboarderQuadImpl<0>::Align`, `CBillboarder::FillTexcoords`), the
// spheroid across the negated side. A Tail or Trail puts V = 0 at +v and runs
// U across cam × v̂, a Pinned quad as one whose v is from its birth place to
// its particle; a SingleAxis runs U across its axis × cam.
Vector2f AxialTiling(u32 mode, m3::ParticleInstanceType type, f64 along) {
    const f64 source = mode == corn_read::kBillboardAxisSpheroid ? -1.0 : 1.0;
    const f64 sc2 = type == m3::ParticleInstanceType::SingleAxis ? -1.0 : 1.0;
    const f64 v = along < 0.0 ? -1.0 : 1.0;
    return {source == sc2 * v ? 1.0f : -1.0f, static_cast<f32>(v)};
}

} // namespace whiteout::flakes::corn_fit
