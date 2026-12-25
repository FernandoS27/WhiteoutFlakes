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

#include <algorithm>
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
    retiring_.clear();
    choices_.clear();
    nextEmitterId_ = firstEmitterId;
    prevSeq_ = -1;
    prevTimeMs_ = 0;
    prevVariant_ = 0;
    prevLap_ = 0;
    prevEndMs_ = 0;
}

std::vector<D3AttachmentPool::Entry>* D3AttachmentPool::Resolve(i32 key, i32 clipEndMs) {
    if (auto it = bySequence_.find(key); it != bySequence_.end())
        return &it->second;
    if (!adapter_ || !cache_)
        return nullptr;
    const i32 seq = SequenceOfList(key);
    const u32 variant = static_cast<u32>(key - seq * 256);

    std::vector<Entry> entries;
    // Read now rather than cached at bind: a wardrobe change moves the look on
    // the adapter in place, and select mode 10 asks for the current one.
    std::string_view look;
    if (adapter_->LookIndex() < adapter_->Looks().size())
        look = adapter_->Looks()[adapter_->LookIndex()];
    for (const auto& att : adapter_->ClipAttachments(seq, variant)) {
        if (!att.event)
            continue;
        // One attachment can be several effects: a group 14 payload is a
        // library and select mode 2 — 4,888 of 6,426 files — plays all of it.
        std::vector<io::d3::ResolvedEffect> fx;
        io::d3::ExpandD3TriggerEvent(*att.event, *cache_, look, fx, true);
        // Choice ids are the expansion's own; the list's are unique across it.
        i32 choiceBase = 0;
        for (const Entry& e : entries)
            choiceBase = std::max(choiceBase, e.choice + 1);
        for (const auto& f : fx) {
            Entry e = EntryOf(f, att.timeMs < 0 ? 0 : att.timeMs, clipEndMs);
            if (e.choice >= 0)
                e.choice += choiceBase;
            entries.push_back(std::move(e));
        }
    }
    return &bySequence_.emplace(key, std::move(entries)).first->second;
}

D3AttachmentPool::Entry D3AttachmentPool::EntryOf(const io::d3::ResolvedEffect& f, i64 keyTimeMs,
                                                 i32 clipEndMs) const {
    Entry e;
    // A delayed event fires `tmDelayMin` ticks after its key
    // (`TriggerEvent_PlayOnActor` defers it), here into the next lap when that
    // runs past the clip's end; a spread is drawn again after each fire (Roll).
    i64 t = keyTimeMs + (static_cast<i64>(f.tmDelayMin) * 1000) / 60;
    if (clipEndMs > 0)
        t %= clipEndMs;
    e.times.push_back(static_cast<u32>(t));
    e.keyTimeMs = static_cast<u32>(clipEndMs > 0 ? keyTimeMs % clipEndMs : keyTimeMs);
    e.triggerType = f.triggerType;
    e.key = f.key;
    e.driverT = f.driverT;
    e.chance = f.chance;
    e.delayMinTicks = f.tmDelayMin;
    e.delayRangeTicks = std::max(0, f.tmDelayRange);
    e.choice = f.choice;
    e.choiceMember = f.choiceMember;
    e.choiceWeight = f.choiceWeight;
    if (f.kind == io::d3::ResolvedEffect::Kind::Stop) {
        e.stopType = f.triggerType;
        return e;
    }
    e.detached = f.triggerType == io::d3::kD3TriggerSpawnAttached;
    std::string_view weapon, target;
    if (io::d3::SplitD3WeaponAlias(f.hardpoint, weapon, target)) {
        e.weapon.assign(weapon);
        e.target.assign(target);
    }
    const auto attach = io::d3::ResolveD3Attach(adapter_->SourceAppearance(), f.hardpoint);
    e.bone = attach.bone;
    e.offset = attach.offset;
    if (f.kind == io::d3::ResolvedEffect::Kind::Actor) {
        e.snoActor = f.sno;
        e.animTag = f.animTag;
        // `tmDuration` reaches a type-25 Actor payload alone.
        if (e.detached && f.tmDuration > 0)
            e.lifeSeconds = static_cast<f32>(f.tmDuration) / 60.0f;
        e.childScale = io::d3::D3ActorPayloadScale(f, *cache_);
    } else {
        e.snoParticle = f.sno;
    }
    return e;
}

bool D3AttachmentPool::Roll(const Actor& actor, usize index, Entry& e, i32 clipEndMs) const {
    // `TriggerConditions_RollDelay` S:0x710060CEA0 rolls the chance and draws
    // the delay at each play. Off the actor and the fire's count, so a run plays
    // the same twice.
    const u32 h = particle::MixSeed(particle::MixSeed(actor.handle, static_cast<u32>(index)), e.fires++);
    const f32 unit = static_cast<f32>(h >> 8) * (1.0f / 16777216.0f);
    if (e.delayRangeTicks > 0 && clipEndMs > 0 && !e.times.empty()) {
        const u32 h2 = particle::MixSeed(h, 0x9E3779B9u);
        const f32 spread = static_cast<f32>(h2 >> 8) * (1.0f / 16777216.0f);
        const i64 delay = static_cast<i64>(e.delayMinTicks) +
                          static_cast<i64>(spread * static_cast<f32>(e.delayRangeTicks));
        e.times[0] = static_cast<u32>((static_cast<i64>(e.keyTimeMs) + delay * 1000 / 60) % clipEndMs);
    }
    return unit < e.chance;
}

void D3AttachmentPool::DrawChoice(const Actor& actor, i32 list, const std::vector<Entry>& entries, i32 choice) {
    std::vector<i32> members;
    std::vector<i32> weights;
    for (const Entry& e : entries) {
        if (e.choice != choice || std::find(members.begin(), members.end(), e.choiceMember) != members.end())
            continue;
        members.push_back(e.choiceMember);
        weights.push_back(e.choiceWeight);
    }
    if (members.empty())
        return;
    Choice& c = choices_[{list, choice}];
    const u32 h = particle::MixSeed(particle::MixSeed(actor.handle, 0xC401CE00u + static_cast<u32>(choice)),
                                    static_cast<u32>(list) * 7919u + c.draws++);
    c.member = members[io::d3::PickD3Weighted(weights, static_cast<f32>(h >> 8) * (1.0f / 16777216.0f))];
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
                            i32 seqEndMs, const Cursor& cursor, particle::ParticleService* particles) {
    if (!adapter_)
        return;
    ReapRetiring(particles);

    // The source's own cursor where it has one: a lap of a looping clip may be
    // another permutation, with its own keys and its own length.
    const bool sourced = cursor.variant >= 0;
    const u32 variant = sourced ? static_cast<u32>(cursor.variant) : 0u;
    const i32 now = sourced ? cursor.localMs : localTimeMs;
    const i32 lo = sourced ? 0 : seqStartMs;
    const i32 hi = sourced ? cursor.lengthMs : seqEndMs;

    // A sequence switch rewinds the cursor to just before the window, so an
    // attachment sitting on the clip's very first millisecond still fires —
    // 4,283 of the 7,570 particle attachments are at frame 0.
    if (activeSeq != prevSeq_) {
        // The sequence we are leaving takes its effects with it — see
        // TakeExpired. Only a sequence that actually played has any.
        if (prevSeq_ >= 0)
            ReleaseSequence(prevSeq_, actor.handle, particles);
        prevSeq_ = activeSeq;
        prevTimeMs_ = lo - 1;
        prevVariant_ = variant;
        prevLap_ = cursor.lap;
        prevEndMs_ = hi;
    }

    if (sourced && cursor.lap != prevLap_) {
        // A lap ended: the rest of it on its own permutation's keys, then the
        // new lap from its start.
        Fire(actor, ListKey(activeSeq, prevVariant_), prevTimeMs_, prevEndMs_, 0, prevEndMs_,
             particles);
        prevTimeMs_ = lo - 1;
    }
    Fire(actor, ListKey(activeSeq, variant), prevTimeMs_, now, lo, hi, particles);
    prevTimeMs_ = now;
    prevVariant_ = variant;
    prevLap_ = cursor.lap;
    prevEndMs_ = hi;
}

void D3AttachmentPool::Fire(Actor& actor, i32 key, i32 prevMs, i32 nowMs, i32 lo, i32 hi,
                            particle::ParticleService* particles) {
    auto* list = Resolve(key, hi);
    if (!list || list->empty())
        return;

    // A weighted group plays one member each time its key comes round: drawn
    // as the key passes, so the members still waiting on a delay keep it.
    std::vector<i32> drawn;
    for (const Entry& e : *list) {
        if (e.choice < 0 || std::find(drawn.begin(), drawn.end(), e.choice) != drawn.end())
            continue;
        const std::vector<u32> at{e.keyTimeMs};
        if (choices_[{key, e.choice}].member >= 0 && CrossedKeyCount(at, prevMs, nowMs, lo, hi) == 0)
            continue;
        drawn.push_back(e.choice);
        DrawChoice(actor, key, *list, e.choice);
    }

    for (usize i = 0; i < list->size(); ++i) {
        Entry& e = (*list)[i];
        if (e.dead)
            continue;
        if (CrossedKeyCount(e.times, prevMs, nowMs, lo, hi) == 0)
            continue;
        if (e.choice >= 0 && choices_[{key, e.choice}].member != e.choiceMember)
            continue;
        if (e.skipNext) {
            e.skipNext = false;
            continue;
        }
        if (e.stopType != 0) {
            Stop(actor, e.stopType, e.key, nowMs, true, particles);
            continue;
        }
        if (Roll(actor, i, e, hi))
            FireEntry(actor, key, i, e, particles);
    }
}

void D3AttachmentPool::FireEntry(Actor& actor, i32 key, usize i, Entry& e,
                                 particle::ParticleService* particles) {
    const Placement at = Place(actor, e);
    const u32 host = at.host->handle;

    if (e.snoParticle >= 0) {
        if (!particles)
            return;
        if (e.emitterId >= 0) {
            auto* em = particles->GetEmitter(e.host, e.output, e.emitterId);
            if (auto* d3 = em ? em->AsD3() : nullptr) {
                // The last fire's system winds down where it is, and this
                // fire gets its own. A bounded tail: past it the oldest goes.
                d3->RequestStop();
                retiring_.push_back({e.host, e.output, e.emitterId, e.key});
                constexpr usize kMaxRetiring = 64;
                if (retiring_.size() > kMaxRetiring) {
                    const Retiring old = retiring_.front();
                    retiring_.erase(retiring_.begin());
                    auto* oldEm = particles->GetEmitter(old.host, old.output, old.emitterId);
                    if (auto* oldD3 = oldEm ? oldEm->AsD3() : nullptr)
                        oldD3->Release();
                    particles->RemoveEmitter(old.host, old.output, old.emitterId);
                }
            } else {
                // Its weapon was swapped, or went and took the emitter along.
                particles->RemoveEmitter(e.host, e.output, e.emitterId);
            }
            e.emitterId = -1;
        }
        auto prt = cache_ ? cache_->Particle(e.snoParticle) : nullptr;
        if (!prt) {
            e.dead = true;
            return;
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
        return; // Freshly built: already at age zero.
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
        p.sequence = key;
        p.entry = static_cast<i32>(i);
        p.detached = e.detached;
        p.animTag = e.animTag;
        pending_.push_back(p);
    }
}

void D3AttachmentPool::ReapRetiring(particle::ParticleService* particles) {
    if (!particles) {
        retiring_.clear();
        return;
    }
    for (usize i = 0; i < retiring_.size();) {
        const Retiring& r = retiring_[i];
        auto* em = particles->GetEmitter(r.host, r.output, r.emitterId);
        auto* d3 = em ? em->AsD3() : nullptr;
        if (d3 && !d3->Finished()) {
            ++i;
            continue;
        }
        if (em)
            particles->RemoveEmitter(r.host, r.output, r.emitterId);
        retiring_.erase(retiring_.begin() + static_cast<std::ptrdiff_t>(i));
    }
}

void D3AttachmentPool::ReleaseSequence(i32 seq, u32 owner,
                                       particle::ParticleService* particles) {
    for (auto& [key, list] : bySequence_) {
        if (SequenceOfList(key) != seq)
            continue;
        for (Entry& e : list) {
            if (e.childHandle != 0) {
                expired_.push_back(e.childHandle);
                e.childHandle = 0;
            }
            if (e.emitterId < 0)
                continue;
            if (particles) {
                // Restart first, and only then remove: a `.prt` whose particles
                // are whole models reports its children's deaths as events, and
                // those have to be queued before the emitter carrying them is
                // dropped.
                const u32 host = e.host ? e.host : owner;
                auto* em = particles->GetEmitter(host, e.output, e.emitterId);
                if (auto* d3 = em ? em->AsD3() : nullptr)
                    d3->Restart();
                particles->RemoveEmitter(host, e.output, e.emitterId);
            }
            // Back to unbuilt. Firing again rebuilds the desc and rebinds the
            // textures, which is what the first fire does anyway; `dead` is
            // left alone, because an attachment that was asked for and refused
            // stays refused.
            e.emitterId = -1;
        }
    }
}

void D3AttachmentPool::ForgetClips(u32 owner, particle::ParticleService* particles) {
    if (prevSeq_ >= 0)
        ReleaseSequence(prevSeq_, owner, particles);
    std::erase_if(bySequence_, [](const auto& list) { return SequenceOfList(list.first) >= 0; });
    std::erase_if(choices_, [](const auto& c) { return SequenceOfList(c.first.first) >= 0; });
    std::erase_if(pending_, [](const PendingChild& p) { return p.sequence >= 0; });
    prevSeq_ = -1;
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
    if (particles) {
        for (usize i = 0; i < retiring_.size();) {
            const Retiring& r = retiring_[i];
            if (r.key != key) {
                ++i;
                continue;
            }
            // Already winding down; only an immediate stop changes anything.
            if (stopType == io::d3::kD3TriggerStopNow) {
                StopEmitter(r.host, r.output, r.emitterId, stopType, particles);
                retiring_.erase(retiring_.begin() + static_cast<std::ptrdiff_t>(i));
                continue;
            }
            ++i;
        }
    }
    for (auto& [listKey, list] : bySequence_) {
        for (Entry& e : list) {
            if (e.triggerType != 0 || e.key != key || e.stopType != 0)
                continue;
            // A delayed fire of this clip that has passed its key but not its
            // time is a spawn still queued: it never happens.
            if (inClip && SequenceOfList(listKey) == prevSeq_ && !e.times.empty() &&
                e.times[0] != e.keyTimeMs &&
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

void D3AttachmentPool::NoteRepeat(const io::d3::ResolvedEffect& fx, i32 nowMs, i32 emitterId,
                                  particle::ParticleOutput output, u32 child) {
    if (!adapter_ || !cache_ || fx.tmRepeat <= 0 || fx.kind == io::d3::ResolvedEffect::Kind::Stop)
        return;
    Entry e = EntryOf(fx, 0, 0);
    e.repeatMs = fx.tmRepeat * 1000 / 60;
    e.dueMs = nowMs + (fx.tmDelayMin * 1000) / 60 + e.repeatMs;
    e.emitterId = emitterId;
    e.output = output;
    e.childHandle = child;
    bySequence_[kRepeatList].push_back(std::move(e));
}

void D3AttachmentPool::TickClock(Actor& actor, i32 nowMs, particle::ParticleService* particles) {
    // The load-time events that fire again while their actor lives, each on
    // its own period; the last fire's system winds down as an attachment's does.
    if (auto it = bySequence_.find(kRepeatList); it != bySequence_.end()) {
        for (usize i = 0; i < it->second.size(); ++i) {
            Entry& e = it->second[i];
            if (e.dead || e.repeatMs <= 0 || nowMs < e.dueMs)
                continue;
            e.dueMs += e.repeatMs * ((nowMs - e.dueMs) / e.repeatMs + 1);
            if (e.host == 0 && e.emitterId >= 0)
                e.host = actor.handle;
            if (Roll(actor, i, e, 0))
                FireEntry(actor, kRepeatList, i, e, particles);
        }
    }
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
