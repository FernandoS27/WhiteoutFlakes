#include "edit/reference_edit.h"

#include <whiteout/models/wem/reflect_bytes.h>

namespace whiteout::flakes::edit {

bool ReferenceEdit::empty() const {
    return wem::SameReflected(before, after);
}

void Undo(wem::Document& document, const ReferenceEdit& edit, u32) {
    document.references = edit.before;
}

void Redo(wem::Document& document, const ReferenceEdit& edit, u32) {
    document.references = edit.after;
}

} // namespace whiteout::flakes::edit
