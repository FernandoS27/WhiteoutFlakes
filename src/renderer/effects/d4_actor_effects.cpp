#include "renderer/effects/d4_actor_effects.h"

#include "io/d4/d4_animation.h"
#include "io/d4/d4_model_adapter.h"
#include "renderer/model/model_instance.h"
#include "renderer/particle/base/rnd_seed.h"
#include "renderer/particle/d4/d4_emitter.h"
#include "renderer/particle/d4/d4_rope.h"
#include "renderer/particle/d4/d4_trail.h"
#include "renderer/particle/emitter_factory.h"
#include "renderer/particle/particle_service.h"
#include "renderer/profiles/diablo4/d4_game_decals.h"
#include "renderer/profiles/diablo4/d4_game_programs.h"
#include "renderer/profiles/diablo4/d4_particle_shading.h"

#include <algorithm>
#include <cmath>

namespace whiteout::flakes::renderer::effects {

namespace d4p = profiles::diablo4;

namespace {

// A material of @p program's family draws through that program; one of its
// G-buffer or decal family, through the module's alone; one of its module family,
// through the module's or else as the next; another through its colour map
// (binding 0) and the pass's blend; one with neither a layer drawn here nor a
// map, not at all. @p system: a particle system's, whose flags are its draw's
// constants.
void SetD4Material(particle::ParticleMaterialDesc& out, const io::D4ModelAdapter& adapter, i32 material,
                   d4p::D4Family program, const particle::d4::EmitterDesc* system = nullptr) {
    if (material < 0) {
        out.d4Unresolved = true;
        return;
    }
    const auto& m = adapter.Materials()[static_cast<usize>(material)];
    const bool trail = program == d4p::D4Family::VfxTrail;
    out.textureId = m.textures[0];
    out.filterMode = d4p::D4ParticleFilter(m.block.blend);
    out.d4Plane = d4p::D4TransparentPlane(m.block);
    const bool decal = m.block.family == (trail ? d4p::D4Family::DecalTrail : d4p::D4Family::Decal);
    const bool gbuffer = m.block.family == (trail ? d4p::D4Family::GBufferTrail : d4p::D4Family::GBufferParticle);
    out.d4Decal = decal && !trail;
    out.d4Stage = gbuffer || (decal && m.block.layer == 15) ? particle::D4Stage::GBuffer
                  : decal                                   ? particle::D4Stage::SceneDecals
                                                            : particle::D4Stage::Transparent;
    if ((gbuffer || decal) && !m.game) {
        out.d4Unresolved = true;
        return;
    }
    // A family only the module carries: in its place, route A draws its colour
    // map on layer 1, and nothing off it.
    const bool moduleFamily =
        m.block.family == (trail ? d4p::D4Family::ModuleTrail : d4p::D4Family::ModuleParticle);
    const bool moduleLayer = m.block.layer != 1 && (m.block.family == d4p::D4Family::Vfx || moduleFamily);
    if (moduleFamily && m.game)
        out.d4Fallback = moduleLayer || m.textures[0] < 0 ? particle::ParticleMaterialDesc::D4Fallback::Nothing
                                                          : particle::ParticleMaterialDesc::D4Fallback::ColorMap;
    if (m.block.family == program || gbuffer || decal || (moduleFamily && m.game)) {
        d4p::D4ParticleMaterial pm{m.block, m.textures};
        if (system)
            pm.block.data.v[d4p::kD4ParticleDrawRow] = {(system->flags & 0x2000000u) ? 1.0f : 0.0f,
                                                        (system->flagsEx & 0x8u) ? 1.0f : 0.0f, 0.0f, 0.0f};
        // The module draws a system's billboards, and a trail's or rope's
        // strip, from the game's own record.
        const auto takeGame = [](d4p::D4ParticleMaterial& to, const io::D4ModelAdapter::PassEntry& pass) {
            to.game = pass.game;
            to.gameTextures = pass.gameTextures;
            to.gameVsTextures = pass.gameVsTextures;
            // [inferred] `sub_140FEC5E0`'s lit tag: the pass reads the lights'
            // maps, which only the lit program's vertex stage does.
            to.lit = !pass.game->vsTextures.empty();
        };
        if (m.game && ((system && program == d4p::D4Family::VfxParticle) || program == d4p::D4Family::VfxTrail)) {
            takeGame(pm, m);
            for (const io::D4ModelAdapter::PassEntry& pass : m.later)
                if (trail && d4p::D4VectorLayerOf(pass.block.layer) != d4p::D4VectorLayer::None) {
                    d4p::D4ParticleMaterial later{pass.block, pass.textures};
                    takeGame(later, pass);
                    pm.later.push_back(std::make_shared<const d4p::D4ParticleMaterial>(std::move(later)));
                }
            if (system) {
                pm.drawRows = particle::d4::BillboardDrawRows(*system, pm.lit);
                // `dwFlags` 0x10000000: onto the surfaces that mark 0x8, which
                // some do that do not mark 0x4.
                if (out.d4Decal && (system->flags & 0x10000000u))
                    pm.decalStencil = static_cast<u8>((m.game->stencil.ref & ~d4p::kD4DecalReceivers) | 0x8);
                pm.flipbookRows =
                    particle::d4::MakeGameUvSets(system->texAnims, m.game->uvSlots, m.game->flipbookSlots).flipbookRows;
            }
        }
        out.d4 = std::make_shared<const d4p::D4ParticleMaterial>(std::move(pm));
    } else
        out.d4Unresolved = m.block.family == d4p::D4Family::NotDrawn || m.textures[0] < 0 || moduleLayer ||
                           m.block.family == d4p::D4Family::GBufferBlend; // a mesh's, the module's alone
}

} // namespace

std::unique_ptr<particle::d4::Emitter> MakeD4Emitter(const io::D4ModelAdapter& adapter, usize particle, u32 seed) {
    const io::D4ModelAdapter::ParticleEntry& p = adapter.Particles()[particle];
    auto desc = std::make_shared<particle::d4::EmitterDesc>(*p.desc);
    desc->name = p.name;
    SetD4Material(desc->material, adapter, p.material, d4p::D4Family::VfxParticle, desc.get());
    if (const auto& pm = desc->material.d4; pm && pm->game) {
        desc->uvSlots = pm->game->uvSlots;
        desc->flipbookSlots = pm->game->flipbookSlots;
    }
    const bool onSurface = desc->shape.kind == particle::d4::ShapeKind::SubObject;
    auto em = particle::EmitterFactory::CreateD4(std::move(desc), seed);
    if (onSurface)
        em->SetEmitMesh(adapter.SurfaceMesh());
    return em;
}

class D4ActorEffects::Host final : public D4EffectHost {
public:
    Host(D4ActorEffects& owner, model::Actor& actor, particle::ParticleService& particles)
        : o_(owner), actor_(actor), particles_(particles) {}

    u32 Start(const D4EffectSpawn& s) override {
        if (s.event->kind == io::D4EffectKind::Light)
            return StartLight(s);
        if (s.event->kind == io::D4EffectKind::Trail)
            return StartTrail(s);
        if (s.event->kind == io::D4EffectKind::Rope)
            return StartRope(s);
        if (s.event->kind == io::D4EffectKind::Actor)
            return StartActor(s);
        if (s.event->kind != io::D4EffectKind::Particle)
            return 0;
        const i32 index = o_.adapter_->ParticleIndex(s.event->sno);
        if (index < 0)
            return 0;
        auto em = MakeD4Emitter(*o_.adapter_, static_cast<usize>(index), particle::MixSeed(actor_.handle, s.seed));
        i32 node = -1;
        Matrix44f hp = Matrix44f::identity();
        AttachHardpointOf(s, node, hp);
        // `Attach_CreateObject`: the trigger's 0x8000 holds the world's turn,
        // 0x200000 the actor's; `flScale` reaches a system only as scale B.
        using Turn = particle::d4::Emitter::Attach::Turn;
        particle::d4::Emitter::Attach a;
        a.node = node;
        a.offset = s.above * hp;
        a.local = s.local;
        a.turn = (s.event->flags & 0x8000u)     ? Turn::World
                 : (s.event->flags & 0x200000u) ? Turn::Actor
                                                : Turn::Hardpoint;
        a.detached = s.detached;
        a.scalar = s.scalar;
        a.inputScale = s.inputScale;
        // The second link, on this actor too [inferred: nothing in a viewer
        // gives an effect another actor to aim at].
        if (const u32 to = s.event->links[1].hash; to != 0 && to != io::kD4HardpointDefault) {
            a.target.linked = true;
            if (!o_.adapter_->Hardpoint(to, a.target.node, a.target.offset))
                a.target.node = -1;
        }
        a.target.volume = s.event->attractorVolume;
        a.target.radius = s.event->attractorRadius;
        a.target.height = s.event->attractorHeight;
        em->SetAttach(a);
        const i32 id = o_.nextEmitterId_++;
        if (o_.allocHandle_)
            em->SetChildOwner(actor_.handle, id, o_.allocHandle_);
        const particle::ParticleOutput output = em->DrawHeader().output;
        particles_.AddEmitter(actor_.handle, id, std::move(em));
        const u32 object = o_.nextObject_++;
        o_.objects_[object] = {id, output};
        return object;
    }
    void Outro(u32 object) override {
        if (auto* a = FindActor(object)) {
            // `Attach_Outro` on an actor: it winds down over its materials'
            // outro, and one without is deleted.
            if (a->outroLength > 0.0f && a->handle != 0)
                a->outroAge = std::max(a->outroAge, 0.0f);
            else
                Remove(object);
        } else if (auto* l = FindLight(object))
            l->light.Outro();
        else if (auto* t = FindTrail(object))
            t->StartOutro();
        else if (auto* r = FindRope(object))
            r->StartOutro();
        else if (auto* em = Find(object))
            em->Stop();
    }
    void Remove(u32 object) override {
        if (auto it = std::find_if(o_.lights_.begin(), o_.lights_.end(), [&](const auto& l) { return l.first == object; });
            it != o_.lights_.end()) {
            o_.lights_.erase(it);
            return;
        }
        if (auto it = std::find_if(o_.actors_.begin(), o_.actors_.end(), [&](const auto& a) { return a.first == object; });
            it != o_.actors_.end()) {
            o_.RemoveActor(it);
            return;
        }
        auto it = o_.objects_.find(object);
        if (it == o_.objects_.end())
            return;
        particles_.RemoveEmitter(actor_.handle, it->second.output, it->second.emitterId);
        o_.objects_.erase(it);
    }
    void Detach(u32 object) override {
        if (auto* a = FindActor(object)) {
            D4ActorEffects::ActorRequest r;
            r.kind = D4ActorEffects::ActorRequest::Kind::Detach;
            r.object = object;
            r.handle = a->handle;
            o_.actorRequests_.push_back(r);
        } else if (auto* l = FindLight(object))
            l->detached = true;
        else if (auto* t = FindTrail(object))
            t->Detach();
        else if (auto* r = FindRope(object))
            r->Detach();
        else if (auto* em = Find(object))
            em->Detach();
    }
    bool Alive(u32 object) override {
        if (const auto* a = FindActor(object))
            return !a->failed;
        if (const auto* l = FindLight(object))
            return !l->light.Finished();
        if (const auto* t = FindTrail(object))
            return !t->Finished();
        if (const auto* r = FindRope(object))
            return !r->Finished();
        const auto* em = Find(object);
        return em && !em->Finished();
    }
    bool Outlives(u32 object) override {
        const auto* em = Find(object);
        return em && em->Outlives();
    }

private:
    /// A trail's or rope's link (`sub_140AB5B00`'s strict `Appearance_FindHardpoint`):
    /// an empty link means `default`, and a link the model lacks (`default`
    /// too) puts the object at the actor's origin.
    void HardpointOf(const D4EffectSpawn& s, i32& node, Matrix44f& hp) const {
        const u32 link = s.link != 0 ? s.link : io::kD4HardpointDefault;
        if (!o_.adapter_->Hardpoint(link, node, hp)) {
            node = -1;
            hp = Matrix44f::identity();
        }
    }
    /// An attached particle's, light's or actor's (`sub_140B93F30`): the
    /// same, but on a gizmo of type 23 or 48 (barrels, sacks, urns) the
    /// lookup is loose with `HP_chest`: an empty link or one the model lacks
    /// takes `HP_chest`, and the origin only when that is missing too.
    void AttachHardpointOf(const D4EffectSpawn& s, i32& node, Matrix44f& hp) const {
        const i32 gizmo = o_.adapter_->GizmoType();
        if (gizmo != 23 && gizmo != 48)
            return HardpointOf(s, node, hp);
        if (!(s.link != 0 && o_.adapter_->Hardpoint(s.link, node, hp)) &&
            !o_.adapter_->Hardpoint(io::kD4HardpointChest, node, hp)) {
            node = -1;
            hp = Matrix44f::identity();
        }
    }
    u32 StartLight(const D4EffectSpawn& s) {
        auto desc = o_.adapter_->LightDesc(s.event->sno);
        // A directional light is the world's, not an actor's.
        if (!desc || desc->type == 0)
            return 0;
        i32 node = -1;
        Matrix44f hp = Matrix44f::identity();
        AttachHardpointOf(s, node, hp);
        LightObject l{D4EffectLight(std::move(desc), particle::MixSeed(actor_.handle, s.seed), s.scalar)};
        l.node = node;
        l.offset = s.offset * hp;
        l.scale = s.scale;
        l.detached = s.detached;
        const u32 object = o_.nextObject_++;
        o_.lights_.emplace_back(object, std::move(l));
        return object;
    }
    u32 StartTrail(const D4EffectSpawn& s) {
        const io::D4ModelAdapter::TrailEntry* entry = o_.adapter_->FindTrail(s.event->sno);
        if (!entry || !entry->desc)
            return 0;
        // `Trail_Create`'s cap, per definition (the game's is world-wide, here
        // the actor's): flag 0x20, or an oldest whose points live under half a
        // second, refuses the new one; else the oldest winds down, and is
        // deleted unless it never expires.
        const particle::d4::TrailDesc& def = *entry->desc;
        if (def.maxSystems > 0) {
            u32 live = 0, oldest = 0;
            for (const auto& [id, obj] : o_.objects_)
                if (obj.def == s.event->sno) {
                    ++live;
                    oldest = oldest == 0 ? id : std::min(oldest, id);
                }
            if (live >= def.maxSystems) {
                if (def.flags & 0x20u)
                    return 0;
                if (auto* old = FindTrail(oldest)) {
                    if (old->Duration() < 0.5f)
                        return 0;
                    old->StartOutro();
                    if (!(def.flags & 1u))
                        Remove(oldest);
                }
            }
        }
        auto desc = std::make_shared<particle::d4::TrailDesc>(def);
        SetD4Material(desc->material, *o_.adapter_, entry->material, d4p::D4Family::VfxTrail);
        // Link 0 rides where the player put the event; the others on their
        // own hardpoints.
        std::vector<particle::d4::Trail::Link> links;
        for (usize j = 0; j < s.event->trailLinks.size(); ++j) {
            D4EffectSpawn at = s;
            if (j > 0)
                at.link = s.event->trailLinks[j].hash;
            i32 node = -1;
            Matrix44f hp = Matrix44f::identity();
            HardpointOf(at, node, hp);
            links.push_back({node, j == 0 ? s.offset * hp : hp});
        }
        if (links.empty()) {
            i32 node = -1;
            Matrix44f hp = Matrix44f::identity();
            HardpointOf(s, node, hp);
            links.push_back({node, s.offset * hp});
        }
        auto trail = std::make_unique<particle::d4::Trail>(std::move(desc), particle::MixSeed(actor_.handle, s.seed),
                                                           std::move(links), s.scalar);
        if (s.detached)
            trail->Detach();
        const i32 id = o_.nextEmitterId_++;
        particles_.AddEmitter(actor_.handle, id, std::move(trail));
        const u32 object = o_.nextObject_++;
        o_.objects_[object] = {id, particle::ParticleOutput::Billboard, s.event->sno};
        return object;
    }
    u32 StartRope(const D4EffectSpawn& s) {
        const io::D4ModelAdapter::RopeEntry* entry = o_.adapter_->FindRope(s.event->sno);
        if (!entry || !entry->desc)
            return 0;
        // `sub_140E05170`'s cap (the game's is world-wide, here the actor's):
        // flag 0x1000, or an oldest under half a second, refuses the new one;
        // else the oldest winds down, and is deleted without flag 8.
        const particle::d4::RopeDesc& def = *entry->desc;
        if (def.maxSystems > 0) {
            u32 live = 0, oldest = 0;
            for (const auto& [id, obj] : o_.objects_)
                if (obj.def == s.event->sno) {
                    ++live;
                    oldest = oldest == 0 ? id : std::min(oldest, id);
                }
            if (live >= def.maxSystems) {
                if (def.flags & 0x1000u)
                    return 0;
                if (auto* old = FindRope(oldest)) {
                    if (old->Age() < 0.5f)
                        return 0;
                    old->StartOutro();
                    if (!(def.flags & 8u))
                        Remove(oldest);
                }
            }
        }
        auto desc = std::make_shared<particle::d4::RopeDesc>(def);
        SetD4Material(desc->material, *o_.adapter_, entry->material, d4p::D4Family::VfxTrail);
        // Link 0 rides where the player put the event; the others on their
        // own hardpoints, and one the model lacks is laid out from the link
        // before it (the game's type 0).
        std::vector<particle::d4::Rope::Link> links;
        for (usize j = 0; j < s.event->ropeLinks.size(); ++j) {
            const sno::d4::RopeAttachPoint& end = s.event->ropeLinks[j];
            particle::d4::Rope::Link l;
            Matrix44f hp = Matrix44f::identity();
            if (j == 0) {
                HardpointOf(s, l.node, hp);
                l.offset = io::D4PrsMatrix(end.offset) * s.offset * hp;
            } else if (end.link.hash != 0 && o_.adapter_->Hardpoint(end.link.hash, l.node, hp)) {
                l.offset = io::D4PrsMatrix(end.offset) * hp;
            } else {
                l.node = -1;
                l.placed = false;
            }
            links.push_back(l);
        }
        auto rope = std::make_unique<particle::d4::Rope>(std::move(desc), particle::MixSeed(actor_.handle, s.seed),
                                                         std::move(links), s.scalar);
        if (rope->Finished())
            return 0;
        if (s.detached)
            rope->Detach();
        if (o_.creating_)
            rope->WarmUp();
        const i32 id = o_.nextEmitterId_++;
        particles_.AddEmitter(actor_.handle, id, std::move(rope));
        const u32 object = o_.nextObject_++;
        o_.objects_[object] = {id, particle::ParticleOutput::Billboard, s.event->sno};
        return object;
    }
    u32 StartActor(const D4EffectSpawn& s) {
        // `Attach_CreateObject`'s actor: a whole actor in the event's look, on
        // its hardpoint at the event's scale. The scene makes it after the frame's
        // evaluation, from this request.
        D4ActorEffects::ActorRequest r;
        r.object = o_.nextObject_++;
        r.snoId = s.event->sno;
        r.lookHash = s.event->lookHash;
        r.shaderMapState = o_.adapter_->PayloadState(*s.event);
        Matrix44f hp = Matrix44f::identity();
        AttachHardpointOf(s, r.node, hp);
        r.offset = Matrix44f::scaling({s.scale, s.scale, s.scale}) * s.offset * hp;
        r.detached = s.detached;
        o_.actorRequests_.push_back(r);
        ActorObject a;
        a.life = s.event->life;
        o_.actors_.emplace_back(r.object, a);
        return r.object;
    }
    ActorObject* FindActor(u32 object) {
        for (auto& [id, a] : o_.actors_)
            if (id == object)
                return &a;
        return nullptr;
    }
    LightObject* FindLight(u32 object) {
        for (auto& [id, l] : o_.lights_)
            if (id == object)
                return &l;
        return nullptr;
    }
    particle::ParticleEmitter* FindAny(u32 object) {
        auto it = o_.objects_.find(object);
        if (it == o_.objects_.end())
            return nullptr;
        return particles_.GetEmitter(actor_.handle, it->second.output, it->second.emitterId);
    }
    particle::d4::Emitter* Find(u32 object) {
        return dynamic_cast<particle::d4::Emitter*>(FindAny(object));
    }
    particle::d4::Trail* FindTrail(u32 object) {
        return dynamic_cast<particle::d4::Trail*>(FindAny(object));
    }
    particle::d4::Rope* FindRope(u32 object) {
        return dynamic_cast<particle::d4::Rope*>(FindAny(object));
    }

    D4ActorEffects& o_;
    model::Actor& actor_;
    particle::ParticleService& particles_;
};

void D4ActorEffects::Bind(std::shared_ptr<io::D4ModelAdapter> adapter, u32 seed, std::function<u32()> allocHandle) {
    adapter_ = std::move(adapter);
    allocHandle_ = std::move(allocHandle);
    player_.Bind(adapter_ ? adapter_->Effects() : nullptr, seed);
    if (player_.Empty())
        adapter_ = nullptr;
}

void D4ActorEffects::Tick(model::Actor& actor, i32 activeSeq, i32 localTimeMs, i32 sceneMs, bool clips,
                          particle::ParticleService& particles) {
    if (!adapter_)
        return;
    Host host(*this, actor, particles);
    f32 dt = 0.0f;
    if (!started_) {
        started_ = true;
        creating_ = true;
        player_.PlayEvents(adapter_->CreateEvents(), true, host);
        for (i32 g : adapter_->LookGroups())
            player_.PlayGroup(g, host);
        creating_ = false;
    } else {
        dt = static_cast<f32>(std::max(0, sceneMs - prevSceneMs_)) / 1000.0f;
    }
    prevSceneMs_ = sceneMs;
    for (const i32 key : messages_)
        if (const auto* events = adapter_->MessageEvents(key))
            player_.PlayEvents(*events, false, host);
    messages_.clear();
    if (clips) {
        // A new clip, or a looping one's next lap, plays its group again.
        const bool switched = activeSeq != prevSeq_;
        if (switched && clipInstance_ != 0) {
            player_.EndClipGroup(clipInstance_, host);
            clipInstance_ = 0;
        }
        if (switched || localTimeMs < prevLocalMs_) {
            const io::D4ModelAdapter::ClipEffect c = adapter_->ClipEffectOf(activeSeq);
            if (c.group >= 0)
                clipInstance_ = player_.PlayClipGroup(c.group, c.duration, c.link, c.speed, host);
        }
        prevSeq_ = activeSeq;
        prevLocalMs_ = localTimeMs;
    }
    player_.Tick(dt, host);
    for (auto& [id, l] : lights_)
        l.light.Tick(dt, static_cast<f32>(sceneMs) / 1000.0f);
    // The game destroys a light that has run its course.
    std::erase_if(lights_, [](const auto& l) { return l.second.light.Finished(); });
    // An actor is deleted at the end of its outro, and a spawned one at the
    // end of its life [inferred: deleted, not wound down].
    for (auto it = actors_.begin(); it != actors_.end();) {
        ActorObject& a = it->second;
        a.age += dt;
        if (a.outroAge >= 0.0f)
            a.outroAge += dt;
        const bool done =
            a.failed || (a.handle != 0 && ((a.life > 0.0f && a.age >= a.life) || a.outroAge > a.outroLength));
        it = done ? RemoveActor(it) : it + 1;
    }
}

void D4ActorEffects::NoteActorSpawned(u32 object, u32 handle, f32 outroSeconds) {
    for (auto& [id, a] : actors_)
        if (id == object) {
            a.handle = handle;
            a.failed = handle == 0;
            a.outroLength = outroSeconds;
        }
}

std::vector<std::pair<u32, D4ActorEffects::ActorObject>>::iterator D4ActorEffects::RemoveActor(
    std::vector<std::pair<u32, ActorObject>>::iterator it) {
    const u32 object = it->first;
    if (it->second.handle != 0) {
        ActorRequest r;
        r.kind = ActorRequest::Kind::Destroy;
        r.object = object;
        r.handle = it->second.handle;
        actorRequests_.push_back(r);
    } else {
        // Not made yet: it never will be.
        std::erase_if(actorRequests_, [&](const ActorRequest& r) { return r.object == object; });
    }
    return actors_.erase(it);
}

void D4ActorEffects::Place(const std::vector<Matrix44f>& boneWorld, const Matrix44f& world) {
    placed_.clear();
    // Renderer units per game metre, the actor's scale in them, as its
    // particle systems take it.
    const f32 units = std::sqrt(world.data[0][0] * world.data[0][0] + world.data[0][1] * world.data[0][1] +
                                world.data[0][2] * world.data[0][2]);
    for (auto& [id, l] : lights_) {
        // A detached light keeps where it was first put.
        if (!l.detached || !l.placed) {
            Matrix44f m = world;
            if (l.node >= 0 && l.node < static_cast<i32>(boneWorld.size()))
                m = boneWorld[static_cast<usize>(l.node)] * m;
            l.frame = l.offset * m;
            l.placed = true;
        }
        D4WorldLight w;
        w.params = l.light.Eval(l.scale);
        w.position = whiteout::transform_point({0.0f, 0.0f, 0.0f}, l.frame);
        // A spot points, and a capsule lies, along its frame's +X [inferred].
        const Vector3f x = whiteout::transform_normal({1.0f, 0.0f, 0.0f}, l.frame);
        const f32 len = std::sqrt(x.x * x.x + x.y * x.y + x.z * x.z);
        if (len > 0.0f)
            w.axis = {x.x / len, x.y / len, x.z / len};
        w.unitsPerMetre = units;
        placed_.push_back(w);
    }
}

} // namespace whiteout::flakes::renderer::effects
