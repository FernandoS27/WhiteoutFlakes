#include "edit/edit_units.h"

#include <whiteout/models/wem/document.h>
#include <whiteout/models/wem/profile.h>

namespace whiteout::flakes::edit {

f32 EditSize(const ::whiteout::models::wem::Document& document, f32 wc3Size) {
    const f32 scale = ::whiteout::models::wem::Profile(document.defaultProfile).sceneScale;
    return scale > 0.0f ? wc3Size / scale : wc3Size;
}

} // namespace whiteout::flakes::edit
