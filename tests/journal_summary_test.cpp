// ============================================================================
// Reading the journal (MCP_NEXT_PLAN.md 7.1, 7.2, 7.7): an entry by index,
// what each kind of step touched, and the user's steps counted apart from an
// agent's group. Headless, over the physics warrior and a new model.
// ============================================================================

#include "edit/commands/command_registry.h"
#include "edit/edit_step.h"
#include "edit/model_create.h"
#include "mcp/command_batch.h"

#include "edit/edit_journal.h"
#include "physics_warrior.h"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <string>

using namespace whiteout;
using namespace whiteout::flakes;
namespace wem = ::whiteout::models::wem;
namespace commands = ::whiteout::flakes::edit::commands;
namespace json = ::whiteout::models::gltf::json;

namespace {

/// @p command run as the agent: in a group, as every tool call is.
void Agent(edit::EditSession& session, const char* command, const std::string& args) {
    json::ParseResult parsed = json::Parse(args);
    REQUIRE(parsed.ok());
    const commands::CommandResult r =
        mcp::RunGrouped(session, *commands::Registry().Get(command), *parsed.value, std::string("MCP: ") + command);
    INFO(command << ": " << r.error);
    REQUIRE(r.ok);
}

/// @p command run as the user: no group, as a panel commits.
void User(edit::EditSession& session, const char* command, const std::string& args) {
    json::ParseResult parsed = json::Parse(args);
    REQUIRE(parsed.ok());
    const commands::CommandResult r = mcp::Invoke(session, *commands::Registry().Get(command), *parsed.value);
    INFO(command << ": " << r.error);
    REQUIRE(r.ok);
}

edit::StepTouch Last(const edit::EditSession& session) {
    const edit::JournalEntry* entry = session.Journal().At(session.JournalCursor() - 1);
    REQUIRE(entry != nullptr);
    const edit::EditStep* step = std::get_if<edit::EditStep>(entry);
    REQUIRE(step != nullptr);
    return edit::Summarize(*step, session.Document(), session.ModelIndex());
}

bool Has(const std::vector<u32>& list, u32 value) {
    return std::find(list.begin(), list.end(), value) != list.end();
}

} // namespace

TEST_CASE("An entry by index, and the user's steps counted apart from a group", "[mcp][journal]") {
    edit::EditSession session(physics_fixture::MakeWarrior().document, wem::ProfileId::Wc3Reforged);
    CHECK(session.Journal().At(0) == nullptr);
    Agent(session, "key_set", R"({"clip":"Walk","node":"head","ms":250,"rotate":[0,0,10]})");
    CHECK(session.UserPushes() == 0);
    REQUIRE(session.Journal().At(0) != nullptr);
    CHECK(session.Journal().At(session.JournalSize()) == nullptr);
    User(session, "key_set", R"({"clip":"Walk","node":"head","ms":500,"rotate":[0,0,20]})");
    CHECK(session.UserPushes() == 1);
    session.SetSelectionAsStep([&] { session.Selection().Set(physics_fixture::kHead); });
    CHECK(session.UserPushes() == 2);
    CHECK(session.UserSelections() == 1);
    REQUIRE(session.Undo());
    // An undo pushes nothing: the counters are of steps made.
    CHECK(session.UserPushes() == 2);
}

TEST_CASE("Each kind of step says what it touched", "[mcp][journal]") {
    edit::EditSession session(physics_fixture::MakeWarrior().document, wem::ProfileId::Wc3Reforged);
    Agent(session, "key_set", R"({"clip":"Walk","node":"head","ms":250,"rotate":[0,0,10]})");
    const edit::StepTouch keys = Last(session);
    CHECK(std::string(keys.kind) == "keys");
    CHECK(keys.clips.size() == 1);
    CHECK(Has(keys.nodes, physics_fixture::kHead));
    CHECK(keys.keysAfter > keys.keysBefore);

    Agent(session, "node_rename", R"({"node":"head","name":"Head"})");
    const edit::StepTouch renamed = Last(session);
    CHECK(std::string(renamed.kind) == "node properties");
    CHECK(Has(renamed.nodes, physics_fixture::kHead));

    Agent(session, "node_set_local", R"({"node":"chest","translate":[0,0,66]})");
    CHECK(Has(Last(session).nodes, physics_fixture::kChest));

    Agent(session, "physics_body_add", R"({"bones":["sword"],"join":false})");
    CHECK(std::string(Last(session).kind) == "physics");

    Agent(session, "scene_rescale", R"({"factor":2})");
    CHECK(Last(session).whole);

    edit::NewModelSpec spec;
    edit::EditSession blank(edit::NewModelDocument(spec), spec.profile);
    Agent(blank, "mesh_create", R"({"primitive":"box"})");
    Agent(blank, "mesh_subdivide", R"({"levels":1})");
    const edit::StepTouch geometry = Last(blank);
    CHECK(std::string(geometry.kind) == "geometry");
    CHECK(Has(geometry.meshes, 0));
    Agent(blank, "uv_set_add", "{}");
    CHECK(Has(Last(blank).meshes, 0));
}
