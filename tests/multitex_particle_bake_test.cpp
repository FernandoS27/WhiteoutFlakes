// ============================================================================
// World of Warcraft multi-texture particles baked into a sheet PRE2 plays: the
// frames walk the first map's cells the way the client interpolates them, a
// scrolling layer moves across them at its rate, the gains a texel cannot hold
// ride the vertex colour, and the crossing plays each frame for its share of
// the life. Hand-built maps, so a G0 test.
// ============================================================================

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "export/multitex_particle_bake.h"

#include <whiteout/models/cross/m2_wc3_emitters.h>
#include <whiteout/models/m2/structures/base.h>
#include <whiteout/models/wem/document.h>
#include <whiteout/models/wem/model.h>
#include <whiteout/textures/texture.h>

#include <array>
#include <cmath>
#include <span>
#include <vector>

using namespace whiteout::flakes;
using ::whiteout::Vector2f;
using ::whiteout::Vector3f;
namespace tx = ::whiteout::textures;
namespace wem = ::whiteout::models::wem;
namespace m2 = ::whiteout::m2;

namespace {

using Rgba8 = std::array<u8, 4>;

u32 Bit(m2::ParticleFlag flag) {
    return static_cast<u32>(flag);
}

tx::Texture Solid(u32 side, Rgba8 color) {
    tx::Texture t = tx::Texture::create2D(tx::PixelFormat::RGBA8, side, side);
    const std::span<u8> px = t.mipData(0);
    for (std::size_t at = 0; at < px.size(); at += 4) {
        for (int c = 0; c < 4; ++c) {
            px[at + c] = color[c];
        }
    }
    return t;
}

/// A 2x2 sheet of @p side-texel cells, cell k (row-major) filled with @p cells[k].
tx::Texture Sheet(u32 side, const std::array<Rgba8, 4>& cells) {
    tx::Texture t = tx::Texture::create2D(tx::PixelFormat::RGBA8, side * 2, side * 2);
    const std::span<u8> px = t.mipData(0);
    for (u32 y = 0; y < side * 2; ++y) {
        for (u32 x = 0; x < side * 2; ++x) {
            const Rgba8& color = cells[(y / side) * 2 + x / side];
            for (int c = 0; c < 4; ++c) {
                px[(y * side * 2 + x) * 4 + c] = color[c];
            }
        }
    }
    return t;
}

Rgba8 TexelOf(const tx::Texture& t, u32 x, u32 y) {
    const std::span<const u8> px = t.mipData(0);
    const std::size_t at = (static_cast<std::size_t>(y) * t.width() + x) * 4;
    return {px[at], px[at + 1], px[at + 2], px[at + 3]};
}

/// The middle texel of frame @p frame.
Rgba8 FrameCentre(const MultiTexParticleSheet& sheet, u32 frame) {
    const u32 x = (frame % sheet.columns) * sheet.frameWidth + sheet.frameWidth / 2;
    const u32 y = (frame / sheet.columns) * sheet.frameHeight + sheet.frameHeight / 2;
    return TexelOf(sheet.pixels, x, y);
}

/// Three colours, Mod4, an alpha blend, a head, alive one second; the middle
/// segment a quarter in.
wem::M2ParticleEmitterPayload Emitter() {
    wem::M2ParticleEmitterPayload m;
    m.flags = Bit(m2::ParticleFlag::MultiTexture) | Bit(m2::ParticleFlag::MultitexUse3Colors) |
              Bit(m2::ParticleFlag::MultitexUseModx4) | Bit(m2::ParticleFlag::HeadStyle);
    m.blend = 2;
    m.texture = 0;
    m.texture2 = 1;
    m.texture3 = 2;
    m.rows = 2;
    m.columns = 2;
    m.lifespan = 1.0f;
    m.alphaTimes = {0.0f, 0.25f, 1.0f};
    m.alphas = {0.0f, 1.0f, 0.0f};
    m.texture2Scale = 1.0f;
    m.texture3Scale = 1.0f;
    return m;
}

constexpr Rgba8 kRed{255, 0, 0, 255};
constexpr Rgba8 kGreen{0, 255, 0, 255};
constexpr Rgba8 kBlue{0, 0, 255, 255};
constexpr Rgba8 kWhite{255, 255, 255, 255};

} // namespace

TEST_CASE("a multi-texture particle's frames walk its sheet as the client interpolates it",
          "[convert][particle]") {
    // Cells 0 to 3 across the life. The client interpolates a cell track and
    // rounds to nearest (`InterpolateTrackU16`'s cvtss2si); holding each key
    // would show cell 0 for the whole life, truncating would reach 3 only at
    // death.
    const tx::Texture sheet = Sheet(8, {kRed, kGreen, kBlue, kWhite});
    const tx::Texture white = Solid(16, kWhite);
    wem::M2ParticleEmitterPayload m = Emitter();
    m.headCellTimes = {0.0f, 1.0f};
    m.headCells = {0, 3};

    std::string whyNot;
    const std::optional<MultiTexParticleSheet> baked =
        BakeMultiTexParticle(m, {&sheet, &white, &white}, {}, whyNot);
    REQUIRE(baked);
    CHECK(whyNot.empty());
    // Still layers: a frame for each cell the life visits (0 to 3), one before
    // the middle and three after it.
    REQUIRE(baked->frames == 4u);
    CHECK_FALSE(baked->tailRun);
    CHECK(baked->rows * baked->columns == 4u);
    REQUIRE(baked->frameStarts.size() == 4u);
    CHECK(baked->frameStarts[0] == 0.0f);
    // Exactly the crossing's middle time, so no frame straddles its segments.
    CHECK(baked->frameStarts[1] == ::whiteout::models::cross::M2EmitterMiddleTime(m));
    CHECK(baked->frameStarts[2] == Catch::Approx(0.5f));
    // Sampled at 0.125, 0.375, 0.625 and 0.875 of the life: 3t is 0.375,
    // 1.125, 1.875 and 2.625, which round to cells 0, 1, 2, 3 (truncated they
    // were 0, 1, 1, 2).
    CHECK(FrameCentre(*baked, 0) == kRed);
    CHECK(FrameCentre(*baked, 1) == kGreen);
    CHECK(FrameCentre(*baked, 2) == kBlue);
    CHECK(FrameCentre(*baked, 3) == kWhite);
}

TEST_CASE("a multi-texture particle's scrolling layer moves across its frames at its rate",
          "[convert][particle]") {
    // One bright column scrolling a quarter tile a second over a white sheet.
    const tx::Texture base = Solid(16, kWhite);
    tx::Texture stripe = Solid(64, {0, 0, 0, 255});
    {
        const std::span<u8> px = stripe.mipData(0);
        for (u32 y = 0; y < 64; ++y) {
            for (u32 x = 30; x < 34; ++x) {
                for (int c = 0; c < 3; ++c) {
                    px[(y * 64 + x) * 4 + c] = 255;
                }
            }
        }
    }
    const tx::Texture white = Solid(16, kWhite);
    wem::M2ParticleEmitterPayload m = Emitter();
    m.rows = 1;
    m.columns = 1;
    m.texture2ScrollMid = {0.25f, 0.0f};

    std::string whyNot;
    const std::optional<MultiTexParticleSheet> baked =
        BakeMultiTexParticle(m, {&base, &stripe, &white}, {}, whyNot);
    REQUIRE(baked);
    // A second at 12 frames a second, the nearest power of two.
    REQUIRE(baked->frames == 16u);
    REQUIRE(baked->frameWidth == 64u);

    // Where the stripe sits in a frame's middle row.
    const auto column = [&](u32 frame) {
        const u32 x0 = (frame % baked->columns) * baked->frameWidth;
        const u32 y = (frame / baked->columns) * baked->frameHeight + baked->frameHeight / 2;
        f64 sx = 0.0;
        f64 sy = 0.0;
        for (u32 x = 0; x < baked->frameWidth; ++x) {
            const f64 w = TexelOf(baked->pixels, x0 + x, y)[0];
            const f64 angle = 2.0 * 3.14159265358979 * (x + 0.5) / baked->frameWidth;
            sx += w * std::cos(angle);
            sy += w * std::sin(angle);
        }
        return std::atan2(sy, sx) / (2.0 * 3.14159265358979) * baked->frameWidth;
    };
    // The texel the stripe samples is `origin + rate * age + corner`, so it
    // shows at a corner that falls back as the particle ages: 0.25 of the quad
    // over the 15/16 of the life between the first frame's middle and the last.
    f64 shift = column(15) - column(0);
    shift -= std::round(shift / baked->frameWidth) * baked->frameWidth;
    CHECK(shift == Catch::Approx(-0.25 * 15.0 / 16.0 * 64.0).margin(1.0));
}

TEST_CASE("a multi-texture particle's gains ride its vertex colour where the curve has room",
          "[convert][particle]") {
    // A mid-grey through two white layers: three colours make it 4 x 0.5 = 2,
    // Mod4 its alpha 4. The colour curve is 0.4 and the alpha peaks at 0.3, so
    // the curves take the gains and the texels hold what is left.
    const tx::Texture grey = Solid(16, {128, 128, 128, 255});
    const tx::Texture white = Solid(16, kWhite);
    wem::M2ParticleEmitterPayload m = Emitter();
    m.rows = 1;
    m.columns = 1;
    m.colorTimes = {0.0f};
    m.colors = {Vector3f{0.4f, 0.4f, 0.4f}};
    m.alphas = {0.0f, 0.3f, 0.0f};

    std::string whyNot;
    const std::optional<MultiTexParticleSheet> baked =
        BakeMultiTexParticle(m, {&grey, &white, &white}, {}, whyNot);
    REQUIRE(baked);
    CHECK(baked->frames == 1u); // nothing moves
    CHECK(baked->colorScale == Catch::Approx(4.0f * 128.0f / 255.0f).margin(0.01f));
    CHECK(baked->alphaScale == Catch::Approx(1.0f / 0.3f).margin(0.01f));
    CHECK(FrameCentre(*baked, 0)[0] == 255);

    wem::M2ParticleEmitterPayload played = m;
    PlayMultiTexSheet(played, *baked, 7);
    // The product is kept: 0.4 x 2.008 of colour, and 0.3 x 4 of alpha as far
    // as one holds it.
    CHECK(played.colors[0].x == Catch::Approx(0.4f * 4.0f * 128.0f / 255.0f).margin(0.01f));
    CHECK(played.alphas[1] == Catch::Approx(1.0f));
    CHECK(played.texture == 7u);
    CHECK(played.texture2 == wem::kInvalidIndex);
    CHECK((played.flags & Bit(m2::ParticleFlag::MultiTexture)) == 0u);
    CHECK((played.flags & Bit(m2::ParticleFlag::Unlit)) != 0u);
    CHECK(played.headCells == std::vector<u32>{0, 0});
}

TEST_CASE("a multi-texture particle's mips average its gains before they clamp",
          "[convert][particle]") {
    // One opaque texel through two white layers, Mod4: alpha 4 there. The
    // client filters each map and multiplies after, so a far particle shows
    // that texel's 4 spread over its neighbours (a mean of 1); a chain rebuilt
    // from the clamped texels would show a quarter of it.
    tx::Texture spot = Solid(16, {0, 0, 0, 0});
    {
        const std::span<u8> px = spot.mipData(0);
        for (int c = 0; c < 4; ++c) {
            px[(4 * 16 + 4) * 4 + c] = 255;
        }
    }
    const tx::Texture white = Solid(16, kWhite);
    wem::M2ParticleEmitterPayload m = Emitter();
    m.rows = 1;
    m.columns = 1;

    std::string whyNot;
    const std::optional<MultiTexParticleSheet> baked =
        BakeMultiTexParticle(m, {&spot, &white, &white}, {}, whyNot);
    REQUIRE(baked);
    REQUIRE(baked->frameWidth == 16u);
    REQUIRE(baked->pixels.mipCount() > 1);
    const std::span<const u8> level1 = baked->pixels.mipData(1);
    const std::size_t at = (2 * static_cast<std::size_t>(baked->pixels.width() / 2) + 2) * 4;
    CHECK(level1[at + 3] == 255);
    CHECK(level1[at] == 255);
}

TEST_CASE("a multi-texture particle's tail with cells of its own gets a run of its own",
          "[convert][particle]") {
    const tx::Texture sheet = Sheet(8, {kRed, kGreen, kBlue, kWhite});
    const tx::Texture white = Solid(16, kWhite);
    wem::M2ParticleEmitterPayload m = Emitter();
    m.flags |= Bit(m2::ParticleFlag::TailStyle);
    m.headCellTimes = {0.0f, 1.0f};
    m.headCells = {0, 3};
    m.tailCellTimes = {0.0f};
    m.tailCells = {2};

    std::string whyNot;
    const std::optional<MultiTexParticleSheet> baked =
        BakeMultiTexParticle(m, {&sheet, &white, &white}, {}, whyNot);
    REQUIRE(baked);
    REQUIRE(baked->tailRun);
    REQUIRE(baked->frames == 4u);
    CHECK(baked->rows * baked->columns == 8u);
    for (u32 f = 4; f < 8; ++f) {
        CHECK(FrameCentre(*baked, f) == kBlue);
    }
    wem::M2ParticleEmitterPayload played = m;
    PlayMultiTexSheet(played, *baked, 3);
    // Each frame a flat step, because the client rounds between keys.
    CHECK(played.headCells == std::vector<u32>{0, 0, 1, 1, 2, 2, 3, 3});
    CHECK(played.tailCells == std::vector<u32>{4, 4, 5, 5, 6, 6, 7, 7});
    CHECK(played.tailCellTimes == played.headCellTimes);
    for (u32 f = 0; f < 4; ++f) {
        const f32 start = played.headCellTimes[2 * f];
        const f32 end = played.headCellTimes[2 * f + 1];
        for (const f32 t : {start, 0.5f * (start + end), end}) {
            CHECK(::whiteout::models::cross::M2CellAt(played.headCellTimes, played.headCells, t) ==
                  static_cast<i32>(f));
        }
    }
}

TEST_CASE("the crossing plays each baked multi-texture frame for its share of the life",
          "[convert][particle]") {
    // Four frames split two and two about a middle at half the life: PRE2's
    // life run is frames 0-1 and its decay run 2-3, each frame a quarter.
    const tx::Texture sheet = Sheet(8, {kRed, kGreen, kBlue, kWhite});
    const tx::Texture white = Solid(16, kWhite);
    wem::M2ParticleEmitterPayload m = Emitter();
    m.alphaTimes = {0.0f, 0.5f, 1.0f};
    m.headCellTimes = {0.0f, 1.0f};
    m.headCells = {0, 4}; // cells 0-3 evenly

    std::string whyNot;
    const std::optional<MultiTexParticleSheet> baked =
        BakeMultiTexParticle(m, {&sheet, &white, &white}, {}, whyNot);
    REQUIRE(baked);
    REQUIRE(baked->frames == 4u);

    wem::Document document;
    document.declare(wem::ProfileId::Wow);
    document.textures.resize(4);
    wem::Model& model = document.models.emplace_back();
    wem::Node node;
    node.name = "fx";
    node.kind = wem::NodeKind::M2ParticleEmitter;
    node.resetPayloadForKind();
    wem::M2ParticleEmitterPayload played = m;
    PlayMultiTexSheet(played, *baked, 3);
    node.payload = played;
    model.nodes.add(std::move(node));

    const ::whiteout::models::cross::M2EmitterReport report =
        ::whiteout::models::cross::CrossM2Emitters(document);
    REQUIRE(report.particles == 1u);
    const auto& p = std::get<wem::Wc3ParticleEmitter2Payload>(model.nodes.nodes[0].payload);
    CHECK(p.texture == 3u);
    CHECK(p.rows * p.columns == 4u);
    CHECK(p.time == 0.5f);
    CHECK(p.headLife.start == 0u);
    CHECK(p.headLife.end == 1u);
    CHECK(p.headDecay.start == 2u);
    CHECK(p.headDecay.end == 3u);
    CHECK(p.unshaded);
    for (const wem::Diagnostic& d : report.diagnostics.all()) {
        CHECK(d.message.find("multi-texture") == std::string::npos);
    }
}
