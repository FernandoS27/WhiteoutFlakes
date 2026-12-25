#pragma once

#include <cstddef>
#include <functional>

namespace whiteout::cornflakes {

/// Calls work(i) for every i below @p count and returns when all are done: in any
/// order, and on several threads if the host likes. An empty one stands for one
/// after the other.
using Spread = std::function<void(std::size_t count, const std::function<void(std::size_t)>& work)>;

}
