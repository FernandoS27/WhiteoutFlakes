#pragma once

// ============================================================================
// A StarCraft II material's motion, for the sheets it is baked into
// (SC2_CORN_EXPORT_DESIGN.md §7.7): a clip keys a layer's `rgbMultiply`,
// `rgbAdd`, `mapAlpha` and colour, and a sheet stands still.
//
// Each layer is baked at the brightest it gets, and what it has of that at a
// moment, 0 to 1, rides the particle's colour or its alpha on a lane of its
// own (@ref Sc2CornMadeSource). A texture that moves over a particle is baked
// at phases of its way, which a lane walks. The masks multiply, so they always fold into
// one curve on the alpha. The layers of the colour do where they multiply too
// or share a curve; one that is added and moves apart gets a second renderer,
// and what is left shares the curve of its sum.
// ============================================================================

#include "sc2_corn_lanes.h"
#include "sc2_corn_sheet.h"

#include <whiteout/models/wem/document.h>

#include <optional>
#include <span>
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
    /// What fades the whole draw as the vertex alpha does, times `fadeScale`:
    /// a composite section's weight.
    std::vector<Sc2CornProperty> fade;
    f32 fadeScale = 1.0f;
    /// Which of the sheet's phases its moving textures are at, in cells and
    /// past every lap (`Sc2SheetPlan::phases`); empty where none moves.
    std::vector<Sc2CornProperty> phase;
};

/// One standard material an emitter draws: its own, or a composite's section.
struct Sc2MaterialSection {
    ::whiteout::models::wem::native::M3Standard material;
    /// The section's `mapMultiplier`, or a distortion's strength.
    std::optional<::whiteout::models::wem::native::M3AnimRef<f32>> weight;
    /// It bends the scene behind it instead (`Sc2SheetPlan::distorts`).
    bool distorts = false;
};

/// The section of a displacement, which has a normal map where a standard
/// material has a colour and one mask.
Sc2MaterialSection Sc2DistortionSection(const ::whiteout::models::wem::native::M3Displacement& material);

/// Where a material's tracks are read: the source document's, whose channels
/// its `animId`s name, by the clip of it each staged one came from.
struct Sc2MaterialTimelines {
    const ::whiteout::models::wem::Document& source;
    const ::whiteout::models::wem::Document& staged;
    u32 model = 0;
    /// Per staged clip, its source's, or `0xFFFFFFFF`.
    const std::vector<u32>& sourceOf;
    /// The flip-book of a particle, whose moving textures its sheet keeps in
    /// phases; null for a strip, which slides along them instead and keeps only
    /// the frames of a layer's own flip-book.
    const Sc2CornFlipbook* quad = nullptr;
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
/// and what of it moves; with no @p timelines, at rest. A @p tube turns away
/// from the camera, so a glow at its rim shows there.
Sc2MaterialPlan PlanSc2Material(const ::whiteout::models::wem::native::M3Standard& material, bool lit,
                                const Sc2CornTextureFetch& fetch, const Sc2MaterialTimelines* timelines = nullptr,
                                bool tube = false);

/// The same for each of @p sections, which are drawn over one another in order.
/// What moves alike in several shares a property, made by the first plan of it.
std::vector<Sc2MaterialPlan> PlanSc2Materials(std::span<const Sc2MaterialSection> sections, bool lit,
                                              const Sc2CornTextureFetch& fetch,
                                              const Sc2MaterialTimelines* timelines = nullptr, bool tube = false);

/// @p channel at @p t of its own clip @p clip as StarCraft II plays it: a
/// looping clip wraps each track at its own last key. Its rest where the clip
/// keys nothing.
std::array<f32, 4> Sc2ChannelAt(const ::whiteout::models::wem::Clip& clip,
                                const ::whiteout::models::wem::AnimChannel& channel, f32 t);

/// A strip's sheet slides along it and moves no other way. What a layer of its
/// @p material turns by, is tiled by and lies across it at goes into its rest as
/// the clips hold it longest, for the file's own rest may be no clip's. True
/// where a turn or a tiling changes, which the strip will not show.
bool HoldSc2RibbonLayers(const ::whiteout::models::wem::Document& source, u32 model,
                         ::whiteout::models::wem::native::M3Standard& material);

/// The times in @p clip @p channel is keyed at, every lap of its track, and
/// the instants before a step and after a lap ends.
void Sc2ChannelTimes(const ::whiteout::models::wem::Clip& clip,
                     const ::whiteout::models::wem::AnimChannel& channel, std::vector<f32>& times);

} // namespace whiteout::flakes
