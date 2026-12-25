#pragma once

// D4Antialiasing — Diablo IV's temporal anti-aliasing: its frame's Antialias
// pass (specs/D4_ANTIALIASING.md).
//
// The game draws each frame at another of eight places inside its pixels
// (D4JitterNdc, which the pipeline hands the frame's camera and the module's
// rows, D4TemporalFrame) and resolves it into the last result: d4_taa.slang
// holds the programs and what each computes. Its dithers, hair's above all,
// step their blue noise by the same phase and rest on the resolve to settle.
//
// The first frame a target draws has nothing to resolve against: it is drawn
// at rest, as with the anti-aliasing off, so a single picture is whole.

#include "gfx/gfx.h"
#include "renderer/render_settings.h"
#include "whiteout/flakes/types.h"

#include <functional>
#include <map>
#include <utility>

namespace whiteout::flakes::renderer {
struct RenderTarget;
}

namespace whiteout::flakes::renderer::profiles::diablo4 {

/// The game's phases, after which the jitter and the dither repeat.
inline constexpr u32 kD4JitterPhases = 8;

/// @brief Phase @p phase's place in the pixel, off its centre, in pixels with
///        y up. [inferred] Halton's 2 and 3 from index 1: the game's own table's
///        writer is unfound, and this is what its generator
///        (`sub_140C22E40`) gives the upscalers.
Vector2f D4JitterPixels(u32 phase);

/// @brief That place as the clip-space shift Camera::SetProjectionJitter takes.
Vector2f D4JitterNdc(u32 phase, i32 width, i32 height);

class D4Antialiasing {
public:
    /// @param device the device, asked at each use: it can come and go.
    explicit D4Antialiasing(std::function<gfx::IGFXDevice*()> device) : device_(std::move(device)) {}

    D4Antialiasing(const D4Antialiasing&) = delete;
    D4Antialiasing& operator=(const D4Antialiasing&) = delete;

    /// @brief Destroy every GPU object while the device is still alive.
    void ReleaseGpu();

    struct Frame {
        RenderSettings::D4Antialiasing mode = RenderSettings::D4Antialiasing::Off;
        /// What the scene was drawn with: view * projection, jittered, and the
        /// same without the jitter.
        Matrix44f viewProj = Matrix44f::identity();
        Matrix44f viewProjUnjittered = Matrix44f::identity();
        /// The projections the scene's depth and the G-buffer's are of.
        Matrix44f projection = Matrix44f::identity();
        Matrix44f gameProjection = Matrix44f::identity();
        Vector2f jitter{0.0f, 0.0f}; ///< NDC, y up
        f32 units = 1.0f;            ///< renderer units per metre
        /// This frame's share by what drew the pixel (AvRenderSettings).
        f32 opaqueWeight = 0.75f;
        f32 transparentWeight = 1.75f;
        /// The module's G-buffer: RT0 and its depth-stencil. Invalid when it
        /// drew nothing.
        gfx::TextureHandle velocity = gfx::TextureHandle::Invalid;
        gfx::TextureHandle gameDepth = gfx::TextureHandle::Invalid;
        gfx::Format gameDepthFormat = gfx::Format::Unknown;
        /// The scene's depth-stencil's format (@c RenderTarget::depth).
        gfx::Format sceneDepthFormat = gfx::Format::Unknown;
    };

    /// @brief Resolve @p target's scene in place and keep the result for its
    ///        next frame. False when nothing ran.
    bool Run(gfx::IGFXCommandList& cmd, RenderTarget& target, const Frame& frame);

private:
    enum class Program : u8 { WeightTransparent, WeightNone, Resolve, Copy, Count };

    bool Init();
    bool EnsureTargets(RenderTarget& target);
    /// @p program into @p color; a weight's tests the stencil of @p depth.
    gfx::PipelineHandle PipelineFor(Program program, gfx::Format color, gfx::Format depth);
    void DrawWeights(gfx::IGFXCommandList& cmd, const RenderTarget& target, const Frame& frame);

    std::function<gfx::IGFXDevice*()> device_;
    bool initTried_ = false;
    gfx::ShaderHandle vs_ = gfx::ShaderHandle::Invalid;
    gfx::ShaderHandle ps_[static_cast<usize>(Program::Count)] = {};
    gfx::BufferHandle cb_ = gfx::BufferHandle::Invalid;
    gfx::SamplerHandle linear_ = gfx::SamplerHandle::Invalid;
    std::map<std::pair<Program, std::pair<gfx::Format, gfx::Format>>, gfx::PipelineHandle> pipelines_;
};

} // namespace whiteout::flakes::renderer::profiles::diablo4
