#pragma once

// ============================================================================
// D3AttachmentPool — the third place a Diablo III TriggerEvent is authored.
//
// The first two are load-time: an `.acr`'s message-1000 events and the
// `BoneStructure::snoParticle` on the appearance, both resolved once by
// ModelLoader. This is the third, and the only one keyed on a *frame*: an
// `AnimPermutation` carries `KeyframedAttachment{flFrame, TriggerEvent}`, and
// the engine plays each through the same `TriggerEvent_Execute` when playback
// crosses its frame. 52,138 of them over 10,484 of the 15,258 shipped anims —
// 4,243 distinct `.prt` and 549 distinct `.acr`, most of which nothing else
// reaches.
//
// Two things come out of it and they are not alike:
//
//   * **A particle.** A fresh `d3::Emitter` per fire, as `TriggerEvent_Spawn`
//     makes a fresh system: the one the last lap fired is asked to stop and
//     finishes what it has in the air, rather than being restarted, which
//     wiped every live particle at the loop point. Created lazily and not
//     at bind: an emitter that exists is an emitter that emits, and the
//     attachments of a sequence nobody plays should cost nothing. Creation
//     happens inside the evaluation pass and `ApplyD3ParticleFrames` runs
//     immediately after it in the same `ApplyFrameState`, so a new emitter is
//     placed on the frame it appears rather than spending one at the origin.
//
//   * **A whole other model.** A group 1 payload is an `.acr` —
//     `Actor_SpawnFromSno` builds a full ACD with its own Appearance and
//     AnimSet. The pool cannot spawn one itself: that mutates the scene's actor
//     map, which the evaluation walk it ticks inside is iterating. So it
//     reports the request and `FrameTicker::DriveD3Attachments` drains it a
//     pass later, exactly as `SpnSpawner` does.
//
// A re-fired child is re-birthed rather than duplicated. The engine really does
// spawn a second ACD, but a looping viewer would then grow one model per lap;
// this is `ApplyAttachmentStates`' rule for an MDX attachment coming back into
// view, applied for the same reason.
// ============================================================================

#include "renderer/particle/base/emitter_desc.h"
#include "whiteout/flakes/types.h"

#include <functional>
#include <map>
#include <memory>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace whiteout::flakes::io::d3 {
struct ResolvedEffect;
}
namespace whiteout::flakes::io {
class D3ModelAdapter;
class D3SnoCache;
} // namespace whiteout::flakes::io
namespace whiteout::flakes::renderer::model {
struct Actor;
}
namespace whiteout::flakes::renderer::particle {
class ParticleService;
}

namespace whiteout::flakes::renderer::effects {

class D3AttachmentPool {
public:
    /// @brief One child model an attachment asked for, for the FrameTicker.
    struct PendingChild {
        i32 snoActor = -1;
        i32 bone = -1; ///< Of the PARENT's skeleton; -1 is its origin.
        Matrix44f offset = Matrix44f::identity();
        /// Non-zero when this attachment has already spawned its child once:
        /// the request is then a re-birth, not a second model.
        u32 existing = 0;
        /// Where the answer goes back — see @ref NoteChildSpawned. The entry's
        /// list, one per (sequence, permutation); handed back as it came.
        i32 sequence = -1;
        i32 entry = -1;
        /// Trigger type 25: placed at the hardpoint once, then left in the world.
        bool detached = false;
        /// The actor to spawn under, when a weapon alias put the attachment on
        /// a child; 0 is the actor whose pool this is. @ref bone and
        /// @ref offset are then that actor's.
        u32 parent = 0;
        /// A type-25 payload's `tmDuration` in seconds (0 lives on), and the
        /// scale it spawns at (`io::d3::D3ActorPayloadScale`).
        f32 lifeSeconds = 0.0f;
        f32 scale = 1.0f;
        /// The animation tag the spawned actor plays (`TriggerEvent` +0x14C).
        i32 animTag = 0;
    };

    /// @brief Where the play stands, as the source has it
    ///        (`FrameState::SourceCursor`): the permutation, its lap, and the
    ///        time into it. A variant of -1 leaves the host's window in charge.
    struct Cursor {
        i32 variant = -1;
        i32 lap = 0;
        i32 localMs = 0;
        i32 lengthMs = 0;
    };

    /// @brief Adopt the actor's D3 half.
    ///
    /// @p firstEmitterId is one past the last id the load-time route used, so
    /// the two never collide in the particle service's id space.
    ///
    /// @p findActor resolves the actor's children, which a weapon alias
    /// (`io::d3::SplitD3WeaponAlias`) plays on; without it the alias falls back
    /// to the actor's origin.
    ///
    /// @p warm readies what an emitter's own events can spawn, as each emitter
    /// is built (`ModelLoader::WarmD3SubSystems`).
    void Bind(std::shared_ptr<io::D3ModelAdapter> adapter, io::D3SnoCache* cache,
              i32 firstEmitterId, std::function<u32()> allocHandle = {},
              std::function<model::Actor*(u32)> findActor = {},
              std::function<void(model::Actor&, const void*)> warm = {});

    bool Empty() const {
        return adapter_ == nullptr;
    }

    /// @brief Fire everything sequence @p activeSeq crossed since the last tick.
    ///
    /// @p seqStartMs / @p seqEndMs are the sequence's window, which for a D3
    /// clip always starts at zero; they are taken rather than assumed so the
    /// crossing arithmetic is the one every other format uses.
    ///
    /// @p actor is mutable because an emitter firing here binds its `.prt`'s
    /// textures onto the actor's own texture scope — a `.prt` names textures
    /// the model does not.
    ///
    /// @p cursor, when it names a variant, is what crosses keys instead: each
    /// lap of a looping clip may be a different permutation with its own keys.
    void Tick(model::Actor& actor, i32 activeSeq, i32 localTimeMs, i32 seqStartMs,
              i32 seqEndMs, const Cursor& cursor, particle::ParticleService* particles);
    void Tick(model::Actor& actor, i32 activeSeq, i32 localTimeMs, i32 seqStartMs,
              i32 seqEndMs, particle::ParticleService* particles) {
        Tick(actor, activeSeq, localTimeMs, seqStartMs, seqEndMs, Cursor{}, particles);
    }

    /// @brief The actor's clip starts over from its first frame (a re-born
    ///        child): nothing between the old cursor and the new one fires.
    void Rewind() {
        prevTimeMs_ = -1;
        prevLap_ = 0;
    }

    /// @brief The adapter plays other clips under the same numbers
    ///        (`D3ModelAdapter::SetWeaponClass`): release what the playing one
    ///        fired and read each clip's attachments again.
    void ForgetClips(u32 owner, particle::ParticleService* particles);

    /// @brief Child spawns requested since the last drain.
    std::vector<PendingChild> TakePending();

    /// @brief Child actors left standing by a sequence the actor has left.
    ///
    /// An attachment belongs to the animation that fired it, so when playback
    /// moves to another sequence everything the old one produced is released:
    /// its child actors come out here for the FrameTicker to destroy, and its
    /// emitters are dropped from the particle service on the spot. The engine
    /// does NOT do this — a TriggerEvent's ACD is a free actor and only
    /// gameplay (`Actor_StopTrackedEffects` @0x710008AEB0) ever ends one — but
    /// a viewer that switches clips would otherwise keep every effect every
    /// sequence ever fired. Same rule, for the same reason, as re-birthing a
    /// standing child instead of spawning a second one.
    std::vector<u32> TakeExpired();

    /// @brief Record what a drained request produced. A zero handle marks the
    ///        entry dead, so an `.acr` that does not resolve is not retried on
    ///        every lap of the animation.
    void NoteChildSpawned(i32 sequence, i32 entry, u32 handle);

    /// @brief The child of (@p sequence, @p entry), or 0.
    u32 ChildHandle(i32 sequence, i32 entry) const;

    /// @brief A type-0 spawn the load-time route made — an emitter
    ///        (@p emitterId >= 0) or a child actor — tracked for the stops like
    ///        the attachments' own.
    void Track(u32 key, i32 emitterId, particle::ParticleOutput output, u32 child);
    /// @brief A stop the load-time route resolved, due at scene time @p dueMs.
    void ScheduleStop(i32 dueMs, i32 stopType, u32 key);
    /// @brief A type-25 Actor payload that lives @p lifeSeconds from @p nowMs,
    ///        then fades over @p fadeSeconds (0: gone at once). Again for the
    ///        same handle restarts the clock.
    void NoteTimedChild(u32 handle, i32 nowMs, f32 lifeSeconds, f32 fadeSeconds);
    /// @brief A load-time effect that fires again every `tmRepeat` ticks while
    ///        its actor lives (`tConditions.tmDelayMinAlt`), from @p nowMs. Its
    ///        first fire, which the load made, is @p emitterId or @p child.
    void NoteRepeat(const io::d3::ResolvedEffect& fx, i32 nowMs, i32 emitterId,
                    particle::ParticleOutput output, u32 child);
    /// @brief The scene-clock half: due load-time stops and repeats, and the
    ///        timed children's fades and ends. What has to go lands in TakeExpired.
    void TickClock(model::Actor& actor, i32 nowMs, particle::ParticleService* particles);

private:
    struct Entry {
        /// One element. Kept as a vector so the crossing arithmetic in
        /// `event_crossing.h` — the same one MDX, `.m2` and `.m3` use — takes
        /// it unchanged.
        std::vector<u32> times;
        i32 snoActor = -1;    ///< Group 1 payload, or -1.
        i32 snoParticle = -1; ///< Group 27 payload, or -1.
        i32 bone = -1;
        Matrix44f offset = Matrix44f::identity();
        i32 emitterId = -1;  ///< Assigned on the first fire.
        /// Which id space the emitter took. A `.prt` whose particles are models
        /// registers under ChildModel, and looking it up in the other one finds
        /// nothing — which reads as an effect that fires once and never repeats.
        particle::ParticleOutput output = particle::ParticleOutput::Billboard;
        u32 childHandle = 0; ///< Actor payloads; 0 until the spawn lands.
        bool dead = false;   ///< Asked for and refused. Stop asking.
        bool detached = false; ///< Trigger type 25 (ResolvedEffect::triggerType).
        /// A weapon alias: the hardpoint the weapon stands at on this actor,
        /// and the one on the weapon the effect plays at. Empty otherwise.
        std::string weapon;
        std::string target;
        u32 host = 0; ///< The actor the emitter was registered under.
        /// `eTriggerType`, and the stop key (ResolvedEffect::key). A stop item
        /// has @ref stopType 1, 7 or 26 and no payload.
        i32 triggerType = 0;
        u32 key = 0;
        i32 stopType = 0;
        f32 driverT = 1.0f;
        f32 lifeSeconds = 0.0f;
        f32 childScale = 1.0f;
        /// The authored key time, before the delay moved it to @ref times.
        u32 keyTimeMs = 0;
        /// A stop cancelled the delayed fire it was waiting on.
        bool skipNext = false;
        i32 animTag = 0;
        /// `nChance / 255`, rolled at each fire, and the delay's spread, drawn
        /// again after each (ticks); `fires` counts the rolls.
        f32 chance = 1.0f;
        i32 delayMinTicks = 0;
        i32 delayRangeTicks = 0;
        u32 fires = 0;
        /// A load-time repeat: every `repeatMs`, next at `dueMs` (scene clock).
        i32 repeatMs = 0;
        i32 dueMs = 0;
        /// A weighted group's item (ResolvedEffect::choice, unique in the
        /// list): it fires only on the plays its member is drawn.
        i32 choice = -1;
        i32 choiceMember = 0;
        i32 choiceWeight = 100;
    };

    /// @brief Where the load-time repeats are kept: a list no sequence owns.
    static constexpr i32 kRepeatList = -256;

    /// @brief @p f as an entry keyed at @p keyTimeMs, its hardpoint resolved.
    Entry EntryOf(const io::d3::ResolvedEffect& f, i64 keyTimeMs, i32 clipEndMs) const;
    /// @brief The fire itself, once the key is crossed and the roll won.
    void FireEntry(model::Actor& actor, i32 key, usize index, Entry& e,
                   particle::ParticleService* particles);
    /// @brief The chance roll for @p e's next fire, which also draws its next
    ///        delay inside the spread (into @p clipEndMs, the clip's).
    bool Roll(const model::Actor& actor, usize index, Entry& e, i32 clipEndMs) const;

    /// @brief One list per (sequence, permutation): each permutation keys its
    ///        own attachments.
    static i32 ListKey(i32 seq, u32 variant) {
        return seq * 256 + static_cast<i32>(variant & 0xFFu);
    }
    static i32 SequenceOfList(i32 key) {
        return key >= 0 ? key / 256 : -1;
    }

    /// @brief Fire list @p key's entries crossed going from @p prevMs to
    ///        @p nowMs in the window [@p lo, @p hi].
    void Fire(model::Actor& actor, i32 key, i32 prevMs, i32 nowMs, i32 lo, i32 hi,
              particle::ParticleService* particles);

    /// @brief Each choice of a list, keyed `(list, choice)`: the member drawn
    ///        when its key last passed, and how many draws it has had.
    struct Choice {
        i32 member = -1;
        u32 draws = 0;
    };
    std::map<std::pair<i32, i32>, Choice> choices_;
    /// @brief Draw @p list's @p choice again, off the actor and its count.
    void DrawChoice(const model::Actor& actor, i32 list, const std::vector<Entry>& entries, i32 choice);

    /// @brief An emitter a later fire superseded, left to finish what it has in
    ///        the air; dropped from the service once it reports finished.
    struct Retiring {
        u32 host = 0;
        particle::ParticleOutput output = particle::ParticleOutput::Billboard;
        i32 emitterId = -1;
        u32 key = 0;
    };
    std::vector<Retiring> retiring_;
    void ReapRetiring(particle::ParticleService* particles);

    /// @brief Where an entry plays: an actor, and a bone and frame of its.
    struct Placement {
        model::Actor* host = nullptr;
        i32 bone = -1;
        Matrix44f offset = Matrix44f::identity();
    };

    /// @brief The entry's own hardpoint on @p owner, or for a weapon alias the
    ///        weapon's hardpoint on the child standing at it. Asked on every
    ///        fire, because the wardrobe can swap the weapon between two.
    Placement Place(model::Actor& owner, const Entry& e) const;

    /// @brief List @p key's entries (@ref ListKey), resolving the clip on first
    ///        use. @p clipEndMs wraps a delayed fire time back into the clip.
    std::vector<Entry>* Resolve(i32 key, i32 clipEndMs);

    /// @brief Undo everything sequence @p seq's attachments produced.
    void ReleaseSequence(i32 seq, u32 owner, particle::ParticleService* particles);

    std::shared_ptr<io::D3ModelAdapter> adapter_;
    io::D3SnoCache* cache_ = nullptr;
    /// Per sequence, because a clip is resolved (and possibly fetched) the
    /// first time it plays and never again.
    std::unordered_map<i32, std::vector<Entry>> bySequence_;
    std::vector<PendingChild> pending_;
    std::vector<u32> expired_;
    i32 nextEmitterId_ = 0;
    /// Mints actor handles for the child-actor systems an attachment can carry.
    std::function<u32()> allocHandle_;
    std::function<model::Actor*(u32)> findActor_;
    std::function<void(model::Actor&, const void*)> warm_;

    /// A stop of @p key: spawns still waiting on their delay are cancelled
    /// (`TriggerHandler_CancelSpawnsByKey` S:0x71000C7B00), and every tracked
    /// type-0 instance carrying it ends — 7 at once, 26 wound down, 1 left
    /// where it stands and wound down; a child actor goes at once for all three.
    void Stop(model::Actor& actor, i32 stopType, u32 key, i32 localMs, bool inClip,
              particle::ParticleService* particles);
    void StopEmitter(u32 host, particle::ParticleOutput output, i32 emitterId, i32 stopType,
                     particle::ParticleService* particles);
    void ForgetChild(u32 handle);

    struct Tracked {
        u32 key = 0;
        i32 emitterId = -1;
        particle::ParticleOutput output = particle::ParticleOutput::Billboard;
        u32 child = 0;
    };
    std::vector<Tracked> tracked_;
    struct ScheduledStop {
        i32 dueMs = 0;
        i32 stopType = 0;
        u32 key = 0;
    };
    std::vector<ScheduledStop> stops_;
    struct TimedChild {
        u32 handle = 0;
        i32 endMs = 0;
        f32 fadeSeconds = 0.0f;
    };
    std::vector<TimedChild> timed_;
    /// Ids for emitters registered under a weapon: past any its own pool takes.
    i32 nextWeaponEmitterId_ = 1 << 24;
    i32 prevSeq_ = -1;
    i32 prevTimeMs_ = 0;
    u32 prevVariant_ = 0;
    i32 prevLap_ = 0;
    i32 prevEndMs_ = 0;
};

} // namespace whiteout::flakes::renderer::effects
