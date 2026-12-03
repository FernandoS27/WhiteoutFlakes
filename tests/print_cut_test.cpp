// ============================================================================
// Cut out (PRINT_EXPORT_DESIGN.md §8): a keyed picture cuts its part along the
// threshold; a two-sided pair is cut alike on both sides, so the solid closes;
// an even blend prints solid; a picture that covers nothing leaves the part out.
// Hand-built quads and pixels, so a G0 test.
// ============================================================================

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "export/print/print_draft.h"

#include <whiteout/models/wem/geometry/print/shells.h>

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
using Catch::Approx;

namespace {

/// A 2 x 1 picture whose alpha runs from @p left to @p right across u, clamped.
tx::Texture Ramp(u8 left, u8 right) {
    tx::Texture t = tx::Texture::create2D(tx::PixelFormat::RGBA8, 2, 1, 1);
    const std::span<u8> px = t.mipData(0);
    const u8 texels[8] = {200, 200, 200, left, 200, 200, 200, right};
    std::copy(std::begin(texels), std::end(texels), px.begin());
    return t;
}

/// A print draft of one part: a 10 mm square standing in the XZ plane, u
/// along x, its picture @p picture, faced both ways on points of its own when
/// @p twoSided (a card the artist doubled).
struct Fixture {
    PrintExportRequest request;
    PrintExportReport report;
    PrintDraft draft{request, report};

    Fixture(tx::Texture picture, f32 cutAt, bool softCut, bool twoSided) {
        constexpr auto profile = wem::ProfileId::Wc3Classic;
        wem::Document document;
        document.declare(profile);
        document.defaultProfile = profile;
        wem::TextureRef ref;
        ref.path = "card.blp";
        document.textures.push_back(ref);
        wem::Model model;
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
        draft.staged.baked.baked.emplace(0, BakedTexture::BoxFiltered(std::move(picture), tx::PixelFormat::RGBA8));

        request.options.heightMm = 10.0f;
        request.options.wallMm = 1.0f;
        request.options.exactOutline = true;
        PrintPart part;
        part.materialSlot = 0;
        part.cutAt = cutAt;
        part.softCut = softCut;
        draft.parts.push_back(part);

        const Vector3f corners[4] = {{0, 0, 0}, {10, 0, 0}, {10, 0, 10}, {0, 0, 10}};
        const Vector2f uvs[4] = {{0, 0.5f}, {1, 0.5f}, {1, 0.5f}, {0, 0.5f}};
        quad(corners, uvs, false);
        if (twoSided)
            quad(corners, uvs, true);
    }

    void quad(const Vector3f (&corners)[4], const Vector2f (&uvs)[4], bool back) {
        gp::Surface& s = draft.surface;
        const u32 base = static_cast<u32>(s.points.size());
        s.points.insert(s.points.end(), std::begin(corners), std::end(corners));
        const std::array<u32, 3> faces[2] = {{0, 1, 2}, {0, 2, 3}};
        for (std::array<u32, 3> f : faces) {
            if (back)
                std::swap(f[1], f[2]);
            s.triangles.push_back({base + f[0], base + f[1], base + f[2]});
            s.part.push_back(0);
            s.made.push_back(gp::Made::Source);
            for (u32 k : f) {
                s.uv[0].push_back(uvs[k]);
                s.uv[1].push_back(uvs[k]);
                s.colour.push_back({255, 255, 255, 255});
                s.normal.push_back(back ? Vector3f{0, 1, 0} : Vector3f{0, -1, 0});
            }
        }
    }

    f32 area() const {
        const gp::Surface& s = draft.surface;
        f32 total = 0.0f;
        for (u32 t = 0; t < s.triangleCount(); ++t)
            total += 0.5f * std::sqrt([&] {
                const Vector3f n = s.areaNormal(t);
                return n.x * n.x + n.y * n.y + n.z * n.z;
            }());
        return total;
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

} // namespace

TEST_CASE("A keyed card is cut along its threshold", "[print][cut]") {
    // Alpha 0 left of u = 0.25, 1 right of u = 0.75, linear between: the key
    // at 0.75 falls at u = 0.625, so 3.75 of the 10 mm stay.
    Fixture f(Ramp(0, 255), 0.75f, false, false);
    REQUIRE(CutForPrint(f.draft));
    CHECK(f.area() == Approx(37.5f).margin(0.05f));
    f32 low = 1e9f;
    for (const auto& t : f.draft.surface.triangles)
        for (u32 p : t)
            low = std::min(low, f.draft.surface.points[p].x);
    CHECK(low == Approx(6.25f).margin(0.01f));
}

TEST_CASE("A two-sided card is cut alike both ways round, and its solid closes", "[print][cut]") {
    Fixture f(Ramp(0, 255), 0.75f, false, true);
    REQUIRE(CutForPrint(f.draft));
    CHECK(f.area() == Approx(75.0f).margin(0.1f));
    gp::ShellsOptions options;
    options.wall = 1.0f;
    options.unite = false;
    const gp::ShellsResult shells = gp::MakeShells(f.draft.surface, options);
    CHECK(shells.clean.twoSidedPairs > 0);
    CHECK(OpenEdges(f.draft.surface) == 0);
}

TEST_CASE("An even blend prints solid; a picture that covers nothing leaves its part out", "[print][cut]") {
    SECTION("glass") {
        Fixture f(Ramp(77, 77), 0.5f, true, false);
        REQUIRE(CutForPrint(f.draft));
        CHECK(f.area() == Approx(100.0f).margin(0.01f));
    }
    SECTION("nothing") {
        Fixture f(Ramp(0, 40), 0.5f, true, false);
        CHECK_FALSE(CutForPrint(f.draft)); // the only part: nothing prints
    }
}
