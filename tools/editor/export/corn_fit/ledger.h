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

    /// Says @p what, noted @p note, in place of the last line this layer noted
    /// @p was (and returns what that said): a later stage that wins back what
    /// an earlier one said was lost.
    std::string Restate(Note was, std::string what, Note note = Note::Other) const {
        for (auto line = lines_->rbegin(); line != lines_->rend(); ++line)
            if (line->layer == layer_ && line->note == was) {
                std::string said = std::move(line->what);
                line->what = std::move(what);
                line->note = note;
                return said;
            }
        (*this)(std::move(what), note);
        return {};
    }

private:
    std::vector<LedgerLine>* lines_;
    std::string layer_;
};

} // namespace whiteout::flakes::corn_fit
