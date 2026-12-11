// ============================================================================
// Rig templates (MCP_SERVER_PLAN.md G-M3 item 1): for every template the rig
// detection reads every bone as the template means it; the biped's limbs take
// four IK stages; the T-pose solve finds its four limbs; landmarks move the
// joints they name and nothing they do not; and the build is one Undo.
// Headless: a session over a new document, no device.
// ============================================================================

#include "edit/commands/command_registry.h"
#include "edit/model_create.h"
#include "edit/rig_templates.h"
#include "mcp/command_batch.h"

#include <whiteout/models/wem/reflect_bytes.h>
#include <whiteout/models/wem/rigging/tpose.h>

#include <catch2/catch_test_macros.hpp>

#include <string>

using namespace whiteout;
using namespace whiteout::flakes;
namespace wem = ::whiteout::models::wem;
namespace commands = ::whiteout::flakes::edit::commands;
namespace json = ::whiteout::models::gltf::json;

namespace {

edit::EditSession NewSession() {
    edit::NewModelSpec spec;
    spec.profile = wem::ProfileId::Wc3Classic;
    spec.name = "rig";
    return edit::EditSession(edit::NewModelDocument(spec), spec.profile);
}

commands::CommandResult Call(edit::EditSession& session, const char* command, const std::string& args) {
    const commands::CommandSpec* spec = commands::Registry().Get(command);
    REQUIRE(spec != nullptr);
    json::ParseResult parsed = json::Parse(args);
    REQUIRE(parsed.ok());
    return mcp::RunGrouped(session, *spec, *parsed.value, std::string("MCP: ") + command);
}

u32 NodeNamed(const edit::EditSession& session, const char* name) {
    const edit::HandleTable::Lookup found = session.Handles().Resolve(edit::HandleKind::Node, name);
    INFO(found.error);
    REQUIRE(found.Found());
    return found.index;
}

} // namespace

TEST_CASE("Every template's bones are read as the template means them", "[mcp][rig]") {
    for (const char* kind : {"biped", "quadruped", "bird", "chain"}) {
        edit::EditSession session = NewSession();
        const commands::CommandResult built =
            Call(session, "rig_build", std::string(R"({"template":")") + kind + R"("})");
        INFO(kind << ": " << built.error << built.text);
        REQUIRE(built.ok);
        const json::Value* differ = built.data.find("differ");
        REQUIRE(differ != nullptr);
        CHECK(differ->size() == 0);
        CHECK(built.data.arrayOf("nodes").size() > 3);
    }
}

TEST_CASE("The biped: four IK stages, four limbs to the T-pose, mirrored sides", "[mcp][rig]") {
    edit::EditSession session = NewSession();
    REQUIRE(Call(session, "rig_build", R"({"template":"biped"})").ok);
    const wem::NodeTree& tree = *session.Nodes();
    const Vector3f left = tree.worldBind(NodeNamed(session, "bone_hand_left")).translation;
    const Vector3f right = tree.worldBind(NodeNamed(session, "bone_hand_right")).translation;
    CHECK(left.y > 0.0f);
    CHECK(right.y == -left.y);
    CHECK(right.z == left.z);
    CHECK(session.Nodes()->nodes[NodeNamed(session, "Hand Left Ref")].kind == wem::NodeKind::Attachment);

    const usize stages = session.Document().models[0].poseStages.size();
    REQUIRE(Call(session, "ik_add_from_rig", "{}").ok);
    CHECK(session.Document().models[0].poseStages.size() == stages + 4);

    const wem::TPoseResult tpose = wem::SolveTPose(session.Document(), 0);
    u32 arms = 0;
    u32 legs = 0;
    for (const wem::TPoseLimb& limb : tpose.limbs) {
        arms += limb.limb == wem::RigLimb::Arm ? 1u : 0u;
        legs += limb.limb == wem::RigLimb::Leg ? 1u : 0u;
    }
    CHECK(arms == 2);
    CHECK(legs == 2);

    const commands::CommandResult checked = Call(session, "validate_rig", "{}");
    INFO(checked.text);
    CHECK(checked.data.boolOf("ok"));
}

TEST_CASE("Under StarCraft II the attachment points are the game's, the figure in its unit", "[mcp][rig][sc2]") {
    edit::NewModelSpec spec;
    spec.profile = wem::ProfileId::Sc2;
    spec.name = "rig";
    edit::EditSession session(edit::NewModelDocument(spec), spec.profile);
    REQUIRE(Call(session, "rig_build", R"({"template":"biped"})").ok);
    for (const char* point : {"Ref_Origin", "Ref_Head", "Ref_Hand Left", "Ref_Hand Right", "Ref_Foot Right"}) {
        INFO(point);
        CHECK(session.Nodes()->nodes[NodeNamed(session, point)].kind == wem::NodeKind::Attachment);
    }
    // No mesh: a figure about a unit tall, as an .m3 measures one, not a hundred.
    const f32 head = session.Nodes()->worldBind(NodeNamed(session, "head_bind_jnt")).translation.z;
    CHECK(head > 0.5f);
    CHECK(head < 1.0f);
    const commands::CommandResult checked = Call(session, "validate_rig", "{}");
    INFO(checked.text);
    const json::Value& issues = checked.data.arrayOf("issues");
    for (usize i = 0; i < issues.size(); ++i)
        CHECK(issues.at(i).stringOf("code") != "AttachmentName");
}

TEST_CASE("Landmarks place the joints they name; the rest come from the bounds", "[mcp][rig]") {
    edit::EditSession session = NewSession();
    REQUIRE(Call(session, "mesh_create", R"({"primitive":"box","size":[20,30,50],"at":[0,0,50],"name":"Body"})").ok);
    // A right-side point is taken to the left.
    const commands::CommandResult built =
        Call(session, "rig_build", R"({"template":"biped","landmarks":{"wrist":[3,-41,62],"knee":[2,9,28]}})");
    REQUIRE(built.ok);
    const wem::NodeTree& tree = *session.Nodes();
    const Vector3f wrist = tree.worldBind(NodeNamed(session, "bone_hand_left")).translation;
    CHECK(wrist.x == 3.0f);
    CHECK(wrist.y == 41.0f);
    CHECK(wrist.z == 62.0f);
    // The head was measured: inside the box's height.
    const Vector3f head = tree.worldBind(NodeNamed(session, "head_bind_jnt")).translation;
    CHECK(head.z > 50.0f);
    CHECK(head.z < 100.0f);
    // A typo is said.
    const commands::CommandResult typo = Call(session, "rig_build", R"({"template":"biped","prefix":"b_","landmarks":{"elbo":[0,1,2]}})");
    REQUIRE_FALSE(typo.ok);
    CHECK(typo.error.find("elbo") != std::string::npos);
}

TEST_CASE("A rig build is one Undo, and a second one needs a prefix", "[mcp][rig]") {
    edit::EditSession session = NewSession();
    const std::vector<u8> before = wem::ReflectBytes(session.Document());
    REQUIRE(Call(session, "rig_build", R"({"template":"quadruped"})").ok);
    const commands::CommandResult again = Call(session, "rig_build", R"({"template":"quadruped"})");
    REQUIRE_FALSE(again.ok);
    CHECK(again.error.find("prefix") != std::string::npos);
    REQUIRE(Call(session, "rig_build", R"({"template":"quadruped","prefix":"mount_","attachments":false})").ok);
    REQUIRE(session.Undo());
    REQUIRE(session.Undo());
    CHECK(wem::ReflectBytes(session.Document()) == before);
}
