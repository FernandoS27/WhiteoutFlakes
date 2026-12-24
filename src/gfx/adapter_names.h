#pragma once

// Graphics cards by the names a settings page lists: the second of one name is
// "Name (2)". The list and the pick each walk the adapters in the driver's
// order through one of these, so a name means the same card to both, and a name
// saved without a number means the first.

#include "whiteout/flakes/types.h"

#include <map>
#include <string>

namespace whiteout::flakes::gfx {

class AdapterNames {
public:
    std::string Next(const std::string& name) {
        const u32 nth = ++seen_[name];
        return nth == 1 ? name : name + " (" + std::to_string(nth) + ")";
    }

private:
    std::map<std::string, u32> seen_;
};

} // namespace whiteout::flakes::gfx
