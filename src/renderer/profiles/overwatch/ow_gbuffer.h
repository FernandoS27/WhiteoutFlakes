#pragma once

// OwGBuffer — what Overwatch's solid surfaces are, before they are lit.
//
// Four targets and a depth of its own, which OwStandardShading's draws fill
// (ow_gbuffer.slang says what each channel holds), and the full-screen pass that
// lights them into the scene (ow_lights.slang). The game's frame works so too: a
// decal changes the surface under it, and that can only happen ahead of the light
// (specs/OVERWATCH_MATERIAL_PLAN.md §3.2).

#include "gfx/gfx.h"
#include "whiteout/flakes/types.h"

#include <array>
#include <map>

namespace whiteout::flakes::renderer::profiles::overwatch {

/// @brief @p src times the draw's value plus @p dst times what is there, of these
///        channels alone, a bit each from red on.
gfx::BlendDesc OwBlend(gfx::BlendFactor src, gfx::BlendFactor dst, u32 channels);

/// How the light pass lights a pixel; ow_gbuffer.slang says what each has in the spare
/// values. None is for what is its own light.
enum class OwLightModel : u8 { Ordinary = 0, Skin = 1, Cloth = 2, Leaves = 3, Coat = 4, None = 5, Glint = 6 };

class OwGBuffer {
public:
    static constexpr u32 kTargets = 4;
    /// Thirty-two bytes a pixel as WebGPU counts them, the most every device
    /// has to take.
    static constexpr std::array<gfx::Format, kTargets> kFormats = {
        gfx::Format::R8G8B8A8_UNORM_SRGB, gfx::Format::R16G16B16A16_FLOAT, gfx::Format::R16G16B16A16_FLOAT,
        gfx::Format::R8G8B8A8_UNORM};
    static constexpr gfx::Format kDepthFormat = gfx::Format::D32_FLOAT;

    void Init(gfx::ShaderHandle vsLights, gfx::ShaderHandle psLights) {
        vsLights_ = vsLights;
        psLights_ = psLights;
    }
    /// @brief Destroy every GPU object while @p device is alive.
    void ReleaseGpu(gfx::IGFXDevice& device);

    /// @brief Make the targets for a frame of this size; false when they could not be.
    bool Prepare(gfx::IGFXDevice& device, i32 width, i32 height);
    /// @brief Open the pass that fills the targets of the last Prepare, cleared, or
    ///        with @p load over what they and Depth() hold.
    void Begin(gfx::IGFXDevice& device, bool load = false);
    void End(gfx::IGFXDevice& device);

    /// The open scene pass's attachments, as its pipelines declare them.
    struct SceneTarget {
        gfx::Format color = gfx::Format::Unknown;
        gfx::Format extra[3] = {};
        u32 extraCount = 0;
        gfx::Format depth = gfx::Format::Unknown;
    };
    /// What ow_lights.slang reads besides the targets.
    struct Inputs {
        gfx::BufferHandle pass = gfx::BufferHandle::Invalid;
        gfx::TextureHandle skinTable = gfx::TextureHandle::Invalid;
        gfx::TextureHandle reflections = gfx::TextureHandle::Invalid;
        gfx::TextureHandle shadow = gfx::TextureHandle::Invalid;
        gfx::SamplerHandle clamp = gfx::SamplerHandle::Invalid;
        gfx::SamplerHandle shadowCompare = gfx::SamplerHandle::Invalid;
    };
    /// @brief Inside the scene pass: light the targets of the last Prepare into it.
    void Light(gfx::IGFXDevice& device, const SceneTarget& scene, const Inputs& inputs);

    /// The targets of the last Prepare.
    gfx::TextureHandle Target(u32 i) const {
        return sets_[current_].targets[i];
    }
    gfx::TextureHandle Depth() const {
        return sets_[current_].depth;
    }

private:
    struct Set {
        std::array<gfx::TextureHandle, kTargets> targets{};
        gfx::TextureHandle depth = gfx::TextureHandle::Invalid;
        i32 width = 0;
        i32 height = 0;
    };
    static void Destroy(gfx::IGFXDevice& device, Set& set);

    /// Two, so that a viewport and the thumbnails drawn between its frames keep
    /// theirs.
    std::array<Set, 2> sets_;
    usize current_ = 0;
    gfx::ShaderHandle vsLights_ = gfx::ShaderHandle::Invalid;
    gfx::ShaderHandle psLights_ = gfx::ShaderHandle::Invalid;
    /// By the scene's formats, colour, extras and depth.
    std::map<std::array<gfx::Format, 5>, gfx::PipelineHandle> pipelines_;
};

} // namespace whiteout::flakes::renderer::profiles::overwatch
