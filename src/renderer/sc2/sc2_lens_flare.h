#pragma once

// StarCraft II's lens flares (LFLR), laid out on the CPU the way the game's
// flare manager does (0x10289AB60): screen-space sprites along the line from
// the light's projected point through the screen centre, each faded and
// resized by how far the light is from the centre.

#include "whiteout/flakes/types.h"

#include <vector>

namespace whiteout::flakes::renderer::sc2 {

/// One sprite of a flare (an LFSB).
struct Sc2LensFlareSprite {
    u32 cell = 0;         ///< Atlas cell, row-major over the record's grid
    f32 position = 0.0f;  ///< Along the light's screen position: 1 on it, 0 the centre, -1 opposite
    Vector2f size{0, 0};  ///< At full fade
    Vector2f sizeFaded{0, 0}; ///< At zero fade
    Vector2f fadeIn{0, 0};    ///< (start, rate) in the light's distance from the centre
    Vector2f fadeOut{0, 0};
    Vector2f offset{0, 0};
    Vector4f color{1, 1, 1, 1};
    bool faceCenter = false; ///< Turned to point at the centre
};

/// One LFLR record's layout.
struct Sc2LensFlareDesc {
    u32 columns = 1;
    u32 rows = 1;
    f32 distanceFade = 0.0f; ///< > 0: the flare fades as distanceFade / depth²
    std::vector<Sc2LensFlareSprite> sprites;
};

/// Where the flare is this frame, and its animated values.
struct Sc2LensFlareFrame {
    f32 ndcX = 0.0f;
    f32 ndcY = 0.0f;
    f32 viewDepth = 1.0f; ///< Game units, along the view
    f32 aspect = 1.0f;    ///< Viewport width over height
    f32 intensity = 1.0f;
    f32 hdr = 1.0f;
    f32 size = 1.0f;
    Vector4f color{1, 1, 1, 1};
};

/// The vertex `sc2_lens_flare.slang` reads: NDC position, atlas UV, the
/// colour already scaled by the HDR factor, and nothing else.
struct Sc2FlareVertex {
    f32 x = 0.0f, y = 0.0f;
    f32 u = 0.0f, v = 0.0f;
    f32 r = 0.0f, g = 0.0f, b = 0.0f, a = 0.0f;
};

/// Append the flare's sprites to @p out as triangle-list quads, six vertices
/// each. Returns the number of vertices added; a sprite faded to nothing adds
/// none.
u32 BuildSc2LensFlare(const Sc2LensFlareDesc& desc, const Sc2LensFlareFrame& frame,
                      std::vector<Sc2FlareVertex>& out);

} // namespace whiteout::flakes::renderer::sc2
