#pragma once

// GtaoService — owns the GTAO ambient-occlusion post-process state and
// drives its two passes per frame (compute AO into target.aoBuffer,
// then modulate target.hdrColor in place via load-op + multiplicative
// blend). HD-only; SD frames skip the service entirely.
//
// Lifecycle mirrors ShadowService: Init at gfx-device creation, Shutdown
// before the device drops, Run once per frame between the HD opaque
// pass's EndRenderPass and the tonemap pass. Resources (shaders, PSOs,
// CB, sampler) live for the lifetime of the device; they're rebuilt
// lazily when the AO format or HDR format the PSO was matched against
// changes (e.g. swap-chain reformat).

#include "gfx/gfx.h"
#include "whiteout/flakes/types.h"

namespace whiteout::flakes::renderer {
struct RenderTarget;
}

namespace whiteout::flakes::renderer::gtao {

// Slice/step quality presets. Values index the per-PSO shader handle
// arrays in GtaoService; keep contiguous and starting at 0.
enum class Quality : u32 {
    Low = 0,    // 2 slices × 2 steps  — cheapest, visible banding.
    Medium = 1, // 4 slices × 4 steps  — default, matches V1.
    High = 2,   // 8 slices × 8 steps  — smoothest, ~4× cost of medium.
    Count = 3,
};

struct GtaoParams {
    bool enabled = true;
    // World-space sample radius in scene units. Larger → bigger creases,
    // more cross-pixel coherence in the result.
    f32 radius = 1.5f;
    // Post-integral power. 1.0 = linear; >1 darkens AO; <1 lightens.
    f32 intensity = 1.5f;
    // Falloff distance multiplier — samples past `radius * falloff`
    // contribute zero occlusion. Tunes how aggressively far samples
    // are dropped to avoid haloing.
    f32 falloff = 1.0f;
    // Debug visualisation mode passed to the apply pass:
    //   0 — multiply AO into HDR (production)
    //   1 — write vec3(ao) — replaces HDR colour with the AO factor
    //   2 — write vec3(1-ao) — shows occlusion as brightness
    u32 debugMode = 0;
    // Bent-normal IBL boost strength (additive blend after Apply). 0 = pass
    // disabled (no-op). Small values (~0.05) recover lost indirect light
    // from skylight along the bent normal direction without overdriving.
    f32 bentBoost = 0.0f;
};

class GtaoService {
public:
    GtaoService() = default;
    ~GtaoService() = default;

    GtaoService(const GtaoService&) = delete;
    GtaoService& operator=(const GtaoService&) = delete;

    // gfx + api give us the device handle and the active backend so the
    // right embedded shader bytecode variant is selected. Safe to call
    // with api=Unknown — Init becomes a no-op and IsReady() stays false.
    void Init(gfx::IGFXDevice& gfx, gfx::GfxApi api);
    void Shutdown();

    void SetParams(const GtaoParams& p) {
        params_ = p;
    }
    const GtaoParams& Params() const {
        return params_;
    }
    void SetEnabled(bool on) {
        params_.enabled = on;
    }
    bool IsEnabled() const {
        return params_.enabled && IsReady();
    }

    void SetQuality(Quality q) {
        quality_ = q;
    }
    Quality GetQuality() const {
        return quality_;
    }

    // "AO Only" debug view — apply pass writes the AO factor directly to
    // hdrColor instead of modulating the scene colour through a multiplicative
    // blend. Driven from the host's HdDebugMode toggle.
    void SetDebugAoOnly(bool on) {
        debugAoOnly_ = on;
    }
    // Off for a frame that reads the AO itself rather than having it
    // multiplied into the scene (StarCraft II's screen mask): Run stops after
    // the AO buffer.
    void SetApplyEnabled(bool on) {
        applyEnabled_ = on;
    }
    bool IsReady() const {
        return gfx_ != nullptr && shadersReady_;
    }

    // One frame's worth of GTAO. Runs:
    //   1. Main pass: reads target.linearDepth + target.normalBuffer SRVs,
    //      writes the AO factor to target.aoBuffer.
    //   2. Apply pass: opens target.hdrColor with loadOp=Load, reads
    //      target.aoBuffer, multiplies into the HDR colour in-place via
    //      a DST*SRC blend.
    //
    // `view` / `proj` come from the same camera that built the HD opaque
    // pass — needed for view-space reconstruction. `frameIndex` rotates
    // the per-pixel jitter so the noise pattern decorrelates over time.
    void Run(gfx::IGFXCommandList* cmd, RenderTarget& target, const Matrix44f& view,
             const Matrix44f& proj, u32 frameIndex);

    // Inputs for the post-process IBL boost pass.
    // The IBL probe pair + transition lerp mirror what the BLS lit pass
    // would have used for diffuse irradiance; we approximate that sample
    // along the bent normal direction and additively contribute it back
    // into hdrColor.
    struct IblBoostInputs {
        gfx::TextureHandle iblFrom = gfx::TextureHandle::Invalid;
        gfx::TextureHandle iblTo = gfx::TextureHandle::Invalid;
        gfx::SamplerHandle iblSampler = gfx::SamplerHandle::Invalid;
        f32 envFromMipEnd = 0.0f;
        f32 envToMipEnd = 0.0f;
        f32 envTransitionT = 0.0f;
    };

    // Post-process IBL boost: additively blends `iblDiffuse(bentN) *
    // (1-ao) * strength` into hdrColor. Call after Run() and only when
    // params_.bentBoost > 0. Requires bent-normal + AO buffers populated
    // by Run() and a valid IBL probe pair from the caller.
    void RunIblBoost(gfx::IGFXCommandList* cmd, const RenderTarget& target,
                     const IblBoostInputs& in);

    // Invalidate the temporal history for every target. Call when the
    // previous frame's AO is no longer a valid prior — viewport resize,
    // render-mode flip, model reload, camera teleport. The temporal state
    // now lives per-target (RenderTarget::gtao); bumping this generation
    // makes every target's stored history stale on its next Run(), which
    // forces alpha=1 (current-only) instead of EMA-blending against data
    // that would otherwise smear an unrelated frame's AO across the new
    // scene for ~10 frames before EMA converges.
    void ResetHistory() {
        ++historyGen_;
    }

private:
    void EnsurePsos(gfx::Format aoFmt, gfx::Format hdrFmt, gfx::Format linearDepthFmt);

    gfx::IGFXDevice* gfx_ = nullptr;
    gfx::GfxApi api_ = gfx::GfxApi::D3D12;

    gfx::ShaderHandle vs_ = gfx::ShaderHandle::Invalid;
    gfx::ShaderHandle mainPs_[static_cast<u32>(Quality::Count)] = {
        gfx::ShaderHandle::Invalid, gfx::ShaderHandle::Invalid, gfx::ShaderHandle::Invalid};
    gfx::ShaderHandle denoisePs_ = gfx::ShaderHandle::Invalid;
    gfx::ShaderHandle temporalPs_ = gfx::ShaderHandle::Invalid;
    gfx::ShaderHandle iblBoostPs_ = gfx::ShaderHandle::Invalid;
    gfx::ShaderHandle depthCopyPs_ = gfx::ShaderHandle::Invalid;
    gfx::ShaderHandle applyPs_ = gfx::ShaderHandle::Invalid;

    gfx::PipelineHandle mainPso_[static_cast<u32>(Quality::Count)] = {
        gfx::PipelineHandle::Invalid, gfx::PipelineHandle::Invalid,
        gfx::PipelineHandle::Invalid};
    gfx::PipelineHandle denoisePso_ = gfx::PipelineHandle::Invalid;
    gfx::PipelineHandle temporalPso_ = gfx::PipelineHandle::Invalid;
    gfx::PipelineHandle iblBoostPso_ = gfx::PipelineHandle::Invalid;
    gfx::PipelineHandle depthCopyPso_ = gfx::PipelineHandle::Invalid;
    gfx::PipelineHandle applyPso_ = gfx::PipelineHandle::Invalid;
    gfx::PipelineHandle applyPsoDebug_ = gfx::PipelineHandle::Invalid;
    gfx::Format psoAoFmt_ = gfx::Format::Unknown;
    gfx::Format psoHdrFmt_ = gfx::Format::Unknown;
    gfx::Format psoLinearDepthFmt_ = gfx::Format::Unknown;

    Quality quality_ = Quality::Medium;
    bool debugAoOnly_ = false;
    bool applyEnabled_ = true;

    // Temporal history reset generation. Stamped into RenderTarget::gtao on
    // each Run(); ResetHistory() bumps it so every target's stored history
    // reads as stale (pass-through, alpha=1) on its next Run(). Per-target
    // temporal data (prevViewProj, prevValid, ping-pong index, lastAoOutput)
    // now lives on RenderTarget::gtao so concurrent viewports don't clobber
    // each other's history.
    u32 historyGen_ = 0;

    gfx::BufferHandle cb_ = gfx::BufferHandle::Invalid;
    gfx::SamplerHandle pointSampler_ = gfx::SamplerHandle::Invalid;

    GtaoParams params_;
    bool shadersReady_ = false;
};

} // namespace whiteout::flakes::renderer::gtao
