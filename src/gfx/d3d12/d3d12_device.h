#pragma once

#include "d3d12_resources.h"
#include "gfx/gfx.h"
#include "gfx/gfx_native.h"

#include <array>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace whiteout::flakes::gfx::d3d12 {

// See gfx::EnumerateDevices — DXGI-backed device name listing.
std::vector<std::string> EnumerateAdapterNames();

class D3D12CommandList;

class D3D12Device final : public IGFXDevice, public INativeDxilDevice {
public:
    D3D12Device();
    ~D3D12Device() override;

    bool Init(bool enableValidation);

    BufferHandle CreateBuffer(const BufferDesc&, const void* initial) override;
    TextureHandle CreateTexture(const TextureDesc&, const void* initialPixels) override;
    ShaderHandle CreateShader(ShaderStage, const void* bytecode, usize size) override;
    PipelineHandle CreateGraphicsPipeline(const GraphicsPipelineDesc&) override;
    PipelineHandle CreateComputePipeline(const ComputePipelineDesc&) override;
    SamplerHandle CreateSampler(const SamplerDesc&) override;

    void Destroy(BufferHandle) override;
    void Destroy(TextureHandle) override;
    void Destroy(ShaderHandle) override;
    void Destroy(PipelineHandle) override;
    void Destroy(SamplerHandle) override;

    void UpdateBuffer(BufferHandle, const void* data, usize size) override;
    void* MapBuffer(BufferHandle) override;
    void UnmapBuffer(BufferHandle) override;

    SwapChainHandle CreateSwapChain(void* nativeWindowHandle, i32 width, i32 height,
                                    Format colorFormat) override;
    void ResizeSwapChain(SwapChainHandle, i32 width, i32 height) override;
    void DestroySwapChain(SwapChainHandle) override;
    void Present(SwapChainHandle) override;
    void WaitIdle() override;
    bool ReadbackTexture(TextureHandle h, i32 width, i32 height,
                         std::vector<u8>& outRgba) override;
    TextureHandle GetSwapChainBackBuffer(SwapChainHandle) override;
    TextureHandle GetSwapChainBackBufferLinear(SwapChainHandle) override;
    Format GetSwapChainFormat(SwapChainHandle) const override;

    TextureHandle CreateColorTarget(i32 w, i32 h, Format f) override;
    TextureHandle CreateDepthTarget(i32 w, i32 h, Format f) override;
    bool IsTextureSrgb(TextureHandle) const override;
    bool SupportsPixelStorage(Format format) const override;

    IGFXCommandList* GetImmediateContext() override;

    Format PreferredDepthStencilFormat() const override;

    INativeDxilDevice* NativeDxil() override {
        return this;
    }
    PipelineHandle CreateNativeGraphicsPipeline(const GraphicsPipelineDesc&) override;
    PipelineHandle CreateNativeComputePipeline(const ComputePipelineDesc&) override;
    NativeLayoutHandle CreateStagedLayout(std::span<const NativeSampler> samplers) override;
    PipelineHandle CreateStagedPipeline(const GraphicsPipelineDesc&, NativeLayoutHandle) override;
    TextureHandle CreateVolumeTexture(const VolumeTextureDesc&, const void* initial) override;
    // Made on the first native pipeline; null before.
    ID3D12RootSignature* GetNativeRS() const {
        return nativeRS_;
    }

    GfxApi GetApi() const override {
        return GfxApi::D3D12;
    }
    const char* GetDeviceName() const override {
        return deviceName_.c_str();
    }

    ID3D12Device* GetDevice() const {
        return device_;
    }
    ID3D12GraphicsCommandList* GetCmdList() const {
        return cmdList_;
    }
    ID3D12RootSignature* GetGraphicsRS() const {
        return graphicsRS_;
    }
    ID3D12RootSignature* GetStorageRS() const {
        return storageRS_;
    }
    ID3D12RootSignature* GetComputeRS() const {
        return computeRS_;
    }

    /// Moves the CBV/SRV/UAV ring to a fresh heap when the work in flight
    /// fills it; the command list rebinds. False if the heap cannot be made.
    bool ReplaceCbvSrvUavHeap();
    DescriptorHeapRing& CbvSrvUavRing() {
        return cbvSrvUavRing_;
    }
    DescriptorHeapRing& SamplerRing() {
        return samplerRing_;
    }
    // The bytes the buffers' own upload rings have taken (C33), as Vulkan's
    // shared-block cursor reads: what was asked for over the run, which a
    // Destroy does not give back, so a rebuild's spend is a difference of two
    // readings and never the memory alive now.
    u64 SharedBlockUsed() const override {
        return ownRingBytes_;
    }

    UploadRing& Upload() {
        return uploadRing_;
    }
    BufferBlocks& Blocks() {
        return bufferBlocks_;
    }

    BufferEntry* GetBuffer(BufferHandle h) {
        return buffers_.Get(static_cast<u64>(h));
    }
    TextureEntry* GetTexture(TextureHandle h) {
        return textures_.Get(static_cast<u64>(h));
    }
    // DSV of one slice of a depth texture array; ptr 0 when out of range.
    D3D12_CPU_DESCRIPTOR_HANDLE DepthSliceDsv(TextureEntry& e, u32 slice);
    // RTV of one mip of one array slice of a colour target; ptr 0 when out of range.
    D3D12_CPU_DESCRIPTOR_HANDLE SubresourceRtv(TextureEntry& e, u32 mip, u32 slice);
    // The texture's SRV narrowed to one mip, every slice; ptr 0 when out of range.
    D3D12_CPU_DESCRIPTOR_HANDLE MipSrv(TextureEntry& e, u32 mip);
    PipelineEntry* GetPipeline(PipelineHandle h) {
        return pipelines_.Get(static_cast<u64>(h));
    }
    SamplerEntry* GetSampler(SamplerHandle h) {
        return samplers_.Get(static_cast<u64>(h));
    }
    SwapChainEntry* GetSwapChain(SwapChainHandle h) {
        return swapChains_.Get(static_cast<u64>(h));
    }

    D3D12_CPU_DESCRIPTOR_HANDLE GetNullSrv() const {
        return nullSrv_;
    }
    // An empty view of the shape a native program declares.
    D3D12_CPU_DESCRIPTOR_HANDLE NullSrvOf(NativeShape shape);
    // Makes TextureEntry::line of a texture of one row, empty and to be copied to;
    // false where it has more, or a format no line can have.
    bool MakeLine(TextureEntry& e);
    D3D12_CPU_DESCRIPTOR_HANDLE GetNullUav() const {
        return nullUav_;
    }
    D3D12_CPU_DESCRIPTOR_HANDLE GetNullSampler() const {
        return nullSampler_;
    }
    // What an unbound PS sampler slot reads: the states the root signature used
    // to hold as static samplers (s4 wrap, s9/s10 shadow compare, s11..s15
    // clamp), point-clamp elsewhere.
    D3D12_CPU_DESCRIPTOR_HANDLE GetDefaultSamplerPs(u32 slot) const {
        return defaultSamplersPs_[slot];
    }

    // A shader-visible table holding `count` samplers, shared by every draw that
    // binds the same set. The sampler heap is capped at 2048 descriptors, far
    // fewer than draws x slots, but a frame only uses a handful of distinct sets.
    D3D12_GPU_DESCRIPTOR_HANDLE SamplerTable(const D3D12_CPU_DESCRIPTOR_HANDLE* samplers,
                                             u32 count);

private:
    bool CreateDeviceAndQueue();
    bool CreateCommandInfra();
    bool CreateDescriptorPools();
    bool CreateRootSignatures();
    bool CreateNativeRootSignature();
    bool CreateNullDescriptors();
    PipelineHandle BuildGraphicsPipeline(const GraphicsPipelineDesc&, ID3D12RootSignature* rootSig,
                                         bool native);
    PipelineHandle BuildComputePipeline(const ComputePipelineDesc&, ID3D12RootSignature* rootSig,
                                        bool native);
    bool OpenCommandList();

    void FlushGpu();
    void WaitForFence(u64 value);
    // Logs, once, why the device was removed, with what DRED recorded.
    void ReportDeviceRemoved(const char* where);
    // A fresh sampler heap once SamplerTable has filled this one.
    bool ReplaceSamplerHeap();
    // The next slot of a buffer's own upload ring (C33), past any the GPU has
    // yet to read.
    UploadRing::Allocation NextSlot(BufferEntry& e);
    // Records staged bytes into the start of a buffer that only the card reads;
    // one with a resource of its own is in the state @p after from then on.
    void RecordWrite(BufferEntry& e, const UploadRing::Allocation& from, u64 size,
                     D3D12_RESOURCE_STATES after);

    void RefreshProxyTexture(SwapChainEntry& sc);

    ID3D12Device* device_ = nullptr;
    IDXGIFactory4* factory_ = nullptr;
    ID3D12CommandQueue* queue_ = nullptr;

    ID3D12CommandAllocator* allocators_[kFramesInFlight]{};
    ID3D12GraphicsCommandList* cmdList_ = nullptr;
    ID3D12Fence* fence_ = nullptr;
    HANDLE fenceEvent_ = nullptr;
    u64 fenceValue_ = 0;
    u64 completedFence_ = 0; // a recent GetCompletedValue, refreshed when too old
    u64 frameFenceValues_[kFramesInFlight]{};
    u32 frameIndex_ = 0;
    bool cmdListOpen_ = false;

    ID3D12RootSignature* graphicsRS_ = nullptr;
    // graphicsRS_ and a table of the textures a pixel program writes.
    ID3D12RootSignature* storageRS_ = nullptr;
    ID3D12RootSignature* computeRS_ = nullptr;
    ID3D12RootSignature* nativeRS_ = nullptr;
    std::vector<ID3D12RootSignature*> stagedRS_;

    CpuDescriptorPool rtvPool_;
    CpuDescriptorPool dsvPool_;
    CpuDescriptorPool cbvSrvUavPool_;
    CpuDescriptorPool samplerPool_;

    DescriptorHeapRing cbvSrvUavRing_;
    DescriptorHeapRing samplerRing_;

    UploadRing uploadRing_;
    ConstantArena constantArena_;
    BufferBlocks bufferBlocks_;
    u64 ownRingBytes_ = 0;

    D3D12_CPU_DESCRIPTOR_HANDLE nullSrv_{0};
    std::array<D3D12_CPU_DESCRIPTOR_HANDLE, static_cast<usize>(NativeShape::Count)> nullShapes_{};
    D3D12_CPU_DESCRIPTOR_HANDLE nullUav_{0};
    D3D12_CPU_DESCRIPTOR_HANDLE nullSampler_{0};
    std::array<D3D12_CPU_DESCRIPTOR_HANDLE, kSamplersPerStage> defaultSamplersPs_{};

    // Keyed by the source CPU handles, with the count in the last element.
    using SamplerTableKey = std::array<SIZE_T, kSamplersPerStage + 1>;
    std::map<SamplerTableKey, D3D12_GPU_DESCRIPTOR_HANDLE> samplerTables_;
    u32 samplerTableHead_ = 0;

    SlotMap<BufferEntry> buffers_;
    SlotMap<TextureEntry> textures_;
    SlotMap<ShaderEntry> shaders_;
    SlotMap<PipelineEntry> pipelines_;
    SlotMap<SamplerEntry> samplers_;
    SlotMap<SwapChainEntry> swapChains_;

    struct PendingDelete {
        IUnknown* obj;
        u64 fenceValue;
    };
    std::vector<PendingDelete> pendingDeletes_;
    void DeferredRelease(IUnknown* obj);
    void FlushPendingDeletes(u64 completedFenceValue);
    /// Upload memory for this frame: the ring, or past its room an overflow
    /// page released with the frame.
    UploadRing::Allocation Stage(u64 size, u64 alignment = 256);
    // The overflow page Stage is filling, valid until the fence it was made
    // under is signalled.
    struct OverflowPage {
        ID3D12Resource* resource = nullptr;
        u8* cpu = nullptr;
        D3D12_GPU_VIRTUAL_ADDRESS gpu = 0;
        u64 capacity = 0;
        u64 used = 0;
        u64 fence = 0;
    };
    OverflowPage overflow_;

    std::unique_ptr<D3D12CommandList> immediateCtx_;
    std::string deviceName_;
    bool enableValidation_ = false;
    bool removalReported_ = false;
    bool fenceTimeoutReported_ = false;
    bool presentFailReported_ = false;
};

} // namespace whiteout::flakes::gfx::d3d12
