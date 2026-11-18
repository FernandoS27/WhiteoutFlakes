#pragma once

// ============================================================================
// A PopcornFX effect run headless in cornflakes and recorded (plan P0.3,
// D§3.3): the emitter on a path (still, flown, turning), the ten attributes the
// game writes set as the game would for the node, the camera fixed at the RTS
// pose, every drawn field taken as the viewer's renderers read it.
// ============================================================================

#include "renderer/effect_record/recording.h"

#include <array>
#include <functional>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace whiteout::flakes::effect_record {

/// The camera every run is drawn from, in sim units: the Warcraft III game
/// camera, 16.5 away and 56° down from −y (D§3.3), looking at the origin.
inline constexpr f32 kRecordEye[3] = {0.0f, -9.227f, 13.679f};

/// The emitter's pose over a run: turned yaw + yawRate·t about z, at
/// start + velocity·t, in sim units.
struct EmitterPath {
    std::array<f32, 3> start{0.0f, 0.0f, 0.0f};
    std::array<f32, 3> velocity{0.0f, 0.0f, 0.0f};
    f32 yaw = 0.0f;
    f32 yawRate = 0.0f;

    std::array<std::array<f32, 4>, 3> At(f32 t) const;
};

using Attribute = std::pair<std::string, std::array<f32, 4>>;

/// The ten attributes `CornEffectsEmitter::PushAttributes` writes, at a node
/// with no keys: multipliers 1, white, player one's team colour, no target,
/// scale 1, and the converter's weather patch (one of the game's 512-unit
/// weather areas at rate 1, D§14.5). `Weather.TileCenter` is a point of the
/// world, as the game's is; at the origin, where the host stands, the patch is
/// centred on the node, whose place the effect adds itself.
std::vector<Attribute> GameAttributes();

struct CornRecordOptions {
    u32 seed = 0xC0FFEE00u;
    f32 dt = 1.0f / 30.0f;
    u32 frames = 90;
    EmitterPath path;
    /// From this time on `effect.isRunning()` is false and the age stops.
    f32 stopAt = std::numeric_limits<f32>::infinity();
    std::vector<Attribute> attributes = GameAttributes();
    /// Changes @p attributes at time @p t before each frame, for a probe whose
    /// node keys one (a KPPE gate).
    std::function<void(f32 t, std::vector<Attribute>& attributes)> schedule;
    /// Each layer's starting pool; the runtime grows it as it needs.
    u32 poolSize = 256;
    /// The parity fixes (CORN_SC2_BUGS_HANDOFF.md): B3 `scene.intersect` hits a
    /// ground plane at this height (none: every ray misses, as before the fix);
    /// B2 a newborn lives its share of its spawn frame; B1 a killed particle
    /// evolves once more in the same frame so its OnDeath fires, as the game's.
    std::optional<f32> ground = 0.0f;
    bool newbornShare = true;
    bool evolveOnDeath = true;
};

/// Runs @p pkb and records it; nothing, with @p error set, when it does not
/// load or bind.
std::optional<Recording> RecordCorn(std::span<const u8> pkb, const CornRecordOptions& options, std::string& error);

} // namespace whiteout::flakes::effect_record
