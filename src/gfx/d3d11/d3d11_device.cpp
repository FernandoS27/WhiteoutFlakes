#include <algorithm>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
#include "d3d11_command_list.h"
#include "d3d11_device.h"

#include "gfx/adapter_names.h"

#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "dxgi.lib")

namespace whiteout::flakes::gfx {
// Defined in gfx_factory.cpp; module-scope preferred-device name set
// by SetPreferredDevice. Empty string = "best by VRAM".
const std::string& GetPreferredDevice();
} // namespace whiteout::flakes::gfx

namespace whiteout::flakes::gfx::d3d11 {

namespace {

// DXGI hands us wide strings; the gfx public API is UTF-8. Manual
// conversion keeps us off the broken-mbstowcs CRT path and avoids
// pulling in <windows.h>'s WideCharToMultiByte just for adapter
// names (Description is a stack-allocated wchar_t[128]).
std::string WideToUtf8(const wchar_t* wide) {
    if (!wide)
        return {};
    std::string out;
    for (; *wide; ++wide) {
        u32 cp = static_cast<u32>(*wide);
        // UTF-16 surrogate pair → single codepoint.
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
        adapter->Release();
        if (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE)
            continue;
        names.push_back(numbered.Next(WideToUtf8(desc.Description)));
    }
    factory->Release();
    return names;
}

D3D11Device::D3D11Device() = default;

D3D11Device::~D3D11Device() {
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

    SafeRelease(context_);
    SafeRelease(factory_);
    SafeRelease(device_);
}

bool D3D11Device::Init(bool enableValidation, bool software) {

    HRESULT hr = CreateDXGIFactory1(__uuidof(IDXGIFactory1), reinterpret_cast<void**>(&factory_));
    if (FAILED(hr))
        return false;

    // Preferred-device matching: if the host set a non-empty name via
    // gfx::SetPreferredDevice and that name appears in DXGI's list,
    // pick it. Otherwise (empty preference or unknown name) fall back
    // to "highest dedicated VRAM, ignoring software adapters".
    const std::string& preferred = gfx::GetPreferredDevice();
    IDXGIAdapter1* bestAdapter = nullptr;
    SIZE_T bestVRAM = 0;
    if (!software) {
        IDXGIAdapter1* adapter = nullptr;
        AdapterNames numbered;
        for (UINT i = 0; factory_->EnumAdapters1(i, &adapter) != DXGI_ERROR_NOT_FOUND; ++i) {
            DXGI_ADAPTER_DESC1 desc{};
            adapter->GetDesc1(&desc);
            if (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) {
                adapter->Release();
                continue;
            }
            if (numbered.Next(WideToUtf8(desc.Description)) == preferred) {
                if (bestAdapter)
                    bestAdapter->Release();
                bestAdapter = adapter;
                break; // exact name match wins regardless of VRAM
            }
            // One that shares the computer's memory may report none of its own.
            if (!bestAdapter || desc.DedicatedVideoMemory > bestVRAM) {
                if (bestAdapter)
                    bestAdapter->Release();
                bestAdapter = adapter;
                bestVRAM = desc.DedicatedVideoMemory;
            } else {
                adapter->Release();
            }
        }
    }

    UINT flags = 0;
    if (enableValidation)
        flags |= D3D11_CREATE_DEVICE_DEBUG;

    const D3D_DRIVER_TYPE driver = software      ? D3D_DRIVER_TYPE_WARP
                                   : bestAdapter ? D3D_DRIVER_TYPE_UNKNOWN
                                                 : D3D_DRIVER_TYPE_HARDWARE;
    const auto create = [&] {
        const D3D_FEATURE_LEVEL featureLevel = D3D_FEATURE_LEVEL_11_0;
        return D3D11CreateDevice(bestAdapter, driver, nullptr, flags, &featureLevel, 1,
                                 D3D11_SDK_VERSION, &device_, nullptr, &context_);
    };
    hr = create();
    // The debug layer is an optional part of Windows ("Graphics Tools").
    if (hr == DXGI_ERROR_SDK_COMPONENT_MISSING && (flags & D3D11_CREATE_DEVICE_DEBUG)) {
        std::fprintf(stderr, "[d3d11] no debug layer on this computer; going on without it\n");
        flags &= ~static_cast<UINT>(D3D11_CREATE_DEVICE_DEBUG);
        hr = create();
    }

    if (bestAdapter) {
        DXGI_ADAPTER_DESC1 desc{};
        bestAdapter->GetDesc1(&desc);
        char name[256]{};
        usize converted = 0;
        wcstombs_s(&converted, name, sizeof(name), desc.Description, _TRUNCATE);
        deviceName_ = name;
        bestAdapter->Release();
    }

    if (FAILED(hr)) {
        std::fprintf(stderr, "[d3d11] no %s device of feature level 11.0 (0x%08lX)\n",
                     software ? "software" : "GPU", static_cast<unsigned long>(hr));
        return false;
    }
    if (software)
        deviceName_ = "Microsoft Basic Render Driver (WARP)";

    immediateCtx_ = std::make_unique<D3D11CommandList>(*this);
    return true;
}

BufferHandle D3D11Device::CreateBuffer(const BufferDesc& desc, const void* initial) {
    D3D11_BUFFER_DESC bd{};
    bd.ByteWidth = static_cast<UINT>(desc.size);

    if (hasFlag(desc.usage, BufferUsage::Vertex))
        bd.BindFlags |= D3D11_BIND_VERTEX_BUFFER;
    if (hasFlag(desc.usage, BufferUsage::Index))
        bd.BindFlags |= D3D11_BIND_INDEX_BUFFER;
    if (hasFlag(desc.usage, BufferUsage::Constant))
        bd.BindFlags |= D3D11_BIND_CONSTANT_BUFFER;
    if (hasFlag(desc.usage, BufferUsage::ShaderResource))
        bd.BindFlags |= D3D11_BIND_SHADER_RESOURCE;
    if (hasFlag(desc.usage, BufferUsage::UnorderedAccess))
        bd.BindFlags |= D3D11_BIND_UNORDERED_ACCESS;

    const bool cpuReadable = hasFlag(desc.usage, BufferUsage::CpuReadable);

    if (cpuReadable) {
        // GPU→CPU readback staging: no bind flags, host-readable, a valid
        // CopyResource destination.
        bd.Usage = D3D11_USAGE_STAGING;
        bd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        bd.BindFlags = 0;
    } else if (hasFlag(desc.usage, BufferUsage::CpuWritable)) {
        bd.Usage = D3D11_USAGE_DYNAMIC;
        bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    } else if (hasFlag(desc.usage, BufferUsage::GpuWritable)) {
        bd.Usage = D3D11_USAGE_DEFAULT;
    } else {
        bd.Usage = initial ? D3D11_USAGE_IMMUTABLE : D3D11_USAGE_DEFAULT;
    }

    if (desc.elementStride > 0 && !cpuReadable) {
        bd.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
        bd.StructureByteStride = desc.elementStride;
    }

    D3D11_SUBRESOURCE_DATA srd{};
    srd.pSysMem = initial;

    BufferEntry entry{};
    entry.desc = desc;
    HRESULT hr = device_->CreateBuffer(&bd, initial ? &srd : nullptr, &entry.buffer);
    if (FAILED(hr))
        return BufferHandle::Invalid;

    if (hasFlag(desc.usage, BufferUsage::ShaderResource) && desc.elementStride > 0) {
        D3D11_SHADER_RESOURCE_VIEW_DESC srvDesc{};
        srvDesc.Format = DXGI_FORMAT_UNKNOWN;
        srvDesc.ViewDimension = D3D11_SRV_DIMENSION_BUFFER;
        srvDesc.Buffer.NumElements = static_cast<UINT>(desc.size / desc.elementStride);
        device_->CreateShaderResourceView(entry.buffer, &srvDesc, &entry.srv);
    }

    if (hasFlag(desc.usage, BufferUsage::UnorderedAccess) && desc.elementStride > 0) {
        D3D11_UNORDERED_ACCESS_VIEW_DESC uavDesc{};
        uavDesc.Format = DXGI_FORMAT_UNKNOWN;
        uavDesc.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
        uavDesc.Buffer.NumElements = static_cast<UINT>(desc.size / desc.elementStride);
        device_->CreateUnorderedAccessView(entry.buffer, &uavDesc, &entry.uav);
    }

    return static_cast<BufferHandle>(buffers_.Insert(std::move(entry)));
}

void D3D11Device::Destroy(BufferHandle h) {
    if (h == BufferHandle::Invalid)
        return;
    auto* e = buffers_.Get(static_cast<u64>(h));
    if (e)
        e->Release();
    buffers_.Remove(static_cast<u64>(h));
}

void D3D11Device::UpdateBuffer(BufferHandle h, const void* data, usize size) {
    auto* e = buffers_.Get(static_cast<u64>(h));
    if (!e || !e->buffer)
        return;
    D3D11_MAPPED_SUBRESOURCE mapped{};
    HRESULT hr = context_->Map(e->buffer, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped);
    if (SUCCEEDED(hr)) {
        std::memcpy(mapped.pData, data, size);
        context_->Unmap(e->buffer, 0);
    }
}

void* D3D11Device::MapBuffer(BufferHandle h) {
    auto* e = buffers_.Get(static_cast<u64>(h));
    if (!e || !e->buffer)
        return nullptr;
    const D3D11_MAP mode =
        hasFlag(e->desc.usage, BufferUsage::CpuReadable) ? D3D11_MAP_READ : D3D11_MAP_WRITE_DISCARD;
    D3D11_MAPPED_SUBRESOURCE mapped{};
    HRESULT hr = context_->Map(e->buffer, 0, mode, 0, &mapped);
    if (FAILED(hr))
        return nullptr;
    return mapped.pData;
}

void D3D11Device::UnmapBuffer(BufferHandle h) {
    auto* e = buffers_.Get(static_cast<u64>(h));
    if (!e || !e->buffer)
        return;
    context_->Unmap(e->buffer, 0);
}

TextureHandle D3D11Device::CreateTexture(const TextureDesc& desc, const void* initialPixels) {
    const UINT arraySize = desc.isCube ? static_cast<UINT>(desc.arraySize > 0 ? desc.arraySize : 6)
                                       : static_cast<UINT>(desc.arraySize > 0 ? desc.arraySize : 1);
    const UINT mipCount = desc.mipLevels == 0 ? 0u : static_cast<UINT>(desc.mipLevels);

    const bool isDepth = hasFlag(desc.usage, TextureUsage::DepthStencil);
    const bool isSrv = hasFlag(desc.usage, TextureUsage::ShaderResource);

    D3D11_TEXTURE2D_DESC td{};
    td.Width = static_cast<UINT>(desc.width);
    td.Height = static_cast<UINT>(desc.height);
    td.MipLevels = mipCount;
    td.ArraySize = arraySize;

    auto depthTypelessFormat = [](Format f) -> DXGI_FORMAT {
        switch (f) {
        case Format::D24_UNORM_S8_UINT:
            return DXGI_FORMAT_R24G8_TYPELESS;
        case Format::D32_FLOAT_S8_UINT:
            return DXGI_FORMAT_R32G8X24_TYPELESS;
        default:
            return DXGI_FORMAT_R32_TYPELESS; // D32_FLOAT
        }
    };
    td.Format = (isDepth && isSrv) ? depthTypelessFormat(desc.format) : ToDXGI(desc.format);
    td.SampleDesc.Count = 1;
    if (desc.isCube)
        td.MiscFlags |= D3D11_RESOURCE_MISC_TEXTURECUBE;

    if (isSrv)
        td.BindFlags |= D3D11_BIND_SHADER_RESOURCE;
    if (hasFlag(desc.usage, TextureUsage::RenderTarget))
        td.BindFlags |= D3D11_BIND_RENDER_TARGET;
    if (isDepth)
        td.BindFlags |= D3D11_BIND_DEPTH_STENCIL;
    if (hasFlag(desc.usage, TextureUsage::Storage))
        td.BindFlags |= D3D11_BIND_UNORDERED_ACCESS;

    td.Usage = initialPixels ? D3D11_USAGE_IMMUTABLE : D3D11_USAGE_DEFAULT;
    if (hasFlag(desc.usage, TextureUsage::RenderTarget) ||
        hasFlag(desc.usage, TextureUsage::DepthStencil) || hasFlag(desc.usage, TextureUsage::Storage))
        td.Usage = D3D11_USAGE_DEFAULT;

    const UINT fillMips = (mipCount == 0) ? 1u : mipCount;
    std::vector<D3D11_SUBRESOURCE_DATA> initSubres;
    if (initialPixels) {

        const bool isBcn = IsBlockCompressed(desc.format);
        const UINT blockSize = FormatBytesPerBlock(desc.format);
        const UINT blockEdge = isBcn ? 4u : 1u;
        initSubres.resize(static_cast<usize>(arraySize) * fillMips);
        const u8* cursor = static_cast<const u8*>(initialPixels);
        for (UINT slice = 0; slice < arraySize; ++slice) {
            for (UINT mip = 0; mip < fillMips; ++mip) {
                UINT mipW = std::max<UINT>(1, static_cast<UINT>(desc.width) >> mip);
                UINT mipH = std::max<UINT>(1, static_cast<UINT>(desc.height) >> mip);
                UINT blocksW = (mipW + blockEdge - 1) / blockEdge;
                UINT blocksH = (mipH + blockEdge - 1) / blockEdge;
                D3D11_SUBRESOURCE_DATA& s = initSubres[slice * fillMips + mip];
                s.pSysMem = cursor;
                s.SysMemPitch = blocksW * blockSize;
                s.SysMemSlicePitch = 0;
                cursor += static_cast<usize>(s.SysMemPitch) * blocksH;
            }
        }
    }

    TextureEntry entry{};
    entry.desc = desc;
    HRESULT hr =
        device_->CreateTexture2D(&td, initialPixels ? initSubres.data() : nullptr, &entry.tex);
    if (FAILED(hr))
        return TextureHandle::Invalid;

    if (hasFlag(desc.usage, TextureUsage::ShaderResource)) {
        D3D11_SHADER_RESOURCE_VIEW_DESC srvDesc{};
        srvDesc.Format = td.Format;

        if (desc.format == Format::D24_UNORM_S8_UINT)
            srvDesc.Format = DXGI_FORMAT_R24_UNORM_X8_TYPELESS;
        else if (desc.format == Format::D32_FLOAT_S8_UINT)
            srvDesc.Format = DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS;
        else if (desc.format == Format::D32_FLOAT)
            srvDesc.Format = DXGI_FORMAT_R32_FLOAT;

        const UINT srvMips = (mipCount == 0) ? static_cast<UINT>(-1) : mipCount;
        if (desc.isCube) {

            srvDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURECUBEARRAY;
            srvDesc.TextureCubeArray.MipLevels = srvMips;
            srvDesc.TextureCubeArray.NumCubes = std::max<UINT>(1, arraySize / 6);
        } else if (arraySize > 1) {
            srvDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2DARRAY;
            srvDesc.Texture2DArray.MipLevels = srvMips;
            srvDesc.Texture2DArray.ArraySize = arraySize;
        } else {
            srvDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
            srvDesc.Texture2D.MipLevels = srvMips;
        }
        device_->CreateShaderResourceView(entry.tex, &srvDesc, &entry.srv);
    }

    if (hasFlag(desc.usage, TextureUsage::RenderTarget)) {
        device_->CreateRenderTargetView(entry.tex, nullptr, &entry.rtv);
    }

    if (hasFlag(desc.usage, TextureUsage::DepthStencil)) {
        D3D11_DEPTH_STENCIL_VIEW_DESC dsvDesc{};
        dsvDesc.Format = ToDXGI(desc.format);
        if (arraySize > 1) {
            dsvDesc.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2DARRAY;
            dsvDesc.Texture2DArray.ArraySize = arraySize;
        } else {
            dsvDesc.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2D;
        }
        device_->CreateDepthStencilView(entry.tex, &dsvDesc, &entry.dsv);
    }

    if (hasFlag(desc.usage, TextureUsage::Storage))
        device_->CreateUnorderedAccessView(entry.tex, nullptr, &entry.uav);

    return static_cast<TextureHandle>(textures_.Insert(std::move(entry)));
}

ID3D11DepthStencilView* D3D11Device::DepthSliceView(TextureEntry& e, u32 slice) {
    if (!e.tex || !hasFlag(e.desc.usage, TextureUsage::DepthStencil) ||
        slice >= static_cast<u32>(std::max(1, e.desc.arraySize)))
        return nullptr;
    if (e.sliceDsvs.size() <= slice)
        e.sliceDsvs.resize(slice + 1, nullptr);
    if (!e.sliceDsvs[slice]) {
        D3D11_DEPTH_STENCIL_VIEW_DESC dsvDesc{};
        dsvDesc.Format = ToDXGI(e.desc.format);
        dsvDesc.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2DARRAY;
        dsvDesc.Texture2DArray.FirstArraySlice = slice;
        dsvDesc.Texture2DArray.ArraySize = 1;
        device_->CreateDepthStencilView(e.tex, &dsvDesc, &e.sliceDsvs[slice]);
    }
    return e.sliceDsvs[slice];
}

ID3D11RenderTargetView* D3D11Device::SubresourceRtv(TextureEntry& e, u32 mip, u32 slice) {
    if (!e.tex || !hasFlag(e.desc.usage, TextureUsage::RenderTarget))
        return nullptr;
    D3D11_TEXTURE2D_DESC td{};
    e.tex->GetDesc(&td);
    if (mip >= td.MipLevels || slice >= td.ArraySize)
        return nullptr;
    const usize index = static_cast<usize>(slice) * td.MipLevels + mip;
    if (e.subresourceRtvs.size() <= index)
        e.subresourceRtvs.resize(index + 1, nullptr);
    if (!e.subresourceRtvs[index]) {
        D3D11_RENDER_TARGET_VIEW_DESC rtvDesc{};
        rtvDesc.Format = td.Format;
        if (td.ArraySize > 1) {
            rtvDesc.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2DARRAY;
            rtvDesc.Texture2DArray.MipSlice = mip;
            rtvDesc.Texture2DArray.FirstArraySlice = slice;
            rtvDesc.Texture2DArray.ArraySize = 1;
        } else {
            rtvDesc.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2D;
            rtvDesc.Texture2D.MipSlice = mip;
        }
        device_->CreateRenderTargetView(e.tex, &rtvDesc, &e.subresourceRtvs[index]);
    }
    return e.subresourceRtvs[index];
}

ID3D11ShaderResourceView* D3D11Device::MipSrv(TextureEntry& e, u32 mip) {
    if (!e.tex || !e.srv)
        return nullptr;
    D3D11_TEXTURE2D_DESC td{};
    e.tex->GetDesc(&td);
    if (mip >= td.MipLevels)
        return nullptr;
    if (e.mipSrvs.size() <= mip)
        e.mipSrvs.resize(mip + 1, nullptr);
    if (!e.mipSrvs[mip]) {
        // The whole-texture view's format and dimension, one mip deep: a
        // pass rendering another mip keeps this bound (D3D11 nulls an SRV
        // that overlaps a bound RTV).
        D3D11_SHADER_RESOURCE_VIEW_DESC srvDesc{};
        e.srv->GetDesc(&srvDesc);
        switch (srvDesc.ViewDimension) {
        case D3D11_SRV_DIMENSION_TEXTURECUBEARRAY:
            srvDesc.TextureCubeArray.MostDetailedMip = mip;
            srvDesc.TextureCubeArray.MipLevels = 1;
            break;
        case D3D11_SRV_DIMENSION_TEXTURE2DARRAY:
            srvDesc.Texture2DArray.MostDetailedMip = mip;
            srvDesc.Texture2DArray.MipLevels = 1;
            break;
        default:
            srvDesc.Texture2D.MostDetailedMip = mip;
            srvDesc.Texture2D.MipLevels = 1;
            break;
        }
        device_->CreateShaderResourceView(e.tex, &srvDesc, &e.mipSrvs[mip]);
    }
    return e.mipSrvs[mip];
}

void D3D11Device::Destroy(TextureHandle h) {
    if (h == TextureHandle::Invalid)
        return;
    auto* e = textures_.Get(static_cast<u64>(h));
    if (e)
        e->Release();
    textures_.Remove(static_cast<u64>(h));
}

TextureHandle D3D11Device::CreateColorTarget(i32 w, i32 h, Format f) {
    TextureDesc desc{};
    desc.width = w;
    desc.height = h;
    desc.mipLevels = 1;
    desc.format = f;
    desc.usage = TextureUsage::RenderTarget | TextureUsage::ShaderResource;
    return CreateTexture(desc, nullptr);
}

TextureHandle D3D11Device::CreateDepthTarget(i32 w, i32 h, Format f) {
    TextureDesc desc{};
    desc.width = w;
    desc.height = h;
    desc.mipLevels = 1;
    desc.format = (f == Format::D32_FLOAT_S8_UINT || f == Format::D32_FLOAT) ? f
                                                                             : Format::D24_UNORM_S8_UINT;
    // Sampleable: a frame that copies its depth (WoW's) reads it back.
    desc.usage = TextureUsage::DepthStencil | TextureUsage::ShaderResource;
    return CreateTexture(desc, nullptr);
}

ShaderHandle D3D11Device::CreateShader(ShaderStage stage, const void* bytecode, usize size) {
    ShaderEntry entry{};
    entry.stage = stage;
    entry.bytecode.assign(static_cast<const u8*>(bytecode),
                          static_cast<const u8*>(bytecode) + size);
    HRESULT hr = E_FAIL;
    switch (stage) {
    case ShaderStage::Vertex:
        hr = device_->CreateVertexShader(bytecode, size, nullptr, &entry.vs);
        break;
    case ShaderStage::Pixel:
        hr = device_->CreatePixelShader(bytecode, size, nullptr, &entry.ps);
        break;
    case ShaderStage::Compute:
        hr = device_->CreateComputeShader(bytecode, size, nullptr, &entry.cs);
        break;
    }
    if (FAILED(hr)) {
        // Loud on purpose. A rejected blob used to return Invalid silently, and
        // the pipeline built around it still looked valid, so the only symptom
        // was a draw that quietly rendered nothing.
        std::fprintf(stderr, "[d3d11] CreateShader FAILED stage=%d hr=0x%08x size=%zu\n",
                     static_cast<int>(stage), static_cast<unsigned>(hr), size);
        return ShaderHandle::Invalid;
    }
    return static_cast<ShaderHandle>(shaders_.Insert(std::move(entry)));
}

void D3D11Device::Destroy(ShaderHandle h) {
    if (h == ShaderHandle::Invalid)
        return;
    auto* e = shaders_.Get(static_cast<u64>(h));
    if (e)
        e->Release();
    shaders_.Remove(static_cast<u64>(h));
}

PipelineHandle D3D11Device::CreateGraphicsPipeline(const GraphicsPipelineDesc& desc) {
    PipelineEntry entry{};
    entry.isCompute = false;
    entry.topology = ToD3D11(desc.topology);

    auto* vsEntry = shaders_.Get(static_cast<u64>(desc.vs));
    auto* psEntry = shaders_.Get(static_cast<u64>(desc.ps));
    if (!vsEntry || !vsEntry->vs)
        return PipelineHandle::Invalid;
    entry.vs = vsEntry->vs;
    entry.ps = psEntry ? psEntry->ps : nullptr;

    D3D11_BLEND_DESC bd{};
    bd.AlphaToCoverageEnable = desc.blend.alphaToCoverage ? TRUE : FALSE;
    entry.alphaToCoverage = desc.blend.alphaToCoverage;
    const auto fill = [](D3D11_RENDER_TARGET_BLEND_DESC& rt, const BlendDesc& b) {
        rt.BlendEnable = b.enable ? TRUE : FALSE;
        rt.SrcBlend = ToD3D11(b.srcColor);
        rt.DestBlend = ToD3D11(b.dstColor);
        rt.BlendOp = ToD3D11(b.opColor);
        rt.SrcBlendAlpha = ToD3D11(b.srcAlpha);
        rt.DestBlendAlpha = ToD3D11(b.dstAlpha);
        rt.BlendOpAlpha = ToD3D11(b.opAlpha);
        rt.RenderTargetWriteMask = WriteChannels(b);
    };
    fill(bd.RenderTarget[0], desc.blend);
    if (desc.independentBlend) {
        bd.IndependentBlendEnable = TRUE;
        for (u32 i = 0; i < GraphicsPipelineDesc::kMaxExtraColorAttachments; ++i)
            fill(bd.RenderTarget[1 + i], desc.extraBlend[i]);
    }
    device_->CreateBlendState(&bd, &entry.blendState);

    D3D11_DEPTH_STENCIL_DESC dsd{};
    dsd.DepthEnable = desc.depthStencil.depthTest ? TRUE : FALSE;
    dsd.DepthWriteMask =
        desc.depthStencil.depthWrite ? D3D11_DEPTH_WRITE_MASK_ALL : D3D11_DEPTH_WRITE_MASK_ZERO;
    dsd.DepthFunc = ToD3D11(desc.depthStencil.depthCompare);
    dsd.StencilEnable = desc.depthStencil.stencilTest ? TRUE : FALSE;
    dsd.StencilReadMask = desc.depthStencil.stencilReadMask;
    dsd.StencilWriteMask = desc.depthStencil.stencilWriteMask;
    dsd.FrontFace = {ToD3D11(desc.depthStencil.stencilFail),
                     ToD3D11(desc.depthStencil.stencilDepthFail),
                     ToD3D11(desc.depthStencil.stencilPass),
                     ToD3D11(desc.depthStencil.stencilCompare)};
    dsd.BackFace = dsd.FrontFace;
    device_->CreateDepthStencilState(&dsd, &entry.depthState);

    D3D11_RASTERIZER_DESC rd{};
    rd.FillMode = ToD3D11(desc.rasterizer.fill);
    rd.CullMode = ToD3D11(desc.rasterizer.cull);
    rd.FrontCounterClockwise = desc.rasterizer.frontCCW ? TRUE : FALSE;
    rd.ScissorEnable = desc.rasterizer.scissorEnable ? TRUE : FALSE;
    rd.DepthClipEnable = desc.rasterizer.depthClip ? TRUE : FALSE;
    rd.AntialiasedLineEnable = TRUE;
    rd.DepthBias = desc.rasterizer.depthBias;
    rd.SlopeScaledDepthBias = desc.rasterizer.slopeScaledDepthBias;
    rd.DepthBiasClamp = desc.rasterizer.depthBiasClamp;
    device_->CreateRasterizerState(&rd, &entry.rasterState);

    if (!desc.inputLayout.empty() && !vsEntry->bytecode.empty()) {
        std::vector<D3D11_INPUT_ELEMENT_DESC> elems;
        elems.reserve(desc.inputLayout.size());
        for (const auto& ie : desc.inputLayout) {
            D3D11_INPUT_ELEMENT_DESC d{};
            d.SemanticName = ie.semantic;
            d.SemanticIndex = ie.semanticIndex;
            d.Format = ToDXGI(ie.format);
            d.InputSlot = ie.inputSlot;
            d.AlignedByteOffset = ie.offset;
            const bool perInstance =
                ie.inputSlot < kMaxVertexInputSlots && desc.inputSlotPerInstance[ie.inputSlot];
            d.InputSlotClass = perInstance ? D3D11_INPUT_PER_INSTANCE_DATA : D3D11_INPUT_PER_VERTEX_DATA;
            d.InstanceDataStepRate = perInstance ? 1 : 0;
            elems.push_back(d);
        }
        const HRESULT ilHr = device_->CreateInputLayout(
            elems.data(), static_cast<UINT>(elems.size()), vsEntry->bytecode.data(),
            vsEntry->bytecode.size(), &entry.inputLayout);
        if (FAILED(ilHr)) {
            // The HRESULT used to be dropped entirely: a rejected layout left
            // inputLayout null while the pipeline was still handed out as good,
            // so the draw bound no vertex data and produced nothing.
            std::fprintf(stderr,
                         "[d3d11] CreateInputLayout FAILED hr=0x%08x vs_size=%zu elements=%zu\n",
                         static_cast<unsigned>(ilHr), vsEntry->bytecode.size(), elems.size());
        }
    }

    return static_cast<PipelineHandle>(pipelines_.Insert(std::move(entry)));
}

PipelineHandle D3D11Device::CreateComputePipeline(const ComputePipelineDesc& desc) {
    auto* csEntry = shaders_.Get(static_cast<u64>(desc.cs));
    if (!csEntry || !csEntry->cs)
        return PipelineHandle::Invalid;

    PipelineEntry entry{};
    entry.isCompute = true;
    entry.cs = csEntry->cs;
    return static_cast<PipelineHandle>(pipelines_.Insert(std::move(entry)));
}

void D3D11Device::Destroy(PipelineHandle h) {
    if (h == PipelineHandle::Invalid)
        return;
    auto* e = pipelines_.Get(static_cast<u64>(h));
    if (e)
        e->Release();
    pipelines_.Remove(static_cast<u64>(h));
}

SamplerHandle D3D11Device::CreateSampler(const SamplerDesc& desc) {
    D3D11_SAMPLER_DESC sd{};
    sd.Filter = desc.comparison ? ToD3D11FilterComparison(desc.minFilter, desc.magFilter)
                                : ToD3D11Filter(desc.minFilter, desc.magFilter);
    const u32 aniso = desc.maxAnisotropy < 16 ? desc.maxAnisotropy : 16;
    if (aniso > 1 && !desc.comparison)
        sd.Filter = D3D11_FILTER_ANISOTROPIC;
    sd.AddressU = ToD3D11(desc.addressU);
    sd.AddressV = ToD3D11(desc.addressV);
    sd.AddressW = ToD3D11(desc.addressW);
    sd.MaxAnisotropy = aniso > 1 ? aniso : 1;
    sd.MipLODBias = desc.mipLodBias;
    sd.ComparisonFunc = desc.comparison ? ToD3D11(desc.comparisonFunc) : D3D11_COMPARISON_NEVER;
    sd.MaxLOD = D3D11_FLOAT32_MAX;
    if (desc.comparison) {
        sd.BorderColor[0] = 1.0f;
        sd.BorderColor[1] = 1.0f;
        sd.BorderColor[2] = 1.0f;
        sd.BorderColor[3] = 1.0f;
    }

    SamplerEntry entry{};
    HRESULT hr = device_->CreateSamplerState(&sd, &entry.sampler);
    if (FAILED(hr))
        return SamplerHandle::Invalid;
    return static_cast<SamplerHandle>(samplers_.Insert(std::move(entry)));
}

void D3D11Device::Destroy(SamplerHandle h) {
    if (h == SamplerHandle::Invalid)
        return;
    auto* e = samplers_.Get(static_cast<u64>(h));
    if (e)
        e->Release();
    samplers_.Remove(static_cast<u64>(h));
}

SwapChainHandle D3D11Device::CreateSwapChain(void* nativeWindowHandle, i32 width, i32 height,
                                             Format colorFormat) {

    DXGI_FORMAT rtvDxgi = ToDXGI(colorFormat);

    DXGI_FORMAT rtvDxgiLinear = rtvDxgi;
    switch (rtvDxgi) {
    case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:
        rtvDxgiLinear = DXGI_FORMAT_R8G8B8A8_UNORM;
        break;
    case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:
        rtvDxgiLinear = DXGI_FORMAT_B8G8R8A8_UNORM;
        break;
    default:
        break;
    }

    DXGI_SWAP_CHAIN_DESC scd{};
    scd.BufferCount = 1;
    scd.BufferDesc.Width = static_cast<UINT>(width);
    scd.BufferDesc.Height = static_cast<UINT>(height);
    scd.BufferDesc.Format = rtvDxgi;
    scd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    scd.OutputWindow = static_cast<HWND>(nativeWindowHandle);
    scd.SampleDesc.Count = 1;
    scd.Windowed = TRUE;

    SwapChainEntry entry{};
    entry.rtvDxgiFormat = rtvDxgi;
    entry.rtvDxgiFormatLinear = rtvDxgiLinear;
    HRESULT hr = factory_->CreateSwapChain(device_, &scd, &entry.swapChain);
    if (FAILED(hr))
        return SwapChainHandle::Invalid;

    factory_->MakeWindowAssociation(static_cast<HWND>(nativeWindowHandle), DXGI_MWA_NO_ALT_ENTER);

    CreateSwapChainViews(entry);
    return static_cast<SwapChainHandle>(swapChains_.Insert(std::move(entry)));
}

void D3D11Device::CreateSwapChainViews(SwapChainEntry& sc) {
    sc.ReleaseBackBuffer();

    auto dropProxy = [&](u64& h) {
        if (h == 0)
            return;
        if (auto* te = textures_.Get(h)) {
            te->Release();
        }
        textures_.Remove(h);
        h = 0;
    };
    dropProxy(sc.backBufferTexHandle);
    dropProxy(sc.backBufferTexHandleLinear);

    sc.swapChain->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&sc.backBuffer));
    if (sc.backBuffer) {

        sc.backBufferTexHandle =
            static_cast<u64>(RegisterBackBuffer(sc.backBuffer, sc.rtvDxgiFormat));
        sc.backBufferTexHandleLinear =
            static_cast<u64>(RegisterBackBuffer(sc.backBuffer, sc.rtvDxgiFormatLinear));
    }
}

TextureHandle D3D11Device::RegisterBackBuffer(ID3D11Texture2D* bb, DXGI_FORMAT rtvFormat) {
    TextureEntry entry{};
    entry.tex = bb;
    bb->AddRef();

    D3D11_TEXTURE2D_DESC td{};
    bb->GetDesc(&td);
    entry.desc.width = static_cast<i32>(td.Width);
    entry.desc.height = static_cast<i32>(td.Height);
    entry.desc.usage = TextureUsage::RenderTarget;

    D3D11_RENDER_TARGET_VIEW_DESC rtvDesc{};
    rtvDesc.Format = rtvFormat;
    rtvDesc.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2D;
    device_->CreateRenderTargetView(bb, &rtvDesc, &entry.rtv);
    return static_cast<TextureHandle>(textures_.Insert(std::move(entry)));
}

void D3D11Device::ResizeSwapChain(SwapChainHandle h, i32 width, i32 height) {
    auto* sc = swapChains_.Get(static_cast<u64>(h));
    if (!sc || !sc->swapChain)
        return;

    context_->OMSetRenderTargets(0, nullptr, nullptr);

    auto dropProxy = [&](u64& h) {
        if (h == 0)
            return;
        if (auto* te = textures_.Get(h)) {
            // Release(), not just the views: RegisterBackBuffer AddRef'd the
            // back buffer into this proxy, and ResizeBuffers fails with
            // DXGI_ERROR_INVALID_CALL while any reference to it is outstanding.
            te->Release();
        }
        textures_.Remove(h);
        h = 0;
    };
    dropProxy(sc->backBufferTexHandle);
    dropProxy(sc->backBufferTexHandleLinear);
    sc->ReleaseBackBuffer();

    HRESULT hr = sc->swapChain->ResizeBuffers(0, static_cast<UINT>(width),
                                              static_cast<UINT>(height), DXGI_FORMAT_UNKNOWN, 0);
    if (FAILED(hr)) {
        // Silently keeping the old buffers means the window renders at the
        // stale size forever, which is near-impossible to trace back here.
        std::fprintf(stderr, "[d3d11] ResizeBuffers(%dx%d) failed: 0x%08lX\n", width, height,
                     static_cast<unsigned long>(hr));
    }
    CreateSwapChainViews(*sc);
}

void D3D11Device::DestroySwapChain(SwapChainHandle h) {
    if (h == SwapChainHandle::Invalid)
        return;
    auto* sc = swapChains_.Get(static_cast<u64>(h));
    if (sc) {
        auto dropProxy = [&](u64 handle) {
            if (handle == 0)
                return;
            if (auto* te = textures_.Get(handle)) {
                te->Release();
            }
            textures_.Remove(handle);
        };
        dropProxy(sc->backBufferTexHandle);
        dropProxy(sc->backBufferTexHandleLinear);
        sc->Release();
    }
    swapChains_.Remove(static_cast<u64>(h));
}

void D3D11Device::Present(SwapChainHandle h) {
    auto* sc = swapChains_.Get(static_cast<u64>(h));
    if (sc && sc->swapChain)
        sc->occluded = sc->swapChain->Present(1, 0) == DXGI_STATUS_OCCLUDED;
}

bool D3D11Device::IsShown(SwapChainHandle h) {
    auto* sc = swapChains_.Get(static_cast<u64>(h));
    if (!sc || !sc->swapChain || !sc->occluded)
        return true;
    sc->occluded = sc->swapChain->Present(0, DXGI_PRESENT_TEST) == DXGI_STATUS_OCCLUDED;
    return !sc->occluded;
}

void D3D11Device::WaitIdle() {
    // D3D11 has no fences on this path; flush the immediate context, then
    // spin on an event query until the GPU has drained it.
    context_->Flush();
    D3D11_QUERY_DESC qd{};
    qd.Query = D3D11_QUERY_EVENT;
    ID3D11Query* query = nullptr;
    if (FAILED(device_->CreateQuery(&qd, &query)) || !query)
        return;
    context_->End(query);
    BOOL done = FALSE;
    while (context_->GetData(query, &done, sizeof(done), 0) != S_OK) {
        // Offline path (frame-capture export) — a busy spin is acceptable.
    }
    query->Release();
}

// Copy a rendered texture into a staging texture the CPU can map. D3D11 has
// no readback heap: a STAGING texture with CPU read access is the whole
// mechanism, and CopyResource does the transfer.
bool D3D11Device::ReadbackTexture(TextureHandle h, i32 width, i32 height,
                                  std::vector<u8>& outRgba) {
    auto* src = textures_.Get(static_cast<u64>(h));
    if (!src || !src->tex || width <= 0 || height <= 0)
        return false;

    // Take the size and format from the texture itself. The caller's width and
    // height describe the region it expects; a mismatch means the target was
    // resized under it, and cropping silently would hand back a torn image.
    D3D11_TEXTURE2D_DESC sd{};
    src->tex->GetDesc(&sd);
    if (static_cast<i32>(sd.Width) != width || static_cast<i32>(sd.Height) != height)
        return false;

    D3D11_TEXTURE2D_DESC td = sd;
    td.Usage = D3D11_USAGE_STAGING;
    td.BindFlags = 0;
    td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    td.MiscFlags = 0;
    td.MipLevels = 1;
    td.ArraySize = 1;
    // Multisampled sources cannot be copied to a staging texture directly;
    // they would need a resolve first. Nothing here renders the scene to an
    // MSAA target, so refuse rather than pretend.
    if (td.SampleDesc.Count > 1)
        return false;

    ID3D11Texture2D* staging = nullptr;
    if (FAILED(device_->CreateTexture2D(&td, nullptr, &staging)) || !staging)
        return false;

    context_->CopyResource(staging, src->tex);
    // The copy is queued on the immediate context; Map with no DO_NOT_WAIT
    // blocks until it lands, so no explicit fence is needed.
    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (FAILED(context_->Map(staging, 0, D3D11_MAP_READ, 0, &mapped))) {
        staging->Release();
        return false;
    }

    const bool bgra = sd.Format == DXGI_FORMAT_B8G8R8A8_UNORM ||
                      sd.Format == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB;
    constexpr size_t kBpp = 4;
    const size_t rowBytes = static_cast<size_t>(width) * kBpp;
    outRgba.resize(rowBytes * static_cast<size_t>(height));
    const auto* rows = static_cast<const u8*>(mapped.pData);
    for (i32 y = 0; y < height; ++y) {
        const u8* srcRow = rows + static_cast<size_t>(y) * mapped.RowPitch;
        u8* dstRow = outRgba.data() + static_cast<size_t>(y) * rowBytes;
        std::memcpy(dstRow, srcRow, rowBytes);
        if (bgra) {
            // Swap-chain buffers are usually BGRA; the contract is RGBA8, so
            // swizzle in place rather than making every caller ask.
            for (size_t x = 0; x < rowBytes; x += kBpp)
                std::swap(dstRow[x], dstRow[x + 2]);
        }
    }
    context_->Unmap(staging, 0);
    staging->Release();
    return true;
}

TextureHandle D3D11Device::GetSwapChainBackBuffer(SwapChainHandle h) {
    auto* sc = swapChains_.Get(static_cast<u64>(h));
    if (!sc)
        return TextureHandle::Invalid;
    return static_cast<TextureHandle>(sc->backBufferTexHandle);
}

TextureHandle D3D11Device::GetSwapChainBackBufferLinear(SwapChainHandle h) {
    auto* sc = swapChains_.Get(static_cast<u64>(h));
    if (!sc)
        return TextureHandle::Invalid;
    return static_cast<TextureHandle>(sc->backBufferTexHandleLinear);
}

Format D3D11Device::GetSwapChainFormat(SwapChainHandle h) const {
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

IGFXCommandList* D3D11Device::GetImmediateContext() {
    return immediateCtx_.get();
}

bool D3D11Device::SupportsPixelStorage(Format format) const {
    UINT support = 0;
    return SUCCEEDED(device_->CheckFormatSupport(ToDXGI(format), &support)) &&
           (support & D3D11_FORMAT_SUPPORT_TYPED_UNORDERED_ACCESS_VIEW) != 0;
}

Format D3D11Device::PreferredDepthStencilFormat() const {
    auto supported = [this](DXGI_FORMAT fmt) {
        UINT support = 0;
        if (FAILED(device_->CheckFormatSupport(fmt, &support)))
            return false;
        return (support & D3D11_FORMAT_SUPPORT_DEPTH_STENCIL) != 0;
    };
    if (supported(DXGI_FORMAT_D24_UNORM_S8_UINT))
        return Format::D24_UNORM_S8_UINT;
    if (supported(DXGI_FORMAT_D32_FLOAT_S8X24_UINT))
        return Format::D32_FLOAT_S8_UINT;
    return Format::D32_FLOAT_S8_UINT; // last-resort guess
}

} // namespace whiteout::flakes::gfx::d3d11
