#pragma once

// What the stages of one renderer's look share (CORN_FIT_REDESIGN.md §4.4):
// its records over the layer's base record.

#include "layer_draft.h"

namespace whiteout::flakes::corn_fit {

/// The colour the renderer's particles show over life (`SampleColour`).
struct ColourSamples {
    /// The renderer's colour field, and its stream as read (the team's is
    /// read apart).
    std::string field;
    const corn_dag::StreamReading* played = nullptr;
    /// Each particle's colour at the life fractions `at`, every form read so.
    std::vector<f64> at;
    std::vector<std::vector<Lanes>> particles;
    /// Rule A weighs a size by the alpha it shows with (D§20.1): the
    /// particles' mean alpha over life, as read.
    std::vector<f64> shownAlpha;
    /// What a particle shows over life, as drawn: an added layer's brightest
    /// lane times its alpha, a blended one's alpha.
    std::vector<f64> shownLight;

    /// `shownAlpha` at life @p x, linear between its rows.
    f64 AlphaAt(f64 x) const;
};

/// The renderer's size as fitted (`FitSize`).
struct SizePlan {
    /// The stream the keys were fitted to: the renderer's, or `scaledSize`.
    const corn_dag::StreamReading* sized = nullptr;
    Keys3 sizeKeys;
    /// The narrowest it is drawn while it shows (its light times its area a
    /// tenth of their peak), as fitted: what a trail's gaps are judged on.
    f64 narrowest = 0.0;
    /// The fit's draw's mean square.
    f64 sizeSquare = 1.0;
    /// A size each particle has its own of, restated as a curve times a draw;
    /// or one the fit cannot follow, held at its mean.
    std::optional<corn_dag::StreamReading> scaledSize;

    /// The quad's mean area at life @p x, the source's and the fit's: what an
    /// additive layer's colour shows times.
    std::pair<f64, f64> Area(f64 x) const;
};

/// A trail by distance at the fewest births a second that leave no gap at the
/// fastest speed (I10, H5): its rate, and how much more each particle shows.
struct TrailDensity {
    f64 rate = 0.0;
    f64 thick = 1.0;
};

struct LookDraft {
    LayerDraft& l;
    const corn_read::Renderer* renderer;
    /// Of the layer's records, this renderer's first.
    std::size_t firstRecord;
    /// This renderer's look on the layer's motion.
    cross::Sc2ParticleSpec spec;
    ColourSamples colour;
    SizePlan size;
    TrailDensity trail;
    /// What the effect's stop does to the look (D§14.4).
    Fade fade;
};

// The stages, in the order `FitLooks` runs them for each renderer.

/// Its colour as each particle shows it over life, the team's apart (P1.2).
void SampleColour(LookDraft& d);
/// Its size keys and their random set (D§6).
void FitSize(LookDraft& d);
/// A trail by distance thinned to its sprite's gap (D§7.4, I10).
void ThinTrail(LookDraft& d);
/// Its colour and alpha keys, their random axis, the material's gain (P1.9,
/// P1.10).
void FitColour(LookDraft& d);
/// Its rotation: an angle, a draw, or a spin (D§9.3).
void FitRotation(LookDraft& d);
/// Its atlas as a flipbook.
void FitAtlas(LookDraft& d);
/// A quad off the camera's axes (P1.13, D§10.4), and its texture's flip.
void FitFacing(LookDraft& d);
/// Its material: blend, sort, priority, softness, or a distortion (F5).
void FitMaterial(LookDraft& d);
/// StarCraft II's quantised size keys, rounded rather than cut.
void RoundSizeKeys(LookDraft& d);
/// What the effect's stop does to its look (D§14.4).
void FadeOnStop(LookDraft& d);
/// A record per shell, mass piece and spin, each with its births, keyed.
void EmitRecords(LookDraft& d);
/// A ribbon renderer's records restated as the strips they lay (D§13).
void LayStrips(LookDraft& d);

} // namespace whiteout::flakes::corn_fit
