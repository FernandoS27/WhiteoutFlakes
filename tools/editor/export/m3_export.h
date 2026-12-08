#pragma once

// ============================================================================
// "Export to M3" — writing the model on screen as a StarCraft II file.
//
// `mdx_export.h`'s twin, pointed the other way: a `.mdx` (Classic or
// Reforged), a `.m2` or a Diablo III `.app` is converted through WEM and
// written as `.m3`. The shape is identical — WEM export, a driver-side
// surface pass, the io conversion, then textures written beside the model and
// the references repointed — and the differences are exactly the two the
// formats dictate:
//
//   * **Textures live on layers.** An `.m3` has no texture table; every layer
//     carries its own path string. The repoint therefore happens on the WEM
//     document *before* the conversion — `toM3` builds its path table from
//     `document.textures` in order — rather than on the produced model.
//   * **One container.** StarCraft II reads `.dds` and nothing else this
//     export would write, so there is no per-profile encoder choice.
//
// The Warcraft III material conventions (team colour as a channel select, the
// 0.75 test as threshold 192, geoset animation as Color-flag layers) are the
// driver-side surface pass, landed by WC3_TO_SC2_DESIGN.md's phases; this
// file is the loop they hang off.
// ============================================================================

#include "corn_fit/losses.h"
#include "export_common.h"
#include "export_options.h"

#include "whiteout/flakes/util/replaceable_paths.h" // Tileset

#include <string>

namespace whiteout::m3 {
struct Model;
}

namespace whiteout::flakes {

/// @brief One export.
struct M3ExportRequest {
    ExportSubject subject;
    M3ExportOptions options;
    /// Warcraft III only: the tileset the replaceables the game keys on one
    /// resolve through (11 the cliff texture, 31–37 the trees).
    io::Tileset tileset = io::Tileset::LordaeronSummer;
    /// With `options.war3ModTextures`: the StarCraft II install War3 (Mod)'s
    /// copies are read from. The map must depend on War3 (Mod) to find them.
    std::string starCraft2Install;
    /// The *Check* row's run (EDIT_MODE_SC2_PROFILE_PLAN.md S3.6): everything
    /// up to the write, and no file written.
    bool checkOnly = false;
    /// With `checkOnly`: the model as it would have been written, for the
    /// `.m3a` export to read the clips from.
    ::whiteout::m3::Model* modelOut = nullptr;
};

/// @brief What one export did.
struct M3ExportReport : ConversionReport {
    /// Summed over the models the emitters spawn.
    TextureExportCounters textures;

    int particleRecords = 0; ///< `PAR_` crossed from Warcraft III emitters.
    int ribbonRecords = 0;   ///< `RIB_` crossed from Warcraft III ribbons.
    int cameraRecords = 0;   ///< `CAM_` aimed at their Warcraft III targets.
    int hitTests = 0;        ///< Hit tests written for collision shapes, tight and fuzzy.
    int tightHitTests = 0;   ///< Of them, the tight one: the largest that never moves.
    int modelParticles = 0;  ///< Of the `PAR_`, model particles from spawning emitters.
    int attachedModels = 0;  ///< Of the `PAR_`, model particles showing attached models.
    int spawnedModels = 0;   ///< `.m3` written for the child models, theirs included.
    int inlinedModels = 0;   ///< Child models written into it (`ChildModels::Inline`), by placement.
    int eventSpawns = 0;     ///< `SPN` event objects whose model was written into it (`EventObjects`).
    int eventSplats = 0;     ///< `SPL`, `FPT` and `UBR` event objects written into it.
    /// The PopcornFX effects crossed (`convertCornEffects`): `PAR_` written,
    /// and a line per effect saying how much of it crosses.
    int cornRecords = 0;
    /// Their nodes' drawn layers, and of them those that cross.
    int cornDrawn = 0, cornCrossed = 0;
    std::vector<std::string> cornEffects;
    /// Their ledgers by loss (P5): what each loss costs, and on which layers.
    std::vector<corn_fit::CornLoss> cornLosses;
    /// The game editor's rules the written model breaks (`m3::CheckEditorRules`),
    /// each "rule: what is wrong and what fixes it". Empty when all hold.
    std::vector<std::string> checks;
};

/// @brief Convert @p request's model to StarCraft II and write it.
M3ExportReport ExportModelAsM3(const M3ExportRequest& request);

/// @brief Every clip of @p document named as the export names it, in place:
///        Warcraft III's, Diablo III's and World of Warcraft's names restated
///        in StarCraft II's vocabulary, by the passes `ExportModelAsM3` runs.
void RestateClipNamesForM3(::whiteout::models::wem::Document& document,
                           ::whiteout::models::wem::Diagnostics& diagnostics);

/// What a StarCraft set added from Warcraft III makes of the model's effects,
/// as the `.m3` export's options of the same names say.
struct Sc2EffectChoices {
    /// The emitters and ribbons crossed as StarCraft II's.
    bool emitters = true;
    /// With them, the PopcornFX effects fitted to particles.
    bool popcorn = false;
    ChildModels childModels = ChildModels::Particles;
    EventObjects eventObjects = EventObjects::Particles;
    /// What the children written beside the model write of their own.
    bool textures = true;
    io::Tileset tileset = io::Tileset::LordaeronSummer;
};

/// What `CrossWc3EffectsToSc2` made.
struct Sc2EffectsCrossing {
    int twins = 0;       ///< StarCraft II emitter nodes the set alone holds.
    int popcorn = 0;     ///< Of the PopcornFX nodes, the ones fitted.
    int writtenIn = 0;   ///< Event objects and attached models written into the model.
    int childFiles = 0;  ///< Child models written beside the model as `.m3`.
    int maps = 0;        ///< Baked maps written beside the model.
};

/// @brief @p profile's set, just added to a Warcraft III @p document
///        (`CrossMaterialsToSc2`), given what an `.m3` export makes of the
///        model's effects, each held by @p profile alone. Child models and
///        event objects written in are new nodes and sections only it draws;
///        each emitter, ribbon and fitted PopcornFX node gets a StarCraft II
///        twin under it, its own node leaving the set to stand as the helper
///        the twin hangs off. Warcraft III's sets keep the model as it was.
///
/// What it writes -- the children's `.m3` files, the baked maps -- goes under
/// @p folder; @p modelName is the model's stem, which the PopcornFX fit reads
/// the game's tables by. The `.m3` export keeps what this made and crosses only
/// what it left out.
Sc2EffectsCrossing CrossWc3EffectsToSc2(::whiteout::models::wem::Document& document,
                                        ::whiteout::models::wem::ProfileId profile, io::IContentProvider* provider,
                                        const std::filesystem::path& folder, const std::string& modelName,
                                        const Sc2EffectChoices& choices,
                                        ::whiteout::models::wem::Diagnostics& diagnostics);

} // namespace whiteout::flakes
