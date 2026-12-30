#pragma once

// ============================================================================
// How a generated effect starts (M2_CORN_EMITTER_DESIGN.md §4).
//
// The game's first update of an effect runs on the defaults its file declares:
// `InternalUpdate` (0x14031C040) sends a node's values only to an instance that
// is alive already, which it is from the second update on. A root that read a
// lane in its `init`, or fired on that first update, chose by the defaults:
// every node of a many-emitter file played its first emitter. So a file gives
// `Game.Scale` a 0 the game never sends, and its root starts nothing before
// something else has come.
// ============================================================================

#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace whiteout::flakes {

/// The attribute that tells a root the node's values are here, and the default
/// that says they are not.
inline constexpr std::string_view kCornToldAttribute = "Game.Scale";
inline constexpr std::string_view kCornToldDefault = "(0.0, 0, 0, 0)";

/// One event a root fires, once.
struct CornRootSignal {
    std::string event;
    std::string suffix; ///< On the locals it takes.
    std::string when;   ///< The condition it is fired under; empty for always.
    /// The locals it hands on, in its payload's order.
    std::vector<std::string> fields;
};

/// The `needs` lines of @ref CornRootLines.
std::vector<std::string> CornRootNeeds();

/// The statements a root's `evolve` ends in: it waits for the node's values,
/// fires each of @p signals that is due, and goes. It keeps `w_seen` and
/// `w_acc`, which its `init` zeroes, and its locals start with `w_sig_`.
std::vector<std::string> CornRootLines(std::span<const CornRootSignal> signals);

/// Whether @p line is the first of @ref CornRootLines.
bool CornRootLinesStart(std::string_view line);

} // namespace whiteout::flakes
