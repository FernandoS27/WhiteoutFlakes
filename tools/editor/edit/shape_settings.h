#pragma once

// What the Mesh workspace's shaping tools are set to (edit/shape_tools.h):
// `ElementTools::shape`, which the caddy and the panel write.

#include "whiteout/flakes/types.h"

namespace whiteout::flakes::edit {

/// How Relax evens a surface out.
enum class RelaxKind : u8 {
    Smooth,       ///< Every point toward the middle of its neighbours: flatter, and smaller.
    KeepVolume,   ///< The same, given back what it shrank (Taubin's two steps).
    AlongSurface, ///< The spacing alone: a point never leaves the surface.
    Count,
};

/// Which way Conform takes a point to the surface it is laid on.
enum class ConformWay : u8 { Nearest, Normals, X, Y, Z, Count };

/// Which side of a sheet Solidify's thickness goes.
enum class SolidifySide : u8 { Inward, Both, Outward, Count };

/// The most passes Relax and Set Flow run.
inline constexpr u32 kMostShapePasses = 50;

/// Each tool's `…Last` is the amount it was last applied at, and opens at: how
/// far the points go, in percent, but for Solidify's thickness, 0 until one is
/// set. A `…Step` is one pass's share of the way.
struct ShapeTools {
    RelaxKind relaxKind = RelaxKind::Smooth;
    u32 relaxPasses = 3;
    f32 relaxStep = 0.5f;
    bool relaxHoldBorders = true;
    f32 relaxLast = 50.0f;

    u32 flowPasses = 1;
    f32 flowStep = 1.0f;
    bool flowHoldBorders = true;
    f32 flowLast = 100.0f;

    u32 conformTarget = ~0u; ///< The mesh laid on.
    ConformWay conformWay = ConformWay::Nearest;
    f32 conformOffset = 0.0f; ///< Off that surface, along its normal.
    f32 conformLast = 100.0f;

    SolidifySide solidifySide = SolidifySide::Inward;
    bool solidifyEven = true; ///< As thick at a corner as on the flat.
    f32 solidifyLast = 0.0f;

    bool straightenEven = false; ///< The points spaced evenly along the line too.
    f32 straightenLast = 100.0f;

    f32 spaceLast = 100.0f;

    f32 circleRotation = 0.0f; ///< Degrees.
    f32 circleStrength = 100.0f;
    bool circleFlatten = true;
    bool circleEven = true; ///< Equal steps round it, or each point its own angle.
};

} // namespace whiteout::flakes::edit
