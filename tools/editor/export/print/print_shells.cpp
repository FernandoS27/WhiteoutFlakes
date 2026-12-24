// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026 Fernando Sahmkow

// Solid, Shells (PRINT_EXPORT_DESIGN.md §9): the modelled surface made closed
// and outward, its open parts capped or thickened, then united.

#include "print_draft.h"

#include "io/wem/wem_import.h"

#include <whiteout/models/wem/geometry/print/place.h>
#include <whiteout/models/wem/geometry/print/shells.h>

namespace whiteout::flakes::print {

bool ShellsForPrint(PrintDraft& draft) {
    const PrintExportOptions& options = draft.request.options;
    if (options.solid == PrintSolid::Remesh) {
        draft.report.diagnostics.warn(wem::DiagCode::Unspecified,
                                      "Remesh is not built yet; the surface is kept and closed instead");
    }
    gp::ShellsOptions shells;
    shells.wall = options.wallMm;
    shells.unite = options.unite;
    shells.rules.resize(draft.parts.size(), gp::OpenRule::Auto);
    for (u32 i = 0; i < draft.parts.size(); ++i) {
        switch (draft.parts[i].rule) {
        case PrintOpenRule::Fill:
            shells.rules[i] = gp::OpenRule::Fill;
            break;
        case PrintOpenRule::Thicken:
            shells.rules[i] = gp::OpenRule::Thicken;
            break;
        default:
            break;
        }
    }

    if (options.base != PrintBase::None) {
        gp::BaseOptions base;
        base.shape = options.base == PrintBase::Round ? gp::BaseShape::Round : gp::BaseShape::Square;
        draft.report.base = gp::AddBase(draft.surface, base);
    }
    const io::ExportProgress& progress = io::ProgressOr(draft.request.subject.progress);
    gp::UniteWatch watch;
    bool counted = false;
    watch.progress = [&](u32 done, u32 total) {
        if (!counted)
            progress.Begin(io::ExportStage::UnitingParts, total);
        counted = true;
        progress.Step(done);
    };
    watch.cancelled = [&] { return progress.Cancelled(); };
    shells.watch = &watch;
    if (shells.unite)
        progress.Begin(io::ExportStage::UnitingParts);
    draft.report.shells = gp::MakeShells(draft.surface, shells);
    const gp::ShellsResult& result = draft.report.shells;
    if (result.unite.cancelled) {
        draft.report.error = "the export was cancelled";
        return false;
    }
    for (u32 part : result.open.openParts)
        if (part < draft.report.parts.size())
            draft.report.parts[part].open = true;
    for (u32 part : result.clean.emptied)
        if (part < draft.report.parts.size())
            draft.report.parts[part].emptied = true;
    for (u32 part : result.clean.twoSided)
        if (part < draft.report.parts.size())
            draft.report.parts[part].twoSided = true;
    if (result.unite.ran && !result.unite.ok) {
        std::string why = result.unite.refusal != nullptr
                              ? std::string("the kernel refused (") + result.unite.refusal + ")"
                              : std::to_string(result.unite.openEdges) + " edge(s) came back open";
        if (result.unite.failedFaces != 0)
            why += ", " + std::to_string(result.unite.failedFaces) + " face(s) failed to cut";
        // The edges the first try left open are no longer in the body it kept.
        const bool faults = result.unite.refusal != nullptr || result.unite.failedFaces != 0;
        if (result.unite.merged > 1)
            draft.report.diagnostics.warn(wem::DiagCode::Unspecified,
                                          "the union took " + std::to_string(result.unite.merged) + " of " +
                                              std::to_string(result.unite.inputs) + " shells; " +
                                              std::to_string(result.unite.keptApart) +
                                              " would have opened an edge and overlap as modelled" +
                                              (faults ? " (" + why + ")" : std::string()));
        else
            draft.report.diagnostics.warn(wem::DiagCode::Unspecified,
                                          "the union of " + std::to_string(result.unite.inputs) +
                                              " shells was not used: " + why + "; the shells overlap as modelled");
    }
    if (draft.surface.triangles.empty()) {
        draft.report.error = "nothing was left once the surface was cleaned";
        return false;
    }
    return true;
}

} // namespace whiteout::flakes::print
