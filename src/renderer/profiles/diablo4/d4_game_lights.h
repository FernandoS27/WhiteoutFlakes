#pragma once

// D4GameLights — route B's lights (D4_ROUTE_B_PLAN.md P13).
//
// The game's deferred light programs over route B's G-buffer, in the game's
// order (§10.2 §3), into its light buffer: RGBA16F, cleared to (0,0,0,1),
// unexposed as route A's scene is. The lights are route A's (D4LightRig and
// the effects' lights), packed as the game packs its own:
//   - the global probe (`gbuffer_light_ibl_env`) samples a cube of the rig's
//     sky/ground hemisphere at one mip, as route A evaluates it at every
//     roughness, through the split sum `ibl_splitsum_generate` makes once;
//   - the ambient (`gbuffer_light_ibl_env_sh`) reads the hemisphere as the
//     game's L1 SH, into a target of its own at full resolution (the game's is
//     half), which `PostFX Ambient Upscale`'s full-resolution twin adds with
//     the G-buffer's emission (d4_game_lights.slang);
//   - the sun (`gbuffer_light_dir_shadow_cascade`) reads route A's key-light
//     map as its one cascade;
//   - the hero lights are the character lights (`gbuffer_light_monster_cyl`)
//     on the hero set's stencil, 0x21, their cylinder unbounded;
//   - the effects' lights are `gbuffer_light_point`, `_spot` and `_capsule`.
// A light's stencil bit 0x01, and the probes' 0x02, are set over every pixel
// route B drew rather than by volumes: the same result, slower. The lights
// read device depth from an R32_FLOAT copy, as the game's do.
//
// Composite then lays the light buffer into the scene pass, with route B's
// depth in the scene's projection, before route A's opaque draws.
//
// Off D3D12, or on it under WDX_D4_MODULE, our own exact programs run each of
// these (d4_retail_programs.h, D4_EXACT_SHADERS_PLAN.md P21): the same rows,
// packed in the module's three buffers, on the engine's bindings.

#include "gfx/gfx.h"
#include "renderer/profiles/diablo4/d4_game_constants.h"
#include "renderer/profiles/diablo4/d4_light_rig.h"
#include "whiteout/flakes/types.h"

#include <functional>
#include <map>
#include <span>
#include <tuple>

namespace whiteout::flakes::renderer::effects {
struct D4WorldLight;
}

namespace whiteout::flakes::renderer::profiles::diablo4 {

class D4GameGBuffer;
struct D4GameLightPrograms;
struct D4GameScreenProgram;
class D4RetailPrograms;

/// What D4PackLight laid.
enum class D4LightKind : u8 { None, Point, Spot, Capsule };

/// @brief Effect light @p l as its packer lays it in CBLights (§10.2 §5.2-5.4),
///        in @p view's space in the game's metres: point @p index at 199 + 4
///        @p index, spot @p index at 383 + 7 @p index, the capsule at 698. The
///        deferred lights draw one at a time at index 0; the forward pass
///        lists them. None, nothing written, for a light that reaches nothing.
D4LightKind D4PackLight(D4CbLights& cb, const effects::D4WorldLight& l, const Matrix44f& view, u32 index);

class D4GameLights {
public:
    static constexpr gfx::Format kLightFormat = gfx::Format::R16G16B16A16_FLOAT;

    /// What a frame lights with, world space.
    struct Frame {
        D4LightRig rig;
        /// The direct lights reach the pixels a hero's draws marked (0x20),
        /// and a monster's (0x80).
        bool actorLights = true;
        /// The key light's map, world to its NDC (depth 0 to 1); none leaves
        /// the sun unshadowed.
        gfx::TextureHandle shadowMap = gfx::TextureHandle::Invalid;
        Matrix44f worldToShadow = Matrix44f::identity();
        f32 shadowHalfExtent = 0.0f;
        i32 shadowResolution = 0;
        std::span<const effects::D4WorldLight> locals;
    };

    /// @param device the device, asked at each use: it can come and go.
    explicit D4GameLights(std::function<gfx::IGFXDevice*()> device);
    ~D4GameLights();
    D4GameLights(const D4GameLights&) = delete;
    D4GameLights& operator=(const D4GameLights&) = delete;

    /// @brief Destroy every GPU object while the device is alive.
    void ReleaseGpu();

    /// @brief Light what @p gbuffer drew this frame with @p programs, the game's
    ///        own or, given @p module, its slots; false, the light buffer stale,
    ///        when nothing could run.
    bool Draw(const D4GameGBuffer& gbuffer, const D4GameLightPrograms& programs, const Frame& frame,
              D4RetailPrograms* module = nullptr);

    gfx::TextureHandle LightBuffer() const {
        return light_;
    }
    /// The ambient target, before its add.
    gfx::TextureHandle Ambient() const {
        return ambient_;
    }
    /// The device depth the programs read (R32_FLOAT).
    gfx::TextureHandle DepthCopy() const {
        return depthCopy_;
    }
    /// The split-sum table (slot 19) and the sky's cube (the probe, slot 9),
    /// turned to the rig and at its strength;
    /// Invalid before a draw has built them.
    gfx::TextureHandle SplitSum() const {
        return splitSum_;
    }
    gfx::TextureHandle Environment() const {
        return environment_;
    }

    /// The open scene pass's attachments, as its pipelines declare them.
    struct SceneTarget {
        gfx::Format color = gfx::Format::Unknown;
        /// 2: linear depth and the view normal (route A's MRT); 0: colour alone.
        u32 extraCount = 0;
        gfx::Format extra[2] = {gfx::Format::Unknown, gfx::Format::Unknown};
        gfx::Format depth = gfx::Format::Unknown;
    };
    /// @brief Lay the last Draw's light buffer into the open scene pass where
    ///        route B drew, its depth in @p sceneProjection's terms (the
    ///        scene's left-handed view of the same camera); then the decals on
    ///        its ground (D4GameGBuffer::GroundCover) over what is there, by how
    ///        much they cover, in colour alone. False when there is nothing to
    ///        lay or the target cannot take it.
    bool Composite(const D4GameGBuffer& gbuffer, const SceneTarget& target, const Matrix44f& sceneProjection);

private:
    /// Monster is the Character program on a monster's marks.
    enum class Program : u8 { SplitSum, IblEnv, IblEnvSh, Sun, Character, Monster, Point, Spot, Capsule };

    bool Init(bool module);
    void MakeTargets(i32 width, i32 height);
    void DestroyTargets();
    gfx::PipelineHandle PipelineFor(Program which, const D4GameScreenProgram& p);
    gfx::PipelineHandle FlakesPipeline(gfx::ShaderHandle ps, gfx::Format color, u32 variant);
    /// The composite into @p target, or the ground's.
    gfx::PipelineHandle CompositePipeline(const SceneTarget& target, bool ground);
    gfx::SamplerHandle SamplerFor(i32 engineId);
    bool MakeSplitSum(const D4GameScreenProgram& p);
    void MakeEnvironment(const D4LightRig& rig);

    std::function<gfx::IGFXDevice*()> device_;
    bool initTried_ = false;
    const D4GameLightPrograms* builtFor_ = nullptr;
    /// This frame's module; null runs the game's programs.
    D4RetailPrograms* module_ = nullptr;
    bool builtModule_ = false;
    i32 width_ = 0;
    i32 height_ = 0;
    gfx::TextureHandle light_ = gfx::TextureHandle::Invalid;
    gfx::TextureHandle ambient_ = gfx::TextureHandle::Invalid;
    gfx::TextureHandle depthCopy_ = gfx::TextureHandle::Invalid;
    gfx::TextureHandle splitSum_ = gfx::TextureHandle::Invalid;
    gfx::TextureHandle hammersley_ = gfx::TextureHandle::Invalid;
    /// The weather's cube, and environment_ as it is turned from it.
    gfx::TextureHandle sky_ = gfx::TextureHandle::Invalid;
    std::shared_ptr<const D4SkyCube> skyOf_;
    gfx::TextureHandle environment_ = gfx::TextureHandle::Invalid;
    f32 environmentTurn_ = 0.0f;
    Vector3f environmentScale_{-1.0f, -1.0f, -1.0f};
    /// 1 x 1 white: the cloud layers.
    gfx::TextureHandle white_ = gfx::TextureHandle::Invalid;
    /// 1 x 1 at the far plane: the cascade when there is no map. A depth
    /// texture, the only kind Metal and WebGPU compare against.
    gfx::TextureHandle noCascade_ = gfx::TextureHandle::Invalid;
    /// b0, b1, b4 and b7, written once a light draw.
    gfx::BufferHandle cbStatic_ = gfx::BufferHandle::Invalid;
    gfx::BufferHandle cbCommon_ = gfx::BufferHandle::Invalid;
    gfx::BufferHandle cbOther_ = gfx::BufferHandle::Invalid;
    gfx::BufferHandle cbLights_ = gfx::BufferHandle::Invalid;
    /// The module's b1: b1 and b4 in D4ModuleDrawCb.
    gfx::BufferHandle cbDraw_ = gfx::BufferHandle::Invalid;
    gfx::BufferHandle compositeCb_ = gfx::BufferHandle::Invalid;
    gfx::BufferHandle skyCb_ = gfx::BufferHandle::Invalid;
    std::map<Program, gfx::PipelineHandle> pipelines_;
    /// The game's programs' shaders; the module's are its bundles'.
    std::map<Program, std::pair<gfx::ShaderHandle, gfx::ShaderHandle>> programShaders_;
    std::map<std::tuple<gfx::ShaderHandle, gfx::Format, u32>, gfx::PipelineHandle> flakesPipelines_;
    std::map<i32, gfx::SamplerHandle> samplers_;
    gfx::ShaderHandle vsScreen_ = gfx::ShaderHandle::Invalid;
    gfx::ShaderHandle psMark_ = gfx::ShaderHandle::Invalid;
    gfx::ShaderHandle psDepthCopy_ = gfx::ShaderHandle::Invalid;
    gfx::ShaderHandle psAmbient_ = gfx::ShaderHandle::Invalid;
    gfx::ShaderHandle psComposite_ = gfx::ShaderHandle::Invalid;
    gfx::ShaderHandle psCompositeMrt_ = gfx::ShaderHandle::Invalid;
    gfx::ShaderHandle psCompositeGround_ = gfx::ShaderHandle::Invalid;
    gfx::ShaderHandle psSkyTurn_ = gfx::ShaderHandle::Invalid;
    bool drawn_ = false;
};

} // namespace whiteout::flakes::renderer::profiles::diablo4
