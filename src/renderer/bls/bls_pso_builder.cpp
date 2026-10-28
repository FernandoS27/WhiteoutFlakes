#include "bls_pso_builder.h"

#include "bls_pso_trace.h"

#include <array>
#include <cstddef>
#include <cstdio>

namespace whiteout::flakes::renderer::bls {

namespace {

constexpr gfx::InputElement kMeshSD[] = {
    {"ATTR", 0, gfx::Format::R32G32B32_FLOAT, 0, 0},
    {"ATTR", 1, gfx::Format::R32G32B32_FLOAT, 12, 0},
    {"ATTR", 3, gfx::Format::R32G32_FLOAT, 24, 0},
};

constexpr gfx::InputElement kMeshSDTc2[] = {
    {"ATTR", 0, gfx::Format::R32G32B32_FLOAT, 0, 0},
    {"ATTR", 1, gfx::Format::R32G32B32_FLOAT, 12, 0},
    {"ATTR", 3, gfx::Format::R32G32_FLOAT, 24, 0},
    {"ATTR", 4, gfx::Format::R32G32_FLOAT, 32, 0},
};

// Skinning streams carry weights at offset 0 and bone indices at offset 4.
// 3.0.0 swapped the semantics: indices are ATTR5 (uint), weights ATTR6 (float).
constexpr gfx::InputElement kMeshSDSkinned[] = {
    {"ATTR", 0, gfx::Format::R32G32B32_FLOAT, 0, 0},
    {"ATTR", 1, gfx::Format::R32G32B32_FLOAT, 12, 0},
    {"ATTR", 3, gfx::Format::R32G32_FLOAT, 24, 0},
    {"ATTR", 6, gfx::Format::R8G8B8A8_UNORM, 0, 1},
    {"ATTR", 5, gfx::Format::R8G8B8A8_UINT, 4, 1},
};

constexpr gfx::InputElement kParticleSD[] = {
    {"ATTR", 0, gfx::Format::R32G32B32_FLOAT, 0, 0},
    {"ATTR", 1, gfx::Format::R32G32B32_FLOAT, 12, 0},
    {"ATTR", 2, gfx::Format::R32G32B32A32_FLOAT, 24, 0},
    {"ATTR", 3, gfx::Format::R32G32_FLOAT, 40, 0},
};

constexpr gfx::InputElement kParticleSDSkinned[] = {
    {"ATTR", 0, gfx::Format::R32G32B32_FLOAT, 0, 0},
    {"ATTR", 1, gfx::Format::R32G32B32_FLOAT, 12, 0},
    {"ATTR", 2, gfx::Format::R32G32B32A32_FLOAT, 24, 0},
    {"ATTR", 3, gfx::Format::R32G32_FLOAT, 40, 0},
    {"ATTR", 6, gfx::Format::R8G8B8A8_UNORM, 0, 1},
    {"ATTR", 5, gfx::Format::R8G8B8A8_UINT, 4, 1},
};

constexpr gfx::InputElement kMeshHDTangent[] = {
    {"ATTR", 0, gfx::Format::R32G32B32_FLOAT, 0, 0},
    {"ATTR", 1, gfx::Format::R32G32B32_FLOAT, 12, 0},
    {"ATTR", 2, gfx::Format::R32G32B32A32_FLOAT, 24, 0},
    {"ATTR", 3, gfx::Format::R32G32_FLOAT, 40, 0},
    {"ATTR", 7, gfx::Format::R32G32B32A32_FLOAT, 0, 1},
};

constexpr gfx::InputElement kMeshHDSkinned[] = {
    {"ATTR", 0, gfx::Format::R32G32B32_FLOAT, 0, 0},
    {"ATTR", 1, gfx::Format::R32G32B32_FLOAT, 12, 0},
    {"ATTR", 2, gfx::Format::R32G32B32A32_FLOAT, 24, 0},
    {"ATTR", 3, gfx::Format::R32G32_FLOAT, 40, 0},
    {"ATTR", 7, gfx::Format::R32G32B32A32_FLOAT, 0, 1},
    {"ATTR", 6, gfx::Format::R8G8B8A8_UNORM, 0, 2},
    {"ATTR", 5, gfx::Format::R8G8B8A8_UINT, 4, 2},
};

constexpr gfx::InputElement kMeshHDSkinnedNoTangent[] = {
    {"ATTR", 0, gfx::Format::R32G32B32_FLOAT, 0, 0},
    {"ATTR", 1, gfx::Format::R32G32B32_FLOAT, 12, 0},
    {"ATTR", 2, gfx::Format::R32G32B32A32_FLOAT, 24, 0},
    {"ATTR", 3, gfx::Format::R32G32_FLOAT, 40, 0},
    {"ATTR", 6, gfx::Format::R8G8B8A8_UNORM, 0, 1},
    {"ATTR", 5, gfx::Format::R8G8B8A8_UINT, 4, 1},
};

// CornEffects (BasicUV-mode subset). Matches the corn fx VS HAS_VC=1 /
// HAS_NT=0 / HAS_RANDOM=0 permute — slot 0 only, 64 B / vertex,
// trivially memcpy-able. See CornEffectsVertex in corn_effects_vertex.h.
// Superset of every popcorn VS perm we select. The popcorn shader trims its
// input signature per perm, and providing more elements than the signature
// declares is legal on every backend — so one layout serves BasicUV, atlas and
// random-bearing perms alike. Offsets match CornEffectsVertex.
constexpr gfx::InputElement kCornFx[] = {
    {"ATTR", 0, gfx::Format::R32G32B32_FLOAT, 0, 0},     // position
    {"ATTR", 2, gfx::Format::R32G32B32A32_FLOAT, 16, 0}, // color (vc)
    {"ATTR", 3, gfx::Format::R32G32_FLOAT, 32, 0},       // uv0 / atlas frame A
    {"ATTR", 6, gfx::Format::R32_FLOAT, 40, 0},          // per-particle random
    {"ATTR", 8, gfx::Format::R32G32B32A32_FLOAT, 48, 0}, // pivot (particle origin)
    {"ATTR", 4, gfx::Format::R32G32B32A32_FLOAT, 64, 0}, // atlas frame B UV in .xy
    {"ATTR", 5, gfx::Format::R32G32B32A32_FLOAT, 80, 0}, // atlas blend cursor in .x
    {"ATTR", 1, gfx::Format::R32G32B32_FLOAT, 96, 0},    // normal (lit perms)
    {"ATTR", 7, gfx::Format::R32G32B32A32_FLOAT, 112, 0}, // tangent (lit perms)
};

// ---- D3D12 (DXIL) full-signature layouts ----
// The DXIL geoset shaders keep slangc's full, self-consistent ATTR0..7 input
// signature: the bundle build no longer trims it (trimming a signed DXIL
// container corrupted PSV0/HASH — see externals/Wc3Shaders/build_bls.py). D3D12
// requires the input layout to provide every element the signature declares, so
// the d3d12 path must declare all eight attributes. Attributes a given vertex
// buffer doesn't actually carry are aliased onto slot 0 / offset 0; the shader
// never reads them (vertex-format / skinning specialization gates them out), so
// the fetched bytes are inert. Formats match the real skinned/HD layouts so the
// component types line up with the HLSL declarations.
//
// Other backends keep the reduced layouts above: D3D11/DXBC is trimmed to the
// shipped game signature (and a d3d12→dx_5_0 fallback must match the game too),
// while Vulkan/Metal/WebGPU tolerate a shader declaring more inputs than the
// layout binds.
constexpr gfx::InputElement kMeshSDFull[] = {
    {"ATTR", 0, gfx::Format::R32G32B32_FLOAT, 0, 0},
    {"ATTR", 1, gfx::Format::R32G32B32_FLOAT, 12, 0},
    {"ATTR", 3, gfx::Format::R32G32_FLOAT, 24, 0},
    {"ATTR", 2, gfx::Format::R32G32B32A32_FLOAT, 0, 0}, // aliased
    {"ATTR", 4, gfx::Format::R32G32_FLOAT, 0, 0},       // aliased
    {"ATTR", 6, gfx::Format::R8G8B8A8_UNORM, 0, 0},     // aliased
    {"ATTR", 5, gfx::Format::R8G8B8A8_UINT, 0, 0},      // aliased
    {"ATTR", 7, gfx::Format::R32G32B32A32_FLOAT, 0, 0}, // aliased
};

constexpr gfx::InputElement kMeshSDTc2Full[] = {
    {"ATTR", 0, gfx::Format::R32G32B32_FLOAT, 0, 0},
    {"ATTR", 1, gfx::Format::R32G32B32_FLOAT, 12, 0},
    {"ATTR", 3, gfx::Format::R32G32_FLOAT, 24, 0},
    {"ATTR", 4, gfx::Format::R32G32_FLOAT, 32, 0},
    {"ATTR", 2, gfx::Format::R32G32B32A32_FLOAT, 0, 0}, // aliased
    {"ATTR", 6, gfx::Format::R8G8B8A8_UNORM, 0, 0},     // aliased
    {"ATTR", 5, gfx::Format::R8G8B8A8_UINT, 0, 0},      // aliased
    {"ATTR", 7, gfx::Format::R32G32B32A32_FLOAT, 0, 0}, // aliased
};

constexpr gfx::InputElement kMeshSDSkinnedFull[] = {
    {"ATTR", 0, gfx::Format::R32G32B32_FLOAT, 0, 0},
    {"ATTR", 1, gfx::Format::R32G32B32_FLOAT, 12, 0},
    {"ATTR", 3, gfx::Format::R32G32_FLOAT, 24, 0},
    {"ATTR", 6, gfx::Format::R8G8B8A8_UNORM, 0, 1},
    {"ATTR", 5, gfx::Format::R8G8B8A8_UINT, 4, 1},
    {"ATTR", 2, gfx::Format::R32G32B32A32_FLOAT, 0, 0}, // aliased
    {"ATTR", 4, gfx::Format::R32G32_FLOAT, 0, 0},       // aliased
    {"ATTR", 7, gfx::Format::R32G32B32A32_FLOAT, 0, 0}, // aliased
};

constexpr gfx::InputElement kMeshHDTangentFull[] = {
    {"ATTR", 0, gfx::Format::R32G32B32_FLOAT, 0, 0},
    {"ATTR", 1, gfx::Format::R32G32B32_FLOAT, 12, 0},
    {"ATTR", 2, gfx::Format::R32G32B32A32_FLOAT, 24, 0},
    {"ATTR", 3, gfx::Format::R32G32_FLOAT, 40, 0},
    {"ATTR", 7, gfx::Format::R32G32B32A32_FLOAT, 0, 1},
    {"ATTR", 4, gfx::Format::R32G32_FLOAT, 0, 0},   // aliased
    {"ATTR", 6, gfx::Format::R8G8B8A8_UNORM, 0, 0}, // aliased
    {"ATTR", 5, gfx::Format::R8G8B8A8_UINT, 0, 0},  // aliased
};

constexpr gfx::InputElement kMeshHDSkinnedFull[] = {
    {"ATTR", 0, gfx::Format::R32G32B32_FLOAT, 0, 0},
    {"ATTR", 1, gfx::Format::R32G32B32_FLOAT, 12, 0},
    {"ATTR", 2, gfx::Format::R32G32B32A32_FLOAT, 24, 0},
    {"ATTR", 3, gfx::Format::R32G32_FLOAT, 40, 0},
    {"ATTR", 7, gfx::Format::R32G32B32A32_FLOAT, 0, 1},
    {"ATTR", 6, gfx::Format::R8G8B8A8_UNORM, 0, 2},
    {"ATTR", 5, gfx::Format::R8G8B8A8_UINT, 4, 2},
    {"ATTR", 4, gfx::Format::R32G32_FLOAT, 0, 0}, // aliased
};

constexpr gfx::InputElement kMeshHDSkinnedNoTangentFull[] = {
    {"ATTR", 0, gfx::Format::R32G32B32_FLOAT, 0, 0},
    {"ATTR", 1, gfx::Format::R32G32B32_FLOAT, 12, 0},
    {"ATTR", 2, gfx::Format::R32G32B32A32_FLOAT, 24, 0},
    {"ATTR", 3, gfx::Format::R32G32_FLOAT, 40, 0},
    {"ATTR", 6, gfx::Format::R8G8B8A8_UNORM, 0, 1},
    {"ATTR", 5, gfx::Format::R8G8B8A8_UINT, 4, 1},
    {"ATTR", 4, gfx::Format::R32G32_FLOAT, 0, 0},       // aliased
    {"ATTR", 7, gfx::Format::R32G32B32A32_FLOAT, 0, 0}, // aliased
};

// The shadow pass binds the full HD geoset VS (full ATTR0..7 signature) with
// the ParticleSD layouts (rigid → kParticleSD, also reused for depth-only
// passes), so those need full d3d12 variants too. A full layout is a safe
// superset for the actual particle shaders (D3D12 ignores layout elements the
// signature doesn't consume), so this doesn't disturb particle rendering.
constexpr gfx::InputElement kParticleSDFull[] = {
    {"ATTR", 0, gfx::Format::R32G32B32_FLOAT, 0, 0},
    {"ATTR", 1, gfx::Format::R32G32B32_FLOAT, 12, 0},
    {"ATTR", 2, gfx::Format::R32G32B32A32_FLOAT, 24, 0},
    {"ATTR", 3, gfx::Format::R32G32_FLOAT, 40, 0},
    {"ATTR", 4, gfx::Format::R32G32_FLOAT, 0, 0},       // aliased
    {"ATTR", 6, gfx::Format::R8G8B8A8_UNORM, 0, 0},     // aliased
    {"ATTR", 5, gfx::Format::R8G8B8A8_UINT, 0, 0},      // aliased
    {"ATTR", 7, gfx::Format::R32G32B32A32_FLOAT, 0, 0}, // aliased
};

constexpr gfx::InputElement kParticleSDSkinnedFull[] = {
    {"ATTR", 0, gfx::Format::R32G32B32_FLOAT, 0, 0},
    {"ATTR", 1, gfx::Format::R32G32B32_FLOAT, 12, 0},
    {"ATTR", 2, gfx::Format::R32G32B32A32_FLOAT, 24, 0},
    {"ATTR", 3, gfx::Format::R32G32_FLOAT, 40, 0},
    {"ATTR", 6, gfx::Format::R8G8B8A8_UNORM, 0, 1},
    {"ATTR", 5, gfx::Format::R8G8B8A8_UINT, 4, 1},
    {"ATTR", 4, gfx::Format::R32G32_FLOAT, 0, 0},       // aliased
    {"ATTR", 7, gfx::Format::R32G32B32A32_FLOAT, 0, 0}, // aliased
};

// ---- HD + standalone TEXCOORD1 (slot 3) ----
// The second unwrap rides in its own tightly-packed Vector2f buffer, so every
// one of these is its non-UV1 twin plus one element. Slot 3 is always free:
// the HD draws use slot 1 for tangents, slot 2 for bones.
constexpr gfx::InputElement kMeshHDPlainUv1[] = {
    {"ATTR", 0, gfx::Format::R32G32B32_FLOAT, 0, 0},
    {"ATTR", 1, gfx::Format::R32G32B32_FLOAT, 12, 0},
    {"ATTR", 2, gfx::Format::R32G32B32A32_FLOAT, 24, 0},
    {"ATTR", 3, gfx::Format::R32G32_FLOAT, 40, 0},
    {"ATTR", 4, gfx::Format::R32G32_FLOAT, 0, 3},
};

constexpr gfx::InputElement kMeshHDTangentUv1[] = {
    {"ATTR", 0, gfx::Format::R32G32B32_FLOAT, 0, 0},
    {"ATTR", 1, gfx::Format::R32G32B32_FLOAT, 12, 0},
    {"ATTR", 2, gfx::Format::R32G32B32A32_FLOAT, 24, 0},
    {"ATTR", 3, gfx::Format::R32G32_FLOAT, 40, 0},
    {"ATTR", 7, gfx::Format::R32G32B32A32_FLOAT, 0, 1},
    {"ATTR", 4, gfx::Format::R32G32_FLOAT, 0, 3},
};

constexpr gfx::InputElement kMeshHDSkinnedUv1[] = {
    {"ATTR", 0, gfx::Format::R32G32B32_FLOAT, 0, 0},
    {"ATTR", 1, gfx::Format::R32G32B32_FLOAT, 12, 0},
    {"ATTR", 2, gfx::Format::R32G32B32A32_FLOAT, 24, 0},
    {"ATTR", 3, gfx::Format::R32G32_FLOAT, 40, 0},
    {"ATTR", 7, gfx::Format::R32G32B32A32_FLOAT, 0, 1},
    {"ATTR", 6, gfx::Format::R8G8B8A8_UNORM, 0, 2},
    {"ATTR", 5, gfx::Format::R8G8B8A8_UINT, 4, 2},
    {"ATTR", 4, gfx::Format::R32G32_FLOAT, 0, 3},
};

constexpr gfx::InputElement kMeshHDSkinnedNoTangentUv1[] = {
    {"ATTR", 0, gfx::Format::R32G32B32_FLOAT, 0, 0},
    {"ATTR", 1, gfx::Format::R32G32B32_FLOAT, 12, 0},
    {"ATTR", 2, gfx::Format::R32G32B32A32_FLOAT, 24, 0},
    {"ATTR", 3, gfx::Format::R32G32_FLOAT, 40, 0},
    {"ATTR", 6, gfx::Format::R8G8B8A8_UNORM, 0, 1},
    {"ATTR", 5, gfx::Format::R8G8B8A8_UINT, 4, 1},
    {"ATTR", 4, gfx::Format::R32G32_FLOAT, 0, 3},
};

// D3D12 full-signature twins. ATTR4 is the one element that stops being
// aliased — it now names the real UV1 buffer — and the rest of the signature
// is filled exactly as the non-UV1 layouts fill it.
constexpr gfx::InputElement kMeshHDPlainUv1Full[] = {
    {"ATTR", 0, gfx::Format::R32G32B32_FLOAT, 0, 0},
    {"ATTR", 1, gfx::Format::R32G32B32_FLOAT, 12, 0},
    {"ATTR", 2, gfx::Format::R32G32B32A32_FLOAT, 24, 0},
    {"ATTR", 3, gfx::Format::R32G32_FLOAT, 40, 0},
    {"ATTR", 4, gfx::Format::R32G32_FLOAT, 0, 3},
    {"ATTR", 6, gfx::Format::R8G8B8A8_UNORM, 0, 0},     // aliased
    {"ATTR", 5, gfx::Format::R8G8B8A8_UINT, 0, 0},      // aliased
    {"ATTR", 7, gfx::Format::R32G32B32A32_FLOAT, 0, 0}, // aliased
};

constexpr gfx::InputElement kMeshHDTangentUv1Full[] = {
    {"ATTR", 0, gfx::Format::R32G32B32_FLOAT, 0, 0},
    {"ATTR", 1, gfx::Format::R32G32B32_FLOAT, 12, 0},
    {"ATTR", 2, gfx::Format::R32G32B32A32_FLOAT, 24, 0},
    {"ATTR", 3, gfx::Format::R32G32_FLOAT, 40, 0},
    {"ATTR", 7, gfx::Format::R32G32B32A32_FLOAT, 0, 1},
    {"ATTR", 4, gfx::Format::R32G32_FLOAT, 0, 3},
    {"ATTR", 6, gfx::Format::R8G8B8A8_UNORM, 0, 0}, // aliased
    {"ATTR", 5, gfx::Format::R8G8B8A8_UINT, 0, 0},  // aliased
};

constexpr gfx::InputElement kMeshHDSkinnedUv1Full[] = {
    {"ATTR", 0, gfx::Format::R32G32B32_FLOAT, 0, 0},
    {"ATTR", 1, gfx::Format::R32G32B32_FLOAT, 12, 0},
    {"ATTR", 2, gfx::Format::R32G32B32A32_FLOAT, 24, 0},
    {"ATTR", 3, gfx::Format::R32G32_FLOAT, 40, 0},
    {"ATTR", 7, gfx::Format::R32G32B32A32_FLOAT, 0, 1},
    {"ATTR", 6, gfx::Format::R8G8B8A8_UNORM, 0, 2},
    {"ATTR", 5, gfx::Format::R8G8B8A8_UINT, 4, 2},
    {"ATTR", 4, gfx::Format::R32G32_FLOAT, 0, 3},
};

constexpr gfx::InputElement kMeshHDSkinnedNoTangentUv1Full[] = {
    {"ATTR", 0, gfx::Format::R32G32B32_FLOAT, 0, 0},
    {"ATTR", 1, gfx::Format::R32G32B32_FLOAT, 12, 0},
    {"ATTR", 2, gfx::Format::R32G32B32A32_FLOAT, 24, 0},
    {"ATTR", 3, gfx::Format::R32G32_FLOAT, 40, 0},
    {"ATTR", 6, gfx::Format::R8G8B8A8_UNORM, 0, 1},
    {"ATTR", 5, gfx::Format::R8G8B8A8_UINT, 4, 1},
    {"ATTR", 4, gfx::Format::R32G32_FLOAT, 0, 3},
    {"ATTR", 7, gfx::Format::R32G32B32A32_FLOAT, 0, 0}, // aliased
};

} // namespace

std::span<const gfx::InputElement> LayoutFor(VertexLayoutKind k, gfx::GfxApi api) {
    // D3D12 binds the full ATTR0..7 layout for the geoset meshes to match the
    // untrimmed DXIL input signature (see the kMesh*Full comment). Every other
    // backend — and the particle / corn layouts, whose shaders don't
    // over-declare — uses the reduced layouts.
    const bool full = (api == gfx::GfxApi::D3D12);
    switch (k) {
    case VertexLayoutKind::MeshSD:
        return full ? std::span{kMeshSDFull, std::size(kMeshSDFull)}
                    : std::span{kMeshSD, std::size(kMeshSD)};
    case VertexLayoutKind::MeshSDTc2:
        return full ? std::span{kMeshSDTc2Full, std::size(kMeshSDTc2Full)}
                    : std::span{kMeshSDTc2, std::size(kMeshSDTc2)};
    case VertexLayoutKind::MeshSDSkinned:
        return full ? std::span{kMeshSDSkinnedFull, std::size(kMeshSDSkinnedFull)}
                    : std::span{kMeshSDSkinned, std::size(kMeshSDSkinned)};
    case VertexLayoutKind::ParticleSD:
        return full ? std::span{kParticleSDFull, std::size(kParticleSDFull)}
                    : std::span{kParticleSD, std::size(kParticleSD)};
    case VertexLayoutKind::ParticleSDSkinned:
        return full ? std::span{kParticleSDSkinnedFull, std::size(kParticleSDSkinnedFull)}
                    : std::span{kParticleSDSkinned, std::size(kParticleSDSkinned)};
    case VertexLayoutKind::MeshHDTangent:
        return full ? std::span{kMeshHDTangentFull, std::size(kMeshHDTangentFull)}
                    : std::span{kMeshHDTangent, std::size(kMeshHDTangent)};
    case VertexLayoutKind::MeshHDSkinned:
        return full ? std::span{kMeshHDSkinnedFull, std::size(kMeshHDSkinnedFull)}
                    : std::span{kMeshHDSkinned, std::size(kMeshHDSkinned)};
    case VertexLayoutKind::MeshHDSkinnedNoTangent:
        return full ? std::span{kMeshHDSkinnedNoTangentFull, std::size(kMeshHDSkinnedNoTangentFull)}
                    : std::span{kMeshHDSkinnedNoTangent, std::size(kMeshHDSkinnedNoTangent)};
    case VertexLayoutKind::CornFx:
        return {kCornFx, std::size(kCornFx)};
    case VertexLayoutKind::MeshHDPlainUv1:
        return full ? std::span{kMeshHDPlainUv1Full, std::size(kMeshHDPlainUv1Full)}
                    : std::span{kMeshHDPlainUv1, std::size(kMeshHDPlainUv1)};
    case VertexLayoutKind::MeshHDTangentUv1:
        return full ? std::span{kMeshHDTangentUv1Full, std::size(kMeshHDTangentUv1Full)}
                    : std::span{kMeshHDTangentUv1, std::size(kMeshHDTangentUv1)};
    case VertexLayoutKind::MeshHDSkinnedUv1:
        return full ? std::span{kMeshHDSkinnedUv1Full, std::size(kMeshHDSkinnedUv1Full)}
                    : std::span{kMeshHDSkinnedUv1, std::size(kMeshHDSkinnedUv1)};
    case VertexLayoutKind::MeshHDSkinnedNoTangentUv1:
        return full
                   ? std::span{kMeshHDSkinnedNoTangentUv1Full,
                               std::size(kMeshHDSkinnedNoTangentUv1Full)}
                   : std::span{kMeshHDSkinnedNoTangentUv1, std::size(kMeshHDSkinnedNoTangentUv1)};
    }
    return {kMeshSD, std::size(kMeshSD)};
}

gfx::BlendDesc BlendFor(GxMatAlpha alpha) {

    gfx::BlendDesc bd{};
    switch (alpha) {
    case GxMatAlpha::Opaque:
    case GxMatAlpha::AlphaKey:

        bd.enable = false;
        break;
    case GxMatAlpha::Blend:

        bd.enable = true;
        bd.srcColor = gfx::BlendFactor::SrcAlpha;
        bd.dstColor = gfx::BlendFactor::InvSrcAlpha;
        bd.srcAlpha = gfx::BlendFactor::One;
        bd.dstAlpha = gfx::BlendFactor::Zero;
        break;
    case GxMatAlpha::Add:

        bd.enable = true;
        bd.srcColor = gfx::BlendFactor::SrcAlpha;
        bd.dstColor = gfx::BlendFactor::One;
        bd.srcAlpha = gfx::BlendFactor::Zero;
        bd.dstAlpha = gfx::BlendFactor::One;
        break;
    case GxMatAlpha::Modulate:

        bd.enable = true;
        bd.srcColor = gfx::BlendFactor::DstColor;
        bd.dstColor = gfx::BlendFactor::Zero;
        bd.srcAlpha = gfx::BlendFactor::DstAlpha;
        bd.dstAlpha = gfx::BlendFactor::Zero;
        break;
    case GxMatAlpha::Modulate2X:

        bd.enable = true;
        bd.srcColor = gfx::BlendFactor::DstColor;
        bd.dstColor = gfx::BlendFactor::SrcColor;
        bd.srcAlpha = gfx::BlendFactor::DstAlpha;
        bd.dstAlpha = gfx::BlendFactor::SrcAlpha;
        break;
    // Corn-fx modes. All three leave destination alpha untouched — the engine
    // binds Zero/One for the alpha channel on every particle blend mode.
    case GxMatAlpha::AddNoAlpha:

        bd.enable = true;
        bd.srcColor = gfx::BlendFactor::One;
        bd.dstColor = gfx::BlendFactor::One;
        bd.srcAlpha = gfx::BlendFactor::Zero;
        bd.dstAlpha = gfx::BlendFactor::One;
        break;
    case GxMatAlpha::PremulBlend:

        bd.enable = true;
        bd.srcColor = gfx::BlendFactor::One;
        bd.dstColor = gfx::BlendFactor::InvSrcAlpha;
        bd.srcAlpha = gfx::BlendFactor::Zero;
        bd.dstAlpha = gfx::BlendFactor::One;
        break;
    case GxMatAlpha::BlendKeepDst:

        bd.enable = true;
        bd.srcColor = gfx::BlendFactor::SrcAlpha;
        bd.dstColor = gfx::BlendFactor::InvSrcAlpha;
        bd.srcAlpha = gfx::BlendFactor::Zero;
        bd.dstAlpha = gfx::BlendFactor::One;
        break;
    }
    return bd;
}

gfx::DepthStencilDesc DepthFor(const MatParams& m) {
    gfx::DepthStencilDesc ds{};
    ds.depthTest = m.DepthTestEnabled();
    ds.depthWrite = m.DepthWriteEnabled();
    ds.depthCompare = gfx::CompareOp::LessEqual;
    return ds;
}

namespace {

gfx::RasterizerDesc RasterFor(const MatParams& m, bool wireframe, bool lhClipSpace) {
    (void)lhClipSpace;
    gfx::RasterizerDesc r{};
    r.cull = m.CullEnabled() ? gfx::CullMode::Back : gfx::CullMode::None;
    r.fill = wireframe ? gfx::FillMode::Wireframe : gfx::FillMode::Solid;

    r.frontCCW = true;
    return r;
}

u64 HashRequest(const PsoRequest& r) {
    u64 k = reinterpret_cast<uintptr_t>(r.program);
    k ^= u64(r.vsIndex) * 0x9E3779B185EBCA87ull;
    k ^= u64(r.psIndex) * 0xC2B2AE3D27D4EB4Full;
    // `layout` needs 4 bits — VertexLayoutKind has 9 values, the old
    // 2-bit field collided (e.g. ParticleSD=3 vs MeshHDSkinnedNoTangent=7),
    // making the cache return a wrong-layout PSO whose VertexBufferLayout
    // declared slot 1 the renderer never bound.
    u32 bits = ((r.material.disables & 0x1Fu) << 3) | ((u32(r.layout) & 0x0Fu) << 8) |
               ((u32(r.topology) & 0x03u) << 12) | ((u32(r.rtvFormat) & 0xFFu) << 14) |
               ((u32(r.dsvFormat) & 0xFFu) << 22) | ((r.wireframe ? 1u : 0u) << 30) |
               ((r.lhClipSpace ? 1u : 0u) << 31);
    k ^= u64(bits) * 0xFF51AFD7ED558CCDull;
    // `alpha` used to live in bits 0-2, but the corn-fx blend modes pushed
    // GxMatAlpha past 8 values. `bits` is full, so mix it separately rather
    // than re-laying every field — a 3-bit mask would alias BlendKeepDst(8)
    // onto Opaque(0) and hand corn draws an opaque PSO.
    k ^= u64(u32(r.material.alpha)) * 0xD6E8FEB86659FD93ull;
    // ColorWriteEnabled didn't fit in the 32-bit field after widening
    // the layout slot — mix it in separately.
    k ^= u64(r.material.ColorWriteEnabled() ? 0u : 1u) * 0x94D049BB133111EBull;
    // MRT state: count + slot-1/2/3 formats packed into another u64.
    // extraColorWrite goes into the top bit so write-enabled and
    // write-disabled MRT permutations don't collide in the cache.
    u64 mrtBits = u64(r.extraRtvCount) & 0x3u;
    for (u32 i = 0; i < gfx::GraphicsPipelineDesc::kMaxExtraColorAttachments; ++i) {
        mrtBits |= (u64(r.extraRtvFormats[i]) & 0xFFu) << (2 + i * 8);
    }
    if (r.extraColorWrite)
        mrtBits |= (1ull << 63);
    k ^= mrtBits * 0xCBF29CE484222325ull;
    // Zero for every real permutation, so their keys are what they were.
    k ^= u64(r.psOverride) * 0x2545F4914F6CDD1Dull;
    return k;
}

} // namespace

BlsPsoBuilder::BlsPsoBuilder(gfx::IGFXDevice* device) : device_(device) {}

BlsPsoBuilder::~BlsPsoBuilder() {
    Clear();
}

gfx::PipelineHandle BlsPsoBuilder::GetOrBuild(const PsoRequest& request) {
    if (!device_ || !request.program || !request.program->IsValid()) {
        return gfx::PipelineHandle::Invalid;
    }
    if (request.vsIndex >= request.program->vs->PermuteCount() ||
        request.psIndex >= request.program->ps->PermuteCount()) {
        const u64 key = (u64(request.program->id) << 48) | (u64(request.vsIndex) << 24) |
                        u64(request.psIndex);
        if (reportedOutOfRange_.insert(key).second) {
            std::fprintf(stderr,
                         "[bls] program %u: permutation vs=%u/%u ps=%u/%u out of range — "
                         "the permuter and the loaded bundle disagree\n",
                         static_cast<u32>(request.program->id), request.vsIndex,
                         static_cast<u32>(request.program->vs->PermuteCount()), request.psIndex,
                         static_cast<u32>(request.program->ps->PermuteCount()));
        }
        return gfx::PipelineHandle::Invalid;
    }

    const u64 key = HashRequest(request);
    if (auto it = cache_.find(key); it != cache_.end()) {
        ++stats_.cacheHits;
        return it->second;
    }

    gfx::GraphicsPipelineDesc desc{};
    desc.vs = request.program->vs->permuteHandles[request.vsIndex];
    desc.ps = (request.psOverride != gfx::ShaderHandle::Invalid)
                  ? request.psOverride
                  : request.program->ps->permuteHandles[request.psIndex];
    desc.inputLayout = LayoutFor(request.layout, device_->GetApi());
    desc.topology = request.topology;
    desc.blend = BlendFor(request.material.alpha);
    // The depth-only twin's DEPTH_PREPASS pixel stage has no outputs, and
    // WebGPU rejects a pipeline that leaves the alpha written then.
    desc.blend.colorWrite = request.material.ColorWriteEnabled();
    desc.blend.alphaWrite = desc.blend.colorWrite;
    desc.depthStencil = DepthFor(request.material);
    desc.rasterizer = RasterFor(request.material, request.wireframe, request.lhClipSpace);
    desc.rtvFormat = request.rtvFormat;
    desc.extraRtvCount = request.extraRtvCount;
    for (u32 i = 0; i < request.extraRtvCount &&
                    i < gfx::GraphicsPipelineDesc::kMaxExtraColorAttachments;
         ++i) {
        desc.extraRtvFormats[i] = request.extraRtvFormats[i];
    }
    desc.extraColorWrite = request.extraColorWrite;
    desc.dsvFormat = request.dsvFormat;

    gfx::PipelineHandle pso = device_->CreateGraphicsPipeline(desc);
    if (pso != gfx::PipelineHandle::Invalid) {
        cache_.emplace(key, pso);
        // Forward to the trace recorder (if attached) so the next run
        // can pre-warm this same PSO before the first draw. Trace
        // dedupes against keys it already loaded from disk, so we don't
        // need to gate this beyond the cache miss above.
        if (trace_ && request.psOverride == gfx::ShaderHandle::Invalid)
            trace_->Record(request);
        if (inReplay_)
            ++stats_.replayCacheBuilds;
        else
            ++stats_.runtimeCacheBuilds;
    }
    return pso;
}

void BlsPsoBuilder::Clear() {
    if (!device_) {
        cache_.clear();
        return;
    }
    for (auto& [k, pso] : cache_) {
        device_->Destroy(pso);
    }
    cache_.clear();
}

} // namespace whiteout::flakes::renderer::bls
