#pragma once

// ============================================================================
// How much light lies on a World of Warcraft particle's.
//
// The client adds what its particles show and cuts the sum at white, and a game
// that adds linear light needs to know that sum to add the same
// (`RestateParticleLight`). It is measured: a few particles of every emitter
// are born and moved by the renderer's own shapes and forces, at the rate its
// tracks give, and seen from around the model at rest.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/document.h>

#include <array>
#include <span>
#include <vector>

namespace whiteout::flakes {

/// A particle's picture as its light sees it.
struct PictureLight {
    Vector3f level{0.5f, 0.5f, 0.5f}; ///< What a channel shows where most of the light is.
    Vector3f peak{1.0f, 1.0f, 1.0f};  ///< The middle of a soft spot as wide and with as much light.
    f32 spread = 0.4f; ///< How far from the middle the light is: RMS an axis, in half quads.
};

/// A particle emitter whose light is added.
struct CrowdEmitter {
    u32 node = 0;
    PictureLight picture;
    bool fades = false; ///< Its alpha weighs its colour.
};

/// What the other particles show where one of an emitter's shows, over its life.
struct ParticleCrowd {
    static constexpr u32 kSteps = 12;  ///< Of the life; each is read at its middle.
    static constexpr u32 kPlaces = 24; ///< With as much of the particle's light each.
    /// Every channel from where the pile is thinnest to where it is thickest.
    std::array<std::array<Vector3f, kPlaces>, kSteps> others{};

    static constexpr f32 Life(u32 step) {
        return (static_cast<f32>(step) + 0.5f) / kSteps;
    }
};

/// The crowd of each of @p emitters, a model's whose curves are as authored.
/// Nothing for one that no key or rest value says emits.
std::vector<ParticleCrowd> CrowdsOf(const ::whiteout::models::wem::Document& document, u32 model,
                                    std::span<const CrowdEmitter> emitters);

} // namespace whiteout::flakes
