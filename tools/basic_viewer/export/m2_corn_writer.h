#pragma once

// ============================================================================
// One World of Warcraft emitter written as a CFX bundle
// (M2_CORN_EMITTER_DESIGN.md §4–§7): Root → Emitter → Particles, in calls to
// the `wow` library (`cfxlib/wow/*.cfx`) with the record's constants folded
// in and its animated tracks read from the lanes `m2_corn_lanes` gave them.
//
// Pure: no I/O. The same emitter and plan write the same bytes.
// ============================================================================

#include "cfx_text.h"
#include "m2_corn_lanes.h"

#include "whiteout/flakes/types.h"

#include <whiteout/models/cross/m2_wc3_emitters.h>
#include <whiteout/models/wem/document.h>

#include <functional>
#include <string>
#include <utility>
#include <vector>

namespace whiteout::flakes {

/// What a CORN colour key is written as (§15, P0.7).
enum class CornColourSpace : unsigned char {
    AsAuthored, ///< The record's keys as they are: what the PRE2 export writes.
    Linear,     ///< De-gammed.
};

struct M2CornOptions {
    CornColourSpace colourSpace = CornColourSpace::AsAuthored;
    /// A document texture's archive-relative path as the `.pkb` names it
    /// (forward slashes, §15 P0.10). Unset: `textures/<n>.dds`.
    std::function<std::string(u32 texture)> texturePath;
};

/// A bundle's files, relative to its folder, and the document textures its
/// renderers name.
struct M2CornBundleText {
    std::vector<std::pair<std::string, std::string>> files;
    std::vector<u32> textures;
    /// What the effect only approximates, one line each.
    std::vector<std::string> notes;
};

/// Why this emitter cannot be written as CORN yet (it crosses to PRE2), or
/// empty when it can.
std::string M2CornRefusal(const ::whiteout::models::wem::M2ParticleEmitterPayload& emitter);

/// The most slots the Emitter layer's ring of death times holds (two f32x4
/// fields): a larger client pool is written unbounded (§6.3).
inline constexpr u32 kM2CornRingSlots = 8;

/// The client's pool for `staged.models[model].nodes[node]`,
/// `(int)((rate + |var|) * 1.15 * (life + |lifeVar|))` at the most its rate
/// and lifespan tracks reach: it grows and never shrinks.
u32 M2CornClientPool(const ::whiteout::models::wem::Document& staged, u32 model, u32 node,
                     const M2CornLanePlan& lanes);

/// The bundle for `staged.models[model].nodes[node]`.
M2CornBundleText WriteM2CornBundle(const ::whiteout::models::wem::Document& staged, u32 model,
                                   u32 node, const M2CornLanePlan& lanes,
                                   const M2CornOptions& options);

/// A cell track as a curve whose floor IS the reader's answer at every f32 t
/// (the simple path's: at every 16.16 step): the exact points where the cell
/// changes, each as a key pair one ulp apart.
std::vector<CfxCurveKey> M2CornCellCurve(const ::whiteout::models::cross::M2CellReader& reader);

} // namespace whiteout::flakes
