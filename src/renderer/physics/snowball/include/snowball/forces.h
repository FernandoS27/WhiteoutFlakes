//===----------------------------------------------------------------------===//
// snowball/forces.h -- explosions and wind over the per-fixture force factors.
//
// **Snowball's own convenience, not a recovered law.** Modern Domino stores six coefficients
// per fixture (`ForceFactors`) and applies none of them; the games' hosts own the force law, and
// WoW 12.1 has none for rigid bodies at all. These helpers give the coefficients a simple,
// documented meaning so a Snowball host does not have to write one:
//
//   * **Explosion**: every fixture whose fat proxy meets the blast sphere's box, whatever its
//     filter, on a dynamic awake body, takes an impulse at its bounds' centre, pointing away
//     from the blast and falling off linearly to zero at `radius`, scaled by `explosion`; plus
//     an upward kick scaled by `explosionLift` ("up" is against gravity, +y in a weightless
//     world).
//   * **Wind**: a force per fixture, `wind * windVelocity + drag * (windVelocity - v)`, where v
//     is the body's velocity at the fixture's centre, with its upward component scaled by
//     `lift` (the `.phys` default of 1 leaves it alone). Apply it once per step, before `Step`.
//
// Both go through the scene's gated primitives, so like `dmBody_ApplyForceAtPoint` they skip
// sleeping and disabled bodies and wake nothing.
//===----------------------------------------------------------------------===//
#pragma once

#include "snowball/common_types.h"
#include "snowball/vec.h"

namespace snowball {

class Scene;

/// @brief One blast. `strength` is the impulse at the centre before the fixture's factor.
void ApplyExplosion(Scene& scene, const Vec4& centre, f32 radius, f32 strength);

/// @brief One step's wind forces, accumulated for the next `Step`.
void ApplyWind(Scene& scene, const Vec4& windVelocity);

}  // namespace snowball
