#pragma once

// D4GameForward — the forward pass through the module's slots (D4_VFX_PLAN.md V3).
//
// A particle system's billboards, and a trail's or rope's strip, as the game
// draws them: the records the CPU builds as `sParticleBillboardGenerateVertexData`
// and `Trail_Build*` do (particle::d4's BillboardRecords and TrailRecord), laid
// out as the game's index buffers hold them, through the slots of the material's
// two game programs inside the caller's open transparent pass. Their rows are
// the frame's (the lights pass's CBStatic), the material's, the draw's (a
// system's CBOther 23 and 24, a trail's or rope's 25) and the effects' lights
// listed in CBLights.
//
// A model's VFX surfaces too (layer 1's, and a `vfx_actor_` shader's in 0, 27
// and the vector layers): the adapter's record and streams as the G-buffer pass binds them, its
// world in the game's units, posed segment by segment.
//
// The G-buffer's particles, trails and ropes (V4) draw the same way inside the
// G-buffer pass, before the lights, from records of their own (a stream is
// mapped once a frame), in the pass's states and targets.
//
// A decal (V7) is a box: its record the pixel stage's b2, its world the
// instance's rows. A system's boxes are marked in the stencil together, then
// drawn one by one where the mark and a receiver's bit meet (D4DecalBoxes):
// over the G-buffer, or over the lit scene in a pass of their own.
//
// The rings on the water (V9) draw into a field of their own, seen from above
// (D4GameRipples), before the G-buffer opens.
//
// The frame runs in the game's units, so the record, the material's distances
// and the lights' rows are the game's own: the view's translation and the
// projection's last row over the renderer units per game unit, which keeps
// every point's NDC and so the scene's depth. The soft edges read that depth
// (slot 39) as the device's. The stream builder asks Carries before it writes a
// record: a material the module cannot draw is route A's where it has a program
// for the family, and draws nothing where it does not.

#include "gfx/gfx.h"
#include "renderer/profiles/diablo4/d4_game_constants.h"
#include "renderer/profiles/diablo4/d4_game_decals.h"
#include "renderer/profiles/diablo4/d4_light_rig.h"
#include "renderer/profiles/diablo4/d4_particle_shading.h"
#include "renderer/stream_vertex_buffer.h"
#include "whiteout/flakes/types.h"

#include <array>
#include <functional>
#include <map>
#include <set>
#include <span>
#include <vector>

namespace whiteout::flakes::renderer::effects {
struct D4WorldLight;
}
namespace whiteout::flakes::renderer::model {
struct Actor;
}
namespace whiteout::flakes::renderer::render_detail {
struct DrawItem;
}
namespace whiteout::flakes::renderer::particle {
struct D4GameDecal;
struct D4GameParticleVertex;
struct D4GameTrailVertex;
struct EmitterDrawList;
enum class D4GameRecord : u8;
enum class D4Stage : u8;
} // namespace whiteout::flakes::renderer::particle

namespace whiteout::flakes::renderer::profiles::diablo4 {

class D4GameGBuffer;
class D4GameDisplay;
class D4GameLights;
class D4RetailPrograms;
struct D4GameMaterial;
struct D4GameTexture;
struct D4RetailSlot;

class D4GameForward {
public:
    /// The passes it draws effects in: Ripples into the water's field; Decals
    /// over the lit scene, behind every transparent; Forward's are the scene's
    /// and the vector layers' (D4GameScreenVectors).
    enum class Pass : u8 { Ripples, GBuffer, Decals, Forward };

    /// The records a pass draws from (particle::ParticleStreams).
    struct Streams {
        std::span<const particle::D4GameParticleVertex> billboards;
        std::span<const particle::D4GameTrailVertex> trails;
        std::span<const particle::D4GameDecal> decals;
    };

    /// What a frame gives the pass besides the device.
    struct Frame {
        /// The camera's, in renderer units: row vectors, the projection's depth 0 to 1.
        Matrix44f view = Matrix44f::identity();
        Matrix44f projection = Matrix44f::identity();
        /// The last frame's (D4PoseHistory::LastCamera).
        Matrix44f prevView = Matrix44f::identity();
        Matrix44f prevProjection = Matrix44f::identity();
        /// Renderer units per game unit.
        f32 units = 1.0f;
        i32 width = 0;
        i32 height = 0;
        /// Slot 151's value: what the tone map multiplies by.
        f32 exposure = 1.0f;
        f32 time = 0.0f;
        u32 anisotropy = 1;
        D4LightRig rig;
        std::span<const effects::D4WorldLight> locals;
        D4TemporalFrame temporal; ///< D4GameView's.
        /// The dithers' (D4GameGBuffer::BlueNoiseFor); Invalid is its mean.
        gfx::TextureHandle blueNoise = gfx::TextureHandle::Invalid;
    };

    /// @param device the device, asked at each use: it can come and go.
    /// @param module the module's slots, D4GameGBuffer's.
    /// @param lights route B's lights, whose split-sum table and sky cube the
    ///        lit trails reflect with (zero before they are built).
    /// @param display route B's display map, whose grading table the UI
    ///        particle reads (zero before the first frame builds it).
    D4GameForward(std::function<gfx::IGFXDevice*()> device, D4RetailPrograms& module, const D4GameLights& lights,
                  const D4GameDisplay& display);
    ~D4GameForward();
    D4GameForward(const D4GameForward&) = delete;
    D4GameForward& operator=(const D4GameForward&) = delete;

    /// @brief Destroy every GPU object while the device is alive.
    void ReleaseGpu();

    /// @brief Whether the module draws a particle, trail, rope or decal of
    ///        @p m: its programs are both slots built for this device.
    bool Carries(const D4ParticleMaterial& m);
    /// @brief Upload @p pass's records for this frame and write the frame's
    ///        rows: every frame the module may draw in that pass, whether or
    ///        not it has records.
    void BeginFrame(Pass pass, const Streams& streams, const Frame& frame);
    /// @brief Draw one emitter's records out of this frame's stream of its
    ///        pass (ParticleMaterialDesc::d4Stage) over @p sceneDepth, the
    ///        scene's device depth (Invalid: none, the far plane); false when
    ///        it could not, logged once a material. A G-buffer draw takes the
    ///        G-buffer's targets, whatever @p targets says.
    bool Draw(gfx::IGFXCommandList* cmd, const particle::EmitterDrawList& dl, const D4ParticleTargets& targets,
              const model::Actor* owner, gfx::TextureHandle sceneDepth);
    /// @brief Clear the stencil bits a decal's mark takes, which the lights
    ///        leave set, before the first of a pass over the lit scene.
    void ClearDecalMarks(gfx::IGFXCommandList* cmd, const D4ParticleTargets& targets) {
        boxes_.Clear(cmd, targets);
    }
    /// @brief Draw a model's VFX surface through @p gbuffer's surface, streams
    ///        and pose; false when the module cannot, logged once a surface.
    bool DrawModel(gfx::IGFXCommandList* cmd, D4GameGBuffer& gbuffer, const render_detail::DrawItem& item,
                   const D4ParticleTargets& targets, gfx::TextureHandle sceneDepth);

private:
    struct PsoKey {
        u16 vs = 0, ps = 0; ///< the slots, D4RetailPrograms::Pair's indices
        i32 shader = -1;    ///< whose pass states the depth, stencil, culling and blends
        u32 pass = 0;
        particle::D4GameRecord record{}; ///< None: a model's record, which the vertex slot lays out
        D4ParticleTargets targets;
        bool gbuffer = false; ///< the G-buffer's targets, whatever `targets` says
        bool twoSided = false; ///< the look entry's
        bool mirrored = false;
        u8 decalStencil = 0; ///< D4ParticleMaterial's

        bool operator<(const PsoKey& o) const;
    };
    /// A pass's records for this frame.
    struct Records {
        StreamVertexBuffer billboards, trails;
        std::vector<particle::D4GameDecal> decals;
        bool ready = false;
    };

    bool Init();
    /// @p m: `key.shader`'s; @p vsFlags: the vertex slot's kD4Retail*, which
    /// lay a model's record out.
    gfx::PipelineHandle PipelineFor(const PsoKey& key, const D4GameMaterial& m, gfx::ShaderHandle vs,
                                    gfx::ShaderHandle ps, u8 vsFlags = 0);
    static Pass PassOf(particle::D4Stage stage);
    Records& RecordsOf(Pass pass) {
        return records_[static_cast<usize>(pass)];
    }
    gfx::SamplerHandle SamplerFor(i32 engineId);
    /// Bind what @p slot reads in @p stage: an SNO's texture from @p snos by
    /// register (Invalid reads zero), an engine texture by its kind.
    void BindStage(gfx::IGFXCommandList* cmd, gfx::ShaderStage stage, const D4RetailSlot& slot,
                   const std::vector<D4GameTexture>& kinds, std::span<const gfx::TextureHandle> snos,
                   const std::vector<i32>& samplers, gfx::TextureHandle sceneDepth);
    /// Log @p why once for @p key: a particle material, or @p shader's surface.
    bool Refuse(const void* key, const char* why, const char* shader = nullptr);

    std::function<gfx::IGFXDevice*()> device_;
    D4RetailPrograms& module_;
    const D4GameLights& lights_;
    const D4GameDisplay& display_;
    bool initTried_ = false;
    Frame frame_;
    /// The frame in the game's units.
    D4GameView gameView_;
    std::array<Records, 4> records_;
    D4DecalBoxes boxes_;
    /// b0 and b2 once a pass, b1 once a draw; b2 once a decal.
    gfx::BufferHandle cbStatic_ = gfx::BufferHandle::Invalid;
    gfx::BufferHandle cbDraw_ = gfx::BufferHandle::Invalid;
    gfx::BufferHandle cbLights_ = gfx::BufferHandle::Invalid;
    gfx::BufferHandle cbDecal_ = gfx::BufferHandle::Invalid;
    gfx::TextureHandle exposure_ = gfx::TextureHandle::Invalid;
    f32 exposureValue_ = -1.0f;
    /// What a register with nothing shipped reads: zero, flat or a cube; ones
    /// (the far plane's depth, the navmesh everywhere); a clear froxel volume;
    /// the engine's noise; the G-buffer pass's blue noise and pigment.
    gfx::TextureHandle zero_ = gfx::TextureHandle::Invalid;
    gfx::TextureHandle zeroCube_ = gfx::TextureHandle::Invalid;
    gfx::TextureHandle ones_ = gfx::TextureHandle::Invalid;
    gfx::TextureHandle volume_ = gfx::TextureHandle::Invalid;
    gfx::TextureHandle noise_ = gfx::TextureHandle::Invalid;
    gfx::TextureHandle meanNoise_ = gfx::TextureHandle::Invalid;
    gfx::TextureHandle pigment_ = gfx::TextureHandle::Invalid;
    std::map<PsoKey, gfx::PipelineHandle> pipelines_;
    std::map<i32, gfx::SamplerHandle> samplers_;
    u32 samplerAnisotropy_ = 0;
    std::set<const void*> refused_;
};

} // namespace whiteout::flakes::renderer::profiles::diablo4
