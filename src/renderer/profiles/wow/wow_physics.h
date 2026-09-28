#pragma once

// ============================================================================
// `.phys` rigid-body simulation — the WoW half of Domino's glue contract.
//
// A `.phys` file (or an M2's inline PFDC chunk) is a small ragdoll: one rigid
// body per bone, a run of collision shapes per body, and joints chaining them.
// In practice WoW authors it for **cloth and tassels** — cloaks, tabards,
// beards, chains — not for corpses. `PhysicsBodyType::Dynamic` bodies are the
// swinging segments; there is exactly one kinematic body, which is the anchor
// the animation drives.
//
// The engine underneath is Snowball, our re-implementation of Blizzard's
// modern Domino (../Domino). What the client does *with* it — the drive, the
// grouping, the writeback and the defs — follows retail 12.1
// (`PHYS_FORMAT.md` §4, the step in §4.6 and where we differ in §4.7);
// `../Domino/DOMINO_GLUE.md` §2-§5 has the 6.0.1 glue it replaced.
//
// This stage is compiled only under WDX_ENABLE_PHYSICS.
// ============================================================================

#include "whiteout/flakes/pose_stage.h"

#include <memory>
#include <vector>

namespace whiteout {
namespace m2 {
struct Model;
struct PolytopeShape;
struct CapsuleShape;
}
} // namespace whiteout

namespace whiteout::flakes::renderer::profiles::wow {

/// @brief Build the `.phys` stage for @p model, or nullptr if it has none.
///
/// Returns nullptr rather than an inert stage when the model carries no
/// physics, no dynamic bodies, or nothing 12.1 would build: a file past version
/// 6, a PFID the model's SuppressPhysicsFile flag disowns, or a vegetation
/// phantom (PHYT 2). An empty stage still costs a virtual call and a claim scan
/// every frame, per actor.
///
/// One `snowball::Scene` per actor, holding the model and the ground. 12.1 puts
/// every model in one shared world (a PHYT 4 model in a world of its own) and
/// filters by category: a model's own fixtures always collide through their
/// positive group, and the categories let them meet the world collider and
/// other ragdolls. The viewer has no other ragdolls to meet, so per-actor
/// scenes with a ground slab are what that reduces to.
std::unique_ptr<animation::IPoseStage> CreateWowPhysicsStage(const ::whiteout::m2::Model& model);

/// @brief Palette -> rigid-body frame -> palette, with no simulation in between.
///
/// The stage's two boundary conversions have to be exact inverses, and nothing
/// observable about a finished frame can tell you whether they are: transposing
/// one of them hands every body its own **conjugate** rotation, which is stable,
/// physically plausible, and wrong only in orientation. The rig still hangs,
/// settles and collides; the mesh twists.
///
/// Exposed because it cannot be checked through `Run`. Snowball's joint position
/// pass applies a *full* geometric correction, so even a one-millisecond step
/// moves a seeded rig by more than the error being looked for, and the signal is
/// buried under the settle. Returns @p palette unchanged when the conversions
/// agree.
Matrix44f RoundTripBoneFrame(const Matrix44f& palette, const Vector3f& pivot);

/// @brief A `PLYT` hull's undirected edges, as index pairs into its vertices.
///
/// Twins sit at adjacent indices (`twinOffset` is only ever +1 or -1, in equal
/// numbers), so taking the ones that step *forward* walks every edge exactly
/// once. Out-of-range and degenerate pairs are dropped rather than clamped: a
/// hull whose tables disagree should come out sparse, not folded.
///
/// Exposed for the overlay and for testing. The corpus's `.phys` files carry no
/// box shapes at all and 182 polytopes across 19 of 40 models, so this is the
/// hull path that actually renders — and the one that cannot be reached through
/// `M2ModelAdapter` in a test, every polytope-bearing corpus model being one
/// whose `.skin` profiles are not beside it.
std::vector<::whiteout::u16> WowPolytopeEdges(const ::whiteout::m2::PolytopeShape& hull);

/// @brief A `CAPS` capsule's density as the client simulates it.
///
/// Exporters before version 5 measured the end caps as a sphere without its pi;
/// the loader rescales by `(4/3 r^3 + V) / (4pi/3 r^3 + V)`, `V` the cylinder's
/// volume, so the body keeps the mass it was authored with (`PHYS_FORMAT.md`
/// §4.2). Exposed for testing: a body's mass cannot be seen through `Run`.
::whiteout::f32 WowCapsuleDensity(::whiteout::f32 density,
                                  const ::whiteout::m2::CapsuleShape& capsule,
                                  ::whiteout::u16 version);

} // namespace whiteout::flakes::renderer::profiles::wow
