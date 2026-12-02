#pragma once

// ============================================================================
// D2rAntialiasing — Diablo II Resurrected's SMAA: its frame's Antialias pass.
//
// d2r_smaa.slang holds the programs and what each computes. Setting 2 runs the
// edge and blend passes over the scene. Setting 3, the game's default, draws
// every scene pass a quarter pixel off, the other way each frame
// (D2rSmaaJitterNdc, which the pipeline hands the frame's camera), and adds
// the resolve against the last frame, kept per target
// (RenderTarget::D2rSmaaState). The game's packed area/search table is read
// from the install the first time a frame needs it.
// ============================================================================

#include "gfx/gfx.h"
#include "renderer/render_settings.h"
#include "whiteout/flakes/types.h"

#include <initializer_list>

namespace whiteout::flakes::renderer {
class RenderService;
struct RenderTarget;
} // namespace whiteout::flakes::renderer

namespace whiteout::flakes::renderer::profiles::diablo2r {

/// @brief The game's jitter for temporal frame @p frame, in pixels with y up:
///        (-0.25, 0.25) on an even frame, (0.25, -0.25) on an odd one.
Vector2f D2rSmaaJitterPixels(u32 frame);

/// @brief That jitter as the clip-space shift Camera::SetProjectionJitter
///        takes, for a @p width x @p height target: 2 * pixels / size.
Vector2f D2rSmaaJitterNdc(u32 frame, i32 width, i32 height);

class D2rAntialiasing {
public:
    explicit D2rAntialiasing(RenderService& rs) : rs_(rs) {}
    ~D2rAntialiasing();

    D2rAntialiasing(const D2rAntialiasing&) = delete;
    D2rAntialiasing& operator=(const D2rAntialiasing&) = delete;

    /// @brief Destroy every GPU object while the device is still alive.
    void ReleaseGpu();

    struct Frame {
        RenderSettings::D2rAntialiasing mode = RenderSettings::D2rAntialiasing::Off;
        /// What the scene was drawn with: view * projection, jittered.
        Matrix44f viewProj = Matrix44f::identity();
        /// The same without the jitter.
        Matrix44f viewProjUnjittered = Matrix44f::identity();
        /// The linear depth's view axis (DepthCopyViewAxis).
        Vector4f depthAxis{0.0f, 0.0f, 1.0f, 0.0f};
    };

    /// @brief Anti-alias @p target's scene in place. False when nothing ran:
    ///        the mode is Off, the programs did not build or the install has
    ///        no table.
    bool Run(gfx::IGFXCommandList& cmd, RenderTarget& target, const Frame& frame);

private:
    void Init();
    bool EnsureArea();
    void EnsureTargets(RenderTarget& target);
    gfx::PipelineHandle Pso(gfx::ShaderHandle ps, std::initializer_list<gfx::Format> formats, bool blend,
                            bool load);

    RenderService& rs_;
    bool initTried_ = false;
    bool areaTried_ = false;
    gfx::ShaderHandle vs_ = gfx::ShaderHandle::Invalid;
    gfx::ShaderHandle velocityPs_ = gfx::ShaderHandle::Invalid;
    gfx::ShaderHandle edgesPs_ = gfx::ShaderHandle::Invalid;
    gfx::ShaderHandle blendPs_ = gfx::ShaderHandle::Invalid;
    gfx::ShaderHandle resolvePs_ = gfx::ShaderHandle::Invalid;
    gfx::ShaderHandle copyPs_ = gfx::ShaderHandle::Invalid;
    gfx::PipelineHandle velocityPso_ = gfx::PipelineHandle::Invalid;
    gfx::PipelineHandle edgesPso_ = gfx::PipelineHandle::Invalid;
    gfx::PipelineHandle blendPso_ = gfx::PipelineHandle::Invalid;
    gfx::PipelineHandle resolvePso_ = gfx::PipelineHandle::Invalid;
    gfx::PipelineHandle copyPso_ = gfx::PipelineHandle::Invalid;
    gfx::Format psoSceneFormat_ = gfx::Format::Unknown;
    gfx::BufferHandle cb_ = gfx::BufferHandle::Invalid;
    gfx::SamplerHandle linear_ = gfx::SamplerHandle::Invalid;
    gfx::TextureHandle area_ = gfx::TextureHandle::Invalid;
};

} // namespace whiteout::flakes::renderer::profiles::diablo2r
