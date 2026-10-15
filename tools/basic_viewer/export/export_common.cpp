// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026 Fernando Sahmkow

#include "export_common.h"

#include "io/wem/wem_export.h"
#include "whiteout/flakes/util/path_utf8.h"

#include <exception>
#include <system_error>

namespace whiteout::flakes {

TextureExportCounters& TextureExportCounters::operator+=(const TextureExportCounters& other) {
    exported += other.exported;
    skipped += other.skipped;
    failed += other.failed;
    unused += other.unused;
    inWar3Mod += other.inWar3Mod;
    inGame += other.inGame;
    return *this;
}

std::optional<::whiteout::models::wem::KeyReduceOptions> ExportKeyReduction(std::optional<f32> percent) {
    if (!percent || !(*percent > 0.0f))
        return std::nullopt;
    ::whiteout::models::wem::KeyReduceOptions options;
    options.heightShare = *percent * 0.01f;
    return options;
}

std::string WriteModelFile(const std::filesystem::path& path,
                           const std::function<void(const std::string& utf8Path)>& write) {
    std::error_code dirError;
    std::filesystem::create_directories(path.parent_path(), dirError);
    try {
        write(io::PathToUtf8(path));
    } catch (const std::exception& e) {
        return std::string("could not write the model: ") + e.what();
    }
    if (!std::filesystem::exists(path)) {
        return "could not write the model to " + io::PathToUtf8(path);
    }
    return {};
}

std::optional<::whiteout::models::wem::Document> ConvertThroughWem(
    const ExportSubject& subject, const io::WemExportOptions& options, ConversionReport& report) {
    // Copied: the export edits its document (bakes, derives) and the held one
    // is the edit buffer or the tab's.
    if (subject.document != nullptr) {
        report.formatId = "wem";
        return *subject.document;
    }
    io::WemExportOptions converting = options;
    if (!converting.m3Profile)
        converting.m3Profile = subject.m3Profile;
    io::WemExportResult exported = io::ExportModelToWem(*subject.source, subject.provider, converting);
    report.diagnostics.append(exported.diagnostics);
    if (!exported.ok()) {
        report.error = exported.error;
        return std::nullopt;
    }
    report.formatId = exported.formatId;
    // Moved, not copied: the result is ours, and a document is every mesh and
    // track the model has.
    return std::move(exported.document);
}

} // namespace whiteout::flakes
