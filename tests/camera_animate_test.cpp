// ============================================================================
// Auto Animate Camera's keys (edit/camera_animate.h).
//
// A move of the view through a Warcraft III camera is a key drag on its
// Position and Target at the playhead: an orbit keys the Position alone, a pan
// both, each frame is written over the press's base, the first key away from
// 0 holds the press's pose at 0, and one entry undoes the whole move. A drag
// of the target alone keys its Target track and nothing else. A StarCraft II
// camera stands and looks where its node's frame does, through the lens its
// keys give it, and a move of the view keys that node's Position and, where
// the view turns, its Rotation, its roll kept.
//
// Device-free.
// ============================================================================

#include "edit/anim_edits.h"
#include "edit/camera_animate.h"

#include <whiteout/models/m3/structures.h>
#include <whiteout/models/mdx/structures.h>
#include <whiteout/models/wem/converters.h>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <cstring>
#include <string>
#include <vector>

using namespace whiteout;
using namespace whiteout::flakes;
namespace wem = ::whiteout::models::wem;
using Catch::Approx;

namespace {

/// A bone, a Stand and a camera looking at the model from in front of it.
wem::Document Scene() {
    mdx::Model model;
    model.version = 800;
    model.modelName = "camera_fixture";
    mdx::Sequence stand;
    stand.name = "Stand";
    stand.intervalStart = 0;
    stand.intervalEnd = 1000;
    model.sequences.push_back(stand);
    mdx::Bone root;
    root.node.name = "root";
    root.node.objectId = 0;
    root.node.parentId = mdx::Node::NO_PARENT;
    root.node.type = mdx::Node::NodeType::Bone;
    model.bones.push_back(std::move(root));
    model.pivotPoints = {{0, 0, 0}};
    mdx::Camera camera;
    camera.name = "Camera01";
    camera.position = {300, 0, 100};
    camera.targetPosition = {0, 0, 60};
    camera.fieldOfView = 0.7854f;
    camera.nearClippingPlane = 8.0f;
    camera.farClippingPlane = 1000.0f;
    model.cameras.push_back(camera);
    wem::MdxConverter converter;
    wem::Result<wem::Document> document = converter.fromMdx(model);
    REQUIRE(document.ok());
    return std::move(*document);
}

template <class T>
m3::AnimRef<T> Still(const T& value) {
    m3::AnimRef<T> ref;
    ref.initValue = value;
    return ref;
}

m3::Bone M3Bone(const char* name, const Vector3f& at, const Quaternion& turn) {
    m3::Bone bone;
    bone.name = std::string(name);
    bone.parentIndex = 0xFFFF;
    bone.position = Still(at);
    bone.rotation = Still(turn);
    bone.scale = Still(Vector3f{1, 1, 1});
    bone.visibility = Still(1u);
    return bone;
}

/// A StarCraft II model: a root bone, a Stand, and a portrait camera on a bone
/// of its own, standing back from the model and turned to look level at it.
wem::Document Sc2Scene() {
    m3::Model model;
    model.name = "camera_sc2.m3";
    model.bones = {M3Bone("Bone_Root", {0, 0, 0}, Quaternion{0, 0, 0, 1}),
                   M3Bone("CameraPortrait", {0, -3, 1.5f}, Quaternion::from_axis_angle(Vector3f{1, 0, 0}, 1.5707963f))};
    m3::Sequence stand;
    stand.name = "Stand";
    stand.endFrame = 1000;
    model.sequences.push_back(stand);
    m3::AnimationGroup group;
    group.name = "Stand";
    group.subtrackIndices = {0};
    model.animationGroups.push_back(group);
    m3::SubTrackContainer stc;
    stc.name = "Stand_full";
    model.subTrackCollections.push_back(stc);
    m3::Camera camera;
    camera.boneIndex = 1;
    camera.name = "CameraPortrait";
    camera.fieldOfView = Still(0.6f);
    camera.useVerticalFOV = 1;
    camera.nearClip = Still(0.1f);
    camera.farClip = Still(20.0f);
    model.cameras.push_back(camera);
    wem::M3Converter converter;
    wem::Result<wem::Document> document = converter.fromM3(model, wem::ProfileId::Sc2);
    REQUIRE(document.ok());
    return std::move(*document.value);
}

const wem::AnimChannel* NodeChannelOf(const wem::Document& document, u32 node, wem::Channel channel) {
    wem::TrackTarget target;
    target.kind = wem::TrackTarget::Kind::Node;
    target.node = node;
    target.channel = channel;
    return edit::FindChannel(document.models[0], target);
}

u32 CameraOf(const wem::Document& document) {
    const wem::NodeTree& tree = document.models[0].nodes;
    for (u32 i = 0; i < tree.size(); ++i)
        if (tree.nodes[i].kind == wem::NodeKind::Camera)
            return i;
    FAIL("the fixture has no camera");
    return wem::kInvalidNode;
}

u32 StandOf(const wem::Document& document) {
    for (u32 c = 0; c < document.clips.size(); ++c)
        if (document.clips[c].name == "Stand")
            return c;
    FAIL("the fixture has no Stand");
    return wem::kInvalidIndex;
}

const wem::AnimChannel* TargetChannel(const wem::Document& document, u32 camera) {
    wem::TrackTarget target;
    target.kind = wem::TrackTarget::Kind::Node;
    target.node = camera;
    target.channel = wem::Channel::Target;
    return edit::FindChannel(document.models[0], target);
}

void CheckNear(const Vector3f& a, const Vector3f& b) {
    CHECK(a.x == Approx(b.x).margin(1e-3));
    CHECK(a.y == Approx(b.y).margin(1e-3));
    CHECK(a.z == Approx(b.z).margin(1e-3));
}

} // namespace

TEST_CASE("an orbit keys the camera's Position alone at the playhead as one entry", "[camera_animate]") {
    wem::Document document = Scene();
    const u32 camera = CameraOf(document);
    const u32 stand = StandOf(document);
    const edit::PoseTime when{stand, 500, 0};
    const edit::CameraPose rest = edit::CameraPoseAt(document, 0, camera, when);
    REQUIRE(edit::CanKeyCameraPose(document, 0, stand, camera).ok());

    edit::CameraGesture gesture = edit::BeginCameraGesture(document, 0, stand, camera, 500, when);
    REQUIRE(gesture.open());
    edit::CameraPose to = gesture.from;
    to.eye = to.eye + Vector3f{0, 80, 20};
    edit::TrackCameraGesture(document, 0, gesture, to);
    // Each frame of the move is written over the press's base, not the last.
    to.eye = to.eye + Vector3f{0, 20, 0};
    edit::TrackCameraGesture(document, 0, gesture, to);
    const edit::AnimEdit edit = edit::EndCameraGesture(document, 0, gesture);
    REQUIRE(!edit.empty());

    const edit::CameraPose now = edit::CameraPoseAt(document, 0, camera, when);
    CheckNear(now.eye, to.eye);
    CheckNear(now.target, rest.target);
    CHECK(TargetChannel(document, camera) == nullptr);
    // The first key away from 0 brings one at 0, where the camera stood.
    CheckNear(edit::CameraPoseAt(document, 0, camera, edit::PoseTime{stand, 0, 0}).eye, rest.eye);

    edit::Undo(document, edit, 0);
    CheckNear(edit::CameraPoseAt(document, 0, camera, when).eye, rest.eye);
}

TEST_CASE("a pan keys the Target with the Position, and a cancelled move leaves nothing", "[camera_animate]") {
    wem::Document document = Scene();
    const u32 camera = CameraOf(document);
    const u32 stand = StandOf(document);
    const edit::PoseTime when{stand, 250, 0};
    const edit::CameraPose rest = edit::CameraPoseAt(document, 0, camera, when);

    edit::CameraGesture gesture = edit::BeginCameraGesture(document, 0, stand, camera, 250, when);
    REQUIRE(gesture.open());
    edit::CameraPose to = gesture.from;
    const Vector3f slide{0, -50, 30};
    to.eye = to.eye + slide;
    to.target = to.target + slide;
    edit::TrackCameraGesture(document, 0, gesture, to);
    REQUIRE(!edit::EndCameraGesture(document, 0, gesture).empty());
    CheckNear(edit::CameraPoseAt(document, 0, camera, when).eye, rest.eye + slide);
    CheckNear(edit::CameraPoseAt(document, 0, camera, when).target, rest.target + slide);
    CHECK(TargetChannel(document, camera) != nullptr);

    wem::Document fresh = Scene();
    edit::CameraGesture cancelled = edit::BeginCameraGesture(fresh, 0, stand, camera, 250, when);
    REQUIRE(cancelled.open());
    edit::TrackCameraGesture(fresh, 0, cancelled, to);
    edit::CancelCameraGesture(fresh, 0, cancelled);
    CheckNear(edit::CameraPoseAt(fresh, 0, camera, when).eye, rest.eye);
    CHECK(TargetChannel(fresh, camera) == nullptr);
}

TEST_CASE("a target dragged alone keys its Target and leaves the camera where it is", "[camera_animate]") {
    wem::Document document = Scene();
    const u32 camera = CameraOf(document);
    const u32 stand = StandOf(document);
    const edit::PoseTime when{stand, 400, 0};
    const edit::CameraPose rest = edit::CameraPoseAt(document, 0, camera, when);
    REQUIRE(edit::CanKeyCameraTarget(document, 0, stand, camera).ok());
    CHECK(edit::CanKeyCameraTarget(document, 0, wem::kInvalidIndex, camera).refusal == edit::KeyRefusal::NoAnimation);

    const edit::KeyDrag drag = edit::BeginKeyDrag(document, 0, stand);
    const Vector3f aim = rest.target + Vector3f{0, 40, -10};
    edit::WriteCameraTargetKey(document, 0, stand, camera, 400, aim, rest.target);
    const edit::AnimEdit edit = edit::DiffClips(document, 0, drag.before);
    REQUIRE(!edit.empty());

    const edit::CameraPose now = edit::CameraPoseAt(document, 0, camera, when);
    CheckNear(now.target, aim);
    CheckNear(now.eye, rest.eye);
    // The first key away from 0 brings one at 0, where the target stood.
    CheckNear(edit::CameraPoseAt(document, 0, camera, edit::PoseTime{stand, 0, 0}).target, rest.target);

    edit::Undo(document, edit, 0);
    CheckNear(edit::CameraPoseAt(document, 0, camera, when).target, rest.target);
}

TEST_CASE("a camera with no animation to key in opens no move", "[camera_animate]") {
    wem::Document document = Scene();
    const u32 camera = CameraOf(document);
    wem::Channel refused = wem::Channel::Count;
    const edit::KeyGate gate = edit::CanKeyCameraPose(document, 0, wem::kInvalidIndex, camera, &refused);
    CHECK(gate.refusal == edit::KeyRefusal::NoAnimation);
    CHECK(refused == wem::Channel::Translation);
    CHECK(!edit::BeginCameraGesture(document, 0, wem::kInvalidIndex, camera, 0, edit::PoseTime{}).open());
}

TEST_CASE("a StarCraft II camera stands and looks where its node's frame does", "[camera_animate][sc2]") {
    wem::Document document = Sc2Scene();
    const u32 camera = CameraOf(document);
    const u32 stand = StandOf(document);
    const edit::PoseTime when{stand, 500, 0};
    const edit::NodePose posed = edit::PoseNodes(document, 0, when);
    const Matrix44f& frame = posed.frame[camera];
    const edit::CameraPose pose = edit::CameraPoseAt(document, 0, camera, when);
    CheckNear(pose.eye, Vector3f{frame.data[3][0], frame.data[3][1], frame.data[3][2]});
    CheckNear(pose.forward, ::whiteout::transform_normal(Vector3f{0, 0, -1}, frame).normalized());
    // Level: a camera turned only to look across the model does not roll.
    CHECK(pose.roll == Approx(0.0f).margin(1e-4));
    CHECK(std::abs(pose.forward.z) < 1e-4f);
    CHECK(pose.fov == Approx(0.6f));
    // What it looks at is ahead of it.
    CHECK((pose.target - pose.eye).dot(pose.forward) > 0.0f);

    // A keyed field of view is the pose's.
    wem::TrackTarget fov;
    fov.kind = wem::TrackTarget::Kind::Node;
    fov.node = camera;
    fov.channel = wem::Channel::FieldOfView;
    REQUIRE(edit::CanKeyTrack(document, 0, stand, fov).ok());
    const f32 wide = 0.9f;
    const f32 was = 0.6f;
    std::vector<u8> value(sizeof(f32)), before(sizeof(f32));
    std::memcpy(value.data(), &wide, sizeof(f32));
    std::memcpy(before.data(), &was, sizeof(f32));
    edit::WriteTrackKey(document, 0, stand, fov, wem::geom::AttrType::F32, 500, value, before);
    CHECK(edit::CameraPoseAt(document, 0, camera, when).fov == Approx(wide));
    CHECK(edit::CameraPoseAt(document, 0, camera, edit::PoseTime{stand, 0, 0}).fov == Approx(was));
}

TEST_CASE("a move of the view through a StarCraft II camera keys its Position and Rotation, its roll kept",
          "[camera_animate][sc2]") {
    wem::Document document = Sc2Scene();
    const u32 camera = CameraOf(document);
    const u32 stand = StandOf(document);
    const edit::PoseTime when{stand, 500, 0};
    wem::Channel refused = wem::Channel::Count;
    REQUIRE(edit::CanKeyCameraPose(document, 0, stand, camera, &refused).ok());
    const edit::CameraPose rest = edit::CameraPoseAt(document, 0, camera, when);

    edit::CameraGesture gesture = edit::BeginCameraGesture(document, 0, stand, camera, 500, when);
    REQUIRE(gesture.open());
    // An orbit: the eye swung round and up, still looking at the same point.
    const Vector3f eye = rest.target + Vector3f{1.5f, -1.5f, 0.8f};
    const edit::CameraPose to = edit::Relooked(gesture.from, eye, rest.target);
    edit::TrackCameraGesture(document, 0, gesture, to);
    const edit::AnimEdit edit = edit::EndCameraGesture(document, 0, gesture);
    REQUIRE(!edit.empty());

    const edit::CameraPose now = edit::CameraPoseAt(document, 0, camera, when);
    CheckNear(now.eye, to.eye);
    CheckNear(now.forward, to.forward);
    CHECK(now.roll == Approx(rest.roll).margin(1e-3));
    CHECK(NodeChannelOf(document, camera, wem::Channel::Rotation) != nullptr);
    CHECK(NodeChannelOf(document, camera, wem::Channel::Target) == nullptr);
    // The first key away from 0 brings one at 0, where the camera stood.
    const edit::CameraPose start = edit::CameraPoseAt(document, 0, camera, edit::PoseTime{stand, 0, 0});
    CheckNear(start.eye, rest.eye);
    CheckNear(start.forward, rest.forward);

    edit::Undo(document, edit, 0);
    CheckNear(edit::CameraPoseAt(document, 0, camera, when).eye, rest.eye);
}

TEST_CASE("a pan through a StarCraft II camera keys its Position alone", "[camera_animate][sc2]") {
    wem::Document document = Sc2Scene();
    const u32 camera = CameraOf(document);
    const u32 stand = StandOf(document);
    const edit::PoseTime when{stand, 250, 0};
    const edit::CameraPose rest = edit::CameraPoseAt(document, 0, camera, when);

    edit::CameraGesture gesture = edit::BeginCameraGesture(document, 0, stand, camera, 250, when);
    REQUIRE(gesture.open());
    const Vector3f slide{0.4f, 0, -0.3f};
    edit::TrackCameraGesture(document, 0, gesture,
                             edit::Relooked(gesture.from, rest.eye + slide, rest.target + slide));
    REQUIRE(!edit::EndCameraGesture(document, 0, gesture).empty());
    CheckNear(edit::CameraPoseAt(document, 0, camera, when).eye, rest.eye + slide);
    CheckNear(edit::CameraPoseAt(document, 0, camera, when).forward, rest.forward);
    CHECK(NodeChannelOf(document, camera, wem::Channel::Translation) != nullptr);
    CHECK(NodeChannelOf(document, camera, wem::Channel::Rotation) == nullptr);
}
