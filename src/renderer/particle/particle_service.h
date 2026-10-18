#pragma once

#include "renderer/particle/base/particle2_emitter.h"
#include "renderer/particle/base/particle_emitter.h"
#include "renderer/particle/output/particle_draw.h"
#include "renderer/particle/output/particle_geometry.h"
#include "renderer/particle/output/particle_output.h"
#include "renderer/particle/sc2/sc2_kernel_types.h"
#include "renderer/sc2/sc2_force_field.h"
#include "types.h"
#include "whiteout/flakes/types.h"

#include <functional>
#include <limits>
#include <map>
#include <memory>
#include <mutex>
#include <vector>

namespace whiteout::flakes::renderer::particle {

// `ModelId`, `EmitterKey`, `ChildModelEvent` and the trail id space are in
// `particle_output.h`; the draw list and the side streams in `particle_draw.h`.

class ParticleService {
public:
    ParticleService();
    ~ParticleService();

    /// Register @p emitter under the output its own desc declares, so the key
    /// and the desc cannot disagree.
    void AddEmitter(ModelId model, i32 emitterId, std::unique_ptr<ParticleEmitter> emitter);
    void RemoveModel(ModelId model);
    /// @brief Drop one emitter.
    ///
    /// Whatever it has already queued for the actor layer is harvested first,
    /// so a child-model system that reported its children's deaths on the way
    /// out does not take those reports with it. It does not itself END
    /// anything: a caller that wants the children gone restarts the emitter
    /// before calling this, which is what queues the deaths.
    bool RemoveEmitter(ModelId model, ParticleOutput output, i32 emitterId);
    /// @brief Take every emitter of @p model out, alive — pool, carry, RNG
    ///        position — for a respawn under the same handle to adopt through
    ///        AddEmitter. What they queued for the actor layer is harvested
    ///        first, as RemoveEmitter does.
    std::vector<std::pair<EmitterKey, std::unique_ptr<ParticleEmitter>>> DetachModel(ModelId model);
    void Clear();
    /// @brief Restart every emitter without deregistering any, which is what a
    ///        rewind wants — Clear() would leave the model without particles
    ///        until it was reloaded.
    void ResetEmitters();

    /// @brief The emitter under this key, or null.
    ///
    /// The pointer is not guarded past the call. It is safe to hold for the
    /// frame because the map is mutated only on the load thread: the mutex
    /// guards the map's structure, not the emitters in it.
    ParticleEmitter* GetEmitter(ModelId model, ParticleOutput output, i32 emitterId);

    i32 EmitterCount() const;
    i32 TotalParticleCount() const;

    bool HasEmittersForModel(ModelId model) const;

    // Visit every registered emitter under the service lock. For diagnostics and
    // the trace harness — not a per-frame render path.
    void ForEachEmitter(
        const std::function<void(const EmitterKey&, const ParticleEmitter&)>& fn) const;

    /// @brief Visit one model's emitters, mutably, under the service lock.
    ///
    /// The per-frame route for the actor layer: key order, and only that
    /// model's range of the map rather than every emitter in the scene.
    /// Trails are not visited — their owner is.
    template <class Fn>
    void ForModelEmitters(ModelId model, Fn&& fn) {
        std::lock_guard<std::mutex> lock(mutex_);
        for (auto it = emitters_.lower_bound(FirstKeyOf(model));
             it != emitters_.end() && it->first.model == model; ++it)
            fn(it->first, *it->second);
    }

    // Step every emitter by @p dt, but those of a model @p frozen names (a
    // profile's cull: not seen this frame), which owe the time instead and
    // take it whole, with this step, when next stepped.
    void Simulate(f32 dt, const std::function<bool(ModelId)>& frozen = {});

    // Moves out everything the child-model emitters produced during the last
    // Simulate. Empty when no such emitter is registered.
    void DrainChildModelEvents(std::vector<ChildModelEvent>& out);

    // Builds every emitter's geometry for this frame. Side streams, and what a
    // null one does: refraction → `out.refraction` (null skips it); multi-texture
    // → VERTICES in `out.multiTex`, draw in `out.draws` (null: single-texture off
    // the ordinary stream); Diablo III → also `out.d3`, index-parallel (null:
    // every layer at the raw quad uv). M2_PARTICLE_DESIGN.md §11.10.
    void BuildGeometry(const Matrix44f& worldToView, const ParticleStreams& out) const;

    // Whether any registered emitter (or trail) draws refraction. Cheap enough
    // to ask per frame, so the pipeline could skip the pass entirely; it does
    // not ask yet.
    bool HasRefractionEmitters() const;

    // Emission-rate multiplier for every emitter in THIS service — per scene.
    void SetEmissionScaler(f32 s);
    /// @brief The scene's map gravity scale and graphics quality, handed to
    ///        every StarCraft II emitter before its tick, as the emission
    ///        scaler is (EDIT_MODE_SC2_EFFECTS_PLAN.md X9, E-S2, E-S3).
    void SetWorldSc2(f32 gravityScale, i32 quality);

    /// @brief Install the surface every emitter's particles collide against.
    ///
    /// Set once by the host and re-installed on every emitter registered
    /// afterwards, so the MOVE stage never rebuilds a `std::function` per
    /// particle per sub-step: one scene-wide callback the service owns and
    /// pushes down, rather than something each emitter goes looking for.
    void SetGroundQuery(GroundQuery query);

    /// @brief @p model's StarCraft II force fields this frame, in SC2 units.
    ///        Every SC2 emitter's world search reads every model's, so the
    ///        actor layer hands them over whether the model emits or not.
    void SetForceFieldsSc2(ModelId model, std::span<const renderer::sc2::ForceFieldInstance> fields);
    /// The frame's fields, as `Simulate` last gathered them: what the ribbons
    /// read after it.
    const renderer::sc2::ForceFieldScene& ForceFieldsSc2() const {
        return sc2Forces_;
    }

private:
    /// The smallest key a model's emitters can have: the first id space, the
    /// lowest id. Where that model's range of the map begins.
    static EmitterKey FirstKeyOf(ModelId model) {
        return {model, ParticleOutput::Billboard, (std::numeric_limits<i32>::min)()};
    }

    mutable std::mutex mutex_;
    // The SC2 ModelParticles elements every emitter registered this frame,
    // walked once after all of them have updated. Declared before the emitters
    // so it outlives them: an emitter's destructor takes its own entries out.
    sc2::PendingModels sc2PendingModels_;
    std::map<EmitterKey, std::unique_ptr<ParticleEmitter>> emitters_;

    // Accumulated during Simulate, moved out by DrainChildModelEvents.
    std::vector<ChildModelEvent> childEvents_;
    // Per frozen model, the time its emitters owe (Simulate).
    std::map<ModelId, f32> owed_;

    f32 emissionScaler_ = 1.0f;
    f32 sc2GravityScale_ = 1.0f;
    i32 sc2Quality_ = renderer::sc2::kViewerQuality;
    GroundQuery groundQuery_;
    renderer::sc2::ForceFieldScene sc2Forces_;
};

} // namespace whiteout::flakes::renderer::particle
