#pragma once

// ============================================================================
// An `.m3` projector's splat on the viewer's ground (SC2_RENDER_AUDIT_2.md G1).
//
// The game draws a projector as a box over the scene's depth: each pixel is
// taken back into the box's space, clipped to it, and given the UV
// (x + 0.5, -y + 0.5) of the unit box (splat.fx SplatPixelMain). The viewer's
// only receiver is the grid's plane, so the same box is cut by that plane
// here and the cut polygon carries the same UVs to the M3 material.
// ============================================================================

#include "renderer/sc2/sc2_world_vertex.h"

#include <vector>

namespace whiteout::flakes::renderer::sc2 {

struct Sc2SplatBox {
    Matrix44f transform = Matrix44f::identity(); ///< Box space to renderer space (row vectors)
    Vector3f boxMin = {-0.5f, -0.5f, -0.5f};     ///< PROJ boxOffset XLeft, YFront, ZBottom
    Vector3f boxMax = {0.5f, 0.5f, 0.5f};        ///< XRight, YBack, ZTop
    f32 alpha = 1.0f;
    /// `PROJ.attenuationDistance`; below 0.001 the depth fade is off.
    f32 attenuation = 0.0f;
};

/// @brief Append the box's cut by the plane z = @p groundZ as a triangle list,
///        raised by @p lift so it lies over the grid it paints. Returns the
///        number of vertices appended: 0 when the plane misses the box.
///
/// UV is (u, v, u, v), so every layer mapping a ribbon row reads finds the
/// projection. The depth fade is the game's SplatAttenuationProjector:
/// `saturate((h - d) / (h - minHeight))` with `d` the distance to the box's
/// centre plane, `h` its half depth and `minHeight = (1 - 1/attenuation) h`;
/// it rides the vertex alpha with the splat's own.
u32 BuildSc2Splat(const Sc2SplatBox& box, f32 groundZ, f32 lift, std::vector<M3WorldVertex>& out,
                  Vector3f* centroid = nullptr);

/// @brief Renderer space to the box's unit cube (row vectors): x and y come
///        out as the splat's UV, the same (x + 0.5, -y + 0.5) the ground's cut
///        carries, and z runs bottom to top; inside is [0, 1] on all three.
///        Identity for a degenerate box.
Matrix44f Sc2SplatToBox(const Sc2SplatBox& box);

/// @brief Whether the box @p toBox maps into reaches the axis-aligned box
///        [@p lo, @p hi] placed by @p world (an actor's bounds): the test a
///        splat makes before it lays itself on a model.
bool Sc2SplatTouches(const Matrix44f& toBox, const Vector3f& lo, const Vector3f& hi, const Matrix44f& world);

} // namespace whiteout::flakes::renderer::sc2
