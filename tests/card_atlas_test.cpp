// ============================================================================
// The effect-card unwrap: every covered texel carries back the UVs its chart
// has there, whichever way its cell stands and however narrow the atlas.
// Hand-built cards, so a G0 test.
// ============================================================================

#include <catch2/catch_test_macros.hpp>

#include "export/card_atlas.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <string>
#include <vector>

using namespace whiteout::flakes;
using ::whiteout::Vector2f;

namespace {

/// A quad over uv0 from @p lo to @p hi, as two triangles, appended to @p cards.
void AddQuad(card_atlas::Cards& cards, Vector2f lo, Vector2f hi) {
    const u32 base = static_cast<u32>(cards.uvSets[0].size());
    cards.uvSets[0].insert(cards.uvSets[0].end(),
                           {{lo.x, lo.y}, {hi.x, lo.y}, {hi.x, hi.y}, {lo.x, hi.y}});
    cards.triangles.insert(cards.triangles.end(),
                           {base, base + 1, base + 2, base, base + 2, base + 3});
}

/// Every covered texel inside a triangle's atlas corners reads the UVs the
/// triangle interpolates there. Returns how many texels it checked.
u32 CheckTexels(const card_atlas::Cards& cards, const card_atlas::Layout& layout) {
    u32 checked = 0;
    for (u32 y = 0; y < layout.height; ++y) {
        for (u32 x = 0; x < layout.width; ++x) {
            const std::size_t at = static_cast<std::size_t>(y) * layout.width + x;
            if (!layout.covered[at]) {
                continue;
            }
            const Vector2f p{(x + 0.5f) / layout.width, (y + 0.5f) / layout.height};
            for (std::size_t t = 0; t < cards.triangles.size() / 3; ++t) {
                const Vector2f& a = layout.cornerUv[t * 3];
                const Vector2f& b = layout.cornerUv[t * 3 + 1];
                const Vector2f& c = layout.cornerUv[t * 3 + 2];
                const f32 den = (b.x - a.x) * (c.y - a.y) - (c.x - a.x) * (b.y - a.y);
                if (std::abs(den) < 1e-12f) {
                    continue;
                }
                const f32 l1 = ((p.x - a.x) * (c.y - a.y) - (c.x - a.x) * (p.y - a.y)) / den;
                const f32 l2 = ((b.x - a.x) * (p.y - a.y) - (p.x - a.x) * (b.y - a.y)) / den;
                const f32 l0 = 1.0f - l1 - l2;
                if (l0 < 0.01f || l1 < 0.01f || l2 < 0.01f) {
                    continue;
                }
                const Vector2f& u0 = cards.uvSets[0][cards.triangles[t * 3]];
                const Vector2f& u1 = cards.uvSets[0][cards.triangles[t * 3 + 1]];
                const Vector2f& u2 = cards.uvSets[0][cards.triangles[t * 3 + 2]];
                const Vector2f want{l0 * u0.x + l1 * u1.x + l2 * u2.x,
                                    l0 * u0.y + l1 * u1.y + l2 * u2.y};
                const Vector2f got = layout.texelUv[0][at];
                INFO("texel " << x << "," << y << " wants " << want.x << "," << want.y
                              << " reads " << got.x << "," << got.y);
                CHECK(std::abs(got.x - want.x) < 1e-3f);
                CHECK(std::abs(got.y - want.y) < 1e-3f);
                ++checked;
                break;
            }
        }
    }
    return checked;
}

} // namespace

TEST_CASE("card atlas: a wide chart stands upright and its texels read its own UVs",
          "[card_atlas]") {
    card_atlas::Cards cards;
    cards.uvSets.resize(1);
    AddQuad(cards, {0.0f, 0.0f}, {1.0f, 0.25f});
    card_atlas::Options options;
    options.texelsPerSet = {{256, 256}};
    std::string whyNot;
    const std::optional<card_atlas::Layout> layout = card_atlas::Build(cards, options, whyNot);
    REQUIRE(layout);
    // 256x64 texels of chart, turned: a tall cell in a tall atlas.
    CHECK(layout->height > layout->width);
    CHECK(CheckTexels(cards, *layout) > 1000);
}

TEST_CASE("card atlas: a width limit narrows the atlas, not the mapping", "[card_atlas]") {
    card_atlas::Cards cards;
    cards.uvSets.resize(1);
    AddQuad(cards, {0.0f, 0.0f}, {1.0f, 0.25f});
    AddQuad(cards, {0.0f, 0.5f}, {0.5f, 1.0f});
    AddQuad(cards, {0.6f, 0.5f}, {0.7f, 0.9f});
    card_atlas::Options options;
    options.texelsPerSet = {{256, 256}};
    options.maxWidth = 32;
    std::string whyNot;
    const std::optional<card_atlas::Layout> layout = card_atlas::Build(cards, options, whyNot);
    REQUIRE(layout);
    CHECK(layout->width <= 32);
    for (const Vector2f& uv : layout->cornerUv) {
        CHECK(uv.x >= 0.0f);
        CHECK(uv.x <= 1.0f);
        CHECK(uv.y >= 0.0f);
        CHECK(uv.y <= 1.0f);
    }
    CHECK(CheckTexels(cards, *layout) > 100);
}

TEST_CASE("card atlas: a cell is as wide as the set with the most detail along that side", "[card_atlas]") {
    // The azerite shell: a sliver of its first texture, a whole tile of its second.
    card_atlas::Cards cards;
    cards.uvSets.resize(2);
    AddQuad(cards, {0.49375f, 0.0f}, {0.55f, 1.0f});
    cards.uvSets[1] = {{0.0f, 0.0f}, {1.0f, 0.0f}, {1.0f, 1.0f}, {0.0f, 1.0f}};
    card_atlas::Options options;
    options.texelsPerSet = {{256, 256}, {256, 256}};
    std::string whyNot;
    const std::optional<card_atlas::Layout> layout = card_atlas::Build(cards, options, whyNot);
    REQUIRE(layout);
    Vector2f lo{1.0f, 1.0f};
    Vector2f hi{0.0f, 0.0f};
    for (const Vector2f& uv : layout->cornerUv) {
        lo = {std::min(lo.x, uv.x), std::min(lo.y, uv.y)};
        hi = {std::max(hi.x, uv.x), std::max(hi.y, uv.y)};
    }
    CHECK((hi.x - lo.x) * layout->width >= 250.0f);
    CHECK((hi.y - lo.y) * layout->height >= 250.0f);
    CHECK(CheckTexels(cards, *layout) > 10000);
}

TEST_CASE("card atlas: a card grows past its rim with its alpha", "[card_atlas]") {
    card_atlas::Cards cards;
    cards.uvSets.resize(1);
    AddQuad(cards, {0.0f, 0.0f}, {1.0f, 1.0f});
    card_atlas::Options options;
    options.texelsPerSet = {{32, 32}};
    std::string whyNot;
    const std::optional<card_atlas::Layout> layout = card_atlas::Build(cards, options, whyNot);
    REQUIRE(layout);
    std::vector<f32> rgba(layout->covered.size() * 4, 0.0f);
    for (std::size_t at = 0; at < layout->covered.size(); ++at) {
        for (int c = 0; layout->covered[at] && c < 4; ++c) {
            rgba[at * 4 + c] = 0.5f;
        }
    }
    REQUIRE(!layout->covered[0]);
    card_atlas::Dilate(rgba, *layout, 4);
    CHECK(rgba[0] == 0.5f);
    CHECK(rgba[3] == 0.5f);
}

TEST_CASE("card atlas: a margin goes on with the UVs of the rim it is past", "[card_atlas]") {
    card_atlas::Cards cards;
    cards.uvSets.resize(2);
    AddQuad(cards, {0.0f, 0.0f}, {1.0f, 1.0f});
    // Twice as fast across in the second set.
    cards.uvSets[1] = {{0.0f, 0.0f}, {2.0f, 0.0f}, {2.0f, 1.0f}, {0.0f, 1.0f}};
    card_atlas::Options options;
    options.texelsPerSet = {{64, 64}, {64, 64}};
    std::string whyNot;
    const std::optional<card_atlas::Layout> bare = card_atlas::Build(cards, options, whyNot);
    options.marginX = 6;
    const std::optional<card_atlas::Layout> layout = card_atlas::Build(cards, options, whyNot);
    REQUIRE(bare);
    REQUIRE(layout);
    const Vector2f corner{layout->cornerUv[0].x * layout->width, layout->cornerUv[0].y * layout->height};
    CHECK(corner.x >= 8.0f);
    u32 past = 0;
    for (u32 y = 0; y < layout->height; ++y) {
        for (u32 x = 0; x < layout->width; ++x) {
            const std::size_t at = static_cast<std::size_t>(y) * layout->width + x;
            if (!layout->covered[at]) {
                continue;
            }
            const Vector2f& uv = layout->texelUv[0][at];
            past += uv.x < 0.0f || uv.x > 1.0f || uv.y < 0.0f || uv.y > 1.0f;
            const bool lies = std::abs(layout->texelUv[1][at].x - 2.0f * uv.x) < 1e-3f &&
                              std::abs(layout->texelUv[1][at].y - uv.y) < 1e-3f;
            if (!lies) {
                FAIL("a texel's sets disagree");
            }
        }
    }
    CHECK(past > 6 * 40);
}
