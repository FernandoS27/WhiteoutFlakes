#pragma once

#include <cornflakes/interface/core/types.hpp>
#include <cornflakes/interface/vm/bytecode_exec_context.hpp>

#include <cstddef>
#include <span>

namespace whiteout::cornflakes::simt {

#ifndef CORNFLAKES_SIMT_LANES
#define CORNFLAKES_SIMT_LANES 32
#endif
inline constexpr std::size_t kSimtLanes = static_cast<std::size_t>(CORNFLAKES_SIMT_LANES);
static_assert(kSimtLanes >= 1U && kSimtLanes <= 32U, "LaneMask is u32");

using LaneMask = u32;

inline constexpr LaneMask kAllLanesLive =
    kSimtLanes >= 32U ? 0xFFFFFFFFU : static_cast<LaneMask>((1ULL << kSimtLanes) - 1ULL);

/// The registers a script reads before it writes them, as the packet's layout
/// numbers them.
struct LastingRegisters {
    std::span<const u32> kept;  ///< Each lane has these in its `lasting` cells, in this order.
    std::span<const u32> blank; ///< Nothing writes these: they are empty.
};

/// The particles that run together, one a lane.
struct SimtPacket {
    std::span<BytecodeExecContext* const> contexts; ///< Null: the lane is unused.
    std::span<RegisterValue* const> lasting; ///< Cells kPageSlots apart, as in a `ParticlePage`.
};

}
