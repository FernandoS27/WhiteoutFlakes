#include "renderer/particle/particle_service.h"

#include "renderer/particle/sc2/sc2_runtime.h"
#include "renderer/sc2/sc2_world_vertex.h"

namespace whiteout::flakes::renderer::particle {

ParticleService::ParticleService() = default;

ParticleService::~ParticleService() = default;

void ParticleService::AddEmitter(ModelId model, i32 emitterId,
                                 std::unique_ptr<ParticleEmitter> emitter) {
    const ParticleOutput output =
        emitter ? emitter->DrawHeader().output : ParticleOutput::Billboard;
    std::lock_guard<std::mutex> lock(mutex_);
    // An emitter registered after the host installed its terrain has to get it
    // too, or an actor spawned mid-scene collides against a different surface
    // from its neighbours.
    if (groundQuery_ && emitter)
        emitter->SetGroundQuery(groundQuery_);
    if (Emitter2* e2 = emitter ? emitter->AsEmitter2() : nullptr)
        e2->AttachPendingListSc2(&sc2PendingModels_);
    emitters_[{model, output, emitterId}] = std::move(emitter);
}

void ParticleService::RemoveModel(ModelId model) {
    std::lock_guard<std::mutex> lock(mutex_);
    // The model's range, in key order — the order the whole-map walk erased in.
    auto it = emitters_.lower_bound(FirstKeyOf(model));
    while (it != emitters_.end() && it->first.model == model)
        it = emitters_.erase(it);
    owed_.erase(model);
    sc2Forces_.Remove(model);
}

void ParticleService::Clear() {
    std::lock_guard<std::mutex> lock(mutex_);
    emitters_.clear();
    owed_.clear();
    sc2Forces_.Clear();
}

void ParticleService::SetForceFieldsSc2(ModelId model,
                                        std::span<const renderer::sc2::ForceFieldInstance> fields) {
    std::lock_guard<std::mutex> lock(mutex_);
    sc2Forces_.Set(model, fields);
}

void ParticleService::ResetEmitters() {
    std::lock_guard<std::mutex> lock(mutex_);
    // Collected here, as RemoveEmitter does: the deaths a reset reports are
    // owed to the host's next drain, not to whichever Simulate comes after.
    for (auto& [k, e] : emitters_) {
        e->ResetParticles();
        e->CollectOutputEvents(childEvents_);
    }
}

ParticleEmitter* ParticleService::GetEmitter(ModelId model, ParticleOutput output,
                                             i32 emitterId) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = emitters_.find({model, output, emitterId});
    return (it != emitters_.end()) ? it->second.get() : nullptr;
}

i32 ParticleService::EmitterCount() const {
    std::lock_guard<std::mutex> lock(mutex_);
    i32 n = static_cast<i32>(emitters_.size());
    for (const auto& [k, e] : emitters_) {
        if (const Emitter2* e2 = e->AsEmitter2())
            n += static_cast<i32>(e2->Trails().size());
    }
    return n;
}

i32 ParticleService::TotalParticleCount() const {
    std::lock_guard<std::mutex> lock(mutex_);
    i32 total = 0;
    for (const auto& [k, e] : emitters_) {
        total += e->TotalAlive();
        // Trails are not in the map — their owner is — so the counter has to
        // walk them or under-report every trail particle on screen.
        if (const Emitter2* e2 = e->AsEmitter2()) {
            for (const auto& t : e2->Trails())
                total += t->TotalAlive();
        }
    }
    return total;
}

bool ParticleService::HasEmittersForModel(ModelId model) const {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto it = emitters_.lower_bound(FirstKeyOf(model));
    return it != emitters_.end() && it->first.model == model;
}

void ParticleService::ForEachEmitter(
    const std::function<void(const EmitterKey&, const ParticleEmitter&)>& fn) const {
    std::lock_guard<std::mutex> lock(mutex_);
    for (const auto& [k, e] : emitters_) {
        fn(k, *e);
        const Emitter2* e2 = e->AsEmitter2();
        if (!e2)
            continue;
        // Under the same key the draw lists use — synthetic id, and always the
        // billboard space, because that is what a trail's particles are.
        i32 childIdx = 0;
        for (const auto& t : e2->Trails())
            fn({k.model, ParticleOutput::Billboard, TrailEmitterId(k.id, childIdx++)}, *t);
    }
}

std::vector<std::pair<EmitterKey, std::unique_ptr<ParticleEmitter>>> ParticleService::DetachModel(ModelId model) {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<std::pair<EmitterKey, std::unique_ptr<ParticleEmitter>>> out;
    auto it = emitters_.lower_bound(FirstKeyOf(model));
    while (it != emitters_.end() && it->first.model == model) {
        it->second->CollectOutputEvents(childEvents_);
        out.emplace_back(it->first, std::move(it->second));
        it = emitters_.erase(it);
    }
    owed_.erase(model);
    return out;
}

bool ParticleService::RemoveEmitter(ModelId model, ParticleOutput output, i32 emitterId) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = emitters_.find(EmitterKey{model, output, emitterId});
    if (it == emitters_.end())
        return false;
    it->second->CollectOutputEvents(childEvents_);
    emitters_.erase(it);
    return true;
}

void ParticleService::Simulate(f32 dt, const std::function<bool(ModelId)>& frozen) {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<sc2::RoutedSpawnRequest> routed;
    // Every model's force fields as the actor layer left them this frame: the
    // list each SC2 emitter's world search walks, and the ribbons after it.
    sc2Forces_.Rebuild();
    // A model's emitters are contiguous in key order: it is asked once.
    ModelId model = 0;
    bool first = true, skip = false;
    f32 step = dt;
    for (auto& [k, e] : emitters_) {
        if (first || k.model != model) {
            first = false;
            model = k.model;
            skip = frozen && frozen(model);
            step = dt;
            if (skip) {
                owed_[model] += dt;
            } else if (const auto it = owed_.find(model); it != owed_.end()) {
                step += it->second;
                owed_.erase(it);
            }
        }
        if (skip)
            continue;
        Emitter2* e2 = e->AsEmitter2();
        if (e2) {
            e2->SetForceFieldsSc2(sc2Forces_.Owned(model), sc2Forces_.World());
            e2->SetWorldSc2(sc2GravityScale_, sc2Quality_);
        }
        e->Update(step, emissionScaler_);
        if (!e2)
            continue;
        e2->SetForceFieldsSc2({}, {});
        // An SC2 emitter's requests of its children leave right after its own
        // step, into the child's inbox: a child later in this walk takes them
        // this frame and one earlier takes them next frame, as retail's update
        // order hands them over. The inbox's 128 cap is where every parent's
        // requests meet. A child is registered under whichever output it
        // draws, so both id spaces are asked.
        routed.clear();
        e2->DrainSpawnRequests(routed);
        for (const sc2::RoutedSpawnRequest& r : routed) {
            auto it = emitters_.find(EmitterKey{k.model, ParticleOutput::Billboard, r.targetEmitterId});
            if (it == emitters_.end())
                it = emitters_.find(
                    EmitterKey{k.model, ParticleOutput::ChildModel, r.targetEmitterId});
            if (Emitter2* target = it != emitters_.end() ? it->second->AsEmitter2() : nullptr)
                target->QueueSpawnRequest(r.req);
        }
    }

    // Every SC2 model particle registered this frame gets its model now, once
    // all emitters have run — the walk retail's frame driver makes after its
    // update job. The count is re-read each iteration, as both of retail's
    // loops re-read theirs.
    for (usize i = 0; i < sc2PendingModels_.size(); ++i) {
        const sc2::PendingModel entry = sc2PendingModels_[i];
        if (entry.runtime != nullptr && entry.runtime->host != nullptr)
            entry.runtime->host->ServicePendingModelSc2(entry.node);
    }
    sc2PendingModels_.clear();

    // Collected after the walk rather than beside each Update, so an SC2 birth
    // leaves in the same frame it was drawn. Handles are minted at the birth,
    // not here, so no dialect's handle order moves.
    for (auto& [k, e] : emitters_)
        e->CollectOutputEvents(childEvents_);
}

void ParticleService::DrainChildModelEvents(std::vector<ChildModelEvent>& out) {
    std::lock_guard<std::mutex> lock(mutex_);
    out = std::move(childEvents_);
    childEvents_.clear();
}

bool ParticleService::HasRefractionEmitters() const {
    std::lock_guard<std::mutex> lock(mutex_);
    for (const auto& [k, e] : emitters_) {
        if (e->DrawHeader().refraction)
            return true;
        const Emitter2* e2 = e->AsEmitter2();
        if (!e2)
            continue;
        for (const auto& t : e2->Trails())
            if (t->Desc().refraction)
                return true;
    }
    return false;
}

namespace {

/// The draw for @p count vertices from @p offset of the emitter @p h describes.
EmitterDrawList MakeDraw(const EmitterDrawHeader& h, ModelId model, i32 id, i32 offset, i32 count,
                         const Vector3f& origin) {
    EmitterDrawList d{model, id, offset, count, h.priorityPlane, *h.material, origin, h.m2Sort};
    d.d4Rope = h.d4Rope;
    return d;
}

} // namespace

void ParticleService::BuildGeometry(const Matrix44f& worldToView, const ParticleStreams& out) const {
    std::lock_guard<std::mutex> lock(mutex_);

    BuildGeometryInput in{};
    in.worldToView = &worldToView;
    in.d3 = out.d3;
    in.viewToClip = out.viewToClip;
    in.targetWidth = out.targetWidth;
    in.targetHeight = out.targetHeight;

    // The two side streams put their VERTICES somewhere other than
    // `out.vertices`, so they must not also append to arrays kept parallel with
    // it. No shipped emitter is both Diablo III and multi-texture — the flags
    // are M2's and the D3 adapter never sets them — but the invariant is worth
    // holding structurally rather than by that argument.
    BuildGeometryInput refractIn = in;
    refractIn.d3 = nullptr;
    if (out.refraction)
        refractIn.extraUV = &out.refraction->extraUV;

    BuildGeometryInput multiTexIn = in;
    multiTexIn.d3 = nullptr;
    if (out.multiTex) {
        multiTexIn.extraUV = &out.multiTex->extraUV;
        multiTexIn.cutoff = &out.multiTex->cutoff;
        multiTexIn.softScale = &out.multiTex->softScale;
    }

    // One emitter's own particles, then its trails' (own draw list, sorted on the
    // OWNER's origin). Refraction goes to its own arrays; multi-texture puts its
    // vertices in its own stream and its DRAW in the sorted list, flagged by the
    // material's `multiTexture` bit. M2_PARTICLE_DESIGN.md §11.10.
    auto build = [&](const ParticleEmitter& e, const EmitterDrawHeader& h, ModelId model, i32 id,
                     const Vector3f& origin) {
        if (h.material->d4Unresolved || h.material->d4Stage != out.d4Stage)
            return;
        if (h.refraction) {
            if (!out.refraction)
                return;
            const i32 offset = (i32)out.refraction->vertices.size();
            const i32 vcount = e.BuildGeometry(refractIn, out.refraction->vertices);
            if (vcount > 0)
                out.refraction->draws.push_back(MakeDraw(h, model, id, offset, vcount, origin));
            return;
        }
        // A StarCraft II emitter with an M3 surface (or one whose material has
        // no standard form, which the draw counts and skips) writes the M3
        // material's own vertex into its own stream.
        if (out.sc2 && (h.material->m3Surface >= 0 || h.material->sc2Unresolved)) {
            BuildGeometryInput sc2In = in;
            sc2In.d3 = nullptr;
            sc2In.sc2 = out.sc2;
            std::vector<Vertex> unused;
            const i32 offset = (i32)out.sc2->size();
            const i32 vcount = e.BuildGeometry(sc2In, unused);
            if (vcount > 0) {
                out.draws.push_back(MakeDraw(h, model, id, offset, vcount, origin));
                if (const Emitter2* e2 = e.AsEmitter2())
                    out.draws.back().sc2ScreenLayer = e2->ScreenSpaceSc2(out.draws.back().sc2Screen);
            }
            return;
        }
        // A decal draws from its record alone, through the module.
        if (h.material->d4Decal) {
            if (!out.d4GameDecals || !out.d4Module || !out.d4Module(*h.material))
                return;
            BuildGeometryInput decalIn = in;
            decalIn.d3 = nullptr;
            decalIn.d4GameDecals = out.d4GameDecals;
            std::vector<Vertex> unused;
            const i32 offset = (i32)out.d4GameDecals->size();
            const i32 count = e.BuildGeometry(decalIn, unused);
            if (count > 0) {
                out.draws.push_back(MakeDraw(h, model, id, offset, count, origin));
                out.draws.back().d4Game = D4GameRecord::Decal;
            }
            return;
        }
        // One whose material the module draws writes the game's own vertex:
        // a billboard's, or a trail's or rope's.
        if (out.d4Game && out.d4GameTrail && h.material->d4 && out.d4Module && out.d4Module(*h.material)) {
            BuildGeometryInput gameIn = in;
            gameIn.d3 = nullptr;
            gameIn.d4Game = out.d4Game;
            gameIn.d4GameTrail = out.d4GameTrail;
            std::vector<Vertex> unused;
            const i32 billboards = (i32)out.d4Game->size(), trails = (i32)out.d4GameTrail->size();
            const i32 vcount = e.BuildGeometry(gameIn, unused);
            if (vcount > 0) {
                const bool trail = (i32)out.d4GameTrail->size() > trails;
                out.draws.push_back(MakeDraw(h, model, id, trail ? trails : billboards, vcount, origin));
                out.draws.back().d4Game = trail ? D4GameRecord::Trail : D4GameRecord::Billboard;
            }
            return;
        }
        // Route A has no G-buffer particle program, and a family only the
        // module carries draws its colour map below, or nothing.
        using D4Fallback = ParticleMaterialDesc::D4Fallback;
        if (h.material->d4Stage != D4Stage::Transparent || h.material->d4Fallback == D4Fallback::Nothing)
            return;
        // A Diablo IV emitter with its particle program writes that program's
        // vertex into its own stream, as an SC2 surface does.
        if (out.d4 && h.material->d4 && h.material->d4Fallback == D4Fallback::RouteA) {
            BuildGeometryInput d4In = in;
            d4In.d3 = nullptr;
            d4In.d4 = out.d4;
            std::vector<Vertex> unused;
            const i32 offset = (i32)out.d4->size();
            const i32 vcount = e.BuildGeometry(d4In, unused);
            if (vcount > 0)
                out.draws.push_back(MakeDraw(h, model, id, offset, vcount, origin));
            return;
        }
        // A World of Warcraft single-texture emitter takes the same stream and
        // program as 12.1's `particle_mod`, soft or not: the fade is a
        // permutation of it, not a route.
        const bool single = !h.multiTexture && h.material->m2Program;
        if ((h.multiTexture || single) && out.multiTex) {
            const i32 offset = (i32)out.multiTex->vertices.size();
            const i32 vcount = e.BuildGeometry(multiTexIn, out.multiTex->vertices);
            if (vcount > 0) {
                out.draws.push_back(MakeDraw(h, model, id, offset, vcount, origin));
                out.draws.back().material.singleLayer = single;
            }
            return;
        }
        // Levelled BEFORE the build, not after: a D3 emitter appends its
        // texcoords as it appends its vertices, so the arrays have to already be
        // the same length or its first quad's coordinates land under whatever an
        // earlier emitter's quads occupy.
        if (out.d3)
            out.d3->LevelTo(out.vertices.size());
        const i32 offset = (i32)out.vertices.size();
        const i32 vcount = e.BuildGeometry(in, out.vertices);
        if (vcount > 0) {
            EmitterDrawList dl = MakeDraw(h, model, id, offset, vcount, origin);
            // Nothing downstream can shade three layers, or the D4 program's
            // vertex, off this stream, so the draw must not claim it carries them.
            dl.material.multiTexture = false;
            dl.material.d4.reset();
            out.draws.push_back(dl);
        }
    };

    for (const auto& [k, e] : emitters_) {
        if (out.hidden && out.hidden(k.model))
            continue;
        const Vector3f origin = whiteout::transform_point({0, 0, 0}, e->ModelToWorld());
        const EmitterDrawHeader h = e->DrawHeader();
        if (h.output == ParticleOutput::Billboard)
            build(*e, h, k.model, k.id, origin);
        const Emitter2* e2 = e->AsEmitter2();
        if (!e2)
            continue;
        // Trails are billboards whatever their owner's output is: a
        // model-particle emitter can carry one, and its trail still draws
        // quads. An emitter index belongs to one output space or the other,
        // never both, so the synthetic ids cannot collide across the two.
        i32 childIdx = 0;
        for (const auto& t : e2->Trails())
            build(*t, t->DrawHeader(), k.model, TrailEmitterId(k.id, childIdx++), origin);
    }
    // The last emitter may have been one that writes no texcoords.
    if (out.d3)
        out.d3->LevelTo(out.vertices.size());
}

void ParticleService::SetEmissionScaler(f32 s) {
    std::lock_guard<std::mutex> lock(mutex_);
    emissionScaler_ = s;
}

void ParticleService::SetWorldSc2(f32 gravityScale, i32 quality) {
    std::lock_guard<std::mutex> lock(mutex_);
    sc2GravityScale_ = gravityScale;
    sc2Quality_ = quality;
}

void ParticleService::SetGroundQuery(GroundQuery query) {
    std::lock_guard<std::mutex> lock(mutex_);
    groundQuery_ = std::move(query);
    for (auto& [key, emitter] : emitters_) {
        (void)key;
        if (emitter)
            emitter->SetGroundQuery(groundQuery_);
    }
}

} // namespace whiteout::flakes::renderer::particle
