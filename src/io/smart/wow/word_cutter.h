#pragma once

// Cuts words written as one, `viciouswarfox`, into those a part knows.

#include "whiteout/flakes/types.h"

#include <functional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace whiteout::flakes::io::wow::smart {

class WordCutter {
public:
    /// What it costs to take a piece for one word: little for a known one.
    using Cost = std::function<double(std::string_view)>;
    /// @param longest No word is longer.
    WordCutter(Cost cost, usize longest) : cost_(std::move(cost)), longest_(longest) {}

    /// @brief The cheapest cut of @p run. Of two as cheap, the one with the longer
    ///        last word. The result stays valid.
    const std::vector<std::string>& Cut(std::string_view run) const;

private:
    Cost cost_;
    usize longest_ = 0;
    mutable std::unordered_map<std::string, std::vector<std::string>> cut_;
};

/// @brief `sword_2h_ashbringer02` as `sword`, `2`, `h`, `ashbringer`, `02`.
std::vector<std::string_view> RunsOf(std::string_view stem);

/// @brief @p text in small letters, without what is no letter or digit.
std::string Squeezed(std::string_view text);

} // namespace whiteout::flakes::io::wow::smart
