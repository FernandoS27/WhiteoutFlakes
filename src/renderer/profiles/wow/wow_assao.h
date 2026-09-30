#pragma once

// ============================================================================
// World of Warcraft 12.1's ASSAO (`SSAO_Render` 0x14355CA90, `ASSAO_Draw`
// 0x143564700, M2_FLAGS_RE.md §5.1i): the settings `SSAO_Render` hands it, its
// cb0 per pass, and WowAssaoService, which runs the magic normals and the
// passes of one quality level into the full-size R16 AO the shadow mask reads.
// ============================================================================

#include "gfx/gfx.h"
#include "renderer/profiles/wow/wow_zone_light.h"
#include "whiteout/flakes/types.h"

#include <array>

namespace whiteout::flakes::renderer::profiles::wow {

/// @brief `ASSAO_Settings` (0x144569450) as `SSAO_Render` fills it: the
///        `assao*` CVars, whose defaults these are.
struct WowAssaoSettings {
    i32 quality = 3; ///< WowAssaoQuality(ssao)
    f32 radius = 1.85f;
    f32 shadowMultiplier = 1.1f;
    f32 shadowPower = 1.34f;
    f32 shadowClamp = 0.98f;
    f32 horizonAngleThreshold = 0.4f;
    f32 fadeOutFrom = 50.0f;
    f32 fadeOutTo = 300.0f;
    f32 adaptiveQualityLimit = 0.45f;
    f32 sharpness = 0.98f;
    f32 temporalAngleOffset = 0.0f;
    f32 temporalRadiusOffset = 1.0f;
    f32 detailShadowStrength = 0.0f;
};

/// @brief The settings for `SSAO` @p ssao (1-4), with @p light's `SSAOSettings`
///        row, when it has one, over the radius, multiplier, power and clamp.
WowAssaoSettings WowAssaoSettingsFor(u32 ssao, const WowZoneLight& light);

/// @brief The pass sizes (`ASSAO_UpdateTextures` 0x143566260): half and quarter
///        round up. The half depths are at least 8×8 above quality 1.
struct WowAssaoSizes {
    i32 width = 0;
    i32 height = 0;
    i32 halfWidth = 0;
    i32 halfHeight = 0;
    i32 quarterWidth = 0;
    i32 quarterHeight = 0;
    i32 halfDepthWidth = 0;
    i32 halfDepthHeight = 0;
};
WowAssaoSizes WowAssaoSizesFor(i32 width, i32 height, i32 quality);

/// @brief 12.1's cb0 (`ASSAO_UpdateConstants` 0x143566510), 240 bytes, as
///        wow_assao.slang's AssaoConstants reads it.
struct WowAssaoConstants {
    f32 viewportPixelSize[2] = {};
    f32 halfViewportPixelSize[2] = {};
    f32 depthUnpackConsts[2] = {}; ///< unread by every program
    f32 cameraTanHalfFov[2] = {};  ///< unread by every program
    f32 ndcToViewMul[2] = {};
    f32 ndcToViewAdd[2] = {};
    i32 perPassFullResCoordOffset[2] = {};
    f32 perPassFullResUVOffset[2] = {};
    f32 viewport2xPixelSize[2] = {};
    f32 viewport2xPixelSize_x_025[2] = {};
    f32 effectRadius = 0.0f;
    f32 effectShadowStrength = 0.0f;
    f32 effectShadowPow = 0.0f;
    f32 effectShadowClamp = 0.0f;
    f32 effectFadeOutMul = 0.0f;
    f32 effectFadeOutAdd = 0.0f;
    f32 effectHorizonAngleThreshold = 0.0f;
    f32 effectSamplingRadiusNearLimitRec = 0.0f;
    f32 depthPrecisionOffsetMod = 0.0f;
    f32 negRecEffectRadius = 0.0f;
    f32 loadCounterAvgDiv = 0.0f;
    f32 adaptiveSampleCountLimit = 0.0f;
    f32 invSharpness = 0.0f;
    i32 passIndex = 0;
    f32 quarterResPixelSize[2] = {};
    f32 patternRotScaleMatrices[5][4] = {};
    f32 normalsUnpackMul = 0.0f;
    f32 normalsUnpackAdd = 0.0f;
    f32 detailAoStrength = 0.0f;
    f32 yardsPerUnit = 0.0f; ///< 12.1's Dummy0: the depth copy is in renderer units
};
static_assert(sizeof(WowAssaoConstants) == 240, "WowAssaoConstants must match AssaoConstants");

/// @brief cb0 for pass @p pass. @p p0 and @p p5 are the projection's x and y
///        scales (12.1's `_11` and `_22`).
WowAssaoConstants WowBuildAssaoConstants(const WowAssaoSettings& s, const WowAssaoSizes& sizes, f32 p0,
                                         f32 p5, u32 pass, f32 yardsPerUnit);

/// @brief The magic-normals pass's cb1 (`SSAO_Render` 0x14355CB20): pixel to
///        view ray, then the 25°–50° ramp (`ssaoMagicThresholdLow/High`).
struct WowSsaoNormalsConstants {
    f32 viewRay[4] = {};
    f32 blend[4] = {};
};
WowSsaoNormalsConstants WowBuildSsaoNormalsConstants(i32 width, i32 height, f32 p0, f32 p5);

/// @brief What one frame's AO is drawn from.
struct WowAssaoView {
    WowAssaoSettings settings;
    i32 width = 0;
    i32 height = 0;
    f32 p0 = 1.0f;
    f32 p5 = 1.0f;
    f32 unitsPerYard = 1.0f;
    gfx::TextureHandle depthCopy = gfx::TextureHandle::Invalid; ///< view depth, renderer units
    gfx::TextureHandle normals = gfx::TextureHandle::Invalid;   ///< the prepass normals
};

class WowAssaoService {
public:
    /// 12.1's AO target, R16Unorm at the prepass's size.
    static constexpr gfx::Format kFormat = gfx::Format::R16_UNORM;

    WowAssaoService() = default;
    WowAssaoService(const WowAssaoService&) = delete;
    WowAssaoService& operator=(const WowAssaoService&) = delete;

    void Init(gfx::IGFXDevice& gfx, gfx::GfxApi api);
    void Shutdown();

    /// @brief The AO into @p ao, outside any render pass. False when nothing
    ///        could draw.
    bool Run(gfx::IGFXCommandList* cmd, const WowAssaoView& view, gfx::TextureHandle ao);

private:
    enum Program : u32 {
        kSsaoNormals,
        kPrepareDepths,
        kPrepareDepthsHalf,
        kPrepareDepthMip,
        kGenerateQ0,
        kGenerateQ1,
        kGenerateQ3Base,
        kGenerateQ3,
        kSmartBlur,
        kNonSmartBlur,
        kApply,
        kNonSmartApply,
        kNonSmartHalfApply,
        kImportanceMap,
        kImportanceMapA,
        kImportanceMapB,
        kLoadCounter,
        kProgramCount,
    };

    bool Ensure(const WowAssaoSizes& sizes, i32 quality);
    void DestroyTextures();
    gfx::PipelineHandle Pipeline(Program p);
    void Draw(gfx::IGFXCommandList* cmd, Program p, i32 width, i32 height);
    void Constants(const WowAssaoView& view, const WowAssaoSizes& sizes, u32 pass);

    gfx::IGFXDevice* gfx_ = nullptr;
    gfx::ShaderHandle vs_ = gfx::ShaderHandle::Invalid;
    std::array<gfx::ShaderHandle, kProgramCount> ps_{};
    std::array<gfx::PipelineHandle, kProgramCount> pso_{};
    gfx::BufferHandle cb_ = gfx::BufferHandle::Invalid;      ///< cb0, mapped per pass
    gfx::BufferHandle magicCb_ = gfx::BufferHandle::Invalid; ///< the magic normals' cb1
    gfx::SamplerHandle pointClamp_ = gfx::SamplerHandle::Invalid;
    gfx::SamplerHandle linearClamp_ = gfx::SamplerHandle::Invalid;
    gfx::SamplerHandle pointMirror_ = gfx::SamplerHandle::Invalid;

    // `ASSAO_CreateTextures` 0x143565A60's set, rebuilt when the size or the
    // quality changes and cleared as 12.1 clears it then.
    WowAssaoSizes sizes_{};
    i32 quality_ = -2;
    std::array<gfx::TextureHandle, 4> halfDepths_{};
    std::array<gfx::TextureHandle, 2> pingPong_{};
    gfx::TextureHandle finals_ = gfx::TextureHandle::Invalid;
    std::array<gfx::TextureHandle, 2> importance_{};
    gfx::TextureHandle loads_ = gfx::TextureHandle::Invalid;
    gfx::TextureHandle loadCounter_ = gfx::TextureHandle::Invalid; ///< 1x1, their sum
    gfx::TextureHandle magicNormals_ = gfx::TextureHandle::Invalid;
    bool clearPending_ = false;
};

} // namespace whiteout::flakes::renderer::profiles::wow
