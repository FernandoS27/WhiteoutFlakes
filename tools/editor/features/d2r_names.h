#pragma once

// What the interface calls Diablo II Resurrected's stances and item colours,
// which its files have codes for alone.

#include "whiteout/flakes/types.h"

#include <string>

namespace whiteout::flakes {

/// Of a weapon class (`1hs`); the code itself where there is no word for it.
const char* D2rStanceName(const std::string& code);
/// Of one of the twenty-one, by models::d2r::itemColourCodes.
const char* D2rColourName(i32 colour);

} // namespace whiteout::flakes
