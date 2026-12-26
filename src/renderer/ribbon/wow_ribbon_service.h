#pragma once

// ============================================================================
// WowRibbonService — World of Warcraft 12.1's `gpuribbon` program: three
// textures through three coordinate sets, and a fade against the depth copy.
// Owns its shaders, pipelines and constant buffers; draws the strip the ribbon
// service built, inside the caller's open transparent pass.
// ============================================================================

#include "gfx/gfx.h"
#include "types.h"
#include "whiteout/flakes/types.h"

#include <unordered_map>

namespace whiteout::flakes::renderer::ribbon {

/// The client's three ribbon blends (`dword_1439E6818`, by the material's).
enum class WowRibbonBlend : u8 {
    Blend,         ///< Blend 2: SrcAlpha, InvSrcAlpha.
    Add,           ///< Blend 4: SrcAlpha, One.
    Premultiplied, ///< Every other one: One, InvSrcAlpha.
};

/// What a frame's ribbons share.
struct WowRibbonFrame {
    Matrix44f view = Matrix44f::identity();
    Matrix44f projection = Matrix44f::identity();

    gfx::Format rtvFormat = gfx::Format::Unknown;
    gfx::Format extraRtvFormats[gfx::GraphicsPipelineDesc::kMaxExtraColorAttachments] = {};
    u32 extraRtvCount = 0;
    gfx::Format dsvFormat = gfx::Format::D24_UNORM_S8_UINT;

    /// The scene's depth copy, Invalid for a frame without one (no fade), and
    /// what stays bound in its slot then.
    gfx::TextureHandle depthCopy = gfx::TextureHandle::Invalid;
    gfx::TextureHandle depthCopyFallback = gfx::TextureHandle::Invalid;
    /// The copy's depth: `dot(worldPos, xyz) + w`.
    Vector4f viewAxis{0.0f, 0.0f, 0.0f, 0.0f};
    f32 yardsPerUnit = 1.0f;
};

/// One strip, its textures resolved by the caller.
struct WowRibbonDraw {
    gfx::BufferHandle vertices = gfx::BufferHandle::Invalid; ///< Of renderer::Vertex.
    i32 first = 0;
    i32 count = 0;
    WowRibbonBlend blend = WowRibbonBlend::Blend;
    /// All three are drawn, or the first alone; every slot is bound either way.
    bool threeTextures = false;
    gfx::TextureHandle textures[3] = {gfx::TextureHandle::Invalid, gfx::TextureHandle::Invalid,
                                      gfx::TextureHandle::Invalid};
    gfx::SamplerHandle samplers[3] = {gfx::SamplerHandle::Invalid, gfx::SamplerHandle::Invalid,
                                      gfx::SamplerHandle::Invalid};
    /// `uv · scale − offset`, per texture.
    Vector2f uvScale[3] = {{1, 1}, {1, 1}, {1, 1}};
    Vector2f uvOffset[3] = {{0, 0}, {0, 0}, {0, 0}};
};

class WowRibbonService {
public:
    WowRibbonService() = default;
    WowRibbonService(const WowRibbonService&) = delete;
    WowRibbonService& operator=(const WowRibbonService&) = delete;

    void Init(gfx::IGFXDevice& gfx, gfx::GfxApi api);
    void Shutdown();

    bool IsReady() const {
        return gfx_ != nullptr && shadersReady_;
    }

    void Draw(gfx::IGFXCommandList* cmd, const WowRibbonDraw& draw, const WowRibbonFrame& frame);

private:
    gfx::PipelineHandle GetOrBuildPso(WowRibbonBlend blend, const WowRibbonFrame& frame);

    gfx::IGFXDevice* gfx_ = nullptr;
    bool shadersReady_ = false;
    gfx::ShaderHandle vs_ = gfx::ShaderHandle::Invalid;
    gfx::ShaderHandle ps_ = gfx::ShaderHandle::Invalid;
    gfx::BufferHandle vsCb_ = gfx::BufferHandle::Invalid;
    gfx::BufferHandle psCb_ = gfx::BufferHandle::Invalid;
    std::unordered_map<u64, gfx::PipelineHandle> psoCache_;
};

} // namespace whiteout::flakes::renderer::ribbon
