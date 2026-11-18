#pragma once

// Where a layer's births come from (CORN_FIT_REDESIGN.md §4.5): one of three
// ways `PlanBirths` reads them, chosen by what the layer is fitted as and
// what spawns it.

#include "layer_draft.h"

namespace whiteout::flakes::corn_fit {

class BirthSource {
public:
    virtual ~BirthSource() = default;

    /// The births, into `LayerDraft::births`; what is lost on the way goes to
    /// the ledger. A layer whose `spawn` is not steady after it does not
    /// cross.
    virtual void Read(LayerDraft& d) const = 0;
    /// What the node's keyed multiplier reaches of them (D§14.3), where it is
    /// not what `FitOptions::gated` alone says.
    virtual void ReadGated(LayerDraft&) const {}
    /// How they were read, for the ledger.
    virtual void Describe(LayerDraft&) const {}
};

/// The source of @p d's births: a trail's link for a trail child, its baked
/// parents' kicks where it rides any, its spawner's otherwise.
const BirthSource& BirthSourceOf(const LayerDraft& d);

} // namespace whiteout::flakes::corn_fit
