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

namespace whiteout::flakes {

namespace renderer::ribbon {
struct RibbonDesc;
}

/// The made sources a ribbon's plan lanes (`Sc2CornMadeProperty`): the scroll
/// along the strip, then the four rows of a spline's end frame.
inline constexpr u32 kSc2RibbonScrollMade = 0;
inline constexpr u32 kSc2RibbonEndMade = 1;

/// How far below a ribbon's `drawOrder` its far wall's strips draw.
inline constexpr u32 kSc2RibbonFarOrders = 2;

/// A spline's end bone against its emitter, `M = end · inverse(emitter)`, as
/// rows: x, y, z, translation (§6.2). Sim units.
struct Sc2RibbonEnd {
    std::array<Vector3f, 4> rows{Vector3f{1, 0, 0}, Vector3f{0, 1, 0}, Vector3f{0, 0, 1}, Vector3f{0, 0, 0}};
    /// The rows move: read from the made properties `kSc2RibbonEndMade + r`.
    bool baked = false;
};

/// A see-through tube's far wall (`Sc2RibbonSheetBake::far`): its sheets and
/// their files, drawn behind the near wall's.
struct Sc2RibbonWall {
    Sc2RibbonSheet sheet;
    std::optional<Sc2RibbonSheet> add;
    std::string texturePath;
    std::string addTexturePath;
    std::string teamTexturePath;
    std::string addTeamTexturePath;
    std::string normalPath;
};

/// One `RIB_` as the effect draws it.
struct Sc2RibbonCorn {
    /// `Family::Sc2`, from the payload through `DescFromSc2Config`.
    std::shared_ptr<const renderer::ribbon::RibbonDesc> desc;
    Sc2CornLanePlan lanes;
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
    std::optional<Sc2RibbonWall> far;
    /// What of the material moves.
    Sc2CornGains gains;
    /// The folder the export's made maps sit in, empty when it writes none.
    std::string generatedFolder;
    /// `SimulateInit`'s budget, seconds: its 33 ms blocks. 0 for none.
    f32 preRoll = 0.0f;
    /// Its base renderer's `DrawOrder`; those added over it draw at the next,
    /// and a far wall's two before (@ref kSc2RibbonFarOrders).
    u32 drawOrder = 0;
    Sc2RibbonEnd end;
};

/// Why @p ribbon is not written (its node stays a helper), or empty.
std::string Sc2RibbonRefusal(const Sc2RibbonCorn& ribbon);

Sc2CornBundleText WriteSc2RibbonBundle(const Sc2RibbonCorn& ribbon);

} // namespace whiteout::flakes
