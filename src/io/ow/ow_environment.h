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
    /// @brief The light around a place, for red, green and blue: .w its mean and
    ///        .xyz the mean of light times where it comes from, in the renderer's
    ///        space. In the units of the light itself, so that even surroundings
    ///        are gathered as they are.
    struct Irradiance {
        std::array<Vector4f, 3> channels;
        /// @brief What a surface that faces @p n gathers, as the game has it from
        ///        its light probes.
        Vector3f Toward(const Vector3f& n) const;
        /// @brief The mean's.
        f32 Luminance() const;
    };

    /// Stands for the map where there is none to read: about its light, plain.
    Vector3f sun{4.0f, 3.96f, 3.69f};
    models::ow::ToneCurve tone;
    f32 exposure = 0.8f; ///< What the game's settles on in this light.
    f32 contrast = 0.5f; ///< models::ow::Environment's.
    f32 ambient = 1.2f;  ///< Scales what a hero gathers.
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
