#include "d3d12_resources.h"

#include <algorithm>
#include <cstdio>

namespace whiteout::flakes::gfx::d3d12 {

bool UploadRing::Init(ID3D12Device* device, u64 sizeBytes) {
    capacity_ = sizeBytes;

    D3D12_HEAP_PROPERTIES hp{};
    hp.Type = D3D12_HEAP_TYPE_UPLOAD;

    D3D12_RESOURCE_DESC rd{};
    rd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    rd.Width = capacity_;
    rd.Height = 1;
    rd.DepthOrArraySize = 1;
    rd.MipLevels = 1;
    rd.Format = DXGI_FORMAT_UNKNOWN;
    rd.SampleDesc.Count = 1;
    rd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    rd.Flags = D3D12_RESOURCE_FLAG_NONE;

    HRESULT hr = device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &rd,
                                                 D3D12_RESOURCE_STATE_GENERIC_READ, nullptr,
                                                 IID_PPV_ARGS(&resource_));
    if (FAILED(hr))
        return false;

    D3D12_RANGE readRange{0, 0};
    hr = resource_->Map(0, &readRange, reinterpret_cast<void**>(&mapped_));
    if (FAILED(hr)) {
        SafeRelease(resource_);
        return false;
    }

    gpuBase_ = resource_->GetGPUVirtualAddress();
    head_ = 0;
    tail_ = 0;
    return true;
}

bool ConstantArena::Allocate(ID3D12Device* device, u64 size, Slice& out) {
    const u32 rounded = static_cast<u32>((size + 255) & ~u64{255});
    if (auto it = free_.find(rounded); it != free_.end() && !it->second.empty()) {
        out = it->second.back();
        it->second.pop_back();
        return true;
    }
    if (pages_.empty() || pages_.back().used + rounded > kPageBytes) {
        D3D12_HEAP_PROPERTIES hp{};
        hp.Type = D3D12_HEAP_TYPE_UPLOAD;
        D3D12_RESOURCE_DESC rd{};
        rd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        rd.Width = kPageBytes;
        rd.Height = 1;
        rd.DepthOrArraySize = 1;
        rd.MipLevels = 1;
        rd.Format = DXGI_FORMAT_UNKNOWN;
        rd.SampleDesc.Count = 1;
        rd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        rd.Flags = D3D12_RESOURCE_FLAG_NONE;
        Page page;
        if (FAILED(device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &rd,
                                                   D3D12_RESOURCE_STATE_GENERIC_READ, nullptr,
                                                   IID_PPV_ARGS(&page.resource))))
            return false;
        D3D12_RANGE readRange{0, 0};
        if (FAILED(page.resource->Map(0, &readRange, reinterpret_cast<void**>(&page.cpu)))) {
            SafeRelease(page.resource);
            return false;
        }
        page.gpu = page.resource->GetGPUVirtualAddress();
        pages_.push_back(page);
    }
    Page& page = pages_.back();
    out = {static_cast<u32>(pages_.size() - 1), static_cast<u32>(page.used), rounded, page.cpu + page.used,
           page.gpu + page.used};
    page.used += rounded;
    return true;
}

void ConstantArena::Free(const Slice& slice, u64 fenceValue) {
    pending_.push_back({fenceValue, slice});
}

void ConstantArena::Retire(u64 completedFenceValue) {
    usize keep = 0;
    for (usize i = 0; i < pending_.size(); ++i) {
        const auto entry = pending_[i];
        if (entry.first <= completedFenceValue)
            free_[entry.second.size].push_back(entry.second);
        else
            pending_[keep++] = entry;
    }
    pending_.resize(keep);
}

void ConstantArena::Release() {
    for (Page& page : pages_) {
        page.resource->Unmap(0, nullptr);
        SafeRelease(page.resource);
    }
    pages_.clear();
    free_.clear();
    pending_.clear();
}

namespace {

// What a block's buffers may be read as, all at once.
constexpr D3D12_RESOURCE_STATES kBlockRead =
    D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER | D3D12_RESOURCE_STATE_INDEX_BUFFER |
    D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE |
    D3D12_RESOURCE_STATE_COPY_SOURCE;

D3D12_RESOURCE_BARRIER Moved(BufferBlocks::Block& block, D3D12_RESOURCE_STATES to) {
    D3D12_RESOURCE_BARRIER b{};
    b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    b.Transition.pResource = block.resource;
    b.Transition.StateBefore = block.state;
    b.Transition.StateAfter = to;
    b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    block.state = to;
    return b;
}

} // namespace

bool BufferBlocks::Allocate(ID3D12Device* device, u64 size, u64 alignment, Range& out) {
    size = (size + 15) & ~u64{15};
    u64 held = 0;
    for (const auto& block : blocks_) {
        if (const u64 at = block->ranges.Take(size, alignment); at != RangeAllocator::kNone) {
            out = {block.get(), at, size};
            return true;
        }
        held += block->bytes;
    }
    // As much again as there is, so a small scene holds little.
    auto block = std::make_unique<Block>(std::max(size, std::clamp(held, kSmallestBlock, kLargestBlock)));
    D3D12_HEAP_PROPERTIES hp{};
    hp.Type = D3D12_HEAP_TYPE_DEFAULT;
    D3D12_RESOURCE_DESC rd{};
    rd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    rd.Width = block->bytes;
    rd.Height = 1;
    rd.DepthOrArraySize = 1;
    rd.MipLevels = 1;
    rd.Format = DXGI_FORMAT_UNKNOWN;
    rd.SampleDesc.Count = 1;
    rd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    if (FAILED(device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &rd, block->state, nullptr,
                                               IID_PPV_ARGS(&block->resource))))
        return false;
    block->gpu = block->resource->GetGPUVirtualAddress();
    out = {block.get(), block->ranges.Take(size, alignment), size};
    blocks_.push_back(std::move(block));
    return true;
}

void BufferBlocks::Free(const Range& range, u64 fenceValue) {
    pending_.push_back({fenceValue, range});
}

void BufferBlocks::Retire(u64 completedFenceValue) {
    if (pending_.empty())
        return;
    std::erase_if(pending_, [&](const std::pair<u64, Range>& entry) {
        if (entry.first > completedFenceValue)
            return false;
        entry.second.block->ranges.Give(entry.second.offset, entry.second.size);
        return true;
    });
    // One empty block is kept for the next model; the others go back.
    bool kept = false;
    std::erase_if(blocks_, [&](const std::unique_ptr<Block>& block) {
        if (!block->ranges.Empty() || !std::exchange(kept, true))
            return false;
        block->resource->Release();
        return true;
    });
}

void BufferBlocks::Release() {
    for (const auto& block : blocks_)
        block->resource->Release();
    blocks_.clear();
    writing_.clear();
    pending_.clear();
}

void BufferBlocks::BeginWrites(ID3D12GraphicsCommandList* cmd, Block& block) {
    if (block.state == D3D12_RESOURCE_STATE_COPY_DEST)
        return;
    const D3D12_RESOURCE_BARRIER b = Moved(block, D3D12_RESOURCE_STATE_COPY_DEST);
    cmd->ResourceBarrier(1, &b);
    writing_.push_back(&block);
}

void BufferBlocks::MakeReadable(ID3D12GraphicsCommandList* cmd) {
    std::vector<D3D12_RESOURCE_BARRIER> barriers;
    barriers.reserve(writing_.size());
    for (Block* block : writing_)
        barriers.push_back(Moved(*block, kBlockRead));
    cmd->ResourceBarrier(static_cast<UINT>(barriers.size()), barriers.data());
    writing_.clear();
}

void UploadRing::Release() {
    if (resource_) {
        resource_->Unmap(0, nullptr);
        SafeRelease(resource_);
    }
    mapped_ = nullptr;
    gpuBase_ = 0;
    capacity_ = 0;
    head_ = 0;
    tail_ = 0;
    retiredQueue_.clear();
}

void UploadRing::BeginFrame(u64 nextFenceValue) {
    currentFrameFence_ = nextFenceValue;
}

void UploadRing::EndFrame(u64 signaledFenceValue) {
    retiredQueue_.push_back({signaledFenceValue, head_});
}

void UploadRing::Retire(u64 completedFenceValue) {

    while (!retiredQueue_.empty() && retiredQueue_.front().fenceValue <= completedFenceValue) {
        tail_ = retiredQueue_.front().head;
        retiredQueue_.erase(retiredQueue_.begin());
    }
}

void UploadRing::ReclaimAll() {
    tail_ = head_;
    retiredQueue_.clear();
}

UploadRing::Allocation UploadRing::Allocate(u64 size, u64 alignment) {
    Allocation out{};
    if (size == 0 || size > capacity_)
        return out;

    u64 pos = head_ % capacity_;
    u64 aligned = AlignUp(pos, alignment);
    u64 pad = aligned - pos;

    if (aligned + size > capacity_) {
        pad += (capacity_ - aligned);
        aligned = 0;
    }
    // Never onto copies the frames in flight have yet to run.
    if (head_ + pad + size - tail_ > capacity_)
        return out;

    out.cpu = mapped_ + aligned;
    out.gpu = gpuBase_ + aligned;
    out.resource = resource_;
    out.offset = aligned;
    head_ += pad + size;
    return out;
}

bool DescriptorHeapRing::Init(ID3D12Device* device, D3D12_DESCRIPTOR_HEAP_TYPE type,
                              u32 totalSize) {
    D3D12_DESCRIPTOR_HEAP_DESC hd{};
    hd.Type = type;
    hd.NumDescriptors = totalSize;
    hd.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;

    HRESULT hr = device->CreateDescriptorHeap(&hd, IID_PPV_ARGS(&heap_));
    if (FAILED(hr))
        return false;

    stride_ = device->GetDescriptorHandleIncrementSize(type);
    capacity_ = totalSize;
    head_ = 0;
    tail_ = 0;
    cpuBase_ = heap_->GetCPUDescriptorHandleForHeapStart();
    gpuBase_ = heap_->GetGPUDescriptorHandleForHeapStart();
    return true;
}

void DescriptorHeapRing::Release() {
    SafeRelease(heap_);
    for (Resting& r : resting_)
        SafeRelease(r.heap);
    resting_.clear();
    stride_ = 0;
    capacity_ = 0;
    head_ = 0;
    tail_ = 0;
    cpuBase_ = {0};
    gpuBase_ = {0};
    retiredQueue_.clear();
}

void DescriptorHeapRing::BeginFrame(u64 nextFenceValue) {
    currentFrameFence_ = nextFenceValue;
}

void DescriptorHeapRing::EndFrame(u64 signaledFenceValue) {
    retiredQueue_.push_back({signaledFenceValue, head_});
}

void DescriptorHeapRing::Retire(u64 completedFenceValue) {
    while (!retiredQueue_.empty() && retiredQueue_.front().fenceValue <= completedFenceValue) {
        tail_ = retiredQueue_.front().head;
        retiredQueue_.erase(retiredQueue_.begin());
    }
}

void DescriptorHeapRing::ReclaimAll() {
    tail_ = head_;
    retiredQueue_.clear();
}

bool DescriptorHeapRing::Renew(ID3D12Device* device, u64 fenceValue, u64 completedFenceValue) {
    ID3D12DescriptorHeap* next = nullptr;
    const auto rested = std::find_if(resting_.begin(), resting_.end(), [&](const Resting& r) {
        return r.fenceValue <= completedFenceValue;
    });
    if (rested != resting_.end()) {
        next = rested->heap;
        resting_.erase(rested);
    } else {
        const D3D12_DESCRIPTOR_HEAP_DESC hd = heap_->GetDesc();
        if (FAILED(device->CreateDescriptorHeap(&hd, IID_PPV_ARGS(&next))))
            return false;
    }
    resting_.push_back({fenceValue, heap_});
    heap_ = next;
    head_ = 0;
    tail_ = 0;
    cpuBase_ = heap_->GetCPUDescriptorHandleForHeapStart();
    gpuBase_ = heap_->GetGPUDescriptorHandleForHeapStart();
    retiredQueue_.clear();
    return true;
}

DescriptorHeapRing::Slice DescriptorHeapRing::Allocate(u32 count) {
    Slice s{};
    if (count == 0 || count > capacity_)
        return s;

    u64 pos = head_ % capacity_;
    u64 pad = 0;
    if (pos + count > capacity_) {
        pad = capacity_ - pos;
        pos = 0;
    }
    // Never onto tables the frames in flight have yet to read.
    if (head_ + pad + count - tail_ > capacity_)
        return s;

    s.cpu.ptr = cpuBase_.ptr + static_cast<SIZE_T>(pos) * stride_;
    s.gpu.ptr = gpuBase_.ptr + static_cast<UINT64>(pos) * stride_;
    head_ += pad + count;
    return s;
}

bool CpuDescriptorPool::Init(ID3D12Device* device, D3D12_DESCRIPTOR_HEAP_TYPE type, u32 capacity) {
    device_ = device;
    type_ = type;
    capacity_ = capacity;
    stride_ = device->GetDescriptorHandleIncrementSize(type);
    return AddPage();
}

bool CpuDescriptorPool::AddPage() {
    D3D12_DESCRIPTOR_HEAP_DESC hd{};
    hd.Type = type_;
    hd.NumDescriptors = capacity_;
    hd.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_NONE;

    Page page{};
    if (FAILED(device_->CreateDescriptorHeap(&hd, IID_PPV_ARGS(&page.heap))))
        return false;
    page.cpuBase = page.heap->GetCPUDescriptorHandleForHeapStart().ptr;
    pages_.push_back(page);
    return true;
}

void CpuDescriptorPool::Release() {
    for (Page& page : pages_)
        SafeRelease(page.heap);
    pages_.clear();
    freeList_.clear();
    device_ = nullptr;
    stride_ = 0;
    capacity_ = 0;
}

D3D12_CPU_DESCRIPTOR_HANDLE CpuDescriptorPool::Allocate() {
    D3D12_CPU_DESCRIPTOR_HANDLE out{0};
    if (!freeList_.empty()) {
        out.ptr = freeList_.back();
        freeList_.pop_back();
        return out;
    }
    if (pages_.empty() || pages_.back().head >= capacity_) {
        if (!device_ || !AddPage()) {
            std::fprintf(stderr, "[d3d12] CPU descriptor pool (type %d) cannot grow\n",
                         static_cast<int>(type_));
            return out;
        }
    }
    Page& page = pages_.back();
    out.ptr = page.cpuBase + static_cast<SIZE_T>(page.head++) * stride_;
    return out;
}

void CpuDescriptorPool::Free(D3D12_CPU_DESCRIPTOR_HANDLE h) {
    if (!h.ptr)
        return;
    for (const Page& page : pages_) {
        if (h.ptr >= page.cpuBase &&
            h.ptr < page.cpuBase + static_cast<SIZE_T>(page.head) * stride_) {
            freeList_.push_back(h.ptr);
            return;
        }
    }
}

} // namespace whiteout::flakes::gfx::d3d12
