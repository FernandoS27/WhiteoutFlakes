#include "renderer/ribbon/ribbon_service.h"

namespace whiteout::flakes::renderer::ribbon {

void RibbonService::AddEmitter(ModelId model, i32 emitterId,
                               const RibbonDesc& desc) {
    std::lock_guard<std::mutex> lock(mutex_);
    RibbonEmitter& emitter = emitters_[{model, emitterId}];
    emitter.SetDesc(desc);
    emitter.SeedUvOffsets(static_cast<u32>(emitterId));
    emitter.KeepReplayHistory(historyTicks_);
}

void RibbonService::KeepReplayHistory(u32 ticks) {
    std::lock_guard<std::mutex> lock(mutex_);
    historyTicks_ = ticks;
    for (auto& [key, emitter] : emitters_)
        emitter.KeepReplayHistory(ticks);
}

void RibbonService::RemoveModel(ModelId model) {
    std::lock_guard<std::mutex> lock(mutex_);
    for (auto it = emitters_.begin(); it != emitters_.end();) {
        if (it->first.model == model)
            it = emitters_.erase(it);
        else
            ++it;
    }
    owed_.erase(model);
}

std::vector<RibbonService::Detached> RibbonService::DetachModel(ModelId model) {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<Detached> out;
    auto it = emitters_.lower_bound({model, kBeforeFirstEmitterId});
    while (it != emitters_.end() && it->first.model == model)
        out.push_back(emitters_.extract(it++));
    owed_.erase(model);
    return out;
}

void RibbonService::Adopt(Detached emitter) {
    if (emitter.empty())
        return;
    std::lock_guard<std::mutex> lock(mutex_);
    emitters_.erase(emitter.key());
    emitters_.insert(std::move(emitter));
}

bool RibbonService::RemoveEmitter(ModelId model, i32 emitterId) {
    std::lock_guard<std::mutex> lock(mutex_);
    return emitters_.erase({model, emitterId}) != 0;
}

void RibbonService::Clear() {
    std::lock_guard<std::mutex> lock(mutex_);
    emitters_.clear();
    owed_.clear();
}

void RibbonService::ResetTrails() {
    std::lock_guard<std::mutex> lock(mutex_);
    for (auto& [key, e] : emitters_)
        e.ResetTrail();
}

RibbonEmitter* RibbonService::GetEmitter(ModelId model, i32 emitterId) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = emitters_.find({model, emitterId});
    return (it != emitters_.end()) ? &it->second : nullptr;
}

const RibbonEmitter* RibbonService::GetEmitter(ModelId model, i32 emitterId) const {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = emitters_.find({model, emitterId});
    return (it != emitters_.end()) ? &it->second : nullptr;
}

bool RibbonService::HasEmittersForModel(ModelId model) const {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = emitters_.lower_bound({model, kBeforeFirstEmitterId});
    return it != emitters_.end() && it->first.model == model;
}

i32 RibbonService::EmitterCount() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return (i32)emitters_.size();
}

i32 RibbonService::TotalEdgeCount() const {
    std::lock_guard<std::mutex> lock(mutex_);
    i32 total = 0;
    for (const auto& [key, em] : emitters_)
        total += (i32)em.Edges().size();
    return total;
}

i32 RibbonService::EdgeCountForModel(ModelId model) const {
    std::lock_guard<std::mutex> lock(mutex_);
    i32 total = 0;
    ForModel(*this, model, [&](auto it) { total += (i32)it->second.Edges().size(); });
    return total;
}

void RibbonService::SetState(ModelId model, i32 emitterId, const RibbonState& st) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = emitters_.find({model, emitterId});
    if (it != emitters_.end())
        it->second.SetState(st);
}

void RibbonService::SimulateModel(ModelId model, f32 dt, bool frozen) {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto range = emitters_.lower_bound({model, kBeforeFirstEmitterId});
    if (range == emitters_.end() || range->first.model != model)
        return;
    if (frozen) {
        owed_[model] += dt;
        return;
    }
    if (const auto it = owed_.find(model); it != owed_.end()) {
        dt += it->second;
        owed_.erase(it);
    }
    ForModel(*this, model, [this, dt](auto it) { UpdateWithFields(it->first.model, it->second, dt); });
}

void RibbonService::Simulate(f32 dt) {
    std::lock_guard<std::mutex> lock(mutex_);
    for (auto& [key, em] : emitters_)
        UpdateWithFields(key.model, em, dt);
}

void RibbonService::UpdateWithFields(ModelId model, RibbonEmitter& em, f32 dt) {
    if (forces_)
        em.SetForceFieldsSc2(forces_->Owned(model), forces_->World());
    em.SetQualitySc2(quality_);
    em.Update(dt);
    em.SetForceFieldsSc2({}, {});
}

void RibbonService::BuildGeometry(ModelId model, const RibbonBuildContext& ctx,
                                  std::vector<Vertex>& outVertices,
                                  std::vector<RibbonDrawList>& outDrawLists,
                                  std::vector<M3WorldVertex>* sc2Vertices) const {
    std::lock_guard<std::mutex> lock(mutex_);
    ForModel(*this, model, [&](auto it) {
        // The BUILD stage owns vertices AND draw records (per-layer fan-out
        // for WC3, the m3Surface record for SC2); only the map key is stamped
        // here, because the emitter does not know it.
        const usize firstDraw = outDrawLists.size();
        it->second.BuildStage(ctx, outVertices, outDrawLists, sc2Vertices);
        for (usize i = firstDraw; i < outDrawLists.size(); ++i) {
            outDrawLists[i].model = model;
            outDrawLists[i].emitterId = it->first.id;
        }
    });
}

void RibbonService::ForEachEmitter(
    const std::function<void(const EmitterKey&, const RibbonEmitter&)>& fn) const {
    std::lock_guard<std::mutex> lock(mutex_);
    for (const auto& [key, em] : emitters_)
        fn(key, em);
}

} // namespace whiteout::flakes::renderer::ribbon
