#include "d3d12_command_list.h"
#include "d3d12_device.h"

#include "gfx/adapter_names.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <numeric>
#include <string>
#include <vector>

#pragma comment(lib, "d3d12.lib")
#pragma comment(lib, "dxgi.lib")

namespace whiteout::flakes::gfx {
const std::string& GetPreferredDevice();
}

namespace whiteout::flakes::gfx::d3d12 {

namespace {

// Ring alignment for a CPU-writable buffer. A structured buffer's SRV names its
// slot by element index, so the slot offset must be a multiple of the stride.
u64 RingAlignment(const BufferDesc& desc) {
    const u64 base = hasFlag(desc.usage, BufferUsage::Constant) ? 256 : 16;
    return desc.elementStride > 0 ? std::lcm<u64>(base, desc.elementStride) : base;
}

// Same UTF-16 → UTF-8 conversion as in d3d11_device.cpp. Duplicated
// rather than pulled into a shared header because gfx_factory.cpp is
// the only consumer and both backends already touch DXGI directly.
std::string WideToUtf8(const wchar_t* wide) {
    if (!wide)
        return {};
    std::string out;
    for (; *wide; ++wide) {
        u32 cp = static_cast<u32>(*wide);
        if (cp >= 0xD800 && cp <= 0xDBFF && wide[1]) {
            const u32 low = static_cast<u32>(wide[1]);
            cp = 0x10000 + ((cp - 0xD800) << 10) + (low - 0xDC00);
            ++wide;
        }
        if (cp < 0x80) {
            out.push_back(static_cast<char>(cp));
        } else if (cp < 0x800) {
            out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        } else if (cp < 0x10000) {
            out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        } else {
            out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        }
    }
    return out;
}

// The SRV a texture is sampled through, over `mips` mips from `firstMip`
// ((UINT)-1 = the rest): CreateTexture's whole view and MipSrv's one-mip one.
D3D12_SHADER_RESOURCE_VIEW_DESC TextureSrvDesc(const TextureDesc& desc, UINT arraySlices,
                                               UINT firstMip, UINT mips) {
    const bool isDepth = hasFlag(desc.usage, TextureUsage::DepthStencil);
    D3D12_SHADER_RESOURCE_VIEW_DESC sd{};
    sd.Format = isDepth ? DepthFormatToSrvFormat(desc.format) : ToDXGI(desc.format);
    sd.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    if (desc.isCube) {
        sd.ViewDimension = D3D12_SRV_DIMENSION_TEXTURECUBEARRAY;
        sd.TextureCubeArray.MostDetailedMip = firstMip;
        sd.TextureCubeArray.MipLevels = mips;
        sd.TextureCubeArray.NumCubes = std::max<UINT>(1, arraySlices / 6);
    } else if (arraySlices > 1) {
        sd.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2DARRAY;
        sd.Texture2DArray.MostDetailedMip = firstMip;
        sd.Texture2DArray.MipLevels = mips;
        sd.Texture2DArray.ArraySize = arraySlices;
    } else {
        sd.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
        sd.Texture2D.MostDetailedMip = firstMip;
        sd.Texture2D.MipLevels = mips;
    }
    return sd;
}

// A device on @p adapter when it can draw what this backend draws, else null:
// a real GPU of feature level 11.0 that runs shader model 6.0, which every
// program in the shader packs is compiled for and a level 11 GPU need not have.
ID3D12Device* OpenAdapter(IDXGIAdapter1* adapter, const DXGI_ADAPTER_DESC1& desc) {
    if (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE)
        return nullptr;
    ID3D12Device* device = nullptr;
    if (FAILED(D3D12CreateDevice(adapter, D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device))))
        return nullptr;
    D3D12_FEATURE_DATA_SHADER_MODEL model{D3D_SHADER_MODEL_6_0};
    if (FAILED(device->CheckFeatureSupport(D3D12_FEATURE_SHADER_MODEL, &model, sizeof(model))) ||
        model.HighestShaderModel < D3D_SHADER_MODEL_6_0) {
        std::fprintf(stderr, "[d3d12] %s has no shader model 6.0\n",
                     WideToUtf8(desc.Description).c_str());
        device->Release();
        return nullptr;
    }
    return device;
}

} // namespace

std::vector<std::string> EnumerateAdapterNames() {
    std::vector<std::string> names;
    IDXGIFactory1* factory = nullptr;
    if (FAILED(CreateDXGIFactory1(__uuidof(IDXGIFactory1), reinterpret_cast<void**>(&factory)))) {
        return names;
    }
    IDXGIAdapter1* adapter = nullptr;
    AdapterNames numbered;
    for (UINT i = 0; factory->EnumAdapters1(i, &adapter) != DXGI_ERROR_NOT_FOUND; ++i) {
        DXGI_ADAPTER_DESC1 desc{};
        adapter->GetDesc1(&desc);
        // EnumerateDevices(D3D12) mirrors what CreateDevice can use.
        ID3D12Device* device = OpenAdapter(adapter, desc);
        adapter->Release();
        if (device) {
            device->Release();
            names.push_back(numbered.Next(WideToUtf8(desc.Description)));
        }
    }
    factory->Release();
    return names;
}

D3D12Device::D3D12Device() = default;

D3D12Device::~D3D12Device() {

    if (queue_ && fence_ && fenceEvent_)
        FlushGpu();

    immediateCtx_.reset();

    swapChains_.ForEach([](SwapChainEntry& e) { e.Release(); });
    swapChains_.Clear();
    samplers_.ForEach([](SamplerEntry& e) { e.Release(); });
    samplers_.Clear();
    pipelines_.ForEach([](PipelineEntry& e) { e.Release(); });
    pipelines_.Clear();
    shaders_.ForEach([](ShaderEntry& e) { e.Release(); });
    shaders_.Clear();
    textures_.ForEach([](TextureEntry& e) { e.Release(); });
    textures_.Clear();
    buffers_.ForEach([](BufferEntry& e) { e.Release(); });
    buffers_.Clear();

    uploadRing_.Release();
    constantArena_.Release();
    bufferBlocks_.Release();
    cbvSrvUavRing_.Release();
    samplerRing_.Release();
    samplerTables_.clear();
    samplerTableHead_ = 0;
    cbvSrvUavPool_.Release();
    samplerPool_.Release();
    rtvPool_.Release();
    dsvPool_.Release();

    SafeRelease(graphicsRS_);
    SafeRelease(storageRS_);
    SafeRelease(computeRS_);
    SafeRelease(nativeRS_);
    for (auto& rs : stagedRS_)
        SafeRelease(rs);
    stagedRS_.clear();

    SafeRelease(cmdList_);
    for (auto& a : allocators_)
        SafeRelease(a);

    if (fenceEvent_) {
        CloseHandle(fenceEvent_);
        fenceEvent_ = nullptr;
    }
    SafeRelease(fence_);
    SafeRelease(queue_);
    SafeRelease(device_);
    SafeRelease(factory_);
}

bool D3D12Device::Init(bool enableValidation) {
    enableValidation_ = enableValidation;
    if (!CreateDeviceAndQueue())
        return false;
    if (!CreateCommandInfra())
        return false;
    if (!CreateDescriptorPools())
        return false;
    if (!CreateRootSignatures())
        return false;
    if (!CreateNullDescriptors())
        return false;
    if (!OpenCommandList())
        return false;

    immediateCtx_ = std::make_unique<D3D12CommandList>(*this);
    return true;
}

bool D3D12Device::CreateDeviceAndQueue() {
    UINT factoryFlags = 0;

    if (enableValidation_) {
        ID3D12Debug* debug = nullptr;
        if (SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&debug)))) {
            debug->EnableDebugLayer();
            debug->Release();
            factoryFlags = DXGI_CREATE_FACTORY_DEBUG;
        }
    }

    // DRED: what a removal reports. The page-fault report is always on; the
    // breadcrumbs cost a little per command list, so only with validation.
    {
        ID3D12DeviceRemovedExtendedDataSettings* dred = nullptr;
        if (SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&dred)))) {
            dred->SetPageFaultEnablement(D3D12_DRED_ENABLEMENT_FORCED_ON);
            if (enableValidation_)
                dred->SetAutoBreadcrumbsEnablement(D3D12_DRED_ENABLEMENT_FORCED_ON);
            dred->Release();
            if (enableValidation_)
                std::fprintf(stderr, "[d3d12] DRED on: page faults, breadcrumbs\n");
        }
    }

    HRESULT hr = CreateDXGIFactory2(factoryFlags, IID_PPV_ARGS(&factory_));
    if (FAILED(hr))
        return false;

    // Preferred-device matching: exact UTF-8 name match against
    // gfx::GetPreferredDevice() wins outright; otherwise fall back to
    // highest-VRAM D3D12-capable adapter.
    const std::string& preferred = gfx::GetPreferredDevice();
    DXGI_ADAPTER_DESC1 bestDesc{};
    {
        IDXGIAdapter1* adapter = nullptr;
        AdapterNames numbered;
        for (UINT i = 0; factory_->EnumAdapters1(i, &adapter) != DXGI_ERROR_NOT_FOUND; ++i) {
            DXGI_ADAPTER_DESC1 desc{};
            adapter->GetDesc1(&desc);
            ID3D12Device* device = OpenAdapter(adapter, desc);
            adapter->Release();
            if (!device)
                continue;
            const bool named = numbered.Next(WideToUtf8(desc.Description)) == preferred;
            // One that shares the computer's memory may report none of its own.
            if (named || !device_ || desc.DedicatedVideoMemory > bestDesc.DedicatedVideoMemory) {
                SafeRelease(device_);
                device_ = device;
                bestDesc = desc;
            } else {
                device->Release();
            }
            if (named)
                break; // exact name match wins regardless of VRAM
        }
    }
    if (!device_) {
        std::fprintf(stderr, "[d3d12] no GPU here runs this backend\n");
        return false;
    }
    {
        char name[256]{};
        usize converted = 0;
        wcstombs_s(&converted, name, sizeof(name), bestDesc.Description, _TRUNCATE);
        deviceName_ = name;
    }

    if (enableValidation_) {
        ID3D12InfoQueue* iq = nullptr;
        if (SUCCEEDED(device_->QueryInterface(IID_PPV_ARGS(&iq)))) {
            iq->SetBreakOnSeverity(D3D12_MESSAGE_SEVERITY_CORRUPTION, TRUE);
            iq->SetBreakOnSeverity(D3D12_MESSAGE_SEVERITY_ERROR, TRUE);
            iq->Release();
        }
    }

    D3D12_COMMAND_QUEUE_DESC qd{};
    qd.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
    qd.Priority = D3D12_COMMAND_QUEUE_PRIORITY_NORMAL;
    qd.Flags = D3D12_COMMAND_QUEUE_FLAG_NONE;
    hr = device_->CreateCommandQueue(&qd, IID_PPV_ARGS(&queue_));
    return SUCCEEDED(hr);
}

bool D3D12Device::CreateCommandInfra() {
    for (auto*& allocator : allocators_) {
        HRESULT hr = device_->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT,
                                                     IID_PPV_ARGS(&allocator));
        if (FAILED(hr))
            return false;
    }

    HRESULT hr = device_->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocators_[0],
                                            nullptr, IID_PPV_ARGS(&cmdList_));
    if (FAILED(hr))
        return false;
    cmdListOpen_ = true;

    hr = device_->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence_));
    if (FAILED(hr))
        return false;

    fenceEvent_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    return fenceEvent_ != nullptr;
}

bool D3D12Device::CreateDescriptorPools() {
    if (!rtvPool_.Init(device_, D3D12_DESCRIPTOR_HEAP_TYPE_RTV, 1024))
        return false;
    if (!dsvPool_.Init(device_, D3D12_DESCRIPTOR_HEAP_TYPE_DSV, 256))
        return false;
    if (!cbvSrvUavPool_.Init(device_, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, 16384))
        return false;
    if (!samplerPool_.Init(device_, D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER, 2048))
        return false;

    // Two SRV tables per draw, of 32 and 48 entries.
    if (!cbvSrvUavRing_.Init(device_, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV,
                             D3D12_MAX_SHADER_VISIBLE_DESCRIPTOR_HEAP_SIZE_TIER_1))
        return false;
    if (!samplerRing_.Init(device_, D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER, 2048))
        return false;

    if (!uploadRing_.Init(device_, 256 * 1024 * 1024))
        return false;
    return true;
}

bool D3D12Device::CreateRootSignatures() {

    {
        D3D12_DESCRIPTOR_RANGE srvRangeVs{};
        srvRangeVs.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
        srvRangeVs.NumDescriptors = kSrvsPerStage;
        srvRangeVs.BaseShaderRegister = 0;
        srvRangeVs.RegisterSpace = 0;
        srvRangeVs.OffsetInDescriptorsFromTableStart = 0;

        D3D12_DESCRIPTOR_RANGE srvRangePs = srvRangeVs;
        srvRangePs.NumDescriptors = kSrvsPerPixelStage;
        D3D12_DESCRIPTOR_RANGE samplerRangePs{};
        samplerRangePs.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SAMPLER;
        samplerRangePs.NumDescriptors = kSamplersPerStage;
        samplerRangePs.BaseShaderRegister = 0;
        samplerRangePs.RegisterSpace = 0;
        samplerRangePs.OffsetInDescriptorsFromTableStart = 0;

        D3D12_DESCRIPTOR_RANGE storageRange{};
        storageRange.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_UAV;
        storageRange.NumDescriptors = kMaxPixelStorage;

        D3D12_ROOT_PARAMETER params[static_cast<u32>(GraphicsRP::CountWithStorage)] = {};

        for (u32 i = 0; i < kRootCbvsPerStage; ++i) {
            auto& p = params[static_cast<u32>(GraphicsRP::CBV_VS_0) + i];
            p.ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
            p.Descriptor.ShaderRegister = i;
            p.Descriptor.RegisterSpace = 0;
            p.ShaderVisibility = D3D12_SHADER_VISIBILITY_VERTEX;
        }

        for (u32 i = 0; i < kRootCbvsPerStage; ++i) {
            auto& p = params[static_cast<u32>(GraphicsRP::CBV_PS_0) + i];
            p.ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
            p.Descriptor.ShaderRegister = i;
            p.Descriptor.RegisterSpace = 0;
            p.ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
        }

        {
            auto& p = params[static_cast<u32>(GraphicsRP::SRV_TABLE_VS)];
            p.ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
            p.DescriptorTable.NumDescriptorRanges = 1;
            p.DescriptorTable.pDescriptorRanges = &srvRangeVs;
            p.ShaderVisibility = D3D12_SHADER_VISIBILITY_VERTEX;
        }

        {
            auto& p = params[static_cast<u32>(GraphicsRP::SRV_TABLE_PS)];
            p.ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
            p.DescriptorTable.NumDescriptorRanges = 1;
            p.DescriptorTable.pDescriptorRanges = &srvRangePs;
            p.ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
        }

        {
            auto& p = params[static_cast<u32>(GraphicsRP::SAMPLER_TABLE_PS)];
            p.ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
            p.DescriptorTable.NumDescriptorRanges = 1;
            p.DescriptorTable.pDescriptorRanges = &samplerRangePs;
            p.ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
        }

        // Diablo IV's animated vertex programs sample their textures.
        {
            auto& p = params[static_cast<u32>(GraphicsRP::SAMPLER_TABLE_VS)];
            p.ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
            p.DescriptorTable.NumDescriptorRanges = 1;
            p.DescriptorTable.pDescriptorRanges = &samplerRangePs;
            p.ShaderVisibility = D3D12_SHADER_VISIBILITY_VERTEX;
        }

        {
            auto& p = params[static_cast<u32>(GraphicsRP::STORAGE_TABLE_PS)];
            p.ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
            p.DescriptorTable.NumDescriptorRanges = 1;
            p.DescriptorTable.pDescriptorRanges = &storageRange;
            p.ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
        }

        // No static samplers: a register can't sit in both a static sampler and
        // the table, and 3.0.0 binds s4..s13 itself. Unbound slots read
        // GetDefaultSamplerPs.
        const auto make = [&](GraphicsRP count, ID3D12RootSignature*& out) {
            D3D12_ROOT_SIGNATURE_DESC rsd{};
            rsd.NumParameters = static_cast<UINT>(count);
            rsd.pParameters = params;
            rsd.Flags = D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;

            ID3DBlob* blob = nullptr;
            ID3DBlob* err = nullptr;
            HRESULT hr = D3D12SerializeRootSignature(&rsd, D3D_ROOT_SIGNATURE_VERSION_1, &blob, &err);
            if (SUCCEEDED(hr))
                hr = device_->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(),
                                                  IID_PPV_ARGS(&out));
            SafeRelease(blob);
            SafeRelease(err);
            return SUCCEEDED(hr);
        };
        if (!make(GraphicsRP::Count, graphicsRS_) || !make(GraphicsRP::CountWithStorage, storageRS_))
            return false;
    }

    {
        D3D12_DESCRIPTOR_RANGE srvRange{};
        srvRange.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
        srvRange.NumDescriptors = kSrvsPerStage;
        srvRange.BaseShaderRegister = 0;
        srvRange.RegisterSpace = 0;
        srvRange.OffsetInDescriptorsFromTableStart = 0;

        D3D12_DESCRIPTOR_RANGE uavRange{};
        uavRange.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_UAV;
        uavRange.NumDescriptors = kUavsForCompute;
        uavRange.BaseShaderRegister = 0;
        uavRange.RegisterSpace = 0;
        uavRange.OffsetInDescriptorsFromTableStart = 0;

        D3D12_DESCRIPTOR_RANGE samplerRange{};
        samplerRange.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SAMPLER;
        samplerRange.NumDescriptors = kSamplersForCompute;
        samplerRange.BaseShaderRegister = 0;
        samplerRange.RegisterSpace = 0;
        samplerRange.OffsetInDescriptorsFromTableStart = 0;

        D3D12_ROOT_PARAMETER params[static_cast<u32>(ComputeRP::Count)] = {};

        for (u32 i = 0; i < kRootCbvsPerStage; ++i) {
            auto& p = params[static_cast<u32>(ComputeRP::CBV_0) + i];
            p.ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
            p.Descriptor.ShaderRegister = i;
            p.Descriptor.RegisterSpace = 0;
            p.ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
        }
        {
            auto& p = params[static_cast<u32>(ComputeRP::SRV_TABLE)];
            p.ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
            p.DescriptorTable.NumDescriptorRanges = 1;
            p.DescriptorTable.pDescriptorRanges = &srvRange;
            p.ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
        }
        {
            auto& p = params[static_cast<u32>(ComputeRP::UAV_TABLE)];
            p.ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
            p.DescriptorTable.NumDescriptorRanges = 1;
            p.DescriptorTable.pDescriptorRanges = &uavRange;
            p.ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
        }
        {
            auto& p = params[static_cast<u32>(ComputeRP::SAMPLER_TABLE)];
            p.ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
            p.DescriptorTable.NumDescriptorRanges = 1;
            p.DescriptorTable.pDescriptorRanges = &samplerRange;
            p.ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
        }

        D3D12_ROOT_SIGNATURE_DESC rsd{};
        rsd.NumParameters = static_cast<UINT>(ComputeRP::Count);
        rsd.pParameters = params;
        rsd.Flags = D3D12_ROOT_SIGNATURE_FLAG_NONE;

        ID3DBlob* blob = nullptr;
        ID3DBlob* err = nullptr;
        HRESULT hr = D3D12SerializeRootSignature(&rsd, D3D_ROOT_SIGNATURE_VERSION_1, &blob, &err);
        if (FAILED(hr)) {
            SafeRelease(err);
            return false;
        }
        hr = device_->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(),
                                          IID_PPV_ARGS(&computeRS_));
        SafeRelease(blob);
        SafeRelease(err);
        if (FAILED(hr))
            return false;
    }

    return true;
}

bool D3D12Device::CreateNullDescriptors() {
    nullSrv_ = cbvSrvUavPool_.Allocate();
    D3D12_SHADER_RESOURCE_VIEW_DESC sd{};
    sd.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    sd.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
    sd.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    sd.Texture2D.MipLevels = 1;
    device_->CreateShaderResourceView(nullptr, &sd, nullSrv_);

    nullUav_ = cbvSrvUavPool_.Allocate();
    D3D12_UNORDERED_ACCESS_VIEW_DESC ud{};
    ud.Format = DXGI_FORMAT_R32_UINT;
    ud.ViewDimension = D3D12_UAV_DIMENSION_BUFFER;
    ud.Buffer.NumElements = 1;
    device_->CreateUnorderedAccessView(nullptr, nullptr, &ud, nullUav_);

    nullSampler_ = samplerPool_.Allocate();
    D3D12_SAMPLER_DESC sampd{};
    sampd.Filter = D3D12_FILTER_MIN_MAG_MIP_POINT;
    sampd.AddressU = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
    sampd.AddressV = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
    sampd.AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
    sampd.ComparisonFunc = D3D12_COMPARISON_FUNC_NEVER;
    sampd.MaxLOD = D3D12_FLOAT32_MAX;
    device_->CreateSampler(&sampd, nullSampler_);

    auto makeSampler = [&](D3D12_FILTER filter, D3D12_TEXTURE_ADDRESS_MODE mode,
                           D3D12_COMPARISON_FUNC func) {
        D3D12_SAMPLER_DESC d{};
        d.Filter = filter;
        d.AddressU = mode;
        d.AddressV = mode;
        d.AddressW = mode;
        d.ComparisonFunc = func;
        d.BorderColor[0] = d.BorderColor[1] = d.BorderColor[2] = d.BorderColor[3] = 1.0f;
        d.MaxLOD = D3D12_FLOAT32_MAX;
        D3D12_CPU_DESCRIPTOR_HANDLE h = samplerPool_.Allocate();
        device_->CreateSampler(&d, h);
        return h;
    };
    const auto wrap = makeSampler(D3D12_FILTER_MIN_MAG_MIP_LINEAR, D3D12_TEXTURE_ADDRESS_MODE_WRAP,
                                  D3D12_COMPARISON_FUNC_NEVER);
    const auto clamp = makeSampler(D3D12_FILTER_MIN_MAG_MIP_LINEAR,
                                   D3D12_TEXTURE_ADDRESS_MODE_CLAMP, D3D12_COMPARISON_FUNC_NEVER);
    const auto shadow = makeSampler(D3D12_FILTER_COMPARISON_MIN_MAG_MIP_LINEAR,
                                    D3D12_TEXTURE_ADDRESS_MODE_BORDER,
                                    D3D12_COMPARISON_FUNC_LESS_EQUAL);
    defaultSamplersPs_.fill(nullSampler_);
    defaultSamplersPs_[4] = wrap;
    defaultSamplersPs_[9] = shadow;
    defaultSamplersPs_[10] = shadow;
    for (u32 i = 11; i < kSamplersPerStage; ++i)
        defaultSamplersPs_[i] = clamp;
    return true;
}

D3D12_GPU_DESCRIPTOR_HANDLE D3D12Device::SamplerTable(const D3D12_CPU_DESCRIPTOR_HANDLE* samplers,
                                                      u32 count) {
    SamplerTableKey key{};
    for (u32 i = 0; i < count; ++i)
        key[i] = samplers[i].ptr;
    key[kSamplersPerStage] = count;
    if (auto it = samplerTables_.find(key); it != samplerTables_.end())
        return it->second;

    const u32 capacity = static_cast<u32>(samplerRing_.Heap()->GetDesc().NumDescriptors);
    if (samplerTableHead_ + count > capacity) {
        // Only reachable after ~128 distinct sets. The tables already recorded
        // keep reading the old heap; the command list binds the new one.
        if (!ReplaceSamplerHeap())
            std::fprintf(stderr, "[d3d12] sampler table cache full (%zu sets), recycling\n",
                         samplerTables_.size());
        samplerTables_.clear();
        samplerTableHead_ = 0;
    }

    const u32 stride = samplerRing_.Stride();
    D3D12_CPU_DESCRIPTOR_HANDLE cpu = samplerRing_.Heap()->GetCPUDescriptorHandleForHeapStart();
    D3D12_GPU_DESCRIPTOR_HANDLE gpu = samplerRing_.Heap()->GetGPUDescriptorHandleForHeapStart();
    cpu.ptr += static_cast<SIZE_T>(samplerTableHead_) * stride;
    gpu.ptr += static_cast<UINT64>(samplerTableHead_) * stride;
    for (u32 i = 0; i < count; ++i) {
        D3D12_CPU_DESCRIPTOR_HANDLE dst{cpu.ptr + static_cast<SIZE_T>(i) * stride};
        device_->CopyDescriptorsSimple(1, dst, samplers[i], D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER);
    }
    samplerTableHead_ += count;
    samplerTables_.emplace(key, gpu);
    return gpu;
}

bool D3D12Device::OpenCommandList() {

    frameFenceValues_[0] = 0;
    frameFenceValues_[1] = 0;
    frameIndex_ = 0;
    fenceValue_ = 0;
    return true;
}

void D3D12Device::WaitForFence(u64 value) {
    u64 completed = fence_->GetCompletedValue();
    if (completed < value) {
        fence_->SetEventOnCompletion(value, fenceEvent_);
        // Giving up would reset an allocator the GPU still runs, which turns a
        // slow frame into a removal. A hang is removed by Windows within a few
        // seconds, and the fence then completes, so keep waiting.
        if (WaitForSingleObject(fenceEvent_, 5000) == WAIT_TIMEOUT) {
            if (!fenceTimeoutReported_) {
                fenceTimeoutReported_ = true;
                std::fprintf(stderr,
                             "[d3d12] fence %llu still pending after 5 s (completed %llu, "
                             "removed reason 0x%08X)\n",
                             static_cast<unsigned long long>(value),
                             static_cast<unsigned long long>(fence_->GetCompletedValue()),
                             static_cast<unsigned>(device_->GetDeviceRemovedReason()));
            }
            WaitForSingleObject(fenceEvent_, INFINITE);
        }
        completed = fence_->GetCompletedValue();
    }
    // A removed device completes every fence with UINT64_MAX.
    if (completed == UINT64_MAX)
        ReportDeviceRemoved("fence");
    else
        completedFence_ = std::max(completedFence_, completed);
}

namespace {

const char* DredAllocationTypeName(D3D12_DRED_ALLOCATION_TYPE t) {
    switch (t) {
    case D3D12_DRED_ALLOCATION_TYPE_COMMAND_ALLOCATOR:
        return "command allocator";
    case D3D12_DRED_ALLOCATION_TYPE_PIPELINE_STATE:
        return "pipeline state";
    case D3D12_DRED_ALLOCATION_TYPE_COMMAND_LIST:
        return "command list";
    case D3D12_DRED_ALLOCATION_TYPE_DESCRIPTOR_HEAP:
        return "descriptor heap";
    case D3D12_DRED_ALLOCATION_TYPE_HEAP:
        return "heap";
    case D3D12_DRED_ALLOCATION_TYPE_RESOURCE:
        return "resource";
    default:
        return "other";
    }
}

void PrintDredAllocations(const char* label, const D3D12_DRED_ALLOCATION_NODE* node) {
    for (u32 shown = 0; node && shown < 16; node = node->pNext, ++shown)
        std::fprintf(stderr, "[d3d12]   %s: %s%s%s\n", label,
                     DredAllocationTypeName(node->AllocationType), node->ObjectNameA ? " " : "",
                     node->ObjectNameA ? node->ObjectNameA : "");
}

} // namespace

void D3D12Device::ReportDeviceRemoved(const char* where) {
    if (removalReported_ || !device_)
        return;
    removalReported_ = true;
    std::fprintf(stderr, "[d3d12] device removed (seen at %s), reason 0x%08X\n", where,
                 static_cast<unsigned>(device_->GetDeviceRemovedReason()));

    ID3D12DeviceRemovedExtendedData* dred = nullptr;
    if (FAILED(device_->QueryInterface(IID_PPV_ARGS(&dred))))
        return;
    D3D12_DRED_AUTO_BREADCRUMBS_OUTPUT crumbs{};
    if (SUCCEEDED(dred->GetAutoBreadcrumbsOutput(&crumbs))) {
        for (const auto* n = crumbs.pHeadAutoBreadcrumbNode; n; n = n->pNext) {
            const UINT done = n->pLastBreadcrumbValue ? *n->pLastBreadcrumbValue : 0;
            if (done >= n->BreadcrumbCount)
                continue; // this list finished
            std::fprintf(stderr, "[d3d12]   a list stopped after %u of %u ops; next op %d\n",
                         done, n->BreadcrumbCount,
                         n->pCommandHistory ? static_cast<int>(n->pCommandHistory[done]) : -1);
        }
    }
    D3D12_DRED_PAGE_FAULT_OUTPUT fault{};
    if (SUCCEEDED(dred->GetPageFaultAllocationOutput(&fault)) && fault.PageFaultVA) {
        std::fprintf(stderr, "[d3d12]   page fault at 0x%llx\n",
                     static_cast<unsigned long long>(fault.PageFaultVA));
        PrintDredAllocations("live there", fault.pHeadExistingAllocationNode);
        PrintDredAllocations("freed there", fault.pHeadRecentFreedAllocationNode);
    }
    dred->Release();
}

void D3D12Device::DeferredRelease(IUnknown* obj) {
    if (!obj)
        return;

    pendingDeletes_.push_back({obj, fenceValue_ + 1});
}

void D3D12Device::FlushPendingDeletes(u64 completedFenceValue) {
    constantArena_.Retire(completedFenceValue);
    bufferBlocks_.Retire(completedFenceValue);
    usize keep = 0;
    for (usize i = 0; i < pendingDeletes_.size(); ++i) {
        PendingDelete& d = pendingDeletes_[i];
        if (d.fenceValue <= completedFenceValue) {
            if (d.obj)
                d.obj->Release();
        } else {
            pendingDeletes_[keep++] = d;
        }
    }
    pendingDeletes_.resize(keep);
}

UploadRing::Allocation D3D12Device::Stage(u64 size, u64 alignment) {
    if (auto alloc = uploadRing_.Allocate(size, alignment); alloc.cpu)
        return alloc;
    // More than the ring holds before the GPU catches up (a large model's
    // first frame, or a headless capture, which never ends a frame): wrapping
    // would overwrite copies the GPU has not run yet, so carry on in pages.
    const u64 offset = (overflow_.used + alignment - 1) / alignment * alignment;
    if (overflow_.resource && overflow_.fence == fenceValue_ + 1 && offset + size <= overflow_.capacity) {
        overflow_.used = offset + size;
        return {overflow_.cpu + offset, overflow_.gpu + offset, overflow_.resource, offset};
    }
    constexpr u64 kOverflowPage = 64ull * 1024 * 1024;
    D3D12_HEAP_PROPERTIES hp{};
    hp.Type = D3D12_HEAP_TYPE_UPLOAD;
    D3D12_RESOURCE_DESC rd{};
    rd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    rd.Width = std::max<UINT64>(size, kOverflowPage);
    rd.Height = 1;
    rd.DepthOrArraySize = 1;
    rd.MipLevels = 1;
    rd.Format = DXGI_FORMAT_UNKNOWN;
    rd.SampleDesc.Count = 1;
    rd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    ID3D12Resource* resource = nullptr;
    if (FAILED(device_->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &rd,
                                                D3D12_RESOURCE_STATE_GENERIC_READ, nullptr,
                                                IID_PPV_ARGS(&resource))))
        return {};
    D3D12_RANGE nr{0, 0};
    void* p = nullptr;
    if (FAILED(resource->Map(0, &nr, &p))) {
        SafeRelease(resource);
        return {};
    }
    DeferredRelease(resource);
    overflow_ = {resource, static_cast<u8*>(p), resource->GetGPUVirtualAddress(), rd.Width, size,
                 fenceValue_ + 1};
    return {p, overflow_.gpu, resource, 0};
}

bool D3D12Device::ReplaceSamplerHeap() {
    return samplerRing_.Renew(device_, fenceValue_ + 1, fence_->GetCompletedValue());
}

UploadRing::Allocation D3D12Device::NextSlot(BufferEntry& e) {
    const u32 next = e.slots > 1 ? (e.slot + 1) % e.slots : 0;
    if (e.slotFences.size() != e.slots)
        e.slotFences.assign(e.slots, 0);
    const u64 submission = fenceValue_ + 1;
    u64& tag = e.slotFences[next];
    if (tag == submission) {
        // Written more often than it has slots within one submission: nothing
        // to wait for, and an earlier draw of this frame reads the new bytes.
        if (!e.ringLogged) {
            e.ringLogged = true;
            std::fprintf(stderr,
                         "[d3d12] buffer (%llu B, usage 0x%x) written more than its %u ring "
                         "slots in one frame; raise its ringSlotsHint\n",
                         static_cast<unsigned long long>(e.desc.size),
                         static_cast<unsigned>(e.desc.usage), e.slots);
        }
    } else if (tag > completedFence_) {
        completedFence_ = std::max(completedFence_, fence_->GetCompletedValue());
        if (tag > completedFence_) {
            if (!e.ringLogged) {
                e.ringLogged = true;
                std::fprintf(stderr,
                             "[d3d12] buffer (%llu B, usage 0x%x) waits for the GPU on its %u "
                             "ring slots; raise its ringSlotsHint\n",
                             static_cast<unsigned long long>(e.desc.size),
                             static_cast<unsigned>(e.desc.usage), e.slots);
            }
            WaitForFence(tag); // signalled already: a tag never passes fenceValue_ + 1
        }
    }
    tag = submission;
    e.slot = next;
    UploadRing::Allocation out{};
    out.offset = e.slotStride * e.slot;
    out.cpu = e.slotBase + out.offset;
    out.gpu = e.slotBaseVA + out.offset;
    out.resource = e.resource;
    return out;
}

bool D3D12Device::ReplaceCbvSrvUavHeap() {
    // The tables already recorded keep reading the old heap until the GPU has
    // run them.
    return cbvSrvUavRing_.Renew(device_, fenceValue_ + 1, fence_->GetCompletedValue());
}

void D3D12Device::FlushGpu() {
    if (cmdListOpen_) {
        bufferBlocks_.EndWrites(cmdList_);
        cmdList_->Close();
        ID3D12CommandList* lists[] = {cmdList_};
        queue_->ExecuteCommandLists(1, lists);
        cmdListOpen_ = false;
    }
    ++fenceValue_;
    queue_->Signal(fence_, fenceValue_);
    WaitForFence(fenceValue_);

    // The GPU has run everything: both rings are free again, whether or not
    // a frame ended (a headless run never ends one).
    u64 completed = fence_->GetCompletedValue();
    if (completed != UINT64_MAX)
        completedFence_ = std::max(completedFence_, completed);
    uploadRing_.ReclaimAll();
    cbvSrvUavRing_.ReclaimAll();
    samplerRing_.Retire(completed);
    FlushPendingDeletes(completed);
}

BufferHandle D3D12Device::CreateBuffer(const BufferDesc& desc, const void* initial) {
    BufferEntry entry{};
    entry.desc = desc;

    const bool cpuWritable = hasFlag(desc.usage, BufferUsage::CpuWritable);
    const bool cpuReadable = hasFlag(desc.usage, BufferUsage::CpuReadable);

    // A small per-frame constant reads its arena slice until its first write.
    if (cpuWritable && hasFlag(desc.usage, BufferUsage::Constant) &&
        !hasFlag(desc.usage, BufferUsage::ShaderResource) &&
        !hasFlag(desc.usage, BufferUsage::UnorderedAccess) && desc.size > 0 &&
        desc.size <= ConstantArena::kMaxSlice && constantArena_.Allocate(device_, desc.size, entry.arena)) {
        entry.inArena = true;
        if (initial)
            std::memcpy(entry.arena.cpu, initial, desc.size);
        else
            std::memset(entry.arena.cpu, 0, entry.arena.size);
        entry.cpuWritableVA = entry.arena.gpu;
        entry.cpuWritablePtr = entry.arena.cpu;
        return static_cast<BufferHandle>(buffers_.Insert(std::move(entry)));
    }

    // A constant's root view has no size, so one read past its end would find
    // its neighbour in a block.
    const bool inBlock = !cpuWritable && !cpuReadable && !hasFlag(desc.usage, BufferUsage::UnorderedAccess) &&
                         !hasFlag(desc.usage, BufferUsage::Constant) && desc.size > 0 &&
                         desc.size <= BufferBlocks::kMaxRange &&
                         bufferBlocks_.Allocate(device_, desc.size, RingAlignment(desc), entry.range);

    // Every CPU-writable buffer but a per-frame constant keeps a ring of its
    // own (C33); the transient ring keeps the constants.
    const bool ownRing =
        cpuWritable && !hasFlag(desc.usage, BufferUsage::Constant) && desc.size > 0;
    if (ownRing) {
        entry.slotStride = AlignUp(desc.size, RingAlignment(desc));
        entry.slots = std::max(desc.ringSlotsHint > 0 ? desc.ringSlotsHint : kOwnRingSlots,
                               kFramesInFlight);
    }

    D3D12_HEAP_PROPERTIES hp{};
    hp.Type = cpuWritable   ? D3D12_HEAP_TYPE_UPLOAD
              : cpuReadable ? D3D12_HEAP_TYPE_READBACK
                            : D3D12_HEAP_TYPE_DEFAULT;

    D3D12_RESOURCE_DESC rd{};
    rd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    rd.Width = ownRing ? entry.slotStride * entry.slots : std::max<UINT64>(desc.size, 256);
    rd.Height = 1;
    rd.DepthOrArraySize = 1;
    rd.MipLevels = 1;
    rd.Format = DXGI_FORMAT_UNKNOWN;
    rd.SampleDesc.Count = 1;
    rd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    rd.Flags = D3D12_RESOURCE_FLAG_NONE;

    if (hasFlag(desc.usage, BufferUsage::UnorderedAccess))
        rd.Flags |= D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;

    D3D12_RESOURCE_STATES initialState = cpuWritable   ? D3D12_RESOURCE_STATE_GENERIC_READ
                                         : cpuReadable ? D3D12_RESOURCE_STATE_COPY_DEST
                                                       : D3D12_RESOURCE_STATE_COMMON;

    if (inBlock) {
        entry.resource = entry.range.block->resource;
        entry.offset = entry.range.offset;
    } else if (FAILED(device_->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &rd, initialState,
                                                       nullptr, IID_PPV_ARGS(&entry.resource)))) {
        return BufferHandle::Invalid;
    }
    entry.gpu = entry.resource->GetGPUVirtualAddress() + entry.offset;
    entry.currentState = initialState;

    if (ownRing) {
        // Mapped for as long as it lives: an UPLOAD resource's pointer stays
        // good while the GPU reads the memory behind it.
        D3D12_RANGE nr{0, 0};
        void* p = nullptr;
        if (FAILED(entry.resource->Map(0, &nr, &p))) {
            SafeRelease(entry.resource);
            return BufferHandle::Invalid;
        }
        entry.slotBase = static_cast<u8*>(p);
        entry.slotBaseVA = entry.gpu;
        entry.cpuWritableVA = entry.slotBaseVA;
        entry.cpuWritablePtr = entry.slotBase;
        ownRingBytes_ += entry.slotStride * entry.slots;
    }

    if (initial && !cpuWritable && !cpuReadable && desc.size > 0) {

        auto alloc = Stage(desc.size);
        if (!alloc.cpu) {
            if (inBlock)
                bufferBlocks_.Free(entry.range, fenceValue_ + 1);
            entry.Release();
            return BufferHandle::Invalid;
        }
        std::memcpy(alloc.cpu, initial, desc.size);

        D3D12_RESOURCE_STATES postState = D3D12_RESOURCE_STATE_COMMON;
        if (hasFlag(desc.usage, BufferUsage::Vertex) || hasFlag(desc.usage, BufferUsage::Index) ||
            hasFlag(desc.usage, BufferUsage::Constant))
            postState = D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER;
        if (hasFlag(desc.usage, BufferUsage::ShaderResource))
            postState = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE |
                        D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;

        RecordWrite(entry, alloc, desc.size, postState);
    } else if (initial && cpuWritable && desc.size > 0) {

        if (entry.slotBase) {
            std::memcpy(entry.slotBase, initial, desc.size);
        } else {
            D3D12_RANGE nr{0, 0};
            void* p = nullptr;
            if (SUCCEEDED(entry.resource->Map(0, &nr, &p))) {
                std::memcpy(p, initial, desc.size);
                entry.resource->Unmap(0, nullptr);
                entry.cpuWritableVA = entry.gpu;
            }
        }
    }

    if (hasFlag(desc.usage, BufferUsage::ShaderResource) && desc.elementStride > 0) {
        entry.srvCpu = cbvSrvUavPool_.Allocate();
        D3D12_SHADER_RESOURCE_VIEW_DESC sd{};
        sd.Format = DXGI_FORMAT_UNKNOWN;
        sd.ViewDimension = D3D12_SRV_DIMENSION_BUFFER;
        sd.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        sd.Buffer.FirstElement = entry.offset / desc.elementStride;
        sd.Buffer.NumElements = static_cast<UINT>(desc.size / desc.elementStride);
        sd.Buffer.StructureByteStride = desc.elementStride;
        device_->CreateShaderResourceView(entry.resource, &sd, entry.srvCpu);
        entry.hasSrv = true;
    }

    if (hasFlag(desc.usage, BufferUsage::UnorderedAccess) && desc.elementStride > 0) {
        entry.uavCpu = cbvSrvUavPool_.Allocate();
        D3D12_UNORDERED_ACCESS_VIEW_DESC ud{};
        ud.Format = DXGI_FORMAT_UNKNOWN;
        ud.ViewDimension = D3D12_UAV_DIMENSION_BUFFER;
        ud.Buffer.FirstElement = 0;
        ud.Buffer.NumElements = static_cast<UINT>(desc.size / desc.elementStride);
        ud.Buffer.StructureByteStride = desc.elementStride;
        device_->CreateUnorderedAccessView(entry.resource, nullptr, &ud, entry.uavCpu);
        entry.hasUav = true;
    }

    return static_cast<BufferHandle>(buffers_.Insert(std::move(entry)));
}

void D3D12Device::Destroy(BufferHandle h) {
    if (h == BufferHandle::Invalid)
        return;
    auto* e = buffers_.Get(static_cast<u64>(h));
    if (e) {
        if (e->hasSrv)
            cbvSrvUavPool_.Free(e->srvCpu);
        if (e->hasUav)
            cbvSrvUavPool_.Free(e->uavCpu);

        if (e->resource && e->slotBase)
            e->resource->Unmap(0, nullptr);
        e->slotBase = nullptr;
        if (e->inArena)
            constantArena_.Free(e->arena, fenceValue_ + 1);
        if (e->range.block)
            bufferBlocks_.Free(e->range, fenceValue_ + 1);
        else
            DeferredRelease(e->resource);
        e->resource = nullptr;
        e->cpuWritableVA = 0;
        e->cpuWritablePtr = nullptr;
    }
    buffers_.Remove(static_cast<u64>(h));
}

void D3D12Device::UpdateBuffer(BufferHandle h, const void* data, usize size) {
    auto* e = buffers_.Get(static_cast<u64>(h));
    if (!e || size == 0)
        return;

    if (hasFlag(e->desc.usage, BufferUsage::CpuWritable)) {

        auto alloc = e->slots > 0 && size <= e->slotStride
                         ? NextSlot(*e)
                         : Stage(size, RingAlignment(e->desc));
        if (!alloc.cpu)
            return;
        std::memcpy(alloc.cpu, data, size);
        e->cpuWritableVA = alloc.gpu;
        e->cpuWritablePtr = alloc.cpu;

        if (e->hasSrv && e->desc.elementStride > 0) {
            D3D12_SHADER_RESOURCE_VIEW_DESC sd{};
            sd.Format = DXGI_FORMAT_UNKNOWN;
            sd.ViewDimension = D3D12_SRV_DIMENSION_BUFFER;
            sd.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
            sd.Buffer.FirstElement = alloc.offset / e->desc.elementStride;
            sd.Buffer.NumElements = static_cast<UINT>(size / e->desc.elementStride);
            sd.Buffer.StructureByteStride = e->desc.elementStride;
            device_->CreateShaderResourceView(alloc.resource, &sd, e->srvCpu);
        }
    } else {

        auto alloc = Stage(size);
        if (!alloc.cpu)
            return;
        std::memcpy(alloc.cpu, data, size);

        // A write recorded before this one may be to the same bytes, and only
        // a barrier keeps the two in order.
        bufferBlocks_.EndWrites(cmdList_);
        RecordWrite(*e, alloc, size, e->currentState);
    }
}

void D3D12Device::RecordWrite(BufferEntry& e, const UploadRing::Allocation& from, u64 size,
                              D3D12_RESOURCE_STATES after) {
    if (e.range.block) {
        assert(size <= e.range.size); // The next bytes are another buffer's.
        bufferBlocks_.BeginWrites(cmdList_, *e.range.block);
        cmdList_->CopyBufferRegion(e.resource, e.offset, from.resource, from.offset,
                                   std::min(size, e.range.size));
        return;
    }
    D3D12_RESOURCE_BARRIER b{};
    b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    b.Transition.pResource = e.resource;
    b.Transition.StateBefore = e.currentState;
    b.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_DEST;
    b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    if (e.currentState != D3D12_RESOURCE_STATE_COPY_DEST)
        cmdList_->ResourceBarrier(1, &b);
    cmdList_->CopyBufferRegion(e.resource, 0, from.resource, from.offset, size);
    b.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_DEST;
    b.Transition.StateAfter = after;
    if (after != D3D12_RESOURCE_STATE_COPY_DEST)
        cmdList_->ResourceBarrier(1, &b);
    e.currentState = after;
}

void* D3D12Device::MapBuffer(BufferHandle h) {
    auto* e = buffers_.Get(static_cast<u64>(h));
    if (!e)
        return nullptr;

    // READBACK-heap buffers: hand back the persistent CPU pointer. Callers
    // map these after the GPU copy into them has retired (frame-capture
    // download).
    if (hasFlag(e->desc.usage, BufferUsage::CpuReadable)) {
        if (!e->resource)
            return nullptr;
        void* p = nullptr;
        D3D12_RANGE readRange{0, static_cast<SIZE_T>(e->desc.size)};
        return SUCCEEDED(e->resource->Map(0, &readRange, &p)) ? p : nullptr;
    }

    if (!hasFlag(e->desc.usage, BufferUsage::CpuWritable))
        return nullptr;

    auto alloc =
        e->slots > 0 ? NextSlot(*e) : Stage(e->desc.size, RingAlignment(e->desc));
    if (!alloc.cpu)
        return nullptr;
    e->cpuWritableVA = alloc.gpu;
    e->cpuWritablePtr = alloc.cpu;

    if (e->hasSrv && e->desc.elementStride > 0) {
        D3D12_SHADER_RESOURCE_VIEW_DESC sd{};
        sd.Format = DXGI_FORMAT_UNKNOWN;
        sd.ViewDimension = D3D12_SRV_DIMENSION_BUFFER;
        sd.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        sd.Buffer.FirstElement = alloc.offset / e->desc.elementStride;
        sd.Buffer.NumElements = static_cast<UINT>(e->desc.size / e->desc.elementStride);
        sd.Buffer.StructureByteStride = e->desc.elementStride;
        device_->CreateShaderResourceView(alloc.resource, &sd, e->srvCpu);
    }
    return alloc.cpu;
}

void D3D12Device::UnmapBuffer(BufferHandle h) {
    auto* e = buffers_.Get(static_cast<u64>(h));
    if (e && e->resource && hasFlag(e->desc.usage, BufferUsage::CpuReadable))
        e->resource->Unmap(0, nullptr);
}

TextureHandle D3D12Device::CreateTexture(const TextureDesc& desc, const void* initialPixels) {
    TextureEntry entry{};
    entry.desc = desc;

    const bool isDepth = hasFlag(desc.usage, TextureUsage::DepthStencil);
    const bool isRt = hasFlag(desc.usage, TextureUsage::RenderTarget);
    const bool isSrv = hasFlag(desc.usage, TextureUsage::ShaderResource);

    const UINT16 arraySlices = desc.isCube
                                   ? static_cast<UINT16>(desc.arraySize > 0 ? desc.arraySize : 6)
                                   : static_cast<UINT16>(desc.arraySize > 0 ? desc.arraySize : 1);
    const UINT16 mipCount = static_cast<UINT16>(desc.mipLevels == 0 ? 1 : desc.mipLevels);

    D3D12_HEAP_PROPERTIES hp{};
    hp.Type = D3D12_HEAP_TYPE_DEFAULT;

    D3D12_RESOURCE_DESC rd{};
    rd.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    rd.Width = static_cast<UINT64>(desc.width);
    rd.Height = static_cast<UINT>(desc.height);
    rd.DepthOrArraySize = arraySlices;
    rd.MipLevels = mipCount;
    rd.Format = isDepth ? DepthFormatToTypeless(desc.format) : ToDXGI(desc.format);
    rd.SampleDesc.Count = 1;
    rd.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
    rd.Flags = D3D12_RESOURCE_FLAG_NONE;

    if (isRt)
        rd.Flags |= D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
    if (isDepth)
        rd.Flags |= D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL;
    if (isDepth && !isSrv)
        rd.Flags |= D3D12_RESOURCE_FLAG_DENY_SHADER_RESOURCE;
    if (hasFlag(desc.usage, TextureUsage::Storage))
        rd.Flags |= D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;

    D3D12_CLEAR_VALUE clear{};
    clear.Format = ToDXGI(desc.format);
    D3D12_CLEAR_VALUE* pClear = nullptr;
    if (isRt) {
        clear.Color[0] = clear.Color[1] = clear.Color[2] = clear.Color[3] = 0.0f;
        pClear = &clear;
    } else if (isDepth) {
        clear.DepthStencil.Depth = 1.0f;
        clear.DepthStencil.Stencil = 0;
        pClear = &clear;
    }

    D3D12_RESOURCE_STATES initialState = D3D12_RESOURCE_STATE_COMMON;
    if (initialPixels)
        initialState = D3D12_RESOURCE_STATE_COPY_DEST;
    else if (isRt)
        initialState = D3D12_RESOURCE_STATE_RENDER_TARGET;
    else if (isDepth)
        initialState = D3D12_RESOURCE_STATE_DEPTH_WRITE;

    HRESULT hr = device_->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &rd, initialState,
                                                  pClear, IID_PPV_ARGS(&entry.resource));
    if (FAILED(hr))
        return TextureHandle::Invalid;
    entry.currentState = initialState;

    if (initialPixels) {
        const UINT subresCount = static_cast<UINT>(arraySlices) * mipCount;
        std::vector<D3D12_PLACED_SUBRESOURCE_FOOTPRINT> layouts(subresCount);
        std::vector<UINT> numRows(subresCount);
        std::vector<UINT64> rowSizeBytes(subresCount);
        UINT64 totalBytes = 0;
        device_->GetCopyableFootprints(&rd, 0, subresCount, 0, layouts.data(), numRows.data(),
                                       rowSizeBytes.data(), &totalBytes);

        auto alloc = Stage(totalBytes, D3D12_TEXTURE_DATA_PLACEMENT_ALIGNMENT);
        if (!alloc.cpu) {
            SafeRelease(entry.resource);
            return TextureHandle::Invalid;
        }

        const u8* src = static_cast<const u8*>(initialPixels);
        u8* base = static_cast<u8*>(alloc.cpu);
        for (UINT s = 0; s < subresCount; ++s) {
            const auto& fp = layouts[s];
            const UINT rows = numRows[s];
            const UINT64 rowSize = rowSizeBytes[s];
            u8* dst = base + fp.Offset;
            for (UINT y = 0; y < rows; ++y) {
                std::memcpy(dst + static_cast<usize>(y) * fp.Footprint.RowPitch,
                            src + static_cast<usize>(y) * rowSize, static_cast<usize>(rowSize));
            }
            src += static_cast<usize>(rowSize) * rows;
        }

        for (UINT s = 0; s < subresCount; ++s) {
            D3D12_PLACED_SUBRESOURCE_FOOTPRINT layout = layouts[s];
            layout.Offset += alloc.offset;

            D3D12_TEXTURE_COPY_LOCATION dstLoc{};
            dstLoc.pResource = entry.resource;
            dstLoc.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
            dstLoc.SubresourceIndex = s;

            D3D12_TEXTURE_COPY_LOCATION srcLoc{};
            srcLoc.pResource = alloc.resource;
            srcLoc.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
            srcLoc.PlacedFootprint = layout;

            cmdList_->CopyTextureRegion(&dstLoc, 0, 0, 0, &srcLoc, nullptr);
        }

        D3D12_RESOURCE_BARRIER b{};
        b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        b.Transition.pResource = entry.resource;
        b.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_DEST;
        b.Transition.StateAfter = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
        b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        cmdList_->ResourceBarrier(1, &b);
        entry.currentState = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    }

    if (isSrv) {
        entry.srvCpu = cbvSrvUavPool_.Allocate();
        const UINT srvMips =
            desc.mipLevels == 0 ? static_cast<UINT>(-1) : static_cast<UINT>(desc.mipLevels);
        const D3D12_SHADER_RESOURCE_VIEW_DESC sd = TextureSrvDesc(desc, arraySlices, 0, srvMips);
        device_->CreateShaderResourceView(entry.resource, &sd, entry.srvCpu);
        entry.hasSrv = true;
        if (desc.isCube && arraySlices == 6) {
            D3D12_SHADER_RESOURCE_VIEW_DESC cube = sd;
            cube.ViewDimension = D3D12_SRV_DIMENSION_TEXTURECUBE;
            cube.TextureCube = {0, srvMips, 0.0f};
            entry.cubeSrvCpu = cbvSrvUavPool_.Allocate();
            device_->CreateShaderResourceView(entry.resource, &cube, entry.cubeSrvCpu);
        }
    }

    if (isRt) {
        entry.rtvCpu = rtvPool_.Allocate();
        device_->CreateRenderTargetView(entry.resource, nullptr, entry.rtvCpu);
        entry.hasRtv = true;
    }

    if (isDepth) {
        entry.dsvCpu = dsvPool_.Allocate();
        D3D12_DEPTH_STENCIL_VIEW_DESC dd{};
        dd.Format = ToDXGI(desc.format);
        if (arraySlices > 1) {
            dd.ViewDimension = D3D12_DSV_DIMENSION_TEXTURE2DARRAY;
            dd.Texture2DArray.ArraySize = arraySlices;
        } else {
            dd.ViewDimension = D3D12_DSV_DIMENSION_TEXTURE2D;
        }
        device_->CreateDepthStencilView(entry.resource, &dd, entry.dsvCpu);
        entry.hasDsv = true;
    }

    if (hasFlag(desc.usage, TextureUsage::Storage)) {
        entry.uavCpu = cbvSrvUavPool_.Allocate();
        device_->CreateUnorderedAccessView(entry.resource, nullptr, nullptr, entry.uavCpu);
        entry.hasUav = true;
    }

    return static_cast<TextureHandle>(textures_.Insert(std::move(entry)));
}

D3D12_CPU_DESCRIPTOR_HANDLE D3D12Device::DepthSliceDsv(TextureEntry& e, u32 slice) {
    if (!e.resource || !e.hasDsv || slice >= static_cast<u32>(std::max(1, e.desc.arraySize)))
        return D3D12_CPU_DESCRIPTOR_HANDLE{0};
    if (e.sliceDsvs.size() <= slice)
        e.sliceDsvs.resize(slice + 1, D3D12_CPU_DESCRIPTOR_HANDLE{0});
    if (!e.sliceDsvs[slice].ptr) {
        const D3D12_CPU_DESCRIPTOR_HANDLE h = dsvPool_.Allocate();
        D3D12_DEPTH_STENCIL_VIEW_DESC dd{};
        dd.Format = ToDXGI(e.desc.format);
        dd.ViewDimension = D3D12_DSV_DIMENSION_TEXTURE2DARRAY;
        dd.Texture2DArray.FirstArraySlice = slice;
        dd.Texture2DArray.ArraySize = 1;
        device_->CreateDepthStencilView(e.resource, &dd, h);
        e.sliceDsvs[slice] = h;
    }
    return e.sliceDsvs[slice];
}

D3D12_CPU_DESCRIPTOR_HANDLE D3D12Device::SubresourceRtv(TextureEntry& e, u32 mip, u32 slice) {
    // A swap-chain proxy's resource changes under it every frame.
    if (!e.resource || !e.hasRtv || !e.ownsResource)
        return D3D12_CPU_DESCRIPTOR_HANDLE{0};
    const D3D12_RESOURCE_DESC rd = e.resource->GetDesc();
    if (mip >= rd.MipLevels || slice >= rd.DepthOrArraySize)
        return D3D12_CPU_DESCRIPTOR_HANDLE{0};
    const u32 index = mip + slice * rd.MipLevels; // D3D12CalcSubresource, plane 0
    if (e.subresourceRtvs.size() <= index)
        e.subresourceRtvs.resize(index + 1, D3D12_CPU_DESCRIPTOR_HANDLE{0});
    if (!e.subresourceRtvs[index].ptr) {
        const D3D12_CPU_DESCRIPTOR_HANDLE h = rtvPool_.Allocate();
        D3D12_RENDER_TARGET_VIEW_DESC vd{};
        vd.Format = rd.Format;
        if (e.volumeDepth) {
            vd.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE3D;
            vd.Texture3D.MipSlice = mip;
            vd.Texture3D.FirstWSlice = slice;
            vd.Texture3D.WSize = 1;
        } else if (rd.DepthOrArraySize > 1) {
            vd.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2DARRAY;
            vd.Texture2DArray.MipSlice = mip;
            vd.Texture2DArray.FirstArraySlice = slice;
            vd.Texture2DArray.ArraySize = 1;
        } else {
            vd.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2D;
            vd.Texture2D.MipSlice = mip;
        }
        device_->CreateRenderTargetView(e.resource, &vd, h);
        e.subresourceRtvs[index] = h;
    }
    return e.subresourceRtvs[index];
}

D3D12_CPU_DESCRIPTOR_HANDLE D3D12Device::MipSrv(TextureEntry& e, u32 mip) {
    if (!e.resource || !e.hasSrv || e.volumeDepth)
        return D3D12_CPU_DESCRIPTOR_HANDLE{0};
    const D3D12_RESOURCE_DESC rd = e.resource->GetDesc();
    if (mip >= rd.MipLevels)
        return D3D12_CPU_DESCRIPTOR_HANDLE{0};
    if (e.mipSrvs.size() <= mip)
        e.mipSrvs.resize(mip + 1, D3D12_CPU_DESCRIPTOR_HANDLE{0});
    if (!e.mipSrvs[mip].ptr) {
        const D3D12_CPU_DESCRIPTOR_HANDLE h = cbvSrvUavPool_.Allocate();
        const D3D12_SHADER_RESOURCE_VIEW_DESC sd =
            TextureSrvDesc(e.desc, rd.DepthOrArraySize, mip, 1);
        device_->CreateShaderResourceView(e.resource, &sd, h);
        e.mipSrvs[mip] = h;
    }
    return e.mipSrvs[mip];
}

void D3D12Device::Destroy(TextureHandle h) {
    if (h == TextureHandle::Invalid)
        return;
    auto* e = textures_.Get(static_cast<u64>(h));
    if (e) {
        if (e->hasSrv)
            cbvSrvUavPool_.Free(e->srvCpu);
        if (e->hasRtv)
            rtvPool_.Free(e->rtvCpu);
        if (e->hasDsv)
            dsvPool_.Free(e->dsvCpu);
        if (e->hasUav)
            cbvSrvUavPool_.Free(e->uavCpu);
        if (e->cubeSrvCpu.ptr)
            cbvSrvUavPool_.Free(e->cubeSrvCpu);
        if (e->lineSrvCpu.ptr)
            cbvSrvUavPool_.Free(e->lineSrvCpu);
        if (e->line) {
            DeferredRelease(e->line);
            e->line = nullptr;
        }
        for (const auto& slice : e->sliceDsvs)
            if (slice.ptr)
                dsvPool_.Free(slice);
        for (const auto& rtv : e->subresourceRtvs)
            if (rtv.ptr)
                rtvPool_.Free(rtv);
        for (const auto& srv : e->mipSrvs)
            if (srv.ptr)
                cbvSrvUavPool_.Free(srv);

        if (e->ownsResource) {
            DeferredRelease(e->resource);
            e->resource = nullptr;
        } else {
            e->resource = nullptr;
        }
    }
    textures_.Remove(static_cast<u64>(h));
}

TextureHandle D3D12Device::CreateColorTarget(i32 w, i32 h, Format f) {
    TextureDesc desc{};
    desc.width = w;
    desc.height = h;
    desc.mipLevels = 1;
    desc.format = f;
    desc.usage = TextureUsage::RenderTarget | TextureUsage::ShaderResource;
    return CreateTexture(desc, nullptr);
}

bool D3D12Device::IsTextureSrgb(TextureHandle h) const {
    const auto* e = textures_.Get(static_cast<u64>(h));
    return e && IsSrgbFormat(e->desc.format);
}

TextureHandle D3D12Device::CreateDepthTarget(i32 w, i32 h, Format f) {
    TextureDesc desc{};
    desc.width = w;
    desc.height = h;
    desc.mipLevels = 1;
    desc.format = f;
    // Sampleable: a frame that copies its depth (WoW's) reads it back.
    desc.usage = TextureUsage::DepthStencil | TextureUsage::ShaderResource;
    return CreateTexture(desc, nullptr);
}

ShaderHandle D3D12Device::CreateShader(ShaderStage stage, const void* bytecode, usize size) {
    ShaderEntry entry{};
    entry.stage = stage;
    entry.bytecode.assign(static_cast<const u8*>(bytecode),
                          static_cast<const u8*>(bytecode) + size);
    return static_cast<ShaderHandle>(shaders_.Insert(std::move(entry)));
}

void D3D12Device::Destroy(ShaderHandle h) {
    if (h == ShaderHandle::Invalid)
        return;
    auto* e = shaders_.Get(static_cast<u64>(h));
    if (e)
        e->Release();
    shaders_.Remove(static_cast<u64>(h));
}

PipelineHandle D3D12Device::CreateGraphicsPipeline(const GraphicsPipelineDesc& desc) {
    return BuildGraphicsPipeline(desc, desc.pixelStorage ? storageRS_ : graphicsRS_, false);
}

PipelineHandle D3D12Device::BuildGraphicsPipeline(const GraphicsPipelineDesc& desc,
                                                  ID3D12RootSignature* rootSig, bool native) {
    auto* vs = shaders_.Get(static_cast<u64>(desc.vs));
    auto* ps = shaders_.Get(static_cast<u64>(desc.ps));
    if (!vs)
        return PipelineHandle::Invalid;

    std::vector<D3D12_INPUT_ELEMENT_DESC> elems;
    elems.reserve(desc.inputLayout.size());
    for (const auto& ie : desc.inputLayout) {
        D3D12_INPUT_ELEMENT_DESC d{};
        d.SemanticName = ie.semantic;
        d.SemanticIndex = ie.semanticIndex;
        d.Format = ToDXGI(ie.format);
        d.InputSlot = ie.inputSlot;
        d.AlignedByteOffset = ie.offset;
        const bool perInstance =
            ie.inputSlot < kMaxVertexInputSlots && desc.inputSlotPerInstance[ie.inputSlot];
        d.InputSlotClass = perInstance ? D3D12_INPUT_CLASSIFICATION_PER_INSTANCE_DATA
                                       : D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA;
        d.InstanceDataStepRate = perInstance ? 1 : 0;
        elems.push_back(d);
    }

    D3D12_GRAPHICS_PIPELINE_STATE_DESC pd{};
    pd.pRootSignature = rootSig;

    pd.VS.pShaderBytecode = vs->bytecode.data();
    pd.VS.BytecodeLength = vs->bytecode.size();
    if (ps) {
        pd.PS.pShaderBytecode = ps->bytecode.data();
        pd.PS.BytecodeLength = ps->bytecode.size();
    }

    D3D12_BLEND_DESC bd{};
    bd.AlphaToCoverageEnable = desc.blend.alphaToCoverage ? TRUE : FALSE;
    bd.IndependentBlendEnable = desc.independentBlend ? TRUE : FALSE;
    const auto fill = [](D3D12_RENDER_TARGET_BLEND_DESC& rt, const BlendDesc& b) {
        rt.BlendEnable = b.enable ? TRUE : FALSE;
        rt.LogicOpEnable = FALSE;
        rt.SrcBlend = ToD3D12(b.srcColor);
        rt.DestBlend = ToD3D12(b.dstColor);
        rt.BlendOp = ToD3D12(b.opColor);
        rt.SrcBlendAlpha = ToD3D12(b.srcAlpha);
        rt.DestBlendAlpha = ToD3D12(b.dstAlpha);
        rt.BlendOpAlpha = ToD3D12(b.opAlpha);
        rt.LogicOp = D3D12_LOGIC_OP_NOOP;
        rt.RenderTargetWriteMask = WriteChannels(b);
    };
    fill(bd.RenderTarget[0], desc.blend);
    if (desc.independentBlend)
        for (u32 i = 0; i < GraphicsPipelineDesc::kMaxExtraColorAttachments; ++i)
            fill(bd.RenderTarget[1 + i], desc.extraBlend[i]);
    pd.BlendState = bd;
    pd.SampleMask = UINT_MAX;

    D3D12_RASTERIZER_DESC rs{};
    rs.FillMode = ToD3D12(desc.rasterizer.fill);
    rs.CullMode = ToD3D12(desc.rasterizer.cull);
    rs.FrontCounterClockwise = desc.rasterizer.frontCCW ? TRUE : FALSE;
    rs.DepthClipEnable = desc.rasterizer.depthClip ? TRUE : FALSE;
    rs.AntialiasedLineEnable = TRUE;
    rs.MultisampleEnable = FALSE;
    rs.ConservativeRaster = D3D12_CONSERVATIVE_RASTERIZATION_MODE_OFF;
    rs.DepthBias = desc.rasterizer.depthBias;
    rs.SlopeScaledDepthBias = desc.rasterizer.slopeScaledDepthBias;
    rs.DepthBiasClamp = desc.rasterizer.depthBiasClamp;
    pd.RasterizerState = rs;

    D3D12_DEPTH_STENCIL_DESC dsd{};
    dsd.DepthEnable = desc.depthStencil.depthTest ? TRUE : FALSE;
    dsd.DepthWriteMask =
        desc.depthStencil.depthWrite ? D3D12_DEPTH_WRITE_MASK_ALL : D3D12_DEPTH_WRITE_MASK_ZERO;
    dsd.DepthFunc = ToD3D12(desc.depthStencil.depthCompare);
    dsd.StencilEnable = desc.depthStencil.stencilTest ? TRUE : FALSE;
    dsd.StencilReadMask = desc.depthStencil.stencilReadMask;
    dsd.StencilWriteMask = desc.depthStencil.stencilWriteMask;
    dsd.FrontFace = {ToD3D12(desc.depthStencil.stencilFail),
                     ToD3D12(desc.depthStencil.stencilDepthFail),
                     ToD3D12(desc.depthStencil.stencilPass),
                     ToD3D12(desc.depthStencil.stencilCompare)};
    dsd.BackFace = dsd.FrontFace;
    pd.DepthStencilState = dsd;

    pd.InputLayout.pInputElementDescs = elems.data();
    pd.InputLayout.NumElements = static_cast<UINT>(elems.size());
    pd.PrimitiveTopologyType = ToD3D12TopologyType(desc.topology);

    // Walk the virtual format list: slot 0 = desc.rtvFormat, slots 1..N-1 =
    // desc.extraRtvFormats[0..extraRtvCount-1]. Stops at the first Unknown
    // slot — every prior valid slot becomes an RTV. NumRenderTargets is
    // the contiguous-from-zero count.
    pd.NumRenderTargets = 0;
    if (desc.rtvFormat != Format::Unknown) {
        pd.RTVFormats[0] = ToDXGI(desc.rtvFormat);
        pd.NumRenderTargets = 1;
        for (u32 i = 0; i < desc.extraRtvCount && (1u + i) <= kMaxColorAttachments; ++i) {
            const Format f = desc.extraRtvFormats[i];
            if (f == Format::Unknown)
                break;
            pd.RTVFormats[1 + i] = ToDXGI(f);
            pd.NumRenderTargets = 2 + i;
        }
    }
    pd.DSVFormat = ToDXGI(desc.dsvFormat);
    pd.SampleDesc.Count = 1;

    PipelineEntry entry{};
    entry.isCompute = false;
    entry.native = native;
    entry.pixelStorage = desc.pixelStorage && !native;
    entry.topology = ToD3D12Topology(desc.topology);
    HRESULT hr = device_->CreateGraphicsPipelineState(&pd, IID_PPV_ARGS(&entry.pso));
    if (FAILED(hr)) {
        std::fprintf(stderr,
                     "[d3d12] CreateGraphicsPipelineState FAILED hr=0x%08x "
                     "vs_size=%zu ps_size=%zu\n",
                     (unsigned)hr, vs->bytecode.size(), ps ? ps->bytecode.size() : 0u);
        ID3D12InfoQueue* iq = nullptr;
        if (SUCCEEDED(device_->QueryInterface(IID_PPV_ARGS(&iq))) && iq) {
            UINT64 n = iq->GetNumStoredMessages();
            for (UINT64 i = 0; i < n; ++i) {
                SIZE_T sz = 0;
                iq->GetMessage(i, nullptr, &sz);
                std::vector<u8> buf(sz);
                auto* msg = reinterpret_cast<D3D12_MESSAGE*>(buf.data());
                if (SUCCEEDED(iq->GetMessage(i, msg, &sz))) {
                    std::fprintf(stderr, "[d3d12]   %.*s\n", (int)msg->DescriptionByteLength,
                                 msg->pDescription);
                }
            }
            iq->ClearStoredMessages();
            iq->Release();
        }
        return PipelineHandle::Invalid;
    }

    return static_cast<PipelineHandle>(pipelines_.Insert(std::move(entry)));
}

PipelineHandle D3D12Device::CreateComputePipeline(const ComputePipelineDesc& desc) {
    return BuildComputePipeline(desc, computeRS_, false);
}

PipelineHandle D3D12Device::BuildComputePipeline(const ComputePipelineDesc& desc,
                                                 ID3D12RootSignature* rootSig, bool native) {
    auto* cs = shaders_.Get(static_cast<u64>(desc.cs));
    if (!cs)
        return PipelineHandle::Invalid;

    D3D12_COMPUTE_PIPELINE_STATE_DESC pd{};
    pd.pRootSignature = rootSig;
    pd.CS.pShaderBytecode = cs->bytecode.data();
    pd.CS.BytecodeLength = cs->bytecode.size();

    PipelineEntry entry{};
    entry.isCompute = true;
    entry.native = native;
    HRESULT hr = device_->CreateComputePipelineState(&pd, IID_PPV_ARGS(&entry.pso));
    if (FAILED(hr))
        return PipelineHandle::Invalid;

    return static_cast<PipelineHandle>(pipelines_.Insert(std::move(entry)));
}

void D3D12Device::Destroy(PipelineHandle h) {
    if (h == PipelineHandle::Invalid)
        return;
    auto* e = pipelines_.Get(static_cast<u64>(h));
    if (e) {
        // The frames in flight, and the list being recorded, may still run it.
        DeferredRelease(e->pso);
        e->pso = nullptr;
    }
    pipelines_.Remove(static_cast<u64>(h));
}

SamplerHandle D3D12Device::CreateSampler(const SamplerDesc& desc) {
    D3D12_SAMPLER_DESC sd{};
    sd.Filter = desc.comparison ? ToD3D12FilterComparison(desc.minFilter, desc.magFilter)
                                : ToD3D12Filter(desc.minFilter, desc.magFilter);
    const u32 aniso = desc.maxAnisotropy < 16 ? desc.maxAnisotropy : 16;
    if (aniso > 1 && !desc.comparison)
        sd.Filter = D3D12_FILTER_ANISOTROPIC;
    sd.AddressU = ToD3D12(desc.addressU);
    sd.AddressV = ToD3D12(desc.addressV);
    sd.AddressW = ToD3D12(desc.addressW);
    sd.MaxAnisotropy = aniso > 1 ? aniso : 1;
    sd.MipLODBias = desc.mipLodBias;
    sd.ComparisonFunc =
        desc.comparison ? ToD3D12(desc.comparisonFunc) : D3D12_COMPARISON_FUNC_NEVER;
    sd.MaxLOD = D3D12_FLOAT32_MAX;

    if (desc.comparison) {
        sd.BorderColor[0] = 1.0f;
        sd.BorderColor[1] = 1.0f;
        sd.BorderColor[2] = 1.0f;
        sd.BorderColor[3] = 1.0f;
    }

    SamplerEntry entry{};
    entry.samplerCpu = samplerPool_.Allocate();
    entry.valid = true;
    device_->CreateSampler(&sd, entry.samplerCpu);

    return static_cast<SamplerHandle>(samplers_.Insert(std::move(entry)));
}

void D3D12Device::Destroy(SamplerHandle h) {
    if (h == SamplerHandle::Invalid)
        return;
    auto* e = samplers_.Get(static_cast<u64>(h));
    if (e) {
        if (e->valid) {
            // The freed CPU descriptor can come back as a different sampler, so
            // forget every cached table keyed on it.
            const SIZE_T freed = e->samplerCpu.ptr;
            std::erase_if(samplerTables_, [&](const auto& kv) {
                return std::find(kv.first.begin(), kv.first.end() - 1, freed) != kv.first.end() - 1;
            });
            samplerPool_.Free(e->samplerCpu);
        }
        e->Release();
    }
    samplers_.Remove(static_cast<u64>(h));
}

SwapChainHandle D3D12Device::CreateSwapChain(void* nativeWindowHandle, i32 width, i32 height,
                                             Format colorFormat) {
    SwapChainEntry entry{};
    entry.hwnd = static_cast<HWND>(nativeWindowHandle);
    entry.colorFormat = colorFormat;

    DXGI_FORMAT rtvDxgi = ToDXGI(colorFormat);
    DXGI_FORMAT resourceDxgi = rtvDxgi;
    switch (rtvDxgi) {
    case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:
        resourceDxgi = DXGI_FORMAT_R8G8B8A8_UNORM;
        break;
    case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:
        resourceDxgi = DXGI_FORMAT_B8G8R8A8_UNORM;
        break;
    default:
        break;
    }

    DXGI_SWAP_CHAIN_DESC1 scd{};
    scd.Width = static_cast<UINT>(width);
    scd.Height = static_cast<UINT>(height);
    scd.Format = resourceDxgi;
    scd.Stereo = FALSE;
    scd.SampleDesc.Count = 1;
    scd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    scd.BufferCount = kFramesInFlight;
    scd.Scaling = DXGI_SCALING_STRETCH;
    scd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    scd.AlphaMode = DXGI_ALPHA_MODE_UNSPECIFIED;
    scd.Flags = 0;

    IDXGISwapChain1* sc1 = nullptr;
    HRESULT hr = factory_->CreateSwapChainForHwnd(queue_, entry.hwnd, &scd, nullptr, nullptr, &sc1);
    if (FAILED(hr))
        return SwapChainHandle::Invalid;

    hr = sc1->QueryInterface(IID_PPV_ARGS(&entry.swapChain));
    sc1->Release();
    if (FAILED(hr))
        return SwapChainHandle::Invalid;

    factory_->MakeWindowAssociation(entry.hwnd, DXGI_MWA_NO_ALT_ENTER);

    entry.rtvDxgiFormat = rtvDxgi;
    entry.rtvDxgiFormatLinear = resourceDxgi;

    TextureEntry proxy{};
    proxy.ownsResource = false;
    proxy.desc.width = width;
    proxy.desc.height = height;
    proxy.desc.format = colorFormat;
    proxy.desc.usage = TextureUsage::RenderTarget;
    entry.proxyTexHandle = textures_.Insert(TextureEntry(proxy));

    TextureEntry proxyLinear = proxy;

    if (colorFormat == Format::R8G8B8A8_UNORM_SRGB)
        proxyLinear.desc.format = Format::R8G8B8A8_UNORM;

    entry.proxyTexHandleLinear = textures_.Insert(std::move(proxyLinear));
    // One back buffer under two views: a transition through either moves both.
    textures_.Get(entry.proxyTexHandle)->stateTwin = entry.proxyTexHandleLinear;
    textures_.Get(entry.proxyTexHandleLinear)->stateTwin = entry.proxyTexHandle;

    D3D12_RENDER_TARGET_VIEW_DESC rtvDesc{};
    rtvDesc.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2D;
    for (UINT i = 0; i < kFramesInFlight; ++i) {
        entry.swapChain->GetBuffer(i, IID_PPV_ARGS(&entry.backBuffers[i]));

        rtvDesc.Format = rtvDxgi;
        entry.backBufferRtvs[i] = rtvPool_.Allocate();
        device_->CreateRenderTargetView(entry.backBuffers[i], &rtvDesc, entry.backBufferRtvs[i]);

        rtvDesc.Format = entry.rtvDxgiFormatLinear;
        entry.backBufferRtvsLinear[i] = rtvPool_.Allocate();
        device_->CreateRenderTargetView(entry.backBuffers[i], &rtvDesc,
                                        entry.backBufferRtvsLinear[i]);
    }

    entry.currentBackBufferIndex = entry.swapChain->GetCurrentBackBufferIndex();

    u64 h = swapChains_.Insert(std::move(entry));
    RefreshProxyTexture(*swapChains_.Get(h));
    return static_cast<SwapChainHandle>(h);
}

void D3D12Device::RefreshProxyTexture(SwapChainEntry& sc) {
    UINT idx = sc.currentBackBufferIndex;
    if (auto* proxy = textures_.Get(sc.proxyTexHandle)) {
        proxy->resource = sc.backBuffers[idx];
        proxy->rtvCpu = sc.backBufferRtvs[idx];
        proxy->hasRtv = true;

        proxy->currentState = D3D12_RESOURCE_STATE_PRESENT;
    }

    if (auto* proxy = textures_.Get(sc.proxyTexHandleLinear)) {
        proxy->resource = sc.backBuffers[idx];
        proxy->rtvCpu = sc.backBufferRtvsLinear[idx];
        proxy->hasRtv = true;
        proxy->currentState = D3D12_RESOURCE_STATE_PRESENT;
    }
}

void D3D12Device::ResizeSwapChain(SwapChainHandle h, i32 width, i32 height) {
    auto* sc = swapChains_.Get(static_cast<u64>(h));
    if (!sc || !sc->swapChain)
        return;

    FlushGpu();

    auto* proxy = textures_.Get(sc->proxyTexHandle);
    if (proxy) {
        proxy->resource = nullptr;
        proxy->hasRtv = false;
    }
    if (auto* lp = textures_.Get(sc->proxyTexHandleLinear)) {
        lp->resource = nullptr;
        lp->hasRtv = false;
    }
    sc->ReleaseBackBuffers();

    HRESULT hr = sc->swapChain->ResizeBuffers(kFramesInFlight, static_cast<UINT>(width),
                                              static_cast<UINT>(height), DXGI_FORMAT_UNKNOWN, 0);
    if (FAILED(hr))
        return;

    D3D12_RENDER_TARGET_VIEW_DESC rtvDesc{};
    rtvDesc.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2D;
    for (UINT i = 0; i < kFramesInFlight; ++i) {
        sc->swapChain->GetBuffer(i, IID_PPV_ARGS(&sc->backBuffers[i]));
        rtvDesc.Format = sc->rtvDxgiFormat;
        device_->CreateRenderTargetView(sc->backBuffers[i], &rtvDesc, sc->backBufferRtvs[i]);
        rtvDesc.Format = sc->rtvDxgiFormatLinear;
        device_->CreateRenderTargetView(sc->backBuffers[i], &rtvDesc, sc->backBufferRtvsLinear[i]);
    }
    sc->currentBackBufferIndex = sc->swapChain->GetCurrentBackBufferIndex();

    if (proxy) {
        proxy->desc.width = width;
        proxy->desc.height = height;
    }
    RefreshProxyTexture(*sc);

    allocators_[frameIndex_]->Reset();
    cmdList_->Reset(allocators_[frameIndex_], nullptr);
    cmdListOpen_ = true;
    if (immediateCtx_)
        immediateCtx_->OnFrameBegin();
}

void D3D12Device::DestroySwapChain(SwapChainHandle h) {
    if (h == SwapChainHandle::Invalid)
        return;
    auto* sc = swapChains_.Get(static_cast<u64>(h));
    if (sc) {
        FlushGpu();
        if (auto* proxy = textures_.Get(sc->proxyTexHandle)) {
            proxy->resource = nullptr;
            proxy->hasRtv = false;
        }
        if (auto* proxy = textures_.Get(sc->proxyTexHandleLinear)) {
            proxy->resource = nullptr;
            proxy->hasRtv = false;
        }
        textures_.Remove(sc->proxyTexHandle);
        textures_.Remove(sc->proxyTexHandleLinear);
        sc->Release();
    }
    swapChains_.Remove(static_cast<u64>(h));
}

void D3D12Device::Present(SwapChainHandle h) {
    auto* sc = swapChains_.Get(static_cast<u64>(h));
    if (!sc || !sc->swapChain)
        return;

    auto* proxy = textures_.Get(sc->proxyTexHandle);
    if (proxy && proxy->resource && proxy->currentState != D3D12_RESOURCE_STATE_PRESENT) {
        D3D12_RESOURCE_BARRIER b{};
        b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        b.Transition.pResource = proxy->resource;
        b.Transition.StateBefore = proxy->currentState;
        b.Transition.StateAfter = D3D12_RESOURCE_STATE_PRESENT;
        b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        cmdList_->ResourceBarrier(1, &b);
        proxy->currentState = D3D12_RESOURCE_STATE_PRESENT;
        if (auto* twin = textures_.Get(proxy->stateTwin))
            twin->currentState = D3D12_RESOURCE_STATE_PRESENT;
    }

    bufferBlocks_.EndWrites(cmdList_);
    cmdList_->Close();
    cmdListOpen_ = false;
    ID3D12CommandList* lists[] = {cmdList_};
    queue_->ExecuteCommandLists(1, lists);

    HRESULT hrPresent = sc->swapChain->Present(1, 0);
    if (FAILED(hrPresent)) {
        // A Release build has no debugger output; stderr reaches the Log Console.
        if (hrPresent == DXGI_ERROR_DEVICE_REMOVED || hrPresent == DXGI_ERROR_DEVICE_RESET) {
            ReportDeviceRemoved("Present");
        } else if (!presentFailReported_) {
            presentFailReported_ = true;
            std::fprintf(stderr, "[d3d12] Present failed 0x%08X\n",
                         static_cast<unsigned>(hrPresent));
        }
    }

    ++fenceValue_;
    queue_->Signal(fence_, fenceValue_);
    frameFenceValues_[frameIndex_] = fenceValue_;

    uploadRing_.EndFrame(fenceValue_);
    cbvSrvUavRing_.EndFrame(fenceValue_);
    samplerRing_.EndFrame(fenceValue_);

    frameIndex_ = (frameIndex_ + 1) % kFramesInFlight;
    WaitForFence(frameFenceValues_[frameIndex_]);

    u64 completed = fence_->GetCompletedValue();
    uploadRing_.Retire(completed);
    cbvSrvUavRing_.Retire(completed);
    samplerRing_.Retire(completed);
    FlushPendingDeletes(completed);

    uploadRing_.BeginFrame(fenceValue_ + 1);
    cbvSrvUavRing_.BeginFrame(fenceValue_ + 1);
    samplerRing_.BeginFrame(fenceValue_ + 1);

    allocators_[frameIndex_]->Reset();
    cmdList_->Reset(allocators_[frameIndex_], nullptr);
    cmdListOpen_ = true;

    sc->currentBackBufferIndex = sc->swapChain->GetCurrentBackBufferIndex();
    RefreshProxyTexture(*sc);

    if (immediateCtx_)
        immediateCtx_->OnFrameBegin();
}

void D3D12Device::WaitIdle() {
    // FlushGpu closes + submits + fence-waits, leaving the command list
    // closed; reopen a fresh one so subsequent recording is valid.
    FlushGpu();
    FlushPendingDeletes(fence_->GetCompletedValue());
    allocators_[frameIndex_]->Reset();
    cmdList_->Reset(allocators_[frameIndex_], nullptr);
    cmdListOpen_ = true;
    if (immediateCtx_)
        immediateCtx_->OnFrameBegin();
}

// Copy a rendered texture into a READBACK-heap buffer and map it. D3D12
// pads each row to D3D12_TEXTURE_DATA_PITCH_ALIGNMENT (256) in the buffer
// layout, so the copy-out strips the padding to leave a tight image.
bool D3D12Device::ReadbackTexture(TextureHandle h, i32 width, i32 height,
                                  std::vector<u8>& outRgba) {
    auto* tex = textures_.Get(static_cast<u64>(h));
    if (!tex || !tex->resource || width <= 0 || height <= 0)
        return false;

    const D3D12_RESOURCE_DESC rd = tex->resource->GetDesc();
    // A size mismatch means the target was resized under the caller; cropping
    // silently would hand back a torn image.
    if (static_cast<i32>(rd.Width) != width || static_cast<i32>(rd.Height) != height)
        return false;
    if (rd.SampleDesc.Count > 1)
        return false; // would need a resolve first; nothing renders MSAA here

    D3D12_PLACED_SUBRESOURCE_FOOTPRINT fp{};
    UINT numRows = 0;
    UINT64 rowSizeBytes = 0;
    UINT64 totalBytes = 0;
    device_->GetCopyableFootprints(&rd, 0, 1, 0, &fp, &numRows, &rowSizeBytes, &totalBytes);
    if (totalBytes == 0)
        return false;

    D3D12_HEAP_PROPERTIES heap{};
    heap.Type = D3D12_HEAP_TYPE_READBACK;
    D3D12_RESOURCE_DESC bd{};
    bd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    bd.Width = totalBytes;
    bd.Height = 1;
    bd.DepthOrArraySize = 1;
    bd.MipLevels = 1;
    bd.Format = DXGI_FORMAT_UNKNOWN;
    bd.SampleDesc.Count = 1;
    bd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;

    ID3D12Resource* rb = nullptr;
    if (FAILED(device_->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &bd,
                                                D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
                                                IID_PPV_ARGS(&rb))) ||
        !rb)
        return false;

    if (!cmdListOpen_) {
        allocators_[frameIndex_]->Reset();
        cmdList_->Reset(allocators_[frameIndex_], nullptr);
        cmdListOpen_ = true;
    }

    const D3D12_RESOURCE_STATES before = tex->currentState;
    auto transition = [&](D3D12_RESOURCE_STATES from, D3D12_RESOURCE_STATES to) {
        if (from == to)
            return;
        D3D12_RESOURCE_BARRIER b{};
        b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        b.Transition.pResource = tex->resource;
        b.Transition.StateBefore = from;
        b.Transition.StateAfter = to;
        b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        cmdList_->ResourceBarrier(1, &b);
    };
    transition(before, D3D12_RESOURCE_STATE_COPY_SOURCE);

    D3D12_TEXTURE_COPY_LOCATION src{};
    src.pResource = tex->resource;
    src.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    src.SubresourceIndex = 0;
    D3D12_TEXTURE_COPY_LOCATION dst{};
    dst.pResource = rb;
    dst.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    dst.PlacedFootprint = fp;
    cmdList_->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);

    // Put the texture back where the rest of the frame expects it.
    transition(D3D12_RESOURCE_STATE_COPY_SOURCE, before);
    tex->currentState = before;

    // Submit and block: the buffer cannot be read until the copy retires.
    WaitIdle();

    void* mapped = nullptr;
    D3D12_RANGE readRange{0, static_cast<SIZE_T>(totalBytes)};
    if (FAILED(rb->Map(0, &readRange, &mapped)) || !mapped) {
        rb->Release();
        return false;
    }

    const bool bgra = rd.Format == DXGI_FORMAT_B8G8R8A8_UNORM ||
                      rd.Format == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB;
    constexpr size_t kBpp = 4;
    const size_t rowBytes = static_cast<size_t>(width) * kBpp;
    outRgba.resize(rowBytes * static_cast<size_t>(height));
    const auto* rows = static_cast<const u8*>(mapped);
    for (i32 y = 0; y < height; ++y) {
        const u8* srcRow = rows + fp.Offset + static_cast<size_t>(y) * fp.Footprint.RowPitch;
        u8* dstRow = outRgba.data() + static_cast<size_t>(y) * rowBytes;
        std::memcpy(dstRow, srcRow, rowBytes);
        if (bgra) {
            // The contract is RGBA8; swap-chain buffers are usually BGRA.
            for (size_t x = 0; x < rowBytes; x += kBpp)
                std::swap(dstRow[x], dstRow[x + 2]);
        }
    }
    D3D12_RANGE noWrite{0, 0};
    rb->Unmap(0, &noWrite);
    rb->Release();
    return true;
}

TextureHandle D3D12Device::GetSwapChainBackBuffer(SwapChainHandle h) {
    auto* sc = swapChains_.Get(static_cast<u64>(h));
    if (!sc)
        return TextureHandle::Invalid;
    return static_cast<TextureHandle>(sc->proxyTexHandle);
}

TextureHandle D3D12Device::GetSwapChainBackBufferLinear(SwapChainHandle h) {
    auto* sc = swapChains_.Get(static_cast<u64>(h));
    if (!sc)
        return TextureHandle::Invalid;
    return static_cast<TextureHandle>(sc->proxyTexHandleLinear);
}

Format D3D12Device::GetSwapChainFormat(SwapChainHandle h) const {
    auto* sc = swapChains_.Get(static_cast<u64>(h));
    if (!sc)
        return Format::Unknown;
    switch (sc->rtvDxgiFormat) {
    case DXGI_FORMAT_R8G8B8A8_UNORM:
        return Format::R8G8B8A8_UNORM;
    case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:
        return Format::R8G8B8A8_UNORM_SRGB;
    case DXGI_FORMAT_B8G8R8A8_UNORM:
        return Format::B8G8R8A8_UNORM;
    case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:
        return Format::B8G8R8A8_UNORM_SRGB;
    default:
        return Format::Unknown;
    }
}

IGFXCommandList* D3D12Device::GetImmediateContext() {
    return immediateCtx_.get();
}

bool D3D12Device::SupportsPixelStorage(Format format) const {
    D3D12_FEATURE_DATA_FORMAT_SUPPORT support{ToDXGI(format)};
    return SUCCEEDED(device_->CheckFeatureSupport(D3D12_FEATURE_FORMAT_SUPPORT, &support, sizeof(support))) &&
           (support.Support1 & D3D12_FORMAT_SUPPORT1_TYPED_UNORDERED_ACCESS_VIEW) != 0;
}

Format D3D12Device::PreferredDepthStencilFormat() const {
    auto supported = [this](DXGI_FORMAT fmt) {
        D3D12_FEATURE_DATA_FORMAT_SUPPORT data{fmt, {}, {}};
        if (FAILED(
                device_->CheckFeatureSupport(D3D12_FEATURE_FORMAT_SUPPORT, &data, sizeof(data)))) {
            return false;
        }
        return (data.Support1 & D3D12_FORMAT_SUPPORT1_DEPTH_STENCIL) != 0;
    };
    // Same preference order as the Vulkan path: D24 first (compact and
    // native on NVIDIA/Intel), then D32_FLOAT_S8 as the AMD/portability
    // fallback. D3D12 mandates at least D24_UNORM_S8_UINT support at
    // feature level 11_0, but AMD drivers have historically had
    // pathological cases where the renderer's specific usage triggers
    // crashes on D24 — the runtime query keeps us honest.
    if (supported(DXGI_FORMAT_D24_UNORM_S8_UINT))
        return Format::D24_UNORM_S8_UINT;
    if (supported(DXGI_FORMAT_D32_FLOAT_S8X24_UINT))
        return Format::D32_FLOAT_S8_UINT;
    return Format::D32_FLOAT_S8_UINT; // last-resort guess
}

} // namespace whiteout::flakes::gfx::d3d12
