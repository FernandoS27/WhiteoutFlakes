#pragma once

// ============================================================================
// One emitter's runtime state, read out for a host that draws over it
// (EDIT_MODE_EFFECTS_DESIGN.md §6.2, engine step E3): its particles, the quads
// the build makes of them for a camera, a ribbon's edges, a PopcornFX effect's
// live counts, and the bounds. Read, never re-simulated: a lens that disagreed
// with the runtime would look exactly like the bug it was meant to find.
// ============================================================================

#include "types.h"
#include "whiteout/flakes/types.h"

#include <string>
#include <vector>

namespace whiteout::flakes::renderer {

/// `ModelParticle` is a `PREM`: an Emitter2 whose particles are child models,
/// with ids of its own.
enum class EffectKind : u8 { Particle, Ribbon, Corn, ModelParticle };

/// What a caller asks for, so a lens pays only for what it draws.
enum InspectWhat : u32 {
    kInspectParticles = 1u << 0,
    kInspectQuads = 1u << 1,
    kInspectEdges = 1u << 2,
    kInspectBounds = 1u << 3,
    /// A PopcornFX effect's layers: names, renderers, textures, counts.
    kInspectLayers = 1u << 4,
    /// A StarCraft II system's closed-form flights (`paths`).
    kInspectPaths = 1u << 5,
    /// A StarCraft II system's last contacts (`impacts`).
    kInspectImpacts = 1u << 6,
    kInspectAll = 0xFFFFFFFFu,
};

/// The lanes a CORN node sends its effect (`Game.*`), as the bits of
/// `EffectInspect::cornReads`.
enum CornLane : u32 {
    kCornLaneLifespan = 1u << 0,
    kCornLaneRate = 1u << 1,
    kCornLaneSpeed = 1u << 2,
    kCornLaneColour = 1u << 3,
};

struct EffectInspect {
    struct Particle {
        /// Where the build draws it: a model-space emitter's already moved
        /// into the world.
        Vector3f position{0, 0, 0};
        Vector3f velocity{0, 0, 0};
        f32 age = 0.0f;
        /// The flipbook cells its head and tail show now.
        i32 headCell = 0;
        i32 tailCell = 0;
        /// A StarCraft II particle's: its whole life in seconds, the half
        /// extent and colour the shader gives it now, its angle, and where it
        /// was born. `velocity` is its stored one, the birth velocity on the
        /// closed form.
        f32 lifetime = 0.0f;
        f32 size = 0.0f;
        Vector4f colour{1, 1, 1, 1};
        f32 rotation = 0.0f;
        Vector3f spawnOrigin{0, 0, 0};
        /// The same particle across reads while it lives: its store slot over
        /// its birth's bits. StarCraft II's only.
        u64 key = 0;
        /// A StarCraft II model particle's: the placement its child takes, and
        /// what it was posed from in the runtime's units (the element's
        /// position, orientation and random spin axis).
        Matrix44f instance = Matrix44f::identity();
        Vector3f element{0, 0, 0};
        Vector3f orientVec{0, 0, 0};
        Vector3f spinAxis{0, 0, 0};
        /// A StarCraft II particle's acceleration from the fields where it
        /// stands, in its stored space and the runtime's units, as `velocity`.
        Vector3f force{0, 0, 0};
    };
    /// A contact a StarCraft II particle bounced off, newest first: where, the
    /// surface's normal, how long ago on the emitter's clock, and whether it
    /// asked the collision child for particles.
    struct Impact {
        Vector3f position{0, 0, 0};
        Vector3f normal{0, 0, 1};
        f32 age = 0.0f;
        bool spawned = false;
    };
    struct Edge {
        Vector3f top{0, 0, 0};
        Vector3f bottom{0, 0, 0};
        f32 age = 0.0f;
        /// Laid by the tick rather than by the rate.
        bool byTick = false;
    };

    /// One PopcornFX layer as the live instance runs it.
    struct CornLayer {
        std::string name;
        /// A bit per renderer class it draws with (billboard, ribbon, mesh, light).
        u32 renderers = 0;
        std::vector<std::string> textures;
        i32 alive = 0;
        u64 spawned = 0;
        /// Where its particles were last drawn, in world units; with
        /// `kInspectParticles`.
        std::vector<Vector3f> points;
    };

    /// One node of a StarCraft II trail as its build makes it, oldest first,
    /// before the cross-section (`RibbonEmitter::Sc2Nodes`).
    struct RibbonNode {
        Vector3f position{0, 0, 0};
        Vector3f tangent{1, 0, 0};
        Vector3f up{0, 0, 1};
        /// The half width the strip draws.
        f32 halfWidth = 0.0f;
        f32 twist = 0.0f;
        /// Along the trail, 0 at the head and 1 at its end.
        f32 age = 0.0f;
        /// Its birth on the emitter's own clock.
        f32 birthU = 0.0f;
        Vector4f colour{1, 1, 1, 1};
    };

    std::vector<Particle> particles;
    std::vector<Impact> impacts;
    /// Renderer units per StarCraft II unit: a world-space system's stored
    /// positions and velocities (`spawnOrigin`, `velocity`) times this are the
    /// render's; a local one's go through `emitterWorld`.
    f32 hostScale = 1.0f;
    /// A StarCraft II system on the closed form: each particle's flight in
    /// `particles`' order, `pathSamples` points a particle from birth to
    /// death, at the build's own step. Empty for any other.
    std::vector<Vector3f> paths;
    usize pathSamples = 0;
    std::vector<RibbonNode> ribbonNodes;
    std::vector<CornLayer> layers;
    /// The `Game.*` lanes the effect's layer programs bind (`CornLane` bits): a
    /// lane none binds changes nothing it does.
    u32 cornReads = 0;
    /// The particle lifespan the emitter runs, in seconds.
    f32 lifespan = 0.0f;
    /// The clock a StarCraft II emitter's waves read now: a system's variation
    /// time, a spline ribbon's age, a trail's newest node's birth.
    f32 waveClock = 0.0f;
    /// Six vertices a quad, as the build makes them for the caller's camera.
    std::vector<Vertex> quads;
    std::vector<Edge> edges;
    /// The life a ribbon edge actually has (the dialect's floor applied).
    f32 trailLife = 0.0f;
    /// The matrix the emitter last received: a particle system's placement, a
    /// ribbon's transform; and a StarCraft II spline ribbon's end bone.
    Matrix44f emitterWorld = Matrix44f::identity();
    Matrix44f splineEndWorld = Matrix44f::identity();
    /// A StarCraft II spline ribbon's four control points as BUILD lays them.
    Vector3f splineControl[4] = {{0, 0, 0}, {0, 0, 0}, {0, 0, 0}, {0, 0, 0}};
    bool hasSplineControl = false;
    /// The live particles: a particle emitter's, or a PopcornFX effect's
    /// across its instances. What a PopcornFX effect's live instance has
    /// spawned, over its layers; and a token naming that instance, equal
    /// across two reads while it is the same one (0: none).
    i32 alive = 0;
    u64 spawned = 0;
    u64 instance = 0;
    /// Every particle position, edge or PopcornFX particle the runtime holds;
    /// a PopcornFX effect's covers its live instance only.
    bool hasBounds = false;
    Vector3f boundsMin{0, 0, 0};
    Vector3f boundsMax{0, 0, 0};
};

} // namespace whiteout::flakes::renderer
