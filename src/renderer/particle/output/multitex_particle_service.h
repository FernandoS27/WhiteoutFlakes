#pragma once

// ============================================================================
// MultiTexParticleService — WoW's `MultiTexture` particles: three textures, three
// UV sets, so their own vertex stream and pipeline; blend, depth and sort as a
// plain particle's. Owns shaders, PSO cache, CBs and VB, and draws INSIDE the
// caller's open pass (unlike RefractionService). Combiner: M2_MULTITEX_DESIGN.md;
// see also M2_PARTICLE_DESIGN.md §11.14.
// ============================================================================

#include "gfx/gfx.h"
#include "renderer/stream_vertex_buffer.h"
#include "renderer/bls/bls_mat_params.h"
#include "renderer/particle/particle_service.h"
#include "renderer/types.h"
#include "whiteout/flakes/types.h"

#include <unordered_map>

namespace whiteout::flakes::renderer::particle {

/// Everything a frame's draws share. The render-target formats are here
/// because a PSO has to be built against the attachments of the pass it runs
/// in, and the transparent pass is MRT in HD and single-target in SD.
struct MultiTexFrameInputs {
    Matrix44f view = Matrix44f::identity();
    Matrix44f projection = Matrix44f::identity();

    gfx::Format rtvFormat = gfx::Format::Unknown;
    gfx::Format extraRtvFormats[gfx::GraphicsPipelineDesc::kMaxExtraColorAttachments] = {};
    u32 extraRtvCount = 0;
    gfx::Format dsvFormat = gfx::Format::D24_UNORM_S8_UINT;

    gfx::SamplerHandle wrapSampler = gfx::SamplerHandle::Invalid;

    /// World of Warcraft's depth copy, which a soft draw fades against, or
    /// Invalid for a frame without one (every draw then hard-edged).
    gfx::TextureHandle depthCopy = gfx::TextureHandle::Invalid;
    /// What stays bound in the copy's slot when there is none.
    gfx::TextureHandle depthCopyFallback = gfx::TextureHandle::Invalid;
    /// The copy's depth: `dot(worldPos, xyz) + w`.
    Vector4f viewAxis{0.0f, 0.0f, 0.0f, 0.0f};
    /// The shader's view-angle weight between the two fade curves.
    f32 softWeight = 0.0f;
    /// World of Warcraft's camera fade: 1 / the far clip in yards (0 switches it
    /// off), and yards per renderer unit to measure the depth in.
    f32 invFarClip = 0.0f;
    f32 yardsPerUnit = 1.0f;
    /// World of Warcraft's light block for the lit sprites (`WowLightBlock` in
    /// wow_light.slang: sky, horizon, ground, direction, position, attenuation,
    /// diffuse), and the normal they share: the camera's forward axis.
    f32 light[7][4] = {};
    Vector3f litNormal{0.0f, 0.0f, 1.0f};
    /// World of Warcraft's fog (`WowFog` in wow_light.slang: the zone record,
    /// then the camera and yards per unit). A zero density fogs nothing.
    f32 fog[15][4] = {};
};

/// World of Warcraft 12.1's `Particle_Lit_T1`: lit unless the emitter's flags
/// turn it off (`unshaded`) or its blend is Mod or Mod2x.
bool WowParticleLit(const ParticleMaterialDesc& material);

/// `s_fogModeList` by the particle's blend: 1 the zone's colour, 2 black, 3
/// white, 4 0.5 grey; 0 for an unfogged emitter.
f32 WowParticleFogMode(const ParticleMaterialDesc& material);

class MultiTexParticleService {
public:
    MultiTexParticleService() = default;
    ~MultiTexParticleService() = default;

    MultiTexParticleService(const MultiTexParticleService&) = delete;
    MultiTexParticleService& operator=(const MultiTexParticleService&) = delete;

    void Init(gfx::IGFXDevice& gfx, gfx::GfxApi api);
    void Shutdown();

    bool IsReady() const {
        return gfx_ != nullptr && shadersReady_;
    }

    /// Upload one frame's stream and latch the shared transforms. False when
    /// there is nothing to draw or the upload failed, in which case @ref Draw
    /// does nothing for the rest of the frame.
    bool BeginFrame(const MultiTexGeometry& geo, const MultiTexFrameInputs& frame);

    /// One emitter's quads, into the caller's open render pass. The three
    /// textures are resolved by the caller — the service knows nothing about
    /// actors or texture scopes, the same split DrawParticleEmitter uses.
    void Draw(gfx::IGFXCommandList* cmd, const EmitterDrawList& dl, gfx::TextureHandle tex0,
              gfx::TextureHandle tex1, gfx::TextureHandle tex2);

    /// @brief Whether @p dl draws soft this frame: a soft emitter, and a copy
    ///        to fade against.
    bool SoftDraw(const EmitterDrawList& dl) const;

private:
    gfx::PipelineHandle GetOrBuildPso(const bls::MatParams& mat);

    gfx::IGFXDevice* gfx_ = nullptr;
    bool shadersReady_ = false;

    gfx::ShaderHandle vs_ = gfx::ShaderHandle::Invalid;
    gfx::ShaderHandle ps_ = gfx::ShaderHandle::Invalid;

    StreamVertexBuffer vb_;
    gfx::BufferHandle vsCb_ = gfx::BufferHandle::Invalid;
    gfx::BufferHandle psCb_ = gfx::BufferHandle::Invalid;

    // Keyed on the material's alpha mode plus the pass's attachment formats,
    // which is everything that can vary between two draws here.
    std::unordered_map<u64, gfx::PipelineHandle> psoCache_;

    MultiTexFrameInputs frame_;
    bool frameReady_ = false;
};

} // namespace whiteout::flakes::renderer::particle
