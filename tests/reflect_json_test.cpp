// ============================================================================
// Any reflected record as JSON and back (MCP_NEXT_PLAN.md 3.1, 3.4): a read,
// then a patch of that same JSON, leaves every byte as it was; a patch writes
// only what it names; refusals carry the path; enums go by name both ways;
// non-finite numbers read as null; a discriminator never patches; and the
// angles stored in radians read and write in degrees, by struct and field.
// Headless and device-free.
// ============================================================================

#include "edit/commands/reflect_json.h"
#include "export/export_options.h"

#include <whiteout/models/wem/anim/clip.h>
#include <whiteout/models/wem/anim/pose_stage.h>
#include <whiteout/models/wem/native/mdx_native.h>
#include <whiteout/models/wem/nodes/node.h>
#include <whiteout/models/wem/physics/physics.h>
#include <whiteout/models/wem/reflect_bytes.h>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <limits>
#include <string>

using namespace whiteout;
namespace wem = ::whiteout::models::wem;
namespace native = ::whiteout::models::wem::native;
namespace json = ::whiteout::models::gltf::json;
using whiteout::flakes::edit::commands::JsonPatch;
using whiteout::flakes::edit::commands::JsonRead;

namespace {

json::Value Parsed(const std::string& text) {
    json::ParseResult parsed = json::Parse(text);
    REQUIRE(parsed.ok());
    return *parsed.value;
}

/// Read, patch a copy with what was read, and the bytes are the same.
template <class T>
void RoundTrips(const T& value) {
    std::vector<std::string> degrees;
    const json::Value read = JsonRead(value, &degrees);
    INFO(json::Write(read));
    T copy = value;
    std::string error;
    CHECK(JsonPatch(copy, read, error));
    INFO(error);
    CHECK(wem::SameReflected(copy, value));
}

wem::PhysicsBody Body() {
    wem::PhysicsBody body;
    body.id = 3;
    body.node = 2;
    wem::PhysicsShape shape;
    shape.kind = wem::PhysicsShapeKind::Capsule;
    shape.radius = 4.5f;
    shape.length = 12.0f;
    body.shapes.push_back(shape);
    body.linearDamping = 0.25f;
    return body;
}

wem::PhysicsJoint Joint(wem::JointKind kind) {
    wem::PhysicsJoint joint;
    joint.id = 7;
    joint.bodyA = 3;
    joint.bodyB = 4;
    joint.kind = kind;
    joint.lower = -0.5f;
    joint.upper = 0.75f;
    joint.cone = 0.7853982f;
    joint.limitEnabled = true;
    return joint;
}

wem::Node Emitter2() {
    wem::Node node;
    node.name = "Glow";
    node.kind = wem::NodeKind::Wc3ParticleEmitter2;
    node.resetPayloadForKind();
    auto& payload = std::get<wem::Wc3ParticleEmitter2Payload>(node.payload);
    payload.speed = 40.0f;
    payload.latitude = 15.0f;
    payload.rows = 2;
    payload.columns = 4;
    return node;
}

} // namespace

TEST_CASE("A read written back changes no byte", "[mcp][reflect_json]") {
    RoundTrips(Body());
    RoundTrips(Joint(wem::JointKind::ConeTwist));
    RoundTrips(Joint(wem::JointKind::Prismatic));
    RoundTrips(Emitter2());

    native::MdxMaterial block;
    block.priorityPlane = 2;
    for (const f32 alpha : {1.0f, 0.5f}) {
        native::MdxLayer layer;
        layer.alpha = alpha;
        layer.textureId = 1;
        layer.filterMode = native::MdxFilterMode::Blend;
        block.layers.push_back(layer);
    }
    RoundTrips(block);

    wem::Clip clip;
    clip.name = "Walk";
    clip.model = 0;
    clip.duration = 0.8f;
    clip.looping = true;
    clip.containers.emplace_back();
    wem::SubTrack track;
    track.channel = 5;
    track.times = {0.0f, 0.4f};
    track.values.resize(2 * sizeof(f32));
    clip.containers[0].subTracks.push_back(track);
    wem::ClipEvent step;
    step.time = 0.25f;
    step.node = 1;
    step.name = "FootStep";
    clip.events.push_back(step);
    RoundTrips(clip);

    wem::PoseStage stage;
    stage.id = 2;
    stage.name = "Link";
    stage.kind = wem::StageKind::Link;
    stage.driven = {1};
    wem::StageSource source;
    source.id = 1;
    source.node = 2;
    stage.sources.push_back(source);
    RoundTrips(stage);
}

TEST_CASE("A patch writes what it names, and refuses with the path", "[mcp][reflect_json]") {
    wem::Node node = Emitter2();
    const wem::Node before = node;
    std::string error;
    REQUIRE(JsonPatch(node, Parsed(R"({"wc3Particle2":{"rows":8,"start":{"color":[1,0,0]}}})"), error));
    const auto& payload = std::get<wem::Wc3ParticleEmitter2Payload>(node.payload);
    CHECK(payload.rows == 8u);
    CHECK(payload.start.color.x == 1.0f);
    CHECK(payload.speed == 40.0f);
    CHECK(node.name == before.name);

    wem::Node bad = Emitter2();
    CHECK_FALSE(JsonPatch(bad, Parsed(R"({"wc3Particle2":{"start":{"color":[1,"red",0]}}})"), error));
    CHECK(error.rfind("wc3Particle2.start.color", 0) == 0);
    CHECK_FALSE(JsonPatch(bad, Parsed(R"({"wc3Particle2":{"speed":"fast"}})"), error));
    CHECK(error == "wc3Particle2.speed takes a number.");
    // An unknown key lists the ones there are.
    CHECK_FALSE(JsonPatch(bad, Parsed(R"({"wc3Particle2":{"sped":2}})"), error));
    CHECK(error.find("wc3Particle2.sped is not a field here") != std::string::npos);
    CHECK(error.find("speed, variation, latitude") != std::string::npos);
    // A list of records patches in place, and keeps its length.
    native::MdxMaterial block;
    block.layers.resize(2);
    block.layers[0].alpha = 0.75f;
    REQUIRE(JsonPatch(block, Parsed(R"({"layers":[null,{"alpha":0.25}]})"), error));
    CHECK(block.layers[0].alpha == 0.75f);
    CHECK(block.layers[1].alpha == 0.25f);
    CHECK_FALSE(JsonPatch(block, Parsed(R"({"layers":[{"alpha":0.5}]})"), error));
    CHECK(error.find("layers has 2 entries") == 0);
}

TEST_CASE("A discriminator reads, and patches only to what it is", "[mcp][reflect_json]") {
    wem::Node node = Emitter2();
    const json::Value read = JsonRead(node);
    CHECK(read.stringOf("payloadKind") == "wc3_particle_emitter2");
    std::string error;
    CHECK(JsonPatch(node, Parsed(R"({"payloadKind":"wc3_particle_emitter2"})"), error));
    CHECK_FALSE(JsonPatch(node, Parsed(R"({"payloadKind":"bone"})"), error));
    CHECK(error.find("payloadKind is read-only") == 0);
    CHECK(std::holds_alternative<wem::Wc3ParticleEmitter2Payload>(node.payload));
}

TEST_CASE("Enums by name both ways; NaN reads as null", "[mcp][reflect_json]") {
    wem::PhysicsJoint joint = Joint(wem::JointKind::ConeTwist);
    CHECK(JsonRead(joint).stringOf("kind") == "coneTwist");
    std::string error;
    REQUIRE(JsonPatch(joint, Parsed(R"({"kind":"revolute"})"), error));
    CHECK(joint.kind == wem::JointKind::Revolute);
    REQUIRE(JsonPatch(joint, Parsed(R"({"kind":1})"), error));
    CHECK_FALSE(JsonPatch(joint, Parsed(R"({"kind":"hinge"})"), error));
    CHECK(error.find("spherical, revolute, coneTwist") != std::string::npos);
    CHECK_FALSE(JsonPatch(joint, Parsed(R"({"kind":9})"), error));

    wem::PhysicsBody body = Body();
    body.linearDamping = std::numeric_limits<f32>::quiet_NaN();
    const json::Value read = JsonRead(body);
    REQUIRE(read.find("linearDamping") != nullptr);
    CHECK(read.find("linearDamping")->isNull());
}

TEST_CASE("Export options read and patch, the bake runs left out", "[mcp][reflect_json]") {
    whiteout::flakes::MdxExportOptions mdx;
    RoundTrips(mdx);
    std::string error;
    REQUIRE(JsonPatch(mdx, Parsed(R"({"textures":false,"reduceKeysPercent":2,"lods":{"generate":true}})"), error));
    CHECK_FALSE(mdx.textures);
    REQUIRE(mdx.reduceKeysPercent);
    CHECK(*mdx.reduceKeysPercent == 2.0f);
    REQUIRE(mdx.lods);
    CHECK(mdx.lods->generate);
    CHECK(JsonRead(mdx).find("bakeRuns") == nullptr);
    whiteout::flakes::ObjExportOptions obj;
    REQUIRE(JsonPatch(obj, Parsed(R"({"pose":{"clip":"Stand","seconds":0.5}})"), error));
    REQUIRE(obj.pose);
    CHECK(obj.pose->clip == "Stand");
    RoundTrips(whiteout::flakes::FbxExportOptions{});
    RoundTrips(whiteout::flakes::M3ExportOptions{});
    RoundTrips(whiteout::flakes::GltfExportOptions{});
    RoundTrips(whiteout::flakes::M3SaveOptions{});
}

TEST_CASE("Angles stored in radians read and write in degrees, by struct and field", "[mcp][reflect_json]") {
    std::vector<std::string> degrees;
    wem::PhysicsJoint cone = Joint(wem::JointKind::ConeTwist);
    const json::Value read = JsonRead(cone, &degrees);
    CHECK(read.numberOf("cone") == Catch::Approx(45.0).margin(1e-4));
    CHECK(read.numberOf("lower") == Catch::Approx(-28.6479).margin(1e-3));
    CHECK(degrees == std::vector<std::string>{"lower", "upper", "cone"});
    std::string error;
    REQUIRE(JsonPatch(cone, Parsed(R"({"cone":90,"upper":30})"), error));
    CHECK(cone.cone == Catch::Approx(1.5707963f));
    CHECK(cone.upper == Catch::Approx(0.5235988f));

    // A Prismatic joint's limits are distances.
    wem::PhysicsJoint slide = Joint(wem::JointKind::Prismatic);
    degrees.clear();
    CHECK(JsonRead(slide, &degrees).numberOf("lower") == Catch::Approx(-0.5));
    CHECK(degrees == std::vector<std::string>{"cone"});
    REQUIRE(JsonPatch(slide, Parsed(R"({"upper":3})"), error));
    CHECK(slide.upper == 3.0f);

    // PREM's latitude is radians; PRE2's is degrees already.
    wem::Node prem;
    prem.kind = wem::NodeKind::Wc3ParticleEmitter1;
    prem.resetPayloadForKind();
    std::get<wem::Wc3ParticleEmitter1Payload>(prem.payload).latitude = 0.5235988f;
    degrees.clear();
    const json::Value premRead = JsonRead(prem, &degrees);
    CHECK(premRead.find("wc3Particle1")->numberOf("latitude") == Catch::Approx(30.0).margin(1e-4));
    CHECK(degrees == std::vector<std::string>{"wc3Particle1.longitude", "wc3Particle1.latitude"});
    degrees.clear();
    CHECK(JsonRead(Emitter2(), &degrees).find("wc3Particle2")->numberOf("latitude") == 15.0);
    CHECK(degrees.empty());
}
