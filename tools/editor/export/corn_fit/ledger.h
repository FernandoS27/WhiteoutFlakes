#pragma once

#include "../corn_fit.h"

#include <string>
#include <utility>
#include <vector>

namespace whiteout::flakes::corn_fit {

/// One layer's ledger lines, each added after the last: what a stage says the
/// layer lost, or why it does not cross. Called as the function it replaces.
class Ledger {
public:
    Ledger(std::vector<LedgerLine>& lines, std::string layer)
        : lines_(&lines), layer_(std::move(layer)) {}

    void operator()(std::string what, Note note = Note::Other) const {
        lines_->push_back({layer_, std::move(what), note});
    }

private:
    std::vector<LedgerLine>* lines_;
    std::string layer_;
};

} // namespace whiteout::flakes::corn_fit
