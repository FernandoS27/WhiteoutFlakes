#pragma once

// ============================================================================
// A StarCraft II material's motion, for the sheets it is baked into
// (SC2_CORN_EXPORT_DESIGN.md §7.7): a clip keys a layer's `rgbMultiply`,
// `rgbAdd`, `mapAlpha` and colour, and a sheet stands still.
//
// Each layer is baked at the brightest it gets, and what it has of that at a
// moment, 0 to 1, rides the particle's colour or its alpha on a lane of its
// own (@ref Sc2CornMadeSource). The masks multiply, so they always fold into
// one curve on the alpha. The layers of the colour do where they multiply too
// or share a curve; one that is added and moves apart gets a second renderer,
// and what is left shares the curve of its sum.
// ============================================================================

#include "sc2_corn_lanes.h"
#include "sc2_corn_sheet.h"

#include <whiteout/models/wem/document.h>

#include <string>
#include <vector>

namespace whiteout::flakes {

/// The made properties the gains take, from here on.
inline constexpr u32 kSc2GainMade = 0x10;

/// The properties that multiply what a sheet draws, each 0 to 1.
struct Sc2CornGains {
    std::vector<Sc2CornProperty> colour;
    /// The added sheet's colour; `colour`'s where the plan has one sheet.
    std::vector<Sc2CornProperty> add;
    std::vector<Sc2CornProperty> alpha;
};

/// Where a material's tracks are read: the source document's, whose channels
/// its `animId`s name, by the clip of it each staged one came from.
struct Sc2MaterialTimelines {
    const ::whiteout::models::wem::Document& source;
    const ::whiteout::models::wem::Document& staged;
    u32 model = 0;
    /// Per staged clip, its source's, or `0xFFFFFFFF`.
    const std::vector<u32>& sourceOf;
};

struct Sc2MaterialPlan {
    Sc2SheetPlan sheets;
    Sc2CornGains gains;
    /// The gains' values, for the lane plan.
    std::vector<Sc2CornMadeSource> made;
    /// Nothing of it ever shows.
    bool dark = false;
    std::vector<std::string> notes;
};

/// How @p material goes into sheets for an emitter SC2 lights where @p lit,
/// and what of it moves; with no @p timelines, at rest.
Sc2MaterialPlan PlanSc2Material(const ::whiteout::models::wem::native::M3Standard& material, bool lit,
                                const Sc2CornTextureFetch& fetch, const Sc2MaterialTimelines* timelines = nullptr);

/// @p channel at @p t of its own clip @p clip as StarCraft II plays it: a
/// looping clip wraps each track at its own last key. Its rest where the clip
/// keys nothing.
std::array<f32, 4> Sc2ChannelAt(const ::whiteout::models::wem::Clip& clip,
                                const ::whiteout::models::wem::AnimChannel& channel, f32 t);

/// The times in @p clip @p channel is keyed at, every lap of its track, and
/// the instants before a step and before a lap ends.
void Sc2ChannelTimes(const ::whiteout::models::wem::Clip& clip,
                     const ::whiteout::models::wem::AnimChannel& channel, std::vector<f32>& times);

} // namespace whiteout::flakes
