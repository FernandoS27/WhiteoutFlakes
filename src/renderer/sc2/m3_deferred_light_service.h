#pragma once

// M3DeferredLightService — the DeferredLights pass (M3_SIMPLE_MATERIAL_DESIGN
// §4): one additive full-screen triangle over the M3 G-buffer sidecar, a loop
// over the frame's collected omni lights. The host half of
// m3_deferred_light.slang.
//
// Lifecycle mirrors GtaoService: Init at gfx-device creation, Shutdown before
// the device drops (CleanupGFX — the D3D12 crash-on-exit lesson), Run once
// per frame between the scene pass's EndRenderPass and the transparent queue.
// The caller collects and view-transforms the lights; this owns only GPU
// state, so it never reaches into the scene.

#include "gfx/gfx.h"
#include "whiteout/flakes/types.h"

#include <span>

namespace whiteout::flakes::renderer {
struct RenderTarget;
}

namespace whiteout::flakes::renderer::sc2 {

class M3DeferredLightService {
public:
    /// Lights a draw takes; more go in further draws.
    static constexpr u32 kGroup = 16;

    /// One light, already in view space, mirroring the shader CB's packing.
    struct Light {
        Vector3f posVS = {0.0f, 0.0f, 0.0f};
        f32 attenEnd = 0.0f;
        Vector3f color = {0.0f, 0.0f, 0.0f};
        f32 attenStart = 0.0f;
        /// Specular colour x multiplier; zero means no highlight, which is
        /// what a light without LightFlag::Specular resolves to.
        Vector3f specular = {0.0f, 0.0f, 0.0f};
        /// A spot's direction (view space) and cone (LightState's); a fall
        /// below -1 is an omni.
        Vector3f dirVS = {0.0f, 0.0f, -1.0f};
        f32 coneCosHot = 1.0f;
        f32 coneCosFall = -2.0f;
        /// The scene's AO darkens it (deferredlight.fx b_iAffectedByAO).
        bool occluded = false;
    };

    /// What a draw's shadow is read from. The textures and the sampler are
    /// bound whether or not one is on, so they are always valid ones.
    struct Shadow {
        bool on = false;
        /// The view space to the light's clip space.
        Matrix44f viewToShadow = Matrix44f::identity();
        f32 mapSize = 1.0f; ///< Texels along the map.
        f32 radius = 0.0f;  ///< The soft kernel's, in map UV.
        f32 texel = 0.0f;   ///< A texel's width at depth 1, view units.
        f32 bias = 0.0f;    ///< Toward the light, view units.
        /// The transparent casters' depth and colour are maps of this light.
        bool colored = false;
        gfx::TextureHandle map = gfx::TextureHandle::Invalid;
        gfx::TextureHandle transparentDepth = gfx::TextureHandle::Invalid;
        gfx::TextureHandle transparentColor = gfx::TextureHandle::Invalid;
        gfx::SamplerHandle compare = gfx::SamplerHandle::Invalid;
    };

    M3DeferredLightService() = default;
    ~M3DeferredLightService() = default;

    M3DeferredLightService(const M3DeferredLightService&) = delete;
    M3DeferredLightService& operator=(const M3DeferredLightService&) = delete;

    void Init(gfx::IGFXDevice& gfx, gfx::GfxApi api);
    void Shutdown();

    bool IsReady() const {
        return gfx_ != nullptr && vs_ != gfx::ShaderHandle::Invalid &&
               ps_ != gfx::ShaderHandle::Invalid;
    }

    /// @brief Add @p lights onto `target.hdrColor` (loadOp=Load, One/One
    ///        blend), reading the linearDepth / normalBuffer / gbufDiffuse
    ///        sidecar and @p ao, the frame's AO or white. A no-op when
    ///        @p lights is empty; one light alone where @p shadow is on. @p hdrFmt is hdrColor's format; the PSO is
    ///        rebuilt if it moves.
    void Run(gfx::IGFXCommandList* cmd, RenderTarget& target, const Matrix44f& proj,
             std::span<const Light> lights, gfx::Format hdrFmt, gfx::TextureHandle ao, const Shadow& shadow);

private:
    void EnsurePso(gfx::Format hdrFmt);

    // Mirror of m3_deferred_light.slang's M3DeferredLightData.
    struct alignas(16) Cb {
        Vector4f unproject; // .xy and .w a Sc2Unproject, .z light count
        Vector4f lightPos[kGroup];
        Vector4f lightColor[kGroup];
        Vector4f lightSpecular[kGroup]; // .w the cone's cosHot
        Vector4f lightSpot[kGroup];     // .xyz direction, .w cosFall
        Vector4f lightMore[kGroup];     // .x how far the AO darkens it
        Matrix44f viewToShadow;
        Vector4f shadow;     // on, the kernel's radius, the map's size, coloured
        Vector4f shadowBias; // a texel at depth 1, the bias toward the light
    };

    gfx::IGFXDevice* gfx_ = nullptr;
    gfx::ShaderHandle vs_ = gfx::ShaderHandle::Invalid;
    gfx::ShaderHandle ps_ = gfx::ShaderHandle::Invalid;
    gfx::PipelineHandle pso_ = gfx::PipelineHandle::Invalid;
    gfx::Format psoHdrFmt_ = gfx::Format::Unknown;
    gfx::BufferHandle cb_ = gfx::BufferHandle::Invalid;
    gfx::SamplerHandle pointSampler_ = gfx::SamplerHandle::Invalid;
};

} // namespace whiteout::flakes::renderer::sc2
