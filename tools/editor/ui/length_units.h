#pragma once

// ============================================================================
// The length units the interchange dialogs name (FBX_OBJ_DESIGN §16).
// ============================================================================

#include <whiteout/models/wem/interchange.h>

namespace whiteout::flakes::ui {

/// The catalog key of @p unit's name.
inline const char* LengthUnitKey(::whiteout::models::wem::LengthUnit unit) {
    using ::whiteout::models::wem::LengthUnit;
    switch (unit) {
    case LengthUnit::Millimetre:
        return "units.mm";
    case LengthUnit::Centimetre:
        return "units.cm";
    case LengthUnit::Metre:
        return "units.m";
    case LengthUnit::Inch:
        return "units.in";
    case LengthUnit::Foot:
        return "units.ft";
    }
    return "units.cm";
}

} // namespace whiteout::flakes::ui
