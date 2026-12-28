// Warcraft III's post-processing file (profiles/wc3/wc3_post_config.h): what a
// session without an install takes, how a file's values lay over it, and a
// map's over that.

#include <catch2/catch_test_macros.hpp>

#include "renderer/profiles/wc3/wc3_post_config.h"

#include <string_view>

using whiteout::flakes::i32;
using whiteout::flakes::u8;
using whiteout::flakes::renderer::profiles::wc3::Wc3PostConfig;
using whiteout::flakes::renderer::profiles::wc3::Wc3SceneSize;
using whiteout::flakes::renderer::profiles::wc3::Wc3SceneSizeFor;

namespace {

void Apply(Wc3PostConfig& config, std::string_view text) {
    config.Apply({reinterpret_cast<const u8*>(text.data()), text.size()});
}

} // namespace

TEST_CASE("without a file the shipped values stand", "[wc3][post]") {
    const Wc3PostConfig c;
    CHECK_FALSE(c.bloomEnabled);
    CHECK_FALSE(c.tonemap);
    CHECK(c.normalMapStrength == 0.8f);
    CHECK(c.blurSampleCount == 12);
    CHECK(c.bloom.threshold == 0.72f);
    CHECK(c.portraitBloom.threshold == 0.71f);
    CHECK(c.portraitBloom.intensity == 1.18f);
    CHECK(c.portraitBloom.saturation == 1.3f);
    CHECK(c.assao.enabled);
    CHECK(c.assao.radius == 40.0f);
    CHECK(c.assao.qualityLevel == 3);
    CHECK(c.assao.fadeOutFrom == 1300.0f);
    CHECK(c.assao.fadeOutTo == 0.0f);
}

TEST_CASE("each key is read in its own section", "[wc3][post]") {
    Wc3PostConfig c;
    Apply(c, "\xEF\xBB\xBF// a comment\r\n"
             "[ASSAO]\r\nEnabled=0\r\nRadius=25\r\nQualityLevel=1\r\nBlurPassCount=4\r\n"
             "PortraitDetailShadowStrength=2.5\r\n"
             "\r\n"
             "[Bloom]\r\nBloomThreshold=0.5\r\nEnabled=1\r\nBlurSampleCount=9\r\n"
             "[PortraitBloom]\r\nBloomThreshold=0.25\r\nBlurAmount=2\r\n"
             "[Tonemap]\r\nEnabled=1\r\nExposure=1.5\r\n"
             "[Texture]\r\nNormalMapStrength=0.6\r\n"
             "[Elsewhere]\r\nRadius=99\r\nBloomThreshold=9\r\n");
    CHECK_FALSE(c.assao.enabled);
    CHECK(c.assao.radius == 25.0f);
    CHECK(c.assao.qualityLevel == 1);
    CHECK(c.assao.blurPassCount == 4);
    CHECK(c.assao.portraitDetailShadowStrength == 2.5f);
    CHECK(c.bloomEnabled);
    CHECK(c.bloom.threshold == 0.5f);
    CHECK(c.blurSampleCount == 9);
    CHECK(c.portraitBloom.threshold == 0.25f);
    CHECK(c.portraitBloom.blurAmount == 2.0f);
    CHECK(c.tonemap);
    CHECK(c.exposure == 1.5f);
    CHECK(c.normalMapStrength == 0.6f);
    // What it leaves out stays the shipped file's.
    CHECK(c.assao.shadowPower == 5.0f);
    CHECK(c.bloom.intensity == 0.9f);
}

TEST_CASE("a supersampled scene keeps the window's proportions and a backend's limit",
          "[wc3][post]") {
    const auto is = [](Wc3SceneSize s, i32 w, i32 h) { return s.width == w && s.height == h; };
    CHECK(is(Wc3SceneSizeFor(1920, 1080, 100), 1920, 1080));
    CHECK(is(Wc3SceneSizeFor(1920, 1080, 200), 3840, 2160));
    CHECK(is(Wc3SceneSizeFor(333, 77, 150), 500, 116));
    CHECK(is(Wc3SceneSizeFor(5120, 2880, 200), 8192, 4608));
    CHECK(is(Wc3SceneSizeFor(9000, 100, 200), 9000, 100));
    CHECK(is(Wc3SceneSizeFor(0, 0, 200), 0, 0));
}

TEST_CASE("a map's file lays over the install's", "[wc3][post]") {
    Wc3PostConfig c;
    Apply(c, "[Bloom]\nBloomThreshold=0.5\nBloomIntensity=2\n");
    Apply(c, "[bloom]\nbloomthreshold = 0.9\nnot a key\n=\n");
    CHECK(c.bloom.threshold == 0.9f);
    CHECK(c.bloom.intensity == 2.0f);
}
