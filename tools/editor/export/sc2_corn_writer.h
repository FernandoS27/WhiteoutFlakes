#pragma once

// ============================================================================
// One StarCraft II particle system written as a CFX bundle
// (SC2_CORN_EXPORT_DESIGN.md §5–§8): Root → Emitter → Part, in calls to the
// `sc2` library (`cfxlib/sc2/*.cfx`), the `PAR_`'s constants folded in and its
// animated properties read from the lanes `sc2_corn_lanes` gave them.
//
// The writer consumes the viewer's own `sc2::EmitterDesc`, so a load rule fixed
// in the viewer is fixed here, and restates the kernels its runtime is gated
// on (`sc2_kernels_*.cpp`).
//
// Pure: no I/O. The same emitter writes the same bytes.
// ============================================================================

#include "cfx_text.h"
#include "sc2_corn_gains.h"
#include "sc2_corn_fields.h"
#include "sc2_corn_lanes.h"
#include "sc2_corn_sheet.h"
#include "sc2_corn_surface.h"

#include "whiteout/flakes/types.h"

#include <memory>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace whiteout::flakes {

namespace renderer::particle {
struct EmitterDesc;
}

enum class CornGeneratedTexture : unsigned char;

/// The `sc2` library every StarCraft II bundle imports (`cfxlib/sc2/*.cfx`,
/// embedded at build time), written beside the bundles.
std::span<const CfxLibraryFile> Sc2CfxLibrary();

/// `Game.TeamColor`'s default, where no game sends it: Warcraft III's player 1.
inline constexpr const char* kSc2CornTeamDefault = "(1, 0.0118, 0.0118, 1)";

struct Sc2CornEmitter;

/// An emitter another's particles ask for particles: at their contacts, or
/// along their way.
struct Sc2CornChild {
    bool trail = false;
    /// None where it cannot be drawn: it still ends the particle that asks.
    std::shared_ptr<Sc2CornEmitter> emitter;
    std::string name;
};

/// What one standard material draws of an emitter's particles.
struct Sc2CornLook {
    Sc2CornSheet sheet;
    /// The sheet's file as the `.pkb` names it (archive-relative, forward
    /// slashes); empty draws white, and in no team colour.
    std::string texturePath;
    /// The team sheet's, for `Sc2CornTeam::Added`.
    std::string teamTexturePath;
    /// What a second renderer adds over the sheet, unlit, in its cells and its
    /// coverage (`Sc2SheetPlan::add`), and its files.
    std::optional<Sc2CornSheet> add;
    std::string addTexturePath;
    std::string addTeamTexturePath;
    /// A lit sheet's normal map, in its cells; empty for a flat one.
    std::string normalPath;
    /// What of the material moves.
    Sc2CornGains gains;
};

/// One `PAR_` as the effect draws it.
struct Sc2CornEmitter : Sc2CornLook {
    /// `Family::Sc2`, from the payload through `DescFromSc2ParticleConfig`.
    std::shared_ptr<const renderer::particle::EmitterDesc> desc;
    Sc2CornLanePlan lanes;
    /// A composite's further sections, drawn over the first in this order.
    std::vector<Sc2CornLook> over;
    /// The force fields that push it, in the order they do.
    std::vector<Sc2CornField> fields;
    /// Its particles are models: the `.mdx` of each, as the `.pkb` names it. A
    /// particle is one of them, drawn at its birth, and has no look.
    std::vector<std::string> models;
    /// Its own particles never show; what they leave does.
    bool unseen = false;
    /// A `Mesh` shape's: what of the surface this effect emits from.
    std::optional<Sc2CornSurface> surface;
    /// At most one of each kind. Their lanes are this emitter's
    /// (`Sc2CornLanePlan::ofChild`).
    std::vector<Sc2CornChild> children;
    /// The folder the export's made maps sit in (the lit ORM, the cutoff map),
    /// as the `.pkb` names it; empty when the export writes no textures.
    std::string generatedFolder;
    /// `SimulateInit`'s budget, seconds: the largest lifetime peak over the
    /// model's sequences (§5.1). 0 for none.
    f32 preRoll = 0.0f;
    /// The particles it may have at once (`maxParticles`), for one that would
    /// have more, and the longest that one of them lives. 0 never fills.
    f32 pool = 0.0f;
    f32 poolLife = 0.0f;
    /// Its renderer's `DrawOrder` (§8); what is added over it draws at the next,
    /// and each look of `over` at the two after.
    u32 drawOrder = 0;
};

/// Why @p emitter is not written (its node stays a helper), or empty.
std::string Sc2CornRefusal(const Sc2CornEmitter& emitter);

struct Sc2CornBundleText {
    std::vector<std::pair<std::string, std::string>> files;
    /// What the effect only approximates, one line each.
    std::vector<std::string> notes;
    /// The made textures it names (m2_corn_writer.h).
    std::vector<CornGeneratedTexture> generated;
    /// It reads `Game.TeamColor`, which the game sends a node of replaceable 1.
    bool team = false;
};

Sc2CornBundleText WriteSc2CornBundle(const Sc2CornEmitter& emitter);

} // namespace whiteout::flakes
