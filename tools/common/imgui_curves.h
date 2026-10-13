#pragma once

// ============================================================================
// A curve graph drawn and hit-tested with ImGui, in the manner of 3ds Max's
// Curve Editor — a sibling of imgui_timeline.h, and the same shape of thing:
// plain ImGui plus a draw list, nothing a host does not already link.
//
// Host-agnostic on purpose. Nothing here knows about WEM, clips or channels:
// it is handed curves as polylines in (time, value), dots and handles with
// their selection, shaded spans and rest lines, and hands back what the
// pointer did — a scrub, a click or a marquee with its modifiers, a move of
// dots by (Δms, Δvalue), a handle drag, an Add click — and applies zoom and pan
// to the view it is handed. The viewer samples its tracks into the polylines
// and turns the results into edits.
//
// Times are milliseconds and values are whatever the host's curves are in;
// what the pointer asks for comes back unrounded, so the host decides the
// snap. Unlike the timeline, several graphs can be drawn in one frame — a tool
// window and track windows — so the view and the gesture live in a state the
// host owns, one per graph.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <imgui.h>

#include <span>

namespace whiteout::flakes::tools {

// ---- The arithmetic, exposed so it can be tested without an ImGui context ----
namespace curves {

/// Times across `[x0, x1]` and values across `[y1, y0]` — value `v0` at the
/// bottom, `v1` at the top, as a graph reads.
struct View {
    f32 x0 = 0.0f;
    f32 x1 = 1.0f;
    f32 y0 = 0.0f; ///< Top.
    f32 y1 = 1.0f; ///< Bottom.
    f64 t0 = 0.0;
    f64 t1 = 1000.0;
    f64 v0 = -1.0;
    f64 v1 = 1.0;
};

f32 TimeToX(const View& view, f64 ms);
f64 XToTime(const View& view, f32 x);
f32 ValueToY(const View& view, f64 value);
f64 YToValue(const View& view, f32 y);

/// The value axis's step: 1, 2 or 5 times a power of ten, the smallest that
/// leaves at least @p minPx between labels.
f64 ValueStep(const View& view, f32 minPx);

/// Normalize (CURVE §4.8): the map of `[lo, hi]` onto `[-1, 1]`, a flat range
/// onto 0.
struct Normal {
    f64 scale = 1.0;
    f64 offset = 0.0;
};
Normal NormalOf(f64 lo, f64 hi);
f64 ToNormal(const Normal& normal, f64 value);
f64 FromNormal(const Normal& normal, f64 n);

/// Where a key's handle is drawn in time: a third of the way along the span of
/// @p spanMs it drives, after the key for the out handle and before it for the
/// in handle (CURVE §5.4).
f64 HandleMs(f64 keyMs, f64 spanMs, bool out);

/// Zoom about a point: the point stays where it is on the screen.
void ZoomTime(View& view, f64 pivotMs, f64 factor);
void ZoomValue(View& view, f64 pivotValue, f64 factor);
/// Pan by the pointer's travel in pixels.
void Pan(View& view, f32 dx, f32 dy);
/// Frame `[t0, t1] × [lo, hi]` with @p margin of the view's size around it; a
/// flat range is opened out so it does not fill the graph with one line.
void Fit(View& view, f64 t0, f64 t1, f64 lo, f64 hi, f32 margin);

/// The nearest of @p points to @p p within @p radius, or -1.
i32 Nearest(std::span<const ImVec2> points, ImVec2 p, f32 radius);
/// The distance from @p p to the polyline through @p line.
f32 DistanceToPolyline(std::span<const ImVec2> line, ImVec2 p);

} // namespace curves

// ---- The graph ----

/// One curve: one component of one track, sampled by the host.
struct CurveLine {
    /// (ms, value) pairs, ascending in time.
    std::span<const ImVec2> points;
    ImU32 color = IM_COL32_WHITE;
    /// Drawn faint, and its dots do not take the pointer: the track is refused.
    bool dimmed = false;
    /// Drawn solid only over `[solidFromMs, solidToMs]`, dotted elsewhere: the
    /// spans the keys do not bound (CURVE §4.3).
    f32 solidFromMs = 0.0f;
    f32 solidToMs = 0.0f;
    /// Drawn at its left end: which track and component it is, when several are
    /// shown (CURVE §4.2). Names that would land on each other are stacked, each
    /// on a plate, and one that finds no room is left to the hover.
    const char* label = nullptr;
};

struct CurveDot {
    f32 ms = 0.0f;
    f32 value = 0.0f;
    ImU32 color = IM_COL32_WHITE;
    bool selected = false;
    bool dimmed = false;
    /// The curve it lies on, an index into the lines, with its neighbours along
    /// that curve beside it in the list; -1 for a dot on none. A key crowded by
    /// its neighbours is drawn smaller, down to a point, so a densely keyed
    /// curve is a curve and not a string of beads. It is grabbed as before.
    i32 line = -1;
};

/// A key's tangent handle, drawn on a line from its key.
struct CurveHandle {
    f32 ms = 0.0f;
    f32 value = 0.0f;
    f32 keyMs = 0.0f;
    f32 keyValue = 0.0f;
    ImU32 color = IM_COL32_WHITE;
};

/// A shaded stretch of time: the full height (outside the animation), or a
/// band along the bottom (a hidden visibility, a colour strip).
struct CurveBand {
    f32 fromMs = 0.0f;
    f32 toMs = 0.0f;
    ImU32 color = IM_COL32(0, 0, 0, 64);
    bool bottom = false;
};

/// A track the animation does not key: its rest, as a dashed line (CURVE §4.7).
struct CurveRest {
    f32 value = 0.0f;
    ImU32 color = IM_COL32_WHITE;
    const char* label = nullptr;
};

/// An event (CURVE §4.11): a time with no value, so it has no place on the value
/// axis. Drawn as a diamond on its lane, a strip between the ruler and the
/// curves, with a faint line down through them.
struct CurveMark {
    f32 ms = 0.0f;
    u32 lane = 0;
    ImU32 color = IM_COL32_WHITE;
    bool selected = false;
    bool dimmed = false;
};

/// One lane of marks, named at its left end.
struct CurveLane {
    const char* label = nullptr;
};

struct CurveGraphInput {
    std::span<const CurveLine> lines;
    std::span<const CurveDot> dots;
    std::span<const CurveHandle> handles;
    std::span<const CurveBand> bands;
    std::span<const CurveRest> rests;
    std::span<const CurveMark> marks;
    std::span<const CurveLane> lanes;
    f32 playheadMs = 0.0f;
    u32 durationMs = 0;
    /// Presses on dots and handles select and move them; off, the graph only
    /// scrubs, zooms and pans (while playing, CURVE §5.9).
    bool editable = true;
    /// Clicks near a curve or a rest line are Add clicks (CURVE §5.5).
    bool addMode = false;
    /// Normalize hides the value labels (CURVE §4.8).
    bool valueLabels = true;
    /// Centred in the graph, dimmed: why nothing is drawn.
    const char* note = nullptr;
    f32 rulerHeight = 18.0f;
    f32 minLabelSpacing = 60.0f;
    f32 dotRadius = 4.0f;
    f32 laneHeight = 18.0f;
    /// The lanes share the graph's whole height, and no value axis is drawn:
    /// for a graph that holds marks alone, where a strip at its top would
    /// leave the rest of it taking no click.
    bool lanesFill = false;
};

/// The view and the gesture in flight, one per graph, owned by the host.
struct CurveGraphState {
    curves::View view;
    /// The view has been fitted once: after that it moves only when asked
    /// (CURVE §10), or a curve would slide under a dragged key.
    bool fitted = false;
    enum class Drag : u8 { None, Scrub, Marquee, Press, Move, Handle, Add, Pan };
    Drag drag = Drag::None;
    ImVec2 pressAt{0, 0};
    /// The pointer has left the press by more than a click's slack. A press that
    /// never does is a click, and a click moves nothing.
    bool pressTravelled = false;
    i32 pressDot = -1;
    i32 pressMark = -1;
    i32 pressHandle = -1;
    i32 pressLine = -1;
    bool pressCtrl = false;
    bool pressShift = false;
    f32 pressMs = 0.0f;
    f32 pressValue = 0.0f;
};

/// What the pointer did on the graph this frame. Times and values are in the
/// host's units, unrounded; modifiers are the ones held when the gesture began.
struct CurveGraphResult {
    bool hovered = false;
    /// Pressed this frame anywhere on the graph or its ruler.
    bool pressed = false;

    /// A press or drag on the ruler: where it asks the playhead to be.
    bool seek = false;
    f32 seekMs = 0.0f;

    /// Released without a drag: on a dot, or on an empty stretch.
    i32 clickedDot = -1;
    bool clickedEmpty = false;
    i32 doubleClickedDot = -1;
    bool rightClicked = false;
    i32 rightClickedDot = -1;
    bool ctrl = false;
    bool shift = false;

    /// Marks, as dots: a click, a right click, and a press that drags moves
    /// them (@ref moveMark), in time alone. @ref hoveredMark is under the
    /// pointer, for its name.
    i32 clickedMark = -1;
    i32 rightClickedMark = -1;
    i32 hoveredMark = -1;

    /// A drag across the graph that began on an empty stretch, or with Ctrl.
    /// It covers lanes @ref marqueeLane0 to @ref marqueeLane1, or none (-1).
    bool marquee = false;
    bool marqueeEnded = false;
    f32 marqueeMs0 = 0.0f;
    f32 marqueeMs1 = 0.0f;
    f32 marqueeValue0 = 0.0f;
    f32 marqueeValue1 = 0.0f;
    i32 marqueeLane0 = -1;
    i32 marqueeLane1 = -1;

    /// A drag that began on a dot without Ctrl (@ref moveDot): the selection
    /// moves by (@ref moveMs, @ref moveValue), the pointer's travel since the
    /// press; with Shift at the press, its copies do. @ref invertSnap is Ctrl
    /// held NOW.
    bool moveBegan = false;
    bool moving = false;
    bool moveEnded = false;
    i32 moveDot = -1;
    i32 moveMark = -1;
    bool copy = false;
    bool invertSnap = false;
    f32 moveMs = 0.0f;
    f32 moveValue = 0.0f;

    /// A drag of @ref handle to @ref handleValue; @ref broken is Shift at the
    /// press (CURVE §5.4).
    bool handleBegan = false;
    bool handleDragging = false;
    bool handleEnded = false;
    i32 handle = -1;
    f32 handleValue = 0.0f;
    bool broken = false;

    /// An Add click (CURVE §5.5): at (@ref addMs, @ref addValue) on curve
    /// @ref addLine, on rest line @ref addRest, or on lane @ref addLane. Held
    /// and dragged, it goes on as a move (@ref moving, @ref moveValue) of what
    /// it added.
    bool add = false;
    f32 addMs = 0.0f;
    f32 addValue = 0.0f;
    i32 addLine = -1;
    i32 addRest = -1;
    i32 addLane = -1;

    /// Esc during a drag: everything since the press goes back.
    bool cancelled = false;
    /// The line under the pointer, for its name.
    i32 hoveredLine = -1;
    i32 hoveredRest = -1;
};

/// The ruler and the graph under it, with the playhead through both.
CurveGraphResult CurveGraph(const char* id, const CurveGraphInput& in, CurveGraphState& state, ImVec2 size);

} // namespace whiteout::flakes::tools
