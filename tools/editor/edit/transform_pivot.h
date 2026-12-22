#pragma once

// ============================================================================
// What a transform of the Mesh workspace's elements turns about, and what a
// move of them snaps to (EDIT_MODE_MODELLING_DESIGN.md §5.10).
//
// Device-free.
// ============================================================================

#include "edit/element_pick.h"
#include "whiteout/flakes/types.h"
#include "whiteout/vector_types.h"

namespace whiteout::flakes::edit {

struct ElementScope;
struct SelectionFrame;
enum class MeshLevel : u8;

/// The point Rotate and Scale work about, and where the gizmo stands.
enum class PivotMode : u8 {
    Selection,    ///< The mean of the selected points.
    Bounds,       ///< The middle of the box round them.
    EachPart,     ///< Every connected part of the selection about its own centre.
    LastSelected, ///< The element clicked last.
    Origin,       ///< The model's.
    Placed,       ///< `TransformPivot::placed`.
    Count,
};

/// `EditSession::State<TransformPivot>()`.
struct TransformPivot {
    PivotMode mode = PivotMode::Selection;
    Vector3f placed{0, 0, 0};
    bool set = false;     ///< `placed` is somewhere the user put it.
    bool picking = false; ///< The next click in the view places it.
};

/// `EditSession::State<ElementSnap>()`: a moved selection's point nearest the
/// pointer lands on what the pointer is over.
struct ElementSnap {
    bool on = false;
    SnapFeature to = SnapFeature::Vertex;
    /// On release, what landed on another point is welded to it: a vertex's alone.
    bool weld = false;

    bool Welds() const {
        return on && weld && to == SnapFeature::Vertex;
    }
};
inline constexpr u32 kSnapFeatures = 5;

/// Where @p pivot puts the gizmo for the selection @p frame stands on. The
/// frame's own centre where the mode has nothing to stand on.
Vector3f PivotPoint(const ElementScope& scope, MeshLevel level, const SelectionFrame& frame,
                    const TransformPivot& pivot);

/// The next one, for a key, back to the first after the last.
PivotMode NextPivot(PivotMode mode);
SnapFeature NextSnap(SnapFeature feature);

/// The catalog keys of each one's name; its tooltip's is the same with ".tip".
const char* PivotKey(PivotMode mode);
const char* PivotTipKey(PivotMode mode);
const char* SnapKey(SnapFeature feature);
const char* SnapTipKey(SnapFeature feature);

} // namespace whiteout::flakes::edit
