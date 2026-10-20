#include "renderer/effects/d3_attachment_pool.h"

#include "io/d3/d3_effect_resolver.h"
#include "io/d3/d3_model_adapter.h"
#include "io/d3/d3_particle_adapter.h"
#include "renderer/effects/event_crossing.h"
#include "renderer/model/model_instance.h"
#include "renderer/particle/base/rnd_seed.h"
#include "renderer/particle/d3/d3_emitter.h"
#include "renderer/particle/emitter_factory.h"
#include "renderer/particle/particle_service.h"
#include "renderer/profiles/diablo3/d3_particle_shading.h"

#include <utility>

namespace whiteout::flakes::renderer::effects {

using namespace ::whiteout::flakes::renderer::model;

void D3AttachmentPool::Bind(std::shared_ptr<io::D3ModelAdapter> adapter, io::D3SnoCache* cache,
                            i32 firstEmitterId, std::function<u32()> allocHandle,
                            std::function<Actor*(u32)> findActor,
                            std::function<void(Actor&, const void*)> warm) {
    adapter_ = std::move(adapter);
    cache_ = cache;
    allocHandle_ = std::move(allocHandle);
    findActor_ = std::move(findActor);
    warm_ = std::move(warm);
    bySequence_.clear();
    pending_.clear();
    expired_.clear();
    tracked_.clear();
    stops_.clear();
    timed_.clear();
    nextEmitterId_ = firstEmitterId;
    prevSeq_ = -1;
    prevTimeMs_ = 0;
}

std::vector<D3AttachmentPool::Entry>* D3AttachmentPool::Resolve(i32 seq, i32 clipEndMs) {
    if (auto it = bySequence_.find(seq); it != bySequence_.end())
        return &it->second;
    if (!adapter_ || !cache_)
        return nullptr;

    std::vector<Entry> entries;
    const auto& app = adapter_->SourceAppearance();
    // Read now rather than cached at bind: a wardrobe change moves the look on
    // the adapter in place, and select mode 10 asks for the current one.
    std::string_view look;
    if (adapter_->LookIndex() < adapter_->Looks().size())
        look = adapter_->Looks()[adapter_->LookIndex()];
    for (const auto& att : adapter_->ClipAttachments(seq)) {
        if (!att.event)
            continue;
        // One attachment can be several effects: a group 14 payload is a
        // library and select mode 2 — 4,888 of 6,426 files — plays all of it.
        std::vector<io::d3::ResolvedEffect> fx;
        io::d3::ExpandD3TriggerEvent(*att.event, *cache_, look, fx);
        for (const auto& f : fx) {
            Entry e;
            // A delayed event fires `tmDelayMin` ticks after its key
            // (`TriggerEvent_PlayOnActor` defers it), here into the next lap
            // when that runs past the clip's end.
            const i64 key = att.timeMs < 0 ? 0 : att.timeMs;
            i64 t = key + (static_cast<i64>(f.tmDelayMin) * 1000) / 60;
            if (clipEndMs > 0)
                t %= clipEndMs;
            e.times.push_back(static_cast<u32>(t));
            e.keyTimeMs = static_cast<u32>(clipEndMs > 0 ? key % clipEndMs : key);
            e.triggerType = f.triggerType;
            e.key = f.key;
            e.driverT = f.driverT;
            if (f.kind == io::d3::ResolvedEffect::Kind::Stop) {
                e.stopType = f.triggerType;
                entries.push_back(std::move(e));
                continue;
            }
            e.detached = f.triggerType == io::d3::kD3TriggerSpawnAttached;
            std::string_view weapon, target;
            if (io::d3::SplitD3WeaponAlias(f.hardpoint, weapon, target)) {
                e.weapon.assign(weapon);
                e.target.assign(target);
            }
            const auto attach = io::d3::ResolveD3Attach(app, f.hardpoint);
            e.bone = attach.bone;
            e.offset = attach.offset;
            if (f.kind == io::d3::ResolvedEffect::Kind::Actor) {
                e.snoActor = f.sno;
                // `tmDuration` reaches a type-25 Actor payload alone.
                if (e.detached && f.tmDuration > 0)
                    e.lifeSeconds = static_cast<f32>(f.tmDuration) / 60.0f;
                e.childScale = io::d3::D3ActorPayloadScale(f, *cache_);
            } else {
                e.snoParticle = f.sno;
            }
            entries.push_back(std::move(e));
        }
    }
    return &bySequence_.emplace(seq, std::move(entries)).first->second;
}

D3AttachmentPool::Placement D3AttachmentPool::Place(Actor& owner, const Entry& e) const {
    if (e.weapon.empty())
        return {&owner, e.bone, e.offset};
    // `TriggerEvent_Execute` replays the event on the first model the owner
    // spawned at the weapon hardpoint; a held weapon is one, here as there.
    const auto& app = adapter_->SourceAppearance();
    if (findActor_ && io::d3::FindD3Hardpoint(app, e.weapon) >= 0) {
        const auto at = io::d3::ResolveD3Attach(app, e.weapon);
        for (u32 h : owner.children) {
            Actor* c = findActor_(h);
            if (!c || !c->ridesParentBone || c->attachParentBone != at.bone ||
                c->attachParentOffset.data != at.offset.data)
                continue;
            auto d3 = std::dynamic_pointer_cast<io::D3ModelAdapter>(c->animation.Source());
            if (!d3)
                continue;
            const auto t = io::d3::ResolveD3Attach(d3->SourceAppearance(), e.target);
            return {c, t.bone, t.offset};
        }
    }
    // No weapon: the alias names no hardpoint of the owner, so its origin.
    return {&owner, -1, Matrix44f::identity()};
}

void D3AttachmentPool::Tick(Actor& actor, i32 activeSeq, i32 localTimeMs, i32 seqStartMs,
                            i32 seqEndMs, particle::ParticleService* particles) {
    if (!adapter_)
        return;

    // A sequence switch rewinds the cursor to just before the window, so an
    // attachment sitting on the clip's very first millisecond still fires —
    // 4,283 of the 7,570 particle attachments are at frame 0.
    if (activeSeq != prevSeq_) {
        // The sequence we are leaving takes its effects with it — see
        // TakeExpired. Only a sequence that actually played has any.
        if (prevSeq_ >= 0)
            ReleaseSequence(prevSeq_, actor.handle, particles);
        prevSeq_ = activeSeq;
        prevTimeMs_ = seqStartMs - 1;
    }

    auto* list = Resolve(activeSeq, seqEndMs);
    if (!list || list->empty()) {
        prevTimeMs_ = localTimeMs;
        return;
    }

    for (usize i = 0; i < list->size(); ++i) {
        Entry& e = (*list)[i];
        if (e.dead)
            continue;
        if (CrossedKeyCount(e.times, prevTimeMs_, localTimeMs, seqStartMs, seqEndMs) == 0)
            continue;
        if (e.skipNext) {
            e.skipNext = false;
            continue;
        }
        if (e.stopType != 0) {
            Stop(actor, e.stopType, e.key, localTimeMs, true, particles);
            continue;
        }

        const Placement at = Place(actor, e);
        const u32 host = at.host->handle;

        if (e.snoParticle >= 0) {
            if (!particles)
                continue;
            if (e.emitterId >= 0) {
                auto* em = e.host == host ? particles->GetEmitter(host, e.output, e.emitterId)
                                          : nullptr;
                if (auto* d3 = em ? em->AsD3() : nullptr) {
                    d3->Restart();
                    continue;
                }
                // Its weapon was swapped, or went and took the emitter along.
                particles->RemoveEmitter(e.host, e.output, e.emitterId);
                e.emitterId = -1;
            }
            auto prt = cache_ ? cache_->Particle(e.snoParticle) : nullptr;
            if (!prt) {
                e.dead = true;
                continue;
            }
            auto desc = io::d3::BuildD3EmitterDesc(*prt, e.snoParticle, cache_);
            profiles::diablo3::D3ResolveParticleMaterial(*prt, cache_, desc->d3mat);
            profiles::diablo3::D3BindParticleTextures(*at.host, desc);
            if (warm_)
                warm_(*at.host, desc.get());
            e.emitterId = at.host == &actor ? nextEmitterId_++ : nextWeaponEmitterId_++;
            e.host = host;
            auto em = particle::EmitterFactory::CreateD3(
                std::move(desc), at.bone, at.offset,
                particle::MixSeed(host, static_cast<u32>(e.emitterId)),
                {host, e.emitterId, allocHandle_});
            if (auto* d3em = em->AsD3()) {
                d3em->SetDetached(e.detached);
                d3em->SetSpawnScalar(e.driverT);
            }
            e.output = em->DrawHeader().output;
            particles->AddEmitter(host, e.emitterId, std::move(em));
            continue; // Freshly built: already at age zero.
        }

        if (e.snoActor >= 0) {
            PendingChild p;
            p.snoActor = e.snoActor;
            p.bone = at.bone;
            p.offset = at.offset;
            p.parent = at.host == &actor ? 0 : host;
            p.lifeSeconds = e.lifeSeconds;
            p.scale = e.childScale;
            p.existing = e.childHandle;
            p.sequence = activeSeq;
            p.entry = static_cast<i32>(i);
            p.detached = e.detached;
            pending_.push_back(p);
        }
    }

    prevTimeMs_ = localTimeMs;
}

void D3AttachmentPool::ReleaseSequence(i32 seq, u32 owner,
                                       particle::ParticleService* particles) {
    auto it = bySequence_.find(seq);
    if (it == bySequence_.end())
        return;

    for (Entry& e : it->second) {
        if (e.childHandle != 0) {
            expired_.push_back(e.childHandle);
            e.childHandle = 0;
        }
        if (e.emitterId < 0)
            continue;
        if (particles) {
            // Restart first, and only then remove: a `.prt` whose particles are
            // whole models reports its children's deaths as events, and those
            // have to be queued before the emitter carrying them is dropped.
            const u32 host = e.host ? e.host : owner;
            auto* em = particles->GetEmitter(host, e.output, e.emitterId);
            if (auto* d3 = em ? em->AsD3() : nullptr)
                d3->Restart();
            particles->RemoveEmitter(host, e.output, e.emitterId);
        }
        // Back to unbuilt. Firing again rebuilds the desc and rebinds the
        // textures, which is what the first fire does anyway; `dead` is left
        // alone, because an attachment that was asked for and refused stays
        // refused.
        e.emitterId = -1;
    }
}

std::vector<D3AttachmentPool::PendingChild> D3AttachmentPool::TakePending() {
    std::vector<PendingChild> out;
    out.swap(pending_);
    return out;
}

std::vector<u32> D3AttachmentPool::TakeExpired() {
    std::vector<u32> out;
    out.swap(expired_);
    return out;
}

void D3AttachmentPool::NoteChildSpawned(i32 sequence, i32 entry, u32 handle) {
    auto it = bySequence_.find(sequence);
    if (it == bySequence_.end() || entry < 0 || entry >= static_cast<i32>(it->second.size()))
        return;
    Entry& e = it->second[static_cast<usize>(entry)];
    e.childHandle = handle;
    e.dead = (handle == 0);
}

namespace {
/// Is @p t in [@p a, @p b), on a clip that may wrap between them?
bool InWindow(u32 t, u32 a, u32 b) {
    return a <= b ? (t >= a && t < b) : (t >= a || t < b);
}
} // namespace

void D3AttachmentPool::Stop(Actor& actor, i32 stopType, u32 key, i32 localMs, bool inClip,
                            particle::ParticleService* particles) {
    for (auto& [seq, list] : bySequence_) {
        for (Entry& e : list) {
            if (e.triggerType != 0 || e.key != key || e.stopType != 0)
                continue;
            // A delayed fire of this clip that has passed its key but not its
            // time is a spawn still queued: it never happens.
            if (inClip && seq == prevSeq_ && !e.times.empty() && e.times[0] != e.keyTimeMs &&
                InWindow(static_cast<u32>(localMs < 0 ? 0 : localMs), e.keyTimeMs, e.times[0]))
                e.skipNext = true;
            if (e.emitterId >= 0 && particles) {
                StopEmitter(e.host ? e.host : actor.handle, e.output, e.emitterId, stopType,
                            particles);
                if (stopType == io::d3::kD3TriggerStopNow)
                    e.emitterId = -1;
            }
            if (e.childHandle != 0) {
                expired_.push_back(e.childHandle);
                ForgetChild(e.childHandle);
                e.childHandle = 0;
            }
        }
    }
    for (usize i = 0; i < tracked_.size();) {
        Tracked& t = tracked_[i];
        if (t.key != key) {
            ++i;
            continue;
        }
        if (t.emitterId >= 0 && particles)
            StopEmitter(actor.handle, t.output, t.emitterId, stopType, particles);
        if (t.child != 0) {
            expired_.push_back(t.child);
            ForgetChild(t.child);
        }
        // A graceful stop leaves a system tracked; the rest are done with.
        if (stopType == io::d3::kD3TriggerStopGracefully && t.emitterId >= 0) {
            t.child = 0;
            ++i;
            continue;
        }
        tracked_.erase(tracked_.begin() + static_cast<std::ptrdiff_t>(i));
    }
}

void D3AttachmentPool::StopEmitter(u32 host, particle::ParticleOutput output, i32 emitterId,
                                   i32 stopType, particle::ParticleService* particles) {
    auto* em = particles->GetEmitter(host, output, emitterId);
    auto* d3 = em ? em->AsD3() : nullptr;
    if (!d3)
        return;
    // `TrackedInstance_Release` S:0x7100341F40, or a system still waiting on
    // its delay, which was never spawned and so is simply not.
    if (stopType == io::d3::kD3TriggerStopNow || d3->Pending()) {
        d3->Release();
        particles->RemoveEmitter(host, output, emitterId);
        return;
    }
    // Type 1 detaches it first: it stays where it stands.
    if (stopType == io::d3::kD3TriggerDetachAndStop) {
        d3->SetDetached(true);
        d3->NotePlaced();
    }
    d3->RequestStop();
}

void D3AttachmentPool::ForgetChild(u32 handle) {
    for (usize i = 0; i < timed_.size(); ++i) {
        if (timed_[i].handle == handle) {
            timed_.erase(timed_.begin() + static_cast<std::ptrdiff_t>(i));
            break;
        }
    }
}

void D3AttachmentPool::Track(u32 key, i32 emitterId, particle::ParticleOutput output, u32 child) {
    tracked_.push_back({key, emitterId, output, child});
}

void D3AttachmentPool::ScheduleStop(i32 dueMs, i32 stopType, u32 key) {
    stops_.push_back({dueMs, stopType, key});
}

void D3AttachmentPool::NoteTimedChild(u32 handle, i32 nowMs, f32 lifeSeconds, f32 fadeSeconds) {
    ForgetChild(handle);
    if (handle == 0 || lifeSeconds <= 0.0f)
        return;
    timed_.push_back({handle, nowMs + static_cast<i32>(lifeSeconds * 1000.0f), fadeSeconds});
}

void D3AttachmentPool::TickClock(Actor& actor, i32 nowMs, particle::ParticleService* particles) {
    for (usize i = 0; i < stops_.size();) {
        if (stops_[i].dueMs > nowMs) {
            ++i;
            continue;
        }
        const ScheduledStop s = stops_[i];
        stops_.erase(stops_.begin() + static_cast<std::ptrdiff_t>(i));
        Stop(actor, s.stopType, s.key, 0, false, particles);
    }
    // `Actor_TickFadeAndLifetime` S:0x7100226AD0: past its life a timed child
    // goes at once, or fades out linearly over its tag's time first.
    for (usize i = 0; i < timed_.size();) {
        TimedChild& t = timed_[i];
        Actor* c = findActor_ ? findActor_(t.handle) : nullptr;
        if (c && nowMs < t.endMs) {
            ++i;
            continue;
        }
        const f32 past = static_cast<f32>(nowMs - t.endMs) * 0.001f;
        if (c && t.fadeSeconds > 0.0f && past < t.fadeSeconds) {
            c->parentVisibility = 1.0f - past / t.fadeSeconds;
            ++i;
            continue;
        }
        if (c) {
            expired_.push_back(t.handle);
            // The attachment that made it spawns a new one when it fires again.
            for (auto& [seq, list] : bySequence_)
                for (Entry& e : list)
                    if (e.childHandle == t.handle)
                        e.childHandle = 0;
            for (usize k = 0; k < tracked_.size(); ++k)
                if (tracked_[k].child == t.handle)
                    tracked_[k].child = 0;
        }
        timed_.erase(timed_.begin() + static_cast<std::ptrdiff_t>(i));
    }
}

u32 D3AttachmentPool::ChildHandle(i32 sequence, i32 entry) const {
    auto it = bySequence_.find(sequence);
    if (it == bySequence_.end() || entry < 0 || entry >= static_cast<i32>(it->second.size()))
        return 0;
    return it->second[static_cast<usize>(entry)].childHandle;
}

} // namespace whiteout::flakes::renderer::effects
