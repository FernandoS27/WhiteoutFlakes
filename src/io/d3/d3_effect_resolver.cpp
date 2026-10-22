#include "io/d3/d3_effect_resolver.h"

#include "renderer/animation/anim_math.h"

#include "io/d3/d3_sno_cache.h"
#include "whiteout/sno/d3/native/character.h"

#include <algorithm>
#include <bit>
#include <cctype>
#include <cmath>
#include <unordered_set>

namespace whiteout::flakes::io::d3 {

namespace {

/// The whole SNO-group vocabulary a TriggerEvent's payload can carry. Only
/// these three are assets this renderer can do anything with; Sound (5,313
/// refs), Explosion, Shakes, Rope, Trail, Light and the 1,290 assetless
/// records fall through, which is the honest answer for each of them.
constexpr i32 kGroupActor = 1;
constexpr i32 kGroupEffectGroup = 14;
constexpr i32 kGroupParticle = 27;

/// `TriggerEvent_Execute`'s switch (0x7100211040). A Particle or Actor payload
/// rides one of the first two and an EffectGroup payload the third, at every
/// one of the three authoring sites; see the header.
constexpr i32 kTriggerSpawn = 0;
constexpr i32 kTriggerSpawnAttached = 25;
constexpr i32 kTriggerPlayEffectGroup = 16;

/// Guards against an effect group naming itself, directly or round a cycle.
/// Nothing in the corpus does, but the format permits it and one bad file
/// would hang a load.
constexpr int kMaxDepth = 8;

bool IEquals(std::string_view a, std::string_view b) {
    if (a.size() != b.size())
        return false;
    for (usize i = 0; i < a.size(); ++i) {
        const auto ca = static_cast<unsigned char>(a[i]);
        const auto cb = static_cast<unsigned char>(b[i]);
        if (std::tolower(ca) != std::tolower(cb))
            return false;
    }
    return true;
}

void FillFromEvent(const d3n::TriggerEvent& ev, ResolvedEffect& r) {
    // nChance is a DT_PERCENT: one byte, and the three above it are zero in
    // 30,463 of 30,463 items. Reading the whole dword is therefore the same
    // number, but mask anyway — a single authoring stray would otherwise turn
    // into a chance of several million.
    r.chance = static_cast<f32>(ev.tConditions.nChance & 0xFF) / 255.0f;
    r.tmDelayMin = ev.tConditions.tmDelayMin;
    r.tmDelayRange = ev.tConditions.tmDelayRange;
    r.tmDuration = ev.tmDuration;
    r.triggerType = ev.eTriggerType;
    r.key = static_cast<u32>(ev.dwUnknown34);
    r.tmRepeat = ev.tConditions.tmDelayMinAlt;
    r.actorTagScale = ev.dwUnknown160 != 0;
    r.spawnScale = ev.flUnknown168;
    r.driverOverride = ev.dwUnknown170 != 0;
    r.driverT = r.driverOverride ? ev.flUnknown174 : 1.0f;
    r.color0 = ev.dwColor188;
    r.tmColor0 = ev.tmColor188Time;
    r.color1 = ev.dwColor190;
    r.tmColor1 = ev.tmColor190Time;
    r.hardpoint = ev.tHardpoint0.szName;
    r.animTag = ev.dwUnknown14C;
}

/// Which items of @p grp fire; true when they are a choice of one, by weight,
/// that @p choices asked to keep whole.
///
/// `EffectGroup_Play` (0x710008B230) switches on eSelectMode over sixteen
/// cases, and ten of them read live actor state — the monster's quality, its
/// equipped rune, a tag-map value. A viewer has none of that. Rather than
/// invent an actor, each of those takes the branch the engine itself takes
/// when its query comes back empty: item 0.
bool SelectItems(const d3n::EffectGroup& grp, std::string_view lookName, bool choices,
                 std::vector<usize>& out) {
    const usize n = grp.arEffectItems.size();
    if (n == 0)
        return false;

    switch (grp.eSelectMode) {
    case 2: // 4,888 of 6,426 files, and the constructor's default.
        out.resize(n);
        for (usize i = 0; i < n; ++i)
            out[i] = i;
        return false;

    case 0:
    case 1: {
        // Weighted-random over nWeight (mode 1 repeats the draw), which the
        // caller draws at each play when it keeps the choice.
        if (choices && n >= 2) {
            out.resize(n);
            for (usize i = 0; i < n; ++i)
                out[i] = i;
            return true;
        }
        // The stand-in: the first item of maximal weight, which is what a
        // uniform 100/100/100 group — 30,254 of 30,463 items — makes every
        // draw anyway.
        usize best = 0;
        for (usize i = 1; i < n; ++i)
            if (grp.arEffectItems[i].nWeight > grp.arEffectItems[best].nWeight)
                best = i;
        out.push_back(best);
        return false;
    }

    case 10:
        // The one actor-driven mode a viewer can actually answer: the look-link
        // is the Appearance's own look name.
        for (usize i = 0; i < n; ++i)
            if (!grp.arEffectItems[i].szLookLink.empty() &&
                IEquals(grp.arEffectItems[i].szLookLink, lookName))
                out.push_back(i);
        return false;

    default:
        // 3, 5, 7, 9, 11, 12, 13, 14, 15, 16, 17 — quality, rune, tag map,
        // view mode. 1,449 files between them.
        out.push_back(0);
        return false;
    }
}

/// What the groups above an item pass down to it.
struct Outer {
    i32 fromGroup = -1;
    i32 weight = 100;
    /// The group was itself played after its own delay, and its items wait
    /// theirs on top (`TriggerEvent_QueueOrPlay` S:0x71000C80F0 each time); it
    /// rolled its own chance first.
    i32 delay = 0;
    i32 range = 0;
    f32 chance = 1.0f;
    i32 choice = -1;
    i32 member = 0;
    i32 memberWeight = 100;
};

struct ExpandState {
    D3SnoCache& cache;
    std::string_view lookName;
    bool choices = false;
    i32 nextChoice = 0;
    std::unordered_set<i32> visited;
};

void Expand(const d3n::TriggerEvent& ev, ExpandState& s, int depth, const Outer& outer,
            std::vector<ResolvedEffect>& out) {
    // 813 shipped items are authored to never fire. That is a decision, not a
    // die roll, so it is honoured here where the roll is not.
    if ((ev.tConditions.nChance & 0xFF) == 0)
        return;

    const i32 group = ev.tPayload.eSnoGroup;
    const i32 handle = ev.tPayload.dwNameHandle;
    const i32 type = ev.eTriggerType;

    const auto fill = [&](ResolvedEffect& r) {
        FillFromEvent(ev, r);
        r.tmDelayMin += outer.delay;
        // Two spreads drawn one after the other, held as one of their sum.
        r.tmDelayRange = std::max(0, r.tmDelayRange) + outer.range;
        r.chance *= outer.chance;
        r.fromEffectGroup = outer.fromGroup;
        r.weight = outer.weight;
        r.choice = outer.choice;
        r.choiceMember = outer.member;
        r.choiceWeight = outer.memberWeight;
    };

    // A stop names no payload, only the key of what it ends.
    if (IsD3StopTrigger(type)) {
        ResolvedEffect r;
        fill(r);
        r.kind = ResolvedEffect::Kind::Stop;
        out.push_back(std::move(r));
        return;
    }
    if (handle == -1)
        return;

    if (type == kTriggerSpawn || type == kTriggerSpawnAttached) {
        if (group != kGroupParticle && group != kGroupActor)
            return;
        ResolvedEffect r;
        fill(r);
        r.kind = (group == kGroupActor) ? ResolvedEffect::Kind::Actor
                                        : ResolvedEffect::Kind::Particle;
        r.sno = handle;
        out.push_back(std::move(r));
        return;
    }

    if (type != kTriggerPlayEffectGroup || group != kGroupEffectGroup || depth >= kMaxDepth ||
        !s.visited.insert(handle).second)
        return;

    auto grp = s.cache.EffectGroup(handle);
    if (!grp)
        return;

    std::vector<usize> picked;
    // A choice inside a choice takes the stand-in: the outer draw already
    // decided which of its members plays.
    const bool choice = SelectItems(*grp, s.lookName, s.choices && outer.choice < 0, picked);
    Outer inner = outer;
    inner.fromGroup = handle;
    inner.delay = outer.delay + ev.tConditions.tmDelayMin;
    inner.range = outer.range + std::max(0, ev.tConditions.tmDelayRange);
    inner.chance = outer.chance * static_cast<f32>(ev.tConditions.nChance & 0xFF) / 255.0f;
    if (choice)
        inner.choice = s.nextChoice++;
    for (usize i : picked) {
        const auto& item = grp->arEffectItems[i];
        inner.weight = item.nWeight;
        if (choice) {
            inner.member = static_cast<i32>(i);
            inner.memberWeight = item.nWeight;
        }
        Expand(item.tEvent.tEvent, s, depth + 1, inner, out);
    }
}

/// The first choice id free in @p out, so a second expansion into the same
/// list cannot reuse one.
i32 FirstFreeChoice(const std::vector<ResolvedEffect>& out) {
    i32 next = 0;
    for (const ResolvedEffect& r : out)
        next = std::max(next, r.choice + 1);
    return next;
}

} // namespace

bool IsD3RootHardpoint(std::string_view name) {
    // "Don't Override" means "keep whatever hardpoint the event that played me
    // was using". Nothing played an actor's own init events, so for them it
    // resolves to the origin like the other three.
    return name.empty() || IEquals(name, "Default") || IEquals(name, "None") ||
           IEquals(name, "- None -") || IEquals(name, "Don't Override");
}

/// PRS -> matrix, normalising as the client does. Local to the resolver because
/// the adapter's own copy takes a PRSTransform and a hardpoint carries a PR.
Matrix44f MatrixOf(const Vector3f& t, const Vector4f& q, f32 scale) {
    const f32 n = std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w);
    const f32 i = (n > 1e-8f) ? (1.0f / n) : 1.0f;
    return renderer::animation::ComposePivotSRT(
        t, Quaternion{q.x * i, q.y * i, q.z * i, q.w * i}, {scale, scale, scale},
        {0.0f, 0.0f, 0.0f});
}

/// @brief The frame a hardpoint sits in, which is NOT its bone's animated pose.
///
/// `Skeleton_BuildSkinningPaletteAndBounds` writes three transforms into each
/// 96-byte palette entry and `sub_7100213590`, the shipped hardpoint resolver,
/// reads the middle one: quaternion at +32, translation at +48, scale at +60 —
/// the pose composed with the bone's `tTransform1`.
///
/// That is not a refinement. A hardpoint's transform is authored in the same
/// space as its bone's `tTransform0`, and `tTransform1` is exactly its inverse,
/// so a hardpoint that rides its bone composes to the identity here and one
/// like `HP_rightWeapon_mid` keeps only its own displacement along the blade.
/// Compose the hardpoint straight onto the bone instead and the two add:
/// Tyrael's sword lands 6.08 units out on a skeleton that reaches 6.04, holding
/// the pose of a hand a body's length away. `d3_cloth.cpp`'s `AttachFrame` is
/// the same composition, recovered for the collision capsules.
Matrix44f HardpointBoneFrame(const d3n::Appearances& app, i32 bone) {
    if (bone < 0 || static_cast<usize>(bone) >= app.arBones.size())
        return Matrix44f::identity();
    const d3n::PRSTransform& inv = app.arBones[static_cast<usize>(bone)].tTransform1;
    return MatrixOf(inv.vTranslation, inv.qRotation, inv.flScale);
}

i32 FindD3Hardpoint(const d3n::Appearances& app, std::string_view name) {
    if (IsD3RootHardpoint(name))
        return -1;
    for (usize i = 0; i < app.arHardpoints.size(); ++i)
        if (IEquals(app.arHardpoints[i].szName, name))
            return static_cast<i32>(i);
    return -1;
}

D3Attach ResolveD3Attach(const d3n::Appearances& app, std::string_view hardpoint) {
    D3Attach a;
    const i32 hp = FindD3Hardpoint(app, hardpoint);
    if (hp < 0)
        return a;
    const auto& h = app.arHardpoints[static_cast<usize>(hp)];
    a.bone = h.nBoneIndex;
    a.offset = MatrixOf(h.tTransform.vTranslation, h.tTransform.qRotation, 1.0f) *
               HardpointBoneFrame(app, a.bone);
    return a;
}

f32 D3ActorPayloadScale(const ResolvedEffect& fx, D3SnoCache& cache) {
    f32 scale = fx.spawnScale;
    if (fx.actorTagScale) {
        scale = 1.0f;
        if (const auto actor = cache.Actor(fx.sno)) {
            constexpr u32 kTagActorScale = 65543;
            if (const auto v = d3n::tagMapValue(actor->arTagMap, kTagActorScale))
                scale = std::bit_cast<f32>(*v);
        }
    }
    // Clamped below in the engine (`*off_71010E9E00`); a zero or negative one
    // would hide the model outright.
    return scale > 0.0f ? scale : 1.0f;
}

f32 D3ActorExpiryFade(i32 snoActor, D3SnoCache& cache) {
    constexpr u32 kTagFadesOut = 0x14021, kTagFadeSeconds = 0x14180;
    const auto actor = cache.Actor(snoActor);
    if (!actor || !d3n::tagMapValue(actor->arTagMap, kTagFadesOut))
        return 0.0f;
    const auto v = d3n::tagMapValue(actor->arTagMap, kTagFadeSeconds);
    const f32 s = v ? std::bit_cast<f32>(*v) : 0.0f;
    return s > 0.0f ? s : 0.0f;
}

bool SplitD3WeaponAlias(std::string_view hardpoint, std::string_view& weapon,
                        std::string_view& target) {
    static constexpr std::string_view kWeapons[] = {"HP_leftWeapon", "HP_rightWeapon"};
    static constexpr std::string_view kTargets[] = {"HP_physics1", "HP_physics2", "HP_physics3",
                                                    "HP_physics4", "HP_uniqueFX"};
    const usize colon = hardpoint.find(':');
    if (colon == std::string_view::npos)
        return false;
    for (std::string_view w : kWeapons) {
        if (!IEquals(hardpoint.substr(0, colon), w))
            continue;
        for (std::string_view t : kTargets) {
            if (IEquals(hardpoint.substr(colon + 1), t)) {
                weapon = w;
                target = t;
                return true;
            }
        }
    }
    return false;
}

void ExpandD3TriggerEvent(const d3n::TriggerEvent& ev, D3SnoCache& cache,
                          std::string_view lookName, std::vector<ResolvedEffect>& out,
                          bool choices) {
    ExpandState state{cache, lookName, choices, FirstFreeChoice(out), {}};
    Expand(ev, state, 0, Outer{}, out);
}

std::vector<ResolvedEffect> ResolveActorEffects(const d3n::Actor& actor, i32 msgId,
                                                D3SnoCache& cache, std::string_view lookName,
                                                bool choices) {
    std::vector<ResolvedEffect> out;
    for (const auto& ev : actor.arMsgTriggeredEvents) {
        if (ev.eMessageType != msgId)
            continue;
        // MsgTriggeredEvent_MatchesKey also compares tConditions.nSubKey
        // against the key's aux word, which is 0 for the spawn message. An
        // event that wants a non-zero sub-key is waiting for a different
        // caller, not for this one.
        if (ev.tEvent.tConditions.nSubKey != 0)
            continue;
        ExpandD3TriggerEvent(ev.tEvent, cache, lookName, out, choices);
    }
    return out;
}

usize PickD3Weighted(std::span<const i32> weights, f32 unit) {
    i64 total = 0;
    for (const i32 w : weights)
        total += std::max(0, w);
    if (total <= 0 || weights.empty())
        return 0;
    const f64 at = std::clamp(static_cast<f64>(unit), 0.0, 1.0) * static_cast<f64>(total);
    i64 sum = 0;
    for (usize i = 0; i < weights.size(); ++i) {
        sum += std::max(0, weights[i]);
        if (at < static_cast<f64>(sum))
            return i;
    }
    return weights.size() - 1;
}

void KeepD3Choices(std::vector<ResolvedEffect>& fx, const std::function<f32(i32 choice)>& unitOf) {
    // Each choice's members in the order they first appear, and their weights.
    std::vector<std::pair<i32, i32>> picked; // choice, member
    for (const ResolvedEffect& r : fx) {
        if (r.choice < 0 ||
            std::any_of(picked.begin(), picked.end(), [&](const auto& p) { return p.first == r.choice; }))
            continue;
        std::vector<i32> members;
        std::vector<i32> weights;
        for (const ResolvedEffect& o : fx) {
            if (o.choice != r.choice || std::find(members.begin(), members.end(), o.choiceMember) != members.end())
                continue;
            members.push_back(o.choiceMember);
            weights.push_back(o.choiceWeight);
        }
        picked.emplace_back(r.choice, members[PickD3Weighted(weights, unitOf(r.choice))]);
    }
    std::erase_if(fx, [&](const ResolvedEffect& r) {
        if (r.choice < 0)
            return false;
        for (const auto& [choice, member] : picked)
            if (choice == r.choice)
                return member != r.choiceMember;
        return false;
    });
}

} // namespace whiteout::flakes::io::d3
