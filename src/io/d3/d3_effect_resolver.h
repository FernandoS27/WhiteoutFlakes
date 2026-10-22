#pragma once

// ============================================================================
// D3EffectResolver — how a `.prt` (and a whole second model) reaches a
// Diablo III actor.
//
// Not through the model. `BoneStructure::snoParticle` exists and works, but it
// is authored on 5 of the first 2,500 appearances — 33 attachments, 3 distinct
// files. The route that carries the shipped content is a **TriggerEvent**, and
// it appears at four sites. Measured over the full corpus by matching every
// aligned `{eSnoGroup, snoHandle}` pair against the real id maps:
//
//     site                          refs      unique .prt   exclusive
//     EffectGroup.arEffectItems    16,942        11,849       11,544
//     Actor.arMsgTriggeredEvents   10,690         4,430        4,166
//     Anim ... arAttachments        7,777         4,243        3,896
//     Particle.arTriggeredEvents      319           219            —
//     -------------------------------------------------------------
//     union                                      20,060 of 21,593 (92.9%)
//
// The first three barely overlap, and the effect group is the biggest by a
// factor of two and a half. An `.efg` does not play itself, though: it is a
// *library*, reached from the others, which name 685 and 513 distinct groups.
// So the shape is one indirection deep —
//
//     Actor / Anim --(TriggerEvent)--> Particle --(TriggerEvent)--> Particle
//                                  |-> Actor  (another whole model)
//                                  '-> EffectGroup --(TriggerEvent)--> ...
//
// and this resolver flattens it.
//
// **The fourth site is the `.prt` itself.** `ParticleSystem_FireTriggeredEvents`
// (0x71000BD510) walks the Particle SNO's own `MsgTriggeredEvent` array — the
// same 412-byte record — on six occasions: 3000 spawn, 3001 release, 3002 stop,
// 3003 the animation shim, 3500 per particle emitted, 3501 per particle died.
// 1,388 files carry 2,038 events between them. Those belong to the running
// system, which fires them itself (`d3::PrtEvent`): this resolver expands
// their effect groups and nothing else. See D3_RENDER_AUDIT re_round2 §1.
//
// **A payload is not always an effect.** 783 anim attachments (549 distinct)
// and 594 actor events (251 distinct) name a group 1 **Actor**:
// `Actor_SpawnFromSno` (0x710021FDA0) builds a full ACD with its own
// Appearance and AnimSet and rides it on the event's hardpoint. A relic on an
// altar, the lid a chest throws, the corpse a death animation leaves behind.
// Those come back as @ref ResolvedEffect::Kind::Actor and the renderer turns
// them into child models.
//
// **`MsgTriggeredEvent.eMessageType` decides which of an actor's events fire.**
// `Actor_FireMsgTriggeredEvents` (0x71002101B0) walks the array and plays every
// entry whose type matches the message it was handed. Message **1000** is the
// one a viewer wants: `Actor_FireInitEffects` (0x7100210170) builds that key
// and its only caller is actor-model setup, so 1000 means "this actor has come
// into existence". It is also the overwhelming majority — 15,630 of 27,362
// events — and the shipped names say the same thing outright (`staffGlow`,
// `lightWhisps_cone`, `groundTrail`, `crystals`) where 17 is `CloseingFX` and
// `death_wings_dissipate`, and 2021/2510/2550 are chest, shrine and waypoint
// activations. An **anim** attachment has no message: its key is a frame.
//
// **`eTriggerType` and the payload group agree, everywhere.** A Particle or
// Actor payload only ever rides type 0 (`TriggerEvent_Spawn`) or 25
// (`TriggerEvent_SpawnAttached`); an EffectGroup payload only ever rides type
// 16 (`EffectGroup_Play`). That holds at all three sites over 82,000 events, so
// the type is checked here as well as the group — a file that breaks the
// pattern is asking for something this cannot do, not for a spawn.
//
// What this deliberately does NOT do is roll dice. `TriggerConditions_RollDelay`
// (0x710060CEA0) is `chance == 0 ? drop : (rand() % 255 > chance ? drop
// : delayMin + rand() % (delayRange + 1))`, and an EffectGroup's weighted modes
// draw again. The rolls are the player's, at each play and off a seed of its
// own (`nChance == 0` still drops here: 813 shipped items are authored off);
// a weighted group is reported as a choice to draw from when the caller asks.
// See D3_PARTICLE_DESIGN.md §16.
// ============================================================================

#include "io/d3/d3_sno_cache.h"
#include "whiteout/flakes/types.h"

#include <functional>
#include <span>
#include <string>
#include <vector>

namespace whiteout::flakes::io::d3 {

/// The actor messages worth naming, as measured over 27,362 shipped events.
enum : i32 {
    /// The actor exists. Its events are the persistent ambient effect set —
    /// 15,630 of 27,362, and what a viewer should start on load.
    kD3MsgActorSpawned = 1000,
    /// The variant `Actor_FireInitEffects` builds for its second flavour.
    kD3MsgActorSpawnedAlt = 1110,
    /// End / death / close. 2,334 events.
    kD3MsgActorEnded = 17,
};

/// `eTriggerType` 25, `TriggerEvent_SpawnAttached`: see ResolvedEffect::triggerType.
inline constexpr i32 kD3TriggerSpawnAttached = 25;
/// The three stops (`TriggerEvent_Execute` cases 1, 7, 0x1A): what an earlier
/// type-0 spawn with the same ResolvedEffect::key started is detached and wound
/// down, removed at once, or wound down where it stands.
inline constexpr i32 kD3TriggerDetachAndStop = 1;
inline constexpr i32 kD3TriggerStopNow = 7;
inline constexpr i32 kD3TriggerStopGracefully = 26;
inline bool IsD3StopTrigger(i32 type) {
    return type == kD3TriggerDetachAndStop || type == kD3TriggerStopNow ||
           type == kD3TriggerStopGracefully;
}

/// One thing an actor wants playing, flattened out of wherever it was authored.
struct ResolvedEffect {
    /// What @ref sno names. The renderer builds a different object for each:
    /// an emitter, or a whole child actor. A Stop names nothing: it ends what
    /// carries its @ref key.
    enum class Kind : u8 { Particle, Actor, Stop };
    Kind kind = Kind::Particle;
    /// The `.prt` or the `.acr`, by SNO id.
    i32 sno = -1;

    /// The hardpoint to ride, verbatim from the event. `"Default"`, empty,
    /// `"- None -"` and `"Don't Override"` all mean the model origin — the
    /// last because it is the editor's "inherit from whatever played me", and
    /// nothing played this.
    std::string hardpoint;

    /// `nChance / 255`, times the groups' above it. 1.0 for 29,574 of 30,463
    /// shipped items. The player rolls it at each play.
    f32 chance = 1.0f;
    /// Ticks, from TriggerConditions, the groups' above added: the delay is
    /// drawn in `[min, min + range]` at each play.
    i32 tmDelayMin = 0;
    i32 tmDelayRange = 0;
    /// TriggerEvent::tmDuration, in ticks. 600 in 30,357 of 30,463. A detached
    /// actor payload lives this long (`Actor_SpawnFromSno`'s last argument).
    i32 tmDuration = 0;
    /// `eTriggerType`: 0 `TriggerEvent_SpawnTracked`, attached and following
    /// its hardpoint; 25 `TriggerEvent_SpawnAttached`, placed at the hardpoint
    /// as it fires and then left in the world (D3_RENDER_AUDIT particle_sim F3).
    /// 1, 7 and 26 are the stops (Kind::Stop).
    i32 triggerType = 0;
    /// `dwUnknown34`, the stop key: a type-0 spawn carries it so a stop with
    /// the same key finds it (`TrackedList_StopByKey` S:0x71003426B0).
    u32 key = 0;
    /// `tConditions.tmDelayMinAlt`, ticks: the event re-fires this often while
    /// its owner lives. 0 fires once.
    i32 tmRepeat = 0;
    /// `dwUnknown160 != 0`: an Actor payload takes its own tag-65543 scale;
    /// otherwise @ref spawnScale (`Actor_SpawnFromSno`'s flag 4).
    bool actorTagScale = false;
    /// `flUnknown168`, the scale an actor-owned play hands an Actor payload.
    f32 spawnScale = 1.0f;
    /// `dwUnknown170 ? flUnknown174 : 1.0`: the spawned system's mode-1 driver
    /// t (`TriggerEvent_Spawn` S:0x7100340F60; re_items.md §5).
    f32 driverT = 1.0f;
    bool driverOverride = false;

    /// The event's colour pair and their times. Two ARGB words and two
    /// DT_TIMEs; how the engine ramps between them is not settled, so they are
    /// carried unapplied rather than guessed at.
    u32 color0 = 0;
    i32 tmColor0 = 0;
    u32 color1 = 0;
    i32 tmColor1 = 0;

    /// `+0x14C`, the animation tag an Actor payload plays; 0x11000, the idle,
    /// in over 99.9% of events (ANI §8).
    i32 animTag = 0x11000;

    /// The `.efg` this came through, or -1 for an event on the actor itself.
    i32 fromEffectGroup = -1;
    /// EffectItem::nWeight, 100 in 30,254 of 30,463.
    i32 weight = 100;

    /// Select modes 0 and 1 play ONE item of their group, drawn by weight at
    /// each play. Asked for choices, the expansion keeps every item, and an
    /// item's effects share @ref choice (unique in the list), its place in the
    /// group @ref choiceMember and its weight @ref choiceWeight. -1 otherwise.
    i32 choice = -1;
    i32 choiceMember = 0;
    i32 choiceWeight = 100;
};

/// @brief Everything @p msgId starts on @p actor, effect groups expanded.
///
/// @p lookName is the actor's Appearance look, used only by select mode 10
/// (73 shipped groups); pass empty and mode 10 contributes nothing, which is
/// what the engine does when the look-link does not match. @p choices keeps a
/// weighted group's items to draw from (ResolvedEffect::choice); without it the
/// first item of greatest weight stands in for the draw.
std::vector<ResolvedEffect> ResolveActorEffects(const d3n::Actor& actor, i32 msgId,
                                                D3SnoCache& cache,
                                                std::string_view lookName = {},
                                                bool choices = false);

/// @brief Flatten one TriggerEvent, recursing through effect groups.
///
/// Exposed because the anim route hands over exactly this: a
/// `KeyframedAttachment` is `{frame, TriggerEvent}` and its payload obeys the
/// same rules. A group's own chance and delay reach its items: the chances
/// multiply, the delays add (their spreads too, as one).
void ExpandD3TriggerEvent(const d3n::TriggerEvent& ev, D3SnoCache& cache,
                          std::string_view lookName, std::vector<ResolvedEffect>& out,
                          bool choices = false);

/// @brief Which of @p weights a draw @p unit in [0, 1) lands on, each in
///        proportion to its weight; the first when none weighs anything.
usize PickD3Weighted(std::span<const i32> weights, f32 unit);

/// @brief Every choice in @p fx decided: the effects of the members the draws
///        `unitOf(choice)` do not land on are dropped.
void KeepD3Choices(std::vector<ResolvedEffect>& fx, const std::function<f32(i32 choice)>& unitOf);

/// @brief True when @p name is one of the four spellings that mean "no
///        hardpoint, use the model origin".
bool IsD3RootHardpoint(std::string_view name);

/// @brief The index into `Appearances::arHardpoints` whose name matches
///        @p name, or -1.
///
/// Case-insensitive: the engine interns `HP_head` and `HP_pelvis` but the
/// shipped events spell them `HP_Head` (323 times) and `HP_Pelvis` (200), so a
/// byte compare loses over five hundred real attachments.
i32 FindD3Hardpoint(const d3n::Appearances& app, std::string_view name);

/// @brief Where a hardpoint puts what rides it: a bone, and a frame inside it.
struct D3Attach {
    i32 bone = -1; ///< -1 is the model origin, which is what `Default` means.
    /// Composes as `offset * boneWorld`, and is the identity for the majority
    /// of hardpoints — one authored on its own bone cancels exactly. See
    /// @ref ResolveD3Attach for why that is not the same as no offset at all.
    Matrix44f offset = Matrix44f::identity();
};

/// @brief @ref FindD3Hardpoint plus that hardpoint's frame, so the emitter path
///        and the child-model path do not each recompose it.
///
/// The frame is the hardpoint's own transform composed with its bone's
/// `tTransform1`, because a hardpoint is authored in the same space as the
/// bone's `tTransform0` rather than inside the bone. Dropping the second half
/// adds the bone's own offset twice and throws a held weapon further than the
/// model is tall.
D3Attach ResolveD3Attach(const d3n::Appearances& app, std::string_view hardpoint);

/// @brief The scale an Actor payload spawns at (`Actor_SpawnFromSno`): its
///        own tag 65543 when the event says so, else the event's
///        `flUnknown168`.
f32 D3ActorPayloadScale(const ResolvedEffect& fx, D3SnoCache& cache);

/// @brief How long a type-25 Actor payload fades once its `tmDuration` runs
///        out: tag 0x14180 when the `.acr` carries tag 0x14021, else 0 — gone
///        at once (`Actor_TickFadeAndLifetime` S:0x7100226AD0).
f32 D3ActorExpiryFade(i32 snoActor, D3SnoCache& cache);

/// @brief Split one of the ten names `TriggerEvent_Execute` retargets
///        (S:0x7100211040): `HP_{left,right}Weapon:HP_{physics1-4,uniqueFX}`.
///
/// Such an event plays on the actor standing at @p weapon, at that actor's
/// @p target; with no actor there, on the owner's origin. Whole names only, as
/// the engine matches them by hash. False, and both views untouched, for any
/// other name.
bool SplitD3WeaponAlias(std::string_view hardpoint, std::string_view& weapon,
                        std::string_view& target);

} // namespace whiteout::flakes::io::d3
