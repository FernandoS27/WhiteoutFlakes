#pragma once

// ============================================================================
// StarCraft II particle systems in a Reforged export, the host's half
// (SC2_CORN_EXPORT_DESIGN.md §2–§4): every `Sc2ParticleEmitter` of the staged
// document read through the viewer's own desc, its material baked, its lanes
// planned, the effects built with cornsyrup.exe and the nodes turned into
// `CORN` nodes in place. A node refused, or whose build fails, stays the helper
// an `.mdx` export writes it as.
// ============================================================================

#include "corn_effect_build.h"

#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/diagnostics.h>
#include <whiteout/models/wem/document.h>

namespace whiteout::flakes {

namespace io {
class IContentProvider;
}

/// The `crossParticles` hook's StarCraft II half. @p source is the document
/// before staging: its squirt keys are read there, before the export restated
/// them as values, and its StarCraft II material set is what the sheets bake.
/// @p provider reads the materials' textures; without one every sheet is white.
void CrossSc2EmittersToCorn(::whiteout::models::wem::Document& staged,
                            const ::whiteout::models::wem::Document& source, const CornBuildContext& context,
                            io::IContentProvider* provider, ::whiteout::models::wem::Diagnostics& diagnostics);

/// Whether @p document holds a StarCraft II particle system.
bool CarriesSc2Emitters(const ::whiteout::models::wem::Document& document);

} // namespace whiteout::flakes
