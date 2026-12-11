#pragma once

// Programs compiled for another engine's bindings, run as they are: DXIL on
// D3D12, so far Diablo IV's (D4_ROUTE_B_PLAN.md). Each register is the
// program's own, all in space 0: b0..b8 are root constant buffers, t0..t31,
// s0..s15 and the compute stage's u0..u3 are tables. Only D3D12 implements
// these; the accessors on IGFXDevice and IGFXCommandList return null elsewhere.

#include "gfx/gfx_pipeline_types.h"

namespace whiteout::flakes::gfx {

enum class BufferHandle : u64;
enum class TextureHandle : u64;
enum class PipelineHandle : u64;
enum class SamplerHandle : u64;

struct NativeDxilLimits {
    static constexpr u32 kConstants = 9;
    static constexpr u32 kTextures = 32;
    static constexpr u32 kSamplers = 16;
    static constexpr u32 kStorage = 4;
};

class INativeDxilDevice {
public:
    virtual ~INativeDxilDevice() = default;

    /// @brief A pipeline over `desc`'s shaders, made from DXIL by CreateShader,
    ///        on the native registers.
    virtual PipelineHandle CreateNativeGraphicsPipeline(const GraphicsPipelineDesc& desc) = 0;
    virtual PipelineHandle CreateNativeComputePipeline(const ComputePipelineDesc& desc) = 0;
};

/// What a native pipeline reads. Bound registers stay bound until Reset; the
/// portable Bind* calls never touch them.
class INativeDxilCommands {
public:
    virtual ~INativeDxilCommands() = default;

    /// @brief b`reg` reads the buffer from `offset` bytes, a multiple of 256.
    virtual void SetConstants(u32 reg, BufferHandle buffer, u32 offset = 0) = 0;
    /// @brief t`reg`; a single cube reads as a TextureCube.
    virtual void SetTexture(u32 reg, TextureHandle texture) = 0;
    virtual void SetSampler(u32 reg, SamplerHandle sampler) = 0;
    /// @brief u`reg` of a compute program: a storage volume.
    virtual void SetStorage(u32 reg, TextureHandle texture) = 0;
    virtual void Reset() = 0;
};

} // namespace whiteout::flakes::gfx
