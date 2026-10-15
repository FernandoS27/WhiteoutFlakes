// The retopology with the viewer's own quantizer (EDIT_MODE_RETOPOLOGY_DESIGN.md
// §1.7, R4 and R7): libSatsuma against the library's double cover, and the
// corpus sweep that measures the pipeline on real models.
//
// The sweep is hidden (`[.retopocorpus]`) and driven by the environment:
//   RETOPO_MODELS  model paths, separated by ';'
//   RETOPO_OUT     where the OBJ and JSON files go
//   RETOPO_RATIO   input triangles per output quad: 2 keeps the density, 6 cuts it
//   RETOPO_SOLVER  "cover" for the library's own solve; libSatsuma otherwise
//   RETOPO_COLLAPSE  "0" keeps every arc (no low-budget collapse)
//   RETOPO_MESHES  mesh names, separated by ',', to run only those
//   RETOPO_SHARP, RETOPO_SEAMS  "0" drops those features
//   RETOPO_METHOD  "layout" for the patch layout; the field method otherwise
//   RETOPO_PURE    "0" leaves the field method's triangles unsplit

#include "export/retopo_quantize.h"

#include <whiteout/models/mdx/parser.h>
#include <whiteout/models/wem/converters.h>
#include <whiteout/models/wem/geometry/attributes.h>
#include <whiteout/models/wem/geometry/primitives.h>
#include <whiteout/models/wem/geometry/retopo/retopology.h>

#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <random>
#include <string>
#include <vector>

using namespace whiteout;
using namespace whiteout::flakes;
namespace wem = ::whiteout::models::wem;
namespace geom = ::whiteout::models::wem::geom;
namespace retopo = ::whiteout::models::wem::geom::retopo;
namespace fs = std::filesystem;

namespace {

/// Two rectangles side by side sharing one side, with random targets: nodes
/// 0/1 the first patch, 2/3 the second, 4 the border.
retopo::QuantizeProblem TwoPatches(std::mt19937& random) {
    std::uniform_real_distribution<f64> target(0.2, 6.0);
    retopo::QuantizeProblem problem;
    problem.nodeCount = 5;
    problem.freeNode = 4;
    auto arc = [&](u32 a, bool ha, u32 b, bool hb) {
        retopo::QuantizeArc q;
        q.nodeA = a;
        q.nodeB = b;
        q.headA = ha;
        q.headB = hb;
        q.target = target(random);
        q.weight = 1.0 / std::max(q.target, 1.0);
        q.lower = 0;
        q.zeroPenalty = 1000.0;
        problem.arcs.push_back(q);
    };
    arc(0, true, 4, true);
    arc(0, false, 4, true);
    arc(1, true, 3, false);
    arc(1, false, 4, true);
    arc(2, true, 4, true);
    arc(2, false, 4, true);
    arc(3, true, 4, true);
    return problem;
}

std::string Env(const char* name) {
#if defined(_MSC_VER)
    char* value = nullptr;
    std::size_t size = 0;
    if (_dupenv_s(&value, &size, name) != 0 || value == nullptr) {
        return {};
    }
    std::string out(value);
    std::free(value);
    return out;
#else
    const char* value = std::getenv(name);
    return value != nullptr ? value : "";
#endif
}

void WriteObj(const fs::path& path, const std::vector<const wem::Mesh*>& meshes) {
    std::ofstream out(path);
    u32 base = 1;
    for (const wem::Mesh* mesh : meshes) {
        out << "o " << mesh->name << '\n';
        const std::span<const Vector3f> positions =
            mesh->attributes.get<const Vector3f>(geom::names::kPosition, geom::Domain::Vertex);
        for (const Vector3f& p : positions) {
            out << "v " << p.x << ' ' << p.y << ' ' << p.z << '\n';
        }
        const geom::FaceSet& faces = mesh->faceSet();
        std::size_t at = 0;
        for (u32 valence : faces.faceValence) {
            out << 'f';
            for (u32 k = 0; k < valence; ++k) {
                out << ' ' << faces.cornerVertex[at + k] + base;
            }
            out << '\n';
            at += valence;
        }
        base += static_cast<u32>(positions.size());
    }
}

u32 Triangles(const wem::Mesh& mesh) {
    u32 count = 0;
    for (u32 valence : mesh.faceSet().faceValence) {
        count += valence - 2;
    }
    return count;
}

} // namespace

TEST_CASE("retopo quantizer: libSatsuma answers, and never worse than the double cover", "[retopo]") {
    if (!RetopoQuantizerAvailable()) {
        SKIP("built without libSatsuma");
    }
    const retopo::QuantizeSolver solver = MakeRetopoQuantizer();
    std::mt19937 random(7);
    for (u32 trial = 0; trial < 50; ++trial) {
        const retopo::QuantizeProblem problem = TwoPatches(random);
        const retopo::QuantizeSolution exact = solver(problem);
        const retopo::QuantizeSolution cover = retopo::SolveQuantizeDoubleCover(problem);
        REQUIRE(exact.solved);
        REQUIRE(cover.solved);
        CHECK(retopo::QuantizeFeasible(problem, exact.lengths));
        CHECK(exact.cost <= cover.cost + 1e-6);
        // Every arc at least one: the penalty is far above any target's pull.
        for (i32 length : exact.lengths) {
            CHECK(length >= 1);
        }
    }
}

TEST_CASE("retopo quantizer: libSatsuma takes the layouts' degenerate shapes", "[retopo]") {
    if (!RetopoQuantizerAvailable()) {
        SKIP("built without libSatsuma");
    }
    // Node 1 holds only tails, so both its arcs must be zero; node 0 has no
    // arc at all; arc 3 is a loop at the free node, 4 one whose ends cancel.
    // Each once threw out of libSatsuma. Arcs 2 and 5 share their length.
    retopo::QuantizeProblem problem;
    problem.nodeCount = 4;
    problem.freeNode = 3;
    auto arc = [&](u32 a, bool ha, u32 b, bool hb, f64 target) {
        retopo::QuantizeArc q;
        q.nodeA = a;
        q.nodeB = b;
        q.headA = ha;
        q.headB = hb;
        q.target = target;
        q.weight = 1.0;
        q.lower = 0;
        q.zeroPenalty = 1000.0;
        problem.arcs.push_back(q);
    };
    arc(1, false, 3, true, 1e-30);
    arc(1, false, 3, true, 2e-30);
    arc(2, true, 3, true, 3.4);
    arc(3, true, 3, true, 2.2);
    arc(2, true, 2, false, 4.6);
    arc(2, false, 3, true, 2.6);
    const retopo::QuantizeSolution exact = MakeRetopoQuantizer()(problem);
    const retopo::QuantizeSolution cover = retopo::SolveQuantizeDoubleCover(problem);
    REQUIRE(exact.solved);
    REQUIRE(cover.solved);
    CHECK(exact.lengths == std::vector<i32>{0, 0, 3, 2, 5, 3});
    CHECK(exact.cost <= cover.cost + 1e-6);
}

TEST_CASE("retopo with libSatsuma: a box comes out as quads", "[retopo]") {
    if (!RetopoQuantizerAvailable()) {
        SKIP("built without libSatsuma");
    }
    retopo::RetopoOptions options;
    options.method = retopo::RetopoMethod::Layout; // the quantizer is the layout's
    options.targetQuads = 150;
    const retopo::RetopoResult result =
        retopo::Retopologize(geom::MakeBox({}), options, MakeRetopoQuantizer());
    REQUIRE(result.report.ok());
    CHECK(result.report.otherFaces == 0);
    CHECK(result.report.quads >= 96);
    CHECK(result.report.quads <= 216);
}

TEST_CASE("retopo quantizer: one problem from a file", "[.retopoproblem]") {
    const std::string path = Env("RETOPO_PROBLEM");
    if (path.empty()) {
        SKIP("RETOPO_PROBLEM not set");
    }
    std::ifstream in(path);
    retopo::QuantizeProblem problem;
    std::size_t arcs = 0;
    in >> problem.nodeCount >> problem.freeNode >> arcs;
    for (std::size_t i = 0; i < arcs; ++i) {
        retopo::QuantizeArc arc;
        in >> arc.nodeA >> arc.nodeB >> arc.headA >> arc.headB >> arc.target >> arc.weight >> arc.lower >> arc.upper >>
            arc.zeroPenalty;
        problem.arcs.push_back(arc);
    }
    const retopo::QuantizeSolution cover = retopo::SolveQuantizeDoubleCover(problem);
    WARN("nodes " << problem.nodeCount << " arcs " << problem.arcs.size() << " cover solved " << cover.solved
                  << " cost " << cover.cost);
    const retopo::QuantizeSolution exact = MakeRetopoQuantizer()(problem);
    WARN("exact solved " << exact.solved << " cost " << exact.cost);
}

TEST_CASE("retopo corpus sweep", "[.retopocorpus]") {
    const std::string models = Env("RETOPO_MODELS");
    const std::string outDir = Env("RETOPO_OUT");
    if (models.empty() || outDir.empty()) {
        SKIP("RETOPO_MODELS and RETOPO_OUT not set");
    }
    const std::string ratioText = Env("RETOPO_RATIO");
    const f64 ratio = ratioText.empty() ? 2.0 : std::atof(ratioText.c_str());
    const bool cover = Env("RETOPO_SOLVER") == "cover";
    const retopo::QuantizeSolver exact = MakeRetopoQuantizer();
    // Each problem is written down before it is solved, so the one a solver
    // trips on is on disk afterwards.
    const std::string lastProblem = outDir + "/last_problem.txt";
    const retopo::QuantizeSolver solver =
        cover ? retopo::QuantizeSolver{} : retopo::QuantizeSolver([&](const retopo::QuantizeProblem& problem) {
            std::ofstream out(lastProblem);
            out << problem.nodeCount << ' ' << problem.freeNode << ' ' << problem.arcs.size() << '\n';
            out.precision(17);
            for (const retopo::QuantizeArc& arc : problem.arcs) {
                out << arc.nodeA << ' ' << arc.nodeB << ' ' << arc.headA << ' ' << arc.headB << ' ' << arc.target
                    << ' ' << arc.weight << ' ' << arc.lower << ' ' << arc.upper << ' ' << arc.zeroPenalty << '\n';
            }
            out.close();
            return exact(problem);
        });
    fs::create_directories(outDir);
    std::vector<std::string> paths;
    for (std::size_t start = 0; start < models.size();) {
        const std::size_t end = models.find(';', start);
        const std::string path = models.substr(start, end == std::string::npos ? std::string::npos : end - start);
        if (!path.empty()) {
            paths.push_back(path);
        }
        if (end == std::string::npos) {
            break;
        }
        start = end + 1;
    }
    const wem::MdxConverter converter;
    for (const std::string& path : paths) {
        std::ifstream file(path, std::ios::binary);
        const std::vector<u8> bytes((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
        if (bytes.empty()) {
            WARN("cannot read " << path);
            continue;
        }
        mdx::Parser parser;
        const mdx::Model source = parser.parse(std::span<const u8>(bytes.data(), bytes.size()));
        const wem::Result<wem::Document> document = converter.fromMdx(source);
        if (!document.ok() || document->models.empty()) {
            WARN("cannot convert " << path);
            continue;
        }
        const std::string name = fs::path(path).stem().string();
        std::vector<const wem::Mesh*> inputs;
        std::vector<wem::Mesh> outputs;
        std::string json = "[\n";
        u32 inputTriangles = 0;
        u32 outputQuads = 0;
        u32 outputOther = 0;
        f64 seconds = 0.0;
        for (const wem::Mesh& mesh : document->models[0].meshes) {
            if (mesh.lodLevel != 0 && mesh.lodLevel != wem::kAllLods) {
                continue;
            }
            const std::string only = Env("RETOPO_MESHES");
            if (!only.empty() && ("," + only + ",").find("," + mesh.name + ",") == std::string::npos) {
                continue;
            }
            const u32 triangles = Triangles(mesh);
            if (triangles == 0) {
                continue;
            }
            inputs.push_back(&mesh);
            inputTriangles += triangles;
            retopo::RetopoOptions options;
            options.targetQuads = std::max<u32>(1, static_cast<u32>(triangles / ratio));
            options.method =
                Env("RETOPO_METHOD") == "layout" ? retopo::RetopoMethod::Layout : retopo::RetopoMethod::Field;
            options.pureQuads = Env("RETOPO_PURE") != "0";
            options.collapseArcs = Env("RETOPO_COLLAPSE") != "0";
            options.features.sharp = Env("RETOPO_SHARP") != "0";
            if (Env("RETOPO_SEAMS") == "0") {
                options.features.uvSeamSets = 0;
            }
            const auto started = std::chrono::steady_clock::now();
            retopo::RetopoResult result = retopo::Retopologize(mesh, options, solver);
            const f64 took = std::chrono::duration<f64>(std::chrono::steady_clock::now() - started).count();
            seconds += took;
            const retopo::RetopoReport& r = result.report;
            outputQuads += r.quads;
            outputOther += r.otherFaces;
            char line[768];
            std::snprintf(line, sizeof(line),
                          " {\"mesh\": \"%s\", \"ok\": %d, \"failure\": \"%s\", \"triangles\": %u, \"target\": %u, "
                          "\"quads\": %u, \"other\": %u, \"remeshed\": %u, \"kept\": %u, \"failed\": %u, "
                          "\"by_layout\": %u, \"worst_lost\": %.4f, \"patches\": %u, "
                          "\"unfilled\": %u, \"mismatched\": %u, \"singularities\": %u, \"irregular\": %u, \"collapsed\": %u, "
                          "\"floor\": %u, \"rounds\": %u, \"seconds\": %.3f},\n",
                          mesh.name.c_str(), r.ok() ? 1 : 0, retopo::ToString(r.failure), triangles,
                          options.targetQuads, r.quads, r.otherFaces, r.piecesRemeshed, r.piecesKept, r.piecesFailed,
                          r.piecesFellBack, r.worstLost, r.patches, r.patchesUnfilled, r.patchesMismatched, r.singularities,
                          r.irregularVertices, r.arcsCollapsed, r.minimumQuads, r.validityRounds, took);
            json += line;
            for (const std::string& note : r.notes) {
                json += "  {\"note\": \"" + note + "\"},\n";
            }
            if (r.ok()) {
                outputs.push_back(std::move(result.mesh));
            }
        }
        if (json.size() > 2) {
            json.resize(json.size() - 2);
        }
        json += "\n]\n";
        const std::string suffix =
            "_r" + ratioText + (cover ? "_cover" : "") + (Env("RETOPO_COLLAPSE") == "0" ? "_keep" : "");
        WriteObj(fs::path(outDir) / (name + "_src.obj"), inputs);
        std::vector<const wem::Mesh*> outs;
        for (const wem::Mesh& mesh : outputs) {
            outs.push_back(&mesh);
        }
        WriteObj(fs::path(outDir) / (name + suffix + ".obj"), outs);
        std::ofstream(fs::path(outDir) / (name + suffix + ".json")) << json;
        WARN(name << ": " << inputTriangles << " triangles -> " << outputQuads << " quads + " << outputOther
                  << " other faces (target " << static_cast<u32>(inputTriangles / ratio) << ") in " << seconds
                  << " s");
    }
}
