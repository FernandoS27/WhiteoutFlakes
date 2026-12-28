#pragma once

// Programs compiled for another engine's bindings, run as they are: DXIL on
// D3D12. Each register is the program's own, all in space 0. Two layouts:
//
// Diablo IV's (D4_ROUTE_B_PLAN.md): b0..b8 are root constant buffers both
// stages share, t0..t31, s0..s15 and the compute stage's u0..u3 are tables.
//
// The staged one, Overwatch's (OVERWATCH_MATERIAL_PLAN.md M6): each graphics
// stage has root constant buffers b0..b13 of its own, t0..t95 is one table
// both read, a buffer among them too, and the samplers are fixed.
//
// Only D3D12 implements these; the accessors on IGFXDevice and
// IGFXCommandList return null elsewhere.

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

struct NativeStagedLimits {
    static constexpr u32 kConstants = 14;
    static constexpr u32 kTextures = 96;
};

/// How a program declares a texture register, which what is bound there has to
/// match: a register left empty reads zero in the same shape.
enum class NativeShape : u8 { Buffer, Line, Plane, Volume, Cube, Planes, Cubes, RawBuffer, Count };

enum class NativeAddress : u8 { Wrap, Mirror, Clamp, Border };

/// A fixed sampler of a staged layout: trilinear, with a border of zeroes.
struct NativeSampler {
    u32 reg = 0;
    NativeAddress u = NativeAddress::Wrap;
    NativeAddress v = NativeAddress::Wrap;
    u32 anisotropy = 1; ///< More than 1 filters along the slope too.
};

/// A staged layout, the device's for as long as it lives; 0 = none.
enum class NativeLayoutHandle : u32 { Invalid = 0 };

class INativeDxilDevice {
public:
    virtual ~INativeDxilDevice() = default;

    /// @brief A pipeline over `desc`'s shaders, made from DXIL by CreateShader,
    ///        on the native registers.
    virtual PipelineHandle CreateNativeGraphicsPipeline(const GraphicsPipelineDesc& desc) = 0;
    virtual PipelineHandle CreateNativeComputePipeline(const ComputePipelineDesc& desc) = 0;

    virtual NativeLayoutHandle CreateStagedLayout(std::span<const NativeSampler> samplers) = 0;
    virtual PipelineHandle CreateStagedPipeline(const GraphicsPipelineDesc& desc,
                                                NativeLayoutHandle layout) = 0;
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

    /// @brief b`reg` of one stage of a staged pipeline, `offset` as SetConstants'.
    virtual void SetStageConstants(ShaderStage stage, u32 reg, BufferHandle buffer,
                                   u32 offset = 0) = 0;
    /// @brief t`reg` of a staged pipeline, declared as `shape`; a texture of
    ///        another shape, or none, leaves it empty.
    virtual void SetStagedTexture(u32 reg, NativeShape shape, TextureHandle texture) = 0;
    /// @brief t`reg` of a staged pipeline: a Buffer<float4> over all of
    ///        `buffer`, which isn't a constant one.
    virtual void SetStagedBuffer(u32 reg, BufferHandle buffer) = 0;

    /// @brief Empties every register, of both layouts.
    virtual void Reset() = 0;
};

} // namespace whiteout::flakes::gfx
