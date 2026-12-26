#pragma once

// ============================================================================
// The Warcraft III → StarCraft II conventions — the driver-side half of
// WC3_TO_SC2_DESIGN.md, sitting between the WEM export and `ConvertWemToM3`
// exactly where `sc2_pbr_export.h` sits for the opposite direction.
//
// The format mechanics (slots, gate bones, blend modes) live in the library;
// what lives here is GAME knowledge: how StarCraft II spells a sequence name,
// which texture channel a team mask rides in, what Blizzard's own shipped
// conversion of this exact roster (`mods/war3.sc2mod` — 3,004 models, the
// answer key this file is written against) chose where a choice existed.
//
// Two arms share the pass:
//  * **Classic (SD)**: sequence renames and the team-glow texture path; the
//    material fold itself is library work (`m3_core::ExportMaterial`).
//  * **Reforged (HD)**: the inverse of the SC2→Reforged PBR bake. Metal and
//    roughness come back apart — `spec = metalness · albedo` and the diffuse
//    what the metal leaves, `(1 − metalness) · albedo` (Reforged has no
//    dielectric F0, so both are exact; under the team mask the metal stays
//    diffuse, as StarCraft II cannot tint a reflection), the exponent through
//    `GlossCeilingExponent`, the amplitude at the 2 StarCraft II's own
//    roughness-simulating materials use. The team share
//    crosses through `tx::pbr::TeamReplaceFromBlend`: Reforged BLENDS the
//    team hue in and keeps the art's brightness, StarCraft II REPLACES the
//    texel where the diffuse alpha is LOW (both measured), so the share
//    becomes the texel's brightness as a part of the swatch's (StarCraft II's
//    red, its first player's) and the shading painted under the mask
//    comes through as shades of the team colour. That alpha carries nothing
//    else: a keyed material's cutout stays in the source's own alpha, named
//    by the mask layer. The reflection follows the
//    StarTools "Simulate Roughness" recipe, which is how StarCraft II's own
//    PBR-styled art is built: the F0 map doubles as the RGB environment
//    mask, the gloss (`1 - roughness`) rides its alpha, the material sets
//    `SimulateRoughness` so the engine blurs the cube by it, and the cube
//    itself is the tileset probe Reforged really reflects, its pre-filtered
//    chain kept (`tx::env::CubeFromCube`) and its lit side left toward
//    Reforged's main light, which is fixed in the world.
// ============================================================================

#include "baked_texture.h"

#include "whiteout/flakes/types.h"
#include "whiteout/flakes/util/replaceable_paths.h" // Tileset

#include <whiteout/models/wem/diagnostics.h>
#include <whiteout/models/wem/document.h>
#include <whiteout/textures/texture.h>

#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace whiteout::m3 {
struct Model;
}

namespace whiteout::flakes {

namespace io {
class IContentProvider;
}

struct Wc3TargetVolume;

/// The Warcraft III replaceable texture ids the export spends.
inline constexpr u32 kReplaceableTeamColor = 1;
inline constexpr u32 kReplaceableTeamGlow = 2;
inline constexpr u32 kReplaceableCliff = 11;
inline constexpr u32 kReplaceableTreeFirst = 31;
inline constexpr u32 kReplaceableTreeLast = 37;

/// The Classic arm's knobs (WC3_SD_MATERIAL_TO_SC2_DESIGN.md §5).
struct Wc3ToSc2Options {
    /// Which tileset resolves the replaceables the game keys on one (11 the
    /// cliff texture, 31–37 the trees). Cursor (21) has no file and stays out.
    io::Tileset tileset = io::Tileset::LordaeronSummer;
    /// Bake a keyed pass's alpha to 0/255 where it sits over another pass, so
    /// the StarCraft II lerp reproduces Warcraft III's 0.75 key instead of
    /// softening it. Moves pixels; off by default, as Blizzard's own
    /// conversions did not.
    bool sharpenTeamKey = false;
    /// Add the references StarCraft II looks for and a Warcraft III model does
    /// not name -- `Ref_Origin`, `Ref_Overhead`, `Ref_Center`, `Ref_Target` --
    /// and the `Vol_Target` targeting volume (WC3_TO_SC2_COMPLETION_PLAN.md
    /// C3.2-C3.3).
    bool standardRefs = true;
    /// Rebuild the StarCraft II set from the Reforged one (the inverse bake).
    /// Off for a document that carries a StarCraft set of its own: *Add* made
    /// it as this pass would, and what it holds since is the user's.
    bool restateMaterials = true;
    /// Off, nothing is baked: no Reforged material is rebuilt, and the team
    /// plate and glow keep their replaceable. An *Add* with its textures off.
    bool bake = true;
};

/// What the pass produced beyond the document edits.
struct Wc3ToSc2Result {
    /// Textures the bake invented, keyed by `Document::textures` index — the
    /// export's texture writer consumes them in place of a provider read.
    std::map<u32, BakedTexture> baked;
    int materialsRestated = 0; ///< HD materials rebuilt as spec/gloss.
    int materialsSkipped = 0;  ///< HD materials whose sources would not decode.
    /// Per `Document::textures` entry, an `m3_core::TextureAlphaClass` byte
    /// (0 unknown, 1 opaque, 2 keyed, 3 gradient); empty when none decoded.
    std::vector<u8> textureAlphaClasses;
    /// The `Vol_Target` node the standard set added, and the scale its bone
    /// takes (StarCraft II axis order) -- a rest scale no retarget keeps, so
    /// the export states it on the bone. Invalid when none was added.
    u32 volTargetNode = ~0u;
    Vector3f volTargetScale{1.0f, 1.0f, 1.0f};
};

/// The references StarCraft II's gameplay reads that a model from another game
/// does not state (WC3_TO_SC2_COMPLETION_PLAN.md C3.2). Each is a root helper --
/// a bone wherever `toM3` meets one -- with the attachment on it: `Ref_Origin`
/// at the origin (523 of 543 paired models that lack one), `Ref_OverHead` at
/// @p overhead, `Vol_Target` as @p volume with `Ref_Target` on it (1,069 of
/// 1,070), and `Ref_Center` at the volume's height (998 of 1,030).
void AddStandardRefs(::whiteout::models::wem::Model& model, const Wc3TargetVolume& volume, f32 overhead,
                     Wc3ToSc2Result& result, ::whiteout::models::wem::Diagnostics& diagnostics);

/// @brief Restate a Warcraft III document's conventions for a StarCraft II
///        export, in place. A no-op for a document not authored as Warcraft III
///        (`Document::assetSource`).
Wc3ToSc2Result RestateWc3AsSc2(::whiteout::models::wem::Document& document,
                               io::IContentProvider* provider,
                               ::whiteout::models::wem::Diagnostics& diagnostics,
                               const Wc3ToSc2Options& options = {});

/// @brief StarCraft II's spelling of every clip's Warcraft III name, in place:
///        the comment and the variant number off, then each name's variants
///        numbered from 01, least rare first, and a lone one bare. What a
///        Warcraft III model takes on its way out, and a World of Warcraft one
///        once its clips carry Warcraft III's names. Returns how many changed.
///        A renamed clip keeps its name in its native bag (`kWc3ClipName`).
int RenameSequencesForSc2(::whiteout::models::wem::Document& document,
                          ::whiteout::models::wem::Diagnostics& diagnostics);

/// @brief Rest every bone visibility and `PAR_` emission rate that each
///        sequence keys as the idle sequence (`Stand`, else `Stand 01`) starts
///        it. StarCraft II shows the rest wherever no sequence applies -- the
///        editor's timeline before a clip begins -- so a rest of "on" draws
///        every upgrade's parts and effects at once. Returns how many changed.
int RestAsIdle(::whiteout::m3::Model& model);

/// A renamed clip's Warcraft III name, its native text: what a PopcornFX
/// node's guide matches.
inline constexpr const char* kWc3ClipName = "wc3Name";

/// A `CORN` node a spawn event object brought in (`InlineEventObjects`): its
/// native value `v` names the clips' native text `wc3Fired<v>`, where the
/// spawn plays in each, "start end played;" in seconds; its text is the clip
/// of the spawn's it plays, which the node's guide matches.
inline constexpr const char* kWc3Fired = "wc3Fired";

/// What `CrossMaterialsToSc2` made.
struct Sc2SetCrossing {
    bool ok = false;
    /// Why nothing was made; empty when `ok`.
    std::string error;
    int restated = 0; ///< Reforged materials the inverse bake rebuilt.
    int blocks = 0;   ///< Materials given the `.m3` block the export writes.
    int written = 0;  ///< Baked maps written beside the model.
    int videos = 0;   ///< Texture sequences written beside it as videos.
};

/// @brief @p profile's set of @p document, derived from a Warcraft III one,
///        made what a StarCraft II export of the document makes it: the
///        replaceables resolved and the Reforged materials rebuilt on a copy
///        (`RestateWc3AsSc2`'s material half), every material given its `.m3`
///        block (`M3Converter::adoptNativeBlocks`), and the set grafted back
///        with the channels that animate it. Nothing else of the document moves.
///        Its texture sequences play as videos, as the export's do
///        (`sequence_video.h`).
///
/// The baked maps and the videos are written under @p folder, at the paths
/// the set names them by. With no folder and something baked, nothing is made; without
/// `options.bake`, nothing is baked.
Sc2SetCrossing CrossMaterialsToSc2(::whiteout::models::wem::Document& document,
                                   ::whiteout::models::wem::ProfileId profile, io::IContentProvider* provider,
                                   const std::filesystem::path& folder,
                                   ::whiteout::models::wem::Diagnostics& diagnostics,
                                   const Wc3ToSc2Options& options = {});

/// What `CrossMaterialsToWc3` made.
struct Wc3SetCrossing {
    bool ok = false;
    std::string error; ///< Why nothing was made; empty when `ok`.
    int written = 0;   ///< Baked maps written beside the model.
};

/// @brief The other way: @p profile's set, just derived from a StarCraft II or
///        Heroes one, made what an `.mdx` export of the document makes it. The
///        layer fades become the slot's colour (`CrossSc2LayerFades`), the
///        sections that are no surface leave the set (`LeaveOutSc2Effects`), and
///        an HD set's maps are baked as Reforged's (`BakeSc2AsReforgedPbr`)
///        and written under @p folder. Nothing of the StarCraft set moves.
///
/// An HD set with no folder for its maps is left as derived. Without
/// @p textures nothing is baked, as an export with its textures off.
Wc3SetCrossing CrossMaterialsToWc3(::whiteout::models::wem::Document& document,
                                   ::whiteout::models::wem::ProfileId profile, io::IContentProvider* provider,
                                   const std::filesystem::path& folder,
                                   ::whiteout::models::wem::Diagnostics& diagnostics, bool textures = true);

/// Warcraft III's hero glow ramp in white, RGBA8 at the size the renderer
/// synthesizes it. Nothing when the ramp would not decode.
std::optional<::whiteout::textures::Texture> WhiteTeamGlow();

} // namespace whiteout::flakes
