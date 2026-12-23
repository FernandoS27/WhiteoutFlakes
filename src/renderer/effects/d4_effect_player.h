#pragma once

// ============================================================================
// D4EffectPlayer — the runtime of design §3.10 (plan P7.2): what an actor's
// effect groups start, when, and when it ends.
//
// One instance per started group, with an RNG seeded off the player's own, so
// a replay draws the same items and chances. Its items play by weight method
// (`ChooseD4Items`). An event starts `tDelay` after its
// group and, with a `tDuration`, is wound into its outro when that runs out
// (`Attach_TickDurations`). A group with a duration D ends at
// round(D'·60)/60, D' = D + Range(tLoopDelay): each child's `eOnSequenceEnd`
// applies (keep, delete, outro, detach) and the group starts over when it
// loops (flag 0x8), else stops. D = 0 fires and forgets; D = -1 never ends.
//
// Placement is the host's: an event names a link on the actor and a frame on
// it. `Inherit HP` (flag bit 0 clear) takes its AddEffectGroup's link and
// frame; a link naming one of the group's own hardpoints is that hardpoint's
// frame inside the group's [inferred: the 75 kB `Attach_CreateObject` was read
// for scale only]. A clip's link overrides every event's below it.
//
// What the game does that this does not: late entry (a viewer starts groups
// at 0), the quality cut-off of the sorted items (everything plays, the
// highest setting), owner death and resurrection.
// ============================================================================

#include "io/d4/d4_effect_resolver.h"
#include "renderer/particle/d3/d3_path.h"

#include <memory>
#include <optional>
#include <span>
#include <vector>

namespace whiteout::flakes::renderer::effects {

/// @brief What a played event asks the host to make, and where.
struct D4EffectSpawn {
    const io::D4EffectEvent* event = nullptr;
    /// The actor hardpoint it rides, by hash; 0 the model root.
    u32 link = 0;
    /// Its frame on that hardpoint, game metres, row vectors (v' = v·m):
    /// `local` (its event's own transform) times `above`.
    Matrix44f offset = Matrix44f::identity();
    Matrix44f local = Matrix44f::identity();
    Matrix44f above = Matrix44f::identity();
    /// `vecScale` of the AddEffectGroups above it, times its own `flScale`.
    f32 scale = 1.0f;
    /// A particle system's scale B (`Attach_CreateObject`): the owner's scale
    /// times the AddEffectGroups' `vecScale`, or its own `flScale` under
    /// `dwTriggerFlags` 0x10000.
    Vector3f inputScale{1.0f, 1.0f, 1.0f};
    /// Placed once, not followed: `fDoNotParent` or a SpawnObject.
    bool detached = false;
    /// Its scalar inputs 1 and 2: its own `vecScalar`, or the one of the
    /// AddEffectGroup that started its group with `fOverrideScalarValues`.
    Vector2f scalar{1.0f, 1.0f};
    u32 seed = 0;
};

/// @brief The items a group plays, in order, or its fallback.
struct D4ItemChoice {
    std::vector<usize> items;
    bool fallback = false;
};

/// @brief `EffectGroup_PlayItems`' choice among @p g's items for @p actor.
///        Method 2 plays every item, 0 one drawn by weight off @p rng (flag
///        0x1: @p played holds the ones that sit out). 21, 12 and 10 play
///        every item whose filter is empty or holds the actor's value; 14 and
///        15 those that hold it, or, when none does, those with no filter. The
///        fallback plays when a filtering method chose nothing, and for the
///        methods not ported (no group an actor reaches uses them).
D4ItemChoice ChooseD4Items(const io::D4EffectGroupPlan& g, const io::D4EffectActor& actor,
                           particle::d3::MwcRng& rng, std::vector<bool>& played);

/// @brief The objects an effect makes: the renderer's, or a test's.
class D4EffectHost {
public:
    virtual ~D4EffectHost() = default;
    /// @brief Make it; 0 when nothing was made (an unread payload).
    virtual u32 Start(const D4EffectSpawn& spawn) = 0;
    /// @brief Into its outro, or gone when it has none.
    virtual void Outro(u32 object) = 0;
    virtual void Remove(u32 object) = 0;
    /// @brief Stop following its link, where it stands.
    virtual void Detach(u32 object) = 0;
    /// @brief Still drawing (its outro included).
    virtual bool Alive(u32 object) = 0;
    /// @brief Past its time, but standing until its owner goes, which it would
    ///        outlast (@ref particle::d4::Emitter::Outlives).
    virtual bool Outlives(u32) {
        return false;
    }
};

class D4EffectPlayer {
public:
    /// @brief Play @p plan's groups, drawing off @p seed.
    void Bind(std::shared_ptr<const io::D4EffectPlan> plan, u32 seed);
    bool Empty() const {
        return plan_ == nullptr;
    }
    const io::D4EffectPlan* Plan() const {
        return plan_.get();
    }

    /// @brief A message's events, from now. With @p repeat, played again once
    ///        everything it made has ended (a one-shot in a looping preview).
    void PlayEvents(std::vector<io::D4EffectEvent> events, bool repeat, D4EffectHost& host);

    /// @brief A clip's group (`AnimPermutation_PlayEffectGroup`): it ends at
    ///        @p duration, the clip's length; @p link, when not 0, overrides
    ///        every event's; @p timeScale is the clip's speed under flag 0x20.
    ///        Its instance id, 0 when it plays nothing.
    u32 PlayClipGroup(i32 group, f32 duration, u32 link, f32 timeScale, D4EffectHost& host);
    /// @brief The clip left before its group ended: each child's
    ///        `eOnAnimationEnd` applies and the group stops.
    void EndClipGroup(u32 instance, D4EffectHost& host);
    /// @brief A look material's group, which plays as long as the look.
    u32 PlayGroup(i32 group, D4EffectHost& host);

    /// @brief Advance @p dt seconds.
    void Tick(f32 dt, D4EffectHost& host);
    /// @brief Remove everything made and forget every instance.
    void Clear(D4EffectHost& host);

    /// @brief Live instances and objects, for the tests.
    usize InstanceCount() const {
        return instances_.size();
    }
    usize ObjectCount() const;

private:
    /// Where an instance's events go: their link and frame when they inherit.
    struct Frame {
        u32 link = 0;
        Matrix44f offset = Matrix44f::identity();
        /// `offset` without the event's own transform.
        Matrix44f above = Matrix44f::identity();
        f32 scale = 1.0f;
        Vector3f groupScale{1.0f, 1.0f, 1.0f};
        bool detached = false;
    };
    struct Pending {
        const io::D4EffectEvent* event = nullptr;
        f32 at = 0.0f;
    };
    struct Child {
        u32 object = 0;
        const io::D4EffectEvent* event = nullptr;
        f32 remaining = 0.0f; ///< > 0: wound into its outro when it runs out
    };
    struct Instance {
        u32 id = 0;
        i32 group = -1; ///< -1: a message's events
        std::vector<io::D4EffectEvent> events; ///< A message's own
        bool repeat = false;
        Frame frame;
        u32 overrideLink = 0;
        /// Its AddEffectGroup's `vecScalar` when that overrides; one level only.
        std::optional<Vector2f> scalar;
        i32 depth = 0;
        particle::d3::MwcRng rng;
        f32 time = 0.0f;
        f32 end = -1.0f; ///< < 0: no end of its own
        f32 timeScale = 1.0f;
        bool clip = false;
        bool stopped = false; ///< Ended: makes nothing more, its children run out
        std::vector<Pending> pending;
        std::vector<Child> children;
        std::vector<u32> subs; ///< The instances its AddEffectGroups started
    };

    enum class Ending : u8 { Sequence, Animation };

    Instance& NewInstance(i32 group, const Frame& frame, u32 overrideLink, i32 depth);
    /// Its items picked and their events scheduled from its time 0; its end drawn.
    void Start(Instance& in);
    /// The pending events whose time has come.
    void FireDue(Instance& in, D4EffectHost& host);
    void Fire(Instance& in, const io::D4EffectEvent& e, D4EffectHost& host);
    /// @p e's link, frame and scale under @p in.
    Frame Place(const Instance& in, const io::D4EffectEvent& e) const;
    /// Each child's rule for @p ending (0 keep, 1 delete, 2 outro, 3 detach).
    void Cleanup(Instance& in, Ending ending, D4EffectHost& host);
    void EndTree(u32 instance, Ending ending, D4EffectHost& host);
    Instance* Find(u32 id);
    bool Idle(const Instance& in, D4EffectHost& host);

    std::shared_ptr<const io::D4EffectPlan> plan_;
    particle::d3::MwcRng rng_;
    u32 nextId_ = 1;
    std::vector<std::unique_ptr<Instance>> instances_;
    /// Kept past their group's end (cleanup 0, or detached): still timed.
    std::vector<Child> loose_;
    /// Method 0's no-repeat masks, by group (the game keeps them on the definition).
    std::vector<std::vector<bool>> played_;
};

} // namespace whiteout::flakes::renderer::effects
