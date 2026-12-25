#include "renderer/profiles/diablo4/d4_game_gbuffer.h"

#include "core/render_detail.h"
#include "core/surface_table.h"
#include "gfx/gfx_native.h"
#include "renderer/animation/animation.h"
#include "renderer/assets/texture_asset_manager.h"
#include "renderer/bls/bls_frame.h"
#include "renderer/model/render_model.h"
#include "renderer/profiles/diablo4/d4_game_constants.h"
#include "renderer/profiles/diablo4/d4_game_decals.h"
#include "renderer/profiles/diablo4/d4_game_programs.h"
#include "renderer/profiles/diablo4/d4_pose_history.h"
#include "renderer/profiles/diablo4/d4_retail_programs.h"
#include "renderer/profiles/diablo4/d4_standard_shading.h"
#include "renderer/profiles/diablo4/d4_surface_table.h"
#include "renderer/profiles/diablo4/d4_tree_wind.h"

#include "compiled_shaders.h"

#include <algorithm>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

namespace whiteout::flakes::renderer::profiles::diablo4 {

namespace {

constexpr u32 kCbRingSlots = 2048;

// The registers the programs read their rows at (§2).
constexpr u32 kRegStatic = 0, kRegCommon = 1, kRegAppearance = 2, kRegActor = 3, kRegOther = 4, kRegBones = 5,
              kRegPrevBones = 6, kRegMatTex = 8;

// EffectRT 3 "Refraction" and 4 "Floor Normal" [inferred: their formats].
constexpr gfx::Format kRefractionFormats[2] = {gfx::Format::B8G8R8A8_UNORM_SRGB, gfx::Format::R16G16B16A16_FLOAT};

gfx::CompareOp CompareOf(i32 d3d12) {
    switch (d3d12) {
    case 1: return gfx::CompareOp::Never;
    case 2: return gfx::CompareOp::Less;
    case 3: return gfx::CompareOp::Equal;
    case 4: return gfx::CompareOp::LessEqual;
    case 5: return gfx::CompareOp::Greater;
    case 6: return gfx::CompareOp::NotEqual;
    case 7: return gfx::CompareOp::GreaterEqual;
    default: return gfx::CompareOp::Always;
    }
}

gfx::StencilOp StencilOpOf(i32 d3d12) {
    switch (d3d12) {
    case 2: return gfx::StencilOp::Zero;
    case 3: return gfx::StencilOp::Replace;
    case 4: return gfx::StencilOp::IncrementClamp;
    case 5: return gfx::StencilOp::DecrementClamp;
    case 6: return gfx::StencilOp::Invert;
    case 7: return gfx::StencilOp::IncrementWrap;
    case 8: return gfx::StencilOp::DecrementWrap;
    default: return gfx::StencilOp::Keep;
    }
}

// Its offsets are the adapter's record's (kD4VertexStride).
gfx::InputElement ElementOf(const D4GameInput& in) {
    gfx::InputElement e{.semantic = in.semantic.c_str(), .semanticIndex = in.index};
    switch (in.stream) {
    case D4GameStream::Position: e.format = gfx::Format::R32G32B32_FLOAT, e.offset = 0; break;
    case D4GameStream::Normal: e.format = gfx::Format::R32G32B32_FLOAT, e.offset = 12; break;
    case D4GameStream::Uv0: e.format = gfx::Format::R32G32_FLOAT, e.offset = 24; break;
    case D4GameStream::Tangent: e.format = gfx::Format::R32G32B32A32_FLOAT, e.offset = 32; break;
    case D4GameStream::Uv1: e.format = gfx::Format::R32G32_FLOAT, e.offset = 48; break;
    case D4GameStream::Color: e.format = gfx::Format::R8G8B8A8_UNORM, e.offset = 56; break;
    case D4GameStream::BoneIndices: e.format = gfx::Format::R8G8B8A8_UINT, e.inputSlot = 1; break;
    case D4GameStream::BoneWeights: e.format = gfx::Format::R8G8B8A8_UNORM, e.offset = 4, e.inputSlot = 1; break;
    }
    return e;
}

const D4SurfaceTable* TableOf(const render_detail::RenderableView& view) {
    return view.surfaceTable && view.surfaceTable->Product() == core::ProductId::D4
               ? static_cast<const D4SurfaceTable*>(view.surfaceTable)
               : nullptr;
}

gfx::TextureHandle Solid(gfx::IGFXDevice& dev, f32 v) {
    gfx::TextureDesc td{};
    td.width = td.height = 1;
    td.format = gfx::Format::R32G32B32A32_FLOAT;
    const f32 texel[4] = {v, v, v, v};
    return dev.CreateTexture(td, texel);
}

gfx::BufferHandle RingCb(gfx::IGFXDevice& dev, usize size) {
    return dev.CreateBuffer({.size = size,
                             .usage = gfx::BufferUsage::Constant | gfx::BufferUsage::CpuWritable,
                             .ringSlotsHint = kCbRingSlots});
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

// The module's vertex input (d4_shaders types/streams.slang): the adapter's
// record at locations 0..5, then the bone stream's indices and weights.
const gfx::InputElement kModuleElements[] = {
    {.semantic = "POSITION", .format = gfx::Format::R32G32B32_FLOAT, .offset = 0},
    {.semantic = "NORMAL", .format = gfx::Format::R32G32B32_FLOAT, .offset = 12},
    {.semantic = "TEXCOORD", .format = gfx::Format::R32G32_FLOAT, .offset = 24},
    {.semantic = "TANGENT", .format = gfx::Format::R32G32B32A32_FLOAT, .offset = 32},
    {.semantic = "TEXCOORD", .semanticIndex = 1, .format = gfx::Format::R32G32_FLOAT, .offset = 48},
    {.semantic = "COLOR", .format = gfx::Format::R8G8B8A8_UNORM, .offset = 56},
    {.semantic = "BLENDINDICES", .format = gfx::Format::R8G8B8A8_UINT, .offset = 0, .inputSlot = 1},
    {.semantic = "BLENDWEIGHT", .format = gfx::Format::R8G8B8A8_UNORM, .offset = 4, .inputSlot = 1},
};
constexpr u32 kRecordElements = 6;
static_assert(D4GameGBuffer::kPsTextures == kD4RetailTextureRegisters);

// A SpeedTree's instance rows (speedtree_vs.slang): 8 its LOD and fade bytes,
// the near LOD unfaded; 9 and 10 its up and forward axes, the world's z and x;
// 11 its place and scale; 12 the push, none.
void FillTreeInstance(std::array<Vector4f, kD4InstanceRows>& rows, const Matrix44f& world) {
    const auto axis = [&](u32 r) { return Vector3f{world.data[r][0], world.data[r][1], world.data[r][2]}; };
    const Vector3f up = axis(2), forward = axis(0);
    const Vector3f u = up.normalized(), f = forward.normalized();
    rows[8] = {1.0f, 1.0f, 1.0f, 1.0f};
    rows[9] = {u.x, u.y, u.z, 0.0f};
    rows[10] = {f.x, f.y, f.z, 0.0f};
    rows[11] = {world.data[3][0], world.data[3][1], world.data[3][2], up.length()};
    rows[12] = {};
}

// A surface laid over the G-buffer after its meshes.
struct Blend {
    const render_detail::DrawItem* item;
    i32 layer, priority;
    f32 distance;
};

// The GBufferBlend surfaces of @p items in @p layers, in the order given, each
// layer by sort priority, then far to near from @p view's eye (sub_140C97940).
std::vector<Blend> BlendsOf(const std::vector<render_detail::DrawItem>& items, const Matrix44f& view,
                            std::initializer_list<i32> layers) {
    const Matrix44f cameraToWorld = Matrix44f::inverse(view);
    const auto rank = [&](i32 layer) { return std::find(layers.begin(), layers.end(), layer) - layers.begin(); };
    std::vector<Blend> blends;
    for (const render_detail::DrawItem& item : items) {
        const D4SurfaceTable* table = item.view ? TableOf(*item.view) : nullptr;
        const D4Surface* surf = table ? table->Surface(item.key.surface) : nullptr;
        if (!surf || !surf->game || surf->game->family != D4Family::GBufferBlend ||
            rank(surf->game->layer) == static_cast<std::ptrdiff_t>(layers.size()))
            continue;
        const usize geo = static_cast<usize>(item.geoIdx);
        const Vector3f at = surf->fromActor || !item.view->geosets || geo >= item.view->geosets->size()
                                ? transform_point(Vector3f{}, item.view->worldTransform)
                                : render_detail::GeosetCentroidWS(*item.view, (*item.view->geosets)[geo]);
        const Vector3f d{at.x - cameraToWorld.data[3][0], at.y - cameraToWorld.data[3][1],
                         at.z - cameraToWorld.data[3][2]};
        blends.push_back({&item, surf->game->layer, surf->plane, d.length()});
    }
    std::stable_sort(blends.begin(), blends.end(), [&](const Blend& a, const Blend& b) {
        if (a.layer != b.layer)
            return rank(a.layer) < rank(b.layer);
        if (a.priority != b.priority)
            return a.priority < b.priority;
        return a.distance > b.distance;
    });
    return blends;
}

struct alignas(16) ViewCb {
    u32 ctl[4];
    Vector4f viewToWorld[3];
};

} // namespace

// A viewer draw's instance rows (instanced_vs.slang): the world's rows at
// 5..7, last frame's at 9..11, the normal matrix at 13..15.
// sub_140C88720 takes 16 and 17 from the actor as the skinned forms' CBActor
// 58 and 0 do (FillD4GameActor): 16 ActorGfx_Create_q's (1, 1, 1, r); 17 the
// fade, none, then ActorGfx_Init_q's 1 (a rigid effect's dissolve value) and 0.
// A mesh particle's model takes its particle's (D4SurfaceTable::SetEffect).
void D4GameGBuffer::FillInstance(std::span<Vector4f> rows, const Matrix44f& world, const Matrix44f& prevWorld,
                                 const Vector4f& effect, const Vector4f& fade) {
    const Matrix44f inv = Matrix44f::inverse(world);
    const auto column = [](const Matrix44f& m, u32 r) {
        return Vector4f{m.data[0][r], m.data[1][r], m.data[2][r], m.data[3][r]};
    };
    for (u32 r = 0; r < 3; ++r) {
        rows[5 + r] = column(world, r);
        rows[9 + r] = column(prevWorld, r);
        rows[13 + r] = {inv.data[r][0], inv.data[r][1], inv.data[r][2], 0.0f};
    }
    rows[16] = effect;
    rows[17] = fade;
}

struct D4GameGBuffer::TreeWinds {
    struct Live {
        std::weak_ptr<const D4TreeWind> source;
        D4TreeWind wind;
    };
    std::map<const D4TreeWind*, Live> live;
    // [my call] The game's stream runs on from the session's start; a fixed
    // seed keeps one viewer run like the next.
    D4WindRandom random{0x2545F491u, 0};
    u32 pass = 0;

    /// @p source's wind, stepped once a pass on the scene's clock as the game
    /// steps a tree's each frame. [my call] The world's wind: along +X at half
    /// strength, taken at once on a tree's first frame.
    const D4TreeWind& Step(const std::shared_ptr<const D4TreeWind>& source, f32 time) {
        auto it = live.find(source.get());
        if (it == live.end() || it->second.source.lock() != source)
            it = live.insert_or_assign(source.get(), Live{source, *source}).first;
        D4TreeWind& w = it->second.wind;
        // A clock run back starts the wind over.
        if (w.state.frame != 0xFFFFFFFFu && time < w.state.time)
            w = *source;
        if (w.state.frame != pass) {
            w.Input({.strength = 0.5f, .direction = {1.0f, 0.0f, 0.0f}, .reset = w.state.frame == 0xFFFFFFFFu});
            w.Advance(time, pass, random);
        }
        return w;
    }
};

D4GameGBuffer::D4GameGBuffer(std::function<gfx::IGFXDevice*()> device, std::function<bls::BlsShaderCache*()> cache)
    : device_(std::move(device)), module_(std::make_unique<D4RetailPrograms>(device_, std::move(cache))),
      winds_(std::make_unique<TreeWinds>()), ground_(std::make_unique<D4DecalGround>(device_)) {
    targets_.fill(gfx::TextureHandle::Invalid);
    const char* env = std::getenv("WDX_D4_MODULE");
    preferModule_ = env && env[0] == '1';
}

D4GameGBuffer::~D4GameGBuffer() = default;

bool D4GameGBuffer::Native() const {
    auto* dev = device_();
    auto* cmd = dev ? dev->GetImmediateContext() : nullptr;
    return dev && dev->NativeDxil() && cmd && cmd->NativeDxil();
}

bool D4GameGBuffer::Available() {
    return Native() || module_->Available();
}

bool D4GameGBuffer::ModuleFrame() {
    return ModuleFirst() && module_->FrameAvailable();
}

bool D4GameGBuffer::Init() {
    if (initTried_)
        return cbStatic_ != gfx::BufferHandle::Invalid;
    if (!Available())
        return false;
    initTried_ = true;
    auto* dev = device_();
    cbStatic_ = dev->CreateBuffer({.size = sizeof(D4CbStatic),
                                   .usage = gfx::BufferUsage::Constant | gfx::BufferUsage::CpuWritable});
    cbGameStatic_ = dev->CreateBuffer({.size = sizeof(D4CbStatic),
                                       .usage = gfx::BufferUsage::Constant | gfx::BufferUsage::CpuWritable});
    cbCommon_ = RingCb(*dev, sizeof(D4CbCommon));
    cbAppearance_ = RingCb(*dev, sizeof(D4CbAppearance));
    cbActor_ = RingCb(*dev, sizeof(D4CbActor));
    cbOther_ = RingCb(*dev, sizeof(D4CbOther));
    cbBones_ = RingCb(*dev, kD4CbBonesRows * sizeof(Vector4f));
    cbPrevBones_ = RingCb(*dev, kD4CbBonesRows * sizeof(Vector4f));
    cbMatTex_ = RingCb(*dev, sizeof(D4CbMatTex));
    std::vector<bls::ShaderBone> identity(kD4PaletteBones);
    for (bls::ShaderBone& b : identity)
        bls::PackBone(b, Matrix44f::identity());
    identityBones_ = dev->CreateBuffer(
        {.size = identity.size() * sizeof(bls::ShaderBone), .usage = gfx::BufferUsage::Constant}, identity.data());
    constexpr u8 kRigid[8] = {0, 0, 0, 0, 255, 0, 0, 0};
    rigidBones_ = dev->CreateBuffer({.size = sizeof(kRigid), .usage = gfx::BufferUsage::Vertex}, kRigid);
    // The oracle's: the blue noise at its mean.
    meanNoise_ = Solid(*dev, 0.5f);
    zero_ = Solid(*dev, 0.0f);
    // [my call] No terrain: the pigment tile as the game clears it before
    // drawing the terrain in (sub_140D05740), opaque black. Its alpha keeps
    // SpeedTree's pigment fade from cutting every leaf.
    {
        gfx::TextureDesc td{};
        td.width = td.height = 1;
        td.format = gfx::Format::R32G32B32A32_FLOAT;
        const f32 texel[4] = {0.0f, 0.0f, 0.0f, 1.0f};
        pigment_ = dev->CreateTexture(td, texel);
    }
    {
        gfx::TextureDesc td{};
        td.width = td.height = 256;
        td.format = gfx::Format::R8G8B8A8_UNORM;
        noise_ = dev->CreateTexture(td, D4NoiseTexels().data());
    }
    if (module_->Available()) {
        cbDraw_ = RingCb(*dev, sizeof(D4ModuleDrawCb));
        cbPose_ = RingCb(*dev, sizeof(D4ModulePoseCb));
        D4ModulePoseCb pose;
        static_assert(sizeof(pose.bones) == kD4PaletteBones * sizeof(bls::ShaderBone));
        std::memcpy(pose.bones.data(), identity.data(), sizeof(pose.bones));
        pose.temporalBones = pose.bones;
        identityPose_ = dev->CreateBuffer({.size = sizeof(pose), .usage = gfx::BufferUsage::Constant}, &pose);
    }
    return true;
}

gfx::BufferHandle D4GameGBuffer::RigidStream(u32 vertices) {
    if (vertices <= rigidVertices_)
        return rigidStream_;
    auto* dev = device_();
    dev->Destroy(rigidStream_);
    rigidVertices_ = std::max<u32>(vertices, 2 * rigidVertices_);
    std::vector<std::array<u8, 8>> rigid(rigidVertices_, {0, 0, 0, 0, 255, 0, 0, 0});
    rigidStream_ =
        dev->CreateBuffer({.size = rigid.size() * sizeof(rigid[0]), .usage = gfx::BufferUsage::Vertex}, rigid.data());
    return rigidStream_;
}

void D4GameGBuffer::DestroyTargets() {
    auto* dev = device_();
    for (gfx::TextureHandle& t : targets_) {
        if (dev)
            dev->Destroy(t);
        t = gfx::TextureHandle::Invalid;
    }
    for (gfx::TextureHandle* t : {&depth_, &depthCopy_, &refraction_, &refractionNormal_}) {
        if (dev)
            dev->Destroy(*t);
        *t = gfx::TextureHandle::Invalid;
    }
    ground_->DestroyTargets();
    groundLaid_ = false;
    refractionMade_ = false;
    width_ = height_ = 0;
}

void D4GameGBuffer::MakeTargets(i32 width, i32 height) {
    if (width == width_ && height == height_ && depth_ != gfx::TextureHandle::Invalid)
        return;
    DestroyTargets();
    auto* dev = device_();
    for (u32 i = 0; i < kTargets; ++i)
        targets_[i] = dev->CreateColorTarget(width, height, kFormats[i]);
    depth_ = dev->CreateDepthTarget(width, height, kDepthFormat);
    width_ = width;
    height_ = height;
}

void D4GameGBuffer::ReleaseGpu() {
    module_->ReleaseGpu();
    // Everything else is made after Init.
    auto* dev = device_();
    if (!dev || !initTried_)
        return;
    DestroyTargets();
    ground_->ReleaseGpu();
    for (auto& [key, p] : pipelines_) {
        dev->Destroy(p.pso);
        dev->Destroy(p.vs);
        dev->Destroy(p.ps);
    }
    pipelines_.clear();
    for (auto& [key, pso] : modulePipelines_)
        dev->Destroy(pso);
    modulePipelines_.clear();
    for (auto& [id, s] : samplers_)
        dev->Destroy(s);
    samplers_.clear();
    for (auto* streams : {&bones_, &meshUvs_, &trees_}) {
        for (auto& [skin, stream] : *streams)
            dev->Destroy(stream.vb);
        streams->clear();
    }
    for (auto& [format, pso] : viewPsos_)
        dev->Destroy(pso);
    viewPsos_.clear();
    for (gfx::BufferHandle* b : {&cbStatic_, &cbGameStatic_, &cbCommon_, &cbAppearance_, &cbActor_, &cbOther_,
                                 &cbBones_, &cbPrevBones_, &cbMatTex_, &identityBones_, &rigidBones_, &viewCb_,
                                 &cbDraw_, &cbPose_, &identityPose_, &rigidStream_}) {
        dev->Destroy(*b);
        *b = gfx::BufferHandle::Invalid;
    }
    rigidVertices_ = 0;
    for (gfx::TextureHandle* t : {&exposure_, &meanNoise_, &blueNoise_, &pigment_, &noise_, &zero_}) {
        dev->Destroy(*t);
        *t = gfx::TextureHandle::Invalid;
    }
    blueNoiseOf_.reset();
    frameNoise_ = gfx::TextureHandle::Invalid;
    dev->Destroy(viewVs_);
    dev->Destroy(viewPs_);
    viewVs_ = viewPs_ = gfx::ShaderHandle::Invalid;
    for (gfx::PipelineHandle* p : {&depthCopyPso_, &refractionPso_}) {
        dev->Destroy(*p);
        *p = gfx::PipelineHandle::Invalid;
    }
    for (gfx::ShaderHandle* s : {&screenVs_, &depthCopyPs_, &refractionPs_}) {
        dev->Destroy(*s);
        *s = gfx::ShaderHandle::Invalid;
    }
    dev->Destroy(linearClamp_);
    linearClamp_ = gfx::SamplerHandle::Invalid;
    copiesTried_ = false;
    exposureValue_ = -1.0f;
    drawn_.clear();
    open_ = false;
    initTried_ = false;
}

bool D4GameGBuffer::Begin(const Frame& frame) {
    if (frame.width <= 0 || frame.height <= 0 || !Init())
        return false;
    auto* dev = device_();
    auto* cmd = dev->GetImmediateContext();
    MakeTargets(frame.width, frame.height);
    if (depth_ == gfx::TextureHandle::Invalid)
        return false;
    frame_ = frame;
    groundLaid_ = false;
    step_ = lastTime_ >= 0.0f ? std::max(frame.time - lastTime_, 0.0f) : 0.0f;
    lastTime_ = frame.time;
    const D4PoseHistory::Camera last =
        history_ ? history_->LastCamera() : D4PoseHistory::Camera{frame.view, frame.projection};
    view_ = {frame.view,
             frame.projection,
             last.view,
             last.projection,
             static_cast<f32>(frame.width),
             static_cast<f32>(frame.height),
             frame.sunDir,
             frame.sunTint,
             frame.sunIntensity,
             frame.timeOfDay,
             frame.temporal};
    gameView_ = view_;
    frameNoise_ = BlueNoiseFor(frame.temporal);
    D4ToGameUnits(gameView_.view, gameView_.projection, frame.units);
    D4ToGameUnits(gameView_.prevView, gameView_.prevProjection, frame.units);
    if (!WriteStatic(cbStatic_, view_) || !WriteStatic(cbGameStatic_, gameView_))
        return false;
    if (frame.exposure != exposureValue_) {
        dev->Destroy(exposure_);
        exposure_ = Solid(*dev, frame.exposure);
        exposureValue_ = frame.exposure;
    }
    if (frame.anisotropy != samplerAnisotropy_) {
        for (auto& [id, s] : samplers_)
            dev->Destroy(s);
        samplers_.clear();
        samplerAnisotropy_ = frame.anisotropy;
    }
    // What a skin no longer held by any model leaves behind.
    ++winds_->pass;
    std::erase_if(winds_->live, [](const auto& w) { return w.second.source.expired(); });
    for (auto* streams : {&bones_, &meshUvs_, &trees_}) {
        for (auto it = streams->begin(); it != streams->end();) {
            if (it->second.skin.expired()) {
                dev->Destroy(it->second.vb);
                it = streams->erase(it);
            } else {
                ++it;
            }
        }
    }

    const f32 clears[kTargets][4] = {{0.5f, 0.5f, 0.0f, 0.0f}, {0.5f, 0.5f, 0.0f, 0.0f}, {}, {}};
    cmd->BeginRenderPass(targets_.data(), kTargets, depth_, clears, 1.0f, 0);
    cmd->SetViewport({0, 0, static_cast<f32>(frame.width), static_cast<f32>(frame.height), 0, 1});
    cmd->SetScissor({0, 0, frame.width, frame.height});
    if (Native())
        cmd->NativeDxil()->Reset();
    open_ = true;
    return true;
}

gfx::TextureHandle D4GameGBuffer::BlueNoiseFor(const D4TemporalFrame& temporal) {
    if (!Init())
        return gfx::TextureHandle::Invalid;
    if (!temporal.on || !lights_)
        return meanNoise_;
    if (blueNoiseOf_ != lights_) {
        auto* dev = device_();
        dev->Destroy(blueNoise_);
        blueNoise_ = D4MakeBlueNoise(*dev, *lights_);
        blueNoiseOf_ = lights_;
    }
    return blueNoise_ != gfx::TextureHandle::Invalid ? blueNoise_ : meanNoise_;
}

void D4GameGBuffer::End() {
    if (!open_)
        return;
    auto* cmd = device_()->GetImmediateContext();
    if (Native())
        cmd->NativeDxil()->Reset();
    cmd->EndRenderPass();
    open_ = false;
}

gfx::TextureHandle D4GameGBuffer::Target(u32 i) const {
    return i >= kTargets ? gfx::TextureHandle::Invalid : i == 3 && groundLaid_ ? ground_->Albedo() : targets_[i];
}

gfx::TextureHandle D4GameGBuffer::GroundCover() const {
    return groundLaid_ ? ground_->Cover() : gfx::TextureHandle::Invalid;
}

void D4GameGBuffer::Resume(gfx::TextureHandle first) {
    auto* cmd = device_()->GetImmediateContext();
    std::array<gfx::TextureHandle, kTargets> targets = targets_;
    if (first != gfx::TextureHandle::Invalid)
        targets[0] = first;
    cmd->BeginRenderPassLoadMrt(targets.data(), kTargets, depth_, true);
    cmd->SetViewport({0, 0, static_cast<f32>(width_), static_cast<f32>(height_), 0, 1});
    cmd->SetScissor({0, 0, width_, height_});
    if (Native())
        cmd->NativeDxil()->Reset();
    open_ = true;
}

bool D4GameGBuffer::MakeCopies() {
    auto* dev = device_();
    if (!copiesTried_) {
        copiesTried_ = true;
        using namespace whiteout::flakes::Shaders;
        screenVs_ = D4CreateFlakesShader(*dev, gfx::ShaderStage::Vertex, WDX_D4_FLAKES_BLOBS(D4GameScreenVS));
        depthCopyPs_ = D4CreateFlakesShader(*dev, gfx::ShaderStage::Pixel, WDX_D4_FLAKES_BLOBS(D4GameDepthCopyPS));
        refractionPs_ =
            D4CreateFlakesShader(*dev, gfx::ShaderStage::Pixel, WDX_D4_FLAKES_BLOBS(D4GameRefractionCopyPS));
        gfx::GraphicsPipelineDesc desc{};
        desc.vs = screenVs_;
        desc.ps = depthCopyPs_;
        desc.rasterizer.cull = gfx::CullMode::None;
        desc.depthStencil.depthTest = false;
        desc.depthStencil.depthWrite = false;
        desc.rtvFormat = gfx::Format::R32_FLOAT;
        desc.dsvFormat = gfx::Format::Unknown;
        if (screenVs_ != gfx::ShaderHandle::Invalid && depthCopyPs_ != gfx::ShaderHandle::Invalid)
            depthCopyPso_ = dev->CreateGraphicsPipeline(desc);
        desc.ps = refractionPs_;
        desc.rtvFormat = kRefractionFormats[0];
        desc.extraRtvFormats[0] = kRefractionFormats[1];
        desc.extraRtvCount = 1;
        desc.extraColorWrite = true;
        if (screenVs_ != gfx::ShaderHandle::Invalid && refractionPs_ != gfx::ShaderHandle::Invalid)
            refractionPso_ = dev->CreateGraphicsPipeline(desc);
        gfx::SamplerDesc sd{};
        sd.addressU = sd.addressV = sd.addressW = gfx::AddressMode::Clamp;
        linearClamp_ = dev->CreateSampler(sd);
    }
    if (depthCopyPso_ == gfx::PipelineHandle::Invalid || refractionPso_ == gfx::PipelineHandle::Invalid)
        return false;
    if (depthCopy_ == gfx::TextureHandle::Invalid) {
        depthCopy_ = dev->CreateColorTarget(width_, height_, gfx::Format::R32_FLOAT);
        refraction_ = dev->CreateColorTarget(std::max(width_ / 2, 1), std::max(height_ / 2, 1), kRefractionFormats[0]);
        refractionNormal_ =
            dev->CreateColorTarget(std::max(width_ / 2, 1), std::max(height_ / 2, 1), kRefractionFormats[1]);
    }
    return depthCopy_ != gfx::TextureHandle::Invalid && refraction_ != gfx::TextureHandle::Invalid &&
           refractionNormal_ != gfx::TextureHandle::Invalid;
}

bool D4GameGBuffer::CanPause() {
    if (device_()->GetImmediateContext()->SupportsMrtLoad() && MakeCopies())
        return true;
    if (!cannotPause_)
        std::fprintf(stderr,
                     "[d4] the G-buffer pass cannot pause for its copies: layers 22, 18, 17 and 15 draw nothing\n");
    cannotPause_ = true;
    return false;
}

void D4GameGBuffer::CopyDepth() {
    auto* cmd = device_()->GetImmediateContext();
    const f32 far[4] = {1.0f, 0.0f, 0.0f, 0.0f};
    cmd->BeginRenderPass(depthCopy_, gfx::TextureHandle::Invalid, far, 1.0f, 0);
    cmd->SetViewport({0, 0, static_cast<f32>(width_), static_cast<f32>(height_), 0, 1});
    cmd->SetScissor({0, 0, width_, height_});
    cmd->BindPipeline(depthCopyPso_);
    cmd->BindShaderResource(gfx::ShaderStage::Pixel, 0, depth_);
    cmd->Draw(3);
    cmd->EndRenderPass();
    cmd->BindShaderResource(gfx::ShaderStage::Pixel, 0, gfx::TextureHandle::Invalid);
}

void D4GameGBuffer::CopyRefraction() {
    auto* cmd = device_()->GetImmediateContext();
    const i32 w = std::max(width_ / 2, 1), h = std::max(height_ / 2, 1);
    const gfx::TextureHandle outs[2] = {refraction_, refractionNormal_};
    const f32 clears[2][4] = {};
    cmd->BeginRenderPass(outs, 2, gfx::TextureHandle::Invalid, clears, 1.0f, 0);
    cmd->SetViewport({0, 0, static_cast<f32>(w), static_cast<f32>(h), 0, 1});
    cmd->SetScissor({0, 0, w, h});
    cmd->BindPipeline(refractionPso_);
    cmd->BindShaderResource(gfx::ShaderStage::Pixel, 0, targets_[3]);
    cmd->BindShaderResource(gfx::ShaderStage::Pixel, 1, targets_[1]);
    cmd->BindSampler(gfx::ShaderStage::Pixel, 0, linearClamp_);
    cmd->Draw(3);
    cmd->EndRenderPass();
    cmd->BindShaderResource(gfx::ShaderStage::Pixel, 0, gfx::TextureHandle::Invalid);
    cmd->BindShaderResource(gfx::ShaderStage::Pixel, 1, gfx::TextureHandle::Invalid);
    refractionMade_ = true;
}

bool D4GameGBuffer::WriteStatic(gfx::BufferHandle cb, const D4GameView& view) {
    D4CbStatic statics{};
    FillD4GameStatic(statics, view);
    // [inferred] CBStatic 1: the clock and its step since the last frame.
    statics[1] = {frame_.time, step_, 0.0f, 0.0f};
    statics[33] = frame_.ripplePlace;
    return Write(*device_(), cb, statics);
}

D4GameGBuffer::DrawFrame D4GameGBuffer::FrameFor(const Surface& s) const {
    const Matrix44f prevWorld = s.prevWorld.value_or(s.world);
    if (!blending_ && !s.inGameUnits)
        return {s.world, prevWorld, view_, cbStatic_};
    return {D4WorldInGameUnits(s.world, frame_.units), D4WorldInGameUnits(prevWorld, frame_.units), gameView_,
            cbGameStatic_};
}

void D4GameGBuffer::DrawBlends(const std::vector<render_detail::DrawItem>& items,
                               const std::function<void(gfx::TextureHandle sceneDepth)>& softParticles) {
    if (!open_)
        return;
    const std::vector<Blend> blends = BlendsOf(items, frame_.view, {22, 18, 17});
    if ((blends.empty() && !softParticles) || !CanPause())
        return;
    blending_ = true;
    for (const i32 layer : {22, 18, 17}) {
        const auto first = std::find_if(blends.begin(), blends.end(), [&](const Blend& b) { return b.layer == layer; });
        const bool particles = layer == 22 && softParticles;
        if (first == blends.end() && !particles)
            continue;
        if (layer != 17) {
            End();
            CopyDepth();
            if (layer == 18)
                CopyRefraction();
            Resume();
        }
        for (auto it = first; it != blends.end() && it->layer == layer; ++it)
            Lay(*it->item, true);
        // After the surfaces [inferred: the game's order within the layer is not traced].
        if (particles)
            softParticles(depthCopy_);
    }
    blending_ = false;
}

void D4GameGBuffer::DrawDecals(const std::vector<render_detail::DrawItem>& items, std::optional<f32> groundZ,
                               const std::function<void(gfx::TextureHandle sceneDepth)>& particles) {
    if (!open_)
        return;
    const std::vector<Blend> decals = BlendsOf(items, frame_.view, {15});
    if ((decals.empty() && !particles) || !CanPause())
        return;
    auto* cmd = device_()->GetImmediateContext();
    End();
    if (!ground_->Begin(cmd, width_, height_)) {
        Resume();
        return;
    }
    if (groundZ) {
        Resume(ground_->Cover());
        ground_->Lay(cmd, view_.view, view_.projection, *groundZ);
        End();
        groundLaid_ = true;
    }
    CopyDepth();
    Resume(ground_->Cover());
    blending_ = true;
    for (const Blend& d : decals)
        Lay(*d.item, true);
    // After the surfaces, as in layer 22.
    if (particles)
        particles(depthCopy_);
    blending_ = false;
    End();
    if (groundLaid_)
        ground_->Resolve(cmd, targets_[3]);
}

gfx::TextureHandle D4GameGBuffer::EngineTexture(const D4GameTexture* t, gfx::TextureHandle bound) const {
    using Kind = D4GameTexture::Kind;
    switch (t ? t->kind : Kind::None) {
    case Kind::Exposure: return exposure_;
    case Kind::BlueNoise: return frameNoise_;
    case Kind::Pigment: return pigment_;
    case Kind::Noise: return noise_;
    // Only the blend layers have a copy to read; layer 14 reads zero.
    case Kind::SceneDepth: return blending_ ? depthCopy_ : bound;
    case Kind::Refraction: return refractionMade_ ? refraction_ : bound;
    case Kind::RefractionNormal: return refractionMade_ ? refractionNormal_ : bound;
    case Kind::Ripples: return frame_.ripples;
    default: return bound;
    }
}

gfx::PipelineHandle D4GameGBuffer::PipelineFor(const D4GameMaterial& m, bool mirrored, bool twoSided) {
    const PipelineKey key{m.shaderSno, m.pass, m.perm, mirrored, twoSided};
    if (const auto it = pipelines_.find(key); it != pipelines_.end())
        return it->second.pso;
    auto* dev = device_();
    Pipeline& p = pipelines_[key];
    p.vs = dev->CreateShader(gfx::ShaderStage::Vertex, m.vs.data(), m.vs.size());
    p.ps = dev->CreateShader(gfx::ShaderStage::Pixel, m.ps.data(), m.ps.size());
    std::vector<gfx::InputElement> elements;
    for (const D4GameInput& in : m.inputs)
        elements.push_back(ElementOf(in));
    gfx::GraphicsPipelineDesc desc{};
    desc.vs = p.vs;
    desc.ps = p.ps;
    desc.inputLayout = elements;
    FillGBufferStates(desc, m, mirrored, twoSided);
    p.pso = dev->NativeDxil()->CreateNativeGraphicsPipeline(desc);
    if (p.pso == gfx::PipelineHandle::Invalid)
        std::fprintf(stderr, "[d4] route B: no pipeline for shader %d permutation %u\n", m.shaderSno, m.perm);
    return p.pso;
}

gfx::PipelineHandle D4GameGBuffer::ModulePipelineFor(const D4GameMaterial& m, gfx::ShaderHandle vs,
                                                     gfx::ShaderHandle ps, u8 vsFlags, bool mirrored,
                                                     bool twoSided) {
    const PipelineKey key{m.shaderSno, m.pass, m.perm, mirrored, twoSided};
    if (const auto it = modulePipelines_.find(key); it != modulePipelines_.end())
        return it->second;
    gfx::GraphicsPipelineDesc desc{};
    desc.vs = vs;
    desc.ps = ps;
    FillGBufferStates(desc, m, mirrored, twoSided);
    const std::vector<gfx::InputElement> elements = ModelInput(vsFlags, desc);
    desc.inputLayout = elements;
    const gfx::PipelineHandle pso = device_()->CreateGraphicsPipeline(desc);
    if (pso == gfx::PipelineHandle::Invalid)
        std::fprintf(stderr, "[d4] module: no pipeline for shader %d permutation %u\n", m.shaderSno, m.perm);
    return modulePipelines_[key] = pso;
}

std::vector<gfx::InputElement> D4GameGBuffer::ModelInput(u8 vsFlags, gfx::GraphicsPipelineDesc& desc) {
    // An element's location is its place here: the mesh UVs follow the bones
    // where the program reads them (d4_flakes.mesh_uvs_location).
    std::vector<gfx::InputElement> elements(kModuleElements, kModuleElements + kRecordElements);
    if (vsFlags & kD4RetailReadsBones)
        elements.insert(elements.end(), kModuleElements + kRecordElements, std::end(kModuleElements));
    if (vsFlags & kD4RetailReadsMeshUvs)
        elements.push_back({.semantic = "TEXCOORD", .semanticIndex = 2, .format = gfx::Format::R32G32B32A32_FLOAT,
                            .offset = 0, .inputSlot = 2});
    // SpeedTree's streams (D4TreeVertex), at the locations after those
    // (d4_flakes.py's D4_FL_TREE).
    if (vsFlags & kD4RetailReadsTree) {
        constexpr gfx::Format kF = gfx::Format::R32G32B32A32_FLOAT;
        const std::pair<gfx::Format, u32> streams[] = {{kF, offsetof(D4TreeVertex, position)},
                                                       {kF, offsetof(D4TreeVertex, texcoord0)},
                                                       {gfx::Format::R8G8B8A8_UINT, offsetof(D4TreeVertex, texcoord1)},
                                                       {kF, offsetof(D4TreeVertex, texcoord2)},
                                                       {kF, offsetof(D4TreeVertex, texcoord3)}};
        for (u32 k = 0; k < 5; ++k)
            elements.push_back({.semantic = "TEXCOORD", .semanticIndex = 2 + k, .format = streams[k].first,
                                .offset = streams[k].second, .inputSlot = 3});
    }
    desc.inputSlotStrides[0] = kD4VertexStride;
    desc.inputSlotStrides[1] = 8;
    desc.inputSlotStrides[2] = sizeof(Vector4f);
    desc.inputSlotStrides[3] = sizeof(D4TreeVertex);
    return elements;
}

void D4GameGBuffer::FillPassStates(gfx::GraphicsPipelineDesc& desc, const D4GameMaterial& m, bool mirrored,
                                   bool twoSided) {
    desc.depthStencil.depthTest = true;
    desc.depthStencil.depthWrite = m.depthWrite;
    desc.depthStencil.depthCompare = CompareOf(m.depthFunc);
    desc.depthStencil.stencilTest = m.stencil.enable;
    desc.depthStencil.stencilReadMask = m.stencil.readMask;
    desc.depthStencil.stencilWriteMask = m.stencil.writeMask;
    desc.depthStencil.stencilCompare = CompareOf(m.stencil.func);
    desc.depthStencil.stencilFail = StencilOpOf(m.stencil.fail);
    desc.depthStencil.stencilDepthFail = StencilOpOf(m.stencil.depthFail);
    desc.depthStencil.stencilPass = StencilOpOf(m.stencil.pass);
    // Route A's winding: counter-clockwise is the front; the game's fan winds
    // so toward the eye.
    desc.rasterizer.cull = m.cull == 1 || twoSided ? gfx::CullMode::None
                           : m.cull == 3           ? gfx::CullMode::Front
                                                   : gfx::CullMode::Back;
    desc.rasterizer.frontCCW = !mirrored;
    desc.rasterizer.depthBias = m.depthBias;
    desc.rasterizer.slopeScaledDepthBias = m.slopeBias;
}

void D4GameGBuffer::FillGBufferStates(gfx::GraphicsPipelineDesc& desc, const D4GameMaterial& m, bool mirrored,
                                      bool twoSided) {
    desc.inputSlotStrides[0] = kD4VertexStride;
    desc.inputSlotStrides[1] = 8;
    FillPassStates(desc, m, mirrored, twoSided);
    desc.rtvFormat = kFormats[0];
    for (u32 i = 1; i < kTargets; ++i)
        desc.extraRtvFormats[i - 1] = kFormats[i];
    desc.extraRtvCount = kTargets - 1;
    if (m.blended || m.family == D4Family::GBufferBlend) {
        // Layers 22, 18, 17 and 15 lay each target their program writes by its
        // own blend and channels; the game binds layer 17 the first alone.
        const u32 targets = m.layer == 17 ? 1 : m.targets;
        desc.blend = D4PassBlend(m.blends[0]);
        // A decal masks its velocity off: the ground's cover is bound there
        // (DrawDecals), and takes the alpha of what lays an albedo.
        if (m.layer == 15)
            desc.blend = {.enable = true, .srcAlpha = gfx::BlendFactor::One, .dstAlpha = gfx::BlendFactor::InvSrcAlpha,
                          .colorWrite = false, .alphaWrite = (m.blends[3].writeMask & 0x7) != 0};
        desc.independentBlend = true;
        for (u32 i = 1; i < kTargets; ++i) {
            desc.extraBlend[i - 1] = D4PassBlend(m.blends[i]);
            if (i >= targets)
                desc.extraBlend[i - 1].colorWrite = desc.extraBlend[i - 1].alphaWrite = false;
        }
    } else {
        desc.blend.colorWrite = desc.blend.alphaWrite = desc.extraColorWrite = m.colorWrite;
    }
    desc.dsvFormat = kDepthFormat;
}

gfx::SamplerHandle D4GameGBuffer::SamplerFor(i32 engineId) {
    if (const auto it = samplers_.find(engineId); it != samplers_.end())
        return it->second;
    return samplers_[engineId] = device_()->CreateSampler(D4SamplerDesc(engineId, frame_.anisotropy));
}

gfx::BufferHandle D4GameGBuffer::BonesFor(const std::shared_ptr<const D4GameSkin>& skin) {
    if (const auto it = bones_.find(skin.get()); it != bones_.end() && !it->second.skin.expired())
        return it->second.vb;
    if (skin->bones.empty())
        return gfx::BufferHandle::Invalid;
    auto* dev = device_();
    BoneStream& s = bones_[skin.get()];
    dev->Destroy(s.vb);
    s.skin = skin;
    s.vb = dev->CreateBuffer({.size = skin->bones.size() * sizeof(skin->bones[0]), .usage = gfx::BufferUsage::Vertex},
                             skin->bones.data());
    return s.vb;
}

gfx::BufferHandle D4GameGBuffer::MeshUvsFor(const std::shared_ptr<const D4GameSkin>& geoset) {
    if (const auto it = meshUvs_.find(geoset.get()); it != meshUvs_.end() && !it->second.skin.expired())
        return it->second.vb;
    if (geoset->meshUvs.empty())
        return gfx::BufferHandle::Invalid;
    auto* dev = device_();
    BoneStream& s = meshUvs_[geoset.get()];
    dev->Destroy(s.vb);
    s.skin = geoset;
    s.vb = dev->CreateBuffer(
        {.size = geoset->meshUvs.size() * sizeof(geoset->meshUvs[0]), .usage = gfx::BufferUsage::Vertex},
        geoset->meshUvs.data());
    return s.vb;
}

gfx::BufferHandle D4GameGBuffer::TreeFor(const std::shared_ptr<const D4GameSkin>& geoset) {
    if (const auto it = trees_.find(geoset.get()); it != trees_.end() && !it->second.skin.expired())
        return it->second.vb;
    if (geoset->tree.empty())
        return gfx::BufferHandle::Invalid;
    auto* dev = device_();
    BoneStream& s = trees_[geoset.get()];
    dev->Destroy(s.vb);
    s.skin = geoset;
    s.vb = dev->CreateBuffer({.size = geoset->tree.size() * sizeof(D4TreeVertex), .usage = gfx::BufferUsage::Vertex},
                             geoset->tree.data());
    return s.vb;
}

bool D4GameGBuffer::Prepare(const render_detail::DrawItem& item, bool forward, SurfaceTextures& store, Surface& s,
                            const char** why) const {
    if (!item.view || item.ghost || item.geoIdx < 0 || !item.view->geosets ||
        static_cast<usize>(item.geoIdx) >= item.view->geosets->size())
        return false;
    const render_detail::RenderableView& view = *item.view;
    const model::GPUGeoset& geo = (*view.geosets)[static_cast<usize>(item.geoIdx)];
    const D4SurfaceTable* table = TableOf(view);
    const D4Surface* surf = table ? table->Surface(item.key.surface) : nullptr;
    if (!surf || !surf->game || D4DrawsForward(surf->game->family) != forward)
        return false;
    s = Surface{};
    s.surface = surf;
    const D4GameMaterial& m = *surf->game;
    const auto refuse = [&](const char* reason) {
        if (why)
            *why = reason;
        return false;
    };
    if (geo.baseStride != kD4VertexStride)
        return refuse("its vertex is not the adapter's");

    // A deformed geoset is posed already and draws whole, as a static one.
    const bool skinned = geo.hasSkinning && !geo.deformActive && view.skinning;
    if (skinned && !surf->gameSkin)
        return refuse("it has no bone stream");
    if (skinned && surf->gameSkin->bones.size() != static_cast<usize>(geo.vertexCount))
        return refuse("its bone stream and its geoset differ in length");

    // Every texture the programs read, or the surface waits for route A.
    const auto resolve = [&](const std::vector<D4GameTexture>& kinds, const std::vector<i32>& indices,
                             std::span<gfx::TextureHandle> out) {
        std::fill(out.begin(), out.end(), gfx::TextureHandle::Invalid);
        for (usize t = 0; t < kinds.size() && t < out.size(); ++t) {
            if (const i32 own = table->PersonaTexture(kinds[t].persona); own >= 0 && view.textures)
                if (out[t] = view.textures->Get(own); out[t] != gfx::TextureHandle::Invalid)
                    continue;
            if (kinds[t].kind != D4GameTexture::Kind::Sno)
                continue;
            const i32 idx = t < indices.size() ? table->SkinTexture(indices[t]) : -1;
            if (idx < 0)
                continue; // nothing shipped: it reads zero, as the oracle's
            out[t] = view.textures ? view.textures->Get(idx) : gfx::TextureHandle::Invalid;
            if (out[t] == gfx::TextureHandle::Invalid)
                return false;
        }
        return true;
    };
    if (!resolve(m.textures, surf->gameTextures, store.ps) || !resolve(m.vsTextures, surf->gameVsTextures, store.vs))
        return false;
    if (m.depthPass && (!resolve(m.depthPass->textures, surf->gameDepthTextures, store.depthPs) ||
                        !resolve(m.depthPass->vsTextures, surf->gameDepthVsTextures, store.depthVs)))
        return false;
    if (m.meshUvs && (!surf->gameSkin || surf->gameSkin->meshUvs.size() != static_cast<usize>(geo.vertexCount)))
        return refuse("its mesh UVs and its geoset differ in length");
    if (m.tree && (!surf->gameSkin || !surf->gameSkin->wind ||
                   surf->gameSkin->tree.size() != static_cast<usize>(geo.vertexCount)))
        return refuse("its SpeedTree streams or wind are missing");

    s.game = &m;
    s.textures = store.ps;
    s.vsTextures = std::span(store.vs.data(), std::min(m.vsTextures.size(), store.vs.size()));
    if (m.depthPass) {
        s.depthTextures = store.depthPs;
        s.depthVsTextures =
            std::span(store.depthVs.data(), std::min(m.depthPass->vsTextures.size(), store.depthVs.size()));
    }
    if (m.meshUvs)
        s.meshUvs = surf->gameSkin;
    if (m.tree)
        s.tree = surf->gameSkin;
    s.look = &table->AppearanceOf(*surf);
    s.persona = table->Persona();
    s.motion = table->MotionOf(*surf);
    s.actorStencil = table->ActorStencil();
    s.druidForm = table->DruidForm();
    s.effect = table->EffectValues();
    s.effectFade = table->EffectFade();
    s.lookTwoSided = surf->lookTwoSided;
    s.inGameUnits = surf->inGameUnits;
    s.mirrored = view.mirrored;
    // A deformed geoset's vertices move by its actor's alone.
    const D4PoseHistory::Pose* last = history_ ? history_->Last(view.handle) : nullptr;
    s.world = view.worldTransform;
    if (last)
        s.prevWorld = last->world;
    s.vb = geo.Stream(core::StreamId::Base);
    s.ib = geo.ib;
    s.indexCount = static_cast<u32>(geo.indexCount);
    s.vertexCount = static_cast<u32>(geo.vertexCount);
    if (skinned) {
        s.skin = surf->gameSkin;
        s.offsets = view.skinning->OffsetMatrices();
        s.nodeCount = view.skinning->NodeCount();
        if (last && last->offsets.size() == static_cast<usize>(s.nodeCount))
            s.prevOffsets = last->offsets.data();
    }
    return true;
}

bool D4GameGBuffer::Draw(const render_detail::DrawItem& item) {
    return Lay(item, false);
}

bool D4GameGBuffer::Lay(const render_detail::DrawItem& item, bool blend) {
    if (!open_)
        return false;
    const D4SurfaceTable* table = item.view ? TableOf(*item.view) : nullptr;
    const D4Surface* surf = table ? table->Surface(item.key.surface) : nullptr;
    if (surf && surf->game && (surf->game->family == D4Family::GBufferBlend) != blend)
        return false;
    SurfaceTextures store;
    Surface s;
    const char* why = nullptr;
    // What will not change frame to frame is said once.
    const auto refuse = [&] {
        if (why && s.surface && refused_.insert(s.surface).second)
            std::fprintf(stderr, "[d4] the G-buffer pass (%s) leaves a '%s' surface to route A: %s\n",
                         GamePrograms() ? "the game's programs" : "the module", s.surface->shader.c_str(), why);
        return false;
    };
    if (!Prepare(item, false, store, s, &why) || !DrawSurface(s, &why))
        return refuse();
    // Where nothing can light the targets, route A keeps the surface.
    if (!CanLight())
        return true;
    drawn_.insert({item.view->handle, item.key.surface});
    TakeLights(item.view->surfaceTable);
    return true;
}

void D4GameGBuffer::TakeLights(const core::ISurfaceTable* table) {
    if (!table || table->Product() != core::ProductId::D4)
        return;
    if (const auto& lights = static_cast<const D4SurfaceTable*>(table)->GameLights())
        lights_ = lights;
}

const char* D4GameGBuffer::StreamsMissing(const Surface& s, u8 vsFlags) {
    if ((vsFlags & kD4RetailReadsMeshUvs) && !s.meshUvs)
        return "its vertex program reads the mesh's uv2 and uv3, which its surface has not";
    if ((vsFlags & kD4RetailReadsTree) && (!s.tree || !s.tree->wind))
        return "its vertex program reads SpeedTree's streams and wind, which its surface has not";
    return nullptr;
}

bool D4GameGBuffer::BindModelStreams(gfx::IGFXCommandList* cmd, const Surface& s, u8 vsFlags) {
    if (!Init())
        return false;
    // Every backend reads the bone stream at the pipeline's stride, so a rigid
    // draw's runs as long as its record.
    if (vsFlags & kD4RetailReadsBones) {
        const gfx::BufferHandle bones = s.skin ? BonesFor(s.skin) : RigidStream(s.vertexCount);
        if (bones == gfx::BufferHandle::Invalid)
            return false;
        cmd->BindVertexBuffer(1, bones, 8);
    }
    if (vsFlags & kD4RetailReadsMeshUvs) {
        const gfx::BufferHandle uvs = s.meshUvs ? MeshUvsFor(s.meshUvs) : gfx::BufferHandle::Invalid;
        if (uvs == gfx::BufferHandle::Invalid)
            return false;
        cmd->BindVertexBuffer(2, uvs, sizeof(Vector4f));
    }
    if (vsFlags & kD4RetailReadsTree) {
        const gfx::BufferHandle tree = s.tree ? TreeFor(s.tree) : gfx::BufferHandle::Invalid;
        if (tree == gfx::BufferHandle::Invalid)
            return false;
        cmd->BindVertexBuffer(3, tree, sizeof(D4TreeVertex));
    }
    cmd->BindVertexBuffer(0, s.vb, kD4VertexStride);
    cmd->BindIndexBuffer(s.ib, gfx::Format::R32_UINT);
    return true;
}

namespace {
using Palette = std::array<bls::ShaderBone, kD4PaletteBones>;

/// @p seg's palette of the @p count nodes' skinning matrices @p offsets.
Palette PaletteOf(const D4GameSkin::Segment& seg, const Matrix44f* offsets, i32 count) {
    Palette out;
    for (usize k = 0; k < out.size(); ++k) {
        const i32 node = k < seg.nodes.size() ? seg.nodes[k] : -1;
        bls::PackBone(out[k], offsets && node >= 0 && node < count ? offsets[node] : Matrix44f::identity());
    }
    return out;
}
} // namespace

bool D4GameGBuffer::DrawPosed(gfx::IGFXCommandList* cmd, const Surface& s) {
    if (!s.skin) {
        cmd->BindConstantBuffer(gfx::ShaderStage::Vertex, 2, identityPose_);
        cmd->DrawIndexed(s.indexCount);
        return true;
    }
    auto* dev = device_();
    D4ModulePoseCb pose;
    static_assert(sizeof(Palette) == sizeof(pose.bones));
    for (const D4GameSkin::Segment& seg : s.skin->segments) {
        if (seg.indexCount == 0 || seg.firstIndex + seg.indexCount > s.indexCount)
            continue;
        const Palette now = PaletteOf(seg, s.offsets, s.nodeCount);
        const Palette last = PaletteOf(seg, s.prevOffsets ? s.prevOffsets : s.offsets, s.nodeCount);
        std::memcpy(pose.bones.data(), now.data(), sizeof(now));
        std::memcpy(pose.temporalBones.data(), last.data(), sizeof(last));
        if (!Write(*dev, cbPose_, pose))
            return false;
        cmd->BindConstantBuffer(gfx::ShaderStage::Vertex, 2, cbPose_);
        cmd->DrawIndexed(seg.indexCount, seg.firstIndex);
    }
    return true;
}

bool D4GameGBuffer::DrawSurface(const Surface& s, const char** why) {
    if (!open_ || !s.game || !s.look || s.vb == gfx::BufferHandle::Invalid || s.ib == gfx::BufferHandle::Invalid)
        return false;
    for (const auto* list : {&s.game->textures, &s.game->vsTextures}) {
        for (const D4GameTexture& t : *list) {
            if (t.kind == D4GameTexture::Kind::Volume) {
                if (why)
                    *why = "it reads the froxel fog volume, which route B has not yet";
                return false;
            }
        }
    }
    if (s.game->prePass)
        return DrawAfterDepthPass(s, why);
    if (ModuleFirst()) {
        bool miss = false;
        if (DrawModule(s, why, &miss))
            return true;
        // The check arm leaves what the module lacks to the game's programs.
        if (!miss || !GamePrograms())
            return false;
        if (why)
            *why = nullptr;
    }
    return GamePrograms() && DrawNative(s, why);
}

bool D4GameGBuffer::DrawAfterDepthPass(const Surface& s, const char** why) {
    const auto fail = [&](const char* reason) {
        if (why)
            *why = reason;
        return false;
    };
    const D4GameMaterial* depth = s.game->depthPass.get();
    if (!ModuleFirst())
        return fail("it draws only where its depth pre-pass did, which the game's programs do not run");
    if (!depth)
        return fail("its depth pre-pass cannot run");
    // Both passes' slots or neither: a depth with no G-buffer under it would light as a hole.
    D4RetailPrograms::Pair pair;
    if (module_->Find(depth->vsProgram, depth->psProgram, pair) != D4RetailMiss::None)
        return fail("its depth pre-pass is not in the module");
    if (const D4RetailMiss r = module_->Find(s.game->vsProgram, s.game->psProgram, pair); r != D4RetailMiss::None)
        return fail(D4RetailMissName(r));
    Surface pre = s;
    pre.game = depth;
    pre.textures = s.depthTextures;
    pre.vsTextures = s.depthVsTextures;
    bool miss = false;
    return DrawModule(pre, why, &miss) && DrawModule(s, why, &miss);
}

bool D4GameGBuffer::DrawNative(const Surface& s, const char** why) {
    const D4GameMaterial& m = *s.game;
    const auto fail = [&](const char* reason) {
        if (why)
            *why = reason;
        return false;
    };
    if (m.instanced)
        return fail("its vertex program reads the instance stream, which route B has not");
    if (!m.vsTextures.empty())
        return fail("its vertex program reads textures, which route B's one texture table cannot hold apart");
    const gfx::PipelineHandle pso = PipelineFor(m, s.mirrored, s.lookTwoSided);
    if (pso == gfx::PipelineHandle::Invalid)
        return fail("its pipeline failed");
    const gfx::BufferHandle stream = s.skin ? BonesFor(s.skin) : rigidBones_;
    if (stream == gfx::BufferHandle::Invalid)
        return false;

    auto* dev = device_();
    const DrawFrame f = FrameFor(s);
    D4CbCommon common = m.rows.common;
    FillD4GameObject(common, f.world, f.prevWorld, f.view);
    D4CbAppearance appearance = m.rows.appearance;
    FillD4GameLook(appearance, frame_.time, s.lookTwoSided);
    D4CbActor actor = m.rows.actor;
    FillD4GameActor(actor, *s.look, s.druidForm, s.effect, s.effectFade.z);
    if (s.persona)
        s.persona->Fill(actor);
    D4CbMatTex matTex = m.rows.matTex;
    MoveD4GameMaterial(m, s.motion, common, matTex, actor);
    D4CbOther other{};
    FillD4GameOther(other, f.view.view, frame_.time);
    if (!Write(*dev, cbCommon_, common) || !Write(*dev, cbAppearance_, appearance) ||
        !Write(*dev, cbActor_, actor) || !Write(*dev, cbOther_, other) || !Write(*dev, cbMatTex_, matTex))
        return false;

    auto* cmd = dev->GetImmediateContext();
    auto* native = cmd->NativeDxil();
    cmd->BindPipeline(pso);
    cmd->SetStencilRef(static_cast<u32>(m.stencil.ref | s.actorStencil));
    native->SetConstants(kRegStatic, f.statics);
    native->SetConstants(kRegCommon, cbCommon_);
    native->SetConstants(kRegAppearance, cbAppearance_);
    native->SetConstants(kRegActor, cbActor_);
    native->SetConstants(kRegOther, cbOther_);
    native->SetConstants(kRegMatTex, cbMatTex_);
    for (u32 t = 0; t < gfx::NativeDxilLimits::kTextures; ++t)
        native->SetTexture(t, EngineTexture(t < m.textures.size() ? &m.textures[t] : nullptr,
                                            t < s.textures.size() ? s.textures[t] : gfx::TextureHandle::Invalid));
    for (usize k = 0; k < m.samplers.size() && k < gfx::NativeDxilLimits::kSamplers; ++k)
        native->SetSampler(static_cast<u32>(k), SamplerFor(m.samplers[k]));
    cmd->BindVertexBuffer(0, s.vb, kD4VertexStride);
    cmd->BindVertexBuffer(1, stream, s.skin ? 8u : 0u);
    cmd->BindIndexBuffer(s.ib, gfx::Format::R32_UINT);

    if (!s.skin) {
        native->SetConstants(kRegBones, identityBones_);
        native->SetConstants(kRegPrevBones, identityBones_);
        cmd->DrawIndexed(s.indexCount);
        return true;
    }
    for (const D4GameSkin::Segment& seg : s.skin->segments) {
        if (seg.indexCount == 0 || seg.firstIndex + seg.indexCount > s.indexCount)
            continue;
        if (!Write(*dev, cbBones_, PaletteOf(seg, s.offsets, s.nodeCount)) ||
            !Write(*dev, cbPrevBones_, PaletteOf(seg, s.prevOffsets ? s.prevOffsets : s.offsets, s.nodeCount)))
            return false;
        native->SetConstants(kRegBones, cbBones_);
        native->SetConstants(kRegPrevBones, cbPrevBones_);
        cmd->DrawIndexed(seg.indexCount, seg.firstIndex);
    }
    return true;
}

bool D4GameGBuffer::DrawModule(const Surface& s, const char** why, bool* miss) {
    const D4GameMaterial& m = *s.game;
    D4RetailPrograms::Pair pair;
    if (const D4RetailMiss r = module_->Find(m.vsProgram, m.psProgram, pair); r != D4RetailMiss::None) {
        *miss = true;
        if (why)
            *why = D4RetailMissName(r);
        return false;
    }
    const u8 flags = pair.vs->flags;
    if (const char* lacks = StreamsMissing(s, flags)) {
        if (why)
            *why = lacks;
        return false;
    }
    const gfx::PipelineHandle pso =
        ModulePipelineFor(m, pair.vsShader, pair.psShader, flags, s.mirrored, s.lookTwoSided);
    if (pso == gfx::PipelineHandle::Invalid) {
        if (why)
            *why = "its module pipeline failed";
        return false;
    }
    const bool tree = (flags & kD4RetailReadsTree) != 0;

    auto* dev = device_();
    const DrawFrame f = FrameFor(s);
    D4ModuleDrawCb draw{};
    draw.common = m.rows.common;
    FillD4GameObject(draw.common, f.world, f.prevWorld, f.view);
    draw.appearance = m.rows.appearance;
    FillD4GameLook(draw.appearance, frame_.time, s.lookTwoSided);
    draw.actor = m.rows.actor;
    FillD4GameActor(draw.actor, *s.look, s.druidForm, s.effect, s.effectFade.z);
    if (s.persona)
        s.persona->Fill(draw.actor);
    FillD4GameOther(draw.other, f.view.view, frame_.time);
    draw.matTex = m.rows.matTex;
    MoveD4GameMaterial(m, s.motion, draw.common, draw.matTex, draw.actor);
    if (tree) {
        FillTreeInstance(draw.instance, f.world);
        // [my call] The pigment map's projection (gOther 66, 67, 69), as the
        // force-sim map's (FillD4GameOther).
        draw.other[66] = {0.0f, 0.0f, 0.0f, 0.5f};
        draw.other[67] = {0.0f, 0.0f, 0.0f, 0.5f};
        draw.other[69] = {0.0f, 0.0f, 0.0f, 1.0f};
        const D4TreeWind& wind = winds_->Step(s.tree->wind, frame_.time);
        const std::array<Vector4f, 27> rows = wind.Constants();
        if (wind.Version() == 8)
            std::copy_n(rows.begin(), kD4CbWind8Rows, draw.wind8.begin());
        else
            std::copy_n(rows.begin(), kD4CbWind9Rows, draw.wind9.begin());
    } else if (flags & kD4RetailReadsInstance) {
        FillInstance(draw.instance, f.world, f.prevWorld, s.effect, s.effectFade);
    }
    if (!Write(*dev, cbDraw_, draw))
        return false;

    auto* cmd = dev->GetImmediateContext();
    cmd->BindPipeline(pso);
    cmd->SetStencilRef(static_cast<u32>(m.stencil.ref | s.actorStencil));
    for (const gfx::ShaderStage stage : {gfx::ShaderStage::Vertex, gfx::ShaderStage::Pixel}) {
        cmd->BindConstantBuffer(stage, 0, f.statics);
        cmd->BindConstantBuffer(stage, 1, cbDraw_);
    }
    const auto bindStage = [&](gfx::ShaderStage stage, const D4RetailSlot& slot, std::span<const gfx::TextureHandle> bound,
                               const std::vector<D4GameTexture>& kinds, const std::vector<i32>& samplers) {
        for (u32 t = 0; t < kD4RetailTextureRegisters; ++t) {
            if ((slot.textures >> t & 1u) == 0)
                continue;
            const gfx::TextureHandle h = EngineTexture(t < kinds.size() ? &kinds[t] : nullptr,
                                                       t < bound.size() ? bound[t] : gfx::TextureHandle::Invalid);
            cmd->BindShaderResource(stage, t, h != gfx::TextureHandle::Invalid ? h : zero_);
        }
        for (u32 k = 0; k < kD4RetailSamplerRegisters; ++k)
            if (slot.samplers >> k & 1u)
                cmd->BindSampler(stage, k, SamplerFor(k < samplers.size() ? samplers[k] : 0));
    };
    bindStage(gfx::ShaderStage::Pixel, *pair.ps, s.textures, m.textures, m.samplers);
    bindStage(gfx::ShaderStage::Vertex, *pair.vs, s.vsTextures, m.vsTextures, m.vsSamplers);
    return BindModelStreams(cmd, s, flags) && DrawPosed(cmd, s);
}

bool D4GameGBuffer::DrawView(DebugView debugView, gfx::TextureHandle color, gfx::Format colorFormat,
                             gfx::TextureHandle sceneDepth, const Matrix44f& cameraView) {
    switch (debugView) {
    case DebugView::Albedo:
    case DebugView::Normal:
    case DebugView::Roughness:
    case DebugView::Metalness:
    case DebugView::MaterialAo:
        break;
    default:
        return false;
    }
    auto* dev = device_();
    if (!dev || depth_ == gfx::TextureHandle::Invalid || color == gfx::TextureHandle::Invalid)
        return false;
    using namespace whiteout::flakes::Shaders;
    if (viewVs_ == gfx::ShaderHandle::Invalid) {
        const gfx::GfxApi api = dev->GetApi();
        const auto make = [&](gfx::ShaderStage stage, const u8* dxbc, usize dxbcN, const u8* spv, usize spvN,
                              const u8* wgsl, usize wgslN, const u8* mtl, usize mtlN) {
            const bool vk = api == gfx::GfxApi::Vulkan, wg = api == gfx::GfxApi::WebGPU,
                       mt = api == gfx::GfxApi::Metal;
            const u8* b = vk ? spv : wg ? wgsl : mt ? mtl : dxbc;
            const usize n = vk ? spvN : wg ? wgslN : mt ? mtlN : dxbcN;
            return n > 1 ? dev->CreateShader(stage, b, n) : gfx::ShaderHandle::Invalid;
        };
#define WDX_D4_VIEW_BLOB(name)                                                                     \
    k##name, sizeof(k##name), k##name##Spv, sizeof(k##name##Spv), k##name##Wgsl,                   \
        sizeof(k##name##Wgsl), k##name##Mtl, sizeof(k##name##Mtl)
        viewVs_ = make(gfx::ShaderStage::Vertex, WDX_D4_VIEW_BLOB(D4GameViewVS));
        viewPs_ = make(gfx::ShaderStage::Pixel, WDX_D4_VIEW_BLOB(D4GameViewPS));
#undef WDX_D4_VIEW_BLOB
        viewCb_ = dev->CreateBuffer(
            {.size = sizeof(ViewCb), .usage = gfx::BufferUsage::Constant | gfx::BufferUsage::CpuWritable});
    }
    gfx::PipelineHandle& pso = viewPsos_[colorFormat];
    if (pso == gfx::PipelineHandle::Invalid) {
        gfx::GraphicsPipelineDesc desc{};
        desc.vs = viewVs_;
        desc.ps = viewPs_;
        desc.depthStencil.depthTest = false;
        desc.depthStencil.depthWrite = false;
        desc.rasterizer.cull = gfx::CullMode::None;
        desc.rtvFormat = colorFormat;
        desc.dsvFormat = gfx::Format::Unknown;
        pso = dev->CreateGraphicsPipeline(desc);
    }
    if (pso == gfx::PipelineHandle::Invalid)
        return false;
    // The view's axes in the world: the rows of V⁻¹'s 3 x 3.
    const Matrix44f inv = Matrix44f::inverse(cameraView);
    if (auto* c = static_cast<ViewCb*>(dev->MapBuffer(viewCb_))) {
        *c = ViewCb{{static_cast<u32>(debugView), groundLaid_ ? 1u : 0u, 0, 0},
                    {{inv.data[0][0], inv.data[0][1], inv.data[0][2], 0.0f},
                     {inv.data[1][0], inv.data[1][1], inv.data[1][2], 0.0f},
                     {inv.data[2][0], inv.data[2][1], inv.data[2][2], 0.0f}}};
        dev->UnmapBuffer(viewCb_);
    }
    auto* cmd = dev->GetImmediateContext();
    cmd->BeginRenderPassLoad(color, gfx::TextureHandle::Invalid, 1.0f, 0);
    cmd->SetViewport({0, 0, static_cast<f32>(width_), static_cast<f32>(height_), 0, 1});
    cmd->BindPipeline(pso);
    cmd->BindConstantBuffer(gfx::ShaderStage::Pixel, 0, viewCb_);
    const gfx::TextureHandle inputs[6] = {Target(1), Target(2),  Target(3),
                                          depth_,    sceneDepth, groundLaid_ ? GroundCover() : Target(3)};
    for (u32 i = 0; i < 6; ++i)
        cmd->BindShaderResource(gfx::ShaderStage::Pixel, i, inputs[i]);
    cmd->Draw(3);
    cmd->EndRenderPass();
    for (u32 i = 0; i < 6; ++i)
        cmd->BindShaderResource(gfx::ShaderStage::Pixel, i, gfx::TextureHandle::Invalid);
    return true;
}

} // namespace whiteout::flakes::renderer::profiles::diablo4
