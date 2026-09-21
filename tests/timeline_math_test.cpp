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
#include "edit/edit_session.h"
#include "imgui_timeline.h"

#include <whiteout/models/mdx/structures.h>
#include <whiteout/models/wem/converters.h>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <iterator>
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
wem::Document Document() {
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
