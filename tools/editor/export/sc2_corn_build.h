#pragma once

// ============================================================================
// StarCraft II particle systems in a Reforged export, the host's half
// (SC2_CORN_EXPORT_DESIGN.md §2–§4): every `Sc2ParticleEmitter` of the staged
// document read through the viewer's own desc, its material baked, its lanes
// planned, the effects built with CornSyrup and the nodes turned into
// `CORN` nodes in place. A node refused, or whose build fails, stays the helper
// an `.mdx` export writes it as.
// ============================================================================

#include "corn_effect_build.h"

#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/diagnostics.h>
#include <whiteout/models/wem/document.h>
#include <whiteout/models/wem/nodes/emitters.h>

namespace whiteout::flakes {

namespace renderer::effects {
struct Sc2ParticleEmitterConfig;
struct Sc2RibbonEmitterConfig;
}

namespace io {
class IContentProvider;
}

/// The static fields of a `PAR_` or `RIB_` staged for Warcraft III (every length
/// ×100) as the M3 adapter reads them off the file (`GetSc2ParticleConfigs`,
/// `GetSc2RibbonConfigs`): in StarCraft II's units. The scene's own are left at
/// their defaults: the material, the bones, the squirts, the pre-roll.
renderer::effects::Sc2ParticleEmitterConfig
Sc2CornConfig(const ::whiteout::models::wem::Sc2ParticleEmitterPayload& staged);
renderer::effects::Sc2RibbonEmitterConfig
Sc2CornConfig(const ::whiteout::models::wem::Sc2RibbonEmitterPayload& staged);

/// A model an emitter's particles are: the `.m3` it is read from, and the
/// `.mdx` beside the export that it is written as and the effects name.
struct Sc2ChildModel {
    std::string path;
    std::string file;
    std::vector<u8> bytes;
};

/// What the file of a child model @p childStem is called beside an export
/// called @p modelStem: the two names, but the shared start only once, for a
/// long name twice over is past what Windows opens. Never the child's own name,
/// which is what an export of it is called.
std::string Sc2ChildModelStem(const std::string& modelStem, const std::string& childStem);

/// The `crossParticles` hook's StarCraft II half. @p source is the document
/// before staging: its squirt keys are read there, before the export restated
/// them as values, and its StarCraft II material set is what the sheets bake.
/// @p provider reads the materials' textures; without one every sheet is white.
/// The models its particles are get listed in @p children for the host to
/// write; with none, those emitters are left out.
void CrossSc2EmittersToCorn(::whiteout::models::wem::Document& staged,
                            const ::whiteout::models::wem::Document& source, const CornBuildContext& context,
                            io::IContentProvider* provider, ::whiteout::models::wem::Diagnostics& diagnostics,
                            std::vector<Sc2ChildModel>* children = nullptr);

/// Whether @p document holds a StarCraft II particle system.
bool CarriesSc2Emitters(const ::whiteout::models::wem::Document& document);

/// Whether node @p n of @p nodes is a StarCraft II system's PopcornFX twin
/// (`AddSc2CornTwins`): a CORN node right under the system.
bool IsSc2CornTwin(const ::whiteout::models::wem::NodeTree& nodes, u32 n);

/// @p profile, a Warcraft III HD set just added to a StarCraft II document,
/// given what an `.mdx` export makes of its particle systems and ribbons. Each
/// one the export writes as a CORN node gets a twin: a child at identity that
/// @p profile alone holds, its effect built under @p context's folder and its
/// lanes keyed in the document's own clips. The systems stay StarCraft's, and
/// under @p profile each stands as the helper its twin hangs off; a system
/// with a twin already keeps that node. Returns how many have one.
u32 AddSc2CornTwins(::whiteout::models::wem::Document& document, ::whiteout::models::wem::ProfileId profile,
                    const CornBuildContext& context, io::IContentProvider* provider,
                    ::whiteout::models::wem::Diagnostics& diagnostics);

/// Every twin out of every set: what an export that crosses the systems
/// itself writes in their place.
void SetAsideSc2CornTwins(::whiteout::models::wem::Document& document);

} // namespace whiteout::flakes
