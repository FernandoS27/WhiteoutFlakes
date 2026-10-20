#pragma once

// The reconstructed retail programs, compiled for this engine.
//
// externals/Wc3Shaders reproduces every retail D3D program as a slot of one of
// eight bundles (d3_shaders), and its engine target (D3_TARGET_FLAKES) compiles
// them against our own vertex record, bindings and a 256-bone palette — the
// maths left bit-identical. A pass whose two programs the bundles carry draws
// through them; everything else falls back to D3StandardShading's own shader.
//
// Which slot a pass runs is decided by HASH, the retail program's own name
// (io::D3ProgramKeyFor), through d3_retail_slots.inc, which
// scripts/gen-d3-retail-slots.py writes from the bundles' manifest.

#include "gfx/gfx.h"
#include "io/d3/d3_program_key.h"
#include "whiteout/flakes/types.h"

#include <whiteout/vector_types.h>

#include <span>
#include <string>

namespace whiteout::flakes::renderer {
class RenderService;
}
namespace whiteout::flakes::renderer::bls {
struct BlsShader;
}

namespace whiteout::flakes::renderer::profiles::diablo3 {

struct D3RetailBundle {
    const char* name; ///< BlsShaderCache::Acquire's name: `d3/<bundle>`.
    bool vertex;
};

struct D3RetailSlot {
    u8 bundle;
    u16 slot;
    u8 flags; ///< kD3Retail* below.
    u32 textures;     ///< Bit per retail texture register the program declares.
    u32 cubeTextures; ///< ...of which these are cubes (bind a cube-array view).
    u32 samplers;     ///< Bit per sampler register.
    u8 backends;      ///< kD3RetailBackend* below.
};

struct D3RetailHash {
    u32 hash;
    u16 slot; ///< Index into the slot table.
};

enum : u8 {
    kD3RetailStreamMask = 0x3,
    kD3RetailStreamMesh = 1,
    kD3RetailStreamParticle = 2,
    kD3RetailReadsBones = 0x4,
    /// A comparison sampler or a texture kind a viewer never binds (shadow
    /// maps, multisampled targets): such a program is not run here.
    kD3RetailComparison = 0x8,
    kD3RetailOddTexture = 0x10,
};

enum : u8 {
    kD3RetailBackendD3D11 = 0x1,
    kD3RetailBackendD3D12 = 0x2,
    kD3RetailBackendVulkan = 0x4,
    kD3RetailBackendWebGPU = 0x8,
    kD3RetailBackendMetal = 0x10,
};

/// @brief Why a pass does not run its retail programs.
enum class D3RetailMiss : u8 {
    None,
    NoPass,      ///< No RenderPass resolved: the material flags draw it.
    Unavailable, ///< The bundles are not staged for this backend.
    PsHash,      ///< The pixel program is not in the bundles (not yet ported).
    VsHash,
    Backend,     ///< Ported, but not compiled for this backend.
    Texture,     ///< Reads a comparison sampler or a texture kind a viewer lacks.
    Stream,      ///< Its vertex program reads a stream other than the mesh's.
    Shader,      ///< The slot's shader failed to create.
    Bones,       ///< A rigid program over a skinned geoset.
    Pso,
    MainPass,    ///< A depth pass whose main pass falls back: it must too.
};
const char* D3RetailMissName(D3RetailMiss miss);

/// @brief CBMain, byte for byte (d3_shaders types/cbuffers.slang): 2,384 bytes,
///        matrices `row_major` and so uploaded as this renderer stores them.
struct D3CBMain {
    Vector4f Constant0, Constant1;
    Matrix44f matWorld, matView, matWorldView, matWorldViewProj;
    Vector4f fogParams;
    Matrix44f matTex[12];
    Vector4f viewport, windowResolution, waveParams, edgealphaParams, wpPlayer, wvScreenZAxis,
        wpViewPos, Time, MeshLighting, Factor, ShadowColor, SpecularPower, colLight, Weights1,
        Weights2, Weights3, Weights4, WaveConstants, fogColor, diffuseOverlay, appearanceFX,
        depthOfFieldParams, cameraParams, depthReconstruction, edgeFilter, blurConstants,
        waterTextureConstants, hitFlashColorAdd, hitFlashColorMul, tintRampUV, heroTintColorB,
        weatherIntensity, numBatches, randFloat, bUseDyeType, deformationScale,
        colorCorrectionBlend, targetDimensions, normalMapScale, bannerTintRampUV,
        bannerPatternTint, bannerSigilTint, bannerPatternDuotoneTint, dbgReg0, lightMapVScale,
        vecFixedPointPosScale, vecFixedPointPosOffset;
    Matrix44f matWorldIrrad;
    Vector4f alphaTestRef, qCameraBillboard, billboardParams;
    Matrix44f matProjection;
    Vector4f vecClipPlane[6];
    Vector4f vecReflectionPlane[2];
    Matrix44f matEffect1, matEffect2, matSSAOViewProj, matColorTransform;
};
static_assert(sizeof(D3CBMain) == 2384, "CBMain is 2,384 bytes");

/// @brief A pass's `dwConstantColor` as `Render_BindShaderPass` unpacks it
///        (W:0x56D1CE): its bytes in memory order over 255.
inline Vector4f D3UnpackConstantColor(u32 cc) {
    return {static_cast<f32>(cc & 0xFF) / 255.0f, static_cast<f32>((cc >> 8) & 0xFF) / 255.0f,
            static_cast<f32>((cc >> 16) & 0xFF) / 255.0f, static_cast<f32>(cc >> 24) / 255.0f};
}

/// @brief The neutral CBMain a viewer draws with: no level, no player, no
///        fog, no weather (D3_RENDER_AUDIT/constants.md C10). Per-draw values
///        go on top.
void D3FillNeutralMain(D3CBMain& out);

class D3RetailPrograms {
public:
    explicit D3RetailPrograms(RenderService& rs) : rs_(rs) {}
    ~D3RetailPrograms();

    D3RetailPrograms(const D3RetailPrograms&) = delete;
    D3RetailPrograms& operator=(const D3RetailPrograms&) = delete;

    /// @brief Release the bundles and the constant buffers while the device is
    ///        alive.
    void ReleaseGpu();

    struct Pair {
        const D3RetailSlot* vs = nullptr;
        const D3RetailSlot* ps = nullptr;
        u32 vsIndex = 0; ///< Slot table indices, for a PSO key.
        u32 psIndex = 0;
    };
    /// @brief Both programs of @p key, when this backend's bundles carry them
    ///        and the vertex program reads @p stream (kD3RetailStream*).
    D3RetailMiss Find(const io::D3ProgramKey& key, Pair& out, u8 stream = kD3RetailStreamMesh);

    /// @brief The shader of slot @p index, or Invalid.
    gfx::ShaderHandle Shader(u32 index);
    /// @brief `d3/<bundle>#<slot>` for slot table index @p index.
    static std::string SlotName(u32 index);

    /// @brief CBMain and CBLights, one ring each.
    gfx::BufferHandle MainCb() const {
        return mainCb_;
    }
    gfx::BufferHandle LightsCb() const {
        return lightsCb_;
    }

    static std::span<const D3RetailSlot> Slots();

private:
    bool EnsureLoaded();
    u8 BackendBit() const;

    RenderService& rs_;
    bool loadTried_ = false;
    bool available_ = false;
    bls::BlsShader* bundles_[8] = {};
    gfx::BufferHandle mainCb_ = gfx::BufferHandle::Invalid;
    gfx::BufferHandle lightsCb_ = gfx::BufferHandle::Invalid;
};

} // namespace whiteout::flakes::renderer::profiles::diablo3
