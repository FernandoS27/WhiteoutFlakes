#pragma once

// ============================================================================
// World of Warcraft's effects in Reforged's light.
//
// The client blends the values a screen shows; a Reforged frame is linear
// light, encoded once at its end. A glow of 0.1 added to a dark scene is a
// faint one there and most of the way to a bright one here, so what an effect
// adds is restated as the light that shows the same (`color::kAddedLightPower`).
// What a texel covers is left as authored: a blend's coverage reads alike in
// both. Blend 7 does the two at once, and its bakes hold each by its own rule
// (`OverLinear`).
//
// An `EdgeFade` vertex shader thins an effect out by the angle it is seen at.
// Reforged's one term by angle is the rim, `w = strength * (1 - n.v)^2`, which
// moves the colour towards the rim's and adds to the alpha: a strength below 0
// thins the silhouette out, and one above it over next to no alpha draws the
// silhouette alone. Classic has no term by angle, and a surface there keeps the
// share of its alpha the fade leaves on average.
//
// A particle and a ribbon blend the same way, and what plays them reads their
// colour otherwise: the game decodes a PRE2's and a RIBB's as it does a texture,
// and a PopcornFX effect takes `Color` as light, past 1 too. The client adds up
// what a pile of particles shows and cuts it at white. A few faint ones come to
// far more light than the sum of theirs, and many to less, so an effect's colour
// carries its share of what its pile shows (`CrowdsOf`).
//
// All of it changes the source's set and nodes, after the bakes that make their
// textures and before the derive. The light is restated for a Reforged file
// alone: Classic blends as the client does.
// ============================================================================

#include "baked_texture.h"
#include "slot_passes.h"

#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/diagnostics.h>
#include <whiteout/models/wem/document.h>

#include <map>

namespace whiteout::flakes {

namespace io {
class IContentProvider;
}

/// Restate every World of Warcraft material of @p document that adds one
/// texture to the scene: its pictures (anew, or in place where they are bakes
/// no other blend reads), and the tint and alpha tracks over them; those tracks
/// over a bake that adds as it covers (`BakedTexture::glow`); and the picture a
/// later stage adds over a surface. @p blended names the slots whose layer alpha
/// fades one frame into the next.
void RestateAddedLight(::whiteout::models::wem::Document& document, io::IContentProvider* provider,
                       const SlotPasses& blended, std::map<u32, BakedTexture>& baked,
                       ::whiteout::models::wem::Diagnostics& diagnostics);

/// Give every blended or added World of Warcraft material that fades by angle
/// the rim that does the same, where the target has @p rims and the material is
/// one texture; any other keeps the mean of its fade. A lit one gets a matte
/// ORM with its rim. Runs after
/// `RestateAddedLight`, whose tracks and pictures the rim is made from.
void CrossEdgeFades(::whiteout::models::wem::Document& document, io::IContentProvider* provider,
                    std::map<u32, BakedTexture>& baked, bool rims,
                    ::whiteout::models::wem::Diagnostics& diagnostics);

/// The node native entry of a particle whose effect restates its colour: the
/// power that turns it into light, in thousandths (`M2CornLightPower`).
inline constexpr const char* kM2CornLightNative = "m2CornLight";
/// The one beside it: the power the client's camera fade takes before that one,
/// in thousandths, for a pile of light to dim as the sum it shows does.
inline constexpr const char* kM2CornFadeNative = "m2CornFade";

/// Restate every World of Warcraft particle and ribbon of @p document. One that
/// adds light gets its picture anew, as a material does; one that covers keeps
/// it. The curves of a PRE2 and the colour and alpha of a ribbon are rewritten.
/// Of a particle @p asEffect says PopcornFX draws (null: none) the colours are,
/// to what each adds among the emitter's others, past 1 where they pile up; its
/// node says by which power the effect takes them. Runs after every other bake
/// of their textures.
using DrawnAsEffect = bool (*)(const ::whiteout::models::wem::M2ParticleEmitterPayload&);
void RestateParticleLight(::whiteout::models::wem::Document& document,
                          io::IContentProvider* provider, DrawnAsEffect asEffect,
                          std::map<u32, BakedTexture>& baked,
                          ::whiteout::models::wem::Diagnostics& diagnostics);

/// What the added PRE2 particles of @p emitter, each restated alone, fall short of
/// the light their sum shows by: the client adds what `n` of them on one spot
/// show, whose light is `(n * v) ^ 1.4` and not `n * v ^ 1.4`. 1 for particles
/// that do not lie on each other.
f32 OverlapGain(const ::whiteout::models::wem::M2ParticleEmitterPayload& emitter);

/// The strength of the rim nearest to the fade @p fade ({end, start, exponent},
/// as `native::M2Material::edgeFade`) of a surface that @p adds or blends, the
/// fade raised to @p power as what it fades is, and how far off it is (RMS over
/// the angles).
struct RimFit {
    f32 strength = 0.0f; ///< Below 0 for a surface that fades at its silhouette.
    f32 error = 0.0f;
};
RimFit FitRim(const Vector3f& fade, bool adds, f32 power);

} // namespace whiteout::flakes
