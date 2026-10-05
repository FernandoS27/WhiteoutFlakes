// ============================================================================
// A scoped restore (MCP_NEXT_PLAN.md 7.4, 7.5): one clip put back as it was at
// a checkpoint while the user's edit to another survives, as one step; a node
// put back; and what a node removed in between does to it. Headless, over the
// physics warrior.
// ============================================================================

#include "edit/checkpoint_restore.h"
#include "edit/commands/command_registry.h"
#include "mcp/command_batch.h"

#include "physics_warrior.h"

#include <whiteout/models/wem/reflect_bytes.h>

#include <catch2/catch_test_macros.hpp>

#include <string>

using namespace whiteout;
using namespace whiteout::flakes;
namespace wem = ::whiteout::models::wem;
namespace commands = ::whiteout::flakes::edit::commands;
namespace json = ::whiteout::models::gltf::json;

namespace {

commands::CommandResult Run(edit::EditSession& session, const char* command, const std::string& args, bool grouped) {
    json::ParseResult parsed = json::Parse(args);
    REQUIRE(parsed.ok());
    const commands::CommandSpec& spec = *commands::Registry().Get(command);
    const commands::CommandResult r = grouped ? mcp::RunGrouped(session, spec, *parsed.value, std::string("MCP: ") + command)
                                              : mcp::Invoke(session, spec, *parsed.value);
    INFO(command << ": " << r.error);
    REQUIRE(r.ok);
    return r;
}

u32 ClipNamed(const edit::EditSession& session, const char* name) {
    for (u32 c = 0; c < session.Document().clips.size(); ++c)
        if (session.Document().clips[c].name == name)
            return c;
    FAIL("no clip " << name);
    return 0;
}

edit::RestoreReport Restore(edit::EditSession& session, const edit::CheckpointData& data,
                            std::vector<std::string> clips, std::vector<std::string> nodes) {
    session.BeginGroup("MCP: history restore cp1");
    edit::RestoreReport report = edit::RestoreCheckpoint(session, data, clips, nodes);
    if (report.error.empty())
        session.EndGroup();
    else
        session.AbortGroup();
    return report;
}

} // namespace

TEST_CASE("A clip put back while the user's edit to another survives, as one step", "[mcp][journal]") {
    edit::EditSession session(physics_fixture::MakeWarrior().document, wem::ProfileId::Wc3Reforged);
    const edit::CheckpointData at = edit::TakeCheckpoint(session, false);
    const u32 walk = ClipNamed(session, "Walk");
    const u32 stand = ClipNamed(session, "Stand");
    const std::vector<u8> walkThen = wem::ReflectBytes(session.Document().clips[walk]);
    Run(session, "key_set", R"({"clip":"Walk","node":"head","ms":250,"rotate":[0,0,30]})", true);
    Run(session, "key_set", R"({"clip":"Stand","node":"head","ms":500,"rotate":[0,0,15]})", false);
    const std::vector<u8> standByUser = wem::ReflectBytes(session.Document().clips[stand]);
    const usize cursor = session.JournalCursor();

    const edit::RestoreReport report = Restore(session, at, {"Walk"}, {});
    INFO(report.error);
    REQUIRE(report.error.empty());
    CHECK(report.clips == 1);
    CHECK(wem::ReflectBytes(session.Document().clips[walk]) == walkThen);
    CHECK(wem::ReflectBytes(session.Document().clips[stand]) == standByUser);
    CHECK(session.UndoLabel() == "MCP: history restore cp1");
    // One undo takes back the restore alone.
    REQUIRE(session.Undo());
    CHECK(session.JournalCursor() == cursor);
    CHECK(wem::ReflectBytes(session.Document().clips[walk]) != walkThen);
    CHECK(wem::ReflectBytes(session.Document().clips[stand]) == standByUser);
}

TEST_CASE("A node put back; a node removed in between refuses what needs it", "[mcp][journal]") {
    edit::EditSession session(physics_fixture::MakeWarrior().document, wem::ProfileId::Wc3Reforged);
    const std::string event =
        Run(session, "node_add", R"({"kind":"event","name":"SNDxFOOT"})", true).data.stringOf("handle");
    Run(session, "event_add", R"({"clip":"Walk","node":")" + event + R"(","ms":250})", true);
    const edit::CheckpointData at = edit::TakeCheckpoint(session, false);
    const wem::Transform chestThen = session.Document().models[0].nodes.nodes[physics_fixture::kChest].local;

    Run(session, "node_set_local", R"({"node":"chest","translate":[0,4,70]})", true);
    REQUIRE(Restore(session, at, {}, {"chest"}).error.empty());
    CHECK(wem::SameReflected(session.Document().models[0].nodes.nodes[physics_fixture::kChest].local, chestThen));

    // The event's node goes: Walk cannot be put back, and nothing is.
    Run(session, "event_remove", R"({"clip":"Walk","node":")" + event + R"("})", true);
    Run(session, "node_remove", R"({"nodes":[")" + event + R"("]})", true);
    const std::vector<u8> before = wem::ReflectBytes(session.Document());
    const edit::RestoreReport refused = Restore(session, at, {"Walk"}, {});
    CHECK(refused.error.find("which is gone") != std::string::npos);
    CHECK(wem::ReflectBytes(session.Document()) == before);
    CHECK(Restore(session, at, {}, {event}).error.find("node '" + event + "'") != std::string::npos);
}
