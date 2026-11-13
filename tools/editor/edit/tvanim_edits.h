#pragma once

// Remove's and Convert to Keys' entries (EDIT_MODE_TVANIM_DESIGN.md §3.2,
// §3.4): the two edits of the TVAnim Editor that change the material with its
// keys. Apart from tvanim.h, so that whoever holds a subject or a gesture does
// not carry the material's edits with it (scripts/include-budget.txt).

#include "edit/material_edits.h"
#include "edit/tvanim.h"

#include <vector>

namespace whiteout::flakes::edit {

/// Convert to Keys' three entries (§3.4), in the order they were made: the
/// loop it made, when the model had none of that length; the keys; and the
/// material with its rate zeroed.
struct TvConvertEdits {
    ClipAddEdit loop;
    AnimEdit keys;
    MaterialValueEdit material;
    bool empty() const {
        return loop.empty() && keys.empty() && material.empty();
    }
};

/// Remove's entries (§3.2): each of the feature's channels to None, then the
/// feature erased.
struct TvRemoveEdits {
    std::vector<AnimEdit> tracks;
    MaterialValueEdit material;
    bool empty() const {
        return tracks.empty() && material.empty();
    }
};
TvRemoveEdits RemoveTextureAnimation(wem::Document& document, u32 model, const TvSubject& subject);

} // namespace whiteout::flakes::edit
