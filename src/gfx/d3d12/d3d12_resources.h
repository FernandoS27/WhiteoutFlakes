#pragma once

#include "d3d12_translate.h"
#include "gfx/common/range_allocator.h"
#include "gfx/common/slot_map.h"
#include "gfx/gfx.h"
#include "gfx/gfx_native.h"

#include <array>
#include <cassert>
#include <cstring>
#include <map>
#include <memory>
#include <utility>
#include <vector>

namespace whiteout::flakes::gfx::d3d12 {

inline constexpr u32 kFramesInFlight = 2;

// Slots in a CPU-writable buffer's own upload ring when its caller names no
// count (C33). Such a buffer is written at most once a frame -- a vertex
// stream, an index stream, a structured buffer -- and a caller that writes
// more names its own count, as it does on Vulkan.
inline constexpr u32 kOwnRingSlots = 4;

// WC3 3.0.0's HD pixel shader reads t0..t18 and s0..s13, so the graphics tables
// cover t0..t31 and s0..s15. Compute keeps a short sampler table.
inline constexpr u32 kSrvsPerStage = 32;
// The pixel table runs on to t47: Diablo IV's forward programs read up to there.
inline constexpr u32 kSrvsPerPixelStage = 48;
inline constexpr u32 kUavsForCompute = 4;
inline constexpr u32 kSamplersPerStage = 16;
inline constexpr u32 kSamplersForCompute = 4;

inline constexpr u32 kRootCbvsPerStage = 4;

enum class GraphicsRP : u32 {
    CBV_VS_0 = 0,
    CBV_VS_1,
    CBV_VS_2,
    CBV_VS_3,
    CBV_PS_0,
    CBV_PS_1,
    CBV_PS_2,
    CBV_PS_3,
    SRV_TABLE_VS,
    SRV_TABLE_PS,
    SAMPLER_TABLE_PS,
    SAMPLER_TABLE_VS,
    Count,
    // The `pixelStorage` pipelines' own root signature has one more.
    STORAGE_TABLE_PS = Count,
    CountWithStorage
};
enum class ComputeRP : u32 {
    CBV_0 = 0,
    CBV_1,
    CBV_2,
    CBV_3,
    SRV_TABLE,
    UAV_TABLE,
    SAMPLER_TABLE,
    Count
};
// The native programs' one root signature, for graphics and compute alike
// (gfx_native.h): root CBVs b0..b8, then the tables.
enum class NativeRP : u32 {
    CBV_0 = 0,
    SRV_TABLE = NativeDxilLimits::kConstants,
    UAV_TABLE,
    SAMPLER_TABLE,
    Count
};

// A staged layout's (gfx_native.h): the vertex stage's root CBVs, the pixel
// stage's, then the one table.
enum class StagedRP : u32 {
    CBV_VS_0 = 0,
    CBV_PS_0 = NativeStagedLimits::kConstants,
    SRV_TABLE = 2 * NativeStagedLimits::kConstants,
    Count
};

// Where a small CPU-writable constant keeps what it is read as before its first
// write (its writes go to the transient ring): a slice of a shared UPLOAD page.
// A committed resource is at least 64 KB, and a large scene has thousands of
// these, one bone palette per actor.
class ConstantArena {
public:
    static constexpr u64 kPageBytes = 4ull << 20;
    static constexpr u64 kMaxSlice = 64ull << 10;

    struct Slice {
        u32 page = 0;
        u32 offset = 0;
        u32 size = 0;
        u8* cpu = nullptr;
        D3D12_GPU_VIRTUAL_ADDRESS gpu = 0;
    };
    /// False when no page can be made.
    bool Allocate(ID3D12Device* device, u64 size, Slice& out);
    /// Reusable once @p fenceValue has completed.
    void Free(const Slice& slice, u64 fenceValue);
    void Retire(u64 completedFenceValue);
    void Release();

private:
    struct Page {
        ID3D12Resource* resource = nullptr;
        u8* cpu = nullptr;
        D3D12_GPU_VIRTUAL_ADDRESS gpu = 0;
        u64 used = 0;
    };
    std::vector<Page> pages_;
    std::map<u32, std::vector<Slice>> free_; ///< by size
    std::vector<std::pair<u64, Slice>> pending_;
};

// Where buffers that only the card reads keep their bytes: ranges of shared
// DEFAULT blocks. A committed resource is a graphics allocation of its own, at
// least 64 KB, that the driver stops for, and a large model has thousands of
// buffers.
//
// A block is one resource, so its state is every buffer's in it: readable in
// every way, except while writes are being recorded into it. Those are recorded
// together, and EndWrites makes the blocks readable again before the next
// command that reads.
class BufferBlocks {
public:
    static constexpr u64 kSmallestBlock = 4ull << 20;
    static constexpr u64 kLargestBlock = 32ull << 20;
    /// A larger buffer is worth an allocation of its own.
    static constexpr u64 kMaxRange = 8ull << 20;

    struct Block {
        explicit Block(u64 size) : bytes(size), ranges(size) {}
        ID3D12Resource* resource = nullptr;
        D3D12_GPU_VIRTUAL_ADDRESS gpu = 0;
        u64 bytes = 0;
        D3D12_RESOURCE_STATES state = D3D12_RESOURCE_STATE_COMMON;
        RangeAllocator ranges;
    };
    struct Range {
        Block* block = nullptr;
        u64 offset = 0;
        u64 size = 0;
    };
    /// False when no block can be made.
    bool Allocate(ID3D12Device* device, u64 size, u64 alignment, Range& out);
    /// Reusable once @p fenceValue has completed.
    void Free(const Range& range, u64 fenceValue);
    void Retire(u64 completedFenceValue);
    void Release();

    void BeginWrites(ID3D12GraphicsCommandList* cmd, Block& block);
    void EndWrites(ID3D12GraphicsCommandList* cmd) {
        if (!writing_.empty())
            MakeReadable(cmd);
    }

private:
    void MakeReadable(ID3D12GraphicsCommandList* cmd);

    std::vector<std::unique_ptr<Block>> blocks_;
    std::vector<Block*> writing_;
    std::vector<std::pair<u64, Range>> pending_;
};

struct BufferEntry {

    // Its own, or the block's it is in.
    ID3D12Resource* resource = nullptr;
    // Where in `resource` it starts, and that address.
    u64 offset = 0;
    D3D12_GPU_VIRTUAL_ADDRESS gpu = 0;
    // The block and range it has there; no block for a resource of its own.
    BufferBlocks::Range range;
    D3D12_RESOURCE_STATES currentState = D3D12_RESOURCE_STATE_COMMON;
    BufferDesc desc{};

    D3D12_GPU_VIRTUAL_ADDRESS cpuWritableVA = 0;
    void* cpuWritablePtr = nullptr;

    // A CPU-writable buffer that is not a per-frame constant writes into its
    // own UPLOAD resource, rotating through `slots` of it: the transient ring
    // hands its memory to later uploads, and such a buffer is written once and
    // then drawn for many frames (C33). slots == 0 keeps the transient ring,
    // which is where a per-frame constant belongs.
    u64 slotStride = 0;
    u32 slots = 0;
    u32 slot = 0;
    u8* slotBase = nullptr;
    D3D12_GPU_VIRTUAL_ADDRESS slotBaseVA = 0;
    // The fence value of the submission that last wrote each slot, so a write
    // never lands on one the GPU has yet to read; and whether that was logged.
    std::vector<u64> slotFences;
    bool ringLogged = false;

    D3D12_CPU_DESCRIPTOR_HANDLE srvCpu{0};
    D3D12_CPU_DESCRIPTOR_HANDLE uavCpu{0};
    bool hasSrv = false;
    bool hasUav = false;

    // A small constant's slice of the ConstantArena, in place of `resource`.
    bool inArena = false;
    ConstantArena::Slice arena;

    void Release() {
        if (resource && slotBase)
            resource->Unmap(0, nullptr);
        slotBase = nullptr;
        if (range.block)
            resource = nullptr;
        SafeRelease(resource);
        cpuWritableVA = 0;
        cpuWritablePtr = nullptr;
    }
};

struct TextureEntry {
    ID3D12Resource* resource = nullptr;
    D3D12_RESOURCE_STATES currentState = D3D12_RESOURCE_STATE_COMMON;
    TextureDesc desc{};
    bool ownsResource = true;
    // The other view of the same resource (a back buffer's sRGB and UNORM
    // proxies), whose state moves with this one's; 0 = none.
    u64 stateTwin = 0;

    D3D12_CPU_DESCRIPTOR_HANDLE srvCpu{0};
    D3D12_CPU_DESCRIPTOR_HANDLE rtvCpu{0};
    D3D12_CPU_DESCRIPTOR_HANDLE dsvCpu{0};
    bool hasSrv = false;
    bool hasRtv = false;
    bool hasDsv = false;
    // Written by a pixel program (TextureUsage::Storage), or a native
    // program's storage volume (gfx_native.h).
    D3D12_CPU_DESCRIPTOR_HANDLE uavCpu{0};
    bool hasUav = false;
    // A single cube's TEXTURECUBE view, which a native program declares where
    // the portable shaders read a cube array; 0 = none.
    D3D12_CPU_DESCRIPTOR_HANDLE cubeSrvCpu{0};
    // A picture of one row as the TEXTURE1D a native program declares, which is a
    // resource of its own, made when one first reads it; null = not yet.
    ID3D12Resource* line = nullptr;
    D3D12_CPU_DESCRIPTOR_HANDLE lineSrvCpu{0};
    // Non-zero for a volume: its views are made with it, never per mip.
    u32 volumeDepth = 0;
    // One DSV per array slice, created by the first BeginDepthSlicePass on it;
    // ptr 0 = not created yet.
    std::vector<D3D12_CPU_DESCRIPTOR_HANDLE> sliceDsvs;
    // BeginColorSubresourcePass RTVs (index = subresource) and
    // BindShaderResourceMip SRVs (index = mip), on the same terms.
    std::vector<D3D12_CPU_DESCRIPTOR_HANDLE> subresourceRtvs;
    std::vector<D3D12_CPU_DESCRIPTOR_HANDLE> mipSrvs;

    void Release() {
        if (ownsResource)
            SafeRelease(resource);
        else
            resource = nullptr;
        SafeRelease(line);
    }
};

struct ShaderEntry {
    std::vector<u8> bytecode;
    ShaderStage stage{};

    void Release() {
        bytecode.clear();
    }
};

struct PipelineEntry {
    ID3D12PipelineState* pso = nullptr;
    D3D12_PRIMITIVE_TOPOLOGY topology = D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST;
    bool isCompute = false;
    // On the native root signature (gfx_native.h).
    bool native = false;
    // On the root signature with the pixel stage's u0..u3.
    bool pixelStorage = false;
    // The staged layout's, which the device owns; null on the others.
    ID3D12RootSignature* staged = nullptr;

    void Release() {
        SafeRelease(pso);
    }
};

struct SamplerEntry {
    D3D12_CPU_DESCRIPTOR_HANDLE samplerCpu{0};
    bool valid = false;

    void Release() {
        valid = false;
        samplerCpu = {0};
    }
};

struct SwapChainEntry {
    IDXGISwapChain3* swapChain = nullptr;
    HWND hwnd = nullptr;
    Format colorFormat = Format::R8G8B8A8_UNORM_SRGB;

    DXGI_FORMAT rtvDxgiFormat = DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
    UINT currentBackBufferIndex = 0;

    std::array<ID3D12Resource*, kFramesInFlight> backBuffers{};

    std::array<D3D12_CPU_DESCRIPTOR_HANDLE, kFramesInFlight> backBufferRtvs{};

    std::array<D3D12_CPU_DESCRIPTOR_HANDLE, kFramesInFlight> backBufferRtvsLinear{};

    DXGI_FORMAT rtvDxgiFormatLinear = DXGI_FORMAT_R8G8B8A8_UNORM;

    u64 proxyTexHandle = 0;
    u64 proxyTexHandleLinear = 0;

    void ReleaseBackBuffers() {
        for (auto& bb : backBuffers)
            SafeRelease(bb);
    }
    void Release() {
        ReleaseBackBuffers();
        SafeRelease(swapChain);
    }
};

class UploadRing {
public:
    bool Init(ID3D12Device* device, u64 sizeBytes);
    void Release();

    void BeginFrame(u64 nextFenceValue);
    void EndFrame(u64 signaledFenceValue);
    void Retire(u64 completedFenceValue);
    /// Frees the whole ring: only once the GPU has run everything recorded.
    void ReclaimAll();

    struct Allocation {
        void* cpu = nullptr;
        D3D12_GPU_VIRTUAL_ADDRESS gpu = 0;
        ID3D12Resource* resource = nullptr;
        u64 offset = 0;
    };
    /// Empty when the frames in flight still hold the room.
    Allocation Allocate(u64 size, u64 alignment = 256);

private:
    struct Retired {
        u64 fenceValue = 0;
        u64 head = 0;
    };

    ID3D12Resource* resource_ = nullptr;
    u8* mapped_ = nullptr;
    D3D12_GPU_VIRTUAL_ADDRESS gpuBase_ = 0;
    u64 capacity_ = 0;
    u64 head_ = 0;
    u64 tail_ = 0;

    std::vector<Retired> retiredQueue_;
    u64 currentFrameFence_ = 0;
};

class DescriptorHeapRing {
public:
    bool Init(ID3D12Device* device, D3D12_DESCRIPTOR_HEAP_TYPE type, u32 totalSize);
    void Release();

    void BeginFrame(u64 nextFenceValue);
    void EndFrame(u64 signaledFenceValue);
    void Retire(u64 completedFenceValue);
    /// Frees the whole ring: only once the GPU has run everything recorded.
    void ReclaimAll();
    /// Continues in an empty heap of the same type and size: one the GPU is
    /// done with, or a new one. The full one rests until the GPU has passed
    /// @p fenceValue, for the work already recorded against it. False when
    /// none can be made.
    bool Renew(ID3D12Device* device, u64 fenceValue, u64 completedFenceValue);

    struct Slice {
        D3D12_CPU_DESCRIPTOR_HANDLE cpu{0};
        D3D12_GPU_DESCRIPTOR_HANDLE gpu{0};
    };
    /// Empty when the frames in flight still hold the room.
    Slice Allocate(u32 count);

    ID3D12DescriptorHeap* Heap() const {
        return heap_;
    }
    u32 Stride() const {
        return stride_;
    }

private:
    struct Retired {
        u64 fenceValue = 0;
        u64 head = 0;
    };

    struct Resting {
        u64 fenceValue = 0;
        ID3D12DescriptorHeap* heap = nullptr;
    };

    ID3D12DescriptorHeap* heap_ = nullptr;
    std::vector<Resting> resting_;
    u32 stride_ = 0;
    u32 capacity_ = 0;
    // Running totals: 64 bits, as the capacity need not divide 2^32.
    u64 head_ = 0;
    u64 tail_ = 0;

    D3D12_CPU_DESCRIPTOR_HANDLE cpuBase_{0};
    D3D12_GPU_DESCRIPTOR_HANDLE gpuBase_{0};

    std::vector<Retired> retiredQueue_;
    u64 currentFrameFence_ = 0;
};

// CPU-only descriptors, in pages of `capacity`: a full page chains another,
// since a descriptor is copied out by value and pages never need to be adjacent.
class CpuDescriptorPool {
public:
    bool Init(ID3D12Device* device, D3D12_DESCRIPTOR_HEAP_TYPE type, u32 capacity);
    void Release();

    /// ptr 0 when no page can be made.
    D3D12_CPU_DESCRIPTOR_HANDLE Allocate();
    void Free(D3D12_CPU_DESCRIPTOR_HANDLE h);
    u32 Stride() const {
        return stride_;
    }

private:
    struct Page {
        ID3D12DescriptorHeap* heap = nullptr;
        SIZE_T cpuBase = 0;
        u32 head = 0;
    };
    bool AddPage();

    ID3D12Device* device_ = nullptr;
    D3D12_DESCRIPTOR_HEAP_TYPE type_{};
    u32 stride_ = 0;
    u32 capacity_ = 0;
    std::vector<Page> pages_;
    std::vector<SIZE_T> freeList_;
};

// `a` need not be a power of two: a structured buffer's ring slot aligns to a
// multiple of its element stride (48 for the bone palette).
inline u64 AlignUp(u64 v, u64 a) {
    return (v + a - 1) / a * a;
}

} // namespace whiteout::flakes::gfx::d3d12
