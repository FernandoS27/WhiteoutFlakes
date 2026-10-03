#pragma once

// ============================================================================
// The animated values of a World of Warcraft emitter, as a CORN node's lanes
// (M2_CORN_EMITTER_DESIGN.md §8).
//
// The game hands an effect five tracks of its node — KPPL, KPPE, KPPS, KPPC and
// KPPA, each on its own timeline — and the effect decides what they mean (the
// user's rule: `Game.*` attributes are lanes). So a CORN node carries seven
// animated floats: KPPL, KPPE, KPPS and KPPA one each, KPPC three on one
// timeline. Every WoW track that animates rides a lane of its own, keeping its
// keys and its timeline; a track that does not is a constant in the effect.
//
// In WEM this is a re-labelling: `m2_anim` imported the tracks as channels of
// the `M2ParticleEmitter` node, and the crossing moves each onto the CORN
// node's KPP channel, filling the sequences where the WoW track has no keys
// with what the client reads there (§15, P0.9), since an unkeyed KPP lane
// reads 1.0.
//
// When one timeline has more animated tracks than lanes are left, one lane
// carries that timeline's CLOCK instead (`2s + t/duration` for sequence `s`,
// `t/period` on a global loop) and the effect samples those tracks from curves
// over it.
// ============================================================================

#include "cfx_text.h"

#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/diagnostics.h>
#include <whiteout/models/wem/document.h>

#include <array>
#include <string>
#include <vector>

namespace whiteout::flakes {

/// The seven floats: KPPL, KPPE, KPPS, KPPC's three, KPPA.
enum class CornLane : u8 { Lifespan, EmissionRate, Speed, ColorX, ColorY, ColorZ, Alpha, Count };
inline constexpr std::size_t kCornLaneCount = static_cast<std::size_t>(CornLane::Count);

/// The WoW tracks the effect reads: `M2ParticleProperty`'s, then `enabled`.
enum class M2CornTrack : u8 {
    Speed,
    SpeedVariation,
    VerticalRange,
    HorizontalRange,
    Gravity,
    Lifespan,
    EmissionRate,
    Width,
    Length,
    ZSource,
    Enabled,
    Count
};
inline constexpr std::size_t kM2CornTrackCount = static_cast<std::size_t>(M2CornTrack::Count);

/// How the effect reads one track.
struct M2CornTrackRead {
    /// Animated: read from its lanes (or the clock); otherwise the constant.
    bool animated = false;
    /// In the effect's units: lengths in sim units (yards). Gravity keeps
    /// three for a compressed (vector) track, and its Z alone otherwise.
    std::array<f32, 3> value{0.0f, 0.0f, 0.0f};
    u32 components = 1;
    /// Animated: its lanes, one per component, or the clock.
    std::array<CornLane, 3> lanes{CornLane::Count, CornLane::Count, CornLane::Count};
    bool clocked = false;
    bool step = false;
    /// The source channel (`AnimChannel::id`) and whether it runs on a global
    /// loop (the clip, then).
    u32 channel = 0;
    u32 globalClip = 0xFFFFFFFFu;
};

/// A lane that carries a timeline's clock (§8).
struct M2CornClock {
    bool used = false;
    CornLane lane = CornLane::Count;
    /// The global loop's clip, or every sequence clip of the model in order.
    u32 globalClip = 0xFFFFFFFFu;
    std::vector<u32> clips;
};

struct M2CornLanePlan {
    std::array<M2CornTrackRead, kM2CornTrackCount> tracks;
    M2CornClock clock;
    /// What each lane reads before anything keys it: the attribute's default
    /// in `effect.cfx` and the node's static.
    std::array<f32, kCornLaneCount> rest{1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f};
    std::array<bool, kCornLaneCount> used{};
    /// The whole node could not be laned (never in the corpus; a diagnostic).
    bool overflow = false;
    std::vector<std::string> notes;
};

/// The lane plan of `staged.models[model].nodes[node]`, an `M2ParticleEmitter`.
M2CornLanePlan PlanM2CornLanes(const ::whiteout::models::wem::Document& staged, u32 model, u32 node);

/// The plan of an emitter nothing animates — a trail's (M2_TRAIL_EMITTER_DESIGN.md
/// §1): every track its record's rest, no lane.
M2CornLanePlan M2CornStaticLanes(const ::whiteout::models::wem::M2ParticleEmitterPayload& payload);

/// Moves the node's animated channels onto its KPP lanes and drops the rest.
/// Run once the node is a `Wc3CornEmitter`.
void ApplyM2CornLanes(::whiteout::models::wem::Document& staged, u32 model, u32 node,
                      const M2CornLanePlan& plan);

/// The CFX expression that reads @p lane: `Wc3.Attributes.EmissionRateMultiplier`,
/// `Wc3.Attributes.ColorMultiplier.x`, ...
std::string CornLaneRead(CornLane lane);
/// The `Game.*` attribute a lane is carried by.
std::string CornLaneAttribute(CornLane lane);

/// A clocked track's curve over the clock value, for the writer: sequence `s`'s
/// keys at `2s + t/duration`, a step track as key pairs, a sequence with no
/// keys at its fill value.
std::vector<CfxCurveKey> M2CornClockedCurve(const ::whiteout::models::wem::Document& staged,
                                             u32 model, const M2CornLanePlan& plan,
                                             M2CornTrack track);

/// What the client reads for @p track in a sequence whose key array is empty
/// (§15, P0.9): 0, and 1 for `enabled`.
f32 M2CornFillValue(M2CornTrack track);

/// The emitter's `animVisibilityGuide`: which sequences its `enabled` track
/// ever turns it on in, spelled the way the game parses one. The `Enabled` lane
/// says the same thing far more finely, but the game never samples KPPV, so
/// this is the only per-sequence gate it reads.
///
/// Empty — which the game reads as always on — when every sequence enables it,
/// and when the track runs on a global loop, which no sequence name scopes.
/// Appends to @p notes where the naming cannot say exactly what the track does.
std::string M2CornVisibilityGuide(const ::whiteout::models::wem::Document& staged, u32 model,
                                  u32 node, std::vector<std::string>& notes);

} // namespace whiteout::flakes
