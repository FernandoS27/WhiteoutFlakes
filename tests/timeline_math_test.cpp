// ============================================================================
// A5 — the timeline's arithmetic (EDIT_MODE_ANIMATIONS_DESIGN.md §6, §14).
//
// The track bar is drawn by tools/common/imgui_timeline, which keeps every
// sum it does in pure functions so they can be held here without a window:
// time to pixel and back, the ruler's steps, snapping, a move's offset, the
// marquee and the nearest column. Then the parts the viewer adds on top: the
// columns built from channels and the filter, and a key selection that is
// held by time, so an insert leaves it alone and an undo prunes it.
//
// Device-free: no ImGui context is made; the arithmetic never asks for one.
// ============================================================================

#include "edit/anim_edits.h"
#include "edit/anim_trail.h"
#include "edit/dope_rows.h"
#include "edit/edit_session.h"
#include "edit/timeline_range.h"
#include "edit/timeline_state.h"
#include "imgui_timeline.h"

#include <whiteout/models/mdx/structures.h>
#include <whiteout/models/wem/converters.h>
#include <whiteout/models/wem/reflect_bytes.h>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <iterator>
#include <span>
#include <string>
#include <vector>

using namespace whiteout;
using namespace whiteout::flakes;
namespace wem = ::whiteout::models::wem;
namespace tl = whiteout::flakes::tools::timeline;

namespace {

template <class T>
mdx::Track<T> MakeTrack(mdx::InterpolationType interp, std::vector<u32> times, std::vector<T> keys) {
    mdx::Track<T> track;
    track.isUsed = true;
    track.interpolationType = interp;
    track.keyCount = times.size();
    track.timestamps = std::move(times);
    track.keys_data = std::move(keys);
    return track;
}

/// Stand [0,1000] and Walk [2000,3000]. "arm" keys its translation at 2000,
/// 2250 and 3000 and its rotation at 2250 and 2600; "leg" keys its scale at
/// 2400. Stand carries bracket copies of Walk's first keys, which are not its
/// own to show.
wem::Document Document(bool withEvent = false) {
    mdx::Model model;
    model.version = 800;
    model.modelName = "a5";
    for (const auto& [name, start] : {std::pair{"Stand", 0u}, std::pair{"Walk", 2000u}}) {
        mdx::Sequence sequence;
        sequence.name = name;
        sequence.intervalStart = start;
        sequence.intervalEnd = start + 1000;
        model.sequences.push_back(sequence);
    }
    mdx::Texture texture;
    texture.fileName = "textures/body.blp";
    model.textures.push_back(texture);
    mdx::Material material;
    mdx::Layer layer;
    layer.filterMode = mdx::Layer::FilterMode::None;
    layer.textureId = 0;
    layer.textureAnimationId = 0xFFFFFFFF;
    material.layers.push_back(layer);
    model.materials.push_back(material);
    mdx::Geoset geoset;
    geoset.lodName = "body";
    geoset.vertexPositions = {Vector3f{0, 0, 0}, Vector3f{1, 0, 0}, Vector3f{1, 1, 0}};
    geoset.vertexNormals = {Vector3f{0, 0, 1}, Vector3f{0, 0, 1}, Vector3f{0, 0, 1}};
    geoset.textureCoordinateSets.push_back({Vector2f{0, 0}, Vector2f{1, 0}, Vector2f{1, 1}});
    geoset.faces = {0, 1, 2};
    geoset.materialId = 0;
    model.geosets.push_back(geoset);

    mdx::Bone arm;
    arm.node.name = "arm";
    arm.node.objectId = 0;
    arm.node.parentId = mdx::Node::NO_PARENT;
    arm.node.translationTracks = MakeTrack<Vector3f>(mdx::InterpolationType::Linear, {2000, 2250, 3000},
                                                     {Vector3f{0, 0, 0}, Vector3f{1, 0, 0}, Vector3f{0, 2, 0}});
    arm.node.rotationTracks =
        MakeTrack<Quaternion>(mdx::InterpolationType::Linear, {2250, 2600},
                              {Quaternion{0, 0, 0, 1}, Quaternion::from_axis_angle(Vector3f{0, 0, 1}, 0.5f)});
    model.bones.push_back(arm);
    mdx::Bone leg;
    leg.node.name = "leg";
    leg.node.objectId = 1;
    leg.node.parentId = 0;
    leg.node.scalingTracks =
        MakeTrack<Vector3f>(mdx::InterpolationType::Linear, {2400}, {Vector3f{2, 2, 2}});
    model.bones.push_back(leg);
    model.pivotPoints = {Vector3f{0, 0, 0}, Vector3f{0, 0, 5}};
    if (withEvent) {
        // "step" fires at 300 and 700 of Walk, and keys nothing.
        mdx::EventObject step;
        step.node.name = "SNDxFOOT";
        step.node.objectId = 2;
        step.node.parentId = mdx::Node::NO_PARENT;
        step.eventTrackTimes = {2300, 2700};
        model.eventObjects.push_back(step);
        model.pivotPoints.push_back(Vector3f{0, 0, 0});
    }

    wem::MdxConverter converter;
    wem::Result<wem::Document> result = converter.fromMdx(model);
    REQUIRE(result.ok());
    return std::move(*result.value);
}

u32 ClipNamed(const wem::Document& document, const std::string& name) {
    for (u32 c = 0; c < document.clips.size(); ++c)
        if (document.clips[c].name == name)
            return c;
    return wem::kInvalidIndex;
}

u32 NodeNamed(const wem::Document& document, const std::string& name) {
    const wem::NodeTree& tree = document.models[0].nodes;
    for (u32 n = 0; n < tree.size(); ++n)
        if (tree.nodes[n].name == name)
            return n;
    return wem::kInvalidNode;
}

std::vector<u32> MsOf(const std::vector<edit::TrackColumn>& columns) {
    std::vector<u32> ms;
    for (const edit::TrackColumn& column : columns)
        ms.push_back(column.ms);
    return ms;
}

} // namespace

// ---------------------------------------------------------------------------
// The widget's arithmetic
// ---------------------------------------------------------------------------

TEST_CASE("a time goes to a pixel and back", "[anim][a5]") {
    for (const u32 duration : {100u, 1000u, 2667u, 60000u}) {
        const tl::TimeAxis axis{40.0f, 840.0f, duration};
        CHECK(tl::MsToX(axis, 0.0f) == 40.0f);
        CHECK(std::abs(tl::MsToX(axis, static_cast<f32>(duration)) - 840.0f) < 1e-3f);
        for (u32 ms = 0; ms <= duration; ms += std::max(1u, duration / 37)) {
            INFO(duration << " ms long, at " << ms);
            CHECK(std::abs(tl::XToMs(axis, tl::MsToX(axis, static_cast<f32>(ms))) - static_cast<f32>(ms)) <
                  1e-3f * static_cast<f32>(duration));
        }
        // Off either end, the axis's own ends.
        CHECK(tl::XToMs(axis, 0.0f) == 0.0f);
        CHECK(tl::XToMs(axis, 5000.0f) == static_cast<f32>(duration));
    }
    // A zero duration spans one millisecond and stays finite.
    const tl::TimeAxis empty{0.0f, 100.0f, 0};
    CHECK(std::isfinite(tl::MsToX(empty, 0.0f)));
    CHECK(tl::XToMs(empty, 50.0f) == 0.0f);
}

TEST_CASE("a bar shows a stretch of its clip", "[anim][zoom]") {
    constexpr u32 kClip = 10000;
    // The whole of it to begin with, whatever the clip.
    CHECK(tl::TimeView{}.Whole());
    const tl::TimeAxis whole{100.0f, 1100.0f, kClip};
    // Zoomed in about a time, that time keeps its pixel.
    tl::TimeView view = tl::ZoomView({}, kClip, 3000.0f, 0.5f);
    CHECK_FALSE(view.Whole());
    CHECK(std::abs((view.toMs - view.fromMs) - 5000.0f) < 0.01f);
    const tl::TimeAxis half{100.0f, 1100.0f, kClip, view};
    CHECK(std::abs(tl::MsToX(half, 3000.0f) - tl::MsToX(whole, 3000.0f)) < 0.01f);
    CHECK(std::abs(tl::XToMs(half, tl::MsToX(half, 4321.0f)) - 4321.0f) < 0.05f);
    // The clip's own ends still bound a time read past the bar.
    CHECK(tl::XToMs(half, -9000.0f) == 0.0f);
    CHECK(tl::XToMs(half, 90000.0f) == static_cast<f32>(kClip));
    // And back out: the whole clip again, not a stretch as long.
    CHECK(tl::ZoomView(view, kClip, 3000.0f, 2.0f).Whole());
    // Never past an end, and never narrower than a twentieth of a second.
    view = tl::ZoomView({}, kClip, static_cast<f32>(kClip), 0.1f);
    CHECK(view.toMs == static_cast<f32>(kClip));
    for (i32 i = 0; i < 100; ++i)
        view = tl::ZoomView(view, kClip, 9990.0f, 0.7f);
    CHECK(std::abs((view.toMs - view.fromMs) - 50.0f) < 0.01f);
    CHECK(tl::ZoomView({}, 0, 0.0f, 0.5f).Whole());
    CHECK(tl::ZoomView({}, 30, 10.0f, 0.5f).Whole());

    // Moved along, it stops at either end with its length.
    view = {2000.0f, 4000.0f};
    CHECK(tl::PanView(view, kClip, 500.0f) == tl::TimeView{2500.0f, 4500.0f});
    CHECK(tl::PanView(view, kClip, -9000.0f) == tl::TimeView{0.0f, 2000.0f});
    CHECK(tl::PanView(view, kClip, 90000.0f) == tl::TimeView{8000.0f, 10000.0f});
    CHECK(tl::PanView({}, kClip, 500.0f).Whole());
    // A clip an edit made shorter: what fits of it, or all.
    CHECK(tl::PanView(view, 3000, 0.0f) == tl::TimeView{1000.0f, 3000.0f});
    CHECK(tl::PanView(view, 1500, 0.0f).Whole());

    // Brought to a time only when that is outside.
    CHECK(tl::ShowInView(view, kClip, 2000.0f) == view);
    CHECK(tl::ShowInView({}, kClip, 2000.0f).Whole());
    const tl::TimeView later = tl::ShowInView(view, kClip, 6000.0f);
    CHECK(later.toMs > 6000.0f);
    CHECK(later.toMs < 6200.0f);
    CHECK(tl::ShowInView(view, kClip, 0.0f) == tl::TimeView{0.0f, 2000.0f});

    // Fitted to two times, both are inside with room.
    view = tl::FitView(4000.0f, 5000.0f, kClip);
    CHECK(view.fromMs < 4000.0f);
    CHECK(view.toMs > 5000.0f);
    CHECK(view == tl::FitView(5000.0f, 4000.0f, kClip));
    CHECK(tl::FitView(0.0f, static_cast<f32>(kClip), kClip).Whole());
    // The ruler's steps are the stretch's, not the clip's.
    CHECK(tl::MajorStepMs({100.0f, 1100.0f, kClip, {4000.0f, 4500.0f}}, 60.0f) == 50);
}

TEST_CASE("the ruler labels a tenth of a second to a minute without crowding", "[anim][a5]") {
    const u32 steps[] = {10, 25, 50, 100, 250, 500, 1000, 2000, 5000, 10000, 15000, 30000, 60000};
    for (const u32 duration : {100u, 300u, 1000u, 2667u, 20000u, 60000u}) {
        for (const f32 width : {300.0f, 800.0f, 1900.0f}) {
            INFO(duration << " ms over " << width << " px");
            const tl::TimeAxis axis{0.0f, width, duration};
            const u32 major = tl::MajorStepMs(axis, 60.0f);
            const f32 spacing = width * static_cast<f32>(major) / static_cast<f32>(duration);
            CHECK(std::find(std::begin(steps), std::end(steps), major) != std::end(steps));
            // Wide enough, or already the widest step there is.
            CHECK((spacing >= 60.0f || major == 60000u));
            // And the smallest that is: one step down would crowd the labels.
            const auto it = std::find(std::begin(steps), std::end(steps), major);
            if (it != std::begin(steps))
                CHECK(width * static_cast<f32>(*(it - 1)) / static_cast<f32>(duration) < 60.0f);
            // The minor ticks divide the step evenly.
            CHECK(major % tl::MinorDivisions(major) == 0u);
        }
    }
}

TEST_CASE("a time is snapped then made a whole millisecond and never below zero", "[anim][a5]") {
    CHECK(tl::SnapMs(1234.4f, 10.0f, true) == 1230u);
    CHECK(tl::SnapMs(1235.0f, 10.0f, true) == 1240u);
    CHECK(tl::SnapMs(1234.4f, 10.0f, false) == 1234u);
    CHECK(tl::SnapMs(1234.6f, 10.0f, false) == 1235u);
    CHECK(tl::SnapMs(-40.0f, 10.0f, true) == 0u);
    // 1/30 s: each step lands on the nearest millisecond, as a 30 fps export writes.
    CHECK(tl::SnapMs(34.0f, 1000.0f / 30.0f, true) == 33u);
    CHECK(tl::SnapMs(66.0f, 1000.0f / 30.0f, true) == 67u);
    CHECK(tl::SnapMs(99.0f, 1000.0f / 30.0f, true) == 100u);
    // A step goes to the next multiple, or one millisecond without snap, and stays on the axis.
    CHECK(tl::StepMs(1234, 1, 10.0f, true, 2000) == 1240u);
    CHECK(tl::StepMs(1234, -1, 10.0f, true, 2000) == 1230u);
    CHECK(tl::StepMs(1234, 1, 10.0f, false, 2000) == 1235u);
    CHECK(tl::StepMs(1995, 1, 10.0f, true, 2000) == 2000u);
    CHECK(tl::StepMs(2000, 1, 10.0f, true, 2000) == 2000u);
    CHECK(tl::StepMs(0, -1, 10.0f, true, 2000) == 0u);
}

TEST_CASE("a move's offset is snapped and whole and keeps every key in the animation", "[anim][a5]") {
    // Keys at 200 and 700 of 1000.
    CHECK(tl::MoveOffsetMs(123.4f, 10.0f, true, 200, 700, 1000) == 120);
    CHECK(tl::MoveOffsetMs(123.4f, 10.0f, false, 200, 700, 1000) == 123);
    CHECK(tl::MoveOffsetMs(-87.6f, 10.0f, false, 200, 700, 1000) == -88);
    // Clamped: the latest cannot pass the end, nor the earliest the start.
    CHECK(tl::MoveOffsetMs(900.0f, 10.0f, true, 200, 700, 1000) == 300);
    CHECK(tl::MoveOffsetMs(-900.0f, 10.0f, true, 200, 700, 1000) == -200);
    // With the grabbed key's time, that key lands on a step rather than moving
    // by one: a key at 20 pulled 45 ms at 30 fps lands on frame 2, at 67.
    CHECK(tl::MoveOffsetMs(45.0f, 1000.0f / 30.0f, true, 20, 700, 1000, 20) == 47);
    CHECK(tl::MoveOffsetMs(45.0f, 1000.0f / 30.0f, false, 20, 700, 1000, 20) == 45);
}

TEST_CASE("a frame scale snaps every time to its frame and rules in frames", "[anim][a5]") {
    edit::TimelineState timeline;
    timeline.snap = false;
    timeline.snapStep = 0.01f;
    CHECK_FALSE(edit::SnapOn(timeline));
    CHECK(edit::SnapStepMs(timeline) == 10.0f);
    for (const auto& [scale, fps] : {std::pair{edit::TimeScale::Fps30, 30u}, std::pair{edit::TimeScale::Fps50, 50u},
                                     std::pair{edit::TimeScale::Fps60, 60u}}) {
        INFO(fps << " fps");
        timeline.scale = scale;
        CHECK(edit::FramesPerSecond(scale) == fps);
        // Snap is on whatever the checkbox says, one frame a step.
        CHECK(edit::SnapOn(timeline));
        CHECK(std::abs(edit::SnapStepMs(timeline) - 1000.0f / static_cast<f32>(fps)) < 1e-4f);
        CHECK(tl::StepMs(0, 1, edit::SnapStepMs(timeline), true, 5000) == static_cast<u32>(std::lround(1000.0 / fps)));

        // The ruler's frame steps: labels never crowd, minor ticks divide them.
        for (const f32 width : {300.0f, 1900.0f}) {
            const tl::TimeAxis axis{0.0f, width, 2667};
            const f32 pxPerFrame = width / 2667.0f * 1000.0f / static_cast<f32>(fps);
            const u32 major = tl::MajorStepFrames(axis, fps, 60.0f);
            CHECK(static_cast<f32>(major) * pxPerFrame >= 60.0f);
            const u32 minor = tl::MinorStepFrames(axis, fps, major, 5.0f);
            CHECK(major % minor == 0u);
            CHECK((minor == major || static_cast<f32>(minor) * pxPerFrame >= 5.0f));
        }
    }
    CHECK(edit::FramesPerSecond(edit::TimeScale::Milliseconds) == 0u);
}

TEST_CASE("close keys narrow to lines rather than merge into one", "[anim][a5]") {
    // 1000 ms over 1000 px: a pixel a millisecond.
    const tl::TimeAxis axis{0.0f, 1000.0f, 1000};
    // Alone, a key is as wide as it can be.
    CHECK(tl::KeyWidths(axis, std::vector<u32>{500}, 12) == std::vector<u32>{12});
    // Neighbours leave a pixel between them: 5 apart is 4 wide, 2 apart is 1.
    CHECK(tl::KeyWidths(axis, std::vector<u32>{100, 105, 110, 300}, 12) == std::vector<u32>{4, 4, 4, 12});
    CHECK(tl::KeyWidths(axis, std::vector<u32>{100, 102, 103}, 12) == std::vector<u32>{1, 1, 1});
    // Never below one pixel, however close.
    const tl::TimeAxis tight{0.0f, 100.0f, 10000};
    for (const u32 w : tl::KeyWidths(tight, std::vector<u32>{0, 1, 2, 3}, 12))
        CHECK(w == 1u);
}

TEST_CASE("each kind the filter shows has a lane and keeps its order", "[anim][a5]") {
    // All three: position over rotation over scale.
    CHECK(tl::LaneCount(edit::kTrsAll) == 3u);
    CHECK(tl::LaneOf(edit::kTrsAll, 0) == 0);
    CHECK(tl::LaneOf(edit::kTrsAll, 1) == 1);
    CHECK(tl::LaneOf(edit::kTrsAll, 2) == 2);
    // A kind filtered out has no lane, and the ones after it move up.
    const u8 noRotation = edit::kTrsTranslation | edit::kTrsScale;
    CHECK(tl::LaneCount(noRotation) == 2u);
    CHECK(tl::LaneOf(noRotation, 0) == 0);
    CHECK(tl::LaneOf(noRotation, 1) == -1);
    CHECK(tl::LaneOf(noRotation, 2) == 1);
    // Nothing shown is still a band one lane high, and no fourth kind exists.
    CHECK(tl::LaneCount(0) == 1u);
    CHECK(tl::LaneOf(0, 0) == -1);
    CHECK(tl::LaneOf(edit::kTrsAll, 3) == -1);
}

TEST_CASE("the marquee takes the columns in its range whichever way it was dragged", "[anim][a5]") {
    const std::vector<u32> columns = {0, 250, 400, 600, 1000};
    const tl::ColumnRange forward = tl::ColumnsInRange(columns, 240.0f, 610.0f);
    const tl::ColumnRange backward = tl::ColumnsInRange(columns, 610.0f, 240.0f);
    CHECK(forward.first == 1u);
    CHECK(forward.end == 4u);
    CHECK(backward.first == forward.first);
    CHECK(backward.end == forward.end);
    // Inclusive at both ends.
    const tl::ColumnRange exact = tl::ColumnsInRange(columns, 250.0f, 600.0f);
    CHECK(exact.first == 1u);
    CHECK(exact.end == 4u);
    // An empty stretch takes nothing.
    const tl::ColumnRange none = tl::ColumnsInRange(columns, 260.0f, 390.0f);
    CHECK(none.first == none.end);
    // The nearest column to a pointer, within a radius, or none.
    const tl::TimeAxis axis{0.0f, 1000.0f, 1000};
    CHECK(tl::NearestColumn(axis, columns, 403.0f, 6.0f) == 2);
    CHECK(tl::NearestColumn(axis, columns, 500.0f, 6.0f) == -1);
}

TEST_CASE("a play range's grips take a press near either end", "[anim][range]") {
    // EDIT_MODE_ANIMATION_NEXT_PLAN.md T1: a pixel a millisecond.
    const tl::TimeAxis axis{0.0f, 1000.0f, 1000};
    CHECK(tl::RangeGripAt(axis, 200, 600, 203.0f, 5.0f) == 1u);
    CHECK(tl::RangeGripAt(axis, 200, 600, 596.0f, 5.0f) == 2u);
    CHECK(tl::RangeGripAt(axis, 200, 600, 400.0f, 5.0f) == 0u);
    CHECK(tl::RangeGripAt(axis, 200, 600, 206.0f, 5.0f) == 0u);
    // Overlapping grips: the nearer end, and the end on a tie, so a range
    // with no length can be pulled open.
    CHECK(tl::RangeGripAt(axis, 200, 204, 201.0f, 5.0f) == 1u);
    CHECK(tl::RangeGripAt(axis, 200, 204, 203.0f, 5.0f) == 2u);
    CHECK(tl::RangeGripAt(axis, 300, 300, 300.0f, 5.0f) == 2u);
}

TEST_CASE("a playing playhead stays inside its range", "[anim][range]") {
    // Inside: where the play has it.
    edit::RangedStep step = edit::RangedPlayhead(400, 200, 600, true);
    CHECK(step.ms == 400u);
    CHECK_FALSE(step.seek);
    CHECK_FALSE(step.stop);
    // Both edges are inside.
    CHECK_FALSE(edit::RangedPlayhead(200, 200, 600, true).seek);
    CHECK_FALSE(edit::RangedPlayhead(600, 200, 600, true).seek);
    // Past the end: back to the start, Loop on.
    step = edit::RangedPlayhead(617, 200, 600, true);
    CHECK(step.ms == 200u);
    CHECK(step.seek);
    CHECK_FALSE(step.stop);
    // Loop off: held at the end, and the play stops.
    step = edit::RangedPlayhead(617, 200, 600, false);
    CHECK(step.ms == 600u);
    CHECK(step.stop);
    // Before the start, after the clip wrapped under it: to the start.
    step = edit::RangedPlayhead(12, 200, 600, false);
    CHECK(step.ms == 200u);
    CHECK(step.seek);
    CHECK_FALSE(step.stop);
    // A range of no length is no range.
    step = edit::RangedPlayhead(900, 300, 300, true);
    CHECK(step.ms == 900u);
    CHECK_FALSE(step.seek);
    // A play starts inside the range, or from its start.
    CHECK(edit::RangedStart(350, 200, 600) == 350u);
    CHECK(edit::RangedStart(100, 200, 600) == 200u);
    CHECK(edit::RangedStart(600, 200, 600) == 200u);
    CHECK(edit::RangedStart(700, 300, 300) == 700u);
    // A global loop's clock wraps onto the range.
    CHECK(edit::RangedLoopMs(0, 200, 600) == 200u);
    CHECK(edit::RangedLoopMs(399, 200, 600) == 599u);
    CHECK(edit::RangedLoopMs(400, 200, 600) == 200u);
    CHECK(edit::RangedLoopMs(-1, 200, 600) == 599u);
    // A timeline's range counts only with a length.
    edit::TimelineState timeline;
    timeline.ranged = true;
    timeline.rangeFrom = 300;
    timeline.rangeTo = 300;
    CHECK_FALSE(edit::HasRange(timeline));
    timeline.rangeTo = 301;
    CHECK(edit::HasRange(timeline));
    timeline.ranged = false;
    CHECK_FALSE(edit::HasRange(timeline));
}

// ---------------------------------------------------------------------------
// The viewer's side: columns, and a selection held by time
// ---------------------------------------------------------------------------

TEST_CASE("the columns are the selected nodes' keys through the filter", "[anim][a5]") {
    const wem::Document document = Document();
    const u32 walk = ClipNamed(document, "Walk");
    const u32 stand = ClipNamed(document, "Stand");
    const u32 arm = NodeNamed(document, "arm");
    const u32 leg = NodeNamed(document, "leg");
    const std::vector<u32> both = {arm, leg};
    const std::vector<u32> armOnly = {arm};

    const std::vector<edit::TrackColumn> all = edit::BuildTrackColumns(document, 0, walk, both, edit::kTrsAll);
    CHECK(MsOf(all) == std::vector<u32>{0, 250, 400, 600, 1000});
    // 250 holds the arm's translation and rotation: one column, both kinds.
    CHECK(all[1].kinds == (edit::kTrsTranslation | edit::kTrsRotation));
    CHECK(all[2].kinds == edit::kTrsScale);
    CHECK(all[2].holders.size() == 1u);
    CHECK(all[2].holders[0].node == leg);

    // The filter empties a column, which is then not there at all.
    CHECK(MsOf(edit::BuildTrackColumns(document, 0, walk, both, edit::kTrsRotation)) ==
          std::vector<u32>{250, 600});
    CHECK(MsOf(edit::BuildTrackColumns(document, 0, walk, armOnly, edit::kTrsAll)) ==
          std::vector<u32>{0, 250, 600, 1000});
    // No node, no columns.
    CHECK(edit::BuildTrackColumns(document, 0, walk, {}, edit::kTrsAll).empty());
    // Stand's bracket copies of Walk's keys are not Stand's to show.
    CHECK(edit::BuildTrackColumns(document, 0, stand, both, edit::kTrsAll).empty());
}

TEST_CASE("the overlay's pips and keyed ring fold out of those same columns",
          "[anim][a5]") {
    // EDIT_MODE_READABILITY_DESIGN.md §10.5. Both marks are folded from the
    // track bar's OWN columns rather than read off the channel table again, so
    // the pips, the ring and the bar cannot come to different conclusions
    // about what moves in this clip.
    const wem::Document document = Document();
    const u32 walk = ClipNamed(document, "Walk");
    const u32 stand = ClipNamed(document, "Stand");
    const u32 arm = NodeNamed(document, "arm");
    const u32 leg = NodeNamed(document, "leg");
    const u32 count = document.models[0].nodes.size();
    std::vector<u32> every(count);
    for (u32 n = 0; n < count; ++n)
        every[n] = n;
    const std::vector<u8> still(count, 0);

    // The whole tree, not the selection the bar asks about: a node the user
    // has not selected still has to say whether it moves.
    const std::vector<edit::TrackColumn> columns =
        edit::BuildTrackColumns(document, 0, walk, every, edit::kTrsAll);

    // The pips: what each node is keyed on ANYWHERE in the clip.
    const std::vector<u8> masks = edit::TrsChannelMasks(columns, count);
    CHECK(masks[arm] == (edit::kTrsTranslation | edit::kTrsRotation));
    CHECK(masks[leg] == edit::kTrsScale);

    // A clip that keys nothing of its own leaves every node still, whatever
    // channels the MODEL carries — Stand holds only bracket copies of Walk's
    // keys, and the pips answer "what moves here", not "what exists".
    CHECK(edit::TrsChannelMasks(edit::BuildTrackColumns(document, 0, stand, every, edit::kTrsAll),
                                count) == still);

    // The ring: exactly the nodes that key THAT millisecond.
    const std::vector<u8> at250 = edit::KeyedAt(columns, count, 250);
    CHECK(at250[arm] == 1);
    CHECK(at250[leg] == 0);
    const std::vector<u8> at400 = edit::KeyedAt(columns, count, 400);
    CHECK(at400[arm] == 0);
    CHECK(at400[leg] == 1);
    // Between two columns, before the first and past the last: nothing. The
    // lookup is a binary search over an ascending list, so the ends are the
    // cases worth naming.
    CHECK(edit::KeyedAt(columns, count, 300) == still);
    CHECK(edit::KeyedAt(columns, count, 5000) == still);
    CHECK(edit::KeyedAt({}, count, 0) == still);
}

// ---------------------------------------------------------------------------
// The motion trail (EDIT_MODE_READABILITY_DESIGN.md §10.2): G-A2 and the
// cache half of G-A6
// ---------------------------------------------------------------------------

TEST_CASE("a trail is the node's own keys and a fill no coarser than the extents'",
          "[anim][trail]") {
    const wem::Document document = Document();
    const u32 walk = ClipNamed(document, "Walk");
    const u32 arm = NodeNamed(document, "arm");
    const u32 leg = NodeNamed(document, "leg");
    const std::vector<u32> both = {arm, leg};
    const std::vector<std::vector<edit::TrailSample>> trails =
        edit::SampleTrails(document, 0, walk, both);
    REQUIRE(trails.size() == 2u);

    const auto keysOf = [](const std::vector<edit::TrailSample>& trail) {
        std::vector<u32> ms;
        for (const edit::TrailSample& s : trail)
            if (s.isKey)
                ms.push_back(s.ms);
        return ms;
    };
    // The dots are the node's OWN keys: the arm's translation and rotation,
    // and the leg's scale — not the union, which would put a dot on the arm
    // where nothing of the arm's is keyed.
    CHECK(keysOf(trails[0]) == std::vector<u32>{0, 250, 600, 1000});
    CHECK(keysOf(trails[1]) == std::vector<u32>{400});
    // Nor a sample at all: 400 is the leg's key and not on the arm's fill.
    CHECK(std::none_of(trails[0].begin(), trails[0].end(),
                       [](const edit::TrailSample& s) { return s.ms == 400; }));

    for (usize n = 0; n < both.size(); ++n) {
        const std::vector<edit::TrailSample>& trail = trails[n];
        INFO("node " << both[n]);
        // From the start to the end, ascending, and never a gap wider than the
        // extents sample at — so the trail and the extent see one motion.
        REQUIRE(!trail.empty());
        CHECK(trail.front().ms == 0);
        CHECK(trail.back().ms == 1000);
        for (usize i = 1; i < trail.size(); ++i) {
            CHECK(trail[i].ms > trail[i - 1].ms);
            CHECK(trail[i].ms - trail[i - 1].ms <= edit::kTrailStepMs);
        }
        // Each point is where the marker stands at that time: the sampler's
        // own frame, not a second evaluation that could drift from it.
        for (const u32 i : {usize{0}, trail.size() / 2, trail.size() - 1}) {
            const edit::NodePose pose = edit::PoseNodes(
                document, 0, edit::PoseTime{walk, trail[i].ms, static_cast<i32>(trail[i].ms)});
            const Matrix44f& frame = pose.frame[both[n]];
            CHECK(trail[i].position == Vector3f{frame.data[3][0], frame.data[3][1], frame.data[3][2]});
        }
    }
    // And it moves: the arm's translation key at 250 is one unit along X.
    CHECK(trails[0].front().position != trails[0][std::distance(
                                            trails[0].begin(),
                                            std::find_if(trails[0].begin(), trails[0].end(),
                                                         [](const edit::TrailSample& s) {
                                                             return s.ms == 250;
                                                         }))]
                                            .position);

    // No clip of this model: no path, rather than one at the rest pose.
    for (const std::vector<edit::TrailSample>& trail :
         edit::SampleTrails(document, 0, wem::kInvalidIndex, both))
        CHECK(trail.empty());
}

TEST_CASE("a trail over a clip of any length keeps to its number of samples", "[anim][trail]") {
    wem::Document document = Document();
    const u32 walk = ClipNamed(document, "Walk");
    document.clips[walk].duration = 4000000.0f;
    const std::vector<u32> arm = {NodeNamed(document, "arm")};
    const std::vector<std::vector<edit::TrailSample>> trails = edit::SampleTrails(document, 0, walk, arm);
    REQUIRE(trails.size() == 1u);
    // The fill, the end and the arm's four keys.
    CHECK(trails[0].size() <= edit::kMaxTrailFill + 6u);
    CHECK(trails[0].back().ms == 4000000000u);
}

TEST_CASE("a trail is rebuilt by an edit, a clip or a selection, and never by a scrub",
          "[anim][trail]") {
    // One `PoseNodes` per sample is a fraction of a millisecond once and sixty
    // tree walks a frame if the playhead is in the key. What the cache is
    // keyed on is therefore the whole of the gate.
    edit::EditSession session(Document(), wem::ProfileId::Wc3Classic);
    wem::Document& document = session.Document();
    const u32 walk = ClipNamed(document, "Walk");
    const u32 stand = ClipNamed(document, "Stand");
    const u32 arm = NodeNamed(document, "arm");
    const u32 leg = NodeNamed(document, "leg");
    const std::vector<u32> nodes = {arm};
    session.Timeline().clip = walk;
    session.Timeline().ms = 0;
    const edit::TrailKey before = edit::TrailKeyOf(session, nodes);

    // The playhead, anywhere: the same key.
    for (const u32 ms : {1u, 250u, 999u}) {
        session.Timeline().ms = ms;
        CHECK(edit::TrailKeyOf(session, nodes) == before);
    }

    // Another selection, another clip: another key.
    CHECK_FALSE(edit::TrailKeyOf(session, std::vector<u32>{arm, leg}) == before);
    session.Timeline().clip = stand;
    CHECK_FALSE(edit::TrailKeyOf(session, nodes) == before);
    session.Timeline().clip = walk;
    REQUIRE(edit::TrailKeyOf(session, nodes) == before);

    // An edit: a key written and committed moves the generation.
    const Quaternion turn = Quaternion::from_axis_angle(Vector3f{1, 0, 0}, 0.3f);
    std::vector<u8> bytes(sizeof(Quaternion));
    std::memcpy(bytes.data(), &turn, sizeof(Quaternion));
    const edit::AnimCapture capture = edit::CaptureClips(document, 0, {walk});
    edit::WriteKey(document, 0, walk, arm, edit::kTrsRotation, 400, bytes, bytes);
    REQUIRE(session.Commit(edit::DiffClips(document, 0, capture)));
    CHECK_FALSE(edit::TrailKeyOf(session, nodes) == before);
}

TEST_CASE("a ghost pose is the selection's nearest keys either side of the playhead",
          "[anim][trail]") {
    // EDIT_MODE_READABILITY_DESIGN.md §10.4. The ghosts are cached on the
    // trail's key PLUS the playhead, because unlike the trail they change as
    // the playhead crosses a column — which is exactly what this function is
    // asked each time it moves.
    const wem::Document document = Document();
    const u32 walk = ClipNamed(document, "Walk");
    const std::vector<u32> both = {NodeNamed(document, "arm"), NodeNamed(document, "leg")};
    const std::vector<edit::TrackColumn> columns =
        edit::BuildTrackColumns(document, 0, walk, both, edit::kTrsAll);
    REQUIRE(MsOf(columns) == std::vector<u32>{0, 250, 400, 600, 1000});
    using G = edit::GhostTimes;

    // Nearest first, each way, up to the count.
    CHECK(edit::GhostTimesAround(columns, 300, 1) == G{{250}, {400}});
    CHECK(edit::GhostTimesAround(columns, 300, 2) == G{{250, 0}, {400, 600}});
    // ON a key is neither side of it: that pose is the one on screen.
    CHECK(edit::GhostTimesAround(columns, 400, 1) == G{{250}, {600}});
    // Crossing a column moves both ghosts, which is why the playhead is in the key.
    CHECK_FALSE(edit::GhostTimesAround(columns, 399, 1) == edit::GhostTimesAround(columns, 401, 1));
    // The ends run out rather than wrap: there is no key before the first.
    CHECK(edit::GhostTimesAround(columns, 0, 2) == G{{}, {250, 400}});
    CHECK(edit::GhostTimesAround(columns, 1000, 2) == G{{600, 400}, {}});
    // And off is off.
    CHECK(edit::GhostTimesAround(columns, 300, 0) == G{});
}

TEST_CASE("stepped ghosts stand a fixed step apart and stop at the clip's ends", "[anim][trail]") {
    // EDIT_MODE_ANIMATION_NEXT_PLAN.md P5: every n frames, whatever is keyed.
    using G = edit::GhostTimes;
    CHECK(edit::GhostTimesStepped(500, 100.0f, 2, 1000) == G{{400, 300}, {600, 700}});
    // A 30 fps frame is not a whole millisecond: each ghost is rounded from the
    // playhead, never stepped from the last rounded one, so the third lands on 300.
    CHECK(edit::GhostTimesStepped(400, 1000.0f / 30.0f, 4, 1000) == G{{367, 333, 300, 267}, {433, 467, 500, 533}});
    // The ends run out: nothing before 0 or past the duration, the edges themselves kept.
    CHECK(edit::GhostTimesStepped(150, 100.0f, 3, 1000) == G{{50}, {250, 350, 450}});
    CHECK(edit::GhostTimesStepped(200, 100.0f, 3, 300) == G{{100, 0}, {300}});
    // No step, or a count of 0, is no ghost.
    CHECK(edit::GhostTimesStepped(500, 0.0f, 2, 1000) == G{});
    CHECK(edit::GhostTimesStepped(500, 100.0f, 0, 1000) == G{});
}

TEST_CASE("the key selection survives an insert and an undo prunes it", "[anim][a5]") {
    edit::EditSession session(Document(), wem::ProfileId::Wc3Classic);
    wem::Document& document = session.Document();
    const u32 walk = ClipNamed(document, "Walk");
    const u32 arm = NodeNamed(document, "arm");
    const u32 translation = edit::TrsChannel(document.models[0], arm, edit::kTrsTranslation)->id;
    session.Selection().Set(arm);
    edit::TimelineState& timeline = session.Timeline();
    timeline.clip = walk;
    const u32 column = 600;
    timeline.keys = edit::KeysAt(document, 0, walk, session.Selection().Nodes(), timeline.filter,
                                 std::span<const u32>(&column, 1));
    REQUIRE(timeline.keys.size() == 1u); // the rotation at 600
    const edit::KeyRef held = timeline.keys.front();

    // An insert before it renumbers the sub-track; the selection names a time.
    const Quaternion turn = Quaternion::from_axis_angle(Vector3f{1, 0, 0}, 0.3f);
    std::vector<u8> bytes(sizeof(Quaternion));
    std::memcpy(bytes.data(), &turn, sizeof(Quaternion));
    const edit::AnimCapture capture = edit::CaptureClips(document, 0, {walk});
    edit::WriteKey(document, 0, walk, arm, edit::kTrsRotation, 400, bytes, bytes);
    REQUIRE(session.Commit(edit::DiffClips(document, 0, capture)));
    CHECK(timeline.keys == std::vector<edit::KeyRef>{held});
    CHECK(edit::HasKey(document, walk, held));

    // Select the new key too; undoing the insert takes it away, and the
    // selection with it.
    timeline.keys.push_back({held.channel, 400});
    REQUIRE(session.Undo());
    CHECK(timeline.keys == std::vector<edit::KeyRef>{held});
    // The filter and the node selection bound it too.
    timeline.keys.push_back({translation, 250});
    edit::PruneKeys(document, 0, walk, session.Selection().Nodes(), edit::kTrsRotation, timeline.keys);
    CHECK(timeline.keys == std::vector<edit::KeyRef>{held});
    const std::vector<u32> nobody;
    edit::PruneKeys(document, 0, walk, nobody, edit::kTrsAll, timeline.keys);
    CHECK(timeline.keys.empty());
}

// ---- The dope sheet (EDIT_MODE_ANIMATION_NEXT_PLAN.md T3) ---------------------

TEST_CASE("the dope sheet's rows hit and a marquee crosses them", "[timeline][dope]") {
    // Rows 10 px high from y 100, the third row at the top, five in all.
    CHECK(tl::RowAt(99.0f, 100.0f, 10.0f, 2, 5) == -1);
    CHECK(tl::RowAt(100.0f, 100.0f, 10.0f, 2, 5) == 2);
    CHECK(tl::RowAt(119.9f, 100.0f, 10.0f, 2, 5) == 3);
    CHECK(tl::RowAt(130.0f, 100.0f, 10.0f, 2, 5) == -1); // past the fifth
    // Either way up, kept to the rows there are; above them is none.
    CHECK(tl::RowsCrossed(125.0f, 105.0f, 100.0f, 10.0f, 2, 5) == tl::RowSpan{2, 4});
    CHECK(tl::RowsCrossed(90.0f, 400.0f, 100.0f, 10.0f, 0, 5) == tl::RowSpan{0, 4});
    CHECK(tl::RowsCrossed(50.0f, 60.0f, 100.0f, 10.0f, 0, 5).first > tl::RowsCrossed(50.0f, 60.0f, 100.0f, 10.0f, 0, 5).last);
    // A scale grip: the grabbed end to the pointer about the other.
    CHECK(tl::ScaleFactor(100.0f, 300.0f, 500.0f) == 2.0f);
    CHECK(tl::ScaleFactor(300.0f, 100.0f, 200.0f) == 0.5f);
    CHECK(tl::ScaleFactor(100.0f, 100.0f, 400.0f) == 1.0f);
    CHECK(tl::ScaleFactor(100.0f, 300.0f, 0.0f) == 0.0f);
}

TEST_CASE("the dope sheet lists a summary, the nodes, and a node's tracks folded out", "[timeline][dope]") {
    const wem::Document document = Document();
    const u32 walk = ClipNamed(document, "Walk");
    const u32 arm = NodeNamed(document, "arm");
    const u32 leg = NodeNamed(document, "leg");
    using K = edit::DopeRow::Kind;

    // No selection: every node Walk keys.
    const std::vector<edit::DopeRow> rows = edit::DopeRowsOf(document, 0, walk, {}, {});
    REQUIRE(rows.size() == 3u);
    CHECK(rows[0].kind == K::Summary);
    CHECK(rows[1].node == arm);
    CHECK(rows[2].node == leg);
    CHECK(edit::RowKeyTimes(document, walk, rows[0]) == std::vector<u32>{0, 250, 400, 600, 1000});
    CHECK(edit::RowKeyTimes(document, walk, rows[1]) == std::vector<u32>{0, 250, 600, 1000});
    CHECK(edit::RowKeyTimes(document, walk, rows[2]) == std::vector<u32>{400});

    // The arm folded out: a row a track, and the node's row is their union.
    const std::vector<u32> open{arm};
    const std::vector<edit::DopeRow> folded = edit::DopeRowsOf(document, 0, walk, {}, open);
    REQUIRE(folded.size() == 5u);
    CHECK(folded[1].open);
    CHECK(folded[2].kind == K::Track);
    CHECK(folded[3].kind == K::Track);
    std::vector<u32> both = edit::RowKeyTimes(document, walk, folded[2]);
    const std::vector<u32> second = edit::RowKeyTimes(document, walk, folded[3]);
    both.insert(both.end(), second.begin(), second.end());
    std::sort(both.begin(), both.end());
    both.erase(std::unique(both.begin(), both.end()), both.end());
    CHECK(both == edit::RowKeyTimes(document, walk, folded[1]));
    CHECK(folded[4].node == leg);

    // A selection is its own rows.
    const std::vector<u32> picked{leg};
    const std::vector<edit::DopeRow> one = edit::DopeRowsOf(document, 0, walk, picked, {});
    REQUIRE(one.size() == 2u);
    CHECK(one[1].node == leg);
}

TEST_CASE("a summary key moves every track's key at its time, and a scale doubles the gaps", "[timeline][dope]") {
    edit::EditSession session(Document(), wem::ProfileId::Wc3Classic);
    wem::Document& document = session.Document();
    const u32 walk = ClipNamed(document, "Walk");
    const u32 arm = NodeNamed(document, "arm");
    const u32 leg = NodeNamed(document, "leg");
    const std::vector<edit::DopeRow> rows = edit::DopeRowsOf(document, 0, walk, {}, {});
    // An edit takes Walk off the shared timeline first, which keys its
    // window's edges; so only the keys a gesture names are checked.
    const auto keyed = [&](u32 node, u8 kind, u32 ms) {
        const std::vector<u32> list =
            edit::KeyTimes(document, walk, edit::TrsChannel(document.models[0], node, kind)->id);
        return std::find(list.begin(), list.end(), ms) != list.end();
    };
    const wem::Document start = document;

    // The summary's key at 250 is the arm's translation and rotation there.
    const u32 at = 250;
    const std::vector<edit::KeyRef> keys = edit::RowKeysAt(document, walk, rows[0], std::span<const u32>(&at, 1));
    REQUIRE(keys.size() == 2u);
    REQUIRE(session.Commit(edit::MoveKeys(document, 0, walk, keys, 50, false)));
    for (const u8 kind : {edit::kTrsTranslation, edit::kTrsRotation}) {
        CHECK(keyed(arm, kind, 300));
        CHECK_FALSE(keyed(arm, kind, 250));
    }
    CHECK(keyed(arm, edit::kTrsRotation, 600));
    CHECK(keyed(leg, edit::kTrsScale, 400));
    REQUIRE(session.Undo());
    CHECK(wem::SameReflected(session.Document(), start));

    // The box over the summary from 0 to 500, scaled by 2 about its first key.
    const std::vector<edit::KeyRef> box = edit::KeysInBox(document, walk, rows, 0, 0, 0.0f, 500.0f);
    REQUIRE(box.size() == 4u); // T 0, T 250, R 250, S 400
    const edit::AnimCapture capture = edit::CaptureClips(document, 0, {walk});
    edit::ScaleKeyTimes(document, 0, walk, box, 0, 2.0f);
    REQUIRE(session.Commit(edit::DiffClips(document, 0, capture)));
    for (const u8 kind : {edit::kTrsTranslation, edit::kTrsRotation}) {
        CHECK(keyed(arm, kind, 500));
        CHECK_FALSE(keyed(arm, kind, 250));
    }
    CHECK(keyed(arm, edit::kTrsTranslation, 0));
    CHECK(keyed(arm, edit::kTrsRotation, 600)); // outside the box
    CHECK(keyed(leg, edit::kTrsScale, 800));
    CHECK_FALSE(keyed(leg, edit::kTrsScale, 400));
    // One entry.
    REQUIRE(session.Undo());
    CHECK(wem::SameReflected(session.Document(), start));
}

TEST_CASE("the dope sheet has a node's events as a row, and the filter narrows its tracks", "[timeline][dope]") {
    edit::EditSession session(Document(true), wem::ProfileId::Wc3Classic);
    wem::Document& document = session.Document();
    const u32 walk = ClipNamed(document, "Walk");
    const u32 arm = NodeNamed(document, "arm");
    const u32 leg = NodeNamed(document, "leg");
    const u32 step = NodeNamed(document, "SNDxFOOT");
    REQUIRE(step != wem::kInvalidNode);
    REQUIRE(edit::EventTimes(document, walk, step) == std::vector<u32>{300, 700});
    using K = edit::DopeRow::Kind;

    // A node that only fires is a row, and the summary holds its firings.
    const std::vector<edit::DopeRow> rows = edit::DopeRowsOf(document, 0, walk, {}, {});
    REQUIRE(rows.size() == 4u);
    CHECK(rows[3].node == step);
    CHECK(rows[3].channels.empty());
    CHECK(rows[3].events == std::vector<u32>{step});
    CHECK(rows[0].events == std::vector<u32>{step});
    CHECK(edit::RowKeyTimes(document, walk, rows[0]) == std::vector<u32>{0, 250, 300, 400, 600, 700, 1000});
    // Folded out, its events are a row of their own.
    const std::vector<u32> open{step};
    const std::vector<edit::DopeRow> folded = edit::DopeRowsOf(document, 0, walk, {}, open);
    REQUIRE(folded.size() == 5u);
    CHECK(folded[4].kind == K::Events);
    CHECK(edit::RowKeyTimes(document, walk, folded[4]) == std::vector<u32>{300, 700});

    // A box over the summary takes the keys and the events inside it.
    const std::vector<edit::EventRef> boxed = edit::EventsInBox(document, walk, rows, 0, 0, 200.0f, 500.0f);
    CHECK(boxed == std::vector<edit::EventRef>{{step, 300}});
    CHECK(edit::KeysInBox(document, walk, rows, 0, 0, 200.0f, 500.0f).size() == 3u); // T 250, R 250, S 400

    // A move carries events as the sheet's drag does: on an attached clip,
    // one entry, undone to the byte.
    const wem::Document start = document;
    const edit::KeyDrag drag = edit::BeginKeyDrag(document, 0, walk, false);
    edit::ResetKeyDrag(document, 0, drag);
    const std::vector<edit::EventRef> landed = edit::ShiftEvents(document, walk, boxed, 100, false);
    CHECK(landed == std::vector<edit::EventRef>{{step, 400}});
    REQUIRE(session.Commit(edit::DiffClips(document, 0, drag.before)));
    CHECK(edit::EventTimes(document, walk, step) == std::vector<u32>{400, 700});
    CHECK(edit::KeyTimes(document, walk, edit::TrsChannel(document.models[0], arm, edit::kTrsTranslation)->id) ==
          std::vector<u32>{0, 250, 1000}); // not detached
    REQUIRE(session.Undo());
    CHECK(wem::SameReflected(session.Document(), start));
    // Scaled by half about 300, as the brackets do.
    wem::Document scaled = start;
    const std::vector<edit::EventRef> both{{step, 300}, {step, 700}};
    CHECK(edit::ScaleEventTimes(scaled, walk, both, 300, 0.5f) == std::vector<edit::EventRef>{{step, 300}, {step, 500}});
    CHECK(edit::EventTimes(scaled, walk, step) == std::vector<u32>{300, 500});

    // The filter: with Rotation alone, the arm keeps its rotation row and the
    // leg, keying only scale, is no row unless selected.
    const std::vector<edit::DopeRow> rotation =
        edit::DopeRowsOf(document, 0, walk, {}, std::vector<u32>{arm}, edit::kTrsRotation);
    REQUIRE(rotation.size() == 4u); // summary, arm, arm's rotation, step
    CHECK(rotation[1].channels ==
          std::vector<u32>{edit::TrsChannel(document.models[0], arm, edit::kTrsRotation)->id});
    CHECK(rotation[2].kind == K::Track);
    CHECK(rotation[3].node == step);
    const std::vector<u32> picked{leg};
    const std::vector<edit::DopeRow> legRows = edit::DopeRowsOf(document, 0, walk, picked, {}, edit::kTrsRotation);
    REQUIRE(legRows.size() == 2u);
    CHECK(legRows[1].channels.empty());
}
