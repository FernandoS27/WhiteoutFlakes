// ============================================================================
// A8 — the live mesh (EDIT_MODE_ANIMATIONS_DESIGN.md §5.5, §14).
//
// During a key drag the actor is not rebuilt: the host hands the renderer each
// dragged root's posed matrix as a `replace` override, and the hierarchy of
// the model it already has composes the rest from there. That is only honest
// if it shows what the rebuild will: the pre-commit export's hierarchy, with
// the override, must equal the committed export's, node for node. And the
// override has to land on the right node, which is `MdxExportMap`'s job.
//
// Device-free: `toMdx` and `MdxHierarchy` are the renderer's own arithmetic.
// ============================================================================

#include "edit/anim_key_write.h"
#include "edit/anim_sample.h"
#include "edit/pose_feed.h"
#include "io/mdx_animation.h"

#include <whiteout/models/mdx/structures.h>
#include <whiteout/models/wem/converters.h>

#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <cstring>
#include <string>
#include <vector>

using namespace whiteout;
using namespace whiteout::flakes;
namespace wem = ::whiteout::models::wem;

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

mdx::Node MakeNode(const std::string& name, u32 objectId, u32 parent, u32 flags = 0) {
    mdx::Node node;
    node.name = name;
    node.objectId = objectId;
    node.parentId = parent;
    node.flags = static_cast<mdx::Node::NodeFlag>(flags);
    return node;
}

/// Stand [0,1000] and Walk [2000,3000]: a root turned and scaled through both;
/// under it a plain child and one that does not inherit translation, each
/// keyed in Walk, and a grandchild under each so the override has children
/// to carry.
mdx::Model Rig() {
    mdx::Model model;
    model.version = 800;
    model.modelName = "a8";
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

    mdx::Bone root;
    root.node = MakeNode("root", 0, mdx::Node::NO_PARENT);
    root.node.translationTracks = MakeTrack<Vector3f>(mdx::InterpolationType::Linear, {0, 1000, 2000, 3000},
                                                      {Vector3f{0, 0, 0}, Vector3f{5, 0, 2}, Vector3f{0, 3, 0},
                                                       Vector3f{-4, 1, 6}});
    const Quaternion a = Quaternion::from_axis_angle(Vector3f{0, 0, 1}, 0.6f);
    const Quaternion b = Quaternion::from_axis_angle(Vector3f{0.3f, 0.8f, 0.52f}.normalized(), 1.1f);
    root.node.rotationTracks = MakeTrack<Quaternion>(mdx::InterpolationType::Linear, {0, 1000, 2000, 3000}, {a, b, a, b});
    root.node.scalingTracks = MakeTrack<Vector3f>(mdx::InterpolationType::Linear, {0, 1000, 2000, 3000},
                                                  {Vector3f{1.5f, 1.5f, 1.5f}, Vector3f{1.2f, 1.2f, 1.2f},
                                                   Vector3f{1.5f, 1.5f, 1.5f}, Vector3f{1.2f, 1.2f, 1.2f}});
    model.bones.push_back(root);
    using NF = mdx::Node::NodeFlag;
    const std::vector<std::pair<const char*, u32>> children = {
        {"plain", 0u}, {"no_t", static_cast<u32>(NF::DontInheritTranslation)}};
    u32 id = 1;
    for (const auto& [name, flags] : children) {
        mdx::Bone bone;
        bone.node = MakeNode(name, id, 0, flags);
        bone.node.translationTracks = MakeTrack<Vector3f>(
            mdx::InterpolationType::Hermite, {2000, 2600, 3000},
            {Vector3f{0, 0, 0}, Vector3f{1, 0, 0}, Vector3f{1, 0, 0}, Vector3f{2, 1, 0}, Vector3f{0, 1, 0},
             Vector3f{0, 1, 0}, Vector3f{0, 0, 3}, Vector3f{0, 0, 1}, Vector3f{0, 0, 1}});
        model.bones.push_back(bone);
        ++id;
    }
    for (const u32 parent : {1u, 2u}) {
        mdx::Bone tip;
        tip.node = MakeNode(parent == 1 ? "plain_tip" : "no_t_tip", id++, parent);
        tip.node.rotationTracks =
            MakeTrack<Quaternion>(mdx::InterpolationType::Linear, {2000, 3000},
                                  {Quaternion{0, 0, 0, 1}, Quaternion::from_axis_angle(Vector3f{1, 0, 0}, 0.8f)});
        model.bones.push_back(tip);
    }
    model.pivotPoints = {Vector3f{1, 2, 3}, Vector3f{10, 0, 20}, Vector3f{-6, 4, 30}, Vector3f{12, 1, 35},
                         Vector3f{-8, 6, 40}};
    return model;
}

wem::Document Import() {
    wem::MdxConverter converter;
    wem::Result<wem::Document> result = converter.fromMdx(Rig());
    REQUIRE(result.ok());
    return std::move(*result.value);
}

mdx::Model Export(const wem::Document& document) {
    wem::MdxConverter converter;
    wem::Result<mdx::Model> result = converter.toMdx(document, document.defaultProfile);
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

bool Close(const Matrix44f& a, const Matrix44f& b, f32 eps) {
    for (i32 r = 0; r < 4; ++r)
        for (i32 c = 0; c < 4; ++c) {
            const f32 scale = std::max(1.0f, std::max(std::abs(a.data[r][c]), std::abs(b.data[r][c])));
            if (std::abs(a.data[r][c] - b.data[r][c]) > eps * scale)
                return false;
        }
    return true;
}

/// @p document's export, evaluated as the renderer does at @p ms of @p clip,
/// with @p overrides; and the map that names its nodes.
struct Evaluated {
    std::vector<Matrix44f> all;
    io::MdxHierarchy hierarchy;
    wem::MdxExportMap map;
};
Evaluated Evaluate(const wem::Document& document, u32 clip, u32 ms,
                   std::span<const NodeOverride> overrides = {}) {
    Evaluated out;
    const mdx::Model exported = Export(document);
    out.map = wem::MdxExportMapOf(document, 0, document.defaultProfile);
    out.hierarchy.Build(exported);
    REQUIRE(clip < out.map.clipSequence.size());
    const mdx::Sequence& sequence = exported.sequences[out.map.clipSequence[clip]];
    const i32 start = static_cast<i32>(sequence.intervalStart);
    const i32 end = static_cast<i32>(sequence.intervalEnd);
    std::vector<Matrix44f> bones;
    out.hierarchy.Evaluate(start + static_cast<i32>(ms), start, end, exported.globalSequences, bones, out.all,
                           nullptr, -1, false, overrides);
    return out;
}

i32 HierarchyIndex(const Evaluated& evaluated, u32 node) {
    return evaluated.hierarchy.ObjectIdToNodeIndex(static_cast<i32>(evaluated.map.nodeObjectId[node]));
}

} // namespace

TEST_CASE("the export map names the nodes toMdx writes", "[anim][a8]") {
    const wem::Document document = Import();
    const mdx::Model exported = Export(document);
    const wem::MdxExportMap map = wem::MdxExportMapOf(document, 0, document.defaultProfile);
    io::MdxHierarchy hierarchy;
    hierarchy.Build(exported);
    const wem::NodeTree& tree = document.models[0].nodes;
    REQUIRE(map.nodeObjectId.size() == tree.size());
    for (u32 n = 0; n < tree.size(); ++n) {
        INFO(tree.nodes[n].name);
        // The bone toMdx wrote under that id is this node...
        const mdx::Bone* written = nullptr;
        for (const mdx::Bone& bone : exported.bones)
            if (bone.node.objectId == map.nodeObjectId[n])
                written = &bone;
        REQUIRE(written != nullptr);
        CHECK(written->node.name == tree.nodes[n].name);
        // ...and the renderer's hierarchy knows it by that id.
        CHECK(hierarchy.ObjectIdToNodeIndex(static_cast<i32>(map.nodeObjectId[n])) >= 0);
    }
}

TEST_CASE("the old export with the drag's override is the committed export", "[anim][a8]") {
    for (const char* name : {"plain", "no_t"}) {
        for (const edit::KeyTool tool : {edit::KeyTool::Rotate, edit::KeyTool::Move}) {
            INFO(name << ", tool " << static_cast<int>(tool));
            wem::Document document = Import();
            const u32 walk = ClipNamed(document, "Walk");
            const u32 node = NodeNamed(document, name);
            const u32 ms = 300; // between keys
            const edit::PoseTime at{walk, ms, static_cast<i32>(ms)};

            // The actor as it stands during the drag: built from the document
            // before the press.
            const wem::Document before = document;

            // One frame of the drag, written as the overlay writes it.
            const edit::NodePose pose = edit::PoseNodes(document, 0, at);
            const edit::NodeSolveFrame solve = edit::SolveFrameOf(document.models[0].nodes, pose, node);
            const Vector3f axis = Vector3f{0.2f, 0.9f, 0.4f}.normalized();
            Matrix44f delta = Matrix44f::translation(axis * 3.0f);
            if (tool == edit::KeyTool::Rotate) {
                const Vector3f origin{pose.frame[node].data[3][0], pose.frame[node].data[3][1],
                                      pose.frame[node].data[3][2]};
                const Matrix44f r = Matrix44f::rotation(Quaternion::from_axis_angle(axis, 0.7f)).transpose();
                Matrix44f linear = Matrix44f::identity();
                for (i32 i = 0; i < 3; ++i)
                    for (i32 j = 0; j < 3; ++j)
                        linear.data[i][j] = r.data[i][j];
                delta = Matrix44f::translation(-origin) * linear * Matrix44f::translation(origin);
            }
            const std::vector<u8> value = edit::SolveKey(solve, tool, delta, Vector3f{1, 1, 1});
            std::vector<u8> shown(tool == edit::KeyTool::Rotate ? sizeof(Quaternion) : sizeof(Vector3f));
            std::memcpy(shown.data(), tool == edit::KeyTool::Rotate ? static_cast<const void*>(&solve.r)
                                                                    : static_cast<const void*>(&solve.t),
                        shown.size());
            edit::WriteKey(document, 0, walk, node, edit::KindOf(tool), ms, value, shown);

            // The override the host hands the old actor: the posed matrix.
            const std::vector<Matrix44f> posed = edit::PoseAt(document, 0, at);
            const Evaluated old = Evaluate(before, walk, ms);
            const i32 target = HierarchyIndex(old, node);
            REQUIRE(target >= 0);
            const NodeOverride override{target, posed[node], /*replace=*/true};
            const Evaluated live = Evaluate(before, walk, ms, std::span<const NodeOverride>(&override, 1));
            const Evaluated committed = Evaluate(document, walk, ms);

            // The drag changed something the rebuild shows...
            const i32 committedTarget = HierarchyIndex(committed, node);
            REQUIRE(committedTarget >= 0);
            CHECK_FALSE(Close(old.all[static_cast<usize>(target)],
                              committed.all[static_cast<usize>(committedTarget)], 1e-3f));
            // ...and the live mesh shows it already, the node and everything under it.
            const wem::NodeTree& tree = document.models[0].nodes;
            for (u32 n = 0; n < tree.size(); ++n) {
                INFO("node " << tree.nodes[n].name);
                const i32 l = HierarchyIndex(live, n);
                const i32 c = HierarchyIndex(committed, n);
                REQUIRE(l >= 0);
                REQUIRE(c >= 0);
                CHECK(Close(live.all[static_cast<usize>(l)], committed.all[static_cast<usize>(c)], 1e-4f));
            }
        }
    }
}

TEST_CASE("no override changes nothing", "[anim][a8]") {
    // The hook costs nothing when nobody writes one: the same matrices, to the bit.
    const wem::Document document = Import();
    const u32 walk = ClipNamed(document, "Walk");
    const Evaluated plain = Evaluate(document, walk, 300);
    const NodeOverride composing{0, Matrix44f::scaling({2, 2, 2}), /*replace=*/false};
    const Evaluated ignored = Evaluate(document, walk, 300, std::span<const NodeOverride>(&composing, 1));
    REQUIRE(plain.all.size() == ignored.all.size());
    for (usize i = 0; i < plain.all.size(); ++i)
        CHECK(std::memcmp(&plain.all[i], &ignored.all[i], sizeof(Matrix44f)) == 0);
}

// ---------------------------------------------------------------------------
// G-E — the pose feed (WEM_ANIMATION_RUNTIME_DESIGN.md §7.2): every node the
// actor can take, written as the Animator poses it, whatever the actor itself
// is playing; a billboarded subtree left to the actor.
// ---------------------------------------------------------------------------

namespace {

std::vector<i32> TargetsOf(const Evaluated& evaluated, const wem::NodeTree& tree) {
    std::vector<i32> targets(tree.size(), -1);
    for (u32 n = 0; n < tree.size(); ++n)
        targets[n] = HierarchyIndex(evaluated, n);
    return targets;
}

} // namespace

TEST_CASE("the pose feed poses the actor as the Animator does", "[anim][ge]") {
    const wem::Document document = Import();
    const u32 walk = ClipNamed(document, "Walk");
    const u32 stand = ClipNamed(document, "Stand");
    const wem::NodeTree& tree = document.models[0].nodes;
    for (const u32 ms : {0u, 300u, 777u, 1000u}) {
        INFO("Walk at " << ms);
        const edit::NodePose pose = edit::PoseNodes(document, 0, edit::PoseTime{walk, ms, static_cast<i32>(ms)});
        // The actor stands in another clip: the feed alone decides the pose.
        const Evaluated actor = Evaluate(document, stand, 500);
        const std::vector<NodeOverride> overrides =
            edit::MdxPoseOverrides(document, 0, pose, TargetsOf(actor, tree));
        CHECK(overrides.size() == tree.size());
        const Evaluated fed = Evaluate(document, stand, 500, overrides);
        for (u32 n = 0; n < tree.size(); ++n) {
            INFO("node " << tree.nodes[n].name);
            const i32 at = HierarchyIndex(fed, n);
            REQUIRE(at >= 0);
            CHECK(Close(fed.all[static_cast<usize>(at)], pose.skin[n], 1e-5f));
        }
    }
}

TEST_CASE("the pose feed leaves a billboarded subtree to the actor", "[anim][ge]") {
    wem::Document document = Import();
    const u32 walk = ClipNamed(document, "Walk");
    const u32 turned = NodeNamed(document, "plain");
    document.models[0].nodes.nodes[turned].flags = wem::NodeFlags::Billboarded;
    const wem::NodeTree& tree = document.models[0].nodes;
    const edit::NodePose pose = edit::PoseNodes(document, 0, edit::PoseTime{walk, 300, 300});
    const Evaluated actor = Evaluate(document, walk, 300);
    const std::vector<i32> targets = TargetsOf(actor, tree);
    const std::vector<NodeOverride> overrides = edit::MdxPoseOverrides(document, 0, pose, targets);
    for (const NodeOverride& entry : overrides) {
        CHECK(entry.node != targets[turned]);
        CHECK(entry.node != targets[NodeNamed(document, "plain_tip")]);
    }
    CHECK(overrides.size() == tree.size() - 2);
}
