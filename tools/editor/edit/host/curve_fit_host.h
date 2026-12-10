#pragma once

// Fit Curves' side of the Workshop's preview (curve_fit_host.cpp), which
// workshop_host.cpp's two per-tool switches call.

#include "whiteout/flakes/types.h"

namespace whiteout::models::wem {
struct Document;
}

namespace whiteout::flakes {

struct WorkshopState;

namespace edit {
class EditSession;
}

/// The preview the tool wants built: the workshop's serial while its run is
/// for the buffer as it stands and *Fitted* is shown, else 0.
u32 WantedCurveFitPreview(const WorkshopState& ws, const edit::EditSession& session);

/// The run's clips over @p staged, a copy of the buffer at the run's revision.
void StageCurveFitPreview(const WorkshopState& ws, ::whiteout::models::wem::Document& staged);

} // namespace whiteout::flakes
