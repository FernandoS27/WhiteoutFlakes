// ============================================================================
// RenderPipeline — extracted from RenderService.
//
// Owns the GPU device, render targets, line/BLS/tonemap pipelines, IBL probe
// state, and the per-frame submission loop. Reaches back into
// RenderService::Impl directly via friend access for scene-side state
// (actors, particles, splats, samplers, textures, settings) — same pattern
// FrameTicker / ModelLoader use (see render_service_impl.h).
// ============================================================================

#include "bls/bls_cb_layout.h"
#include "bls/bls_draw_helpers.h"
#include "bls/bls_frame.h"
#include "bls/bls_mat_params.h"
#include "bls/layer_material.h"
#include "bls/bls_program.h"
#include "bls/bls_pso_builder.h"
#include "bls/bls_pso_trace.h"
#include "bls/bls_shader_cache.h"
#include "bls/scoped_cb.h"
#include "compiled_shaders.h"
#include "constants.h"
#include "debug/debug_renderer.h"
#include "debug/draw_trace_hooks.h"
#include "ibl/env_probe.h"
#include "ibl/split_sum.h"
#include "core/d4_display.h"
#include "core/render_detail.h"
#include "core/surface_pass_base.h"
#include "core/tonemap_math.h"
#include "renderer/profiles/wc3/wc3_profile.h"
#if WDX_ENABLE_M2
#include "renderer/profiles/wow/wmo_cull.h"
#include "renderer/profiles/wow/wow_profile.h"
#endif
#if WDX_ENABLE_M3
#include "renderer/model/model_loader.h"
#include "renderer/profiles/sc2_heroes/sc2_heroes_profile.h"
#include "renderer/profiles/sc2_heroes/m3_surface_table.h"
#include "renderer/profiles/sc2_heroes/sc2_light_rig.h"
#include "renderer/profiles/sc2_heroes/sc2_local_lights.h"
#include "renderer/sc2/sc2_splat.h"
#endif
#if WDX_ENABLE_D3
#include "renderer/profiles/diablo3/diablo3_profile.h"
#endif
#if WDX_ENABLE_D2R
#include "renderer/profiles/diablo2r/diablo2r_profile.h"
#endif
#if WDX_ENABLE_OVERWATCH
#include "io/ow/ow_asset_cache.h"
#include "renderer/model/model_loader.h"
#include "renderer/profiles/overwatch/overwatch_profile.h"
#endif
#if WDX_ENABLE_D4
#include "renderer/effects/d4_effect_light.h"
#include "renderer/profiles/diablo4/d4_game_display.h"
#include "renderer/profiles/diablo4/d4_game_forward.h"
#include "renderer/profiles/diablo4/d4_game_gbuffer.h"
#include "renderer/profiles/diablo4/d4_game_lights.h"
#include "renderer/profiles/diablo4/d4_game_programs.h"
#include "renderer/profiles/diablo4/d4_game_ripples.h"
#include "renderer/profiles/diablo4/d4_game_screen_vectors.h"
#include "renderer/profiles/diablo4/d4_pose_history.h"
#include "renderer/profiles/diablo4/d4_standard_shading.h"
#include "renderer/particle/base/rnd_seed.h"
#include "renderer/profiles/diablo4/d4_surface_table.h"
#include "renderer/profiles/diablo4/d4_weather_light.h"
#include "renderer/profiles/diablo4/diablo4_profile.h"
#endif
#include "renderer/profiles/wc3/wc3_shading.h"
#include "renderer/profiles/wc3/wc3_sun.h"
#include "renderer/profiles/wow/wow_soft_fade.h"
#include "renderer/shading/surface_pass.h"
#include "renderer/assets/asset_manager.h"
#include "renderer/assets/replaceable_texture_manager.h"
#include "renderer/assets/sampler_asset_manager.h"
#include "renderer/assets/texture_asset_manager.h"
#include "whiteout/flakes/event_data.h"
#include "renderer/corn_effects/corn_effects_gfx_backend.h"
#include "renderer/corn_effects/corn_effects_service.h"
#include "renderer/dof/dof_service.h"
#include "renderer/refraction/refraction_service.h"
#include "renderer/gtao/gtao_service.h"
#include "renderer/model/model_template.h"
#include "renderer/model/model_template_manager.h"
#include "renderer/perf_zone.h"
#include "renderer/physics/ground_plane.h"
#include "renderer/post_process/post_process_service.h"
#include "renderer/render_pipeline.h"
#include "renderer/render_pipeline_impl.h"
#include "renderer/render_service.h"
#include "renderer/render_service_impl.h"
#include "renderer/scene_manager.h"
#include "renderer/sc2/sc2_screen_particles.h"
#include "renderer/sc2/sc2_world_vertex.h"
#include "shadow/shadow_pass.h"
#include "whiteout/flakes/util/team_glow_data.h"

#include <whiteout/models/m3/vertex_encoding.h>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <functional>
#include <initializer_list>
#include <numbers>

namespace whiteout::flakes::renderer {

using namespace ::whiteout::flakes::renderer::model;
using namespace ::whiteout::flakes::renderer::effects;

namespace {

// A CPU-written vertex buffer grown by doubling to a cap and never shrunk:
// an effect stream changes size every frame, and exact-size growth churned a
// fresh buffer each time. Nothing to upload leaves the buffer as it was.
void UploadGrowing(gfx::IGFXDevice& dev, gfx::BufferHandle& vb, i32& capacity, const void* data,
                   i32 count, u32 stride, i32 floor, i32 ceiling, u32 ringSlots = 4) {
    if (count <= 0)
        return;
    if (vb == gfx::BufferHandle::Invalid || count > capacity) {
        dev.Destroy(vb);
        const i32 doubled = (std::max)(capacity * 2, floor);
        const i32 size = (std::max)(count, (std::min)(doubled, ceiling));
        gfx::BufferDesc bd;
        bd.size = static_cast<u32>(stride * static_cast<u32>(size));
        bd.usage = gfx::BufferUsage::Vertex | gfx::BufferUsage::CpuWritable;
        bd.ringSlotsHint = ringSlots;
        vb = dev.CreateBuffer(bd);
        capacity = size;
    }
    if (void* mapped = dev.MapBuffer(vb)) {
        memcpy(mapped, data, static_cast<std::size_t>(stride) * static_cast<std::size_t>(count));
        dev.UnmapBuffer(vb);
    }
}

#if WDX_ENABLE_M3
// Whether a view-space sphere reaches into @p proj's sides (its near and far
// ends are not asked).
bool SphereInView(const Matrix44f& proj, const Vector3f& center, f32 radius) {
    const auto outside = [&](i32 axis, f32 sign) {
        const auto k = [&](i32 row) { return proj.data[row][3] + sign * proj.data[row][axis]; };
        const Vector3f n{k(0), k(1), k(2)};
        const f32 len = std::sqrt(n.x * n.x + n.y * n.y + n.z * n.z);
        return n.x * center.x + n.y * center.y + n.z * center.z + k(3) < -radius * len;
    };
    return !outside(0, 1.0f) && !outside(0, -1.0f) && !outside(1, 1.0f) && !outside(1, -1.0f);
}
#endif

// The camera 12.1's sort keys read, in @p storage, or null when the profile
// sorts the Warcraft III way.
const render_detail::M2SortCamera* M2SortCameraFor(const core::IRenderProfile& profile,
                                                   const Camera& cam,
                                                   render_detail::M2SortCamera& storage) {
    if (profile.DrawSort() != core::DrawSortRule::M2)
        return nullptr;
    storage.position = cam.GetSource();
    Vector3f f = cam.GetTarget() - cam.GetSource();
    const f32 len = std::sqrt(f.x * f.x + f.y * f.y + f.z * f.z);
    if (len > 0.0f)
        f = {f.x / len, f.y / len, f.z / len};
    storage.forward = f;
    return &storage;
}

// Drop the _SRGB qualifier from a colour format. The SD (classic WC3) path is
// gamma-space: it samples textures raw and writes gamma values, so its RTV must
// be a plain UNORM view (no linear→sRGB encode on write). Returns the format
// unchanged when it has no _SRGB variant.
gfx::Format StripSrgb(gfx::Format f) {
    switch (f) {
    case gfx::Format::R8G8B8A8_UNORM_SRGB:
        return gfx::Format::R8G8B8A8_UNORM;
    case gfx::Format::B8G8R8A8_UNORM_SRGB:
        return gfx::Format::B8G8R8A8_UNORM;
    default:
        return f;
    }
}

#if WDX_ENABLE_D4
// A Diablo IV particle's draw in the trace, in the pass its context names.
void TraceD4Particle(const particle::EmitterDrawList& dl, u32 rootActor) {
    debug::TraceDraw d;
    d.shadingModel = static_cast<u8>(debug::TraceShadingModel::D4Particle);
    d.actor.rootActor = rootActor;
    d.actor.emitterId = dl.emitterId;
    d.vertexCount = dl.vertexCount;
    for (i32 i = 0; i < debug::kTraceTexSlots; ++i)
        d.texIds[i] = dl.material.d4->textures[static_cast<usize>(i)];
    d.streamMask = debug::kStreamBase;
    debug::RecordProducerDraw(d);
}

// Each layer of decals by sort priority, then far to near (`sub_140C97940`).
void SortD4Decals(std::vector<particle::EmitterDrawList>& draws, const Vector3f& eye) {
    const auto distance = [&](const particle::EmitterDrawList& dl) {
        const Vector3f d{dl.worldOrigin.x - eye.x, dl.worldOrigin.y - eye.y, dl.worldOrigin.z - eye.z};
        return d.x * d.x + d.y * d.y + d.z * d.z;
    };
    const auto isDecal = [](const particle::EmitterDrawList& dl) {
        return dl.material.d4 && (dl.material.d4->block.layer == 15 || dl.material.d4->block.layer == 3);
    };
    const auto decals = std::stable_partition(draws.begin(), draws.end(),
                                              [&](const particle::EmitterDrawList& dl) { return !isDecal(dl); });
    std::stable_sort(decals, draws.end(),
                     [&](const particle::EmitterDrawList& a, const particle::EmitterDrawList& b) {
                         return a.priorityPlane != b.priorityPlane ? a.priorityPlane < b.priorityPlane
                                                                   : distance(a) > distance(b);
                     });
}

// The module's frame for its effect passes, which @p locals outlives.
profiles::diablo4::D4GameForward::Frame D4ModuleFrame(const Camera& camera, i32 width, i32 height, f32 units,
                                                       f32 exposure, f32 time, u32 anisotropy,
                                                       std::span<const effects::D4WorldLight> locals,
                                                       const profiles::diablo4::D4PoseHistory& history,
                                                       const profiles::diablo4::D4LightRig& rig,
                                                       const profiles::diablo4::D4TemporalFrame& temporal,
                                                       gfx::TextureHandle blueNoise) {
    profiles::diablo4::D4GameForward::Frame f;
    f.view = camera.GetViewMatrix();
    f.projection = camera.ProjectionRH(height > 0 ? static_cast<f32>(width) / static_cast<f32>(height) : 1.0f);
    f.prevView = history.LastCamera().view;
    f.prevProjection = history.LastCamera().projection;
    f.units = units;
    f.width = width;
    f.height = height;
    f.exposure = exposure;
    f.time = time;
    f.anisotropy = anisotropy;
    f.rig = rig;
    f.locals = locals;
    f.temporal = temporal;
    f.blueNoise = blueNoise;
    return f;
}

// The weather's map from the scene to the display, at the frame's exposure.
profiles::diablo4::D4GameDisplay::Tone D4Tone(f32 exposure, const profiles::diablo4::D4WeatherLight& weather) {
    return {exposure, weather.whiteLevel, weather.grading};
}
#endif
} // namespace
using namespace ::whiteout::flakes::renderer::assets;
using namespace ::whiteout::flakes::renderer::particle;
using namespace ::whiteout::flakes::renderer::bls;
using namespace ::whiteout::flakes::renderer::shadow;
using namespace ::whiteout::flakes::renderer::ibl;
using namespace ::whiteout::flakes::renderer::debug;
using namespace ::whiteout::flakes::renderer::render_detail;

RenderPipeline::RenderPipeline(RenderService& rs) : rs_(rs), impl_(std::make_unique<Impl>()) {}

RenderPipeline::~RenderPipeline() = default;

bool RenderPipeline::IsDeviceReady() const {
    return impl_->gfx_ != nullptr;
}
void RenderPipeline::SetPrimaryTarget(RenderTargetId id) {
    impl_->primaryTargetId_ = id;
    // Snap pipeline-wide width_/height_ to whatever the newly-primary
    // target reports. Without this, a host that creates several targets
    // before picking one primary would keep stale dimensions.
    if (auto it = impl_->targets_.find(id); it != impl_->targets_.end()) {
        impl_->width_ = it->second.outputWidth;
        impl_->height_ = it->second.outputHeight;
    }
}

gfx::IGFXDevice* RenderPipeline::Gfx() {
    return impl_->gfx_.get();
}
const gfx::IGFXDevice* RenderPipeline::Gfx() const {
    return impl_->gfx_.get();
}

bool RenderPipeline::SceneIsTonemapped() const {
    return impl_->frameDebug_.tonemap && core::IsHdrSceneFormat(SceneTargetFormat());
}

gfx::TextureHandle RenderPipeline::FrameSoftDepth() const {
    return impl_->frameSoftDepth_;
}

RenderPipeline::KeyShadowCascade RenderPipeline::FrameKeyShadow() const {
    KeyShadowCascade c;
#if WDX_ENABLE_M3
    if (impl_->frameSc2ShadowOn_ && impl_->sc2ScreenMask_) {
        const auto& f = impl_->frameSc2Shadow_;
        c.map = impl_->sc2ScreenMask_->ShadowMap();
        c.worldToShadow = f.view * f.proj;
        c.halfExtent = f.halfExtent;
        c.radius = impl_->frameSc2ShadowRadius_;
        c.bias = impl_->frameSc2ShadowBias_;
    }
#endif
#if WDX_ENABLE_D2R
    if (impl_->frameD2rShadowOn_ && impl_->d2rShading_) {
        const auto& f = impl_->frameD2rShadow_;
        c.map = impl_->d2rShading_->ShadowMap();
        c.worldToShadow = f.view * f.proj;
        c.halfExtent = f.halfExtent;
    }
#endif
#if WDX_ENABLE_OVERWATCH
    if (impl_->frameOwShadowOn_ && impl_->owShading_) {
        const auto& f = impl_->frameOwShadow_;
        c.map = impl_->owShading_->ShadowMap();
        c.worldToShadow = f.view * f.proj;
        c.halfExtent = f.halfExtent;
    }
#endif
#if WDX_ENABLE_D4
    if (impl_->frameD4ShadowOn_ && impl_->d4Shading_) {
        const auto& f = impl_->frameD4Shadow_;
        c.map = impl_->d4Shading_->ShadowMap();
        c.worldToShadow = f.view * f.proj;
        c.halfExtent = f.halfExtent;
    }
#endif
    return c;
}

bls::BlsShaderCache* RenderPipeline::ShaderCache() {
    return impl_->blsShaderCache_.get();
}

#if WDX_ENABLE_D4
profiles::diablo4::D4LightRig RenderPipeline::D4Rig() {
    const Camera& camera = FrameCamera();
    return profiles::diablo4::D4ViewerLightRig(camera.GetSource(), camera.GetTarget(),
                                               rs_.Loader().D4WeatherLightNow());
}
#endif

RenderPipeline::Impl::Sc2GradeMap& RenderPipeline::Impl::Sc2GradeFor(const core::Sc2Grade& grade) {
    constexpr usize kKept = 4;
    auto at = std::find_if(sc2Grades_.begin(), sc2Grades_.end(),
                           [&](const Sc2GradeMap& kept) { return kept.table->grade == grade; });
    if (at == sc2Grades_.end()) {
        if (sc2Grades_.size() >= kKept) {
            gfx_->Destroy(sc2Grades_.back().texture);
            sc2Grades_.pop_back();
        }
        at = sc2Grades_.insert(sc2Grades_.end(), {std::make_unique<core::Sc2GradeTable>(grade)});
    }
    std::rotate(sc2Grades_.begin(), at, at + 1);
    return sc2Grades_.front();
}

core::DisplayCurve RenderPipeline::FrameDisplayCurve() {
    const f32 exposure = rs_.Settings().GetTonemapExposure();
    core::DisplayCurve c = core::DisplayCurve::Aces(exposure);
    core::IRenderProfile& profile = ActiveProfile();
    if (profile.Tonemap() == core::TonemapRule::Linear)
        c.kind = core::DisplayCurve::Kind::Linear;
    // The game's own exposure goes with its curve, and is 1 where that is off.
    else if (profile.Bloom() == core::BloomRule::Wc3 && rs_.Wc3Post().tonemap)
        c.exposure = exposure * rs_.Wc3Post().exposure;
    if (profile.Tonemap() == core::TonemapRule::D2r)
        c.kind = core::DisplayCurve::Kind::D2r;
    if (profile.Tonemap() == core::TonemapRule::D4) {
        // The host's exposure scales the weather's, so its 1 is the game's look.
        c.kind = core::DisplayCurve::Kind::D4;
#if WDX_ENABLE_D4
        const auto& weather = rs_.Loader().D4WeatherLightNow();
        c.exposure = weather.exposure * exposure;
        c.d4WhiteLevel = weather.whiteLevel;
        c.d4Clut = weather.grading ? &weather.grading->clut : nullptr;
#endif
    }
#if WDX_ENABLE_OVERWATCH
    if (profile.Tonemap() == core::TonemapRule::Ow) {
        const io::OwEnvironment& around = rs_.Loader().OwCache().Environment();
        const auto& tone = around.tone;
        c.kind = core::DisplayCurve::Kind::Ow;
        c.exposure = around.exposure * exposure;
        c.filmic = {tone.a, tone.b, tone.c, tone.d, tone.e, tone.f, tone.white,
                    std::pow(10.0f, 1.0f - 2.0f * around.contrast)};
    }
#endif
#if WDX_ENABLE_M3
    if (profile.Tonemap() == core::TonemapRule::Sc2) {
        // The host's exposure scales the rig's, so its 1 is the game's look.
        const auto& rig = rs_.Loader().Sc2LightRigs().Rig(rs_.Settings(), rs_.Scene().Sc2EventLight());
        c.kind = core::DisplayCurve::Kind::Sc2;
        c.exposure = rig.exposure * exposure;
        c.sc2Operator = rig.tonemapOperator;
        c.sc2WhitePoint = rig.whitePoint;
        c.sc2Contrast = rig.grade.contrast;
        c.sc2Grade = impl_->Sc2GradeFor(rig.grade).table.get();
        c.sc2SceneLinear = core::ShadesLinearLight(profile);
    }
#endif
    return c;
}

gfx::Format RenderPipeline::SceneTargetFormat() const {
    // The profile declares where the scene lands. For WC3 that is HD always,
    // and SD when the host opts into SceneHdrInSd (so SD geometry/particle
    // PSOs build for the HDR rtv and additive content rolls off through the
    // tonemap instead of clipping on the LDR swap chain) — Wc3SdProfile
    // already folds that flag into SceneColorFormat, so asking the profile is
    // an exact substitution for asking both. See RenderViewport.
    //
    // An offscreen gamma scene (Diablo III) is in the profile's own format.
    if (impl_->frameProfile_ && impl_->frameProfile_->OffscreenScene())
        return impl_->frameProfile_->SceneColorFormat();
    // Before the first frame there is no latched profile, so fall back to what
    // this read before the latch existed.
    const bool sceneToHdr =
        impl_->frameProfile_
            ? core::IsHdrSceneFormat(impl_->frameProfile_->SceneColorFormat())
            : (impl_->frameRenderMode_ == RenderMode::HD || rs_.EffectiveSceneHdrInSd());
    if (sceneToHdr)
        return kHdrSceneFormat;
    // SD mode renders directly to the swap-chain back buffer — PSO
    // rtvFormat must match its actual format. On most backends that's
    // R8G8B8A8_UNORM_SRGB (kSdSceneFormat); on WebGPU under Windows
    // Dawn-D3D12 the surface only exposes BGRA8 family, so the back
    // buffer is B8G8R8A8_UNORM_SRGB and PSOs need to be built for that.
    // Prefer the target currently being rendered (so per-viewport SD format
    // is correct even when several swap-chains with different formats
    // coexist), falling back to the primary outside a frame.
    if (impl_->gfx_) {
        const RenderTarget* t = impl_->activeTarget_;
        if (!t && impl_->primaryTargetId_ != 0) {
            auto it = impl_->targets_.find(impl_->primaryTargetId_);
            if (it != impl_->targets_.end())
                t = &it->second;
        }
        if (t && t->swap != gfx::SwapChainHandle::Invalid) {
            const gfx::Format swapFmt = impl_->gfx_->GetSwapChainFormat(t->swap);
            if (swapFmt != gfx::Format::Unknown)
                return StripSrgb(swapFmt);
        }
    }
    return kSdSceneFormat;
}

profiles::wc3::Wc3DebugPrograms& RenderPipeline::Wc3DebugPrograms() {
    if (!impl_->wc3DebugPrograms_)
        impl_->wc3DebugPrograms_ = std::make_unique<profiles::wc3::Wc3DebugPrograms>(Gfx());
    return *impl_->wc3DebugPrograms_;
}

mesh_overlay::MeshOverlayRenderer& RenderPipeline::MeshOverlay() {
    if (!impl_->meshOverlay_)
        impl_->meshOverlay_ = std::make_unique<mesh_overlay::MeshOverlayRenderer>(rs_);
    return *impl_->meshOverlay_;
}

gfx::Format RenderPipeline::CompositeColorFormat() {
    return core::IsHdrSceneFormat(LoadTimeProfile().SceneColorFormat())
               ? gfx::Format::R8G8B8A8_UNORM_SRGB
               : kSdSceneFormat;
}

bool RenderPipeline::HasIblProbes() const {
    return impl_->iblDayNightLoaded_ || impl_->iblProbeFromContent_;
}

void RenderPipeline::SetIblProbesPending(bool pending) {
    const bool landed = impl_->iblProbesPending_ && !pending;
    impl_->iblProbesPending_ = pending;
    if (landed && impl_->iblApplied_ && !HasIblProbes())
        rs_.Settings().MarkIblModeDirty();
}

gfx::Format RenderPipeline::DepthStencilFormat() const {
    return impl_->depthStencilFormat_;
}

u32 RenderPipeline::SceneExtraRtvFormats(gfx::Format out[3]) const {
    // LinearShading is the MRT question: runScenePass opens the three-
    // attachment G-buffer exactly when it is true. Note this is NOT the same
    // as "lands in the HDR target" — SceneHdrInSd routes SD colour through the
    // HDR target while keeping the single-attachment forward pass, and
    // Wc3SdProfile reports linear=false / format=HDR to say precisely that.
    const bool mrt = impl_->frameProfile_ ? impl_->frameProfile_->LinearShading()
                                          : (impl_->frameRenderMode_ == RenderMode::HD);
    if (!mrt)
        return 0;
    out[0] = kLinearDepthFormat;
    out[1] = kNormalBufferFormat;
    // The M3 sidecar attachment, present exactly when the frame profile
    // declares the slot — Sc2Heroes does, the WC3 profiles never will, so
    // their attachment count (and every recorded PSO trace) stays put.
    if (impl_->frameProfile_) {
        for (const auto& t : impl_->frameProfile_->TargetSet()) {
            if (t.slot == core::TargetSlot::GBufferDiffuse) {
                out[2] = kGBufferDiffuseFormat;
                return 3;
            }
        }
    }
    return 2;
}

RenderTarget* RenderPipeline::PrimaryTarget() {
    auto it = impl_->targets_.find(impl_->primaryTargetId_);
    return (it != impl_->targets_.end()) ? &it->second : nullptr;
}

i32 RenderPipeline::Width() const {
    return impl_->activeTarget_ ? impl_->activeTarget_->width : impl_->width_;
}
std::span<const gfx::Viewport> RenderPipeline::LineRepeats() const {
    return impl_->lineRepeats_;
}
i32 RenderPipeline::Height() const {
    return impl_->activeTarget_ ? impl_->activeTarget_->height : impl_->height_;
}

const Camera& RenderPipeline::FrameCamera() const {
    return impl_->activeCamera_ ? *impl_->activeCamera_ : rs_.Scene().Camera();
}

gfx::BufferHandle RenderPipeline::CbPerFrame() const {
    return impl_->cbPerFrame_;
}

RenderPipeline::ShadowResources RenderPipeline::Shadow() const {
    // The caster PSOs wait for the first shadow pass, so a boot that casts no
    // shadow compiles none of their shaders (the web viewer creates shaders
    // on first use).
    if (!impl_->shadowPsosBuilt_ && impl_->blsHdProgram_ && impl_->blsHdProgram_->vs &&
        impl_->blsHdProgram_->vs->PermuteCount() != 0) {
        impl_->shadowPsosBuilt_ = true;
        const shadow::ShadowParams& sp =
            rs_.GetShadowService() ? rs_.GetShadowService()->Params() : shadow::ShadowParams{};

        // Both casters run the HD PS DEPTH_PREPASS permutation (bit 3); 3.0.0
        // has no prepass digit in the VS, so the lit mesh VS serves both.
        // DEPTH_PREPASS compiles SV_Target out of PSOutput entirely
        // (types/ps_io.slang), so the perm is depth-only like a null-PS
        // pipeline — with the one difference that matters, a pixel shader that
        // can discard. `numTexCoords = 1` makes the cut-out sample the layer's
        // UVs; the alpha-test variant selects AlphaTestOn, the same discard the
        // lit pass applies.
        auto shadowPerms = [](bool skinned, bool alphaTest) {
            bls::RenderState rs;
            rs.shaderId = bls::GxShaderID::HD;
            rs.numTexCoords = 1;
            rs.numWeights = skinned ? 4 : 0;
            rs.depthPrepass = true;
            rs.alphaMode = alphaTest ? static_cast<u8>(bls::GxMatAlpha::AlphaKey) : 0;
            return bls::SelectPermutes(rs);
        };

        auto shaderAt = [](const bls::BlsShader* sh, u32 perm) -> gfx::ShaderHandle {
            return sh ? sh->Handle(perm) : gfx::ShaderHandle::Invalid;
        };

        auto buildShadowPso = [&](bool skinned, bool alphaTest, bls::VertexLayoutKind layoutKind,
                                  gfx::CullMode cull) -> gfx::PipelineHandle {
            const bls::PermuteIndices perm = shadowPerms(skinned, alphaTest);
            const gfx::ShaderHandle vs = shaderAt(impl_->blsHdProgram_->vs, perm.vs);
            if (vs == gfx::ShaderHandle::Invalid)
                return gfx::PipelineHandle::Invalid;
            gfx::GraphicsPipelineDesc gpd{};
            gpd.vs = vs;
            // Handle 0 means "no PS", which is still the right answer for the
            // non-alpha-tested caster if the bundle ever ships without the
            // prepass perms: it degrades to the depth-only pipeline instead of
            // failing to build.
            gpd.ps = shaderAt(impl_->blsHdProgram_->ps, perm.ps);
            if (alphaTest && gpd.ps == gfx::ShaderHandle::Invalid)
                return gfx::PipelineHandle::Invalid;
            gpd.inputLayout = bls::LayoutFor(layoutKind, impl_->gfx_->GetApi());
            gpd.topology = gfx::PrimitiveTopology::TriangleList;
            gpd.depthStencil.depthTest = true;
            gpd.depthStencil.depthWrite = true;
            gpd.depthStencil.depthCompare = gfx::CompareOp::LessEqual;
            gpd.rasterizer.cull = cull;
            gpd.rasterizer.frontCCW = true;
            gpd.rasterizer.depthBias = sp.depthBias;
            gpd.rasterizer.slopeScaledDepthBias = sp.slopeScaledBias;
            gpd.rasterizer.depthBiasClamp = sp.depthBiasClamp;
            gpd.rtvFormat = gfx::Format::Unknown;
            gpd.dsvFormat = gfx::Format::D32_FLOAT;
            return impl_->gfx_->CreateGraphicsPipeline(gpd);
        };

        constexpr auto kSkinnedLayout = bls::VertexLayoutKind::MeshHDSkinnedNoTangent;
        constexpr auto kRigidLayout = bls::VertexLayoutKind::ParticleSD;
        // Same order as ShadowCull.
        constexpr gfx::CullMode kCasterCull[] = {gfx::CullMode::Back, gfx::CullMode::Front,
                                                 gfx::CullMode::None};
        for (usize c = 0; c < impl_->shadowPsos_.size(); ++c) {
            RenderPipeline::ShadowPsos& set = impl_->shadowPsos_[c];
            const gfx::CullMode cull = kCasterCull[c];
            if (set.skinned == gfx::PipelineHandle::Invalid)
                set.skinned = buildShadowPso(true, false, kSkinnedLayout, cull);
            if (set.rigid == gfx::PipelineHandle::Invalid)
                set.rigid = buildShadowPso(false, false, kRigidLayout, cull);
            if (set.skinnedAlphaTest == gfx::PipelineHandle::Invalid)
                set.skinnedAlphaTest = buildShadowPso(true, true, kSkinnedLayout, cull);
            if (set.rigidAlphaTest == gfx::PipelineHandle::Invalid)
                set.rigidAlphaTest = buildShadowPso(false, true, kRigidLayout, cull);
        }
    }
    return {impl_->shadowPsos_, impl_->shadowVsCb_, impl_->shadowPsCb_};
}

void RenderPipeline::Shutdown() {
    // Everything below releases GPU objects through `*impl_->gfx_`, which
    // CleanupGFX() clears — so a second call would dereference null. The
    // public API (views.h) documents this as idempotent and the viewer
    // guards it with IsDeviceReady() at its one call site; make the
    // promise true here instead of relying on every host to know.
    if (!impl_->gfx_)
        return;

    // Actors survive Shutdown — the SceneManager owns them, and it usually
    // outlives the RenderService (it is constructed first and so destroyed
    // last). What they point *into* does not: CleanupGFX below destroys the
    // AssetManager and the replaceable-texture manager. Drop those
    // references while their owners are still alive. Skipping it left the
    // replaceables manager's dirty list holding freed Actor*; D3D11
    // happened to survive reading that, D3D12 access-violated on it.
    rs_.ForEachScene([this](SceneManager& scene) {
        for (auto& [h, mi] : scene.Actors().All()) {
            mi->DropAssets();
            rs_.Replaceables().UnregisterModel(*mi);
        }
    });

    rs_.Spn().Clear();   // CPU state of the default scene (others freed on destroy)
    rs_.Sc2Events().Clear();
    rs_.Splats().Clear();
    // Per-scene: clear each scene's corn emitters and release its actors' +
    // template caches' GPU resources while the device is still alive.
    rs_.ForEachCornService([](corn_effects::CornEffectsService& corn) { corn.Clear(); });
    ReleaseModelGPU();
    rs_.ForEachScene([this](SceneManager& scene) {
        scene.Templates().ReleaseAllGPU(*impl_->gfx_);
        scene.Templates().Clear();
    });
    CleanupGFX();
}

void RenderPipeline::GetFrameStats(i32& geosets, i32& textures, i32& nodes, i32& particles,
                                   i32& segments) const {
    geosets = textures = nodes = particles = segments = 0;
    for (auto& [h, mi] : rs_.Scene().Actors().All()) {
        geosets += (i32)mi->render.gpuGeosets.size();
        textures += mi->render.textures ? (i32)mi->render.textures->Size() : 0;
        nodes += mi->render.skinning.NodeCount();
    }
    segments += rs_.Ribbons().TotalEdgeCount();
    particles += rs_.Particles().TotalParticleCount();
}

void RenderPipeline::ReleaseModelGPU() {
    rs_.ForEachScene([this](SceneManager& scene) {
        for (auto& [h, miPtr] : scene.Actors().All())
            miPtr->ReleaseGPU(*impl_->gfx_);
    });
}

// Draw one PE2 emitter's batch. Binds the shared particle VB itself so it can be
// invoked interleaved with other producers in the unified transparent pass.
void RenderPipeline::DrawParticleEmitter(const particle::EmitterDrawList& dl,
                                         const bls::FrameInputs& frame, bool distortionTarget) {
    if (dl.vertexCount <= 0)
        return;
    auto* cmd = impl_->gfx_->GetImmediateContext();

    // A multi-texture emitter's offsets index the three-UV stream, not this
    // one, and it needs a combiner the BLS SD program does not have. Its draw
    // is still HERE, in the sorted transparent queue, because that is where the
    // client draws it — only the shading and the vertex buffer differ.
    const particle::ParticleShading shading = dl.material.Shading();
    if (shading == particle::ParticleShading::MultiTexture) {
        DrawMultiTexParticleEmitter(dl);
        return;
    }

#if WDX_ENABLE_M3
    // An SC2 emitter whose material has no standard form draws nothing; the
    // trace counts it so a witness can tell "skipped" from "never emitted".
    if (dl.material.sc2Unresolved) {
        if (debug::DrawTraceEnabled())
            debug::DrawTraceRecorder::Instance().NoteUnresolved();
        return;
    }
    // An SC2 `PAR_` batch carries a resolved M3 surface, exactly as a `RIB_`
    // strip does, and the M3 material draws it out of the SHARED SC2 particle
    // stream (the M3 material's own vertex) rather than a per-actor one — once
    // per composite section. Never in the distortion pass: that target has its
    // own format and attachment count, and no SC2 emitter reaches it —
    // refraction is WoW's `CMultiTexParticle`, which never resolves a surface.
    if (shading == particle::ParticleShading::M3Surface && impl_->m3Shading_) {
        // A DIS_ row draws only into the distortion buffer, and nothing else
        // draws there (DrawWorldVertices).
        if (Actor* owner = rs_.Scene().Actors().Find(dl.model)) {
            for (i32 k = 0; k < (std::max)(dl.material.m3SurfaceCount, 1); ++k)
                impl_->m3Shading_->DrawWorldVertices(
                    *owner, dl.material.m3Surface + k, impl_->particleSc2VB_, dl.vertexOffset,
                    dl.vertexCount, frame, profiles::sc2_heroes::M3WorldVertexKind::Particle,
                    dl.emitterId, dl.material.unshaded, distortionTarget, 0, dl.material.sc2LocalLights);
        }
        return;
    }
#endif

#if WDX_ENABLE_D4
    // A Diablo IV particle program's draw indexes its own stream: it draws
    // there or not at all, and never into the distortion buffer.
    if (shading == particle::ParticleShading::D4) {
        if (impl_->d4Particles_ && !distortionTarget) {
            profiles::diablo4::D4ParticleTargets t;
            t.rtv = SceneTargetFormat();
            t.extraCount = SceneExtraRtvFormats(t.extra);
            t.dsv = impl_->depthStencilFormat_;
            const model::Actor* owner = rs_.Scene().Actors().Find(dl.model);
            const bool drawn = dl.d4Game != particle::D4GameRecord::None
                                   ? impl_->d4Shading_ && impl_->d4Shading_->GameForward().Draw(
                                                              cmd, dl, t, owner, impl_->frameSoftDepth_)
                                   : impl_->d4Particles_->Draw(cmd, dl, t, owner);
            if (drawn && debug::DrawTraceEnabled())
                TraceD4Particle(dl, debug::TraceRootOrdinal(rs_.Scene().Actors().All(), dl.model));
        }
        return;
    }
#endif

    cmd->BindVertexBuffer(0, impl_->particleServiceVB_, sizeof(Vertex));

#if WDX_ENABLE_D3
    // A Diablo III particle binds four textures through a fixed-function
    // combine chain with a UV transform each; the SD program has one texture
    // and no chain. Falling through when the D3 program is unavailable draws
    // the diffuse layer alone, which is approximate rather than missing.
    if (shading == particle::ParticleShading::D3 && impl_->d3Particles_) {
        impl_->d3Particles_->Init();
        profiles::diablo3::D3ParticleFrameInputs d3f;
        d3f.view = frame.view;
        d3f.projection = frame.projection;
        // One target and its own format when this is the distortion buffer: a
        // G-buffer sidecar bound beside it would be written with an offset
        // vector.
        const auto* ds = rs_.GetDistortionService();
        d3f.rtvFormat = !distortionTarget ? SceneTargetFormat()
                        : ds              ? ds->BufferFormat()
                                          : distortion::DistortionService::kBufferFormat;
        d3f.extraRtvCount = distortionTarget ? 0 : SceneExtraRtvFormats(d3f.extraRtvFormats);
        d3f.dsvFormat = impl_->depthStencilFormat_;
        d3f.vertexBuffer = impl_->particleServiceVB_;
        if (impl_->inD3Layer_) {
            d3f.width = d3f.height = profiles::diablo3::D3ProjectedLayer::kSize;
        } else {
            d3f.sceneDepth = impl_->frameSoftDepth_;
        }
        if (impl_->d3Particles_->Draw(cmd, dl, d3f, rs_.Scene().Actors().Find(dl.model))) {
            if (debug::DrawTraceEnabled()) {
                debug::TraceDraw d;
                d.shadingModel = static_cast<u8>(impl_->d3Particles_->LastDrawRetail()
                                                     ? debug::TraceShadingModel::D3Retail
                                                     : debug::TraceShadingModel::D3Standard);
                d.actor.rootActor = debug::TraceRootOrdinal(rs_.Scene().Actors().All(), dl.model);
                d.actor.emitterId = dl.emitterId;
                d.vertexCount = dl.vertexCount;
                d.filterMode = static_cast<i32>(dl.material.filterMode);
                for (u32 i = 0; i < particle::d3::MaterialDesc::kMaxLayers &&
                                i < static_cast<u32>(debug::kTraceTexSlots);
                     ++i)
                    d.texIds[i] = dl.material.d3->layers[i].textureId;
                d.streamMask = debug::kStreamBase;
                debug::RecordProducerDraw(d);
            }
            return;
        }
    }
#endif

    bls::MatParams mp = bls::FromParticleDesc(dl.material, bls::GxShaderID::SD);
    mp.disables |= bls::kDisableLighting;
    mp.diffuseColor = {1, 1, 1, 1};

    bls::RenderState rs;
    rs.shaderId = bls::GxShaderID::SD;
    rs.alphaMode = static_cast<u8>(mp.alpha);
    rs.numColors = 1;
    rs.numTexCoords = 1;
    rs.numWeights = 0;
    rs.numLights = 0;
    rs.sdFogMode = static_cast<u8>(bls::DrawSdFogMode(frame.fog, mp));
    auto perm = bls::SelectPermutes(rs);

    auto req =
        bls::MakePsoRequest(impl_->blsSdProgram_, bls::VertexLayoutKind::ParticleSD, mp, perm);
    req.rtvFormat = SceneTargetFormat();
    // An MRT scene pass needs every PSO in it to declare the same attachment
    // count, even one that writes SV_Target0 alone.
    req.extraRtvCount = SceneExtraRtvFormats(req.extraRtvFormats);
    req.dsvFormat = impl_->depthStencilFormat_;
    auto pso = impl_->blsPsoBuilder_->GetOrBuild(req);
    if (pso == gfx::PipelineHandle::Invalid)
        return;
    cmd->BindPipeline(pso);

    if (auto vs = bls::ScopedCb<bls::SdVsCbA>(impl_->gfx_.get(), impl_->blsSdVsCb_)) {
        bls::BuildSdVsCbA(*vs, frame, mp);
    }
    if (auto ps = bls::ScopedCb<bls::SdPsCbA>(impl_->gfx_.get(), impl_->blsSdPsCb_)) {
        bls::BuildSdPsCbA(*ps, frame, mp);
    }
    cmd->BindConstantBuffer(gfx::ShaderStage::Vertex, 0, impl_->blsSdVsCb_);
    cmd->BindConstantBuffer(gfx::ShaderStage::Pixel, 0, impl_->blsSdPsCb_);

    const u32 wrapFlags = 0x3;
    gfx::TextureHandle peTex = gfx::TextureHandle::Invalid;
    Actor* owner = rs_.Scene().Actors().Find(dl.model);
    const u32 ownerColor = owner ? (owner->teamColor | 0xFF000000u) : 0xFF0000FFu;
    if (dl.material.replaceableId == 1) {
        peTex = rs_.Replaceables().GetSdTeamColorTextureFor(ownerColor);
    } else if (dl.material.replaceableId == 2) {
        peTex = rs_.Replaceables().GetSdTeamGlowTextureFor(ownerColor);
    } else {
        if (owner && owner->render.textures && dl.material.textureId >= 0)
            peTex = owner->render.textures->Get(dl.material.textureId);
    }
    if (peTex != gfx::TextureHandle::Invalid)
        cmd->BindShaderResource(gfx::ShaderStage::Pixel, 0, peTex);
    else
        cmd->BindShaderResource(gfx::ShaderStage::Pixel, 0, rs_.Textures().GetDefaults().White);
    cmd->BindSampler(gfx::ShaderStage::Pixel, 0, rs_.Samplers().WrapVariant(wrapFlags));

    if (debug::DrawTraceEnabled()) {
        debug::TraceDraw d;
        d.shadingModel = static_cast<u8>(debug::TraceShadingModel::Wc3Sd);
        d.blendClass = static_cast<u8>(mp.alpha);
        d.actor.rootActor = debug::TraceRootOrdinal(rs_.Scene().Actors().All(), dl.model);
        d.actor.emitterId = dl.emitterId;
        d.vertexCount = dl.vertexCount;
        d.filterMode = static_cast<i32>(dl.material.filterMode);
        d.texIds[0] = dl.material.textureId;
        d.texIds[1] = dl.material.replaceableId;
        d.streamMask = debug::kStreamBase;
        d.psoKey = debug::TracePsoKey({.vsPermute = req.vsIndex,
                                       .psPermute = req.psIndex,
                                       .matAlpha = static_cast<u32>(mp.alpha),
                                       .disables = mp.disables,
                                       .vertexLayout = static_cast<u32>(req.layout),
                                       .extraRtvCount = req.extraRtvCount,
                                       .extraColorWrite = req.extraColorWrite,
                                       .wireframe = req.wireframe,
                                       .lhClipSpace = req.lhClipSpace});
        bls::SdVsCbA vs{};
        bls::SdPsCbA ps{};
        bls::BuildSdVsCbA(vs, frame, mp);
        bls::BuildSdPsCbA(ps, frame, mp);
        d.cbHash = debug::TraceHashBytes(&ps, sizeof(ps), debug::TraceHashBytes(&vs, sizeof(vs)));
        d.texMtxHash = debug::HashTexMtx(frame);
        debug::RecordProducerDraw(d);
    }

    cmd->Draw(dl.vertexCount, dl.vertexOffset);
}

// One multi-texture emitter's batch. Split out of DrawParticleEmitter rather
// than folded into it because almost nothing is shared: a different vertex
// buffer, a different program, and three textures instead of one. What IS
// shared is where it happens — the caller is the same sorted transparent queue.
void RenderPipeline::DrawMultiTexParticleEmitter(const particle::EmitterDrawList& dl) {
    auto* svc = impl_->multiTexParticles_.get();
    if (!svc)
        return;

    // Same resolution the single-texture path does, and for the same reason:
    // the particle service must not know about actors or texture scopes.
    gfx::TextureHandle tex[3] = {gfx::TextureHandle::Invalid, gfx::TextureHandle::Invalid,
                                 gfx::TextureHandle::Invalid};
    const i32 ids[3] = {dl.material.textureId, dl.material.textureId2, dl.material.textureId3};
    if (Actor* owner = rs_.Scene().Actors().Find(dl.model)) {
        if (owner->render.textures) {
            for (u32 i = 0; i < 3; ++i) {
                if (ids[i] >= 0)
                    tex[i] = owner->render.textures->Get(ids[i]);
            }
        }
    }
    // White is the identity of the combiner's product, so an unresolved layer
    // drops out instead of blacking the emitter — which is what the client's
    // own "Particle Texture Handle NULL" path leaves behind too.
    for (auto& t : tex) {
        if (t == gfx::TextureHandle::Invalid)
            t = rs_.Textures().GetDefaults().White;
    }

    if (debug::DrawTraceEnabled()) {
        debug::TraceDraw d;
        d.shadingModel = static_cast<u8>(debug::TraceShadingModel::M2MultiTexParticle);
        d.blendClass = static_cast<u8>(dl.material.filterMode);
        d.actor.rootActor = debug::TraceRootOrdinal(rs_.Scene().Actors().All(), dl.model);
        d.actor.emitterId = dl.emitterId;
        d.vertexCount = dl.vertexCount;
        d.filterMode = static_cast<i32>(dl.material.filterMode);
        d.texIds[0] = ids[0];
        d.texIds[1] = ids[1];
        d.texIds[2] = ids[2];
        d.streamMask = debug::kStreamBase;
        // The two combiner bits index the client's four shared multi-texture
        // effects, so they ARE the pixel permutation here — the same thing
        // `SetMaterial` @0x1016a42c0 computes to index s_pShaderEffects. The
        // single-texture and soft bits stand for 12.1's `particle_mod` and its
        // soft permutation.
        d.psoKey = debug::TracePsoKey(
            {.psPermute = (dl.material.multiTexUse3Colors ? 1u : 0u) |
                          (dl.material.multiTexModx4 ? 2u : 0u) |
                          (dl.material.singleLayer ? 4u : 0u) | (svc->SoftDraw(dl) ? 8u : 0u),
             .matAlpha = static_cast<u32>(dl.material.filterMode),
             .vertexLayout = static_cast<u32>(bls::VertexLayoutKind::ParticleSD)});
        debug::RecordProducerDraw(d);
    }

    svc->Draw(impl_->gfx_->GetImmediateContext(), dl, tex[0], tex[1], tex[2]);
}

void RenderPipeline::RenderSc2ScreenParticles(const std::vector<particle::EmitterDrawList>& draws,
                                              const bls::FrameInputs& frame) {
#if WDX_ENABLE_M3
    using renderer::sc2::Sc2ScreenLayer;
    auto* m3 = impl_->m3Shading_.get();
    auto* cmd = impl_->gfx_->GetImmediateContext();
    const Impl::ScenePassTargets& scene = impl_->frameScenePass_;
    // The scene pass resumes with its every attachment loaded, which Metal and
    // WebGPU cannot do yet; there the emitters stay out of the frame.
    if (!m3 || !cmd || scene.colors[0] == gfx::TextureHandle::Invalid ||
        scene.depth == gfx::TextureHandle::Invalid || (scene.colorCount > 1 && !cmd->SupportsMrtLoad()))
        return;
    const gfx::TextureHandle target = m3->ScreenParticleTarget(scene.width, scene.height);
    if (target == gfx::TextureHandle::Invalid)
        return;
    WDX_CPU_ZONE("Sc2ScreenParticles");
    WDX_GPU_ZONE(cmd, "Sc2ScreenParticles");
    const gfx::Viewport viewport{0, 0, static_cast<f32>(scene.width), static_cast<f32>(scene.height), 0, 1};
    const f32 clear[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    cmd->EndRenderPass();
    for (const Sc2ScreenLayer layer : {Sc2ScreenLayer::Threshold, Sc2ScreenLayer::Texture}) {
        // In submission order: the game walks each list as it was filled.
        std::vector<const particle::EmitterDrawList*> listed;
        std::vector<Actor*> owners;
        std::vector<renderer::sc2::Sc2ScreenItem> items;
        std::vector<gfx::TextureHandle> textures;
        for (const particle::EmitterDrawList& dl : draws) {
            if (dl.sc2ScreenLayer != layer || dl.vertexCount <= 0 || dl.material.sc2Unresolved ||
                dl.material.Shading() != particle::ParticleShading::M3Surface)
                continue;
            Actor* owner = rs_.Scene().Actors().Find(dl.model);
            if (!owner)
                continue;
            renderer::sc2::Sc2ScreenItem item = dl.sc2Screen;
            const gfx::TextureHandle tex = layer == Sc2ScreenLayer::Texture
                                               ? m3->ScreenParticleTexture(*owner, dl.material.m3Surface)
                                               : gfx::TextureHandle::Invalid;
            item.texture = static_cast<u64>(tex);
            listed.push_back(&dl);
            owners.push_back(owner);
            items.push_back(item);
            textures.push_back(tex);
        }
        const std::vector<renderer::sc2::Sc2ScreenRun> runs = layer == Sc2ScreenLayer::Threshold
                                                                  ? renderer::sc2::Sc2ThresholdRuns(items)
                                                                  : renderer::sc2::Sc2TextureRuns(items);
        for (const renderer::sc2::Sc2ScreenRun& run : runs) {
            cmd->BeginRenderPass(target, gfx::TextureHandle::Invalid, clear, 1.0f, 0);
            cmd->EndRenderPass();
            cmd->BeginRenderPassLoad(target, scene.depth, 1.0f, 0, /*loadDepth=*/true);
            cmd->SetViewport(viewport);
            for (u32 i = run.first; i < run.first + run.count; ++i) {
                const particle::EmitterDrawList& dl = *listed[i];
                for (i32 k = 0; k < (std::max)(dl.material.m3SurfaceCount, 1); ++k)
                    m3->DrawWorldVertices(*owners[i], dl.material.m3Surface + k, impl_->particleSc2VB_,
                                          dl.vertexOffset, dl.vertexCount, frame,
                                          profiles::sc2_heroes::M3WorldVertexKind::Particle, dl.emitterId,
                                          dl.material.unshaded, false, static_cast<u8>(layer),
                                          dl.material.sc2LocalLights);
            }
            cmd->EndRenderPass();
            cmd->BeginRenderPassLoad(scene.colors[0], gfx::TextureHandle::Invalid, 1.0f, 0);
            cmd->SetViewport(viewport);
            const bool textured = layer == Sc2ScreenLayer::Texture;
            m3->CompositeScreenParticles(cmd, target, run.threshold, run.lit, textured,
                                         textured ? textures[run.textureItem] : gfx::TextureHandle::Invalid,
                                         run.wrap, run.transform, SceneTargetFormat());
            cmd->EndRenderPass();
        }
    }
    ResumeScenePass();
#else
    (void)draws;
    (void)frame;
#endif
}

void RenderPipeline::ResumeScenePass() {
    auto* cmd = impl_->gfx_->GetImmediateContext();
    const Impl::ScenePassTargets& scene = impl_->frameScenePass_;
    if (scene.colorCount > 1)
        cmd->BeginRenderPassLoadMrt(scene.colors, scene.colorCount, scene.depth, /*loadDepth=*/true);
    else
        cmd->BeginRenderPassLoad(scene.colors[0], scene.depth, 1.0f, 0, /*loadDepth=*/true);
    cmd->SetViewport({0, 0, static_cast<f32>(scene.width), static_cast<f32>(scene.height), 0, 1});
}

namespace {
particle::FilterMode SplatBlendModeToFilter(i32 blendMode) {

    switch (blendMode) {
    case 0:
        return particle::FilterMode::Blend;
    case 1:
        return particle::FilterMode::Additive;
    case 2:
        return particle::FilterMode::Modulate;
    case 3:
        return particle::FilterMode::Modulate2X;
    case 4:
        return particle::FilterMode::AlphaKey;
    default:
        return particle::FilterMode::Blend;
    }
}

using profiles::wc3::ComputeSunDirWS;

#if WDX_ENABLE_M3
// A DIS_ strip draws only into the distortion buffer, as a DIS_ emitter does.
bool DisplacementStrip(const RibbonDrawUnit& u) {
    if (u.m3Surface < 0 || !u.actor)
        return false;
    const auto* table =
        core::SurfaceTableCast<profiles::sc2_heroes::M3SurfaceTable>(u.actor->render.surfaceTable.get());
    const auto* surf = table ? table->Surface(static_cast<u32>(u.m3Surface)) : nullptr;
    return surf && surf->kind == profiles::sc2_heroes::M3SurfaceKind::Displacement;
}

// What an effect's surface rows, a composite's sections, ask of the queue.
struct Sc2EffectRows {
    bool colour = false;
    bool haze = false;
    bool hazeFirst = false;
    bool decalLit = false; // DecalLighting on a blended row: SurfaceClass::drawsFirst
};
Sc2EffectRows Sc2RowsOf(const Actor* owner, i32 first, i32 count) {
    Sc2EffectRows rows;
    const auto* table =
        owner ? core::SurfaceTableCast<profiles::sc2_heroes::M3SurfaceTable>(owner->render.surfaceTable.get())
              : nullptr;
    for (i32 k = 0; table && k < (std::max)(count, 1); ++k) {
        const auto* surf = table->Surface(static_cast<u32>(first + k));
        if (!surf)
            continue;
        const core::SurfaceClass c = profiles::sc2_heroes::M3ClassifySurface(*surf);
        rows.hazeFirst |= c.needsDistortion && !rows.colour;
        (c.needsDistortion ? rows.haze : rows.colour) = true;
        rows.decalLit |= c.drawsFirst;
    }
    return rows;
}
#endif

// The unit direction @p cam looks along.
Vector3f ViewForward(const Camera& cam) {
    const Vector3f f = cam.GetTarget() - cam.GetSource();
    const f32 len = std::sqrt(f.x * f.x + f.y * f.y + f.z * f.z);
    return len > 0.0f ? Vector3f{f.x / len, f.y / len, f.z / len} : f;
}
} // namespace

bool RenderPipeline::RenderSplatsBls() {
    if (!impl_->blsSdProgram_ || !impl_->blsPsoBuilder_)
        return false;
    if (rs_.Splats().Count() == 0)
        return true;

    auto* cmd = impl_->gfx_->GetImmediateContext();

    std::vector<Vertex> verts;
    std::vector<effects::SplatDrawList> drawLists;
    Matrix44f viewMat = rs_.Pipeline().FrameCamera().GetViewMatrix();
    rs_.Splats().BuildGeometry(verts, drawLists);
    if (verts.empty())
        return true;

    const i32 vertCount = (i32)verts.size();
    if (impl_->splatServiceVB_ == gfx::BufferHandle::Invalid ||
        vertCount > impl_->splatServiceVBSize_) {
        impl_->gfx_->Destroy(impl_->splatServiceVB_);
        // Doubled-and-capped growth — see particleServiceVB_ above.
        constexpr i32 kFloor   = 4096;
        constexpr i32 kCeiling = 256 * 1024;
        const i32 doubled = (std::max)(impl_->splatServiceVBSize_ * 2, kFloor);
        const i32 newSize = (std::max)(vertCount, (std::min)(doubled, kCeiling));
        gfx::BufferDesc bd;
        bd.size = (u32)(sizeof(Vertex) * newSize);
        bd.usage = gfx::BufferUsage::Vertex | gfx::BufferUsage::CpuWritable;
        bd.ringSlotsHint = 4; // mapped once per frame
        impl_->splatServiceVB_ = impl_->gfx_->CreateBuffer(bd);
        impl_->splatServiceVBSize_ = newSize;
    }
    if (void* mapped = impl_->gfx_->MapBuffer(impl_->splatServiceVB_)) {
        memcpy(mapped, verts.data(), sizeof(Vertex) * vertCount);
        impl_->gfx_->UnmapBuffer(impl_->splatServiceVB_);
    }

    cmd->BindVertexBuffer(0, impl_->splatServiceVB_, sizeof(Vertex));

    bls::FrameInputs frame;
    frame.world = Matrix44f::identity();
    frame.view = viewMat;
    const f32 aspect = (Height() > 0) ? (f32)Width() / (f32)Height() : 1.0f;
    frame.projection = rs_.Pipeline().FrameCamera().ProjectionRH(aspect);
    frame.effectTime = rs_.Scene().GetAnimationTime() * 0.001f;
    frame.numLights = 0;
    frame.viewportRect = {(f32)Width(), (f32)Height(), 0.0f, 0.0f};

    for (const auto& dl : drawLists) {
        if (dl.vertexCount <= 0)
            continue;

        particle::ParticleMaterialDesc pmd;
        pmd.filterMode = SplatBlendModeToFilter(dl.blendMode);
        pmd.unshaded = true;
        pmd.unfogged = true;
        pmd.textureId = -1;

        bls::MatParams mp = bls::FromParticleDesc(pmd, bls::GxShaderID::SD);
        mp.disables |= bls::kDisableLighting;
        mp.diffuseColor = {1, 1, 1, 1};

        bls::RenderState rs;
        rs.shaderId = bls::GxShaderID::SD;
        rs.alphaMode = static_cast<u8>(mp.alpha);
        rs.numColors = 1;
        rs.numTexCoords = 1;
        rs.numWeights = 0;
        rs.numLights = 0;
        auto perm = bls::SelectPermutes(rs);

        auto req =
            bls::MakePsoRequest(impl_->blsSdProgram_, bls::VertexLayoutKind::ParticleSD, mp, perm);
        req.rtvFormat = SceneTargetFormat();
        // Particles are drawn inside the main scene pass, so they inherit its
        // attachment count.
        req.extraRtvCount = SceneExtraRtvFormats(req.extraRtvFormats);
        req.dsvFormat = impl_->depthStencilFormat_;
        auto pso = impl_->blsPsoBuilder_->GetOrBuild(req);
        if (pso == gfx::PipelineHandle::Invalid)
            continue;
        cmd->BindPipeline(pso);

        if (auto vs = bls::ScopedCb<bls::SdVsCbA>(impl_->gfx_.get(), impl_->blsSdVsCb_)) {
            bls::BuildSdVsCbA(*vs, frame, mp);
        }
        if (auto ps = bls::ScopedCb<bls::SdPsCbA>(impl_->gfx_.get(), impl_->blsSdPsCb_)) {
            bls::BuildSdPsCbA(*ps, frame, mp);
        }
        cmd->BindConstantBuffer(gfx::ShaderStage::Vertex, 0, impl_->blsSdVsCb_);
        cmd->BindConstantBuffer(gfx::ShaderStage::Pixel, 0, impl_->blsSdPsCb_);

        const u32 wrapFlags = 0x3;
        if (dl.texture != gfx::TextureHandle::Invalid)
            cmd->BindShaderResource(gfx::ShaderStage::Pixel, 0, dl.texture);
        else
            cmd->BindShaderResource(gfx::ShaderStage::Pixel, 0, rs_.Textures().GetDefaults().White);
        cmd->BindSampler(gfx::ShaderStage::Pixel, 0, rs_.Samplers().WrapVariant(wrapFlags));

        cmd->Draw(dl.vertexCount, dl.vertexOffset);
    }
    return true;
}

void RenderPipeline::UploadGeosetDeforms() {
    // Diablo III's cloth reaches the screen as a **CPU vertex deform**: the
    // client rebuilds the sub-object's whole vertex stream every frame from the
    // simulated positions and draws the result unskinned. There is no bone for
    // a free cloth vertex to ride, so there is nothing a palette could do.
    //
    // Two attributes move — position and normal — and the other four come out
    // of the retained upload bytes. The buffer is rewritten whole rather than
    // patched in place because a CPU-writable buffer is ring-allocated: each
    // frame maps a different slot whose other bytes are undefined, so a partial
    // write would leave the UVs as garbage every second frame.
    for (auto& [h, miPtr] : rs_.Scene().Actors().All()) {
        auto* mi = miPtr.get();
        // Cleared first, unconditionally: a geoset that stops being deformed
        // has to go back to its static buffer and its skinning in the same
        // frame, and the only place that is known is here.
        for (auto& geo : mi->render.gpuGeosets)
            geo.deformActive = false;
        // Cleared above first, so switching the deform off puts every geoset
        // back on its skinning in the same frame rather than freezing it at the
        // last simulated shape.
        if (!rs_.Settings().ClothDeform() || mi->holdClothDeform ||
            mi->render.pendingDeforms.empty()) {
            mi->render.pendingDeforms.clear();
            continue;
        }

        for (const auto& d : mi->render.pendingDeforms) {
            auto staging = mi->render.deformStaging.find(d.geoset);
            if (staging == mi->render.deformStaging.end() || d.positions.empty())
                continue;
            GPUGeoset* geo = nullptr;
            for (auto& g : mi->render.gpuGeosets)
                if (g.geosetId == d.geoset) {
                    geo = &g;
                    break;
                }
            if (!geo || geo->baseStride == 0)
                continue;
            std::vector<u8>& bytes = staging->second;
            const std::size_t stride = geo->baseStride;
            const std::size_t count = (std::min)(bytes.size() / stride, d.positions.size());
            if (count == 0)
                continue;

            // The offsets come out of the interned layout rather than being
            // assumed: this happens to be D3's 64-byte record with position at
            // 0 and normal at 12, and a second deforming format with a
            // different one should show up as a geoset that does not deform,
            // never as one whose UVs have been overwritten with positions.
            i32 posOff = -1;
            i32 nrmOff = -1;
            // An `.m3` record packs its normal in four bytes, the fourth the
            // tangent's handedness (EDIT_MODE_SC2_PROFILE_PLAN.md S8.5).
            i32 m3NrmOff = -1;
            // WC3's interleaved `Vertex` is no interned layout: its offsets are
            // the struct's.
            if (geo->layoutId == core::VertexLayoutCache::kWc3Interleaved) {
                posOff = static_cast<i32>(offsetof(Vertex, position));
                nrmOff = static_cast<i32>(offsetof(Vertex, normal));
            }
            for (const auto& a : VertexLayouts().Attributes(geo->layoutId)) {
                if (a.semantic == core::VertexSemantic::Normal && a.semanticIndex == 0 &&
                    a.encoding == model::VertexEncoding::M3Unit)
                    m3NrmOff = static_cast<i32>(a.offset);
                if (a.format != gfx::Format::R32G32B32_FLOAT || a.semanticIndex != 0)
                    continue;
                if (a.semantic == core::VertexSemantic::Position)
                    posOff = static_cast<i32>(a.offset);
                else if (a.semantic == core::VertexSemantic::Normal)
                    nrmOff = static_cast<i32>(a.offset);
            }
            if (posOff < 0 || static_cast<std::size_t>(posOff) + sizeof(Vector3f) > stride)
                continue;

            for (std::size_t i = 0; i < count; ++i) {
                u8* rec = bytes.data() + i * stride;
                std::memcpy(rec + posOff, &d.positions[i], sizeof(Vector3f));
                if (nrmOff >= 0 && static_cast<std::size_t>(nrmOff) + sizeof(Vector3f) <= stride &&
                    i < d.normals.size())
                    std::memcpy(rec + nrmOff, &d.normals[i], sizeof(Vector3f));
                else if (m3NrmOff >= 0 && static_cast<std::size_t>(m3NrmOff) + 4 <= stride && i < d.normals.size()) {
                    u8* at = rec + m3NrmOff;
                    ::whiteout::m3::EncodeNormal(at, d.normals[i], at[3] == 0 ? -1.0f : 1.0f);
                }
            }

            if (geo->deformVb == gfx::BufferHandle::Invalid) {
                gfx::BufferDesc bd;
                bd.size = (u32)bytes.size();
                bd.usage = gfx::BufferUsage::Vertex | gfx::BufferUsage::CpuWritable;
                bd.ringSlotsHint = 4;
                geo->deformVb = impl_->gfx_->CreateBuffer(bd);
            }
            if (geo->deformVb == gfx::BufferHandle::Invalid)
                continue;
            if (void* mapped = impl_->gfx_->MapBuffer(geo->deformVb)) {
                std::memcpy(mapped, bytes.data(), bytes.size());
                impl_->gfx_->UnmapBuffer(geo->deformVb);
                geo->deformActive = true;
            }
        }
        mi->render.pendingDeforms.clear();
    }
}

bls::FogParams RenderPipeline::DrawFog() const {
    return impl_->frameFogLater_ ? bls::FogParams{} : render_detail::FogParamsFrom(rs_.Settings().GetWorldFog());
}

void RenderPipeline::PrepareRibbons(std::vector<RibbonDrawUnit>& out, bls::FrameInputs& outFrame) {
    if (!impl_->blsSdProgram_ || !impl_->blsPsoBuilder_)
        return;

    const f32 aspect = (Height() > 0) ? (f32)Width() / (f32)Height() : 1.0f;
    outFrame.world = Matrix44f::identity();
    outFrame.view = rs_.Pipeline().FrameCamera().GetViewMatrix();
    outFrame.projection = rs_.Pipeline().FrameCamera().ProjectionRH(aspect);
    outFrame.numLights = 0;
    outFrame.effectTime = rs_.Scene().GetAnimationTime() * 0.001f;
    outFrame.fog = DrawFog();
    outFrame.viewportRect = {(f32)Width(), (f32)Height(), 0.0f, 0.0f};

    // Sorted handles: the ribbon unit index this walk assigns is what
    // TransparentDrawOrder tie-breaks on, so map order reached submit order.
    std::vector<u32> ribbonActors;
    ribbonActors.reserve(rs_.Scene().Actors().All().size());
    for (auto& [h, _mi] : rs_.Scene().Actors().All())
        ribbonActors.push_back(h);
    std::sort(ribbonActors.begin(), ribbonActors.end());

    // Camera state for the SC2 billboard/camera-flattened BUILD frames; the
    // WC3 variant ignores it.
    ribbon::RibbonBuildContext buildCtx;
    {
        const auto& cam = rs_.Pipeline().FrameCamera();
        const Vector3f look = cam.GetTarget() - cam.GetSource();
        const f32 len = look.length();
        if (len > 1e-6f)
            buildCtx.cameraDir = look / len;
    }

    std::vector<Vertex> verts;
    std::vector<renderer::sc2::M3WorldVertex> sc2Verts;
    std::vector<ribbon::RibbonDrawList> drawLists;
#if WDX_ENABLE_M3
    const bool m3Strips = impl_->m3Shading_ != nullptr;
#else
    const bool m3Strips = false;
#endif
    for (u32 h : ribbonActors) {
        auto* mi = rs_.Scene().Actors().Find(h);
        if (!mi || !rs_.Ribbons().HasEmittersForModel(h) || mi->parentVisibility <= 0.02f || mi->viewCulled)
            continue;
        verts.clear();
        sc2Verts.clear();
        drawLists.clear();
        // SC2 strips go to their own stream, the M3 material's vertex, when
        // that material can draw them.
        rs_.Ribbons().BuildGeometry(h, buildCtx, verts, drawLists, m3Strips ? &sc2Verts : nullptr);
        const i32 vertCount = (i32)verts.size();
        if (vertCount <= 0 && sc2Verts.empty())
            continue;

        // Doubled-and-capped growth — ribbons stream continuously as the actor
        // animates; exact-size growth churned a fresh VB every frame.
        UploadGrowing(*impl_->gfx_, mi->render.ribbonVB, mi->render.ribbonVBSize, verts.data(),
                      vertCount, sizeof(Vertex), 512, 64 * 1024);
        UploadGrowing(*impl_->gfx_, mi->render.ribbonSc2VB, mi->render.ribbonSc2VBSize,
                      sc2Verts.data(), static_cast<i32>(sc2Verts.size()), sizeof(renderer::sc2::M3WorldVertex),
                      512, 64 * 1024);

        for (const auto& dl : drawLists) {
            RibbonDrawUnit u;
            u.actor = mi;
            u.filterMode = dl.filterMode;
            u.matFlags = (dl.twoSided ? MAT_TWO_SIDED : 0) |
                         (dl.unshaded ? MAT_UNSHADED : 0);
            u.textureId = dl.textureId;
            u.wow = dl.wow;
            std::copy(std::begin(dl.uvScale), std::end(dl.uvScale), std::begin(u.uvScale));
            std::copy(std::begin(dl.uvOffset), std::end(dl.uvOffset), std::begin(u.uvOffset));
            u.count = dl.vertexCount;
            u.offset = dl.vertexOffset;
            u.origin = dl.worldOrigin; // world-space strip head
            u.priorityPlane = dl.priorityPlane;
            u.emitterId = dl.emitterId;
            u.m3Surface = dl.m3Surface;
            u.sc2Stream = dl.sc2Stream;
            out.push_back(u);
        }
    }
}

#if WDX_ENABLE_M3
namespace {
// A projector's splat on the models in its box whose opaque surfaces accept
// splats (MAT_ 0x200000), the way the game's box lands on what drew before it
// (bucket 2): one unit per accepting geoset and splat row, in actor order.
void PrepareModelSplats(const model::ActorManager& actors, std::span<const u32> handles, model::Actor& owner,
                        const profiles::sc2_heroes::M3SurfaceTable& table, const model::FrameState::ProjectorState& p,
                        const renderer::sc2::Sc2SplatBox& box, i32 plane, std::vector<SplatDrawUnit>& out) {
    using profiles::sc2_heroes::M3SurfaceTable;
    const auto range = table.ProjectorSurfaces(static_cast<usize>(p.projector));
    const Matrix44f toBox = renderer::sc2::Sc2SplatToBox(box);
    const f32 fadeScale = renderer::sc2::Sc2SplatFadeScale(box);
    const Vector3f centre = transform_point((box.boxMin + box.boxMax) * 0.5f, box.transform);
    for (u32 h : handles) {
        model::Actor* r = actors.Find(h);
        if (!r || r->parentVisibility <= 0.02f || !r->bounds.valid)
            continue;
        const auto* rt = core::SurfaceTableCast<M3SurfaceTable>(r->render.surfaceTable.get());
        if (!rt || !renderer::sc2::Sc2SplatTouches(toBox, r->bounds.min, r->bounds.max, r->ScaledWorldTransform()))
            continue;
        const auto& keys = r->render.surfaces;
        const auto& geosets = r->render.gpuGeosets;
        for (usize g = 0; g < geosets.size(); ++g) {
            const auto& geo = geosets[g];
            if (geo.Hidden() || geo.geosetAlpha <= 0.0f || geo.surfaceCount == 0 || geo.surfaceBegin >= keys.size())
                continue;
            const auto* s = rt->Surface(keys[geo.surfaceBegin].surface);
            const f32 alpha = geo.geosetAlpha * r->parentVisibility;
            if (!s || !s->valid ||
                (s->materialFlags & static_cast<u32>(::whiteout::m3::MaterialFlag::AcceptSplats)) == 0 ||
                profiles::sc2_heroes::M3EffectiveBlend(*s, alpha) != static_cast<u8>(::whiteout::m3::BlendMode::Opaque))
                continue;
            for (i32 k = 0; k < range.count; ++k) {
                const auto* surf = table.Surface(static_cast<u32>(range.first + k));
                if (!surf || !surf->valid || surf->kind != profiles::sc2_heroes::M3SurfaceKind::Standard)
                    continue;
                SplatDrawUnit u;
                u.actor = &owner;
                u.m3Surface = range.first + k;
                u.origin = centre;
                u.projector = p.projector;
                u.priorityPlane = plane;
                u.receiver = r;
                u.receiverGeoset = static_cast<i32>(g);
                u.toBox = toBox;
                u.alpha = p.alpha;
                u.fadeScale = fadeScale;
                out.push_back(u);
            }
        }
    }
}
} // namespace
#endif

void RenderPipeline::PrepareSplats(std::vector<SplatDrawUnit>& out, bls::FrameInputs& outFrame, f32 groundZ,
                                   bool ground) {
#if WDX_ENABLE_M3
    if (!impl_->m3Shading_)
        return;
    const f32 aspect = (Height() > 0) ? (f32)Width() / (f32)Height() : 1.0f;
    outFrame.world = Matrix44f::identity();
    outFrame.view = FrameCamera().GetViewMatrix();
    outFrame.projection = FrameCamera().ProjectionRH(aspect);
    outFrame.numLights = 0;
    outFrame.effectTime = rs_.Scene().GetAnimationTime() * 0.001f;
    outFrame.fog = DrawFog();
    outFrame.viewportRect = {(f32)Width(), (f32)Height(), 0.0f, 0.0f};

    // Over the grid it paints by a hundredth of a model unit.
    const f32 lift = 0.01f * ActiveProfile().WorldScale();
    // Under every other transparent, terrain bakes first (they sort below
    // every other material's splats), then in the game's layer order.
    constexpr i32 kSplatPlane = -(1 << 20);
    std::vector<u32> handles;
    for (auto& [h, _mi] : rs_.Scene().Actors().All())
        handles.push_back(h);
    std::sort(handles.begin(), handles.end());
    std::vector<renderer::sc2::M3WorldVertex> verts;
    for (u32 h : handles) {
        auto* mi = rs_.Scene().Actors().Find(h);
        if (!mi || mi->render.activeProjectors.empty() || mi->parentVisibility <= 0.02f || mi->viewCulled)
            continue;
        const auto* table =
            core::SurfaceTableCast<profiles::sc2_heroes::M3SurfaceTable>(mi->render.surfaceTable.get());
        if (!table)
            continue;
        verts.clear();
        const std::size_t first = out.size();
        for (const auto& p : mi->render.activeProjectors) {
            const auto range = table->ProjectorSurfaces(static_cast<usize>(p.projector));
            if (range.count <= 0)
                continue;
            const renderer::sc2::Sc2SplatBox box{p.transform, p.boxMin, p.boxMax, p.alpha, p.attenuation,
                                                 p.terrainBake};
            const i32 plane = kSplatPlane + (p.terrainBake ? 0 : 64) + renderer::sc2::Sc2SplatLayerRank(p.layer);
            // A terrain bake only ever reaches the terrain.
            if (!p.terrainBake)
                PrepareModelSplats(rs_.Scene().Actors(), handles, *mi, *table, p, box, plane, out);
            if (!ground)
                continue;
            const i32 offset = static_cast<i32>(verts.size());
            Vector3f centroid;
            const u32 n = renderer::sc2::BuildSc2Splat(box, groundZ, lift, verts, &centroid);
            if (n == 0)
                continue;
            for (i32 k = 0; k < range.count; ++k) {
                const auto* surf = table->Surface(static_cast<u32>(range.first + k));
                // A DIS_ has no scene pass to draw a splat in.
                if (!surf || !surf->valid || surf->kind == profiles::sc2_heroes::M3SurfaceKind::Displacement)
                    continue;
                SplatDrawUnit u;
                u.actor = mi;
                u.m3Surface = range.first + k;
                u.offset = offset;
                u.count = static_cast<i32>(n);
                u.origin = centroid;
                u.projector = p.projector;
                u.priorityPlane = plane;
                out.push_back(u);
            }
        }
        if (!verts.empty() && out.size() > first)
            UploadGrowing(*impl_->gfx_, mi->render.splatSc2VB, mi->render.splatSc2VBSize, verts.data(),
                          static_cast<i32>(verts.size()), sizeof(renderer::sc2::M3WorldVertex), 64, 16 * 1024);
    }
#else
    (void)out;
    (void)outFrame;
    (void)groundZ;
    (void)ground;
#endif
}

void RenderPipeline::DrawSplat(const SplatDrawUnit& u, const bls::FrameInputs& frame) {
#if WDX_ENABLE_M3
    if (u.receiver && u.actor && impl_->m3Shading_) {
        impl_->m3Shading_->DrawSplatOnGeoset(*u.actor, u.m3Surface, *u.receiver, u.receiverGeoset, u.toBox,
                                             u.alpha, u.fadeScale, frame);
        return;
    }
    if (u.count > 0 && u.actor && impl_->m3Shading_)
        impl_->m3Shading_->DrawWorldVertices(*u.actor, u.m3Surface, u.actor->render.splatSc2VB, u.offset, u.count,
                                             frame, profiles::sc2_heroes::M3WorldVertexKind::Splat, u.projector);
#else
    (void)u;
    (void)frame;
#endif
}

void RenderPipeline::DrawRibbonStrip(const RibbonDrawUnit& u, const bls::FrameInputs& frame,
                                     bool distortionTarget) {
    if (u.count <= 0 || !u.actor)
        return;
#if WDX_ENABLE_M3
    // SC2 ribbons carry a resolved M3 surface — the M3 material draws them, not
    // the BLS SD path. The strip vertices already live in the actor's ribbonVB.
    if (u.m3Surface >= 0) {
        if (impl_->m3Shading_) {
            impl_->m3Shading_->DrawWorldVertices(
                *u.actor, u.m3Surface,
                u.sc2Stream ? u.actor->render.ribbonSc2VB : gfx::BufferHandle::Invalid, u.offset,
                u.count, frame, profiles::sc2_heroes::M3WorldVertexKind::Ribbon, -1, false,
                distortionTarget);
        }
        return;
    }
#endif
    if (distortionTarget)
        return;
    if (u.wow.used && impl_->wowRibbons_ && impl_->wowRibbons_->IsReady()) {
        DrawWowRibbon(u, frame);
        return;
    }
    auto* cmd = impl_->gfx_->GetImmediateContext();
    cmd->BindVertexBuffer(0, u.actor->render.ribbonVB, sizeof(Vertex));

    bls::MatParams mp = bls::FromMdxLayer(u.filterMode, u.matFlags, bls::GxShaderID::SD);
    mp.disables |= bls::kDisableLighting;
    mp.diffuseColor = {1, 1, 1, 1};

    bls::RenderState rs =
        bls::MakeSdMeshRenderState(mp, 0, true, false, bls::DrawSdFogMode(frame.fog, mp));
    auto perm = bls::SelectPermutes(rs);
    auto req =
        bls::MakePsoRequest(impl_->blsSdProgram_, bls::VertexLayoutKind::ParticleSD, mp, perm);
    req.rtvFormat = SceneTargetFormat();
    req.extraRtvCount = SceneExtraRtvFormats(req.extraRtvFormats);
    req.dsvFormat = impl_->depthStencilFormat_;
    auto pso = impl_->blsPsoBuilder_->GetOrBuild(req);
    if (pso == gfx::PipelineHandle::Invalid)
        return;
    cmd->BindPipeline(pso);

    if (auto vs = bls::ScopedCb<bls::SdVsCbA>(impl_->gfx_.get(), impl_->blsSdVsCb_)) {
        bls::BuildSdVsCbA(*vs, frame, mp);
    }
    if (auto ps = bls::ScopedCb<bls::SdPsCbA>(impl_->gfx_.get(), impl_->blsSdPsCb_)) {
        bls::BuildSdPsCbA(*ps, frame, mp);
    }
    cmd->BindConstantBuffer(gfx::ShaderStage::Vertex, 0, impl_->blsSdVsCb_);
    cmd->BindConstantBuffer(gfx::ShaderStage::Pixel, 0, impl_->blsSdPsCb_);

    render_detail::BindLayerAlbedo(cmd, u.actor->render.textures.get(), u.textureId,
                                   rs_.Textures().GetDefaults().White, rs_.Samplers());

    if (debug::DrawTraceEnabled()) {
        debug::TraceDraw d;
        d.shadingModel = static_cast<u8>(debug::TraceShadingModel::Wc3Sd);
        d.blendClass = static_cast<u8>(mp.alpha);
        d.actor.rootActor = debug::TraceRootOrdinal(rs_.Scene().Actors().All(), u.actor->handle);
        d.actor.role = static_cast<u8>(u.actor->role);
        d.actor.treeDepth = static_cast<u8>(u.actor->treeDepth);
        d.vertexCount = u.count;
        d.filterMode = u.filterMode;
        d.matFlags = u.matFlags;
        d.texIds[0] = u.textureId;
        d.streamMask = debug::kStreamBase;
        d.psoKey = debug::TracePsoKey({.vsPermute = req.vsIndex,
                                       .psPermute = req.psIndex,
                                       .matAlpha = static_cast<u32>(mp.alpha),
                                       .disables = mp.disables,
                                       .vertexLayout = static_cast<u32>(req.layout),
                                       .extraRtvCount = req.extraRtvCount,
                                       .extraColorWrite = req.extraColorWrite,
                                       .wireframe = req.wireframe,
                                       .lhClipSpace = req.lhClipSpace});
        bls::SdVsCbA vs{};
        bls::SdPsCbA ps{};
        bls::BuildSdVsCbA(vs, frame, mp);
        bls::BuildSdPsCbA(ps, frame, mp);
        d.cbHash = debug::TraceHashBytes(&ps, sizeof(ps), debug::TraceHashBytes(&vs, sizeof(vs)));
        d.texMtxHash = debug::HashTexMtx(frame);
        debug::RecordProducerDraw(d);
    }

    cmd->Draw(u.count, u.offset);
}

void RenderPipeline::DrawWowRibbon(const RibbonDrawUnit& u, const bls::FrameInputs& frame) {
    ribbon::WowRibbonFrame f;
    f.view = frame.view;
    f.projection = frame.projection;
    f.rtvFormat = SceneTargetFormat();
    f.extraRtvCount = SceneExtraRtvFormats(f.extraRtvFormats);
    f.dsvFormat = impl_->depthStencilFormat_;
    f.depthCopy = impl_->frameSoftDepth_;
    f.depthCopyFallback = rs_.Textures().GetDefaults().White;
    f.viewAxis = DepthCopyViewAxis(frame.view, frame.projection, FrameCamera().GetSource());
    f.yardsPerUnit = 1.0f / ActiveProfile().WorldScale();

    ribbon::WowRibbonDraw d;
    d.vertices = u.actor->render.ribbonVB;
    d.first = u.offset;
    d.count = u.count;
    d.blend = u.wow.premultiplied                 ? ribbon::WowRibbonBlend::Premultiplied
              : u.filterMode == FILTER_ADD_ALPHA ? ribbon::WowRibbonBlend::Add
                                                 : ribbon::WowRibbonBlend::Blend;
    d.threeTextures = u.wow.textureId2 >= 0 && u.wow.textureId3 >= 0;
    const auto* textures = u.actor->render.textures.get();
    const i32 ids[3] = {u.textureId, u.wow.textureId2, u.wow.textureId3};
    for (u32 k = 0; k < 3; ++k) {
        const gfx::TextureHandle t =
            textures && ids[k] >= 0 ? textures->Get(ids[k]) : gfx::TextureHandle::Invalid;
        const bool found = t != gfx::TextureHandle::Invalid;
        d.textures[k] = found ? t : rs_.Textures().GetDefaults().White;
        // `0x1419B8D10`: clamped while the texture neither tiles nor scrolls
        // along the strip, else as the texture's own flags say.
        const bool clamps = u.uvScale[k].x == 1.0f && u.uvOffset[k].x == 0.0f;
        d.samplers[k] =
            rs_.Samplers().WrapVariant(clamps ? 0u : found ? textures->WrapFlags(ids[k]) : 0x3u);
        d.uvScale[k] = u.uvScale[k];
        d.uvOffset[k] = u.uvOffset[k];
    }

    if (debug::DrawTraceEnabled()) {
        debug::TraceDraw t;
        t.shadingModel = static_cast<u8>(debug::TraceShadingModel::WowRibbon);
        t.blendClass = static_cast<u8>(d.blend);
        t.actor.rootActor = debug::TraceRootOrdinal(rs_.Scene().Actors().All(), u.actor->handle);
        t.actor.role = static_cast<u8>(u.actor->role);
        t.actor.treeDepth = static_cast<u8>(u.actor->treeDepth);
        t.actor.emitterId = u.emitterId;
        t.vertexCount = u.count;
        t.filterMode = u.filterMode;
        std::copy(std::begin(ids), std::end(ids), std::begin(t.texIds));
        t.streamMask = debug::kStreamBase;
        t.cbHash = debug::TraceHashBytes(d.uvOffset, sizeof(d.uvOffset),
                                         debug::TraceHashBytes(d.uvScale, sizeof(d.uvScale)));
        debug::RecordProducerDraw(t);
    }
    impl_->wowRibbons_->Draw(impl_->gfx_->GetImmediateContext(), d, f);
}

i32 RenderPipeline::ComputeSelectedLod() const {
    i32 ov = rs_.Settings().LodOverride();
    if (ov >= 0)
        return std::clamp(ov, 0, 3);

    Vector3f camPos = rs_.Pipeline().FrameCamera().GetSource();
    f32 viewDist = std::sqrt(camPos.x * camPos.x + camPos.y * camPos.y + camPos.z * camPos.z);
    if (viewDist < 1.0f)
        return 0;

    const f32 aspect = (Height() > 0) ? (f32)Width() / (f32)Height() : 1.0f;
    Matrix44f proj = rs_.Pipeline().FrameCamera().ProjectionLH(aspect);

    f32 projM11 = proj.data[1][1];
    // An orthographic view has no distance in it: a unit covers the same
    // pixels wherever it stands.
    const f32 perUnit = rs_.Pipeline().FrameCamera().IsOrthographic() ? projM11 : projM11 / viewDist;
    f32 screenPixels = perUnit * (f32)Height() * 0.5f;
    if (screenPixels <= 0.001f)
        return 3;
    f32 deviation = 5.0f / screenPixels;

    static constexpr f32 kDeviations[4] = {0.0f, 1.0f, 2.0f, 4.0f};
    i32 selectedLOD = 4;
    do {
        --selectedLOD;
    } while (selectedLOD > 0 && deviation <= kDeviations[selectedLOD]);
    return std::clamp(selectedLOD, 0, 3);
}

bool RenderPipeline::InitDevice(gfx::GfxApi api, bool software) {

    // Preferred-device hint to the gfx layer: empty string falls back
    // to the backend's "best by VRAM / score" default. Setting it
    // here keeps the gfx layer's module-scope state in sync with
    // whatever the host loaded from .ini.
    gfx::SetPreferredDevice(rs_.Settings().PreferredDevice().c_str());

    impl_->gfx_ = gfx::CreateDevice(api, rs_.Settings().GraphicsDebug(), software);
    if (!impl_->gfx_)
        return false;

    // Cache the device's preferred depth-stencil format once. Every
    // subsequent CreateDepthTarget / PSO dsvFormat in this file (and
    // in the BLS PSO builder, debug renderer, etc.) reads from here.
    // On AMD this lands as D32_FLOAT_S8_UINT; on NVIDIA/Intel as
    // D24_UNORM_S8_UINT.
    impl_->depthStencilFormat_ = impl_->gfx_->PreferredDepthStencilFormat();

    rs_.CreateDeviceAssetManagers(*impl_->gfx_);

    // cbPerFrame_ is ring-mapped (WriteCbPerFrame) several times per frame —
    // once per pass that needs a distinct view/projection (particles, splats,
    // corn, ribbons, scene). With multiple viewports rendered sequentially into
    // one frame that count multiplies by the viewport count, and every slot
    // must stay live until its draws retire (viewports × passes ×
    // frames-in-flight). Size the ring generously so a busy multi-viewport
    // host can't reuse a slot the GPU is still reading.
    constexpr u32 kPerFrameCbRingSlots = 256;
    impl_->cbPerFrame_ = impl_->gfx_->CreateBuffer({
        .size = sizeof(CBPerFrame),
        .usage = gfx::BufferUsage::Constant | gfx::BufferUsage::CpuWritable,
        .ringSlotsHint = kPerFrameCbRingSlots,
    });

    if (!CreateShaders()) {
        CleanupGFX();
        return false;
    }
    if (!CreatePipelines()) {
        CleanupGFX();
        return false;
    }

    // Optional frame capture — builds its own shaders + compute PSO. Failure
    // here isn't fatal: capture just stays unavailable (it self-diagnoses).
    impl_->capture_.Init(*impl_->gfx_, api, impl_->depthStencilFormat_);

    if (!CreateDefaultResources()) {
        CleanupGFX();
        return false;
    }

    if (!InitBlsShaders(api)) {
#if defined(__EMSCRIPTEN__)
        // Web build: JS pre-fetches the BLS shader bundles into the
        // FetchContentProvider before wf_init runs. If they're still
        // missing here something upstream went wrong — keep the gfx
        // device live so the canvas can still clear-color, but any
        // BLS-dependent draw will fail loudly.
        std::fprintf(stderr,
                     "[bls] WARN: shaders unavailable; continuing for clear-color only\n");
#else
        CleanupGFX();
        return false;
#endif
    }

    return true;
}

bool RenderPipeline::InitBlsShaders(gfx::GfxApi api) {
    if (!impl_->gfx_ || !rs_.Scene().ActiveContentProvider())
        return false;

    rs_.Replaceables().SetContentProvider(rs_.Scene().ActiveContentProvider());

    // Splat→AssetManager wiring is now applied to every scene's SplatService by
    // RenderService (CreateDeviceAssetManagers / CreateScene), not just the
    // active one — see InitSceneServices.

    // Eagerly Acquire every SPL/UBR texture + SPN child-model slot the
    // event-data SLKs reference. Desktop only: the sync provider loads
    // them immediately during the next pump, so the textures persist
    // across splat births / deaths and survive animation changes.
    //
    // Skipped on web — every Acquire there is a Hive fetch the user
    // pays for, and most SLK entries are never touched by the loaded
    // model. wf_spawn_unit calls PrefetchEventAssetsForActor instead,
    // which Acquires only the SPL/UBR/SPN/FPT slots the spawned model's
    // event objects reference.
#ifndef __EMSCRIPTEN__
    if (io::IsSplCachePopulated())
        io::PrefetchEventAssetSlots(rs_.Assets());
#endif

    rs_.EnsureDncService();
    rs_.EnsureShadowService(*impl_->gfx_);
    rs_.EnsureGtaoService(*impl_->gfx_, impl_->gfx_->GetApi());
#if WDX_ENABLE_M3
    rs_.EnsureM3DeferredLightService(*impl_->gfx_, impl_->gfx_->GetApi());
#endif
    // DoF (EnsureDofService) is set up below alongside PostProcessService — both
    // need the shipped BLS shaders + the shared fullscreen-triangle VB, which
    // aren't created until the sprite/tonemap block further down.

    // Graphics-debug runs load the -g2 -O0 bundles from debug_shaders/
    // (staged by the WDX_BUILD_WC3_DEBUG_SHADERS pipeline) so the bytecode
    // maps back to slang source in RenderDoc / PIX / the validation layers.
    impl_->blsShaderCache_ = std::make_unique<bls::BlsShaderCache>(
        impl_->gfx_.get(), rs_.Scene().ActiveContentProvider(), api,
        rs_.Settings().GraphicsDebug());
    impl_->blsPrograms_ = std::make_unique<bls::BlsProgramCatalog>(impl_->blsShaderCache_.get());
    impl_->blsPsoBuilder_ = std::make_unique<bls::BlsPsoBuilder>(impl_->gfx_.get());

    // PSO pre-warm trace: load keys saved by previous runs, attach the
    // recorder so every cache-missed PSO during this run gets logged.
    // Trace file lives next to the host-provided gfx pipeline cache
    // (or empty/in-memory-only if the host didn't set one).
    {
        std::filesystem::path tracePath;
        const auto& pipelineCachePath = gfx::GetPipelineCachePath();
        if (!pipelineCachePath.empty()) {
            tracePath = pipelineCachePath.parent_path() / "pso_trace.bin";
        }
        impl_->blsPsoTrace_ = std::make_unique<bls::BlsPsoTrace>(tracePath);
        impl_->blsPsoBuilder_->SetTrace(impl_->blsPsoTrace_.get());
    }

    const bool allPrograms = LoadMissingShaders();

    // Refraction needs neither: its two passes generate their own fullscreen
    // triangle from SV_VertexID and its mask pass binds the particle stream.
    rs_.EnsureRefractionService(*impl_->gfx_, impl_->gfx_->GetApi());
    // Same for D3's distortion: a full-screen resolve and a side buffer, both
    // its own. Its WRITE half is ordinary D3 geometry and lives in the shading
    // model, so there is nothing else to hand it.
    rs_.EnsureDistortionService(*impl_->gfx_, impl_->gfx_->GetApi());
    // Multi-texture particles draw inside the transparent pass rather than
    // owning one, so this lives on the pipeline instead of the render service —
    // nothing outside the draw dispatch has anything to ask it.
    if (!impl_->multiTexParticles_) {
        impl_->multiTexParticles_ = std::make_unique<particle::MultiTexParticleService>();
        impl_->multiTexParticles_->Init(*impl_->gfx_, impl_->gfx_->GetApi());
    }
    if (!impl_->wowRibbons_) {
        impl_->wowRibbons_ = std::make_unique<ribbon::WowRibbonService>();
        impl_->wowRibbons_->Init(*impl_->gfx_, impl_->gfx_->GetApi());
    }
    if (!impl_->depthCopy_) {
        impl_->depthCopy_ = std::make_unique<DepthCopyService>();
        impl_->depthCopy_->Init(*impl_->gfx_, impl_->gfx_->GetApi());
    }
#if WDX_ENABLE_M3
    if (!impl_->sc2ScreenMask_) {
        impl_->sc2ScreenMask_ = std::make_unique<profiles::sc2_heroes::Sc2ScreenMaskService>();
        impl_->sc2ScreenMask_->Init(*impl_->gfx_, impl_->gfx_->GetApi());
    }
    if (!impl_->sc2Ssao_) {
        impl_->sc2Ssao_ = std::make_unique<renderer::sc2::Sc2SsaoService>();
        impl_->sc2Ssao_->Init(*impl_->gfx_, impl_->gfx_->GetApi());
    }
    if (!impl_->sc2Ground_) {
        impl_->sc2Ground_ = std::make_unique<profiles::sc2_heroes::Sc2Ground>();
        impl_->sc2Ground_->Init(*impl_->gfx_, impl_->gfx_->GetApi());
    }
    if (!impl_->sc2Dof_) {
        impl_->sc2Dof_ = std::make_unique<renderer::sc2::Sc2DofService>();
        impl_->sc2Dof_->Init(*impl_->gfx_, impl_->gfx_->GetApi());
    }
#endif
    if (!impl_->assao_) {
        impl_->assao_ = std::make_unique<assao::AssaoService>();
        impl_->assao_->Init(*impl_->gfx_, impl_->gfx_->GetApi());
    }
#if WDX_ENABLE_M2
    if (!impl_->wowLightBuffer_) {
        impl_->wowLightBuffer_ = std::make_unique<profiles::wow::WowLightBufferService>();
        impl_->wowLightBuffer_->Init(*impl_->gfx_, impl_->gfx_->GetApi());
    }
    if (!impl_->wowShadow_) {
        impl_->wowShadow_ = std::make_unique<profiles::wow::WowShadowService>();
        impl_->wowShadow_->Init(*impl_->gfx_);
    }
    if (!impl_->wowShadowMask_) {
        impl_->wowShadowMask_ = std::make_unique<profiles::wow::WowShadowMaskService>();
        impl_->wowShadowMask_->Init(*impl_->gfx_, impl_->gfx_->GetApi());
    }
    if (!impl_->wowSunQuery_) {
        impl_->wowSunQuery_ = std::make_unique<profiles::wow::WowSunQueryService>();
        impl_->wowSunQuery_->Init(*impl_->gfx_, impl_->gfx_->GetApi());
    }
    if (impl_->wowShadowFallback_ == gfx::TextureHandle::Invalid) {
        gfx::TextureDesc td{};
        td.width = 1;
        td.height = 1;
        td.arraySize = 1;
        td.format = gfx::Format::D32_FLOAT;
        td.usage = gfx::TextureUsage::DepthStencil | gfx::TextureUsage::ShaderResource;
        impl_->wowShadowFallback_ = impl_->gfx_->CreateTexture(td, nullptr);
        impl_->wowShadowFallbackCleared_ = false;
    }
#endif

    // All BLS frame-uniform CBs get mapped once per draw call. With
    // ~2000+ draws/frame on PE1-heavy scenes (BreeForge Birth) the
    // default 256-slot ring wraps mid-frame and corrupts earlier
    // descriptor writes (visible as light flicker / shading glitches
    // on Vulkan). Request a large ring on every hot CB; the slot
    // stride is small (each CB ~256-1KB), so total memory stays
    // reasonable (~32 MB across all hot CBs at 4096 slots).
    constexpr u32 kHotCbRingSlots = 4096;
    impl_->blsSdVsCb_ = impl_->gfx_->CreateBuffer({
        .size = sizeof(bls::SdVsCbA),
        .usage = gfx::BufferUsage::Constant | gfx::BufferUsage::CpuWritable,
        .ringSlotsHint = kHotCbRingSlots,
    });

    impl_->blsSdPsCb_ = impl_->gfx_->CreateBuffer({
        .size = sizeof(bls::SdPsCbA),
        .usage = gfx::BufferUsage::Constant | gfx::BufferUsage::CpuWritable,
        .ringSlotsHint = kHotCbRingSlots,
    });
    impl_->blsHdVsCb_ = impl_->gfx_->CreateBuffer({
        .size = sizeof(bls::HdVsCb),
        .usage = gfx::BufferUsage::Constant | gfx::BufferUsage::CpuWritable,
        .ringSlotsHint = kHotCbRingSlots,
    });

    // Written once per HD pass, so the default ring is enough.
    impl_->blsHdVsBlightCb_ = impl_->gfx_->CreateBuffer({
        .size = sizeof(bls::HdVsBlightCb),
        .usage = gfx::BufferUsage::Constant | gfx::BufferUsage::CpuWritable,
    });
    impl_->blsHdClusteredCb_ = impl_->gfx_->CreateBuffer({
        .size = sizeof(bls::HdPsClusteredCb),
        .usage = gfx::BufferUsage::Constant | gfx::BufferUsage::CpuWritable,
    });
    impl_->blsHdPsCb_ = impl_->gfx_->CreateBuffer({
        .size = sizeof(bls::HdPsCb),
        .usage = gfx::BufferUsage::Constant | gfx::BufferUsage::CpuWritable,
        .ringSlotsHint = kHotCbRingSlots,
    });
    // Hot too, now that the shadow pass writes them per alpha-tested layer
    // rather than once per actor — the cut-out silhouette needs that layer's
    // UV matrix and combined alpha, which vary within one actor.
    impl_->shadowVsCb_ = impl_->gfx_->CreateBuffer({
        .size = sizeof(bls::HdVsCb),
        .usage = gfx::BufferUsage::Constant | gfx::BufferUsage::CpuWritable,
        .ringSlotsHint = kHotCbRingSlots,
    });
    impl_->shadowPsCb_ = impl_->gfx_->CreateBuffer({
        .size = sizeof(bls::HdPsCb),
        .usage = gfx::BufferUsage::Constant | gfx::BufferUsage::CpuWritable,
        .ringSlotsHint = kHotCbRingSlots,
    });

    // The split-sum LUT is made by the first HD frame (RenderViewport).

    // No initial IBL apply: the probes are Warcraft III environment maps under
    // `Environment/EnvironmentMap/`, so loading them here opened that game's
    // install for every session. RenderService::EnsureWc3GameData marks the
    // mode dirty when the session loads Warcraft III content, and RenderFrame's
    // existing poll applies it — the same path every later mode change takes.

    // Build the engine-side ImGui adapter now that the BLS cache has been
    // pointed at the device + content provider. The adapter loads imgui.bls
    // (one VS, two PS perms) through the same cache. RTV format is the
    // swapchain backbuffer format; in HD mode ImGui draws live inside the
    // tonemap pass (target.color), in SD mode inside the main scene pass
    // (also target.color) — both write through the same sRGB RTV.
    rs_.EnsureImGui(*impl_->gfx_, *impl_->blsShaderCache_, gfx::Format::R8G8B8A8_UNORM_SRGB,
                    impl_->depthStencilFormat_);
#if WDX_ENABLE_IMGUI
    if (auto* im = rs_.ImGui())
        im->SetScenePictureTest([this](gfx::TextureHandle texture) {
            return std::any_of(impl_->targets_.begin(), impl_->targets_.end(),
                               [&](const auto& entry) { return entry.second.color == texture; });
        });
#endif

    // tonemapPSO_ is intentionally not part of the readiness check — it's
    // built lazily on first RunTonemapPass, against the actual swap-chain
    // RTV format (see comment in CreateShaders).
#if defined(__EMSCRIPTEN__)
    // The web host boots with SD's bundles and the fullscreen ones, and hands
    // HD's, crystal's and the effects' over later (LoadMissingShaders).
    (void)allPrograms;
    const bool ok = impl_->blsSdProgram_ != nullptr && impl_->blsSpriteVs_ != nullptr &&
                    impl_->blsTonemapPs_ != nullptr;
#else
    const bool ok = allPrograms;
#endif

    // Replay the saved PSO trace now that every BLS program is loaded
    // and the shadow / tonemap PSOs are built. This pre-warms the
    // pipeline cache with every key the previous run actually touched
    // before any draw fires, so the first frame doesn't stutter on
    // first-encounter PSO compiles. Entries whose program index or
    // permute index don't resolve (e.g. shaders recompiled with a
    // different perm count) silently no-op.
    if (ok && impl_->blsPsoTrace_ && impl_->blsPsoBuilder_) {
        const auto n = impl_->blsPsoTrace_->EntryCount();
        if (n > 0) {
            std::fprintf(stderr, "[bls] pso-trace: replaying %zu PSOs\n", n);
            impl_->blsPsoBuilder_->SetReplayMode(true);
            impl_->blsPsoTrace_->Replay(*impl_->blsPsoBuilder_, *impl_->blsPrograms_);
            impl_->blsPsoBuilder_->SetReplayMode(false);
            const auto& s = impl_->blsPsoBuilder_->Stats();
            std::fprintf(stderr,
                         "[bls] pso-trace: replay built %llu PSOs, %llu were already cached\n",
                         (unsigned long long)s.replayCacheBuilds, (unsigned long long)s.cacheHits);
        } else {
            std::fprintf(stderr, "[bls] pso-trace: no saved trace (this run will record one)\n");
        }
    }

    if (!ok) {
        std::fprintf(stderr,
                     "[bls] InitBlsShaders incomplete: "
                     "SD=%p SD_on_HD=%p HD=%p Crystal=%p CornFx=%p "
                     "spriteVs=%p tonemapPs=%p tonemapPSOs=%zu\n",
                     (void*)impl_->blsSdProgram_, (void*)impl_->blsSdOnHdProgram_,
                     (void*)impl_->blsHdProgram_, (void*)impl_->blsCrystalProgram_,
                     (void*)impl_->blsCornFxProgram_, (void*)impl_->blsSpriteVs_,
                     (void*)impl_->blsTonemapPs_, impl_->tonemapPSOs_.size());
    }
    return ok;
}

bool RenderPipeline::LoadMissingShaders() {
    auto& im = *impl_;
    if (!im.gfx_ || !im.blsPrograms_ || !im.blsShaderCache_)
        return false;

    // A program whose bundle the provider lacks stays null, and the catalog
    // keeps no record of the miss, so the next call asks again.
    auto load = [&](const bls::BlsProgram*& slot, const bls::BlsProgramDef& def) {
        if (slot)
            return;
        slot = im.blsPrograms_->Load(def);
        if (!slot || !slot->IsValid())
            return;
        // The permuters encode one pack's layout. A pack built for another
        // client (a 2.0.0 hd.bls has 144 / 512 permutations) would have every
        // index land on a different feature set, or out of range, so say so up
        // front.
        const bls::PermuteCounts want = bls::ExpectedPermuteCounts(slot->id);
        const auto haveVs = static_cast<u32>(slot->vs->PermuteCount());
        const auto havePs = static_cast<u32>(slot->ps->PermuteCount());
        if (haveVs != want.vs || havePs != want.ps) {
            std::fprintf(stderr,
                         "[bls] ERROR: program %u bundle has %u/%u permutations, the 3.0.0 "
                         "layout expects %u/%u — rebuild or restage the shader pack\n",
                         static_cast<u32>(slot->id), haveVs, havePs, want.vs, want.ps);
        }
    };
    load(im.blsSdProgram_, {bls::GxShaderID::SD, "SD_HighSpec", "SD"});
    // 3.0.0 ships no SD_on_HD vertex shader: sd_on_hd_ps reads the HD VS's
    // outputs (TEXCOORD10/11), and so does crystal_ps.
    load(im.blsSdOnHdProgram_, {bls::GxShaderID::SD_on_HD, "HD", "SD_on_HD"});
    load(im.blsHdProgram_, {bls::GxShaderID::HD, "HD", "HD"});
    load(im.blsCrystalProgram_, {bls::GxShaderID::Crystal, "HD", "Crystal"});

    // The BLS catalog name strings are the engine's wire-format shader
    // filenames on disk — preserved verbatim for interoperability with
    // shipped game data. Our own symbol names (GxShaderID::CornFx,
    // blsCornFxProgram_) are trademark-neutral.
    const bool hadCornFx = im.blsCornFxProgram_ != nullptr;
    load(im.blsCornFxProgram_, {bls::GxShaderID::CornFx, "PopcornFX", "PopcornFX"});

    // Hand the corn fx service the renderer's gfx + BLS resources so its
    // per-emitter CornEffectsGfxBackend can issue draws. Diffuse-texture
    // paths come from the .pkb's renderer property block and route
    // through AssetManager slots: each layer Acquires a slot at
    // prepare() time and reads its current handle via TextureOf() at
    // submit() time — the host's needs-pump drives the actual fetch +
    // decode and the slot's payload swaps in transparently.
    if (!hadCornFx && im.blsCornFxProgram_) {
        corn_effects::CornEffectsGfxBackend::Init pInit;
        pInit.device = im.gfx_.get();
        pInit.program = im.blsCornFxProgram_;
        pInit.psoBuilder = im.blsPsoBuilder_.get();
        pInit.textures = &rs_.Textures();
        pInit.samplers = &rs_.Samplers();
        pInit.assets   = &rs_.Assets();
        pInit.slotAcquire = [&rs = rs_](std::string_view path, bool linear) {
            return rs.Assets().Acquire(assets::AssetKind::Texture,
                                       linear ? assets::kTextureLinearSubKind : assets::kSoleSubKind, path);
        };
        // Apply to every scene's corn service (current + future). The applier
        // runs immediately for existing scenes and at CreateScene() for new ones.
        rs_.SetCornBackendInitApplier(
            [pInit](corn_effects::CornEffectsService& corn) { corn.SetBackendInit(pInit); });
    }

    if (!im.blsSpriteVs_)
        im.blsSpriteVs_ = im.blsShaderCache_->Acquire(gfx::ShaderStage::Vertex, "sprite");
    if (!im.blsTonemapPs_)
        im.blsTonemapPs_ = im.blsShaderCache_->Acquire(gfx::ShaderStage::Pixel, "tonemap");
    if (!im.blsDistortionPs_)
        im.blsDistortionPs_ = im.blsShaderCache_->Acquire(gfx::ShaderStage::Pixel, "distortion");

    if (im.tonemapVB_ == gfx::BufferHandle::Invalid && im.blsSpriteVs_ &&
        im.blsSpriteVs_->PermuteCount() != 0 && im.blsTonemapPs_ &&
        im.blsTonemapPs_->PermuteCount() != 0) {
        struct TonemapVertex {
            f32 x, y, z;
            f32 u, v;
        };

        static const TonemapVertex kTonemapVerts[3] = {

            {-1.0f, 1.0f, 0.0f, 0.0f, 0.0f},
            {3.0f, 1.0f, 0.0f, 2.0f, 0.0f},
            {-1.0f, -3.0f, 0.0f, 0.0f, 2.0f},
        };
        im.tonemapVB_ = im.gfx_->CreateBuffer(
            {
                .size = sizeof(kTonemapVerts),
                .usage = gfx::BufferUsage::Vertex,
            },
            kTonemapVerts);

        // Tonemap PSO creation is deferred to RunTonemapPass (see
        // EnsureTonemapPso) — we don't know the swap-chain RTV format yet,
        // and on macOS / Metal the surface only exposes BGRA8 family, not
        // RGBA8. Building the PSO now with a hardcoded R8G8B8A8_UNORM_SRGB
        // would mismatch the BGRA8 swap-chain renderpass at BindPipeline
        // time and silently drop every present.

        im.tonemapPsCb_ = im.gfx_->CreateBuffer({
            .size = 16,
            .usage = gfx::BufferUsage::Constant | gfx::BufferUsage::CpuWritable,
        });
        gfx::SamplerDesc sd;
        sd.minFilter = gfx::Filter::Linear;
        sd.magFilter = gfx::Filter::Linear;
        sd.addressU = gfx::AddressMode::Clamp;
        sd.addressV = gfx::AddressMode::Clamp;
        sd.addressW = gfx::AddressMode::Clamp;
        im.tonemapSampler_ = im.gfx_->CreateSampler(sd);
    }

    // Post-process service (HDR bloom). Reuses the
    // sprite VS + the tonemap pass's 3-vertex fullscreen-triangle VB,
    // so its Init has to come after the tonemap setup above.
    if (im.tonemapVB_ != gfx::BufferHandle::Invalid) {
        rs_.EnsurePostProcessService(*im.gfx_, im.gfx_->GetApi(), *im.blsShaderCache_,
                                     im.tonemapVB_);
        // Depth of field runs the shipped depthoffield.bls through the same
        // sprite VS + fullscreen-triangle VB as bloom/tonemap.
        rs_.EnsureDofService(*im.gfx_, im.gfx_->GetApi(), *im.blsShaderCache_, im.tonemapVB_);
        if (!im.wc3Fog_) {
            im.wc3Fog_ = std::make_unique<profiles::wc3::Wc3FogService>();
            im.wc3Fog_->Init(*im.gfx_, *im.blsShaderCache_, im.tonemapVB_, kHdrSceneFormat);
        }
        rs_.EnsureDistortionService(*im.gfx_, im.gfx_->GetApi())
            .SetWc3Program(im.blsSpriteVs_, im.blsDistortionPs_, im.tonemapVB_);
    }

    return im.blsSdProgram_ && im.blsSdOnHdProgram_ && im.blsHdProgram_ && im.blsSpriteVs_ &&
           im.blsTonemapPs_;
}

void RenderPipeline::SetEnvProbe(const std::string& relPath) {
    if (!impl_->gfx_ || !rs_.HasDeviceAssetManagers())
        return;

    rs_.Textures().ReleaseOwned(kIblFromProbeName);
    rs_.Textures().ReleaseOwned(kIblToProbeName);

    gfx::TextureHandle fromHandle = gfx::TextureHandle::Invalid;
    i32 faceSize = 0;
    if (!relPath.empty() && rs_.Scene().ActiveContentProvider()) {
        auto probe = ibl::LoadEnvProbe(*impl_->gfx_, *rs_.Scene().ActiveContentProvider(), relPath);
        if (probe.handle != gfx::TextureHandle::Invalid) {
            fromHandle = probe.handle;
            faceSize = probe.faceSize;
        }
    }
    impl_->iblProbeFromContent_ = fromHandle != gfx::TextureHandle::Invalid;
    if (fromHandle == gfx::TextureHandle::Invalid && !impl_->iblProbesPending_) {
        std::fprintf(stderr,
                     "[ibl] WARN: probe '%s' failed to load — using debug "
                     "procedural\n",
                     relPath.c_str());
        fromHandle = ibl::CreateDebugFacesEnvProbe(*impl_->gfx_);
        faceSize = ibl::kEnvProbeSize;
    }
    // Still on its way: unbound, which the HD pass draws as no probe.
    if (fromHandle != gfx::TextureHandle::Invalid) {
        rs_.Textures().RegisterOwned(kIblFromProbeName, fromHandle);
        impl_->iblProbeMipCount_ = ibl::EngineProbeMipCount(faceSize);
    }

    impl_->iblDayNightLoaded_ = false;
    rs_.Textures().ReleaseOwned(kIblDayProbeName);
    rs_.Textures().ReleaseOwned(kIblNightProbeName);
}

void RenderPipeline::SetDayNightProbes(const std::string& dayPath, const std::string& nightPath) {
    if (!impl_->gfx_ || !rs_.HasDeviceAssetManagers() || !rs_.Scene().ActiveContentProvider())
        return;

    rs_.Textures().ReleaseOwned(kIblDayProbeName);
    rs_.Textures().ReleaseOwned(kIblNightProbeName);
    impl_->iblDayNightLoaded_ = false;
    impl_->iblDayMipCount_ = 0.0f;
    impl_->iblNightMipCount_ = 0.0f;

    // Returns the face size of the loaded probe, 0 when it did not load.
    auto loadProbe = [&](const std::string& path, const char* slotName) -> i32 {
        if (path.empty())
            return 0;
        auto probe = ibl::LoadEnvProbe(*impl_->gfx_, *rs_.Scene().ActiveContentProvider(), path);
        if (probe.handle == gfx::TextureHandle::Invalid) {
            if (!impl_->iblProbesPending_)
                std::fprintf(stderr, "[dnc] day/night IBL load failed: %s\n", path.c_str());
            return 0;
        }
        rs_.Textures().RegisterOwned(slotName, probe.handle);
        return probe.faceSize;
    };

    const i32 daySize = loadProbe(dayPath, kIblDayProbeName);
    const i32 nightSize = loadProbe(nightPath, kIblNightProbeName);
    if (daySize > 0 && nightSize > 0) {
        impl_->iblDayMipCount_ = ibl::EngineProbeMipCount(daySize);
        impl_->iblNightMipCount_ = ibl::EngineProbeMipCount(nightSize);
        impl_->iblDayNightLoaded_ = true;
    } else {

        rs_.Textures().ReleaseOwned(kIblDayProbeName);
        rs_.Textures().ReleaseOwned(kIblNightProbeName);
    }
}

void RenderPipeline::ApplyIblMode(IblMode mode) {
    impl_->iblApplied_ = true;
    impl_->iblOfDungeon_ = io::GetCurrentTileset() == io::Tileset::Dungeon;
    switch (mode) {
    case IblMode::DayNight:
        // `[DayEnvironmentMap]`, `[NightEnvironmentMap]`: every tileset has one
        // pair but the dungeon, whose one probe serves day and night.
        if (impl_->iblOfDungeon_) {
            SetEnvProbe(ibl::kDungeonIblPath);
            return;
        }
        SetDayNightProbes(ibl::kDayIblPath, ibl::kNightIblPath);

        // Still on their way, they have no stand-in: no probe until they land.
        if (!impl_->iblDayNightLoaded_)
            SetEnvProbe(impl_->iblProbesPending_ ? std::string() : ibl::kPortraitIblPath);
        return;
    case IblMode::Dungeon:
        SetEnvProbe(ibl::kDungeonIblPath);
        return;
    case IblMode::Sunset:
        SetEnvProbe(ibl::kSunsetIblPath);
        return;
    case IblMode::Portrait:
        break;
    }
    SetEnvProbe(ibl::kPortraitIblPath);
}

void RenderPipeline::ShutdownBlsShaders() {
    impl_->blsSdProgram_ = nullptr;
    impl_->blsSdOnHdProgram_ = nullptr;
    impl_->blsHdProgram_ = nullptr;
    impl_->blsCrystalProgram_ = nullptr;
    impl_->blsCornFxProgram_ = nullptr;

    impl_->blsSpriteVs_ = nullptr;
    impl_->blsTonemapPs_ = nullptr;
    impl_->blsDistortionPs_ = nullptr;
    if (impl_->gfx_) {
        impl_->gfx_->Destroy(impl_->blsSdVsCb_);
        impl_->blsSdVsCb_ = gfx::BufferHandle::Invalid;
        impl_->gfx_->Destroy(impl_->blsSdPsCb_);
        impl_->blsSdPsCb_ = gfx::BufferHandle::Invalid;
        impl_->gfx_->Destroy(impl_->blsHdVsCb_);
        impl_->blsHdVsCb_ = gfx::BufferHandle::Invalid;
        for (gfx::BufferHandle* b : {&impl_->blsHdVsBlightCb_, &impl_->blsHdClusteredCb_,
                                     &impl_->blsHdLightsSb_, &impl_->blsHdLightIndicesSb_,
                                     &impl_->blsHdClustersSb_}) {
            if (*b != gfx::BufferHandle::Invalid)
                impl_->gfx_->Destroy(*b);
            *b = gfx::BufferHandle::Invalid;
        }
        impl_->blsHdLightsCapacity_ = 0;
        impl_->blsHdLightIndicesCapacity_ = 0;
        impl_->blsHdClustersCapacity_ = 0;
        for (RenderPipeline::ShadowPsos& set : impl_->shadowPsos_) {
            for (gfx::PipelineHandle* p :
                 {&set.skinned, &set.rigid, &set.skinnedAlphaTest, &set.rigidAlphaTest}) {
                if (*p != gfx::PipelineHandle::Invalid)
                    impl_->gfx_->Destroy(*p);
                *p = gfx::PipelineHandle::Invalid;
            }
        }
        impl_->shadowPsosBuilt_ = false;
        if (impl_->shadowVsCb_ != gfx::BufferHandle::Invalid) {
            impl_->gfx_->Destroy(impl_->shadowVsCb_);
            impl_->shadowVsCb_ = gfx::BufferHandle::Invalid;
        }
        if (impl_->shadowPsCb_ != gfx::BufferHandle::Invalid) {
            impl_->gfx_->Destroy(impl_->shadowPsCb_);
            impl_->shadowPsCb_ = gfx::BufferHandle::Invalid;
        }
        impl_->gfx_->Destroy(impl_->blsHdPsCb_);
        impl_->blsHdPsCb_ = gfx::BufferHandle::Invalid;

        if (rs_.HasDeviceAssetManagers()) {
            rs_.Textures().ReleaseOwned(kIblFromProbeName);
            rs_.Textures().ReleaseOwned(kIblToProbeName);
            rs_.Textures().ReleaseOwned(kIblDayProbeName);
            rs_.Textures().ReleaseOwned(kIblNightProbeName);
            rs_.Textures().ReleaseOwned(kIblSplitSumLutName);
        }
        impl_->iblDayNightLoaded_ = false;
        impl_->iblProbeFromContent_ = false;
    }
    // Flush the PSO trace before tearing the builder down — Save()
    // is a no-op if nothing changed this run. Detach first so the
    // builder's Clear() can't append more keys mid-shutdown.
    if (impl_->blsPsoBuilder_)
        impl_->blsPsoBuilder_->SetTrace(nullptr);
    if (impl_->blsPsoTrace_)
        impl_->blsPsoTrace_->Save();
    if (impl_->blsPsoBuilder_)
        impl_->blsPsoBuilder_->Clear();
    if (impl_->blsPrograms_)
        impl_->blsPrograms_->Clear();
#if WDX_ENABLE_OVERWATCH
    if (impl_->owShading_)
        impl_->owShading_->ReleaseShaders();
#endif
    if (impl_->blsShaderCache_)
        impl_->blsShaderCache_->ReleaseAll();
    impl_->blsPsoBuilder_.reset();
    impl_->blsPsoTrace_.reset();
    impl_->blsPrograms_.reset();
    impl_->blsShaderCache_.reset();
}

void RenderPipeline::CreateSceneTextures(RenderTarget& t, i32 w, i32 h) {
    t.hdrColor = impl_->gfx_->CreateColorTarget(w, h, kHdrSceneFormat);
    t.hdrColorFormat = kHdrSceneFormat;
    t.depth = impl_->gfx_->CreateDepthTarget(w, h, impl_->depthStencilFormat_);
    // G-buffer slot 1 + slot 2 (HD MRT pass writes linear depth + world
    // normal alongside the HDR scene colour). Always created — SD mode
    // simply doesn't bind them.
    t.linearDepth = impl_->gfx_->CreateColorTarget(w, h, kLinearDepthFormat);
    t.normalBuffer = impl_->gfx_->CreateColorTarget(w, h, kNormalBufferFormat);
    t.lightBuffer = impl_->gfx_->CreateColorTarget(w, h, kLightBufferFormat);
    t.shadowMask = impl_->gfx_->CreateColorTarget(w, h, kShadowMaskFormat);
    t.wowAo = impl_->gfx_->CreateColorTarget(w, h, kWowAoFormat);
    t.softDepth = impl_->gfx_->CreateColorTarget(w, h, kLinearDepthFormat);
    t.gbufDiffuse = impl_->gfx_->CreateColorTarget(w, h, kGBufferDiffuseFormat);
    // GTAO outputs. Four R8 AO slots + one RGBA8 bent normal, full-res.
    //   Raw       — main-pass output.
    //   Denoised  — spatial-denoised, pre-temporal.
    //   aoBuffer  — current-frame final (temporal output, apply input).
    //   History   — previous-frame final; GtaoService swaps roles per
    //               frame so we never copy.
    //   BentNormal— MRT slot 1 of the main pass (RGBA8 view-space).
    t.aoBufferRaw = impl_->gfx_->CreateColorTarget(w, h, kAoBufferFormat);
    t.aoBufferDenoised = impl_->gfx_->CreateColorTarget(w, h, kAoBufferFormat);
    t.aoBuffer = impl_->gfx_->CreateColorTarget(w, h, kAoBufferFormat);
    t.aoBufferHistory = impl_->gfx_->CreateColorTarget(w, h, kAoBufferFormat);
    t.bentNormalBuffer = impl_->gfx_->CreateColorTarget(w, h, kBentNormalBufferFormat);
    t.linearDepthHistory = impl_->gfx_->CreateColorTarget(w, h, kLinearDepthFormat);
    t.bloomScratchA = impl_->gfx_->CreateColorTarget(w, h, kHdrSceneFormat);
    t.bloomScratchB = impl_->gfx_->CreateColorTarget(w, h, kHdrSceneFormat);
    t.width = w;
    t.height = h;
}

void RenderPipeline::DestroySceneTextures(RenderTarget& t) {
    impl_->gfx_->Destroy(t.depth);
    impl_->gfx_->Destroy(t.hdrColor);
    impl_->gfx_->Destroy(t.linearDepth);
    impl_->gfx_->Destroy(t.normalBuffer);
    impl_->gfx_->Destroy(t.lightBuffer);
    impl_->gfx_->Destroy(t.shadowMask);
    impl_->gfx_->Destroy(t.wowAo);
    impl_->gfx_->Destroy(t.softDepth);
    impl_->gfx_->Destroy(t.gbufDiffuse);
    impl_->gfx_->Destroy(t.aoBufferRaw);
    impl_->gfx_->Destroy(t.aoBufferDenoised);
    impl_->gfx_->Destroy(t.aoBuffer);
    impl_->gfx_->Destroy(t.aoBufferHistory);
    impl_->gfx_->Destroy(t.bentNormalBuffer);
    impl_->gfx_->Destroy(t.linearDepthHistory);
    impl_->gfx_->Destroy(t.bloomScratchA);
    impl_->gfx_->Destroy(t.bloomScratchB);
    impl_->gfx_->Destroy(t.faceColor);
    impl_->gfx_->Destroy(t.faceDepth);
    t.d2rSmaa.Release(*impl_->gfx_);
    t.d4Taa.Release(*impl_->gfx_);
    t.faceColor = gfx::TextureHandle::Invalid;
    t.faceDepth = gfx::TextureHandle::Invalid;
}

void RenderPipeline::FitScene(RenderTarget& t, i32 percent) {
    const auto size = profiles::wc3::Wc3SceneSizeFor(t.outputWidth, t.outputHeight, percent);
    if (size.width == t.width && size.height == t.height)
        return;
    DestroySceneTextures(t);
    CreateSceneTextures(t, size.width, size.height);
    // The last frame's occlusion went with them.
    t.gtao = {};
}

RenderTargetId RenderPipeline::CreateSwapChainTarget(void* nativeWindowHandle, i32 w, i32 h) {
    if (!impl_->gfx_)
        return 0;

    RenderTarget target;
    target.id = impl_->nextTargetId_++;
    target.swap = impl_->gfx_->CreateSwapChain(nativeWindowHandle, w, h);
    if (target.swap == gfx::SwapChainHandle::Invalid)
        return 0;

    target.color = impl_->gfx_->GetSwapChainBackBuffer(target.swap);
    target.colorLinear = impl_->gfx_->GetSwapChainBackBufferLinear(target.swap);
    target.colorFormat = impl_->gfx_->GetSwapChainFormat(target.swap);
    target.outputWidth = w;
    target.outputHeight = h;
    CreateSceneTextures(target, w, h);

    RenderTargetId id = target.id;
    impl_->targets_[id] = target;

    // Mirror the new target's size into the pipeline-wide width_/height_
    // so DebugRenderer / cameras / aspect-ratio queries pick up the real
    // surface dimensions immediately. Previously only ResizePrimaryTarget
    // updated these, which meant the very first frame (before any
    // framebuffer-size event reached us) computed everything against the
    // 800x600 default.
    if (impl_->primaryTargetId_ == 0 || impl_->primaryTargetId_ == id) {
        impl_->width_ = w;
        impl_->height_ = h;
    }
    return id;
}

RenderTargetId RenderPipeline::CreateOffscreenTarget(i32 w, i32 h, gfx::Format colorFormat) {
    if (!impl_->gfx_)
        return 0;

    RenderTarget target;
    target.id = impl_->nextTargetId_++;
    target.swap = gfx::SwapChainHandle::Invalid; // headless — no presentable surface

    // Composite destination. Offscreen has no sRGB-vs-linear back-buffer pair,
    // so colorLinear mirrors color (matching ResizePrimaryTarget's no-swap path).
    target.color = impl_->gfx_->CreateColorTarget(w, h, colorFormat);
    target.colorLinear = target.color;
    target.colorFormat = colorFormat;
    // Same auxiliary G-buffer / GTAO / bloom set every target carries (HD MRT
    // and post-process bind these; SD simply doesn't).
    target.outputWidth = w;
    target.outputHeight = h;
    CreateSceneTextures(target, w, h);

    // Headless targets never become primary and don't touch pipeline-wide
    // width_/height_ — those track the presentable surface.
    RenderTargetId id = target.id;
    impl_->targets_[id] = target;
    return id;
}

void RenderPipeline::DestroyTarget(RenderTargetId id) {
    auto it = impl_->targets_.find(id);
    if (it == impl_->targets_.end() || !impl_->gfx_)
        return;
    auto& t = it->second;
    DestroySceneTextures(t);
    if (t.swap != gfx::SwapChainHandle::Invalid) {
        // color / colorLinear are owned by the swap-chain — released with it.
        impl_->gfx_->DestroySwapChain(t.swap);
    } else {
        // Offscreen color is ours; colorLinear aliases it, so destroy once.
        impl_->gfx_->Destroy(t.color);
    }
    if (impl_->activeTarget_ == &t)
        impl_->activeTarget_ = nullptr;
    if (impl_->primaryTargetId_ == id)
        impl_->primaryTargetId_ = 0;
    impl_->targets_.erase(it);
}

void RenderPipeline::ResizePrimaryTarget(i32 w, i32 h) {
    auto* target = PrimaryTarget();
    if (!target || !impl_->gfx_)
        return;

    auto& t = *target;
    DestroySceneTextures(t);

    if (t.swap != gfx::SwapChainHandle::Invalid) {
        impl_->gfx_->ResizeSwapChain(t.swap, w, h);
        t.color = impl_->gfx_->GetSwapChainBackBuffer(t.swap);
        t.colorLinear = impl_->gfx_->GetSwapChainBackBufferLinear(t.swap);
        t.colorFormat = impl_->gfx_->GetSwapChainFormat(t.swap);
    } else {
        impl_->gfx_->Destroy(t.color);
        // Gamma frames write display bytes to a UNORM target; tonemapped ones
        // composite to an _SRGB target and let the RTV do the encode. The profile
        // is what knows which — this used to ask the render mode and SceneHdrInSd,
        // which answers wrong for a World of Warcraft scene (gamma in both modes).
        const gfx::Format offFmt = CompositeColorFormat();
        t.color = impl_->gfx_->CreateColorTarget(w, h, offFmt);
        t.colorLinear = t.color;
        t.colorFormat = offFmt;
    }

    t.outputWidth = w;
    t.outputHeight = h;
    CreateSceneTextures(t, w, h);

    impl_->width_ = w;
    impl_->height_ = h;

    // History buffers were destroyed and recreated above; the GPU side
    // contains uninitialised memory. Force the temporal pass to
    // pass-through current AO on the next frame instead of EMA-blending
    // against undefined values.
    if (auto* g = rs_.GetGtaoService())
        g->ResetHistory();
}

void RenderPipeline::CleanupGFX() {

    // Everything below releases GPU resources, and teardown typically
    // follows the last Present immediately — so those resources can still
    // be referenced by frames the GPU has not finished. D3D11's immediate
    // context hides that; the explicit backends do not (D3D12 only flushes
    // in ~D3D12Device, long after these Destroy calls). Wait once here so
    // every release below is safe on every backend.
    if (impl_->gfx_)
        impl_->gfx_->WaitIdle();

    // ImGui adapter releases its GPU resources through the device, so it
    // must go down before the device is dropped at the end of this routine.
    // The asset managers are destroyed after the device (see the
    // destruction-order contract in render_service_impl.h), so their
    // destructors cannot free GPU handles. Do it here, while it is alive.
    rs_.Textures().ReleaseGpu();
    rs_.Samplers().ReleaseGpu();
    rs_.Replaceables().Shutdown();

    rs_.ShutdownImGui();

    ShutdownBlsShaders();

    if (impl_->gfx_) {

        impl_->gfx_->Destroy(impl_->lineVS_);
        impl_->gfx_->Destroy(impl_->linePS_);
        impl_->gfx_->Destroy(impl_->linePSOHdr_);
        impl_->gfx_->Destroy(impl_->linePSOGbuf_);
        for (const auto& e : impl_->linePSOSd_.entries)
            impl_->gfx_->Destroy(e.pso);
        impl_->linePSOSd_.entries.clear();
        impl_->gfx_->Destroy(impl_->overlayLinePSOHdr_);
        impl_->gfx_->Destroy(impl_->overlayLinePSOGbuf_);
        for (const auto& e : impl_->overlayLinePSOSd_.entries)
            impl_->gfx_->Destroy(e.pso);
        impl_->overlayLinePSOSd_.entries.clear();
        impl_->gfx_->Destroy(impl_->behindLinePSOHdr_);
        impl_->gfx_->Destroy(impl_->behindLinePSOGbuf_);
        for (const auto& e : impl_->behindLinePSOSd_.entries)
            impl_->gfx_->Destroy(e.pso);
        impl_->behindLinePSOSd_.entries.clear();
        impl_->gfx_->Destroy(impl_->strokePSOHdr_);
        impl_->gfx_->Destroy(impl_->strokePSOGbuf_);
        for (const auto& e : impl_->strokePSOSd_.entries)
            impl_->gfx_->Destroy(e.pso);
        impl_->strokePSOSd_.entries.clear();
        impl_->gfx_->Destroy(impl_->overlayStrokePSOHdr_);
        impl_->gfx_->Destroy(impl_->overlayStrokePSOGbuf_);
        for (const auto& e : impl_->overlayStrokePSOSd_.entries)
            impl_->gfx_->Destroy(e.pso);
        impl_->overlayStrokePSOSd_.entries.clear();
        impl_->gfx_->Destroy(impl_->behindStrokePSOHdr_);
        impl_->gfx_->Destroy(impl_->behindStrokePSOGbuf_);
        for (const auto& e : impl_->behindStrokePSOSd_.entries)
            impl_->gfx_->Destroy(e.pso);
        impl_->behindStrokePSOSd_.entries.clear();
        for (auto& [fmt, pso] : impl_->tonemapPSOs_)
            impl_->gfx_->Destroy(pso);
        impl_->tonemapPSOs_.clear();
        for (auto& [fmt, pso] : impl_->debugCopyPSOs_)
            impl_->gfx_->Destroy(pso);
        impl_->debugCopyPSOs_.clear();
        ReleaseProfileTonemap();
        impl_->gfx_->Destroy(impl_->profileTonemapCb_);
        impl_->profileTonemapCb_ = gfx::BufferHandle::Invalid;
        impl_->gfx_->Destroy(impl_->d4Clut_);
        impl_->d4Clut_ = gfx::TextureHandle::Invalid;
        for (const auto& grade : impl_->sc2Grades_)
            impl_->gfx_->Destroy(grade.texture);
        impl_->sc2Grades_.clear();
        impl_->gfx_->Destroy(impl_->debugCopyVs_);
        impl_->gfx_->Destroy(impl_->debugCopyPs_);
        impl_->debugCopyVs_ = gfx::ShaderHandle::Invalid;
        impl_->debugCopyPs_ = gfx::ShaderHandle::Invalid;
        impl_->gfx_->Destroy(impl_->tonemapVB_);
        impl_->gfx_->Destroy(impl_->tonemapPsCb_);
        impl_->gfx_->Destroy(impl_->tonemapSampler_);
        impl_->tonemapVB_ = gfx::BufferHandle::Invalid;
        impl_->tonemapPsCb_ = gfx::BufferHandle::Invalid;
        impl_->tonemapSampler_ = gfx::SamplerHandle::Invalid;

        impl_->capture_.Shutdown();

        impl_->gfx_->Destroy(impl_->cbPerFrame_);

        rs_.Debug().DestroyResources();

        // The post-process / GTAO / DoF services cache the IGFXDevice and
        // release their PSOs, shaders and buffers through it. Nothing tore
        // them down here, and ~PostProcessService calls Shutdown() on the
        // way out — which, once the device is destroyed at the end of this
        // routine, dereferences a dangling pointer. That is the D3D12
        // crash-on-exit: D3D11 happened to read freed-but-mapped memory and
        // survive, D3D12 access-violated (0xC0000005 reading -1). GTAO and
        // DoF never had Shutdown() called at all and simply leaked.
        // Release all three while the device is still alive.
        if (auto* pp = rs_.GetPostProcessService())
            pp->Shutdown();
        if (auto* g = rs_.GetGtaoService())
            g->Shutdown();
        if (auto* d = rs_.GetDofService())
            d->Shutdown();
        if (auto* r = rs_.GetRefractionService())
            r->Shutdown();
        if (auto* ds = rs_.GetDistortionService())
            ds->Shutdown();
        if (auto* s = rs_.GetShadowService())
            s->SetDevice(nullptr);
        if (impl_->multiTexParticles_)
            impl_->multiTexParticles_->Shutdown();
        if (impl_->wowRibbons_)
            impl_->wowRibbons_->Shutdown();
        if (impl_->depthCopy_) {
            impl_->depthCopy_->Shutdown();
            impl_->depthCopy_.reset();
        }
        if (impl_->wc3Fog_) {
            impl_->wc3Fog_->Shutdown();
            impl_->wc3Fog_.reset();
        }
        impl_->cmaa_.reset();
        if (impl_->assao_) {
            impl_->assao_->Shutdown();
            impl_->assao_.reset();
        }
#if WDX_ENABLE_M3
        if (impl_->sc2ScreenMask_) {
            impl_->sc2ScreenMask_->Shutdown();
            impl_->sc2ScreenMask_.reset();
        }
        if (impl_->sc2Ssao_) {
            impl_->sc2Ssao_->Shutdown();
            impl_->sc2Ssao_.reset();
        }
        if (impl_->sc2Ground_) {
            impl_->sc2Ground_->Shutdown();
            impl_->sc2Ground_.reset();
        }
        if (impl_->sc2Fxaa_) {
            impl_->sc2Fxaa_->Shutdown();
            impl_->sc2Fxaa_.reset();
        }
        if (impl_->sc2Dof_) {
            impl_->sc2Dof_->Shutdown();
            impl_->sc2Dof_.reset();
        }
#endif
#if WDX_ENABLE_M2
        if (impl_->wowLightBuffer_) {
            impl_->wowLightBuffer_->Shutdown();
            impl_->wowLightBuffer_.reset();
        }
        if (impl_->wowShadow_) {
            impl_->wowShadow_->Shutdown();
            impl_->wowShadow_.reset();
        }
        if (impl_->wowShadowMask_) {
            impl_->wowShadowMask_->Shutdown();
            impl_->wowShadowMask_.reset();
        }
        if (impl_->wowSunQuery_) {
            impl_->wowSunQuery_->Shutdown();
            impl_->wowSunQuery_.reset();
        }
        if (impl_->wowShadowFallback_ != gfx::TextureHandle::Invalid)
            impl_->gfx_->Destroy(impl_->wowShadowFallback_);
        impl_->wowShadowFallback_ = gfx::TextureHandle::Invalid;
#endif
#if WDX_ENABLE_M3
        if (auto* dl = rs_.GetM3DeferredLightService())
            dl->Shutdown();
#endif
        // UnlitShading owns shaders, a constant buffer and a PSO cache through
        // the same device, and has the same destructor-ordering hazard the
        // three above shipped with. Released here for the same reason.
        if (impl_->unlitShading_)
            impl_->unlitShading_->ReleaseGpu();
        if (impl_->wc3DebugPrograms_)
            impl_->wc3DebugPrograms_->Release();
        if (impl_->meshOverlay_)
            impl_->meshOverlay_->Release();
#if WDX_ENABLE_M2
        if (impl_->m2Shading_)
            impl_->m2Shading_->ReleaseGpu();
        if (impl_->wmoShading_)
            impl_->wmoShading_->ReleaseGpu();
#endif
#if WDX_ENABLE_M3
        if (impl_->m3Shading_)
            impl_->m3Shading_->ReleaseGpu();
#endif
#if WDX_ENABLE_D3
        if (impl_->d3Shading_)
            impl_->d3Shading_->ReleaseGpu();
        if (impl_->d3Particles_)
            impl_->d3Particles_->ReleaseGpu();
        if (impl_->d3Projected_)
            impl_->d3Projected_->ReleaseGpu();
#endif
#if WDX_ENABLE_D2R
        if (impl_->d2rShading_)
            impl_->d2rShading_->ReleaseGpu();
        if (impl_->d2rAntialiasing_)
            impl_->d2rAntialiasing_->ReleaseGpu();
#endif
#if WDX_ENABLE_OVERWATCH
        if (impl_->owShading_)
            impl_->owShading_->ReleaseGpu();
#endif
#if WDX_ENABLE_D4
        if (impl_->d4Shading_)
            impl_->d4Shading_->ReleaseGpu();
        if (impl_->d4Particles_)
            impl_->d4Particles_->ReleaseGpu();
        if (impl_->d4Antialiasing_)
            impl_->d4Antialiasing_->ReleaseGpu();
#endif

        // Tear down CornEffects FIRST — its emitters refer to the
        // AssetManager, which ResetDeviceAssetManagers below destroys, and
        // to the gfx device (via each emitter's CornEffectsGfxBackend).
        // Every scene's corn service must be torn down, not just the
        // active one.
        rs_.ForEachCornService([](corn_effects::CornEffectsService& corn) { corn.Clear(); });

        rs_.ResetDeviceAssetManagers();

        // CornEffects owns shared VB/IB/CBs — release before the device
        // dies. Service still receives backendInit on next InitDevice.
        rs_.ForEachCornService(
            [](corn_effects::CornEffectsService& corn) { corn.ReleaseGpuResources(); });

        impl_->gfx_->Destroy(impl_->particleServiceVB_);
        impl_->particleServiceVB_ = gfx::BufferHandle::Invalid;
        impl_->particleServiceVBSize_ = 0;
        impl_->gfx_->Destroy(impl_->particleSc2VB_);
        impl_->particleSc2VB_ = gfx::BufferHandle::Invalid;
#if WDX_ENABLE_M3
        impl_->gfx_->Destroy(impl_->sc2CasterVB_);
        impl_->sc2CasterVB_ = gfx::BufferHandle::Invalid;
        impl_->sc2CasterVBSize_ = 0;
#endif
        impl_->particleSc2VBSize_ = 0;

        impl_->gfx_->Destroy(impl_->splatServiceVB_);
        impl_->splatServiceVB_ = gfx::BufferHandle::Invalid;
        impl_->splatServiceVBSize_ = 0;

        for (auto& [id, t] : impl_->targets_) {
            if (t.swap != gfx::SwapChainHandle::Invalid)
                impl_->gfx_->DestroySwapChain(t.swap);
            else
                impl_->gfx_->Destroy(t.color);
            impl_->gfx_->Destroy(t.hdrColor);
            impl_->gfx_->Destroy(t.depth);
            impl_->gfx_->Destroy(t.linearDepth);
            impl_->gfx_->Destroy(t.normalBuffer);
            impl_->gfx_->Destroy(t.lightBuffer);
            impl_->gfx_->Destroy(t.shadowMask);
            impl_->gfx_->Destroy(t.wowAo);
            impl_->gfx_->Destroy(t.softDepth);
            impl_->gfx_->Destroy(t.aoBufferRaw);
            impl_->gfx_->Destroy(t.aoBufferDenoised);
            impl_->gfx_->Destroy(t.aoBuffer);
            impl_->gfx_->Destroy(t.aoBufferHistory);
            impl_->gfx_->Destroy(t.bentNormalBuffer);
            impl_->gfx_->Destroy(t.linearDepthHistory);
            impl_->gfx_->Destroy(t.bloomScratchA);
            impl_->gfx_->Destroy(t.bloomScratchB);
            impl_->gfx_->Destroy(t.faceColor);
            impl_->gfx_->Destroy(t.faceDepth);
            t.d2rSmaa.Release(*impl_->gfx_);
            t.d4Taa.Release(*impl_->gfx_);
        }
    }
    impl_->targets_.clear();
    impl_->primaryTargetId_ = 0;

    impl_->gfx_.reset();
}

bool RenderPipeline::CreateShaders() {
    using namespace whiteout::flakes::Shaders;

    // Per-backend bytecode selection:
    //   Vulkan   → SPIR-V
    //   WebGPU   → WGSL (UTF-8 source — CreateShader treats the buffer as
    //                    null-terminated text)
    //   Metal    → metallib (binary Apple Metal Library)
    //   D3D11/12 → DXBC sm_5_0
    const gfx::GfxApi api = impl_->gfx_->GetApi();
    const u8* vsBytes = kLineVS;
    usize vsSize = sizeof(kLineVS);
    const u8* psBytes = kLinePS;
    usize psSize = sizeof(kLinePS);
    if (api == gfx::GfxApi::Vulkan) {
        vsBytes = kLineVSSpv;
        vsSize = sizeof(kLineVSSpv);
        psBytes = kLinePSSpv;
        psSize = sizeof(kLinePSSpv);
    } else if (api == gfx::GfxApi::WebGPU) {
        vsBytes = kLineVSWgsl;
        vsSize = sizeof(kLineVSWgsl);
        psBytes = kLinePSWgsl;
        psSize = sizeof(kLinePSWgsl);
    } else if (api == gfx::GfxApi::Metal) {
        vsBytes = kLineVSMtl;
        vsSize = sizeof(kLineVSMtl);
        psBytes = kLinePSMtl;
        psSize = sizeof(kLinePSMtl);
    }

    impl_->lineVS_ = impl_->gfx_->CreateShader(gfx::ShaderStage::Vertex, vsBytes, vsSize);
    impl_->linePS_ = impl_->gfx_->CreateShader(gfx::ShaderStage::Pixel, psBytes, psSize);

    return impl_->lineVS_ != gfx::ShaderHandle::Invalid &&
           impl_->linePS_ != gfx::ShaderHandle::Invalid;
}

bool RenderPipeline::CreatePipelines() {
    using namespace gfx;

    InputElement lineInput[] = {
        {"POSITION", 0, Format::R32G32B32_FLOAT, 0},
        {"COLOR", 0, Format::R32G32B32A32_FLOAT, 12},
    };

    GraphicsPipelineDesc desc;
    desc.vs = impl_->lineVS_;
    desc.ps = impl_->linePS_;
    desc.inputLayout = lineInput;
    desc.topology = PrimitiveTopology::LineList;
    desc.blend.enable = false;
    desc.depthStencil = {};
    desc.rasterizer.cull = CullMode::None;
    desc.rasterizer.frontCCW = true;

    desc.dsvFormat = impl_->depthStencilFormat_;
    desc.rtvFormat = kHdrSceneFormat;
    // Lines drawn inside the HD scene pass land in the same MRT setup
    // as the BLS opaque draws (slot 1 = linearDepth, slot 2 = normal).
    // PSO must match the attachment count or Vulkan/WebGPU reject the
    // bind. The line shader doesn't output to SV_Target1/2; the gfx
    // backend's no-blend extra-slot handling masks writes to those
    // slots so the cleared G-buffer values survive intact.
    desc.extraRtvFormats[0] = kLinearDepthFormat;
    desc.extraRtvFormats[1] = kNormalBufferFormat;
    desc.extraRtvCount = 2;
    impl_->linePSOHdr_ = impl_->gfx_->CreateGraphicsPipeline(desc);

    // Same pipeline, depth off — the marker variant. Depth *write* goes with
    // it: a marker that wrote depth would occlude whatever drew after it.
    desc.depthStencil.depthTest = false;
    desc.depthStencil.depthWrite = false;
    impl_->overlayLinePSOHdr_ = impl_->gfx_->CreateGraphicsPipeline(desc);

    // And the inverted one: drawn only where the scene stands in front, so a
    // host can say a line twice and have the hidden half come out faint. No
    // depth write, for the marker variant's reason.
    desc.depthStencil.depthTest = true;
    desc.depthStencil.depthWrite = false;
    desc.depthStencil.depthCompare = CompareOp::Greater;
    impl_->behindLinePSOHdr_ = impl_->gfx_->CreateGraphicsPipeline(desc);
    desc.depthStencil = {};

    // The same three with TriangleList, for strokes: a line with a width.
    desc.topology = PrimitiveTopology::TriangleList;
    impl_->strokePSOHdr_ = impl_->gfx_->CreateGraphicsPipeline(desc);
    desc.depthStencil.depthTest = false;
    desc.depthStencil.depthWrite = false;
    impl_->overlayStrokePSOHdr_ = impl_->gfx_->CreateGraphicsPipeline(desc);
    desc.depthStencil.depthTest = true;
    desc.depthStencil.depthWrite = false;
    desc.depthStencil.depthCompare = CompareOp::Greater;
    impl_->behindStrokePSOHdr_ = impl_->gfx_->CreateGraphicsPipeline(desc);
    desc.depthStencil = {};
    desc.topology = PrimitiveTopology::LineList;

    // SD line PSOs are built lazily by LinePSO against the actual swap-chain
    // RTV format (Metal-backed swap chains report BGRA8 even when the rest of
    // the engine targets RGBA8). Building them now with kSdSceneFormat would
    // mismatch BGRA8 renderpasses, fail SetPipeline, and invalidate the whole
    // command buffer.

    return impl_->linePSOHdr_ != PipelineHandle::Invalid;
}

/// The three line variants differ only in their depth state, so all three
/// getters share this: the MRT branch, the lazy SD rebuild and the swap-chain
/// format tracking are the same problem three times.
gfx::PipelineHandle RenderPipeline::LinePSO(bool depthTest, gfx::PipelineHandle hdrPso,
                                            gfx::PipelineHandle& gbufPso,
                                            SdLinePsoCache& sdPsos, gfx::CompareOp compare,
                                            bool depthWrite,
                                            gfx::PrimitiveTopology topology) const {
    // The MRT question, not the format question: linePSOHdr_ declares the two
    // extra attachments, the lazy SD one declares none. SceneHdrInSd puts an
    // LDR-shaded frame in the HDR target with a single attachment, and takes
    // the last branch — which then builds for the HDR format below.
    gfx::Format extra[3];
    const u32 extras = SceneExtraRtvFormats(extra);

    if (!impl_->gfx_ || impl_->lineVS_ == gfx::ShaderHandle::Invalid ||
        impl_->linePS_ == gfx::ShaderHandle::Invalid)
        return gfx::PipelineHandle::Invalid;

    static const gfx::InputElement lineInput[] = {
        {"POSITION", 0, gfx::Format::R32G32B32_FLOAT, 0},
        {"COLOR", 0, gfx::Format::R32G32B32A32_FLOAT, 12},
    };
    const bool maskAlpha =
        impl_->frameProfile_ && impl_->frameProfile_->Bloom() == core::BloomRule::D3;
    auto build = [&](gfx::Format rtv, u32 extraCount) {
        gfx::GraphicsPipelineDesc desc{};
        desc.vs = impl_->lineVS_;
        desc.ps = impl_->linePS_;
        desc.inputLayout = lineInput;
        desc.topology = topology;
        desc.blend.enable = false;
        desc.depthStencil.depthTest = depthTest;
        desc.depthStencil.depthWrite = depthTest && depthWrite;
        desc.depthStencil.depthCompare = compare;
        desc.rasterizer.cull = gfx::CullMode::None;
        desc.rasterizer.frontCCW = true;
        desc.dsvFormat = impl_->depthStencilFormat_;
        desc.rtvFormat = rtv;
        desc.blend.alphaWrite = !maskAlpha;
        for (u32 i = 0; i < extraCount; ++i)
            desc.extraRtvFormats[i] = extra[i];
        desc.extraRtvCount = extraCount;
        return impl_->gfx_->CreateGraphicsPipeline(desc);
    };

    // Sc2Heroes opens the scene pass with a fourth attachment, which the eager
    // two-extra PSO does not declare — and a pipeline that disagrees with its
    // pass on attachment count invalidates the whole command buffer on WebGPU
    // and Vulkan, taking the frame with it. Built on demand: this is the only
    // profile that asks.
    if (extras == 3) {
        if (gbufPso == gfx::PipelineHandle::Invalid)
            gbufPso = build(SceneTargetFormat(), extras);
        return gbufPso;
    }
    if (extras != 0)
        return hdrPso;

    const gfx::Format wantFmt = SceneTargetFormat();
    for (const auto& e : sdPsos.entries)
        if (e.format == wantFmt && e.maskAlpha == maskAlpha)
            return e.pso;
    const gfx::PipelineHandle pso = build(wantFmt, 0);
    if (pso != gfx::PipelineHandle::Invalid)
        sdPsos.entries.push_back({wantFmt, maskAlpha, pso});
    return pso;
}

gfx::PipelineHandle RenderPipeline::CurrentLinePSO() const {
    return LinePSO(true, impl_->linePSOHdr_, impl_->linePSOGbuf_, impl_->linePSOSd_,
                   gfx::CompareOp::LessEqual, /*depthWrite=*/true);
}

gfx::PipelineHandle RenderPipeline::CurrentOverlayLinePSO() const {
    return LinePSO(false, impl_->overlayLinePSOHdr_, impl_->overlayLinePSOGbuf_,
                   impl_->overlayLinePSOSd_, gfx::CompareOp::LessEqual, /*depthWrite=*/false);
}

gfx::PipelineHandle RenderPipeline::CurrentBehindLinePSO() const {
    // `Greater`, and NO depth write. Greater passes exactly where something
    // already stands in front, so this draws the hidden half and nothing else:
    // at a pixel the depth-tested pass just wrote, Greater(d, d) is false, so
    // no line is drawn twice; and against a cleared far plane, where nothing is
    // in front, it is false as well. Not writing depth is what keeps this pass
    // from occluding anything that follows it.
    return LinePSO(true, impl_->behindLinePSOHdr_, impl_->behindLinePSOGbuf_,
                   impl_->behindLinePSOSd_, gfx::CompareOp::Greater, /*depthWrite=*/false);
}

gfx::PipelineHandle RenderPipeline::CurrentStrokePSO() const {
    return LinePSO(true, impl_->strokePSOHdr_, impl_->strokePSOGbuf_, impl_->strokePSOSd_,
                   gfx::CompareOp::LessEqual, /*depthWrite=*/true,
                   gfx::PrimitiveTopology::TriangleList);
}

gfx::PipelineHandle RenderPipeline::CurrentOverlayStrokePSO() const {
    return LinePSO(false, impl_->overlayStrokePSOHdr_, impl_->overlayStrokePSOGbuf_,
                   impl_->overlayStrokePSOSd_, gfx::CompareOp::LessEqual, /*depthWrite=*/false,
                   gfx::PrimitiveTopology::TriangleList);
}

gfx::PipelineHandle RenderPipeline::CurrentBehindStrokePSO() const {
    return LinePSO(true, impl_->behindStrokePSOHdr_, impl_->behindStrokePSOGbuf_,
                   impl_->behindStrokePSOSd_, gfx::CompareOp::Greater, /*depthWrite=*/false,
                   gfx::PrimitiveTopology::TriangleList);
}

bool RenderPipeline::CreateDefaultResources() {
    return rs_.Debug().CreateResources();
}

void RenderPipeline::RenderFrame(RenderTargetId targetId) {
    // Legacy single-viewport shim: render the scene's single camera into
    // targetId. Multi-viewport hosts call RenderViewport directly.
    Viewport vp;
    vp.target = targetId;
    vp.camera = &rs_.Scene().Camera();
    vp.antialias = true;
    RenderViewport(vp);
}

void RenderPipeline::RenderViewport(const Viewport& vp) {
    WDX_CPU_ZONE("RenderFrame");
    if (debug::DrawTraceEnabled())
        debug::InvalidateTraceRootOrdinals();
    // Stutter detector: at the start of each frame, snapshot the
    // PSO builder's runtime cache-miss counter. If it changes during
    // this frame, the driver synchronously compiled at least one PSO
    // mid-frame — the canonical stutter source. Print the delta with
    // the frame index so a transient hitch is greppable in stderr.
    static thread_local u64 frameCounter = 0;
    const u64 builderBuildsAtFrameStart =
        impl_->blsPsoBuilder_ ? impl_->blsPsoBuilder_->Stats().runtimeCacheBuilds : 0;

    const RenderTargetId targetId = vp.target;
    auto it = impl_->targets_.find(targetId);
    if (it == impl_->targets_.end())
        return;
    auto& target = it->second;
    if (target.color == gfx::TextureHandle::Invalid || !impl_->gfx_)
        return;
    // Refraction geometry is produced by the transparent scene and consumed by
    // a later pass, so it has to start empty: a frame that skips the
    // transparent scene entirely must not re-draw the last one's distortion.
    impl_->refractionGeo_.Clear();
    impl_->multiTexGeo_.Clear();
    impl_->distortionCorn_.clear();
    if (target.hdrColor == gfx::TextureHandle::Invalid)
        return;
    // StarCraft II's REF_ mirrors are viewports of their own, rendered before
    // this one draws the surfaces that read them. A mirror's own view renders
    // none, and keeps to the scene: no host overlays, no post, no capture.
    const bool mirror = impl_->mirrorPass_;
    if (!mirror)
        RenderSc2Mirrors(vp, target.width, target.height);

    // Publish the scene + target + camera being rendered so the pass pipeline,
    // effect services (rs_.Particles()/CornEffects()/Spn()), Width()/Height()/
    // SceneTargetFormat()/FrameCamera() resolve against THIS viewport's scene
    // rather than the default scene / primary target / scene camera. Set the
    // active scene first so the camera fallback below reads the right scene's
    // camera. The guard restores the default scene + clears the others on every
    // exit path so out-of-frame queries fall back sanely.
    rs_.SetActiveScene(vp.scene);
    // A video layer plays on its own clock, as StarCraft II's do: this scene's.
    rs_.Assets().SetVideoClock(rs_.Scene().GetAnimationTime());
    // DNC is per-scene: build this scene's rig if it has none yet, and
    // re-resolve it if the scene's provider flipped HD/SD since last frame.
    rs_.EnsureDncService();
    impl_->activeTarget_ = &target;
    impl_->activeCamera_ = vp.camera ? vp.camera : &rs_.Scene().Camera();
    const bool uiAside = vp.drawImGui && impl_->captureUiAside_ && impl_->capture_.IsEnabled() &&
                         target.swap != gfx::SwapChainHandle::Invalid;
    impl_->frameDrawImGui_ = vp.drawImGui && !uiAside;
    impl_->frameEdgedFaces_ = vp.edgedFaces;
    impl_->frameVertexDots_ = vp.vertexDots;
    impl_->frameAntialias_ = vp.antialias && !mirror;
    struct ActiveFrameGuard {
        RenderService* rs;
        const RenderTarget** target;
        const Camera** camera;
        ~ActiveFrameGuard() {
            *target = nullptr;
            *camera = nullptr;
            rs->SetActiveScene(rs->DefaultSceneId());
        }
    } activeFrameGuard{&rs_, &impl_->activeTarget_, &impl_->activeCamera_};

    // Commit any pending GPU uploads (textures + geometry the loader staged
    // since the last frame) before we start rendering this frame.
    {
        WDX_CPU_ZONE("CommitUploads");
        rs_.Loader().CommitPendingUploads();
        // CommitPendingUploads Acquires the actor's textures into
        // AssetManager slots. On desktop, pump those needs through the
        // content provider right now so the new actor's first frame
        // sees real textures instead of placeholders. No-op on
        // Emscripten — the JS host owns the drain.
        rs_.PumpAssetsViaProvider();
    }

#if WDX_ENABLE_M2
    {
        // What this viewport's camera sees of each WMO: its groups through the
        // portals, and the doodads they gather (main passes only).
        WDX_CPU_ZONE("WmoCull");
        const f32 aspect = (Height() > 0) ? (f32)Width() / (f32)Height() : 1.0f;
        profiles::wow::CullWmoViews(rs_.Scene().Actors().All(), FrameCamera(), aspect,
                                    ActiveProfile().WorldScale(), rs_.Scene().WowCameraWmo(),
                                    static_cast<u32>(rs_.Scene().WowZoneState().viewCullClock * 1000.0));
    }
#endif
    // What this camera draws that the tick left without a palette still needs
    // one this frame, at the pose it last had: an actor a cull left unanimated,
    // and one whose buffers the commit above only now made (it is drawn in its
    // bind pose for a frame otherwise).
    for (auto& [h, a] : rs_.Scene().Actors().All())
        if (!a->paletteFresh && !(a->viewCulled && a->shadowCulled))
            rs_.Ticker().UploadPalette(*a);

    // Apply any pending settings changes before drawing.
    const bool tilesetMoved =
        impl_->iblApplied_ && impl_->iblOfDungeon_ != (io::GetCurrentTileset() == io::Tileset::Dungeon);
    if (rs_.Settings().ConsumeIblModeDirty() || tilesetMoved)
        ApplyIblMode(rs_.Settings().GetIblMode());

    auto* cmd = impl_->gfx_->GetImmediateContext();

    // Snapshot the render mode for the duration of this frame. The
    // host may flip the mode from another thread (test_main.cpp does this
    // once per model load), and every per-frame decision below must agree on
    // the value — otherwise the scene pass attaches the SRGB swap chain while
    // CurrentLinePSO hands out the HDR-rtv line PSO. See
    // `Impl::frameRenderMode_`. The source is the scene being rendered (made
    // active above): a scene's own mode wins, the global RenderSettings mode
    // is the fallback for scenes nothing settled — which is what lets the
    // thumbnail grid render an HD cell and an SD document in one frame with
    // no global flipping in between.
    impl_->frameRenderMode_ = rs_.EffectiveRenderMode();
    // `useHdr` gates the HD-only deferred machinery: the 3-RTV G-buffer, GTAO
    // and bloom (all need the linearDepth/normal slots the HD opaque pass
    // populates). `sceneToHdr` is the looser question of "does the scene land
    // in the HDR target and get tonemapped?" — true for HD, and also for SD
    // when the host opts in (SceneHdrInSd). SD-HDR keeps the single-RTV forward
    // SD shading but routes it through the tonemap so additive / team-color
    // geosets roll off instead of clipping to white on the LDR swap chain.
    // The profile is the source of truth for the frame's colour space. Both
    // are exact substitutions, which is the point: Wc3HdProfile is the only
    // linear one, and its scene format is the only float one apart from SD's
    // SceneHdrInSd opt-in. Building the profile here is also what runs
    // ValidateProfile against the real declarations.
    core::IRenderProfile& profile = ActiveProfile();
    // Latch it for the frame, beside the mode and before anything asks
    // SceneTargetFormat / SceneExtraRtvFormats — those read the latch.
    impl_->frameProfile_ = &profile;
    // Before anything reads the target's size or textures.
    FitScene(target, impl_->frameAntialias_ && &profile == impl_->wc3HdProfile_.get()
                         ? rs_.Settings().Wc3Supersampling()
                         : 100);
    impl_->lineRepeats_.clear();
    if (target.width > target.outputWidth) {
        const i32 wide = (target.width + target.outputWidth - 1) / target.outputWidth;
        for (i32 i = wide * wide - 1; i >= 0; --i)
            impl_->lineRepeats_.push_back({static_cast<f32>(i % wide), static_cast<f32>(i / wide),
                                           static_cast<f32>(target.width), static_cast<f32>(target.height), 0, 1});
    }
    // Only HD's geoset pass reads it, and it is 2M GGX samples on the CPU: an
    // SD session never pays for it.
    if (impl_->frameRenderMode_ == RenderMode::HD &&
        rs_.Textures().GetOwned(kIblSplitSumLutName) == gfx::TextureHandle::Invalid)
        rs_.Textures().RegisterOwned(kIblSplitSumLutName, ibl::CreateSplitSumLutTexture(*impl_->gfx_));
    const bool useHdr = profile.LinearShading();
    const bool sceneToHdr = core::IsHdrSceneFormat(profile.SceneColorFormat());
    // Offscreen is not HDR: a gamma scene the frame reads back (Diablo III's
    // bloom reads its alpha) draws into the offscreen target in its own format
    // and is copied out, never tonemapped.
    const bool sceneOffscreen = profile.OffscreenScene();
    if (sceneOffscreen && target.hdrColorFormat != profile.SceneColorFormat()) {
        impl_->gfx_->Destroy(target.hdrColor);
        target.hdrColor =
            impl_->gfx_->CreateColorTarget(target.width, target.height, profile.SceneColorFormat());
        target.hdrColorFormat = profile.SceneColorFormat();
    }

    // The debug view is decided once per frame (core/debug_view.h). The target
    // half says whether a colour texture sampled linear — the asset policy
    // gives float scenes sRGB views, unless the profile shades in gamma
    // space — and whether the RTV that finally takes
    // the frame encodes: the swap chain's sRGB view after the HD copy, never
    // a gamma frame's UNORM one or an offscreen target.
    // Marks are per scene: the preview pool renders other scenes through this
    // same pipeline, and they must not pick up the main view's selection.
    bool marksWanted = false;
    bool weightsWanted = false;
    for (const auto& [h, mi] : rs_.Scene().Actors().All()) {
        if (!mi)
            continue;
        marksWanted = marksWanted || !mi->render.geosetMarks.empty() || mi->render.ghostHidden ||
                      !mi->render.seeThroughGeosets.empty() || mi->render.overlay.anyMarked;
        // A weight view is per actor and per scene too: the preview pool must
        // not pick up the main view's (EDIT_MODE_SKIN_DESIGN.md §4.4).
        weightsWanted = weightsWanted || mi->render.overlay.weightView.On();
        if (marksWanted && weightsWanted)
            break;
    }
    impl_->frameDebug_ = core::ResolveDebugFrame(rs_.Settings().GetDebugView(), marksWanted && !mirror,
                                                 weightsWanted && !mirror, impl_->frameEdgedFaces_,
                                                 impl_->frameVertexDots_);
    const core::DebugFrame& dbg = impl_->frameDebug_;
    {
        const gfx::Format outFmt = (target.swap != gfx::SwapChainHandle::Invalid)
                                       ? impl_->gfx_->GetSwapChainFormat(target.swap)
                                       : target.colorFormat;
        impl_->frameDebugTarget_.colorSamplesLinear = sceneToHdr && profile.DecodesSrgbColors();
        impl_->frameDebugTarget_.targetEncodesSrgb =
            sceneToHdr && outFmt != gfx::Format::Unknown && StripSrgb(outFmt) != outFmt;
    }
    impl_->frameBaseCamera_ = nullptr;
#if WDX_ENABLE_D2R
    // Diablo II Resurrected's SMAA T2x draws each frame a quarter pixel off,
    // the other way on the next: the whole frame renders from a shifted copy of
    // the camera. A frame that does not breaks the history its resolve reads.
    if (&profile == impl_->d2rProfile_.get() && dbg.antialias && !mirror &&
        rs_.Settings().GetD2rAntialiasing() == RenderSettings::D2rAntialiasing::SmaaT2x) {
        impl_->frameBaseCamera_ = &FrameCamera();
        impl_->jitterCamera_ = FrameCamera();
        impl_->jitterCamera_.SetProjectionJitter(
            profiles::diablo2r::D2rSmaaJitterNdc(target.d2rSmaa.frame, target.width, target.height));
        impl_->activeCamera_ = &impl_->jitterCamera_;
    } else {
        target.d2rSmaa.run = 0;
    }
#endif
#if WDX_ENABLE_D4
    // Diablo IV's temporal anti-aliasing draws the frame off its pixels' centres
    // the same way, at the module's phase too. Not the first one: it has no last
    // result, so it is drawn at rest, which also leaves a single picture whole.
    impl_->frameD4Temporal_ = {};
    if (&profile == impl_->d4Profile_.get() && dbg.antialias && !mirror &&
        rs_.Settings().GetD4Antialiasing() != RenderSettings::D4Antialiasing::Off) {
        RenderTarget::D4TaaState& taa = target.d4Taa;
        if (taa.scene != &rs_.Scene() || taa.width != target.width || taa.height != target.height)
            taa.run = 0;
        taa.scene = &rs_.Scene();
        if (taa.run > 0) {
            profiles::diablo4::D4TemporalFrame& temporal = impl_->frameD4Temporal_;
            temporal.on = true;
            temporal.phase = taa.frame % profiles::diablo4::kD4JitterPhases;
            temporal.jitter = profiles::diablo4::D4JitterNdc(temporal.phase, target.width, target.height);
            impl_->frameBaseCamera_ = &FrameCamera();
            impl_->jitterCamera_ = FrameCamera();
            impl_->jitterCamera_.SetProjectionJitter(temporal.jitter);
            impl_->activeCamera_ = &impl_->jitterCamera_;
        }
    } else {
        target.d4Taa.run = 0;
    }
#endif
    if (dbg.overlay.Any() || impl_->meshOverlay_) {
        const f32 aspect = Height() > 0 ? static_cast<f32>(Width()) / static_cast<f32>(Height()) : 1.0f;
        // Its widths are in the window's pixels.
        MeshOverlay().BeginFrame(dbg, impl_->frameDebugTarget_, target.outputWidth, target.outputHeight,
                                 FrameCamera().ProjectionRH(aspect),
                                 rs_.Settings().BackgroundColorRaw());
    }

    // A profile change invalidates this target's GTAO history. Per target, not
    // globally: a mixed multi-viewport host (an embedded HD thumbnail grid
    // rendering while the main document is SD) flips profiles twice per frame,
    // and a global reset would never let the thumbnails' temporal denoise
    // accumulate — HD-only shimmer.
    if (target.gtao.lastProfile && target.gtao.lastProfile != &profile)
        target.gtao.prevValid = false;
    target.gtao.lastProfile = &profile;

    // Frame capture (off unless exporting): BeginFrame redirects the final
    // composite to an off-screen target and EndFrame (below) copies it out +
    // mirrors it onto the swap chain. Disabled is the zero-cost default —
    // BeginFrame just hands back the back buffer and EndFrame no-ops.
    // SD writes gamma straight to a UNORM target; HD composites post-tonemap to
    // the sRGB swap format. Tell the capture redirect which to build, and
    // whether its copy must re-encode to sRGB (HD) or pass gamma bytes through
    // (SD). Set before BeginFrame so EnsureResources builds the right target.
    const bool sdGamma = !sceneToHdr; // SD direct-to-LDR path (gamma-space)
    if (target.swap != gfx::SwapChainHandle::Invalid) {
        const gfx::Format swapFmt = impl_->gfx_->GetSwapChainFormat(target.swap);
        impl_->capture_.SetRedirectColorFormat(sdGamma ? StripSrgb(swapFmt) : swapFmt);
    }
    impl_->capture_.SetSrgbEncode(!sdGamma);

    const gfx::TextureHandle finalColor = mirror ? target.color : impl_->capture_.BeginFrame(target);
    // SD is gamma-space: it writes gamma values that must NOT be re-encoded, so
    // it renders through a plain UNORM view. The swap chain exposes that as
    // `colorLinear`; the only non-capture swap-chain frame still points at the
    // _SRGB view (`color`), so substitute the UNORM view there. Capture and
    // offscreen targets are already UNORM (FrameCapture / kSdSceneFormat).
    gfx::TextureHandle sceneTarget;
    if (sceneOffscreen) {
        sceneTarget = target.hdrColor;
    } else if (target.swap != gfx::SwapChainHandle::Invalid && finalColor == target.color) {
        sceneTarget = target.colorLinear;
    } else {
        sceneTarget = finalColor;
    }

    // Refraction has to sample the finished scene, and the branch above can
    // hand back a swap-chain back buffer, which no backend creates as a shader
    // resource. Sampling one returns the null descriptor, and since the apply
    // pass repaints every pixel from that sample the whole screen goes black.
    // So when this frame can refract AND the scene would land on the back
    // buffer, the scene is redirected into the service's own texture and the
    // apply pass writes the back buffer instead — which is also what puts the
    // frame on screen, so the Refraction pass then has to run whether or not
    // anything refracted. Costs nothing in HD, where hdrColor is already an
    // offscreen the tonemap samples anyway.
    impl_->refractionMirrorDst_ = gfx::TextureHandle::Invalid;
    impl_->refractionMirrorFmt_ = gfx::Format::Unknown;
    if (auto* rsvc = rs_.GetRefractionService();
        rsvc && dbg.refraction &&
        (sceneTarget == target.colorLinear || sceneTarget == target.color)) {
        refraction::RefractionParams rp = rsvc->Params();
        rp.enabled = rs_.Settings().RefractionEnabled();
        rp.debugShowMask = rs_.Settings().RefractionDebugMask();
        rsvc->SetParams(rp);
        const bool profileRefracts =
            std::any_of(profile.Passes().begin(), profile.Passes().end(),
                        [](const core::PassEntry& e) {
                            return e.slot == core::PassSlot::Refraction && e.Enabled();
                        });
        if (profileRefracts && rsvc->IsEnabled()) {
            const gfx::Format swapFmt = impl_->gfx_->GetSwapChainFormat(target.swap);
            const gfx::Format outFmt = sdGamma ? StripSrgb(swapFmt) : swapFmt;
            const gfx::TextureHandle redirect = rsvc->BeginSceneRedirect(
                target.width, target.height, SceneTargetFormat());
            if (redirect != gfx::TextureHandle::Invalid) {
                impl_->refractionMirrorDst_ = sceneTarget;
                impl_->refractionMirrorFmt_ = outFmt;
                sceneTarget = redirect;
            }
        }
    }

    // The same redirect for Diablo III's distortion resolve, and for the same
    // reason. The two can never both fire — a scene has one product and one
    // profile — but the D3 branch is second so that a frame which somehow
    // reached both keeps the refraction claim rather than stacking them.
    impl_->distortionMirrorDst_ = gfx::TextureHandle::Invalid;
    impl_->distortionMirrorFmt_ = gfx::Format::Unknown;
    // A DIS_ pulls further than D3's 0.03 reaches, and finer than eight bits
    // hold: the buffer's gain and format, set before the redirect claims it.
#if WDX_ENABLE_M3
    const bool m3Distortion = profile.Tonemap() == core::TonemapRule::Sc2;
#else
    const bool m3Distortion = false;
#endif
    // Warcraft III's effects distort in HD, whose scene needs no redirect.
    const bool wc3Distortion =
        dbg.distortion && &profile == impl_->wc3HdProfile_.get() &&
        std::any_of(profile.Passes().begin(), profile.Passes().end(), [](const core::PassEntry& e) {
            return e.slot == core::PassSlot::Distortion && e.Enabled();
        });
    if (auto* dsvc = rs_.GetDistortionService();
        dsvc && dbg.distortion && impl_->refractionMirrorDst_ == gfx::TextureHandle::Invalid &&
        (sceneTarget == target.colorLinear || sceneTarget == target.color)) {
        distortion::DistortionParams dp = dsvc->Params();
        dp.enabled = rs_.Settings().D3DistortionEnabled();
        dp.debugShowBuffer = rs_.Settings().D3DistortionDebugBuffer();
        dp.wideBuffer = m3Distortion;
        dsvc->SetParams(dp);
        const bool profileDistorts =
            std::any_of(profile.Passes().begin(), profile.Passes().end(),
                        [](const core::PassEntry& e) {
                            return e.slot == core::PassSlot::Distortion && e.Enabled();
                        });
        if (profileDistorts && dsvc->IsEnabled()) {
            const gfx::Format swapFmt = impl_->gfx_->GetSwapChainFormat(target.swap);
            const gfx::Format outFmt = sdGamma ? StripSrgb(swapFmt) : swapFmt;
            const gfx::TextureHandle redirect =
                dsvc->BeginSceneRedirect(target.width, target.height, SceneTargetFormat());
            if (redirect != gfx::TextureHandle::Invalid) {
                impl_->distortionMirrorDst_ = sceneTarget;
                impl_->distortionMirrorFmt_ = outFmt;
                sceneTarget = redirect;
            }
        }
    }

    const u32 bg = rs_.Settings().BackgroundColorRaw();
    const u8 rB = static_cast<u8>(bg & 0xFF);
    const u8 gB = static_cast<u8>((bg >> 8) & 0xFF);
    const u8 bB = static_cast<u8>((bg >> 16) & 0xFF);
    // SD writes gamma to a UNORM target (no sRGB encode on write or in the
    // capture copy), so the background clear is the gamma byte value directly —
    // it then reads back as the picked colour, matching the HD tonemap path.
    // An HDR scene clears to what the frame's tonemap maps back onto it.
    f32 clearColor[4] = {rB / 255.0f, gB / 255.0f, bB / 255.0f, 1.0f};
    if (sceneToHdr)
        core::HdrClearColorFor(FrameDisplayCurve(), clearColor);
    else if (sceneOffscreen)
        clearColor[3] = 0.0f; // the bloom mask: nothing glows until a pass says so
    // A mirror has no sky: it clears to black (`sub_1028CCFD0`).
    if (mirror) {
        clearColor[0] = clearColor[1] = clearColor[2] = 0.0f;
        clearColor[3] = 1.0f;
    }

    // The one scene-block local that outlives the block: GTAO reads the same
    // view/projection the scene pass built. Declared out here so both lambdas
    // bind the same object; the assignments stay where they were.
    Matrix44f view, proj;

    // ---- Stage bodies -----------------------------------------------------
    // Unchanged; only their invocation moved. Lambdas capture by reference so
    // every local the chain already built stays exactly where it was — this is
    // code motion inside one function, not an extraction to methods around a
    // threaded frame-context struct.
    auto runShadowPass = [&] {
        WDX_CPU_ZONE("ShadowPass");
        WDX_GPU_ZONE(cmd, "ShadowPass");
        Matrix44f csmCamView, csmCamProj;
        {
            const f32 aspect = (target.height > 0) ? (f32)target.width / (f32)target.height : 1.0f;
            csmCamView = rs_.Pipeline().FrameCamera().ViewLH();
            csmCamProj = rs_.Pipeline().FrameCamera().ProjectionLH(aspect);
        }

        // Shadow light direction is driven entirely by an analytic
        // TOD path so the host's time-of-day slider visibly moves the
        // shadow. The W3 DnC MDLs (DNCLordaeronUnit.mdl etc.) carry a
        // single static rotation keyframe on the FDirectSun light
        // node — the engine `SpriteGetLightDir` reads it back as a
        // fixed vector and shadows never swing with TOD in-game.
        // That's faithful to W3 but bad UX in a viewer, so we ignore
        // the DnC asset for direction (we still consume it for light
        // colour / intensity in the BLS lit pass).
        //
        // Sun arc runs along the Y axis with a constant forward
        // bias so the front of the model stays lit at every TOD
        // (Blizzard LH, Z up). Sunrise sits low-front (-Y dominant
        // with the bias), noon overhead, sunset comes back through
        // the front rather than swinging behind. Tiny +X tilt
        // prevents noon shadows from collapsing straight down; the
        // Z floor keeps shadows from inverting past sunset.
        // Same front-biased sun the geoset shading baseline uses (see
        // ComputeSunDirWS) so the cast shadow and the lit side agree.
        const Vector3f lightDirWS = ComputeSunDirWS(rs_.GetDncService());

        // Center the shadow cascade on the camera target (the host's "what
        // they're looking at"). Multi-actor scenes can have no single hero,
        // so we don't probe a focus actor here — orbital target is the most
        // useful proxy and the host can move it explicitly if needed.
        const Vector3f camTarget = rs_.Pipeline().FrameCamera().GetTarget();
        Vector3f sceneCenter = {camTarget.x, camTarget.y, camTarget.z};
        f32 sceneRadius = 150.0f;
        if (rs_.Pipeline().FrameCamera().GetMode() == Camera::Mode::Orbital) {
            sceneRadius = std::max(50.0f, rs_.Pipeline().FrameCamera().GetDistance() * 0.6f);
        }
        rs_.GetShadowService()->Update(csmCamView, csmCamProj, rs_.Pipeline().FrameCamera().GetNearZ(),
                                       rs_.Pipeline().FrameCamera().GetFarZ(), lightDirWS, sceneCenter,
                                       sceneRadius);

        // Point-light slots from every actor's evaluated lights (the pool the
        // lit pass clusters), faded on the scene clock so a paused scene holds.
        {
            std::vector<FrameState::LightState> lights;
            for (u32 h : [&] {
                     std::vector<u32> hs;
                     for (auto& [id, mi] : rs_.Scene().Actors().All())
                         hs.push_back(id);
                     std::sort(hs.begin(), hs.end());
                     return hs;
                 }()) {
                if (auto* mi = rs_.Scene().Actors().Find(h); mi && mi->parentVisibility > 0.02f)
                    lights.insert(lights.end(), mi->render.activeLights.begin(),
                                  mi->render.activeLights.end());
            }
            const i32 nowMs = rs_.Scene().GetAnimationTime();
            const f32 dt = impl_->pointShadowClockMs_ >= 0
                               ? std::max(0, nowMs - impl_->pointShadowClockMs_) * 0.001f
                               : 0.0f;
            impl_->pointShadowClockMs_ = nowMs;
            rs_.GetShadowService()->UpdatePointShadows(lights, rs_.Pipeline().FrameCamera().GetSource(),
                                                       dt);
        }
        shadow::ShadowPass(rs_).Run(*rs_.GetShadowService());
    };

    // The sphere around every actor's box, for a key light's map to cover;
    // false when no box is valid.
    [[maybe_unused]] auto actorsSphere = [&](Vector3f& center, f32& radius) {
        Vector3f lo{1e30f, 1e30f, 1e30f}, hi{-1e30f, -1e30f, -1e30f};
        for (const auto& [h, actor] : rs_.Scene().Actors().All()) {
            if (!actor || !actor->bounds.valid)
                continue;
            const Matrix44f& m = actor->ScaledWorldTransform();
            for (i32 k = 0; k < 8; ++k) {
                const Vector3f c{(k & 1) ? actor->bounds.max.x : actor->bounds.min.x,
                                 (k & 2) ? actor->bounds.max.y : actor->bounds.min.y,
                                 (k & 4) ? actor->bounds.max.z : actor->bounds.min.z};
                const Vector3f w{c.x * m.data[0][0] + c.y * m.data[1][0] + c.z * m.data[2][0] + m.data[3][0],
                                 c.x * m.data[0][1] + c.y * m.data[1][1] + c.z * m.data[2][1] + m.data[3][1],
                                 c.x * m.data[0][2] + c.y * m.data[1][2] + c.z * m.data[2][2] + m.data[3][2]};
                lo = {std::min(lo.x, w.x), std::min(lo.y, w.y), std::min(lo.z, w.z)};
                hi = {std::max(hi.x, w.x), std::max(hi.y, w.y), std::max(hi.z, w.z)};
            }
        }
        if (lo.x > hi.x)
            return false;
        center = {(lo.x + hi.x) * 0.5f, (lo.y + hi.y) * 0.5f, (lo.z + hi.z) * 0.5f};
        const Vector3f e{hi.x - center.x, hi.y - center.y, hi.z - center.z};
        radius = std::max(1.0f, std::sqrt(e.x * e.x + e.y * e.y + e.z * e.z));
        return true;
    };

#if WDX_ENABLE_M3
    // The ground under a StarCraft II model (D7), from above only. A hair below
    // the grid, whose lines would fight it for the depth.
    const f32 sc2GroundZ = (physics::kGroundZ - 0.02f) * profile.WorldScale();
    const bool sc2Ground = useHdr && !mirror && profile.Shadows() == core::ShadowRule::Sc2 && impl_->sc2Ground_ &&
                           rs_.Settings().Sc2Ground() && !dbg.Active() && FrameCamera().GetSource().z > sc2GroundZ;
    const auto sc2GroundView = [&](const Matrix44f& groundView, const Matrix44f& groundProj) {
        profiles::sc2_heroes::Sc2GroundView v;
        const Vector3f eye = FrameCamera().GetSource();
        v.viewProj = groundView * groundProj;
        v.center = {eye.x, eye.y, sc2GroundZ};
        v.halfExtent = 1.0e4f * profile.WorldScale();
        v.aoDistance = 1.5f * (eye - FrameCamera().GetTarget()).length();
        v.lens = profiles::sc2_heroes::Sc2GroundLens(groundView, groundProj, eye, sc2GroundZ);
        v.width = target.width;
        v.height = target.height;
        // Up in the prepass's view, facing the camera as the models' normals do.
        const Matrix44f& m = groundView;
        Vector3f up =
            Vector3f{m.data[2][0], m.data[2][1], DepthCopyViewAxis(groundView, groundProj, eye).z}.normalized();
        if (up.z > 0.0f)
            up = up * -1.0f;
        v.normal = {up.x * 0.5f + 0.5f, up.y * 0.5f + 0.5f, up.z * 0.5f + 0.5f, 0.0f};
        // What the scene light lays on a level floor: only its shares matter.
        if (rs_.Settings().GetLightingMode() == LightingMode::Dynamic) {
            v.ambient = {0.35f, 0.35f, 0.35f};
            v.key = {0.65f, 0.65f, 0.65f};
        } else {
            const auto& rig = rs_.Loader().Sc2LightRigs().Rig(rs_.Settings(), rs_.Scene().Sc2EventLight());
            v.ambient = rig.ambient * rig.hdrAmbientMul;
            v.key = rig.keyColor * (rig.keyMul * rig.hdrDiffuseMul * std::max(-rig.keyDir.z, 0.0f));
            v.rest = rig.fillColor * (rig.fillMul * rig.hdrDiffuseMul * std::max(-rig.fillDir.z, 0.0f));
        }
        v.mask = impl_->frameShadowMask_ != gfx::TextureHandle::Invalid ? impl_->frameShadowMask_
                                                                        : rs_.Textures().GetDefaults().White;
        return v;
    };

    // StarCraft II's key-light cascade (D7), around what the camera looks at,
    // along the rig's key: only when the rig casts directional shadows.
    auto runSc2ShadowPass = [&] {
        auto* mask = impl_->sc2ScreenMask_.get();
        const LightingMode mode = rs_.Settings().GetLightingMode();
        if (!mask || mode == LightingMode::Dynamic)
            return;
        const auto& rig = rs_.Loader().Sc2LightRigs().Rig(rs_.Settings(), rs_.Scene().Sc2EventLight());
        if (!rig.keyShadows)
            return;
        const gfx::TextureHandle map = mask->ShadowMap();
        if (map == gfx::TextureHandle::Invalid)
            return;
        WDX_CPU_ZONE("Sc2ShadowPass");
        WDX_GPU_ZONE(cmd, "Sc2ShadowPass");
        // Fitted to the actors' boxes, so a building the camera is close to
        // still shadows end to end; the camera's rule when no box is valid.
        const Camera& camera = FrameCamera();
        Vector3f center = camera.GetTarget();
        f32 radius = 150.0f;
        if (camera.GetMode() == Camera::Mode::Orbital)
            radius = std::max(50.0f, camera.GetDistance() * 0.6f);
        actorsSphere(center, radius);
        const auto frame = profiles::sc2_heroes::Sc2KeyShadowFrame(center, radius, rig.keyDir,
                                                                   sc2Ground ? &sc2GroundZ : nullptr);
        bool drawn = false;
        impl_->frameSc2TransparentShadow_ =
            RenderSc2ShadowCasters(frame.view, frame.proj, map, /*orthographic=*/true, /*colored=*/true, drawn);
        if (!drawn)
            return;
        impl_->frameSc2Shadow_ = frame;
        // The rig's ShadowPenumbraSize in game units, capped by what the camera
        // sees across where it looks; the bias a fiftieth of a game unit.
        const f32 lensX = camera.ProjectionLH(static_cast<f32>(target.width) / std::max(target.height, 1)).data[0][0];
        const f32 across = lensX > 0.0f ? (camera.IsOrthographic() ? 2.0f : 2.0f * camera.GetDistance()) / lensX : 0.0f;
        impl_->frameSc2ShadowRadius_ = profiles::sc2_heroes::Sc2KeyShadowRadius(
            rig.shadowPenumbraSize * profile.WorldScale(), across, frame.halfExtent);
        impl_->frameSc2ShadowBias_ = 0.02f * profile.WorldScale() / frame.depthRange;
        impl_->frameSc2ShadowOn_ = true;
    };

    // The screen mask, from the prepass, the AO and the cascade.
    auto runSc2ScreenMask = [&] {
        auto* mask = impl_->sc2ScreenMask_.get();
        if (!mask || !impl_->frameSc2Prepass_)
            return;
        WDX_GPU_ZONE(cmd, "Sc2ScreenMask");
        profiles::sc2_heroes::Sc2ScreenMaskView v;
        v.lens = renderer::sc2::Sc2UnprojectOf(proj, FrameCamera().GetDistance());
        v.ao = impl_->frameSc2Ao_;
        v.shadows = impl_->frameSc2ShadowOn_;
        if (v.shadows) {
            const auto& f = impl_->frameSc2Shadow_;
            v.viewToShadow = Matrix44f::inverse(view) * f.view * f.proj;
            v.tapRadius = impl_->frameSc2ShadowRadius_;
            v.depthBias = impl_->frameSc2ShadowBias_;
            v.shadowMap = mask->ShadowMap();
            if (impl_->frameSc2TransparentShadow_) {
                v.transparentDepth = mask->TransparentShadowDepth();
                v.transparentColor = mask->TransparentShadowColor();
            }
        }
        v.width = target.width;
        v.height = target.height;
        v.linearDepth = target.linearDepth;
        v.ambientOcclusion = v.ao ? target.aoBuffer : gfx::TextureHandle::Invalid;
        v.fallback = rs_.Textures().GetDefaults().White;
        v.fallbackDepth = mask->FallbackDepth();
        v.compare = rs_.Samplers().ShadowComparison();
        if (mask->Run(cmd, v, target.shadowMask))
            impl_->frameShadowMask_ = target.shadowMask;
    };
#endif

#if WDX_ENABLE_D2R
    // Diablo II Resurrected's key-light map, over the actors, along the viewer
    // rig's key, its texels no finer than 0.05 ft (the game's normal offset).
    auto runD2rShadowPass = [&] {
        auto* d2r = impl_->d2rShading_.get();
        const gfx::TextureHandle map = d2r ? d2r->ShadowMap() : gfx::TextureHandle::Invalid;
        Vector3f center;
        f32 radius = 0.0f;
        if (map == gfx::TextureHandle::Invalid || !actorsSphere(center, radius))
            return;
        WDX_CPU_ZONE("D2rShadowPass");
        WDX_GPU_ZONE(cmd, "D2rShadowPass");
        const Camera& camera = FrameCamera();
        const auto rig = profiles::diablo2r::D2rViewerLightRig(camera.GetSource(), camera.GetTarget());
        const KeyShadowFrame frame =
            FitKeyShadow(center, radius, rig.keyDir, profiles::diablo2r::D2rStandardShading::kShadowResolution,
                         0.05f * profile.WorldScale());
        if (!RenderKeyShadowCasters(core::ShadingModelId::D2rStandard, 11,
                                    profiles::diablo2r::D2rStandardShading::kShadowResolution, frame.view, frame.proj,
                                    map))
            return;
        impl_->frameD2rShadow_ = frame;
        impl_->frameD2rShadowOn_ = true;
    };
#endif
#if WDX_ENABLE_OVERWATCH
    // Overwatch's key-light map, over the actors, along the viewer rig's key.
    auto runOwShadowPass = [&] {
        using profiles::overwatch::OwStandardShading;
        auto* ow = impl_->owShading_.get();
        const gfx::TextureHandle map = ow ? ow->ShadowMap() : gfx::TextureHandle::Invalid;
        Vector3f center;
        f32 radius = 0.0f;
        if (map == gfx::TextureHandle::Invalid || !actorsSphere(center, radius))
            return;
        WDX_CPU_ZONE("OwShadowPass");
        WDX_GPU_ZONE(cmd, "OwShadowPass");
        const Camera& camera = FrameCamera();
        const Vector3f sun =
            profiles::overwatch::OwViewerSunDirection(camera.GetSource(), camera.GetTarget());
        const KeyShadowFrame frame =
            FitKeyShadow(center, radius, sun, OwStandardShading::kShadowResolution, 0.0f);
        if (!RenderKeyShadowCasters(core::ShadingModelId::OwStandard, OwStandardShading::kShadowSlot,
                                    OwStandardShading::kShadowResolution,
                                    frame.view, frame.proj, map))
            return;
        impl_->frameOwShadow_ = frame;
        impl_->frameOwShadowOn_ = true;
    };
#endif
#if WDX_ENABLE_D4
    // Diablo IV's sun map, over the actors, along the viewer rig's sun.
    auto runD4ShadowPass = [&] {
        using profiles::diablo4::D4StandardShading;
        auto* d4 = impl_->d4Shading_.get();
        const gfx::TextureHandle map = d4 ? d4->ShadowMap() : gfx::TextureHandle::Invalid;
        Vector3f center;
        f32 radius = 0.0f;
        if (map == gfx::TextureHandle::Invalid || !actorsSphere(center, radius))
            return;
        WDX_CPU_ZONE("D4ShadowPass");
        WDX_GPU_ZONE(cmd, "D4ShadowPass");
        const auto rig = D4Rig();
        const auto frame = profiles::diablo4::D4KeyShadowFrame(center, radius, rig.sunDir,
                                                               D4StandardShading::kShadowResolution);
        if (!RenderKeyShadowCasters(core::ShadingModelId::D4Standard, D4StandardShading::kShadowSlot,
                                    D4StandardShading::kShadowResolution, frame.view, frame.proj, map))
            return;
        impl_->frameD4Shadow_ = frame;
        impl_->frameD4ShadowOn_ = true;
    };
    // Route B's G-buffer, before route A's pass, which then leaves its surfaces;
    // then its lights (P13), with route A's rig, sun map and effect lights: the
    // game's programs on D3D12, else our own (P21).
    bool d4GameDrawn = false;
    bool d4GameLit = false;
    auto runD4GameGBuffer = [&] {
        auto* d4 = impl_->d4Shading_.get();
        if (d4)
            d4->Game().SetSources(rs_.Settings().D4RouteB(), rs_.Settings().D4Module());
        // Where nothing can light the targets, only a channel view shows them.
        if (d4 && !d4->Game().CanLight() && core::KindOf(dbg.view) != core::DebugViewKind::Channel)
            return;
        WDX_CPU_ZONE("D4GameGBuffer");
        WDX_GPU_ZONE(cmd, "D4GameGBuffer");
        d4GameDrawn = RenderD4GameGBuffer(target.width, target.height);
        if (!d4GameDrawn || !d4->Game().CanLight() || !d4->Game().LightPrograms())
            return;
        WDX_GPU_ZONE(cmd, "D4GameLights");
        const KeyShadowCascade shadow = FrameKeyShadow();
        const std::vector<effects::D4WorldLight> locals = d4->LocalLights();
        profiles::diablo4::D4GameLights::Frame frame;
        frame.rig = D4Rig();
        frame.shadowMap = shadow.map;
        frame.worldToShadow = shadow.worldToShadow;
        frame.shadowHalfExtent = shadow.halfExtent;
        frame.shadowResolution = profiles::diablo4::D4StandardShading::kShadowResolution;
        frame.locals = locals;
        d4GameLit = d4->GameLights().Draw(d4->Game(), *d4->Game().LightPrograms(), frame,
                                          d4->Game().ModuleFrame() ? &d4->Game().Module() : nullptr);
    };
    // A channel view paints route B's pixels from its targets.
    auto runD4GameView = [&] {
        if (d4GameDrawn && core::KindOf(dbg.view) == core::DebugViewKind::Channel)
            impl_->d4Shading_->Game().DrawView(dbg.view, sceneTarget, SceneTargetFormat(), target.depth,
                                               FrameCamera().GetViewMatrix());
    };
#endif

    auto passOn = [&](core::PassSlot slot) {
        return std::any_of(profile.Passes().begin(), profile.Passes().end(),
                           [slot](const core::PassEntry& e) { return e.slot == slot && e.Enabled(); });
    };
    const f32 frameAspect =
        target.height > 0 ? static_cast<f32>(target.width) / static_cast<f32>(target.height) : 1.0f;
    const f32 groundZ = physics::kGroundZ * profile.WorldScale();
    const bool groundShown = !mirror && rs_.Settings().ShowGrid() && FrameCamera().GetSource().z > groundZ;

    // 12.1's prepass, ahead of the opaque lists: the opaque models lay the depth,
    // their class marks and the normal target (t13), cleared to face the camera,
    // and the grid's ground joins the normals wherever it is nearer.
    auto runPrepass = [&] {
#if WDX_ENABLE_M3
        // StarCraft II's (D7): into the G-buffer's own depth and normal, which
        // its AO and its screen mask read; the scene pass then clears and draws
        // as before.
        if (useHdr && profile.Shadows() == core::ShadowRule::Sc2) {
            view = FrameCamera().ViewLH();
            proj = FrameCamera().ProjectionLH(frameAspect);
            WDX_GPU_ZONE(cmd, "Sc2Prepass");
            const gfx::TextureHandle colors[2] = {target.linearDepth, target.normalBuffer};
            f32 clears[4][4] = {{1.0e5f, 0.0f, 0.0f, 0.0f}, {0.5f, 0.5f, 1.0f, 0.0f}, {}, {}};
            cmd->BeginRenderPass(colors, 2, target.depth, clears, 1.0f, 0);
            cmd->SetViewport({0, 0, (f32)target.width, (f32)target.height, 0, 1});
            RenderSc2Prepass();
            if (sc2Ground)
                impl_->sc2Ground_->DrawPrepass(
                    cmd, sc2GroundView(view, proj),
                    {kLinearDepthFormat, {kNormalBufferFormat}, 1, impl_->depthStencilFormat_});
            cmd->EndRenderPass();
            impl_->frameSc2Prepass_ = true;
            return;
        }
#endif
        if (useHdr)
            return;
        WDX_GPU_ZONE(cmd, "Prepass");
        const f32 facing[4] = {0.5f, 0.5f, 1.0f, 1.0f};
        cmd->BeginRenderPass(target.normalBuffer, target.depth, facing, 1.0f, 0);
        cmd->SetViewport({0, 0, (f32)target.width, (f32)target.height, 0, 1});
        RenderPrepass();
        if (groundShown && impl_->depthCopy_) {
            // World up, in the view space the models' normals are in.
            const Matrix44f& v = FrameCamera().GetViewMatrix();
            Vector3f up{v.data[2][0], v.data[2][1], v.data[2][2]};
            const f32 len = std::sqrt(up.x * up.x + up.y * up.y + up.z * up.z);
            if (len > 0.0f)
                up = {up.x / len, up.y / len, up.z / len};
            impl_->depthCopy_->GroundNormal(
                cmd, FrameCamera().GetViewMatrix() * FrameCamera().ProjectionRH(frameAspect), groundZ,
                {up.x * 0.5f + 0.5f, up.y * 0.5f + 0.5f, up.z * 0.5f + 0.5f, 1.0f},
                kNormalBufferFormat, impl_->depthStencilFormat_);
        }
        cmd->EndRenderPass();
        impl_->framePrepass_ = true;
        impl_->frameNormals_ = target.normalBuffer;
    };

    // The copy of the prepass depth (t10), which the grid's ground joins.
    auto runDepthCopy = [&] {
        if (!impl_->framePrepass_ || !impl_->depthCopy_)
            return;
        WDX_GPU_ZONE(cmd, "DepthCopy");
        const DepthCopyConstants c = MakeDepthCopyConstants(
            FrameCamera().GetViewMatrix(), FrameCamera().ProjectionRH(frameAspect),
            FrameCamera().GetSource(), rs_.Settings().ShowGrid(), groundZ, target.width,
            target.height);
        if (impl_->depthCopy_->Run(cmd, target.depth, target.linearDepth, c)) {
            impl_->frameDepthCopy_ = target.linearDepth;
            impl_->frameSoftDepth_ = target.linearDepth;
            // The soft fades leave the ground out: the grid is lines, and a floor
            // under them would hide and fade whatever reaches below it.
            if (c.cameraPos[3] > 0.5f) {
                DepthCopyConstants bare = c;
                bare.cameraPos[3] = 0.0f;
                if (impl_->depthCopy_->Run(cmd, target.depth, target.softDepth, bare))
                    impl_->frameSoftDepth_ = target.softDepth;
            }
        }
#if WDX_ENABLE_M2
        // 12.1's sun query against the copy, whose far plane is what nothing
        // was drawn over (the copy's depth at device depth 1).
        if (impl_->wowSunQuery_ && profile.DrawSort() == core::DrawSortRule::M2) {
            WDX_GPU_ZONE(cmd, "WowSunQuery");
            const f32 tod = profiles::wow::WowQuantizeTimeOfDay(
                static_cast<f32>(rs_.Settings().WowTimeOfDayMinutes()) / 1440.0f);
            const Matrix44f& view = FrameCamera().GetViewMatrix();
            const profiles::wow::WowSunQuad quad = profiles::wow::WowSunQuadFor(
                view, view * FrameCamera().ProjectionRH(frameAspect), FrameCamera().GetSource(),
                profile.WorldScale(), profiles::wow::WowSunBodyDirection(tod, rs_.Scene().WowZoneLight()),
                profiles::wow::WowSunBodySize(tod), target.width, target.height);
            const f32 farPlane = std::fabs((c.proj[1] - c.proj[3]) / (c.proj[2] - c.proj[0]));
            rs_.Scene().WowZoneState().sunVisibilityRaw = impl_->wowSunQuery_->Run(
                cmd, quad, impl_->frameDepthCopy_, farPlane * 0.9999f, target.width, target.height);
        }
#endif
    };

    // 12.1's light buffer (t11): the `.m2` point lights, summed from the copy and
    // the prepass normals. With none it stays the black 12.1 binds.
    auto runLightBuffer = [&] {
#if WDX_ENABLE_M2
        if (impl_->frameDepthCopy_ == gfx::TextureHandle::Invalid ||
            impl_->frameNormals_ == gfx::TextureHandle::Invalid || !impl_->wowLightBuffer_ ||
            !rs_.Settings().M2ModelLights())
            return;
        const auto lights = profiles::wow::CollectWowPointLights(rs_.Scene().Actors().All());
        if (lights.empty())
            return;
        WDX_GPU_ZONE(cmd, "LightBuffer");
        profiles::wow::WowLightBufferView v;
        v.view = FrameCamera().GetViewMatrix();
        v.projection = FrameCamera().ProjectionRH(frameAspect);
        v.cameraPos = FrameCamera().GetSource();
        v.width = target.width;
        v.height = target.height;
        v.depthCopy = impl_->frameDepthCopy_;
        v.normals = impl_->frameNormals_;
        if (impl_->wowLightBuffer_->Run(cmd, lights, v, target.lightBuffer))
            impl_->frameLightBuffer_ = target.lightBuffer;
#endif
    };

    // 12.1's shadow map, first in its frame: the cascades fitted to this view
    // and the zone's sun.
    auto runWowShadowPass = [&] {
#if WDX_ENABLE_M2
        if (!impl_->wowShadow_)
            return;
        WDX_GPU_ZONE(cmd, "WowShadowMap");
        profiles::wow::WowShadowView v;
        v.view = FrameCamera().GetViewMatrix();
        v.tanHalfFovY = 1.0f / FrameCamera().ProjectionRH(frameAspect).data[1][1];
        v.aspect = frameAspect;
        v.unitsPerYard = profile.WorldScale();
        v.nearYd = FrameCamera().GetNearZ() / v.unitsPerYard;
        v.farYd = profiles::wow::kWowFarClip;
        impl_->wowShadow_->Update(v, rs_.Scene().WowZoneLight().sunDirection,
                                  rs_.Settings().GetWowShadows());
        RenderWowShadowMap();
        // A sorted batch filters the cascades itself, with the mask's own rows.
        impl_->frameShadowRows_ = profiles::wow::WowBuildShadowMaskBlock(
                                      impl_->wowShadow_->Cascades(), rs_.Settings().GetWowShadows(),
                                      FrameCamera().GetViewMatrix(), profile.WorldScale(), false)
                                      .row;
        impl_->frameShadows_ = impl_->wowShadow_->DepthArray() != gfx::TextureHandle::Invalid;
#endif
    };

    // 12.1's ASSAO, after the prepass: the AO the mask carries in its .y.
    auto runWowAo = [&] {
#if WDX_ENABLE_M2
        if (!impl_->assao_ || impl_->frameDepthCopy_ == gfx::TextureHandle::Invalid ||
            impl_->frameNormals_ == gfx::TextureHandle::Invalid)
            return;
        WDX_GPU_ZONE(cmd, "WowAssao");
        const Matrix44f proj = FrameCamera().ProjectionRH(frameAspect);
        assao::AssaoView v;
        v.settings = profiles::wow::WowAssaoSettingsFor(rs_.Settings().WowSsao(),
                                                        rs_.Scene().WowZoneLight());
        v.width = target.width;
        v.height = target.height;
        v.p0 = proj.data[0][0];
        v.p5 = proj.data[1][1];
        v.depthScale = 1.0f / profile.WorldScale();
        v.depth = impl_->frameDepthCopy_;
        v.normals = impl_->frameNormals_;
        v.magicNormals = true;
        if (impl_->assao_->Run(cmd, v, {target.wowAo, kWowAoFormat}))
            impl_->frameWowAo_ = target.wowAo;
#endif
    };

    // 12.1's shadow mask (t12), after the light buffer: the cascades over the
    // prepass, with its AO when there is one.
    auto runWowShadowMask = [&] {
#if WDX_ENABLE_M2
        if (!impl_->wowShadow_ || !impl_->wowShadowMask_ ||
            impl_->frameDepthCopy_ == gfx::TextureHandle::Invalid ||
            impl_->frameNormals_ == gfx::TextureHandle::Invalid)
            return;
        WDX_GPU_ZONE(cmd, "WowShadowMask");
        const f32 k = profile.WorldScale();
        const Matrix44f& view = FrameCamera().GetViewMatrix();
        profiles::wow::WowShadowMaskView v;
        v.block = profiles::wow::WowBuildShadowMaskBlock(
            impl_->wowShadow_->Cascades(), rs_.Settings().GetWowShadows(), view, k,
            impl_->frameWowAo_ != gfx::TextureHandle::Invalid);
        v.ambientOcclusion = impl_->frameWowAo_;
        v.tanHalfFovY = 1.0f / FrameCamera().ProjectionRH(frameAspect).data[1][1];
        v.tanHalfFovX = v.tanHalfFovY * frameAspect;
        v.unitsPerYard = k;
        v.width = target.width;
        v.height = target.height;
        v.normals = impl_->frameNormals_;
        v.depthCopy = impl_->frameDepthCopy_;
        v.cascades = impl_->wowShadow_->DepthArray();
        v.fallback = rs_.Textures().GetDefaults().White;
        v.compare = rs_.Samplers().ShadowComparison();
        v.cloudSampler = rs_.Samplers().LinearWrap();
        const RenderSettings::WowZonePlace& place = rs_.Settings().GetWowZonePlace();
        const profiles::wow::WowCloudBlock clouds = profiles::wow::WowBuildCloudBlock(
            rs_.Scene().WowZoneState().clouds, rs_.Settings().GetWowShadows().mode, view, k,
            {place.x, place.y}, [this](const profiles::wow::WowCloudLayer& c) {
                return c.texture != assets::AssetManager::kInvalidSlot && rs_.Assets().Loaded(c.texture);
            });
        v.clouds = clouds.row;
        for (u32 i = 0; i < 3; ++i)
            v.cloudTextures[i] = clouds.layer[i] ? rs_.Assets().TextureOf(clouds.layer[i]->texture)
                                                 : rs_.Textures().GetDefaults().Black;
        if (impl_->wowShadowMask_->Run(cmd, v, target.shadowMask))
            impl_->frameShadowMask_ = target.shadowMask;
#endif
    };

    // The `.m3` local lights the opaques take, in view space.
#if WDX_ENABLE_M3
    using Sc2LocalLight = profiles::sc2_heroes::Sc2LocalLight;
    auto collectM3Lights = [&](std::vector<Sc2LocalLight>* sources = nullptr) {
        std::vector<renderer::sc2::M3DeferredLightService::Light> lights;
        if (!rs_.GetM3DeferredLightService())
            return lights;
        const auto toView = [&](const Vector3f& p, f32 w) {
            return Vector3f{p.x * view.data[0][0] + p.y * view.data[1][0] + p.z * view.data[2][0] +
                                w * view.data[3][0],
                            p.x * view.data[0][1] + p.y * view.data[1][1] + p.z * view.data[2][1] +
                                w * view.data[3][1],
                            p.x * view.data[0][2] + p.y * view.data[1][2] + p.z * view.data[2][2] +
                                w * view.data[3][2]};
        };
        // The scene light's HDR multipliers scale a model's own lights too
        // (0x1028A7D80), a scripted one's as well.
        const auto& rig = rs_.Loader().Sc2LightRigs().Rig(rs_.Settings(), rs_.Scene().Sc2EventLight());
        for (const auto& from : profiles::sc2_heroes::CollectSc2LocalLights(rs_)) {
            if (!from.opaque)
                continue;
            renderer::sc2::M3DeferredLightService::Light l;
            l.posVS = toView(from.position, 1.0f);
            l.color = from.diffuse * rig.hdrDiffuseMul;
            if (from.highlight)
                l.specular = from.specular * rig.hdrSpecMul;
            l.attenStart = from.start;
            l.attenEnd = from.end;
            l.dirVS = toView(from.direction, 0.0f);
            l.coneCosHot = from.coneCosHot;
            l.coneCosFall = from.coneCosFall;
            l.occluded = from.occluded;
            lights.push_back(l);
            if (sources)
                sources->push_back(from);
        }
        return lights;
    };
#endif

    // Onto @p sceneColor, the scene target this frame draws into.
    auto runM3DeferredLights = [&](gfx::TextureHandle sceneColor) {
#if WDX_ENABLE_M3
        auto* svc = rs_.GetM3DeferredLightService();
        std::vector<Sc2LocalLight> sources;
        const auto all = collectM3Lights(&sources);
        if (!svc || all.empty())
            return;
        WDX_CPU_ZONE("M3DeferredLights");
        WDX_GPU_ZONE(cmd, "M3DeferredLights");
        RenderTarget lit = target;
        lit.hdrColor = sceneColor;
        const gfx::TextureHandle ao = impl_->frameSc2Ao_ ? target.aoBuffer : rs_.Textures().GetDefaults().White;
        // The game draws a casting spot's map just before the light itself
        // (0x1028A7D80), however many there are. One whose light reaches
        // nothing in view needs none.
        auto* mask = impl_->sc2ScreenMask_.get();
        const gfx::TextureHandle spotMap =
            mask && rs_.Settings().Sc2Shadows() && !mirror &&
                    std::any_of(sources.begin(), sources.end(), [](const Sc2LocalLight& l) { return l.casts; })
                ? mask->SpotShadowMap()
                : gfx::TextureHandle::Invalid;
        const gfx::TextureHandle noMap = mask ? mask->FallbackDepth() : gfx::TextureHandle::Invalid;
        renderer::sc2::M3DeferredLightService::Shadow none;
        none.map = none.transparentDepth = noMap;
        none.transparentColor = rs_.Textures().GetDefaults().White;
        none.compare = rs_.Samplers().ShadowComparison();
        std::vector<renderer::sc2::M3DeferredLightService::Light> plain;
        std::vector<usize> casting;
        for (usize i = 0; i < all.size(); ++i) {
            if (spotMap == gfx::TextureHandle::Invalid || !sources[i].casts)
                plain.push_back(all[i]);
            else if (SphereInView(proj, all[i].posVS, all[i].attenEnd))
                casting.push_back(i);
        }
        if (!plain.empty())
            svc->Run(cmd, lit, proj, plain, target.hdrColorFormat, ao, none);
        for (const usize i : casting) {
            const Sc2LocalLight& from = sources[i];
            const auto frame = profiles::sc2_heroes::Sc2SpotShadowFrame(
                from.position, from.direction, from.coneCosFall, from.end, profile.WorldScale());
            auto shadow = none;
            // The trace's own place in the frame, which the casters' pass resets.
            const auto traced = debug::DrawTraceRecorder::Instance().Context();
            // A light the transparents take shines through them too.
            shadow.colored = RenderSc2ShadowCasters(frame.view, frame.proj, spotMap, /*orthographic=*/false,
                                                    from.transparent, shadow.on);
            debug::DrawTraceRecorder::Instance().Context() = traced;
            if (shadow.on) {
                shadow.viewToShadow = Matrix44f::inverse(view) * frame.view * frame.proj;
                shadow.mapSize = static_cast<f32>(profiles::sc2_heroes::Sc2ScreenMaskService::kShadowResolution);
                shadow.radius = profiles::sc2_heroes::kSc2SpotShadowRadius;
                shadow.texel = 2.0f * frame.halfExtent / shadow.mapSize;
                shadow.bias = 0.02f * profile.WorldScale();
                shadow.map = spotMap;
                if (shadow.colored) {
                    shadow.transparentDepth = mask->TransparentShadowDepth();
                    shadow.transparentColor = mask->TransparentShadowColor();
                }
            }
            svc->Run(cmd, lit, proj, {&all[i], 1}, target.hdrColorFormat, ao, shadow);
        }
#else
        (void)sceneColor;
#endif
    };

    // GTAO ambient-occlusion. HD-only — needs the G-buffer slots populated
    // by the HD opaque MRT pass that just closed. Internally:
    //   1. reads target.linearDepth + target.normalBuffer as SRVs and
    //      writes scalar AO to target.aoBuffer.
    //   2. opens target.hdrColor with loadOp=Load and multiplies the AO
    //      into the existing colour via Zero-src + SrcColor-dst blend.
    auto runGtaoPass = [&] {
        if (auto* g = rs_.GetGtaoService()) {
            // Forward the user-facing toggle into the service each frame
            // — cheap atomic load + cheap setter, and keeps the service
            // state from drifting if the host flips the bool from
            // another thread (settings UI / .ini reload).
            const bool aoOnly = dbg.gtaoAoOnly;
            g->SetEnabled(rs_.Settings().AoEnabled() || aoOnly);
            g->SetDebugAoOnly(aoOnly);
            {
                const u32 q = rs_.Settings().AoQuality();
                const u32 qMax = static_cast<u32>(gtao::Quality::Count) - 1;
                g->SetQuality(static_cast<gtao::Quality>(q > qMax ? qMax : q));
            }
            {
                gtao::GtaoParams params = g->Params();
                params.bentBoost = rs_.Settings().AoBentBoost();
                g->SetParams(params);
            }
            if (g->IsEnabled()) {
                WDX_CPU_ZONE("GTAO");
                WDX_GPU_ZONE(cmd, "GTAO");
                g->Run(cmd, target, view, proj, static_cast<u32>(frameCounter));

                // Post-process IBL bent-normal boost. Same probe-pair
                // selection logic as the BLS HD lit pass (see
                // GeosetPassHd::BindPassResources): day/night blend when
                // DnC is active, otherwise the static from/to probes.
                if (g->Params().bentBoost > 0.0f) {
                    gtao::GtaoService::IblBoostInputs in;
                    const bool useDayNight = impl_->iblDayNightLoaded_ &&
                                             rs_.GetDncService() != nullptr &&
                                             rs_.Settings().GetLightingMode() ==
                                                 LightingMode::InGame;
                    if (useDayNight) {
                        const auto blend = rs_.GetDncService()->ComputeEnvMapBlend();
                        const bool dayPrimary = blend.isDaytime;
                        in.envFromMipEnd =
                            dayPrimary ? impl_->iblDayMipCount_ : impl_->iblNightMipCount_;
                        in.envToMipEnd =
                            dayPrimary ? impl_->iblNightMipCount_ : impl_->iblDayMipCount_;
                        in.envTransitionT = blend.transitionT;
                        const auto day = rs_.Textures().GetOwned(kIblDayProbeName);
                        const auto night = rs_.Textures().GetOwned(kIblNightProbeName);
                        in.iblFrom = dayPrimary ? day : night;
                        in.iblTo = dayPrimary ? night : day;
                    } else {
                        in.envFromMipEnd = impl_->iblProbeMipCount_;
                        in.envToMipEnd = impl_->iblProbeMipCount_;
                        in.envTransitionT = 0.75f;
                        in.iblFrom = rs_.Textures().GetOwned(kIblFromProbeName);
                        in.iblTo = rs_.Textures().GetOwned(kIblToProbeName);
                        if (in.iblTo == gfx::TextureHandle::Invalid)
                            in.iblTo = in.iblFrom;
                    }
                    in.iblSampler = rs_.Samplers().LinearWrap();
                    if (in.iblFrom != gfx::TextureHandle::Invalid &&
                        in.iblTo != gfx::TextureHandle::Invalid) {
                        WDX_CPU_ZONE("GTAO IBL Boost");
                        WDX_GPU_ZONE(cmd, "GTAO IBL Boost");
                        g->RunIblBoost(cmd, target, in);
                    }
                }
            }
        }
    };

    // Warcraft III's own, ASSAO, with its file's values: multiplied into the
    // scene, or in its place for the debug view.
    auto runWc3Assao = [&] {
        target.gtao.prevValid = false;
        const profiles::wc3::Wc3AssaoValues& game = rs_.Wc3Post().assao;
        const bool aoOnly = dbg.gtaoAoOnly;
        if (!impl_->assao_ || !(aoOnly || (rs_.Settings().AoEnabled() && game.enabled)))
            return;
        WDX_CPU_ZONE("Wc3Assao");
        WDX_GPU_ZONE(cmd, "Wc3Assao");
        assao::AssaoView v;
        v.settings = profiles::wc3::Wc3AssaoSettingsFor(game, target.width, target.height,
                                                        rs_.Scene().Portrait());
        v.settings.fade = !rs_.Settings().AoFullUpClose();
        v.width = target.width;
        v.height = target.height;
        v.p0 = proj.data[0][0];
        v.p5 = proj.data[1][1];
        v.depth = target.linearDepth;
        v.normals = target.normalBuffer;
        v.weightedDepthMips = true;
        impl_->assao_->Run(cmd, v, {target.hdrColor, kHdrSceneFormat, !aoOnly});
    };

#if WDX_ENABLE_M3
    // StarCraft II's own, from the prepass. Its screen mask takes it to the
    // ambient and fill light alone, so nothing is multiplied into the scene.
    auto runSc2Ssao = [&] {
        target.gtao.prevValid = false;
        if (!impl_->sc2Ssao_ || !impl_->frameSc2Prepass_ || !(rs_.Settings().AoEnabled() || dbg.gtaoAoOnly))
            return;
        WDX_CPU_ZONE("Sc2Ssao");
        WDX_GPU_ZONE(cmd, "Sc2Ssao");
        renderer::sc2::Sc2SsaoView v;
        v.light = rs_.Loader().Sc2LightRigs().Rig(rs_.Settings(), rs_.Scene().Sc2EventLight()).ao;
        v.lens = renderer::sc2::Sc2UnprojectOf(proj, FrameCamera().GetDistance());
        v.worldScale = profile.WorldScale();
        v.width = target.width;
        v.height = target.height;
        v.linearDepth = target.linearDepth;
        v.normals = target.normalBuffer;
        v.scratch = {target.aoBufferRaw, target.aoBufferDenoised};
        impl_->frameSc2Ao_ = impl_->sc2Ssao_->Run(cmd, v, target.aoBuffer);
    };
#endif

    const auto* wc3Hd = dynamic_cast<const profiles::wc3::Wc3HdProfile*>(&profile);
    auto runAoPass = [&] {
#if WDX_ENABLE_M3
        if (profile.Shadows() == core::ShadowRule::Sc2) {
            runSc2Ssao();
            return;
        }
#endif
        if (wc3Hd && rs_.Settings().GetAoMethod() == AoMethod::Assao)
            runWc3Assao();
        else
            runGtaoPass();
    };
    // Whether the profile has its AO between its opaques and its transparents.
    const auto aoBeforeTransparents = [&profile] {
        bool opaques = false;
        for (const auto& entry : profile.Passes()) {
            if (entry.slot == core::PassSlot::GBuffer)
                opaques = true;
            else if (entry.slot == core::PassSlot::TransparentScene)
                return false;
            else if (entry.slot == core::PassSlot::Gtao && opaques)
                return entry.Enabled();
        }
        return false;
    };

    // The scene block is ONE render pass, and that is why the walk below maps
    // several slots onto it. OpaqueColor/GBuffer and TransparentScene are two
    // submissions inside a single Begin/EndRenderPass, with the grid, splats,
    // debug overlays and SD's ImGui interleaved between them. Giving each slot
    // its own pass boundary would change both pixels and cost.
    auto runScenePass = [&] {
    // See-Through's faces, before the scene block in a pass of their own
    // (MeshOverlayRenderer::BeginFacePass): a colour with alpha, which the HDR
    // scene's has not, and a depth only the faces write. The scene pass lays
    // their colour over its grid.
    mesh_overlay::OverlayTarget faceLayout;
    faceLayout.rtv = gfx::Format::R16G16B16A16_FLOAT;
    faceLayout.dsv = impl_->depthStencilFormat_;
    bool facePass = false;
    if (dbg.overlay.nearest && MeshOverlay().WantsFacePass()) {
        const i32 w = target.width;
        const i32 h = target.height;
        if (target.faceColor == gfx::TextureHandle::Invalid)
            target.faceColor = impl_->gfx_->CreateColorTarget(w, h, faceLayout.rtv);
        if (target.faceDepth == gfx::TextureHandle::Invalid)
            target.faceDepth = impl_->gfx_->CreateDepthTarget(w, h, faceLayout.dsv);
        facePass = target.faceColor != gfx::TextureHandle::Invalid &&
                   target.faceDepth != gfx::TextureHandle::Invalid;
    }
    if (facePass) {
        WDX_GPU_ZONE(cmd, "SeeThroughFaces");
        const f32 clear[4] = {0.0f, 0.0f, 0.0f, 0.0f};
        cmd->BeginRenderPass(target.faceColor, target.faceDepth, clear, 1.0f, 0);
        cmd->SetViewport({0, 0, (f32)target.width, (f32)target.height, 0, 1});
        RenderFacePass(faceLayout);
        cmd->EndRenderPass();
    }

    // G-buffer MRT bind. In HD mode the scene pass writes 3 colour
    // attachments — scene HDR (slot 0), linear view-space depth (slot 1,
    // R32F), encoded world-space normal (slot 2, RGBA8). Mirrors the
    // engine's s_worldFBHD layout. In SD mode we have only slot 0 (the
    // swap chain), and the linearDepth/normalBuffer textures are still
    // created but unused. The MRT-capable BLS pixel shaders (the
    // WC3_IS_MRT permutations) are already selected by the existing
    // `depthWrite=true` opaque path — they emit SV_Target1/2 values that
    // we now actually capture instead of silently discarding.
    if (useHdr) {
        // Slot 0: hdr clear (already in `clearColor`).
        // Slot 1: linear depth — clear to a far-distance sentinel. The
        //         buffer carries real view-space Z (HD opaque PS writes
        //         input.worldPos.z, which is view-space despite the
        //         field name — see vs_body.slang). GTAO treats anything
        //         past 1e4 as "no opaque draw landed here".
        // Slot 2: normal — clear to {0.5, 0.5, 1.0, 0} (encoded +Z up).
        // Slot 3 (Sc2Heroes only): the M3 albedo/spec sidecar — clear to
        //         zero, which is what makes an empty pixel contribute
        //         nothing in the DeferredLights pass.
        const gfx::TextureHandle colors[4] = {sceneTarget, target.linearDepth,
                                              target.normalBuffer, target.gbufDiffuse};
        f32 clearColors[4][4] = {
            {clearColor[0], clearColor[1], clearColor[2], clearColor[3]},
            {1.0e5f, 0.0f, 0.0f, 0.0f},
            {0.5f, 0.5f, 1.0f, 0.0f},
            {0.0f, 0.0f, 0.0f, 0.0f},
        };
        // The attachment count follows what the frame's PSOs declared,
        // which is SceneExtraRtvFormats' answer — the two must agree or
        // Vulkan and WebGPU reject every bind in the pass.
        gfx::Format extra[3];
        const u32 colorCount = 1 + SceneExtraRtvFormats(extra);
        cmd->BeginRenderPass(colors, colorCount, target.depth, clearColors, 1.0f, 0);
    } else if (impl_->framePrepass_) {
        // The prepass laid the depth and the marks, and the scene block keeps them.
        cmd->BeginRenderPass(sceneTarget, gfx::TextureHandle::Invalid, clearColor, 1.0f, 0);
        cmd->EndRenderPass();
        cmd->BeginRenderPassLoad(sceneTarget, target.depth, 1.0f, 0, /*loadDepth=*/true);
    } else {
        cmd->BeginRenderPass(sceneTarget, target.depth, clearColor, 1.0f, 0);
    }
    cmd->SetViewport({0, 0, (f32)target.width, (f32)target.height, 0, 1});
    WDX_GPU_ZONE(cmd, "ScenePass");

    {
        // GTAO must match the HD opaque scene pass's view-space
        // convention. That pass uses LH view+proj (see ComputeViewProj
        // below) and writes the LH view-space Z into linearDepth.
        // Passing RH here would have `viewPosFromUV` reconstruct
        // sign-flipped Z and invert every horizon dot product — the
        // user-visible symptom is AO appearing inverted (convex edges
        // dark, concave creases bright) and shifting with camera angle.
        view = rs_.Pipeline().FrameCamera().ViewLH();
    }
    f32 aspect = (target.height > 0) ? (f32)target.width / (f32)target.height : 1.0f;
    proj = rs_.Pipeline().FrameCamera().ProjectionLH(aspect);

    {
        render_detail::CbPerFrameDesc d;
        d.view = view;
        d.projection = proj;
        d.lightDir = render_detail::NormalizedLightDir4(kDefaultLightDir);
        d.lightColor = kGeosetLightColor;
        d.ambientColor = {kGeosetAmbientColor.x, kGeosetAmbientColor.y, kGeosetAmbientColor.z,
                          0.0f};
        render_detail::WriteCbPerFrame(impl_->gfx_.get(), impl_->cbPerFrame_, d);
    }

#if WDX_ENABLE_D3
    impl_->frameD3Phase15_ = RenderPipeline::Impl::D3Phase15::Direct;
    if (impl_->d3Projected_ && dbg.effects &&
        dynamic_cast<profiles::diablo3::Diablo3Profile*>(&profile) != nullptr) {
        impl_->frameD3Phase15_ = RenderPipeline::Impl::D3Phase15::Hidden;
        if (groundShown && (!useHdr || cmd->SupportsMrtLoad())) {
            // The engine's projector follows the main camera's focus.
            impl_->frameD3Projector_ =
                profiles::diablo3::D3ProjectorAt(FrameCamera().GetTarget(), groundZ);
            impl_->frameD3Phase15_ = RenderPipeline::Impl::D3Phase15::Projected;
        }
    }
    {
        gfx::Format extra[3];
        impl_->frameSceneColors_ = {sceneTarget, target.linearDepth, target.normalBuffer,
                                    target.gbufDiffuse};
        impl_->frameSceneColorCount_ = useHdr ? 1 + SceneExtraRtvFormats(extra) : 1;
        impl_->frameSceneDepth_ = target.depth;
    }
#endif

    const auto drawGrid = [&] {
        if (!rs_.Settings().ShowGrid() || mirror)
            return;
        WDX_GPU_ZONE(cmd, "Grid");
        rs_.Debug().RenderGrid();
    };
    // Its lines keep what is behind them out of linearDepth, holes that
    // StarCraft II's lens would spread as blocks: under one, it comes after the
    // opaques.
    const bool gridLater = useHdr && profile.Shadows() == core::ShadowRule::Sc2 &&
                           FrameCamera().Focus().kind != CameraFocus::Kind::None;
    if (!gridLater)
        drawGrid();
    // The host's pictures behind the model: before it, so it and its
    // see-through faces lie over them.
    if (!mirror) {
        WDX_GPU_ZONE(cmd, "OverlayImages");
        rs_.Debug().RenderSceneImages(OverlayDepth::Front);
    }
    if (facePass) {
        mesh_overlay::OverlayTarget sceneLayout;
        sceneLayout.rtv = SceneTargetFormat();
        sceneLayout.extraCount = SceneExtraRtvFormats(sceneLayout.extra);
        sceneLayout.dsv = impl_->depthStencilFormat_;
        MeshOverlay().CompositeFaces(cmd, target.faceColor, sceneLayout);
    }

#if WDX_ENABLE_D4
    if (d4GameLit) {
        WDX_GPU_ZONE(cmd, "D4GameComposite");
        profiles::diablo4::D4GameLights::SceneTarget layout;
        gfx::Format extra[3] = {};
        layout.color = SceneTargetFormat();
        layout.extraCount = SceneExtraRtvFormats(extra);
        layout.extra[0] = extra[0];
        layout.extra[1] = extra[1];
        layout.depth = impl_->depthStencilFormat_;
        impl_->d4Shading_->GameLights().Composite(impl_->d4Shading_->Game(), layout, proj);
    }
#endif
#if WDX_ENABLE_OVERWATCH
    if (dynamic_cast<profiles::overwatch::OverwatchProfile*>(&profile) != nullptr && impl_->owShading_) {
        WDX_GPU_ZONE(cmd, "OwLights");
        impl_->owShading_->LightGBuffer();
    }
#endif
    // Warcraft III HD fogs its opaques in one pass over their depth, after the
    // AO. A debug view shows its surfaces, which fog themselves.
    impl_->frameFogLater_ = !mirror && useHdr && wc3Hd && !dbg.Active() && cmd->SupportsMrtLoad() &&
                            impl_->wc3Fog_ &&
                            impl_->wc3Fog_->Draws(render_detail::FogParamsFrom(rs_.Settings().GetWorldFog()));
    {
        WDX_CPU_ZONE("GeosetsOpaque");
        WDX_GPU_ZONE(cmd, "GeosetsOpaque");
        RenderGeosets(GeosetBucket::Opaque);
    }
#if WDX_ENABLE_M3
    if (sc2Ground) {
        WDX_GPU_ZONE(cmd, "Sc2Ground");
        profiles::sc2_heroes::Sc2Ground::Target layout;
        layout.color = SceneTargetFormat();
        layout.extraCount = SceneExtraRtvFormats(layout.extra);
        layout.depth = impl_->depthStencilFormat_;
        if (layout.extraCount == 3)
            impl_->sc2Ground_->Draw(
                cmd, sc2GroundView(FrameCamera().GetViewMatrix(), FrameCamera().ProjectionRH(aspect)), layout);
    }
#endif
    if (gridLater)
        drawGrid();
    if (rs_.Settings().ShowEvents() && dbg.effects) {
        WDX_CPU_ZONE("Splats");
        WDX_GPU_ZONE(cmd, "Splats");
        RenderSplatsBls();
    }
    // 12.1's pass 28 on the copy: the terrain's stencil mark, which the grid
    // stands in for, then the M2 decals that read it.
    if (impl_->frameDepthCopy_ != gfx::TextureHandle::Invalid && passOn(core::PassSlot::Decals)) {
        WDX_GPU_ZONE(cmd, "Decals");
        if (groundShown) {
            DepthCopySceneTarget t;
            t.rtv = SceneTargetFormat();
            t.extraCount = SceneExtraRtvFormats(t.extra);
            t.dsv = impl_->depthStencilFormat_;
            impl_->depthCopy_->MarkGround(
                cmd, FrameCamera().GetViewMatrix() * FrameCamera().ProjectionRH(aspect), groundZ, t);
        }
        RenderDecals();
    }
    // With the opaque scene drawn, the pass stops when a transparent needs what
    // it made, and resumes with every attachment kept (D5). A corn effect's
    // soft fade, and an SC2 surface's, read the scene's depth, of which a frame
    // without the WoW copy keeps none; SC2's local lights add onto the opaques
    // alone, as the game lights its transparents apart.
    const bool copyReady = impl_->frameSoftDepth_ == gfx::TextureHandle::Invalid &&
                           impl_->depthCopy_ && impl_->depthCopy_->IsReady();
    const bool cornBreak = copyReady && dbg.effects && rs_.Settings().ShowParticles() &&
                           rs_.CornEffects().WantsSceneDepth(wc3Distortion);
    bool sc2Soft = false;
    bool sc2Lights = false;
    // Diablo III's soft particles read the scene's DEVICE depth (stage type 39)
    // and invert it themselves through `cameraParams`; Diablo IV's forward
    // programs read it at slot 39 and invert it through CBStatic 49 and 50.
    bool deviceSoft = false;
#if WDX_ENABLE_D3
    deviceSoft = copyReady && dbg.effects && rs_.Settings().ShowParticles() &&
                 dynamic_cast<profiles::diablo3::Diablo3Profile*>(&profile) != nullptr;
#endif
#if WDX_ENABLE_D4
    deviceSoft = deviceSoft || (copyReady && dbg.effects && rs_.Settings().ShowParticles() &&
                                rs_.Settings().D4Module() &&
                                dynamic_cast<profiles::diablo4::Diablo4Profile*>(&profile) != nullptr);
#endif
#if WDX_ENABLE_M3
    if (impl_->m3Shading_)
        impl_->m3Shading_->ForgetVolumes();
    if (useHdr && dynamic_cast<profiles::sc2_heroes::Sc2HeroesProfile*>(&profile)) {
        sc2Soft = copyReady && dbg.effects && impl_->m3Shading_ &&
                  impl_->m3Shading_->SceneWantsSoftDepth();
        // The game's Reflection pass leaves the local lights out.
        sc2Lights = !mirror && dbg.deferredLights && !collectM3Lights().empty();
    }
#endif
    // Warcraft III's AO darkens the opaques alone. Its debug view takes the
    // whole frame's place, so it waits for the pass to end.
    const bool aoInScene = !mirror && dbg.gtao && !dbg.gtaoAoOnly && useHdr && aoBeforeTransparents();
    bool owSoft = false;
#if WDX_ENABLE_OVERWATCH
    owSoft = copyReady && dynamic_cast<profiles::overwatch::OverwatchProfile*>(&profile) != nullptr &&
             impl_->owShading_ && impl_->owShading_->SceneWantsDepth();
#endif
    if ((cornBreak || sc2Soft || sc2Lights || deviceSoft || owSoft || aoInScene || impl_->frameFogLater_) &&
        cmd->SupportsMrtLoad()) {
        cmd->EndRenderPass();
        if (cornBreak || sc2Soft || deviceSoft || owSoft) {
            // The Diablos' copy counts the grid as its ground, so a particle fades
            // where it meets the floor it stands on. SC2's leaves it out: its
            // effects meet the grid in the shader, and a model's own plane laid
            // at the grid would fade against itself; so would Overwatch's.
            DepthCopyConstants c = MakeDepthCopyConstants(
                FrameCamera().GetViewMatrix(), FrameCamera().ProjectionRH(aspect),
                FrameCamera().GetSource(), deviceSoft && rs_.Settings().ShowGrid(), groundZ,
                target.width, target.height);
            if (deviceSoft)
                c.viewport[2] = 1.0f;
            if (impl_->depthCopy_->Run(cmd, target.depth, target.softDepth, c)) {
                if (cornBreak)
                    impl_->frameCornDepth_ = target.softDepth;
                if (sc2Soft || deviceSoft || owSoft)
                    impl_->frameSoftDepth_ = target.softDepth;
            }
        }
#if WDX_ENABLE_M3
        // A VOL_'s thickness, against the copy, before the fog reads it.
        if (sc2Soft && impl_->frameSoftDepth_ != gfx::TextureHandle::Invalid)
            impl_->m3Shading_->RenderVolumeThickness(
                cmd, impl_->frameSoftDepth_, FrameCamera().GetViewMatrix(),
                FrameCamera().ProjectionRH(aspect), FrameCamera().GetSource(), target.width,
                target.height);
#endif
        if (sc2Lights) {
            runM3DeferredLights(sceneTarget);
            impl_->frameM3LightsInScene_ = true;
        }
        if (aoInScene) {
            runAoPass();
            impl_->frameAoInScene_ = true;
        }
        if (impl_->frameFogLater_) {
            WDX_GPU_ZONE(cmd, "Wc3Fog");
            impl_->frameFogLater_ = false;
            impl_->wc3Fog_->Run(cmd,
                                {DrawFog(), view, proj, target.width, target.height, target.linearDepth},
                                sceneTarget);
        }
#if WDX_ENABLE_D4
        // Diablo IV's unlit decals, over the lit scene and behind its transparents.
        if (d4GameLit && impl_->frameSoftDepth_ != gfx::TextureHandle::Invalid)
            RenderD4SceneDecals(sceneTarget, target.width, target.height);
#endif
        const gfx::TextureHandle colors[4] = {sceneTarget, target.linearDepth,
                                              target.normalBuffer, target.gbufDiffuse};
        gfx::Format extra[3];
        const u32 colorCount = useHdr ? 1 + SceneExtraRtvFormats(extra) : 1;
        cmd->BeginRenderPassLoadMrt(colors, colorCount, target.depth, /*loadDepth=*/true);
        cmd->SetViewport({0, 0, (f32)target.width, (f32)target.height, 0, 1});
    }
    {
        // Unified back-to-front transparent pass: transparent geosets, PE2
        // particles, ribbons and corn interleaved by depth (WC3's
        // IModelRenderSceneTransparent). ShowParticles/ShowRibbons gate the
        // respective producers inside.
        WDX_CPU_ZONE("Transparent");
        WDX_GPU_ZONE(cmd, "Transparent");
        gfx::Format extra[3];
        impl_->frameScenePass_ = {{sceneTarget, target.linearDepth, target.normalBuffer, target.gbufDiffuse},
                                  useHdr ? 1 + SceneExtraRtvFormats(extra) : 1u,
                                  target.depth,
                                  static_cast<u32>(target.width),
                                  static_cast<u32>(target.height)};
        RenderTransparentScene();
    }
#if WDX_ENABLE_M3
    // StarCraft II's lens flares, over everything the scene drew. Its own
    // frame draws them later (PassSlot::LensFlares).
    if (impl_->m3Shading_ && dbg.effects && !mirror && !(useHdr && profile.Shadows() == core::ShadowRule::Sc2))
        impl_->m3Shading_->DrawLensFlares(cmd, FrameCamera().GetViewMatrix(),
                                          FrameCamera().ProjectionRH(aspect), FrameCamera().GetSource(),
                                          target.width, target.height, impl_->frameSoftDepth_);
#endif
    if (!mirror) {
        if (rs_.Settings().ShowCollisions())
            rs_.Debug().RenderCollisions();
        if (rs_.Settings().ShowAnyPhysicsBodies())
            rs_.Debug().RenderPhysicsBodies();
        if (rs_.Settings().ShowPhysicsCloth())
            rs_.Debug().RenderClothOverlay();
        if (rs_.Settings().ShowLights())
            rs_.Debug().RenderLightMarkers();
        // The host's own lines, last of the scene overlays and gated by nothing
        // but whether it put any there: no setting to forget to turn on, and an
        // empty overlay is an empty draw list (scene_overlay.h). Its pictures
        // laid over the model go first, under the lines.
        rs_.Debug().RenderSceneImages(OverlayDepth::Always);
        rs_.Debug().RenderSceneOverlay();
    }

    // SD path lands the scene directly on the swap chain backbuffer, so
    // ImGui draws stay inside this render pass. In HD mode the equivalent
    // call lives at the tail of RunTonemapPass — same RTV, just reached
    // via the tonemap composite. Compiled out when WDX_ENABLE_IMGUI=0 (web
    // build) — the forward-declared ImGuiRenderer has no complete type then.
#if WDX_ENABLE_IMGUI
    // A redirected frame is the exception: the scene is going through the
    // refraction apply, and UI drawn here would be distorted by it. It gets
    // its own pass on the back buffer afterwards instead — the slot the
    // profile has always listed it in.
    if (!sceneOffscreen && impl_->frameDrawImGui_ &&
        impl_->refractionMirrorDst_ == gfx::TextureHandle::Invalid &&
        impl_->distortionMirrorDst_ == gfx::TextureHandle::Invalid) {
        if (auto* im = rs_.ImGui()) {
            // Sync ImGui's PSO with the scene RTV format (which is the
            // swapchain backbuffer in SD mode). See the matching call in
            // RunTonemapPass for why this can't be locked in once at
            // EnsureImGui time.
            im->SetRtvFormat(SceneTargetFormat());
            WDX_GPU_ZONE(cmd, "ImGui");
            im->Render(*cmd, target.width, target.height);
        }
    }
#endif
    cmd->EndRenderPass();
    };

    // M3 deferred local lights — one additive full-screen pass over the
    // G-buffer sidecar, ordered by the profile between Gtao and the
    // transparent queue. The lights are the visible actors' evaluated M3
    // omnis (positions already world-space; attenuation distances are raw
    // model units, so they scale by the profile's WorldScale) plus the
    // settings' scripted debug point light, which is what the gate uses so
    // goldens don't depend on which corpus models happen to ship lights.
    auto runDeferredLightsPass = [&] {
        // A frame that lit them inside the scene pass's break has nothing left.
        if (!impl_->frameM3LightsInScene_)
            runM3DeferredLights(target.hdrColor);
    };

    // Depth of field — bokeh blur on `hdrColor` after GTAO/SSAO and before
    // bloom, exactly where WC3 runs GBuffer::ApplyDepthOfField (opaque → SSAO →
    // DoF → bloom). Forwards host-side `RenderSettings::Dof*` knobs into the
    // service; the pass self-disables unless a focal distance is set. A camera
    // with its own depth of field (a model camera's IDUF/ELAF/PTSF) focuses
    // it instead, and the game runs that one wherever both values are set.
    auto runDofPass = [&] {
#if WDX_ENABLE_M3
        if (profile.Shadows() == core::ShadowRule::Sc2) {
            // The game's own, by the lens of the model's camera alone.
            WDX_CPU_ZONE("DepthOfField");
            WDX_GPU_ZONE(cmd, "DepthOfField");
            RenderSc2LateDepth(target.linearDepth, target.normalBuffer, target.depth);
            renderer::sc2::Sc2DofView v;
            v.focus = FrameCamera().Focus();
            v.worldScale = profile.WorldScale();
            v.width = target.width;
            v.height = target.height;
            v.linearDepth = target.linearDepth;
            v.format = target.hdrColorFormat;
            impl_->sc2Dof_->Run(cmd, v, target.hdrColor);
            return;
        }
#endif
        if (auto* d = rs_.GetDofService()) {
            dof::DofParams dp = d->Params();
            const Camera& camera = FrameCamera();
            if (camera.HasDepthOfField() && rs_.Settings().DofFromCamera()) {
                dp.enabled = camera.DofFocusScale() != 0.0f;
                dp.focusDistance = camera.DofFocusDistance();
                dp.focusScale = camera.DofFocusScale();
            } else {
                dp.enabled = rs_.Settings().DofEnabled();
                dp.focusDistance = rs_.Settings().DofFocusDistance();
                dp.focusScale = rs_.Settings().DofFocusScale();
            }
            dp.maxBlurSize = rs_.Settings().DofMaxBlurSize();
            dp.radiusScale = rs_.Settings().DofRadiusScale();
            dp.farFieldOnly = rs_.Settings().DofFarFieldOnly();
            d->SetParams(dp);
            if (d->IsEnabled()) {
                WDX_CPU_ZONE("DepthOfField");
                WDX_GPU_ZONE(cmd, "DepthOfField");
                d->Run(cmd, target);
            }
        }
    };

    // Refraction — WoW's refraction particles. Their quads went into
    // `impl_->refractionGeo_` during the transparent scene instead of being
    // drawn; this is where they become a distortion mask and bend the finished
    // scene through it, the slot `CWorldSceneRender::Render` @0x10196d324 gives
    // `RefractionBuffer::Render`: after opaque and alpha, before anything
    // composites. Costs nothing when nothing refracted.
    auto runRefractionPass = [&] {
        auto* r = rs_.GetRefractionService();
        if (!r)
            return;
        // A redirected frame runs even with nothing to refract: the scene is
        // in the service's texture and this pass is what presents it.
        const bool redirected = impl_->refractionMirrorDst_ != gfx::TextureHandle::Invalid;
        if (impl_->refractionGeo_.draws.empty() && !redirected)
            return;
        refraction::RefractionParams rp = r->Params();
        rp.enabled = rs_.Settings().RefractionEnabled();
        rp.debugShowMask = rs_.Settings().RefractionDebugMask();
        r->SetParams(rp);
        if (!r->IsEnabled())
            return;

        WDX_CPU_ZONE("Refraction");
        WDX_GPU_ZONE(cmd, "Refraction");
        refraction::RefractionFrameInputs fi;
        fi.view = impl_->refractionView_;
        fi.projection = impl_->refractionProjection_;
        // Renderer units per WoW yard, so the client's 100-yard distance fade
        // stays a distance and not a count of renderer units.
        fi.worldScale = impl_->frameProfile_ ? impl_->frameProfile_->WorldScale() : 1.0f;
        fi.sceneColor = redirected ? impl_->refractionMirrorDst_ : sceneTarget;
        fi.sceneFormat = SceneTargetFormat();
        fi.outputFormat = redirected ? impl_->refractionMirrorFmt_ : SceneTargetFormat();
        fi.depth = target.depth;
        fi.depthFormat = impl_->depthStencilFormat_;
        fi.depthCopy = impl_->frameSoftDepth_;
        fi.depthCopyFallback = rs_.Textures().GetDefaults().White;
        fi.width = Width();
        fi.height = Height();
        fi.wrapSampler = rs_.Samplers().WrapVariant(0x3);

        // Same resolution DrawParticleEmitter does, and for the same reason:
        // the service must not know about actors or texture scopes.
        fi.drawTextures.reserve(impl_->refractionGeo_.draws.size());
        for (const auto& dl : impl_->refractionGeo_.draws) {
            gfx::TextureHandle tex = gfx::TextureHandle::Invalid;
            if (Actor* owner = rs_.Scene().Actors().Find(dl.model)) {
                if (owner->render.textures && dl.material.textureId >= 0)
                    tex = owner->render.textures->Get(dl.material.textureId);
            }
            if (tex == gfx::TextureHandle::Invalid) {
                // White makes the triple product constant, which is a FLAT
                // height field — and a flat field has no gradient, so the pass
                // runs and refracts nothing. Worth saying out loud, because the
                // symptom is indistinguishable from the feature being off.
                static bool warned = false;
                if (!warned) {
                    warned = true;
                    std::fprintf(stderr,
                                 "[refraction] emitter %d: texture %d unresolved, falling back "
                                 "to white (the mask will be flat)\n",
                                 dl.emitterId, dl.material.textureId);
                }
                tex = rs_.Textures().GetDefaults().White;
            }
            fi.drawTextures.push_back(tex);
        }

        // Recorded here rather than inside the service, the way the Corn
        // producer is: the pass has no per-draw hook of its own, and without
        // this the feature would have no trace signal at all — a refraction
        // emitter is absent from the transparent histogram by construction, so
        // "particle=0" cannot distinguish "routed correctly" from "dropped".
        if (debug::DrawTraceEnabled()) {
            auto& tctx = debug::DrawTraceRecorder::Instance().Context();
            for (u32 i = 0; i < impl_->refractionGeo_.draws.size(); ++i) {
                const auto& dl = impl_->refractionGeo_.draws[i];
                tctx = {.pass = debug::TracePassSlot::Refraction,
                        .producer = debug::TraceProducer::Particle,
                        .sortOrder = (i32)i};
                debug::TraceDraw d;
                d.shadingModel = static_cast<u8>(debug::TraceShadingModel::None);
                d.blendClass = static_cast<u8>(dl.material.filterMode);
                d.actor.rootActor =
                    debug::TraceRootOrdinal(rs_.Scene().Actors().All(), dl.model);
                d.actor.emitterId = dl.emitterId;
                d.vertexCount = dl.vertexCount;
                d.filterMode = static_cast<i32>(dl.material.filterMode);
                d.texIds[0] = dl.material.textureId;
                d.streamMask = debug::kStreamBase;
                debug::RecordProducerDraw(d);
            }
            tctx = {};
        }

        r->Run(cmd, fi, impl_->refractionGeo_);
    };

    // Diablo III's screen-space distortion. Two halves that look nothing alike:
    // the WRITE is ordinary D3 geometry through the ordinary D3 programs, into
    // a side buffer instead of the scene, and the RESOLVE is one full-screen
    // pass that bends the finished scene through what it wrote. `sub_741760`
    // runs the chain here — after the scene, before the grade.
    auto runDistortionPass = [&] {
        auto* d = rs_.GetDistortionService();
        if (!d)
            return;
        distortion::DistortionParams dp = d->Params();
        dp.enabled = rs_.Settings().D3DistortionEnabled();
        dp.debugShowBuffer = rs_.Settings().D3DistortionDebugBuffer();
        // The resolve reads the offsets at the gain they were written at.
        dp.strength = distortion::DistortionParams{}.strength;
#if WDX_ENABLE_M3
        if (m3Distortion)
            dp.strength = profiles::sc2_heroes::M3StandardShading::kDistortionGain;
#endif
        dp.wideBuffer = m3Distortion;
        dp.wc3Resolve = wc3Distortion;
        d->SetParams(dp);
        // A redirected frame runs even with the effect switched off between the
        // redirect and here: the scene is in the service's texture and this
        // pass is the only thing that puts it on screen.
        const bool redirected = impl_->distortionMirrorDst_ != gfx::TextureHandle::Invalid;
        if (!d->IsEnabled() && !redirected)
            return;
        auto& items = impl_->transparentLists_.lists.distortion;
        auto& emitters = impl_->distortionParticles_;
        auto& strips = impl_->distortionRibbons_;
        const std::vector<u32>& corn = impl_->distortionCorn_;
        const bool nothing = items.empty() && emitters.empty() && strips.empty() && corn.empty();
        if (nothing && !redirected)
            return;

        WDX_CPU_ZONE("Distortion");
        WDX_GPU_ZONE(cmd, "Distortion");

        const Vector3f camPos = rs_.Pipeline().FrameCamera().GetSource();
        auto sqDistToCamera = [&](const Vector3f& p) {
            const Vector3f v = {p.x - camPos.x, p.y - camPos.y, p.z - camPos.z};
            return v.x * v.x + v.y * v.y + v.z * v.z;
        };

        if (d->IsEnabled() && !nothing) {
            const gfx::TextureHandle buffer =
                d->BeginBuffer(cmd, Width(), Height(), SceneTargetFormat());
            if (buffer != gfx::TextureHandle::Invalid) {
                // Back-to-front, like the transparent scene, except where the
                // profile draws phase 3 in submission order as Diablo III does
                // (`sub_745AF0` leaves it unsorted).
                if (ActiveProfile().DrawSort() != core::DrawSortRule::D3)
                    std::sort(items.begin(), items.end(), render_detail::TransparentOrder);

                // Load, not clear, and the DEPTH is the scene's: a distortion
                // pass is depth-tested against the finished scene and never
                // writes it, which is what stops a shimmer showing through the
                // wall in front of it. BeginBuffer already cleared the colour to
                // the neutral 0.5.
                cmd->BeginRenderPassLoad(buffer, target.depth, 1.0f, 0, /*loadDepth=*/true);
                cmd->SetViewport({0, 0, static_cast<f32>(Width()), static_cast<f32>(Height()),
                                  0.0f, 1.0f});

                core::PassContext dctx;
                dctx.pass = core::PassSlot::Distortion;
                dctx.viewportWidth = Width();
                dctx.viewportHeight = Height();
                dctx.cameraPos = camPos;
                dctx.view = FrameCamera().GetViewMatrix();
                dctx.projection = FrameCamera().ProjectionRH(
                    Height() > 0 ? static_cast<f32>(Width()) / static_cast<f32>(Height()) : 1.0f);
                dctx.profile = &ActiveProfile();
                // A DIS_ cancels its pull where the scene is nearer.
                dctx.softDepth = impl_->frameSoftDepth_;

                shading::SurfacePass dpass(impl_->shadingModels_);
                auto& traceCtx = debug::DrawTraceRecorder::Instance().Context();
                for (u32 i = 0; i < items.size(); ++i) {
                    traceCtx = {.pass = debug::TracePassSlot::Distortion,
                                .producer = debug::TraceProducer::Geoset,
                                .sortOrder = (i32)i,
                                .sqDist = items[i].sqDist,
                                .priorityPlane = items[i].priorityPlane};
                    dpass.Submit(items[i], dctx, impl_->transparentLists_);
                }
                dpass.Finish(dctx);

                // ...and the emitters, held back from the transparent queue.
                // Sorted among themselves only: a particle and a mesh in this
                // buffer are both offsets, and the engine's own chain draws
                // them in submission order rather than interleaving them.
                std::sort(emitters.begin(), emitters.end(),
                          [&](const particle::EmitterDrawList& a,
                              const particle::EmitterDrawList& b) {
                              return sqDistToCamera(a.worldOrigin) >
                                     sqDistToCamera(b.worldOrigin);
                          });
                for (u32 i = 0; i < emitters.size(); ++i) {
                    traceCtx = {.pass = debug::TracePassSlot::Distortion,
                                .producer = debug::TraceProducer::Particle,
                                .sortOrder = (i32)i};
                    DrawParticleEmitter(emitters[i], impl_->distortionParticleFrame_,
                                        /*distortionTarget=*/true);
                }
                std::sort(strips.begin(), strips.end(),
                          [&](const RibbonDrawUnit& a, const RibbonDrawUnit& b) {
                              return sqDistToCamera(a.origin) > sqDistToCamera(b.origin);
                          });
                for (u32 i = 0; i < strips.size(); ++i) {
                    traceCtx = {.pass = debug::TracePassSlot::Distortion,
                                .producer = debug::TraceProducer::Ribbon,
                                .sortOrder = (i32)i};
                    DrawRibbonStrip(strips[i], impl_->distortionRibbonFrame_,
                                    /*distortionTarget=*/true);
                }
                for (const u32 slice : corn)
                    rs_.CornEffects().DrawCornDistortion(slice, d->BufferFormat());

                traceCtx = {};
                cmd->EndRenderPass();
                d->MarkWritten();
            }
        }

        distortion::DistortionFrameInputs fi;
        fi.sceneColor = redirected ? impl_->distortionMirrorDst_ : sceneTarget;
        fi.sceneFormat = SceneTargetFormat();
        fi.outputFormat = redirected ? impl_->distortionMirrorFmt_ : SceneTargetFormat();
        fi.width = Width();
        fi.height = Height();
        d->Run(cmd, fi);
    };

    // HDR post-process — bloom runs on `hdrColor` between GTAO and
    // tonemap, matching the engine ordering (GBuffer::ApplyBloom is the
    // last thing before ApplyTonemap in OnPaint). Service forwards
    // host-side `RenderSettings::Bloom*` knobs into its CB.
    auto runBloomPass = [&] {
        if (profile.Bloom() == core::BloomRule::D3) {
            if (auto* pp = rs_.GetPostProcessService()) {
                WDX_CPU_ZONE("Bloom");
                WDX_GPU_ZONE(cmd, "Bloom");
                pp->RunD3Bloom(cmd, target);
            }
            return;
        }
#if WDX_ENABLE_M3
        if (profile.Bloom() == core::BloomRule::Sc2) {
            if (auto* pp = rs_.GetPostProcessService()) {
                WDX_CPU_ZONE("Bloom");
                WDX_GPU_ZONE(cmd, "Bloom");
                const auto& rig = rs_.Loader().Sc2LightRigs().Rig(rs_.Settings(), rs_.Scene().Sc2EventLight());
                pp->RunSc2Bloom(cmd, target, rig.bloomThreshold, clearColor);
            }
            return;
        }
#endif
        if (auto* pp = rs_.GetPostProcessService()) {
            const RenderSettings& settings = rs_.Settings();
            post_process::BloomParams bp;
            bp.enabled = settings.BloomEnabled();
            bp.threshold = settings.BloomThreshold();
            bp.intensity = settings.BloomIntensity();
            bp.saturation = settings.BloomSaturation();
            if (profile.Bloom() == core::BloomRule::Wc3) {
                const profiles::wc3::Wc3PostConfig& post = rs_.Wc3Post();
                const profiles::wc3::Wc3BloomValues& game = post.BloomFor(rs_.Scene().Portrait());
                const auto chosen = [](f32 own, f32 gameValue) { return own < 0.0f ? gameValue : own; };
                bp.enabled = settings.Wc3BloomEnabled() || post.bloomEnabled;
                bp.threshold = chosen(settings.Wc3BloomThreshold(), game.threshold);
                bp.intensity = chosen(settings.Wc3BloomIntensity(), game.intensity);
                bp.saturation = chosen(settings.Wc3BloomSaturation(), game.saturation);
                bp.baseIntensity = game.baseIntensity;
                bp.baseSaturation = game.baseSaturation;
                bp.blurSigma = game.blurAmount;
                bp.blurTaps = post.blurSampleCount;
            }
            pp->SetParams(bp);
            if (pp->IsBloomEnabled()) {
                WDX_CPU_ZONE("Bloom");
                WDX_GPU_ZONE(cmd, "Bloom");
                pp->RunBloom(cmd, target);
            }
        }
    };

    // The host's UI in a pass of its own over a finished picture, where a pass
    // that reads the scene would otherwise take the UI for part of it.
    [[maybe_unused]] const auto drawUiOver = [&](gfx::TextureHandle dst, gfx::Format format) {
#if WDX_ENABLE_IMGUI
        auto* im = rs_.ImGui();
        if (!im)
            return;
        im->SetRtvFormat(format);
        WDX_GPU_ZONE(cmd, "ImGui");
        cmd->BeginRenderPassLoad(dst, gfx::TextureHandle::Invalid, 1.0f, 0);
        cmd->SetViewport({0, 0, (f32)target.outputWidth, (f32)target.outputHeight, 0, 1});
        im->Render(*cmd, target.outputWidth, target.outputHeight);
        cmd->EndRenderPass();
#endif
    };

    auto runTonemapPass = [&] {
        WDX_CPU_ZONE("Tonemap");
        WDX_GPU_ZONE(cmd, "Tonemap");
        if (profile.Tonemap() == core::TonemapRule::None) {
            // A gamma scene goes out as written: a copy, through the back
            // buffer's UNORM view so the bytes are not encoded a second time.
            const gfx::TextureHandle dst =
                (target.swap != gfx::SwapChainHandle::Invalid && finalColor == target.color)
                    ? target.colorLinear
                    : finalColor;
            RunTonemapPass(target, dst, true);
            return;
        }
#if WDX_ENABLE_M3
        // StarCraft II smooths the graded picture, which goes aside for it.
        if (profile.Tonemap() == core::TonemapRule::Sc2 && rs_.Settings().Sc2Antialiasing() && dbg.tonemap &&
            dbg.antialias && impl_->frameAntialias_) {
            using Fxaa = renderer::sc2::Sc2FxaaService;
            if (!impl_->sc2Fxaa_) {
                impl_->sc2Fxaa_ = std::make_unique<Fxaa>();
                impl_->sc2Fxaa_->Init(*impl_->gfx_, impl_->gfx_->GetApi());
            }
            const gfx::TextureHandle picture = impl_->sc2Fxaa_->Picture(target.outputWidth, target.outputHeight);
            if (picture != gfx::TextureHandle::Invalid) {
                RunTonemapPass(target, picture, false, Fxaa::kPictureFormat);
                const gfx::Format format = DisplayFormat(target, finalColor);
                impl_->sc2Fxaa_->Run(cmd, finalColor, format, impl_->depthStencilFormat_,
                                     StripSrgb(format) != format);
                if (impl_->frameDrawImGui_)
                    drawUiOver(finalColor, format);
                return;
            }
        }
#endif
        RunTonemapPass(target, finalColor, !dbg.tonemap);
    };

    // ---- The walk ---------------------------------------------------------
    // Order comes from the profile, not from the order these lambdas happen to
    // be written in. `Enabled()` is each pass's outer gate — the profile is
    // handed service-backed predicates so it matches what the chain checked
    // before; the *semantic* toggles (AoEnabled, DofEnabled, BloomEnabled)
    // stay inside the services, which is where they live and where the
    // per-frame param push that must happen regardless also lives.
    // Only ever does anything on a refraction-redirected frame; see the
    // matching skip in the scene block.
    auto runImGuiPass = [&] {
#if WDX_ENABLE_IMGUI
        // Whichever redirect claimed the frame. Both put the scene through a
        // full-screen resolve that would otherwise bend the UI with it, so the
        // UI is drawn here instead, straight onto the destination.
        const gfx::TextureHandle mirrorDst =
            (impl_->refractionMirrorDst_ != gfx::TextureHandle::Invalid)
                ? impl_->refractionMirrorDst_
                : impl_->distortionMirrorDst_;
        const gfx::Format mirrorFmt =
            (impl_->refractionMirrorDst_ != gfx::TextureHandle::Invalid)
                ? impl_->refractionMirrorFmt_
                : impl_->distortionMirrorFmt_;
        if (sceneOffscreen || !impl_->frameDrawImGui_ || mirrorDst == gfx::TextureHandle::Invalid)
            return;
        drawUiOver(mirrorDst, mirrorFmt);
#endif
    };

    // Until this frame's prepass has run, nothing reads what it makes.
    impl_->framePrepass_ = false;
    impl_->frameShadows_ = false;
#if WDX_ENABLE_M2
    // The stand-in cascades, cleared once so a declared slot never reads garbage.
    if (!impl_->wowShadowFallbackCleared_ && impl_->wowShadowFallback_ != gfx::TextureHandle::Invalid &&
        cmd->BeginDepthSlicePass(impl_->wowShadowFallback_, 0, 1.0f, 0)) {
        cmd->EndRenderPass();
        impl_->wowShadowFallbackCleared_ = true;
    }
#endif
    impl_->frameDepthCopy_ = gfx::TextureHandle::Invalid;
    impl_->frameSoftDepth_ = gfx::TextureHandle::Invalid;
    impl_->frameM3LightsInScene_ = false;
    impl_->frameAoInScene_ = false;
    impl_->frameFogLater_ = false;
    impl_->frameCornDepth_ = gfx::TextureHandle::Invalid;
    impl_->cornLighting_ = {};
    impl_->frameNormals_ = gfx::TextureHandle::Invalid;
    impl_->frameLightBuffer_ = gfx::TextureHandle::Invalid;
    impl_->frameShadowMask_ = gfx::TextureHandle::Invalid;
    impl_->frameWowAo_ = gfx::TextureHandle::Invalid;
#if WDX_ENABLE_M3
    impl_->frameSc2Prepass_ = false;
    impl_->frameSc2ShadowOn_ = false;
    impl_->frameSc2TransparentShadow_ = false;
    impl_->frameSc2Ao_ = false;
#endif
#if WDX_ENABLE_D2R
    impl_->frameD2rShadowOn_ = false;
#endif
#if WDX_ENABLE_OVERWATCH
    impl_->frameOwShadowOn_ = false;
#endif
#if WDX_ENABLE_D4
    impl_->frameD4ShadowOn_ = false;
    impl_->d4SceneDecals_.clear();
    if (impl_->d4Shading_)
        impl_->d4Shading_->Game().StartFrame(KeepD4Poses(target));
    if (target.d4Poses)
        impl_->frameD4Temporal_.prevJitter = target.d4Poses->LastCamera().jitter;
#endif
    // A mirror's view is the scene and what lays it: the game's Reflection pass
    // keeps no local lights, distortion or fog, and its view no post.
    const auto mirrorKeeps = [](core::PassSlot slot) {
        switch (slot) {
        case core::PassSlot::Normals:
        case core::PassSlot::DepthCopy:
        case core::PassSlot::LightBuffer:
        case core::PassSlot::ShadowMask:
        case core::PassSlot::ShadowMap:
        case core::PassSlot::OpaqueColor:
        case core::PassSlot::GBuffer:
        case core::PassSlot::TransparentScene:
            return true;
        default:
            return false;
        }
    };
    for (const auto& entry : profile.Passes()) {
        if (!entry.Enabled() || (mirror && !mirrorKeeps(entry.slot)))
            continue;
        switch (entry.slot) {
        case core::PassSlot::Normals:
            runPrepass();
            break;
        case core::PassSlot::DepthCopy:
            runDepthCopy();
            break;
        case core::PassSlot::LightBuffer:
            runLightBuffer();
            break;
        case core::PassSlot::ShadowMask:
#if WDX_ENABLE_M3
            if (profile.Shadows() == core::ShadowRule::Sc2) {
                runSc2ScreenMask();
                break;
            }
#endif
            runWowShadowMask();
            break;
        case core::PassSlot::Ssao:
            runWowAo();
            break;
        case core::PassSlot::ShadowMap:
            if (profile.Shadows() == core::ShadowRule::Wow)
                runWowShadowPass();
#if WDX_ENABLE_M3
            else if (profile.Shadows() == core::ShadowRule::Sc2)
                runSc2ShadowPass();
#endif
#if WDX_ENABLE_D2R
            else if (profile.Shadows() == core::ShadowRule::D2r)
                runD2rShadowPass();
#endif
#if WDX_ENABLE_OVERWATCH
            else if (profile.Shadows() == core::ShadowRule::Ow)
                runOwShadowPass();
#endif
#if WDX_ENABLE_D4
            else if (profile.Shadows() == core::ShadowRule::D4)
                runD4ShadowPass();
#endif
            else
                runShadowPass();
            break;
        case core::PassSlot::OpaqueColor:
        case core::PassSlot::GBuffer:
            runScenePass();
#if WDX_ENABLE_D4
            runD4GameView();
#endif
            break;
#if WDX_ENABLE_D4
        case core::PassSlot::D4GameGBuffer:
            runD4GameGBuffer();
            break;
#endif
#if WDX_ENABLE_OVERWATCH
        case core::PassSlot::OwGBuffer: {
            WDX_CPU_ZONE("OwGBuffer");
            WDX_GPU_ZONE(cmd, "OwGBuffer");
            RenderOwGBuffer(target.width, target.height);
            break;
        }
#endif
        case core::PassSlot::TransparentScene:
            // Submitted inside the scene block. Listed in the profile because
            // it is a real pass a surface opts into; not dispatched here
            // because it does not own a render pass of its own.
            break;
        case core::PassSlot::ImGui:
            // Same — except on a refraction-redirected frame, where the scene
            // block deliberately left the UI out so it would not be refracted.
            runImGuiPass();
            break;
        // A debug view keeps a pass only if it cannot repaint what the view
        // shows (core::ResolveDebugFrame). The redirects above already stayed
        // off for the two resolves, so nothing is left needing them to present.
        case core::PassSlot::Gtao:
            if (impl_->frameAoInScene_)
                break;
            if (dbg.gtao)
                runAoPass();
            else
                target.gtao.prevValid = false;
            break;
        case core::PassSlot::DeferredLights:
            if (dbg.deferredLights)
                runDeferredLightsPass();
            break;
        case core::PassSlot::Dof:
            if (dbg.dof)
                runDofPass();
            break;
        case core::PassSlot::LensFlares:
#if WDX_ENABLE_M3
            if (dbg.effects && useHdr && impl_->m3Shading_ && impl_->m3Shading_->AnyLensFlares()) {
                WDX_GPU_ZONE(cmd, "LensFlares");
                cmd->BeginRenderPassLoad(sceneTarget, gfx::TextureHandle::Invalid, 1.0f, 0);
                cmd->SetViewport({0, 0, (f32)target.width, (f32)target.height, 0, 1});
                impl_->m3Shading_->DrawLensFlares(cmd, FrameCamera().GetViewMatrix(),
                                                  FrameCamera().ProjectionRH(frameAspect), FrameCamera().GetSource(),
                                                  target.width, target.height, impl_->frameSoftDepth_,
                                                  /*ownPass=*/true);
                cmd->EndRenderPass();
            }
#endif
            break;
        case core::PassSlot::Refraction:
            if (dbg.refraction)
                runRefractionPass();
            break;
        case core::PassSlot::Distortion:
            if (!dbg.distortion)
                break;
#if WDX_ENABLE_D4
            if (profile.Tonemap() == core::TonemapRule::D4) {
                RenderD4ScreenVectors(sceneTarget, target.depth, target.width, target.height);
                break;
            }
#endif
            runDistortionPass();
            break;
        case core::PassSlot::Bloom:
            if (dbg.bloom)
                runBloomPass();
            break;
        case core::PassSlot::Antialias:
            if (profile.Bloom() == core::BloomRule::Wc3) {
                if (dbg.antialias && impl_->frameAntialias_ && impl_->blsShaderCache_) {
                    WDX_CPU_ZONE("Antialias");
                    WDX_GPU_ZONE(cmd, "Antialias");
                    if (!impl_->cmaa_) {
                        impl_->cmaa_ = std::make_unique<post_process::CmaaService>();
                        impl_->cmaa_->Init(*impl_->gfx_, *impl_->blsShaderCache_);
                    }
                    impl_->cmaa_->Run(cmd, target.hdrColor, kHdrSceneFormat, target.width, target.height);
                }
                break;
            }
#if WDX_ENABLE_D4
            if (profile.Tonemap() == core::TonemapRule::D4) {
                if (dbg.antialias)
                    RenderD4Antialiasing(target, d4GameLit);
                break;
            }
#endif
#if WDX_ENABLE_D2R
            if (dbg.antialias && impl_->d2rAntialiasing_) {
                WDX_CPU_ZONE("Antialias");
                WDX_GPU_ZONE(cmd, "Antialias");
                using Mode = RenderSettings::D2rAntialiasing;
                profiles::diablo2r::D2rAntialiasing::Frame f;
                f.mode = rs_.Settings().GetD2rAntialiasing();
                // The temporal half needs the frame to have been drawn jittered.
                if (f.mode == Mode::SmaaT2x && !impl_->frameBaseCamera_)
                    f.mode = Mode::Smaa;
                const f32 aspect =
                    target.height > 0 ? static_cast<f32>(target.width) / static_cast<f32>(target.height) : 1.0f;
                const Camera& cam = FrameCamera();
                const Camera& base = impl_->frameBaseCamera_ ? *impl_->frameBaseCamera_ : cam;
                const Matrix44f view = cam.GetViewMatrix();
                const Matrix44f proj = cam.ProjectionRH(aspect);
                f.viewProj = view * proj;
                f.viewProjUnjittered = base.GetViewMatrix() * base.ProjectionRH(aspect);
                f.depthAxis = DepthCopyViewAxis(view, proj, cam.GetSource());
                impl_->d2rAntialiasing_->Run(*cmd, target, f);
            }
#endif
            break;
        case core::PassSlot::Tonemap:
            runTonemapPass();
            break;
        default:
            break;
        }
    }

    // Copy the off-screen composite into the readback ring and mirror it
    // onto the swap chain. No-op unless capture redirected this frame.
    {
        WDX_CPU_ZONE("FrameCapture");
        if (!mirror)
            impl_->capture_.EndFrame(target);
    }
    if (uiAside)
        drawUiOver(target.color, impl_->gfx_->GetSwapChainFormat(target.swap));

    // A mirror's view is part of the frame it is rendered for.
    if (!mirror)
        ++frameCounter;
    if (impl_->blsPsoBuilder_) {
        const u64 builderBuildsAtFrameEnd = impl_->blsPsoBuilder_->Stats().runtimeCacheBuilds;
        const u64 delta = builderBuildsAtFrameEnd - builderBuildsAtFrameStart;
        if (delta > 0) {
            std::fprintf(stderr,
                         "[bls] frame %llu: %llu mid-frame PSO compile(s) "
                         "(every one is a synchronous driver stall — stutter source)\n",
                         (unsigned long long)frameCounter, (unsigned long long)delta);
        }
    }
}

void RenderPipeline::ReleaseProfileTonemap() {
    for (auto& tonemap : impl_->profileTonemaps_) {
        for (auto& [fmt, pso] : tonemap.psos)
            impl_->gfx_->Destroy(pso);
        if (!tonemap.fromCache) {
            impl_->gfx_->Destroy(tonemap.vs);
            impl_->gfx_->Destroy(tonemap.ps);
        }
        tonemap = {};
    }
}

gfx::PipelineHandle RenderPipeline::ProfileTonemapPso(gfx::Format dstFormat) {
    const core::TonemapRule rule = ActiveProfile().Tonemap();
#if WDX_ENABLE_M3
    const bool sc2 = rule == core::TonemapRule::Sc2;
#else
    const bool sc2 = false;
#endif
    if (!sc2 && rule != core::TonemapRule::D2r && rule != core::TonemapRule::D4 &&
        rule != core::TonemapRule::Ow && rule != core::TonemapRule::Linear)
        return gfx::PipelineHandle::Invalid;
    auto& tonemap = impl_->profileTonemaps_[static_cast<usize>(rule)];
    for (const auto& [fmt, cached] : tonemap.psos)
        if (fmt == dstFormat)
            return cached;
    if (tonemap.vs == gfx::ShaderHandle::Invalid) {
        using namespace whiteout::flakes::Shaders;
        auto mk = [&](gfx::ShaderStage stage, const u8* dxbc, usize dxbcN, const u8* spv, usize spvN,
                      const u8* wgsl, usize wgslN, const u8* mtl, usize mtlN) {
            switch (impl_->gfx_->GetApi()) {
            case gfx::GfxApi::Vulkan:
                return impl_->gfx_->CreateShader(stage, spv, spvN);
            case gfx::GfxApi::WebGPU:
                return impl_->gfx_->CreateShader(stage, wgsl, wgslN);
            case gfx::GfxApi::Metal:
                return impl_->gfx_->CreateShader(stage, mtl, mtlN);
            default:
                return impl_->gfx_->CreateShader(stage, dxbc, dxbcN);
            }
        };
#define WDX_TONEMAP_BLOB(name)                                                                     \
    k##name, sizeof(k##name), k##name##Spv, sizeof(k##name##Spv), k##name##Wgsl,                   \
        sizeof(k##name##Wgsl), k##name##Mtl, sizeof(k##name##Mtl)
        if (sc2) {
            tonemap.vs = mk(gfx::ShaderStage::Vertex, WDX_TONEMAP_BLOB(Sc2TonemapVS));
            tonemap.ps = mk(gfx::ShaderStage::Pixel, WDX_TONEMAP_BLOB(Sc2TonemapPS));
        } else if (rule == core::TonemapRule::Linear) {
            tonemap.vs = mk(gfx::ShaderStage::Vertex, WDX_TONEMAP_BLOB(Wc3PresentVS));
            tonemap.ps = mk(gfx::ShaderStage::Pixel, WDX_TONEMAP_BLOB(Wc3PresentPS));
        } else if (rule == core::TonemapRule::D4) {
            tonemap.vs = mk(gfx::ShaderStage::Vertex, WDX_TONEMAP_BLOB(D4TonemapVS));
            tonemap.ps = mk(gfx::ShaderStage::Pixel, WDX_TONEMAP_BLOB(D4TonemapPS));
        } else if (rule == core::TonemapRule::Ow) {
#if WDX_ENABLE_OVERWATCH
            if (const auto* ow = impl_->owShading_.get()) {
                tonemap.vs = ow->Shader(profiles::overwatch::kVsOwTonemap);
                tonemap.ps = ow->Shader(profiles::overwatch::kPsOwTonemap);
                tonemap.fromCache = true;
            }
#endif
        } else {
            tonemap.vs = mk(gfx::ShaderStage::Vertex, WDX_TONEMAP_BLOB(D2rTonemapVS));
            tonemap.ps = mk(gfx::ShaderStage::Pixel, WDX_TONEMAP_BLOB(D2rTonemapPS));
        }
#undef WDX_TONEMAP_BLOB
        if (impl_->profileTonemapCb_ == gfx::BufferHandle::Invalid)
            impl_->profileTonemapCb_ = impl_->gfx_->CreateBuffer({
                .size = 48,
                .usage = gfx::BufferUsage::Constant | gfx::BufferUsage::CpuWritable,
            });
    }
#if WDX_ENABLE_D4
    if (rule == core::TonemapRule::D4 && impl_->d4ClutOf_ != rs_.Loader().D4WeatherLightNow().grading) {
        impl_->gfx_->Destroy(impl_->d4Clut_);
        impl_->d4Clut_ = gfx::TextureHandle::Invalid;
        impl_->d4ClutOf_ = rs_.Loader().D4WeatherLightNow().grading;
    }
    if (rule == core::TonemapRule::D4 && impl_->d4Clut_ == gfx::TextureHandle::Invalid) {
        gfx::TextureDesc desc;
        desc.width = core::kD4ClutSize;
        desc.height = core::kD4ClutSize;
        desc.arraySize = core::kD4ClutSize;
        desc.format = gfx::Format::R16G16B16A16_FLOAT;
        desc.usage = gfx::TextureUsage::ShaderResource;
        const std::vector<u16>& table = impl_->d4ClutOf_ ? impl_->d4ClutOf_->clut : core::D4Clut();
        impl_->d4Clut_ = impl_->gfx_->CreateTexture(desc, table.data());
    }
#endif
    if (tonemap.vs == gfx::ShaderHandle::Invalid || tonemap.ps == gfx::ShaderHandle::Invalid ||
        impl_->profileTonemapCb_ == gfx::BufferHandle::Invalid ||
        (rule == core::TonemapRule::D4 && impl_->d4Clut_ == gfx::TextureHandle::Invalid))
        return gfx::PipelineHandle::Invalid;
    gfx::GraphicsPipelineDesc d;
    d.vs = tonemap.vs;
    d.ps = tonemap.ps;
    d.topology = gfx::PrimitiveTopology::TriangleList;
    d.blend.enable = false;
    d.depthStencil.depthTest = false;
    d.depthStencil.depthWrite = false;
    d.rasterizer.cull = gfx::CullMode::None;
    d.rasterizer.frontCCW = true;
    d.rtvFormat = dstFormat;
    d.dsvFormat = impl_->depthStencilFormat_;
    const gfx::PipelineHandle pso = impl_->gfx_->CreateGraphicsPipeline(d);
    if (pso != gfx::PipelineHandle::Invalid)
        tonemap.psos.emplace_back(dstFormat, pso);
    return pso;
}

gfx::Format RenderPipeline::DisplayFormat(const RenderTarget& target, gfx::TextureHandle dstColor) const {
    gfx::Format format =
        (target.swap != gfx::SwapChainHandle::Invalid)
            ? impl_->gfx_->GetSwapChainFormat(target.swap)
            : (target.colorFormat != gfx::Format::Unknown ? target.colorFormat
                                                         : kSdSceneFormat);
    if (target.swap != gfx::SwapChainHandle::Invalid && dstColor == target.colorLinear)
        format = StripSrgb(format);
    // A captured gamma frame goes to a UNORM target, not to the back buffer.
    if (const gfx::Format redirected = impl_->capture_.RedirectFormatOf(dstColor);
        redirected != gfx::Format::Unknown)
        format = redirected;
    return format;
}

void RenderPipeline::RunTonemapPass(const RenderTarget& target, gfx::TextureHandle dstColor,
                                    bool copyOnly, gfx::Format aside) {
    // Lazy-build the tonemap PSO against the destination view's real format.
    // Some backends only expose BGRA8 (Metal via MoltenVK, WebGPU/Dawn-D3D12),
    // others give RGBA8 — a single hardcoded rtvFormat at CreateShaders time
    // misses on the BGRA8 platforms and silently drops every present. An
    // offscreen target is likewise whatever the host asked for and not always
    // kSdSceneFormat: the PSO's RTV format has to be the view's, or the
    // linear->sRGB encode the tonemap leaves to the RTV never happens.
    const gfx::Format dstFormat = aside != gfx::Format::Unknown ? aside : DisplayFormat(target, dstColor);
#if WDX_ENABLE_D4
    // Route B's tone map (P14): the game's display map, or ours, in place of
    // d4_tonemap.slang.
    auto* d4 = impl_->d4Shading_.get();
    const auto* d4Programs = d4 ? d4->Game().LightPrograms().get() : nullptr;
    const bool d4RouteB = !copyOnly && d4Programs &&
                          (rs_.Settings().D4RouteB() || rs_.Settings().D4Module()) && d4->Game().CanLight() &&
                          ActiveProfile().Tonemap() == core::TonemapRule::D4 &&
                          d4->GameDisplay().Map(*d4Programs, target.hdrColor, target.width, target.height,
                                                D4Tone(FrameDisplayCurve().exposure, rs_.Loader().D4WeatherLightNow()),
                                                d4->Game().ModuleFrame() ? &d4->Game().Module() : nullptr);
#else
    constexpr bool d4RouteB = false;
#endif
    const gfx::PipelineHandle profilePso =
        copyOnly || d4RouteB ? gfx::PipelineHandle::Invalid : ProfileTonemapPso(dstFormat);
    if (!d4RouteB && profilePso == gfx::PipelineHandle::Invalid &&
        (!impl_->blsSpriteVs_ || !impl_->blsTonemapPs_ ||
         impl_->blsSpriteVs_->PermuteCount() == 0 ||
         impl_->blsTonemapPs_->PermuteCount() == 0))
        return;
    gfx::PipelineHandle pso = profilePso;
    auto& psoCache = copyOnly ? impl_->debugCopyPSOs_ : impl_->tonemapPSOs_;
    for (const auto& [fmt, cached] : psoCache) {
        if (pso == gfx::PipelineHandle::Invalid && fmt == dstFormat) {
            pso = cached;
            break;
        }
    }
    if (pso == gfx::PipelineHandle::Invalid && copyOnly) {
        if (impl_->debugCopyVs_ == gfx::ShaderHandle::Invalid) {
            using namespace whiteout::flakes::Shaders;
            switch (impl_->gfx_->GetApi()) {
            case gfx::GfxApi::Vulkan:
                impl_->debugCopyVs_ = impl_->gfx_->CreateShader(gfx::ShaderStage::Vertex,
                                                                kBlitVSSpv, sizeof(kBlitVSSpv));
                impl_->debugCopyPs_ = impl_->gfx_->CreateShader(gfx::ShaderStage::Pixel,
                                                                kBlitPSSpv, sizeof(kBlitPSSpv));
                break;
            case gfx::GfxApi::WebGPU:
                impl_->debugCopyVs_ = impl_->gfx_->CreateShader(gfx::ShaderStage::Vertex,
                                                                kBlitVSWgsl, sizeof(kBlitVSWgsl));
                impl_->debugCopyPs_ = impl_->gfx_->CreateShader(gfx::ShaderStage::Pixel,
                                                                kBlitPSWgsl, sizeof(kBlitPSWgsl));
                break;
            case gfx::GfxApi::Metal:
                impl_->debugCopyVs_ = impl_->gfx_->CreateShader(gfx::ShaderStage::Vertex,
                                                                kBlitVSMtl, sizeof(kBlitVSMtl));
                impl_->debugCopyPs_ = impl_->gfx_->CreateShader(gfx::ShaderStage::Pixel,
                                                                kBlitPSMtl, sizeof(kBlitPSMtl));
                break;
            default:
                impl_->debugCopyVs_ = impl_->gfx_->CreateShader(gfx::ShaderStage::Vertex, kBlitVS,
                                                                sizeof(kBlitVS));
                impl_->debugCopyPs_ = impl_->gfx_->CreateShader(gfx::ShaderStage::Pixel, kBlitPS,
                                                                sizeof(kBlitPS));
                break;
            }
        }
        gfx::GraphicsPipelineDesc cp;
        cp.vs = impl_->debugCopyVs_;
        cp.ps = impl_->debugCopyPs_;
        cp.topology = gfx::PrimitiveTopology::TriangleList;
        cp.blend.enable = false;
        cp.depthStencil.depthTest = false;
        cp.depthStencil.depthWrite = false;
        cp.rasterizer.cull = gfx::CullMode::None;
        cp.rasterizer.frontCCW = true;
        cp.rtvFormat = dstFormat;
        cp.dsvFormat = impl_->depthStencilFormat_;
        pso = impl_->gfx_->CreateGraphicsPipeline(cp);
        if (pso == gfx::PipelineHandle::Invalid)
            return;
        psoCache.emplace_back(dstFormat, pso);
    }
    if (pso == gfx::PipelineHandle::Invalid && !d4RouteB) {
        const gfx::InputElement spriteInput[] = {
            {"ATTR", 0, gfx::Format::R32G32B32_FLOAT, 0},
            {"ATTR", 3, gfx::Format::R32G32_FLOAT, 12},
        };
        gfx::GraphicsPipelineDesc tm;
        tm.vs = impl_->blsSpriteVs_->Handle(0);
        tm.ps = impl_->blsTonemapPs_->Handle(0);
        tm.inputLayout = spriteInput;
        tm.topology = gfx::PrimitiveTopology::TriangleList;
        tm.blend.enable = false;
        tm.depthStencil.depthTest = false;
        tm.depthStencil.depthWrite = false;
        tm.rasterizer.cull = gfx::CullMode::None;
        tm.rasterizer.frontCCW = true;
        tm.rtvFormat = dstFormat;
        tm.dsvFormat = impl_->depthStencilFormat_;
        pso = impl_->gfx_->CreateGraphicsPipeline(tm);
        if (pso == gfx::PipelineHandle::Invalid)
            return;
        psoCache.emplace_back(dstFormat, pso);
    }
    auto* cmd = impl_->gfx_->GetImmediateContext();

    const f32 clearLdr[4] = {0.0f, 0.0f, 0.0f, 1.0f};
    cmd->BeginRenderPass(dstColor, gfx::TextureHandle::Invalid, clearLdr, 1.0f, 0);
    cmd->SetViewport({0, 0, (f32)target.outputWidth, (f32)target.outputHeight, 0, 1});

    if (impl_->tonemapPsCb_ != gfx::BufferHandle::Invalid) {
        if (void* mapped = impl_->gfx_->MapBuffer(impl_->tonemapPsCb_)) {
            f32 cb[4] = {FrameDisplayCurve().exposure, 0.0f, 0.0f, 0.0f};
            std::memcpy(mapped, cb, sizeof(cb));
            impl_->gfx_->UnmapBuffer(impl_->tonemapPsCb_);
        }
    }

    if (!d4RouteB)
        cmd->BindPipeline(pso);
    if (d4RouteB) {
#if WDX_ENABLE_D4
        d4->GameDisplay().Present(dstFormat, StripSrgb(dstFormat) != dstFormat,
                                  impl_->frameD4Temporal_.on ? profiles::diablo4::D4GameDisplay::kSharpen : 0.0f);
#endif
    } else if (profilePso != gfx::PipelineHandle::Invalid) {
        const core::DisplayCurve curve = FrameDisplayCurve();
        const bool d4 = curve.kind == core::DisplayCurve::Kind::D4;
        gfx::TextureHandle map = d4 ? impl_->d4Clut_ : gfx::TextureHandle::Invalid;
        if (curve.sc2Grade) {
            auto& grade = impl_->Sc2GradeFor(curve.sc2Grade->grade);
            if (grade.texture == gfx::TextureHandle::Invalid) {
                gfx::TextureDesc desc;
                desc.width = core::kSc2GradeSize;
                desc.height = core::kSc2GradeSize;
                desc.arraySize = core::kSc2GradeSize;
                desc.format = gfx::Format::R8G8B8A8_UNORM;
                desc.usage = gfx::TextureUsage::ShaderResource;
                grade.texture = impl_->gfx_->CreateTexture(desc, grade.table->texels.data());
            }
            map = grade.texture;
        }
        if (void* mapped = impl_->gfx_->MapBuffer(impl_->profileTonemapCb_)) {
            // sc2_tonemap.slang's, d2r_tonemap.slang's and d4_tonemap.slang's
            // block: the D2R program reads the exposure and the sRGB flag
            // alone, the D4 one its white level and bloom-preserve colour too.
            // The contrast is StarCraft II's.
            const f32 encodes = StripSrgb(dstFormat) != dstFormat ? 1.0f : 0.0f;
            const core::FilmicCurve& f = curve.filmic;
            const f32 filmic[12] = {curve.exposure, f.white, encodes, f.power, f.a, f.b, f.c, f.d, f.e, f.f};
            const f32 cb[8] = {curve.exposure,
                               d4 ? curve.d4WhiteLevel : curve.sc2WhitePoint,
                               d4 ? core::kD4BloomPreserve : static_cast<f32>(curve.sc2Operator),
                               curve.sc2SceneLinear ? 1.0f : 0.0f,
                               encodes,
                               curve.sc2Contrast,
                               0.0f,
                               0.0f};
            // The game's `ssaa` samples a quarter of an output pixel off its
            // middle: at 200 % the four scene pixels it stands for.
            const bool larger = target.width != target.outputWidth || target.height != target.outputHeight;
            const f32 linear[4] = {curve.exposure, encodes,
                                   larger ? 0.25f / static_cast<f32>(target.outputWidth) : 0.0f,
                                   larger ? 0.25f / static_cast<f32>(target.outputHeight) : 0.0f};
            if (curve.kind == core::DisplayCurve::Kind::Ow)
                std::memcpy(mapped, filmic, sizeof(filmic));
            else if (curve.kind == core::DisplayCurve::Kind::Linear)
                std::memcpy(mapped, linear, sizeof(linear));
            else
                std::memcpy(mapped, cb, sizeof(cb));
            impl_->gfx_->UnmapBuffer(impl_->profileTonemapCb_);
        }
        cmd->BindConstantBuffer(gfx::ShaderStage::Pixel, 0, impl_->profileTonemapCb_);
        if (map != gfx::TextureHandle::Invalid)
            cmd->BindShaderResource(gfx::ShaderStage::Pixel, 1, map);
        cmd->BindShaderResource(gfx::ShaderStage::Pixel, 0, target.hdrColor);
        cmd->BindSampler(gfx::ShaderStage::Pixel, 0, impl_->tonemapSampler_);
        cmd->Draw(3, 0);
    } else if (copyOnly) {
        // Full-screen triangle from the vertex id; no buffer, no exposure.
        cmd->BindShaderResource(gfx::ShaderStage::Pixel, 0, target.hdrColor);
        cmd->BindSampler(gfx::ShaderStage::Pixel, 0, impl_->tonemapSampler_);
        cmd->Draw(3, 0);
    } else {
        cmd->BindVertexBuffer(0, impl_->tonemapVB_, sizeof(f32) * 5);
        cmd->BindShaderResource(gfx::ShaderStage::Pixel, 0, target.hdrColor);
        cmd->BindSampler(gfx::ShaderStage::Pixel, 0, impl_->tonemapSampler_);
        cmd->BindConstantBuffer(gfx::ShaderStage::Pixel, bls::kPostPassCbSlot,
                                impl_->tonemapPsCb_);
        cmd->Draw(3, 0);
    }

    // Submit ImGui inside the same render pass so we don't have to open a
    // second pass with loadOp=Load. The RTV is the swap chain backbuffer
    // (sRGB), which the imgui PSO was built against. No-op if the host
    // hasn't created an ImGui context or there are no draw lists this
    // frame. Compiled out when WDX_ENABLE_IMGUI=0. Not over a picture set
    // aside: the pass that reads it would smooth the UI with it.
#if WDX_ENABLE_IMGUI
    if (auto* im = impl_->frameDrawImGui_ && aside == gfx::Format::Unknown ? rs_.ImGui() : nullptr) {
        // Sync ImGui's PSO format with whatever the swapchain landed on.
        // No-op when the format hasn't changed; rebuilds the PSO when it
        // has (Metal-backed swapchains return BGRA8 even when the rest of
        // the engine targets RGBA8).
        im->SetRtvFormat(dstFormat);
        WDX_GPU_ZONE(cmd, "ImGui");
        im->Render(*cmd, target.outputWidth, target.outputHeight);
    }
#endif
    cmd->EndRenderPass();
}

bool RenderPipeline::ReadbackTarget(RenderTargetId id, std::vector<u8>& outRgba, i32& width,
                                    i32& height) {
    auto it = impl_->targets_.find(id);
    if (it == impl_->targets_.end() || !impl_->gfx_)
        return false;
    auto& t = it->second;
    width = t.outputWidth;
    height = t.outputHeight;
    return impl_->gfx_->ReadbackTexture(t.color, width, height, outRgba);
}

gfx::TextureHandle RenderPipeline::GetTargetColorTexture(RenderTargetId id) const {
    auto it = impl_->targets_.find(id);
    return it != impl_->targets_.end() ? it->second.color : gfx::TextureHandle::Invalid;
}

void RenderPipeline::Present(RenderTargetId targetId) {
    auto it = impl_->targets_.find(targetId);
    if (it == impl_->targets_.end() || !impl_->gfx_)
        return;
    rs_.Debug().EndFrame();
    if (it->second.swap != gfx::SwapChainHandle::Invalid) {
        impl_->gfx_->Present(it->second.swap);
    } else {
        // Headless target: no swap chain to present, but on deferred-submit
        // backends the frame's recorded commands still need flushing to the
        // queue (Present is what submits them). Without this an off-screen
        // viewport's work never executes and a capture readback sees nothing.
        impl_->gfx_->SubmitFrame();
    }
}

bool RenderPipeline::IsShown(RenderTargetId targetId) const {
    const auto it = impl_->targets_.find(targetId);
    return it == impl_->targets_.end() || !impl_->gfx_ || it->second.swap == gfx::SwapChainHandle::Invalid ||
           impl_->gfx_->IsShown(it->second.swap);
}

// ---- Frame capture ---------------------------------------------------------
// Thin forwarders — the implementation lives in FrameCapture (frame_capture.h).

void RenderPipeline::EnableFrameCapture(bool enable) {
    impl_->capture_.SetEnabled(enable);
}

void RenderPipeline::SetCaptureUiAside(bool aside) {
    impl_->captureUiAside_ = aside;
}

bool RenderPipeline::IsFrameCaptureEnabled() const {
    return impl_->capture_.IsEnabled();
}

i32 RenderPipeline::FrameCaptureRingSize() const {
    return impl_->capture_.RingSize();
}

i32 RenderPipeline::LastCapturedSlot() const {
    return impl_->capture_.LastSlot();
}

bool RenderPipeline::DownloadCaptureSlot(i32 slot, std::vector<u8>& outRgba, i32& width,
                                         i32& height) {
    return impl_->capture_.DownloadSlot(slot, outRgba, width, height);
}


// The shading models are long-lived: the registry is what P8/P9/P10 register
// their own ids into, and a model that rebuilt itself per frame would have
// nowhere to keep a PSO cache. Built on first use because they capture
// RenderService, which is fully wired only after InitDevice.
shading::IShadingModel& RenderPipeline::ActiveShadingModel() {
    if (!impl_->wc3SdShading_) {
        impl_->wc3SdShading_ = std::make_unique<profiles::wc3::Wc3SdShading>(rs_);
        impl_->wc3HdShading_ = std::make_unique<profiles::wc3::Wc3HdShading>(rs_);
        // Registered but never *active*: it is a target for individual
        // surfaces (P9/P10's untextured M2/M3, and the debug toggle below),
        // not a mode. `ActiveShadingModel` answers "which model classifies and
        // collects", which is still a WC3 question.
        impl_->unlitShading_ = std::make_unique<shading::UnlitShading>(rs_);
        impl_->shadingModels_.Register(impl_->wc3SdShading_.get());
        impl_->shadingModels_.Register(impl_->wc3HdShading_.get());
        impl_->shadingModels_.Register(impl_->unlitShading_.get());
#if WDX_ENABLE_M2
        // Same deal: named per surface by an `.m2` actor, never the active
        // model — classification and collection stay a WC3 question.
        impl_->m2Shading_ = std::make_unique<profiles::wow::M2CombinerShading>(rs_);
        impl_->shadingModels_.Register(impl_->m2Shading_.get());
        impl_->wmoShading_ = std::make_unique<profiles::wow::WmoShading>(rs_);
        impl_->shadingModels_.Register(impl_->wmoShading_.get());
#endif
#if WDX_ENABLE_M3
        // And the `.m3` twin.
        impl_->m3Shading_ = std::make_unique<profiles::sc2_heroes::M3StandardShading>(rs_);
        impl_->shadingModels_.Register(impl_->m3Shading_.get());
#endif
#if WDX_ENABLE_D3
        // And Diablo III's. Same rule: named per surface by a D3 actor, never
        // the active model.
        impl_->d3Shading_ = std::make_unique<profiles::diablo3::D3StandardShading>(rs_);
        impl_->shadingModels_.Register(impl_->d3Shading_.get());
        impl_->d3Particles_ = std::make_unique<profiles::diablo3::D3ParticleShading>(rs_);
        impl_->d3Projected_ = std::make_unique<profiles::diablo3::D3ProjectedLayer>(rs_);
#endif
#if WDX_ENABLE_D2R
        impl_->d2rShading_ = std::make_unique<profiles::diablo2r::D2rStandardShading>(rs_);
        impl_->shadingModels_.Register(impl_->d2rShading_.get());
        impl_->d2rAntialiasing_ = std::make_unique<profiles::diablo2r::D2rAntialiasing>(rs_);
#endif
#if WDX_ENABLE_OVERWATCH
        impl_->owShading_ = std::make_unique<profiles::overwatch::OwStandardShading>(rs_);
        impl_->shadingModels_.Register(impl_->owShading_.get());
#endif
#if WDX_ENABLE_D4
        impl_->d4Shading_ = std::make_unique<profiles::diablo4::D4StandardShading>(rs_);
        impl_->shadingModels_.Register(impl_->d4Shading_.get());
        impl_->d4Particles_ = std::make_unique<profiles::diablo4::D4ParticleShading>(rs_);
        impl_->d4Antialiasing_ = std::make_unique<profiles::diablo4::D4Antialiasing>([this] { return Gfx(); });
#endif
    }
    // This is RenderMode's whole remaining job: choosing between the two WC3
    // shading models. It is a legitimate use of the mode — SD and HD are two
    // WC3 frames and the host picks one — and it is the only per-frame decision
    // left that reads the mode rather than the profile.
    //
    // Note "active" means "which model classifies and collects", still a WC3
    // question. Individual surfaces name their own model via
    // Actor::shadingModel, which is how an M2 or M3 actor draws through
    // UnlitShading in the same frame. Making the *default* per-surface too is
    // the mixed-shading work, and it needs SceneHdrInSd because SD and HD
    // disagree on scene format and linearity — see MULTI_FORMAT_DESIGN §3(E).
    return (impl_->frameRenderMode_ == RenderMode::HD)
               ? *impl_->wc3HdShading_
               : *impl_->wc3SdShading_;
}

core::VertexLayoutCache& RenderPipeline::VertexLayouts() {
    return impl_->vertexLayouts_;
}

core::IRenderProfile& RenderPipeline::ActiveProfile() {
    return ProfileForMode(impl_->frameRenderMode_);
}

core::IRenderProfile& RenderPipeline::LoadTimeProfile() {
    // The active scene is the loading scene during a load (SpawnUnit and the
    // thumbnail pool both activate before spawning), so its effective mode is
    // the right answer here — the frame latch would be stale mid-load.
    return ProfileForMode(rs_.EffectiveRenderMode());
}

core::IRenderProfile& RenderPipeline::ProfileForMode(RenderMode mode) {
    if (!impl_->wc3SdProfile_) {
        // Force the shading models into existence first — a profile lists the
        // models it can dispatch to, and an empty list would be a lie.
        (void)ActiveShadingModel();
        // SD's SceneHdrInSd is per scene now (a pinned-HDR thumbnail cell and
        // a gamma document share this profile object within one frame), so
        // the profile asks the service for the ACTIVE scene's effective flag.
        auto sd = std::make_unique<profiles::wc3::Wc3SdProfile>(
            rs_.Settings(), [this] { return rs_.EffectiveSceneHdrInSd(); });
        auto hd = std::make_unique<profiles::wc3::Wc3HdProfile>(
            rs_.Settings(), [this]() -> const profiles::wc3::Wc3PostConfig& { return rs_.Wc3Post(); });
        const std::vector<shading::IShadingModel*> models{impl_->wc3SdShading_.get(),
                                                          impl_->wc3HdShading_.get()};
        sd->SetShadingModels(models);
        hd->SetShadingModels(models);
        // Shadows gate on the service, not on RenderSettings, so the profile
        // is handed the predicate rather than reaching for it.
        auto shadowsOn = [this] {
            auto* svc = rs_.GetShadowService();
            return svc && svc->IsEnabled();
        };
        hd->SetPassPredicate(core::PassSlot::ShadowMap, shadowsOn);
        hd->SetPassPredicate(core::PassSlot::Gtao,
                             [this] { return rs_.GetGtaoService() != nullptr; });
        hd->SetPassPredicate(core::PassSlot::Dof,
                             [this] { return rs_.GetDofService() != nullptr; });
        hd->SetPassPredicate(core::PassSlot::Bloom,
                             [this] { return rs_.GetPostProcessService() != nullptr; });
        hd->SetPassPredicate(core::PassSlot::Distortion, [this] {
            const auto* d = rs_.GetDistortionService();
            return d != nullptr && d->HasWc3Program() && rs_.Settings().D3DistortionEnabled();
        });

        for (const core::IRenderProfile* p :
             {static_cast<const core::IRenderProfile*>(sd.get()),
              static_cast<const core::IRenderProfile*>(hd.get())}) {
            const auto v = core::ValidateProfile(*p);
            if (!v.ok)
                std::fprintf(stderr, "[profile] invalid render profile: %s\n", v.error.c_str());
        }
        impl_->wc3SdProfile_ = std::move(sd);
        impl_->wc3HdProfile_ = std::move(hd);
#if WDX_ENABLE_M2
        auto wow = std::make_unique<profiles::wow::WowProfile>(rs_.Settings());
        wow->SetShadingModels(
            {impl_->m2Shading_.get(), impl_->wmoShading_.get(), impl_->unlitShading_.get()});
        // Refraction gates on the service the same way GTAO/DoF/Bloom do. The
        // second half of the gate — "and some loaded model actually carries a
        // refraction emitter" — is inside runRefractionPass, because it depends
        // on the scene rather than on the frame's shape.
        wow->SetPassPredicate(core::PassSlot::Refraction,
                              [this] { return rs_.GetRefractionService() != nullptr; });
        const auto vwow = core::ValidateProfile(*wow);
        if (!vwow.ok)
            std::fprintf(stderr, "[profile] invalid WoW render profile: %s\n",
                         vwow.error.c_str());
        impl_->wowProfile_ = std::move(wow);
#endif
#if WDX_ENABLE_M3
        auto sc2 = std::make_unique<profiles::sc2_heroes::Sc2HeroesProfile>(rs_.Settings());
        sc2->SetShadingModels({impl_->m3Shading_.get(), impl_->unlitShading_.get()});
        // The bloom and the shadows are the games' own, so their settings are
        // too.
        sc2->SetPassPredicate(core::PassSlot::Bloom, [this] {
            return rs_.GetPostProcessService() != nullptr && rs_.Settings().Sc2BloomEnabled();
        });
        // The prepass and the mask run whenever the mask can: its halves
        // are 1 when their source is off. The AO's toggle lives in its pass.
        auto sc2Mask = [this] {
            return impl_->sc2ScreenMask_ != nullptr && impl_->m3Shading_ != nullptr;
        };
        sc2->SetPassPredicate(core::PassSlot::Normals, sc2Mask);
        sc2->SetPassPredicate(core::PassSlot::ShadowMask, sc2Mask);
        sc2->SetPassPredicate(core::PassSlot::Gtao, [this] { return impl_->sc2Ssao_ != nullptr; });
        sc2->SetPassPredicate(core::PassSlot::Dof, [this] {
            return impl_->sc2Dof_ != nullptr && FrameCamera().Focus().kind != CameraFocus::Kind::None;
        });
        sc2->SetPassPredicate(core::PassSlot::Distortion, [this] {
            return rs_.GetDistortionService() != nullptr && rs_.Settings().D3DistortionEnabled();
        });
        sc2->SetPassPredicate(core::PassSlot::ShadowMap, [this] {
            return impl_->sc2ScreenMask_ != nullptr && rs_.Settings().Sc2Shadows();
        });
        const auto vsc2 = core::ValidateProfile(*sc2);
        if (!vsc2.ok)
            std::fprintf(stderr, "[profile] invalid SC2/Heroes render profile: %s\n",
                         vsc2.error.c_str());
        impl_->sc2HeroesProfile_ = std::move(sc2);
#endif
#if WDX_ENABLE_D3
        auto d3 = std::make_unique<profiles::diablo3::Diablo3Profile>(rs_.Settings());
        d3->SetShadingModels({impl_->d3Shading_.get(), impl_->unlitShading_.get()});
        d3->SetPassPredicate(core::PassSlot::Distortion, [this] {
            return rs_.GetDistortionService() != nullptr && rs_.Settings().D3DistortionEnabled();
        });
        d3->SetPassPredicate(core::PassSlot::Bloom, [this] {
            return rs_.GetPostProcessService() != nullptr && rs_.Settings().D3BloomEnabled();
        });
        const auto vd3 = core::ValidateProfile(*d3);
        if (!vd3.ok)
            std::fprintf(stderr, "[profile] invalid Diablo III render profile: %s\n",
                         vd3.error.c_str());
        impl_->d3Profile_ = std::move(d3);
#endif
#if WDX_ENABLE_D2R
        auto d2r = std::make_unique<profiles::diablo2r::Diablo2rProfile>(rs_.Settings());
        d2r->SetShadingModels({impl_->d2rShading_.get(), impl_->unlitShading_.get()});
        // HD's gates: each pass runs when its service exists.
        d2r->SetPassPredicate(core::PassSlot::Gtao,
                              [this] { return rs_.GetGtaoService() != nullptr; });
        d2r->SetPassPredicate(core::PassSlot::Bloom,
                              [this] { return rs_.GetPostProcessService() != nullptr; });
        // The viewer's shadow switch, as Warcraft III's maps take it.
        d2r->SetPassPredicate(core::PassSlot::ShadowMap, [this] {
            auto* svc = rs_.GetShadowService();
            return impl_->d2rShading_ != nullptr && svc && svc->IsEnabled();
        });
        const auto vd2r = core::ValidateProfile(*d2r);
        if (!vd2r.ok)
            std::fprintf(stderr, "[profile] invalid Diablo II Resurrected render profile: %s\n",
                         vd2r.error.c_str());
        impl_->d2rProfile_ = std::move(d2r);
#endif
#if WDX_ENABLE_OVERWATCH
        auto ow = std::make_unique<profiles::overwatch::OverwatchProfile>(rs_.Settings());
        ow->SetShadingModels({impl_->owShading_.get(), impl_->unlitShading_.get()});
        // HD's gates: each pass runs when its service exists.
        ow->SetPassPredicate(core::PassSlot::Gtao, [this] { return rs_.GetGtaoService() != nullptr; });
        ow->SetPassPredicate(core::PassSlot::Bloom, [this] { return rs_.GetPostProcessService() != nullptr; });
        ow->SetPassPredicate(core::PassSlot::ShadowMap, [this] {
            auto* svc = rs_.GetShadowService();
            return impl_->owShading_ != nullptr && svc && svc->IsEnabled();
        });
        const auto vow = core::ValidateProfile(*ow);
        if (!vow.ok)
            std::fprintf(stderr, "[profile] invalid Overwatch render profile: %s\n", vow.error.c_str());
        impl_->owProfile_ = std::move(ow);
#endif
#if WDX_ENABLE_D4
        auto d4 = std::make_unique<profiles::diablo4::Diablo4Profile>(rs_.Settings());
        d4->SetShadingModels({impl_->d4Shading_.get(), impl_->unlitShading_.get()});
        // HD's gates: each pass runs when its service exists.
        d4->SetPassPredicate(core::PassSlot::Gtao, [this] { return rs_.GetGtaoService() != nullptr; });
        d4->SetPassPredicate(core::PassSlot::Bloom,
                             [this] { return rs_.GetPostProcessService() != nullptr; });
        d4->SetPassPredicate(core::PassSlot::ShadowMap, [this] {
            auto* svc = rs_.GetShadowService();
            return impl_->d4Shading_ != nullptr && svc && svc->IsEnabled();
        });
        const auto vd4 = core::ValidateProfile(*d4);
        if (!vd4.ok)
            std::fprintf(stderr, "[profile] invalid Diablo IV render profile: %s\n", vd4.error.c_str());
        impl_->d4Profile_ = std::move(d4);
#endif
    }
#if WDX_ENABLE_M2
    // The scene's product selects the frame. This is what SceneView::SetProduct
    // and StorageBrowser::Product (P6) were for — until now nothing consumed
    // the detection, so a wrong answer had no consequence and no test.
    if (impl_->wowProfile_ && rs_.Scene().Product() == ProductId::Wow)
        return *impl_->wowProfile_;
#endif
#if WDX_ENABLE_M3
    if (impl_->sc2HeroesProfile_ && rs_.Scene().Product() == ProductId::Sc2)
        return *impl_->sc2HeroesProfile_;
#endif
#if WDX_ENABLE_D3
    if (impl_->d3Profile_ && rs_.Scene().Product() == ProductId::D3)
        return *impl_->d3Profile_;
#endif
#if WDX_ENABLE_D2R
    if (impl_->d2rProfile_ && rs_.Scene().Product() == ProductId::D2r)
        return *impl_->d2rProfile_;
#endif
#if WDX_ENABLE_OVERWATCH
    if (impl_->owProfile_ && rs_.Scene().Product() == ProductId::Overwatch)
        return *impl_->owProfile_;
#endif
#if WDX_ENABLE_D4
    if (impl_->d4Profile_ && rs_.Scene().Product() == ProductId::D4)
        return *impl_->d4Profile_;
#endif
    return (mode == RenderMode::HD) ? *impl_->wc3HdProfile_ : *impl_->wc3SdProfile_;
}

// Collect + classify + sort, then hand the bucket to SurfacePass, which opens
// each naming model's pass and dispatches. Replaces BlsGeosetPass::RunLists.
void RenderPipeline::RenderGeosets(GeosetBucket bucket) {
    shading::IShadingModel& active = ActiveShadingModel();
    if (!active.IsAvailable() || rs_.Scene().Actors().All().empty())
        return;

    const Vector3f camPos = rs_.Pipeline().FrameCamera().GetSource();
    render_detail::M2SortCamera m2Camera;
    auto collected = render_detail::BuildDrawLists(
        rs_.Scene().Actors().All(), ComputeSelectedLod(), camPos, active,
        rs_.Settings().DebugUnlitOddGeosets(), &impl_->shadingModels_,
        M2SortCameraFor(ActiveProfile(), FrameCamera(), m2Camera), render_detail::DrawCull::View);
    if (ActiveProfile().DrawSort() == core::DrawSortRule::D3)
        render_detail::SortD3(collected, camPos);
#if WDX_ENABLE_D3
    // Phase 15 is RenderTransparentScene's, into the layer (or nowhere).
    if (impl_->frameD3Phase15_ != Impl::D3Phase15::Direct) {
        const i32 rank = render_detail::D3PhaseRank(15);
        for (auto* list : {&collected.lists.opaque, &collected.lists.transparent})
            list->erase(std::remove_if(list->begin(), list->end(),
                                       [&](const render_detail::DrawItem& it) {
                                           return render_detail::D3RankOfPlane(
                                                      it.key.priorityPlane) == rank;
                                       }),
                        list->end());
    }
#endif
    if (collected.lists.opaque.empty() && collected.lists.transparent.empty())
        return;

    core::PassContext ctx;
    ctx.viewportWidth = Width();
    ctx.viewportHeight = Height();
    ctx.cameraPos = camPos;
    // The WC3 models get view/projection through their own bls::FrameInputs,
    // so these sat at identity until a model without that machinery needed
    // them. Filling them here rather than in UnlitShading keeps the camera a
    // property of the pass, which is what PassContext is for.
    ctx.view = FrameCamera().GetViewMatrix();
    ctx.projection = FrameCamera().ProjectionRH(
        Height() > 0 ? static_cast<f32>(Width()) / static_cast<f32>(Height()) : 1.0f);
    ctx.profile = &ActiveProfile();
    ctx.debug = impl_->frameDebug_;
    ctx.debugTarget = impl_->frameDebugTarget_;
    ctx.depthCopy = impl_->frameDepthCopy_;
    ctx.softDepth = impl_->frameSoftDepth_;
    ctx.normals = impl_->frameNormals_;
    ctx.lightBuffer = impl_->frameLightBuffer_;
    ctx.shadowMask = impl_->frameShadowMask_;
    SetShadowInputs(ctx);

    auto& traceCtx = debug::DrawTraceRecorder::Instance().Context();
    shading::SurfacePass pass(impl_->shadingModels_);

    if (bucket != GeosetBucket::Transparent) {
        ctx.pass = core::PassSlot::OpaqueColor;
        traceCtx = {};
        traceCtx.pass = debug::TracePassSlot::OpaqueColor;
        for (u32 i = 0; i < collected.lists.opaque.size(); ++i) {
            traceCtx.sortOrder = (i32)i;
            pass.Submit(collected.lists.opaque[i], ctx, collected);
        }
        pass.Finish(ctx);
    }
    if (bucket != GeosetBucket::Opaque) {
        ctx.pass = core::PassSlot::TransparentScene;
        for (u32 i = 0; i < collected.lists.transparent.size(); ++i) {
            const auto& item = collected.lists.transparent[i];
            traceCtx = {.pass = debug::TracePassSlot::TransparentScene,
                        .producer = debug::TraceProducer::Geoset,
                        .sortOrder = (i32)i,
                        .sqDist = item.sqDist,
                        .priorityPlane = item.priorityPlane,
                        .underWater = static_cast<u8>(item.underWater),
                        .depthFill = static_cast<u8>(item.depthFill)};
            pass.Submit(item, ctx, collected);
        }
        pass.Finish(ctx);
    }
    traceCtx = {};
}

void RenderPipeline::RenderFacePass(const mesh_overlay::OverlayTarget& target) {
    shading::IShadingModel& active = ActiveShadingModel();
    if (!active.IsAvailable() || rs_.Scene().Actors().All().empty())
        return;

    const Vector3f camPos = FrameCamera().GetSource();
    render_detail::M2SortCamera m2Camera;
    auto collected = render_detail::BuildDrawLists(
        rs_.Scene().Actors().All(), ComputeSelectedLod(), camPos, active,
        rs_.Settings().DebugUnlitOddGeosets(), &impl_->shadingModels_,
        M2SortCameraFor(ActiveProfile(), FrameCamera(), m2Camera), render_detail::DrawCull::View);

    core::PassContext ctx;
    ctx.viewportWidth = Width();
    ctx.viewportHeight = Height();
    ctx.cameraPos = camPos;
    ctx.view = FrameCamera().GetViewMatrix();
    ctx.projection = FrameCamera().ProjectionRH(
        Height() > 0 ? static_cast<f32>(Width()) / static_cast<f32>(Height()) : 1.0f);
    ctx.profile = &ActiveProfile();
    ctx.debug = impl_->frameDebug_;
    ctx.debugTarget = impl_->frameDebugTarget_;
    SetShadowInputs(ctx);

    // Each surface in the pass that draws it, as the scene does. A model draws
    // nothing of its own here and binds no PSO, so only the overlay's, built
    // for @p target, meet this pass.
    using FacePass = mesh_overlay::MeshOverlayRenderer::FacePass;
    auto& overlay = MeshOverlay();
    shading::SurfacePass pass(impl_->shadingModels_);
    for (const FacePass walk : {FacePass::Depth, FacePass::Colour}) {
        overlay.BeginFacePass(walk, target);
        ctx.pass = core::PassSlot::OpaqueColor;
        for (const auto& item : collected.lists.opaque)
            pass.Submit(item, ctx, collected);
        pass.Finish(ctx);
        ctx.pass = core::PassSlot::TransparentScene;
        for (const auto& item : collected.lists.transparent)
            pass.Submit(item, ctx, collected);
        pass.Finish(ctx);
    }
    overlay.EndFacePass();
}

void RenderPipeline::RenderPrepass() {
    shading::IShadingModel& active = ActiveShadingModel();
    if (!active.IsAvailable() || rs_.Scene().Actors().All().empty())
        return;

    const Vector3f camPos = FrameCamera().GetSource();
    render_detail::M2SortCamera m2Camera;
    auto collected = render_detail::BuildDrawLists(
        rs_.Scene().Actors().All(), ComputeSelectedLod(), camPos, active,
        rs_.Settings().DebugUnlitOddGeosets(), &impl_->shadingModels_,
        M2SortCameraFor(ActiveProfile(), FrameCamera(), m2Camera), render_detail::DrawCull::View);

    core::PassContext ctx;
    ctx.pass = core::PassSlot::Normals;
    ctx.viewportWidth = Width();
    ctx.viewportHeight = Height();
    ctx.cameraPos = camPos;
    ctx.view = FrameCamera().GetViewMatrix();
    ctx.projection = FrameCamera().ProjectionRH(
        Height() > 0 ? static_cast<f32>(Width()) / static_cast<f32>(Height()) : 1.0f);
    ctx.profile = &ActiveProfile();

    // The `.m2` and `.wmo` surfaces: 12.1's prepass is its models', its world
    // objects' and its terrain's, and each shading model keeps the ones its
    // prepass draws.
    shading::SurfacePass pass(impl_->shadingModels_);
    for (const auto& item : collected.lists.opaque) {
        if (item.key.model == core::ShadingModelId::M2Combiners ||
            item.key.model == core::ShadingModelId::WmoUber)
            pass.Submit(item, ctx, collected);
    }
    pass.Finish(ctx);
}

void RenderPipeline::RenderSc2Mirrors(const Viewport& vp, i32 width, i32 height) {
#if WDX_ENABLE_M3
    auto* m3 = impl_->m3Shading_.get();
    if (!m3 || width <= 0 || height <= 0)
        return;
    // The scene the viewport draws, whose actors ask for mirrors; RenderViewport
    // makes it active again for each view.
    rs_.SetActiveScene(vp.scene);
    // The game renders one per reflective draw; a few cover every shipped scene.
    constexpr usize kMaxMirrors = 4;
    std::vector<profiles::sc2_heroes::M3StandardShading::Mirror> mirrors = m3->CollectMirrors(kMaxMirrors);
    if (mirrors.empty()) {
        m3->SetMirrors({});
        return;
    }
    const Camera camera = vp.camera ? *vp.camera : rs_.Scene().Camera();
    const f32 aspect = static_cast<f32>(width) / static_cast<f32>(height);
    const f32 worldScale = LoadTimeProfile().WorldScale();
    constexpr i32 kSize = static_cast<i32>(renderer::sc2::kSc2MirrorSize);
    // Draws on one plane with one blur see the same image: one render serves them.
    const auto same = [](const profiles::sc2_heroes::M3StandardShading::Mirror& a,
                         const profiles::sc2_heroes::M3StandardShading::Mirror& b) {
        const auto near = [](f32 x, f32 y) { return std::abs(x - y) <= 1e-4f * std::max(1.0f, std::abs(x)); };
        return near(a.plane.normal.x, b.plane.normal.x) && near(a.plane.normal.y, b.plane.normal.y) &&
               near(a.plane.normal.z, b.plane.normal.z) && near(a.plane.d, b.plane.d) &&
               a.blurAngle == b.blurAngle && a.blurDistance == b.blurDistance;
    };
    usize rendered = 0;
    for (usize i = 0; i < mirrors.size(); ++i) {
        const auto twin = std::find_if(mirrors.begin(), mirrors.begin() + static_cast<std::ptrdiff_t>(i),
                                       [&](const auto& m) { return same(m, mirrors[i]); });
        if (twin != mirrors.begin() + static_cast<std::ptrdiff_t>(i)) {
            mirrors[i].image = twin->image;
            mirrors[i].blurred = twin->blurred;
            continue;
        }
        const usize slot = rendered++;
        if (slot == impl_->sc2MirrorTargets_.size())
            impl_->sc2MirrorTargets_.push_back(CreateOffscreenTarget(kSize, kSize, kSdSceneFormat));
        const RenderTargetId id = impl_->sc2MirrorTargets_[slot];
        // The whole screen squeezed into the square, at the screen's aspect,
        // so a point on the plane lands at the same UV in both.
        Camera seen = camera;
        seen.SetMirror(renderer::sc2::BuildSc2Mirror(camera, aspect, mirrors[i].plane, 0.001f * worldScale));
        Viewport mirrorVp;
        mirrorVp.scene = vp.scene;
        mirrorVp.target = id;
        mirrorVp.camera = &seen;
        mirrorVp.drawImGui = false;
        impl_->mirrorPass_ = true;
        m3->SetMirrorPass(true, camera.GetSource(), camera.GetTarget());
        RenderViewport(mirrorVp);
        m3->SetMirrorPass(false);
        impl_->mirrorPass_ = false;
        const auto it = impl_->targets_.find(id);
        if (it == impl_->targets_.end())
            continue;
        mirrors[i].image = it->second.hdrColor;
        if (mirrors[i].blurAngle != 0.0f)
            m3->BlurMirror(impl_->gfx_->GetImmediateContext(), mirrors[i], slot, it->second.linearDepth,
                           static_cast<u32>(kSize), static_cast<u32>(kSize), static_cast<u32>(height),
                           seen.ViewLH(), seen.ProjectionLH(aspect));
    }
    m3->SetMirrors(std::move(mirrors));
#else
    (void)vp;
    (void)width;
    (void)height;
#endif
}

void RenderPipeline::RenderSc2Prepass() {
#if WDX_ENABLE_M3
    shading::IShadingModel& active = ActiveShadingModel();
    if (!active.IsAvailable() || rs_.Scene().Actors().All().empty())
        return;
    const Vector3f camPos = FrameCamera().GetSource();
    render_detail::M2SortCamera m2Camera;
    auto collected = render_detail::BuildDrawLists(
        rs_.Scene().Actors().All(), ComputeSelectedLod(), camPos, active,
        rs_.Settings().DebugUnlitOddGeosets(), &impl_->shadingModels_,
        M2SortCameraFor(ActiveProfile(), FrameCamera(), m2Camera), render_detail::DrawCull::View);

    const f32 aspect = Height() > 0 ? static_cast<f32>(Width()) / static_cast<f32>(Height()) : 1.0f;
    core::PassContext ctx;
    ctx.pass = core::PassSlot::Normals;
    ctx.viewportWidth = Width();
    ctx.viewportHeight = Height();
    ctx.cameraPos = camPos;
    ctx.view = FrameCamera().ViewLH();
    ctx.projection = FrameCamera().ProjectionLH(aspect);
    ctx.profile = &ActiveProfile();

    auto& traceCtx = debug::DrawTraceRecorder::Instance().Context();
    traceCtx = {};
    traceCtx.pass = debug::TracePassSlot::DepthPrepass;
    shading::SurfacePass pass(impl_->shadingModels_);
    for (usize i = 0; i < collected.lists.opaque.size(); ++i) {
        const auto& item = collected.lists.opaque[i];
        if (item.key.model != core::ShadingModelId::M3Standard)
            continue;
        traceCtx.sortOrder = static_cast<i32>(i);
        pass.Submit(item, ctx, collected);
    }
    pass.Finish(ctx);
    traceCtx = {};
#endif
}

void RenderPipeline::RenderSc2LateDepth(gfx::TextureHandle linearDepth, gfx::TextureHandle normals,
                                        gfx::TextureHandle depth) {
    using render_detail::HairPart;
    const render_detail::CollectedDrawLists& lists = impl_->transparentLists_;
    std::vector<render_detail::DrawItem> items;
    for (const render_detail::DrawItem& it : lists.lists.transparent)
        if (it.laysLateDepth && it.depthFill != bls::DepthFill::Depth &&
            (it.hair == HairPart::None || it.hair == HairPart::Core)) {
            items.push_back(it);
            items.back().hair = HairPart::LateDepth;
        }
    auto* cmd = impl_->gfx_->GetImmediateContext();
    if (items.empty() || !cmd->SupportsMrtLoad())
        return;
    const gfx::TextureHandle colors[2] = {linearDepth, normals};
    cmd->BeginRenderPassLoadMrt(colors, 2, depth, /*loadDepth=*/true);
    cmd->SetViewport({0, 0, static_cast<f32>(Width()), static_cast<f32>(Height()), 0, 1});
    core::PassContext ctx;
    ctx.pass = core::PassSlot::Normals;
    ctx.viewportWidth = Width();
    ctx.viewportHeight = Height();
    ctx.cameraPos = FrameCamera().GetSource();
    // The transparents' own camera, for depths equal to those they were tested at.
    ctx.view = FrameCamera().GetViewMatrix();
    ctx.projection = FrameCamera().ProjectionRH(Height() > 0 ? static_cast<f32>(Width()) / static_cast<f32>(Height())
                                                             : 1.0f);
    ctx.profile = &ActiveProfile();
    auto& traceCtx = debug::DrawTraceRecorder::Instance().Context();
    traceCtx = {};
    traceCtx.pass = debug::TracePassSlot::DepthPrepass;
    shading::SurfacePass pass(impl_->shadingModels_);
    pass.Run(items, ctx, lists);
    traceCtx = {};
    cmd->EndRenderPass();
}

bool RenderPipeline::RenderKeyShadowCasters(core::ShadingModelId model, u32 shadowSlot, i32 resolution,
                                            const Matrix44f& view, const Matrix44f& proj, gfx::TextureHandle map) {
    auto* cmd = impl_->gfx_ ? impl_->gfx_->GetImmediateContext() : nullptr;
    shading::IShadingModel& active = ActiveShadingModel();
    if (!cmd || !active.IsAvailable() || rs_.Scene().Actors().All().empty())
        return false;
    // Out of the colour draws' slot before it is drawn into again.
    cmd->BindShaderResource(gfx::ShaderStage::Pixel, shadowSlot, gfx::TextureHandle::Invalid);
    if (!cmd->BeginDepthSlicePass(map, 0, 1.0f, 0))
        return false;
    cmd->SetViewport({0.0f, 0.0f, static_cast<f32>(resolution), static_cast<f32>(resolution), 0.0f, 1.0f});
    const Matrix44f invView = Matrix44f::inverse(view);
    const Vector3f eye = {invView.data[3][0], invView.data[3][1], invView.data[3][2]};
    render_detail::M2SortCamera m2Camera;
    // Not culled to the view: a caster off screen still throws its shadow on.
    auto collected = render_detail::BuildDrawLists(
        rs_.Scene().Actors().All(), ComputeSelectedLod(), eye, active, rs_.Settings().DebugUnlitOddGeosets(),
        &impl_->shadingModels_, M2SortCameraFor(ActiveProfile(), FrameCamera(), m2Camera),
        render_detail::DrawCull::None);

    core::PassContext ctx;
    ctx.pass = core::PassSlot::ShadowMap;
    ctx.viewportWidth = resolution;
    ctx.viewportHeight = resolution;
    ctx.cameraPos = eye;
    ctx.view = view;
    ctx.projection = proj;
    ctx.profile = &ActiveProfile();

    auto& traceCtx = debug::DrawTraceRecorder::Instance().Context();
    traceCtx = {};
    traceCtx.pass = debug::TracePassSlot::ShadowMap;
    shading::SurfacePass pass(impl_->shadingModels_);
    // A fading surface sorts with the blended ones and still casts.
    for (const auto* items : {&collected.lists.opaque, &collected.lists.transparent})
        for (usize i = 0; i < items->size(); ++i) {
            if ((*items)[i].key.model != model)
                continue;
            traceCtx.sortOrder = static_cast<i32>(i);
            pass.Submit((*items)[i], ctx, collected);
        }
    pass.Finish(ctx);
    traceCtx = {};
    cmd->EndRenderPass();
    return true;
}

#if WDX_ENABLE_D4
const profiles::diablo4::D4PoseHistory& RenderPipeline::KeepD4Poses(RenderTarget& target) {
    if (!target.d4Poses)
        target.d4Poses = std::make_shared<profiles::diablo4::D4PoseHistory>();
    profiles::diablo4::D4PoseHistory& history = *target.d4Poses;
    const Camera& camera = FrameCamera();
    const f32 aspect = target.height > 0 ? static_cast<f32>(target.width) / static_cast<f32>(target.height) : 1.0f;
    const f32 clock = rs_.Scene().GetAnimationTime() * 0.001f;
    history.Begin(&rs_.Scene(), {camera.GetViewMatrix(), camera.ProjectionRH(aspect), camera.ProjectionJitter()},
                  clock);
    for (const auto& [handle, actor] : rs_.Scene().Actors().All()) {
        auto* table = core::SurfaceTableCast<profiles::diablo4::D4SurfaceTable>(actor->render.surfaceTable.get());
        if (!table)
            continue;
        table->Animate(particle::MixSeed(static_cast<u32>(handle)), clock);
        const auto& skinning = actor->render.skinning;
        history.Keep(handle, actor->ScaledWorldTransform(),
                     {skinning.OffsetMatrices(), static_cast<usize>(skinning.NodeCount())});
    }
    return history;
}
#endif

bool RenderPipeline::RenderD4GameGBuffer(i32 width, i32 height) {
#if WDX_ENABLE_D4
    auto* d4 = impl_->d4Shading_.get();
    shading::IShadingModel& active = ActiveShadingModel();
    if (!d4 || !d4->Game().Available() || !active.IsAvailable() || rs_.Scene().Actors().All().empty())
        return false;
    // The camera's true view, right-handed, which RT1's normal encode needs
    // (D4_ROUTE_B_PLAN.md §10.1).
    const Camera& camera = FrameCamera();
    const f32 aspect = height > 0 ? static_cast<f32>(width) / static_cast<f32>(height) : 1.0f;
    // Slot 151 holds what the tone map multiplies by, which route A divides
    // its emission by too [inferred: P14 fixes it as 2^EV / 8].
    profiles::diablo4::D4GameGBuffer::Frame frame{.width = width,
                                                  .height = height,
                                                  .view = camera.GetViewMatrix(),
                                                  .projection = camera.ProjectionRH(aspect),
                                                  .exposure = FrameDisplayCurve().exposure,
                                                  .anisotropy = rs_.Settings().TextureAnisotropy(),
                                                  .time = rs_.Scene().GetAnimationTime() * 0.001f};
    const auto rig = D4Rig();
    frame.sunDir = rig.sunDir;
    frame.sunTint = rig.sunTint;
    frame.sunIntensity = rig.sunIntensity;
    frame.timeOfDay = rig.timeOfDay;
    frame.units = ActiveProfile().WorldScale();
    frame.temporal = impl_->frameD4Temporal_;
    auto* cmd = impl_->gfx_->GetImmediateContext();
    auto& traceCtx = debug::DrawTraceRecorder::Instance().Context();

    // The G-buffer's particles, trails and ropes (D4_VFX_PLAN.md V4), which
    // the module alone draws: their records written before the pass opens,
    // drawn after its meshes in the module's frame (the game's units, the
    // same depth).
    profiles::diablo4::D4GameForward& module = d4->GameForward();
    std::vector<particle::EmitterDrawList> effectDraws;
    std::vector<particle::EmitterDrawList>& sceneDecals = impl_->d4SceneDecals_;
    if (impl_->frameDebug_.effects && rs_.Settings().ShowParticles() && rs_.Settings().D4Module() &&
        rs_.Particles().EmitterCount() > 0) {
        using Pass = profiles::diablo4::D4GameForward::Pass;
        const profiles::diablo4::D4GameForward::Frame moduleFrame =
            D4ModuleFrame(camera, width, height, ActiveProfile().WorldScale(), frame.exposure, frame.time,
                          frame.anisotropy, {}, *d4->Game().History(), rig, frame.temporal,
                          d4->Game().BlueNoiseFor(frame.temporal));
        const auto build = [&](particle::D4Stage stage, Pass pass, std::vector<particle::EmitterDrawList>& draws,
                               const profiles::diablo4::D4GameForward::Frame& passFrame) {
            std::vector<Vertex> unused;
            std::vector<particle::D4GameParticleVertex> billboards;
            std::vector<particle::D4GameTrailVertex> trails;
            std::vector<particle::D4GameDecal> decals;
            const auto hidden = [this](particle::ModelId model) {
                const model::Actor* a = rs_.Scene().Actors().Find(model);
                return a && a->viewCulled;
            };
            particle::ParticleStreams streams{unused, draws, nullptr, nullptr, nullptr, hidden};
            streams.d4Game = &billboards;
            streams.d4GameTrail = &trails;
            streams.d4GameDecals = &decals;
            streams.d4Module = [&module](const particle::ParticleMaterialDesc& m) {
                return m.d4 && module.Carries(*m.d4);
            };
            streams.d4Stage = stage;
            streams.viewToClip = &frame.projection;
            streams.targetWidth = width;
            streams.targetHeight = height;
            rs_.Particles().BuildGeometry(frame.view, streams);
            if (!draws.empty())
                module.BeginFrame(pass, {billboards, trails, decals}, passFrame);
        };
        // The rings on the water, seen from above around the camera's target
        // (the game's view has a focus point), into the field layer 18 reads.
        {
            profiles::diablo4::D4GameRipples& field = d4->Ripples();
            const Vector3f target = camera.GetTarget();
            const Vector3f focus{target.x / frame.units, target.y / frame.units, target.z / frame.units};
            // Already in the game's units.
            profiles::diablo4::D4GameForward::Frame above = moduleFrame;
            profiles::diablo4::D4GameRipples::CameraOver(focus, above.view, above.projection);
            above.prevView = above.view;
            above.prevProjection = above.projection;
            above.units = 1.0f;
            above.width = above.height = profiles::diablo4::D4GameRipples::kTexels;
            std::vector<particle::EmitterDrawList> ripples;
            build(particle::D4Stage::Ripples, Pass::Ripples, ripples, above);
            if (!ripples.empty() && field.Begin()) {
                for (usize i = 0; i < ripples.size(); ++i) {
                    const particle::EmitterDrawList& dl = ripples[i];
                    if (!module.Draw(cmd, dl, field.Targets(), rs_.Scene().Actors().Find(dl.model),
                                     gfx::TextureHandle::Invalid) ||
                        !debug::DrawTraceEnabled())
                        continue;
                    traceCtx = {.pass = debug::TracePassSlot::Ripples,
                                .producer = debug::TraceProducer::Particle,
                                .sortOrder = static_cast<i32>(i)};
                    TraceD4Particle(dl, debug::TraceRootOrdinal(rs_.Scene().Actors().All(), dl.model));
                }
                field.End();
                frame.ripples = field.Field();
                frame.ripplePlace = field.PlaceOf(focus);
            }
        }
        // The unlit decals too, which draw on the pass's ground after its
        // lights (RenderD4SceneDecals). The pass's own frame is written last.
        build(particle::D4Stage::SceneDecals, Pass::Decals, sceneDecals, moduleFrame);
        build(particle::D4Stage::GBuffer, Pass::GBuffer, effectDraws, moduleFrame);
        SortD4Decals(sceneDecals, camera.GetSource());
        SortD4Decals(effectDraws, camera.GetSource());
    }

    if (!d4->Game().Begin(frame))
        return false;
    render_detail::M2SortCamera m2Camera;
    auto collected = render_detail::BuildDrawLists(
        rs_.Scene().Actors().All(), ComputeSelectedLod(), camera.GetSource(), active,
        rs_.Settings().DebugUnlitOddGeosets(), &impl_->shadingModels_,
        M2SortCameraFor(ActiveProfile(), camera, m2Camera), render_detail::DrawCull::View);
    for (const render_detail::DrawItem& item : collected.lists.opaque)
        if (item.key.model == core::ShadingModelId::D4Standard)
            d4->Game().Draw(item);
    // Layer 14's particles here; layer 22's (the gSoft particle) with that
    // layer's surfaces, over its depth copy; layer 15's, the decals, last.
    const auto layerOf = [](const particle::EmitterDrawList& dl) {
        return dl.material.d4 ? dl.material.d4->block.layer : -1;
    };
    const auto takeLights = [&](const particle::EmitterDrawList& dl) {
        if (const model::Actor* owner = rs_.Scene().Actors().Find(dl.model))
            d4->Game().TakeLights(owner->render.surfaceTable.get());
    };
    const auto drawParticles = [&](i32 layer, gfx::TextureHandle sceneDepth) {
        for (usize i = 0; i < effectDraws.size(); ++i) {
            const particle::EmitterDrawList& dl = effectDraws[i];
            const model::Actor* owner = rs_.Scene().Actors().Find(dl.model);
            if (layerOf(dl) != layer || !module.Draw(cmd, dl, {}, owner, sceneDepth))
                continue;
            takeLights(dl);
            if (!debug::DrawTraceEnabled())
                continue;
            traceCtx = {.pass = layer == 15 ? debug::TracePassSlot::Decals : debug::TracePassSlot::GBuffer,
                        .producer = debug::TraceProducer::Particle,
                        .sortOrder = static_cast<i32>(i)};
            TraceD4Particle(dl, debug::TraceRootOrdinal(rs_.Scene().Actors().All(), dl.model));
        }
    };
    const auto drawsIn = [&](i32 layer) {
        return std::any_of(effectDraws.begin(), effectDraws.end(),
                           [&](const particle::EmitterDrawList& dl) { return layerOf(dl) == layer; });
    };
    drawParticles(14, gfx::TextureHandle::Invalid);
    // Layers 22 and 18, laid over what the meshes and particles wrote.
    std::function<void(gfx::TextureHandle)> softParticles, decals;
    if (drawsIn(22))
        softParticles = [&](gfx::TextureHandle sceneDepth) { drawParticles(22, sceneDepth); };
    d4->Game().DrawBlends(collected.lists.opaque, softParticles);
    // The decals of both layers draw on the scenery and on the viewer's ground,
    // the grid's plane where it shows.
    if (drawsIn(15) || !sceneDecals.empty())
        decals = [&](gfx::TextureHandle sceneDepth) {
            drawParticles(15, sceneDepth);
            std::for_each(sceneDecals.begin(), sceneDecals.end(), takeLights);
        };
    const f32 groundZ = physics::kGroundZ * ActiveProfile().WorldScale();
    const bool groundShown = rs_.Settings().ShowGrid() && camera.GetSource().z > groundZ;
    d4->Game().DrawDecals(collected.lists.opaque, groundShown ? std::optional(groundZ) : std::nullopt, decals);
    d4->Game().End();
    return true;
#else
    (void)width;
    (void)height;
    return false;
#endif
}

void RenderPipeline::RenderOwGBuffer(i32 width, i32 height) {
#if WDX_ENABLE_OVERWATCH
    auto* ow = impl_->owShading_.get();
    if (!ow)
        return;
    ow->ForgetGBuffer();
    shading::IShadingModel& active = ActiveShadingModel();
    // A debug view shows a surface's own maps, or none at all.
    if (impl_->frameDebug_.debugSurfaces || !impl_->frameDebug_.drawSurfaces || !active.IsAvailable() ||
        rs_.Scene().Actors().All().empty())
        return;
    const Camera& camera = FrameCamera();
    render_detail::M2SortCamera m2Camera;
    auto collected = render_detail::BuildDrawLists(
        rs_.Scene().Actors().All(), ComputeSelectedLod(), camera.GetSource(), active,
        rs_.Settings().DebugUnlitOddGeosets(), &impl_->shadingModels_,
        M2SortCameraFor(ActiveProfile(), camera, m2Camera), render_detail::DrawCull::View);
    const bool game = rs_.Settings().OwRouteB();
    if ((collected.lists.opaque.empty() && !game) || !ow->PrepareGBuffer(width, height, game))
        return;
    core::PassContext ctx;
    ctx.pass = core::PassSlot::OwGBuffer;
    ctx.viewportWidth = width;
    ctx.viewportHeight = height;
    ctx.cameraPos = camera.GetSource();
    ctx.view = camera.GetViewMatrix();
    ctx.projection = camera.ProjectionRH(height > 0 ? static_cast<f32>(width) / static_cast<f32>(height) : 1.0f);
    ctx.profile = &ActiveProfile();
    ctx.debug = impl_->frameDebug_;
    ctx.debugTarget = impl_->frameDebugTarget_;

    auto& traceCtx = debug::DrawTraceRecorder::Instance().Context();
    traceCtx = {};
    traceCtx.pass = debug::TracePassSlot::GBuffer;
    using Fill = profiles::overwatch::OwStandardShading::Fill;
    const auto draw = [&](Fill fill, std::initializer_list<const std::vector<render_detail::DrawItem>*> lists) {
        if (!ow->BeginGBuffer(fill))
            return;
        shading::SurfacePass pass(impl_->shadingModels_);
        i32 order = 0;
        for (const auto* list : lists)
            for (const render_detail::DrawItem& item : *list) {
                traceCtx.sortOrder = order++;
                if (item.key.model == core::ShadingModelId::OwStandard)
                    pass.Submit(item, ctx, collected);
            }
        pass.Finish(ctx);
        ow->EndGBuffer();
    };
    // The game says by its programs what is solid, which our lists need not.
    const auto& lists = collected.lists;
    // One decal lies on another in the model's order, not by how far it is.
    std::vector<render_detail::DrawItem> over = lists.transparent;
    std::ranges::stable_sort(over, {}, [](const render_detail::DrawItem& item) {
        return std::pair(item.view, item.geoIdx);
    });
    draw(Fill::GameSolids, {&lists.opaque, &over});
    draw(Fill::GameDecals, {&lists.opaque, &over});
    draw(Fill::OurSolids, {&lists.opaque});
    if (!over.empty())
        draw(Fill::OurDecals, {&over});
    traceCtx = {};
#else
    (void)width;
    (void)height;
#endif
}

void RenderPipeline::RenderD4Antialiasing(RenderTarget& target, bool gameLit) {
#if WDX_ENABLE_D4
    auto* cmd = impl_->gfx_ ? impl_->gfx_->GetImmediateContext() : nullptr;
    if (!cmd || !impl_->d4Antialiasing_ || !impl_->d4Shading_)
        return;
    WDX_CPU_ZONE("D4Antialiasing");
    WDX_GPU_ZONE(cmd, "D4Antialiasing");
    using namespace profiles::diablo4;
    const f32 aspect = target.height > 0 ? static_cast<f32>(target.width) / static_cast<f32>(target.height) : 1.0f;
    const Camera& cam = FrameCamera();
    const Camera& base = impl_->frameBaseCamera_ ? *impl_->frameBaseCamera_ : cam;
    D4Antialiasing::Frame f;
    f.mode = rs_.Settings().GetD4Antialiasing();
    // The scene's depth is of the left-handed pair, the G-buffer's of the right.
    const CameraMatrices drawn = cam.Compute(aspect), still = base.Compute(aspect);
    f.projection = drawn.projLH;
    f.gameProjection = drawn.projRH;
    f.viewProj = drawn.viewLH * drawn.projLH;
    f.viewProjUnjittered = still.viewLH * still.projLH;
    f.jitter = impl_->frameD4Temporal_.jitter;
    f.units = ActiveProfile().WorldScale();
    f.sceneDepthFormat = impl_->depthStencilFormat_;
    const D4GameGBuffer& game = impl_->d4Shading_->Game();
    if (const auto& programs = game.LightPrograms()) {
        f.opaqueWeight = programs->taaOpaque;
        f.transparentWeight = programs->taaTransparent;
    }
    // Only what the lights' composite laid into the scene.
    if (gameLit) {
        f.velocity = game.Target(0);
        f.gameDepth = game.DepthStencil();
        f.gameDepthFormat = D4GameGBuffer::kDepthFormat;
    }
    if (!impl_->d4Antialiasing_->Run(*cmd, target, f))
        target.d4Taa.run = 0;
#else
    (void)target;
    (void)gameLit;
#endif
}

void RenderPipeline::RenderD4SceneDecals(gfx::TextureHandle color, i32 width, i32 height) {
#if WDX_ENABLE_D4
    auto* d4 = impl_->d4Shading_.get();
    auto* cmd = impl_->gfx_ ? impl_->gfx_->GetImmediateContext() : nullptr;
    const gfx::TextureHandle marks = d4 ? d4->Game().DepthStencil() : gfx::TextureHandle::Invalid;
    if (!cmd || impl_->d4SceneDecals_.empty() || marks == gfx::TextureHandle::Invalid)
        return;
    WDX_CPU_ZONE("D4SceneDecals");
    WDX_GPU_ZONE(cmd, "D4SceneDecals");
    const profiles::diablo4::D4ParticleTargets targets{.rtv = SceneTargetFormat(),
                                                       .dsv = profiles::diablo4::D4GameGBuffer::kDepthFormat};
    cmd->BeginRenderPassLoad(color, marks, 1.0f, 0, /*loadDepth=*/true);
    cmd->SetViewport({0, 0, static_cast<f32>(width), static_cast<f32>(height), 0, 1});
    cmd->SetScissor({0, 0, width, height});
    auto& traceCtx = debug::DrawTraceRecorder::Instance().Context();
    d4->GameForward().ClearDecalMarks(cmd, targets);
    for (usize i = 0; i < impl_->d4SceneDecals_.size(); ++i) {
        const particle::EmitterDrawList& dl = impl_->d4SceneDecals_[i];
        if (!d4->GameForward().Draw(cmd, dl, targets, rs_.Scene().Actors().Find(dl.model), impl_->frameSoftDepth_) ||
            !debug::DrawTraceEnabled())
            continue;
        traceCtx = {.pass = debug::TracePassSlot::Decals,
                    .producer = debug::TraceProducer::Particle,
                    .sortOrder = static_cast<i32>(i)};
        TraceD4Particle(dl, debug::TraceRootOrdinal(rs_.Scene().Actors().All(), dl.model));
    }
    traceCtx = {};
    cmd->EndRenderPass();
#else
    (void)color;
    (void)width;
    (void)height;
#endif
}

void RenderPipeline::RenderD4ScreenVectors(gfx::TextureHandle color, gfx::TextureHandle depth, i32 width, i32 height) {
#if WDX_ENABLE_D4
    using namespace profiles::diablo4;
    auto* d4 = impl_->d4Shading_.get();
    auto* cmd = impl_->gfx_ ? impl_->gfx_->GetImmediateContext() : nullptr;
    const std::vector<render_detail::DrawItem>& items = impl_->transparentLists_.lists.distortion;
    const std::vector<particle::EmitterDrawList>& emitters = impl_->distortionParticles_;
    if (!d4 || !cmd || (items.empty() && emitters.empty()))
        return;
    WDX_CPU_ZONE("D4ScreenVectors");
    WDX_GPU_ZONE(cmd, "D4ScreenVectors");

    // The install's programs: the G-buffer's, or, where nothing drew there, any
    // actor's here (one more taken by the G-buffer would switch the tone map).
    std::shared_ptr<const D4GameLightPrograms> programs = d4->Game().LightPrograms();
    const auto take = [&](const core::ISurfaceTable* table) {
        if (const auto* t = programs ? nullptr : core::SurfaceTableCast<D4SurfaceTable>(table))
            programs = t->GameLights();
    };
    for (const render_detail::DrawItem& item : items)
        take(item.view->surfaceTable);
    const auto ownerOf = [&](const particle::EmitterDrawList& dl) { return rs_.Scene().Actors().Find(dl.model); };
    for (const particle::EmitterDrawList& dl : emitters)
        if (const model::Actor* owner = ownerOf(dl))
            take(owner->render.surfaceTable.get());
    if (!programs)
        return;

    core::PassContext ctx;
    ctx.pass = core::PassSlot::Distortion;
    ctx.profile = &ActiveProfile();
    ctx.viewportWidth = width;
    ctx.viewportHeight = height;
    ctx.cameraPos = FrameCamera().GetSource();
    ctx.view = FrameCamera().GetViewMatrix();
    ctx.projection =
        FrameCamera().ProjectionRH(height > 0 ? static_cast<f32>(width) / static_cast<f32>(height) : 1.0f);
    ctx.debug = impl_->frameDebug_;
    ctx.softDepth = impl_->frameSoftDepth_;

    D4GameScreenVectors& vectors = d4->ScreenVectors();
    const D4GameScreenVectors::Scene scene{.color = color,
                                           .depth = depth,
                                           .colorFormat = SceneTargetFormat(),
                                           .depthFormat = impl_->depthStencilFormat_,
                                           .width = width,
                                           .height = height};
    auto& traceCtx = debug::DrawTraceRecorder::Instance().Context();
    for (const D4VectorLayer layer : {D4VectorLayer::MotionBlur, D4VectorLayer::Distortion}) {
        // [inferred] In the transparent queue's order, as the layer's draws go
        // through the same sort.
        std::vector<render_detail::TransparentDraw> draws;
        for (u32 i = 0; i < items.size(); ++i)
            if (const D4Surface* s = D4StandardShading::SurfaceOf(items[i]); s && s->vectors == layer)
                draws.push_back({items[i].sqDist, items[i].priorityPlane, render_detail::TransparentKind::Geoset, i});
        for (u32 i = 0; i < emitters.size(); ++i) {
            if (!emitters[i].material.d4 || D4VectorLayerOf(emitters[i].material.d4->block.layer) != layer)
                continue;
            const Vector3f& o = emitters[i].worldOrigin;
            const Vector3f d = {o.x - ctx.cameraPos.x, o.y - ctx.cameraPos.y, o.z - ctx.cameraPos.z};
            draws.push_back({d.x * d.x + d.y * d.y + d.z * d.z, emitters[i].priorityPlane,
                             render_detail::TransparentKind::Particle, i});
        }
        if (draws.empty() || !vectors.Carries(layer, *programs) || !vectors.Begin(layer, scene))
            continue;
        std::sort(draws.begin(), draws.end(), render_detail::TransparentDrawOrder);
        shading::SurfacePass pass(impl_->shadingModels_);
        for (usize i = 0; i < draws.size(); ++i) {
            const bool geoset = draws[i].kind == render_detail::TransparentKind::Geoset;
            traceCtx = {.pass = debug::TracePassSlot::Distortion,
                        .producer = geoset ? debug::TraceProducer::Geoset : debug::TraceProducer::Particle,
                        .sortOrder = static_cast<i32>(i),
                        .sqDist = draws[i].sqDist,
                        .priorityPlane = draws[i].priorityPlane};
            if (geoset) {
                pass.Submit(items[draws[i].unit], ctx, impl_->transparentLists_);
                continue;
            }
            const particle::EmitterDrawList& dl = emitters[draws[i].unit];
            if (d4->GameForward().Draw(cmd, dl, vectors.Targets(), ownerOf(dl), impl_->frameSoftDepth_) &&
                debug::DrawTraceEnabled())
                TraceD4Particle(dl, debug::TraceRootOrdinal(rs_.Scene().Actors().All(), dl.model));
        }
        pass.Finish(ctx);
        traceCtx = {};
        vectors.End();
    }
    vectors.Apply(*programs, scene);
#else
    (void)color;
    (void)depth;
    (void)width;
    (void)height;
#endif
}

#if WDX_ENABLE_M3
namespace {

/// One draw of a particle emitter or a ribbon into a shadow map.
struct Sc2EffectCaster {
    model::Actor* actor = nullptr;
    i32 surface = -1;
    i32 offset = 0;
    i32 count = 0;
    f32 depth = 0.0f; ///< From the light.
    profiles::sc2_heroes::M3WorldVertexKind kind = profiles::sc2_heroes::M3WorldVertexKind::Particle;
    i32 emitter = -1;
    bool unshaded = false;
};

} // namespace
#endif

bool RenderPipeline::RenderSc2ShadowCasters(const Matrix44f& view, const Matrix44f& proj, gfx::TextureHandle map,
                                            bool orthographic, bool colored, bool& drawn) {
    drawn = false;
#if WDX_ENABLE_M3
    auto* cmd = impl_->gfx_ ? impl_->gfx_->GetImmediateContext() : nullptr;
    if (!cmd || !cmd->BeginDepthSlicePass(map, 0, 1.0f, 0))
        return false;
    drawn = true;
    const f32 res = static_cast<f32>(profiles::sc2_heroes::Sc2ScreenMaskService::kShadowResolution);
    const gfx::Viewport viewport{0.0f, 0.0f, res, res, 0.0f, 1.0f};
    cmd->SetViewport(viewport);
    shading::IShadingModel& active = ActiveShadingModel();
    auto* m3 = impl_->m3Shading_.get();
    if (!m3 || !active.IsAvailable() || rs_.Scene().Actors().All().empty()) {
        cmd->EndRenderPass();
        return false;
    }
    using Stage = profiles::sc2_heroes::M3StandardShading::ShadowStage;
    const Matrix44f invView = Matrix44f::inverse(view);
    const Vector3f eye = {invView.data[3][0], invView.data[3][1], invView.data[3][2]};
    render_detail::M2SortCamera m2Camera;
    // Not culled to the view: a caster off screen still throws its shadow on.
    // Sorted from the light, as the colour pass blends back to front.
    auto collected = render_detail::BuildDrawLists(
        rs_.Scene().Actors().All(), ComputeSelectedLod(), eye, active, rs_.Settings().DebugUnlitOddGeosets(),
        &impl_->shadingModels_, M2SortCameraFor(ActiveProfile(), FrameCamera(), m2Camera),
        render_detail::DrawCull::None);

    core::PassContext ctx;
    ctx.pass = core::PassSlot::ShadowMap;
    ctx.viewportWidth = profiles::sc2_heroes::Sc2ScreenMaskService::kShadowResolution;
    ctx.viewportHeight = profiles::sc2_heroes::Sc2ScreenMaskService::kShadowResolution;
    ctx.cameraPos = eye;
    ctx.view = view;
    ctx.projection = proj;
    ctx.profile = &ActiveProfile();

    // The effects', built facing the light: they cast by their material, as a
    // model does (0x10297DDF0).
    using M3Shading = profiles::sc2_heroes::M3StandardShading;
    const auto casts = [&](const model::Actor& actor, i32 surface, Stage stage) {
        const auto* table = core::SurfaceTableCast<profiles::sc2_heroes::M3SurfaceTable>(actor.render.surfaceTable.get());
        const auto* surf = table && surface >= 0 ? table->Surface(static_cast<u32>(surface)) : nullptr;
        return surf && surf->valid && surf->kind != profiles::sc2_heroes::M3SurfaceKind::Displacement &&
               M3Shading::CastsShadow(*surf, actor.parentVisibility, stage);
    };
    const auto castsAny = [&](const model::Actor& actor, i32 surface) {
        return casts(actor, surface, Stage::Main) || (colored && casts(actor, surface, Stage::TransparentDepth));
    };
    std::vector<Sc2EffectCaster> effects;
    if (impl_->frameDebug_.effects) {
        const Vector3f along = Vector3f{view.data[0][2], view.data[1][2], view.data[2][2]}.normalized();
        const auto depthOf = [&](const Vector3f& p) {
            return p.x * view.data[0][2] + p.y * view.data[1][2] + p.z * view.data[2][2];
        };
        const auto keep = [&](model::Actor& actor, Sc2EffectCaster c) {
            c.actor = &actor;
            if (castsAny(actor, c.surface))
                effects.push_back(c);
        };
        std::vector<renderer::sc2::M3WorldVertex> verts;
        std::vector<Vertex> unused;
        if (rs_.Settings().ShowParticles() && rs_.Particles().EmitterCount() > 0) {
            std::vector<particle::EmitterDrawList> draws;
            particle::ParticleStreams streams{unused, draws};
            streams.sc2 = &verts;
            streams.parallelView = orthographic;
            streams.sc2Only = [&](particle::ModelId id, const particle::ParticleMaterialDesc& m) {
                const model::Actor* a = rs_.Scene().Actors().Find(id);
                for (i32 k = 0; a && k < (std::max)(m.m3SurfaceCount, 1); ++k)
                    if (castsAny(*a, m.m3Surface + k))
                        return true;
                return false;
            };
            // The quads face a right-handed view.
            Matrix44f facing = view;
            for (auto& row : facing.data)
                row[2] = -row[2];
            rs_.Particles().BuildGeometry(facing, streams);
            for (const particle::EmitterDrawList& dl : draws) {
                model::Actor* a = rs_.Scene().Actors().Find(dl.model);
                if (!a || dl.sc2ScreenLayer != renderer::sc2::Sc2ScreenLayer::None)
                    continue;
                for (i32 k = 0; k < (std::max)(dl.material.m3SurfaceCount, 1); ++k)
                    keep(*a, {nullptr, dl.material.m3Surface + k, dl.vertexOffset, dl.vertexCount,
                              depthOf(dl.worldOrigin), profiles::sc2_heroes::M3WorldVertexKind::Particle, dl.emitterId,
                              dl.material.unshaded});
            }
        }
        if (rs_.Settings().ShowRibbons()) {
            std::vector<u32> handles;
            for (const auto& [h, a] : rs_.Scene().Actors().All())
                if (rs_.Ribbons().HasEmittersForModel(h) && a->parentVisibility > 0.02f)
                    handles.push_back(h);
            std::sort(handles.begin(), handles.end());
            ribbon::RibbonBuildContext build;
            build.cameraDir = along;
            for (const u32 h : handles) {
                model::Actor& a = *rs_.Scene().Actors().Find(h);
                const usize first = verts.size(), firstEffect = effects.size();
                std::vector<ribbon::RibbonDrawList> draws;
                rs_.Ribbons().BuildGeometry(h, build, unused, draws, &verts);
                for (const ribbon::RibbonDrawList& dl : draws)
                    if (dl.sc2Stream && dl.m3Surface >= 0)
                        keep(a, {nullptr, dl.m3Surface, dl.vertexOffset, dl.vertexCount, depthOf(dl.worldOrigin),
                                 profiles::sc2_heroes::M3WorldVertexKind::Ribbon, -1, false});
                if (effects.size() == firstEffect)
                    verts.resize(first);
            }
        }
        if (!effects.empty())
            UploadGrowing(*impl_->gfx_, impl_->sc2CasterVB_, impl_->sc2CasterVBSize_, verts.data(),
                          static_cast<i32>(verts.size()), sizeof(renderer::sc2::M3WorldVertex), 512, 64 * 1024,
                          /*ringSlots=*/64);
        // Back to front from the light, as their colours blend.
        std::stable_sort(effects.begin(), effects.end(),
                         [](const Sc2EffectCaster& a, const Sc2EffectCaster& b) { return a.depth > b.depth; });
    }
    bls::FrameInputs lightFrame;
    lightFrame.view = view;
    lightFrame.projection = proj;
    const auto submitEffects = [&] {
        for (const Sc2EffectCaster& c : effects)
            m3->DrawWorldVertices(*c.actor, c.surface, impl_->sc2CasterVB_, c.offset, c.count, lightFrame, c.kind,
                                  c.emitter, c.unshaded, false, 0, false, /*caster=*/true);
    };

    auto& traceCtx = debug::DrawTraceRecorder::Instance().Context();
    const auto submit = [&](const std::vector<render_detail::DrawItem>& items) {
        shading::SurfacePass pass(impl_->shadingModels_);
        for (usize i = 0; i < items.size(); ++i) {
            if (items[i].key.model != core::ShadingModelId::M3Standard)
                continue;
            traceCtx.sortOrder = static_cast<i32>(i);
            pass.Submit(items[i], ctx, collected);
        }
        pass.Finish(ctx);
    };
    traceCtx = {};
    traceCtx.pass = debug::TracePassSlot::ShadowMap;
    // The main map: what lays depth, and the blended surfaces that cast solid.
    m3->SetShadowStage(Stage::Main);
    submit(collected.lists.opaque);
    submit(collected.lists.transparent);
    submitEffects();
    cmd->EndRenderPass();

    // The transparent maps, only while something casts into them.
    const auto shines = [&](const render_detail::DrawItem& item) {
        if (item.key.model != core::ShadingModelId::M3Standard || !item.view || !item.view->geosets ||
            item.geoIdx < 0 || static_cast<usize>(item.geoIdx) >= item.view->geosets->size())
            return false;
        const auto* table = core::SurfaceTableCast<profiles::sc2_heroes::M3SurfaceTable>(item.view->surfaceTable);
        const auto* surf = table ? table->Surface(item.key.surface) : nullptr;
        if (!surf || !surf->valid)
            return false;
        const f32 alpha =
            (*item.view->geosets)[static_cast<usize>(item.geoIdx)].geosetAlpha * item.view->parentVisibility;
        return profiles::sc2_heroes::M3StandardShading::CastsShadow(*surf, alpha, Stage::TransparentDepth);
    };
    auto* mask = impl_->sc2ScreenMask_.get();
    const bool any =
        mask && colored &&
        (std::any_of(collected.lists.transparent.begin(), collected.lists.transparent.end(), shines) ||
         std::any_of(effects.begin(), effects.end(), [&](const Sc2EffectCaster& c) {
             return casts(*c.actor, c.surface, Stage::TransparentDepth);
         }));
    const gfx::TextureHandle depth = any ? mask->TransparentShadowDepth() : gfx::TextureHandle::Invalid;
    const gfx::TextureHandle color = any ? mask->TransparentShadowColor() : gfx::TextureHandle::Invalid;
    bool transparent = false;
    if (depth != gfx::TextureHandle::Invalid && color != gfx::TextureHandle::Invalid &&
        cmd->BeginDepthSlicePass(depth, 0, 1.0f, 0)) {
        cmd->SetViewport(viewport);
        m3->SetShadowStage(Stage::TransparentDepth);
        submit(collected.lists.transparent);
        submitEffects();
        cmd->EndRenderPass();
        // Their colour over white, lit from the light and unshadowed, behind
        // nothing the main map holds.
        const f32 white[4] = {1.0f, 1.0f, 1.0f, 1.0f};
        cmd->BeginRenderPass(color, gfx::TextureHandle::Invalid, white, 1.0f, 0);
        cmd->EndRenderPass();
        cmd->BeginRenderPassLoad(color, map, 1.0f, 0, true);
        cmd->SetViewport(viewport);
        m3->SetShadowStage(Stage::TransparentColor);
        submit(collected.lists.transparent);
        submitEffects();
        cmd->EndRenderPass();
        transparent = true;
    }
    m3->SetShadowStage(Stage::Main);
    traceCtx = {};
    return transparent;
#else
    (void)view;
    (void)proj;
    (void)map;
    (void)orthographic;
    (void)colored;
    return false;
#endif
}

void RenderPipeline::SetShadowInputs(core::PassContext& ctx) const {
#if WDX_ENABLE_M2
    const bool on = impl_->frameShadows_ && impl_->wowShadow_;
    ctx.shadowRows = on ? impl_->frameShadowRows_.data() : nullptr;
    ctx.shadowCascades = on ? impl_->wowShadow_->DepthArray() : impl_->wowShadowFallback_;
#else
    (void)ctx;
#endif
}

void RenderPipeline::RenderWowShadowMap() {
#if WDX_ENABLE_M2
    auto* cmd = impl_->gfx_ ? impl_->gfx_->GetImmediateContext() : nullptr;
    auto* shadow = impl_->wowShadow_.get();
    if (!cmd || !shadow || shadow->DepthArray() == gfx::TextureHandle::Invalid)
        return;
    const auto& cascades = shadow->Cascades();
    const f32 k = ActiveProfile().WorldScale();
    const Matrix44f toYards = Matrix44f::scaling({1.0f / k, 1.0f / k, 1.0f / k});
    const f32 size = static_cast<f32>(shadow->Size());
    const auto clearLayer = [&](u32 layer) {
        if (!cmd->BeginDepthSlicePass(shadow->DepthArray(), layer, 1.0f, 0))
            return false;
        cmd->SetViewport({0.0f, 0.0f, size, size, 0.0f, 1.0f});
        return true;
    };

    shading::IShadingModel& active = ActiveShadingModel();
    if (!impl_->m2Shading_ || !active.IsAvailable() || rs_.Scene().Actors().All().empty()) {
        for (u32 layer = 0; layer < shadow->Layers(); ++layer) {
            if (clearLayer(layer))
                cmd->EndRenderPass();
        }
        return;
    }
    const Vector3f camPos = FrameCamera().GetSource();
    render_detail::M2SortCamera m2Camera;
    const auto collected = render_detail::BuildDrawLists(
        rs_.Scene().Actors().All(), ComputeSelectedLod(), camPos, active,
        rs_.Settings().DebugUnlitOddGeosets(), &impl_->shadingModels_,
        M2SortCameraFor(ActiveProfile(), FrameCamera(), m2Camera), render_detail::DrawCull::Shadow);
    for (u32 layer = 0; layer < shadow->Layers(); ++layer) {
        if (!clearLayer(layer))
            continue;
        // An exterior scene's interior layer takes no caster (M2_FLAGS_RE.md §5.1h);
        // the WMO groups draw first (WMO_RENDER_RE.md part 2 §1.7).
        if (layer < cascades.count) {
            const Matrix44f look = toYards * cascades.layer[layer].lightView;
            if (impl_->wmoShading_)
                impl_->wmoShading_->DrawShadowCasters(collected, look, cascades.layer[layer]);
            impl_->m2Shading_->DrawShadowCasters(collected, look, cascades.layer[layer]);
        }
        cmd->EndRenderPass();
    }
#endif
}

void RenderPipeline::RenderDecals() {
    shading::IShadingModel& active = ActiveShadingModel();
    if (!active.IsAvailable() || rs_.Scene().Actors().All().empty())
        return;

    const Vector3f camPos = FrameCamera().GetSource();
    render_detail::M2SortCamera m2Camera;
    auto collected = render_detail::BuildDrawLists(
        rs_.Scene().Actors().All(), ComputeSelectedLod(), camPos, active,
        rs_.Settings().DebugUnlitOddGeosets(), &impl_->shadingModels_,
        M2SortCameraFor(ActiveProfile(), FrameCamera(), m2Camera), render_detail::DrawCull::View);
    if (collected.lists.decal.empty())
        return;

    core::PassContext ctx;
    ctx.pass = core::PassSlot::Decals;
    ctx.viewportWidth = Width();
    ctx.viewportHeight = Height();
    ctx.cameraPos = camPos;
    ctx.view = FrameCamera().GetViewMatrix();
    ctx.projection = FrameCamera().ProjectionRH(
        Height() > 0 ? static_cast<f32>(Width()) / static_cast<f32>(Height()) : 1.0f);
    ctx.profile = &ActiveProfile();
    ctx.debug = impl_->frameDebug_;
    ctx.debugTarget = impl_->frameDebugTarget_;
    ctx.depthCopy = impl_->frameDepthCopy_;
    ctx.softDepth = impl_->frameSoftDepth_;
    ctx.normals = impl_->frameNormals_;
    ctx.lightBuffer = impl_->frameLightBuffer_;

    auto& traceCtx = debug::DrawTraceRecorder::Instance().Context();
    shading::SurfacePass pass(impl_->shadingModels_);
    for (u32 i = 0; i < collected.lists.decal.size(); ++i) {
        const auto& item = collected.lists.decal[i];
        traceCtx = {.pass = debug::TracePassSlot::Decals,
                    .sortOrder = (i32)i,
                    .priorityPlane = item.priorityPlane};
        pass.Submit(item, ctx, collected);
    }
    pass.Finish(ctx);
    traceCtx = {};
}

// Unified transparent pass — WC3's IModelRenderSceneTransparent. Prepares each
// transparent producer (geosets via the mode's GeosetPass, PE2 particles), then
// interleaves their per-unit draws back-to-front by (priorityPlane, distance).
// Ribbons + corn join here in a later step; for now they stay separate passes.
void RenderPipeline::RenderTransparentScene() {
    auto* cmd = impl_->gfx_->GetImmediateContext();
    const Vector3f camPos = rs_.Pipeline().FrameCamera().GetSource();
    auto sqDistTo = [&](const Vector3f& p) {
        const Vector3f d = {p.x - camPos.x, p.y - camPos.y, p.z - camPos.z};
        return d.x * d.x + d.y * d.y + d.z * d.z;
    };
    render_detail::M2SortCamera m2Camera;
    const render_detail::M2SortCamera* m2Sort =
        M2SortCameraFor(ActiveProfile(), FrameCamera(), m2Camera);
    const bool sc2Sort = ActiveProfile().DrawSort() == core::DrawSortRule::Sc2;

    // --- Geosets: collect + classify + sort. The pass-global binds now happen
    // inside the model's BeginPass, which SurfacePass triggers on the first
    // geoset entry it dispatches. ---
    shading::IShadingModel& active = ActiveShadingModel();
    shading::SurfacePass pass(impl_->shadingModels_);
    // On the impl, not the stack: Diablo III's Distortion pass runs after this
    // render pass closes and re-submits `lists.distortion` into another target,
    // so the `views` its DrawItems point at have to outlive this function.
    // Rebuilt every frame; a frame that never reaches the assignment below
    // leaves it empty, which is what makes a skipped transparent scene unable
    // to distort with the previous frame's geometry.
    impl_->transparentLists_ = {};
    render_detail::CollectedDrawLists& geo = impl_->transparentLists_;
    core::PassContext geoCtx;
    geoCtx.pass = core::PassSlot::TransparentScene;
    geoCtx.profile = &ActiveProfile();
    geoCtx.cameraPos = camPos;
    geoCtx.viewportWidth = Width();
    geoCtx.viewportHeight = Height();
    geoCtx.view = FrameCamera().GetViewMatrix();
    geoCtx.projection = FrameCamera().ProjectionRH(
        Height() > 0 ? static_cast<f32>(Width()) / static_cast<f32>(Height()) : 1.0f);
    geoCtx.debug = impl_->frameDebug_;
    geoCtx.debugTarget = impl_->frameDebugTarget_;
    geoCtx.depthCopy = impl_->frameDepthCopy_;
    geoCtx.softDepth = impl_->frameSoftDepth_;
    SetShadowInputs(geoCtx);
    const bool haveGeo = active.IsAvailable() && !rs_.Scene().Actors().All().empty();
    if (haveGeo) {
        geo = render_detail::BuildDrawLists(rs_.Scene().Actors().All(), ComputeSelectedLod(),
                                            camPos, active,
                                            rs_.Settings().DebugUnlitOddGeosets(),
                                            &impl_->shadingModels_, m2Sort, render_detail::DrawCull::View);
        if (ActiveProfile().DrawSort() == core::DrawSortRule::D3)
            render_detail::SortD3(geo, camPos);
        if (sc2Sort) {
            // A hair is three draws: its solid core, then its back and front.
            using render_detail::HairPart;
            std::vector<render_detail::DrawItem> split;
            split.reserve(geo.lists.transparent.size());
            for (const render_detail::DrawItem& it : geo.lists.transparent) {
                split.push_back(it);
                if (it.solidCore) {
                    split.back().hair = HairPart::Core;
                    split.push_back(it);
                }
                if (!it.hairLayers)
                    continue;
                split.back().hair = HairPart::Core;
                for (const HairPart part : {HairPart::Back, HairPart::Front}) {
                    split.push_back(it);
                    split.back().hair = part;
                }
            }
            geo.lists.transparent = std::move(split);
        }
    }
#if WDX_ENABLE_D3
    // Phase 15 leaves both queues: into the layer, or nowhere (D3ProjectedLayer).
    const bool phase15Apart = impl_->frameD3Phase15_ != Impl::D3Phase15::Direct;
    const i32 rank15 = render_detail::D3PhaseRank(15);
    std::vector<render_detail::DrawItem> layerGeo;
    if (phase15Apart) {
        for (auto* list : {&geo.lists.opaque, &geo.lists.transparent}) {
            const auto apart = std::stable_partition(
                list->begin(), list->end(), [&](const render_detail::DrawItem& it) {
                    return render_detail::D3RankOfPlane(it.key.priorityPlane) != rank15;
                });
            layerGeo.insert(layerGeo.end(), apart, list->end());
            list->erase(apart, list->end());
        }
    }
    std::vector<u32> layerParticles;
#endif

    // A debug view shows surfaces only: particles, ribbons and corn have no
    // material channels, and would paint over the ones being inspected.
    const bool drawEffects = impl_->frameDebug_.effects;

#if WDX_ENABLE_D4
    // The module's forward frame (D4_VFX_PLAN.md V3): the records of the
    // systems, trails and ropes it carries, and the rows its VFX meshes read.
    std::vector<particle::D4GameParticleVertex> d4GameVerts;
    std::vector<particle::D4GameTrailVertex> d4GameTrailVerts;
    profiles::diablo4::D4GameForward* d4Forward =
        impl_->d4Shading_ && rs_.Settings().D4Module() &&
                dynamic_cast<profiles::diablo4::Diablo4Profile*>(&ActiveProfile()) != nullptr
            ? &impl_->d4Shading_->GameForward()
            : nullptr;
#endif

    // --- PE2 particles: build geometry into the shared VB ---
    std::vector<particle::EmitterDrawList> partDraws;
    bls::FrameInputs partFrame;
    bool haveParticles = false;
    if (drawEffects && rs_.Settings().ShowParticles() && rs_.Particles().EmitterCount() > 0) {
        std::vector<Vertex> verts;
        const Matrix44f viewMat = rs_.Pipeline().FrameCamera().GetViewMatrix();
        // A refraction emitter belongs to the Refraction pass, not to this one.
        // Handing BuildGeometry somewhere to put it is what routes it there;
        // handing it null (no service, or a profile without the pass) drops it,
        // which is the correct answer — its quads carry a distortion mask, and
        // drawing that into the scene would paint the mask as if it were colour.
        particle::MultiTexGeometry* refractOut = nullptr;
        if (auto* rsvc = rs_.GetRefractionService()) {
            if (rsvc->IsEnabled())
                refractOut = &impl_->refractionGeo_;
        }
        // Multi-texture emitters need the three-UV stream too, but their draws
        // stay in `partDraws` and sort with everything else — see
        // ParticleService::BuildGeometry. Handing this null makes them fall
        // back to their first layer rather than disappear.
        particle::MultiTexGeometry* multiTexOut = nullptr;
        if (impl_->multiTexParticles_ && impl_->multiTexParticles_->IsReady() &&
            rs_.Settings().MultiTexParticlesEnabled())
            multiTexOut = &impl_->multiTexGeo_;
        // A Diablo III particle carries FOUR texture coordinates, all baked per
        // particle; they ride a parallel array and are interleaved into the D3
        // program's own vertex below. Null when the profile is not D3 or the
        // program is unavailable, and the draw then falls back to the SD path.
        particle::D3VertexStream* d3UvOut = nullptr;
#if WDX_ENABLE_D3
        if (impl_->d3Particles_) {
            impl_->d3UvGeo_.Clear();
            d3UvOut = &impl_->d3UvGeo_;
        }
#endif
        const auto hidden = [this](particle::ModelId model) {
            const model::Actor* a = rs_.Scene().Actors().Find(model);
            return a && a->viewCulled;
        };
        std::vector<renderer::sc2::M3WorldVertex> sc2Verts;
        particle::ParticleStreams streams{verts, partDraws, refractOut, multiTexOut, d3UvOut, hidden};
#if WDX_ENABLE_M3
        if (impl_->m3Shading_)
            streams.sc2 = &sc2Verts;
        streams.parallelView = FrameCamera().IsOrthographic();
#endif
        std::vector<particle::D4ParticleVertex> d4Verts;
#if WDX_ENABLE_D4
        const f32 d4Aspect = (Height() > 0) ? (f32)Width() / (f32)Height() : 1.0f;
        const Matrix44f d4Projection = rs_.Pipeline().FrameCamera().ProjectionRH(d4Aspect);
        if (impl_->d4Particles_)
            streams.d4 = &d4Verts;
        // A system, trail or rope whose programs the module carries writes the
        // game's own record instead.
        if (d4Forward) {
            streams.d4Game = &d4GameVerts;
            streams.d4GameTrail = &d4GameTrailVerts;
            streams.d4Module = [d4Forward](const particle::ParticleMaterialDesc& m) {
                return m.d4 && d4Forward->Carries(*m.d4);
            };
        }
        streams.viewToClip = &d4Projection;
        streams.targetWidth = static_cast<i32>(Width());
        streams.targetHeight = static_cast<i32>(Height());
#endif
        rs_.Particles().BuildGeometry(viewMat, streams);
#if WDX_ENABLE_D4
        if (!d4Verts.empty()) {
            profiles::diablo4::D4ParticleFrameInputs d4f;
            d4f.view = viewMat;
            d4f.projection = d4Projection;
            d4f.eye = camPos;
            d4f.rig = D4Rig();
            impl_->d4Particles_->Init();
            impl_->d4Particles_->BeginFrame(d4Verts, d4f);
        }
#endif
        UploadGrowing(*impl_->gfx_, impl_->particleSc2VB_, impl_->particleSc2VBSize_, sc2Verts.data(),
                      static_cast<i32>(sc2Verts.size()), sizeof(renderer::sc2::M3WorldVertex), 4096, 512 * 1024);
#if WDX_ENABLE_D3
        // Only when a draw actually wants it. The parallel arrays cost memory
        // whatever the dialect, but creating and mapping a vertex buffer is a
        // device operation, and a WC3 or WoW frame must reach the device exactly
        // as it did before this stream existed.
        bool anyD3 = false;
        for (const auto& dl : partDraws)
            anyD3 = anyD3 || dl.material.Shading() == particle::ParticleShading::D3;
        if (anyD3 && d3UvOut && !d3UvOut->Empty()) {
            impl_->d3Particles_->Init();
            impl_->d3Particles_->BeginFrame(verts, *d3UvOut);
        }
#endif
        if (multiTexOut && !multiTexOut->vertices.empty()) {
            particle::MultiTexFrameInputs mtf;
            mtf.view = viewMat;
            const f32 aspect = (Height() > 0) ? (f32)Width() / (f32)Height() : 1.0f;
            mtf.projection = rs_.Pipeline().FrameCamera().ProjectionRH(aspect);
            mtf.rtvFormat = SceneTargetFormat();
            mtf.extraRtvCount = SceneExtraRtvFormats(mtf.extraRtvFormats);
            mtf.dsvFormat = impl_->depthStencilFormat_;
            mtf.wrapSampler = rs_.Samplers().WrapVariant(0x3);
            mtf.depthCopy = impl_->frameSoftDepth_;
            mtf.depthCopyFallback = rs_.Textures().GetDefaults().White;
            mtf.viewAxis = DepthCopyViewAxis(viewMat, mtf.projection, camPos);
            mtf.softWeight = profiles::wow::WowSoftViewWeight(mtf.viewAxis.z);
            mtf.invFarClip = 1.0f / profiles::wow::kWowParticleFarClip;
            mtf.yardsPerUnit = 1.0f / ActiveProfile().WorldScale();
#if WDX_ENABLE_M2
            // 12.1's lit sprites: the model's light, which in the world is the
            // zone's, and the camera's forward axis for every sprite's normal.
            const profiles::wow::M2LocalLighting world = profiles::wow::M2WorldLighting(
                rs_.Scene().WowZoneLight(), ActiveProfile().WorldScale());
            const Vector3f rows[7] = {world.sky,      world.horizon,
                                      world.ground,   world.direction,
                                      world.position, {},
                                      world.diffuse};
            for (u32 r = 0; r < 7; ++r) {
                mtf.light[r][0] = rows[r].x;
                mtf.light[r][1] = rows[r].y;
                mtf.light[r][2] = rows[r].z;
            }
            mtf.light[5][0] = world.attenuation.x;
            mtf.light[5][1] = world.attenuation.y;
            mtf.light[5][2] = world.attenuation.z;
            mtf.light[5][3] = world.attenuation.w;
            mtf.litNormal = {mtf.viewAxis.x, mtf.viewAxis.y, mtf.viewAxis.z};
            // The zone's fog, the same record the models take.
            const profiles::wow::WowFogRecord fog = profiles::wow::MakeWowFogRecord(
                rs_.Scene().WowZoneLight(), profiles::wow::kWowFarClip);
            for (u32 r = 0; r < 14; ++r) {
                mtf.fog[r][0] = fog.reg[r].x;
                mtf.fog[r][1] = fog.reg[r].y;
                mtf.fog[r][2] = fog.reg[r].z;
                mtf.fog[r][3] = fog.reg[r].w;
            }
            mtf.fog[14][0] = camPos.x;
            mtf.fog[14][1] = camPos.y;
            mtf.fog[14][2] = camPos.z;
            mtf.fog[14][3] = 1.0f / ActiveProfile().WorldScale();
#endif
            impl_->multiTexParticles_->BeginFrame(*multiTexOut, mtf);
        }
        if (refractOut && !refractOut->draws.empty()) {
            impl_->refractionView_ = viewMat;
            const f32 aspect = (Height() > 0) ? (f32)Width() / (f32)Height() : 1.0f;
            impl_->refractionProjection_ = rs_.Pipeline().FrameCamera().ProjectionRH(aspect);
        }
        const i32 vertCount = (i32)verts.size();
        // Only the ORDINARY stream lands in this buffer. A model whose
        // emitters are all multi-texture leaves it empty and still has draws,
        // which is why `haveParticles` is decided by the draw list below
        // rather than by this count.
        UploadGrowing(*impl_->gfx_, impl_->particleServiceVB_, impl_->particleServiceVBSize_,
                      verts.data(), vertCount, sizeof(Vertex), 4096, 512 * 1024);
        if (vertCount > 0 || !sc2Verts.empty()) {
            partFrame.world = Matrix44f::identity();
            partFrame.view = viewMat;
            const f32 aspect = (Height() > 0) ? (f32)Width() / (f32)Height() : 1.0f;
            partFrame.projection = rs_.Pipeline().FrameCamera().ProjectionRH(aspect);
            partFrame.effectTime = rs_.Scene().GetAnimationTime() * 0.001f;
            partFrame.fog = DrawFog();
            partFrame.numLights = 0;
            partFrame.viewportRect = {(f32)Width(), (f32)Height(), 0.0f, 0.0f};
        }
        haveParticles = !partDraws.empty();
        // The Distortion pass draws the same geometry from the same buffer, so
        // it needs the same frame inputs.
        impl_->distortionParticleFrame_ = partFrame;
    }
#if WDX_ENABLE_D4
    if (d4Forward) {
        const std::vector<effects::D4WorldLight> locals = impl_->d4Shading_->LocalLights();
        d4Forward->BeginFrame(profiles::diablo4::D4GameForward::Pass::Forward, {d4GameVerts, d4GameTrailVerts, {}},
                              D4ModuleFrame(FrameCamera(), static_cast<i32>(Width()), static_cast<i32>(Height()),
                                            ActiveProfile().WorldScale(), FrameDisplayCurve().exposure,
                                            rs_.Scene().GetAnimationTime() * 0.001f,
                                            rs_.Settings().TextureAnisotropy(), locals,
                                            *impl_->d4Shading_->Game().History(), D4Rig(), impl_->frameD4Temporal_,
                                            impl_->d4Shading_->Game().BlueNoiseFor(impl_->frameD4Temporal_)));
    }
#endif

    // --- CPU vertex deforms: rebuild any geoset a solver drives this frame ---
    UploadGeosetDeforms();

    // --- Ribbons: build each actor's strips into its per-actor VB ---
    std::vector<RibbonDrawUnit> ribbonUnits;
    bls::FrameInputs ribbonFrame;
    if (drawEffects && rs_.Settings().ShowRibbons())
        PrepareRibbons(ribbonUnits, ribbonFrame);

    // --- Splats: each .m3 projector on the models in its box, and cut by the
    // grid's plane while it shows ---
    std::vector<SplatDrawUnit> splatUnits;
    bls::FrameInputs splatFrame;
    if (!impl_->mirrorPass_) {
        const f32 groundZ = physics::kGroundZ * ActiveProfile().WorldScale();
        PrepareSplats(splatUnits, splatFrame, groundZ,
                      rs_.Settings().ShowGrid() && FrameCamera().GetSource().z > groundZ);
    }

    // --- Corn (PopcornFX): tick + consolidate into the shared buffers ---
    // Taken whether or not effects draw: a frame with them off drops its step,
    // and never hands a later frame a backlog.
    const f32 cornDt = impl_->mirrorPass_ ? 0.0f : rs_.CornEffects().TakePendingDt();
    std::vector<corn_effects::CornDrawUnit> cornUnits;
    if (drawEffects && rs_.Settings().ShowParticles() && !impl_->mirrorPass_) {
        const f32 aspect = (Height() > 0) ? (f32)Width() / (f32)Height() : 1.0f;
        corn_effects::CornEffectsFrameInputs fi;
        fi.cmd = cmd;
        fi.view = rs_.Pipeline().FrameCamera().ViewLH();
        fi.projection = rs_.Pipeline().FrameCamera().ProjectionLH(aspect);
        fi.viewportRect = {(f32)Width(), (f32)Height(), 0.0f, 0.0f};
        fi.effectTime = rs_.Scene().GetAnimationTime() * 0.001f;
        fi.normalStrength = ActiveProfile().NormalStrength();
        fi.rtvFormat = SceneTargetFormat();
        fi.dsvFormat = impl_->depthStencilFormat_;
        fi.extraRtvCount = SceneExtraRtvFormats(fi.extraRtvFormats);
        fi.sceneDepth = impl_->frameSoftDepth_ != gfx::TextureHandle::Invalid ? impl_->frameSoftDepth_
                                                                               : impl_->frameCornDepth_;
        fi.lighting = impl_->cornLighting_;
        // Corn-fx sampler resources (.pkmm meshes, .pkvf vector fields, texture
        // texels) are resolved synchronously at bind time, so they read through
        // the content provider rather than the push-based AssetManager. Pushed
        // here rather than at scene creation because the host installs the
        // scene's provider AFTER CreateScene returns, and resolving it early
        // would force a throwaway internal provider into existence. By frame
        // time PumpAssetsViaProvider has already realised the same one, and the
        // setter early-outs when it hasn't changed.
        rs_.CornEffects().SetContentProvider(rs_.Scene().ActiveContentProvider());
        rs_.CornEffects().SetFrameInputs(fi);
        rs_.CornEffects().Simulate(cornDt);
        rs_.CornEffects().PrepareInterleavedDraws(cornUnits);
    }

    // --- Collect + sort entries (priorityPlane asc, distance back-to-front) ---
    // Under the M2 rule the two effect producers carry 12.1's keys as well:
    // a particle sorts inside its model at its emitter's point, a ribbon at
    // its model's distance alone.
    const auto& actors = rs_.Scene().Actors().All();
    auto m2ModelDist = [&](u32 handle) {
        const auto it = actors.find(handle);
        return it != actors.end() && it->second
                   ? render_detail::M2ModelDistance(*it->second, actors, *m2Sort)
                   : 0.0f;
    };
    auto m2ParticleKey = [&](const particle::EmitterDrawList& d) {
        render_detail::M2SortKey k;
        k.kind = render_detail::M2SortKey::Particle;
        k.model = d.model;
        k.key1 = m2ModelDist(d.model);
        k.key2 = sqDistTo(d.m2Sort.valid ? d.m2Sort.point : d.worldOrigin);
        k.blend = d.m2Sort.gxBlend;
        k.additive = d.m2Sort.additive;
        k.textureCount = 3;
        k.texture[0] = d.material.textureId;
        k.texture[1] = d.material.textureId2;
        k.texture[2] = d.material.textureId3;
        k.index = static_cast<u32>(d.emitterId);
        return k;
    };
    auto m2RibbonKey = [&](const RibbonDrawUnit& u) {
        render_detail::M2SortKey k;
        k.kind = render_detail::M2SortKey::Ribbon;
        k.model = u.actor ? u.actor->handle : 0;
        k.key1 = k.key2 = u.actor ? render_detail::M2ModelDistance(*u.actor, actors, *m2Sort) : 0.0f;
        k.additive = u.filterMode == FILTER_ADDITIVE || u.filterMode == FILTER_ADD_ALPHA;
        k.textureCount = 1;
        k.texture[0] = u.textureId;
        k.index = static_cast<u32>(u.emitterId);
        return k;
    };

    // StarCraft II's keys: planar depths, of the model's own node and of the
    // element (render_detail::Sc2SortKey).
    using render_detail::Sc2SortKey;
    const Vector3f forward = ViewForward(FrameCamera());
    const auto viewDepth = [&](const Vector3f& p) {
        return (p.x - camPos.x) * forward.x + (p.y - camPos.y) * forward.y + (p.z - camPos.z) * forward.z;
    };
    const auto originOf = [](const Matrix44f& m) { return Vector3f{m.data[3][0], m.data[3][1], m.data[3][2]}; };
    const auto sc2GeosetKey = [&](const render_detail::DrawItem& it) {
        Sc2SortKey k;
        const render_detail::RenderableView& v = *it.view;
        k.stage = it.hair == render_detail::HairPart::Core      ? Sc2SortKey::HairCore
                  : it.depthFill == bls::DepthFill::Depth       ? Sc2SortKey::DepthLay
                  : it.drawsFirst                               ? Sc2SortKey::DecalLit
                                                                : Sc2SortKey::Sorted;
        k.part = it.hair == render_detail::HairPart::Front ? 1 : 0;
        k.model = v.handle;
        k.index = static_cast<u32>(it.geoIdx);
        k.modelDepth = viewDepth(originOf(v.worldTransform));
        const usize g = static_cast<usize>(it.geoIdx);
        const bool posed = v.model && g < v.model->geosetSortPoints.size();
        k.elementDepth = viewDepth(posed ? whiteout::transform_point(v.model->geosetSortPoints[g], v.worldTransform)
                                         : render_detail::GeosetCentroidWS(v, (*v.geosets)[g]));
        return k;
    };
    const auto sc2EffectKey = [&](const Actor* owner, const Vector3f& point, u32 index, bool decalLit) {
        Sc2SortKey k;
        k.stage = decalLit ? Sc2SortKey::DecalLit : Sc2SortKey::Sorted;
        k.kind = Sc2SortKey::Effect;
        k.index = index;
        k.elementDepth = viewDepth(point);
        if (owner) {
            k.model = owner->handle;
            k.modelDepth = viewDepth(originOf(owner->ScaledWorldTransform()));
        }
        return k;
    };
    // A particle system sorts by the centre of its model's box.
    const auto sc2ParticleKey = [&](const particle::EmitterDrawList& d, u32 index, bool decalLit) {
        const Actor* owner = rs_.Scene().Actors().Find(d.model);
        Vector3f point = d.worldOrigin;
        if (owner && owner->bounds.valid) {
            const Vector3f &lo = owner->bounds.min, &hi = owner->bounds.max;
            point = whiteout::transform_point(
                {(lo.x + hi.x) * 0.5f, (lo.y + hi.y) * 0.5f, (lo.z + hi.z) * 0.5f}, owner->ScaledWorldTransform());
        }
        Sc2SortKey k = sc2EffectKey(owner, point, index, decalLit);
        if (d.sc2GroundFirst)
            k.modelDepth = k.elementDepth = FLT_MAX;
        return k;
    };

    // A StarCraft II heat haze takes its place in the queue: it bends what was
    // drawn before it and nothing after. Where the scene pass cannot be left
    // and resumed, the Distortion pass bends the finished scene with them all.
    std::vector<render_detail::DrawItem> hazeGeo;
    auto* haze = sc2Sort ? rs_.GetDistortionService() : nullptr;
    const Impl::ScenePassTargets& scenePass = impl_->frameScenePass_;
#if WDX_ENABLE_M3
    if (haze) {
        distortion::DistortionParams dp = haze->Params();
        dp.enabled = rs_.Settings().D3DistortionEnabled();
        dp.debugShowBuffer = rs_.Settings().D3DistortionDebugBuffer();
        dp.strength = profiles::sc2_heroes::M3StandardShading::kDistortionGain;
        dp.wideBuffer = true;
        dp.wc3Resolve = false;
        haze->SetParams(dp);
        if (!haze->IsEnabled() || dp.debugShowBuffer || impl_->mirrorPass_ || !impl_->frameDebug_.distortion ||
            impl_->distortionMirrorDst_ != gfx::TextureHandle::Invalid ||
            scenePass.colors[0] == gfx::TextureHandle::Invalid || scenePass.depth == gfx::TextureHandle::Invalid ||
            (scenePass.colorCount > 1 && !cmd->SupportsMrtLoad()))
            haze = nullptr;
    }
#else
    haze = nullptr;
#endif

    std::vector<render_detail::TransparentDraw> entries;
    entries.reserve((haveGeo ? geo.lists.transparent.size() : 0) + partDraws.size() +
                    ribbonUnits.size() + cornUnits.size() + splatUnits.size());
    if (haveGeo)
        for (u32 i = 0; i < geo.lists.transparent.size(); ++i)
            entries.push_back({geo.lists.transparent[i].sqDist,
                               geo.lists.transparent[i].priorityPlane,
                               render_detail::TransparentKind::Geoset, i,
                               geo.lists.transparent[i].m2});
    if (haveGeo && sc2Sort) {
        for (render_detail::TransparentDraw& e : entries)
            e.sc2 = sc2GeosetKey(geo.lists.transparent[e.unit]);
        if (haze)
            hazeGeo = std::exchange(geo.lists.distortion, {});
        for (u32 i = 0; i < hazeGeo.size(); ++i) {
            entries.push_back({hazeGeo[i].sqDist, hazeGeo[i].priorityPlane, render_detail::TransparentKind::Geoset, i});
            entries.back().sc2 = sc2GeosetKey(hazeGeo[i]);
            entries.back().haze = true;
        }
    }
    // A Diablo III DISTORTION emitter belongs to the Distortion pass, not to
    // this one — the same split refraction makes, one level lower. Its quads
    // carry a screen-space offset field, and drawing that here would paint the
    // field as if it were colour. Stashed rather than dropped, because unlike
    // refraction's the geometry is already in the shared particle VB and the
    // Distortion pass runs inside the same frame.
    impl_->distortionParticles_.clear();
    std::vector<particle::EmitterDrawList> screenParticles;
    if (haveParticles)
        for (u32 i = 0; i < partDraws.size(); ++i) {
            // A StarCraft II screen-space emitter draws into its own lists,
            // ahead of every transparent (RenderSc2ScreenParticles).
            if (partDraws[i].sc2ScreenLayer != renderer::sc2::Sc2ScreenLayer::None) {
                screenParticles.push_back(partDraws[i]);
                continue;
            }
            // Guarded because `material.d3` only names a complete type when the
            // Diablo III headers are in the build; with WDX_ENABLE_D3 off no
            // emitter can report that shading in the first place.
#if WDX_ENABLE_D3
            if (partDraws[i].material.Shading() == particle::ParticleShading::D3 &&
                partDraws[i].material.d3->distortion) {
                impl_->distortionParticles_.push_back(partDraws[i]);
                continue;
            }
#endif
#if WDX_ENABLE_M3
            // An SC2 emitter's DIS_ rows, likewise, or in their place here.
            if (sc2Sort && partDraws[i].material.Shading() == particle::ParticleShading::M3Surface) {
                const Sc2EffectRows rows = Sc2RowsOf(rs_.Scene().Actors().Find(partDraws[i].model),
                                                     partDraws[i].material.m3Surface,
                                                     partDraws[i].material.m3SurfaceCount);
                const auto enlist = [&](bool hazes) {
                    entries.push_back({sqDistTo(partDraws[i].worldOrigin), partDraws[i].priorityPlane,
                                       render_detail::TransparentKind::Particle, i});
                    entries.back().sc2 = sc2ParticleKey(partDraws[i], i, !hazes && rows.decalLit);
                    entries.back().haze = hazes;
                };
                if (rows.haze && !haze)
                    impl_->distortionParticles_.push_back(partDraws[i]);
                if (rows.haze && haze && rows.hazeFirst)
                    enlist(true);
                if (rows.colour || !rows.haze)
                    enlist(false);
                if (rows.haze && haze && !rows.hazeFirst)
                    enlist(true);
                continue;
            }
#endif
#if WDX_ENABLE_D4
            // And a Diablo IV one of the layers that move the scene
            // (RenderD4ScreenVectors), or a trail's later pass there, off the
            // strip its first one draws.
            if (const auto& d4 = partDraws[i].material.d4) {
                for (const auto& pass : d4->later) {
                    particle::EmitterDrawList& dl = impl_->distortionParticles_.emplace_back(partDraws[i]);
                    dl.material.d4 = pass;
                    dl.priorityPlane = profiles::diablo4::D4TransparentPlane(pass->block);
                }
                if (profiles::diablo4::D4VectorLayerOf(d4->block.layer) != profiles::diablo4::D4VectorLayer::None) {
                    impl_->distortionParticles_.push_back(partDraws[i]);
                    continue;
                }
            }
#endif
#if WDX_ENABLE_D3
            if (phase15Apart &&
                render_detail::D3RankOfPlane(partDraws[i].priorityPlane) == rank15) {
                layerParticles.push_back(i);
                continue;
            }
#endif
            entries.push_back({sqDistTo(partDraws[i].worldOrigin), partDraws[i].priorityPlane,
                               render_detail::TransparentKind::Particle, i});
            if (m2Sort)
                entries.back().m2 = m2ParticleKey(partDraws[i]);
            if (sc2Sort)
                entries.back().sc2 = sc2ParticleKey(partDraws[i], i, false);
        }
    impl_->distortionRibbons_.clear();
    impl_->distortionRibbonFrame_ = ribbonFrame;
    for (u32 i = 0; i < ribbonUnits.size(); ++i) {
#if WDX_ENABLE_M3
        const bool hazes = DisplacementStrip(ribbonUnits[i]);
        if (hazes && !haze) {
            impl_->distortionRibbons_.push_back(ribbonUnits[i]);
            continue;
        }
#else
        const bool hazes = false;
#endif
        entries.push_back({sqDistTo(ribbonUnits[i].origin), ribbonUnits[i].priorityPlane,
                           render_detail::TransparentKind::Ribbon, i});
        if (m2Sort)
            entries.back().m2 = m2RibbonKey(ribbonUnits[i]);
        if (sc2Sort) {
            bool decalLit = false;
#if WDX_ENABLE_M3
            decalLit = ribbonUnits[i].m3Surface >= 0 && Sc2RowsOf(ribbonUnits[i].actor, ribbonUnits[i].m3Surface, 1).decalLit;
#endif
            // The file's particles come before its ribbons.
            entries.back().sc2 = sc2EffectKey(ribbonUnits[i].actor, ribbonUnits[i].origin,
                                              static_cast<u32>(partDraws.size()) + i, decalLit);
            entries.back().haze = hazes;
        }
    }
    for (u32 i = 0; i < splatUnits.size(); ++i) {
        entries.push_back({sqDistTo(splatUnits[i].origin), splatUnits[i].priorityPlane,
                           render_detail::TransparentKind::Splat, i});
        entries.back().sc2.stage = Sc2SortKey::Splat;
        entries.back().sc2.index = i;
    }
    for (u32 i = 0; i < cornUnits.size(); ++i) {
        Vector3f origin = {0, 0, 0};
        const Actor* owner = rs_.Scene().Actors().Find(cornUnits[i].model);
        if (owner)
            origin = whiteout::transform_point({0, 0, 0}, owner->worldTransform);
        entries.push_back(
            {sqDistTo(origin), cornUnits[i].priorityPlane, render_detail::TransparentKind::Corn, i});
        entries.back().cornOrder = cornUnits[i].drawOrder;
        if (sc2Sort)
            entries.back().sc2 =
                sc2EffectKey(owner, origin, static_cast<u32>(partDraws.size() + ribbonUnits.size()) + i, false);
    }
    // The game's lists 14 and 15 come after the opaque ones and the reflections,
    // before the transparents (`sub_102970590`).
    if (!screenParticles.empty())
        RenderSc2ScreenParticles(screenParticles, partFrame);
    bool layerPending = false;
#if WDX_ENABLE_D3
    if (impl_->frameD3Phase15_ == Impl::D3Phase15::Projected &&
        (!layerGeo.empty() || !layerParticles.empty()))
        layerPending = DrawD3ProjectedLayer(layerGeo, geo, partDraws, layerParticles, partFrame);
#endif
    if (entries.empty() && !layerPending)
        return;
    if (m2Sort) {
        std::stable_sort(entries.begin(), entries.end(), render_detail::M2TransparentDrawOrder);
        render_detail::M2RegroupAdditive(entries);
    } else if (sc2Sort) {
        std::stable_sort(entries.begin(), entries.end(), render_detail::Sc2TransparentDrawOrder);
    } else {
        std::sort(entries.begin(), entries.end(), render_detail::TransparentDrawOrder);
    }

    // --- Dispatch in sorted order ---
    // The interleave is the most fragile behaviour in the renderer, so the
    // trace records the queue position of every entry, from all five
    // producers, in submit order (G1).
    auto& traceCtx = debug::DrawTraceRecorder::Instance().Context();
    // The layer goes onto the ground in phase 15's place: after every plane
    // below its rank, before every one above.
    auto composite = [&] {
#if WDX_ENABLE_D3
        WDX_GPU_ZONE(cmd, "ProjectedLayer");
        const f32 aspect = (Height() > 0) ? (f32)Width() / (f32)Height() : 1.0f;
        gfx::Format extra[3];
        const u32 extraCount = SceneExtraRtvFormats(extra);
        impl_->d3Projected_->Composite(
            cmd, FrameCamera().GetViewMatrix() * FrameCamera().ProjectionRH(aspect),
            impl_->frameD3Projector_, SceneTargetFormat(), extraCount, extra,
            impl_->depthStencilFormat_);
#endif
        layerPending = false;
    };
    // One haze: into the buffer, tested against the scene's depth, then the
    // scene so far bent through it. Past kMaxHazes, each of which copies the
    // screen twice, the rest bend the finished scene together.
    constexpr u32 kMaxHazes = 8;
    u32 hazes = 0;
    const auto drawHaze = [&](const render_detail::TransparentDraw& e) {
        using render_detail::TransparentKind;
        if (hazes++ >= kMaxHazes) {
            if (e.kind == TransparentKind::Geoset)
                geo.lists.distortion.push_back(hazeGeo[e.unit]);
            else if (e.kind == TransparentKind::Particle)
                impl_->distortionParticles_.push_back(partDraws[e.unit]);
            else
                impl_->distortionRibbons_.push_back(ribbonUnits[e.unit]);
            return;
        }
        WDX_GPU_ZONE(cmd, "Haze");
        pass.Finish(geoCtx);
        cmd->EndRenderPass();
        const gfx::TextureHandle buffer = haze->BeginBuffer(cmd, Width(), Height(), SceneTargetFormat());
        if (buffer != gfx::TextureHandle::Invalid) {
            cmd->BeginRenderPassLoad(buffer, scenePass.depth, 1.0f, 0, /*loadDepth=*/true);
            cmd->SetViewport({0, 0, static_cast<f32>(Width()), static_cast<f32>(Height()), 0, 1});
            if (e.kind == TransparentKind::Geoset) {
                core::PassContext ctx = geoCtx;
                ctx.pass = core::PassSlot::Distortion;
                shading::SurfacePass hazePass(impl_->shadingModels_);
                hazePass.Submit(hazeGeo[e.unit], ctx, geo);
                hazePass.Finish(ctx);
            } else if (e.kind == TransparentKind::Particle) {
                DrawParticleEmitter(partDraws[e.unit], partFrame, /*distortionTarget=*/true);
            } else {
                DrawRibbonStrip(ribbonUnits[e.unit], ribbonFrame, /*distortionTarget=*/true);
            }
            cmd->EndRenderPass();
            haze->MarkWritten();
            distortion::DistortionFrameInputs fi;
            fi.sceneColor = scenePass.colors[0];
            fi.sceneFormat = fi.outputFormat = SceneTargetFormat();
            fi.width = Width();
            fi.height = Height();
            haze->Run(cmd, fi);
        }
        ResumeScenePass();
    };
    for (u32 ei = 0; ei < entries.size(); ++ei) {
        const auto& e = entries[ei];
#if WDX_ENABLE_D3
        if (layerPending && render_detail::D3RankOfPlane(e.priorityPlane) > rank15)
            composite();
#endif
        if (debug::DrawTraceEnabled()) {
            traceCtx = {.pass = debug::TracePassSlot::TransparentScene,
                        .producer = static_cast<debug::TraceProducer>(e.kind),
                        .sortOrder = (i32)ei,
                        .sqDist = e.sqDist,
                        .priorityPlane = e.priorityPlane};
            if (e.haze)
                traceCtx.pass = debug::TracePassSlot::Distortion;
        }
        if (e.haze) {
            drawHaze(e);
            continue;
        }
        switch (e.kind) {
        case render_detail::TransparentKind::Geoset:
            traceCtx.underWater = static_cast<u8>(geo.lists.transparent[e.unit].underWater);
            traceCtx.depthFill = static_cast<u8>(geo.lists.transparent[e.unit].depthFill);
            pass.Submit(geo.lists.transparent[e.unit], geoCtx, geo);
            break;
        case render_detail::TransparentKind::Particle:
            DrawParticleEmitter(partDraws[e.unit], partFrame);
            break;
        case render_detail::TransparentKind::Ribbon:
            DrawRibbonStrip(ribbonUnits[e.unit], ribbonFrame);
            break;
        case render_detail::TransparentKind::Splat:
            DrawSplat(splatUnits[e.unit], splatFrame);
            break;
        case render_detail::TransparentKind::Corn:
            // Corn draws have no producer-level hook — DrawCornSlice is inside
            // the cornflakes backend — so the queue records the entry itself.
            // Without it the kind histogram would lose a quarter of the
            // interleave and the loss would be invisible in a re-recorded
            // baseline.
            if (debug::DrawTraceEnabled()) {
                debug::TraceDraw d;
                d.shadingModel = static_cast<u8>(debug::TraceShadingModel::None);
                d.actor.rootActor =
                    debug::TraceRootOrdinal(rs_.Scene().Actors().All(), cornUnits[e.unit].model);
                d.actor.emitterId = cornUnits[e.unit].emitterId;
                d.submesh = (i32)e.unit;
                // One slice is a whole emitter's batch, so the counts are what
                // says how much of the cloud drew; `layer` carries its
                // sub-draws, one per (layer, renderer) of the effect.
                const auto counts = rs_.CornEffects().CountsOfSlice(cornUnits[e.unit].slice);
                d.vertexCount = counts.vertices;
                d.indexCount = counts.indices;
                d.layer = static_cast<i32>(counts.draws);
                debug::RecordProducerDraw(d);
            }
            rs_.CornEffects().DrawCornSlice(cornUnits[e.unit].slice);
            if (cornUnits[e.unit].distorts)
                impl_->distortionCorn_.push_back(cornUnits[e.unit].slice);
            break;
        }
    }
    if (layerPending)
        composite();
    pass.Finish(geoCtx);
    traceCtx = {};
}

#if WDX_ENABLE_D3
bool RenderPipeline::DrawD3ProjectedLayer(const std::vector<render_detail::DrawItem>& layerGeo,
                                          const render_detail::CollectedDrawLists& lists,
                                          const std::vector<particle::EmitterDrawList>& partDraws,
                                          const std::vector<u32>& layerParticles,
                                          const bls::FrameInputs& partFrame) {
    // `Render_DrawProjectedLayerPrepass` (W:0x7452D0): the scene pass pauses,
    // the phase draws into the layer from the projector, and the pass resumes
    // with everything it had.
    auto* cmd = impl_->gfx_->GetImmediateContext();
    cmd->EndRenderPass();
    bool drawn = false;
    if (impl_->d3Projected_->Begin(cmd, impl_->depthStencilFormat_)) {
        WDX_GPU_ZONE(cmd, "ProjectedLayerDraws");
        const auto& pj = impl_->frameD3Projector_;
        constexpr u32 kSize = profiles::diablo3::D3ProjectedLayer::kSize;
        core::PassContext ctx;
        ctx.pass = core::PassSlot::TransparentScene;
        ctx.cameraPos = pj.eye;
        ctx.viewportWidth = kSize;
        ctx.viewportHeight = kSize;
        ctx.view = pj.view;
        ctx.projection = pj.projection;
        ctx.profile = &ActiveProfile();
        ctx.debug = impl_->frameDebug_;
        ctx.debugTarget = impl_->frameDebugTarget_;
        SetShadowInputs(ctx);
        bls::FrameInputs frame = partFrame;
        frame.view = pj.view;
        frame.projection = pj.projection;

        // The phase sorts on priority alone (`sub_745AF0`), then submission
        // order, a system after the surfaces of its priority.
        struct Draw {
            i32 priority;
            bool particle;
            u32 index;
        };
        std::vector<Draw> order;
        order.reserve(layerGeo.size() + layerParticles.size());
        for (u32 i = 0; i < layerGeo.size(); ++i)
            order.push_back({render_detail::D3PriorityOfPlane(layerGeo[i].key.priorityPlane), false, i});
        for (u32 i : layerParticles)
            order.push_back({render_detail::D3PriorityOfPlane(partDraws[i].priorityPlane), true, i});
        std::stable_sort(order.begin(), order.end(),
                         [](const Draw& a, const Draw& b) { return a.priority < b.priority; });

        auto& traceCtx = debug::DrawTraceRecorder::Instance().Context();
        shading::SurfacePass pass(impl_->shadingModels_);
        impl_->inD3Layer_ = true;
        for (u32 k = 0; k < order.size(); ++k) {
            traceCtx = {.pass = debug::TracePassSlot::ProjectedLayer,
                        .producer = order[k].particle ? debug::TraceProducer::Particle
                                                      : debug::TraceProducer::Geoset,
                        .sortOrder = static_cast<i32>(k)};
            if (order[k].particle)
                DrawParticleEmitter(partDraws[order[k].index], frame);
            else
                pass.Submit(layerGeo[order[k].index], ctx, lists);
        }
        pass.Finish(ctx);
        impl_->inD3Layer_ = false;
        traceCtx = {};
        impl_->d3Projected_->End(cmd);
        drawn = true;
    }
    cmd->BeginRenderPassLoadMrt(impl_->frameSceneColors_.data(), impl_->frameSceneColorCount_,
                                impl_->frameSceneDepth_, /*loadDepth=*/true);
    cmd->SetViewport({0, 0, (f32)Width(), (f32)Height(), 0, 1});
    return drawn;
}
#endif

} // namespace whiteout::flakes::renderer
