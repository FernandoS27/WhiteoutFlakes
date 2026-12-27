#pragma once

// ============================================================================
// D4Animation — what a Diablo IV actor plays (D4_SUPPORT_PLAN.md P4.4-P4.6).
//
// The clip list is the actor's anim sets in order (a druid's form's first):
// one sequence per entry whose animation reads, named by its power
// (`AnimKey_Walk`), a power an earlier set already listed by its set's name
// as well. A bare `.ani` lists
// itself. A clip's permutations are its variants; 0 plays until the host
// picks another. The rest clip is `AnimKey_Neutral`'s.
//
// Sampling is Diablo IV.exe's (design §3.4): every bone starts from
// `transformParentRel`, and a bone the permutation binds by hash takes the
// sample whole, unless it is cloth or below LOD 0, which hold their bind.
// Worlds compose as `Skeleton_BuildWorldPose_q` does, and a bone skins by its
// world's largest scale (`d4::composeWorld`, `d4::skinScale`).
//
// A play runs at the middle of its permutation's `tSpeedMultRange` (the game
// draws it at random). A switch blends from the frozen last pose
// (`d4::blendPrs`) by `Anim_StartPermutation`'s rules: none when the same
// animation follows itself and its no-blend flags say so; else the anim sets'
// override for the two powers, when both sequences share a weapon class; else
// the incoming permutation's `dwBlendTime`. The time is clamped to the
// incoming clip and shaped by its `eBlendCurve`.
//
// Root motion: clips play in place. Travelling, the model root follows the
// permutation's cumulative `pwvNonlinearOffset` (else `wvAvgVel`) and turns by
// `pflFacingYaw`, a looping clip's whole loops carried over.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <tuple>
#include <unordered_map>
#include <vector>

namespace whiteout::sno::d4 {
class Game;
struct Actor;
struct Animation;
struct Permutation;
struct Prs;
struct Skeleton;
} // namespace whiteout::sno::d4

namespace whiteout::flakes {
struct ClipRef;
struct PoseRequest;
struct SequenceInfo;
struct TransitionPolicy;
} // namespace whiteout::flakes

namespace whiteout::flakes::io {

/// @brief A PRS transform (T·R·S, Hamilton) as a row-vector matrix: v' = v·m.
Matrix44f D4PrsMatrix(const sno::d4::Prs& t);

class D4Animation {
public:
    struct Sequence {
        std::string name; ///< The power, or the animation's own name
        std::string clip; ///< The animation's name
        i32 set = -1;     ///< Into the actor's anim sets; -1 for a bare `.ani`
        i32 power = -1;
        i32 weaponClass = 0; ///< Its set's first, else 0: the override table's key
        u32 anim = 0; ///< Into the clips read
    };

    /// @brief What @p actor's anim sets play on @p skeleton; null when none of
    ///        their animations reads. A female plays an entry's female
    ///        override where it has one. Given @p weaponClass, the sets that
    ///        list it (one listing none counts as 0) come first, so their
    ///        entries take the plain names and the rest clip. @p restOnly
    ///        reads one: @ref Rest, else a stand, else the first.
    static std::shared_ptr<D4Animation> ForActor(const sno::d4::Game& game, const sno::d4::Actor& actor,
                                                 const sno::d4::Skeleton& skeleton,
                                                 std::optional<i32> weaponClass = std::nullopt,
                                                 bool restOnly = false);
    /// @brief The animation @p snoId alone.
    static std::shared_ptr<D4Animation> ForClip(const sno::d4::Game& game, i32 snoId,
                                                const sno::d4::Skeleton& skeleton);
    ~D4Animation();

    // ---- the clip list ----

    std::span<const Sequence> Sequences() const {
        return sequences_;
    }
    std::vector<SequenceInfo> SequenceTable() const;
    TransitionPolicy Transitions() const;
    /// @brief `AnimKey_Neutral`'s sequence; the only one of a bare `.ani`; else -1.
    i32 Rest() const;
    /// @brief Changes whenever a sequence's length may have, so a host rebinds.
    u32 Generation() const {
        return generation_;
    }
    /// @brief The animation sequence @p sequence plays; empty past the list.
    const std::string& ClipName(i32 sequence) const;
    i32 VariantCount(i32 sequence) const;
    i32 Variant(i32 sequence) const;
    void SetVariant(i32 sequence, i32 variant);
    /// @brief The variants and the travel chosen on @p from, for each sequence
    ///        of the same name here: the same actor in another outfit.
    void TakeChoices(const D4Animation& from);
    /// @brief The permutation @p sequence plays, its variant's; null past the list.
    const sno::d4::Permutation* Played(i32 sequence) const;
    /// @brief The speed @p sequence plays at.
    f32 PlaySpeed(i32 sequence) const {
        return Speed(sequence);
    }
    /// @brief Every permutation of every clip read: their effect groups are
    ///        resolved with the actor.
    std::vector<const sno::d4::Permutation*> AllPermutations() const;

    bool Travels() const {
        return travels_;
    }
    void SetTravels(bool travels) {
        travels_ = travels;
    }

    // ---- sampling ----

    /// @brief Every node's world for @p req's plays: node 0 the model root,
    ///        bone i node i + 1. False when the request names nothing this plays.
    bool Pose(const PoseRequest& req, std::vector<Matrix44f>& worlds) const;

private:
    struct Clip {
        std::string name;
        std::shared_ptr<const sno::d4::Animation> anim;
    };
    struct Node {
        i32 parent = -1; ///< A node; -1 for the root
        bool holds = false; ///< Cloth or below LOD 0: never sampled
    };

    D4Animation() = default;
    void SetSkeleton(const sno::d4::Skeleton& skeleton);
    /// The clip of @p snoId, read once; -1 when it does not read.
    i32 ClipOf(const sno::d4::Game& game, i32 snoId);
    const Sequence* SequenceAt(i32 sequence) const;
    const sno::d4::Permutation& Chosen(i32 sequence) const;
    f32 Speed(i32 sequence) const;
    i32 DurationMs(i32 sequence) const;
    /// A switch into @p to over @p seconds of its clip, ms.
    i32 BlendMs(i32 to, f32 seconds) const;
    bool Loops(i32 sequence) const;
    /// Per bone of the chosen permutation, its node, or -1 where it is unbound or holds.
    const std::vector<i32>& BindingOf(i32 sequence) const;
    bool SamplePlay(const ClipRef& play, std::vector<sno::d4::Prs>& locals) const;
    sno::d4::Prs RootMotion(i32 sequence, f32 seconds, i32 elapsedMs, bool looping) const;

    std::vector<Clip> clips_;
    std::unordered_map<i32, i32> clipBySno_;
    std::vector<Sequence> sequences_;
    std::vector<i32> variant_;
    /// The unmounted anim sets' power-to-power overrides, merged as
    /// `Actor_BuildAnimSetTable_q` does: (weapon class, set type, from, to) to seconds.
    std::map<std::tuple<i32, i32, i32, i32>, f32> overrides_;
    bool anyType2_ = false; ///< Some set has `eAnimsetType` 2, which is looked up first
    std::vector<Node> nodes_;
    std::vector<sno::d4::Prs> seed_; ///< Per node: the root's identity, then each bone's parent-relative bind
    std::unordered_map<u32, i32> nodeOfHash_;
    bool travels_ = false;
    u32 generation_ = 0;
    /// Per sequence, the chosen permutation's binding, made on its first play.
    mutable std::vector<std::vector<i32>> bindings_;
    mutable std::vector<i32> boundVariant_;
};

} // namespace whiteout::flakes::io
