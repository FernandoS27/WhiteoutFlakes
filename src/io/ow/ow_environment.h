#pragma once

// What a model is lit with: the sun, the surroundings and the tone curve of one
// of the game's own maps, read from the install. Watchpoint: Gibraltar by day,
// as the tutorial has it: a clear sky over grey ground, so that a hero has the
// colours a player knows.

#include "whiteout/flakes/types.h"

#include <whiteout/models/ow/environment.h>
#include <whiteout/textures/texture.h>

#include <array>
#include <string>

namespace whiteout::flakes::io {

class IContentProvider;

struct OwEnvironment {
    /// @brief The light a surface gathers from all around, for its normal n in
    ///        the renderer's space:
    ///        `c0 + c1 y + c2 z + c3 x + c4 xy + c5 yz + c6 (3zz - 1) + c7 xz + c8 (xx - yy)`.
    ///        In the units of the light itself, so that even surroundings are
    ///        gathered as they are.
    using Irradiance = std::array<Vector3f, 9>;

    /// Stands for the map where there is none to read: about its light, plain.
    Vector3f sun{4.0f, 3.9f, 3.7f};
    models::ow::ToneCurve tone;
    f32 exposure = 1.0f;
    Irradiance irradiance = OverGround({0.5f, 0.55f, 0.8f}, {0.32f, 0.3f, 0.28f});
    /// The storage path of the cube that surfaces reflect; empty for none.
    std::string reflections;
    f32 roughestMip = 0.0f; ///< The cube's, for a fully rough surface.

    /// @brief One light from above and one from below.
    static Irradiance OverGround(const Vector3f& sky, const Vector3f& ground);
    /// @brief What a cube of the game's gives.
    static Irradiance Gather(const textures::Texture& cube);
};

/// @brief The map's, or the default where @p provider has no Overwatch.
///        Takes a tenth of a second.
OwEnvironment OwReadEnvironment(IContentProvider* provider);

} // namespace whiteout::flakes::io
