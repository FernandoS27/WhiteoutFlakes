// ============================================================================
// The Workshop's Portrait Maker (edit/portrait.h).
//
// The projection is the 3.0 client's: `GxuXformCreateProjection` scales the
// stored field of view by 1 / sqrt(1 + aspect^2) as an angle, through a frame
// of 0.08 x 0.0856 UI units, and the viewfinder's view must show exactly that
// inside its frame. A camera is replaced whole and undone to the byte, the
// portrait camera is the first the export writes, and a new camera sits as the
// game's own portraits do: level with the head, straight ahead of it.
//
// StarCraft II's and Heroes' portraits are their consoles' frames, the angle
// as the camera's `CAM_` measures it, the cameras in the file's order, and a
// camera aimed by turning its node.
//
// Device-free.
// ============================================================================

#include "edit/edit_session.h"
#include "edit/portrait.h"
#include "edit/scene_edits.h"

#include <whiteout/models/mdx/structures.h>
#include <whiteout/models/wem/converters.h>
#include <whiteout/models/wem/rigging/detect.h>
#include <whiteout/models/wem/writer.h>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <variant>
#include <vector>

using namespace whiteout;
using namespace whiteout::flakes;
namespace wem = ::whiteout::models::wem;
using Catch::Approx;

namespace {

constexpr f32 kPi = 3.14159265f;

mdx::Node MakeNode(const std::string& name, u32 id, u32 parent) {
    mdx::Node node;
    node.name = name;
    node.objectId = id;
    node.parentId = parent;
    return node;
}

mdx::Camera MakeCamera(const std::string& name, const Vector3f& position, const Vector3f& target) {
    mdx::Camera camera;
    camera.name = name;
    camera.position = position;
    camera.targetPosition = target;
    camera.fieldOfView = 0.7854f;
    camera.nearClippingPlane = 8.0f;
    camera.farClippingPlane = 1000.0f;
    return camera;
}

/// A unit 120 tall with a head bone, its face and a "Head Ref" in it, a
/// backdrop behind it, a stand, a
/// portrait and its talk, and two cameras: the second one's place keyed in
/// the portrait.
mdx::Model Subject() {
    mdx::Model model;
    model.version = 800;
    model.modelName = "subject";
    for (const auto& [name, start] :
         {std::pair{"Stand", 0u}, std::pair{"Portrait", 2000u}, std::pair{"Portrait Talk", 4000u}}) {
        mdx::Sequence sequence;
        sequence.name = name;
        sequence.intervalStart = start;
        sequence.intervalEnd = start + 1000;
        model.sequences.push_back(sequence);
    }
    mdx::Texture texture;
    texture.fileName = "textures/subject.blp";
    model.textures.push_back(texture);
    mdx::Material material;
    mdx::Layer layer;
    layer.filterMode = mdx::Layer::FilterMode::None;
    layer.textureId = 0;
    layer.textureAnimationId = 0xFFFFFFFF;
    material.layers.push_back(layer);
    model.materials.push_back(material);

    mdx::Geoset body;
    body.lodName = "body";
    body.vertexPositions = {Vector3f{-20, -10, 0}, Vector3f{20, -10, 0}, Vector3f{20, 10, 120}, Vector3f{-20, 10, 120}};
    std::vector<Vector2f> uv;
    for (usize v = 0; v < body.vertexPositions.size(); ++v) {
        body.vertexNormals.push_back(Vector3f{1, 0, 0});
        uv.push_back(Vector2f{0.5f, 0.5f});
        body.vertexGroups.push_back(0);
    }
    body.textureCoordinateSets.push_back(uv);
    body.faces = {0, 1, 2, 0, 2, 3};
    body.matrixGroups = {1};
    body.matrixIndices = {0};
    body.materialId = 0;
    model.geosets.push_back(body);
    // The head, on its bone, 96 to 112; and a backdrop far taller than the
    // unit, as a portrait file has, which must not push the camera back.
    mdx::Geoset face = body;
    face.lodName = "face";
    face.vertexPositions = {Vector3f{6, -6, 96}, Vector3f{6, 6, 96}, Vector3f{6, 6, 112}, Vector3f{6, -6, 112}};
    face.matrixIndices = {1};
    model.geosets.push_back(face);
    mdx::Geoset backdrop = body;
    backdrop.lodName = "backdrop";
    backdrop.vertexPositions = {Vector3f{-200, -900, 0}, Vector3f{-200, 900, 0}, Vector3f{-200, 900, 2000},
                                Vector3f{-200, -900, 2000}};
    model.geosets.push_back(backdrop);

    mdx::Bone root;
    root.node = MakeNode("Root", 0, mdx::Node::NO_PARENT);
    model.bones.push_back(root);
    mdx::Bone head;
    head.node = MakeNode("Bone_Head", 1, 0);
    model.bones.push_back(head);
    mdx::Attachment headRef;
    headRef.node = MakeNode("Head Ref", 2, 1);
    model.attachments.push_back(headRef);
    mdx::Attachment overhead;
    overhead.node = MakeNode("Overhead Ref", 3, 0);
    overhead.attachmentId = 1;
    model.attachments.push_back(overhead);
    model.pivotPoints = {Vector3f{0, 0, 0}, Vector3f{0, 0, 95}, Vector3f{4, 0, 104}, Vector3f{0, 0, 160}};

    model.cameras.push_back(MakeCamera("Front", Vector3f{300, 0, 100}, Vector3f{0, 0, 100}));
    mdx::Camera side = MakeCamera("Side", Vector3f{0, -250, 110}, Vector3f{0, 0, 100});
    side.positionTracks.isUsed = true;
    side.positionTracks.interpolationType = mdx::InterpolationType::Linear;
    side.positionTracks.keyCount = 2;
    side.positionTracks.timestamps = {2000, 3000};
    side.positionTracks.keys_data = {Vector3f{0, 0, 0}, Vector3f{0, 0, 12}};
    side.positionTracks.globalSequenceId = 0xFFFFFFFFu;
    model.cameras.push_back(side);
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

} // namespace

TEST_CASE("the portrait projects as the 3.0 client does", "[portrait]") {
    CHECK(edit::kPortraitAspect == Approx(0.08 / 0.0856));
    for (const f32 fov : {0.4f, 0.7854f, 1.2f}) {
        // GxuXformCreateProjection: tan((1 / sqrt(aspect^2 + 1)) * fov * 0.5).
        const f32 game = std::tan(fov / std::sqrt(edit::kPortraitAspect * edit::kPortraitAspect + 1.0f) * 0.5f);
        CHECK(std::tan(0.5f * edit::PortraitVerticalFov(fov)) == Approx(game));
        // A frame of share s of the view shows what the portrait shows.
        for (const f32 share : {1.0f, 0.62f, 0.25f}) {
            const f32 view = edit::ViewVerticalFov(edit::PortraitVerticalFov(fov), share);
            CHECK(std::tan(0.5f * view) * share == Approx(game));
            CHECK(edit::CameraFovForFrame(view, share) == Approx(fov));
        }
    }
    // A 50 mm lens and back, and the longer the lens the narrower the view.
    CHECK(edit::FocalLengthOf(edit::FovOfFocalLength(50.0f)) == Approx(50.0f));
    CHECK(edit::FovOfFocalLength(85.0f) < edit::FovOfFocalLength(35.0f));
    CHECK(edit::FocalLengthOf(0.7854f) > 0.0f);
}

TEST_CASE("the portrait plays what PrimaryAnimProp picks", "[portrait]") {
    const std::vector<std::string> both = {"Stand - 2", "Stand", "Portrait Talk", "Portrait", "Walk"};
    CHECK(edit::PortraitSequenceOf(both) == 3);
    CHECK(edit::PortraitTalkSequenceOf(both) == 2);
    const std::vector<std::string> stands = {"Walk", "Stand Ready", "Stand"};
    CHECK(edit::PortraitSequenceOf(stands) == 2);
    CHECK(edit::PortraitTalkSequenceOf(stands) == -1);
    CHECK(edit::PortraitSequenceOf(std::vector<std::string>{"Walk", "Attack"}) == -1);
}

TEST_CASE("the portrait camera is the first the export writes", "[portrait]") {
    wem::Document document = Import(Subject());
    const wem::Model& model = document.models[0];
    const std::vector<u32> cameras = edit::CameraNodes(model.nodes);
    REQUIRE(cameras.size() == 2);
    CHECK(model.nodes.nodes[cameras[0]].name == "Front");
    CHECK(edit::PlaceableCamera(model.nodes, cameras[0]));
    CHECK_FALSE(edit::PlaceableCamera(model.nodes, NodeNamed(model, "Root")));
    CHECK(edit::CameraAnimated(model, cameras[1]));
    CHECK_FALSE(edit::CameraAnimated(model, cameras[0]));

    // Make Portrait Camera: the keyed side camera trades places with the
    // first, keys and all, and undoes to the byte.
    edit::EditSession session(document, document.defaultProfile);
    const std::vector<u8> before = Bytes(session.Document());
    edit::SceneImageEdit step;
    step.before = std::make_shared<const wem::Document>(session.Document());
    wem::Document after = session.Document();
    REQUIRE(edit::MakePortraitCamera(after, 0, cameras[1]));
    CHECK_FALSE(edit::MakePortraitCamera(after, 0, cameras[0]));
    step.after = std::make_shared<const wem::Document>(std::move(after));
    step.renumbersNodes = true;
    session.Document() = *step.after;
    REQUIRE(session.Commit(std::move(step)));

    const mdx::Model exported = Export(session.Document());
    REQUIRE(exported.cameras.size() == 2);
    CHECK(exported.cameras[0].name == "Side");
    CHECK(exported.cameras[0].positionTracks.keyCount == 2);
    CHECK(exported.cameras[1].name == "Front");
    CHECK(exported.cameras[1].positionTracks.keyCount == 0);
    const std::vector<u8> swapped = Bytes(session.Document());
    REQUIRE(session.Undo());
    CHECK(Bytes(session.Document()) == before);
    REQUIRE(session.Redo());
    CHECK(Bytes(session.Document()) == swapped);
}

TEST_CASE("a camera is replaced whole and undone to the byte", "[portrait]") {
    wem::Document document = Import(Subject());
    edit::EditSession session(document, document.defaultProfile);
    const u32 front = NodeNamed(session.Document().models[0], "Front");
    const std::vector<u8> before = Bytes(session.Document());

    wem::Node value = session.Document().models[0].nodes.nodes[front];
    edit::CameraAim aim = edit::AimOf(value);
    CHECK(aim.eye.x == Approx(300.0f));
    CHECK(aim.target.z == Approx(100.0f));
    aim.eye = Vector3f{180, 40, 120};
    aim.target = Vector3f{2, 0, 104};
    value = edit::Aimed(std::move(value), aim);
    std::get<wem::CameraPayload>(value.payload).fov = 0.6f;
    // Nothing the tool does not set: a parent smuggled in stays out.
    value.parent = NodeNamed(session.Document().models[0], "Root");

    // Re-setting what is there journals nothing.
    CHECK(edit::SetCamera(*session.Nodes(), front, session.Document().models[0].nodes.nodes[front]).empty());
    REQUIRE(session.Commit(edit::SetCamera(*session.Nodes(), front, value)));
    const wem::Node& moved = session.Document().models[0].nodes.nodes[front];
    CHECK(moved.parent == wem::kInvalidNode);
    CHECK(moved.pivot.y == Approx(40.0f));

    const mdx::Model exported = Export(session.Document());
    CHECK(exported.cameras[0].position.x == Approx(180.0f));
    CHECK(exported.cameras[0].targetPosition.z == Approx(104.0f));
    CHECK(exported.cameras[0].fieldOfView == Approx(0.6f));

    const std::vector<u8> placed = Bytes(session.Document());
    REQUIRE(session.Undo());
    CHECK(Bytes(session.Document()) == before);
    REQUIRE(session.Redo());
    CHECK(Bytes(session.Document()) == placed);
}

TEST_CASE("a new portrait camera sits as the game's own do", "[portrait]") {
    const wem::Document document = Import(Subject());
    const wem::Model& model = document.models[0];
    const edit::PortraitSubject subject = edit::SubjectOf(model);
    // "Head Ref" first; "Overhead Ref" names no head.
    REQUIRE(subject.named);
    CHECK(subject.head.x == Approx(4.0f));
    CHECK(subject.head.z == Approx(104.0f));
    CHECK(subject.headHeight == Approx(16.0f));
    CHECK(subject.headCentre.z == Approx(104.0f));
    CHECK(subject.top == Approx(2000.0f));

    const f32 fov = 0.7854f;
    const edit::PortraitShot shot = edit::DefaultPortraitShot(model, document.space, fov);
    CHECK(shot.aim.target.z == Approx(subject.head.z));
    // Straight ahead (+X for Warcraft III) and level with the head.
    CHECK(shot.aim.eye.x > shot.aim.target.x);
    CHECK(shot.aim.eye.y == Approx(shot.aim.target.y));
    CHECK(shot.aim.eye.z == Approx(shot.aim.target.z));
    // The head half the frame's height, the backdrop notwithstanding.
    const f32 distance = (shot.aim.eye - shot.aim.target).length();
    CHECK(distance == Approx(16.0f / std::tan(0.5f * edit::PortraitVerticalFov(fov))));
    const f32 above = std::atan((112.0f - shot.aim.target.z) / distance);
    CHECK(above < 0.5f * edit::PortraitVerticalFov(fov));
    CHECK(shot.nearClip > 0.0f);
    CHECK(shot.farClip > distance);
}

TEST_CASE("the viewfinder's moves keep what they promise", "[portrait]") {
    edit::CameraAim aim;
    aim.eye = Vector3f{100, 0, 50};
    aim.target = Vector3f{0, 0, 50};
    const edit::CameraAim turned = edit::OrbitAim(aim, 0.5f * kPi, 0.2f);
    CHECK((turned.eye - turned.target).length() == Approx(100.0f));
    CHECK(turned.target.z == Approx(50.0f));
    CHECK(turned.eye.y == Approx(100.0f * std::cos(0.2f)).margin(1e-3));
    CHECK(turned.eye.z == Approx(50.0f + 100.0f * std::sin(0.2f)));
    // Never over the top.
    CHECK(edit::OrbitAim(aim, 0.0f, 10.0f).eye.z < 150.0f);

    const edit::CameraAim closer = edit::DollyAim(aim, 0.5f, 1.0f);
    CHECK(closer.eye.x == Approx(50.0f));
    CHECK(closer.target.x == Approx(0.0f));
    CHECK(edit::DollyAim(aim, 0.001f, 8.0f).eye.x == Approx(8.0f));
}

TEST_CASE("a profile's portrait camera is the first of its own file", "[portrait]") {
    // Front in no file of the drawn profile: its file's first camera is Side,
    // and Make Portrait Camera swaps with Side, never with Front.
    wem::Document document = Import(Subject());
    wem::NodeTree& tree = document.models[0].nodes;
    const wem::ProfileId profile = document.defaultProfile;
    std::vector<u32> cameras = edit::CameraNodes(tree);
    REQUIRE(cameras.size() == 2);
    tree.nodes[cameras[0]].profiles &= ~wem::ProfileBit(profile);
    wem::Node third = tree.nodes[cameras[1]];
    third.name = "Third";
    const u32 added = tree.add(std::move(third));

    REQUIRE(edit::CameraNodes(tree, profile) == std::vector<u32>{cameras[1], added});
    CHECK_FALSE(edit::MakePortraitCamera(document, 0, cameras[1], profile));
    REQUIRE(edit::MakePortraitCamera(document, 0, added, profile));
    const std::vector<u32> after = edit::CameraNodes(tree, profile);
    CHECK(tree.nodes[after.front()].name == "Third");
    CHECK(tree.nodes[cameras[0]].name == "Front");
}

TEST_CASE("a _Portrait model beside the file is the one the game shows", "[portrait]") {
    const std::filesystem::path dir = std::filesystem::temp_directory_path() / "wdx_portrait_sibling";
    std::error_code error;
    std::filesystem::remove_all(dir, error);
    std::filesystem::create_directories(dir, error);
    const auto touch = [&](const char* name) { std::ofstream(dir / name) << "x"; };
    touch("Footman.mdx");
    touch("Knight.mdx");
    touch("Knight_Portrait.mdx");

    CHECK(edit::PortraitSiblingOf(dir / "Footman.mdx").empty());
    CHECK(edit::PortraitSiblingOf(dir / "Knight.mdx").filename() == "Knight_Portrait.mdx");
    // A portrait model has no portrait of its own.
    CHECK(edit::PortraitSiblingOf(dir / "Knight_Portrait.mdx").empty());
    CHECK(edit::PortraitSiblingOf({}).empty());
    std::filesystem::remove_all(dir, error);
}

TEST_CASE("StarCraft's portrait is its console's frame, through the angle its camera stores", "[portrait][sc2]") {
    const edit::PortraitFrame sc2 = edit::PortraitFrameOf(wem::ProfileId::Sc2);
    CHECK(sc2.width == 152.0f);
    CHECK(sc2.height == 232.0f);
    CHECK_FALSE(sc2.scalesAngle);
    CHECK(edit::PortraitFrameOf(wem::ProfileId::Heroes).Aspect() == Approx(196.0 / 186.0));
    CHECK(edit::PortraitFrameOf(wem::ProfileId::Wc3Reforged).Aspect() == Approx(edit::kPortraitAspect));

    wem::CameraPayload vertical;
    vertical.sc2 = wem::native::M3Camera{};
    vertical.sc2->useVerticalFOV = 1;
    // A camera that says vertical shows its angle top to bottom; one that does
    // not, or has no record, across the frame.
    CHECK(edit::FrameVerticalFov(wem::ProfileId::Sc2, vertical, 0.6f) == Approx(0.6f));
    const wem::CameraPayload across;
    const f32 shown = edit::FrameVerticalFov(wem::ProfileId::Sc2, across, 0.6f);
    CHECK(std::tan(0.5f * shown) * sc2.Aspect() == Approx(std::tan(0.3f)));
    for (const wem::ProfileId profile : {wem::ProfileId::Sc2, wem::ProfileId::Heroes, wem::ProfileId::Wc3Reforged})
        for (const wem::CameraPayload* camera : std::vector<const wem::CameraPayload*>{&vertical, &across}) {
            const f32 v = edit::FrameVerticalFov(profile, *camera, 0.7f);
            CHECK(edit::FrameStoredFov(profile, *camera, v) == Approx(0.7f));
            CHECK(edit::FrameFocalLength(profile, *camera, edit::FrameFovOfFocalLength(profile, *camera, 50.0f)) ==
                  Approx(50.0f));
        }
    // Warcraft III's measures are the 3.0 client's, as before.
    CHECK(edit::FrameVerticalFov(wem::ProfileId::Wc3Reforged, across, 0.7f) == Approx(edit::PortraitVerticalFov(0.7f)));
    CHECK(edit::FrameFocalLength(wem::ProfileId::Wc3Reforged, across, 0.7f) == Approx(edit::FocalLengthOf(0.7f)));
}

TEST_CASE("StarCraft's portrait stands and talks", "[portrait][sc2]") {
    const std::vector<std::string> names = {"Portrait Stand", "Stand 01", "Talk 01", "Stand", "Talk", "GLstand"};
    CHECK(edit::PortraitSequenceOf(names, wem::ProfileId::Sc2) == 3);
    CHECK(edit::PortraitTalkSequenceOf(names, wem::ProfileId::Sc2) == 4);
    const std::vector<std::string> heroes = {"Portrait Stand", "Portrait Talk", "Spell"};
    CHECK(edit::PortraitSequenceOf(heroes, wem::ProfileId::Heroes) == 0);
    CHECK(edit::PortraitTalkSequenceOf(heroes, wem::ProfileId::Heroes) == 1);
    CHECK(edit::PortraitCameraName(wem::ProfileId::Sc2) == std::string("CameraPortrait"));
    CHECK(edit::PortraitCameraName(wem::ProfileId::Heroes) == std::string("Portrait_Camera"));
}

TEST_CASE("a StarCraft camera is aimed by turning its node, its roll kept", "[portrait][sc2]") {
    wem::Document document = Import(Subject());
    const u32 camera = edit::CameraNodes(document.models[0].nodes).front();
    wem::Node node = document.models[0].nodes.nodes[camera];
    node.local.rotation = (Quaternion::from_axis_angle(Vector3f{0, 0, 1}, 0.7f) *
                           Quaternion::from_axis_angle(Vector3f{1, 0, 0}, 1.4f) *
                           Quaternion::from_axis_angle(Vector3f{0, 0, 1}, 0.2f))
                              .normalized();
    const Vector3f subject{0, 0, 100};
    const edit::CameraAim aim = edit::AimOf(node, wem::ProfileId::Sc2, subject);
    // Read back, it is the same camera.
    const edit::CameraAim again =
        edit::AimOf(edit::Aimed(node, aim, wem::ProfileId::Sc2), wem::ProfileId::Sc2, subject);
    CHECK(again.roll == Approx(aim.roll).margin(1e-4));
    const Vector3f look = (aim.target - aim.eye).normalized();
    const Vector3f lookAgain = (again.target - again.eye).normalized();
    CHECK(look.dot(lookAgain) == Approx(1.0f).margin(1e-5));

    // Moved and turned, it stands and looks there, rolled as it was.
    edit::CameraAim moved = aim;
    moved.eye = aim.eye + Vector3f{40, -20, 15};
    moved.target = subject;
    const wem::Node placed = edit::Aimed(node, moved, wem::ProfileId::Sc2);
    const edit::CameraAim read = edit::AimOf(placed, wem::ProfileId::Sc2, subject);
    CHECK(read.eye.x == Approx(moved.eye.x));
    CHECK(read.eye.z == Approx(moved.eye.z));
    CHECK((read.target - read.eye).normalized().dot((moved.target - moved.eye).normalized()) ==
          Approx(1.0f).margin(1e-5));
    CHECK(read.roll == Approx(aim.roll).margin(1e-4));
    CHECK(placed.local.translation.y == Approx(moved.eye.y));
}

TEST_CASE("StarCraft's portrait camera is the first in the file's order, and trades places", "[portrait][sc2]") {
    wem::Document document = Import(Subject());
    wem::NodeTree& tree = document.models[0].nodes;
    const std::vector<u32> cameras = edit::CameraNodes(tree);
    REQUIRE(cameras.size() == 2);
    for (const u32 c : cameras)
        tree.nodes[c].profiles |= wem::ProfileBit(wem::ProfileId::Sc2);
    // The file had Side first.
    tree.nodes[cameras[0]].native.set(wem::kNodeM3Place, 7);
    tree.nodes[cameras[1]].native.set(wem::kNodeM3Place, 3);
    REQUIRE(edit::CameraNodes(tree, wem::ProfileId::Sc2) == std::vector<u32>{cameras[1], cameras[0]});

    // Make Portrait Camera trades their places in the file, and the nodes stay.
    const std::string front = tree.nodes[cameras[0]].name;
    REQUIRE(edit::MakePortraitCamera(document, 0, cameras[0], wem::ProfileId::Sc2));
    CHECK(edit::CameraNodes(tree, wem::ProfileId::Sc2) == std::vector<u32>{cameras[0], cameras[1]});
    CHECK(tree.nodes[cameras[0]].name == front);
}
