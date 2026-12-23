#pragma once

// ============================================================================
// D4ParticleShading — a Diablo IV particle through its own program
// (d4_vfx_particle.slang, D4_SUPPORT_PLAN.md §9 P6.7), and a trail or rope
// through the trail program beside it (P7.4).
//
// Shaped on D3ParticleShading: its shaders, constant buffers and PSO cache,
// drawing inside the caller's open transparent pass. The vertices are the
// frame's D4 particle stream, uploaded once a frame; the constant buffers are
// d4_standard.slang's, whose maps and helpers the program imports.
// ============================================================================

#include "gfx/gfx.h"
#include "renderer/profiles/diablo4/d4_light_rig.h"
#include "renderer/profiles/diablo4/d4_material_block.h"
#include "renderer/stream_vertex_buffer.h"
#include "whiteout/flakes/types.h"

#include <array>
#include <map>
#include <memory>
#include <span>
#include <vector>

namespace whiteout::flakes::renderer {
class RenderService;
}
namespace whiteout::flakes::renderer::model {
struct Actor;
}
namespace whiteout::flakes::renderer::particle {
struct D4ParticleVertex;
struct EmitterDrawList;
} // namespace whiteout::flakes::renderer::particle

namespace whiteout::flakes::renderer::profiles::diablo4 {

struct D4GameMaterial;

/// What a particle draw carries for its program: its material's block, and
/// the texture in each binding as an id in the owner's texture scope (-1 none).
struct D4ParticleMaterial {
    D4MaterialBlock block;
    std::array<i32, kD4Bindings> textures{};
    /// The module's draw (D4GameForward): the game's programs and rows, the
    /// texture at each of their t-registers (ids as above), the system's
    /// cb4 rows 23 and 24 (particle::d4::BillboardDrawRows) and its
    /// flipbooks' cb1 rows 72 and 73 (particle::d4::GameUvSets). Null game: route A.
    std::shared_ptr<const D4GameMaterial> game;
    std::vector<i32> gameTextures, gameVsTextures;
    std::array<Vector4f, 2> drawRows{}, flipbookRows{};
    /// The system's lit tag, which its draw rows carry (its programs' reading
    /// of the lights, kD4RetailReadsLights, decides the ambient SH).
    bool lit = false;
    /// A decal's stencil reference and read mask: its box's mark (0x1) and the
    /// bit its surface must have. 0: the pass's own.
    u8 decalStencil = 0;
    /// The shader's later passes over the same strip, all on a vector layer
    /// (D4VectorLayer): the module's alone, as the first one's game draw is.
    std::vector<std::shared_ptr<const D4ParticleMaterial>> later;
};

/// The particle program's row of the system's draw constants (material.v[18]):
/// .x dwFlags 0x2000000, which cb4[23].w is on a pass that lights its
/// vertices; .y dwFlagsEx 0x8, cb4[24].z, the light's normal world up.
inline constexpr u32 kD4ParticleDrawRow = 18;

/// The camera a frame's particles are drawn from, and the rig the lit
/// program lights them with.
struct D4ParticleFrameInputs {
    Matrix44f view = Matrix44f::identity();
    Matrix44f projection = Matrix44f::identity();
    Vector3f eye{0.0f, 0.0f, 0.0f};
    D4LightRig rig;
};

/// The attachments of the pass a draw runs in.
struct D4ParticleTargets {
    gfx::Format rtv = gfx::Format::Unknown;
    gfx::Format extra[gfx::GraphicsPipelineDesc::kMaxExtraColorAttachments] = {};
    u32 extraCount = 0;
    gfx::Format dsv = gfx::Format::Unknown;
};

class D4ParticleShading {
public:
    explicit D4ParticleShading(RenderService& rs) : rs_(rs) {}
    ~D4ParticleShading() = default;

    D4ParticleShading(const D4ParticleShading&) = delete;
    D4ParticleShading& operator=(const D4ParticleShading&) = delete;

    /// Create the shaders and constant buffers. Idempotent, and a no-op before
    /// the device exists.
    void Init();
    /// Destroy every GPU object while the device is still alive.
    void ReleaseGpu();
    bool IsAvailable() const;

    /// @brief Upload this frame's particle stream and its pass constants.
    void BeginFrame(std::span<const particle::D4ParticleVertex> vertices, const D4ParticleFrameInputs& frame);
    /// @brief Draw one emitter's quads out of this frame's stream; false when
    ///        it could not (no program, no PSO, no stream).
    bool Draw(gfx::IGFXCommandList* cmd, const particle::EmitterDrawList& dl, const D4ParticleTargets& targets,
              const model::Actor* owner);

private:
    struct PsoKey {
        D4ParticleTargets targets;
        D4Blend blend;
        bool depthWrite = false;
        bool twoSided = false;
        bool trail = false; ///< the trail program (D4Family::VfxTrail)

        bool operator<(const PsoKey& o) const;
    };
    gfx::PipelineHandle GetOrBuildPso(const PsoKey& key);

    RenderService& rs_;
    bool initTried_ = false;
    bool frameReady_ = false;
    StreamVertexBuffer vb_;
    gfx::ShaderHandle vs_ = gfx::ShaderHandle::Invalid;
    gfx::ShaderHandle ps_ = gfx::ShaderHandle::Invalid;
    gfx::ShaderHandle trailVs_ = gfx::ShaderHandle::Invalid;
    gfx::ShaderHandle trailPs_ = gfx::ShaderHandle::Invalid;
    gfx::BufferHandle passCb_ = gfx::BufferHandle::Invalid;
    gfx::BufferHandle drawCb_ = gfx::BufferHandle::Invalid;
    gfx::BufferHandle materialCb_ = gfx::BufferHandle::Invalid;
    std::map<PsoKey, gfx::PipelineHandle> psos_;
};

} // namespace whiteout::flakes::renderer::profiles::diablo4
