// The Effects workspace's commands (EDIT_MODE_EFFECTS_PLAN.md §1.1 item 15): an
// agent's node_add of an effect is the node New ▾ makes, one undo takes it
// back, and effect_query reads what the panel shows. Headless.

#include "edit/commands/command_registry.h"
#include "edit/create_commit.h"
#include "edit/effect_edits.h"
#include "edit/effect_life.h"
#include "edit/effect_gizmo_math.h"
#include "edit/effect_mesh_source.h"
#include "edit/effect_stage_doc.h"
#include "edit/sc2_effect_fields.h"
#include "edit/effect_field_edit.h"
#include "edit/model_create.h"
#include "edit/scene_edits.h"
#include "mcp/command_batch.h"

#include <whiteout/models/m3/structures.h>
#include <whiteout/models/wem/converters.h>
#include <whiteout/models/wem/reflect_bytes.h>
#include <whiteout/models/wem/scene_ops.h>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <string>

using namespace whiteout;
using namespace whiteout::flakes;
namespace wem = ::whiteout::models::wem;
namespace commands = ::whiteout::flakes::edit::commands;
namespace json = ::whiteout::models::gltf::json;
namespace m3 = ::whiteout::m3;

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

TEST_CASE("X2: effect_shape sets the shape, its shell and extents as one step, and refuses a keyed extent",
          "[effects][commands][x2]") {
    edit::EditSession session = NewSession(wem::ProfileId::Sc2);
    REQUIRE(Call(session, "node_add", R"({"kind":"sc2_particle_emitter","name":"Puff"})").ok);
    const auto [handle, node] = LastNode(session);
    const std::vector<u8> before = wem::ReflectBytes(session.Document());
    const std::string args = R"({"node":")" + handle +
                             R"(","shape":"box","width":2,"length":3,"height":4,"shell":true,"inner_height":1})";
    const commands::CommandResult r = Call(session, "effect_shape", args.c_str());
    INFO(r.error);
    REQUIRE(r.ok);
    const auto& p = std::get<wem::Sc2ParticleEmitterPayload>(session.Nodes()->nodes[node].payload);
    CHECK(p.emitterShape == wem::Sc2EmitterShape::Box);
    CHECK(p.shapeOuter.initValue == Vector3f{2, 3, 4});
    CHECK(p.shapeInner.initValue.z == 1.0f);
    CHECK((p.flags & edit::kSc2ShapeCutout) != 0);
    REQUIRE(session.Undo());
    CHECK(wem::ReflectBytes(session.Document()) == before);
    // A keyed extent is a track's, and its component alone scales.
    KeyProperty(session, node, static_cast<u32>(wem::Sc2ParticleProperty::OuterRadius));
    const std::string keyed = R"({"node":")" + handle + R"(","radius":2})";
    CHECK_FALSE(Call(session, "effect_shape", keyed.c_str()).ok);
}

TEST_CASE("X2: effect_spline_point moves a joined point with its twin and mirrors the smooth tangent",
          "[effects][commands][x2]") {
    edit::EditSession session = NewSession(wem::ProfileId::Sc2);
    REQUIRE(Call(session, "node_add", R"({"kind":"sc2_particle_emitter","name":"Arc"})").ok);
    const auto [handle, node] = LastNode(session);
    const std::string shape = R"({"node":")" + handle + R"(","shape":"spline"})";
    REQUIRE(Call(session, "effect_shape", shape.c_str()).ok);
    const std::string add = R"({"node":")" + handle + R"(","op":"add_segment"})";
    REQUIRE(Call(session, "effect_spline_point", add.c_str()).ok);
    REQUIRE(Call(session, "effect_spline_point", add.c_str()).ok);
    const auto points = [&] {
        std::vector<Vector3f> out;
        for (const auto& point :
             std::get<wem::Sc2ParticleEmitterPayload>(session.Nodes()->nodes[node].payload).splinePoints)
            out.push_back(point.initValue);
        return out;
    };
    std::vector<Vector3f> was = points();
    REQUIRE(was.size() == 8);
    // The second segment continues the first straight on: joined and smooth.
    CHECK(was[4] == was[3]);
    CHECK(edit::SplineSmoothAt(was, 2, edit::SplineJoinTolerance(was)));
    // The joint moves both ends.
    const std::string joint = R"({"node":")" + handle + R"(","op":"move","point":3,"position":[1.5,1,0]})";
    REQUIRE(Call(session, "effect_spline_point", joint.c_str()).ok);
    std::vector<Vector3f> now = points();
    CHECK(now[3] == Vector3f{1.5f, 1, 0});
    CHECK(now[4] == Vector3f{1.5f, 1, 0});
    // Smooth on a tangent turns its neighbour through the joint, at the
    // neighbour's own length (the joint's move left the curve bent there).
    was = now;
    const std::string tangent = R"({"node":")" + handle + R"(","op":"move","point":2,"position":[1.5,2,0],"smooth":true})";
    REQUIRE(Call(session, "effect_spline_point", tangent.c_str()).ok);
    now = points();
    CHECK(now[2] == Vector3f{1.5f, 2, 0});
    const Vector3f mirrored = now[5] - now[3];
    CHECK(std::abs(mirrored.length() - (was[5] - was[3]).length()) < 1e-5f);
    CHECK(std::abs(mirrored.dot(Vector3f{0, -1, 0}) - mirrored.length()) < 1e-5f);
    // Reverse runs t the other way; delete takes a segment out.
    const std::string reverse = R"({"node":")" + handle + R"(","op":"reverse"})";
    REQUIRE(Call(session, "effect_spline_point", reverse.c_str()).ok);
    CHECK(points().front() == now.back());
    const std::string remove = R"({"node":")" + handle + R"(","op":"delete_segment","segment":1})";
    REQUIRE(Call(session, "effect_spline_point", remove.c_str()).ok);
    CHECK(points().size() == 4);
}

TEST_CASE("X3: a painted mesh source exports colour on every vertex and comes back equal", "[effects][commands][x3]") {
    edit::EditSession session = NewSession(wem::ProfileId::Sc2);
    REQUIRE(Call(session, "mesh_create", R"({"primitive":"plane"})").ok);
    REQUIRE(Call(session, "mesh_create", R"({"primitive":"plane"})").ok);
    // A third mesh no system emits from, which has no colour either.
    REQUIRE(Call(session, "mesh_create", R"({"primitive":"plane"})").ok);
    REQUIRE(Call(session, "node_add", R"({"kind":"sc2_particle_emitter","name":"Sparks"})").ok);
    const auto [handle, node] = LastNode(session);
    REQUIRE(Call(session, "effect_shape", (R"({"node":")" + handle + R"(","shape":"mesh"})").c_str()).ok);
    const std::string pick =
        R"({"node":")" + handle + R"(","sections":[{"mesh":0,"section":0},{"mesh":1,"section":0}]})";
    REQUIRE(Call(session, "effect_mesh_sources", pick.c_str()).ok);
    const wem::Model& model = session.Document().models[0];
    REQUIRE(model.meshes.size() == 3);
    for (const wem::Mesh& mesh : model.meshes)
        REQUIRE_FALSE(mesh.attributes.has(wem::geom::names::color(0), wem::geom::Domain::Halfedge));
    const std::vector<u8> before = wem::ReflectBytes(session.Document());

    // Black at one corner; the planes stand together, so each has one, and
    // the third, no system's, is left without colour.
    const Vector3f corner =
        model.meshes[0].attributes.get<const Vector3f>(wem::geom::names::kPosition, wem::geom::Domain::Vertex)[0];
    const std::string paint = R"({"node":")" + handle + R"(","centre":[)" + std::to_string(corner.x) + "," +
                              std::to_string(corner.y) + "," + std::to_string(corner.z) +
                              R"(],"radius":0.001,"mode":"set","value":0})";
    const commands::CommandResult painted = Call(session, "effect_paint_weight", paint.c_str());
    INFO(painted.error);
    REQUIRE(painted.ok);
    const std::vector<f32> red0 = edit::VertexRed(model.meshes[0]);
    const std::vector<f32> red1 = edit::VertexRed(model.meshes[1]);
    CHECK(red0[0] == 0.0f);
    CHECK(std::count(red0.begin(), red0.end(), 255.0f) == static_cast<long>(red0.size()) - 1);
    CHECK(std::count(red1.begin(), red1.end(), 255.0f) == static_cast<long>(red1.size()) - 1);
    CHECK_FALSE(model.meshes[2].attributes.has(wem::geom::names::color(0), wem::geom::Domain::Halfedge));

    // Exported: colour on every vertex, the third mesh's white, and the red
    // that comes back is the red that went.
    const wem::Result<m3::Model> written = wem::M3Converter{}.toM3(session.Document(), wem::ProfileId::Sc2);
    REQUIRE(written.ok());
    REQUIRE(written.value->vertices.hasVertexColors());
    const std::vector<m3::ColorBGRA> colours = written.value->vertices.getColors();
    CHECK(colours.size() == written.value->vertices.getPositions().size());
    const long black = std::count_if(colours.begin(), colours.end(), [](const m3::ColorBGRA& c) { return c.r == 0; });
    const long white = std::count_if(colours.begin(), colours.end(), [](const m3::ColorBGRA& c) { return c.r == 255; });
    CHECK(black >= 1);
    CHECK(black + white == static_cast<long>(colours.size()));
    const wem::Result<wem::Document> back = wem::M3Converter{}.fromM3(*written.value, wem::ProfileId::Sc2);
    REQUIRE(back.ok());
    std::vector<f32> was, now;
    for (const wem::Mesh& mesh : model.meshes)
        for (const f32 r : edit::VertexRed(mesh))
            was.push_back(r);
    for (const wem::Mesh& mesh : back.value->models[0].meshes)
        for (const f32 r : edit::VertexRed(mesh))
            now.push_back(r);
    std::sort(was.begin(), was.end());
    std::sort(now.begin(), now.end());
    CHECK(std::count(now.begin(), now.end(), 0.0f) == std::count(was.begin(), was.end(), 0.0f));

    // One undo takes the stroke, both meshes' colour with it.
    REQUIRE(session.Undo());
    CHECK(wem::ReflectBytes(session.Document()) == before);
}

TEST_CASE("X3: Paint on a copy paints a hidden copy the system emits from, and leaves the mesh drawn as it was",
          "[effects][commands][x3]") {
    edit::EditSession session = NewSession(wem::ProfileId::Sc2);
    REQUIRE(Call(session, "mesh_create", R"({"primitive":"plane"})").ok);
    REQUIRE(Call(session, "node_add", R"({"kind":"sc2_particle_emitter","name":"Sparks"})").ok);
    const auto [handle, node] = LastNode(session);
    REQUIRE(Call(session, "effect_shape", (R"({"node":")" + handle + R"(","shape":"mesh"})").c_str()).ok);
    REQUIRE(Call(session, "effect_mesh_sources",
                 (R"({"node":")" + handle + R"(","sections":[{"mesh":0,"section":0}]})").c_str())
                .ok);
    const std::vector<u8> before = wem::ReflectBytes(session.Document());
    const commands::CommandResult r = Call(
        session, "effect_paint_weight",
        (R"({"node":")" + handle + R"(","centre":[0,0,0],"radius":100,"mode":"set","value":40,"on_copy":true})").c_str());
    INFO(r.error);
    REQUIRE(r.ok);
    const wem::Model& model = session.Document().models[0];
    REQUIRE(model.meshes.size() == 2);
    // The drawn mesh is untouched; the copy is hidden, painted, and the source.
    CHECK_FALSE(model.meshes[0].attributes.has(wem::geom::names::color(0), wem::geom::Domain::Halfedge));
    for (const wem::MeshSection& section : model.meshes[1].sections)
        CHECK((section.flags & wem::SectionFlags::Hidden) == wem::SectionFlags::Hidden);
    for (const f32 red : edit::VertexRed(model.meshes[1]))
        CHECK(red < 255.0f);
    const auto& p = std::get<wem::Sc2ParticleEmitterPayload>(session.Nodes()->nodes[node].payload);
    CHECK(p.shapeSections == std::vector<u32>{wem::Sc2ShapeSection(1, 0)});
    // The command is one step, the copy and the stroke together.
    REQUIRE(session.Undo());
    CHECK(wem::ReflectBytes(session.Document()) == before);
}

TEST_CASE("X3: a mesh emitter's sources come to the stage before the backdrop, its entries renumbered",
          "[effects][commands][x3]") {
    edit::EditSession session = NewSession(wem::ProfileId::Sc2);
    // Two meshes; the system emits from the second alone.
    REQUIRE(Call(session, "mesh_create", R"({"primitive":"box"})").ok);
    REQUIRE(Call(session, "mesh_create", R"({"primitive":"plane"})").ok);
    REQUIRE(Call(session, "node_add", R"({"kind":"sc2_particle_emitter","name":"Sparks"})").ok);
    const auto [handle, node] = LastNode(session);
    REQUIRE(Call(session, "effect_shape", (R"({"node":")" + handle + R"(","shape":"mesh"})").c_str()).ok);
    REQUIRE(Call(session, "effect_mesh_sources",
                 (R"({"node":")" + handle + R"(","sections":[{"mesh":1,"section":0}]})").c_str())
                .ok);
    edit::StageOptions options;
    options.checker = 1.0f;
    const std::optional<edit::StageDocument> stage =
        edit::BuildEffectStageDocument(session.Document(), 0, wem::ProfileId::Sc2, node, options);
    REQUIRE(stage);
    REQUIRE(stage->sourceMeshes == std::vector<u32>{1});
    const wem::Model& staged = stage->document.models[0];
    REQUIRE(staged.meshes.size() == 2);
    CHECK(staged.meshes[0].name == session.Document().models[0].meshes[1].name);
    CHECK(staged.meshes[1].name == "backdrop");
    u32 emitter = wem::kInvalidNode;
    for (const edit::StageDocument::Emitter& e : stage->emitters)
        if (e.source == node)
            emitter = e.stage;
    REQUIRE(emitter != wem::kInvalidNode);
    const auto& p = std::get<wem::Sc2ParticleEmitterPayload>(staged.nodes.nodes[emitter].payload);
    CHECK(p.shapeSections == std::vector<u32>{wem::Sc2ShapeSection(0, 0)});
    // Where it is drawn, the stage's source stands where the model's does.
    const std::vector<Vector3f> rest = edit::SourceRest(*stage, 0);
    const std::span<const Vector3f> model =
        session.Document().models[0].meshes[1].attributes.get<const Vector3f>(wem::geom::names::kPosition,
                                                                             wem::geom::Domain::Vertex);
    REQUIRE(rest.size() == model.size());
    for (usize v = 0; v < rest.size(); ++v)
        CHECK((rest[v] - model[v]).length() < 1e-4f);
}

TEST_CASE("X5: effect_models keeps the game's rule that Use Model needs a model", "[effects][commands][x5]") {
    edit::EditSession session = NewSession(wem::ProfileId::Sc2);
    REQUIRE(Call(session, "node_add", R"({"kind":"sc2_particle_emitter","name":"Debris"})").ok);
    const auto [handle, node] = LastNode(session);
    const auto par = [&]() -> const wem::Sc2ParticleEmitterPayload& {
        return std::get<wem::Sc2ParticleEmitterPayload>(session.Nodes()->nodes[node].payload);
    };
    // Not on with no model: the game would divide by zero.
    const commands::CommandResult refused =
        Call(session, "effect_models", (R"({"node":")" + handle + R"(","use_model":true})").c_str());
    REQUIRE(refused.ok);
    CHECK((par().flags & edit::kSc2ModelParticles) == 0);
    CHECK(refused.text.find("stays off") != std::string::npos);
    // Two models, on, turned and spun.
    REQUIRE(Call(session, "effect_models",
                 (R"({"node":")" + handle +
                  R"(","models":["a/one.m3","b/two.m3"],"use_model":true,"swap_yz":true,"random_axis":true})")
                     .c_str())
                .ok);
    REQUIRE(par().models.size() == 2);
    CHECK(par().models[1].path == "b/two.m3");
    CHECK((par().flags & edit::kSc2ModelParticles) != 0);
    CHECK((par().flags & edit::kSc2SwapYZ) != 0);
    CHECK((par().rotationFlags & edit::kSc2RandomSpinAxis) != 0);
    // The last one out turns it off, in the same entry.
    const commands::CommandResult emptied =
        Call(session, "effect_models", (R"({"node":")" + handle + R"(","remove":["a/one.m3","b/two.m3"]})").c_str());
    REQUIRE(emptied.ok);
    CHECK(par().models.empty());
    CHECK((par().flags & edit::kSc2ModelParticles) == 0);
    CHECK(emptied.text.find("went off") != std::string::npos);
    REQUIRE(session.Undo());
    CHECK(par().models.size() == 2);
    CHECK((par().flags & edit::kSc2ModelParticles) != 0);
}

TEST_CASE("X6: effect_life, effect_wave and effect_flipbook write what the panes write", "[effects][commands][x6]") {
    using SP = wem::Sc2ParticleProperty;
    edit::EditSession session = NewSession(wem::ProfileId::Sc2);
    const u32 node = edit::CommitCreated(
        session, edit::EffectDraft(*session.Nodes(), edit::CreateTool::Sc2Particle, wem::kInvalidNode), "system");
    REQUIRE(node != wem::kInvalidNode);
    const std::string handle = session.Handles().HandleOf(edit::HandleKind::Node, node);
    const auto par = [&]() -> const wem::Sc2ParticleEmitterPayload& {
        return std::get<wem::Sc2ParticleEmitterPayload>(session.Nodes()->nodes[node].payload);
    };
    const auto call = [&](const char* command, const std::string& rest) {
        return Call(session, command, (R"({"node":")" + handle + "\"," + rest + "}").c_str());
    };

    // Life: Size's keys, its mid carrying Colour's, held either side.
    REQUIRE(call("effect_life", R"("lane":"size","keys":[0.5,2,1],"mid_time":0.3,"with":["colour"],)"
                                R"("smoothing":"linear_hold","hold":0.1)")
                .ok);
    CHECK(par().sizeAnimation.initValue.y == 2.0f);
    CHECK(par().sizeMidTime == 0.3f);
    CHECK(par().colorMidTime == 0.3f);
    CHECK(par().alphaMidTime != 0.3f);
    CHECK(par().sizeSmoothing == wem::Sc2Smoothing::LinearWithHold);
    CHECK(par().sizeMidHoldTime == 0.1f);
    // Inside the hold the lane is the middle key, full width.
    const std::vector<edit::Sc2LifePoint> lanes = edit::Sc2LifeLanes(par(), edit::Sc2ElementKeysOf(par()), 100, false);
    CHECK(std::abs(lanes[35].size - 2.0f) < 1e-3f);
    // Mid off writes the Art Tools' 0.996; on gives back what it had.
    REQUIRE(call("effect_life", R"("lane":"size","mid":false)").ok);
    CHECK(par().sizeMidTime == edit::kMidOff);
    REQUIRE(call("effect_life", R"("lane":"size","mid":true)").ok);
    CHECK(par().sizeMidTime == 0.3f);
    // Alpha runs the colour's smoothing; rotation reads degrees.
    CHECK_FALSE(call("effect_life", R"("lane":"alpha","smoothing":"bezier")").ok);
    REQUIRE(call("effect_life", R"("lane":"rotation","keys":[0,90,180])").ok);
    CHECK(std::abs(par().rotationAnimation.initValue.y - 1.5707963f) < 1e-5f);
    // A Bezier lane whose mid is not Size's says the game reads Size's.
    REQUIRE(call("effect_life", R"("lane":"colour","mid_time":0.6)").ok);
    CHECK(call("effect_life", R"("lane":"colour","smoothing":"bezier")").text.find("Size's mid time") !=
          std::string::npos);

    // A wave: yaw is the record's pitch group.
    const commands::CommandResult wave =
        call("effect_wave", R"("field":"yaw","curve":"sine","amplitude":0.5,"frequency":2)");
    REQUIRE(wave.ok);
    CHECK(par().pitch.type == wem::Sc2WaveCurve::Sine);
    CHECK(par().pitch.amplitude.initValue == 0.5f);
    CHECK(par().yaw.type == wem::Sc2WaveCurve::None);
    CHECK(wave.text.find("a cycle every 3.14") != std::string::npos);
    CHECK_FALSE(call("effect_wave", R"("field":"colour","curve":"sine")").ok);

    // The flipbook: a grid cut 1/count, Start, Mid and End from 1; the
    // material maps no flipbook until play.
    const commands::CommandResult grid =
        call("effect_flipbook", R"("columns":4,"rows":2,"start":1,"mid":5,"end":8,"mid_time":0.25)");
    REQUIRE(grid.ok);
    CHECK(par().flipbookColumnFraction == 0.25f);
    CHECK(par().flipbookRowFraction == 0.5f);
    CHECK(par().flipbookStartInitIndex == 0);
    CHECK(par().flipbookStartStopIndex == 4);
    CHECK(par().flipbookEndInitIndex == 7);
    CHECK(par().flipbookEndStopIndex == 7);
    CHECK(grid.text.find("nothing plays") != std::string::npos);
    CHECK_FALSE(edit::Sc2FlipbookOf(session.Document(), 0, session.Profile(), par()).Plays());
    CHECK_FALSE(call("effect_flipbook", R"("end":9)").ok);
    REQUIRE(call("effect_flipbook", R"("play":true)").ok);
    CHECK(edit::Sc2FlipbookOf(session.Document(), 0, session.Profile(), par()).Plays());
    REQUIRE(session.Undo());
    CHECK_FALSE(edit::Sc2FlipbookOf(session.Document(), 0, session.Profile(), par()).Plays());
    CHECK(par().flipbookEndInitIndex == 7);

    // A keyed lane's keys are the track's.
    KeyProperty(session, node, static_cast<u32>(SP::SizeAnimation));
    const commands::CommandResult keyed = call("effect_life", R"("lane":"size","keys":[1,1,1])");
    CHECK_FALSE(keyed.ok);
    CHECK(par().sizeAnimation.initValue.x == 0.5f);
}

TEST_CASE("X7: effect_link sets a family link with its flag and says what keeps it from firing",
          "[effects][commands][x7]") {
    edit::EditSession session = NewSession(wem::ProfileId::Sc2);
    const auto make = [&](const char* name) {
        return edit::CommitCreated(
            session, edit::EffectDraft(*session.Nodes(), edit::CreateTool::Sc2Particle, wem::kInvalidNode), name);
    };
    const u32 a = make("burst");
    const u32 b = make("embers");
    REQUIRE(a != wem::kInvalidNode);
    REQUIRE(b != wem::kInvalidNode);
    const std::string ha = session.Handles().HandleOf(edit::HandleKind::Node, a);
    const std::string hb = session.Handles().HandleOf(edit::HandleKind::Node, b);
    const auto par = [&]() -> const wem::Sc2ParticleEmitterPayload& {
        return std::get<wem::Sc2ParticleEmitterPayload>(session.Nodes()->nodes[a].payload);
    };
    const auto call = [&](const std::string& rest) {
        return Call(session, "effect_link", (R"({"node":")" + ha + "\"," + rest + "}").c_str());
    };

    // A trail link brings its flag; the list warns of nothing.
    REQUIRE(call(R"("link":"trail","child":")" + hb + "\"").ok);
    CHECK(par().trailLink == b);
    CHECK((par().flags & edit::kSc2SpawnTrailing) != 0);
    CHECK(edit::Sc2LinkProblems(*session.Nodes(), a, edit::Sc2Link::Trail) == 0);
    // Without its flag it never fires, and says so.
    const commands::CommandResult bare = call(R"("link":"trail","child":")" + hb + R"(","flag":false)");
    REQUIRE(bare.ok);
    // The flag stays as it was: only a link set with flag writes it.
    CHECK((par().flags & edit::kSc2SpawnTrailing) != 0);
    // A collision child, where nothing collides yet.
    const commands::CommandResult hit = call(R"("link":"collision","child":")" + hb + "\"");
    REQUIRE(hit.ok);
    CHECK(par().collisionSpawn == b);
    CHECK(hit.text.find("collides with no terrain") != std::string::npos);
    CHECK((edit::Sc2LinkProblems(*session.Nodes(), a, edit::Sc2Link::Collision) & edit::kSc2LinkNoCollision) != 0);
    // Not itself.
    CHECK_FALSE(call(R"("link":"trail","child":")" + ha + "\"").ok);
    // Removed, the flag goes with it; one undo brings both back.
    REQUIRE(call(R"("link":"trail")").ok);
    CHECK(par().trailLink == wem::kInvalidNode);
    CHECK((par().flags & edit::kSc2SpawnTrailing) == 0);
    REQUIRE(session.Undo());
    CHECK(par().trailLink == b);
    CHECK((par().flags & edit::kSc2SpawnTrailing) != 0);
    // The flag alone, with no link, is warned.
    {
        edit::NodeProps props = edit::CaptureNodeProps(*session.Nodes(), a);
        auto& p = std::get<wem::Sc2ParticleEmitterPayload>(props.payload);
        p.trailLink = wem::kInvalidNode;
        edit::NodePropsEdit e = edit::SetNodeProps(*session.Nodes(), a, std::move(props));
        REQUIRE(session.Commit(std::move(e)));
    }
    CHECK(edit::Sc2LinkProblems(*session.Nodes(), a, edit::Sc2Link::Trail) == edit::kSc2LinkFlagOnly);
}
