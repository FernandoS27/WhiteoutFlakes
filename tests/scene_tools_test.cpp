// ============================================================================
// The Workshop's scene tools (edit/scene_edits.h, wem/scene_ops.h): the Scene
// Merger's merge and placement, and the Scene Rescaler.
//
// A merge brings a model's nodes, meshes, materials and global loops under a
// group, never its animations, and numbers its loops afresh. A placement is
// judged by what the sampler skins: every vertex riding the group lands where
// the placement takes it, at every key of every clip, and nothing else moves;
// a leaf emitter's frame turns with it and a PopcornFX emitter's grows. Both
// tools and the rescale undo through the journal to the byte.
//
// Device-free.
// ============================================================================

#include "edit/anim_sample.h"
#include "edit/edit_session.h"
#include "edit/scene_edits.h"
#include "edit/workshop_donor.h"
#include "io/mdx_animation.h"
#include "scene_fixtures.h"

#include <whiteout/models/mdx/structures.h>
#include <whiteout/models/wem/anim/track_read.h>
#include <whiteout/models/wem/converters.h>
#include <whiteout/models/wem/materials/ops.h>
#include <whiteout/models/wem/retarget.h>
#include <whiteout/models/wem/rigging/detect.h>
#include <whiteout/models/wem/scene_ops.h>
#include <whiteout/models/wem/validate.h>
#include <whiteout/models/wem/writer.h>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

using namespace whiteout;
using namespace whiteout::flakes;
namespace wem = ::whiteout::models::wem;
using Catch::Approx;
using namespace scene_fixtures;

namespace {

constexpr f32 kPi = 3.14159265f;

/// Ours: a root and a spine keyed in Walk, a helper turning on a 500 ms loop,
/// a mesh on the two bones, a PE2 and a PopcornFX leaf with its scale keyed
/// in Walk alone.
mdx::Model Ours() {
    mdx::Model model;
    model.version = 800;
    model.modelName = "ours";
    for (const auto& [name, start] : {std::pair{"Stand", 0u}, std::pair{"Walk", 2000u}}) {
        mdx::Sequence sequence;
        sequence.name = name;
        sequence.intervalStart = start;
        sequence.intervalEnd = start + 1000;
        model.sequences.push_back(sequence);
    }
    model.globalSequences = {500};
    Texture(model, "textures/ours.blp");
    model.geosets.push_back(Geoset("body",
                                   {Vector3f{-10, 0, 0}, Vector3f{10, 0, 0}, Vector3f{10, 0, 40}, Vector3f{-10, 0, 40}},
                                   {0, 0, 1, 1}, 0));

    mdx::Bone root;
    root.node = MakeNode("Root", 0, mdx::Node::NO_PARENT);
    model.bones.push_back(root);
    mdx::Bone spine;
    spine.node = MakeNode("Spine", 1, 0);
    spine.node.rotationTracks = MakeTrack<Quaternion>(
        {2000, 3000}, {Quaternion::identity(), Quaternion::from_axis_angle(Vector3f{1, 0, 0}, 0.6f)});
    spine.node.translationTracks = MakeTrack<Vector3f>({2000, 3000}, {Vector3f{0, 0, 0}, Vector3f{5, 0, 2}});
    model.bones.push_back(spine);
    mdx::Helper spinner;
    spinner.node = MakeNode("Spinner", 2, 0);
    spinner.node.rotationTracks = MakeTrack<Quaternion>(
        {0, 500}, {Quaternion::identity(), Quaternion::from_axis_angle(Vector3f{0, 0, 1}, 1.0f)}, 0);
    model.helpers.push_back(spinner);
    mdx::ParticleEmitter2 pe2;
    pe2.node = MakeNode("Dust", 3, 0);
    pe2.speed = 30.0f;
    pe2.width = 8.0f;
    pe2.length = 6.0f;
    pe2.lifespan = 1.0f;
    pe2.emissionRate = 5.0f;
    model.particleEmitters2.push_back(pe2);
    mdx::CornEmitter corn;
    corn.node = MakeNode("Aura", 4, 0);
    corn.lifeSpan = 1.0f;
    corn.emissionRate = 1.0f;
    corn.speed = 1.0f;
    corn.path = "fx/aura.pkb";
    corn.node.scalingTracks =
        MakeTrack<Vector3f>({2000, 3000}, {Vector3f{1, 1, 1}, Vector3f{1.5f, 1.5f, 1.5f}});
    model.cornEmitters.push_back(corn);
    model.pivotPoints = {Vector3f{0, 0, 0}, Vector3f{0, 0, 30}, Vector3f{0, 0, 60}, Vector3f{0, 0, 70},
                         Vector3f{0, 0, 10}};
    return model;
}

/// The donor: a sword whose blade swings and drifts on its own 700 ms loop, an
/// Attack it does not bring, and a glow, a spark and a flame on the blade.
mdx::Model Sword() {
    mdx::Model model;
    model.version = 800;
    model.modelName = "sword";
    mdx::Sequence attack;
    attack.name = "Attack";
    attack.intervalStart = 0;
    attack.intervalEnd = 800;
    model.sequences.push_back(attack);
    model.globalSequences = {700};
    Texture(model, "textures/sword.blp");
    model.geosets.push_back(Geoset("blade",
                                   {Vector3f{3, -1, 0}, Vector3f{7, -1, 0}, Vector3f{7, 1, 40}, Vector3f{3, 1, 40}},
                                   {0, 0, 1, 1}, 0));

    mdx::Bone hilt;
    hilt.node = MakeNode("Hilt", 0, mdx::Node::NO_PARENT);
    hilt.node.rotationTracks = MakeTrack<Quaternion>(
        {0, 800}, {Quaternion::identity(), Quaternion::from_axis_angle(Vector3f{1, 0, 0}, 0.8f)});
    model.bones.push_back(hilt);
    mdx::Bone blade;
    blade.node = MakeNode("Blade", 1, 0);
    // On the loop, so it comes over and the placement has turns to conjugate.
    blade.node.rotationTracks = MakeTrack<Quaternion>(
        {0, 700}, {Quaternion::identity(), Quaternion::from_axis_angle(Vector3f{0, 1, 0}, 1.2f)}, 0);
    blade.node.translationTracks =
        MakeTrack<Vector3f>({0, 350}, {Vector3f{0, 0, 0}, Vector3f{2, 3, 4}}, 0);
    model.bones.push_back(blade);
    mdx::Helper glow;
    glow.node = MakeNode("Glow", 2, 1);
    glow.node.translationTracks = MakeTrack<Vector3f>({0, 700}, {Vector3f{0, 0, 0}, Vector3f{0, 0, 9}}, 0);
    model.helpers.push_back(glow);
    mdx::ParticleEmitter2 spark;
    spark.node = MakeNode("Spark", 3, 1);
    spark.speed = 50.0f;
    spark.width = 4.0f;
    spark.length = 6.0f;
    spark.lifespan = 0.5f;
    spark.emissionRate = 10.0f;
    model.particleEmitters2.push_back(spark);
    mdx::CornEmitter flame;
    flame.node = MakeNode("Flame", 4, 1);
    flame.lifeSpan = 1.0f;
    flame.emissionRate = 1.0f;
    flame.speed = 1.0f;
    flame.path = "fx/flame.pkb";
    model.cornEmitters.push_back(flame);
    model.pivotPoints = {Vector3f{5, 0, 0}, Vector3f{5, 0, 20}, Vector3f{5, 0, 30}, Vector3f{5, 0, 45},
                         Vector3f{5, 0, 42}};
    return model;
}

/// @p node's frame in the export, as the renderer composes it at @p ms of the
/// sequence @p clip plays as, the global clock at @p globalMs.
Matrix44f RenderedFrame(const wem::Document& document, const std::string& node, u32 clip, u32 ms, i32 globalMs) {
    const mdx::Model exported = Export(document);
    const wem::MdxExportMap map = wem::MdxExportMapOf(document, 0, document.defaultProfile);
    REQUIRE(map.clipSequence[clip] < exported.sequences.size());
    const mdx::Sequence& sequence = exported.sequences[map.clipSequence[clip]];
    io::MdxHierarchy hierarchy;
    hierarchy.Build(exported);
    std::vector<Matrix44f> bones;
    std::vector<Matrix44f> all;
    const i32 start = static_cast<i32>(sequence.intervalStart);
    hierarchy.Evaluate(start + static_cast<i32>(ms), start, static_cast<i32>(sequence.intervalEnd),
                       exported.globalSequences, bones, all, nullptr, globalMs);
    const u32 id = map.nodeObjectId[NodeNamed(document.models[0], node)];
    const i32 at = hierarchy.ObjectIdToNodeIndex(static_cast<i32>(id));
    REQUIRE(at >= 0);
    return all[static_cast<usize>(at)];
}

Vector3f Row(const Matrix44f& m, int r) {
    return Vector3f{m.data[r][0], m.data[r][1], m.data[r][2]};
}

f32 RowLength(const Matrix44f& m, int r) {
    const Vector3f v = Row(m, r);
    return std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z);
}

f32 Payload(const wem::Model& model, const std::string& name, f32 wem::Wc3ParticleEmitter2Payload::*field) {
    const wem::Node& node = model.nodes.nodes[NodeNamed(model, name)];
    const auto* pe2 = std::get_if<wem::Wc3ParticleEmitter2Payload>(&node.payload);
    REQUIRE(pe2 != nullptr);
    return pe2->*field;
}

wem::MergeResult MergeSword(wem::Document& ours, const std::string& name = "Sword") {
    wem::MergeOptions options;
    options.name = name;
    options.profile = ours.defaultProfile;
    return wem::MergeModel(ours, 0, Import(Sword()), 0, options);
}

} // namespace

TEST_CASE("Scene Merger merges a model under a group, its global loops and not its animations", "[scene]") {
    wem::Document ours = Import(Ours());
    const usize nodes = ours.models[0].nodes.size();
    const usize meshes = ours.models[0].meshes.size();
    const usize clips = ours.clips.size();
    const usize textures = ours.textures.size();
    const wem::Document donor = Import(Sword());

    const wem::MergeResult merged = MergeSword(ours);
    REQUIRE(merged.ok);
    const wem::Model& model = ours.models[0];
    REQUIRE(ours.models.size() == 1);

    // The group's helper, at the origin, and every merged node hanging from it
    // under its name.
    const wem::Node& group = model.nodes.nodes[merged.group];
    CHECK(group.name == "Sword");
    CHECK(group.kind == wem::NodeKind::Helper);
    CHECK(group.parent == wem::kInvalidNode);
    CHECK(merged.nodes == donor.models[0].nodes.size());
    CHECK(model.nodes.size() == nodes + 1 + merged.nodes);
    for (u32 n = merged.group + 1; n < model.nodes.size(); ++n) {
        CHECK(model.nodes.nodes[n].name.rfind("Sword ", 0) == 0);
        CHECK(model.nodes.nodes[n].parent >= merged.group);
        CHECK(model.nodes.nodes[n].parent < n);
    }
    CHECK(model.nodes.nodes[NodeNamed(model, "Sword Hilt")].parent == merged.group);
    // Its pivots where they were: the group stands at the origin.
    CHECK(Near(model.nodes.nodes[NodeNamed(model, "Sword Blade")].pivot, Vector3f{5, 0, 20}, 1e-5f));

    // Its mesh, its material bound in every set of ours, its texture.
    REQUIRE(model.meshes.size() == meshes + 1);
    const wem::MeshSection& section = model.meshes.back().sections.front();
    REQUIRE(section.materialSlot < model.materialSlots.size());
    CHECK(model.materialSlots[section.materialSlot].rfind("Sword|", 0) == 0);
    for (const wem::ProfileMaterialSet& set : model.profileSets)
        CHECK(set.slotBindings[section.materialSlot].bound(0));
    CHECK(ours.textures.size() == textures + 1);
    CHECK(merged.textures == 1);

    // Its loop, as one of ours with a number of its own; not its Attack.
    CHECK(merged.loops == 1);
    CHECK(merged.clipsLeft == 1);
    REQUIRE(ours.clips.size() == clips + 1);
    const wem::Clip& loop = ours.clips.back();
    CHECK(wem::IsGlobalLoop(loop));
    CHECK(loop.model == 0);
    CHECK(loop.native.value("globalSequenceId", -1) == -1);
    // Nothing keys the hilt, which only Attack moved.
    const u32 hilt = NodeNamed(model, "Sword Hilt");
    for (const wem::Clip& clip : ours.clips) {
        CHECK(clip.name.find("Attack") == std::string::npos);
        for (const wem::SubTrackContainer& container : clip.containers)
            for (const wem::SubTrack& track : container.subTracks) {
                const wem::AnimChannel* channel = model.animChannels.find(track.channel);
                REQUIRE(channel != nullptr);
                CHECK(!(channel->target.kind == wem::TrackTarget::Kind::Node && channel->target.node == hilt));
            }
    }

    // Every channel id once.
    std::vector<u32> ids;
    for (const wem::AnimChannel& channel : model.animChannels.channels)
        ids.push_back(channel.id);
    std::sort(ids.begin(), ids.end());
    CHECK(std::adjacent_find(ids.begin(), ids.end()) == ids.end());

    CHECK_FALSE(wem::Validate(ours, wem::ValidateLevel::Structural).hasErrors());
    const mdx::Model exported = Export(ours);
    std::vector<u32> durations = exported.globalSequences;
    std::sort(durations.begin(), durations.end());
    CHECK(durations == std::vector<u32>{500, 700});

    // A second merge of the same model is a second group.
    const wem::MergeResult again = MergeSword(ours);
    REQUIRE(again.ok);
    CHECK(ours.models[0].nodes.nodes[again.group].name == "Sword 2");
}

TEST_CASE("Scene Merger derives the sets the model has and the donor does not", "[scene]") {
    wem::Document ours = Import(Ours());
    REQUIRE(wem::DeriveProfile(ours, ours.defaultProfile, wem::ProfileId::Wc3Reforged).ok);
    ours.declare(wem::ProfileId::Wc3Reforged);
    const wem::MergeResult merged = MergeSword(ours);
    REQUIRE(merged.ok);
    CHECK(merged.setsDerived == 1);
    const wem::Model& model = ours.models[0];
    const wem::MeshSection& section = model.meshes.back().sections.front();
    for (const wem::ProfileId profile : {ours.defaultProfile, wem::ProfileId::Wc3Reforged}) {
        const wem::ProfileMaterialSet* set = model.setFor(profile);
        REQUIRE(set != nullptr);
        CHECK(set->slotBindings[section.materialSlot].bound(0));
        CHECK(wem::HasProfile(section.profiles, profile));
    }
}

TEST_CASE("Scene Merger rides a mesh bound to nothing on the group", "[scene]") {
    wem::Document ours = Import(Ours());
    wem::Document donor = Import(Sword());
    for (wem::Mesh& mesh : donor.models[0].meshes) {
        mesh.skin = {};
        for (wem::MeshSection& section : mesh.sections)
            section.rigidNode.reset();
    }
    wem::MergeOptions options;
    options.name = "Prop";
    options.profile = ours.defaultProfile;
    const wem::MergeResult merged = wem::MergeModel(ours, 0, std::move(donor), 0, options);
    REQUIRE(merged.ok);
    for (const wem::MeshSection& section : ours.models[0].meshes.back().sections) {
        REQUIRE(section.rigidNode.has_value());
        CHECK(*section.rigidNode == merged.group);
    }
}

TEST_CASE("Scene Merger places a group exactly as the sampler skins it", "[scene]") {
    wem::Document document = Import(Ours());
    const wem::MergeResult merged = MergeSword(document);
    REQUIRE(merged.ok);
    const u32 walk = ClipNamed(document, "Walk");
    const u32 stand = ClipNamed(document, "Stand");
    const std::vector<edit::PoseTime> times = {
        {walk, 0, 0}, {walk, 400, 120}, {walk, 1000, 350}, {stand, 300, 610}, {stand, 1000, 0}};
    std::vector<std::vector<Vector3f>> before;
    for (const edit::PoseTime& when : times)
        before.push_back(Skinned(document, when));
    const Matrix44f sparkBefore = RenderedFrame(document, "Sword Spark", walk, 400, 120);
    const f32 speed = Payload(document.models[0], "Sword Spark", &wem::Wc3ParticleEmitter2Payload::speed);
    const std::vector<u8> unplaced = Bytes(document);

    // Turned a quarter about Z, doubled and moved, about the hilt.
    const Quaternion turn = Quaternion::from_axis_angle(Vector3f{0, 0, 1}, kPi * 0.5f);
    const wem::Placement placement = edit::PlacementAbout(Vector3f{5, 0, 0}, Vector3f{30, -10, 5}, turn, 2.0f);
    wem::PlaceResult result;
    const edit::ScenePlaceEdit edit = edit::PlaceGroupEdit(document, 0, merged.group, placement, &result);
    REQUIRE_FALSE(edit.empty());
    CHECK(result.nodesPlaced == merged.nodes + 1);
    CHECK(result.approximated == 0);
    // The spark and the flame are leaves whose frame turns, and neither has a
    // rotation key to turn: each gets one, and the flame its scale too.
    CHECK(result.framesTurned == 2);
    CHECK(result.keysAdded == 3);

    // Our vertices stay to the bit; the sword's land where the placement takes them.
    const u32 ours = static_cast<u32>(document.models[0].meshes.front().vertexCount());
    for (usize t = 0; t < times.size(); ++t) {
        const std::vector<Vector3f> after = Skinned(document, times[t]);
        REQUIRE(after.size() == before[t].size());
        for (u32 v = 0; v < after.size(); ++v) {
            INFO("time " << t << " vertex " << v);
            if (v < ours)
                CHECK(after[v] == before[t][v]);
            else
                CHECK(Near(after[v], placement.point(before[t][v]), 1e-3f));
        }
    }

    // The spark's frame turned with the group, its size and speed grew; the
    // flame grew on its own frame.
    const Matrix44f sparkAfter = RenderedFrame(document, "Sword Spark", walk, 400, 120);
    for (int r = 0; r < 3; ++r)
        CHECK(Near(Row(sparkAfter, r), turn.rotate_vector(Row(sparkBefore, r)), 1e-4f));
    CHECK(Payload(document.models[0], "Sword Spark", &wem::Wc3ParticleEmitter2Payload::speed) ==
          Approx(speed * 2.0f));
    const Matrix44f flame = RenderedFrame(document, "Sword Flame", stand, 500, 0);
    for (int r = 0; r < 3; ++r)
        CHECK(RowLength(flame, r) == Approx(2.0f).margin(1e-4));

    // The journal's images undo and redo it to the byte.
    const std::vector<u8> placed = Bytes(document);
    edit::Undo(document, edit, 0);
    CHECK(Bytes(document) == unplaced);
    edit::Redo(document, edit, 0);
    CHECK(Bytes(document) == placed);
}

TEST_CASE("Scene Merger leaves everything outside the group where it was", "[scene]") {
    wem::Document document = Import(Ours());
    const u32 spinner = NodeNamed(document.models[0], "Spinner");
    const Vector3f rootPivot = document.models[0].nodes.nodes[NodeNamed(document.models[0], "Root")].pivot;
    // Ours' own part as a group: the spinner, which nothing rides.
    wem::PlaceResult result;
    const edit::ScenePlaceEdit edit = edit::PlaceGroupEdit(
        document, 0, spinner, edit::PlacementAbout(Vector3f{0, 0, 60}, Vector3f{0, 0, 0}, Quaternion::identity(), 3.0f),
        &result);
    REQUIRE_FALSE(edit.empty());
    CHECK(result.nodesPlaced == 1);
    CHECK(result.verticesPlaced == 0);
    CHECK(edit.meshes.empty());
    CHECK(document.models[0].nodes.nodes[NodeNamed(document.models[0], "Root")].pivot == rootPivot);
}

// ---- The Merger's choices (EDIT_MODE_SCENE_MERGER_PLAN.md P1) ----------------

namespace {

/// The sword with a swing event on its blade, as `SNDxSWNG` fires in Attack.
mdx::Model SwordWithEvent() {
    mdx::Model model = Sword();
    mdx::EventObject swing;
    swing.node = MakeNode("SNDxSWNG", 5, 1);
    swing.eventTrackTimes = {400};
    model.eventObjects.push_back(swing);
    model.pivotPoints.push_back(Vector3f{5, 0, 25});
    return model;
}

/// Options naming every donor node Add, every mesh brought and no clip.
wem::MergeOptions Choosing(const wem::Document& ours, const wem::Document& donor) {
    wem::MergeOptions options;
    options.name = "Sword";
    options.profile = ours.defaultProfile;
    options.nodes.assign(donor.models[0].nodes.size(), wem::MergeNodeAction::Add);
    options.into.assign(donor.models[0].nodes.size(), wem::kInvalidNode);
    options.clips.assign(donor.clips.size(), 0);
    return options;
}

} // namespace

TEST_CASE("Scene Merger: Skip folds a bone's weights into its kept parent", "[scene]") {
    wem::Document ours = Import(Ours());
    const wem::Document donor = Import(Sword());
    wem::MergeOptions options = Choosing(ours, donor);
    const u32 blade = NodeNamed(donor.models[0], "Blade");
    options.nodes[blade] = wem::MergeNodeAction::Skip;
    const wem::MergeResult merged = wem::MergeModel(ours, 0, donor, 0, options);
    REQUIRE(merged.ok);
    const wem::Model& model = ours.models[0];
    const u32 hilt = NodeNamed(model, "Sword Hilt");
    CHECK(merged.nodeOf[blade] == wem::kInvalidNode);
    CHECK(merged.nodeOf[NodeNamed(donor.models[0], "Hilt")] == hilt);
    // Its children hang from the hilt, and its vertices ride it.
    CHECK(model.nodes.nodes[NodeNamed(model, "Sword Glow")].parent == hilt);
    const wem::Mesh& mesh = model.meshes.back();
    for (u32 v = 0; v < mesh.skin.vertexCount(); ++v) {
        REQUIRE(mesh.skin.forVertex(v).size() == 1);
        CHECK(mesh.skin.forVertex(v)[0].bone == hilt);
        CHECK(mesh.skin.forVertex(v)[0].weight == Approx(1.0f));
    }
    CHECK_FALSE(wem::Validate(ours, wem::ValidateLevel::Structural).hasErrors());
}

TEST_CASE("Scene Merger: Into re-points skin, children and clip events to our node", "[scene]") {
    // Our event a node later than the donor's, so a number left alone shows.
    mdx::Model withEvent = Ours();
    mdx::Attachment chest;
    chest.node = MakeNode("Chest Ref", 5, 0);
    withEvent.attachments.push_back(chest);
    mdx::EventObject ownSwing;
    ownSwing.node = MakeNode("SNDxSWNG", 6, 0);
    withEvent.eventObjects.push_back(ownSwing);
    withEvent.pivotPoints.push_back(Vector3f{0, 0, 40});
    withEvent.pivotPoints.push_back(Vector3f{0, 0, 0});
    wem::Document ours = Import(withEvent);
    const wem::Document donor = Import(SwordWithEvent());
    wem::MergeOptions options = Choosing(ours, donor);
    const wem::Model& theirs = donor.models[0];
    const u32 root = NodeNamed(ours.models[0], "Root");
    const u32 ourEvent = NodeNamed(ours.models[0], "SNDxSWNG");
    options.nodes[NodeNamed(theirs, "Hilt")] = wem::MergeNodeAction::Into;
    options.into[NodeNamed(theirs, "Hilt")] = root;
    options.nodes[NodeNamed(theirs, "SNDxSWNG")] = wem::MergeNodeAction::Into;
    options.into[NodeNamed(theirs, "SNDxSWNG")] = ourEvent;
    const u32 attack = ClipNamed(donor, "Attack");
    options.clips[attack] = 1;
    const usize nodes = ours.models[0].nodes.size();

    const wem::MergeResult merged = wem::MergeModel(ours, 0, donor, 0, options);
    REQUIRE(merged.ok);
    const wem::Model& model = ours.models[0];
    // The group, and the blade, glow, spark and flame: the hilt and the event became ours.
    CHECK(model.nodes.size() == nodes + 1 + 4);
    CHECK(merged.nodeOf[NodeNamed(theirs, "Hilt")] == root);
    CHECK(model.nodes.nodes[NodeNamed(model, "Sword Blade")].parent == root);
    const wem::Mesh& mesh = model.meshes.back();
    CHECK(mesh.skin.forVertex(0)[0].bone == root);
    // The hilt's turn in Attack stays behind with it: not a pair.
    for (const wem::AnimChannel& channel : model.animChannels.channels)
        CHECK_FALSE((channel.target.kind == wem::TrackTarget::Kind::Node && channel.target.node == root &&
                     channel.target.channel == wem::Channel::Rotation));
    // Attack's swing fires on our event.
    const wem::Clip& brought = ours.clips[merged.clipOf[attack]];
    REQUIRE(brought.events.size() == 1);
    CHECK(brought.events[0].node == ourEvent);
}

TEST_CASE("Scene Merger: a pair lands the donor's keys on our channel", "[scene]") {
    wem::Document ours = Import(Ours());
    const wem::Document donor = Import(Sword());
    wem::MergeOptions options = Choosing(ours, donor);
    const u32 spine = NodeNamed(ours.models[0], "Spine");
    const u32 hilt = NodeNamed(donor.models[0], "Hilt");
    options.nodes[hilt] = wem::MergeNodeAction::Into;
    options.into[hilt] = spine;
    options.pair.assign(donor.models[0].nodes.size(), 0);
    options.pair[hilt] = 1;
    const u32 attack = ClipNamed(donor, "Attack");
    options.clips[attack] = 1;
    u32 spineTurns = 0;
    u32 spineTurn = 0;
    for (const wem::AnimChannel& channel : ours.models[0].animChannels.channels)
        if (channel.target.kind == wem::TrackTarget::Kind::Node && channel.target.node == spine &&
            channel.target.channel == wem::Channel::Rotation) {
            ++spineTurns;
            spineTurn = channel.id;
        }
    REQUIRE(spineTurns == 1);

    const wem::MergeResult merged = wem::MergeModel(ours, 0, donor, 0, options);
    REQUIRE(merged.ok);
    u32 after = 0;
    for (const wem::AnimChannel& channel : ours.models[0].animChannels.channels)
        after += channel.target.kind == wem::TrackTarget::Kind::Node && channel.target.node == spine &&
                 channel.target.channel == wem::Channel::Rotation;
    CHECK(after == 1);
    const wem::Clip& brought = ours.clips[merged.clipOf[attack]];
    const wem::SubTrack* track = wem::FindSubTrack(brought, spineTurn);
    REQUIRE(track != nullptr);
    CHECK(track->times.size() >= 2);
}

TEST_CASE("Scene Merger: a brought clip is windowless, named, and keeps its events", "[scene]") {
    wem::Document ours = Import(Ours());
    const wem::Document donor = Import(SwordWithEvent());
    wem::MergeOptions options = Choosing(ours, donor);
    options.keepName.assign(donor.models[0].nodes.size(), 0);
    options.keepName[NodeNamed(donor.models[0], "SNDxSWNG")] = 1;
    const u32 attack = ClipNamed(donor, "Attack");
    options.clips[attack] = 1;
    options.clipNames.assign(donor.clips.size(), std::string());
    options.clipNames[attack] = "Swing";
    const wem::MergeResult merged = wem::MergeModel(ours, 0, donor, 0, options);
    REQUIRE(merged.ok);
    CHECK(merged.clips == 1);
    CHECK(merged.clipsLeft == 0);
    CHECK(merged.loops == 0);
    const u32 swing = ClipNamed(ours, "Swing");
    CHECK(merged.clipOf[attack] == swing);
    const wem::Clip& clip = ours.clips[swing];
    CHECK(clip.model == 0);
    CHECK_FALSE(wem::IsGlobalLoop(clip));
    CHECK_FALSE(wem::KeepsWindow(clip));
    CHECK(clip.duration == Approx(0.8f));
    // The event keeps its code, and fires on it.
    const u32 event = NodeNamed(ours.models[0], "SNDxSWNG");
    REQUIRE(clip.events.size() == 1);
    CHECK(clip.events[0].node == event);
    // Laid after ours on export, not over Stand.
    const mdx::Model exported = Export(ours);
    const wem::MdxExportMap map = wem::MdxExportMapOf(ours, 0, ours.defaultProfile);
    const mdx::Sequence& laid = exported.sequences[map.clipSequence[swing]];
    for (const mdx::Sequence& sequence : exported.sequences)
        if (&sequence != &laid)
            CHECK((laid.intervalStart > sequence.intervalEnd || laid.intervalEnd < sequence.intervalStart));
}

TEST_CASE("Scene Merger: a channel only a left-behind clip keyed is not added", "[scene]") {
    wem::Document ours = Import(Ours());
    const wem::Document donor = Import(Sword());
    const wem::MergeResult merged = wem::MergeModel(ours, 0, donor, 0, Choosing(ours, donor));
    REQUIRE(merged.ok);
    const u32 hilt = NodeNamed(ours.models[0], "Sword Hilt");
    for (const wem::AnimChannel& channel : ours.models[0].animChannels.channels)
        CHECK_FALSE((channel.target.kind == wem::TrackTarget::Kind::Node && channel.target.node == hilt));
    // No loop asked for, none brought.
    CHECK(merged.loops == 0);
}

TEST_CASE("Scene Merger: once chosen, a camera stays one unless asked", "[scene]") {
    mdx::Model withCamera = Sword();
    mdx::Camera camera;
    camera.name = "Portrait";
    camera.position = Vector3f{100, 0, 30};
    camera.targetPosition = Vector3f{0, 0, 30};
    camera.fieldOfView = 0.9f;
    withCamera.cameras.push_back(camera);
    const wem::Document donor = Import(withCamera);
    const u32 shot = NodeNamed(donor.models[0], "Portrait");
    REQUIRE(donor.models[0].nodes.nodes[shot].kind == wem::NodeKind::Camera);
    {
        wem::Document ours = Import(Ours());
        wem::MergeOptions options = Choosing(ours, donor);
        options.asHelper.assign(donor.models[0].nodes.size(), 0);
        const wem::MergeResult merged = wem::MergeModel(ours, 0, donor, 0, options);
        REQUIRE(merged.ok);
        CHECK(ours.models[0].nodes.nodes[merged.nodeOf[shot]].kind == wem::NodeKind::Camera);
    }
    {
        wem::Document ours = Import(Ours());
        wem::MergeOptions options = Choosing(ours, donor);
        options.asHelper.assign(donor.models[0].nodes.size(), 0);
        options.asHelper[shot] = 1;
        const wem::MergeResult merged = wem::MergeModel(ours, 0, donor, 0, options);
        REQUIRE(merged.ok);
        CHECK(ours.models[0].nodes.nodes[merged.nodeOf[shot]].kind == wem::NodeKind::Helper);
    }
}

TEST_CASE("Scene Merger: a mesh left out takes its unused slot and material with it", "[scene]") {
    wem::Document ours = Import(Ours());
    const wem::Document donor = Import(Sword());
    wem::MergeOptions options = Choosing(ours, donor);
    options.meshes.assign(donor.models[0].meshes.size(), 0);
    const usize slots = ours.models[0].materialSlots.size();
    std::vector<usize> materials;
    for (const wem::ProfileMaterialSet& set : ours.models[0].profileSets)
        materials.push_back(set.materials.size());
    const usize meshes = ours.models[0].meshes.size();
    const wem::MergeResult merged = wem::MergeModel(ours, 0, donor, 0, options);
    REQUIRE(merged.ok);
    CHECK(ours.models[0].meshes.size() == meshes);
    CHECK(merged.meshOf[0] == wem::kInvalidIndex);
    CHECK(ours.models[0].materialSlots.size() == slots);
    for (usize s = 0; s < materials.size(); ++s)
        CHECK(ours.models[0].profileSets[s].materials.size() == materials[s]);
}

TEST_CASE("Scene Merger: the group hangs from our node when asked", "[scene]") {
    wem::Document ours = Import(Ours());
    const wem::Document donor = Import(Sword());
    wem::MergeOptions options = Choosing(ours, donor);
    const u32 spine = NodeNamed(ours.models[0], "Spine");
    options.groupParent = spine;
    const wem::MergeResult merged = wem::MergeModel(ours, 0, donor, 0, options);
    REQUIRE(merged.ok);
    CHECK(ours.models[0].nodes.nodes[merged.group].parent == spine);
}

TEST_CASE("Scene Rescaler restates every length, a PopcornFX emitter's frame included", "[scene]") {
    wem::Document document = Import(Ours());
    const wem::ProfileId profile = document.defaultProfile;
    const u32 walk = ClipNamed(document, "Walk");
    const u32 stand = ClipNamed(document, "Stand");
    const std::vector<Vector3f> rest = Skinned(document, {walk, 600, 200});
    const f32 width = Payload(document.models[0], "Dust", &wem::Wc3ParticleEmitter2Payload::width);
    const f32 walkScale = RowLength(RenderedFrame(document, "Aura", walk, 1000, 0), 0);

    edit::EditSession session(document, profile);
    const std::vector<u8> before = Bytes(session.Document());
    wem::SceneRescaleResult result;
    edit::SceneImageEdit step = edit::RescaleSceneEdit(session.Document(), 0, 3.0f, &result);
    REQUIRE_FALSE(step.empty());
    CHECK(result.framesScaled == 1);
    REQUIRE(session.Commit(std::move(step)));
    const wem::Document& scaled = session.Document();

    const std::vector<Vector3f> after = Skinned(scaled, {walk, 600, 200});
    REQUIRE(after.size() == rest.size());
    for (u32 v = 0; v < after.size(); ++v)
        CHECK(Near(after[v], rest[v] * 3.0f, 1e-3f));
    CHECK(Payload(scaled.models[0], "Dust", &wem::Wc3ParticleEmitter2Payload::width) == Approx(width * 3.0f));
    // The aura's keys grew, and Stand, which keyed none, got one at 3.
    CHECK(RowLength(RenderedFrame(scaled, "Aura", walk, 1000, 0), 0) == Approx(walkScale * 3.0f).margin(1e-4));
    CHECK(RowLength(RenderedFrame(scaled, "Aura", stand, 500, 0), 0) == Approx(3.0f).margin(1e-4));

    const std::vector<u8> rescaled = Bytes(session.Document());
    REQUIRE(session.Undo());
    CHECK(Bytes(session.Document()) == before);
    REQUIRE(session.Redo());
    CHECK(Bytes(session.Document()) == rescaled);
}

TEST_CASE("Scene Merger's merge undoes through the session to the byte", "[scene]") {
    wem::Document document = Import(Ours());
    const wem::ProfileId profile = document.defaultProfile;
    edit::EditSession session(std::move(document), profile);
    const std::vector<u8> before = Bytes(session.Document());
    const u32 clips = session.ClipNumbering();
    const u32 meshes = session.MeshNumbering();

    wem::MergeOptions options;
    options.name = "Sword";
    options.profile = profile;
    wem::MergeResult result;
    edit::SceneImageEdit step = edit::MergeSceneEdit(session.Document(), 0, Import(Sword()), 0, options, &result);
    REQUIRE_FALSE(step.empty());
    CHECK(step.addsNodes);
    CHECK(step.addsMeshes);
    CHECK(step.addsMaterials);
    CHECK(step.addsClips);
    REQUIRE(session.Commit(std::move(step)));
    CHECK(session.ClipNumbering() != clips);
    CHECK(session.MeshNumbering() != meshes);
    const std::vector<u8> merged = Bytes(session.Document());
    session.Selection().Set(result.group + 1);

    REQUIRE(session.Undo());
    CHECK(Bytes(session.Document()) == before);
    // The merged node it had selected is not there any more.
    CHECK(session.Selection().Empty());
    REQUIRE(session.Redo());
    CHECK(Bytes(session.Document()) == merged);
}

// ---- Explicit rigs: StarCraft II and Heroes (EDIT_MODE_SC2_SCENE_TOOLS_DESIGN.md §6) ----

namespace {

/// @p document on an explicit rig, as the Workshop restates a donor for a
/// StarCraft II model.
wem::Document Explicit(wem::Document document) {
    REQUIRE(wem::RetargetSkeleton(document, wem::ProfileId::Sc2).ok);
    for (const wem::Model& model : document.models)
        REQUIRE(model.nodes.rig == wem::RigConvention::ExplicitBind);
    return document;
}

/// @p document as a StarCraft II model: an explicit rig, its one set StarCraft II's.
wem::Document AsStarCraft(wem::Document document) {
    document = Explicit(std::move(document));
    REQUIRE(wem::DeriveProfile(document, document.defaultProfile, wem::ProfileId::Sc2).ok);
    for (wem::Model& model : document.models) {
        std::erase_if(model.profileSets,
                      [](const wem::ProfileMaterialSet& set) { return set.profile != wem::ProfileId::Sc2; });
        for (wem::Mesh& mesh : model.meshes)
            for (wem::MeshSection& section : mesh.sections)
                section.profiles = wem::ProfileBit(wem::ProfileId::Sc2);
    }
    document.profiles = {wem::ProfileId::Sc2};
    document.defaultProfile = wem::ProfileId::Sc2;
    return document;
}

wem::MergeResult MergeInto(wem::Document& ours, wem::Document donor, const std::string& name = "Sword") {
    wem::MergeOptions options;
    options.name = name;
    options.profile = ours.defaultProfile;
    return wem::MergeModel(ours, 0, std::move(donor), 0, options);
}

Matrix44f PlacementMatrix(const wem::Placement& placement) {
    return wem::ToMatrix(wem::Transform{placement.translation, placement.rotation,
                                        Vector3f{placement.scale, placement.scale, placement.scale}});
}

} // namespace

TEST_CASE("Scene Merger places a group on an explicit rig exactly, adding no key", "[scene][sc2]") {
    wem::Document document = Explicit(Import(Ours()));
    const wem::MergeResult merged = MergeInto(document, Explicit(Import(Sword())));
    REQUIRE(merged.ok);
    // A bind with shear in it, which no TRS holds: the placement corrects the
    // bind by a product, so it stays exact.
    wem::Node& blade = document.models[0].nodes.nodes[NodeNamed(document.models[0], "Sword Blade")];
    REQUIRE_FALSE(blade.poseMatrices.empty());
    Matrix44f shear = Matrix44f::identity();
    shear.data[1][0] = 0.2f;
    blade.poseMatrices[0] = shear * blade.poseMatrices[0];

    const u32 walk = ClipNamed(document, "Walk");
    const u32 stand = ClipNamed(document, "Stand");
    const std::vector<edit::PoseTime> times = {
        {walk, 0, 0}, {walk, 400, 120}, {walk, 1000, 350}, {stand, 300, 610}, {stand, 1000, 0}};
    std::vector<std::vector<Vector3f>> before;
    for (const edit::PoseTime& when : times)
        before.push_back(Skinned(document, when));
    const usize channels = document.models[0].animChannels.channels.size();
    usize keys = 0;
    for (const wem::Clip& clip : document.clips)
        for (const wem::SubTrackContainer& container : clip.containers)
            for (const wem::SubTrack& track : container.subTracks)
                keys += track.times.size();
    const std::vector<u8> unplaced = Bytes(document);

    const Quaternion turn = Quaternion::from_axis_angle(Vector3f{0, 0, 1}, kPi * 0.5f);
    const wem::Placement placement = edit::PlacementAbout(
        edit::GroupOrigin(document.models[0].nodes, merged.group), Vector3f{30, -10, 5}, turn, 2.0f);
    wem::PlaceResult result;
    const edit::ScenePlaceEdit edit = edit::PlaceGroupEdit(document, 0, merged.group, placement, &result);
    REQUIRE_FALSE(edit.empty());
    CHECK(result.nodesPlaced == merged.nodes + 1);
    CHECK(result.approximated == 0);
    CHECK(result.keysAdded == 0);
    CHECK(result.framesTurned == 0);
    CHECK(document.models[0].animChannels.channels.size() == channels);
    usize keysAfter = 0;
    for (const wem::Clip& clip : document.clips)
        for (const wem::SubTrackContainer& container : clip.containers)
            for (const wem::SubTrack& track : container.subTracks)
                keysAfter += track.times.size();
    CHECK(keysAfter == keys);
    // No node carries the scale.
    for (const wem::Node& node : document.models[0].nodes.nodes)
        CHECK(Near(node.local.scale, Vector3f{1, 1, 1}, 1e-5f));

    const u32 ours = static_cast<u32>(document.models[0].meshes.front().vertexCount());
    for (usize t = 0; t < times.size(); ++t) {
        const std::vector<Vector3f> after = Skinned(document, times[t]);
        REQUIRE(after.size() == before[t].size());
        for (u32 v = 0; v < after.size(); ++v) {
            INFO("time " << t << " vertex " << v);
            if (v < ours)
                CHECK(after[v] == before[t][v]);
            else
                CHECK(Near(after[v], placement.point(before[t][v]), 2e-3f));
        }
    }
    // The group's helper stands where the placement put it.
    CHECK(Near(edit::GroupOrigin(document.models[0].nodes, merged.group),
               placement.point(Vector3f{0, 0, 0}), 1e-4f));

    const std::vector<u8> placed = Bytes(document);
    edit::Undo(document, edit, 0);
    CHECK(Bytes(document) == unplaced);
    edit::Redo(document, edit, 0);
    CHECK(Bytes(document) == placed);
}

TEST_CASE("Scene Merger places a group under a moving node of ours in that node's frame", "[scene][sc2]") {
    wem::Document document = Explicit(Import(Ours()));
    const u32 spine = NodeNamed(document.models[0], "Spine");
    wem::MergeOptions options;
    options.name = "Sword";
    options.profile = document.defaultProfile;
    options.groupParent = spine;
    const wem::MergeResult merged = wem::MergeModel(document, 0, Explicit(Import(Sword())), 0, options);
    REQUIRE(merged.ok);

    const u32 walk = ClipNamed(document, "Walk");
    const std::vector<edit::PoseTime> times = {{walk, 0, 0}, {walk, 500, 120}, {walk, 1000, 350}};
    std::vector<std::vector<Vector3f>> before;
    for (const edit::PoseTime& when : times)
        before.push_back(Skinned(document, when));

    const Quaternion turn = Quaternion::from_axis_angle(Vector3f{1, 0, 0}, 0.7f);
    const wem::Placement placement = edit::PlacementAbout(
        edit::GroupOrigin(document.models[0].nodes, merged.group), Vector3f{4, 2, -3}, turn, 0.5f);
    wem::PlaceResult result;
    REQUIRE_FALSE(edit::PlaceGroupEdit(document, 0, merged.group, placement, &result).empty());

    // In the spine's frame at rest the group moved by the placement, and it
    // rides the spine's motion from there: `F_p⁻¹ · Q · F_p` at every key.
    const wem::NodeTree& tree = document.models[0].nodes;
    const Matrix44f rest = Matrix44f::inverse(tree.inverseBindMatrix(spine));
    const Matrix44f q = rest * PlacementMatrix(placement) * Matrix44f::inverse(rest);
    const u32 ours = static_cast<u32>(document.models[0].meshes.front().vertexCount());
    for (usize t = 0; t < times.size(); ++t) {
        const std::vector<Matrix44f> skin = edit::PoseAt(document, 0, times[t]);
        const Matrix44f frame = rest * skin[spine];
        const Matrix44f moved = Matrix44f::inverse(frame) * q * frame;
        const std::vector<Vector3f> after = Skinned(document, times[t]);
        for (u32 v = ours; v < after.size(); ++v) {
            INFO("time " << t << " vertex " << v);
            CHECK(Near(after[v], transform_point(before[t][v], moved), 2e-3f));
        }
    }
}

TEST_CASE("Scene Merger on explicit rigs keeps our bone numbers and record order", "[scene][sc2]") {
    wem::Document ours = Explicit(Import(Ours()));
    std::vector<std::string> names;
    for (const wem::Node& node : ours.models[0].nodes.nodes)
        names.push_back(node.name);
    ours.models[0].nodes.nodes[NodeNamed(ours.models[0], "Dust")].native.set(wem::kNodeM3Place, 0);

    // A donor whose root is stored after its child, as a file need not order them.
    wem::Document donor = Explicit(Import(Sword()));
    wem::NodeTree& tree = donor.models[0].nodes;
    wem::Node grip;
    grip.name = "Grip";
    grip.kind = wem::NodeKind::Helper;
    grip.resetPayloadForKind();
    grip.poseMatrices.assign(1, Matrix44f::identity());
    grip.poses.assign(1, wem::Transform::identity());
    const u32 hilt = NodeNamed(donor.models[0], "Hilt");
    const u32 gripAt = tree.add(std::move(grip));
    tree.nodes[hilt].parent = gripAt;
    REQUIRE_FALSE(tree.parentsPrecedeChildren());
    tree.nodes[NodeNamed(donor.models[0], "Spark")].native.set(wem::kNodeM3Place, 0);
    tree.nodes[NodeNamed(donor.models[0], "Glow")].native.set(wem::kNodeM3Place, 1);

    const wem::MergeResult merged = MergeInto(ours, std::move(donor));
    REQUIRE(merged.ok);
    const wem::Model& model = ours.models[0];
    CHECK(model.nodes.parentsPrecedeChildren());
    for (u32 n = 0; n < names.size(); ++n)
        CHECK(model.nodes.nodes[n].name == names[n]);
    CHECK(NodeNamed(model, "Sword Grip") < NodeNamed(model, "Sword Hilt"));
    // Its records after ours, in its own order.
    const i64 dust = model.nodes.nodes[NodeNamed(model, "Dust")].native.value(wem::kNodeM3Place, -1);
    const i64 spark = model.nodes.nodes[NodeNamed(model, "Sword Spark")].native.value(wem::kNodeM3Place, -1);
    const i64 glow = model.nodes.nodes[NodeNamed(model, "Sword Glow")].native.value(wem::kNodeM3Place, -1);
    CHECK(spark > dust);
    CHECK(glow == spark + 1);
}

TEST_CASE("Scene Merger into a StarCraft II model follows its meshes, gates and units", "[scene][sc2]") {
    wem::Document ours = AsStarCraft(Import(Ours()));
    const usize meshBase = ours.models[0].meshes.size();
    // Our channel takes the id the donor's light range stream is named by.
    constexpr u32 kRange = 0x6B72DE65u;
    {
        wem::AnimChannel own;
        own.id = kRange;
        own.target.kind = wem::TrackTarget::Kind::Node;
        own.target.node = 0;
        own.target.channel = wem::Channel::Visibility;
        own.valueType = wem::geom::AttrType::F32;
        ours.models[0].animChannels.add(own);
    }

    wem::Document donor = Explicit(Import(Sword()));
    wem::Model& their = donor.models[0];
    // A mesh-shaped StarCraft II emitter on the blade's mesh, and a shadow
    // box whose length a native stream keys.
    wem::Node& spark = their.nodes.nodes[NodeNamed(their, "Spark")];
    spark.kind = wem::NodeKind::Sc2ParticleEmitter;
    spark.resetPayloadForKind();
    std::get<wem::Sc2ParticleEmitterPayload>(spark.payload).shapeSections = {wem::Sc2ShapeSection(0, 0)};
    wem::native::M3ShadowBox box;
    box.length.animId = kRange;
    their.nodes.nodes[NodeNamed(their, "Blade")].sc2ShadowBox = box;
    wem::AnimChannel stream;
    stream.id = kRange;
    stream.target.kind = wem::TrackTarget::Kind::Native;
    stream.target.sub = 5;
    stream.valueType = wem::geom::AttrType::F32;
    stream.initValue.resize(sizeof(f32));
    their.animChannels.add(stream);
    // Its Attack walks at Warcraft III's 180.
    const u32 attack = ClipNamed(donor, "Attack");
    wem::SetClipMoveSpeed(donor.clips[attack], 180.0f);

    wem::MergeOptions options;
    options.name = "Sword";
    options.profile = wem::ProfileId::Sc2;
    options.clips.assign(donor.clips.size(), 0);
    options.clips[attack] = 1;
    options.nodes.assign(their.nodes.size(), wem::MergeNodeAction::Add);
    const wem::MergeResult merged = wem::MergeModel(ours, 0, std::move(donor), 0, options);
    REQUIRE(merged.ok);
    const wem::Model& model = ours.models[0];

    // The emitter points at the merged mesh, not at ours.
    const auto& particle =
        std::get<wem::Sc2ParticleEmitterPayload>(model.nodes.nodes[NodeNamed(model, "Sword Spark")].payload);
    REQUIRE(particle.shapeSections.size() == 1);
    CHECK(wem::Sc2ShapeSectionMesh(particle.shapeSections[0]) == meshBase);
    // A section with no gate gates on the group's helper.
    REQUIRE(model.meshes.size() == meshBase + 1);
    CHECK(model.meshes.back().sections.front().native.value(wem::kSectionVisibilityNode, wem::kSectionAlwaysDrawn) ==
          static_cast<i64>(merged.group));
    // The stream whose id was ours is renamed, and its record with it.
    const wem::Node& blade = model.nodes.nodes[NodeNamed(model, "Sword Blade")];
    REQUIRE(blade.sc2ShadowBox.has_value());
    const u32 renamed = blade.sc2ShadowBox->length.animId;
    CHECK(renamed != kRange);
    const wem::AnimChannel* moved = model.animChannels.find(renamed);
    REQUIRE(moved != nullptr);
    CHECK(moved->target.kind == wem::TrackTarget::Kind::Native);
    // The speed is stated at Warcraft III's scale in both games.
    REQUIRE(merged.clipOf[attack] < ours.clips.size());
    CHECK(wem::ClipMoveSpeed(ours.clips[merged.clipOf[attack]]) == Approx(180.0f));
}

TEST_CASE("Scene Merger between StarCraft II models points a composite at our slots", "[scene][sc2]") {
    wem::Document ours = AsStarCraft(Import(Ours()));
    wem::Document donor = AsStarCraft(Import(Sword()));
    // The sword's material made a composite of its own slot.
    wem::ProfileMaterialSet& set = donor.models[0].profileSets.front();
    REQUIRE_FALSE(set.materials.empty());
    wem::native::M3Material block;
    block.kind = wem::native::M3MaterialKind::Composite;
    wem::native::M3Composite composite;
    composite.sections.push_back(wem::native::M3CompositeSection{0, {}});
    block.body = composite;
    set.materials.front().SetNativeAuthoritative(block);

    const wem::MergeResult merged = MergeInto(ours, std::move(donor));
    REQUIRE(merged.ok);
    const wem::Model& model = ours.models[0];
    const u32 slot = model.meshes.back().sections.front().materialSlot;
    const wem::ProfileMaterialSet* ourSet = model.setFor(wem::ProfileId::Sc2);
    REQUIRE(ourSet != nullptr);
    const u32 material = ourSet->slotBindings[slot].byLook[ourSet->defaultLook];
    const auto* merged3 = std::get_if<wem::native::M3Material>(&ourSet->materials[material].Native());
    REQUIRE(merged3 != nullptr);
    const auto* sections = std::get_if<wem::native::M3Composite>(&merged3->body);
    REQUIRE(sections != nullptr);
    CHECK(sections->sections.front().materialIndex == slot);
}

// By hand, on real files (`[.scene-corpus]`): WDX_SCENE_HOST merged with
// WDX_SCENE_DONOR, each read as the Workshop reads a model. Says what came
// over -- every texture with what names it -- and holds the result to the
// structural rules and the `.mdx` export.
TEST_CASE("Scene Merger merges real files", "[.scene-corpus]") {
    const char* host = std::getenv("WDX_SCENE_HOST");
    const char* donor = std::getenv("WDX_SCENE_DONOR");
    if (!host || !*host || !donor || !*donor)
        SKIP("set WDX_SCENE_HOST and WDX_SCENE_DONOR");
    const edit::DonorModel ours = edit::LoadDonorModel(host, nullptr, false);
    const edit::DonorModel theirs = edit::LoadDonorModel(donor, nullptr, false);
    REQUIRE(ours.ok());
    REQUIRE(theirs.ok());
    wem::Document document = *ours.document;
    const u32 textures = static_cast<u32>(document.textures.size());
    wem::MergeOptions options;
    options.name = theirs.name;
    options.profile = document.defaultProfile;
    const wem::MergeResult merged = wem::MergeModel(document, ours.model, *theirs.document, theirs.model, options);
    for (const wem::Diagnostic& d : merged.diagnostics.all())
        std::printf("  [%d] %s\n", static_cast<int>(d.severity), d.message.c_str());
    REQUIRE(merged.ok);
    std::printf("merged %s: %u nodes, %u meshes, %u slots, %u textures, %u loops, %u left, %u demoted, %u derived, x%g\n",
                theirs.name.c_str(), merged.nodes, merged.meshes, merged.slots, merged.textures, merged.loops,
                merged.clipsLeft, merged.nodesDemoted, merged.setsDerived, static_cast<double>(merged.unitScale));
    for (u32 t = textures; t < document.textures.size(); ++t) {
        const wem::TextureReferencerCount users = wem::CountTextureReferencers(document, t);
        std::printf("  texture %u %s: %u layers, %u emitters\n", t, document.textures[t].path.c_str(),
                    users.materialLayers, users.payloadLinks);
        CHECK(users.total() > 0);
    }
    const wem::Model& model = document.models[ours.model];
    for (const wem::ProfileMaterialSet& set : model.profileSets)
        for (const wem::Mesh& mesh : std::span(model.meshes).subspan(model.meshes.size() - merged.meshes))
            for (const wem::MeshSection& section : mesh.sections)
                CHECK(set.slotBindings[section.materialSlot].bound(0));
    CHECK_FALSE(wem::Validate(document, wem::ValidateLevel::Structural).hasErrors());
    wem::MdxConverter converter;
    CHECK(converter.toMdx(document, document.defaultProfile).ok());
}
