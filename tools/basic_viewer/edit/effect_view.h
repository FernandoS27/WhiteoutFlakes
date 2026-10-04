#pragma once

// ============================================================================
// The Effects workspace's ways of looking (EDIT_MODE_EFFECTS_DESIGN.md §8):
// what the stage shows and how, none of it the document's. Per session like
// every view option, and kept in the ini's `[Edit]` section (edit_defaults).
// ============================================================================

#include "edit/effect_stage_doc.h"
#include "whiteout/flakes/types.h"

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
    kLensAll = (1u << 8) - 1u,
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
    /// The Gizmo group's active tool (§5.1): for a `PRE2`, Area, Spread, Flight;
    /// 3 is Aim, every kind's.
    u32 tool = 0;
    /// Camera ▸ Follow the emitter.
    bool follow = false;
    /// The paths' popover (§3.4): radius and period, 0 for the kind's default.
    f32 radius = 0.0f;
    f32 period = 0.0f;
    bool fullTurn = false;
    /// Turn to travel; unset means the kind's default (on for a ribbon).
    u8 turn = 2;
};

} // namespace whiteout::flakes::edit
