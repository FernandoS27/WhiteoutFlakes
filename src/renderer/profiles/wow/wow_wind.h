#pragma once

// ============================================================================
// World of Warcraft bone wind (global flag 0x40000), as 12.1 runs it.
//
// A wind model runs no skeletal animation. Every non-root palette slot the
// frame evaluates is overwritten with a parameter block, and the wind vertex
// shader adds a sine/cosine sway to the MODEL-space position, scaled by the
// vertex's second bone weight and read from its second bone's slot. See
// M2_FLAGS_RE.md §3.14.
//
// The sway speed comes from the zone's `MapWind`: every global source is a
// `WindSettings` row random-walking its magnitude, and the speed is the length
// of their sum. The viewer has no zone, so the row is the host's choice
// (RenderSettings::WowWindSettingsId) and one source walks it.
// ============================================================================

#include "io/wow/wind_settings_table.h"
#include "whiteout/flakes/types.h"

#include <optional>

namespace whiteout::flakes::renderer::profiles::wow {

/// 12.1's per-source generator (`sub_1402DE090`, seeded by `sub_143679C50`):
/// four lagged taps (47, 53, 59, 61 bytes back) over a fixed 64-dword table.
class WowWindRng {
public:
    explicit WowWindRng(u32 seed = 0);
    u32 Next();
    /// `(int)u < 0 ? 2 - f : f - 2` with `f` the mantissa as a float in [1, 2):
    /// [-1, 0) ∪ (0, 1].
    f32 SignedUnit();

private:
    u32 acc_ = 0;
    u32 offsets_ = 0;
};

/// One global `MapWind` source (`sub_141AECA00`).
class WowWindSource {
public:
    /// The zone's row; none means no source and a speed of 0. A new row starts
    /// over, as a zone change destroys and recreates the source.
    void SetRow(std::optional<io::wow::WindSettingsRow> row);
    u32 RowId() const noexcept {
        return row_ ? row_->id : 0;
    }

    /// `sub_141AED1A0`: steps only when `curTimeMs - last >= 150`, with this
    /// frame's `dtSec`.
    void Update(u32 curTimeMs, f32 dtSec);
    /// Update() on the source's own clock, advanced by @p dtSec.
    void Advance(f32 dtSec);

    /// The walk step itself, for tests.
    void Step(f32 dtSec);

    /// `|Σ global vectors|`, raw; 0 with no source.
    f32 Speed() const;
    f32 Magnitude() const noexcept {
        return magnitude_;
    }

private:
    std::optional<io::wow::WindSettingsRow> row_;
    WowWindRng rng_;
    f32 magnitude_ = 0.0f;
    Vector3f direction_ = {0.0f, 0.0f, 0.0f};
    Vector3f vector_ = {0.0f, 0.0f, 0.0f};
    u32 lastStepMs_ = 0;
    f64 clockSec_ = 0.0;
};

/// `F`: 1 up to 127.5 yd from the camera, 0 from 297.5 yd.
f32 WowWindFalloff(f32 cameraDistanceYards);

/// `S`: the model's X-axis scale, capped at 1.25.
f32 WowWindScale(f32 modelXAxisLength);

/// The per-model phase pool (`CM2Model+0x6A8`): three phases with the same
/// increments and 12.1's own wraps (10π, 16π, 6π).
struct WowWindPhase {
    f32 p[3] = {0.0f, 0.0f, 0.0f};
    /// One non-root bone's evaluation: `pool = fmod(inc + pool, wrap)`.
    void Advance(f32 increment);
};

/// A non-root bone's palette entry, as the CPU writes it (row-vector 4×4):
/// rows (1,0,0,0), (S, 0.325F, 0.15F, 0), (M1, M0, M2, 0), (P0, P1, P2, 1). The
/// phase row is zero while F is.
Matrix44f WowWindPaletteEntry(f32 scale, f32 falloff, const Vector3f& multiplier,
                              const WowWindPhase& phase);

/// The shader's sway for a model-space @p position whose second influence has
/// weight @p weight and reads @p entry — m2_combiners.slang's M2WindOffset,
/// line for line, on the packed rows (`G[k] = column k` of @p entry).
Vector3f WowWindOffset(const Matrix44f& entry, const Vector3f& position, f32 weight);

} // namespace whiteout::flakes::renderer::profiles::wow
