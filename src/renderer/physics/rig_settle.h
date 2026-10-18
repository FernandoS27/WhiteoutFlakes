#pragma once
// ============================================================================
// Bringing a fallen rig to rest.
//
// The clients step their rigs the way their content was tuned for, and remove
// a corpse long before it matters whether it ever stops. A viewer shows it
// indefinitely, so the SC2 and D3 stages add two things on top of their
// clients' step: pairs the seed pose already overlaps stop colliding, and a
// rig that has been wholly dynamic for a while is damped until sleep takes it.
// ============================================================================

#include "whiteout/flakes/types.h"

#include "snowball/scene.h"
#include "snowball/shape.h"

#include <algorithm>
#include <cstddef>
#include <span>
#include <utility>
#include <vector>

namespace whiteout::flakes::renderer::physics {

/// @brief Stop every pair of @p bodies the current pose overlaps from colliding, through a
///        no-collide joint. Pairs a joint already connects are left alone, and so are pairs
///        where neither body can ever move. Returns how many pairs it separated.
///
/// Two bodies that overlap without sharing a joint -- an upper arm inside the chest, a cape
/// inside the back -- are held there by the joints between them, so their contact never
/// resolves: it pushes, the chain pulls back, and the rig never settles. The clients' contacts
/// are soft enough to hide it; Snowball's rigid ones are not.
int ExcludeSeedOverlaps(::snowball::Scene& scene, const ::snowball::ShapeStore& shapes,
                        std::span<const ::snowball::BodyId> bodies,
                        std::span<const u8> movable);

/// @brief Stop @p a and @p b colliding, through a no-collide joint, when the current pose
///        overlaps them and no joint connects them. Returns whether it did.
///
/// The one pair of `ExcludeSeedOverlaps`, for a host that decides a pair when both first move
/// rather than at build: a moving body and a following one keep colliding, so a cape that
/// starts inside the back is pushed out of it.
bool ExcludeIfOverlapping(::snowball::Scene& scene, const ::snowball::ShapeStore& shapes,
                          ::snowball::BodyId a, ::snowball::BodyId b);

/// @brief `ExcludeSeedOverlaps` for a fracture's rig (EDIT_MODE_FRACTURE_DESIGN.md §9.4): a pair
///        stops colliding only when their cores overlap, margins left out.
///
/// A fracture's pieces always touch: their hulls are inset by the margin, so neighbours sit two
/// margins apart and keep colliding. A hollow piece whose hull still reaches into a neighbour
/// passes through it rather than both bursting apart at the drop.
int ExcludeCoreOverlaps(::snowball::Scene& scene, const ::snowball::ShapeStore& shapes,
                        std::span<const ::snowball::BodyId> bodies,
                        std::span<const u8> movable);

/// The one pair of `ExcludeCoreOverlaps`, as `ExcludeIfOverlapping` is of its set.
bool ExcludeIfCoresOverlap(::snowball::Scene& scene, const ::snowball::ShapeStore& shapes,
                           ::snowball::BodyId a, ::snowball::BodyId b);

/// The most a jointed body may outweigh its partner, in mass and in rotational inertia. Content
/// ships far past it -- a 0.4 g placeholder root between 100 kg limbs -- and a sequential-impulse
/// solver cannot hold a pair like that together.
inline constexpr f32 kMaxJointMassRatio = 10.0f;

/// @brief Raise the lighter body of each of @p pairs to within @ref kMaxJointMassRatio of the
///        other, in mass through its fixtures' density and in inertia through its inertia
///        scale, before the bodies are created.
///
/// Only ever raised, so a lift can push a lighter neighbour past the bound in turn; a chain
/// settles within one pass per body. @p pairs index @p bodies and @p fixtures, and should
/// name only bodies that can move.
void LiftLightBodies(const ::snowball::ShapeStore& shapes, std::span<::snowball::BodyDef> bodies,
                     std::span<std::vector<::snowball::FixtureDef>> fixtures,
                     std::span<const std::pair<std::size_t, std::size_t>> pairs);

/// @brief Damping that ramps in once a joint-connected group has been all dynamic for a while.
///
/// A group with an animated anchor never qualifies, so a live model's cape keeps its swing;
/// a ragdoll keeps its authored damping for the fall and is then damped until it sleeps.
class SettleRamp {
public:
    /// @p pairs are joints, as indices into the host's body list of @p count.
    void Build(std::size_t count, std::span<const std::pair<std::size_t, std::size_t>> pairs);

    /// Before each step: advance each group's clock, then damp the awake bodies of every group
    /// that has been all dynamic for longer than the delay.
    void Apply(::snowball::Scene& scene, std::span<const ::snowball::BodyId> bodies,
               std::span<const u8> dynamic, f32 h);

    /// Every group's clock back to zero, as when built.
    void Reset() {
        std::fill(time_.begin(), time_.end(), 0.0f);
    }

private:
    std::vector<std::size_t> group_;
    std::vector<f32> time_;
    std::vector<u8> free_;
};

} // namespace whiteout::flakes::renderer::physics
