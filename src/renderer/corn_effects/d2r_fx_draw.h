#pragma once

// Draws a Diablo II Resurrected effect's batch with d2r_fx.slang: cornflakes'
// quads in the shared corn stream, beside them the material's per-particle
// inputs (D2rFxVertex), one pipeline per output mode. A Mesh renderer's
// particles draw its `.model`, read once per path. Owned by the corn service
// with its shared buffers.

#include "renderer/assets/asset_claim.h"
#include "../gfx/gfx.h"
#include "renderer/corn_effects/corn_effects_gfx_backend.h"
#include "whiteout/flakes/types.h"

#include <whiteout/models/d2r/animation.h>
#include <whiteout/models/d2r/skeleton.h>

#include <map>
#include <string>
#include <tuple>
#include <vector>

namespace whiteout::flakes::renderer::corn_effects {

class CornEffectsMeshProvider;

/// The lights D2R's effects hold this frame, as d2r_standard.slang and
/// d2r_fx.slang both read them: past 16 the strongest, their radiance in the
/// viewer's units (CornEffectsService::D2rLights).
struct D2rFxLights {
    static constexpr u32 kMax = 16;
    Vector4f info = {0, 0, 0, 0}; ///< .x the count
    Vector4f pos[kMax] = {};      ///< .xyz world, .w range
    Vector4f color[kMax] = {};    ///< .rgb radiance, .w falloff exponent
    Vector4f falloff[kMax] = {};  ///< .x 0.092903 x feet per unit, squared
};

class D2rFxDraw {
public:
    struct Streams {
        gfx::BufferHandle quads = gfx::BufferHandle::Invalid; ///< CornEffectsVertex
        gfx::BufferHandle inputs = gfx::BufferHandle::Invalid; ///< D2rFxVertex, index-parallel
        gfx::BufferHandle indices = gfx::BufferHandle::Invalid;
        u32 baseVertex = 0;
        u32 baseIndex = 0;
    };
    void Draw(const CornEffectsGfxBackend& backend, const Streams& streams, const CornEffectsFrameInputs& frame,
              const CornEffectsGfxBackend::Init& init, CornEffectsMeshProvider& meshes);
    /// The scene's lights the lit, liquid and decal programs read (b3), once a
    /// frame before its draws.
    void SetLights(gfx::IGFXDevice* device, const CornEffectsFrameInputs& frame, const D2rFxLights& lights);
    void Release(gfx::IGFXDevice* device);
    /// The models' albedo slots, which outlive no asset manager: before it goes.
    void DropTextures();

private:
    // A `.model`'s triangles, its meshes one after another; a group per
    // material, with that material's albedo for a Standard mesh.
    struct Model {
        gfx::BufferHandle vb = gfx::BufferHandle::Invalid;
        gfx::BufferHandle ib = gfx::BufferHandle::Invalid;
        bool colored = false;
        /// Its skin, where a mesh has one: four bones and weights a vertex,
        /// the bones indices into `bones` (0 the identity, a rigid mesh's).
        gfx::BufferHandle skinVb = gfx::BufferHandle::Invalid;
        std::vector<std::string> bones;
        struct Group {
            u32 firstIndex = 0;
            u32 indexCount = 0;
            std::string albedo;
            assets::AssetClaim albedoMap;
            bool albedoTried = false;
        };
        std::vector<Group> groups;
    };

    // An animated mesh's skeleton and clip (Animation.Skeleton, .AnimationFile),
    // read once a pair; `ok` false when either does not read.
    struct Anim {
        bool ok = false;
        ::whiteout::models::d2r::Skeleton skeleton;
        ::whiteout::models::d2r::AnimationSet set;
        u32 clip = 0;
        std::vector<i32> binding; ///< Per skeleton bone, the clip's track.
        f32 duration = 0.0f;
        std::map<std::string, std::vector<u32>> modelBones; ///< By model path: its bones' skeleton bones.
    };
    Anim* AnimOf(const std::string& skeleton, const std::string& file, CornEffectsMeshProvider& meshes);
    /// The palette (three transposed rows a bone) of @p model under @p anim at
    /// @p seconds into its clip, as the mesh draws it.
    bool FillBones(gfx::IGFXDevice* device, Anim& anim, const std::string& modelPath, const Model& model, f32 seconds,
                   bool looping);

    bool Init(gfx::IGFXDevice* device);
    gfx::PipelineHandle Pipeline(gfx::IGFXDevice* device, u32 mode, bool liquid, const CornEffectsFrameInputs& frame);
    gfx::PipelineHandle MeshPipeline(gfx::IGFXDevice* device, u32 mode, bool cull, bool liquid, bool skinned,
                                     const CornEffectsFrameInputs& frame);
    /// Binds the material's maps past the billboard's own (t10 on).
    void BindExtraMaps(gfx::IGFXCommandList* cmd, const CornEffectsGfxBackend::D2rFxState& st,
                       const CornEffectsGfxBackend::Init& init) const;
    Model* ModelOf(gfx::IGFXDevice* device, const std::string& path, CornEffectsMeshProvider& meshes);
    void DrawMeshes(const CornEffectsGfxBackend& backend, const CornEffectsFrameInputs& frame,
                    const CornEffectsGfxBackend::Init& init, CornEffectsMeshProvider& meshes);
    gfx::PipelineHandle DecalPipeline(gfx::IGFXDevice* device, const CornEffectsFrameInputs& frame);
    void DrawDecals(const CornEffectsGfxBackend& backend, const CornEffectsFrameInputs& frame,
                    const CornEffectsGfxBackend::Init& init);

    bool tried_ = false;
    gfx::ShaderHandle vs_ = gfx::ShaderHandle::Invalid;
    gfx::ShaderHandle meshVs_ = gfx::ShaderHandle::Invalid;
    gfx::ShaderHandle meshSkinnedVs_ = gfx::ShaderHandle::Invalid;
    gfx::BufferHandle bonesCb_ = gfx::BufferHandle::Invalid;
    std::map<std::pair<std::string, std::string>, Anim> anims_;
    gfx::ShaderHandle ps_ = gfx::ShaderHandle::Invalid;
    gfx::ShaderHandle liquidPs_ = gfx::ShaderHandle::Invalid;
    gfx::BufferHandle lightCb_ = gfx::BufferHandle::Invalid;
    gfx::ShaderHandle decalVs_ = gfx::ShaderHandle::Invalid;
    gfx::ShaderHandle decalPs_ = gfx::ShaderHandle::Invalid;
    gfx::BufferHandle decalCb_ = gfx::BufferHandle::Invalid;
    std::map<std::tuple<gfx::Format, gfx::Format, u32>, gfx::PipelineHandle> decalPipelines_;
    gfx::BufferHandle cb_ = gfx::BufferHandle::Invalid;
    gfx::BufferHandle meshCb_ = gfx::BufferHandle::Invalid;
    std::map<std::tuple<u32, bool, gfx::Format, gfx::Format, u32>, gfx::PipelineHandle> pipelines_;
    std::map<std::tuple<u32, bool, bool, bool, gfx::Format, gfx::Format, u32>, gfx::PipelineHandle> meshPipelines_;
    std::map<std::string, Model> models_; ///< By path; a model that does not read stays empty.
};

} // namespace whiteout::flakes::renderer::corn_effects
