#pragma once

// ============================================================================
// WhiteoutFlakes — internal gfx pipeline descriptors.
//
// Buffer / texture / sampler / PSO descriptors and the enums that feed them.
// Used by the gfx backend (D3D11 / D3D12) and the pipeline layer that builds
// PSOs. NOT part of the public API surface — the public set lives in
// include/whiteout/flakes/gfx_types.h.
// ============================================================================

#include "whiteout/flakes/gfx_types.h"

#include <span>

namespace whiteout::flakes::gfx {

enum class BufferUsage : u32 {
    None = 0,
    Vertex = 1 << 0,
    Index = 1 << 1,
    Constant = 1 << 2,
    ShaderResource = 1 << 3,
    UnorderedAccess = 1 << 4,
    CpuWritable = 1 << 5,
    GpuWritable = 1 << 6,
    CpuReadable = 1 << 7,
};

inline BufferUsage operator|(BufferUsage a, BufferUsage b) {
    return static_cast<BufferUsage>(static_cast<u32>(a) | static_cast<u32>(b));
}
inline BufferUsage operator&(BufferUsage a, BufferUsage b) {
    return static_cast<BufferUsage>(static_cast<u32>(a) & static_cast<u32>(b));
}
inline BufferUsage& operator|=(BufferUsage& a, BufferUsage b) {
    a = a | b;
    return a;
}
inline bool hasFlag(BufferUsage v, BufferUsage f) {
    return (static_cast<u32>(v) & static_cast<u32>(f)) != 0;
}

enum class TextureUsage : u32 {
    None = 0,
    ShaderResource = 1 << 0,
    RenderTarget = 1 << 1,
    DepthStencil = 1 << 2,
    CopySrc = 1 << 3, ///< can be the source of a texture→buffer copy (readback)
    Storage = 1 << 4, ///< a pixel program can write it (IGFXCommandList::SetPassStorage)
};

inline TextureUsage operator|(TextureUsage a, TextureUsage b) {
    return static_cast<TextureUsage>(static_cast<u32>(a) | static_cast<u32>(b));
}
inline TextureUsage operator&(TextureUsage a, TextureUsage b) {
    return static_cast<TextureUsage>(static_cast<u32>(a) & static_cast<u32>(b));
}
inline TextureUsage& operator|=(TextureUsage& a, TextureUsage b) {
    a = a | b;
    return a;
}
inline bool hasFlag(TextureUsage v, TextureUsage f) {
    return (static_cast<u32>(v) & static_cast<u32>(f)) != 0;
}

enum class PrimitiveTopology { TriangleList, TriangleStrip, LineList };

enum class CullMode { None, Back, Front };
enum class FillMode { Solid, Wireframe };
// NotEqual last, so the others keep their values.
enum class CompareOp { Never, Less, LessEqual, Equal, Greater, GreaterEqual, Always, NotEqual };

enum class StencilOp {
    Keep,
    Zero,
    Replace,
    IncrementClamp,
    DecrementClamp,
    Invert,
    IncrementWrap,
    DecrementWrap
};

enum class BlendFactor {
    Zero,
    One,
    SrcAlpha,
    InvSrcAlpha,
    SrcColor,
    DstColor,
    InvSrcColor,
    InvDstColor,
    DstAlpha,
    InvDstAlpha,
    /// The program's second output, times the target: one attachment only, and
    /// only the programs of gfx_native.h so far (WebGPU has no such factor).
    SecondOutput
};
enum class BlendOp { Add, Subtract };

enum class Filter { Point, Linear };
enum class AddressMode { Wrap, Clamp, Mirror };

enum class ShaderStage { Vertex, Pixel, Compute };

struct BufferDesc {
    u64 size = 0;
    u32 elementStride = 0;
    BufferUsage usage = BufferUsage::None;

    // Hint: number of CB-ring slots the Vulkan backend should reserve
    // for CpuWritable+Constant buffers. The ring wraps when a buffer
    // gets mapped this many times in a row, so it must be at least
    // (max_maps_per_frame * kFramesInFlight) for buffers mapped many
    // times per frame (BLS HdVsCb / HdPsCb / etc — hundreds of draws).
    // For buffers mapped once per frame per instance (per-actor bone
    // palette, etc.), kFramesInFlight is enough; setting a small hint
    // saves the per-instance memory blow-up. 0 = use backend default.
    // D3D12 reads it for every CpuWritable buffer but a constant: those keep
    // an UPLOAD ring of their own (C33), while a constant's map still comes
    // from the transient ring. D3D11 ignores it -- each buffer is its own
    // resource there.
    u32 ringSlotsHint = 0;
};

struct TextureDesc {
    i32 width = 0;
    i32 height = 0;
    i32 mipLevels = 1;

    i32 arraySize = 1;
    Format format = Format::R8G8B8A8_UNORM;
    TextureUsage usage = TextureUsage::ShaderResource;

    bool isCube = false;
};

// A 3D texture, which shaders sample as one: a colour grading cube or a volume.
// A `renderTarget` one is drawn a depth slice at a time, the slice being
// BeginColorSubresourcePass's.
struct VolumeTextureDesc {
    i32 width = 0;
    i32 height = 0;
    i32 depth = 0;
    i32 mipLevels = 1;
    Format format = Format::R8G8B8A8_UNORM;
    bool renderTarget = false;
    bool storage = false; ///< also a u# a native compute program writes (gfx_native.h)
};

struct SamplerDesc {
    Filter minFilter = Filter::Linear;
    Filter magFilter = Filter::Linear;
    AddressMode addressU = AddressMode::Wrap;
    AddressMode addressV = AddressMode::Wrap;
    AddressMode addressW = AddressMode::Wrap;

    bool comparison = false;
    CompareOp comparisonFunc = CompareOp::LessEqual;

    // Above 1, anisotropic filtering with this many taps, where the device
    // supports it (clamped to its limit); the min/mag filters still say linear.
    u32 maxAnisotropy = 1;
    // Added to the computed mip level, as D3D's MipLODBias.
    f32 mipLodBias = 0.0f;
};

enum class ShaderHandle : u64;

struct InputElement {
    const char* semantic = nullptr;
    u32 semanticIndex = 0;
    Format format = Format::Unknown;
    u32 offset = 0;
    u32 inputSlot = 0;
};

struct BlendDesc {
    bool enable = false;
    BlendFactor srcColor = BlendFactor::One;
    BlendFactor dstColor = BlendFactor::Zero;
    BlendOp opColor = BlendOp::Add;
    BlendFactor srcAlpha = BlendFactor::One;
    BlendFactor dstAlpha = BlendFactor::Zero;
    BlendOp opAlpha = BlendOp::Add;
    bool alphaToCoverage = false;

    bool colorWrite = true;
    /// @brief The alpha channel's write mask, separate from the colour's.
    ///
    /// Two flags because Diablo III's RenderParams carries two: 1,395 of its
    /// 1,831 shipped passes write RGB with the alpha masked off and 111 write
    /// the alpha alone.
    bool alphaWrite = true;
    /// The channels written under the two flags, R 1, G 2, B 4, A 8:
    /// Diablo IV's G-buffer blends mask single channels.
    u8 channels = 0xF;
};

/// @brief The channels @p b writes, R 1, G 2, B 4, A 8 (D3D's, Vulkan's and
///        WebGPU's bits).
constexpr u8 WriteChannels(const BlendDesc& b) {
    return static_cast<u8>(((b.colorWrite ? 7u : 0u) | (b.alphaWrite ? 8u : 0u)) & b.channels);
}

struct DepthStencilDesc {
    bool depthTest = true;
    bool depthWrite = true;
    CompareOp depthCompare = CompareOp::LessEqual;

    /// One stencil state for both faces. The reference is not part of the
    /// pipeline: IGFXCommandList::SetStencilRef sets it between draws.
    bool stencilTest = false;
    u8 stencilReadMask = 0xFF;
    u8 stencilWriteMask = 0xFF;
    CompareOp stencilCompare = CompareOp::Always;
    StencilOp stencilFail = StencilOp::Keep;
    StencilOp stencilDepthFail = StencilOp::Keep;
    StencilOp stencilPass = StencilOp::Keep;
};

struct RasterizerDesc {
    CullMode cull = CullMode::Back;
    FillMode fill = FillMode::Solid;
    bool frontCCW = false;
    bool scissorEnable = false;
    /// Off clamps depth to the viewport's range instead of clipping it, so what
    /// lies before the near plane still writes: a shadow caster's pancaking.
    /// A backend without the capability keeps clipping.
    bool depthClip = true;

    i32 depthBias = 0;
    f32 slopeScaledDepthBias = 0.0f;
    f32 depthBiasClamp = 0.0f;
};

// Maximum number of color render-target slots a GraphicsPipelineDesc /
// BeginRenderPass call can address. Matches the WebGPU minimum (4) and
// the smallest desktop limit. Bumping it requires the same change in
// every backend's PSO and render-pass setup.
constexpr u32 kMaxColorAttachments = 4;

// The textures a pass's pixel programs can write: u0..u3.
constexpr u32 kMaxPixelStorage = 4;

// Maximum vertex input slots a pipeline can bind. Matches the per-slot
// arrays the Vulkan / WebGPU / Metal PSO builders already use.
constexpr u32 kMaxVertexInputSlots = 8;

struct GraphicsPipelineDesc {
    ShaderHandle vs = ShaderHandle{0};
    ShaderHandle ps = ShaderHandle{0};
    std::span<const InputElement> inputLayout;

    // Per-slot vertex stride in bytes. 0 means "infer as
    // max(offset + elementSize) over that slot's declared elements",
    // which is what every backend did unconditionally before this field
    // existed — so every existing call site keeps its exact layout.
    //
    // An explicit stride is required when the declared elements do not
    // span the whole record. D3D takes the stride at BindVertexBuffer and
    // never cared; Vulkan, WebGPU and Metal bake it into the PSO, so a
    // pipeline that declares POSITION alone over a wider interleaved
    // vertex would walk the buffer 12 bytes at a time and read garbage
    // from the second vertex on.
    u32 inputSlotStrides[kMaxVertexInputSlots] = {};
    // A slot that steps once per instance (DrawIndexedInstanced) rather than
    // once per vertex.
    bool inputSlotPerInstance[kMaxVertexInputSlots] = {};

    PrimitiveTopology topology = PrimitiveTopology::TriangleList;
    BlendDesc blend;
    DepthStencilDesc depthStencil;
    RasterizerDesc rasterizer;

    // Color-attachment formats. Slot 0 lives on `rtvFormat` (kept as a
    // first-class field so single-RT callers — every existing call site
    // up to the G-buffer change — read like before). Slots 1..N-1 live in
    // `extraRtvFormats` in order; the active total is `1 + extraRtvCount`.
    // Backends iterate the formats virtually as the concatenated list
    // `{rtvFormat, extraRtvFormats[0], …, extraRtvFormats[extraRtvCount-1]}`
    // when building the PSO. SD / single-RT paths leave `extraRtvCount`
    // at 0 and the layout is unchanged.
    Format rtvFormat = Format::R8G8B8A8_UNORM;
    static constexpr u32 kMaxExtraColorAttachments = kMaxColorAttachments - 1;
    Format extraRtvFormats[kMaxExtraColorAttachments] = {};
    u32 extraRtvCount = 0;

    // Extra-slot write enable. Off by default: callers that bump
    // `extraRtvCount` only to satisfy the host render pass's attachment
    // count (transparent / line / debug draws inside the HD G-buffer
    // pass) get writeMask=None on slots 1..N-1, so the cleared
    // G-buffer data survives. The BLS HD opaque MRT permutation, which
    // does emit SV_Target1/SV_Target2, sets this true so the depth +
    // normal buffers actually get populated.
    bool extraColorWrite = false;
    // Slots 1..N-1's own blend and writes, in place of `extraColorWrite`'s,
    // when set: Diablo IV's G-buffer blends state each target apart.
    bool independentBlend = false;
    BlendDesc extraBlend[kMaxExtraColorAttachments] = {};

    Format dsvFormat = Format::D24_UNORM_S8_UINT;

    // The pixel program writes textures: drawn only in a pass opened after
    // IGFXCommandList::SetPassStorage.
    bool pixelStorage = false;

    // The backend may compile it off the frame, its draws doing nothing until
    // it is ready: for a slow program whose draws come every frame, never a
    // one-shot. Only a browser does; the others compile it in the call.
    bool compileInBackground = false;
};

struct ComputePipelineDesc {
    ShaderHandle cs = ShaderHandle{0};
};

} // namespace whiteout::flakes::gfx
