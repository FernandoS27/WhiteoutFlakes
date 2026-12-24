#include "gfx/gfx.h"

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include "gfx/d3d11/d3d11_device.h"
#include "gfx/d3d12/d3d12_device.h"
#endif

#if WDX_HAS_VULKAN
#include "gfx/vulkan/vulkan_device.h"
#endif

#if WDX_HAS_WEBGPU
#include "gfx/webgpu/webgpu_device.h"
#endif

#if WDX_HAS_METAL
#include "gfx/metal/metal_device.h"
#endif

#include <cstdio>
#include <filesystem>
#include <stdexcept>
#include <string>

namespace whiteout::flakes::gfx {

namespace {
// Host-provided path the Vulkan backend uses for its VkPipelineCache.
// Stored module-scope rather than passed through CreateDevice so the
// d3d11 / d3d12 paths (which don't use it) stay unchanged. The Vulkan
// device reads it in Init via GetPipelineCachePath().
std::filesystem::path g_pipelineCachePath;

// Host-selected preferred device name (matched verbatim against the
// strings returned by EnumerateDevices). Empty = "best by VRAM / type"
// — the default each backend used before this knob existed.
std::string g_preferredDevice;
} // namespace

void SetPipelineCachePath(const char* utf8Path) {
    if (!utf8Path || !*utf8Path) {
        g_pipelineCachePath.clear();
        return;
    }
    g_pipelineCachePath = std::filesystem::path(reinterpret_cast<const char8_t*>(utf8Path));
}

const std::filesystem::path& GetPipelineCachePath() {
    return g_pipelineCachePath;
}

void SetPreferredDevice(const char* utf8Name) {
    g_preferredDevice = (utf8Name && *utf8Name) ? utf8Name : std::string{};
}

const std::string& GetPreferredDevice() {
    return g_preferredDevice;
}

namespace {
std::string g_webgpuBackend;
} // namespace

void SetWebGPUBackend(const char* utf8Name) {
    g_webgpuBackend = (utf8Name && *utf8Name) ? utf8Name : std::string{};
}

const std::string& GetWebGPUBackend() {
    return g_webgpuBackend;
}

namespace {

#if defined(_WIN32)
// A system library, kept loaded: the delay-load helper then finds it by name.
HMODULE SystemLibrary(const wchar_t* name) {
    return ::LoadLibraryExW(name, nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
}

bool D3D12Available() {
    const HMODULE dll = SystemLibrary(L"d3d12.dll");
    if (!dll) {
        std::fprintf(stderr, "[gfx] D3D12: this Windows has no d3d12.dll\n");
        return false;
    }
    // The three this library imports.
    for (const char* name :
         {"D3D12CreateDevice", "D3D12GetDebugInterface", "D3D12SerializeRootSignature"}) {
        if (!::GetProcAddress(dll, name)) {
            std::fprintf(stderr, "[gfx] D3D12: d3d12.dll has no %s\n", name);
            return false;
        }
    }
    return true;
}

#if WDX_HAS_VULKAN
bool VulkanAvailable() {
    const HMODULE dll = SystemLibrary(L"vulkan-1.dll");
    if (!dll) {
        std::fprintf(stderr, "[gfx] Vulkan: no vulkan-1.dll, so no Vulkan driver\n");
        return false;
    }
    // A loader exports every core function up to its own version, so the version
    // answers for the functions. 1.0's has no such call.
    using EnumerateVersion = i32(WINAPI*)(u32*);
    const auto versionOf =
        reinterpret_cast<EnumerateVersion>(::GetProcAddress(dll, "vkEnumerateInstanceVersion"));
    u32 version = 0;
    if (!versionOf || versionOf(&version) != 0)
        version = 0;
    const u32 major = (version >> 22) & 0x7F;
    const u32 minor = (version >> 12) & 0x3FF;
    if (major < 1 || (major == 1 && minor < 3)) {
        std::fprintf(stderr, "[gfx] Vulkan: vulkan-1.dll is %u.%u, 1.3 is needed\n",
                     major ? major : 1, minor);
        return false;
    }
    return true;
}
#endif
#endif

} // namespace

bool BackendAvailable(GfxApi api) {
    // Asked again for each device and each device list; the answer does not
    // change while the program runs.
    switch (api) {
    case GfxApi::D3D11:
#if defined(_WIN32)
        return true;
#else
        return false;
#endif
    case GfxApi::D3D12: {
#if defined(_WIN32)
        static const bool available = D3D12Available();
        return available;
#else
        return false;
#endif
    }
    case GfxApi::Vulkan: {
#if WDX_HAS_VULKAN && defined(_WIN32)
        static const bool available = VulkanAvailable();
        return available;
#elif WDX_HAS_VULKAN
        return true; // linked, so it is there or the program did not start
#else
        return false;
#endif
    }
    case GfxApi::WebGPU:
#if WDX_HAS_WEBGPU
        return true;
#else
        return false;
#endif
    case GfxApi::Metal:
#if WDX_HAS_METAL
        return true;
#else
        return false;
#endif
    }
    return false;
}

std::unique_ptr<IGFXDevice> CreateDevice(GfxApi api, bool enableValidation, bool software) {
    if (software && api != GfxApi::D3D11)
        return nullptr;
    // A backend this build leaves out goes on to its case, which says so.
    if ((api == GfxApi::D3D12 || api == GfxApi::Vulkan) && !BackendAvailable(api))
        return nullptr;
    switch (api) {
    case GfxApi::D3D11: {
#if defined(_WIN32)
        auto device = std::make_unique<d3d11::D3D11Device>();
        if (!device->Init(enableValidation, software))
            return nullptr;
        return device;
#else
        (void)enableValidation;
        return nullptr;
#endif
    }
    case GfxApi::D3D12: {
#if defined(_WIN32)
        auto device = std::make_unique<d3d12::D3D12Device>();
        if (!device->Init(enableValidation))
            return nullptr;
        return device;
#else
        (void)enableValidation;
        return nullptr;
#endif
    }
    case GfxApi::Vulkan: {
#if WDX_HAS_VULKAN
        auto device = std::make_unique<vulkan::VulkanDevice>();
        if (!device->Init(enableValidation))
            return nullptr;
        return device;
#else
        (void)enableValidation;
        return nullptr;
#endif
    }
    case GfxApi::WebGPU: {
#if WDX_HAS_WEBGPU
        std::fprintf(stderr, "[gfx] CreateDevice(WebGPU): backend compiled in, calling Init\n");
        auto device = std::make_unique<webgpu::WebGPUDevice>();
        if (!device->Init(enableValidation)) {
            std::fprintf(stderr, "[gfx] CreateDevice(WebGPU): Init returned false\n");
            return nullptr;
        }
        return device;
#else
        (void)enableValidation;
        std::fprintf(stderr, "[gfx] CreateDevice(WebGPU): backend NOT compiled in "
                             "(rebuild with -DWDX_ENABLE_WEBGPU=ON)\n");
        return nullptr;
#endif
    }
    case GfxApi::Metal: {
#if WDX_HAS_METAL
        auto device = std::make_unique<metal::MetalDevice>();
        if (!device->Init(enableValidation)) {
            std::fprintf(stderr, "[gfx] CreateDevice(Metal): Init returned false\n");
            return nullptr;
        }
        return device;
#else
        (void)enableValidation;
        std::fprintf(stderr, "[gfx] CreateDevice(Metal): backend NOT compiled in "
                             "(rebuild with -DWDX_ENABLE_METAL=ON on macOS)\n");
        return nullptr;
#endif
    }
    }
    return nullptr;
}

std::vector<std::string> EnumerateDevices(GfxApi api) {
    if (!BackendAvailable(api))
        return {};
    switch (api) {
    case GfxApi::D3D11:
#if defined(_WIN32)
        return d3d11::EnumerateAdapterNames();
#else
        return {};
#endif
    case GfxApi::D3D12:
#if defined(_WIN32)
        return d3d12::EnumerateAdapterNames();
#else
        return {};
#endif
    case GfxApi::Vulkan:
#if WDX_HAS_VULKAN
        return vulkan::EnumerateAdapterNames();
#else
        return {};
#endif
    case GfxApi::WebGPU:
#if WDX_HAS_WEBGPU
        return webgpu::EnumerateAdapterNames();
#else
        return {};
#endif
    case GfxApi::Metal:
#if WDX_HAS_METAL
        return metal::EnumerateAdapterNames();
#else
        return {};
#endif
    }
    return {};
}

} // namespace whiteout::flakes::gfx
