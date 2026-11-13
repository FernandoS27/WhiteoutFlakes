// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026 Fernando Sahmkow

#include "obj_export.h"
#include "interchange_export.h"

#include "texture_io.h"

#include "io/wem/wem_import.h"
#include "whiteout/flakes/util/path_utf8.h"

#include <whiteout/models/obj/writer.h>
#include <whiteout/models/wem/obj_converter.h>

#include <algorithm>
#include <span>
#include <string>

namespace whiteout::flakes {

namespace {

namespace wem = ::whiteout::models::wem;
namespace obj = ::whiteout::models::obj;

bool WriteText(const std::filesystem::path& path, const std::string& text) {
    return WriteFileCreatingDirs(path, std::span<const u8>(
                                           reinterpret_cast<const u8*>(text.data()), text.size()));
}

} // namespace

ObjExportReport ExportModelAsObj(const ObjExportRequest& request) {
    ObjExportReport report;
    const ExportSubject& subject = request.subject;
    const ObjExportOptions& options = request.options;

    InterchangeStaging staging;
    staging.textures = options.textures;
    staging.units = options.units;
    staging.bakePhysics = options.bakePhysics;
    staging.bakeRuns = options.bakeRuns;
    staging.teamColor = request.teamColor;
    StagedInterchange staged = StageInterchangeExport(subject, staging, report);
    if (!staged.document)
        return report;
    report.profile = staged.profile;

    const std::string stem = io::PathToUtf8(subject.outPath.stem());
    wem::ObjWriteOptions write;
    write.axes = options.axes;
    write.triangulate = options.triangulate;
    write.pbrExtension = options.pbrExtension;
    if (options.pose) {
        const std::vector<wem::Clip>& clips = staged.document->clips;
        const auto found = std::find_if(clips.begin(), clips.end(), [&](const wem::Clip& clip) {
            return clip.model == 0 && clip.name == options.pose->clip;
        });
        if (found != clips.end()) {
            write.pose = wem::PoseAt{static_cast<u32>(found - clips.begin()),
                                     options.pose->seconds};
        } else {
            report.diagnostics.warn(wem::DiagCode::ClipTargetMissing,
                                    "no clip named '" + options.pose->clip +
                                        "' to pose at; exported at the bind pose");
        }
    }
    write.materialLibrary = stem + ".mtl";

    const wem::ObjConverter converter;
    wem::Result<wem::ObjExport> converted = converter.toObj(*staged.document, report.profile, write);
    report.diagnostics.append(converted.diagnostics);
    if (!converted.ok()) {
        report.error = "the OBJ conversion refused; see the diagnostics";
        return report;
    }
    const wem::ObjExport exported = converted.take();

    io::ProgressOr(subject.progress).Begin(io::ExportStage::Writing);
    const std::string header = "Exported by WhiteoutFlakes+ from '" + staged.document->name + "'";
    const std::filesystem::path folder = subject.outPath.parent_path();
    const std::filesystem::path mtlPath = folder / io::FsPathFromUtf8(write.materialLibrary);
    if (!WriteText(subject.outPath, obj::Writer::ToText(exported.asset, header))) {
        report.error = "could not write " + io::PathToUtf8(subject.outPath);
        return report;
    }
    if (!WriteText(mtlPath, obj::Writer::MaterialsToText(exported.materials, header))) {
        report.error = "could not write " + io::PathToUtf8(mtlPath);
        return report;
    }
    if (options.textures)
        WriteInterchangeImages(staged, subject.provider, exported.images, folder, report.textures,
                               report.diagnostics, subject.progress);

    report.ok = true;
    return report;
}

} // namespace whiteout::flakes
