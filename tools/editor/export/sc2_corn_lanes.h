#pragma once

// ============================================================================
// The animated values of a StarCraft II particle system, as a CORN node's lanes
// (SC2_CORN_EXPORT_DESIGN.md §4.3).
//
// Every `PAR_` property a clip keys rides a lane of its own where the seven
// floats allow (`corn_lanes.h`); a property nothing animates is a constant in
// the effect. Two lanes are made rather than moved:
//
// - the emission rate times the emitter's bone visibility, which SC2 gates
//   emission by and Warcraft III never samples for a CORN node;
// - the squirt staircase, `S(t) + 0.25 + 0.5·t/duration`: S the bursts the
//   playhead has crossed in this lap, while visible. `sc2.squirt_burst` decodes
//   it: a falling fraction is a new lap or another sequence.
//
// When a timeline has more animated floats than lanes, one lane carries its
// CLOCK (`2s + t/duration`, as WoW's, §8 there) and the effect reads that
// timeline's properties from curves over it.
//
// A ribbon (`RIB_`, SC2_RIBBON_CORN_EXPORT_DESIGN.md §4.2) makes one lane of
// its own instead of the rate: the gate `visible · (1 + active)`, under
// `Sc2RibbonProperty::Active`.
//
// Values are in the effect's units: lengths in sim units (one StarCraft II
// unit), colours 0-1 as the document keeps them.
// ============================================================================

#include "cfx_text.h"
#include "corn_lanes.h"

#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/document.h>

#include <array>
#include <functional>
#include <map>
#include <string>
#include <vector>

namespace whiteout::flakes {

/// A property the effect reads: `EmitterPropertySub(Sc2ParticleProperty, element)`.
/// `EmissionRate` is the rate times the visibility, and `SquirtAmount` the
/// staircase.
using Sc2CornProperty = u32;

/// How the effect reads one property.
struct Sc2CornRead {
    /// Moves somewhere on its timeline: read from its lanes or the clock.
    bool animated = false;
    /// The value where it does not move (its first value when it does).
    std::array<f32, 4> value{0.0f, 0.0f, 0.0f, 0.0f};
    u32 components = 1;
    /// Per component; a colour's RGB rides KPPC and its alpha a single.
    std::array<CornLane, 4> lanes{CornLane::Count, CornLane::Count, CornLane::Count, CornLane::Count};
    /// Read through the clock: `curves[curve]`.
    bool clocked = false;
    u32 curve = 0xFFFFFFFFu;
};

/// A clocked property's curve over the clock, one key per value change.
struct Sc2CornCurve {
    Sc2CornProperty property = 0;
    u32 components = 1;
    std::vector<CfxCurveKey> keys;
};

/// One lane-made channel's keys in one clip.
struct Sc2CornLaneClip {
    u32 clip = 0xFFFFFFFFu;
    std::vector<f32> times;
    std::vector<std::vector<f32>> values;
};

/// One channel the node will carry: on @ref lanes (KPPC's three, or one
/// single), keyed per clip of its timeline.
struct Sc2CornLaneKeys {
    std::array<CornLane, 3> lanes{CornLane::Count, CornLane::Count, CornLane::Count};
    bool step = false;
    std::vector<Sc2CornLaneClip> clips;
};

/// One clip's squirt bursts, as the source played them: the times keys sit at
/// and what each owes (positive amounts only).
struct Sc2SquirtKeyTimes {
    std::vector<std::pair<f32, f32>> keys;
};

/// A value the crossing makes rather than reads off the node (a ribbon's UV
/// scroll, its spline's end): laned or clocked as a property of its own.
struct Sc2CornMadeSource {
    /// `Sc2CornMadeProperty(n)`.
    Sc2CornProperty property = 0;
    u32 components = 1;
    /// A global loop's staged clip, or `0xFFFFFFFF` for every sequence.
    u32 timeline = 0xFFFFFFFFu;
    std::vector<f32> rest;
    /// The value at @p t of staged clip @p clip, and the times it keys there.
    std::function<std::vector<f32>(u32 clip, f32 t)> at;
    std::function<void(u32 clip, std::vector<f32>& times)> times;
};

/// The property id of made source @p n: past every table's.
constexpr Sc2CornProperty Sc2CornMadeProperty(u32 n) {
    return 0xFFFFF000u + n;
}

/// What the plan reads beside the staged document.
struct Sc2CornLaneInputs {
    /// Per staged clip, the squirt keys of the node's own `squirtAmount`
    /// (read from the source, before the export restated the track).
    std::map<u32, Sc2SquirtKeyTimes> squirt;
    /// The node whose properties the node shares (a `PARC` copy's source),
    /// or the node itself.
    u32 propertiesOf = 0xFFFFFFFFu;
    std::vector<Sc2CornMadeSource> made;
    /// The sequences ride a clock whatever their count: a spline whose end
    /// moves reads it from curves over the clock.
    bool forceClock = false;
};

struct Sc2CornLanePlan {
    std::map<Sc2CornProperty, Sc2CornRead> reads;
    std::vector<Sc2CornCurve> curves;
    /// The lane carrying a timeline's clock.
    bool clocked = false;
    CornLane clockLane = CornLane::Count;
    /// The clock's timeline: a global loop's clip, or every sequence clip.
    u32 clockGlobalClip = 0xFFFFFFFFu;
    std::vector<u32> clockClips;
    std::array<f32, kCornLaneCount> rest{1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f};
    std::array<bool, kCornLaneCount> used{};
    /// The channels to write, sampled at planning so that a `PARC` copy reads
    /// its source's keys before the source's channels go.
    std::vector<Sc2CornLaneKeys> channels;
    /// Something could not be laned (a diagnostic; the node stays a helper).
    bool overflow = false;
    std::vector<std::string> notes;

    const Sc2CornRead* find(Sc2CornProperty property) const {
        const auto it = reads.find(property);
        return it == reads.end() ? nullptr : &it->second;
    }
};

/// The plan of `staged.models[model].nodes[node]`, an `Sc2ParticleEmitter` or
/// an `Sc2RibbonEmitter` staged for Warcraft III (every length ×100).
Sc2CornLanePlan PlanSc2CornLanes(const ::whiteout::models::wem::Document& staged, u32 model, u32 node,
                                 const Sc2CornLaneInputs& inputs);

/// Writes the node's lanes and drops the channels it carried. Run once the node
/// is a `Wc3CornEmitter`.
void ApplySc2CornLanes(::whiteout::models::wem::Document& staged, u32 model, u32 node,
                       const Sc2CornLanePlan& plan);

/// Staged (Warcraft III) units per sim unit: the game runs PopcornFX at 100 to one.
inline constexpr f32 kSc2CornSimUnit = 100.0f;

/// Whether @p property of a particle system keys a length (the staging
/// scaled it by 100).
bool Sc2CornIsLength(Sc2CornProperty property);

} // namespace whiteout::flakes
