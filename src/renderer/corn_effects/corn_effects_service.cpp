#include "renderer/corn_effects/corn_effects_service.h"

#include "renderer/assets/asset_manager.h"
#include "renderer/assets/sampler_asset_manager.h"
#include "renderer/assets/texture_asset_manager.h"
#include "renderer/bls/bls_cb_layout.h"
#include "renderer/bls/bls_draw_helpers.h"
#include "renderer/bls/bls_pso_builder.h"
#include "renderer/bls/scoped_cb.h"
#include "renderer/corn_effects/corn_effects_vertex.h"
#include "renderer/profiles/diablo2r/d2r_light_rig.h"

#include <cornflakes/interface/asset/effect_asset_model.hpp>
#include <cornflakes/interface/binding/effect_binder.hpp>
#include <cornflakes/interface/binding/effect_execution_plan.hpp>
#include <cornflakes/interface/binding/layer_program.hpp>
#include <cornflakes/interface/core/arena.hpp>
#include <cornflakes/interface/diagnostics/issue.hpp>
#include <cornflakes/interface/render/render_packet.hpp>
#include <cornflakes/interface/schema/handles.hpp>
#include <cornflakes/interface/service/service_types.hpp>
#include <cornflakes/interface/sim/effect_runtime.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <unordered_set>

namespace whiteout::flakes::renderer::corn_effects {

namespace {
// Must match the constants in corn_effects_gfx_backend.cpp — these are
// the BLS shader permutation indices for the basic UV-with-vertex-color
// corn-fx variant. If we use the wrong perm we end up with a shader
// that doesn't sample the diffuse texture and every particle renders
// white regardless of texture state.
constexpr u32 kVsPermBasicUVWithVC = 10;
constexpr u32 kPsPermBasicUVWithVC = (0 * 3 + 1) * 32 + 0x08;
} // namespace

CornEffectsService::CornEffectsService() = default;

CornEffectsService::~CornEffectsService() {
    std::lock_guard<std::mutex> lock(mutex_);
    emitters_.clear();
}

void CornEffectsService::AddCornEmitter(ActorId model, i32 emitterId,
                                        std::unique_ptr<CornEffectsEmitter> emitter) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!emitter->HasSimFrame())
        emitter->gameToCornEffectsScale_ = gameToCornEffectsScale_;
    emitter->SetBackendInit(backendInit_);
    emitter->SetFrameArena(&frameArena_);
    emitter->SetResourceProviders(&meshProvider_, &textureProvider_, &meshProvider_);
    emitters_[{model, emitterId}] = std::move(emitter);
}

void CornEffectsService::SetContentProvider(io::IContentProvider* content) {
    std::lock_guard<std::mutex> lock(mutex_);
    meshProvider_.SetContentProvider(content);
    textureProvider_.SetContentProvider(content);
}

void CornEffectsService::SetBackendInit(const std::optional<CornEffectsGfxBackend::Init>& init) {
    std::lock_guard<std::mutex> lock(mutex_);
    backendInit_ = init;
    for (auto& [k, e] : emitters_) {
        e->SetBackendInit(backendInit_);
    }
}

void CornEffectsService::SetFrameInputs(const CornEffectsFrameInputs& fi) {
    std::lock_guard<std::mutex> lock(mutex_);
    frameInputs_ = fi;
    if (gameToCornEffectsScale_ > 0.0f) {
        frameInputs_.cornEffectsScale = 1.0f / gameToCornEffectsScale_;
    }
    for (auto& [k, e] : emitters_) {
        e->SetFrameInputs(frameInputs_);
    }
}

void CornEffectsService::RemoveModel(ActorId model) {
    std::lock_guard<std::mutex> lock(mutex_);
    for (auto it = emitters_.begin(); it != emitters_.end();) {
        if (it->first.model == model) {
            RetireMeshChildren(it->first);
            it = emitters_.erase(it);
        } else {
            ++it;
        }
    }
}

std::vector<std::pair<i32, std::unique_ptr<CornEffectsEmitter>>> CornEffectsService::DetachModel(ActorId model) {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<std::pair<i32, std::unique_ptr<CornEffectsEmitter>>> out;
    for (auto it = emitters_.begin(); it != emitters_.end();) {
        if (it->first.model != model) {
            ++it;
            continue;
        }
        RetireMeshChildren(it->first);
        out.emplace_back(it->first.id, std::move(it->second));
        it = emitters_.erase(it);
    }
    return out;
}

bool CornEffectsService::RemoveEmitter(ActorId model, i32 emitterId) {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto it = emitters_.find({model, emitterId});
    if (it == emitters_.end())
        return false;
    RetireMeshChildren(it->first);
    emitters_.erase(it);
    return true;
}

void CornEffectsService::Clear() {
    std::lock_guard<std::mutex> lock(mutex_);
    for (const auto& [k, e] : emitters_)
        RetireMeshChildren(k);
    emitters_.clear();
    // Before the device's asset managers go (RenderPipeline's teardown).
    d2rDraw_.ReleaseSlots(backendInit_ ? backendInit_->assets : nullptr);
}

void CornEffectsService::SetChildHandleAllocator(particle::ChildOutputChannel::HandleAllocator alloc) {
    std::lock_guard<std::mutex> lock(mutex_);
    childAlloc_ = std::move(alloc);
}

void CornEffectsService::DrainChildModelEvents(std::vector<particle::ChildModelEvent>& out) {
    std::lock_guard<std::mutex> lock(mutex_);
    for (auto& ev : childEvents_)
        out.push_back(std::move(ev));
    childEvents_.clear();
}

bool CornEffectsService::WantsSceneDepth() const {
    std::lock_guard<std::mutex> lock(mutex_);
    bool wants = false;
    for (const auto& [k, e] : emitters_)
        e->ForEachBackend([&](CornEffectsGfxBackend& b) { wants = wants || b.WantsSceneDepth(); });
    return wants;
}

void CornEffectsService::RetireMeshChildren(const EmitterKey& key) {
    const auto found = meshChildren_.find(key);
    if (found == meshChildren_.end())
        return;
    for (const auto& [childKey, handle] : found->second) {
        particle::ChildModelEvent ev;
        ev.kind = particle::ChildModelEvent::Kind::Death;
        ev.owner = key.model;
        ev.emitterId = key.id;
        ev.childHandle = handle;
        childEvents_.push_back(ev);
    }
    meshChildren_.erase(found);
}

void CornEffectsService::UpdateMeshChildren() {
    for (auto& [key, emitter] : emitters_) {
        std::map<MeshChildKey, u32>& had = meshChildren_[key];
        std::map<MeshChildKey, u32> now;
        emitter->ForEachBackend([&](CornEffectsGfxBackend& b) {
            for (const auto& m : b.Pending().meshes) {
                const MeshChildKey childKey{&b, m.layerIdx, m.rendererIdx, m.selfId};
                particle::ChildModelEvent ev;
                ev.owner = key.model;
                ev.emitterId = key.id;
                ev.transform = m.transform;
                const auto old = had.find(childKey);
                if (old != had.end()) {
                    ev.kind = particle::ChildModelEvent::Kind::Transform;
                    ev.childHandle = old->second;
                    now.emplace(childKey, old->second);
                    had.erase(old);
                } else {
                    // A Warcraft III model, by its archive-relative path: the
                    // PE1 route, whose template the effect's load preloaded.
                    const u32 handle = childAlloc_ ? childAlloc_() : 0;
                    if (handle == 0)
                        continue;
                    ev.kind = particle::ChildModelEvent::Kind::Birth;
                    ev.childHandle = handle;
                    ev.route = particle::ChildModelEvent::Route::Pe1Template;
                    ev.path = std::string(b.MeshPath(m.layerIdx, m.rendererIdx));
                    now.emplace(childKey, handle);
                }
                childEvents_.push_back(std::move(ev));
            }
        });
        for (const auto& [childKey, handle] : had) {
            particle::ChildModelEvent ev;
            ev.kind = particle::ChildModelEvent::Kind::Death;
            ev.owner = key.model;
            ev.emitterId = key.id;
            ev.childHandle = handle;
            childEvents_.push_back(ev);
        }
        had = std::move(now);
    }
}

CornEffectsEmitter* CornEffectsService::GetEmitter(ActorId model, i32 emitterId) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = emitters_.find({model, emitterId});
    return (it != emitters_.end()) ? it->second.get() : nullptr;
}

bool CornEffectsService::ComputeWorldParticleBounds(ActorId model, i32 emitterId, Vector3f& outMin,
                                                    Vector3f& outMax) const {
    namespace cf = ::whiteout::cornflakes;
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = emitters_.find({model, emitterId});
    if (it == emitters_.end())
        return false;
    const auto* rt = it->second->LiveRuntime();
    if (!rt)
        return false;

    // Render-packet Position/Size are corn-space; the GPU multiplies by
    // cornEffectsScale (= 1/gameToCornEffectsScale) to reach world units. Pad
    // the AABB by each billboard's radius so its quad isn't clipped.
    Vector3f lo{1e30f, 1e30f, 1e30f}, hi{-1e30f, -1e30f, -1e30f};
    bool have = false;
    for (const auto& pkt : rt->lastPackets()) {
        if (pkt.particleCount == 0)
            continue;
        auto posBytes = pkt.slots[static_cast<std::size_t>(cf::RenderSlot::Position)];
        const std::size_t n = std::min<std::size_t>(pkt.particleCount,
                                                    posBytes.size() / sizeof(cf::Float3));
        if (n == 0)
            continue;
        const auto* pos = reinterpret_cast<const cf::Float3*>(posBytes.data());
        auto sizeBytes = pkt.slots[static_cast<std::size_t>(cf::RenderSlot::Size)];
        const f32* sz = sizeBytes.size() >= n * sizeof(f32)
                            ? reinterpret_cast<const f32*>(sizeBytes.data())
                            : nullptr;
        for (std::size_t p = 0; p < n; ++p) {
            const f32 r = (sz && std::isfinite(sz[p])) ? std::max(0.0f, sz[p]) : 0.0f;
            lo.x = std::min(lo.x, pos[p].x - r);
            lo.y = std::min(lo.y, pos[p].y - r);
            lo.z = std::min(lo.z, pos[p].z - r);
            hi.x = std::max(hi.x, pos[p].x + r);
            hi.y = std::max(hi.y, pos[p].y + r);
            hi.z = std::max(hi.z, pos[p].z + r);
            have = true;
        }
    }
    if (!have)
        return false;

    // The draw-time scale about the emitter the popcorn VS applies (the vertex
    // pivot), so a node scaled up is not culled at its unscaled size.
    const Vector4f pivot = it->second->LivePivot();
    const f32 w = std::max(pivot.w, 0.0f);
    lo = {pivot.x + (lo.x - pivot.x) * w, pivot.y + (lo.y - pivot.y) * w,
          pivot.z + (lo.z - pivot.z) * w};
    hi = {pivot.x + (hi.x - pivot.x) * w, pivot.y + (hi.y - pivot.y) * w,
          pivot.z + (hi.z - pivot.z) * w};

    it->second->SimBoxToWorld(lo, hi, outMin, outMax);
    return true;
}

bool CornEffectsService::CollectWorldPoints(ActorId model, i32 emitterId,
                                            std::vector<std::pair<u32, Vector3f>>& out) const {
    namespace cf = ::whiteout::cornflakes;
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = emitters_.find({model, emitterId});
    if (it == emitters_.end())
        return false;
    const auto* rt = it->second->LiveRuntime();
    if (!rt)
        return false;
    // As ComputeWorldParticleBounds: the draw-time scale about the pivot, then
    // corn space to game units.
    const Vector4f pivot = it->second->LivePivot();
    const f32 w = std::max(pivot.w, 0.0f);
    for (const auto& pkt : rt->lastPackets()) {
        const auto posBytes = pkt.slots[static_cast<std::size_t>(cf::RenderSlot::Position)];
        const std::size_t n = std::min<std::size_t>(pkt.particleCount, posBytes.size() / sizeof(cf::Float3));
        const auto* pos = reinterpret_cast<const cf::Float3*>(posBytes.data());
        for (std::size_t p = 0; p < n; ++p) {
            const Vector3f at{pivot.x + (pos[p].x - pivot.x) * w, pivot.y + (pos[p].y - pivot.y) * w,
                              pivot.z + (pos[p].z - pivot.z) * w};
            out.emplace_back(pkt.layer.value, it->second->SimToWorldPoint(at));
        }
    }
    return true;
}

void CornEffectsService::CollectD2rLights(std::vector<D2rEffectLight>& out) const {
    std::lock_guard<std::mutex> lock(mutex_);
    CollectD2rLightsLocked(out);
}

void CornEffectsService::D2rLights(f32 rigKey, D2rFxLights& out) const {
    std::vector<D2rEffectLight> lights;
    CollectD2rLights(lights);
    PackD2rLights(lights, rigKey, out);
}

void CornEffectsService::PackD2rLights(std::vector<D2rEffectLight>& lights, f32 rigKey, D2rFxLights& out) {
    // Past the programs' 16, the strongest. The rig's key stands for the
    // game's daylight key (power 35 in `env/vis/1_default_day.json`, whose
    // unit lights are 500 to 2125, as effects' are), so their intensities scale
    // by the same ratio.
    if (lights.size() > D2rFxLights::kMax) {
        const auto weight = [](const D2rEffectLight& l) {
            return (l.radiance.x + l.radiance.y + l.radiance.z) * l.range;
        };
        std::partial_sort(lights.begin(), lights.begin() + D2rFxLights::kMax, lights.end(),
                          [&](const auto& a, const auto& b) { return weight(a) > weight(b); });
        lights.resize(D2rFxLights::kMax);
    }
    const f32 toRig = rigKey / 35.0f;
    out = {};
    out.info = {static_cast<f32>(lights.size()), 0.0f, 0.0f, 0.0f};
    for (usize i = 0; i < lights.size(); ++i) {
        const auto& l = lights[i];
        out.pos[i] = {l.position.x, l.position.y, l.position.z, l.range};
        out.color[i] = {l.radiance.x * toRig, l.radiance.y * toRig, l.radiance.z * toRig, l.exponent};
        out.falloff[i] = {0.092903f * l.feetPerUnit * l.feetPerUnit, 0.0f, 0.0f, 0.0f};
    }
}

void CornEffectsService::CollectD2rLightsLocked(std::vector<D2rEffectLight>& out) const {
    for (const auto& [k, e] : emitters_) {
        e->ForEachBackend([&](const CornEffectsGfxBackend& be) {
            if (!be.IsD2r() || be.Pending().d2rLights.empty())
                return;
            // As vsD2rFxMesh places a particle: scaled about the pivot, then
            // the sim's frame (row vectors).
            const Vector4f pivot = be.InstancePivot();
            const f32 w = std::max(pivot.w, 0.0f);
            const Matrix44f& m = be.SimToWorld();
            const f32 worldPerSim = be.WorldUnitsPerSimUnit() * w;
            if (!(worldPerSim > 0.0f))
                return;
            for (const auto& l : be.Pending().d2rLights) {
                const Vector3f at{pivot.x + (l.position.x - pivot.x) * w, pivot.y + (l.position.y - pivot.y) * w,
                                  pivot.z + (l.position.z - pivot.z) * w};
                D2rEffectLight o;
                for (int j = 0; j < 3; ++j)
                    (&o.position.x)[j] = at.x * m.data[0][j] + at.y * m.data[1][j] + at.z * m.data[2][j] + m.data[3][j];
                o.radiance = l.radiance;
                o.range = l.range * worldPerSim;
                o.exponent = l.exponent;
                o.feetPerUnit = 1.0f / worldPerSim;
                out.push_back(o);
            }
        });
    }
}

bool CornEffectsService::TrackedMesh(ActorId model, i32 emitterId, TrackedMeshDraw& out) const {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto it = emitters_.find({model, emitterId});
    if (it == emitters_.end() || !it->second->live_.backend)
        return false;
    const CornEffectsGfxBackend& be = *it->second->live_.backend;
    const auto& tracked = be.Pending().tracked;
    if (tracked.empty())
        return false;
    const auto& t = tracked.front();
    const CornEffectsGfxBackend::D2rFxState* st = be.D2rState(t.layerIdx, t.rendererIdx);
    if (!st)
        return false;
    out.material = st->material;
    out.inputs = t.inputs;
    out.color = t.color;
    out.worldPerSim = be.WorldUnitsPerSimUnit();
    out.displaceST = t.displaceST;
    out.displaceDistance = t.displaceDistance;
    for (u32 m = 0; m < D2rFxMaterial::MapCount; ++m)
        out.maps[m] = (st->slots[m] != 0 && backendInit_ && backendInit_->assets)
                          ? backendInit_->assets->TextureOf(st->slots[m])
                          : gfx::TextureHandle::Invalid;
    return true;
}

i32 CornEffectsService::EmitterCount() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return static_cast<i32>(emitters_.size());
}

i32 CornEffectsService::TotalParticleCount() const {
    std::lock_guard<std::mutex> lock(mutex_);
    i32 total = 0;
    for (const auto& [k, e] : emitters_) {
        total += e->TotalAlive();
    }
    return total;
}

bool CornEffectsService::HasEmittersForModel(ActorId model) const {
    std::lock_guard<std::mutex> lock(mutex_);
    for (const auto& [k, e] : emitters_) {
        if (k.model == model)
            return true;
    }
    return false;
}

void CornEffectsService::SetOwningAgentVisibilityForModel(ActorId model, bool visible) {
    std::lock_guard<std::mutex> lock(mutex_);
    for (auto& [k, e] : emitters_) {
        if (k.model == model)
            e->SetOwningAgentVisibility(visible);
    }
}

void CornEffectsService::SimulateInternal(f32 dt) {
    frameArena_.reset();
    // Phase 0: clear every emitter's pending batch. Inactive emitters
    // (visibility lost, not spawning) short-circuit out of Update before
    // submit() runs, so their pending_ would otherwise retain stale verts
    // / indices / draws from the last active frame — the service would
    // pack stale data into the shared VB and the offsets would be wrong.
    for (auto& [k, e] : emitters_)
        e->ForEachBackend([](CornEffectsGfxBackend& b) { b.Pending().Clear(); });
    // Phase 1: tick every emitter — each backend's submit() fills
    // pending_ (CPU-only).
    for (auto& [k, e] : emitters_) {
        if (!e->HasSimFrame())
            e->gameToCornEffectsScale_ = gameToCornEffectsScale_;
        e->Update(dt, false);
    }
}

void CornEffectsService::ForModelEmitters(ActorId model,
                                          const std::function<void(i32, CornEffectsEmitter&)>& fn) {
    std::lock_guard<std::mutex> lock(mutex_);
    for (auto& [k, e] : emitters_)
        if (k.model == model && e)
            fn(k.id, *e);
}

void CornEffectsService::ResetRuntimes() {
    std::lock_guard<std::mutex> lock(mutex_);
    for (auto& [k, e] : emitters_)
        e->ResetRuntime();
}

void CornEffectsService::Simulate(f32 dt) {
    std::lock_guard<std::mutex> lock(mutex_);
    SimulateInternal(dt);
    UpdateMeshChildren();
}

void CornEffectsService::SimulateAndRender(f32 dt) {
    std::lock_guard<std::mutex> lock(mutex_);
    SimulateInternal(dt);
    UpdateMeshChildren();
    if (ConsolidatePending())
        for (const auto& s : preparedSlices_)
            DrawPreparedSlice(s);
}

void CornEffectsService::PrepareInterleavedDraws(std::vector<CornDrawUnit>& out) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!ConsolidatePending())
        return;
    out.reserve(out.size() + preparedSlices_.size());
    for (u32 i = 0; i < preparedSlices_.size(); ++i)
        out.push_back({preparedSlices_[i].key.model, preparedSlices_[i].key.id, 0, i});
}

void CornEffectsService::DrawCornSlice(u32 slice) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (slice < preparedSlices_.size())
        DrawPreparedSlice(preparedSlices_[slice]);
}

CornEffectsService::SliceCounts CornEffectsService::CountsOfSlice(u32 slice) const {
    std::lock_guard<std::mutex> lock(mutex_);
    SliceCounts out;
    if (slice >= preparedSlices_.size() || preparedSlices_[slice].backend == nullptr)
        return out;
    const auto& p = preparedSlices_[slice].backend->Pending();
    out.vertices = static_cast<u32>(p.verts.size());
    out.draws = static_cast<u32>(p.draws.size());
    for (const auto& d : p.draws)
        out.indices += d.indexCount;
    return out;
}

bool CornEffectsService::EnsureSharedBuffers(u32 totalVerts, u32 totalIndices) {
    if (!backendInit_ || !backendInit_->device) return false;
    auto* device = backendInit_->device;

    if (sharedVsCb_ == gfx::BufferHandle::Invalid) {
        gfx::BufferDesc bd;
        bd.size = sizeof(bls::HdVsCb);
        bd.usage = gfx::BufferUsage::Constant | gfx::BufferUsage::CpuWritable;
        sharedVsCb_ = device->CreateBuffer(bd);
    }
    if (sharedPsCb_ == gfx::BufferHandle::Invalid) {
        gfx::BufferDesc bd;
        bd.size = sizeof(bls::HdPsCb);
        bd.usage = gfx::BufferUsage::Constant | gfx::BufferUsage::CpuWritable;
        sharedPsCb_ = device->CreateBuffer(bd);
    }
    if (drawPsCb_ == gfx::BufferHandle::Invalid) {
        gfx::BufferDesc bd;
        bd.size = sizeof(bls::HdPsCb);
        bd.usage = gfx::BufferUsage::Constant | gfx::BufferUsage::CpuWritable;
        drawPsCb_ = device->CreateBuffer(bd);
    }
    // Cap the doubling growth — a one-frame spike (transient burst of
    // particles) shouldn't permanently pin VRAM. The cap sets the
    // *doubling ceiling*: we always allocate enough to fit
    // `totalVerts`, but if doubling overshoots we clamp to this max
    // and grow no further. 256k verts × 64 B × kFramesInFlight ≈
    // 50 MiB worst case.
    constexpr u32 kMaxSharedVbCap = 256 * 1024;
    constexpr u32 kSharedRingSlots = 4;
    constexpr u32 kMaxSharedIbCap = 384 * 1024;
    if (totalVerts > sharedVbCap_ || sharedVb_ == gfx::BufferHandle::Invalid) {
        device->Destroy(sharedVb_);
        const u32 doubled = std::max<u32>(sharedVbCap_ * 2u, 1024u);
        const u32 clamped = std::min(doubled, kMaxSharedVbCap);
        sharedVbCap_ = std::max(totalVerts, clamped);
        gfx::BufferDesc bd;
        bd.size = sizeof(CornEffectsVertex) * sharedVbCap_;
        bd.usage = gfx::BufferUsage::Vertex | gfx::BufferUsage::CpuWritable;
        // One write a frame, past the frames in flight. Unnamed, Vulkan gives a
        // vertex stream 256 slots: about 4 GiB at the cap.
        bd.ringSlotsHint = kSharedRingSlots;
        sharedVb_ = device->CreateBuffer(bd);
    }
    if (totalIndices > sharedIbCap_ || sharedIb_ == gfx::BufferHandle::Invalid) {
        device->Destroy(sharedIb_);
        const u32 doubled = std::max<u32>(sharedIbCap_ * 2u, 1536u);
        const u32 clamped = std::min(doubled, kMaxSharedIbCap);
        sharedIbCap_ = std::max(totalIndices, clamped);
        gfx::BufferDesc bd;
        bd.size = sizeof(u32) * sharedIbCap_;
        bd.usage = gfx::BufferUsage::Index | gfx::BufferUsage::CpuWritable;
        bd.ringSlotsHint = kSharedRingSlots;
        sharedIb_ = device->CreateBuffer(bd);
    }
    return sharedVb_ != gfx::BufferHandle::Invalid && sharedIb_ != gfx::BufferHandle::Invalid &&
           sharedVsCb_ != gfx::BufferHandle::Invalid && sharedPsCb_ != gfx::BufferHandle::Invalid;
}

bool CornEffectsService::ConsolidatePending() {
    preparedSlices_.clear();
    if (!backendInit_ || !backendInit_->device || !backendInit_->program ||
        !backendInit_->psoBuilder || !frameInputs_.cmd)
        return false;

    // Sum totals across every instance's pending_ batch, live and dying.
    u32 totalVerts = 0, totalIndices = 0, totalDraws = 0;
    for (auto& [k, e] : emitters_) {
        e->ForEachBackend([&](CornEffectsGfxBackend& be) {
            const auto& p = be.Pending();
            if (p.Empty()) return;
            totalVerts   += static_cast<u32>(p.verts.size());
            totalIndices += static_cast<u32>(p.indices.size());
            totalDraws   += static_cast<u32>(p.draws.size() + p.d2rMeshes.size() + p.d2rDecals.size());
        });
    }
    if (totalDraws == 0) return false;
    if (!EnsureSharedBuffers(totalVerts, totalIndices)) return false;

    auto* device = backendInit_->device;

    // The lights the lit and liquid D2R effects take, once a frame.
    d2rLights_ = {};
    bool d2rDraws = false;
    for (auto& [k, e] : emitters_)
        e->ForEachBackend([&](CornEffectsGfxBackend& be) { d2rDraws = d2rDraws || (be.IsD2r() && !be.Pending().Empty()); });
    if (d2rDraws) {
        std::vector<D2rEffectLight> lights;
        CollectD2rLightsLocked(lights);
        const Matrix44f& v = frameInputs_.view;
        const Matrix44f inv = Matrix44f::inverse(v);
        const Vector3f eye{inv.data[3][0], inv.data[3][1], inv.data[3][2]};
        const Vector3f fwd{v.data[0][2], v.data[1][2], v.data[2][2]};
        const auto rig = profiles::diablo2r::D2rViewerLightRig(eye, {eye.x + fwd.x, eye.y + fwd.y, eye.z + fwd.z});
        PackD2rLights(lights, rig.keyColor.x, d2rLights_);
        d2rDraw_.SetLights(device, frameInputs_, d2rLights_);
    }

    // Pack every emitter's verts/indices contiguously into the shared buffers;
    // each emitter's slice records its (baseVertex, baseIndex) + key so its
    // draws can run later in sorted order via DrawCornSlice.
    if (void* vp = device->MapBuffer(sharedVb_)) {
        auto* dst = static_cast<CornEffectsVertex*>(vp);
        u32 voff = 0;
        for (auto& [k, e] : emitters_) {
            e->ForEachBackend([&](CornEffectsGfxBackend& be) {
                const auto& p = be.Pending();
                if (p.Empty()) return;
                std::memcpy(dst + voff, p.verts.data(), sizeof(CornEffectsVertex) * p.verts.size());
                voff += static_cast<u32>(p.verts.size());
            });
        }
        device->UnmapBuffer(sharedVb_);
    }
    // D2R batches' material inputs, at the same offsets as their quads; other
    // ranges are never read.
    bool anyD2r = false;
    for (auto& [k, e] : emitters_)
        e->ForEachBackend([&](CornEffectsGfxBackend& be) { anyD2r = anyD2r || (be.IsD2r() && !be.Pending().Empty()); });
    if (anyD2r) {
        if (totalVerts > sharedD2rVbCap_ || sharedD2rVb_ == gfx::BufferHandle::Invalid) {
            device->Destroy(sharedD2rVb_);
            sharedD2rVbCap_ = std::max(totalVerts, sharedVbCap_);
            gfx::BufferDesc bd;
            bd.size = sizeof(D2rFxVertex) * sharedD2rVbCap_;
            bd.usage = gfx::BufferUsage::Vertex | gfx::BufferUsage::CpuWritable;
            bd.ringSlotsHint = 4;
            sharedD2rVb_ = device->CreateBuffer(bd);
        }
        if (void* vp = sharedD2rVb_ != gfx::BufferHandle::Invalid ? device->MapBuffer(sharedD2rVb_) : nullptr) {
            auto* dst = static_cast<D2rFxVertex*>(vp);
            u32 voff = 0;
            for (auto& [k, e] : emitters_) {
                e->ForEachBackend([&](CornEffectsGfxBackend& be) {
                    const auto& p = be.Pending();
                    if (p.Empty())
                        return;
                    if (be.IsD2r() && p.d2r.size() == p.verts.size())
                        std::memcpy(dst + voff, p.d2r.data(), sizeof(D2rFxVertex) * p.d2r.size());
                    voff += static_cast<u32>(p.verts.size());
                });
            }
            device->UnmapBuffer(sharedD2rVb_);
        }
    }
    if (void* ip = device->MapBuffer(sharedIb_)) {
        auto* dst = static_cast<u32*>(ip);
        u32 voff = 0, ioff = 0;
        for (auto& [k, e] : emitters_) {
            const EmitterKey key = k;
            e->ForEachBackend([&](CornEffectsGfxBackend& be) {
                const auto& p = be.Pending();
                if (p.Empty()) return;
                std::memcpy(dst + ioff, p.indices.data(), sizeof(u32) * p.indices.size());
                preparedSlices_.push_back({&be, voff, ioff, key});
                voff += static_cast<u32>(p.verts.size());
                ioff += static_cast<u32>(p.indices.size());
            });
        }
        device->UnmapBuffer(sharedIb_);
    }

    // Write the shared CBs once — frame inputs are identical for every emitter.
    const Matrix44f worldView     = frameInputs_.view;
    const Matrix44f worldViewProj = frameInputs_.view * frameInputs_.projection;
    if (auto vs = bls::ScopedCb<bls::HdVsCb>(device, sharedVsCb_)) {
        // 3.0.0 popcorn_vs reads the HD mesh bank: world / worldView /
        // worldViewProj and the particle scale at cb2[16].y.
        bls::HdVsCb& cb = *vs;
        std::memset(&cb, 0, sizeof(cb));
        cb.world         = Matrix44f::identity();
        cb.worldView     = worldView;
        cb.worldViewProj = worldViewProj;
        cb.projection    = frameInputs_.projection;
        cb.effectTime    = frameInputs_.effectTime;
        cb.popcornScale  = frameInputs_.cornEffectsScale;
        cb.diffuseColor  = {1, 1, 1, 1};
    }
    if (auto ps = bls::ScopedCb<bls::HdPsCb>(device, sharedPsCb_)) {
        // And popcorn_ps reads the HD mesh PS bank. The lanes that mean
        // something else for particles: cb2[21] is the depth-buffer UV remap
        // and cb2[22].x the soft-particle fade scale. No selected permutation
        // enables soft particles or lighting, so fog (mode 0), the remap and the
        // fade scale are inert; they are still the values those perms expect.
        bls::HdPsCb& cb = *ps;
        std::memset(&cb, 0, sizeof(cb));
        cb.worldView        = worldView;
        cb.invView          = Matrix44f::inverse(frameInputs_.view);
        cb.invProjection    = Matrix44f::inverse(frameInputs_.projection);
        cb.projection       = frameInputs_.projection;
        cb.depthUVRemap     = {1.0f, 1.0f, 0.0f, 0.0f};
        cb.outputAlphaScale = 1.0f;
        cb.effectTime       = frameInputs_.effectTime;
        cb.useNdf           = bls::IntBits(1);
        cb.normalStrength   = 1.0f;
    }
    return true;
}

void CornEffectsService::DrawPreparedSlice(const PreparedSlice& s) {
    auto* cmd = frameInputs_.cmd;
    if (!cmd)
        return;
    if (s.backend->IsD2r()) {
        if (sharedD2rVb_ != gfx::BufferHandle::Invalid && s.backend->Pending().d2r.size() == s.backend->Pending().verts.size())
            d2rDraw_.Draw(*s.backend, {sharedVb_, sharedD2rVb_, sharedIb_, s.baseVertex, s.baseIndex}, frameInputs_,
                          *backendInit_, meshProvider_);
        return;
    }

    // Re-bind the shared resources each call so this is safe interleaved with
    // other transparent producers; redundant-bind suppression de-dupes runs of
    // consecutive corn slices.
    cmd->BindVertexBuffer(0, sharedVb_, sizeof(CornEffectsVertex));
    cmd->BindIndexBuffer(sharedIb_, gfx::Format::R32_UINT);
    cmd->BindConstantBuffer(gfx::ShaderStage::Vertex, 2, sharedVsCb_);
    cmd->BindConstantBuffer(gfx::ShaderStage::Pixel, 2, sharedPsCb_);
    if (backendInit_->samplers) {
        cmd->BindSampler(gfx::ShaderStage::Pixel, 0,
                         backendInit_->samplers->WrapVariant(assets::kSamplerWrapBitsMask));
    }

    auto* assets = backendInit_->assets;
    auto* tex_mgr = backendInit_->textures;
    const CornLighting& light = frameInputs_.lighting;
    const auto& p = s.backend->Pending();
    for (const auto& d : p.draws) {
        // A lit or soft renderer draws so only where the frame has what it
        // reads: Warcraft III's lighting, the scene's depth.
        const CornEffectsGfxBackend::DrawExtras* x = s.backend->Extras(d.layerIdx, d.rendererIdx);
        const bool lit = x != nullptr && x->lit && light.valid;
        const bool soft = x != nullptr && x->soft && frameInputs_.sceneDepth != gfx::TextureHandle::Invalid;

        bls::MatParams mp;
        mp.shaderId    = bls::GxShaderID::CornFx;
        mp.alpha       = CornEffectsGfxBackend::BlendModeToGxAlpha(d.blendMode);
        mp.disables    = (lit ? 0u : bls::kDisableLighting) | bls::kDisableDepthWrite | bls::kDisableCull;
        mp.diffuseColor = {1, 1, 1, 1};

        // Classified per (layer, renderer) in the backend's prepare(). Falls
        // back to the BasicUV+VC pair for a draw that predates classification.
        bls::PermuteIndices perm{d.vsPerm ? d.vsPerm : kVsPermBasicUVWithVC,
                                 d.psPerm ? d.psPerm : kPsPermBasicUVWithVC};
        if (x != nullptr)
            perm = {x->vsPerm[lit ? 1 : 0], x->psPerm[lit ? 1 : 0][soft ? 1 : 0]};

        auto req =
            bls::MakePsoRequest(backendInit_->program, bls::VertexLayoutKind::CornFx, mp, perm);
        req.rtvFormat = frameInputs_.rtvFormat;
        req.extraRtvCount = frameInputs_.extraRtvCount;
        for (u32 i = 0; i < frameInputs_.extraRtvCount &&
                        i < gfx::GraphicsPipelineDesc::kMaxExtraColorAttachments;
             ++i) {
            req.extraRtvFormats[i] = frameInputs_.extraRtvFormats[i];
        }
        req.dsvFormat = frameInputs_.dsvFormat;
        auto pso = backendInit_->psoBuilder->GetOrBuild(req);
        if (pso == gfx::PipelineHandle::Invalid)
            continue;
        cmd->BindPipeline(pso);

        const auto diffuseSlot = s.backend->LayerDiffuseSlot(d.layerIdx, d.rendererIdx);
        gfx::TextureHandle tex = (diffuseSlot != 0 && assets) ? assets->TextureOf(diffuseSlot)
                                                              : gfx::TextureHandle::Invalid;
        if (tex == gfx::TextureHandle::Invalid && tex_mgr)
            tex = tex_mgr->GetDefaults().White;
        if (tex != gfx::TextureHandle::Invalid)
            cmd->BindShaderResource(gfx::ShaderStage::Pixel, 0, tex);

        // AlphaRemap LUT at t1/s1. Only the perms with the LUT bit sample it,
        // and prepare() only sets that bit when this slot is non-zero.
        const auto lutSlot = s.backend->LayerAlphaLutSlot(d.layerIdx, d.rendererIdx);
        if (lutSlot != 0 && assets) {
            const gfx::TextureHandle lut = assets->TextureOf(lutSlot);
            if (lut != gfx::TextureHandle::Invalid) {
                cmd->BindShaderResource(gfx::ShaderStage::Pixel, 1, lut);
                if (backendInit_->samplers) {
                    // Clamp: the LUT is a curve, not a tiling texture — wrapping
                    // would fold the ends of the remap onto each other.
                    cmd->BindSampler(gfx::ShaderStage::Pixel, 1,
                                     backendInit_->samplers->WrapVariant(
                                         assets::WrapMode::ClampClamp));
                }
            }
        }

        if (lit || soft) {
            // The draw's own PS bank: the HD bank's lighting rows (the main
            // light, the probe mips), and row 22.x as the soft fade's scale,
            // one over the softness in world units (`pkMaterialCacheEntry::Initialize`).
            bls::FrameInputs fi;
            fi.view = frameInputs_.view;
            fi.projection = frameInputs_.projection;
            fi.effectTime = frameInputs_.effectTime;
            if (lit) {
                fi.mainLight = light.mainLight;
                fi.envFromMipCount = light.envFromMipCount;
                fi.envToMipCount = light.envToMipCount;
                fi.envTransitionT = light.envTransitionT;
            }
            if (auto ps = bls::ScopedCb<bls::HdPsCb>(backendInit_->device, drawPsCb_)) {
                bls::BuildHdPsCb(*ps, fi, mp);
                ps->outputAlphaScale =
                    soft ? 1.0f / (x->softnessDistance * frameInputs_.cornEffectsScale) : 1.0f;
            }
            cmd->BindConstantBuffer(gfx::ShaderStage::Pixel, 2, drawPsCb_);
        }
        if (soft) {
            cmd->BindShaderResource(gfx::ShaderStage::Pixel, 4, frameInputs_.sceneDepth);
            if (backendInit_->samplers)
                cmd->BindSampler(gfx::ShaderStage::Pixel, 4,
                                 backendInit_->samplers->WrapVariant(assets::WrapMode::ClampClamp));
        }
        if (lit && tex_mgr) {
            // The game's flat normal and our ORM, by default the same neutral
            // maps an HD material reads when it names none.
            const auto& defs = tex_mgr->GetDefaults();
            const auto bound = [&](std::uint32_t slot, gfx::TextureHandle fallback) {
                const gfx::TextureHandle h = (slot != 0 && assets) ? assets->TextureOf(slot)
                                                                   : gfx::TextureHandle::Invalid;
                return h != gfx::TextureHandle::Invalid ? h : fallback;
            };
            cmd->BindShaderResource(gfx::ShaderStage::Pixel, 2, bound(x->normalSlot, defs.FlatNormal));
            cmd->BindShaderResource(gfx::ShaderStage::Pixel, 3, bound(x->ormSlot, defs.NeutralOrm));
            cmd->BindShaderResource(gfx::ShaderStage::Pixel, 11,
                                    light.iblFrom != gfx::TextureHandle::Invalid ? light.iblFrom
                                                                                 : defs.BlackCube);
            cmd->BindShaderResource(gfx::ShaderStage::Pixel, 12,
                                    light.iblTo != gfx::TextureHandle::Invalid ? light.iblTo
                                                                               : defs.BlackCube);
            if (light.iblLut != gfx::TextureHandle::Invalid)
                cmd->BindShaderResource(gfx::ShaderStage::Pixel, 13, light.iblLut);
            if (light.lights != gfx::BufferHandle::Invalid)
                cmd->BindShaderResource(gfx::ShaderStage::Pixel, 16, light.lights);
            if (light.lightIndices != gfx::BufferHandle::Invalid)
                cmd->BindShaderResource(gfx::ShaderStage::Pixel, 17, light.lightIndices);
            if (light.clusters != gfx::BufferHandle::Invalid)
                cmd->BindShaderResource(gfx::ShaderStage::Pixel, 18, light.clusters);
            if (light.clusteredCb != gfx::BufferHandle::Invalid)
                cmd->BindConstantBuffer(gfx::ShaderStage::Pixel, 1, light.clusteredCb);
            if (backendInit_->samplers) {
                const gfx::SamplerHandle wrap = backendInit_->samplers->LinearWrap();
                const gfx::SamplerHandle clamp =
                    backendInit_->samplers->WrapVariant(assets::WrapMode::ClampClamp);
                cmd->BindSampler(gfx::ShaderStage::Pixel, 2, wrap);
                cmd->BindSampler(gfx::ShaderStage::Pixel, 3, wrap);
                for (u32 slot : {11u, 12u, 13u})
                    cmd->BindSampler(gfx::ShaderStage::Pixel, slot, clamp);
            }
        }

        cmd->DrawIndexed(d.indexCount, s.baseIndex + d.indexFirst, static_cast<i32>(s.baseVertex));
        if (lit || soft)
            cmd->BindConstantBuffer(gfx::ShaderStage::Pixel, 2, sharedPsCb_);
    }
}

void CornEffectsService::ReleaseGpuResources() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!backendInit_ || !backendInit_->device) return;
    auto* device = backendInit_->device;
    if (sharedVb_ != gfx::BufferHandle::Invalid) {
        device->Destroy(sharedVb_);
        sharedVb_ = gfx::BufferHandle::Invalid;
        sharedVbCap_ = 0;
    }
    if (sharedIb_ != gfx::BufferHandle::Invalid) {
        device->Destroy(sharedIb_);
        sharedIb_ = gfx::BufferHandle::Invalid;
        sharedIbCap_ = 0;
    }
    if (sharedVsCb_ != gfx::BufferHandle::Invalid) {
        device->Destroy(sharedVsCb_);
        sharedVsCb_ = gfx::BufferHandle::Invalid;
    }
    if (sharedPsCb_ != gfx::BufferHandle::Invalid) {
        device->Destroy(sharedPsCb_);
        sharedPsCb_ = gfx::BufferHandle::Invalid;
    }
    if (drawPsCb_ != gfx::BufferHandle::Invalid) {
        device->Destroy(drawPsCb_);
        drawPsCb_ = gfx::BufferHandle::Invalid;
    }
    if (sharedD2rVb_ != gfx::BufferHandle::Invalid) {
        device->Destroy(sharedD2rVb_);
        sharedD2rVb_ = gfx::BufferHandle::Invalid;
        sharedD2rVbCap_ = 0;
    }
    d2rDraw_.Release(device);
}

EffectAssetPaths CornEffectsService::ExtractAssetPaths(
    const ::whiteout::cornflakes::EffectAssetModel& model) {
    namespace cf = ::whiteout::cornflakes;
    EffectAssetPaths out;
    cf::ExpandingArena bindArena(std::size_t{1U} << 16);
    cf::IssueBag issues;
    cf::EffectBinder binder;
    auto plan = binder.bind(model, cf::EffectId{0}, bindArena, issues);
    if (!plan.has_value() || issues.hasFatal())
        return out;
    // One list per place a file is read from. A path the renderers draw keeps
    // that entry alone: what the draw got is what shows.
    std::unordered_set<std::string> seen;
    const auto add = [&](std::vector<std::string>& to, std::string_view path) {
        if (!path.empty() && seen.insert(std::string(path)).second)
            to.emplace_back(path);
    };
    for (const auto& lp : plan->layers) {
        for (const auto& rr : lp.renderers) {
            add(out.textures, rr.diffuseTexturePath);
            add(out.textures, rr.alphaRemapMapPath);
            add(out.textures, rr.litNormalMapPath);
            add(out.textures, rr.litSpecularMapPath);
            add(out.models, rr.meshPath);
            // A material cornflakes does not know names its maps as properties
            // (Diablo II Resurrected's `Blend.TextureBase`, ...).
            for (const auto& prop : rr.properties)
                if (prop.text.ends_with(".texture"))
                    add(out.textures, prop.text);
        }
    }
    for (const auto& lp : plan->layers) {
        for (const auto& sampler : lp.samplers) {
            if (sampler.kind == cf::SamplerKind::Texture)
                add(out.samplerTextures, sampler.texture.textureResource);
            else if (sampler.kind == cf::SamplerKind::Shape && sampler.shape.type == cf::ShapeType::Mesh)
                add(out.samplerMeshes, sampler.shape.meshResource);
            else if (sampler.kind == cf::SamplerKind::Turbulence &&
                     sampler.turbulence.dataSource == cf::TurbulenceDataSource::External)
                add(out.vectorFields, sampler.turbulence.vectorField.resource);
        }
    }
    return out;
}

std::vector<CornEffectsService::AssetStatus> CornEffectsService::AssetReport(ActorId model, i32 emitterId) {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<AssetStatus> out;
    const auto it = emitters_.find({model, emitterId});
    if (it == emitters_.end())
        return out;
    CornEffectsEmitter& em = *it->second;
    const auto* asset = em.PollAssetModel();
    if (!asset)
        return out;
    // The bind behind the paths is the costly part, and a host asks once per
    // entry: read them once per model.
    if (em.assetPathsModel_ != asset) {
        em.assetPaths_ = ExtractAssetPaths(*asset);
        em.assetPathsModel_ = asset;
    }
    const EffectAssetPaths& paths = em.assetPaths_;

    const auto drawn = [&](assets::AssetKind kind) {
        return [&em, kind](const std::string& path) {
            switch (em.assets_.FetchStateOf(kind, path)) {
            case assets::AssetManager::FetchState::Loaded:
                return EffectAssetState::Resolved;
            case assets::AssetManager::FetchState::Missing:
                return EffectAssetState::Missing;
            default:
                return EffectAssetState::Unknown;
            }
        };
    };
    const auto add = [&](const std::vector<std::string>& from, EffectAssetKind kind, auto&& stateOf) {
        for (const std::string& path : from)
            out.push_back({path, kind, stateOf(path)});
    };
    add(paths.textures, EffectAssetKind::Texture, drawn(assets::AssetKind::Texture));
    add(paths.models, EffectAssetKind::Model, drawn(assets::AssetKind::Model));
    add(paths.samplerTextures, EffectAssetKind::Texture,
        [this](const std::string& path) { return textureProvider_.Lookup(path); });
    add(paths.samplerMeshes, EffectAssetKind::Model,
        [this](const std::string& path) { return meshProvider_.Lookup(path); });
    add(paths.vectorFields, EffectAssetKind::VectorField,
        [this](const std::string& path) { return meshProvider_.Lookup(path); });
    return out;
}

std::vector<std::string> CornEffectsService::ExtractDiffuseTexturePaths(
    const ::whiteout::cornflakes::EffectAssetModel& model) {
    std::vector<std::string> out;
    ::whiteout::cornflakes::ExpandingArena bindArena(std::size_t{1U} << 16);
    ::whiteout::cornflakes::IssueBag issues;
    ::whiteout::cornflakes::EffectBinder binder;
    auto plan = binder.bind(model, ::whiteout::cornflakes::EffectId{0}, bindArena, issues);
    if (!plan.has_value() || issues.hasFatal())
        return out;
    std::unordered_set<std::string> seen;
    for (const auto& lp : plan->layers) {
        for (const auto& rr : lp.renderers) {
            if (rr.diffuseTexturePath.empty()) continue;
            std::string s(rr.diffuseTexturePath);
            if (seen.insert(s).second) out.push_back(std::move(s));
        }
    }
    return out;
}

} // namespace whiteout::flakes::renderer::corn_effects
