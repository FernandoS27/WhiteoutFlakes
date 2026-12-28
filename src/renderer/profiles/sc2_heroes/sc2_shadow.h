#pragma once

// StarCraft II's key-light shadow and screen mask (SC2_RENDER_PLAN.md D7): one
// cascade along the rig's key direction around what the camera looks at, and
// the full-screen pass that filters it (psshadow.fx ShadowIntensity) together
// with the AO into the (shadow colour, AO) mask the M3 material reads at t12.

#include "gfx/gfx.h"
#include "renderer/sc2/sc2_unproject.h"
#include "whiteout/flakes/types.h"

namespace whiteout::flakes::renderer::profiles::sc2_heroes {

/// The cascade's matrices, left-handed and row-vector, depth 0..1.
struct Sc2ShadowFrame {
    Matrix44f view = Matrix44f::identity();
    Matrix44f proj = Matrix44f::identity();
    /// The orthographic half extent, renderer units; a spot's half width at
    /// depth 1.
    f32 halfExtent = 0.0f;
    /// What the map's 0..1 depth spans, renderer units (the cascade alone).
    f32 depthRange = 0.0f;
};

/// The cascade over a sphere at @p center of @p radius, lit along @p keyDir
/// (the direction the light travels). @p ground, a height, has the map reach
/// down to a floor there, as far as a low light can throw a shadow on it.
Sc2ShadowFrame Sc2KeyShadowFrame(const Vector3f& center, f32 radius, const Vector3f& keyDir,
                                 const f32* ground = nullptr);

/// The cap on the soft kernel's radius, in texels of the map (0x103C2C870).
inline constexpr f32 kSc2ShadowMaxTexels = 8.0f;

/// The soft kernel's radius in the cascade's UV: @p penumbra (renderer units)
/// under the game's cap. The game fits its map to what the camera sees, @p
/// viewWidth across, so the cap is a share of that; ours is fitted to the
/// models, and the radius never falls below a texel and a half of it.
f32 Sc2KeyShadowRadius(f32 penumbra, f32 viewWidth, f32 halfExtent);

/// A spot light's own view (0x10297B2A0): its whole outer cone, from 0.1 of
/// @p worldScale to its range.
Sc2ShadowFrame Sc2SpotShadowFrame(const Vector3f& position, const Vector3f& direction, f32 coneCosFall, f32 end,
                                  f32 worldScale);
/// Its kernel's radius in map UV: the cap, which its own 0.01 of the map, half
/// as much again (0x10289D680, 0x10297DDF0), always passes.
inline constexpr f32 kSc2SpotShadowRadius = kSc2ShadowMaxTexels / 2048.0f;

/// What one mask is drawn from.
struct Sc2ScreenMaskView {
    /// The prepass's view space to the cascade's clip space.
    Matrix44f viewToShadow = Matrix44f::identity();
    /// Of the prepass's (left-handed) projection.
    renderer::sc2::Sc2Unproject lens;
    bool shadows = false;
    bool ao = false;
    /// The kernel radius in shadow-map UV, and the depth bias.
    f32 tapRadius = 0.0f;
    f32 depthBias = 0.0f;
    i32 width = 0;
    i32 height = 0;
    gfx::TextureHandle linearDepth = gfx::TextureHandle::Invalid;
    gfx::TextureHandle ambientOcclusion = gfx::TextureHandle::Invalid;
    gfx::TextureHandle shadowMap = gfx::TextureHandle::Invalid;
    /// The transparent casters' depth and colour (b_useTransparentShadows),
    /// Invalid when none cast this frame.
    gfx::TextureHandle transparentDepth = gfx::TextureHandle::Invalid;
    gfx::TextureHandle transparentColor = gfx::TextureHandle::Invalid;
    /// Bound where a source is off: a white colour texture and a depth one.
    gfx::TextureHandle fallback = gfx::TextureHandle::Invalid;
    gfx::TextureHandle fallbackDepth = gfx::TextureHandle::Invalid;
    gfx::SamplerHandle compare = gfx::SamplerHandle::Invalid;
};

class Sc2ScreenMaskService {
public:
    static constexpr gfx::Format kFormat = gfx::Format::R8G8B8A8_UNORM;
    static constexpr i32 kShadowResolution = 2048;

    Sc2ScreenMaskService() = default;
    Sc2ScreenMaskService(const Sc2ScreenMaskService&) = delete;
    Sc2ScreenMaskService& operator=(const Sc2ScreenMaskService&) = delete;

    void Init(gfx::IGFXDevice& gfx, gfx::GfxApi api);
    void Shutdown();

    /// The cascade's depth target, made on first use.
    gfx::TextureHandle ShadowMap();
    /// The casting spot lights', which take turns in it. The transparents read
    /// the cascade after them, so it is a map of its own.
    gfx::TextureHandle SpotShadowMap();
    /// The transparent casters' maps beside it, at its size (the Ultra
    /// preset's "Transparent shadow map" and its colour target, cleared white
    /// where nothing casts): made on first use.
    gfx::TextureHandle TransparentShadowDepth();
    gfx::TextureHandle TransparentShadowColor();
    static constexpr gfx::Format kTransparentColorFormat = gfx::Format::R8G8B8A8_UNORM;
    /// A 1x1 depth texture for when the cascade is off.
    gfx::TextureHandle FallbackDepth() const {
        return fallbackDepth_;
    }

    /// @brief The mask into @p dst, outside any render pass. False when
    ///        nothing could draw.
    bool Run(gfx::IGFXCommandList* cmd, const Sc2ScreenMaskView& view, gfx::TextureHandle dst);

private:
    gfx::IGFXDevice* gfx_ = nullptr;
    gfx::ShaderHandle vs_ = gfx::ShaderHandle::Invalid;
    gfx::ShaderHandle ps_ = gfx::ShaderHandle::Invalid;
    gfx::PipelineHandle pso_ = gfx::PipelineHandle::Invalid;
    gfx::BufferHandle cb_ = gfx::BufferHandle::Invalid;
    gfx::TextureHandle shadowMap_ = gfx::TextureHandle::Invalid;
    gfx::TextureHandle transparentDepth_ = gfx::TextureHandle::Invalid;
    gfx::TextureHandle transparentColor_ = gfx::TextureHandle::Invalid;
    gfx::TextureHandle fallbackDepth_ = gfx::TextureHandle::Invalid;
    gfx::TextureHandle spotMap_ = gfx::TextureHandle::Invalid;
};

} // namespace whiteout::flakes::renderer::profiles::sc2_heroes
