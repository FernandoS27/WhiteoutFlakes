#pragma once

// ============================================================================
// A timeline drawn and hit-tested with ImGui, in the manner of 3ds Max's time
// slider and track bar — a sibling of imgui_gizmo.h, and the same shape of
// thing: plain ImGui plus a draw list, nothing a host does not already link.
//
// Host-agnostic on purpose. Nothing here knows about WEM, clips or channels:
// it is handed a range, a playhead and a list of columns (a time, a mask of
// kinds, whether it is selected) and hands back what the pointer did. The
// viewer builds the columns from its document and turns the results into
// edits; a dope sheet or a curve editor is the same widget with more rows.
//
// Times are milliseconds: the viewer's documents hold whole ones, and a pixel
// is never finer than one. What the pointer asks for comes back unrounded, so
// the host decides the snap.
//
// One track bar and one time slider per frame: the gesture state is
// file-static, as the gizmo's is.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <imgui.h>

#include <span>
#include <vector>

namespace whiteout::flakes::tools {

// ---- The arithmetic, exposed so it can be tested without an ImGui context ----
namespace timeline {

/// The stretch of a clip a bar shows, in milliseconds: all of it when the two
/// are one time, which is what a bar starts as.
struct TimeView {
    f32 fromMs = 0.0f;
    f32 toMs = 0.0f;
    bool Whole() const {
        return toMs <= fromMs;
    }
    bool operator==(const TimeView&) const = default;
};

/// `[0, durationMs]`, or the stretch @ref view shows of it, across `[x0, x1]`
/// pixels. A zero duration spans one millisecond, so every function below stays
/// finite.
struct TimeAxis {
    f32 x0 = 0.0f;
    f32 x1 = 1.0f;
    u32 durationMs = 0;
    TimeView view{};
};

f32 MsToX(const TimeAxis& axis, f32 ms);
/// Clamped to `[0, durationMs]`, unrounded.
f32 XToMs(const TimeAxis& axis, f32 x);

/// @p view narrowed (@p factor under 1) or widened about @p pivotMs, which keeps
/// its place. The whole clip once it would show that much, and never less than
/// a twentieth of a second.
TimeView ZoomView(const TimeView& view, u32 durationMs, f32 pivotMs, f32 factor);
/// @p view moved on by @p byMs, stopping at either end of the clip. By nothing,
/// it is the view kept to a clip that got shorter.
TimeView PanView(const TimeView& view, u32 durationMs, f32 byMs);
/// @p view moved no further than brings @p ms inside it, a little in from the
/// edge; as it was when @p ms is inside already.
TimeView ShowInView(const TimeView& view, u32 durationMs, f32 ms);
/// The view that shows `[fromMs, toMs]` with a little room at either end.
TimeView FitView(f32 fromMs, f32 toMs, u32 durationMs);

/// The ruler's major step, in milliseconds: the smallest of 10 ms, 25, 50,
/// 100, 250, 500 ms, 1 s, 2, 5, 10, 15, 30 and 60 s that leaves at least
/// @p minLabelPx between labels.
u32 MajorStepMs(const TimeAxis& axis, f32 minLabelPx);
/// How many parts the minor ticks divide one major step into.
u32 MinorDivisions(u32 majorStepMs);

/// A ruler in frames at @p fps: the major step, the smallest of 1, 2, 5, 10,
/// 20, 50, ... frames that leaves at least @p minLabelPx between labels.
u32 MajorStepFrames(const TimeAxis& axis, u32 fps, f32 minLabelPx);
/// And its minor step: the smallest on the same ladder that divides
/// @p majorFrames and leaves at least @p minTickPx between ticks.
u32 MinorStepFrames(const TimeAxis& axis, u32 fps, u32 majorFrames, f32 minTickPx);

/// @p ms rounded to the nearest multiple of @p stepMs when @p snap, then to a
/// whole millisecond, and never below zero.
u32 SnapMs(f32 ms, f32 stepMs, bool snap);
/// One step of the playhead from @p ms by @p direction (+1 or -1): to the next
/// multiple of @p stepMs, or one millisecond without snap; clamped to the axis.
u32 StepMs(u32 ms, i32 direction, f32 stepMs, bool snap, u32 durationMs);

/// A move of the selection by @p rawOffsetMs: snapped so that the key grabbed
/// at @p anchorMs lands on a step, then clamped so that every moved key stays
/// inside `[0, durationMs]`, given the earliest and latest of them.
i32 MoveOffsetMs(f32 rawOffsetMs, f32 stepMs, bool snap, u32 earliestMs, u32 latestMs,
                 u32 durationMs, u32 anchorMs = 0);

/// How wide each column's key is drawn, in whole pixels: @p maxWidthPx, or
/// narrower where a neighbour is close, down to a one-pixel line — so a run
/// of close keys reads as many keys rather than one. @p columnMs ascending.
std::vector<u32> KeyWidths(const TimeAxis& axis, std::span<const u32> columnMs, u32 maxWidthPx);

/// The column nearest @p x within @p radiusPx, or -1. @p columnMs ascending.
i32 NearestColumn(const TimeAxis& axis, std::span<const u32> columnMs, f32 x, f32 radiusPx);

/// The columns whose times lie in `[fromMs, toMs]`, either order: first and
/// one past the last. @p columnMs ascending.
struct ColumnRange {
    usize first = 0;
    usize end = 0;
};
ColumnRange ColumnsInRange(std::span<const u32> columnMs, f32 fromMs, f32 toMs);

/// The keys band's lanes: one row for each kind in the mask @p lanes, top to
/// bottom in bit order, so a kind's keys are always found at the same height.
/// How many rows that is, never zero.
u32 LaneCount(u8 lanes);
/// The row @p kind takes among them, or -1 when it has none.
i32 LaneOf(u8 lanes, u32 kind);

/// Which end of the play range `[fromMs, toMs]` a press at @p x takes: 1 its
/// start, 2 its end, 0 neither. Each end's grip reaches @p radiusPx either
/// side of it, whatever the pointer was over before; where the two overlap,
/// the nearer end wins, and the end on a tie, so a range of no length can
/// still be pulled open.
u32 RangeGripAt(const TimeAxis& axis, u32 fromMs, u32 toMs, f32 x, f32 radiusPx);

} // namespace timeline

// ---- The time slider ----

struct TimeSliderResult {
    bool hovered = false;
    /// The pointer was pressed on it this frame: a host that is playing stops.
    bool pressed = false;
    /// The pointer is scrubbing: @ref ms is where it asks the playhead to be.
    bool seek = false;
    f32 ms = 0.0f;
    /// An end arrow was clicked: -1 back, +1 forward.
    i32 step = 0;
};

/// Max's time slider: a groove the width of @p size, filled as far as the
/// playhead has come, with a handle as wide as @p label standing at
/// @p playheadMs and an arrow at either end. The handle and the arrows light
/// under the pointer, eased with @p motion and at once without. It spans the
/// whole clip whatever the bar under it shows; @p view, when that is a part, is
/// marked along its lower edge.
TimeSliderResult TimeSlider(const char* id, u32 playheadMs, u32 durationMs, const char* label,
                            ImVec2 size, bool motion = true, timeline::TimeView view = {});

// ---- The track bar ----

/// One mark on the track bar: every key at one time.
struct TimelineColumn {
    u32 ms = 0;
    /// Which of the host's kinds are keyed here, a mask of up to three bits,
    /// drawn in `TrackBarStyle::kinds`, each in its own lane.
    u8 kinds = 0;
    bool selected = false;
    /// A move in flight will replace this column's keys: drawn with an outline.
    bool overwritten = false;
};

struct TrackBarStyle {
    ImU32 kinds[3] = {IM_COL32(230, 64, 56, 255), IM_COL32(76, 204, 76, 255),
                      IM_COL32(76, 128, 242, 255)};
    ImU32 selected = IM_COL32_WHITE;
    ImU32 overwrite = IM_COL32(255, 60, 60, 255);
    /// The ruler's height inside the bar; the keys take the rest.
    f32 rulerHeight = 16.0f;
    f32 minLabelSpacing = 60.0f;
    /// The ruler's unit: seconds at 0, frames at this rate otherwise.
    u32 fps = 0;
    /// Drawn centred where the keys go when there are none.
    const char* emptyText = nullptr;
    /// Drawn right-aligned in the keys band, dimmed: a line about what is not
    /// on the bar.
    const char* note = nullptr;
    /// Whether presses in the keys band select and move keys. Off, the band only
    /// reports hovers.
    bool editable = true;
    /// The kinds that get a lane in the keys band (`timeline::LaneOf`): the
    /// host's filter, so the lanes it hides leave their room to the rest.
    u8 lanes = 0b111;
    /// The step a press on the ruler is rounded to, zero for none: the time
    /// shown at the pointer is the one that press would seek to.
    f32 hoverStepMs = 0.0f;
    /// The host is playing: the playhead trails a wake.
    bool playing = false;
    /// Whether what the pointer is over lights by degrees. Off, at once, which
    /// is what a capture wants.
    bool motion = true;
    /// The play range, a band on the ruler with a grip at each end; the keys
    /// outside it are dimmed.
    bool ranged = false;
    u32 rangeFromMs = 0;
    u32 rangeToMs = 0;
    /// The stretch of the clip the bar shows (`TrackBarResult::view`).
    timeline::TimeView view;
};

/// What the pointer did on the track bar this frame. Times are unrounded
/// milliseconds; modifiers are the ones held when the gesture began, because
/// the moment Ctrl is pressed decides what the gesture is (§6.2).
struct TrackBarResult {
    bool hovered = false;
    i32 hoveredColumn = -1;
    /// Pressed this frame anywhere on the bar.
    bool pressed = false;

    /// A press or drag on the ruler: where it asks the playhead to be.
    bool seek = false;
    f32 seekMs = 0.0f;

    /// Released without a drag: on a column, or on an empty stretch.
    i32 clickedColumn = -1;
    bool clickedEmpty = false;
    i32 doubleClickedColumn = -1;
    /// A right press, on a column or not.
    bool rightClicked = false;
    i32 rightClickedColumn = -1;
    bool ctrl = false;
    bool shift = false;

    /// A drag across the keys band that began on an empty stretch, or with Ctrl.
    bool marquee = false;
    bool marqueeEnded = false;
    f32 marqueeFromMs = 0.0f;
    f32 marqueeToMs = 0.0f;

    /// A drag that began on a selected column without Ctrl: the selection
    /// moves (or, with Shift at the press, its copies do) by @ref moveMs, the
    /// pointer's travel since the press. @ref invertSnap is Ctrl held NOW.
    bool moveBegan = false;
    bool moving = false;
    bool moveEnded = false;
    bool copy = false;
    bool invertSnap = false;
    f32 moveMs = 0.0f;
    /// The column the move was grabbed by, on @ref moveBegan.
    i32 moveColumn = -1;

    /// The play range: a grip dragged, or a new range swept with Alt on the
    /// ruler. @ref rangeFromMs is never past @ref rangeToMs; @ref rangeEnded on
    /// the release. A double click on the band clears it.
    bool rangeChanged = false;
    bool rangeEnded = false;
    bool rangeCleared = false;
    f32 rangeFromMs = 0.0f;
    f32 rangeToMs = 0.0f;

    /// The stretch shown was asked to change, to @ref view: by the wheel, which
    /// zooms about the pointer and with Shift moves along; by a middle drag; or by
    /// another drag taken past either end.
    bool viewChanged = false;
    timeline::TimeView view;
};

/// The ruler and the columns under it, with the playhead through both. Over
/// the ruler the pointer carries the time a press there would seek to, and over
/// the keys the column it would take lights. A press on a range grip drags that
/// end, and Alt on the ruler sweeps a new range, instead of seeking.
TrackBarResult TrackBar(const char* id, u32 playheadMs, u32 durationMs,
                        std::span<const TimelineColumn> columns, const TrackBarStyle& style,
                        ImVec2 size);

/// Drop a track bar gesture in flight — the host's Esc, or the thing it was
/// moving going away.
void ResetTrackBar();
/// Whether a track bar drag (a scrub, a marquee or a move) is in flight.
bool TrackBarIsDragging();

// ---- The dope sheet (EDIT_MODE_ANIMATION_NEXT_PLAN.md T3) ----
//
// The track bar with a row a subject: the same ruler, the same gestures and the
// same gesture state, since only one of the two is on screen in a frame.

namespace timeline {

/// The row under @p y, of rows @p rowH high from @p top and shown from
/// @p firstRow, or -1 above them or past the last of @p rowCount.
i32 RowAt(f32 y, f32 top, f32 rowH, i32 firstRow, i32 rowCount);
/// The rows a marquee from @p y0 to @p y1 (either order) crosses, kept to the
/// rows that exist: @ref RowSpan::first past @ref RowSpan::last for none.
struct RowSpan {
    i32 first = 0;
    i32 last = -1;
    bool operator==(const RowSpan&) const = default;
};
RowSpan RowsCrossed(f32 y0, f32 y1, f32 top, f32 rowH, i32 firstRow, i32 rowCount);
/// The factor that takes @p grabbedMs to @p toMs about @p pivotMs: what a
/// scale grip's drag asks. 1 when the two ends are one time; never below 0.
f32 ScaleFactor(f32 pivotMs, f32 grabbedMs, f32 toMs);

} // namespace timeline

struct KeyRowsStyle {
    /// The ruler, the colours, the range, `editable` and `motion` as the track
    /// bar reads them; `lanes` and `note` are not read.
    TrackBarStyle bar;
    f32 rowHeight = 18.0f;
    /// The row drawn at the top.
    i32 firstRow = 0;
    /// The selection's first and last key: a grip at each on the ruler scales
    /// its times about the other. None when the two are one time.
    bool scalable = false;
    u32 selectionFromMs = 0;
    u32 selectionToMs = 0;
};

/// What the pointer did on the dope sheet. @ref bar reads as the track bar's,
/// its columns counted within the row the gesture began on.
struct KeyRowsResult {
    TrackBarResult bar;
    i32 hoveredRow = -1;
    /// The row of `bar.clickedColumn`, `doubleClickedColumn`,
    /// `rightClickedColumn` and `moveColumn`, as each is set.
    i32 clickedRow = -1;
    i32 doubleClickedRow = -1;
    i32 rightClickedRow = -1;
    i32 moveRow = -1;
    /// The rows a marquee crosses, with `bar.marquee`.
    timeline::RowSpan marqueeRows;
    /// A scale grip in hand: the selection's times by @ref scaleFactor about
    /// @ref scalePivotMs.
    bool scaleBegan = false;
    bool scaling = false;
    bool scaleEnded = false;
    f32 scaleFactor = 1.0f;
    u32 scalePivotMs = 0;
    /// The wheel over the rows: how many to scroll, down positive. With Ctrl,
    /// and over the ruler, it zooms instead (`bar.view`).
    i32 scrollRows = 0;
};

/// The ruler, then a row of key columns for each of @p rows, from
/// `style.firstRow` down as many as fit. A key is a diamond; the gestures are
/// the track bar's, a marquee taking rows as well as time.
KeyRowsResult KeyRows(const char* id, u32 playheadMs, u32 durationMs,
                      std::span<const std::span<const TimelineColumn>> rows, const KeyRowsStyle& style, ImVec2 size);

} // namespace whiteout::flakes::tools
