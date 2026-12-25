#pragma once

// D4RetailPrograms — our own exact Diablo IV programs, compiled for this engine
// (D4_EXACT_SHADERS_PLAN.md P18).
//
// externals/Wc3Shaders reproduces the game's G-buffer programs as slots of its
// d4_shaders module, and the module's engine target (D4_TARGET_FLAKES) compiles
// them against route A's vertex record, the engine's bindings and three packed
// constant buffers — what each program computes left bit-identical. A material
// whose two game programs the bundles carry draws through them on any backend;
// on D3D12 route B can run the game's own instead.
//
// A slot is found BY PROGRAM: the FNV-1a 64 of the game program's DXIL (the
// census's id, D4ProgramId in d4_game_programs.h), through d4_retail_slots.inc,
// which scripts/gen-d4-retail-slots.py writes from the bundles' manifest.
//
// The frame's programs (P21) are slots too: the lights, the split sum and the
// display map, with the CLUT's compute program built as a pixel program drawn
// a slice at a time (`d4/frame_cs`).

#include "gfx/gfx.h"
#include "renderer/profiles/diablo4/d4_game_constants.h"
#include "whiteout/flakes/types.h"

#include <array>
#include <functional>
#include <span>
#include <utility>
#include <vector>

namespace whiteout::flakes::renderer::bls {
struct BlsShader;
class BlsShaderCache;
} // namespace whiteout::flakes::renderer::bls

namespace whiteout::flakes::renderer::profiles::diablo4 {

struct D4GameLightPrograms;

struct D4RetailBundle {
    const char* name; ///< BlsShaderCache::Acquire's name: `d4/<domain>`.
    bool vertex;
};
struct D4RetailSlot {
    u8 bundle;
    u16 slot;
    u8 flags;     ///< kD4Retail* below.
    u64 textures; ///< Bit per game texture register the program reads.
    u16 samplers; ///< Bit per sampler register.
    u8 backends;  ///< kD4RetailBackend* below.
};
struct D4RetailProgram {
    u64 program;
    u16 slot; ///< Into the slot table.
};
enum : u8 {
    kD4RetailReadsBones = 0x1,
    /// Reads the instance's rows (gInstance), which a viewer draw leaves 0.
    kD4RetailReadsInstance = 0x2,
    /// Reads the mesh's uv2 and uv3 (TEXCOORD2, 3) from a stream of their own: vat_rigid, the multipivot flutter.
    kD4RetailReadsMeshUvs = 0x4,
    /// SpeedTree: reads the game's packed streams (D4GameSkin::tree) and the instance's rows 8-12.
    kD4RetailReadsTree = 0x8,
    /// Either stage: needs more than WebGPU's guaranteed 16 inter-stage variables,
    /// up to kD4RetailWideLocations.
    kD4RetailWideInterStage = 0x10,
    /// Reads a record the CPU builds as the game does (a particle's, a trail's),
    /// element n at location n, in place of route A's.
    kD4RetailGameStreams = 0x20,
    /// Reads the light list (CBLights): the lit particle's vertex stage, the lit trail's pixel stage.
    kD4RetailReadsLights = 0x40,
};
/// The texture registers a slot may read: t0..t47, as the forward programs do.
inline constexpr u32 kD4RetailTextureRegisters = 48;
/// The sampler registers: s0..s15, of which the lit trails' pixel stage binds nine.
inline constexpr u32 kD4RetailSamplerRegisters = 16;
enum : u8 {
    kD4RetailBackendD3D12 = 0x2,
    kD4RetailBackendVulkan = 0x4,
    kD4RetailBackendWebGPU = 0x8,
    kD4RetailBackendMetal = 0x10,
};

/// @brief Why a material does not draw through the module.
enum class D4RetailMiss : u8 {
    None,
    Unavailable, ///< The bundles are not staged for this backend.
    PsProgram,   ///< The pixel program is not ported.
    VsProgram,
    Backend,     ///< Ported, but not built for this backend.
    Shader,      ///< The slot's shader failed to create.
};
const char* D4RetailMissName(D4RetailMiss miss);

/// Whether the module's build of @p vsProgram reads the mesh's uv2 and uv3
/// (kD4RetailReadsMeshUvs), which the adapter then decodes; no device needed.
bool D4RetailReadsMeshUvs(u64 vsProgram);
/// The same for SpeedTree's packed streams (kD4RetailReadsTree).
bool D4RetailReadsTree(u64 vsProgram);

/// Whether the module has both programs, on some backend: a pass that nothing
/// else draws is left out by the adapter when it has not.
bool D4RetailCarries(u64 vsProgram, u64 psProgram);

/// The engine target's constant buffers (d4_shaders types/cbuffers.slang), in
/// 16-byte rows: b0 the frame's, b1 the draw's, b2 the pose's.
inline constexpr u32 kD4CbWind8Rows = 27, kD4CbWind9Rows = 25, kD4InstanceRows = 18, kD4DecalRows = 20;
struct D4ModuleDrawCb {
    D4CbCommon common;
    D4CbAppearance appearance;
    D4CbActor actor;
    D4CbOther other;
    D4CbMatTex matTex;
    std::array<Vector4f, kD4CbWind8Rows> wind8;
    std::array<Vector4f, kD4CbWind9Rows> wind9;
    /// TEXCOORDn of the instance stream at row n.
    std::array<Vector4f, kD4InstanceRows> instance;
};
static_assert(sizeof(D4ModuleDrawCb) == 531 * 16, "D4DrawCB is 531 rows");
struct D4ModulePoseCb {
    std::array<Vector4f, kD4CbBonesRows> bones;
    std::array<Vector4f, kD4CbBonesRows> temporalBones;
};

class D4RetailPrograms {
public:
    D4RetailPrograms(std::function<gfx::IGFXDevice*()> device, std::function<bls::BlsShaderCache*()> cache)
        : device_(std::move(device)), cache_(std::move(cache)) {}
    ~D4RetailPrograms();
    D4RetailPrograms(const D4RetailPrograms&) = delete;
    D4RetailPrograms& operator=(const D4RetailPrograms&) = delete;

    /// @brief Whether this backend's bundles are staged (loads them once).
    bool Available();
    /// @brief Whether every frame slot is built for this backend and the device
    ///        can run them (all but WebGPU's): the module can light and tone map
    ///        what it drew.
    bool FrameAvailable();
    /// @brief Release the bundles while the device is alive.
    void ReleaseGpu();

    struct Pair {
        const D4RetailSlot* vs = nullptr;
        const D4RetailSlot* ps = nullptr;
        gfx::ShaderHandle vsShader = gfx::ShaderHandle::Invalid;
        gfx::ShaderHandle psShader = gfx::ShaderHandle::Invalid;
        u16 vsIndex = 0, psIndex = 0;
    };
    /// @brief The slots of a material's two game programs.
    D4RetailMiss Find(u64 vsProgram, u64 psProgram, Pair& out);

private:
    u8 BackendBit() const;
    gfx::ShaderHandle Shader(u16 index);

    std::function<gfx::IGFXDevice*()> device_;
    std::function<bls::BlsShaderCache*()> cache_;
    bool loadTried_ = false;
    bool available_ = false;
    std::vector<bls::BlsShader*> bundles_;
};

/// @brief The engine's sampler @p engineId (D4EngineSamplerOf) as the device
///        makes it, an anisotropic one at @p anisotropy. The device has no
///        point-mip filter: those samplers filter their mips linearly.
gfx::SamplerDesc D4SamplerDesc(i32 engineId, u32 anisotropy = 1);

/// One of Flakes' own helper programs, a blob per API (compiled_shaders.h):
/// WDX_D4_FLAKES_BLOBS(D4GameScreenVS).
struct D4FlakesBlobs {
    std::span<const u8> dxbc, spirv, wgsl, metal;
};
#define WDX_D4_FLAKES_BLOBS(name)                                                                      ::whiteout::flakes::renderer::profiles::diablo4::D4FlakesBlobs {                                       {k##name, sizeof(k##name)}, {k##name##Spv, sizeof(k##name##Spv)},                                      {k##name##Wgsl, sizeof(k##name##Wgsl)}, {k##name##Mtl, sizeof(k##name##Mtl)}               }
/// @brief The device's API's blob of @p blobs as a shader; Invalid where it has none.
gfx::ShaderHandle D4CreateFlakesShader(gfx::IGFXDevice& dev, gfx::ShaderStage stage, const D4FlakesBlobs& blobs);

/// @brief @p programs' blue noise as a texture; Invalid where they have none.
gfx::TextureHandle D4MakeBlueNoise(gfx::IGFXDevice& dev, const D4GameLightPrograms& programs);

} // namespace whiteout::flakes::renderer::profiles::diablo4
