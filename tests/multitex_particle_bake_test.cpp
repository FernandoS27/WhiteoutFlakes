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
#include "export/restated_particle_bake.h"
#include "whiteout/flakes/content_provider.h"

#include <whiteout/models/cross/m2_wc3_emitters.h>
#include <whiteout/models/m2/structures/base.h>
#include <whiteout/models/wem/document.h>
#include <whiteout/models/wem/model.h>
#include <whiteout/textures/texture.h>

#include <array>
#include <cmath>
#include <map>
#include <span>
#include <string>
#include <utility>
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

/// Textures by path, answered at once.
class Memory final : public io::IContentProvider {
public:
    using IContentProvider::Request;
    std::map<std::string, std::vector<u8>> files;

    io::RequestId Request(const ContentRef& ref, io::CompletionCallback cb) override {
        io::RequestResult result;
        const auto hit = files.find(ref.path);
        result.ok = hit != files.end();
        if (result.ok) {
            result.data = hit->second;
        }
        result.actualExt = ".tga";
        cb(std::move(result));
        return 1;
    }
    void Wait(io::RequestId) override {}
    void Cancel(io::RequestId) override {}
    void Pump() override {}
};

/// @p image as document texture @p path, a 32-bit TGA from the top.
void Serve(wem::Document& document, Memory& provider, const std::string& path,
           const tx::Texture& image) {
    const u32 side = image.width();
    std::vector<u8> tga = {0, 0, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0, u8(side), 0, u8(side), 0, 32, 0x28};
    const std::span<const u8> px = image.mipData(0);
    for (std::size_t at = 0; at < px.size(); at += 4) {
        tga.insert(tga.end(), {px[at + 2], px[at + 1], px[at], px[at + 3]});
    }
    document.textures.emplace_back().path = path;
    provider.files[path] = std::move(tga);
}

/// Black but for a white line, 4 of 64 texels wide.
tx::Texture Stripe() {
    tx::Texture stripe = Solid(64, {0, 0, 0, 255});
    const std::span<u8> px = stripe.mipData(0);
    for (u32 y = 0; y < 64; ++y) {
        for (u32 x = 30; x < 34; ++x) {
            for (int c = 0; c < 3; ++c) {
                px[(y * 64 + x) * 4 + c] = 255;
            }
        }
    }
    return stripe;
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
    CHECK(baked->colorScale.x == Catch::Approx(4.0f * 128.0f / 255.0f).margin(0.01f));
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

TEST_CASE("a multi-texture particle the clamp cuts holds its colour curve in the frames",
          "[convert][particle]") {
    // The grey is 2 before the curve, which falls from orange to a dark red:
    // the client clamps what comes after it, so the flame stays bright in red
    // and the texel that clamped before it did not.
    const tx::Texture grey = Solid(16, {128, 128, 128, 255});
    const tx::Texture white = Solid(16, kWhite);
    wem::M2ParticleEmitterPayload m = Emitter();
    m.rows = 1;
    m.columns = 1;
    m.colorTimes = {0.0f, 1.0f};
    m.colors = {Vector3f{1.0f, 0.5f, 0.1f}, Vector3f{0.5f, 0.1f, 0.0f}};
    for (const bool corn : {false, true}) {
        INFO("corn " << corn);
        MultiTexParticleBakeSettings settings;
        settings.floatCurves = settings.ownBlends = corn;
        CHECK(SheetClampMiss(m, {&grey, &white, &white}, settings) > 0.05f);
        settings.tinted = true;
        std::string whyNot;
        const std::optional<MultiTexParticleSheet> baked =
            BakeMultiTexParticle(m, {&grey, &white, &white}, settings, whyNot);
        REQUIRE(baked);
        REQUIRE(baked->frames > 4u); // the curve alone asks for them
        CHECK(baked->colorScale.x == 1.0f);
        const f32 gain = 4.0f * 128.0f / 255.0f;
        for (u32 f = 0; f < baked->frames; ++f) {
            const f32 end = f + 1 < baked->frames ? baked->frameStarts[f + 1] : 1.0f;
            const f32 t = 0.5f * (baked->frameStarts[f] + end);
            const Rgba8 texel = FrameCentre(*baked, f);
            INFO("frame " << f);
            CHECK(texel[0] ==
                  Catch::Approx(255 * std::min(gain * (1.0f - 0.5f * t), 1.0f)).margin(2));
            CHECK(texel[1] ==
                  Catch::Approx(255 * std::min(gain * (0.5f - 0.4f * t), 1.0f)).margin(2));
            CHECK(texel[2] == Catch::Approx(255 * gain * 0.1f * (1.0f - t)).margin(2));
        }
        wem::M2ParticleEmitterPayload played = m;
        PlayMultiTexSheet(played, *baked, 7);
        CHECK(played.colors.size() == 2u);
        for (const Vector3f& c : played.colors)
            CHECK((c.x == 1.0f && c.y == 1.0f && c.z == 1.0f));
    }
    // A product inside one is exact with its curve beside it.
    const tx::Texture dark = Solid(16, {60, 60, 60, 255});
    CHECK(SheetClampMiss(m, {&dark, &white, &white}, {}) == Catch::Approx(0.0f).margin(1e-4));
}

TEST_CASE("a multi-texture particle baked for PopcornFX holds variants of its layers",
          "[convert][particle]") {
    // The scrolling stripe, its rate drawn over a range: variant 0 is the PRE2
    // bake's representative texel for texel, the others other draws.
    const tx::Texture base = Solid(16, kWhite);
    tx::Texture stripe = Solid(64, {0, 0, 0, 255});
    {
        const std::span<u8> px = stripe.mipData(0);
        for (u32 y = 0; y < 64; ++y)
            for (u32 x = 30; x < 34; ++x)
                for (int c = 0; c < 3; ++c)
                    px[(y * 64 + x) * 4 + c] = 255;
    }
    const tx::Texture white = Solid(16, kWhite);
    wem::M2ParticleEmitterPayload m = Emitter();
    m.rows = 1;
    m.columns = 1;
    m.texture2ScrollMid = {0.25f, 0.0f};
    m.texture2ScrollRange = {0.1f, 0.0f};

    std::string whyNot;
    const std::optional<MultiTexParticleSheet> one =
        BakeMultiTexParticle(m, {&base, &stripe, &white}, {}, whyNot);
    MultiTexParticleBakeSettings corn;
    corn.maxVariants = 8;
    const std::optional<MultiTexParticleSheet> many =
        BakeMultiTexParticle(m, {&base, &stripe, &white}, corn, whyNot);
    REQUIRE(one);
    REQUIRE(many);
    CHECK(one->variants == 1u);
    REQUIRE(many->variants == 8u);
    REQUIRE(many->frames == one->frames);
    REQUIRE(many->frameWidth == one->frameWidth);
    CHECK(many->rows * many->columns == many->frames * 8u);

    const auto frameAt = [](const MultiTexParticleSheet& s, u32 frame, u32 x, u32 y) {
        return TexelOf(s.pixels, (frame % s.columns) * s.frameWidth + x, (frame / s.columns) * s.frameHeight + y);
    };
    u32 differing = 0;
    for (u32 f = 0; f < one->frames; ++f) {
        for (u32 y = 0; y < one->frameHeight; y += 7) {
            for (u32 x = 0; x < one->frameWidth; ++x) {
                INFO("frame " << f << " at " << x << ", " << y);
                REQUIRE(frameAt(*many, f, x, y) == frameAt(*one, f, x, y));
                differing += frameAt(*many, f + one->frames * 3, x, y) != frameAt(*one, f, x, y);
            }
        }
    }
    CHECK(differing > 0u);

    // The budget halves them until each frame keeps 32x32.
    corn.texels = static_cast<u64>(one->frames) * 2 * 32 * 32;
    const std::optional<MultiTexParticleSheet> fewer =
        BakeMultiTexParticle(m, {&base, &stripe, &white}, corn, whyNot);
    REQUIRE(fewer);
    CHECK(fewer->variants == 2u);
}

TEST_CASE("a multi-texture particle baked for PopcornFX puts its colour gain on the curve whole",
          "[convert][particle]") {
    // The grey of the gains case: the colour curve at 0.4 could only take
    // 1/0.4; a float curve takes the texels' whole 2.008, and the texels keep
    // their light. An alpha blend's alpha still stays inside one.
    const tx::Texture grey = Solid(16, {128, 128, 128, 255});
    const tx::Texture white = Solid(16, kWhite);
    wem::M2ParticleEmitterPayload m = Emitter();
    m.rows = 1;
    m.columns = 1;
    m.colorTimes = {0.0f};
    m.colors = {Vector3f{0.6f, 0.6f, 0.6f}};
    m.alphas = {0.0f, 0.3f, 0.0f};

    MultiTexParticleBakeSettings corn;
    corn.floatCurves = true;
    std::string whyNot;
    const std::optional<MultiTexParticleSheet> baked =
        BakeMultiTexParticle(m, {&grey, &white, &white}, corn, whyNot);
    REQUIRE(baked);
    CHECK(baked->colorScale.x == Catch::Approx(4.0f * 128.0f / 255.0f).margin(0.01f));
    CHECK(baked->alphaScale == Catch::Approx(1.0f / 0.3f).margin(0.01f));
    wem::M2ParticleEmitterPayload played = m;
    PlayMultiTexSheet(played, *baked, 7);
    CHECK(played.colors[0].x == Catch::Approx(0.6f * 4.0f * 128.0f / 255.0f).margin(0.01f));
    CHECK(played.alphas[1] == Catch::Approx(1.0f));
}

TEST_CASE("a multi-texture particle whose blend adds its colour whole keeps it where the alpha is faint",
          "[convert][particle]") {
    // The fire elemental's flames: bright maps that carry next to no alpha,
    // which blend 7 reads only to dim what is behind (One, InvSrcAlpha) and
    // blend 3 not at all. Orange through two white layers, x4.
    const tx::Texture flame = Solid(16, {60, 30, 0, 4});
    const tx::Texture white = Solid(16, kWhite);
    wem::M2ParticleEmitterPayload m = Emitter();
    m.rows = 1;
    m.columns = 1;
    m.colorTimes = {0.0f};
    m.colors = {Vector3f{1.0f, 1.0f, 1.0f}};
    MultiTexParticleBakeSettings corn;
    corn.floatCurves = true;
    corn.ownBlends = true;
    std::string whyNot;
    for (const u32 blend : {3u, 7u}) {
        INFO("blend " << blend);
        m.blend = blend;
        const std::optional<MultiTexParticleSheet> baked =
            BakeMultiTexParticle(m, {&flame, &white, &white}, corn, whyNot);
        REQUIRE(baked);
        CHECK(FrameCentre(*baked, 0) == Rgba8{240, 120, 0, 16});
        CHECK(baked->pixels.mipData(1)[0] == 240);
    }

    // Blend 4 weighs the colour by the alpha: hue and strength, the product.
    m.blend = 4;
    const std::optional<MultiTexParticleSheet> add =
        BakeMultiTexParticle(m, {&flame, &white, &white}, corn, whyNot);
    REQUIRE(add);
    CHECK(FrameCentre(*add, 0) == Rgba8{255, 128, 0, 15});

    // PRE2's one add weighs it too, so a blend 7's light goes into the alpha:
    // all of it, not the sixteenth its own alpha would leave.
    m.blend = 7;
    const std::optional<MultiTexParticleSheet> pre2 =
        BakeMultiTexParticle(m, {&flame, &white, &white}, {}, whyNot);
    REQUIRE(pre2);
    CHECK(pre2->blend == 4u);
    CHECK(FrameCentre(*pre2, 0) == Rgba8{255, 128, 0, 240});
    // Its alpha never dimmed the colour, so an add plays it at full strength.
    wem::M2ParticleEmitterPayload lit = m;
    lit.alphaTimes = {0.0f, 1.0f};
    lit.alphas = {1.0f, 0.0f};
    PlayMultiTexSheet(lit, *pre2, 7);
    CHECK(lit.blend == 4u);
    CHECK(lit.alphas == std::vector<f32>{1.0f, 1.0f});
    // One that hides more than it lights is blended, and fades as it did.
    const tx::Texture smoke = Solid(16, {8, 8, 8, 50});
    const std::optional<MultiTexParticleSheet> body =
        BakeMultiTexParticle(m, {&smoke, &white, &white}, {}, whyNot);
    REQUIRE(body);
    CHECK(body->blend == 2u);
    CHECK(FrameCentre(*body, 0)[3] * body->alphaScale == Catch::Approx(200.0f).margin(1.0f));
    CHECK(FrameCentre(*body, 0)[0] == Catch::Approx(41).margin(1)); // 32 over 200

    // Added light is not capped by its target, so its gain stays in the sheet
    // where the curve has no room, as an add's does.
    const tx::Texture bright = Solid(16, {200, 200, 200, 4});
    const std::optional<MultiTexParticleSheet> capped =
        BakeMultiTexParticle(m, {&bright, &white, &white}, corn, whyNot);
    REQUIRE(capped);
    CHECK(capped->colorScale.x == 1.0f);
    CHECK(FrameCentre(*capped, 0)[0] == 255);

    // Each channel by itself, as the client clamps it: under an orange curve
    // the green has room for twice the texel, the red none.
    m.colors = {Vector3f{1.0f, 0.5f, 0.0f}};
    const std::optional<MultiTexParticleSheet> orange =
        BakeMultiTexParticle(m, {&bright, &white, &white}, corn, whyNot);
    REQUIRE(orange);
    CHECK(orange->colorScale.x == 1.0f);
    CHECK(orange->colorScale.y == Catch::Approx(2.0f));
    wem::M2ParticleEmitterPayload played = m;
    PlayMultiTexSheet(played, *orange, 7);
    CHECK(played.colors[0].x * FrameCentre(*orange, 0)[0] == Catch::Approx(255.0f));
    CHECK(played.colors[0].y * FrameCentre(*orange, 0)[1] == Catch::Approx(255.0f));
}

TEST_CASE("a multi-texture particle's alpha cutoff is baked into each frame at its time",
          "[convert][particle]") {
    // A first map whose alpha ramps across it, through white layers, cut from 0
    // to 1 over the life: the retail shader zeroes a pixel whose alpha product
    // (before the gain) is below the cutoff, so each frame keeps the part of
    // the ramp above its own time's cutoff. The layers hold still; the cutoff
    // alone asks for the frames.
    tx::Texture ramp = Solid(16, kWhite);
    {
        const std::span<u8> px = ramp.mipData(0);
        for (u32 y = 0; y < 16; ++y)
            for (u32 x = 0; x < 16; ++x)
                px[(y * 16 + x) * 4 + 3] = static_cast<u8>((x * 16 + 8));
    }
    const tx::Texture white = Solid(16, kWhite);
    wem::M2ParticleEmitterPayload m = Emitter();
    m.rows = 1;
    m.columns = 1;
    m.alphaCutoffTimes = {0.0f, 1.0f};
    m.alphaCutoffs = {0.0f, 1.0f};

    std::string whyNot;
    const std::optional<MultiTexParticleSheet> baked =
        BakeMultiTexParticle(m, {&ramp, &white, &white}, {}, whyNot);
    REQUIRE(baked);
    REQUIRE(baked->frames > 4u);
    for (u32 f = 0; f < baked->frames; ++f) {
        const f32 start = baked->frameStarts[f];
        const f32 end = f + 1 < baked->frames ? baked->frameStarts[f + 1] : 1.0f;
        const f32 cut = 0.5f * (start + end); // the frame's middle
        const u32 y = (f / baked->columns) * baked->frameHeight + baked->frameHeight / 2;
        for (u32 x = 0; x < baked->frameWidth; ++x) {
            const f32 a = (static_cast<f32>(x) + 0.5f) / static_cast<f32>(baked->frameWidth);
            const Rgba8 texel = TexelOf(baked->pixels, (f % baked->columns) * baked->frameWidth + x, y);
            INFO("frame " << f << " cutoff " << cut << " alpha " << a);
            if (a < cut - 0.07f)
                CHECK(texel[3] == 0);
            else if (a > cut + 0.07f)
                CHECK(texel[3] > 0);
        }
    }
    wem::M2ParticleEmitterPayload played = m;
    PlayMultiTexSheet(played, *baked, 7);
    CHECK(played.alphaCutoffs.empty());
}

TEST_CASE("a multi-texture particle's colorMult scales its colour", "[convert][particle]") {
    // The grey of the gains case, at half its colour: the client multiplies the
    // combiner's colour by c7.x.
    const tx::Texture grey = Solid(16, {128, 128, 128, 255});
    const tx::Texture white = Solid(16, kWhite);
    wem::M2ParticleEmitterPayload m = Emitter();
    m.rows = 1;
    m.columns = 1;
    m.colorTimes = {0.0f};
    m.colors = {Vector3f{0.2f, 0.2f, 0.2f}};
    m.colorMult = 0.5f;
    std::string whyNot;
    const std::optional<MultiTexParticleSheet> baked =
        BakeMultiTexParticle(m, {&grey, &white, &white}, {}, whyNot);
    REQUIRE(baked);
    CHECK(baked->colorScale.x == Catch::Approx(0.5f * 4.0f * 128.0f / 255.0f).margin(0.01f));
    wem::M2ParticleEmitterPayload played = m;
    PlayMultiTexSheet(played, *baked, 7);
    CHECK(played.colorMult == 1.0f);
}

TEST_CASE("an alpha-keyed particle's map is keyed level by level from the filtered original",
          "[convert][particle]") {
    // Alpha 200 on the left half, 60 on the right: keyed to 255 and 0. At the
    // 1x1 level the filtered original is 130, above 128, so it keys to 255 —
    // averaging the keyed level above would give 128, below the key.
    tx::Texture map = Solid(2, {10, 20, 30, 200});
    {
        const std::span<u8> px = map.mipData(0);
        px[1 * 4 + 3] = 60;
        px[3 * 4 + 3] = 60;
    }
    const tx::Texture keyed = KeyAlphaChain(map);
    REQUIRE(keyed.mipCount() == 2u);
    CHECK(TexelOf(keyed, 0, 0) == Rgba8{10, 20, 30, 255});
    CHECK(TexelOf(keyed, 1, 0)[3] == 0);
    CHECK(keyed.mipData(1)[3] == 255);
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
    // Eight keys: the general path, whatever the emitter read before.
    const ::whiteout::models::cross::M2CellReader cells =
        ::whiteout::models::cross::M2CellReader::Head(played);
    CHECK_FALSE(cells.simple());
    for (u32 f = 0; f < 4; ++f) {
        const f32 start = played.headCellTimes[2 * f];
        const f32 end = played.headCellTimes[2 * f + 1];
        for (const f32 t : {start, 0.5f * (start + end), end}) {
            CHECK(cells.at(t) == static_cast<i32>(f));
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

TEST_CASE("a multi-texture particle whose layers are flat needs no sheet", "[convert][particle]") {
    // Even layers: the product is the first map times one colour, whatever
    // cell it shows and wherever they scroll.
    const tx::Texture sheet = Sheet(8, {kRed, kGreen, kBlue, kWhite});
    const tx::Texture half = Solid(16, {128, 128, 128, 128});
    const tx::Texture white = Solid(16, kWhite);
    const tx::Texture stripe = Stripe();
    wem::M2ParticleEmitterPayload m = Emitter();
    m.colorTimes = {0.0f};
    m.colors = {Vector3f{0.5f, 0.5f, 0.5f}};
    m.alphas = {0.0f, 0.4f, 0.0f};
    m.headCellTimes = {0.0f, 1.0f};
    m.headCells = {0, 3};
    m.texture2ScrollMid = {0.5f, 0.25f};

    const auto layers = FlatMultiTexLayers(m, {&sheet, &half, &white});
    REQUIRE(layers);
    CHECK(layers->insideOne);
    for (const f32 gain : layers->gain) {
        CHECK(gain == Catch::Approx(4.0f * 128.0f / 255.0f).margin(0.001f));
    }
    wem::M2ParticleEmitterPayload played = m;
    PlayFirstMap(played, layers->gain);
    CHECK(played.texture == 0u);
    CHECK(played.texture2 == wem::kInvalidIndex);
    CHECK(played.texture3 == wem::kInvalidIndex);
    CHECK((played.flags & Bit(m2::ParticleFlag::MultiTexture)) == 0u);
    CHECK((played.flags & Bit(m2::ParticleFlag::Unlit)) != 0u);
    CHECK(played.headCells == m.headCells);
    CHECK(played.columns == 2u);
    CHECK(played.colors[0].x == Catch::Approx(0.5f * 4.0f * 128.0f / 255.0f).margin(0.001f));
    CHECK(played.alphas[1] == Catch::Approx(0.4f * 4.0f * 128.0f / 255.0f).margin(0.001f));

    // A layer with a picture of its own needs one.
    CHECK_FALSE(FlatMultiTexLayers(m, {&sheet, &stripe, &white}));
    // So does an alpha that is tested on the product...
    wem::M2ParticleEmitterPayload cut = m;
    cut.alphaCutoffTimes = {0.0f};
    cut.alphaCutoffs = {0.2f};
    CHECK_FALSE(FlatMultiTexLayers(cut, {&sheet, &half, &white}));
    cut = m;
    cut.blend = 1;
    CHECK_FALSE(FlatMultiTexLayers(cut, {&sheet, &half, &white}));

    // Light that is added past the one WoW clamps at needs the clamp baked.
    wem::M2ParticleEmitterPayload adds = m;
    adds.blend = 4;
    REQUIRE(FlatMultiTexLayers(adds, {&sheet, &half, &white}));
    CHECK_FALSE(FlatMultiTexLayers(adds, {&sheet, &half, &white})->insideOne);
    adds.colors = {Vector3f{0.25f, 0.25f, 0.25f}};
    CHECK(FlatMultiTexLayers(adds, {&sheet, &half, &white})->insideOne);
}

TEST_CASE("multi-texture particles whose layers are flat share a still of their first map",
          "[convert][particle]") {
    // Both draw the grey map alone, through white layers of their own; x4
    // takes the light they add past one, so the clamp has to be baked.
    wem::Document document;
    document.name = "fx";
    document.declare(wem::ProfileId::Wow);
    Memory provider;
    Serve(document, provider, "base.tga", Solid(16, {200, 200, 200, 255}));
    Serve(document, provider, "stripe.tga", Stripe());
    Serve(document, provider, "white.tga", Solid(16, kWhite));
    Serve(document, provider, "other white.tga", Solid(32, kWhite));
    wem::M2ParticleEmitterPayload m = Emitter();
    m.rows = 1;
    m.columns = 1;
    m.blend = 4;
    m.colorTimes = {0.0f};
    m.colors = {Vector3f{1.0f, 1.0f, 1.0f}};
    document.models.emplace_back();
    const auto add = [&](u32 second, f32 lifespan, f32 speed) {
        m.texture2 = second;
        m.lifespan = lifespan;
        m.texture2ScrollMid = {speed, 0.0f};
        wem::Node node;
        node.name = "p" + std::to_string(document.models[0].nodes.nodes.size());
        node.kind = wem::NodeKind::M2ParticleEmitter;
        node.resetPayloadForKind();
        node.payload = m;
        document.models[0].nodes.add(std::move(node));
    };
    add(2, 1.0f, 0.3f);
    add(3, 3.0f, 0.1f);
    add(1, 1.0f, 0.3f); // the stripe's own sheet
    m.colors = {Vector3f{0.2f, 0.2f, 0.2f}};
    m.alphas = {0.0f, 0.2f, 0.0f};
    add(2, 1.0f, 0.3f); // stays inside one: the map as it is

    MdxExportOptions options;
    options.effectCards = EffectCardBake::Flipbook;
    const auto baked = [&](bool forCorn) {
        wem::Document copy = document;
        std::map<u32, BakedTexture> sheets;
        wem::Diagnostics diagnostics;
        BakeMultiTexParticles(copy, &provider, options, sheets, diagnostics, forCorn);
        std::vector<wem::M2ParticleEmitterPayload> out;
        for (const wem::Node& node : copy.models[0].nodes.nodes) {
            out.push_back(std::get<wem::M2ParticleEmitterPayload>(node.payload));
        }
        return std::pair{std::move(out), sheets.size()};
    };

    // PRE2 keeps a sheet each.
    CHECK(baked(false).second == 4u);
    const auto [played, sheets] = baked(true);
    CHECK(sheets == 2u);
    CHECK(played[0].texture == played[1].texture);
    CHECK(played[0].texture != 0u);
    CHECK(played[0].rows * played[0].columns == 1u);
    CHECK(played[2].texture != played[0].texture);
    CHECK(played[2].rows * played[2].columns > 1u);
    CHECK(played[3].texture == 0u);
    CHECK(played[3].colors[0].x == Catch::Approx(0.8f));
}

TEST_CASE("a premultiplied map divided by its alpha draws the same light", "[convert][particle]") {
    // Solid, half clear, and glowing at up to twice its alpha.
    const std::array<Rgba8, 4> cells = {Rgba8{255, 128, 0, 255}, Rgba8{64, 32, 0, 128}, Rgba8{128, 100, 20, 64},
                                        Rgba8{0, 0, 0, 0}};
    const tx::Texture source = Sheet(8, cells);
    const StraightMap map = StraightAlphaMap(source);
    // What glows past the alpha: 64 and 36 of the 727 the texels add up to.
    CHECK(map.lost == Catch::Approx(100.0f / 727.0f).epsilon(0.01));
    for (u32 k = 0; k < 4; ++k) {
        const Rgba8 t = TexelOf(map.texture, k % 2 * 8 + 4, k / 2 * 8 + 4);
        INFO("cell " << k);
        CHECK(t[3] == cells[k][3]);
        for (std::size_t c = 0; c < 3; ++c) {
            const f32 drawn = static_cast<f32>(t[c]) * static_cast<f32>(t[3]) / 255.0f;
            CHECK(std::fabs(drawn - std::min<f32>(cells[k][c], cells[k][3])) <= 1.0f);
        }
    }
    // Pure glow has no alpha to be divided by.
    CHECK(StraightAlphaMap(Solid(8, {200, 200, 200, 0})).lost > 0.9f);
}

TEST_CASE("a cut premultiplied particle turns straight, a multiplying one into what it leaves",
          "[convert][particle]") {
    wem::Document document;
    document.declare(wem::ProfileId::Wc3Reforged);
    Memory provider;
    Serve(document, provider, "smoke.tga", Solid(16, {100, 100, 100, 200}));
    Serve(document, provider, "glow.tga", Solid(16, {200, 200, 200, 0}));
    document.models.emplace_back();
    const auto add = [&](u32 texture, u32 blend, f32 cutoff) {
        wem::Node node;
        node.name = "p" + std::to_string(document.models[0].nodes.size());
        node.kind = wem::NodeKind::M2ParticleEmitter;
        node.resetPayloadForKind();
        wem::M2ParticleEmitterPayload m;
        m.texture = texture;
        m.blend = blend;
        m.alphaCutoffTimes = {0.0f, 1.0f};
        m.alphaCutoffs = {0.0f, cutoff};
        node.payload = m;
        document.models[0].nodes.add(std::move(node));
    };
    add(0, 7, 0.5f);
    add(0, 7, 0.0f); // never cut
    add(1, 7, 0.5f); // nothing but glow
    add(0, 5, 0.0f);
    std::map<u32, BakedTexture> baked;
    wem::Diagnostics diagnostics;
    BakeRestatedParticles(document, &provider, baked, diagnostics);
    REQUIRE(baked.size() == 2u);
    const auto& nodes = document.models[0].nodes.nodes;
    const auto payload = [&](std::size_t n) { return std::get<wem::M2ParticleEmitterPayload>(nodes[n].payload); };

    CHECK(payload(0).blend == 2u);
    CHECK(nodes[0].native.value(kM2CornStraightNative, 0) == 1);
    CHECK(TexelOf(baked.at(payload(0).texture).texture, 8, 8)[0] == 128);
    for (const std::size_t n : {1u, 2u}) {
        INFO("particle " << n);
        CHECK(payload(n).blend == 7u);
        CHECK(payload(n).texture == n - 1);
        CHECK(nodes[n].native.find(kM2CornStraightNative) == nullptr);
    }
    CHECK(payload(3).blend == 5u);
    CHECK(nodes[3].native.value(kM2CornDarkensNative, 0) == 1);
    CHECK(TexelOf(baked.at(payload(3).texture).texture, 8, 8)[3] == 100);
}
