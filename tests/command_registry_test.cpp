// ============================================================================
// The command registry and the calls an agent makes through it
// (MCP_SERVER_PLAN.md G-M1 item 2): a five-bone chain built and posed one call
// at a time, each taken back whole by one Undo; edit_batch's atomic, dry-run
// and `$ref` behaviour; and handles that outlive the edits that renumber.
// Headless: a session over a new document, no device.
// ============================================================================

#include "edit/commands/command_registry.h"
#include "edit/model_create.h"
#include "edit/node_view.h"
#include "mcp/command_batch.h"
#include "mcp/schema_check.h"

#include <whiteout/models/wem/anim/clip.h>
#include <whiteout/models/wem/document.h>
#include <whiteout/models/wem/reflect_bytes.h>

#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <limits>
#include <set>
#include <string>
#include <variant>

using namespace whiteout;
using namespace whiteout::flakes;
namespace wem = ::whiteout::models::wem;
namespace commands = ::whiteout::flakes::edit::commands;
namespace json = ::whiteout::models::gltf::json;

namespace {

edit::EditSession NewSession() {
    edit::NewModelSpec spec;
    spec.profile = wem::ProfileId::Wc3Classic;
    spec.name = "agent";
    return edit::EditSession(edit::NewModelDocument(spec), spec.profile);
}

json::Value Args(const char* text) {
    json::ParseResult parsed = json::Parse(text);
    REQUIRE(parsed.ok());
    return *parsed.value;
}

commands::CommandResult Call(edit::EditSession& session, const char* command, const char* args) {
    const commands::CommandSpec* spec = commands::Registry().Get(command);
    REQUIRE(spec != nullptr);
    return mcp::RunGrouped(session, *spec, Args(args), std::string("MCP: ") + command);
}

/// The node a handle names now.
u32 NodeOf(const edit::EditSession& session, const char* handle) {
    const edit::HandleTable::Lookup found = session.Handles().Resolve(edit::HandleKind::Node, handle);
    INFO(found.error);
    REQUIRE(found.Found());
    return found.index;
}

std::vector<u8> Bytes(const edit::EditSession& session) {
    return wem::ReflectBytes(session.Document());
}

/// One call, then: one Undo puts the bytes back exactly, and Redo again.
void UndoesWhole(edit::EditSession& session, const char* command, const char* args) {
    INFO(command << " " << args);
    const std::vector<u8> before = Bytes(session);
    const commands::CommandResult r = Call(session, command, args);
    INFO(r.error);
    REQUIRE(r.ok);
    const std::vector<u8> after = Bytes(session);
    CHECK(after != before);
    REQUIRE(session.Undo());
    CHECK(Bytes(session) == before);
    REQUIRE(session.Redo());
    CHECK(Bytes(session) == after);
}

} // namespace

TEST_CASE("Every command's schema keeps to the checker's subset", "[mcp][commands]") {
    const commands::CommandRegistry& registry = commands::Registry();
    CHECK(registry.Errors().empty());
    REQUIRE(registry.All().size() >= 25);
    std::set<std::string> names;
    for (const commands::CommandSpec& spec : registry.All()) {
        INFO(spec.name);
        CHECK(names.insert(spec.name).second);
        CHECK(mcp::CheckSchemaSubset(spec.schema).empty());
        CHECK(spec.run != nullptr);
        CHECK(!spec.summary.empty());
    }
    const auto found = registry.Find("add bone", 3);
    REQUIRE(!found.empty());
    CHECK(found.front()->name == "node_add");
}

TEST_CASE("Node groups by command, each call one Undo", "[mcp][commands]") {
    edit::EditSession session = NewSession();
    UndoesWhole(session, "node_add", R"({"kind":"bone","name":"B0","position":[0,0,0]})");
    UndoesWhole(session, "node_add", R"({"kind":"bone","name":"B1","parent":"B0","position":[0,0,10]})");
    UndoesWhole(session, "group_create", R"({"nodes":["B0","B1"],"name":"Legs"})");
    UndoesWhole(session, "group_rename", R"({"group":"Legs","name":"Leg"})");
    UndoesWhole(session, "group_detach", R"({"nodes":"B1"})");
    UndoesWhole(session, "group_attach", R"({"group":"Leg","nodes":["B1"]})");
    const commands::CommandResult list = Call(session, "group_list", "{}");
    REQUIRE(list.ok);
    CHECK(list.text == "1 group(s).");
    // How it is shown is view state: one Undo, and the document untouched.
    const std::vector<u8> before = Bytes(session);
    REQUIRE(Call(session, "group_display", R"({"group":"Leg","hidden":true})").ok);
    CHECK(session.View().hidden.Count() == 2);
    CHECK(Bytes(session) == before);
    REQUIRE(session.Undo());
    CHECK(session.View().hidden.Empty());
    UndoesWhole(session, "group_ungroup", R"({"group":"Leg"})");
    CHECK_FALSE(Call(session, "group_rename", R"({"group":"Leg","name":"X"})").ok);
}

TEST_CASE("A five-bone chain built and posed by commands, each call one Undo", "[mcp][commands]") {
    edit::EditSession session = NewSession();
    UndoesWhole(session, "node_add", R"({"kind":"bone","name":"B0","position":[0,0,0]})");
    UndoesWhole(session, "node_add", R"({"kind":"bone","name":"B1","parent":"B0","position":[0,0,10]})");
    UndoesWhole(session, "node_add", R"({"kind":"bone","name":"B2","parent":"B1","position":[0,0,20]})");
    UndoesWhole(session, "node_add", R"({"kind":"bone","name":"B3","parent":"B2","position":[0,0,30]})");
    UndoesWhole(session, "node_add", R"({"kind":"bone","name":"B4","parent":"B3","position":[0,0,40]})");
    // A new model starts with a root bone of its own (model_create.cpp).
    const wem::NodeTree& tree = *session.Nodes();
    REQUIRE(tree.size() == 6);
    CHECK(tree.nodes[NodeOf(session, "B4")].parent == NodeOf(session, "B3"));
    CHECK(tree.worldBind(NodeOf(session, "B4")).translation.z == 40.0f);

    UndoesWhole(session, "node_set_local", R"({"node":"B2","translate":[5,0,25],"space":"world"})");
    CHECK(session.Nodes()->worldBind(NodeOf(session, "B2")).translation.x == 5.0f);
    // The child moved with it.
    CHECK(session.Nodes()->worldBind(NodeOf(session, "B4")).translation.x == 5.0f);

    UndoesWhole(session, "clip_add", R"({"name":"Walk","duration_ms":1000})");
    UndoesWhole(session, "key_set", R"({"clip":"Walk","node":"B1","ms":500,"rotate":[0,0,45]})");
    UndoesWhole(session, "key_set", R"({"clip":"Walk","node":"B3","ms":250,"translate":[0,2,0]})");
    UndoesWhole(session, "node_rename", R"({"node":"B4","name":"Tip"})");
    UndoesWhole(session, "transform_nodes", R"({"nodes":["B0"],"translate":[0,0,5]})");
    UndoesWhole(session, "node_mirror", R"({"nodes":"B1","axis":"x"})");
    // Onto the clipboard and back into the same model: the paste, keys and
    // all, is one Undo inside the call's own group.
    REQUIRE(Call(session, "node_clip", R"({"nodes":["B1","B2"]})").ok);
    UndoesWhole(session, "node_paste", R"({})");
    UndoesWhole(session, "bone_display", R"({"nodes":"B1","shape":"box","width":1.5,"fins":["side"]})");
    UndoesWhole(session, "node_add", R"({"kind":"helper","name":"H0","parent":"B2","position":[0,0,22]})");
    UndoesWhole(session, "helper_display",
                R"({"nodes":"H0","shape":"star","width":2,"facing":"x","points":6,"color":[1,0.5,0]})");
    const wem::NodeDisplay& helper = session.Nodes()->nodes[NodeOf(session, "H0")].display;
    CHECK(helper.helper.shape == wem::HelperShape::Star);
    CHECK(helper.helper.width == 2.0f);
    CHECK(helper.helper.facing == 0);
    CHECK(helper.helper.points == 6);
    CHECK(helper.color != 0);
    UndoesWhole(session, "node_remove", R"({"nodes":["B3"]})");
}

TEST_CASE("A Warcraft III node's turn is its bind frame, each call one Undo", "[mcp][commands][bind]") {
    // EDIT_MODE_BIND_ORIENTATION_PLAN.md BO4: `rotate` on a pivot rig turns
    // bind frames, the subtree with it or, children stay, the node alone.
    edit::NewModelSpec spec;
    spec.profile = wem::ProfileId::Wc3Reforged;
    spec.name = "turned";
    edit::EditSession session(edit::NewModelDocument(spec), spec.profile);
    UndoesWhole(session, "node_add", R"({"kind":"bone","name":"B0","position":[0,0,0]})");
    UndoesWhole(session, "node_add", R"({"kind":"bone","name":"B1","parent":"B0","position":[0,0,10]})");
    UndoesWhole(session, "node_add", R"({"kind":"bone","name":"B2","parent":"B1","position":[0,0,20]})");
    const wem::NodeTree& tree = *session.Nodes();
    const auto turnOf = [&](const char* name) { return wem::FromMatrix(tree.bindFrame(NodeOf(session, name))).rotation; };

    UndoesWhole(session, "node_set_local", R"({"node":"B1","rotate":[0,90,0]})");
    // The child turned about B1 with it: it stood 10 above, and stands 10 along X now.
    const Vector3f tip = tree.nodes[NodeOf(session, "B2")].pivot;
    CHECK(std::fabs(std::fabs(tip.x) - 10.0f) < 1e-3f);
    CHECK(std::fabs(tip.z - 10.0f) < 1e-3f);
    CHECK(tree.nodes[NodeOf(session, "B1")].local.rotation == Quaternion(0, 0, 0, 1));

    const Vector3f before = tree.nodes[NodeOf(session, "B2")].pivot;
    const Quaternion childTurn = turnOf("B2");
    UndoesWhole(session, "node_set_local", R"({"node":"B1","rotate":[30,0,0],"children":"stay"})");
    // Orient: the child is where it stood, turned as it was.
    CHECK((tree.nodes[NodeOf(session, "B2")].pivot - before).length() < 1e-4f);
    CHECK(std::fabs(std::fabs(turnOf("B2").w) - std::fabs(childTurn.w)) < 1e-5f);

    UndoesWhole(session, "transform_nodes", R"({"nodes":["B2"],"rotate":[0,0,15],"pivot":"each"})");
    UndoesWhole(session, "node_add", R"({"kind":"bone","name":"B3","parent":"B2","position":[5,0,5],"rotate":[0,0,90]})");
    const Quaternion made = turnOf("B3");
    CHECK(std::fabs(std::fabs(made.w) - std::sqrt(0.5f)) < 1e-4f);

    // Classic alone keeps no bone orientation: a leaf's turn is refused.
    edit::EditSession classic = NewSession();
    UndoesWhole(classic, "node_add", R"({"kind":"bone","name":"C0","position":[0,0,0]})");
    const commands::CommandResult refused = Call(classic, "node_set_local", R"({"node":"C0","rotate":[0,0,45]})");
    CHECK_FALSE(refused.ok);
}

TEST_CASE("A job command runs long only from its own tool", "[mcp][commands]") {
    edit::EditSession session = NewSession();
    const commands::CommandSpec* skin = commands::Registry().Get("skin_auto");
    REQUIRE(skin != nullptr);
    CHECK(skin->hints.job);
    // heat is skin_auto's default mode, and a solve; envelope is quick.
    for (const char* args : {R"({})", R"({"mode":"heat"})", R"({"mode":"geodesic"})"}) {
        INFO(args);
        CHECK(commands::RunsAsJob(*skin, Args(args)));
        const commands::CommandResult refused = mcp::Invoke(session, *skin, Args(args));
        CHECK_FALSE(refused.ok);
        CHECK(refused.error.find("runs as a job; call the skin_auto tool") != std::string::npos);
    }
    CHECK_FALSE(commands::RunsAsJob(*skin, Args(R"({"mode":"envelope"})")));
    CHECK_FALSE(commands::RunsAsJob(*commands::Registry().Get("node_add"), Args("{}")));
    // edit_batch reaches it through the same Invoke.
    const mcp::BatchOutcome batch =
        mcp::RunBatch(session, Args(R"([{"command":"skin_auto","args":{"mode":"heat"}}])"), true, false, "MCP: b");
    CHECK(batch.error.find("runs as a job") != std::string::npos);
}

TEST_CASE("Every command has an area; a router's preset sits under the call", "[mcp][commands]") {
    for (const commands::CommandSpec& spec : commands::Registry().All()) {
        INFO(spec.name);
        CHECK(!spec.area.empty());
    }
    CHECK(commands::Registry().Get("pose_key")->area == "pose");
    CHECK(commands::Registry().Get("node_add")->area == "node");
    CHECK(commands::Registry().Get("effect_set")->area == "effect");
    const json::Value merged = mcp::MergeUnder(Args(R"({"record":{"kind":"physics"},"symmetric":false})"),
                                               Args(R"({"record":{"id":3,"kind":"node"},"fields":{"mass":2}})"));
    CHECK(json::Write(merged) ==
          R"({"record":{"id":3,"kind":"node"},"fields":{"mass":2},"symmetric":false})");
    CHECK(json::Write(mcp::MergeUnder(Args(R"({"record":{"kind":"physics"}})"), Args(R"({"record":{"id":3}})"))) ==
          R"({"record":{"id":3,"kind":"physics"}})");
    // An unknown tool's refusal names the ones there are.
    json::Value commandArgs;
    std::string label;
    std::string error;
    CHECK(mcp::CommandOf("no_such_tool", Args("{}"), commandArgs, label, error) == nullptr);
    CHECK(error.find("node_edit") != std::string::npos);
    CHECK(error.find("pose_key") != std::string::npos);
}

TEST_CASE("A refused command leaves nothing and says why", "[mcp][commands]") {
    edit::EditSession session = NewSession();
    const std::vector<u8> before = Bytes(session);
    const commands::CommandResult missing = Call(session, "node_add", R"({"kind":"bone","parent":"Nobody"})");
    CHECK_FALSE(missing.ok);
    CHECK(missing.error.find("Nobody") != std::string::npos);
    const commands::CommandResult range = Call(session, "clip_add", R"({"name":"Walk","duration_ms":0})");
    CHECK_FALSE(range.ok);
    CHECK(range.error.find("duration_ms") != std::string::npos);
    CHECK(Bytes(session) == before);
    CHECK(session.JournalSize() == 0);
}

TEST_CASE("A number no float holds is refused before the command runs", "[mcp][commands]") {
    edit::EditSession session = NewSession();
    const u64 before = session.Revision();
    const commands::CommandSpec* spec = commands::Registry().Get("node_add");
    REQUIRE(spec != nullptr);
    json::Value infinite = json::Value::object();
    infinite.set("kind", json::Value::string("bone"));
    json::Value place = json::Value::array();
    place.push(json::Value::number(0.0));
    place.push(json::Value::number(std::numeric_limits<f64>::infinity()));
    place.push(json::Value::number(0.0));
    infinite.set("position", place);
    for (const f64 bad : {std::nan(""), -std::numeric_limits<f64>::infinity(), 1e39}) {
        json::Value args = json::Value::object();
        args.set("amount", json::Value::number(bad));
        commands::CommandContext context{session};
        const commands::CommandResult r = spec->run(context, args);
        CHECK_FALSE(r.ok);
        CHECK(r.error == "amount must be a finite number");
    }
    commands::CommandContext context{session};
    const commands::CommandResult r = spec->run(context, infinite);
    CHECK_FALSE(r.ok);
    CHECK(r.error == "position[1] must be a finite number");
    CHECK(session.Revision() == before);
}

TEST_CASE("edit_batch: atomic, dry run and references", "[mcp][batch]") {
    edit::EditSession session = NewSession();
    const std::vector<u8> before = Bytes(session);

    const mcp::BatchOutcome failed = mcp::RunBatch(session, Args(R"([
        {"tool":"node_edit","args":{"op":"add","kind":"bone","name":"Hip"}},
        {"tool":"node_edit","args":{"op":"add","kind":"bone","name":"Spine","parent":"Nowhere"}}])"),
                                                   /*atomic=*/true, /*dryRun=*/false, "MCP: edit_batch");
    CHECK_FALSE(failed.applied);
    CHECK(failed.error.find("op 1") != std::string::npos);
    CHECK(Bytes(session) == before);
    CHECK(session.JournalSize() == 0);

    const mcp::BatchOutcome dry = mcp::RunBatch(session, Args(R"([
        {"tool":"node_edit","args":{"op":"add","kind":"bone","name":"Hip"}},
        {"command":"node_add","args":{"kind":"helper","name":"Root"}}])"),
                                                true, /*dryRun=*/true, "MCP: edit_batch");
    CHECK_FALSE(dry.applied);
    CHECK(dry.ran == 2);
    CHECK(dry.after.numberOf("nodes") == dry.before.numberOf("nodes") + 2);
    CHECK(Bytes(session) == before);
    CHECK(session.JournalSize() == 0);

    const mcp::BatchOutcome refs = mcp::RunBatch(session, Args(R"([
        {"id":"hip","tool":"node_edit","args":{"op":"add","kind":"bone","name":"Hip","position":[0,0,40]}},
        {"id":"spine","tool":"node_edit","args":{"op":"add","kind":"bone","name":"Spine","parent":"$hip.handle",
          "position":[0,0,60]}},
        {"tool":"select","args":{"target":"nodes","where":{"handles":["$spine.handle"]}}}])"),
                                                 true, false, "MCP: edit_batch");
    INFO(refs.error);
    REQUIRE(refs.applied);
    const wem::NodeTree& tree = *session.Nodes();
    REQUIRE(tree.size() == 3);
    CHECK(tree.nodes[NodeOf(session, "Spine")].parent == NodeOf(session, "Hip"));
    CHECK(session.Selection().Primary() == NodeOf(session, "Spine"));
    // The whole batch is one Undo, selection and all.
    REQUIRE(session.Undo());
    CHECK(session.Nodes()->size() == 1);
    CHECK(session.Selection().Empty());
    CHECK(Bytes(session) == before);
}

TEST_CASE("Handles outlive removals and renames", "[mcp][handles]") {
    edit::EditSession session = NewSession();
    REQUIRE(Call(session, "node_add", R"({"kind":"bone","name":"Bone"})").ok);
    REQUIRE(Call(session, "node_add", R"({"kind":"bone","name":"Bone"})").ok);
    REQUIRE(Call(session, "node_add", R"({"kind":"bone","name":"Bone","position":[0,0,30]})").ok);
    // Index 0 is the new model's own root bone.
    const edit::HandleTable& handles = session.Handles();
    REQUIRE(handles.Of(edit::HandleKind::Node).size() == 4);
    CHECK(handles.HandleOf(edit::HandleKind::Node, 1) == "Bone");
    const std::string third = handles.HandleOf(edit::HandleKind::Node, 3);
    CHECK(third != "Bone");

    // The first one goes: the third keeps its handle at its new index.
    REQUIRE(Call(session, "node_remove", R"({"nodes":"Bone"})").ok);
    const edit::HandleTable::Lookup moved = session.Handles().Resolve(edit::HandleKind::Node, third);
    REQUIRE(moved.Found());
    CHECK(moved.index == 2);
    CHECK(session.Nodes()->worldBind(moved.index).translation.z == 30.0f);
    const edit::HandleTable::Lookup gone = session.Handles().Resolve(edit::HandleKind::Node, "Bone");
    CHECK_FALSE(gone.Found());
    CHECK(gone.error.find("removed by") != std::string::npos);

    // A rename answers to the new name, and the old one still finds it.
    const std::string second = session.Handles().HandleOf(edit::HandleKind::Node, 1);
    const std::string renameArgs = R"({"node":")" + second + R"(","name":"Arm"})";
    REQUIRE(Call(session, "node_rename", renameArgs.c_str()).ok);
    CHECK(session.Handles().HandleOf(edit::HandleKind::Node, 1) == "Arm");
    CHECK(session.Handles().Resolve(edit::HandleKind::Node, second).index == 1);

    // An undone removal gives the node its handle back.
    REQUIRE(session.Undo()); // the rename
    REQUIRE(session.Undo()); // the removal
    CHECK(session.Handles().Resolve(edit::HandleKind::Node, "Bone").index == 1);
    CHECK(session.Handles().Resolve(edit::HandleKind::Node, third).index == 3);

    const edit::HandleTable::Lookup unknown = session.Handles().Resolve(edit::HandleKind::Node, "Bonee");
    CHECK_FALSE(unknown.Found());
    CHECK(unknown.error.find("Nearest: Bone") != std::string::npos);
}

TEST_CASE("select takes a where clause and is one journal entry", "[mcp][select]") {
    edit::EditSession session = NewSession();
    REQUIRE(Call(session, "node_add", R"({"kind":"bone","name":"L_Arm"})").ok);
    REQUIRE(Call(session, "node_add", R"({"kind":"bone","name":"R_Arm"})").ok);
    REQUIRE(Call(session, "node_add", R"({"kind":"helper","name":"L_Hand_Ref"})").ok);
    session.RecordSelection(false, false);
    const usize journal = session.JournalSize();
    const commands::CommandResult r =
        Call(session, "select", R"({"where":{"all":[{"name":"l_*"},{"kind":"bone"}]}})");
    INFO(r.error);
    REQUIRE(r.ok);
    CHECK(session.Selection().Items() == std::vector<u32>{NodeOf(session, "L_Arm")});
    CHECK(session.JournalSize() == journal + 1);
    REQUIRE(Call(session, "select", R"({"mode":"add","where":{"not":{"kind":"bone"}}})").ok);
    CHECK(session.Selection().Count() == 2); // and L_Hand_Ref, the only helper
    REQUIRE(session.Undo());
    CHECK(session.Selection().Count() == 1);
    const commands::CommandResult bad = Call(session, "select", R"({"where":{"colour":"red"}})");
    CHECK_FALSE(bad.ok);
    CHECK(bad.error.find("colour") != std::string::npos);
}

TEST_CASE("node_camera makes a camera by its eye and its target, as one undo step", "[commands][viewport]") {
    // VIEWPORT_MENU_REDESIGN.md §9.1: Create Camera From View was a verb inside
    // the viewport menu. It is a command now, and the host passes it the view.
    edit::EditSession session = NewSession();
    const commands::CommandSpec* spec = commands::Registry().Get("node_camera");
    REQUIRE(spec != nullptr);
    CHECK(spec->area == "node");
    CHECK_FALSE(spec->hints.readOnly);

    const usize before = session.Nodes()->size();
    UndoesWhole(session, "node_camera",
                R"({"name":"Shot","eye":[100,20,50],"target":[0,0,40],"fov_deg":60,"near":8,"far":4000})");
    // UndoesWhole leaves it redone: one node more, and it is the camera asked for.
    const wem::NodeTree& tree = *session.Nodes();
    REQUIRE(tree.size() == before + 1);
    const wem::Node& node = tree.nodes[NodeOf(session, "Shot")];
    REQUIRE(node.kind == wem::NodeKind::Camera);
    CHECK(node.parent == wem::kInvalidNode);
    CHECK(node.local.translation.x == 100.0f);
    CHECK(node.local.translation.z == 50.0f);
    const wem::CameraPayload& camera = std::get<wem::CameraPayload>(node.payload);
    CHECK(camera.target.z == 40.0f);
    CHECK(std::abs(camera.fov - 60.0f * 3.14159265f / 180.0f) < 1e-4f);
    CHECK(camera.nearClip == 8.0f);
    CHECK(camera.farClip == 4000.0f);

    // A lens left out keeps what Create gives a camera; it does not become zero.
    const commands::CommandResult plain = Call(session, "node_camera", R"({"eye":[10,0,0],"target":[0,0,0]})");
    REQUIRE(plain.ok);
    const wem::CameraPayload& kept = std::get<wem::CameraPayload>(session.Nodes()->nodes.back().payload);
    CHECK(kept.fov > 0.0f);
    CHECK(kept.farClip > kept.nearClip);

    // A camera that looks at where it stands is refused, and so is one with no target.
    CHECK_FALSE(Call(session, "node_camera", R"({"eye":[1,2,3],"target":[1,2,3]})").ok);
    CHECK_FALSE(Call(session, "node_camera", R"({"eye":[1,2,3]})").ok);
    CHECK_FALSE(Call(session, "node_camera", R"({"eye":[0,0,0],"target":[1,0,0],"near":10,"far":5})").ok);
}

TEST_CASE("clip_fit_curves and clip_bake_curves, each one undo step, and the way back", "[commands][curves]") {
    // SC2_CURVE_LIFT_DESIGN.md §11, the commands and the way back, under a
    // Warcraft III profile (§5.10): a swing keyed as lines every 40 ms.
    edit::EditSession session = NewSession();
    REQUIRE(Call(session, "node_add", R"({"kind":"bone","name":"B0","position":[0,0,0]})").ok);
    REQUIRE(Call(session, "node_add", R"({"kind":"bone","name":"B1","parent":"B0","position":[0,0,50]})").ok);
    REQUIRE(Call(session, "clip_add", R"({"name":"Walk","duration_ms":2000})").ok);
    for (int ms = 0; ms <= 2000; ms += 40) {
        const double degrees = 40.0 * std::sin(6.2831853 * ms / 2000.0);
        const std::string args = R"({"clip":"Walk","node":"B0","ms":)" + std::to_string(ms) +
                                 R"(,"rotate":[0,)" + std::to_string(degrees) + R"(,0]})";
        REQUIRE(Call(session, "key_set", args.c_str()).ok);
    }
    const auto count = [&](bool curves) {
        usize n = 0;
        for (const wem::Clip& clip : session.Document().clips) {
            for (const wem::SubTrackContainer& container : clip.containers) {
                for (const wem::SubTrack& track : container.subTracks) {
                    const bool curve = track.interp == wem::Interpolation::Hermite ||
                                       track.interp == wem::Interpolation::Bezier;
                    n += curves ? (curve ? 1 : 0) : track.times.size();
                }
            }
        }
        return n;
    };
    REQUIRE(count(true) == 0);
    const usize linear = count(false);

    const std::vector<u8> lines = Bytes(session);
    const commands::CommandResult dry = Call(session, "clip_fit_curves", R"({"dry_run":true})");
    INFO(dry.error << dry.text);
    REQUIRE(dry.ok);
    CHECK(Bytes(session) == lines);

    UndoesWhole(session, "clip_fit_curves", "{}");
    CHECK(count(true) > 0);
    CHECK(count(false) < linear);
    UndoesWhole(session, "clip_bake_curves", "{}");
    CHECK(count(true) == 0);
    CHECK(count(false) <= linear + linear / 10 + 1);
}
