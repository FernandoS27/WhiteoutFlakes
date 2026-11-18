#pragma once

// A value of the graph: its lanes, its bits, and the masks a transform is
// told its space by (`cbem_dispatchers.cpp`).

#include "../corn_dag.h"

#include <bit>
#include <limits>
#include <numbers>

namespace whiteout::flakes::corn_dag {

using corn_read::DagNode;
using corn_read::NodeOp;

constexpr f64 kTwoPi = 2.0 * std::numbers::pi;

/// A birth's draws through its steps: the reading's seed crossed with this
/// and the birth's index, so they are none of the draws it was born on.
constexpr u64 kStepSalt = 0xA5A5ull;

/// One sampled birth's seed is this far from the last's.
constexpr u64 kSeedStride = 0x9E37ull;

/// A series' peak is read as this at the least, so a share of it is of
/// something. One whose swing is under `kStillSwing` of its peak does not
/// swing: it settles; one repeats at a lag where it comes back within
/// `kRepeatTolerance` of its swing.
constexpr f64 kPeakFloor = 1e-9;
constexpr f64 kStillSwing = 1e-3;
constexpr f64 kRepeatTolerance = 0.01;

// xform masks, as `cbem_dispatchers.cpp` reads them.
constexpr u32 kFilter = 0x07u;

constexpr u32 kFilterT = 0x01u;

constexpr u32 kFilterQ = 0x02u;

constexpr u32 kFilterS = 0x04u;

constexpr u32 kSpaceMask = 0x3u;

constexpr u32 kSpaceLocalBit = 0x02u;

constexpr u32 kSpaceEnterShift = 3u;

constexpr u32 kSpaceLeaveShift = 5u;

inline f64 Lane(const Value& v, std::size_t i) {
    return v.width <= 1 ? v.v[0] : (i < v.width ? v.v[i] : 0.0);
}

inline Value Scalar(f64 x, bool integral = false) {
    Value v;
    v.v[0] = x;
    v.width = 1;
    v.integral = integral;
    return v;
}

inline Value Vec(std::initializer_list<f64> lanes) {
    Value v;
    std::size_t i = 0;
    for (const f64 x : lanes)
        if (i < 4)
            v.v[i++] = x;
    v.width = static_cast<u8>(i);
    return v;
}

inline i32 AsI32(f64 x) {
    if (!std::isfinite(x))
        return 0;
    if (x >= 2147483647.0)
        return 2147483647;
    if (x <= -2147483648.0)
        return std::numeric_limits<i32>::min();
    return static_cast<i32>(x);
}

/// An int lane holding a float's bits (a generator's carry, trap 8).
inline f64 FloatBitsOf(f64 lane) {
    return static_cast<f64>(std::bit_cast<f32>(AsI32(lane)));
}

inline f64 BitsOfFloat(f64 x) {
    return static_cast<f64>(std::bit_cast<i32>(static_cast<f32>(x)));
}

inline std::array<f64, 3> Xyz(const Value& v) {
    return {Lane(v, 0), Lane(v, 1), Lane(v, 2)};
}

} // namespace whiteout::flakes::corn_dag
