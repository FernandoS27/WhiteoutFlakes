#pragma once

// ============================================================================
// D2rAnimation — what a Diablo II Resurrected unit plays.
//
// The unit's state machine is the authority (D2R_MODELS_PLAN.md §2.1, rule 4):
// its states are the clip list, each bound to clips per weapon class, and a
// clip is the one of its file name in its folder's `combined.animations`. A
// state none of whose clips is shipped is not offered (3,065 named clips are
// stale). The states the unit's aim and equipment layer components name are
// listed apart as layers, and the clips no state names as other clips.
//
// Sampling is D2R.exe's: AnimationSet::sample per clip, the skeleton's rest
// local where a clip has no track, and in accumulation mode 2 (every shipped
// clip) the first bone's position and orientation zeroed after sampling, which
// holds the unit in place (sub_140DFE600). Plays still blending fold by
// weight, which for two is what Granny's accumulation of two controls gives.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <whiteout/models/d2r/skeleton.h>

#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace whiteout::models::d2r {
class AnimationSet;
struct StateMachine;
struct UnitDefinition;
} // namespace whiteout::models::d2r

namespace whiteout::flakes {
struct PoseRequest;
struct SequenceInfo;
struct TransitionPolicy;
} // namespace whiteout::flakes

namespace whiteout::flakes::io {

class D2rAssetCache;

/// @brief A Granny local transform as a row-vector matrix: scale/shear, then
///        orientation, then position, each where its flag is set.
Matrix44f D2rLocalMatrix(const models::d2r::BoneTransform& t);

class D2rAnimation {
public:
    enum class Group : u8 {
        State, ///< A state of the machine.
        Layer, ///< A state a layer component names, played over `Neutral`.
        Other, ///< A clip of the unit's sets that no state names.
    };
    struct ClipId {
        u32 set = 0;
        u32 clip = 0;
    };
    struct Sequence {
        std::string name; ///< As listed: a layer or another clip behind its group's label.
        Group group = Group::State;
        i32 state = -1; ///< Into the state machine's states; -1 for another clip.
        /// What it may play for the weapon class, shipped only; the chosen one plays.
        std::vector<ClipId> clips;
        bool loops = true;
    };

    /// @brief The animation of @p unit, whose bones are @p skeleton's. Null
    ///        when its state machine or every set it names is not shipped.
    static std::shared_ptr<D2rAnimation> Load(const models::d2r::UnitDefinition& unit,
                                              const models::d2r::Skeleton& skeleton,
                                              D2rAssetCache& cache);
    ~D2rAnimation();

    // ---- the clip list ----

    std::span<const Sequence> Sequences() const {
        return sequences_;
    }
    std::vector<SequenceInfo> SequenceTable() const;
    /// @brief Crossfades as the state machine times them; see the .cpp.
    TransitionPolicy Transitions() const;
    /// @brief The `Neutral` state, or -1 where it plays nothing.
    i32 Rest() const;
    /// @brief The classic mode a sequence's state is (`modeId`: 0 DT, 1 NU,
    ///        2 WL, ... 12 DD), which the game sends a unit's effects as
    ///        `MonsterState`; neutral for anything that is not a state.
    i32 ModeOf(i32 sequence) const;
    /// @brief Changes whenever the list does, so a host knows to rebind.
    u32 Generation() const {
        return generation_;
    }

    /// @brief The weapon classes some state binds a shipped clip for, in the
    ///        classic order. Most monsters have `hth` alone.
    std::span<const std::string> WeaponClasses() const {
        return classes_;
    }
    const std::string& WeaponClass() const {
        return weaponClass_;
    }
    /// @brief False, changing nothing, for a class none of its states binds.
    bool SetWeaponClass(std::string_view weaponClass);
    /// @brief The class to start in: one `Neutral` is bound for, `hth` first;
    ///        else `hth`, else the first offered.
    std::string DefaultWeaponClass() const;

    /// @brief The names of the clips sequence @p sequence may play, and which plays.
    std::vector<std::string> ClipNames(i32 sequence) const;
    /// @brief The timeline the clip @p sequence plays spawns its effects from:
    ///        its `combined.timelines` (D2rGamePathKey) and its name there,
    ///        lowered, as `path|name`; empty for none.
    std::string TimelineKey(i32 sequence) const;
    /// @brief The length of the clip @p sequence plays, in ms.
    i32 DurationMs(i32 sequence) const;
    /// @brief Every `combined.timelines` the state machine's clips read, once.
    std::vector<std::string> TimelinesPaths() const;
    i32 ClipChoice(i32 sequence) const;
    void SetClipChoice(i32 sequence, i32 choice);
    /// @brief The clips a host chose on @p other, where both play one state machine.
    void TakeChoices(const D2rAnimation& other);

    /// @brief What the layer and other-clip groups are called (host strings).
    void SetGroupLabels(std::string_view otherClips, std::string_view layers);

    /// @brief Held in place as D2R holds it (§6 Q3), or travelling with the
    ///        clips' root motion, a looping clip's carried over each loop.
    bool HoldsInPlace() const {
        return holdInPlace_;
    }
    void SetHoldInPlace(bool hold) {
        holdInPlace_ = hold;
    }

    // ---- sampling ----

    /// @brief The skeleton's locals for @p req's plays, one per bone. False
    ///        when the request names nothing this unit plays.
    bool Pose(const PoseRequest& req, std::vector<models::d2r::BoneTransform>& pose) const;

private:
    struct Set {
        std::string key; ///< D2rGamePathKey of its `combined.animations`.
        std::shared_ptr<const models::d2r::AnimationSet> clips;
    };

    D2rAnimation() = default;
    void Rebuild();
    /// The shipped clips @p state binds for the class, else for `hth`.
    std::vector<ClipId> ClipsOf(usize state, std::string_view weaponClass) const;
    std::string StateName(usize state) const;
    const Sequence* SequenceAt(i32 index) const;
    ClipId Chosen(i32 sequence) const;
    f32 Duration(ClipId id) const;
    const std::vector<i32>& BindingOf(ClipId id) const;
    /// Samples @p id into @p pose over what it holds, then applies root motion.
    void Sample(ClipId id, f32 seconds, bool looping, i32 elapsedMs,
                std::vector<models::d2r::BoneTransform>& pose) const;
    bool SamplePlay(i32 sequence, i32 timeMs, i32 elapsedMs, bool looping,
                    std::vector<models::d2r::BoneTransform>& pose) const;

    std::shared_ptr<const models::d2r::StateMachine> machine_;
    std::vector<Set> sets_;
    /// Per state machine clip: where it is, when shipped.
    std::vector<i32> clipSet_;
    std::vector<i32> clipIndex_;
    std::vector<std::string> boneNames_;
    std::vector<models::d2r::BoneTransform> rest_;
    /// Per state: whether a layer component names it.
    std::vector<u8> layerState_;
    /// Per state: which of its bound clips plays.
    std::vector<i32> clipChoice_;
    std::vector<std::string> classes_;
    std::string weaponClass_ = "hth";
    std::string otherLabel_ = "Other clips";
    std::string layerLabel_ = "Layers";
    std::vector<Sequence> sequences_;
    u32 generation_ = 0;
    bool holdInPlace_ = true;
    /// Per set, per clip: its track per bone, made on the clip's first play.
    mutable std::vector<std::vector<std::vector<i32>>> bindings_;
    mutable std::vector<std::vector<u8>> bound_;
};

} // namespace whiteout::flakes::io
