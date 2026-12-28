#pragma once

// ============================================================================
// Warcraft III's post-processing values: `PostProcessingConfig.txt` at the root
// of the install, and a map's own `PostProcessing.txt` over it (0x141370D60).
// The defaults are the shipped file's, so a session without an install looks
// the same.
// ============================================================================

#include "renderer/assao/assao_service.h"
#include "whiteout/flakes/types.h"

#include <span>

namespace whiteout::flakes::renderer::profiles::wc3 {

/// `[Bloom]` for the world, `[PortraitBloom]` for a portrait.
struct Wc3BloomValues {
    f32 threshold = 0.72f;
    f32 blurAmount = 3.75f;
    f32 intensity = 0.9f;
    f32 baseIntensity = 1.0f;
    f32 saturation = 1.0f;
    f32 baseSaturation = 1.0f;
};

/// `[ASSAO]`. The fade is linear in view depth: none at @ref fadeOutTo, full
/// from @ref fadeOutFrom on.
struct Wc3AssaoValues {
    bool enabled = true;
    f32 radius = 40.0f;
    f32 shadowMultiplier = 1.2f;
    f32 shadowPower = 5.0f;
    f32 shadowClamp = 1.0f;
    f32 horizonAngleThreshold = 0.5f;
    f32 fadeOutFrom = 1300.0f;
    f32 fadeOutTo = 0.0f;
    i32 qualityLevel = 3;
    f32 adaptiveQualityLimit = 0.45f;
    i32 blurPassCount = 2;
    f32 sharpness = 1.0f;
    f32 temporalAngleOffset = 0.0f;
    f32 temporalRadiusOffset = 0.5f;
    f32 detailShadowStrength = 1.0f;
    f32 portraitDetailShadowStrength = 5.0f;
};

struct Wc3PostConfig {
    bool bloomEnabled = false;
    i32 blurSampleCount = 12;
    Wc3BloomValues bloom;
    Wc3BloomValues portraitBloom{.threshold = 0.71f, .blurAmount = 1.5f, .intensity = 1.18f, .saturation = 1.3f};
    bool tonemap = false;
    f32 exposure = 1.0f;
    f32 normalMapStrength = 0.8f;
    Wc3AssaoValues assao;

    const Wc3BloomValues& BloomFor(bool portrait) const {
        return portrait ? portraitBloom : bloom;
    }

    /// Lays the values @p file states over these; what it leaves out stays.
    void Apply(std::span<const u8> file);
};

/// What `GxASSAO::Execute` (0x1402BA490) runs with for @p width × @p height
/// pixels: quality 1 past 3,686,400 of them, and a portrait's own detail.
assao::AssaoSettings Wc3AssaoSettingsFor(const Wc3AssaoValues& values, i32 width, i32 height, bool portrait);

/// The scene's size behind a @p width × @p height output at @p percent of it,
/// 100 or more. The longer side stops at 8192, which every backend can hold;
/// both keep the output's proportions.
struct Wc3SceneSize {
    i32 width = 0;
    i32 height = 0;
};
Wc3SceneSize Wc3SceneSizeFor(i32 width, i32 height, i32 percent);

} // namespace whiteout::flakes::renderer::profiles::wc3
