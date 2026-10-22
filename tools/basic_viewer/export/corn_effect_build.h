#pragma once

// ============================================================================
// Building the CORN effects a Reforged export writes (M2_CORN_EMITTER_DESIGN.md
// §2, §10): finding cornsyrup.exe, running `cornsyrup build` on the bundles
// the WoW emitter crossing plans, and writing the `.pkb` files and their
// textures beside the model.
//
// cornsyrup.exe is the only CornSyrup tool used. It is found at the path the
// Settings page or `--cornsyrup` gives, else on PATH, and a candidate counts
// only when its `help` names `build <effect.cfxb>`.
// ============================================================================

#include "m2_corn_emitters.h"
#include "m2_corn_writer.h"

#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/diagnostics.h>
#include <whiteout/models/wem/document.h>

#include <filesystem>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace whiteout::flakes {

struct CornSyrupTool {
    std::filesystem::path exe;
    /// For diagnostics: the path, size and modification time. cornsyrup has no
    /// version command, and it changes under us, so a build's report names
    /// which one it ran.
    std::string identity;
};

/// cornsyrup.exe at @p configured (empty: none), else on PATH; nothing when
/// neither runs and names `build <effect.cfxb>` in its `help`. Runs the tool
/// once per candidate (about 30 ms), so a caller that asks every frame keeps
/// the answer itself.
std::optional<CornSyrupTool> FindCornSyrup(const std::filesystem::path& configured);

/// What building a model's effects needs from the export around it.
struct CornBuildContext {
    CornSyrupTool tool;
    /// The export's folder, the archive root every path is relative to.
    std::filesystem::path outputDir;
    /// The model's file name without its extension: the effects go to
    /// `<stem>_fx/`.
    std::string modelStem;
    /// Copy the generated sources to `<stem>_fx/src/`, where they rebuild with
    /// cornsyrup.exe alone.
    bool keepSources = false;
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

/// Builds every bundle of @p bundles with cornsyrup.exe, `min(8, cores / 2)` at
/// a time, against @p library, into `<outputDir>/<stem>_fx/<name>.pkb`, and
/// writes the textures each names. Per bundle: its archive-relative path, or
/// nothing when it did not build (a diagnostic says why).
std::vector<std::optional<std::string>> BuildCornBundles(std::span<const CfxBundle> bundles,
                                                         std::span<const CfxLibraryFile> library,
                                                         const CornBuildContext& context,
                                                         const CornFallback& fallback,
                                                         ::whiteout::models::wem::Diagnostics& diagnostics);

/// `BuildCornBundles` of @p plan's bundles against the `wow` library.
std::vector<std::optional<std::string>> BuildM2CornBundles(const M2CornPlan& plan,
                                                           const CornBuildContext& context,
                                                           ::whiteout::models::wem::Diagnostics& diagnostics);

/// The `io::MdxExportOptions::crossParticles` hook: every World of Warcraft
/// emitter of @p staged the writer can spell becomes a CORN node naming a
/// `.pkb` built here; one it refuses, or whose build fails, stays an
/// `M2ParticleEmitter` for the PRE2 crossing after it.
void CrossM2EmittersToCorn(::whiteout::models::wem::Document& staged, const CornBuildContext& context,
                           ::whiteout::models::wem::Diagnostics& diagnostics);

} // namespace whiteout::flakes
