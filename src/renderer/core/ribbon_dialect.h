#pragma once

// ============================================================================
// Ribbon dialect — which variant of Blizzard's CRibbonEmitter a product runs.
//
// Warcraft III lays edges at the emitter's rate and maps them by age. World of
// Warcraft 12.1 does neither: it lays a point whenever the pose moved, never
// reads the record's rate, and maps the strip by its length
// (M2_RIBBON_MDX_DESIGN.md §1). What the two share is the edge itself (a point
// above and one below the emitter, aged to a lifespan) and the strip built
// from it.
//
// Each field names one difference rather than a game: a profile answers with a
// behaviour, and `ribbon::RibbonEmitter` reads it. Vocabulary only, in core/ so
// `IRenderProfile` can return one without depending on the ribbon module.
// ============================================================================

#include "whiteout/flakes/types.h"

namespace whiteout::flakes::renderer::core {

struct RibbonBehavior {
    /// The trail takes a point per update in which the pose moved
    /// (`0x1419B4990`), instead of `edgesPerSecond` of them. The rest of
    /// 12.1's update comes with it: the newest point follows the emitter
    /// without ageing, visibility stops the points but not the trail, a jump
    /// of 100 yards clears it, and gravity lifts.
    bool pointPerUpdate = false;

    /// u runs 0 to 1 from the head to the tail by arc length (`0x1419B8DA0`),
    /// not by age over the lifespan.
    bool mapByLength = false;

    /// Warcraft III never retires an edge sooner than after 0.25 s.
    bool floorLifespan = true;

    static RibbonBehavior Wc3() {
        return RibbonBehavior{};
    }

    static RibbonBehavior Wow() {
        RibbonBehavior b;
        b.pointPerUpdate = true;
        b.mapByLength = true;
        b.floorLifespan = false;
        return b;
    }
};

} // namespace whiteout::flakes::renderer::core
