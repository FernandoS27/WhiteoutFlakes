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

    std::vector<Particle> particles;
    std::vector<CornLayer> layers;
    /// The `Game.*` lanes the effect's layer programs bind (`CornLane` bits): a
    /// lane none binds changes nothing it does.
    u32 cornReads = 0;
    /// The particle lifespan the emitter runs, in seconds.
    f32 lifespan = 0.0f;
    /// Six vertices a quad, as the build makes them for the caller's camera.
    std::vector<Vertex> quads;
    std::vector<Edge> edges;
    /// The life a ribbon edge actually has (the dialect's floor applied).
    f32 trailLife = 0.0f;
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
