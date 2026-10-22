#pragma once

// ============================================================================
// One Diablo III effect site written as a CFX bundle
// (D3_CORN_EXPORT_DESIGN.md §5): Root → Gate → System → Particles per system,
// in calls to the `d3` library (`cfxlib/d3/*.cfx`), every `.prt` channel read
// as curves over its start and end lanes.
//
// Pure: no I/O. The same effect writes the same bytes.
// ============================================================================

#include "cfx_text.h"
#include "d3_corn_sheet.h"

#include "whiteout/flakes/types.h"

#include "renderer/particle/d3/d3_emitter_desc.h"

#include <memory>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace whiteout::flakes {

enum class CornGeneratedTexture : unsigned char;

/// The `d3` library every D3 bundle imports (`cfxlib/d3/*.cfx`, embedded at
/// build time), written beside the bundles.
std::span<const CfxLibraryFile> D3CfxLibrary();

/// One `.prt` as the effect draws it.
struct D3CornSystem {
    std::shared_ptr<const ::whiteout::flakes::renderer::particle::d3::EmitterDesc> desc;
    D3CornSheet sheet;
    /// The sheet's file as the `.pkb` names it (archive-relative, forward
    /// slashes); empty draws white.
    std::string texturePath;
    /// For a system whose every emission is an actor (types 1, 3, 4): that
    /// actor's own `.mdx`, archive-relative, which a Mesh renderer draws per
    /// particle (D3_CORN_EXPORT_DESIGN.md §13). Empty refuses the system.
    std::string actorModel;
};

/// A system the effect's Gate starts: after @ref delay seconds and a draw in
/// @ref delaySpread more, if its roll of @ref chance wins, at the node
/// (@ref detached: placed there and left).
struct D3CornLaunch {
    u32 system = 0;
    f32 delay = 0.0f;
    f32 delaySpread = 0.0f;
    f32 chance = 1.0f;
    bool detached = false;
    /// The system's mode-1 driver t (the event's override, else 1).
    f32 driverT = 1.0f;
    /// A weighted group's item: one member of each @ref choice plays per fire,
    /// in proportion to @ref weight. -1 for none.
    i32 choice = -1;
    i32 member = 0;
    i32 weight = 100;
    /// A `.prt` event's child (D3_CORN_EXPORT_DESIGN.md §5.6): the launch whose
    /// @ref message starts it, -1 for one the Gate starts. A particle's child
    /// (3500, 3501) is handed its owner's step as its driver t when the event
    /// sets none (@ref ownerStep).
    i32 parent = -1;
    i32 message = 0;
    bool ownerStep = false;
    /// A surface emission (shapes 6, 7, 11) from one bone its model's surface
    /// is skinned to (D3_CORN_EXPORT_DESIGN.md §5.7): its slice
    /// `[shareFrom, shareFrom + share)` of the system's emission, and the box it
    /// is born in, in its node's frame and the export's units.
    bool surface = false;
    f32 shareFrom = 0.0f;
    f32 share = 1.0f;
    Vector3f surfaceLo{0, 0, 0};
    Vector3f surfaceHi{0, 0, 0};
    /// Its renderer's `DrawOrder`, which the game sorts every PopcornFX draw
    /// by before depth: its rank among the systems its node starts (§5.5).
    u32 drawOrder = 0;
};

/// What one `CORN` node plays.
struct D3CornEffect {
    std::vector<D3CornSystem> systems;
    /// Each starts its own layers, so one system started twice runs twice.
    std::vector<D3CornLaunch> launches;
    /// Started by the node's KPPE lane (a clip event), else once at the start.
    bool laned = false;
    /// Sim units per `.prt` unit: the export's rescale over the game's 100.
    f32 simScale = 0.17f;
    /// The folder the export's made maps sit in, as the `.pkb` names it (the
    /// alpha maps, `D3AlphaLutFor`); empty when the export writes no
    /// textures, and the dissolve tail and the alpha's clamp are left out.
    std::string generatedFolder;
};

/// Why @p system is not written (it stays out of the effect), or empty.
std::string D3CornRefusal(const D3CornSystem& system);

struct D3CornBundleText {
    std::vector<std::pair<std::string, std::string>> files;
    /// What the effect only approximates, one line each.
    std::vector<std::string> notes;
    /// The made textures it names (m2_corn_writer.h).
    std::vector<CornGeneratedTexture> generated;
};

D3CornBundleText WriteD3CornBundle(const D3CornEffect& effect);

} // namespace whiteout::flakes
