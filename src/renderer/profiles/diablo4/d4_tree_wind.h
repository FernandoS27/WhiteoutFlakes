#pragma once

// D4TreeWind — a SpeedTree's wind, as Diablo IV.exe 3.3.0 steps it on the CPU
// (D4_EXACT_SHADERS_PLAN.md P27).
//
// Each frame the game hands every tree the world's wind (Input: strength,
// direction, row 0's .w), then steps it on the scene clock (Advance): a gust
// drawn from the game's random stream, the strength and direction eased toward
// the world's, the 20-sample curves read at the strength, and the oscillators
// moved along the wind. The result is the rows CBWind8 (13 a frame) or CBWind9
// (12) carries, this frame's and last frame's. The functions are the game's,
// operation for operation, so the rows carry the same bits:
//   - SpeedTree 8: sub_14134C1D0 (state), sub_14134CFE0 (input),
//     sub_14134C470 (gust), sub_14134C700 (advance);
//   - SpeedTree 9: sub_141711280's state, sub_14134DC40, sub_14134D200 and
//     sub_14134D490. Its oscillators move at a speed a function-static holds:
//     the first level the game ever stepped, read once. The quirk is kept.

#include <whiteout/sno/d4/appearance.h>

#include <array>

namespace whiteout::flakes::renderer::profiles::diablo4 {

/// The game's random stream (sub_14067EB40): multiply-with-carry, one shared
/// by every tree.
struct D4WindRandom {
    u32 lo = 0, carry = 0;
    /// A value in [min, max); min itself, the stream unmoved, when they match.
    f32 Next(f32 min, f32 max);
};

/// What sub_140BFB0D0 hands each tree in a frame.
struct D4WindInput {
    f32 strength = 0.0f;
    f32 rowZeroW = 0.0f; ///< Of the weather's second wind; row 0's .w (SpeedTree 8)
    Vector3f direction{1.0f, 0.0f, 0.0f};
    bool reset = false; ///< The world's reset: the wind is taken at once
};

/// A tree's state, at the game's offsets for SpeedTree 8 (SpeedTree 9's sits
/// 4 bytes further on from `rowZeroW`).
struct D4TreeWindState {
    u32 frame = 0xFFFFFFFFu;
    f32 time = -1.0f;
    f32 dt = 0.0f;
    bool gusts = true, noNewGusts = false, forceGust = false;
    f32 gust = 0.0f, gustTarget = 0.0f, riseEnd = 0.0f, fallEnd = 0.0f, gustStart = 0.0f;
    f32 gustStartStrength = 1.0f, holdEnd = 0.0f;
    f32 rowZeroW = 0.0f;
    f32 strength = 0.0f, strengthTarget = 0.0f, strengthNow = 0.0f;
    f32 strengthStartTime = 0.0f, strengthEndTime = 0.0f, strengthStart = 0.0f;
    Vector3f direction{1.0f, 0.0f, 0.0f}, directionTarget{1.0f, 0.0f, 0.0f};
    Vector3f directionStart{1.0f, 0.0f, 0.0f}, directionMid{1.0f, 0.0f, 0.0f};
    f32 directionStartTime = 0.0f, directionEndTime = 0.0f;
};

/// A tree's wind: its state and its rows, this frame's then last frame's.
struct D4TreeWind {
    sno::d4::SpeedTreeWind params;
    D4TreeWindState state;
    std::array<Vector4f, 13> rows{}, lastRows{}; ///< SpeedTree 9 fills 12

    /// The state the game builds for a tree; none when `params` holds no wind.
    explicit D4TreeWind(const sno::d4::SpeedTreeWind& params);
    bool Valid() const { return params.index() != 0; }
    int Version() const { return params.index() == 1 ? 8 : 9; }

    void Input(const D4WindInput& in);
    /// Once a frame: `frame` stamps it, as the game's frame counter does.
    void Advance(f32 time, u32 frame, D4WindRandom& random);

    /// CBWind8's 27 rows or CBWind9's 25: this frame's, last frame's, and the
    /// draw's row, which no program reads (0 here).
    std::array<Vector4f, 27> Constants() const;
};

/// The ST9 speed sub_14134D490 holds for the process's life. A test clears it
/// to run the first tree again.
void ResetTree9WindSpeed();

} // namespace whiteout::flakes::renderer::profiles::diablo4
