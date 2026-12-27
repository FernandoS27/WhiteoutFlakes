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
// - the squirt staircase, `S(t) + f`: S the bursts the playhead has crossed in
//   this lap, while visible, and f the way through it, 0.25 to 0.3 over its
//   first tenth of a second and 0.3 to 0.75 over the rest. `sc2.squirt_burst`
//   and `sc2.squirt_start` decode it: a falling fraction is a new lap or
//   another sequence, one below 0.3 a lap that has just begun.
//
// The part of the visibility keyed on another timeline than the rate (a global
// loop's blink under a sequence's rate) cannot ride its lane. It has a lane of
// its own while one is left (`Sc2CornLanePlan::gates`), and the effect
// multiplies.
//
// When a timeline has more animated floats than lanes, one lane carries its
// CLOCK (`2s + t/duration`, as WoW's, §8 there) and the effect reads that
// timeline's properties from curves over it.
//
// A ribbon (`RIB_`, SC2_RIBBON_CORN_EXPORT_DESIGN.md §4.2) makes one lane of
// its own instead of the rate: the gate `visible · (1 + active)`, under
// `Sc2RibbonProperty::Active`. A trail lays while it is 2; a spline, which
// ignores `active`, draws while it is not 0.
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

/// The document's axes back to StarCraft II's, which the effect's are: the game
/// places an effect a quarter turn off its node (cfxlib/sc2/space.cfx).
inline Vector3f Sc2EffectAxes(const Vector3f& v) {
    return {v.y, -v.x, v.z};
}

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
    /// How far its curve over the clock may stray to do with fewer keys.
    f32 slack = 0.0f;
    /// What it holds where no lane is left for it, and the note that says so;
    /// empty for one the effect cannot do without.
    std::vector<f32> held;
    std::string dropped;
};

/// The slack of a bone's frame, sampled many times a second: a twentieth of a
/// Warcraft III unit, or a thirtieth of a degree.
inline constexpr f32 kSc2CornFrameSlack = 5e-4f;

/// The property id of made source @p n: past every table's.
constexpr Sc2CornProperty Sc2CornMadeProperty(u32 n) {
    return 0xFFFFF000u + n;
}

/// The made property of the emitter's visibility on its @p n-th timeline of
/// its own.
constexpr Sc2CornProperty Sc2CornVisible(u32 n) {
    return Sc2CornMadeProperty(0x100u + n);
}

/// The made properties of the emitter's children start here.
inline constexpr u32 kSc2CornChildMade = 0x200u;

/// The made properties that tell an effect how the bone of its surface stands
/// (`Sc2CornSurface::told`).
inline constexpr u32 kSc2CornSurfaceMade = 0x1F0u;

/// And those of the force fields (sc2_corn_fields.h), which it and its children
/// read by the same number.
inline constexpr u32 kSc2CornFieldMade = 0x800u;

/// What the plan reads beside the staged document.
struct Sc2CornLaneInputs {
    /// Per staged clip, the squirt keys of the node's own `squirtAmount`
    /// (read from the source, before the export restated the track).
    std::map<u32, Sc2SquirtKeyTimes> squirt;
    /// The node whose properties the node shares (a `PARC` copy's source),
    /// or the node itself.
    u32 propertiesOf = 0xFFFFFFFFu;
    std::vector<Sc2CornMadeSource> made;
    /// The systems whose particles this one's ask for, however far down (each
    /// the node its properties are of): their values take what is left.
    std::vector<u32> children;
    /// The sequences ride a clock whatever their count: a spline whose end
    /// moves reads it from curves over the clock, and so does a surface its bone.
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
    /// The visibilities (0 or 1) that multiply the rate, or a ribbon's gate,
    /// in the effect, and those that multiply a squirt's burst.
    std::vector<Sc2CornProperty> gates;
    std::vector<Sc2CornProperty> burstGates;
    /// Per child, the property here that stands for each of its own.
    std::vector<std::map<Sc2CornProperty, Sc2CornProperty>> children;
    /// Something could not be laned (a diagnostic; the node stays a helper).
    bool overflow = false;
    std::vector<std::string> notes;

    const Sc2CornRead* find(Sc2CornProperty property) const {
        const auto it = reads.find(property);
        return it == reads.end() ? nullptr : &it->second;
    }

    /// The plan child @p k is written with: its own properties, on these lanes
    /// and curves.
    Sc2CornLanePlan ofChild(std::size_t k) const;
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

} // namespace whiteout::flakes
