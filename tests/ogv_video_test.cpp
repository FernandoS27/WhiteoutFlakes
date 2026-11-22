// ============================================================================
// The `.ogv` a Warcraft III texture sequence becomes (export/ogv_video.h): what
// the export encodes, the viewer's decoder reads back -- every frame, in order,
// at its rate, its colours within Theora's loss -- and the decoder's budget
// thins a long video without changing its length.
// ============================================================================

#include "export/ogv_video.h"

#include <catch2/catch_test_macros.hpp>

#include <cstdlib>
#include <string>
#include <vector>

using namespace whiteout::flakes;

namespace {

/// @p count frames, each one flat colour of its own.
VideoFrames Flats(u32 count, u32 width, u32 height, f32 fps) {
    VideoFrames video;
    video.width = width;
    video.height = height;
    video.fps = fps;
    for (u32 f = 0; f < count; ++f) {
        std::vector<u8> rgba(usize{width} * height * 4);
        for (usize i = 0; i < rgba.size(); i += 4) {
            rgba[i + 0] = static_cast<u8>(30 + 25 * f);
            rgba[i + 1] = static_cast<u8>(200 - 20 * f);
            rgba[i + 2] = static_cast<u8>(f % 2 == 0 ? 60 : 180);
            rgba[i + 3] = 128;
        }
        video.rgba.push_back(std::move(rgba));
    }
    return video;
}

int Channel(const std::vector<u8>& rgba, usize pixel, int c) {
    return rgba[pixel * 4 + static_cast<usize>(c)];
}

} // namespace

TEST_CASE("an encoded sequence decodes to its frames", "[ogv]") {
    if (!HasVideoCodec())
        SKIP("built without WDX_ENABLE_THEORA");
    const VideoFrames source = Flats(8, 64, 64, 12.0f);
    std::string problem;
    const std::vector<u8> bytes = EncodeOgv(source, 56, problem);
    INFO(problem);
    REQUIRE(!bytes.empty());
    REQUIRE(std::string(bytes.begin(), bytes.begin() + 4) == "OggS");
    // What an export reads back from a video an *Add* wrote.
    CHECK(OgvFrameRate(bytes) == 12.0f);

    const std::optional<VideoFrames> back = DecodeOgv(bytes, 512, usize{64} << 20, problem);
    INFO(problem);
    REQUIRE(back.has_value());
    CHECK(back->width == 64);
    CHECK(back->height == 64);
    CHECK(back->fps == 12.0f);
    REQUIRE(back->rgba.size() == source.rgba.size());
    for (usize f = 0; f < source.rgba.size(); ++f) {
        const usize centre = 32 * 64 + 32;
        for (int c = 0; c < 3; ++c)
            CHECK(std::abs(Channel(back->rgba[f], centre, c) - Channel(source.rgba[f], centre, c)) <= 6);
        // A video has no alpha.
        CHECK(Channel(back->rgba[f], centre, 3) == 255);
    }
}

TEST_CASE("a picture that is not whole blocks keeps its size", "[ogv]") {
    if (!HasVideoCodec())
        SKIP("built without WDX_ENABLE_THEORA");
    std::string problem;
    const std::vector<u8> bytes = EncodeOgv(Flats(3, 40, 24, 30.0f), 48, problem);
    REQUIRE(!bytes.empty());
    const std::optional<VideoFrames> back = DecodeOgv(bytes, 512, usize{64} << 20, problem);
    REQUIRE(back.has_value());
    CHECK(back->width == 40);
    CHECK(back->height == 24);
    CHECK(back->rgba.size() == 3);
}

TEST_CASE("the decoder's budget keeps every n-th frame at 1/n the rate", "[ogv]") {
    if (!HasVideoCodec())
        SKIP("built without WDX_ENABLE_THEORA");
    std::string problem;
    const std::vector<u8> bytes = EncodeOgv(Flats(8, 32, 32, 24.0f), 48, problem);
    REQUIRE(!bytes.empty());
    // Room for three 16x16 frames: halved to the side, then thinned to two
    // strides of four.
    const std::optional<VideoFrames> back = DecodeOgv(bytes, 16, usize{16} * 16 * 4 * 3, problem);
    REQUIRE(back.has_value());
    CHECK(back->width == 16);
    CHECK(back->rgba.size() == 2);
    CHECK(back->fps == 6.0f);
}

TEST_CASE("bytes that are no Theora video say so", "[ogv]") {
    if (!HasVideoCodec())
        SKIP("built without WDX_ENABLE_THEORA");
    const std::vector<u8> junk(256, 7);
    std::string problem;
    CHECK(!DecodeOgv(junk, 512, usize{1} << 20, problem).has_value());
    CHECK(!problem.empty());
}
