#include "renderer/profiles/diablo4/d4_game_forward.h"

#include "renderer/assets/texture_asset_manager.h"
#include "renderer/effects/d4_effect_light.h"
#include "renderer/model/model_instance.h"
#include "renderer/particle/d4/d4_emitter.h"
#include "renderer/particle/output/particle_draw.h"
#include "renderer/profiles/diablo4/d4_game_display.h"
#include "renderer/profiles/diablo4/d4_game_gbuffer.h"
#include "renderer/profiles/diablo4/d4_game_lights.h"
#include "renderer/profiles/diablo4/d4_game_programs.h"
#include "renderer/profiles/diablo4/d4_retail_programs.h"
#include "renderer/profiles/diablo4/d4_standard_shading.h"
#include "renderer/profiles/diablo4/d4_surface_table.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <tuple>

namespace whiteout::flakes::renderer::profiles::diablo4 {

namespace {

using particle::D4GameDecal;
using particle::D4GameParticleVertex;
using particle::D4GameRecord;
using particle::D4GameTrailVertex;

// The game's VBFormat for the record, element n at location n
// (kD4RetailGameStreams).
const gfx::InputElement kRecordElements[] = {
    {.semantic = "POSITION", .format = gfx::Format::R32G32B32A32_FLOAT, .offset = offsetof(D4GameParticleVertex, corner)},
    {.semantic = "COLOR", .format = gfx::Format::R8G8B8A8_UNORM, .offset = offsetof(D4GameParticleVertex, color0)},
    {.semantic = "COLOR", .semanticIndex = 1, .format = gfx::Format::R8G8B8A8_UNORM,
     .offset = offsetof(D4GameParticleVertex, color1)},
    {.semantic = "TEXCOORD", .semanticIndex = 0, .format = gfx::Format::R16G16_FLOAT, .offset = 24},
    {.semantic = "TEXCOORD", .semanticIndex = 1, .format = gfx::Format::R16G16_FLOAT, .offset = 28},
    {.semantic = "TEXCOORD", .semanticIndex = 2, .format = gfx::Format::R16G16_FLOAT, .offset = 32},
    {.semantic = "TEXCOORD", .semanticIndex = 3, .format = gfx::Format::R16G16_FLOAT, .offset = 36},
    {.semantic = "TEXCOORD", .semanticIndex = 4, .format = gfx::Format::R16G16_FLOAT, .offset = 40},
    {.semantic = "TEXCOORD", .semanticIndex = 5, .format = gfx::Format::R16G16_FLOAT, .offset = 44},
    {.semantic = "TEXCOORD", .semanticIndex = 6, .format = gfx::Format::R16G16_FLOAT, .offset = 48},
    {.semantic = "TEXCOORD", .semanticIndex = 7, .format = gfx::Format::R16G16_FLOAT, .offset = 52},
    {.semantic = "TEXCOORD", .semanticIndex = 8, .format = gfx::Format::R8G8B8A8_SNORM,
     .offset = offsetof(D4GameParticleVertex, frame)},
    {.semantic = "TEXCOORD", .semanticIndex = 9, .format = gfx::Format::R32G32B32A32_FLOAT,
     .offset = offsetof(D4GameParticleVertex, at)},
    {.semantic = "TEXCOORD", .semanticIndex = 10, .format = gfx::Format::R32G32B32A32_FLOAT,
     .offset = offsetof(D4GameParticleVertex, t10)},
    {.semantic = "TEXCOORD", .semanticIndex = 11, .format = gfx::Format::R32G32B32A32_FLOAT,
     .offset = offsetof(D4GameParticleVertex, t11)},
    {.semantic = "TEXCOORD", .semanticIndex = 12, .format = gfx::Format::R32G32_FLOAT,
     .offset = offsetof(D4GameParticleVertex, t12)},
};
static_assert(offsetof(D4GameParticleVertex, uv) == 24 && offsetof(D4GameParticleVertex, frame) == 56);

// The trail's and rope's (Trail_Submit's 48-byte vertex), element n at location n.
const gfx::InputElement kTrailElements[] = {
    {.semantic = "POSITION", .format = gfx::Format::R32G32B32_FLOAT, .offset = offsetof(D4GameTrailVertex, position)},
    {.semantic = "NORMAL", .format = gfx::Format::R8G8B8A8_SNORM, .offset = offsetof(D4GameTrailVertex, normal)},
    {.semantic = "COLOR", .format = gfx::Format::R8G8B8A8_UNORM, .offset = offsetof(D4GameTrailVertex, color0)},
    {.semantic = "COLOR", .semanticIndex = 1, .format = gfx::Format::R8G8B8A8_UNORM,
     .offset = offsetof(D4GameTrailVertex, color1)},
    {.semantic = "TEXCOORD", .semanticIndex = 0, .format = gfx::Format::R16G16_FLOAT,
     .offset = offsetof(D4GameTrailVertex, uv)},
    {.semantic = "TEXCOORD", .semanticIndex = 1, .format = gfx::Format::R32G32B32A32_FLOAT,
     .offset = offsetof(D4GameTrailVertex, values)},
    {.semantic = "TANGENT", .format = gfx::Format::R8G8B8A8_SNORM, .offset = offsetof(D4GameTrailVertex, tangent)},
};
static_assert(offsetof(D4GameTrailVertex, values) == 28 && offsetof(D4GameTrailVertex, tangent) == 44);

// A decal's rows at the pixel stage's b2; the rest of its record is its instance's.
using DecalRows = std::array<Vector4f, kD4DecalRows>;
static_assert(sizeof(DecalRows) == offsetof(D4GameDecal, world));

D4ParticleTargets GBufferTargets() {
    D4ParticleTargets t{.rtv = D4GameGBuffer::kFormats[0],
                        .extraCount = D4GameGBuffer::kTargets - 1,
                        .dsv = D4GameGBuffer::kDepthFormat};
    for (u32 i = 1; i < D4GameGBuffer::kTargets; ++i)
        t.extra[i - 1] = D4GameGBuffer::kFormats[i];
    return t;
}

gfx::TextureHandle Texel(gfx::IGFXDevice& dev, const f32 (&v)[4]) {
    gfx::TextureDesc td{};
    td.width = td.height = 1;
    td.format = gfx::Format::R32G32B32A32_FLOAT;
    return dev.CreateTexture(td, v);
}

f32 AsFloat(u32 bits) {
    f32 f;
    std::memcpy(&f, &bits, 4);
    return f;
}

template <class T>
bool Write(gfx::IGFXDevice& dev, gfx::BufferHandle b, const T& rows) {
    void* p = dev.MapBuffer(b);
    if (!p)
        return false;
    std::memcpy(p, &rows, sizeof(rows));
    dev.UnmapBuffer(b);
    return true;
}

// CBLights as the forward pass lays them (nodes/vfx/forward_lighting.slang):
// the sun, the effects' lights listed, and their counts at 738..740.
void FillLights(D4CbLights& cb, const Matrix44f& view, const D4LightRig& rig,
                std::span<const effects::D4WorldLight> locals) {
    const Vector3f& s = rig.sunDir;
    const auto& m = view.data;
    Vector3f d{s.x * m[0][0] + s.y * m[1][0] + s.z * m[2][0], s.x * m[0][1] + s.y * m[1][1] + s.z * m[2][1],
               s.x * m[0][2] + s.y * m[1][2] + s.z * m[2][2]};
    const f32 len = std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z);
    if (len > 0.0f)
        d = {d.x / len, d.y / len, d.z / len};
    cb[160] = {-d.x, -d.y, -d.z, 0.0f};
    cb[162] = {rig.sunColor.x, rig.sunColor.y, rig.sunColor.z, 1.0f};
    // No cascades: identity frames and closed windows, which the shadow's
    // floor (CBStatic 53.y) leaves the sun whole over.
    for (u32 k = 0; k < 2; ++k) {
        cb[165 + 4 * k] = {1.0f, 0.0f, 0.0f, 0.0f};
        cb[166 + 4 * k] = {0.0f, 1.0f, 0.0f, 0.0f};
        cb[167 + 4 * k] = {0.0f, 0.0f, 1.0f, 0.0f};
        cb[168 + 4 * k] = {0.0f, 0.0f, 0.0f, 1.0f};
    }
    // The programs read 32 of each: the rows past them (327 on, 607 on) are
    // the dimming lights', which this list leaves off (739.x, 740.x, 740.w).
    constexpr u32 kMaxPoints = 32, kMaxSpots = 32;
    u32 points = 0, spots = 0, capsules = 0;
    for (const effects::D4WorldLight& l : locals) {
        const bool spot = l.params.type == 2, capsule = l.params.type == 3;
        if ((spot && spots == kMaxSpots) || (capsule && capsules == 1) || (!spot && !capsule && points == kMaxPoints))
            continue;
        switch (D4PackLight(cb, l, view, spot ? spots : points)) {
        case D4LightKind::Point: ++points; break;
        case D4LightKind::Spot: ++spots; break;
        case D4LightKind::Capsule: ++capsules; break;
        case D4LightKind::None: break;
        }
    }
    cb[738] = {AsFloat(1), 0.0f, 0.0f, AsFloat(points)};
    cb[739] = {0.0f, 0.0f, 0.0f, AsFloat(spots)};
    cb[740] = {0.0f, 0.0f, AsFloat(capsules), 0.0f};
}

} // namespace

bool D4GameForward::PsoKey::operator<(const PsoKey& o) const {
    const auto tie = [](const PsoKey& k) {
        return std::tie(k.vs, k.ps, k.shader, k.pass, k.record, k.targets.rtv, k.targets.dsv, k.targets.extraCount,
                        k.targets.extra[0], k.targets.extra[1], k.targets.extra[2], k.gbuffer, k.decalStencil,
                        k.twoSided, k.mirrored);
    };
    static_assert(gfx::GraphicsPipelineDesc::kMaxExtraColorAttachments == 3);
    return tie(*this) < tie(o);
}

D4GameForward::D4GameForward(std::function<gfx::IGFXDevice*()> device, D4RetailPrograms& module,
                             const D4GameLights& lights, const D4GameDisplay& display)
    : device_(std::move(device)), module_(module), lights_(lights), display_(display), boxes_(device_) {}

D4GameForward::~D4GameForward() = default;

bool D4GameForward::Init() {
    if (initTried_)
        return cbStatic_ != gfx::BufferHandle::Invalid;
    auto* dev = device_();
    if (!dev || !module_.Available())
        return false;
    initTried_ = true;
    const auto cb = [&](usize size, u32 slots) {
        return dev->CreateBuffer({.size = size,
                                  .usage = gfx::BufferUsage::Constant | gfx::BufferUsage::CpuWritable,
                                  .ringSlotsHint = slots});
    };
    cbStatic_ = cb(sizeof(D4CbStatic), 0);
    cbLights_ = cb(sizeof(D4CbLights), 0);
    cbDraw_ = cb(sizeof(D4ModuleDrawCb), 2048);
    cbDecal_ = cb(sizeof(DecalRows), 2048);
    zero_ = Texel(*dev, {0.0f, 0.0f, 0.0f, 0.0f});
    {
        gfx::TextureDesc td{};
        td.width = td.height = 1;
        td.arraySize = 6;
        td.isCube = true;
        td.format = gfx::Format::R32G32B32A32_FLOAT;
        const f32 faces[6 * 4] = {};
        zeroCube_ = dev->CreateTexture(td, faces);
    }
    ones_ = Texel(*dev, {1.0f, 1.0f, 1.0f, 1.0f});
    // No fog: nothing scattered in, everything let through.
    const f32 clear[4] = {0.0f, 0.0f, 0.0f, 1.0f};
    volume_ = dev->CreateVolumeTexture(
        {.width = 1, .height = 1, .depth = 1, .format = gfx::Format::R32G32B32A32_FLOAT}, clear);
    // As the G-buffer pass binds them: the blue noise at its mean, no terrain's pigment.
    meanNoise_ = Texel(*dev, {0.5f, 0.5f, 0.5f, 0.5f});
    pigment_ = Texel(*dev, {0.0f, 0.0f, 0.0f, 1.0f});
    return true;
}

void D4GameForward::ReleaseGpu() {
    auto* dev = device_();
    if (!dev || !initTried_)
        return;
    for (auto& [key, pso] : pipelines_)
        dev->Destroy(pso);
    pipelines_.clear();
    for (auto& [id, s] : samplers_)
        dev->Destroy(s);
    samplers_.clear();
    boxes_.ReleaseGpu();
    for (gfx::BufferHandle* b : {&cbStatic_, &cbDraw_, &cbLights_, &cbDecal_}) {
        dev->Destroy(*b);
        *b = gfx::BufferHandle::Invalid;
    }
    for (gfx::TextureHandle* t : {&exposure_, &zero_, &zeroCube_, &ones_, &volume_, &noise_, &meanNoise_, &pigment_}) {
        dev->Destroy(*t);
        *t = gfx::TextureHandle::Invalid;
    }
    for (Records& r : records_) {
        r.billboards.Release(*dev);
        r.trails.Release(*dev);
        r.decals.clear();
        r.ready = false;
    }
    exposureValue_ = -1.0f;
    initTried_ = false;
}

D4GameForward::Pass D4GameForward::PassOf(particle::D4Stage stage) {
    switch (stage) {
    case particle::D4Stage::Ripples: return Pass::Ripples;
    case particle::D4Stage::GBuffer: return Pass::GBuffer;
    case particle::D4Stage::SceneDecals: return Pass::Decals;
    case particle::D4Stage::Transparent: break;
    }
    return Pass::Forward;
}

bool D4GameForward::Carries(const D4ParticleMaterial& m) {
    if (!m.game || !D4ReadsEffectRecord(m.game->family) || !Init())
        return false;
    // A decal's box is placed by its instance; the others' record is a stream.
    const u8 reads = m.game->family == D4Family::Decal ? kD4RetailReadsInstance : kD4RetailGameStreams;
    D4RetailPrograms::Pair pair;
    const D4RetailMiss miss = module_.Find(m.game->vsProgram, m.game->psProgram, pair);
    if (miss == D4RetailMiss::None && (pair.vs->flags & reads) != 0)
        return true;
    // Route A draws the two families it has programs for.
    if (m.game->family == D4Family::VfxParticle || m.game->family == D4Family::VfxTrail)
        return false;
    return Refuse(m.game.get(), miss != D4RetailMiss::None ? D4RetailMissName(miss) : "it reads no record");
}

void D4GameForward::BeginFrame(Pass pass, const Streams& streams, const Frame& frame) {
    const auto& [billboards, trails, decals] = streams;
    Records& records = RecordsOf(pass);
    records.ready = false;
    if (!Init())
        return;
    auto* dev = device_();
    frame_ = frame;
    records.decals.assign(decals.begin(), decals.end());
    if (!billboards.empty() &&
        !records.billboards.Upload<D4GameParticleVertex>(*dev, static_cast<i32>(billboards.size()), 4096,
                                                         [&](D4GameParticleVertex* d) {
                                                             std::memcpy(d, billboards.data(), billboards.size_bytes());
                                                         }))
        return;
    if (!trails.empty() && !records.trails.Upload<D4GameTrailVertex>(*dev, static_cast<i32>(trails.size()), 4096,
                                                                     [&](D4GameTrailVertex* d) {
                                                                         std::memcpy(d, trails.data(),
                                                                                     trails.size_bytes());
                                                                     }))
        return;

    Matrix44f view = frame.view, projection = frame.projection;
    Matrix44f prevView = frame.prevView, prevProjection = frame.prevProjection;
    D4ToGameUnits(view, projection, frame.units);
    D4ToGameUnits(prevView, prevProjection, frame.units);
    gameView_ = {view, projection, prevView, prevProjection, static_cast<f32>(frame.width),
                 static_cast<f32>(frame.height), frame.rig.sunDir, frame.rig.sunTint, frame.rig.sunIntensity,
                 frame.rig.timeOfDay, frame.temporal};
    D4CbStatic statics{};
    FillD4GameLightStatic(statics, gameView_, 1.0f, false);
    // [inferred] CBStatic 1: the clock.
    statics[1] = {frame.time, 0.0f, 0.0f, 0.0f};
    // [inferred] CBStatic 57: the facing a camera-facing particle turns by,
    // the camera's quad frame (`ParticleSystem_ApplyFacing_q`'s facing 0).
    const Vector3f right{view.data[0][0], view.data[1][0], view.data[2][0]};
    const Vector3f up{view.data[0][1], view.data[1][1], view.data[2][1]};
    const Vector3f forward{-view.data[0][2], -view.data[1][2], -view.data[2][2]};
    const particle::d4::Quat q = particle::d4::MakeFacingView(right, up, forward).quad;
    statics[57] = {q.x, q.y, q.z, q.w};
    D4CbLights lights{};
    FillLights(lights, frame.view, frame.rig, frame.locals);
    frame_.locals = {};
    if (!Write(*dev, cbStatic_, statics) || !Write(*dev, cbLights_, lights))
        return;

    if (frame.exposure != exposureValue_) {
        dev->Destroy(exposure_);
        const f32 e[4] = {frame.exposure, frame.exposure, frame.exposure, frame.exposure};
        exposure_ = Texel(*dev, e);
        exposureValue_ = frame.exposure;
    }
    if (frame.anisotropy != samplerAnisotropy_) {
        for (auto& [id, s] : samplers_)
            dev->Destroy(s);
        samplers_.clear();
        samplerAnisotropy_ = frame.anisotropy;
    }
    records.ready = true;
}

gfx::PipelineHandle D4GameForward::PipelineFor(const PsoKey& key, const D4GameMaterial& m, gfx::ShaderHandle vs,
                                               gfx::ShaderHandle ps, u8 vsFlags) {
    if (const auto it = pipelines_.find(key); it != pipelines_.end())
        return it->second;
    gfx::GraphicsPipelineDesc desc{};
    desc.vs = vs;
    desc.ps = ps;
    if (key.gbuffer) {
        D4GameGBuffer::FillGBufferStates(desc, m, key.mirrored, key.twoSided);
    } else {
        D4GameGBuffer::FillPassStates(desc, m, key.mirrored, key.twoSided);
        desc.blend = D4PassBlend(m.blends[0]);
        desc.rtvFormat = key.targets.rtv;
        desc.dsvFormat = key.targets.dsv;
        for (u32 i = 0; i < gfx::GraphicsPipelineDesc::kMaxExtraColorAttachments; ++i)
            desc.extraRtvFormats[i] = key.targets.extra[i];
        desc.extraRtvCount = key.targets.extraCount;
        desc.extraColorWrite = false;
        // The ripples' field has no depth.
        if (key.targets.dsv == gfx::Format::Unknown)
            desc.depthStencil.depthTest = desc.depthStencil.depthWrite = false;
    }
    std::vector<gfx::InputElement> model;
    switch (key.record) {
    case D4GameRecord::Billboard:
        desc.inputLayout = kRecordElements;
        desc.inputSlotStrides[0] = sizeof(D4GameParticleVertex);
        break;
    case D4GameRecord::Trail:
        desc.inputLayout = kTrailElements;
        desc.inputSlotStrides[0] = sizeof(D4GameTrailVertex);
        break;
    case D4GameRecord::Decal:
        // Its box's inner faces, which a camera inside it still sees.
        desc.rasterizer.cull = gfx::CullMode::Front;
        if (key.decalStencil)
            desc.depthStencil.stencilReadMask = key.decalStencil;
        [[fallthrough]];
    case D4GameRecord::None:
        model = D4GameGBuffer::ModelInput(vsFlags, desc);
        desc.inputLayout = model;
        break;
    }
    const gfx::PipelineHandle pso = device_()->CreateGraphicsPipeline(desc);
    return pipelines_[key] = pso;
}

gfx::SamplerHandle D4GameForward::SamplerFor(i32 engineId) {
    if (const auto it = samplers_.find(engineId); it != samplers_.end())
        return it->second;
    return samplers_[engineId] = device_()->CreateSampler(D4SamplerDesc(engineId, frame_.anisotropy));
}

bool D4GameForward::Refuse(const void* key, const char* why, const char* shader) {
    if (!refused_.insert(key).second)
        return false;
    if (shader)
        std::fprintf(stderr, "[d4] forward module: leaves a '%s' surface (%s)\n", shader, why);
    else
        std::fprintf(stderr, "[d4] forward module: a particle material draws nothing (%s)\n", why);
    return false;
}

void D4GameForward::BindStage(gfx::IGFXCommandList* cmd, gfx::ShaderStage stage, const D4RetailSlot& slot,
                              const std::vector<D4GameTexture>& kinds, std::span<const gfx::TextureHandle> snos,
                              const std::vector<i32>& samplers, gfx::TextureHandle sceneDepth) {
    for (u32 t = 0; t < kD4RetailTextureRegisters; ++t) {
        if ((slot.textures >> t & 1u) == 0)
            continue;
        gfx::TextureHandle h = gfx::TextureHandle::Invalid;
        switch (t < kinds.size() ? kinds[t].kind : D4GameTexture::Kind::None) {
        case D4GameTexture::Kind::Exposure: h = exposure_; break;
        case D4GameTexture::Kind::SceneDepth: h = sceneDepth != gfx::TextureHandle::Invalid ? sceneDepth : ones_; break;
        case D4GameTexture::Kind::Volume: h = volume_; break;
        case D4GameTexture::Kind::BlueNoise:
            h = frame_.blueNoise != gfx::TextureHandle::Invalid ? frame_.blueNoise : meanNoise_;
            break;
        case D4GameTexture::Kind::Pigment: h = pigment_; break;
        case D4GameTexture::Kind::SplitSum: h = lights_.SplitSum(); break;
        case D4GameTexture::Kind::Environment:
            h = lights_.Environment() != gfx::TextureHandle::Invalid ? lights_.Environment() : zeroCube_;
            break;
        case D4GameTexture::Kind::LocalProbe: h = zeroCube_; break;
        // [my call] No level: the actor stands on walkable ground.
        case D4GameTexture::Kind::Navmesh: h = ones_; break;
        case D4GameTexture::Kind::ColorTable:
            h = display_.Clut() != gfx::TextureHandle::Invalid ? display_.Clut() : volume_;
            break;
        case D4GameTexture::Kind::Noise:
            if (noise_ == gfx::TextureHandle::Invalid) {
                gfx::TextureDesc td{};
                td.width = td.height = 256;
                td.format = gfx::Format::R8G8B8A8_UNORM;
                noise_ = device_()->CreateTexture(td, D4NoiseTexels().data());
            }
            h = noise_;
            break;
        default:
            if (t < snos.size())
                h = snos[t];
            break;
        }
        cmd->BindShaderResource(stage, t, h != gfx::TextureHandle::Invalid ? h : zero_);
    }
    for (u32 k = 0; k < kD4RetailSamplerRegisters; ++k)
        if (slot.samplers >> k & 1u)
            cmd->BindSampler(stage, k, SamplerFor(k < samplers.size() ? samplers[k] : 0));
}

bool D4GameForward::Draw(gfx::IGFXCommandList* cmd, const particle::EmitterDrawList& dl,
                         const D4ParticleTargets& targets, const model::Actor* owner, gfx::TextureHandle sceneDepth) {
    const D4ParticleMaterial* pm = dl.material.d4.get();
    auto* dev = device_();
    const Pass pass = PassOf(dl.material.d4Stage);
    const bool gbuffer = pass == Pass::GBuffer;
    const Records& records = RecordsOf(pass);
    if (!pm || !pm->game || !cmd || !dev || !records.ready || dl.vertexCount <= 0)
        return false;
    const D4GameMaterial& m = *pm->game;
    D4RetailPrograms::Pair pair;
    if (const D4RetailMiss miss = module_.Find(m.vsProgram, m.psProgram, pair); miss != D4RetailMiss::None)
        return Refuse(pm, D4RetailMissName(miss));
    const bool trail = dl.d4Game == D4GameRecord::Trail, decal = dl.d4Game == D4GameRecord::Decal;
    PsoKey key{pair.vsIndex, pair.psIndex, m.shaderSno, m.pass, dl.d4Game,
               gbuffer ? D4ParticleTargets{} : targets, gbuffer};
    key.decalStencil = pm->decalStencil;
    const gfx::PipelineHandle pso = PipelineFor(key, m, pair.vsShader, pair.psShader, pair.vs->flags);
    if (pso == gfx::PipelineHandle::Invalid)
        return Refuse(pm, "its pipeline failed");

    // `sub_140FEC5E0`'s and `Trail_SetDrawConstants_q`'s draws: the material's
    // rows, in world space (the records are the world's), lit with the ambient
    // SH where it is lit.
    D4ModuleDrawCb draw{};
    draw.common = m.rows.common;
    FillD4GameObject(draw.common, Matrix44f::identity(), Matrix44f::identity(), gameView_);
    if ((pair.vs->flags | pair.ps->flags) & kD4RetailReadsLights)
        FillD4GameAmbientSh(draw.common, frame_.rig);
    draw.appearance = m.rows.appearance;
    draw.actor = m.rows.actor;
    FillD4GameOther(draw.other, gameView_.view, frame_.time);
    // [inferred] CBOther 5.xy: the view's size, the reactive distortion's aspect.
    draw.other[5] = {gameView_.width, gameView_.height, 0.0f, 0.0f};
    if (trail) {
        // Params 124 and 88: the length and V offset, and no appearance flags.
        draw.other[25] = {dl.d4Rope.x, dl.d4Rope.y, 0.0f, 0.0f};
        draw.appearance[10] = {0.0f, 0.0f, 0.0f, 0.0f};
    } else {
        draw.other[23] = pm->drawRows[0];
        draw.other[24] = pm->drawRows[1];
        draw.common[72] = pm->flipbookRows[0];
        draw.common[73] = pm->flipbookRows[1];
    }
    draw.matTex = m.rows.matTex;
    MoveD4GameMaterial(m, dl.d4Motion, draw.common, draw.matTex, draw.actor);
    if (!decal && !Write(*dev, cbDraw_, draw))
        return false;

    std::span<const D4GameDecal> boxes;
    const D4ParticleTargets open = gbuffer ? GBufferTargets() : targets;
    if (decal) {
        const usize first = static_cast<usize>(dl.vertexOffset), count = static_cast<usize>(dl.vertexCount);
        if (first + count > records.decals.size())
            return false;
        boxes = std::span(records.decals).subspan(first, count);
        if (!boxes_.Mark(cmd, boxes, gameView_.view * gameView_.projection, open))
            return Refuse(pm, "its boxes cannot be marked");
    }

    cmd->BindPipeline(pso);
    const auto bindRows = [&](gfx::BufferHandle b2) {
        for (const gfx::ShaderStage stage : {gfx::ShaderStage::Vertex, gfx::ShaderStage::Pixel}) {
            cmd->BindConstantBuffer(stage, 0, cbStatic_);
            cmd->BindConstantBuffer(stage, 1, cbDraw_);
            cmd->BindConstantBuffer(stage, 2, b2);
        }
    };
    if (!decal)
        bindRows(cbLights_);
    using Bound = std::array<gfx::TextureHandle, kD4RetailTextureRegisters>;
    const auto resolve = [&](const std::vector<i32>& ids, Bound& out) {
        out.fill(gfx::TextureHandle::Invalid);
        for (usize t = 0; t < ids.size() && t < out.size(); ++t)
            if (ids[t] >= 0 && owner && owner->render.textures)
                out[t] = owner->render.textures->Get(ids[t]);
    };
    Bound ps, vs;
    resolve(pm->gameTextures, ps);
    resolve(pm->gameVsTextures, vs);
    BindStage(cmd, gfx::ShaderStage::Pixel, *pair.ps, m.textures, ps, m.samplers, sceneDepth);
    BindStage(cmd, gfx::ShaderStage::Vertex, *pair.vs, m.vsTextures, vs, m.vsSamplers, sceneDepth);
    cmd->SetStencilRef(decal && pm->decalStencil ? pm->decalStencil : m.stencil.ref);
    if (decal) {
        boxes_.BindBox(cmd);
        for (const D4GameDecal& box : boxes) {
            DecalRows rows;
            std::memcpy(rows.data(), &box, sizeof(rows));
            for (u32 k = 0; k < 3; ++k) {
                draw.instance[5 + k] = box.world[k];
                draw.instance[9 + k] = box.inverse[k];
            }
            if (!Write(*dev, cbDraw_, draw) || !Write(*dev, cbDecal_, rows))
                break;
            bindRows(cbDecal_);
            cmd->DrawIndexed(D4DecalBoxes::kIndices);
        }
        boxes_.Clear(cmd, open);
        return true;
    }
    if (trail)
        cmd->BindVertexBuffer(0, records.trails.Handle(), sizeof(D4GameTrailVertex));
    else
        cmd->BindVertexBuffer(0, records.billboards.Handle(), sizeof(D4GameParticleVertex));
    cmd->Draw(dl.vertexCount, dl.vertexOffset);
    return true;
}

bool D4GameForward::DrawModel(gfx::IGFXCommandList* cmd, D4GameGBuffer& gbuffer, const render_detail::DrawItem& item,
                              const D4ParticleTargets& targets, gfx::TextureHandle sceneDepth) {
    auto* dev = device_();
    if (!cmd || !dev || !RecordsOf(Pass::Forward).ready)
        return false;
    D4GameGBuffer::SurfaceTextures store;
    D4GameGBuffer::Surface s;
    const char* why = nullptr;
    if (!gbuffer.Prepare(item, true, store, s, &why))
        return why && s.surface ? Refuse(s.surface, why, s.surface->shader.c_str()) : false;
    const D4GameMaterial& m = *s.game;
    const D4Surface& surf = *s.surface;
    const auto refuse = [&](const char* reason) { return Refuse(s.surface, reason, surf.shader.c_str()); };
    D4RetailPrograms::Pair pair;
    if (const D4RetailMiss miss = module_.Find(m.vsProgram, m.psProgram, pair); miss != D4RetailMiss::None)
        return refuse(D4RetailMissName(miss));
    const u8 flags = pair.vs->flags;
    if (flags & (kD4RetailGameStreams | kD4RetailReadsTree))
        return refuse("its vertex program reads a particle's or a tree's streams");
    if (const char* lacks = D4GameGBuffer::StreamsMissing(s, flags))
        return refuse(lacks);
    const PsoKey key{pair.vsIndex, pair.psIndex, m.shaderSno,    m.pass, D4GameRecord::None,
                     targets,      false,        s.lookTwoSided, s.mirrored};
    const gfx::PipelineHandle pso = PipelineFor(key, m, pair.vsShader, pair.psShader, flags);
    if (pso == gfx::PipelineHandle::Invalid)
        return refuse("its pipeline failed");

    // The G-buffer pass's rows (DrawItem_DrawMesh_q's), the world in the
    // game's units; [inferred] the global SH as a lit particle's.
    const Matrix44f world = D4WorldInGameUnits(s.world, frame_.units);
    D4ModuleDrawCb draw{};
    draw.common = m.rows.common;
    const Matrix44f prevWorld = D4WorldInGameUnits(s.prevWorld.value_or(s.world), frame_.units);
    FillD4GameObject(draw.common, world, prevWorld, gameView_);
    FillD4GameAmbientSh(draw.common, frame_.rig);
    draw.appearance = m.rows.appearance;
    FillD4GameLook(draw.appearance, frame_.time, s.lookTwoSided);
    draw.actor = m.rows.actor;
    FillD4GameActor(draw.actor, *s.look, s.druidForm, s.effect, s.effectFade.z);
    if (s.persona)
        s.persona->Fill(draw.actor);
    FillD4GameOther(draw.other, gameView_.view, frame_.time);
    // [inferred] CBOther 5.xy: the view's size, the reactive distortion's aspect.
    draw.other[5] = {gameView_.width, gameView_.height, 0.0f, 0.0f};
    draw.matTex = m.rows.matTex;
    MoveD4GameMaterial(m, s.motion, draw.common, draw.matTex, draw.actor);
    if (flags & kD4RetailReadsInstance)
        D4GameGBuffer::FillInstance(draw.instance, world, prevWorld, s.effect, s.effectFade);
    if (!Write(*dev, cbDraw_, draw))
        return false;

    cmd->BindPipeline(pso);
    for (const gfx::ShaderStage stage : {gfx::ShaderStage::Vertex, gfx::ShaderStage::Pixel}) {
        cmd->BindConstantBuffer(stage, 0, cbStatic_);
        cmd->BindConstantBuffer(stage, 1, cbDraw_);
    }
    // The vertex stage's b2 is the pose (DrawPosed).
    cmd->BindConstantBuffer(gfx::ShaderStage::Pixel, 2, cbLights_);
    BindStage(cmd, gfx::ShaderStage::Pixel, *pair.ps, m.textures, s.textures, m.samplers, sceneDepth);
    BindStage(cmd, gfx::ShaderStage::Vertex, *pair.vs, m.vsTextures, s.vsTextures, m.vsSamplers, sceneDepth);
    cmd->SetStencilRef(m.stencil.ref);
    return gbuffer.BindModelStreams(cmd, s, flags) && gbuffer.DrawPosed(cmd, s);
}

} // namespace whiteout::flakes::renderer::profiles::diablo4
