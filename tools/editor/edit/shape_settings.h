#pragma once

// What the Mesh workspace's shaping tools are set to (edit/shape_tools.h):
// `ElementTools::shape`, which the caddy and the panel write.

#include "whiteout/flakes/types.h"
#include "whiteout/vector_types.h"

#include <vector>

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

/// What Circularize's circles are round: the way each loop faces by itself, an
/// axis of the model, the way to the eye when that was chosen, or a way given.
enum class CircleAxis : u8 { Fit, X, Y, Z, View, Placed, Count };

/// The radius Circularize opens at: through the middle of its points, or by the
/// nearest or the farthest of them.
enum class CircleFit : u8 { Average, Inside, Outside, Count };

/// What a circle's axis goes on going through while the cylinder is turned by
/// hand, where a fit along each new way would let it slide off.
struct HeldCircle {
    u32 point = 0;            ///< The circle is the one with this point
    Vector3f mean{0, 0, 0};   ///< and its points' mean here.
    Vector3f through{0, 0, 0};
};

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
    CircleFit circleFit = CircleFit::Average;
    bool circleOneAxis = false;   ///< All of them round one line, or each its own.
    bool circleOneRadius = false; ///< All of them one size, or each its own.
    // Where the cylinder is: the selection's own, so a fresh one starts without.
    CircleAxis circleAxis = CircleAxis::Fit;
    Vector3f circleWay{0, 0, 0};  ///< View's and Placed's.
    Vector3f circleMove{0, 0, 0}; ///< Its centre, off the one that fits.
    std::vector<HeldCircle> circleHeld; ///< None and each fits anew.
    Vector3f circleRead{0, 0, 0};       ///< With them, the way the circles were found along, 0 each its own,
    Vector3f circleStand{0, 0, 0};      ///< and where its gizmo stands, before the move.
    /// How many the open one makes: one alone has nothing to share.
    u32 circleCount = 0;
};

} // namespace whiteout::flakes::edit
