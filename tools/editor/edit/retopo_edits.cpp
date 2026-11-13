#include "edit/retopo_edits.h"

#include "edit/edit_session.h"
#include "edit/element_selection.h"

#include <algorithm>
#include <chrono>
#include <cmath>

namespace whiteout::flakes::edit {

namespace {

u32 TrianglesOf(const wem::Mesh& mesh) {
    u32 count = 0;
    for (const u32 valence : mesh.faceSet().faceValence)
        count += valence >= 3 ? valence - 2 : 0;
    return count;
}

} // namespace

u32 RetopoTriangles(const wem::Model& model, const std::vector<u32>& meshes) {
    u32 count = 0;
    for (const u32 m : meshes)
        if (m < model.meshes.size())
            count += TrianglesOf(model.meshes[m]);
    return count;
}

u32 RetopoTarget(const ElementTools& tools, u32 triangles) {
    return tools.retopoQuads > 0 ? tools.retopoQuads : std::max<u32>(1, triangles / 2);
}

RetopoJob PrepareRetopo(const wem::Model& model, const std::vector<u32>& meshes, const ElementTools& tools,
                        retopo::QuantizeSolver solver) {
    RetopoJob job;
    job.solver = std::move(solver);
    const u32 triangles = RetopoTriangles(model, meshes);
    if (triangles == 0)
        return job;
    const f64 target = RetopoTarget(tools, triangles);
    for (const u32 m : meshes) {
        if (m >= model.meshes.size())
            continue;
        const u32 own = TrianglesOf(model.meshes[m]);
        if (own == 0)
            continue;
        retopo::RetopoOptions options;
        // Each mesh its share by triangles, so a dense body and a low-poly
        // prop keep their density relative to each other.
        options.targetQuads = std::max<u32>(1, static_cast<u32>(std::lround(target * own / triangles)));
        options.method = tools.retopoLayout ? retopo::RetopoMethod::Layout : retopo::RetopoMethod::Field;
        options.adaptivity = std::clamp(tools.retopoAdaptivity, 0.0f, 1.0f);
        options.features.sharp = tools.retopoSharp;
        options.features.uvSeamSets = tools.retopoSeams ? 0xFFu : 0u;
        options.collapseArcs = tools.retopoCollapse;
        job.meshes.push_back(m);
        job.sources.push_back(model.meshes[m]);
        job.options.push_back(options);
    }
    return job;
}

void SolveRetopo(RetopoJob& job, const retopo::RetopoControl& control) {
    const auto started = std::chrono::steady_clock::now();
    const u32 count = static_cast<u32>(job.meshes.size());
    job.results.clear();
    for (u32 i = 0; i < count; ++i) {
        if (control.stopped()) {
            job.cancelled = true;
            break;
        }
        // One mesh's steps as its share of the whole bar.
        retopo::RetopoControl one;
        one.cancelled = control.cancelled;
        if (control.progress) {
            one.progress = [&control, i, count](u32 done, u32 total) {
                constexpr u32 kSteps = 1000;
                const u32 within = total > 0 ? static_cast<u32>(static_cast<u64>(done) * kSteps / total) : 0;
                control.progress(i * kSteps + within, count * kSteps);
            };
        }
        job.results.push_back(retopo::Retopologize(job.sources[i], job.options[i], job.solver, one));
        if (job.results.back().report.failure == retopo::RetopoReport::Failure::Cancelled) {
            job.cancelled = true;
            break;
        }
    }
    job.seconds = std::chrono::duration<f64>(std::chrono::steady_clock::now() - started).count();
}

MeshGeometryEdit FinishRetopo(EditSession& session, const RetopoJob& job) {
    session.Settle();
    MeshGeometryEdit edit;
    edit.level = session.Level();
    edit.selectionBefore = session.ElementPicks();
    edit.selectionAfter = edit.selectionBefore;
    wem::Model& model = session.Document().models[session.ModelIndex()];
    for (std::size_t i = 0; i < job.results.size() && i < job.meshes.size(); ++i) {
        const retopo::RetopoResult& result = job.results[i];
        const u32 m = job.meshes[i];
        if (!result.report.ok() || !result.mesh.hasConnectivity() || m >= model.meshes.size())
            continue;
        std::shared_ptr<const wem::Mesh> before = session.CaptureMesh(m);
        model.meshes[m] = result.mesh;
        edit.changes.push_back({m, std::move(before), std::make_shared<const wem::Mesh>(model.meshes[m])});
        if (m < edit.selectionAfter.meshes.size())
            edit.selectionAfter.meshes[m] = {};
        if (edit.selectionAfter.primaryMesh == m) {
            edit.selectionAfter.primaryMesh = wem::kInvalidIndex;
            edit.selectionAfter.primaryElement = wem::kInvalidIndex;
        }
    }
    return edit;
}

RetopoSummary SummarizeRetopo(const RetopoJob& job) {
    RetopoSummary summary;
    for (const retopo::RetopoResult& result : job.results) {
        const retopo::RetopoReport& report = result.report;
        if (!report.ok()) {
            if (summary.failed++ == 0)
                summary.failure = report.failure;
            continue;
        }
        ++summary.meshes;
        summary.quads += report.quads;
        summary.otherFaces += report.otherFaces;
        summary.irregular += report.irregularVertices;
        summary.piecesKept += report.piecesKept;
        summary.piecesBroken += report.piecesFailed;
        summary.fellBack += report.piecesFellBack;
        summary.floor += report.minimumQuads;
    }
    return summary;
}

} // namespace whiteout::flakes::edit
