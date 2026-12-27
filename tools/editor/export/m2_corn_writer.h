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
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace whiteout::flakes {

/// What a CORN colour key is written as (§15, P0.7).
enum class CornColourSpace : unsigned char {
    AsAuthored, ///< The record's keys as they are: what the PRE2 export writes.
    Linear,     ///< De-gammed.
};

/// The textures an effect names that no source holds: made by the export,
/// once, in the effects' folder.
enum class CornGeneratedTexture : unsigned char {
    /// AlphaRemap's map for 12.1's alpha cutoff: `u >= v ? u : 0` over
    /// (alpha, cursor), the cursor being the cutoff times the vertex alpha.
    CutoffLut,
    /// AlphaRemap's maps for Diablo III's alpha (`ps_legacy`): the chain's
    /// gain `g` and the clamp after it, then the dissolve tail,
    /// `min(1, min(1, g·u)^(10·v))` over (alpha, channel 6), row 0 no tail.
    /// One map per `g = 2^k`, `D3AlphaLut + k`.
    D3AlphaLut,
    D3AlphaLutLast = D3AlphaLut + 8,
    /// AlphaRemap's maps for a StarCraft II sheet whose masks go past 1 or
    /// whose alpha is tested: `min(1, g·u)` where `g·u >= v`, else 0, over
    /// (alpha, test), the test on the texel row `255·v`. One map per
    /// `g = 2^k`: `Sc2AlphaLut + k` with no test, wider and all rows alike,
    /// and `Sc2AlphaTestLut + k` with it.
    Sc2AlphaLut,
    Sc2AlphaTestLut = Sc2AlphaLut + 9,
    Sc2AlphaLutLast = Sc2AlphaTestLut + 8,
    /// AlphaRemap's maps for a StarCraft II blend that multiplies the scene:
    /// the coverage of black that leaves as much of it as `u`, or `2·u`, does
    /// there, all rows alike.
    Sc2MultiplyLut,
    Sc2MultiplyLut2x,
};

/// A lit renderer's `Lit.NormalMap` and `Lit.SpecularMap`: Warcraft III's own
/// flat normal and neutral ORM. An effect names a file from the `war3.w3mod`
/// root, so the tier is spelled out, as the game's effects spell
/// `_HD.w3mod/Textures/FX/...`.
inline constexpr const char* kWc3LitNormalMap = "_hd.w3mod/textures/normal.dds";
inline constexpr const char* kWc3LitOrmMap = "_hd.w3mod/textures/orm.dds";

/// The file name a generated texture is written under, in the effects' folder.
const char* CornGeneratedName(CornGeneratedTexture texture);

/// The Diablo III alpha map for a chain gain of @p gain (a power of two,
/// clamped to the maps there are).
CornGeneratedTexture D3AlphaLutFor(f32 gain);

/// The gain @p texture applies, for a Diablo III alpha map; 0 for any other.
f32 D3AlphaLutGain(CornGeneratedTexture texture);

/// The StarCraft II alpha map for a gain of `2^steps`, with an alpha test or
/// without, and the gain @p texture applies as one; 0 for any other.
CornGeneratedTexture Sc2AlphaLutFor(u32 steps, bool tested);
f32 Sc2AlphaLutGain(CornGeneratedTexture texture);
/// The cursor that reads @p test (0-1, a whole number of 255ths) from one.
f32 Sc2AlphaLutCursor(f32 test);

/// What the host made of the other models an emitter names, before planning
/// (the writer reads no file).
struct M2CornForeign {
    /// The particle model as an MDX, archive-relative; empty when it did not
    /// export, and the emitter then draws its quads.
    std::string particleModelPath;
    /// Its trail emitters (RPID), in the client's adoption order and at most
    /// four, staged as the document is, each with its texture's path.
    struct Trail {
        ::whiteout::models::wem::M2ParticleEmitterPayload emitter;
        std::string texturePath;
    };
    std::vector<Trail> trails;
    /// What could not be carried, one line each.
    std::vector<std::string> notes;
};

struct M2CornOptions {
    CornColourSpace colourSpace = CornColourSpace::AsAuthored;
    /// A document texture's archive-relative path as the `.pkb` names it
    /// (forward slashes, §15 P0.10). Unset: `textures/<n>.dds`.
    std::function<std::string(u32 texture)> texturePath;
    /// The archive-relative folder the effects and their generated textures go
    /// to (`<stem>_fx`). Empty: `textures`.
    std::string fxFolder;
    /// Keyed by (model, node): what `M2CornForeign` the host resolved.
    std::map<std::pair<u32, u32>, M2CornForeign> foreign;
};

/// A bundle's files, relative to its folder, and the document textures its
/// renderers name.
struct M2CornBundleText {
    std::vector<std::pair<std::string, std::string>> files;
    std::vector<u32> textures;
    /// The generated textures its renderers name.
    std::vector<CornGeneratedTexture> generated;
    /// What the effect only approximates, one line each.
    std::vector<std::string> notes;
};

/// Why this emitter cannot be written as CORN yet (it crosses to PRE2), or
/// empty when it can. @p bends: `BakeDistortionParticles` made its bend map.
std::string M2CornRefusal(const ::whiteout::models::wem::M2ParticleEmitterPayload& emitter, bool bends = false);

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
