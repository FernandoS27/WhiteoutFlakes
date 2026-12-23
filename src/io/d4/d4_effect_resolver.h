#pragma once

// ============================================================================
// D4EffectResolver — what a Diablo IV actor plays on itself (design §3.10,
// plan P7.1), as D3's resolver flattens D3's.
//
// Three routes reach an actor: its own message events (`ptMsgTriggeredEvents`;
// key 1000 is its creation, what a viewer plays at idle), its clips' effect
// groups (`AnimPermutation.snoEffectGroup`) and its look's material groups
// (`ptSOAs[look].snoEffectGroup`). A plan holds every effect group they reach
// once, by index, so a group naming groups is a graph the player walks one
// level at a time; a cycle is an index back into the table.
//
// Kept: AddObject and SpawnObject of a particle system, an actor or a light;
// AddTrail, AddRope, AddEffectGroup. Dropped, and counted by name: sounds,
// foley, voices, shakes, fog, weather, cameras, ragdolls, conversations and
// the rest a viewer does not draw. An AddObject or SpawnObject of a group none
// of these name counts as unknown.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <whiteout/sno/d4/common.h>
#include <whiteout/sno/d4/trigger.h>

#include <array>
#include <map>
#include <string>
#include <vector>

namespace whiteout::sno::d4 {
class Game;
struct Actor;
struct MsgEvent;
} // namespace whiteout::sno::d4

namespace whiteout::flakes::io {

/// The message keys a viewer names: creation, and the play key inside a group.
inline constexpr i32 kD4MsgCreate = 1000;
inline constexpr i32 kD4MsgPlay = 5000;

/// `hashLowerColon("default")`: an empty link means it.
inline constexpr u32 kD4HardpointDefault = 80066341u;
/// `HP_chest`: what a gizmo of type 23 or 48 falls back to instead.
inline constexpr u32 kD4HardpointChest = 0x8D0D61CEu;
/// `Inherit HP`: with flag bit 0 clear, the parent AddEffectGroup's link.
inline constexpr u32 kD4HardpointInherit = 551477003u;

enum class D4EffectKind : u8 { Particle, Actor, Light, Trail, Rope, Group };

/// One event a group item or a message starts.
struct D4EffectEvent {
    D4EffectKind kind = D4EffectKind::Particle;
    /// The payload by SNO id; for a Group the `.efg`.
    i32 sno = -1;
    /// A Group's index into D4EffectPlan::groups; -1 when it does not read.
    i32 group = -1;
    /// SpawnObject: placed once in the world, not followed and not timed.
    bool spawn = false;
    f32 chance = 1.0f;
    f32 delay = 0.0f;    ///< `tDelay`, seconds after its group starts
    f32 duration = 0.0f; ///< `tDuration`; 0 lives as long as the payload does
    u32 flags = 0, flagsEx = 0;
    sno::d4::TriggerCleanup cleanup;
    std::array<sno::d4::HardpointLink, 2> links{};
    /// The volume about `links[1]` a particle system's attractor draws its
    /// particles into (`AddObjectEvent`).
    i32 attractorVolume = 0;
    f32 attractorRadius = 0.0f, attractorHeight = 0.0f;
    sno::d4::Prs transform;
    f32 scale = 1.0f;
    Vector3f groupScale{1.0f, 1.0f, 1.0f}; ///< AddEffectGroup's `vecScale`
    /// `vecScalar`: the payload's scalar inputs 1 and 2.
    Vector2f scalar{1.0f, 1.0f};
    /// A Group's `fOverrideScalarValues`: its items take this event's `scalar`.
    bool overrideScalars = false;
    /// A Group's `fOverrideHardpoint`: its items play on `links[0]`, whatever
    /// their own links say.
    bool overrideHardpoint = false;
    bool doNotParent = false;
    /// An actor's look (`tLookLink`); 0 its default.
    u32 lookHash = 0;
    /// An actor's `dwShaderMapOverride`: its base state; -1 keeps its own.
    u32 shaderMapOverride = 0xFFFFFFFFu;
    /// A SpawnObject actor's `dwSpawnedActorLife`, seconds; 0 it stays.
    f32 life = 0.0f;
    /// A trail's links: `trailBase`, then up to seven more.
    std::vector<sno::d4::HardpointLink> trailLinks;
    /// A rope's links in the game's order: end 0, the extra points, end 1.
    std::vector<sno::d4::RopeAttachPoint> ropeLinks;
};

struct D4EffectItem {
    u32 weight = 0;
    std::vector<D4EffectEvent> events;
    /// The filters the weight methods read: `snoSurfaces` (14),
    /// `arWeaponItemTypes` (15), `arActorVariantTypes` (21), `arTopology` (12)
    /// and `dwHash` (10).
    std::vector<i32> surfaces, weaponItemTypes, variantTypes, topology;
    u32 hash = 0;
};

/// What the actor answers to those filters, as a lone actor in a viewer.
struct D4EffectActor {
    i32 variant = 0;  ///< The variant type, as its materials take it
    i32 topology = 0; ///< `eTopology`
    /// A monster's `snoMainHand` and `snoOffHand`; -1 none.
    std::array<i32, 2> weapons{-1, -1};
    i32 surface = -1; ///< The ground's; a viewer has none
    u32 hash = 0;     ///< Actor record +324, unread [unknown]
};

/// An `EffectGroupDefinition` as the player needs it.
struct D4EffectGroupPlan {
    i32 sno = -1;
    std::string name;
    f32 duration = 0.0f; ///< 0 fire and forget; -1 never ends
    u32 flags = 0;       ///< 0x1 weighted without repeats, 0x8 loop, 0x20 at the clip's speed
    sno::d4::Range loopDelay;
    i32 weightMethod = 2;
    /// In `arSortedEffectIndices` order (method 2 plays them so); all of them
    /// for method 0's draw.
    std::vector<D4EffectItem> items;
    D4EffectItem fallback;
    struct Hardpoint {
        sno::d4::HardpointLink link;
        sno::d4::Prs transform;
    };
    std::vector<Hardpoint> hardpoints;
};

struct D4EffectPlan {
    std::vector<D4EffectGroupPlan> groups;
    std::map<i32, i32> groupBySno;
    /// What was left out: trigger subtypes and AddObject groups by name.
    std::map<std::string, i32> dropped;
    /// AddObject or SpawnObject of a group none of the kept or dropped name.
    i32 unknown = 0;
    D4EffectActor actor;

    i32 GroupOf(i32 sno) const {
        auto it = groupBySno.find(sno);
        return it == groupBySno.end() ? -1 : it->second;
    }
};

/// @brief Group @p sno into @p plan, with every group it names; its index, or
///        -1 when it does not read.
i32 AddD4EffectGroup(const sno::d4::Game& game, D4EffectPlan& plan, i32 sno);

/// @brief The events message @p msgKey starts among @p events, their groups
///        added to @p plan.
std::vector<D4EffectEvent> ResolveD4Message(const sno::d4::Game& game, D4EffectPlan& plan,
                                            const std::vector<sno::d4::MsgEvent>& events, i32 msgKey);

/// @brief The message keys @p actor answers, ascending.
std::vector<i32> D4MessageKeys(const sno::d4::Actor& actor);

/// @brief Every SNO of @p kind (a particle system, a light) @p plan and
///        @p roots reach.
std::vector<i32> D4PlanObjects(const D4EffectPlan& plan, const std::vector<D4EffectEvent>& roots,
                               D4EffectKind kind);

} // namespace whiteout::flakes::io
