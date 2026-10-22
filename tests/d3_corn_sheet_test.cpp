// The Diablo III crossing's material bake (D3_CORN_EXPORT_DESIGN.md §7) over
// made textures: the chain's ops, the gains leaving the sheet, the flip-book's
// cells in the particle's order, the tile's aspect. Headless.

#include <catch2/catch_test_macros.hpp>

#include "export/d3_corn_sheet.h"

#include "io/d3/d3_sno_cache.h"
#include "io/d3/d3_types.h"
#include "renderer/particle/d3/d3_particle_material.h"

#include <array>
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
