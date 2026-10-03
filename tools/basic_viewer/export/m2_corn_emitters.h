#pragma once

// ============================================================================
// World of Warcraft particle emitters as PopcornFX effects: the crossing
// (M2_CORN_EMITTER_DESIGN.md §2).
//
// Two pure passes around the host's builds: plan every `M2ParticleEmitter` of a
// staged Reforged document into a CFX bundle (`PlanM2CornEmitters`), let the
// host build them with cornsyrup.exe (`corn_effect_build`), then turn each
// built one into a `Wc3CornEmitter` node naming its `.pkb`, its animated
// tracks moved onto the node's KPP lanes (`ApplyM2CornEmitters`). An emitter
// the plan refuses, or whose build fails, is left an `M2ParticleEmitter`, and
// `cross::CrossM2Emitters` writes it as a `PRE2` as it always has.
//
// Nothing CFX lives in WhiteoutLib (the user's rule): this is WhiteoutFlakes',
// reached from `io::ConvertWemToMdx` through its `crossParticles` hook.
// ============================================================================

#include "cfx_text.h"
#include "m2_corn_lanes.h"
#include "m2_corn_writer.h"

#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/diagnostics.h>
#include <whiteout/models/wem/document.h>

#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace whiteout::flakes {

/// One file of the `wow` library, as a bundle imports it (`wow/look.cfx`).
struct CfxLibraryFile {
    std::string_view path;
    std::string_view text;
};

/// The library every bundle imports (`cfxlib/wow/*.cfx`, embedded at build
/// time): written beside the bundles so cornsyrup.exe needs nothing else.
std::span<const CfxLibraryFile> WowCfxLibrary();

/// A document texture an effect's renderer names; the host writes it.
struct CornTextureNeed {
    u32 documentTexture = 0xFFFFFFFFu;
};

/// One effect to build.
struct CfxBundle {
    /// The emitter's name, sanitised: the bundle is `<name>.cfxb/`, the
    /// effect `<name>.pkb`.
    std::string name;
    /// Relative to the bundle's folder: `effect.cfx`, `code.cfx`, ...
    std::vector<std::pair<std::string, std::string>> files;
    std::vector<CornTextureNeed> textures;
    /// The generated textures it names, written once for the whole export.
    std::vector<CornGeneratedTexture> generated;
    /// Of the files, not the name: identical emitters share one `.pkb`.
    u64 contentHash = 0;
};

/// An emitter node and the bundle it becomes.
struct M2CornNodePlan {
    u32 model = 0;
    u32 node = 0;
    u32 bundle = 0;
    M2CornLanePlan lanes;
    /// `M2CornVisibilityGuide`'s: the node's, not the bundle's, since two
    /// emitters sharing one effect can be scoped to different sequences.
    std::string visibilityGuide;
};

struct M2CornPlan {
    std::vector<CfxBundle> bundles; ///< One per distinct `contentHash`.
    std::vector<M2CornNodePlan> nodes;
    u32 refused = 0;
    /// Why each refused emitter goes to PRE2, and what each written one only
    /// approximates.
    ::whiteout::models::wem::Diagnostics diagnostics;
};

/// Plans every `M2ParticleEmitter` of @p staged (a document staged for
/// Warcraft III Reforged, every length in its units). Pure.
M2CornPlan PlanM2CornEmitters(const ::whiteout::models::wem::Document& staged,
                              const M2CornOptions& options);

/// Turns every planned node whose bundle built into a `Wc3CornEmitter`
/// naming `effectPaths[bundle]` (archive-relative), with its lanes; a bundle
/// without a path leaves its nodes as they are. Pure.
void ApplyM2CornEmitters(::whiteout::models::wem::Document& staged, const M2CornPlan& plan,
                         std::span<const std::optional<std::string>> effectPaths);

} // namespace whiteout::flakes
