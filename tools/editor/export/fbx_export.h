#pragma once

// ============================================================================
// "Export to FBX" — the model on screen as Autodesk FBX, skeleton, skin and
// clips included, with its textures as PNG beside the file or inside it.
//
// Through WEM like every interchange export (FBX_OBJ_DESIGN): the library
// writes the scene and names every image it refers to; this driver resolves,
// decodes and writes those images, or embeds them. The geometry is restated at
// `Generic`'s centimetre first, the unit the file declares.
//
// Free of ImGui and of ViewerApp — the dialog is one caller and `--export-fbx`
// is the other.
// ============================================================================

#include "export_common.h"
#include "export_options.h"

#include <whiteout/models/wem/profile.h>

#include <filesystem>
#include <vector>

namespace whiteout::flakes {

struct FbxExportRequest {
    ExportSubject subject;
    FbxExportOptions options;
    /// As `GltfExportRequest::teamColor`.
    u32 teamColor = 0x000000FFu;
};

struct FbxExportReport : ConversionReport {
    ::whiteout::models::wem::ProfileId profile = ::whiteout::models::wem::ProfileId::Count;
    TextureExportCounters textures;
    /// Every `.fbx` written: one, or one per clip.
    std::vector<std::filesystem::path> files;
};

/// Convert @p request's model to FBX and write it, with its textures.
FbxExportReport ExportModelAsFbx(const FbxExportRequest& request);

} // namespace whiteout::flakes
