#pragma once

// PostProcessService — owns the HD post-process pipeline that runs between
// the GTAO / IBL boost block and the tonemap pass: HDR bloom (4 fullscreen
// draws + 1 blit-back). The anti-aliasing after it is cmaa_service.h's.
//
// Lifecycle mirrors GtaoService: Init at device-creation time, Shutdown
// before the device drops, RunBloom once per HD frame between IBL boost
// and tonemap. Resources (BLS shader handles, PSOs, CBs, sampler) live for
// the lifetime of the device; the PSOs are rebuilt lazily if the HDR
// format changes (e.g. swap-chain reformat).

#include "gfx/gfx.h"
#include "whiteout/flakes/types.h"

#include <cstdint>

namespace whiteout::flakes::renderer {
struct RenderTarget;
}

namespace whiteout::flakes::renderer::bls {
class BlsShaderCache;
struct BlsShader;
} // namespace whiteout::flakes::renderer::bls

namespace whiteout::flakes::renderer::post_process {

struct BloomParams {
    bool enabled = false;
    // Match the engine's RegisterBloom defaults (see IDA 0x1418b0200 /
    // BL_BLOOMTHRESH_D etc.). These reproduce the Reforged-HD look.
    f32 threshold = 1.0f;        // Bright-pass luma cutoff.
    f32 intensity = 1.25f;       // Gain on the blurred layer in the combine.
    f32 saturation = 1.0f;       // Saturation on the blurred layer.
    f32 baseIntensity = 1.0f;    // Gain on the scene layer in the combine.
    f32 baseSaturation = 1.0f;   // Saturation on the scene layer.
    f32 blurSigma = 4.0f;        // Gaussian σ for the separable blur.
    // Taps of that blur, 15 at most. The centre and whole pairs are added up,
    // then this many are divided and drawn: an even count leaves the last one
    // out of the picture but not out of the sum, as `ComputeBlurConstants` does.
    i32 blurTaps = 15;
};

class PostProcessService {
public:
    PostProcessService() = default;
    // Destructor calls Shutdown so the unique_ptr in `RenderService::Impl`
    // releases the service's GPU handles when it goes away. Pipeline (and
    // therefore the gfx device) is declared earlier than this service in
    // `RenderService::Impl`, so reverse-order member destruction keeps
    // `gfx_` alive throughout this dtor. Idempotent: Shutdown checks
    // `gfx_` and bails when already torn down.
    ~PostProcessService() {
        Shutdown();
    }

    PostProcessService(const PostProcessService&) = delete;
    PostProcessService& operator=(const PostProcessService&) = delete;

    // gfx + api give us the device handle and the active backend so the
    // built-in blit shader's per-backend bytecode variant is selected.
    // `cache` supplies the three BLS PS shaders (bloomextract /
    // gaussianblur / bloomcombine) and the sprite VS via `Acquire`.
    // `spriteVb` is the 3-vertex fullscreen-triangle VB the bloom passes
    // bind (re-uses the buffer the tonemap pass already owns).
    void Init(gfx::IGFXDevice& gfx, gfx::GfxApi api, bls::BlsShaderCache& cache,
              gfx::BufferHandle spriteVb);
    void Shutdown();

    void SetParams(const BloomParams& p) {
        params_ = p;
    }
    const BloomParams& Params() const {
        return params_;
    }
    void SetEnabled(bool on) {
        params_.enabled = on;
    }
    bool IsBloomEnabled() const {
        return params_.enabled && IsReady();
    }
    bool IsReady() const {
        return gfx_ != nullptr && shadersReady_;
    }

    // One frame's HDR bloom on `target.hdrColor`:
    //   1. BloomExtract: hdrColor → bloomScratchA   (bright-pass).
    //   2. GaussianBlur H: bloomScratchA → bloomScratchB.
    //   3. GaussianBlur V: bloomScratchB → bloomScratchA.
    //   4. BloomCombine: hdrColor + bloomScratchA → bloomScratchB.
    //   5. Blit: bloomScratchB → hdrColor (so the tonemap downstream
    //      reads the composited result from its usual source).
    // No-op when disabled, when the HDR target is missing, or when the
    // shader/PSO state isn't ready yet.
    void RunBloom(gfx::IGFXCommandList* cmd, const RenderTarget& target);

    // Diablo III's bloom (d3_postfx.slang) on a gamma scene in `target.hdrColor`
    // whose ALPHA is the bloom mask:
    //   1. Shrink: scene -> half A          (c(1-L) + c^3 L, x alpha)
    //   2. Blur x3: half A -> half B (H), half B -> half A (V)
    //   3. SoftFocus: scene + 4.5 * half A -> full scratch, alpha 1
    //   4. Blit: full scratch -> scene
    // The half-size pair is RGBA16F (engine format 25) and owned here.
    void RunD3Bloom(gfx::IGFXCommandList* cmd, const RenderTarget& target);

    // StarCraft II's bloom (hdr.fx) on `target.hdrColor`:
    //   1. Downscale: scene -> quarter A, less @p threshold a channel, and
    //      less what the flat @p backdrop alone would leave (sc2_bloom.slang).
    //   2. Blur: quarter A -> quarter B (H), quarter B -> quarter A (V).
    //   3. Quarter A added onto the scene.
    // The quarter-size pair is RGBA16F and owned here.
    void RunSc2Bloom(gfx::IGFXCommandList* cmd, const RenderTarget& target, f32 threshold, const f32 backdrop[3]);

private:
    void EnsureSc2(const RenderTarget& target);
    void EnsureD3(const RenderTarget& target);
    void EnsurePsos(gfx::Format hdrFmt);
    void PackBloomExtractCb();
    void PackBloomCombineCb();
    void PackBlurCb(bool horizontal, f32 invW, f32 invH);
    void RunBlit(gfx::IGFXCommandList* cmd, gfx::TextureHandle src,
                 gfx::TextureHandle dst, i32 w, i32 h);

    gfx::IGFXDevice* gfx_ = nullptr;
    gfx::GfxApi api_ = gfx::GfxApi::D3D12;

    // BLS-side shader handles (owned by `cache`, ref-counted via Acquire).
    // Sprite VS + bloom extract / combine use the BLS bundles; the blur
    // pass is an embedded slang shader (kGaussianBlur* below) because
    // Wc3Shaders never authored a blur source, so the engine's shipped
    // gaussianblur.bls isn't staged into the runtime shader dir.
    bls::BlsShader* spriteVs_ = nullptr;
    bls::BlsShader* bloomExtractPs_ = nullptr;
    bls::BlsShader* bloomCombinePs_ = nullptr;

    // Renderer-internal embedded shaders:
    //   blur — drives the separable Gaussian (vertex-id fullscreen tri,
    //          no VB / input layout).
    //   blit — final scratch → hdrColor copy. Reuses the same
    //          `blit.slang` variants the frame-capture path loads.
    gfx::ShaderHandle blurVs_ = gfx::ShaderHandle::Invalid;
    gfx::ShaderHandle blurPs_ = gfx::ShaderHandle::Invalid;
    gfx::ShaderHandle blitVs_ = gfx::ShaderHandle::Invalid;
    gfx::ShaderHandle blitPs_ = gfx::ShaderHandle::Invalid;

    gfx::PipelineHandle extractPso_ = gfx::PipelineHandle::Invalid;
    gfx::PipelineHandle blurPso_ = gfx::PipelineHandle::Invalid;
    gfx::PipelineHandle combinePso_ = gfx::PipelineHandle::Invalid;
    gfx::PipelineHandle blitPso_ = gfx::PipelineHandle::Invalid;
    gfx::Format psoHdrFmt_ = gfx::Format::Unknown;

    // PS slot 1 CBs (matches the engine + Wc3Shaders bindings).
    gfx::BufferHandle extractCb_ = gfx::BufferHandle::Invalid;
    gfx::BufferHandle combineCb_ = gfx::BufferHandle::Invalid;
    gfx::BufferHandle blurCb_ = gfx::BufferHandle::Invalid;
    gfx::BufferHandle spriteVb_ = gfx::BufferHandle::Invalid;
    gfx::SamplerHandle linearSampler_ = gfx::SamplerHandle::Invalid;

    BloomParams params_;
    bool shadersReady_ = false;

    // Diablo III's bloom: its own programs, PSOs (for the scene's format) and
    // targets, sized to the last scene it ran on.
    gfx::ShaderHandle d3Vs_ = gfx::ShaderHandle::Invalid;
    gfx::ShaderHandle d3ShrinkPs_ = gfx::ShaderHandle::Invalid;
    gfx::ShaderHandle d3BlurHPs_ = gfx::ShaderHandle::Invalid;
    gfx::ShaderHandle d3BlurVPs_ = gfx::ShaderHandle::Invalid;
    gfx::ShaderHandle d3SoftFocusPs_ = gfx::ShaderHandle::Invalid;
    gfx::PipelineHandle d3ShrinkPso_ = gfx::PipelineHandle::Invalid;
    gfx::PipelineHandle d3BlurHPso_ = gfx::PipelineHandle::Invalid;
    gfx::PipelineHandle d3BlurVPso_ = gfx::PipelineHandle::Invalid;
    gfx::PipelineHandle d3SoftFocusPso_ = gfx::PipelineHandle::Invalid;
    gfx::PipelineHandle d3BlitPso_ = gfx::PipelineHandle::Invalid;
    gfx::BufferHandle d3Cb_ = gfx::BufferHandle::Invalid;
    gfx::TextureHandle d3Half_[2] = {gfx::TextureHandle::Invalid, gfx::TextureHandle::Invalid};
    gfx::TextureHandle d3Full_ = gfx::TextureHandle::Invalid;
    gfx::Format d3SceneFmt_ = gfx::Format::Unknown;
    i32 d3W_ = 0;
    i32 d3H_ = 0;

    // StarCraft II's: its bright pass, the shared blur and blit at its
    // formats, and its targets, sized to the last scene it ran on.
    gfx::ShaderHandle sc2Vs_ = gfx::ShaderHandle::Invalid;
    gfx::ShaderHandle sc2DownscalePs_ = gfx::ShaderHandle::Invalid;
    gfx::PipelineHandle sc2DownscalePso_ = gfx::PipelineHandle::Invalid;
    gfx::PipelineHandle sc2BlurPso_ = gfx::PipelineHandle::Invalid;
    gfx::PipelineHandle sc2AddPso_ = gfx::PipelineHandle::Invalid;
    gfx::BufferHandle sc2Cb_ = gfx::BufferHandle::Invalid;
    gfx::TextureHandle sc2Quarter_[2] = {gfx::TextureHandle::Invalid, gfx::TextureHandle::Invalid};
    gfx::Format sc2SceneFmt_ = gfx::Format::Unknown;
    i32 sc2W_ = 0;
    i32 sc2H_ = 0;
};

} // namespace whiteout::flakes::renderer::post_process
