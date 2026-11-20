#pragma once

// What a layer is fitted as (CORN_FIT_REDESIGN.md §4.5). The stages ask the
// role where the three differ, and never which one it is.

#include "effect_draft.h"

namespace whiteout::flakes::corn_fit {

struct LayerDraft;

class LayerRole {
public:
    virtual ~LayerRole() = default;

    /// It is fitted on its own enabled renderers; otherwise on one that reads
    /// nothing (`EffectDraft::carrierLook`).
    virtual bool DrawsItsOwn() const {
        return true;
    }
    /// Its ribbon renderers are fitted too, as the strips they lay (D§13).
    virtual bool LaysStrips() const {
        return false;
    }
    /// The bake may take it whole (D§12.4).
    virtual bool Bakes() const {
        return false;
    }
    /// What the role asks of the reading, after what the layer's parents ask
    /// (`LayerDraft::classify`).
    virtual void ReadAs(LayerDraft&) const {}
    /// An immortal layer may be kept alive as a pool (D§12.4).
    virtual bool Persists() const {
        return true;
    }
    /// It is born of its heads alone, which lay it (the trail link), not of
    /// a spawner or of baked parents.
    virtual bool LaidByItsHeads() const {
        return false;
    }
    /// Its records may be drawn more than once, each a share of an added
    /// colour (P4.4): a trail is laid a record a billboard.
    virtual bool Repeats() const {
        return false;
    }
};

/// The role @p role names.
const LayerRole& RoleOf(Role role);

} // namespace whiteout::flakes::corn_fit
