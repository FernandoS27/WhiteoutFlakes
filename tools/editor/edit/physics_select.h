#pragma once

// ============================================================================
// The Physics workspace's one selection (EDIT_MODE_PHYSICS_REDESIGN.md §5):
// bones, bodies and joints -- and the rigs, cloth colliders, cloths and force
// fields the inspector edits -- in one list, journalled with the other selections, and
// read by every verb through `Resolve`, so no verb reads the raw list.
//
// And what a pick is made of: the solids a ray meets, a double-click's chain,
// and where the arrow keys walk.
//
// Device-free: the gate drives it without ImGui.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/document.h>
#include <whiteout/models/wem/physics/physics.h>

#include <algorithm>
#include <optional>
#include <span>
#include <vector>

namespace whiteout::flakes::edit {

namespace wem = ::whiteout::models::wem;

enum class SelectCombine : u8;

/// One thing picked (§5.1).
struct PhysicsPick {
    enum class Kind : u8 { Bone, Body, Joint, Rig, Collider, Cloth, Force } kind = Kind::Body;
    u32 id = 0; ///< A node index for a Bone or a Force; a record id otherwise.
    bool operator==(const PhysicsPick&) const = default;
};

/// What the pointer may pick (§5.4), a bit per kind: keys 1, 2 and 3 set one,
/// 4 sets all three. Rigs, colliders, cloths and force fields come only with
/// all three.
enum PhysicsPickFilter : u8 {
    kPickBones = 1u << 0,
    kPickBodies = 1u << 1,
    kPickJoints = 1u << 2,
    kPickEverything = kPickBones | kPickBodies | kPickJoints,
};

/// Whether @p filter lets a pick of @p kind through.
inline bool Passes(u8 filter, PhysicsPick::Kind kind);

/// A span of Simulate's strip (EDIT_MODE_PHYSICS_BAKE_DESIGN.md §5.3): by its
/// row and where it starts, a world force by its index.
struct SpanPick {
    enum class Row : u8 { Body, Rig, Field, World, Cloth } row = Row::Body;
    u32 record = 0; ///< A body, rig or cloth id, a field's node, a world force's index.
    u32 startMs = 0;
    bool operator==(const SpanPick&) const = default;
};

/// The workspace's selection, in the order it was picked.
struct PhysicsSelection {
    std::vector<PhysicsPick> items;
    i32 primary = -1; ///< Into `items`: the inspector's and the gizmo's.
    u32 shape = 0;    ///< The primary body's active shape.
    /// Simulate's spans, beside the records, as the key selection is beside
    /// the nodes.
    std::vector<SpanPick> spans;

    bool Empty() const {
        return items.empty();
    }
    bool Contains(const PhysicsPick& pick) const;
    /// The primary, or null.
    const PhysicsPick* Primary() const;
    void Clear();
    /// @p pick alone, the primary.
    void Set(const PhysicsPick& pick);
    /// @p pick added, or kept where it is, and made the primary.
    void Add(const PhysicsPick& pick);
    /// In or out, whichever it is not.
    void Toggle(const PhysicsPick& pick);
    void Remove(const PhysicsPick& pick);
    /// Several at once -- a run of a list's rows. The last becomes the primary.
    void AddAll(const std::vector<PhysicsPick>& picks);
    void SetAll(const std::vector<PhysicsPick>& picks);
    /// Bone and force picks through a node renumbering (old -> new,
    /// `kInvalidNode` for gone). Record ids are never reused, so the other
    /// picks stay.
    void Remap(const std::vector<u32>& remap);
    /// Bone picks at or past @p count dropped: what undoing a node's creation
    /// leaves behind.
    void Prune(u32 count);

    bool operator==(const PhysicsSelection&) const = default;
};

/// @p picks into @p selection as one thing, by `CombineOf`'s answer
/// (select_combine.h): Toggle adds them all unless every one is in, and then
/// takes them all out. The last one added is the primary. Returns whether
/// they are selected afterwards; with none, Replace clears.
bool Apply(PhysicsSelection& selection, SelectCombine combine, std::span<const PhysicsPick> picks);

/// What a verb needs of the selection (§5.5).
enum class PhysicsNeed : u8 {
    Bones,             ///< Add body, Ragdoll, Setups.
    Bodies,            ///< State, Material, Shape, Balance.
    BodiesInTreeOrder, ///< Join: parents first.
    Joints,            ///< Kind, Limits, Pivot & axes, Limits from animation.
    Records,           ///< Fit, Mirror, Lock, Delete.
};

/// A need's answer: ids once each, first given first, and how many picks gave
/// any, for the "3 of 5" a verb's note shows.
struct PhysicsResolved {
    std::vector<u32> ids; ///< Node indices for Bones; record ids otherwise.
    u32 applied = 0;
    u32 of = 0;

    bool Partial() const {
        return applied < of;
    }
};

/// §5.5's table and nothing else. A bone gives its bodies and the joints
/// above them; a body itself, or its bone; a joint itself, or its held body's
/// bone, or its two bodies to Join. A rig gives its members where bodies are
/// needed and itself as a record; a collider or a cloth only itself, as a
/// record.
PhysicsResolved Resolve(const wem::Model& model, const PhysicsSelection& selection, PhysicsNeed need);

/// The joints holding body @p body: those whose `bodyB` it is.
std::vector<u32> JointsAbove(const wem::PhysicsSet& physics, u32 body);
/// The pick naming record @p id, by the list that holds it.
std::optional<PhysicsPick> PickOfRecord(const wem::PhysicsSet& physics, u32 id);
/// @p ids as picks, each by the list that holds it; an id none holds is left out.
std::vector<PhysicsPick> PicksOfRecords(const wem::PhysicsSet& physics, std::span<const u32> ids);
/// What a verb that made @p made leaves picked (R§7.3): its records of
/// @p kind, else every one of them.
std::vector<PhysicsPick> PicksOfMade(const wem::PhysicsSet& physics, std::span<const u32> made,
                                     PhysicsPick::Kind kind);
/// Whether @p pick still names something in @p model.
bool Exists(const wem::Model& model, const PhysicsPick& pick);
/// Every pick @p filter lets through, in the model's order: what Select All
/// takes. With every kind, the records -- not every bone, whose dots stay
/// hidden under their bodies.
std::vector<PhysicsPick> AllPicks(const wem::Model& model, u8 filter);

/// A ray in model space; @p direction is unit length, so `t` is a distance.
struct PhysicsRay {
    Vector3f origin{0, 0, 0};
    Vector3f direction{0, 0, 1};
};

struct PhysicsHit {
    PhysicsPick pick;
    u32 shape = 0; ///< The body's shape it met.
    f32 t = 0.0f;
};

/// Every body shape, cloth collider and cage @p ray meets, nearest first, one
/// hit per record (§5.2): tested against the solid, never a wire. @p frames
/// holds each node's frame, model space. Records in @p hidden are skipped.
std::vector<PhysicsHit> HitsAlong(const wem::Model& model, std::span<const Matrix44f> frames, const PhysicsRay& ray,
                                  u8 filter, std::span<const u32> hidden = {});

/// A double-click's chain (§5.3): a body's or a joint's is itself and every
/// body and joint that hangs from it; a bone's is its limb, the figure's
/// chain-child walk, else the bones below it while each has one child.
std::vector<PhysicsPick> ChainOf(const wem::Model& model, const PhysicsPick& pick);

/// The arrow keys (§5.4): up and down the joints from a body or a joint, the
/// bones from a bone; left and right among the same holder's.
enum class PhysicsWalk : u8 { Parent, Child, Previous, Next };

/// Where @p walk goes from @p selection's primary; nothing where it cannot.
std::optional<PhysicsPick> WalkOf(const wem::Model& model, const PhysicsSelection& selection, PhysicsWalk walk);

/// The record ids Isolate keeps (§12.6): what the selection's records are,
/// and for a joint its two bodies and what hangs from them.
std::vector<u32> IsolateKeeps(const wem::Model& model, const PhysicsSelection& selection);

// ---- Bodies ------------------------------------------------------------------

inline bool Passes(u8 filter, PhysicsPick::Kind kind) {
    switch (kind) {
    case PhysicsPick::Kind::Bone:
        return (filter & kPickBones) != 0;
    case PhysicsPick::Kind::Body:
        return (filter & kPickBodies) != 0;
    case PhysicsPick::Kind::Joint:
        return (filter & kPickJoints) != 0;
    default:
        return (filter & kPickEverything) == kPickEverything;
    }
}

inline bool PhysicsSelection::Contains(const PhysicsPick& pick) const {
    return std::find(items.begin(), items.end(), pick) != items.end();
}

inline const PhysicsPick* PhysicsSelection::Primary() const {
    return primary >= 0 && static_cast<usize>(primary) < items.size() ? &items[static_cast<usize>(primary)] : nullptr;
}

inline void PhysicsSelection::Clear() {
    items.clear();
    primary = -1;
    shape = 0;
    spans.clear();
}

inline void PhysicsSelection::Set(const PhysicsPick& pick) {
    const bool same = Primary() != nullptr && *Primary() == pick;
    items.assign(1, pick);
    primary = 0;
    if (!same)
        shape = 0;
}

inline void PhysicsSelection::Add(const PhysicsPick& pick) {
    const bool same = Primary() != nullptr && *Primary() == pick;
    const auto at = std::find(items.begin(), items.end(), pick);
    if (at == items.end()) {
        items.push_back(pick);
        primary = static_cast<i32>(items.size()) - 1;
    } else {
        primary = static_cast<i32>(at - items.begin());
    }
    if (!same)
        shape = 0;
}

inline void PhysicsSelection::Toggle(const PhysicsPick& pick) {
    if (Contains(pick))
        Remove(pick);
    else
        Add(pick);
}

inline void PhysicsSelection::Remove(const PhysicsPick& pick) {
    const auto at = std::find(items.begin(), items.end(), pick);
    if (at == items.end())
        return;
    const i32 index = static_cast<i32>(at - items.begin());
    items.erase(at);
    // The primary falls to the last one picked.
    if (index == primary) {
        primary = static_cast<i32>(items.size()) - 1;
        shape = 0;
    } else if (index < primary) {
        --primary;
    }
}

inline void PhysicsSelection::AddAll(const std::vector<PhysicsPick>& picks) {
    for (const PhysicsPick& pick : picks)
        Add(pick);
}

inline void PhysicsSelection::SetAll(const std::vector<PhysicsPick>& picks) {
    Clear();
    AddAll(picks);
}

inline void PhysicsSelection::Remap(const std::vector<u32>& remap) {
    const PhysicsPick* before = Primary();
    const std::optional<PhysicsPick> kept = before ? std::optional<PhysicsPick>(*before) : std::nullopt;
    std::vector<PhysicsPick> moved;
    std::optional<i32> at;
    for (const PhysicsPick& pick : items) {
        PhysicsPick next = pick;
        if (pick.kind == PhysicsPick::Kind::Bone || pick.kind == PhysicsPick::Kind::Force) {
            next.id = pick.id < remap.size() ? remap[pick.id] : wem::kInvalidNode;
            if (next.id == wem::kInvalidNode)
                continue;
        }
        if (kept && pick == *kept)
            at = static_cast<i32>(moved.size());
        moved.push_back(next);
    }
    items = std::move(moved);
    primary = at ? *at : static_cast<i32>(items.size()) - 1;
    // A field's spans follow its node.
    std::erase_if(spans, [&](SpanPick& span) {
        if (span.row != SpanPick::Row::Field)
            return false;
        span.record = span.record < remap.size() ? remap[span.record] : wem::kInvalidNode;
        return span.record == wem::kInvalidNode;
    });
}

inline void PhysicsSelection::Prune(u32 count) {
    std::vector<u32> remap(count);
    for (u32 i = 0; i < count; ++i)
        remap[i] = i;
    Remap(remap);
}

} // namespace whiteout::flakes::edit
