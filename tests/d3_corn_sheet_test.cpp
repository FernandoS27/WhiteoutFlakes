// The Diablo III crossing's material bake (D3_CORN_EXPORT_DESIGN.md §7) over
// made textures: the chain's ops, the gains leaving the sheet, the flip-book's
// cells in the particle's order, the tile's aspect. Headless.

#include <catch2/catch_test_macros.hpp>

#include "export/d3_corn_sheet.h"

#include "io/d3/d3_sno_cache.h"
#include "io/d3/d3_types.h"
#include "renderer/particle/d3/d3_particle_material.h"

#include <array>
#include <cmath>
#include <cstdlib>
#include <map>
#include <memory>

namespace {

using namespace whiteout::flakes;
namespace pd3 = whiteout::flakes::renderer::particle::d3;
namespace tx = whiteout::textures;
using Rgba = std::array<u8, 4>;

tx::Texture Solid(const Rgba& c, u32 size = 8) {
    tx::Texture t = tx::Texture::create2D(tx::PixelFormat::RGBA8, size, size, 1);
    const std::span<u8> px = t.data();
    for (std::size_t i = 0; i < px.size(); i += 4)
        for (std::size_t k = 0; k < 4; ++k)
            px[i + k] = c[k];
    return t;
}

/// 64 square, a colour a quadrant: red, green / blue, white, v down.
tx::Texture Quadrants() {
    tx::Texture t = tx::Texture::create2D(tx::PixelFormat::RGBA8, 64, 64, 1);
    const std::span<u8> px = t.data();
    for (u32 y = 0; y < 64; ++y) {
        for (u32 x = 0; x < 64; ++x) {
            const Rgba c = y < 32 ? (x < 32 ? Rgba{255, 0, 0, 255} : Rgba{0, 255, 0, 255})
                                  : (x < 32 ? Rgba{0, 0, 255, 255} : Rgba{255, 255, 255, 255});
            for (std::size_t k = 0; k < 4; ++k)
                px[(static_cast<std::size_t>(y) * 64 + x) * 4 + k] = c[k];
        }
    }
    return t;
}

Rgba Pixel(const tx::Texture& t, u32 x, u32 y) {
    const std::span<const u8> px = t.data();
    const std::size_t at = (static_cast<std::size_t>(y) * t.width() + x) * 4;
    return {px[at], px[at + 1], px[at + 2], px[at + 3]};
}

bool Near(const Rgba& a, const Rgba& b) {
    for (std::size_t k = 0; k < 4; ++k)
        if (std::abs(static_cast<int>(a[k]) - static_cast<int>(b[k])) > 2)
            return false;
    return true;
}

/// Two layers over one texture each, sno 0 and 1, both on set 0.
pd3::MaterialDesc TwoLayers(u8 secondOp) {
    pd3::MaterialDesc m;
    m.layerCount = 2;
    m.setLayer[0] = 0;
    m.layers[0].textureSno = 0;
    m.layers[1].textureSno = 1;
    m.layers[1].colorOp = secondOp;
    return m;
}

} // namespace

TEST_CASE("D3 sheet: the chain's ops combine the layers as the shader does", "[d3corn][sheet]") {
    std::map<i32, tx::Texture> textures;
    textures.emplace(0, Solid({64, 128, 255, 128}));
    textures.emplace(1, Solid({128, 128, 255, 255}));
    const D3CornTextureFetch fetch = [&](i32 sno) -> const tx::Texture* {
        const auto it = textures.find(sno);
        return it == textures.end() ? nullptr : &it->second;
    };

    const D3CornSheetBake modulate = BakeD3CornSheet(TwoLayers(io::kD3StageModulate), fetch);
    REQUIRE(modulate.pixels);
    CHECK(modulate.sheet.columns * modulate.sheet.rows == 1);
    CHECK(Near(Pixel(*modulate.pixels, 4, 4), {32, 64, 255, 128}));
    CHECK(modulate.sheet.colourFromVertex);

    const D3CornSheetBake add = BakeD3CornSheet(TwoLayers(io::kD3StageAdd), fetch);
    REQUIRE(add.pixels);
    CHECK(Near(Pixel(*add.pixels, 4, 4), {192, 255, 255, 128}));

    // A replacing stage drops what came before it, the vertex colour too.
    const D3CornSheetBake replace = BakeD3CornSheet(TwoLayers(io::kD3StageReplace), fetch);
    REQUIRE(replace.pixels);
    CHECK(Near(Pixel(*replace.pixels, 4, 4), {128, 128, 255, 128}));
    CHECK_FALSE(replace.sheet.colourFromVertex);
    CHECK(replace.sheet.alphaFromVertex);
}

TEST_CASE("D3 sheet: a gain after a first vertex colour leaves the sheet", "[d3corn][sheet]") {
    const tx::Texture grey = Solid({100, 100, 100, 200});
    pd3::MaterialDesc m;
    m.layerCount = 1;
    m.setLayer[0] = 0;
    m.layers[0].textureSno = 7;
    m.layers[0].colorGain = 2.0f;
    m.layers[0].alphaGain = 4.0f;
    const D3CornSheetBake bake = BakeD3CornSheet(m, [&](i32) { return &grey; });
    REQUIRE(bake.pixels);
    CHECK(bake.sheet.colourGain == 2.0f);
    CHECK(bake.sheet.alphaMapGain == 4.0f);
    CHECK(Near(Pixel(*bake.pixels, 4, 4), {100, 100, 100, 200}));
}

TEST_CASE("D3 sheet: a gain no vertex colour comes before is baked and clamped", "[d3corn][sheet]") {
    const tx::Texture grey = Solid({100, 100, 100, 200});
    pd3::MaterialDesc m;
    m.layerCount = 1;
    m.setLayer[0] = 0;
    m.layers[0].textureSno = 7;
    m.layers[0].colorGain = 2.0f;
    m.layers[0].alphaGain = 4.0f;
    m.colorVcolFirst = false;
    m.alphaVcolFirst = false;
    const D3CornSheetBake bake = BakeD3CornSheet(m, [&](i32) { return &grey; });
    REQUIRE(bake.pixels);
    CHECK(bake.sheet.colourGain == 1.0f);
    CHECK(bake.sheet.alphaMapGain == 1.0f);
    CHECK(Near(Pixel(*bake.pixels, 4, 4), {200, 200, 200, 255}));
    // A last vertex alpha the chain can exceed 1 before: the map clamps after it.
    m.alphaVcolLast = true;
    CHECK(BakeD3CornSheet(m, [&](i32) { return &grey; }).sheet.alphaMapGain == 4.0f);
}

TEST_CASE("D3 sheet: a flip-book's frames are cells in the particle's order", "[d3corn][sheet]") {
    const tx::Texture quadrants = Quadrants();
    // Listed against the layout, so a sheet that copied the texture would fail.
    auto atlas = std::make_shared<io::D3TextureAtlas>();
    atlas->width = 64;
    atlas->height = 64;
    atlas->frames = {{0.5f, 0.5f, 1.0f, 1.0f}, {0.0f, 0.5f, 0.5f, 1.0f}, {0.5f, 0.0f, 1.0f, 0.5f}, {0.0f, 0.0f, 0.5f, 0.5f}};
    pd3::MaterialDesc m;
    m.layerCount = 1;
    m.setLayer[0] = 0;
    m.layers[0].textureSno = 3;
    m.layers[0].uv.mode = io::D3UvMode::Anim2D;
    m.layers[0].atlas = atlas;
    m.layers[0].atlasRate = 12.0f;
    const D3CornSheetBake bake = BakeD3CornSheet(m, [&](i32) { return &quadrants; });
    REQUIRE(bake.pixels);
    const D3CornSheet& s = bake.sheet;
    CHECK(s.frames == 4);
    CHECK(s.phases == 1);
    CHECK(s.flipRate == 12.0f);
    REQUIRE(s.columns == 2);
    REQUIRE(s.rows == 2);
    CHECK(s.aspect == 1.0f);
    const u32 cell = bake.pixels->width() / s.columns;
    const std::array<Rgba, 4> want = {{{255, 255, 255, 255}, {0, 0, 255, 255}, {0, 255, 0, 255}, {255, 0, 0, 255}}};
    for (u32 f = 0; f < 4; ++f) {
        INFO("cell " << f);
        CHECK(Near(Pixel(*bake.pixels, (f % 2) * cell + cell / 2, (f / 2) * cell + cell / 2), want[f]));
    }
}

TEST_CASE("D3 sheet: a tile wider than it is tall makes the quad so", "[d3corn][sheet]") {
    const tx::Texture quadrants = Quadrants();
    auto atlas = std::make_shared<io::D3TextureAtlas>();
    atlas->width = 64;
    atlas->height = 64;
    atlas->frames = {{0.0f, 0.0f, 0.5f, 0.25f}, {0.5f, 0.0f, 1.0f, 0.25f}};
    pd3::MaterialDesc m;
    m.layerCount = 1;
    m.setLayer[0] = 0;
    m.layers[0].textureSno = 3;
    m.layers[0].uv.mode = io::D3UvMode::Anim2D;
    m.layers[0].atlas = atlas;
    const D3CornSheetBake bake = BakeD3CornSheet(m, [&](i32) { return &quadrants; });
    CHECK(bake.sheet.aspect == 0.5f);
}

TEST_CASE("D3 sheet: a scroll takes the phases its fade needs", "[d3corn][sheet]") {
    // A wave across the texture, @p swing deep around the middle grey.
    const auto wave = [](f32 swing, u32 waves) {
        tx::Texture t = tx::Texture::create2D(tx::PixelFormat::RGBA8, 64, 64, 1);
        const std::span<u8> px = t.data();
        for (std::size_t i = 0; i < px.size() / 4; ++i) {
            const f32 x = (static_cast<f32>(i % 64) + 0.5f) / 64.0f;
            const f32 v = 0.5f + 0.5f * swing * std::sin(6.2831853f * x * static_cast<f32>(waves));
            for (std::size_t k = 0; k < 3; ++k)
                px[i * 4 + k] = static_cast<u8>(std::lround(v * 255.0f));
            px[i * 4 + 3] = 255;
        }
        return t;
    };
    pd3::MaterialDesc m;
    m.layerCount = 1;
    m.setLayer[0] = 0;
    m.layers[0].textureSno = 3;
    m.layers[0].uv.mode = io::D3UvMode::ScaleRotateScroll;
    m.layers[0].uv.scrollPerSec = {0.5f, 0.0f};
    const auto bake = [&](const tx::Texture& t) { return BakeD3CornSheet(m, [&](i32) { return &t; }); };

    const D3CornSheetBake broad = bake(wave(1.0f, 1));
    REQUIRE(broad.pixels);
    const D3CornSheet& s = broad.sheet;
    CHECK(s.phaseFade);
    CHECK(s.phases > 4); // fewer average the wave away between two cells
    CHECK(s.phases < 15);
    CHECK(s.phasePeriod == 2.0f);
    CHECK(s.columns * s.rows >= s.phases + 1);
    // The last cell is the first again, for the last phase to fade into.
    const u32 cell = broad.pixels->width() / s.columns;
    const auto at = [&](const D3CornSheetBake& b, u32 k, u32 x) {
        return Pixel(*b.pixels, (k % s.columns) * cell + x, (k / s.columns) * cell + 5);
    };
    for (const u32 x : {3u, 20u, 41u})
        CHECK(at(broad, s.phases, x) == at(broad, 0, x));
    CHECK_FALSE(Near(at(broad, 1, 3), at(broad, 0, 3)));

    // A pattern too fine for sixteen cells to fade keeps them stepped.
    const D3CornSheetBake fine = bake(wave(1.0f, 4));
    CHECK_FALSE(fine.sheet.phaseFade);
    CHECK(fine.sheet.phases == 16);
    CHECK(fine.sheet.columns * fine.sheet.rows == 16);

    // An add shows its alpha in the colour alone: a still mask of it, strong
    // as it is, hides nothing of what the colour does.
    m.blendEnable = true;
    m.blendSrc = 5; // SrcAlpha
    m.blendDst = 2; // One
    tx::Texture masked = wave(1.0f, 4);
    for (std::size_t i = 0; i < 64 * 64; ++i) {
        for (std::size_t k = 0; k < 3; ++k)
            masked.data()[i * 4 + k] = static_cast<u8>(masked.data()[i * 4 + k] / 4);
        masked.data()[i * 4 + 3] = i / 64 < 32 ? 255 : 0;
    }
    CHECK_FALSE(bake(masked).sheet.phaseFade);
    m.blendDst = 6; // InvSrcAlpha, whose mask covers the scene
    CHECK(bake(masked).sheet.phaseFade);

    // Hardly a wave at all: a still does.
    const D3CornSheetBake flat = bake(wave(0.04f, 1));
    CHECK(flat.sheet.phases == 1);
    CHECK(flat.sheet.phasePeriod == 0.0f);
    CHECK(flat.sheet.columns * flat.sheet.rows == 1);
}

TEST_CASE("D3 sheet: one that is another dimmed does with its file", "[d3corn][sheet]") {
    const auto solid = [](u8 r, u8 g, u8 b, u8 a) { return Solid({r, g, b, a}); };
    const tx::Texture bright = solid(200, 100, 50, 128);
    const std::optional<f32> half = D3CornSheetGain(bright, solid(100, 50, 25, 128));
    REQUIRE(half.has_value());
    CHECK(std::abs(*half - 0.5f) < 1e-3f);
    // Rounding apart, the same: no gain, so the effects stay alike too.
    CHECK(D3CornSheetGain(bright, solid(200, 100, 51, 127)) == std::optional<f32>(1.0f));
    // Brighter, another hue, another alpha, another size: a sheet of its own.
    CHECK_FALSE(D3CornSheetGain(solid(100, 50, 25, 128), bright).has_value());
    CHECK_FALSE(D3CornSheetGain(bright, solid(100, 50, 40, 128)).has_value());
    CHECK_FALSE(D3CornSheetGain(bright, solid(100, 50, 25, 60)).has_value());
    CHECK_FALSE(D3CornSheetGain(bright, Solid({200, 100, 50, 128}, 16)).has_value());
}
