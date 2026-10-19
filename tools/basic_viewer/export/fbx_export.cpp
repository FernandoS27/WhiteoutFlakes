// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026 Fernando Sahmkow

#include "fbx_export.h"
#include "interchange_export.h"

#include "texture_io.h"

#include "io/wem/wem_import.h"
#include "whiteout/flakes/util/path_utf8.h"

#include <whiteout/models/fbx/fbx.h>
#include <whiteout/models/wem/fbx_converter.h>

#include <optional>
#include <string>
#include <string_view>

namespace whiteout::flakes {

namespace {

namespace wem = ::whiteout::models::wem;
namespace fbx = ::whiteout::models::fbx;

/// A clip name as a file name: whatever a file system refuses becomes `_`.
std::string FileSafe(std::string name) {
    for (char& c : name) {
        if (static_cast<unsigned char>(c) < 0x20 || std::string_view("<>:\"/\\|?*").find(c) != std::string_view::npos)
            c = '_';
    }
    return name.empty() ? std::string("clip") : name;
}

} // namespace

FbxExportReport ExportModelAsFbx(const FbxExportRequest& request) {
    FbxExportReport report;
    const ExportSubject& subject = request.subject;
    const FbxExportOptions& options = request.options;

    InterchangeStaging staging;
    staging.textures = options.textures;
    staging.bakePhysics = options.bakePhysics;
    staging.clothDetail = options.clothDetail;
    staging.bakeRuns = options.bakeRuns;
    staging.clips = options.clips;
    staging.teamColor = request.teamColor;
    staging.units = options.units;
    StagedInterchange staged = StageInterchangeExport(subject, staging, report);
    if (!staged.document)
        return report;
    report.profile = staged.profile;

    // One pass per file: every clip in one, or one clip each.
    std::vector<std::optional<u32>> passes;
    if (options.splitClips) {
        for (u32 c = 0; c < staged.document->clips.size(); ++c) {
            if (staged.document->clips[c].model == 0)
                passes.push_back(c);
        }
    }
    if (passes.empty())
        passes.push_back(std::nullopt);

    const std::filesystem::path folder = subject.outPath.parent_path();
    const std::string stem = io::PathToUtf8(subject.outPath.stem());
    const wem::FbxConverter converter;
    const io::ExportProgress& progress = io::ProgressOr(subject.progress);
    bool imagesWritten = false;
    for (const std::optional<u32>& clip : passes) {
        if (progress.Cancelled()) {
            report.error = "the export was cancelled";
            return report;
        }
        wem::FbxWriteOptions write;
        write.axes = options.axes;
        write.version = options.version;
        write.frameRate = options.frameRate;
        write.onlyClip = clip;
        write.triangulate = options.triangulate;
        write.unitScaleFactor = wem::CentimetresPer(options.units);
        wem::Result<wem::FbxExport> converted = converter.toFbx(*staged.document, report.profile, write);
        report.diagnostics.append(converted.diagnostics);
        if (!converted.ok()) {
            report.error = "the FBX conversion refused; see the diagnostics";
            return report;
        }
        wem::FbxExport exported = converted.take();

        if (options.textures && options.embedMedia) {
            for (const wem::InterchangeImage& image : exported.images) {
                const EncodedTexture png = EncodeInterchangeImage(staged, subject.provider, image);
                if (!png) {
                    report.diagnostics.warn(wem::DiagCode::TextureUnresolved,
                                            "texture '" + image.name + "' was not embedded: " + png.problem);
                    ++report.textures.failed;
                    continue;
                }
                wem::EmbedFbxMedia(exported.file, image.name, png.bytes);
                ++report.textures.exported;
            }
        } else if (options.textures && !imagesWritten) {
            // Every split file names the same images; they are written once.
            WriteInterchangeImages(staged, subject.provider, exported.images, folder, report.textures,
                                   report.diagnostics, subject.progress);
            imagesWritten = true;
        }
        progress.Begin(io::ExportStage::Writing, static_cast<u32>(passes.size()));
        progress.Step(static_cast<u32>(report.files.size()));

        const std::filesystem::path out =
            clip ? folder / io::FsPathFromUtf8(stem + "_" + FileSafe(staged.document->clips[*clip].name) + ".fbx")
                 : subject.outPath;
        if (!WriteFileCreatingDirs(out, fbx::WriteBinary(exported.file))) {
            report.error = "could not write " + io::PathToUtf8(out);
            return report;
        }
        report.files.push_back(out);
    }
    report.ok = true;
    return report;
}

} // namespace whiteout::flakes
