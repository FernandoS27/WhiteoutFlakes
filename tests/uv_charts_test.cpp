// G-U5: charting by shape and the occlusion unwrap (EDIT_MODE_UV_DESIGN.md §5.4,
// §9.2; EDIT_MODE_UV_PLAN.md §10).
//
// The fixture half holds xatlas to the walls it is given: a box charts into its
// six sides, a mark and a section border are never crossed, and two runs agree.
// The corpus half runs the button on every HD model that ships a full second
// set and reads the overlap and coverage the design promised.

#include "export/uv_charts.h"

#include <whiteout/models/mdx/parser.h>
#include <whiteout/models/wem/converters.h>
#include <whiteout/models/wem/geometry/modelling.h>
#include <whiteout/models/wem/geometry/primitives.h>
#include <whiteout/models/wem/geometry/uv/islands.h>
#include <whiteout/models/wem/geometry/uv/seams.h>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string>
#include <vector>

using namespace whiteout;
using namespace whiteout::flakes;
namespace wem = ::whiteout::models::wem;
namespace geom = ::whiteout::models::wem::geom;
namespace uv = ::whiteout::models::wem::geom::uv;

namespace {

/// An `n` by `n` sheet of quads in the xy plane, with connectivity, and the
/// faces from column `split` on in section 1 when @p twoSections.
wem::Mesh Sheet(u32 n, bool twoSections, u32 split) {
    geom::FaceSet faces;
    faces.vertexCount = (n + 1) * (n + 1);
    const auto at = [n](u32 x, u32 y) { return x * (n + 1) + y; };
    std::vector<u32> sections;
    for (u32 x = 0; x < n; ++x) {
        for (u32 y = 0; y < n; ++y) {
            faces.addFace(std::vector<u32>{at(x, y), at(x + 1, y), at(x + 1, y + 1), at(x, y + 1)});
            sections.push_back(twoSections && x >= split ? 1u : 0u);
        }
    }
    wem::Mesh mesh;
    mesh.setFaceSet(faces);
    const std::span<Vector3f> positions = mesh.attributes.getOrCreate<Vector3f>(
        geom::names::kPosition, geom::Domain::Vertex, geom::AttrType::F32x3);
    for (u32 x = 0; x <= n; ++x) {
        for (u32 y = 0; y <= n; ++y) {
            positions[at(x, y)] = Vector3f{static_cast<f32>(x), static_cast<f32>(y), 0.0f};
        }
    }
    REQUIRE(mesh.ensureConnectivity().ok());
    const std::span<u32> faceSections = mesh.faceSections();
    std::copy(sections.begin(), sections.end(), faceSections.begin());
    mesh.sections.emplace_back();
    if (twoSections) {
        mesh.sections.emplace_back();
    }
    mesh.recomputeBounds();
    return mesh;
}

std::vector<geom::FaceId> Every(const wem::Mesh& mesh) {
    std::vector<geom::FaceId> faces;
    for (u32 f = 0; f < mesh.topology().faceCount(); ++f) {
        faces.push_back(geom::FaceId{f});
    }
    return faces;
}

/// The edges between column `split - 1` and column `split` of a `Sheet`.
std::vector<geom::EdgeId> ColumnBorder(const wem::Mesh& mesh, u32 n, u32 split) {
    std::vector<geom::EdgeId> out;
    const geom::Topology& topology = mesh.topology();
    for (u32 e = 0; e < topology.edgeCount(); ++e) {
        const geom::EdgeId edge{e};
        const geom::FaceId a = topology.face(geom::Topology::halfedge(edge, 0));
        const geom::FaceId b = topology.face(geom::Topology::halfedge(edge, 1));
        if (!a.valid() || !b.valid()) {
            continue;
        }
        // Faces are added column-major, `n` to a column.
        const u32 ca = a.value() / n;
        const u32 cb = b.value() / n;
        if (std::min(ca, cb) == split - 1 && std::max(ca, cb) == split) {
            out.push_back(edge);
        }
    }
    return out;
}

/// Bends a `Sheet` so that no chart can be one flat piece: column `x` climbs
/// in z as the square of its distance from the middle.
void Bend(wem::Mesh& mesh, u32 n) {
    const std::span<Vector3f> positions =
        mesh.attributes.get<Vector3f>(geom::names::kPosition, geom::Domain::Vertex);
    for (Vector3f& p : positions) {
        const f32 d = p.x - static_cast<f32>(n) * 0.5f;
        p.z = 0.25f * d * d;
    }
}

std::vector<u8> SeamBits(const wem::Mesh& mesh, u32 set) {
    const std::span<const u8> bits =
        mesh.attributes.get<const u8>(geom::names::uvSeam(set), geom::Domain::Edge);
    return std::vector<u8>(bits.begin(), bits.end());
}

} // namespace

TEST_CASE("uv charts: a box charts into its six sides", "[uv][charts]") {
    if (!ShapeChartsAvailable()) {
        WARN("built without xatlas");
        return;
    }
    wem::Mesh box = geom::MakeBox(geom::PrimitiveParams{});
    REQUIRE(box.ensureConnectivity().ok());
    // Set 1 does not exist: born zero-filled, so nothing but the shape decides.
    uv::EnsureUvSet(box, 1);
    const ChartsResult charts = ChartsFromShape(box, Every(box), 1, 2.0f);
    REQUIRE(charts.ok());
    CHECK(charts.charts == 6u);
    CHECK(uv::BuildUvIslands(box, 1).count == 6u);
}

TEST_CASE("uv charts: a mark is never crossed", "[uv][charts]") {
    if (!ShapeChartsAvailable()) {
        WARN("built without xatlas");
        return;
    }
    constexpr u32 n = 6;
    // A flat sheet is one chart: nothing about its shape asks for a cut.
    {
        wem::Mesh sheet = Sheet(n, false, 0);
        uv::EnsureUvSet(sheet, 1);
        const ChartsResult charts = ChartsFromShape(sheet, Every(sheet), 1, 2.0f);
        REQUIRE(charts.ok());
        CHECK(charts.charts == 1u);
    }
    // The same sheet with a mark down column 3 is two, and the only border
    // between them is the mark.
    wem::Mesh sheet = Sheet(n, false, 0);
    uv::EnsureUvSet(sheet, 1);
    const std::vector<geom::EdgeId> mark = ColumnBorder(sheet, n, 3);
    REQUIRE(mark.size() == n);
    uv::ApplyMarks(sheet, 1, mark, true);
    const ChartsResult charts = ChartsFromShape(sheet, Every(sheet), 1, 2.0f);
    REQUIRE(charts.ok());
    CHECK(charts.charts == 2u);
    const uv::UvIslands islands = uv::BuildUvIslands(sheet, 1);
    REQUIRE(islands.count == 2u);
    for (u32 f = 0; f < n * n; ++f) {
        CHECK(islands.islandOf(f) == islands.islandOf(f < 3 * n ? 0u : 3 * n));
    }
}

TEST_CASE("uv charts: a section border is never crossed", "[uv][charts]") {
    if (!ShapeChartsAvailable()) {
        WARN("built without xatlas");
        return;
    }
    constexpr u32 n = 6;
    wem::Mesh sheet = Sheet(n, true, 2);
    uv::EnsureUvSet(sheet, 1);
    const ChartsResult charts = ChartsFromShape(sheet, Every(sheet), 1, 2.0f);
    REQUIRE(charts.ok());
    CHECK(charts.charts == 2u);
    const uv::UvIslands islands = uv::BuildUvIslands(sheet, 1);
    for (u32 f = 0; f < n * n; ++f) {
        CHECK(islands.islandOf(f) == islands.islandOf(f < 2 * n ? 0u : 2 * n));
    }
}

TEST_CASE("uv charts: two runs give the same marks", "[uv][charts]") {
    if (!ShapeChartsAvailable()) {
        WARN("built without xatlas");
        return;
    }
    // Bent, so the charting has real choices to make and a nondeterministic one
    // would show; run a few times because a race does not lose every time.
    constexpr u32 n = 12;
    wem::Mesh first = Sheet(n, false, 0);
    Bend(first, n);
    uv::EnsureUvSet(first, 1);
    REQUIRE(ChartsFromShape(first, Every(first), 1, 0.5f).ok());
    const std::vector<u8> expected = SeamBits(first, 1);
    CHECK(std::count(expected.begin(), expected.end(), u8{1}) > 0);
    for (u32 run = 0; run < 4; ++run) {
        wem::Mesh again = Sheet(n, false, 0);
        Bend(again, n);
        uv::EnsureUvSet(again, 1);
        REQUIRE(ChartsFromShape(again, Every(again), 1, 0.5f).ok());
        CHECK(SeamBits(again, 1) == expected);
    }
}

TEST_CASE("uv charts: the occlusion unwrap of a box", "[uv][charts]") {
    if (!ShapeChartsAvailable()) {
        WARN("built without xatlas");
        return;
    }
    wem::Mesh box = geom::MakeBox(geom::PrimitiveParams{});
    REQUIRE(box.ensureConnectivity().ok());
    const OcclusionResult result = UnwrapForOcclusion(box, 1, 4, 2.0f);
    REQUIRE(result.ok());
    CHECK(result.islands == 6u);
    CHECK(result.overlap == 0.0f);
    CHECK(result.coverage > 0.3f);
    // Set 0 is not touched.
    CHECK(uv::BuildUvIslands(box, 0).count == 6u);
}

namespace {

constexpr const char* kHdRoot = "C:/Projects/WhiteoutLib/Corpus/MDL/war3.w3mod/_hd.w3mod";

std::vector<u8> ReadFile(const std::filesystem::path& path) {
    std::ifstream file(path, std::ios::binary);
    if (!file) {
        return {};
    }
    return std::vector<u8>((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
}

f32 Median(std::vector<f32> values) {
    if (values.empty()) {
        return 0.0f;
    }
    std::sort(values.begin(), values.end());
    return values[values.size() / 2];
}

} // namespace

TEST_CASE("uv charts: the occlusion unwrap over the HD corpus", "[uv][charts][corpus]") {
    if (!ShapeChartsAvailable()) {
        WARN("built without xatlas");
        return;
    }
    std::error_code error;
    if (!std::filesystem::is_directory(kHdRoot, error)) {
        WARN("no HD corpus at " << kHdRoot);
        return;
    }
    const wem::MdxConverter converter;
    u32 models = 0;
    u32 clean = 0;
    u32 covered = 0;
    std::vector<f32> coverages;
    std::vector<f32> overlaps;
    for (const auto& entry : std::filesystem::recursive_directory_iterator(kHdRoot, error)) {
        if (!entry.is_regular_file() || entry.path().extension() != ".mdx") {
            continue;
        }
        const std::vector<u8> bytes = ReadFile(entry.path());
        wem::Result<wem::Document> imported = converter.importFromBytes(std::span<const u8>(bytes));
        if (!imported.ok() || imported->models.empty()) {
            continue;
        }
        const wem::Model& model = imported->models[0];
        // A full second set: every drawn mesh of the model ships one.
        bool full = false;
        bool every = true;
        for (const wem::Mesh& mesh : model.meshes) {
            if (mesh.lodLevel != 0) {
                continue;
            }
            full = true;
            every = every && geom::UvSetCount(mesh.attributes) >= 2;
        }
        if (!full || !every) {
            continue;
        }
        ++models;
        // One model's result is its worst mesh: an occlusion map with one
        // overlapping part is a broken map.
        f32 worstOverlap = 0.0f;
        f32 leastCoverage = 1.0f;
        for (const wem::Mesh& mesh : model.meshes) {
            if (mesh.lodLevel != 0) {
                continue;
            }
            wem::Mesh copy = mesh;
            geom::PrepareForModelling(copy);
            const OcclusionResult result = UnwrapForOcclusion(copy, 1, 4, 2.0f);
            if (!result.ok()) {
                INFO(entry.path().string() << " " << mesh.name << ": " << result.whyNot);
                CHECK(result.ok());
                continue;
            }
            worstOverlap = std::max(worstOverlap, result.overlap);
            leastCoverage = std::min(leastCoverage, result.coverage);
        }
        clean += worstOverlap == 0.0f ? 1u : 0u;
        covered += leastCoverage >= 0.65f ? 1u : 0u;
        coverages.push_back(leastCoverage);
        overlaps.push_back(worstOverlap);
    }
    REQUIRE(models > 0);
    const f32 coveredShare = static_cast<f32>(covered) / static_cast<f32>(models);
    std::cout << "UV occlusion corpus: " << models << " HD models with a full second set, "
              << clean << " with no overlap, " << coveredShare * 100.0f
              << "% at >= 65% coverage; median coverage " << Median(coverages) * 100.0f
              << "% (shipped 71%), median overlap " << Median(overlaps) * 100.0f
              << "% (shipped 8%)" << std::endl;
    CHECK(clean == models);
    CHECK(coveredShare >= 0.90f);
}
