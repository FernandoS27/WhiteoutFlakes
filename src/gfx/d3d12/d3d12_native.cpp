// The native programs' half of the D3D12 device (gfx_native.h): their root
// signature, their pipelines and the volumes they read and write (which the
// portable interface creates too).

#include "d3d12_device.h"

#include <algorithm>
#include <cstring>
#include <vector>

namespace whiteout::flakes::gfx::d3d12 {

bool D3D12Device::CreateNativeRootSignature() {
    if (nativeRS_)
        return true;

    D3D12_DESCRIPTOR_RANGE srv{};
    srv.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
    srv.NumDescriptors = NativeDxilLimits::kTextures;
    D3D12_DESCRIPTOR_RANGE uav{};
    uav.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_UAV;
    uav.NumDescriptors = NativeDxilLimits::kStorage;
    D3D12_DESCRIPTOR_RANGE sampler{};
    sampler.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SAMPLER;
    sampler.NumDescriptors = NativeDxilLimits::kSamplers;

    D3D12_ROOT_PARAMETER params[static_cast<u32>(NativeRP::Count)] = {};
    for (u32 i = 0; i < NativeDxilLimits::kConstants; ++i) {
        auto& p = params[static_cast<u32>(NativeRP::CBV_0) + i];
        p.ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
        p.Descriptor.ShaderRegister = i;
        p.ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
    }
    const auto table = [&](NativeRP slot, const D3D12_DESCRIPTOR_RANGE& range) {
        auto& p = params[static_cast<u32>(slot)];
        p.ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        p.DescriptorTable.NumDescriptorRanges = 1;
        p.DescriptorTable.pDescriptorRanges = &range;
        p.ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
    };
    table(NativeRP::SRV_TABLE, srv);
    table(NativeRP::UAV_TABLE, uav);
    table(NativeRP::SAMPLER_TABLE, sampler);

    D3D12_ROOT_SIGNATURE_DESC rsd{};
    rsd.NumParameters = static_cast<UINT>(NativeRP::Count);
    rsd.pParameters = params;
    rsd.Flags = D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;

    ID3DBlob* blob = nullptr;
    ID3DBlob* err = nullptr;
    HRESULT hr = D3D12SerializeRootSignature(&rsd, D3D_ROOT_SIGNATURE_VERSION_1, &blob, &err);
    if (SUCCEEDED(hr))
        hr = device_->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(),
                                          IID_PPV_ARGS(&nativeRS_));
    SafeRelease(blob);
    SafeRelease(err);
    return SUCCEEDED(hr);
}

PipelineHandle D3D12Device::CreateNativeGraphicsPipeline(const GraphicsPipelineDesc& desc) {
    if (!CreateNativeRootSignature())
        return PipelineHandle::Invalid;
    return BuildGraphicsPipeline(desc, nativeRS_, true);
}

PipelineHandle D3D12Device::CreateNativeComputePipeline(const ComputePipelineDesc& desc) {
    if (!CreateNativeRootSignature())
        return PipelineHandle::Invalid;
    return BuildComputePipeline(desc, nativeRS_, true);
}

NativeLayoutHandle D3D12Device::CreateStagedLayout(std::span<const NativeSampler> samplers) {
    D3D12_DESCRIPTOR_RANGE srv{};
    srv.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
    srv.NumDescriptors = NativeStagedLimits::kTextures;

    D3D12_ROOT_PARAMETER params[static_cast<u32>(StagedRP::Count)] = {};
    for (u32 i = 0; i < 2 * NativeStagedLimits::kConstants; ++i) {
        const bool vertex = i < static_cast<u32>(StagedRP::CBV_PS_0);
        params[i].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
        params[i].Descriptor.ShaderRegister = i % NativeStagedLimits::kConstants;
        params[i].ShaderVisibility =
            vertex ? D3D12_SHADER_VISIBILITY_VERTEX : D3D12_SHADER_VISIBILITY_PIXEL;
    }
    auto& table = params[static_cast<u32>(StagedRP::SRV_TABLE)];
    table.ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    table.DescriptorTable = {1, &srv};
    table.ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;

    std::vector<D3D12_STATIC_SAMPLER_DESC> fixed(samplers.size());
    const auto address = [](NativeAddress a) {
        return static_cast<D3D12_TEXTURE_ADDRESS_MODE>(D3D12_TEXTURE_ADDRESS_MODE_WRAP +
                                                       static_cast<int>(a));
    };
    static_assert(D3D12_TEXTURE_ADDRESS_MODE_BORDER == D3D12_TEXTURE_ADDRESS_MODE_WRAP +
                                                           static_cast<int>(NativeAddress::Border));
    for (usize i = 0; i < samplers.size(); ++i) {
        auto& s = fixed[i];
        s.Filter = samplers[i].anisotropy > 1 ? D3D12_FILTER_ANISOTROPIC : D3D12_FILTER_MIN_MAG_MIP_LINEAR;
        s.MaxAnisotropy = samplers[i].anisotropy;
        s.AddressU = address(samplers[i].u);
        s.AddressV = address(samplers[i].v);
        s.AddressW = D3D12_TEXTURE_ADDRESS_MODE_WRAP;
        s.ComparisonFunc = D3D12_COMPARISON_FUNC_LESS_EQUAL;
        s.BorderColor = D3D12_STATIC_BORDER_COLOR_TRANSPARENT_BLACK;
        s.MaxLOD = D3D12_FLOAT32_MAX;
        s.ShaderRegister = samplers[i].reg;
        s.ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
    }

    D3D12_ROOT_SIGNATURE_DESC rsd{};
    rsd.NumParameters = static_cast<UINT>(StagedRP::Count);
    rsd.pParameters = params;
    rsd.NumStaticSamplers = static_cast<UINT>(fixed.size());
    rsd.pStaticSamplers = fixed.data();
    rsd.Flags = D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;

    ID3DBlob* blob = nullptr;
    ID3DBlob* err = nullptr;
    ID3D12RootSignature* made = nullptr;
    HRESULT hr = D3D12SerializeRootSignature(&rsd, D3D_ROOT_SIGNATURE_VERSION_1, &blob, &err);
    if (SUCCEEDED(hr))
        hr = device_->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(),
                                          IID_PPV_ARGS(&made));
    SafeRelease(blob);
    SafeRelease(err);
    if (FAILED(hr))
        return NativeLayoutHandle::Invalid;
    stagedRS_.push_back(made);
    return static_cast<NativeLayoutHandle>(stagedRS_.size());
}

PipelineHandle D3D12Device::CreateStagedPipeline(const GraphicsPipelineDesc& desc,
                                                 NativeLayoutHandle layout) {
    const u32 index = static_cast<u32>(layout);
    if (index == 0 || index > stagedRS_.size())
        return PipelineHandle::Invalid;
    const PipelineHandle made = BuildGraphicsPipeline(desc, stagedRS_[index - 1], false);
    if (auto* entry = GetPipeline(made))
        entry->staged = stagedRS_[index - 1];
    return made;
}

bool D3D12Device::MakeLine(TextureEntry& e) {
    if (!e.resource || !e.hasSrv || e.desc.height != 1 || e.desc.arraySize > 1 || e.volumeDepth)
        return false;
    D3D12_HEAP_PROPERTIES hp{};
    hp.Type = D3D12_HEAP_TYPE_DEFAULT;
    D3D12_RESOURCE_DESC rd = e.resource->GetDesc();
    rd.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE1D;
    rd.Alignment = 0;
    rd.Flags = D3D12_RESOURCE_FLAG_NONE;
    if (FAILED(device_->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &rd, D3D12_RESOURCE_STATE_COPY_DEST,
                                                nullptr, IID_PPV_ARGS(&e.line))))
        return false;
    D3D12_SHADER_RESOURCE_VIEW_DESC sd{};
    sd.Format = rd.Format;
    sd.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE1D;
    sd.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    sd.Texture1D.MipLevels = rd.MipLevels;
    e.lineSrvCpu = cbvSrvUavPool_.Allocate();
    device_->CreateShaderResourceView(e.line, &sd, e.lineSrvCpu);
    return true;
}

D3D12_CPU_DESCRIPTOR_HANDLE D3D12Device::NullSrvOf(NativeShape shape) {
    auto& view = nullShapes_[static_cast<usize>(shape)];
    if (view.ptr)
        return view;
    D3D12_SHADER_RESOURCE_VIEW_DESC sd{};
    sd.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    sd.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    switch (shape) {
    case NativeShape::Buffer:
        sd.ViewDimension = D3D12_SRV_DIMENSION_BUFFER;
        sd.Buffer.NumElements = 1;
        break;
    case NativeShape::RawBuffer:
        sd.Format = DXGI_FORMAT_R32_TYPELESS;
        sd.ViewDimension = D3D12_SRV_DIMENSION_BUFFER;
        sd.Buffer.NumElements = 1;
        sd.Buffer.Flags = D3D12_BUFFER_SRV_FLAG_RAW;
        break;
    case NativeShape::Line:
        sd.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE1D;
        sd.Texture1D.MipLevels = 1;
        break;
    case NativeShape::Volume:
        sd.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE3D;
        sd.Texture3D.MipLevels = 1;
        break;
    case NativeShape::Cube:
        sd.ViewDimension = D3D12_SRV_DIMENSION_TEXTURECUBE;
        sd.TextureCube.MipLevels = 1;
        break;
    case NativeShape::Cubes:
        sd.ViewDimension = D3D12_SRV_DIMENSION_TEXTURECUBEARRAY;
        sd.TextureCubeArray.MipLevels = 1;
        sd.TextureCubeArray.NumCubes = 1;
        break;
    case NativeShape::Planes:
        sd.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2DARRAY;
        sd.Texture2DArray.MipLevels = 1;
        sd.Texture2DArray.ArraySize = 1;
        break;
    default:
        return nullSrv_;
    }
    view = cbvSrvUavPool_.Allocate();
    device_->CreateShaderResourceView(nullptr, &sd, view);
    return view;
}

TextureHandle D3D12Device::CreateVolumeTexture(const VolumeTextureDesc& desc,
                                               const void* initial) {
    if (desc.width <= 0 || desc.height <= 0 || desc.depth <= 0)
        return TextureHandle::Invalid;
    const UINT16 mips = static_cast<UINT16>(std::max(1, desc.mipLevels));

    TextureEntry entry{};
    entry.desc.width = desc.width;
    entry.desc.height = desc.height;
    entry.desc.mipLevels = mips;
    entry.desc.format = desc.format;
    entry.desc.usage = desc.renderTarget ? TextureUsage::ShaderResource | TextureUsage::RenderTarget
                                         : TextureUsage::ShaderResource;
    entry.volumeDepth = static_cast<u32>(desc.depth);

    D3D12_HEAP_PROPERTIES hp{};
    hp.Type = D3D12_HEAP_TYPE_DEFAULT;
    D3D12_RESOURCE_DESC rd{};
    rd.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE3D;
    rd.Width = static_cast<UINT64>(desc.width);
    rd.Height = static_cast<UINT>(desc.height);
    rd.DepthOrArraySize = static_cast<UINT16>(desc.depth);
    rd.MipLevels = mips;
    rd.Format = ToDXGI(desc.format);
    rd.SampleDesc.Count = 1;
    rd.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
    rd.Flags = D3D12_RESOURCE_FLAG_NONE;
    if (desc.storage)
        rd.Flags |= D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
    if (desc.renderTarget)
        rd.Flags |= D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;

    const D3D12_RESOURCE_STATES first =
        initial ? D3D12_RESOURCE_STATE_COPY_DEST : D3D12_RESOURCE_STATE_COMMON;
    if (FAILED(device_->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &rd, first, nullptr,
                                                IID_PPV_ARGS(&entry.resource))))
        return TextureHandle::Invalid;
    entry.currentState = first;

    if (initial) {
        std::vector<D3D12_PLACED_SUBRESOURCE_FOOTPRINT> layouts(mips);
        std::vector<UINT> rows(mips);
        std::vector<UINT64> rowBytes(mips);
        UINT64 total = 0;
        device_->GetCopyableFootprints(&rd, 0, mips, 0, layouts.data(), rows.data(),
                                       rowBytes.data(), &total);
        auto alloc = Stage(total, D3D12_TEXTURE_DATA_PLACEMENT_ALIGNMENT);
        if (!alloc.cpu) {
            SafeRelease(entry.resource);
            return TextureHandle::Invalid;
        }
        // Packed rows in, slice after slice; a slice's pitch out is its rows'.
        const u8* src = static_cast<const u8*>(initial);
        for (UINT m = 0; m < mips; ++m) {
            const auto& fp = layouts[m];
            u8* dst = static_cast<u8*>(alloc.cpu) + fp.Offset;
            const usize slicePitch = static_cast<usize>(fp.Footprint.RowPitch) * rows[m];
            for (UINT z = 0; z < fp.Footprint.Depth; ++z)
                for (UINT y = 0; y < rows[m]; ++y) {
                    std::memcpy(dst + z * slicePitch + y * static_cast<usize>(fp.Footprint.RowPitch),
                                src, static_cast<usize>(rowBytes[m]));
                    src += rowBytes[m];
                }
        }
        for (UINT m = 0; m < mips; ++m) {
            D3D12_PLACED_SUBRESOURCE_FOOTPRINT layout = layouts[m];
            layout.Offset += alloc.offset;
            D3D12_TEXTURE_COPY_LOCATION dstLoc{};
            dstLoc.pResource = entry.resource;
            dstLoc.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
            dstLoc.SubresourceIndex = m;
            D3D12_TEXTURE_COPY_LOCATION srcLoc{};
            srcLoc.pResource = alloc.resource;
            srcLoc.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
            srcLoc.PlacedFootprint = layout;
            cmdList_->CopyTextureRegion(&dstLoc, 0, 0, 0, &srcLoc, nullptr);
        }
    }

    entry.srvCpu = cbvSrvUavPool_.Allocate();
    D3D12_SHADER_RESOURCE_VIEW_DESC sd{};
    sd.Format = rd.Format;
    sd.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE3D;
    sd.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    sd.Texture3D.MipLevels = mips;
    device_->CreateShaderResourceView(entry.resource, &sd, entry.srvCpu);
    entry.hasSrv = true;

    if (desc.storage) {
        entry.uavCpu = cbvSrvUavPool_.Allocate();
        D3D12_UNORDERED_ACCESS_VIEW_DESC ud{};
        ud.Format = rd.Format;
        ud.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE3D;
        ud.Texture3D.WSize = static_cast<UINT>(desc.depth);
        device_->CreateUnorderedAccessView(entry.resource, nullptr, &ud, entry.uavCpu);
        entry.hasUav = true;
    }
    // Every slice; a pass draws into one through SubresourceRtv.
    if (desc.renderTarget) {
        entry.rtvCpu = rtvPool_.Allocate();
        device_->CreateRenderTargetView(entry.resource, nullptr, entry.rtvCpu);
        entry.hasRtv = true;
    }

    return static_cast<TextureHandle>(textures_.Insert(std::move(entry)));
}

} // namespace whiteout::flakes::gfx::d3d12
