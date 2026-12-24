// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026 Fernando Sahmkow

#include "print_export.h"
#include "io/wem/wem_import.h"
#include "print_draft.h"

#include <cstdio>
#include <iterator>

namespace whiteout::flakes {

namespace {

/// The share of the area under the minimum wall that makes a process's line say so.
constexpr f32 kThinShareThatMatters = 0.01f;

struct StageRow {
    const char* name;
    print::PrintStage run;
    bool writes; ///< Skipped when the request writes nothing.
};

// The order is load-bearing (§4): Size before Cut out and the solid, since
// walls are millimetres; Place snaps to the file's grid before Check, so what
// is checked is what is written.
constexpr StageRow kStages[] = {
    {"gather", print::GatherForPrint, false},  {"pose", print::PoseForPrint, false},
    {"size", print::SizeForPrint, false},      {"cut", print::CutForPrint, false},
    {"solid", print::ShellsForPrint, false},
    {"place", print::PlaceForPrint, false},    {"check", print::CheckForPrint, false},
    {"deliver", print::DeliverForPrint, true}, {"write", print::WriteForPrint, true},
};

std::string Format(const char* format, double a, double b = 0.0) {
    char text[96];
    std::snprintf(text, sizeof(text), format, a, b);
    return text;
}

} // namespace

PrintServesLine ServesOf(const ::whiteout::models::wem::geom::print::PrintReport& check,
                         const PrintExportOptions& options) {
    namespace gp = ::whiteout::models::wem::geom::print;
    const bool closed = check.level != gp::PrintLevel::Broken;
    // A sliver under the wall is noted on its own line; it fails no process.
    const bool wall = check.thinShare < kThinShareThatMatters;
    PrintServesLine line;
    line.filament = !closed ? PrintServes::NotClosed : wall ? PrintServes::Ok : PrintServes::ThinWalls;
    line.powder = !closed                    ? PrintServes::NotClosed
                  : check.loosePieces != 0   ? PrintServes::LoosePieces
                  : check.level == gp::PrintLevel::OneSkin ? PrintServes::Ok
                                                           : PrintServes::OkBetterOneSkin;
    line.colour = options.colour == PrintDelivery::None ? PrintServes::NoColour
                  : options.wallMm < 2.0f               ? PrintServes::ThinForColour
                  : closed                              ? PrintServes::Ok
                                                        : PrintServes::NotClosed;
    return line;
}

PrintExportReport ExportModelForPrint(const PrintExportRequest& request) {
    PrintExportReport report;
    print::PrintDraft draft{request, report};
    for (const StageRow& stage : kStages) {
        if (stage.writes && !request.write)
            continue;
        if (io::ProgressOr(request.subject.progress).Cancelled()) {
            report.error = "the export was cancelled";
            return report;
        }
        if (!stage.run(draft)) {
            if (report.error.empty())
                report.error = std::string("the print export stopped at its ") + stage.name + " stage";
            return report;
        }
        if (request.partsOnly && stage.run == print::PoseForPrint)
            break;
    }
    report.ok = true;
    return report;
}

std::vector<std::string> DescribePrintLevel(const PrintExportReport& report, const PrintExportOptions& options) {
    namespace gp = ::whiteout::models::wem::geom::print;
    const gp::PrintReport& check = report.check;
    std::string level = "Level   ";
    switch (check.level) {
    case gp::PrintLevel::Broken:
        level += "not closed: " + Format("%.0f open edge(s), %.0f edge(s) shared by more than two faces",
                                         check.openEdges, check.nonManifoldEdges);
        if (check.inwardShells != 0)
            level += Format(", %.0f shell(s) inside out", check.inwardShells);
        break;
    case gp::PrintLevel::Closed:
        level += "closed";
        if (check.crossingBetween == 0)
            level += Format(", one skin but for %.0f fold(s) at joints", check.crossingWithin);
        else
            level += Format(", shells crossing (%.0f face pairs), %.0f fold(s) at joints", check.crossingBetween,
                            check.crossingWithin);
        if (options.solid == PrintSolid::Shells)
            level += "   (Remesh gives one skin)";
        break;
    case gp::PrintLevel::OneSkin:
        level += "one skin";
        break;
    }
    const PrintServesLine said = ServesOf(check, options);
    const auto word = [&](const char* process, PrintServes serves) {
        switch (serves) {
        case PrintServes::Ok:
            return std::string(process) + " ok   ";
        case PrintServes::OkBetterOneSkin:
            return std::string(process) + " ok (one skin is better)   ";
        case PrintServes::NotClosed:
            return std::string(process) + ": not closed   ";
        case PrintServes::ThinWalls:
            return std::string(process) + ": thin walls   ";
        case PrintServes::LoosePieces:
            return std::string(process) + Format(": %.0f loose piece(s)   ", check.loosePieces);
        case PrintServes::NoColour:
            return std::string(process) + ": no colour delivered";
        case PrintServes::ThinForColour:
            return std::string(process) + Format(": walls set to %.1f mm, under 2 mm", options.wallMm);
        }
        return std::string();
    };
    std::string serves = "Serves  " + word("filament", said.filament) + word("resin", said.filament) +
                         word("powder", said.powder) + word("full colour", said.colour);
    while (!serves.empty() && serves.back() == ' ')
        serves.pop_back();
    std::vector<std::string> lines{level, serves};
    if (check.thinShare >= 0.001f)
        lines.push_back(Format("Walls   %.1f %% of the area under the minimum, the thinnest %.2f mm",
                               check.thinShare * 100.0, check.thinnest));
    else if (check.thinShare > 0.0f)
        lines.push_back(Format("Walls   under 0.1 %% of the area under the minimum, the thinnest %.2f mm",
                               check.thinnest));
    if (check.cavities != 0)
        lines.push_back(Format("Voids   %.0f enclosed void(s) inside the solid", check.cavities));
    return lines;
}

} // namespace whiteout::flakes
