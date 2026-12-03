#pragma once

// ============================================================================
// "Export ▸ 3D Print" — the model on screen, posed, as one closed solid in
// millimetres, written as 3MF and STL (PRINT_EXPORT_DESIGN.md).
//
// A row of stages over a draft (print_draft.h), each a function in a file of
// its own. Free of ImGui and of ViewerApp: the dialog, `--export-3mf` and the
// MCP tool all call `ExportModelForPrint`; the dialog's Check tab runs it with
// nothing written.
// ============================================================================

#include "../export_common.h"
#include "../export_options.h"

#include <whiteout/models/wem/asset_key.h>
#include <whiteout/models/wem/geometry/print/check.h>
#include <whiteout/models/wem/geometry/print/shells.h>
#include <whiteout/models/wem/profile.h>

#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace whiteout::flakes {

/// A section of the focus actor's staged document.
struct PrintPartKey {
    u32 model = 0;
    u32 mesh = 0;
    u32 section = 0;
};

/// A section of the focus actor's model 0 named by its file's own numbering:
/// the `section`th of a mesh whose sections carry the native `key` = `value`
/// (a `.m2`'s skin profile, then its submesh).
struct PrintNativePart {
    std::string key;
    i64 value = 0;
    u32 section = 0;
};

/// A model hung on one of the focus actor's attachments, as on screen (§5).
struct PrintChild {
    ExportSubject subject;
    /// Its own clip and time; none for its bind pose.
    std::optional<ExportPose> pose;
    /// Its model space into the focus actor's, in each one's own game units
    /// (row vectors): where the screen draws it now.
    Matrix44f frame = Matrix44f::identity();
    u32 teamColor = 0x000000FFu;
    /// What an attachment of the focus document names when the document
    /// carries this model itself (a Diablo III spawned actor): then it is
    /// posed there, at this pose, and not hung a second time.
    ::whiteout::models::wem::AssetKey asset;
    /// False when its frame is not the print's (another pose): it prints only
    /// as the document's own.
    bool hung = true;
};

struct PrintExportRequest {
    ExportSubject subject;
    PrintExportOptions options;
    /// As `GltfExportRequest::teamColor`.
    u32 teamColor = 0x000000FFu;
    /// The profile on screen: SD or HD and the art tier for Warcraft III, the
    /// drawn profile in Edit Mode (§5). Unset, the interchange exports' pick.
    std::optional<::whiteout::models::wem::ProfileId> profile;
    /// False runs every stage but the write: the dialog's Check tab.
    bool write = true;
    /// Gather and Pose alone: the dialog's Parts tab.
    bool partsOnly = false;
    /// The parts the viewport hides (Show ▸ Geosets): left out unless picked.
    std::vector<PrintPartKey> viewHidden;
    /// The same, named the file's way where the staged document's numbering is
    /// not the drawn one's.
    std::vector<PrintNativePart> viewHiddenNative;
    /// Hidden geosets the host could not name as parts: printed, with a note.
    u32 viewHiddenUnmapped = 0;
    /// The models hung on the focus actor; actor 1 on in the parts.
    std::vector<PrintChild> children;
    /// Hung models left out, each with why: the pose is not the screen's, or
    /// one rides the parent's skeleton.
    std::vector<std::string> childrenLeftOut;
};

/// Why a section prints or not (§6).
enum class PrintPartVerdict : u8 {
    Prints,
    Light,      ///< Additive or modulating: a glow, a shaft, a blob shadow.
    Faint,      ///< Alpha under the threshold at the pose time.
    ViewHidden, ///< Hidden in the viewport.
    Picked,     ///< The user's tick, against the rule.
    PickedOff,  ///< The user's untick.
};

struct PrintPartSummary {
    u32 actor = 0; ///< As `PrintPartPick::actor`.
    u32 model = 0;
    u32 mesh = 0;
    u32 section = 0;
    std::string name;
    PrintPartVerdict verdict = PrintPartVerdict::Prints;
    bool prints = true;
    u32 triangles = 0;
    bool open = false;      ///< Some island of it was open before the solid.
    bool twoSided = false;  ///< It had faces on the same points both ways round.
    bool emptied = false;   ///< Every face had no area: a bone scaled to nothing.
};

struct PrintExportReport : ConversionReport {
    ::whiteout::models::wem::ProfileId profile = ::whiteout::models::wem::ProfileId::Count;
    /// The pose it was taken at, in words ("Attack Slam @ 0.62 s", "bind").
    std::string pose;
    std::vector<PrintPartSummary> parts;
    ::whiteout::models::wem::geom::print::ShellsResult shells;
    ::whiteout::models::wem::geom::print::PrintReport check;
    /// Width × depth × height in the file, millimetres.
    Vector3f sizeMm{0.0f, 0.0f, 0.0f};
    /// The model's size one printed millimetre stands for, in centimetres.
    f32 modelCmPerMm = 0.0f;
    bool base = false;
    /// The texture delivery's picture: texels a printed millimetre, 0 for none.
    f32 texelsPerMm = 0.0f;
    std::vector<std::filesystem::path> written;
    /// How many of `diagnostics` are the conversion's; the print's own follow.
    std::size_t conversionDiagnostics = 0;
};

/// What one process gets from the solid: a word of §12's Serves line.
enum class PrintServes : u8 {
    Ok,
    OkBetterOneSkin, ///< Powder: it prints, and one skin would print better.
    NotClosed,
    ThinWalls,
    LoosePieces,     ///< Powder: `check.loosePieces` pieces touch nothing.
    NoColour,        ///< Full colour: no colour delivered.
    ThinForColour,   ///< Full colour: the wall is set under 2 mm.
};

struct PrintServesLine {
    PrintServes filament = PrintServes::Ok; ///< Resin's too.
    PrintServes powder = PrintServes::Ok;
    PrintServes colour = PrintServes::Ok;
};

PrintServesLine ServesOf(const ::whiteout::models::wem::geom::print::PrintReport& check,
                         const PrintExportOptions& options);

/// Run the stages over @p request's model; write the files when asked.
PrintExportReport ExportModelForPrint(const PrintExportRequest& request);

/// The report's last two lines in English, for the log and the CLI:
/// "Level  closed, ..." and "Serves  filament ✓ ...". The dialog's Check tab
/// says the same in the catalog's words.
std::vector<std::string> DescribePrintLevel(const PrintExportReport& report, const PrintExportOptions& options);

} // namespace whiteout::flakes
