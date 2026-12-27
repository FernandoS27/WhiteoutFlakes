#pragma once

// ============================================================================
// One StarCraft II ribbon written as a CFX bundle
// (SC2_RIBBON_CORN_EXPORT_DESIGN.md §4–§9): Root → Emitter → Node, the Node a
// `child;` layer drawn by a Ribbon renderer, so the nodes one Emitter kicks are
// one strip, newest first.
//
// - A trail's Emitter keeps SC2's period and lays its segments, the resume
//   joint and a one-frame head at the emitter in one kick a frame, so their
//   order is the spawn's own. It computes each launch (`WriteHead`) and hands
//   it over whole, so a joint can copy the old tail.
// - A spline's Emitter lays its 32 nodes once; each places itself on the
//   Bezier every frame.
//
// The writer consumes the viewer's `RibbonDesc::Sc2`, and restates the
// kernels its runtime is gated on. Pure: the same ribbon writes the same bytes.
// ============================================================================

#include "cfx_text.h"
#include "sc2_corn_lanes.h"
#include "sc2_corn_sheet.h"
#include "sc2_corn_writer.h"

#include "whiteout/flakes/types.h"

#include <array>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace whiteout::flakes {

namespace renderer::ribbon {
struct RibbonDesc;
}

/// The made sources a ribbon's plan lanes (`Sc2CornMadeProperty`): the four
/// rows of a spline's end frame and where the bone it turns on is, the same of
/// its start, and what each rate of each look (`Sc2RibbonSheet::scroll`) slides
/// along the strip.
inline constexpr u32 kSc2RibbonEndMade = 0;
inline constexpr u32 kSc2RibbonStartMade = 5;
inline constexpr u32 kSc2RibbonLooks = 8;
constexpr u32 Sc2RibbonScrollMade(u32 look, u32 rate) {
    return 0x180u + look * static_cast<u32>(kSc2SheetLayers) + rate - 1;
}
static_assert(Sc2RibbonScrollMade(kSc2RibbonLooks - 1, kSc2SheetLayers) < kSc2CornChildMade);

/// The draw orders one look of a ribbon takes, of its near wall or of its far
/// one: its sheet's, and that of what is added over it.
inline constexpr u32 kSc2RibbonLookOrders = 2;

/// A bone that turns to the camera (`BBSC`), at a point of the effect's frame.
struct Sc2RibbonHinge {
    Vector3f at{0, 0, 0};
    /// It moves: read from the made property after its end's rows.
    bool baked = false;
    /// It turns about the world's up alone, not wholly.
    bool upright = false;
};

/// A spline's end bone against its emitter, `M = end · inverse(emitter)`, as
/// rows: x, y, z, translation (§6.2). Sim units. On a hinge they are against
/// that: along the screen, into it and up it.
struct Sc2RibbonEnd {
    std::array<Vector3f, 4> rows{Vector3f{1, 0, 0}, Vector3f{0, 1, 0}, Vector3f{0, 0, 1}, Vector3f{0, 0, 0}};
    /// The rows move: read from the made properties `kSc2RibbonEndMade + r`.
    bool baked = false;
    std::optional<Sc2RibbonHinge> hinge;
};

/// The sheets of a strip, or of one wall of a see-through tube.
struct Sc2RibbonWall {
    Sc2RibbonSheet sheet;
    /// What a second strip adds over it, unlit (`Sc2RibbonSheetBake::add`).
    std::optional<Sc2RibbonSheet> add;
    /// The sheets' files as the `.pkb` names them; empty draws white, and in
    /// no team colour.
    std::string texturePath;
    std::string addTexturePath;
    /// Their team sheets', for `Sc2CornTeam::Added`.
    std::string teamTexturePath;
    std::string addTeamTexturePath;
    /// A lit sheet's normal map, laid as it; empty for a flat one.
    std::string normalPath;
};

/// What one standard material draws of a ribbon's strips.
struct Sc2RibbonLook : Sc2RibbonWall {
    /// A see-through tube's far wall (`Sc2RibbonSheetBake::far`), drawn behind
    /// the near one.
    std::optional<Sc2RibbonWall> far;
    /// What of the material moves.
    Sc2CornGains gains;
};

/// One `RIB_` as the effect draws it.
struct Sc2RibbonCorn : Sc2RibbonLook {
    /// `Family::Sc2`, from the payload through `DescFromSc2Config`.
    std::shared_ptr<const renderer::ribbon::RibbonDesc> desc;
    Sc2CornLanePlan lanes;
    /// A composite's further sections, drawn over the first in this order.
    std::vector<Sc2RibbonLook> over;
    /// The folder the export's made maps sit in, empty when it writes none.
    std::string generatedFolder;
    /// `SimulateInit`'s budget, seconds: its 33 ms blocks. 0 for none.
    f32 preRoll = 0.0f;
    /// Its base renderer's `DrawOrder`. Each look takes @ref
    /// kSc2RibbonLookOrders from there on, and as many below it where a tube's
    /// far wall draws.
    u32 drawOrder = 0;
    Sc2RibbonEnd end;
    /// Its emitter's own frame, where the effect stands at the model's instead:
    /// a spline's whose emitter turns to the camera, for its other end does not
    /// turn with it. Both ends are then against the model.
    std::optional<Sc2RibbonEnd> start;
    /// The emitter's scale in the effect's frame.
    f32 startScale = 1.0f;
};

/// Why @p ribbon is not written (its node stays a helper), or empty.
std::string Sc2RibbonRefusal(const Sc2RibbonCorn& ribbon);

Sc2CornBundleText WriteSc2RibbonBundle(const Sc2RibbonCorn& ribbon);

} // namespace whiteout::flakes
