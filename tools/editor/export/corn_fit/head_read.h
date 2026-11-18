#pragma once

// Heads that draw nothing: relays, the places they file, their paths (D§12.3,
// P3.3).

#include "fit_common.h"

#include <string_view>

namespace whiteout::flakes::corn_fit {

/// The spatial layers @p layer's programs call @p call on: `closestF3` reads
/// a place from one, `insert` files one (D§9.7).
std::vector<std::string> SpatialLayers(const corn_read::Layer& layer, std::string_view call);

/// What an event slot reaches through a relay (`RelayShare`): the head that
/// spawns its spawner, the head's event, and the share passed on.
struct Relayed {
    std::size_t head = 0, headSlot = 0;
    f64 share = 0.0;
    bool first = false, follows = false;
};

/// @p slot's spawner as a relay of its own spawner for @p child, where it is
/// one.
std::optional<Relayed> RelayedBy(const corn_read::EffectModel& model,
                                 const corn_read::EventSlot& slot, const corn_read::Layer& child);

/// Where a head that lives and dies (D§12.3) files its place in spatial
/// layer @p layer over one life from its birth @p born seconds into the
/// effect: a place a frame, each what the layer's readers find a frame later
/// (the runtime reads the last frame's filings). The same over eight seeds,
/// within a hundredth of its span, or none (`why`). @p follows: the place
/// moves with the emitter; @p worldAxes: off the axis, it keeps the world's
/// axes as the emitter turns. @p settles: it never dies, but comes to rest
/// (a breath's head, on the curve it walks once): its places up to there,
/// still after. @p spread: a head that dies drew its path per instance (the
/// steam tank's impact, on a ring about the emitter), and StarCraft II keys
/// one: the places are their mean over seeds, the draws this far from it
/// (RMS).
struct HeadPath {
    std::vector<std::array<f64, 3>> places;
    bool follows = false, worldAxes = false, settles = false;
    f64 spread = 0.0;
    std::string why;
};

HeadPath ReadHeadPath(const corn_read::EffectModel& model, const corn_read::Layer& head,
                      const std::string& layer, f64 born);

} // namespace whiteout::flakes::corn_fit
