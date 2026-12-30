#pragma once

// ============================================================================
// Building the CORN effects a Reforged export writes (M2_CORN_EMITTER_DESIGN.md
// §2, §10): building the bundles the WoW emitter crossing plans with the
// CornSyrup library, and writing the `.pkb` files and their textures beside
// the model.
// ============================================================================

#include "m2_corn_emitters.h"
#include "m2_corn_writer.h"

#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/diagnostics.h>
#include <whiteout/models/wem/document.h>
#include <whiteout/textures/texture.h>

#include <filesystem>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace whiteout::flakes {

struct EncodedTexture;

/// `cornsyrup <version>`: which CornSyrup a build's report says it ran.
std::string CornSyrupName();

/// A generated texture's pixels, every level of them.
::whiteout::textures::Texture CornGeneratedPixels(CornGeneratedTexture which);

/// The `.dds` the export writes of it: BC5, the closest of the formats the
/// game's reader takes (DXT1, DXT3, DXT5 and ATI2). Any other, uncompressed too,
/// it refuses, and the effect draws as if nothing was named.
EncodedTexture EncodeCornLookup(CornGeneratedTexture which);

/// Builds the bundle folder @p bundle into @p pkb; empty when it built,
/// otherwise why not. Its imports resolve as cornsyrup.exe's do, from the
/// bundle's folder and then the `cfxlib` shipped beside the library.
std::string BuildCfxBundle(const std::filesystem::path& bundle, const std::filesystem::path& pkb);

/// What building a model's effects needs from the export around it.
struct CornBuildContext {
    /// The export's folder, the archive root every path is relative to.
    std::filesystem::path outputDir;
    /// The model's file name without its extension: the effects go to
    /// `<stem>_fx/`.
    std::string modelStem;
    /// Copy the generated sources to `<stem>_fx/src/`, where they rebuild with
    /// cornsyrup.exe alone.
    bool keepSources = false;
    /// Every effect of the model in one `<stem>.pkb`, those alike but for
    /// numbers written once (`BuildCornEffects`).
    bool oneEffectFile = false;
    /// Colour space and texture paths for the writer.
    M2CornOptions writer;
    /// Writes document texture @p texture beside the model (as the MDX's own
    /// are written, and once when both use it); false when it could not.
    std::function<bool(u32 texture)> writeTexture;
    /// What an emitter's other models become (`M2CornForeign`): its particle
    /// model exported as an MDX beside it, its trail emitters loaded and their
    /// textures written. Unset: both stay unwritten.
    std::function<M2CornForeign(const ::whiteout::models::wem::M2ParticleEmitterPayload& emitter)>
        resolveForeign;
};

/// What a diagnostic says becomes of what did not build: of everything, and of
/// one bundle's.
struct CornFallback {
    std::string all;
    std::string one;
};

/// Builds every bundle of @p bundles with CornSyrup, `min(8, cores / 2)` at
/// a time, against @p library, into `<outputDir>/<stem>_fx/<name>.pkb`, and
/// writes the textures each names. Per bundle: its archive-relative path, or
/// nothing when it did not build (a diagnostic says why).
std::vector<std::optional<std::string>> BuildCornBundles(std::span<const CfxBundle> bundles,
                                                         std::span<const CfxLibraryFile> library,
                                                         const CornBuildContext& context,
                                                         const CornFallback& fallback,
                                                         ::whiteout::models::wem::Diagnostics& diagnostics);

/// A model's effects as built.
struct CornEffects {
    /// By bundle: what its nodes play, or nothing when it did not build.
    std::vector<std::optional<CornEffectUse>> uses;
    u32 built = 0; ///< Bundles that did.
    u32 files = 0; ///< The files they are in.

    /// `<n> PopcornFX effect(s)`, with the files where they share some.
    std::string Report() const;
};

/// `BuildCornBundles`, in one file when @p context asks for it and as many as
/// it takes otherwise: `TableCornEffects` and `PackCornEffects` first. What does
/// not build together is taken apart, so an effect that does not build costs
/// the others nothing.
CornEffects BuildCornEffects(std::span<const CfxBundle> bundles, std::span<const CfxLibraryFile> library,
                             const CornBuildContext& context, const CornFallback& fallback,
                             ::whiteout::models::wem::Diagnostics& diagnostics);

/// `BuildCornEffects` of @p plan's bundles against the `wow` library.
CornEffects BuildM2CornEffects(const M2CornPlan& plan, const CornBuildContext& context,
                               ::whiteout::models::wem::Diagnostics& diagnostics);

/// The `io::MdxExportOptions::crossParticles` hook: every World of Warcraft
/// emitter of @p staged the writer can spell becomes a CORN node naming a
/// `.pkb` built here; one it refuses, or whose build fails, stays an
/// `M2ParticleEmitter` for the PRE2 crossing after it.
void CrossM2EmittersToCorn(::whiteout::models::wem::Document& staged, const CornBuildContext& context,
                           ::whiteout::models::wem::Diagnostics& diagnostics);

} // namespace whiteout::flakes
