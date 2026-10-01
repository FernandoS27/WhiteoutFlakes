#pragma once

// ============================================================================
// "Export to OBJ" — the model on screen as Wavefront OBJ + MTL + PNG textures.
//
// Through WEM like every interchange export (FBX_OBJ_DESIGN): the library
// writes the polygons and the material statements, and names every image it
// refers to; this driver resolves, decodes and writes those images beside the
// files. OBJ has no skeleton, so a skinned model goes out at its bind pose, or
// posed at a clip time when the options ask.
//
// Free of ImGui and of ViewerApp — the dialog is one caller and `--export-obj`
// is the other.
// ============================================================================

#include "export_common.h"
#include "export_options.h"

#include <whiteout/models/wem/profile.h>

namespace whiteout::flakes {

struct ObjExportRequest {
    ExportSubject subject;
    ObjExportOptions options;
    /// As `GltfExportRequest::teamColor`.
    u32 teamColor = 0x000000FFu;
};

struct ObjExportReport : ConversionReport {
    ::whiteout::models::wem::ProfileId profile = ::whiteout::models::wem::ProfileId::Count;
    TextureExportCounters textures;
};

/// Convert @p request's model to OBJ and write the `.obj`, its `.mtl` and the
/// textures beside it.
ObjExportReport ExportModelAsObj(const ObjExportRequest& request);

} // namespace whiteout::flakes
