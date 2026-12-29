#pragma once

// ============================================================================
// World of Warcraft effect cards, baked for a target with one sampler a pass.
//
// A WoW effect plane multiplies two samples — a strip scrolling under a static
// window, a flame shape over scrolling wisps — inside one draw. A Warcraft III
// layer is one texture, one UV set and one texture animation, and layers meet
// only in the framebuffer, where a Modulate pass multiplies the SCENE through
// the whole card (the black octagon behind TitanArgus' head). So the product
// is evaluated here, per texel of a fresh unwrap of the cards (`card_atlas`),
// once for a still or once per frame of a flipbook, and the chain becomes one
// stage on the result.
//
// A flipbook bakes one CYCLE of the picture — the loop over however many times
// it repeats inside (a scroll of three whole tiles repeats three times) — into
// one texture, its frames in a grid a stepped texture animation walks. Cards
// with the same UVs share texels however they sit in the model (mirrored
// halves, double-sided planes, triangle soup), and a card whose UVs are
// another's slid along the scroll shows the other's frames some rows ahead.
// A smooth flipbook (`smooth_flipbook.h`) takes fewer frames and fades each into
// the next, with a second pass over the cards.
// A picture that barely moves, or whose flipbook would outgrow the model's
// texel budget, bakes as a still.
// ============================================================================

#include "baked_texture.h"
#include "export_options.h"
#include "slot_passes.h"

#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/diagnostics.h>
#include <whiteout/models/wem/document.h>

#include <map>

namespace whiteout::flakes {

namespace io {
class IContentProvider;
}

/// Bake every effect card of @p document's source set whose chain no MDX pass
/// stack can draw, as @p options' `effectCards`, `flipbookRate` and
/// `bakeQuality` ask. Runs before the derive; nothing without a provider or
/// with the mode `Off`. A slot drawn in two passes is put in @p passes.
void BakeEffectCards(::whiteout::models::wem::Document& document, io::IContentProvider* provider,
                     const MdxExportOptions& options, std::map<u32, BakedTexture>& baked, SlotPasses& passes,
                     ::whiteout::models::wem::Diagnostics& diagnostics);

} // namespace whiteout::flakes
