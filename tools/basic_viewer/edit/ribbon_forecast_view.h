#pragma once

// ============================================================================
// The ribbon forecast as the Effects workspace asks for it and draws it
// (EDIT_MODE_SC2_EFFECTS_PLAN.md X8 step 4): the window and its steps, the
// cache, and the geometry one camera sees. Device-free: the service replays,
// the overlay draws what this hands it.
// ============================================================================

#include "renderer/ribbon/ribbon_forecast.h"
#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/nodes/emitters.h>

#include <array>
#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace whiteout::flakes::edit {

/// The longest window a forecast replays.
inline constexpr f32 kForecastMaxSeconds = 10.0f;
/// The step a forecast takes while a handle is held: the game's own pre-roll
/// tick, so a drag stays cheap.
inline constexpr i32 kForecastHeldStepMs = 33;

/// The window (D§12.4): twice the life of a time-ended trail; for a
/// length-ended one twice Max Length over the faster of the launch and the
/// route; at most `kForecastMaxSeconds`.
f32 ForecastWindowSeconds(bool lengthEnded, f32 lifetime, f32 maxLength, f32 launchSpeed, f32 routeSpeed);

/// The window @p seconds long ending after the first @p stepsTaken steps of a
/// clock at @p rate (`EffectStepMs`'s pattern, which runs on the same way
/// before the restart), oldest first; or 33 ms steps while @p held.
std::vector<i32> ForecastSteps(u32 rate, u64 stepsTaken, f32 seconds, bool held);

/// Whether the window should double: the live trail holds an element older
/// than the replay did, or the true strip is uncut and its oldest segment was
/// born within an emission gap of the opening, so the strip may reach further
/// back than the window saw.
bool ForecastWindowShort(const renderer::ribbon::RibbonForecast& forecast, f32 openingU, f32 stepSeconds);

/// What the overlay draws of a forecast for one camera (D§12.4).
struct ForecastDrawing {
    /// The centre line, the true strip and its extension.
    std::vector<Vector3f> centre;
    std::vector<Vector3f> extension;
    /// Each node's two edges across the frame the build gives it for this
    /// camera; a tube's are its ring instead.
    std::vector<Vector3f> top, bottom;
    std::vector<std::vector<Vector3f>> rings;
    /// A tick at each segment of the true strip.
    std::vector<Vector3f> ticks;
    std::optional<Vector3f> cut;
};

/// @p forecast seen along @p cameraDir: each node's section as BUILD draws it
/// (`Sc2SectionPoints`), a flat strip's two edges, or a tube's ring at the
/// head and every fourth node.
ForecastDrawing DrawForecast(const renderer::ribbon::RibbonForecast& forecast, const Vector3f& cameraDir);

/// The live strip has settled on the forecast: the same nodes, every one
/// within 1e-4 of the strip's length. The forecast then draws its outline.
bool ForecastSettled(const renderer::ribbon::RibbonForecast& forecast, std::span<const Vector3f> live);

// ---- Waves (X8b, D§12.6) ------------------------------------------------------

/// A wave as Waves reads it, at what the stage plays now.
struct TrailWave {
    ::whiteout::models::wem::Sc2WaveCurve type = ::whiteout::models::wem::Sc2WaveCurve::None;
    /// Degrees on yaw and pitch, as the record holds them.
    f32 amplitude = 0.0f;
    f32 frequency = 0.0f;
    /// Overlay Offset, which every wave of the trail shares.
    f32 phase = 0.0f;
};

/// The nodes of @p forecast standing on a crest of @p wave, newest first: those
/// whose curve, the runtime's at each one's birth, rises to them from the
/// older side and falls past them. One node a birth: the head's twin is
/// passed over.
std::vector<usize> WaveCrests(const renderer::ribbon::RibbonForecast& forecast, const TrailWave& wave);
/// The crest a handle stands on: the newest of @p crests on the true strip
/// short of its cut, where a node is where its segment flew (BUILD moves the
/// cut's node onto the cut). None when the strip holds no such crest.
std::optional<usize> HandleCrest(const renderer::ribbon::RibbonForecast& forecast, std::span<const usize> crests);

/// Waves' ruler, from the newest crest to the next; or, when the strip ends
/// first, half a period on, to the trough (`half`).
struct WaveRuler {
    usize from = 0, to = 0;
    bool half = false;
};
std::optional<WaveRuler> WaveRulerFrom(const renderer::ribbon::RibbonForecast& forecast, const TrailWave& wave,
                                       std::span<const usize> crests);

// ---- Findings (X8b, D§12.8) ---------------------------------------------------

enum class TrailFindingKind : u8 { Coarse, EdgeOn, Faceted, ShortOfLength, NothingToDraw, BillboardTwist };

/// What the findings read beside the forecast.
struct TrailFacts {
    bool lengthEnded = false;
    f32 lifetime = 0.0f, maxLength = 0.0f, divisions = 0.0f;
    /// The emitter matrix's scale, which a world trail's cut scales with.
    f32 rowScale = 1.0f;
    /// Yaw, pitch, speed, size and alpha's waves.
    std::array<TrailWave, 5> waves{};
    bool billboard = false;
    /// A twist set on it, at rest or in a key.
    bool twisted = false;
    /// The camera's axis, when one looks: a billboard turns edge-on as it sees
    /// it, so Edge-on measures in its view plane. Without, in space.
    std::optional<Vector3f> view;
};

struct TrailFinding {
    TrailFindingKind kind = TrailFindingKind::Coarse;
    /// Coarse: the wave's channel. Nothing to draw: why (`NothingToDraw*`).
    u32 channel = 0;
    /// Coarse: segments a cycle. Edge-on: the share of the length. Faceted:
    /// segments along. Never reaches its length: the reach, in the record's
    /// units.
    f32 measure = 0.0f;
    /// Coarse, below 2 a cycle: the strip shows another wave than the one
    /// authored.
    bool aliased = false;
    /// What the fix writes: Divisions, or Max Length. Edge-on's sets
    /// `kAccurateTangents`.
    f32 fix = 0.0f;
    /// Edge-on: the stretches, as first and last node of each.
    std::vector<std::pair<usize, usize>> stretches;
};

/// Nothing to draw, by cause.
inline constexpr u32 kNothingStill = 0;     ///< no motion and no launch
inline constexpr u32 kNothingDivisions = 1; ///< Divisions 0
inline constexpr u32 kNothingInactive = 2;  ///< Active keyed off in this clip

/// Accurate GPU Tangents: the width follows the strip (technique 3).
inline constexpr u32 kAccurateTangents = 0x2000;

/// The findings @p forecast and @p facts show (all but Nothing to draw, which
/// is the stage's to say), each with the fix that clears it.
std::vector<TrailFinding> FindTrail(const renderer::ribbon::RibbonForecast& forecast, const TrailFacts& facts);

/// What the overlay found on the trail it drew last: the Warnings pane's list.
struct TrailReport {
    u32 node = ~0u;
    std::vector<TrailFinding> findings;
    /// @p effect's findings; null when the trail drawn last was another.
    const std::vector<TrailFinding>* Of(u32 effect) const {
        return node == effect ? &findings : nullptr;
    }
};

// ---- The sweep (X8b, D§12.5) --------------------------------------------------

inline constexpr u32 kSweepSnapshots = 8;
/// The sweep's span, in seconds: one period of the slowest periodic wave on a
/// still stage, the clip's length under As in the model, the path's period
/// otherwise; at most 4 s, and 1 s when nothing sets one.
f32 SweepSpanSeconds(bool still, bool model, std::span<const f32> wavePeriods, f32 clipSeconds, f32 pathPeriod);
/// How far the swept strip reaches from its head, at the farthest; and how far
/// its tail sways, the widest two tails apart as each hangs off its head.
struct SweepMeasure {
    f32 reach = 0.0f, sway = 0.0f;
};
SweepMeasure MeasureSweep(const std::vector<std::vector<Vector3f>>& sweep);
/// A spline's (X8c): both its ends are pinned, so it sways by how far one
/// point of the curve, the same sample in each line, moves off its head.
SweepMeasure MeasureSplineSweep(const std::vector<std::vector<Vector3f>>& sweep);

/// The forecast kept for one ribbon, and the one from before a grab.
struct ForecastKey {
    u64 generation = ~0ull;
    u64 step = ~0ull;
    u32 node = ~0u;
    bool held = false;
    /// With the sweep's snapshots.
    bool sweep = false;
    bool operator==(const ForecastKey&) const = default;
};

class ForecastCache {
public:
    /// The forecast for @p key, or null when it must be made again.
    const renderer::ribbon::RibbonForecast* Find(const ForecastKey& key) const;
    void Store(const ForecastKey& key, renderer::ribbon::RibbonForecast forecast);
    /// The forecast from before the grab, kept while a handle is held; null
    /// otherwise.
    const renderer::ribbon::RibbonForecast* BeforeGrab() const {
        return holding_ ? &beforeGrab_ : nullptr;
    }
    /// A grab began: what is shown now is kept to draw faint beside the drag.
    void Grab();
    void Release();
    void Clear();
    /// The window the last forecast of @p node took, or 0: where the next one
    /// starts, so a drag does not double its way up again every frame.
    f32 WindowOf(u32 node) const {
        return windowNode_ == node ? window_ : 0.0f;
    }
    void KeepWindow(u32 node, f32 seconds) {
        windowNode_ = node;
        window_ = seconds;
    }

private:
    ForecastKey key_;
    bool valid_ = false;
    u32 windowNode_ = ~0u;
    f32 window_ = 0.0f;
    renderer::ribbon::RibbonForecast forecast_;
    bool holding_ = false;
    renderer::ribbon::RibbonForecast beforeGrab_;
};

} // namespace whiteout::flakes::edit
