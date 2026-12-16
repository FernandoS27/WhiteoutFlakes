#pragma once

// ============================================================================
// What a Diablo IV actor on screen plays (D4_SUPPORT_PLAN.md P4): the variant
// (permutation) of the playing clip, root motion held in place or let travel,
// and the animation each entry of the clip list plays; and the messages whose
// effects Look ▸ Effects plays by hand (P7.7).
//
// Addressed through the focus actor, as Diablo II Resurrected's parts are.
// Abstract so a build without Diablo IV has no implementation to link:
// MakeD4Actor returns null there.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace whiteout::flakes::renderer {
class RenderService;
}

namespace whiteout::flakes {

class DocumentManager;
class PlaybackController;

class D4Actor {
public:
    virtual ~D4Actor() = default;

    struct AnimationRow {
        i32 variants = 0; ///< The playing clip's permutations: a choice only with two or more.
        i32 variant = 0;
        bool travels = false; ///< Moved by its root motion rather than held in place.
    };
    /// Nothing unless the focus actor is a Diablo IV actor with something to play.
    virtual std::optional<AnimationRow> Animation() const = 0;
    /// The playing clip plays its permutation @p variant.
    virtual void SetVariant(i32 variant) = 0;
    virtual void SetTravels(bool travels) = 0;
    /// The animation the focus actor's sequence @p sequence plays; empty
    /// when it is not a Diablo IV actor.
    virtual std::string ClipName(i32 sequence) const = 0;
    /// The keys of the focus actor's messages that start effects, creation's
    /// aside (it plays at load); empty when it is not a Diablo IV actor.
    virtual std::vector<i32> MessageKeys() const = 0;
    /// The focus actor plays what message @p key starts.
    virtual void PlayMessage(i32 key) = 0;

    /// Whether the focus actor has a death ragdoll: a gameplay event drops it,
    /// so the host supplies the switch, as D3Wardrobe's.
    virtual bool HasRagdoll() const = 0;
    virtual bool Ragdoll() const = 0;
    virtual void SetRagdoll(bool on) = 0;
};

/// Null without Diablo IV support.
std::unique_ptr<D4Actor> MakeD4Actor(renderer::RenderService& service, DocumentManager& documents,
                                     PlaybackController& playback);

} // namespace whiteout::flakes
