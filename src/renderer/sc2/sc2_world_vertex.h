#pragma once

// ============================================================================
// M3WorldVertex — the vertex an SC2 particle or ribbon reaches the M3 material
// with (SC2_RENDER_PLAN.md D1, Phase 4).
//
// The CPU builds both producers in world space, so this carries what the
// game's vertex shaders hand the material: the shading frame (a lit or
// normal-mapped particle needs its own normal, not the eye vector), the
// colour, and the UV pairs the per-layer mappings pick from. Its own stream
// and buffer: `renderer::Vertex` and the BLS particle layout stay as they are,
// because WC3 and WoW ribbons share them and their goldens are float-exact.
//
//   offset  field     particles                     ribbons
//   0       position  world, renderer units         same
//   12      normal    the corner's normal           flat: the post-twist frame
//                                                    normal; tube: the ring offset
//   24      tangent   .xyz T, .w random-UV u        flat: -binormal; tube: the
//                                                    trail tangent; .w 0
//   40      binormal  .xyz B as emitted, .w         flat: -trail tangent; tube:
//                     random-UV v                   cross(T, N); .w 0
//   56      color     rgba                          rgba
//   72      uv        .xy the flipbook cell,        .xy (ringU, V), .zw (V, ringU)
//                     .zw the plain corner UV
// ============================================================================

#include "whiteout/flakes/types.h"

#include <cstddef>

namespace whiteout::flakes::renderer::sc2 {

struct M3WorldVertex {
    Vector3f position{0, 0, 0};
    Vector3f normal{0, 0, 1};
    Vector4f tangent{1, 0, 0, 0};
    Vector4f binormal{0, 1, 0, 0};
    Vector4f color{1, 1, 1, 1};
    Vector4f uv{0, 0, 0, 0};
};

static_assert(offsetof(M3WorldVertex, position) == 0);
static_assert(offsetof(M3WorldVertex, normal) == 12);
static_assert(offsetof(M3WorldVertex, tangent) == 24);
static_assert(offsetof(M3WorldVertex, binormal) == 40);
static_assert(offsetof(M3WorldVertex, color) == 56);
static_assert(offsetof(M3WorldVertex, uv) == 72);
static_assert(sizeof(M3WorldVertex) == 88);

} // namespace whiteout::flakes::renderer::sc2
