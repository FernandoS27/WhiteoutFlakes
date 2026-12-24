#pragma once

// ============================================================================
// Bars on a time line, drawn and hit-tested with ImGui, in the manner of the
// StarCraft II Cutscene Editor's animation layers: one row a bar, a ruler over
// them and the playhead through all of them. A sibling of imgui_timeline.h and
// imgui_curves.h, and host-agnostic the same way.
//
// It is handed rows of bars in milliseconds — each with its cycles, whether it
// holds after the first, its blend in and out, badges for reversed and
// mirrored, and a strength to draw inside it — and hands back what the pointer
// did: a scrub, a click, a right click, a move of a bar, a drag of either end
// (Shift at the press asks for a rescale rather than a repeat), a drag of a
// blend handle, and a bar dragged onto another row that takes it. The times it
// hands back are the bar's new ends, magnetised to every other bar's ends, the
// playhead and the output's two ends unless Ctrl is held (a guide line shows
// the edge it caught), and otherwise unrounded: the host decides what they
// mean. The view zooms on the wheel about the pointer, pans on Shift+wheel or
// a middle drag.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <imgui.h>

#include <span>
#include <vector>

namespace whiteout::flakes::tools {

// ---- The arithmetic, exposed so it can be tested without an ImGui context ----
namespace clipbars {

/// Times `[t0, t1]` across `[x0, x1]` pixels.
struct View {
    f32 x0 = 0.0f;
    f32 x1 = 1.0f;
    f64 t0 = 0.0;
    f64 t1 = 1000.0;
};

f32 MsToX(const View& view, f64 ms);
f64 XToMs(const View& view, f32 x);
/// About @p pivotMs, which stays where it is on the screen; the span stays
/// between 20 ms and ten minutes.
void Zoom(View& view, f64 pivotMs, f64 factor);
/// By the pointer's travel in pixels.
void Pan(View& view, f32 dx);
/// `[t0, t1]` with @p margin of its span either side, at least 100 ms wide.
void Fit(View& view, f64 t0, f64 t1, f32 margin);
/// The ruler's labelled step, in milliseconds: the smallest of 1, 2, 5 times a
/// power of ten (and 25, 250) that leaves at least @p minLabelPx between labels.
f64 MajorStepMs(const View& view, f32 minLabelPx);
/// @p ms moved onto the nearest of @p edges within @p radiusPx, and how far
/// (in pixels) it was; @p ms itself and a negative distance when none is near.
struct Snap {
    f64 ms = 0.0;
    f32 px = -1.0f;
};
Snap Magnet(const View& view, f64 ms, std::span<const f64> edges, f32 radiusPx);
/// The cycle ends of a bar `[startMs, endMs]` that are in sight; none when they
/// stand closer than 3 pixels. A long bar repeats a million times past the view.
std::vector<f64> CycleEnds(const View& view, f64 startMs, f64 endMs, f64 cycleMs);

} // namespace clipbars

/// One row's bar.
struct ClipBar {
    const char* label = nullptr;
    f64 startMs = 0.0;
    f64 endMs = 0.0;
    /// One cycle's length: a tick at each cycle's end inside the bar; 0 none.
    f64 cycleMs = 0.0;
    /// Past the first cycle it holds its last frame: drawn hatched.
    bool hold = false;
    bool reversed = false;
    bool mirrored = false;
    f64 blendInMs = 0.0;
    f64 blendOutMs = 0.0;
    /// (ms, 0..1): how strongly the row lays, drawn inside the bar.
    std::span<const ImVec2> strength;
    ImU32 color = IM_COL32(120, 110, 200, 255);
    bool selected = false;
    bool dimmed = false;
    /// What the pointer may do to it: move it, drag its start, drag its end,
    /// drag its blend handles.
    bool movable = true;
    bool startEdge = true;
    bool endEdge = true;
    bool blends = true;
    /// With @ref blends, whether its start has a handle too, or its end alone.
    bool blendsIn = true;
    /// It may be dragged onto another row that may, and change places.
    bool reorderable = false;
    /// The row it is drawn on; -1 is its own index, one bar a row. Bars that
    /// share a row do not overlap.
    i32 row = -1;
    /// Shown, not held: drawn dashed and never dragged, though a click still
    /// reports it (a default the host derives, not a thing it stores).
    bool derived = false;
    /// A moment rather than a span: a glyph at its start.
    bool marker = false;
};

struct ClipBarsInput {
    std::span<const ClipBar> rows;
    f32 playheadMs = 0.0f;
    /// The output: shaded before 0 and past this.
    u32 lengthMs = 0;
    f32 rulerHeight = 18.0f;
    f32 rowHeight = 22.0f;
    f32 minLabelSpacing = 60.0f;
    /// Presses on bars move them; off, the strip only scrubs, zooms and pans.
    bool editable = true;
    /// Centred, dimmed: why nothing is drawn.
    const char* note = nullptr;
    /// Rows drawn; -1 is one a bar.
    i32 rowCount = -1;
    /// The view never runs before 0, framed, zoomed or panned: a clip's own
    /// timeline, which has no time before its start.
    bool fromZero = false;
};

/// The part of a bar under the pointer, and what a drag of it edits.
enum class BarPart : u8 { None, Body, Start, End, BlendIn, BlendOut };

/// The view and the gesture in flight, owned by the host.
struct ClipBarsState {
    clipbars::View view;
    /// The view has been framed once; after that it moves only when asked, or
    /// a bar would slide under the pointer that drags it.
    bool fitted = false;
    enum class Drag : u8 { None, Scrub, Press, Bar, Pan };
    Drag drag = Drag::None;
    i32 row = -1;
    BarPart part = BarPart::None;
    ImVec2 pressAt{0, 0};
    bool shift = false;
    ClipBar pressed;
    /// The edge the drag's magnet caught, drawn as a guide.
    bool snapped = false;
    f64 snapMs = 0.0;
};

/// What the pointer did this frame. Times are unrounded milliseconds.
struct ClipBarsResult {
    bool hovered = false;
    /// A press or drag on the ruler or an empty stretch: where it asks the
    /// playhead to be.
    bool seek = false;
    f32 seekMs = 0.0f;

    /// Released without a drag on a bar, or double-clicked; right-clicked, on
    /// a bar or (@ref rightClickedMs) anywhere. Bars are by their index in the
    /// input, rows (@ref rightClickedRow, @ref hoveredLane) by the row drawn.
    i32 clicked = -1;
    i32 doubleClicked = -1;
    i32 rightClicked = -1;
    bool rightClickedEmpty = false;
    f32 rightClickedMs = 0.0f;
    i32 rightClickedRow = -1;
    /// A click on an empty stretch of a row, and which row.
    i32 clickedRow = -1;

    /// A drag of @ref part of row @ref row, and the bar as it now stands.
    /// @ref rescale is Shift at the press.
    BarPart part = BarPart::None;
    i32 row = -1;
    bool began = false;
    bool moving = false;
    bool ended = false;
    /// Esc during a drag: everything since the press goes back.
    bool cancelled = false;
    bool rescale = false;
    f64 startMs = 0.0;
    f64 endMs = 0.0;
    f64 blendInMs = 0.0;
    f64 blendOutMs = 0.0;
    /// A move over another row that takes the bar: where it would go.
    i32 targetRow = -1;

    /// Under the pointer, for a tooltip: the bar, and the row.
    i32 hoveredRow = -1;
    BarPart hoveredPart = BarPart::None;
    i32 hoveredLane = -1;
};

/// The ruler and the rows under it, with the playhead through all of them.
ClipBarsResult ClipBars(const char* id, const ClipBarsInput& in, ClipBarsState& state, ImVec2 size);

} // namespace whiteout::flakes::tools
