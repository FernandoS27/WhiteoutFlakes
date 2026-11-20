#pragma once

// The PopcornFX ledger said by loss (P5): what the export dialog's check and
// the corpus sweep (G5) list, each loss once with every layer it names.

#include <string>
#include <vector>

namespace whiteout::flakes::corn_fit {

struct CornNodeFate;

/// One loss a crossing's ledger names, and the layers it names it on.
struct CornLoss {
    /// What it is about, the line before its first colon: "colour", "motion".
    std::string topic;
    /// The line up to its reason, its numbers each a '#' (`LossOf`).
    std::string loss;
    /// The layers do not cross for it ("not carried").
    bool stops = false;
    /// Each layer it is said of, "effect: layer: the line in full".
    std::vector<std::string> layers;
};

/// The loss @p what says: the line up to its second colon (its third where an
/// operation the evaluator does not run is named), each run of digits a '#',
/// so one cause on many layers is one loss.
std::string LossOf(const std::string& what);

/// @p fates' ledger lines by loss, an effect several nodes play said once;
/// a topic with more layers first, and within it a loss with more.
std::vector<CornLoss> GroupLosses(const std::vector<CornNodeFate>& fates);

} // namespace whiteout::flakes::corn_fit
