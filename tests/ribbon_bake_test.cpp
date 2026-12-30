// WoW's ribbons as the picture Warcraft III's RIBB plays
// (tools/editor/export/ribbon_bake.h). Hand-built maps, no game.

#include "export/ribbon_bake.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <array>

using namespace whiteout::flakes;
namespace tx = ::whiteout::textures;
namespace wem = ::whiteout::models::wem;

namespace {

using Texel = std::array<u8, 4>;

/// @p side square, each column's texel from @p at(x).
template <class F>
tx::Texture Columns(u32 side, F&& at) {
    tx::Texture out = tx::Texture::create2D(tx::PixelFormat::RGBA8, side, side);
    const std::span<u8> px = out.mipData(0);
    for (u32 y = 0; y < side; ++y)
        for (u32 x = 0; x < side; ++x) {
            const Texel t = at(x);
            std::copy(t.begin(), t.end(), px.begin() + (y * side + x) * 4);
        }
    return out;
}

tx::Texture Solid(Texel t) {
    return Columns(16, [t](u32) { return t; });
}

/// The texel at @p u along the strip's middle row.
Texel At(const RibbonPicture& picture, f32 u) {
    const u32 w = picture.pixels.width();
    const u32 x = std::min(static_cast<u32>(u * static_cast<f32>(w)), w - 1);
    const std::span<const u8> px = picture.pixels.mipData(0);
    const usize p = (static_cast<usize>(picture.pixels.height() / 2) * w + x) * 4;
    return {px[p], px[p + 1], px[p + 2], px[p + 3]};
}

wem::M2RibbonEmitterPayload Ribbon(u32 blend, f32 lifetime = 1.0f) {
    wem::M2RibbonEmitterPayload r;
    r.texture = 0;
    r.blend = blend;
    r.lifetime = lifetime;
    return r;
}

} // namespace

TEST_CASE("a ribbon RIBB plays as it is needs no picture", "[convert][ribbon]") {
    CHECK_FALSE(RibbonNeedsPicture(Ribbon(2)));
    CHECK_FALSE(RibbonNeedsPicture(Ribbon(4)));
    CHECK(RibbonNeedsPicture(Ribbon(7)));
    CHECK(RibbonNeedsPicture(Ribbon(4, 0.1f)));
    for (const u32 other : {0u, 1u, 3u, 5u, 6u})
        CHECK(RibbonNeedsPicture(Ribbon(other))); // the client draws every other blend as 7
    wem::M2RibbonEmitterPayload two = Ribbon(2);
    two.texture2 = 1;
    CHECK_FALSE(RibbonNeedsPicture(two)); // the client draws the first alone
    two.texture3 = 2;
    CHECK(RibbonNeedsPicture(two));
}

TEST_CASE("a three-texture ribbon bakes to the client's product", "[convert][ribbon]") {
    const tx::Texture base = Solid({255, 128, 0, 128});
    const tx::Texture half = Solid({128, 128, 128, 128});
    wem::M2RibbonEmitterPayload r = Ribbon(2);
    r.texture2 = 1;
    r.texture3 = 2;
    const auto picture = BakeWowRibbon(r, {&base, &half, &half});
    REQUIRE(picture);
    CHECK(picture->blend == 2u);
    CHECK(picture->lifetime == 1.0f);
    // t0 t1 t2 4: a hair over the first map where the others are 128.
    const Texel t = At(*picture, 0.5f);
    CHECK(t[0] == 255);
    CHECK(t[1] == Catch::Approx(129).margin(1));
    CHECK(t[2] == 0);
    CHECK(t[3] == Catch::Approx(129).margin(1));

    // Added, only the light counts: its hue in the colour, its strength in the alpha.
    r.blend = 4;
    const auto added = BakeWowRibbon(r, {&base, &half, &half});
    REQUIRE(added);
    const Texel a = At(*added, 0.5f);
    CHECK(a[0] == 255);
    CHECK(a[1] == Catch::Approx(128).margin(1));
    CHECK(a[3] == Catch::Approx(130).margin(1)); // 1.008 x 0.506
}

TEST_CASE("a ribbon's picture takes its colour before it is clamped", "[convert][ribbon]") {
    const tx::Texture base = Solid({255, 128, 0, 255});
    const tx::Texture white = Solid({255, 255, 255, 255});
    wem::M2RibbonEmitterPayload r = Ribbon(2);
    r.texture2 = 1;
    r.texture3 = 2;
    // The product is four times the first map: 4.0 and 2.0, a quarter of it 1.0 and 0.5.
    const auto picture = BakeWowRibbon(r, {&base, &white, &white}, {0.25f, 0.25f, 0.25f, 1.0f});
    REQUIRE(picture);
    const Texel t = At(*picture, 0.5f);
    CHECK(t[0] == 255);
    CHECK(t[1] == Catch::Approx(128).margin(1));
    CHECK(t[3] == 255);

    // The client multiplies a premultiplied ribbon's colour by its alpha too.
    const auto glow = BakeWowRibbon(Ribbon(7), {&base, nullptr, nullptr}, {1.0f, 1.0f, 1.0f, 0.5f});
    REQUIRE(glow);
    const Texel g = At(*glow, 0.5f);
    CHECK(g[0] == 255);
    CHECK(g[3] == Catch::Approx(128).margin(1));
}

TEST_CASE("a ribbon's second and third textures repeat and its first is held", "[convert][ribbon]") {
    // The base fades along the strip; the second is a stripe two repeats of
    // which cross it.
    const tx::Texture base = Columns(64, [](u32 x) { return Texel{255, 255, 255, static_cast<u8>(255 - x * 4)}; });
    const tx::Texture stripe =
        Columns(64, [](u32 x) { return x < 32 ? Texel{255, 255, 255, 255} : Texel{0, 0, 0, 0}; });
    const tx::Texture quarter = Solid({64, 64, 64, 64});
    wem::M2RibbonEmitterPayload r = Ribbon(4);
    r.texture2 = 1;
    r.texture3 = 2;
    r.texture2Scale = {2, 1};
    const auto picture = BakeWowRibbon(r, {&base, &stripe, &quarter});
    REQUIRE(picture);
    CHECK(picture->pixels.width() == 128u); // the stripe's 64 texels, twice over
    u32 edges = 0;
    bool lit = At(*picture, 0.0f)[3] > 2;
    for (u32 x = 1; x < 112; ++x) {
        const bool now = At(*picture, (static_cast<f32>(x) + 0.5f) / 128.0f)[3] > 2;
        edges += now != lit;
        lit = now;
    }
    CHECK(edges >= 3u);
    CHECK(edges <= 4u);
}

TEST_CASE("a premultiplied ribbon is blended or added, whichever it is more", "[convert][ribbon]") {
    // All body: what it draws is no brighter than what it hides.
    const tx::Texture body = Solid({64, 0, 0, 128});
    const auto blended = BakeWowRibbon(Ribbon(7), {&body, nullptr, nullptr});
    REQUIRE(blended);
    CHECK(blended->blend == 2u);
    CHECK(At(*blended, 0.5f)[0] == Catch::Approx(127).margin(1)); // 64 over 128
    CHECK(At(*blended, 0.5f)[3] == 128);
    CHECK(blended->glow == 0.0f);
    // Over linear light it shows the same with less of its colour, and says how
    // much of it is light.
    const auto linear = BakeWowRibbon(Ribbon(7), {&body, nullptr, nullptr}, {1, 1, 1, 1}, true);
    REQUIRE(linear);
    CHECK(At(*linear, 0.5f)[0] < At(*blended, 0.5f)[0]);
    CHECK(At(*linear, 0.5f)[3] == 128);
    CHECK(linear->glow == Catch::Approx(0.5f).margin(0.01));
    // All glow: it hides nothing.
    const tx::Texture glow = Solid({128, 64, 0, 0});
    const auto added = BakeWowRibbon(Ribbon(7), {&glow, nullptr, nullptr});
    REQUIRE(added);
    CHECK(added->blend == 4u);
    CHECK(At(*added, 0.5f)[0] == 255);
    CHECK(At(*added, 0.5f)[1] == Catch::Approx(128).margin(1));
    CHECK(At(*added, 0.5f)[3] == 128);
}

TEST_CASE("a ribbon that dies within a quarter second ends in its picture", "[convert][ribbon]") {
    const tx::Texture base = Columns(64, [](u32 x) { return x < 32 ? Texel{255, 0, 0, 255} : Texel{0, 255, 0, 255}; });
    const auto picture = BakeWowRibbon(Ribbon(2, 0.125f), {&base, nullptr, nullptr});
    REQUIRE(picture);
    CHECK(picture->lifetime == kWc3RibbonLife);
    CHECK(At(*picture, 0.1f) == Texel{255, 0, 0, 255});  // u 0.2 of its life
    CHECK(At(*picture, 0.4f) == Texel{0, 255, 0, 255});  // u 0.8
    CHECK(At(*picture, 0.55f)[3] == 0);
    CHECK(At(*picture, 0.95f)[3] == 0);
}
