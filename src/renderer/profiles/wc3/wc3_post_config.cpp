#include "renderer/profiles/wc3/wc3_post_config.h"

#include "io/wc3/text_lines.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <string>
#include <string_view>

namespace whiteout::flakes::renderer::profiles::wc3 {

namespace {

struct Reader {
    std::string_view key;
    const char* text;

    void Read(std::string_view name, f32& out) const {
        if (io::SameNoCase(key, name))
            out = std::strtof(text, nullptr);
    }
    void Read(std::string_view name, i32& out) const {
        if (io::SameNoCase(key, name))
            out = static_cast<i32>(std::strtol(text, nullptr, 10));
    }
    void Read(std::string_view name, bool& out) const {
        if (io::SameNoCase(key, name))
            out = std::strtol(text, nullptr, 10) != 0;
    }
};

void ReadBloom(const Reader& r, Wc3BloomValues& out) {
    r.Read("BloomThreshold", out.threshold);
    r.Read("BlurAmount", out.blurAmount);
    r.Read("BloomIntensity", out.intensity);
    r.Read("BaseIntensity", out.baseIntensity);
    r.Read("BloomSaturation", out.saturation);
    r.Read("BaseSaturation", out.baseSaturation);
}

void ReadAssao(const Reader& r, Wc3AssaoValues& out) {
    r.Read("Enabled", out.enabled);
    r.Read("Radius", out.radius);
    r.Read("ShadowMultiplier", out.shadowMultiplier);
    r.Read("ShadowPower", out.shadowPower);
    r.Read("ShadowClamp", out.shadowClamp);
    r.Read("HorizonAngleThreshold", out.horizonAngleThreshold);
    r.Read("FadeOutFrom", out.fadeOutFrom);
    r.Read("FadeOutTo", out.fadeOutTo);
    r.Read("QualityLevel", out.qualityLevel);
    r.Read("AdaptiveQualityLimit", out.adaptiveQualityLimit);
    r.Read("BlurPassCount", out.blurPassCount);
    r.Read("Sharpness", out.sharpness);
    r.Read("TemporalSupersamplingAngleOffset", out.temporalAngleOffset);
    r.Read("TemporalSupersamplingRadiusOffset", out.temporalRadiusOffset);
    r.Read("DetailShadowStrength", out.detailShadowStrength);
    r.Read("PortraitDetailShadowStrength", out.portraitDetailShadowStrength);
}

} // namespace

void Wc3PostConfig::Apply(std::span<const u8> file) {
    std::string section;
    io::ForEachLine(file, [&](std::string_view line) {
        if (line.front() == '[') {
            section = line.substr(1, line.find(']') - 1);
            return;
        }
        const auto eq = line.find('=');
        if (eq == std::string_view::npos)
            return;
        const std::string value(line.substr(eq + 1));
        const Reader r{io::TrimEnd(line.substr(0, eq)), value.c_str()};
        if (io::SameNoCase(section, "Bloom")) {
            r.Read("Enabled", bloomEnabled);
            r.Read("BlurSampleCount", blurSampleCount);
            ReadBloom(r, bloom);
        } else if (io::SameNoCase(section, "PortraitBloom")) {
            ReadBloom(r, portraitBloom);
        } else if (io::SameNoCase(section, "Tonemap")) {
            r.Read("Enabled", tonemap);
            r.Read("Exposure", exposure);
        } else if (io::SameNoCase(section, "Texture")) {
            r.Read("NormalMapStrength", normalMapStrength);
        } else if (io::SameNoCase(section, "ASSAO")) {
            ReadAssao(r, assao);
        }
    });
}

assao::AssaoSettings Wc3AssaoSettingsFor(const Wc3AssaoValues& values, i32 width, i32 height, bool portrait) {
    constexpr i64 kMostPixelsAtFullQuality = 0x384000;
    assao::AssaoSettings s;
    // The library's levels: 2 is a fixed-tap one the game never picks and the
    // service does not have.
    s.quality = values.qualityLevel >= 2 ? 3 : std::max(values.qualityLevel, -1);
    if (static_cast<i64>(width) * height > kMostPixelsAtFullQuality)
        s.quality = std::min(s.quality, 1);
    s.radius = values.radius;
    s.shadowMultiplier = values.shadowMultiplier;
    s.shadowPower = values.shadowPower;
    s.shadowClamp = values.shadowClamp;
    s.horizonAngleThreshold = values.horizonAngleThreshold;
    s.fadeOutFrom = values.fadeOutFrom;
    s.fadeOutTo = values.fadeOutTo;
    s.adaptiveQualityLimit = values.adaptiveQualityLimit;
    s.sharpness = values.sharpness;
    s.temporalAngleOffset = values.temporalAngleOffset;
    s.temporalRadiusOffset = values.temporalRadiusOffset;
    s.detailShadowStrength = portrait ? values.portraitDetailShadowStrength : values.detailShadowStrength;
    s.blurPassCount = values.blurPassCount;
    return s;
}

Wc3SceneSize Wc3SceneSizeFor(i32 width, i32 height, i32 percent) {
    constexpr i32 kMostOnASide = 8192;
    const i32 side = std::max(width, height);
    if (percent <= 100 || side <= 0 || side >= kMostOnASide)
        return {width, height};
    const f64 scale = std::min(percent / 100.0, static_cast<f64>(kMostOnASide) / side);
    return {std::max(1, static_cast<i32>(std::lround(width * scale))),
            std::max(1, static_cast<i32>(std::lround(height * scale)))};
}

} // namespace whiteout::flakes::renderer::profiles::wc3
