#pragma once

// ============================================================================
// OwAnimation — the clips an Overwatch model plays.
//
// Clips have no names, and which plays when is in blend trees that are not read
// yet: a model's list is every clip in the sets of the entities that draw it,
// called by its GUID's index and its length.
//
// A clip that leaves out part of the body, or whose tracks are offsets, is no
// pose by itself. Both play over the rest clip, as D2rAnimation plays a layer
// over `Neutral`.
//
// A clip's effect may have what the model carries play clips of its own
// (ow_assembly.h). A piece's own OwAnimation has those and nothing else.
// ============================================================================

#include "io/ow/ow_catalog.h"
#include "io/ow/ow_skins.h"
#include "whiteout/flakes/types.h"

#include <whiteout/models/ow/animation.h>
#include <whiteout/models/ow/guid.h>
#include <whiteout/models/ow/skeleton.h>

#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace whiteout::flakes {
struct ClipRef;
struct SequenceInfo;
} // namespace whiteout::flakes

namespace whiteout::flakes::io {

class OwAssetCache;

class OwAnimation {
public:
    using Guid = models::ow::Guid;

    enum class Group : u8 {
        FullBody,
        Partial,
        Additive,
    };
    /// A clip's file. Its keys are read when it first plays: a hero has
    /// hundreds of clips.
    struct File {
        Guid guid = 0;
        std::vector<u8> bytes;
        u32 sets = 1; ///< How many of the model's sets have it.
        bool menus = false; ///< The set a hero has in the menus has it.
        /// What its effect has the model's children play.
        std::vector<models::ow::ChildCommand> commands;
    };
    struct Sequence {
        Guid guid = 0;
        Group group = Group::FullBody;
        models::ow::ClipInfo info;
        std::vector<u8> bytes;
        u32 sets = 1;
        bool menus = false;
        std::vector<models::ow::ChildCommand> commands;
    };
    /// What the model does when nothing is asked of it.
    enum class Idle : u8 {
        Clip, ///< The clip that looks like its idle.
        Bind, ///< Nothing: it is at rest.
    };

    /// @brief The clips of @p uses for a model with @p skeleton, as they are in the
    ///        skin that is @p worn; null for none.
    /// @param menuSet The blend tree set of a hero in the menus; 0 for no hero.
    static std::shared_ptr<OwAnimation> Load(std::span<const OwCatalog::Use> uses,
                                             const models::ow::Skeleton& skeleton,
                                             OwAssetCache& cache, const OwWorn& worn = {},
                                             Guid menuSet = 0);
    /// @brief Those of @p files that can be read, by group and then GUID.
    OwAnimation(std::vector<File> files, const models::ow::Skeleton& skeleton,
                Idle idle = Idle::Clip);

    std::span<const Sequence> Sequences() const {
        return sequences_;
    }
    std::vector<SequenceInfo> SequenceTable() const;
    /// @brief The idle: PickRest's answer; -1 for none.
    i32 Rest() const {
        return rest_;
    }
    /// @brief What the partial and additive clips are called (host strings).
    void SetGroupLabels(std::string_view partial, std::string_view additive);

    /// @brief One local per bone for @p plays, the newest first. False, with the
    ///        pose at rest, when they name nothing this plays.
    bool Pose(std::span<const ClipRef> plays, std::vector<models::ow::BoneTransform>& pose) const;

    /// @brief The clips this has @p child play.
    std::vector<Guid> ClipsFor(Guid child) const;
    /// @brief What @p child, whose clips are @p its, does while this does
    ///        @p play: a play of kAtRest when nothing says.
    ClipRef PlayOf(Guid child, const OwAnimation& its, const ClipRef& play) const;
    /// A sequence no list has: the bind pose, as something to blend with.
    static constexpr i32 kAtRest = -2;

private:
    struct Playing {
        i32 sequence = -1;
        models::ow::Clip clip;
        std::vector<i32> bones; ///< Per track; -1 for a bone the model lacks.
    };

    /// The idle. No file says which clip that is. The menus have few clips of a hero:
    /// how it hangs in the air, a still pose, and the idle, which is the longest. In
    /// a match it stands by layers over a pose, and what it carries lies where that
    /// layering is to bring it. Without menus, an idle is in most of the sets, and
    /// moves less than any other clip that ends where it starts, though it does move.
    i32 PickRest() const;
    Playing Read(i32 sequence) const;
    const Playing& Clip(i32 sequence) const;
    bool SamplePlay(i32 sequence, i32 timeMs, std::vector<models::ow::BoneTransform>& pose) const;

    std::vector<models::ow::BoneTransform> bind_;
    std::unordered_map<u32, i32> boneById_;
    std::vector<Sequence> sequences_;
    std::string partialLabel_ = "Partial";
    std::string additiveLabel_ = "Additive";
    i32 rest_ = -1;
    /// The clips played last, the newest at the end: a blend holds several.
    mutable std::vector<std::unique_ptr<Playing>> playing_;
};

} // namespace whiteout::flakes::io
