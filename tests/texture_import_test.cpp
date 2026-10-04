// ============================================================================
// A texture an agent brings in (MCP_SERVER_PLAN.md G-M5): a 64x64 PNG becomes
// a BLP1 that reads back with the same pixels, within the palette's error, and
// a DDS within BC1's; a size the games refuse names the nearest ones that fit.
// ============================================================================

#include "export/texture_import.h"
#include "export/texture_io.h"

#include <whiteout/textures/png/writer.h>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cstdlib>
#include <string>

using namespace whiteout;
using namespace whiteout::flakes;
namespace tx = ::whiteout::textures;

namespace {

/// Sixteen blocks of colour: few enough for one palette to hold exactly.
tx::Texture Blocks() {
    tx::Texture texture = tx::Texture::create2D(tx::PixelFormat::RGBA8, 64, 64, 1);
    const std::span<u8> pixels = texture.mipData(0);
    for (u32 y = 0; y < 64; ++y) {
        for (u32 x = 0; x < 64; ++x) {
            const u32 i = (y / 16) * 4 + x / 16;
            u8* texel = pixels.data() + (y * 64 + x) * 4;
            texel[0] = static_cast<u8>(i * 16);
            texel[1] = static_cast<u8>(255 - i * 16);
            texel[2] = static_cast<u8>((i * 37) & 0xFF);
            texel[3] = 0xFF;
        }
    }
    return texture;
}

/// The largest difference of any channel of any texel of level 0.
u32 MaxDifference(const tx::Texture& a, tx::Texture b) {
    b.format(tx::PixelFormat::RGBA8);
    const std::span<const u8> left = a.mipData(0);
    const std::span<const u8> right = b.mipData(0);
    REQUIRE(left.size() == right.size());
    u32 worst = 0;
    for (usize i = 0; i < left.size(); ++i)
        worst = std::max<u32>(worst, static_cast<u32>(std::abs(static_cast<int>(left[i]) - right[i])));
    return worst;
}

} // namespace

TEST_CASE("texture import: a 64x64 PNG reads back from its BLP1", "[texture_import]") {
    tx::png::Writer writer;
    const std::vector<u8> png = writer.write(Blocks());
    REQUIRE_FALSE(png.empty());
    TextureDecode read = DecodeTexture(png, ".png");
    INFO(read.problem);
    REQUIRE(read.texture.has_value());
    const EncodedTexture blp = EncodeImportedTexture(*read.texture, ".blp");
    INFO(blp.problem);
    REQUIRE(blp);
    TextureDecode back = DecodeTexture(blp.bytes, ".blp");
    INFO(back.problem);
    REQUIRE(back.texture.has_value());
    CHECK(back.texture->width() == 64u);
    CHECK(back.texture->height() == 64u);
    CHECK(MaxDifference(Blocks(), *back.texture) <= 1u);
}

TEST_CASE("texture import: a gradient reads back from its DDS within BC1's error", "[texture_import]") {
    const tx::Texture gradient =
        MakeFlatTexture(64, 64, Vector4f{0.1f, 0.2f, 0.8f, 1.0f}, Vector4f{0.9f, 0.6f, 0.1f, 1.0f}, true, true);
    const EncodedTexture dds = EncodeImportedTexture(gradient, ".dds");
    INFO(dds.problem);
    REQUIRE(dds);
    TextureDecode back = DecodeTexture(dds.bytes, ".dds");
    INFO(back.problem);
    REQUIRE(back.texture.has_value());
    CHECK(back.texture->width() == 64u);
    // Two 5-6-5 ends and two steps between them per 4x4 block.
    CHECK(MaxDifference(gradient, *back.texture) <= 16u);
    // A flat colour is flat.
    const tx::Texture flat = MakeFlatTexture(16, 16, Vector4f{1.0f, 0.5f, 0.0f, 1.0f}, {}, false, true);
    const std::span<const u8> texels = flat.mipData(0);
    CHECK(texels[0] == 255);
    CHECK(texels[1] == 128);
    CHECK(texels[2] == 0);
    CHECK(std::equal(texels.begin(), texels.begin() + 4, texels.end() - 4));
}

TEST_CASE("texture import: a size the games refuse names the nearest", "[texture_import]") {
    CHECK(TextureSizeProblem(64, 64).empty());
    CHECK(TextureSizeProblem(4096, 1).empty());
    const std::string odd = TextureSizeProblem(300, 200);
    INFO(odd);
    CHECK(odd.find("300x200") != std::string::npos);
    CHECK(odd.find("nearest is 256x256") != std::string::npos);
    CHECK(odd.find("256x128") != std::string::npos);
    CHECK(odd.find("512x256") != std::string::npos);
    CHECK(TextureSizeProblem(8192, 512).find("4096x512") != std::string::npos);
    const tx::Texture wrong = MakeFlatTexture(100, 64, Vector4f{1, 1, 1, 1}, {}, false, true);
    const EncodedTexture refused = EncodeImportedTexture(wrong, ".blp");
    CHECK_FALSE(refused);
    CHECK(refused.bytes.empty());
    CHECK(refused.problem.find("128x64") != std::string::npos);
}
