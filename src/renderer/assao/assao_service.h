#pragma once

// ============================================================================
// Intel's ASSAO as Blizzard ships it: World of Warcraft 12.1 (`SSAO_Render`
// 0x14355CA90, `ASSAO_Draw` 0x143564700, M2_FLAGS_RE.md §5.1i) and Warcraft III
// (`GxASSAO::Execute` 0x1402BA490). Both games' `ASSAO_UpdateConstants` agree,
// so they share the pass sizes, cb0 and the service that runs the passes of one
// quality level. What differs is in AssaoView: the normals, the depths' mips
// and where the result goes.
// ============================================================================

#include "gfx/gfx.h"
#include "whiteout/flakes/types.h"

#include <array>
#include <vector>

namespace whiteout::flakes::renderer::assao {

/// @brief `ASSAO_Settings`. The defaults are the library's own.
struct AssaoSettings {
    i32 quality = 2; ///< −1, 0, 1 or 3; no game here reaches 2
    f32 radius = 1.2f;
    f32 shadowMultiplier = 1.0f;
    f32 shadowPower = 1.5f;
    f32 shadowClamp = 0.98f;
    f32 horizonAngleThreshold = 0.06f;
    f32 fadeOutFrom = 50.0f;
    f32 fadeOutTo = 300.0f;
    f32 adaptiveQualityLimit = 0.45f;
    f32 sharpness = 0.98f;
    f32 temporalAngleOffset = 0.0f;
    f32 temporalRadiusOffset = 1.0f;
    f32 detailShadowStrength = 0.0f;
    i32 blurPassCount = 2;
    /// Off: the same strength at any depth.
    bool fade = true;
};

/// @brief The pass sizes (`ASSAO_UpdateTextures` 0x143566260): half and quarter
///        round up. The half depths are at least 8×8 above quality 1.
struct AssaoSizes {
    i32 width = 0;
    i32 height = 0;
    i32 halfWidth = 0;
    i32 halfHeight = 0;
    i32 quarterWidth = 0;
    i32 quarterHeight = 0;
    i32 halfDepthWidth = 0;
    i32 halfDepthHeight = 0;
};
AssaoSizes AssaoSizesFor(i32 width, i32 height, i32 quality);

/// @brief cb0 (`ASSAO_UpdateConstants` 0x143566510), 240 bytes, as assao.slang's
///        AssaoConstants reads it.
struct AssaoConstants {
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
    f32 depthScale = 0.0f; ///< the games' Dummy0: takes the depth copy to their units
};
static_assert(sizeof(AssaoConstants) == 240, "AssaoConstants must match assao.slang's");

/// @brief cb0 for pass @p pass. @p p0 and @p p5 are the projection's x and y
///        scales (`_11` and `_22`).
AssaoConstants BuildAssaoConstants(const AssaoSettings& s, const AssaoSizes& sizes, f32 p0, f32 p5,
                                   u32 pass, f32 depthScale);

/// @brief 12.1's magic-normals pass's cb1 (`SSAO_Render` 0x14355CB20): pixel to
///        view ray, then the 25°–50° ramp (`ssaoMagicThresholdLow/High`).
struct SsaoNormalsConstants {
    f32 viewRay[4] = {};
    f32 blend[4] = {};
};
SsaoNormalsConstants BuildSsaoNormalsConstants(i32 width, i32 height, f32 p0, f32 p5);

/// @brief What one frame's AO is drawn from.
struct AssaoView {
    AssaoSettings settings;
    i32 width = 0;
    i32 height = 0;
    f32 p0 = 1.0f;
    f32 p5 = 1.0f;
    f32 depthScale = 1.0f;                                  ///< @ref depth to the settings' units
    gfx::TextureHandle depth = gfx::TextureHandle::Invalid; ///< view depth, linear
    /// View-space normals, packed ×0.5 + 0.5. With @ref magicNormals they face
    /// −z forward, as the WoW prepass writes them, else +z.
    gfx::TextureHandle normals = gfx::TextureHandle::Invalid;
    /// WoW: the depth's own face normal where the drawn one strays from it.
    bool magicNormals = false;
    /// Warcraft III's (and Intel's) depth mips; WoW's are plain averages.
    bool weightedDepthMips = false;
};

/// @brief Where the AO goes. Multiplied into what the target holds, or written
///        over it.
struct AssaoOutput {
    gfx::TextureHandle texture = gfx::TextureHandle::Invalid;
    gfx::Format format = gfx::Format::R16_UNORM;
    bool multiply = false;
};

class AssaoService {
public:
    AssaoService() = default;
    AssaoService(const AssaoService&) = delete;
    AssaoService& operator=(const AssaoService&) = delete;

    void Init(gfx::IGFXDevice& gfx, gfx::GfxApi api);
    void Shutdown();

    /// @brief The AO into @p out, outside any render pass. False when nothing
    ///        could draw.
    bool Run(gfx::IGFXCommandList* cmd, const AssaoView& view, const AssaoOutput& out);

private:
    enum Program : u32 {
        kSsaoNormals,
        kPrepareDepths,
        kPrepareDepthsHalf,
        kPrepareDepthMip,
        kPrepareDepthMipWeighted,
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

    // `ASSAO_CreateTextures` 0x143565A60's set, cleared as 12.1 clears it when it
    // has just been made.
    struct Targets {
        AssaoSizes sizes{};
        i32 quality = 0;
        std::array<gfx::TextureHandle, 4> halfDepths{};
        std::array<gfx::TextureHandle, 2> pingPong{};
        gfx::TextureHandle finals = gfx::TextureHandle::Invalid;
        std::array<gfx::TextureHandle, 2> importance{};
        gfx::TextureHandle loads = gfx::TextureHandle::Invalid;
        gfx::TextureHandle loadCounter = gfx::TextureHandle::Invalid; ///< 1x1, their sum
        gfx::TextureHandle magicNormals = gfx::TextureHandle::Invalid;
        bool clearPending = true;
        u64 lastUse = 0;
    };
    struct ApplyPipeline {
        Program program = kApply;
        gfx::Format format = gfx::Format::Unknown;
        bool multiply = false;
        gfx::PipelineHandle pipeline = gfx::PipelineHandle::Invalid;
    };

    Targets* Ensure(const AssaoSizes& sizes, i32 quality, bool magicNormals);
    void Destroy(Targets& t);
    gfx::PipelineHandle Pipeline(Program p);
    gfx::PipelineHandle ApplyTo(Program p, const AssaoOutput& out);
    gfx::PipelineHandle Create(Program p, const AssaoOutput* out);
    void Draw(gfx::IGFXCommandList* cmd, gfx::PipelineHandle pipeline, i32 width, i32 height);
    void Constants(const AssaoView& view, const AssaoSizes& sizes, u32 pass);

    gfx::IGFXDevice* gfx_ = nullptr;
    gfx::ShaderHandle vs_ = gfx::ShaderHandle::Invalid;
    std::array<gfx::ShaderHandle, kProgramCount> ps_{};
    std::array<gfx::PipelineHandle, kProgramCount> pso_{};
    std::vector<ApplyPipeline> applies_; ///< the apply programs', one per output
    gfx::BufferHandle cb_ = gfx::BufferHandle::Invalid;      ///< cb0, mapped per pass
    gfx::BufferHandle magicCb_ = gfx::BufferHandle::Invalid; ///< the magic normals' cb1
    gfx::SamplerHandle pointClamp_ = gfx::SamplerHandle::Invalid;
    gfx::SamplerHandle linearClamp_ = gfx::SamplerHandle::Invalid;
    gfx::SamplerHandle pointMirror_ = gfx::SamplerHandle::Invalid;

    // One per frame size, so split views and thumbnails do not rebuild each
    // other's; the least used goes first.
    std::vector<Targets> targets_;
    u64 runs_ = 0;
};

} // namespace whiteout::flakes::renderer::assao
