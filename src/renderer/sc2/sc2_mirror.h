#pragma once

// StarCraft II's planar mirror, the source a REF_ (Reflection material) draws:
// before each reflective draw the game renders the scene again from the camera
// reflected through the reflecting actor's own XY plane, with that plane as the
// near clip, into a small screen-aligned target, and optionally blurs it by how
// far each reflected point stands off the plane (4.8 `sub_1028CE4A0`,
// `sub_1028CCFD0`; the blur `sub_10282E590` with pspostprocess.fx's depth-scaled
// GaussianBlur). The math is here; RenderPipeline renders the view.

#include "renderer/camera.h"
#include "whiteout/flakes/types.h"

namespace whiteout::flakes::renderer::sc2 {

/// The game's `waterrendertargetsize` default: the whole screen squeezed into
/// a 512-texel square, which every REF_ samples at its own screen UV.
constexpr u32 kSc2MirrorSize = 512;

/// A mirror plane, dot(normal, p) + d = 0, in renderer space. The side the
/// normal points to is the one reflected.
struct Sc2MirrorPlane {
    Vector3f normal{0.0f, 0.0f, 1.0f};
    f32 d = 0.0f;
};

/// The REF_'s plane: the actor's local XY plane through its origin (its world
/// matrix's third and fourth rows), slid along its local +Z by @p offset, the
/// record's reflectionOffset in renderer units. The game leaves the row
/// unnormalised, exact for unit-scale actors only; here it is normalised.
Sc2MirrorPlane Sc2MirrorPlaneOf(const Matrix44f& actorWorld, f32 offset);

/// @p camera seen in the mirror, at @p aspect: both views reflected through the
/// plane, and both projections with the plane as their near clip (clip z the
/// distance off it plus @p epsilon, over the view depth, as the game's oblique
/// projection has it). The projections also mirror x, so every triangle keeps
/// its winding and no pipeline flips its culling: the image is the mirror's
/// turned left to right, which the REF_ reads back at (1 - u, v).
Camera::Mirror BuildSc2Mirror(const Camera& camera, f32 aspect, const Sc2MirrorPlane& plane, f32 epsilon);

/// The plane in a view's space, dot(xyz, viewPos) + w the distance off it:
/// what the depth-scaled blur measures each mirrored pixel by.
Vector4f Sc2MirrorPlaneInView(const Matrix44f& view, const Sc2MirrorPlane& plane);

/// The blur's 17 Gaussian taps (sigma 8/3, normalised), at @p spacing texels
/// apart, paired into 8 bilinear taps as `sub_102B64CF0` pairs them: the centre
/// weight, then each pair's offset (in texels) and weight.
struct Sc2MirrorBlurKernel {
    f32 centre = 0.0f;
    f32 offsets[8] = {};
    f32 weights[8] = {};
};
Sc2MirrorBlurKernel Sc2MirrorBlur(f32 spacing);

} // namespace whiteout::flakes::renderer::sc2
