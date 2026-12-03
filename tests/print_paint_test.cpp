// ============================================================================
// The vertex-colour and filament deliveries (PRINT_EXPORT_DESIGN.md §11): the
// faces split where the colour varies and the solid stays closed; a few
// filaments found from the model's colours, or the user's own taken as given;
// a face with no area mended before the mesh build would open a hole for it.
// A hand-built cube and a 2 x 1 picture, so a G0 test.
// ============================================================================

#include <catch2/catch_test_macros.hpp>

#include "export/print/print_draft.h"

#include <array>
#include <cmath>
#include <map>
#include <string>
#include <vector>

using namespace whiteout::flakes;
using namespace whiteout::flakes::print;
using ::whiteout::Vector2f;
using ::whiteout::Vector3f;
namespace wem = ::whiteout::models::wem;
namespace gp = ::whiteout::models::wem::geom::print;
namespace tx = ::whiteout::textures;

namespace {

/// Red at u = 0.25, blue at u = 0.75, linear between.
tx::Texture RedToBlue() {
    tx::Texture t = tx::Texture::create2D(tx::PixelFormat::RGBA8, 2, 1, 1);
    const std::span<u8> px = t.mipData(0);
    const u8 texels[8] = {255, 0, 0, 255, 0, 0, 255, 255};
    std::copy(std::begin(texels), std::end(texels), px.begin());
    return t;
}

/// A print draft of one part: a closed 10 mm cube, red at x = 0 running to
/// blue at x = 10.
struct Fixture {
    PrintExportRequest request;
    PrintExportReport report;
    PrintDraft draft{request, report};

    Fixture() {
        constexpr auto profile = wem::ProfileId::Wc3Classic;
        wem::Document document;
        document.declare(profile);
        document.defaultProfile = profile;
        document.name = "cube";
        wem::TextureRef ref;
        ref.path = "ramp.blp";
        document.textures.push_back(ref);
        wem::Model model;
        model.name = "cube";
        model.addSlot("m");
        wem::ProfileMaterialSet set;
        set.profile = profile;
        set.looks.looks.push_back(wem::Look{});
        set.resizeBindings(1);
        set.slotBindings[0].byLook[0] = 0;
        wem::Material material;
        material.InitCommon().setKind(wem::MaterialKind::Composite);
        wem::TextureInput in;
        in.texture = 0;
        in.wrapU = wem::WrapMode::Clamp;
        in.wrapV = wem::WrapMode::Clamp;
        material.MutableCommon().composite()->layers.push_back({in, wem::SurfaceChannel::Color, wem::CompositeOp::Set});
        set.materials.push_back(std::move(material));
        model.profileSets.push_back(std::move(set));
        document.models.push_back(std::move(model));
        draft.staged.document = std::move(document);
        draft.staged.profile = profile;
        draft.staged.baked.baked.emplace(0, BakedTexture::BoxFiltered(RedToBlue(), tx::PixelFormat::RGBA8));

        request.options.heightMm = 10.0f;
        request.options.wallMm = 1.0f;
        PrintPart part;
        part.materialSlot = 0;
        draft.parts.push_back(part);

        gp::Surface& s = draft.surface;
        s.points = {{0, 0, 0}, {10, 0, 0}, {10, 10, 0}, {0, 10, 0}, {0, 0, 10}, {10, 0, 10}, {10, 10, 10}, {0, 10, 10}};
        const std::array<u32, 3> faces[12] = {{0, 2, 1}, {0, 3, 2}, {4, 5, 6}, {4, 6, 7}, {0, 1, 5}, {0, 5, 4},
                                              {3, 7, 6}, {3, 6, 2}, {0, 4, 7}, {0, 7, 3}, {1, 2, 6}, {1, 6, 5}};
        for (const auto& f : faces)
            face(f);
    }

    void face(const std::array<u32, 3>& f) {
        gp::Surface& s = draft.surface;
        s.triangles.push_back(f);
        s.part.push_back(0);
        s.made.push_back(gp::Made::Source);
        for (u32 p : f) {
            s.uv[0].push_back({0.25f + 0.05f * s.points[p].x, 0.5f});
            s.colour.push_back({255, 255, 255, 255});
        }
    }
};

/// Edges used other than twice: none on a closed solid.
u32 OpenEdges(const gp::Surface& s) {
    std::map<std::pair<u32, u32>, u32> uses;
    for (const auto& t : s.triangles)
        for (u32 k = 0; k < 3; ++k)
            ++uses[{std::min(t[k], t[(k + 1) % 3]), std::max(t[k], t[(k + 1) % 3])}];
    u32 open = 0;
    for (const auto& [edge, count] : uses)
        open += count != 2 ? 1u : 0u;
    return open;
}

f32 CentreX(const gp::Surface& s, u32 t) {
    return (s.points[s.triangles[t][0]].x + s.points[s.triangles[t][1]].x + s.points[s.triangles[t][2]].x) / 3.0f;
}

} // namespace

TEST_CASE("Vertex colours split the faces where the colour runs, and the solid stays closed", "[print][paint]") {
    Fixture f;
    f.request.options.colourDetailMm = 1.0f;
    gp::Surface& s = f.draft.surface;
    PaintCorners(f.draft, s);
    CHECK(s.triangleCount() > 12);
    CHECK(OpenEdges(s) == 0);
    REQUIRE(s.colour.size() == static_cast<std::size_t>(s.triangleCount()) * 3);
    for (u32 t = 0; t < s.triangleCount(); ++t) {
        const f32 x0 = s.points[s.triangles[t][0]].x;
        const bool sideFace = x0 == s.points[s.triangles[t][1]].x && x0 == s.points[s.triangles[t][2]].x;
        for (u32 k = 0; k < 3; ++k) {
            const Vector3f& p = s.points[s.triangles[t][k]];
            if (!sideFace) {
                const Vector3f& q = s.points[s.triangles[t][(k + 1) % 3]];
                const Vector3f d = q - p;
                CHECK(std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z) <= 1.0f + 1e-4f);
            }
            const std::array<u8, 4>& c = s.colour[t * 3 + k];
            if (p.x == 0.0f)
                CHECK((c[0] > 240 && c[2] < 15));
            if (p.x == 10.0f)
                CHECK((c[2] > 240 && c[0] < 15));
        }
    }
}

TEST_CASE("Two filaments are the model's red and blue, each face the nearer", "[print][paint]") {
    Fixture f;
    f.request.options.filaments = 2;
    gp::Surface& s = f.draft.surface;
    std::vector<u32> filamentOf;
    PaintFilaments(f.draft, s, filamentOf);
    CHECK(OpenEdges(s) == 0);
    REQUIRE(filamentOf.size() == s.triangleCount());
    REQUIRE(f.draft.filaments.size() == 2);
    const u32 red = f.draft.filaments[0][0] > f.draft.filaments[1][0] ? 0u : 1u;
    CHECK(f.draft.filaments[red][0] > f.draft.filaments[red][2]);
    CHECK(f.draft.filaments[1 - red][2] > f.draft.filaments[1 - red][0]);
    for (u32 t = 0; t < s.triangleCount(); ++t) {
        if (CentreX(s, t) < 2.5f)
            CHECK(filamentOf[t] == red);
        if (CentreX(s, t) > 7.5f)
            CHECK(filamentOf[t] == 1 - red);
    }
}

TEST_CASE("The user's own filaments are taken as given; a word that is no colour is warned of", "[print][paint]") {
    Fixture f;
    f.request.options.filamentColours = {"#FF0000", "#00ff00", "#0000FF", "teal"};
    std::vector<u32> filamentOf;
    PaintFilaments(f.draft, f.draft.surface, filamentOf);
    REQUIRE(f.draft.filaments.size() == 3);
    CHECK(f.draft.filaments[0] == std::array<u8, 4>{255, 0, 0, 255});
    CHECK(f.draft.filaments[1] == std::array<u8, 4>{0, 255, 0, 255});
    CHECK(f.draft.filaments[2] == std::array<u8, 4>{0, 0, 255, 255});
    CHECK(f.report.diagnostics.bySeverity(wem::Severity::Warning).size() == 1);
    for (u32 t = 0; t < f.draft.surface.triangleCount(); ++t)
        CHECK(filamentOf[t] != 1); // no face of the cube is green
}

TEST_CASE("A face with no area is mended before the mesh build drops it as a hole", "[print][paint]") {
    // The top's front edge carries a point at its middle: the top is fanned
    // from it, and a face of no area between it and the front closes the
    // solid, as a union leaves at a crossing.
    Fixture f;
    gp::Surface& s = f.draft.surface;
    std::vector<u8> keep(s.triangleCount(), 1);
    keep[2] = keep[3] = 0; // the top
    s.keepTriangles(keep);
    s.points.push_back({5, 0, 10});
    for (const std::array<u32, 3>& top : {std::array<u32, 3>{4, 8, 7}, {8, 6, 7}, {8, 5, 6}, {4, 5, 8}})
        f.face(top);
    REQUIRE(OpenEdges(s) == 0);
    f.request.options.colour = PrintDelivery::None;
    REQUIRE(DeliverForPrint(f.draft));
    const wem::Mesh& mesh = f.draft.solid->models.front().meshes.front();
    CHECK(mesh.repairLog.droppedFaces.empty());
    CHECK(f.report.check.triangles == 14);
}
