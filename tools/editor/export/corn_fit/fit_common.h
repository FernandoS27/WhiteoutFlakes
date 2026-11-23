#pragma once

// What the fitter's files share: its namespaces and its constants.

#include "../corn_fit.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <numbers>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace whiteout::flakes::corn_fit {

namespace cross = ::whiteout::models::cross;
namespace m3 = ::whiteout::m3;
namespace wem = ::whiteout::models::wem;
using corn_dag::Form;
using corn_dag::kFrame;
using corn_dag::kFramesPerSecond;
using corn_dag::kHuge;
using corn_dag::kProbeSeed;
using corn_dag::Lanes;

constexpr f64 kDegToRad = std::numbers::pi / 180.0;
/// Below this a mid time collapses a random set onto its end (the kernels'
/// 0.996); a fitted mid time stays under it.
constexpr f64 kMidTimeCap = 0.99;
/// Warcraft III units in one unit of the simulation, which is StarCraft II's.
constexpr f64 kWc3Units = 100.0;
/// A record's pool holds what its rate births over its longest life and
/// `kPoolSlack` seconds more, and `kPoolSpare` particles beside.
constexpr f64 kPoolSlack = 4.0 / kFramesPerSecond;
constexpr u32 kPoolSpare = 2;
/// Heads that live under this many steps at 30 a second lay their trail in
/// as many clumps (the Hero Farseer's club glow, 0.06 s).
constexpr f64 kFewestTrailSteps = 3.0;
/// Rule A's τ (D§20.1): a curve off by more than this of its peak fails.
constexpr f64 kTau = 0.1;

} // namespace whiteout::flakes::corn_fit
