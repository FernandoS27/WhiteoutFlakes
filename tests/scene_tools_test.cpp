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

namespace {

constexpr f32 kPi = 3.14159265f;

template <class T>
mdx::Track<T> MakeTrack(std::vector<u32> times, std::vector<T> keys, u32 global = 0xFFFFFFFFu) {
    mdx::Track<T> track;
    track.isUsed = true;
    track.interpolationType = mdx::InterpolationType::Linear;
    track.keyCount = times.size();
    track.timestamps = std::move(times);
    track.keys_data = std::move(keys);
    track.globalSequenceId = global;
    return track;
}

mdx::Node MakeNode(const std::string& name, u32 id, u32 parent) {
    mdx::Node node;
    node.name = name;
    node.objectId = id;
    node.parentId = parent;
    return node;
}

/// One geoset of @p positions, each bound to the bone of @p bones (object ids)
/// at the same index, fanned into triangles.
mdx::Geoset Geoset(const std::string& name, const std::vector<Vector3f>& positions, const std::vector<u32>& bones,
                   u32 material) {
    mdx::Geoset geoset;
    geoset.lodName = name;
    geoset.vertexPositions = positions;
    std::vector<Vector2f> uv;
    for (usize v = 0; v < positions.size(); ++v) {
        geoset.vertexNormals.push_back(Vector3f{0, 0.6f, 0.8f});
        uv.push_back(Vector2f{static_cast<f32>(v) * 0.1f, 0.5f});
    }
    geoset.textureCoordinateSets.push_back(uv);
    for (u16 v = 1; v + 1 < positions.size(); ++v)
        geoset.faces.insert(geoset.faces.end(), {0, v, static_cast<u16>(v + 1)});
    std::vector<u32> distinct = bones;
    std::sort(distinct.begin(), distinct.end());
    distinct.erase(std::unique(distinct.begin(), distinct.end()), distinct.end());
    for (const u32 bone : distinct) {
        geoset.matrixGroups.push_back(1);
        geoset.matrixIndices.push_back(bone);
    }
    for (const u32 bone : bones)
        geoset.vertexGroups.push_back(static_cast<u8>(std::find(distinct.begin(), distinct.end(), bone) - distinct.begin()));
    geoset.materialId = material;
    return geoset;
}

void Texture(mdx::Model& model, const std::string& file) {
    mdx::Texture texture;
    texture.fileName = file;
    model.textures.push_back(texture);
    mdx::Material material;
    mdx::Layer layer;
    layer.filterMode = mdx::Layer::FilterMode::None;
    layer.textureId = static_cast<u32>(model.textures.size() - 1);
    layer.textureAnimationId = 0xFFFFFFFF;
    material.layers.push_back(layer);
    model.materials.push_back(material);
}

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

wem::Document Import(const mdx::Model& model) {
    wem::MdxConverter converter;
    wem::Result<wem::Document> result = converter.fromMdx(model);
    REQUIRE(result.ok());
    wem::Document document = std::move(*result.value);
    for (wem::Model& m : document.models)
        wem::EnsureRig(m);
    return document;
}

mdx::Model Export(const wem::Document& document) {
    wem::MdxConverter converter;
    wem::Result<mdx::Model> result = converter.toMdx(document, document.defaultProfile);
    REQUIRE(result.ok());
    return std::move(*result.value);
}

std::vector<u8> Bytes(const wem::Document& document) {
    wem::Writer writer;
    return writer.write(document);
}

u32 NodeNamed(const wem::Model& model, const std::string& name) {
    for (u32 n = 0; n < model.nodes.size(); ++n)
        if (model.nodes.nodes[n].name == name)
            return n;
    FAIL("no node named " << name);
    return wem::kInvalidNode;
}

u32 ClipNamed(const wem::Document& document, const std::string& name) {
    for (u32 c = 0; c < document.clips.size(); ++c)
        if (document.clips[c].name == name)
            return c;
    FAIL("no clip named " << name);
    return wem::kInvalidIndex;
}

/// Every vertex of every mesh, skinned by the sampler at @p when.
std::vector<Vector3f> Skinned(const wem::Document& document, const edit::PoseTime& when) {
    const std::vector<Matrix44f> skin = edit::PoseAt(document, 0, when);
    std::vector<Vector3f> out;
    for (const wem::Mesh& mesh : document.models[0].meshes) {
        const std::span<const Vector3f> positions =
            mesh.attributes.get<const Vector3f>(wem::geom::names::kPosition, wem::geom::Domain::Vertex);
        const std::vector<u32> owners = wem::VertexOwners(mesh);
        for (u32 v = 0; v < positions.size(); ++v) {
            Vector3f sum{0, 0, 0};
            f32 total = 0.0f;
            if (!mesh.skin.empty() && v < mesh.skin.vertexCount() && !mesh.skin.forVertex(v).empty()) {
                for (const wem::geom::Influence& influence : mesh.skin.forVertex(v)) {
                    sum = sum + transform_point(positions[v], skin[influence.bone]) * influence.weight;
                    total += influence.weight;
                }
                out.push_back(sum * (1.0f / total));
            } else {
                out.push_back(owners[v] < skin.size() ? transform_point(positions[v], skin[owners[v]]) : positions[v]);
            }
        }
    }
    return out;
}

bool Near(const Vector3f& a, const Vector3f& b, f32 tolerance) {
    return std::abs(a.x - b.x) <= tolerance && std::abs(a.y - b.y) <= tolerance && std::abs(a.z - b.z) <= tolerance;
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
    REQUIRE(session.Commit(edit::EditStep{std::move(step)}));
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
    REQUIRE(session.Commit(edit::EditStep{std::move(step)}));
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
