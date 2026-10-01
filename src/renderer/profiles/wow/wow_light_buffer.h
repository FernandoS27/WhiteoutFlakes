#pragma once

// ============================================================================
// World of Warcraft 12.1's light buffer (t11) and the point lights it holds.
//
// In the world a `.m2`'s point lights never reach a model's light block. They
// go into a full-screen buffer summed from the prepass depth and normals
// (`LightBuffer_SubmitM2PointLights` 0x141AD3250, `LightBufferOmni`), which the
// lit opaque batches read, and into the forward clusters, which the blended
// batches with material 0x8000 read. A light's ambient is dropped, and its
// directional lights do nothing. See M2_FLAGS_RE.md §5.1e.
// ============================================================================

#include "gfx/gfx.h"
#include "renderer/model/actor_manager.h"
#include "whiteout/flakes/types.h"

#include <span>
#include <vector>

namespace whiteout::flakes::renderer::profiles::wow {

/// The most lights a forward cluster sums (`t22`'s count is capped at 32).
inline constexpr u32 kWowClusterLights = 32;

/// One light as the buffer and the clusters take it, in renderer units: a
/// model's point light, or a WMO's point or spot (WMO_RENDER_RE.md part 3).
struct WowPointLight {
    Vector3f position = {0.0f, 0.0f, 0.0f};
    /// diffuse × intensity × the model's alpha; a WMO light's colour at the light
    Vector3f color = {0.0f, 0.0f, 0.0f};
    f32 attenuationStart = 0.0f;
    f32 attenuationEnd = 0.0f;
    /// MNLD flag 1: `color` out to `blendNear`, `outerColor` from `blendFar`,
    /// a smoothstep between.
    bool blend = false;
    Vector3f outerColor = {0.0f, 0.0f, 0.0f};
    f32 blendNear = 0.0f;
    f32 blendFar = 0.0f;
    /// A spot: attenuated along its unit `axis`, out past cos(outer/2), full
    /// inside cos(inner/2), and `pow` of the share by `falloff` between.
    bool spot = false;
    Vector3f axis = {0.0f, 0.0f, 1.0f};
    f32 cosInner = 1.0f;
    f32 cosOuter = 0.0f;
    f32 falloff = 1.0f;
};

/// @p light as the shaders take it: WowPointLightTerm's six rows in
/// wow_light.slang.
struct WowLightRows {
    Vector4f posStart;
    Vector4f colorInv;
    Vector4f outer;
    Vector4f shape;
    Vector4f axis;
    Vector4f cone;
};
WowLightRows WowLightRowsOf(const WowPointLight& light);

/// A light's TEXL entry as `CM2Model_InitializeLoaded` keeps it: its flicker.
struct WowLightFlicker {
    u16 mode = 0; ///< 0 none, 1 a sine, 2 noise on the HSV value, 3 on and off by the noise
    f32 amount = 0.0f;
    f32 speed = 0.0f;
};

/// `M2Light_ApplyFlicker` (0x141AD3000): @p color at @p timeMs, the client's
/// frame clock, from @p phase in [0, 1), the model's seed / 2³². Modes 2 and 3
/// go through HSV, which turns a colour with a channel outside [0, 1] grey.
Vector3f WowFlickerLight(const Vector3f& color, const WowLightFlicker& flicker, u32 timeMs,
                         f32 phase);

/// `Noise1D_HermiteSmooth01` (0x143679D90): a hashed 1-D noise in [0, 1].
f32 WowFlickerNoise(f64 x);

/// `Color_RGBToHSV` (0x143689120): H in degrees, −1 for a grey; a colour with a
/// channel outside [0, 1] is (−1, 0, 0).
Vector3f WowRgbToHsv(const Vector3f& rgb);

/// `Color_HSVToRGB` (0x143688F60).
Vector3f WowHsvToRgb(const Vector3f& hsv);

/// This frame's lights in handle order: every WMO placement's (StepWmoLights),
/// then every visible `.m2` actor's enabled point lights, their falloff scaled
/// from model units by the actor's world scale.
std::vector<WowPointLight> CollectWowPointLights(const model::ActorManager::Map& actors);

/// `(att·colour)²·max(N·L, 0)`, and a spot's cone, for one light at @p position
/// with normal @p normal:
/// what one light adds to the buffer and to a cluster sum (the shaders' twin).
Vector3f WowPointLightTerm(const WowPointLight& light, const Vector3f& position,
                           const Vector3f& normal);

/// The frame the buffer is summed in: the camera and the prepass targets.
struct WowLightBufferView {
    Matrix44f view = Matrix44f::identity();
    Matrix44f projection = Matrix44f::identity();
    Vector3f cameraPos = {0.0f, 0.0f, 0.0f};
    i32 width = 0;
    i32 height = 0;
    gfx::TextureHandle depthCopy = gfx::TextureHandle::Invalid;
    gfx::TextureHandle normals = gfx::TextureHandle::Invalid;
};

class WowLightBufferService {
public:
    /// RGBA16F, as 12.1's target is.
    static constexpr gfx::Format kFormat = gfx::Format::R16G16B16A16_FLOAT;

    WowLightBufferService() = default;
    WowLightBufferService(const WowLightBufferService&) = delete;
    WowLightBufferService& operator=(const WowLightBufferService&) = delete;

    void Init(gfx::IGFXDevice& gfx, gfx::GfxApi api);
    void Shutdown();

    /// @brief @p lights summed into @p dst, outside any render pass: cleared to
    ///        black, then 32 lights a draw. False when nothing could draw.
    bool Run(gfx::IGFXCommandList* cmd, std::span<const WowPointLight> lights,
             const WowLightBufferView& view, gfx::TextureHandle dst);

private:
    gfx::IGFXDevice* gfx_ = nullptr;
    gfx::ShaderHandle vs_ = gfx::ShaderHandle::Invalid;
    gfx::ShaderHandle ps_ = gfx::ShaderHandle::Invalid;
    gfx::PipelineHandle pso_ = gfx::PipelineHandle::Invalid;
    gfx::BufferHandle cb_ = gfx::BufferHandle::Invalid;
};

} // namespace whiteout::flakes::renderer::profiles::wow
