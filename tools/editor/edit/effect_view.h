#pragma once

// ============================================================================
// The Effects workspace's ways of looking (EDIT_MODE_EFFECTS_DESIGN.md §8):
// what the stage shows and how, none of it the document's. Per session like
// every view option, and kept in the ini's `[Edit]` section (edit_defaults).
// ============================================================================

#include "edit/effect_stage_doc.h"
#include "whiteout/flakes/types.h"

#include <vector>

namespace whiteout::flakes::edit {

/// Stage ▸ Backdrop (§3.7). Auto follows the effect's blend.
enum class EffectBackdrop : u8 { Auto, Dark, Grey, Checker, Scene, Count };

/// Viewport menu ▸ Stage ▸ Lenses (§6), as bits.
enum EffectLens : u32 {
    kLensRoute = 1u << 0,
    kLensPaths = 1u << 1,
    kLensAge = 1u << 2,
    kLensQuads = 1u << 3,
    kLensCells = 1u << 4,
    kLensBounds = 1u << 5,
    kLensEdges = 1u << 6,
    kLensPoints = 1u << 7,
    // A StarCraft II system's (X7, D§14): where each was born, its velocity,
    // its contacts, the order the build draws it in, and its family's.
    kLensBirths = 1u << 8,
    kLensVelocity = 1u << 9,
    kLensCollisions = 1u << 10,
    kLensDrawOrder = 1u << 11,
    kLensChildren = 1u << 12,
    // Each particle's push from the fields (X9, D§14).
    kLensForces = 1u << 13,
    kLensAll = (1u << 14) - 1u,
};

/// The Speed ▾ choices (¼×, ½×, 1×, 2×), by index.
inline constexpr f32 kEffectSpeeds[] = {0.25f, 0.5f, 1.0f, 2.0f};

struct EffectViewOptions {
    /// Under Still and the paths, unless a ribbon wants one of its own
    /// (§3.4): Still for particles and PopcornFX, As in the model for a ribbon.
    EffectMotion motion = EffectMotion::Still;
    /// Whether Motion is the user's pick rather than the kind's default.
    bool motionSet = false;
    EffectShow show = EffectShow::Selected;
    EffectEmit emit = EffectEmit::Animated;
    u32 speed = 2;
    /// Into `kEffectTickRates`.
    u32 tick = 1;
    bool warm = true;
    EffectBackdrop backdrop = EffectBackdrop::Auto;
    bool grid = true;
    u32 lenses = 0;
    /// Gizmo shapes ▸ All: the inactive tools' shapes drawn faintly.
    bool allShapes = false;
    /// A StarCraft II trail's flight lines and sweep (X8b, D§12.5).
    bool flightLines = false;
    bool sweep = false;
    /// The Gizmo group's active tool (§5.1): for a `PRE2`, Area, Spread, Flight;
    /// 3 is Aim, every kind's.
    u32 tool = 0;
    /// The paths' popover (§3.4): radius and period, 0 for the kind's default.
    f32 radius = 0.0f;
    f32 period = 0.0f;
    bool fullTurn = false;
    /// Turn to travel; unset means the kind's default (on for a ribbon).
    u8 turn = 2;
    /// StarCraft II's world on the stage (X9, D§2.3, §11.3): the model's
    /// fields that share a channel; the map's gravity scale; a wind (its
    /// heading in degrees about Z, its strength) and a blast, stage-only; the
    /// graphics quality, the LOD tables' column (4 the viewer's, 0 the lowest).
    bool withForces = true;
    f32 gravityScale = 1.0f;
    bool wind = false;
    f32 windHeading = 0.0f;
    f32 windStrength = 2.0f;
    bool blast = false;
    f32 blastStrength = 20.0f;
    u32 quality = 4;
    /// A spline shape's picked points, on `splineNode` (X2, D§3.4); and
    /// whether a move carries the other end of a joint and mirrors a smooth
    /// tangent, where the curve has them.
    u32 splineNode = ~0u;
    std::vector<u32> splinePoints;
    bool splineJoined = true;
    bool splineSmooth = true;
    /// A mesh emitter's Shape (X3, D§3.5): its sources seen by Weight (0) or
    /// Density (1); whether Pick sections or Paint has the pointer; Paint's
    /// brush, its radius in pixels, its strength, its mode (`WeightPaint`)
    /// and Set's red.
    u8 meshView = 0;
    bool meshPick = false;
    bool meshPaint = false;
    f32 brushRadius = 32.0f;
    f32 brushStrength = 0.5f;
    u8 brushMode = 0;
    f32 brushValue = 0.0f;
};

} // namespace whiteout::flakes::edit
