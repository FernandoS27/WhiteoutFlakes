#pragma once

// ============================================================================
// A Diablo IV Verlet chain (`VerletChain_*`): the point masses a rope hangs its
// knots on, and those a physics particle (`eType` 2 and 3) rides, stepped by
// the same function under a `.phy`. The binary's order of operations, against
// tests/data/d4/system_golden.json.
// ============================================================================

#include "renderer/particle/d4/d4_path.h"

#include <span>

namespace whiteout::flakes::renderer::particle::d4 {

/// The `.phy` fields a chain reads; the comments are their offsets.
struct ChainPhysics {
    /// +8: 2 never sleeps, 4 gravity, 8 drag against the wind, 0x100 and 0x200
    /// the clamps, 0x4000 random acceleration, 0x40000 buoyancy
    u32 flags = 0;
    i32 maxIterations = 0;                                             // +12
    f32 friction = 0.0f, rollingResistance = 0.0f, restitution = 0.0f; // +16, +20, +24
    f32 dragCoeff = 0.0f, airBuoyancy = 0.0f;                          // +40, +44
    f32 accelerationMax = 0.0f, speedMax = 0.0f;                       // +48, +52
    f32 gravityMultiplier = 0.0f;                                      // +56
    DrawRange randomAccel;                                             // +60
};

struct PointMass {
    f32 invMass = 0.0f; ///< under 1e-6 it is pinned
    Vector3f pos{0, 0, 0}, prev{0, 0, 0}, vel{0, 0, 0};
    bool touching = false; ///< it met the ground in the last step
};

/// Two masses held @p rest apart.
struct ChainConstraint {
    i32 a = 0, b = 0;
    f32 rest = 0.0f;
};

/// What a chain moves through.
struct ChainWorld {
    Vector3f wind{0, 0, 0}; ///< the world's times the chain's wind factor
    /// The world's collision. The viewer's is its ground, the plane z = 0: a
    /// surface, as the game's triangles are, so a mass under it falls on.
    bool collides = false;
    f32 radius = 0.0f; ///< the sphere a mass collides as
    MwcRng* rng = nullptr; ///< the game's global stream: the random acceleration
};

/// `VerletChain_Step` (0x140DBA490). False when the chain, moving no more,
/// falls asleep; nothing in the game wakes one, so the caller steps it no more.
bool ChainStep(std::span<PointMass> masses, std::span<const ChainConstraint> constraints, const ChainPhysics& physics,
               const ChainWorld& world, f32 dt);

} // namespace whiteout::flakes::renderer::particle::d4
