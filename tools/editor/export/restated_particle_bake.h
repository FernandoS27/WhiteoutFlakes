#pragma once

// ============================================================================
// World of Warcraft's single-texture particles whose blend PopcornFX draws
// otherwise than the client does, restated in their texture's alpha for a blend
// that draws the same.
// ============================================================================

#include "baked_texture.h"

#include "whiteout/flakes/content_provider.h"
#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/diagnostics.h>
#include <whiteout/models/wem/document.h>
#include <whiteout/textures/texture.h>

#include <map>

namespace whiteout::flakes {

/// The node native entry a premultiplied particle under an alpha cutoff is
/// known by once its texture is straight.
inline constexpr const char* kM2CornStraightNative = "m2CornStraight";

/// The node native entry of a multiplying particle whose texture's alpha is the
/// share of the scene it leaves.
inline constexpr const char* kM2CornDarkensNative = "m2CornDarkens";

struct StraightMap {
    ::whiteout::textures::Texture texture;
    f32 lost = 0.0f; ///< The share of its light its alpha cannot hold.
};

/// Premultiplied @p source (RGBA8) with its colour divided by its alpha, which
/// is kept: every level from the filtered light above it. What glows past its
/// alpha is lost: a gain to hold it on the particle's colour would darken the
/// rest in HD, which decodes the texture before the colour multiplies it.
StraightMap StraightAlphaMap(const ::whiteout::textures::Texture& source);

/// How bright a colour is, as the share of the scene a multiplying quad leaves.
inline constexpr f32 kLeaves[3] = {0.30f, 0.59f, 0.11f};

/// For an export that writes PopcornFX effects:
///
/// - a premultiplied particle (blend 7) under an alpha cutoff, which AlphaRemap
///   takes from the opacity but not from the colour, draws its straight texture
///   blended (2), its colour curve over its alpha's. One that glows where its
///   alpha is clear would lose that, and is left as it is;
/// - a multiplying one (blends 5 and 6) gets its brightness in its alpha, which
///   the effect turns into black over the scene.
void BakeRestatedParticles(::whiteout::models::wem::Document& document, io::IContentProvider* provider,
                           std::map<u32, BakedTexture>& baked, ::whiteout::models::wem::Diagnostics& diagnostics);

} // namespace whiteout::flakes
