// The Effects workspace's commands (EDIT_MODE_EFFECTS_PLAN.md §1.1 item 15): an
// agent's node_add of an effect is the node New ▾ makes, one undo takes it
// back, and effect_query reads what the panel shows. Headless.

#include "edit/commands/command_registry.h"
#include "edit/effect_edits.h"
#include "edit/effect_field_edit.h"
#include "edit/model_create.h"
#include "mcp/command_batch.h"

#include <whiteout/models/wem/reflect_bytes.h>
#include <whiteout/models/wem/scene_ops.h>

#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <cstring>
#include <string>

using namespace whiteout;
using namespace whiteout::flakes;
namespace wem = ::whiteout::models::wem;
namespace commands = ::whiteout::flakes::edit::commands;
namespace json = ::whiteout::models::gltf::json;

namespace {

edit::EditSession NewSession(wem::ProfileId profile) {
    edit::NewModelSpec spec;
    spec.profile = profile;
    spec.name = "agent";
    return edit::EditSession(edit::NewModelDocument(spec), spec.profile);
}

commands::CommandResult Call(edit::EditSession& session, const char* command, const char* args) {
    const commands::CommandSpec* spec = commands::Registry().Get(command);
    REQUIRE(spec != nullptr);
    json::ParseResult parsed = json::Parse(args);
    REQUIRE(parsed.ok());
    return mcp::RunGrouped(session, *spec, *parsed.value, std::string("MCP: ") + command);
}

/// The last node's handle, and the node.
std::pair<std::string, u32> LastNode(edit::EditSession& session) {
    const u32 node = session.Nodes()->size() - 1;
    return {session.Handles().HandleOf(edit::HandleKind::Node, node), node};
}

/// @p property of @p node keyed in one animation, with tangents, and a loop.
void KeyProperty(edit::EditSession& session, u32 node, u32 property) {
    wem::Document& document = session.Document();
    wem::Model& model = document.models[0];
    wem::AnimChannel channel;
    channel.id = model.animChannels.nextFreeId();
    channel.target.kind = wem::TrackTarget::Kind::Node;
    channel.target.node = node;
    channel.target.channel = wem::Channel::EmitterProperty;
    channel.target.sub = wem::EmitterPropertySub(property);
    channel.valueType = wem::geom::AttrType::F32;
    const f32 init = 10.0f;
    channel.initValue.resize(sizeof(f32));
    std::memcpy(channel.initValue.data(), &init, sizeof(f32));
    model.animChannels.add(channel);
    const auto clip = [&](const char* name, wem::ClipFlags flags, wem::Interpolation interp, std::vector<f32> times,
                          std::vector<f32> values) {
        wem::Clip c;
        c.name = name;
        c.model = 0;
        c.duration = 1.0f;
        c.flags = flags;
        c.containers.emplace_back();
        wem::SubTrack track;
        track.channel = channel.id;
        track.interp = interp;
        track.times = std::move(times);
        track.values.resize(values.size() * sizeof(f32));
        std::memcpy(track.values.data(), values.data(), track.values.size());
        c.containers[0].subTracks.push_back(std::move(track));
        document.clips.push_back(std::move(c));
    };
    clip("Stand", wem::ClipFlags::None, wem::Interpolation::Hermite, {0.0f, 1.0f}, {10, 1, 2, 20, 3, 4});
    clip("loop", wem::ClipFlags::AutoPlay | wem::ClipFlags::WorldClocked, wem::Interpolation::Linear, {0.0f, 1.0f},
         {5, 15});
}

f32 PayloadSpeed(edit::EditSession& session, u32 node) {
    return std::get<wem::Wc3ParticleEmitter2Payload>(session.Nodes()->nodes[node].payload).speed;
}

} // namespace

TEST_CASE("node_add makes the effect New makes, as one undo step", "[effects][commands]") {
    for (const auto& [kind, tool] : {std::pair{"particle_emitter_2", edit::CreateTool::Particle2},
                                     std::pair{"ribbon_emitter", edit::CreateTool::Ribbon}}) {
        edit::EditSession session = NewSession(wem::ProfileId::Wc3Reforged);
        const std::vector<u8> before = wem::ReflectBytes(session.Document());
        // New's node, on a copy of the same tree.
        wem::NodeTree reference = *session.Nodes();
        const edit::NodeAddEdit made = edit::NewEffect(reference, tool, wem::kInvalidNode);
        REQUIRE(!made.empty());

        const std::string args = std::string(R"({"kind":")") + kind + R"("})";
        const commands::CommandResult r = Call(session, "node_add", args.c_str());
        INFO(kind << ": " << r.error);
        REQUIRE(r.ok);
        const wem::NodeTree& tree = *session.Nodes();
        REQUIRE(tree.size() == reference.size());
        const wem::Node& node = tree.nodes[tree.size() - 1];
        CHECK(node.kind == reference.nodes[made.node].kind);
        CHECK(wem::SameReflected(node, reference.nodes[made.node]));
        if (const auto* pre2 = std::get_if<wem::Wc3ParticleEmitter2Payload>(&node.payload)) {
            CHECK(pre2->width == 5.0f);
            CHECK(pre2->length == 5.0f);
        }
        if (const auto* ribbon = std::get_if<wem::Wc3RibbonEmitterPayload>(&node.payload)) {
            CHECK(ribbon->heightAbove == 20.0f);
            CHECK(ribbon->heightBelow == 20.0f);
        }
        REQUIRE(session.Undo());
        CHECK(wem::ReflectBytes(session.Document()) == before);
    }
}

TEST_CASE("effect_query lists the effects with their kinds", "[effects][commands]") {
    edit::EditSession session = NewSession(wem::ProfileId::Wc3Reforged);
    REQUIRE(Call(session, "node_add", R"({"kind":"particle_emitter_2","name":"Flame"})").ok);
    REQUIRE(Call(session, "node_add", R"({"kind":"popcorn_emitter","name":"Glow"})").ok);
    const commands::CommandResult r = Call(session, "effect_query", "{}");
    INFO(r.error);
    REQUIRE(r.ok);
    const json::Value* effects = r.data.find("effects");
    REQUIRE(effects != nullptr);
    REQUIRE(effects->isArray());
    REQUIRE(effects->size() == 2);
    CHECK(effects->at(0).find("kind")->asString() == "particle_emitter_2");
    CHECK(effects->at(1).find("kind")->asString() == "popcorn_emitter");
    // A node that is not an effect is refused, in English.
    const std::string root = session.Handles().HandleOf(edit::HandleKind::Node, 0);
    const std::string args = std::string(R"({"node":")") + root + R"("})";
    const commands::CommandResult refused = Call(session, "effect_query", args.c_str());
    CHECK_FALSE(refused.ok);
}

TEST_CASE("effect_set writes a field as one step, and refuses a keyed one", "[effects][commands]") {
    edit::EditSession session = NewSession(wem::ProfileId::Wc3Reforged);
    REQUIRE(Call(session, "node_add", R"({"kind":"particle_emitter_2","name":"Flame"})").ok);
    const auto [handle, node] = LastNode(session);
    const std::vector<u8> before = wem::ReflectBytes(session.Document());

    const std::string set = R"({"node":")" + handle + R"(","field":"speed","value":42})";
    const commands::CommandResult r = Call(session, "effect_set", set.c_str());
    INFO(r.error);
    REQUIRE(r.ok);
    CHECK(PayloadSpeed(session, node) == 42.0f);
    REQUIRE(session.Undo());
    CHECK(wem::ReflectBytes(session.Document()) == before);

    // The form's key names the field too; a value the form refuses is refused.
    const std::string byKey = R"({"node":")" + handle + R"(","field":"edit.field.gravity","value":3})";
    CHECK(Call(session, "effect_set", byKey.c_str()).ok);
    const std::string negative = R"({"node":")" + handle + R"(","field":"width","value":-1})";
    CHECK_FALSE(Call(session, "effect_set", negative.c_str()).ok);
    const std::string unknown = R"({"node":")" + handle + R"(","field":"wobble","value":1})";
    CHECK_FALSE(Call(session, "effect_set", unknown.c_str()).ok);

    // Keyed: refused, and nothing changes.
    KeyProperty(session, node, static_cast<u32>(wem::Wc3Particle2Property::Speed));
    const std::vector<u8> keyed = wem::ReflectBytes(session.Document());
    const commands::CommandResult refused = Call(session, "effect_set", set.c_str());
    CHECK_FALSE(refused.ok);
    CHECK(wem::ReflectBytes(session.Document()) == keyed);
}

TEST_CASE("effect_scale_track leaves the document a keyed drag leaves", "[effects][commands]") {
    const auto make = [] {
        edit::EditSession session = NewSession(wem::ProfileId::Wc3Reforged);
        REQUIRE(Call(session, "node_add", R"({"kind":"particle_emitter_2","name":"Flame"})").ok);
        KeyProperty(session, session.Nodes()->size() - 1, static_cast<u32>(wem::Wc3Particle2Property::Speed));
        return session;
    };
    edit::EditSession byCommand = make();
    edit::EditSession byDrag = make();
    const auto [handle, node] = LastNode(byCommand);

    const std::string args = R"({"node":")" + handle + R"(","field":"speed","factor":2.5})";
    const commands::CommandResult r = Call(byCommand, "effect_scale_track", args.c_str());
    INFO(r.error);
    REQUIRE(r.ok);
    {
        const edit::EffectField* speed = edit::FindEffectField(wem::NodeKind::Wc3ParticleEmitter2, "speed");
        REQUIRE(speed != nullptr);
        edit::EffectFieldEdit drag(byDrag, node, *speed, 20.0f);
        drag.Set(30.0f);
        drag.Set(50.0f);
        drag.Commit();
    }
    CHECK(wem::ReflectBytes(byCommand.Document()) == wem::ReflectBytes(byDrag.Document()));

    // An offset for an angle; neither on a field with no keys.
    const std::string unkeyed = R"({"node":")" + handle + R"(","field":"gravity","factor":2})";
    CHECK_FALSE(Call(byCommand, "effect_scale_track", unkeyed.c_str()).ok);
    KeyProperty(byCommand, node, static_cast<u32>(wem::Wc3Particle2Property::Latitude));
    const std::string offset = R"({"node":")" + handle + R"(","field":"latitude","offset":15})";
    const commands::CommandResult moved = Call(byCommand, "effect_offset_track", offset.c_str());
    INFO(moved.error);
    CHECK(moved.ok);
}

TEST_CASE("effect_place scales as the Scale ring's drag does, as one undo step", "[effects][commands]") {
    const auto make = [] {
        edit::EditSession session = NewSession(wem::ProfileId::Wc3Reforged);
        REQUIRE(Call(session, "node_add", R"({"kind":"popcorn_emitter","name":"Glow"})").ok);
        return session;
    };
    edit::EditSession byCommand = make();
    edit::EditSession byRing = make();
    const auto [handle, node] = LastNode(byCommand);
    const std::vector<u8> before = wem::ReflectBytes(byCommand.Document());

    const std::string args = R"({"node":")" + handle + R"(","scale":2})";
    const commands::CommandResult r = Call(byCommand, "effect_place", args.c_str());
    INFO(r.error);
    REQUIRE(r.ok);
    {
        // The ring: a capture at the grab, each frame from it, one entry on release.
        edit::ScenePlaceEdit capture = edit::BeginPlacementCapture(byRing.Document(), byRing.ModelIndex(), {node});
        edit::PlaceEffectFrom(byRing.Document(), capture, node, Quaternion{0, 0, 0, 1}, 1.5f);
        edit::PlaceEffectFrom(byRing.Document(), capture, node, Quaternion{0, 0, 0, 1}, 2.0f);
        edit::EndPlacementCapture(capture, byRing.Document());
        byRing.Commit(std::move(capture));
    }
    CHECK(wem::ReflectBytes(byCommand.Document()) == wem::ReflectBytes(byRing.Document()));
    CHECK(wem::ReflectBytes(byCommand.Document()) != before);
    REQUIRE(byCommand.Undo());
    CHECK(wem::ReflectBytes(byCommand.Document()) == before);
    // A factor of 0 or below is refused.
    const std::string zero = R"({"node":")" + handle + R"(","scale":0})";
    CHECK_FALSE(Call(byCommand, "effect_place", zero.c_str()).ok);
}

TEST_CASE("effect_place turns as Aim's drag does by the same angle, as one undo step", "[effects][commands][aim]") {
    const auto make = [] {
        edit::EditSession session = NewSession(wem::ProfileId::Wc3Reforged);
        REQUIRE(Call(session, "node_add", R"({"kind":"particle_emitter_2","name":"Sparks"})").ok);
        return session;
    };
    edit::EditSession byCommand = make();
    edit::EditSession byGizmo = make();
    const auto [handle, node] = LastNode(byCommand);
    const std::vector<u8> before = wem::ReflectBytes(byCommand.Document());

    // 90° about Z: [0, 0, sin 45°, cos 45°].
    const std::string args = R"({"node":")" + handle + R"(","rotate":{"quat":[0,0,0.70710678,0.70710678]}})";
    const commands::CommandResult r = Call(byCommand, "effect_place", args.c_str());
    INFO(r.error);
    REQUIRE(r.ok);
    {
        const Quaternion yaw = Quaternion::from_axis_angle({0, 0, 1}, 3.14159265358979323846f * 0.5f);
        edit::ScenePlaceEdit capture = edit::BeginPlacementCapture(byGizmo.Document(), byGizmo.ModelIndex(), {node});
        const edit::NodePose pose = edit::PoseNodes(byGizmo.Document(), byGizmo.ModelIndex(), {}, {}, false);
        const edit::NodeSolveFrame frame = edit::SolveFrameOf(byGizmo.Document().models[0].nodes, pose, node);
        edit::PlaceEffectFrom(byGizmo.Document(), capture, node,
                              edit::AimTurn(frame, Matrix44f::rotation(yaw).transpose()), 1.0f);
        edit::EndPlacementCapture(capture, byGizmo.Document());
        byGizmo.Commit(std::move(capture));
    }
    // The same turn, to the quaternion's last bits: the command normalises what it reads.
    const auto turnOf = [](const edit::EditSession& session) {
        const wem::Clip& loop = session.Document().clips.back();
        REQUIRE(loop.name == wem::kFrameLoopName);
        REQUIRE(loop.containers.size() == 1);
        REQUIRE(loop.containers[0].subTracks.size() == 1);
        Quaternion q;
        REQUIRE(loop.containers[0].subTracks[0].values.size() == sizeof(q));
        std::memcpy(&q, loop.containers[0].subTracks[0].values.data(), sizeof(q));
        return q;
    };
    CHECK(byCommand.Document().clips.size() == byGizmo.Document().clips.size());
    const Quaternion a = turnOf(byCommand), b = turnOf(byGizmo);
    CHECK(std::abs(std::abs(a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w) - 1.0f) < 1e-5f);
    REQUIRE(byCommand.Undo());
    CHECK(wem::ReflectBytes(byCommand.Document()) == before);
}
