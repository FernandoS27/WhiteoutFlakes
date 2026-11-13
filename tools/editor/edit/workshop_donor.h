#pragma once

// ============================================================================
// The Workshop's donor: another model read off disk into a document, for its
// skeleton and its animations. Never drawn and never edited.
//
// Every format goes the way the viewer's own open takes it — a `.wem` or glTF
// parsed as a document, anything else through the device-free adapter the
// renderer draws it with and `io::ExportModelToWem` — off disk or out of a
// storage — so a donor carries what
// an Edit Mode entry of the same file would: a World of Warcraft model's
// `.skin` and `.anim` siblings, a Diablo III actor's animation set.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/document.h>

#include <filesystem>
#include <memory>
#include <string>

namespace whiteout::flakes::io {
class IContentProvider;
} // namespace whiteout::flakes::io

namespace whiteout::flakes::renderer::profiles::sc2_heroes {
class Sc2ModelCatalog;
}

namespace whiteout::flakes::edit {

namespace wem = ::whiteout::models::wem;

struct DonorModel {
    std::shared_ptr<const wem::Document> document;
    /// The model of @ref document the animations are taken from: the first with nodes.
    u32 model = 0;
    std::string name;
    /// A localisation key when the read failed, and the converter's own line.
    const char* refusal = nullptr;
    std::string detail;

    bool ok() const {
        return document != nullptr;
    }
};

/// @p file read as a donor. @p provider reads what a model names beside
/// itself (a `.skin`, a Diablo III appearance). Without @p needNodes a model
/// with no node is read too: the Scene Merger takes a plain mesh. @p rig is the
/// rig of the model it is read for: a donor of the other convention is
/// restated as that one (EDIT_MODE_SC2_PROFILE_PLAN.md S3.3).
DonorModel LoadDonorModel(const std::filesystem::path& file, io::IContentProvider* provider,
                          bool needNodes = true, wem::RigConvention rig = wem::RigConvention::PivotRelative);

/// @p archivePath read out of the storage @p provider browses (the Storage
/// Explorer's), and its siblings through the same storage. Pump thread only,
/// as every provider read. An `.m3` is read as the game of the install it came
/// out of, as a model entering the editor is (EDIT_MODE_SC2_PROFILE_PLAN.md P8),
/// with the animation files @p catalog names for it attached first.
DonorModel LoadStorageDonor(const std::string& archivePath, io::IContentProvider& provider,
                            bool needNodes = true, wem::RigConvention rig = wem::RigConvention::PivotRelative,
                            renderer::profiles::sc2_heroes::Sc2ModelCatalog* catalog = nullptr);

/// A copy of @p document — an open tab's edit buffer, unsaved edits and all —
/// read as a donor named @p name, exactly as a file of it would be.
DonorModel DonorFromDocument(const wem::Document& document, std::string name, bool needNodes = true,
                             wem::RigConvention rig = wem::RigConvention::PivotRelative);

/// @p donor's textures that resolve beside @p donorFile and not beside the
/// model being edited (@p hostFile), named again so they resolve from there:
/// relative to it where a relative path reaches, else absolute. A path neither
/// folder holds (a storage's) is left alone.
void RebaseDonorTextures(wem::Document& donor, const std::filesystem::path& donorFile,
                         const std::filesystem::path& hostFile);

} // namespace whiteout::flakes::edit
