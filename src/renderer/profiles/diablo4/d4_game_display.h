#pragma once

// D4GameDisplay — route B's tone map (D4_ROUTE_B_PLAN.md P14).
//
// The game's display map in place of d4_tonemap.slang: `PostFX Build CLUT
// BT709` builds the 64³ table from the weather's grading table (as both of the
// program's) at the SDR defaults, and `PostFX ToneMap DisplayMap` maps the HDR
// scene through it at the weather's exposure and white level, bloom, vignette,
// chromatic aberration and dither off (§10.3 Q4), into an RGBA16F target of
// its own. Present then lays that into the output (d4_game_display.slang).
//
// Given the module (d4_retail_programs.h, D4_EXACT_SHADERS_PLAN.md P21), our
// own exact programs run both on any backend: the CLUT's compute program as a
// pixel program drawn into the table a slice at a time.

#include "core/d4_display.h"
#include "gfx/gfx.h"
#include "whiteout/flakes/types.h"

#include <functional>
#include <map>
#include <memory>

namespace whiteout::flakes::renderer::profiles::diablo4 {

struct D4GameLightPrograms;
struct D4Grading;
class D4RetailPrograms;

class D4GameDisplay {
public:
    static constexpr gfx::Format kMappedFormat = gfx::Format::R16G16B16A16_FLOAT;

    /// @param device the device, asked at each use: it can come and go.
    explicit D4GameDisplay(std::function<gfx::IGFXDevice*()> device);
    ~D4GameDisplay();
    D4GameDisplay(const D4GameDisplay&) = delete;
    D4GameDisplay& operator=(const D4GameDisplay&) = delete;

    /// @brief Destroy every GPU object while the device is alive.
    void ReleaseGpu();

    /// What a weather maps by.
    struct Tone {
        f32 exposure = 1.0f; ///< 2^EV / 8.
        f32 whiteLevel = core::kD4WhiteLevel;
        std::shared_ptr<const D4Grading> grading; ///< Null for the game's identity table.
    };
    /// @brief Map @p scene (unexposed, @p width x @p height) by @p tone into
    ///        Mapped(), through the game's programs or, given @p module, its
    ///        slots; false when the programs cannot run.
    bool Map(const D4GameLightPrograms& programs, gfx::TextureHandle scene, i32 width, i32 height, const Tone& tone,
             D4RetailPrograms* module = nullptr);

    /// Linear display colour, the last Map's.
    gfx::TextureHandle Mapped() const {
        return mapped_;
    }

    /// The 64³ grading table; Invalid before the first Map builds it.
    gfx::TextureHandle Clut() const {
        return clut_;
    }

    /// The game's `Sharpen` preference's default.
    static constexpr f32 kSharpen = 0.3f;

    /// @brief Lay Mapped() into the open pass's one target, of @p format,
    ///        encoding sRGB unless @p encodesOnWrite, sharpened by @p sharpen
    ///        first (`PostFX Sharpen`); 0 leaves it.
    bool Present(gfx::Format format, bool encodesOnWrite, f32 sharpen);

private:
    bool Init(bool module);
    bool MakeClut(const D4GameLightPrograms& programs, const std::shared_ptr<const D4Grading>& grading,
                  D4RetailPrograms* module);
    bool MakePipelines(const D4GameLightPrograms& programs, D4RetailPrograms* module);
    bool DispatchClut(const D4GameLightPrograms& programs);
    bool BuildClutSlices(const D4GameLightPrograms& programs);
    gfx::SamplerHandle SamplerFor(i32 engineId);

    std::function<gfx::IGFXDevice*()> device_;
    bool initTried_ = false;
    const D4GameLightPrograms* builtFor_ = nullptr;
    bool builtModule_ = false;
    std::shared_ptr<const D4Grading> gradedBy_;
    i32 width_ = 0;
    i32 height_ = 0;
    gfx::TextureHandle mapped_ = gfx::TextureHandle::Invalid;
    gfx::TextureHandle grading_ = gfx::TextureHandle::Invalid;
    gfx::TextureHandle clut_ = gfx::TextureHandle::Invalid;
    /// 1 x 1: the exposure the program reads, and black for the bloom and the
    /// blue noise.
    gfx::TextureHandle exposure_ = gfx::TextureHandle::Invalid;
    f32 exposureValue_ = -1.0f;
    gfx::TextureHandle black_ = gfx::TextureHandle::Invalid;
    gfx::BufferHandle cbStatic_ = gfx::BufferHandle::Invalid;
    gfx::BufferHandle cbCommon_ = gfx::BufferHandle::Invalid;
    gfx::BufferHandle cbOther_ = gfx::BufferHandle::Invalid;
    /// The module's b1: b1 and b4 in D4ModuleDrawCb.
    gfx::BufferHandle cbDraw_ = gfx::BufferHandle::Invalid;
    gfx::BufferHandle presentCb_ = gfx::BufferHandle::Invalid;
    /// The game's programs; the module's are its bundles'.
    gfx::ShaderHandle clutCs_ = gfx::ShaderHandle::Invalid;
    gfx::ShaderHandle mapVs_ = gfx::ShaderHandle::Invalid;
    gfx::ShaderHandle mapPs_ = gfx::ShaderHandle::Invalid;
    gfx::PipelineHandle clutPso_ = gfx::PipelineHandle::Invalid;
    gfx::PipelineHandle mapPso_ = gfx::PipelineHandle::Invalid;
    gfx::ShaderHandle presentVs_ = gfx::ShaderHandle::Invalid;
    gfx::ShaderHandle presentPs_ = gfx::ShaderHandle::Invalid;
    std::map<gfx::Format, gfx::PipelineHandle> presentPsos_;
    std::map<i32, gfx::SamplerHandle> samplers_;
};

} // namespace whiteout::flakes::renderer::profiles::diablo4
