// ============================================================================
// The other workspaces as commands (MCP_NEXT_PLAN.md 5.1, 5.4-5.8): pose
// stages; profiles, masks and the LOD export; the T-pose and the saved pose;
// the layer stack, shaders, copies and textures; node copies; the skin's
// parts, paste, soften, mirror, test poses and Classic; and the scene: rescale,
// portrait, extents, mesh merge and removal, the lattice, UV projection and
// sets, retopology, and a model merged in and placed. Each call one undo step,
// each refusal in words. Headless.
// ============================================================================

#include "edit/commands/command_registry.h"
#include "edit/commands/scene_jobs.h"
#include "edit/model_create.h"
#include "edit/workshop_donor.h"
#include "mcp/command_batch.h"

#include "physics_humanoid.h"

#include <whiteout/models/wem/reflect_bytes.h>

#include <catch2/catch_test_macros.hpp>

#include <string>

using namespace whiteout;
using namespace whiteout::flakes;
namespace wem = ::whiteout::models::wem;
namespace commands = ::whiteout::flakes::edit::commands;
namespace json = ::whiteout::models::gltf::json;

namespace {

commands::CommandResult Call(edit::EditSession& session, const char* command, const std::string& args,
                             bool curated = false) {
    const commands::CommandSpec* spec = commands::Registry().Get(command);
    REQUIRE(spec != nullptr);
    json::ParseResult parsed = json::Parse(args);
    INFO(args);
    REQUIRE(parsed.ok());
    return mcp::RunGrouped(session, *spec, *parsed.value, std::string("MCP: ") + command, nullptr, curated);
}

commands::CommandResult Ok(edit::EditSession& session, const char* command, const std::string& args,
                           bool curated = false) {
    commands::CommandResult r = Call(session, command, args, curated);
    INFO(command << " " << args << ": " << r.error);
    REQUIRE(r.ok);
    return r;
}

/// One call, then: one Undo puts the bytes back exactly, and Redo again.
commands::CommandResult UndoesWhole(edit::EditSession& session, const char* command, const std::string& args,
                                    bool curated = false) {
    INFO(command << " " << args);
    const std::vector<u8> before = wem::ReflectBytes(session.Document());
    const commands::CommandResult r = Ok(session, command, args, curated);
    INFO(r.text);
    const std::vector<u8> after = wem::ReflectBytes(session.Document());
    CHECK(after != before);
    REQUIRE(session.Undo());
    CHECK(wem::ReflectBytes(session.Document()) == before);
    REQUIRE(session.Redo());
    CHECK(wem::ReflectBytes(session.Document()) == after);
    return r;
}

/// A call that may find nothing to do; what it changed, one Undo puts back.
void AtMostOneStep(edit::EditSession& session, const char* command, const std::string& args) {
    INFO(command << " " << args);
    const std::vector<u8> before = wem::ReflectBytes(session.Document());
    const commands::CommandResult r = Call(session, command, args);
    INFO(r.error << r.text);
    if (wem::ReflectBytes(session.Document()) == before)
        return;
    CHECK(r.ok);
    REQUIRE(session.Undo());
    CHECK(wem::ReflectBytes(session.Document()) == before);
    REQUIRE(session.Redo());
}

edit::EditSession Humanoid() {
    return edit::EditSession(physics_fixture::Humanoid(), wem::ProfileId::Wc3Reforged);
}

edit::EditSession Classic() {
    edit::NewModelSpec spec;
    spec.profile = wem::ProfileId::Wc3Classic;
    return edit::EditSession(edit::NewModelDocument(spec), spec.profile);
}

std::string Mesh(const edit::EditSession& session) {
    return session.Handles().HandleOf(edit::HandleKind::Mesh, 0);
}

} // namespace

TEST_CASE("Pose stages added, sourced, offset, from the rig and removed, each one step", "[mcp][workspaces]") {
    edit::EditSession session = Humanoid();
    const commands::CommandResult added =
        UndoesWhole(session, "stage_add", R"({"kind":"look_at","driven":["head"],"sources":["hand_L"]})");
    const std::string stage = added.data.stringOf("name");
    REQUIRE(!stage.empty());
    CHECK(added.data.arrayOf("sources").size() == 1);
    UndoesWhole(session, "stage_source_add", R"({"stage":")" + stage + R"(","node":"hand_R"})");
    UndoesWhole(session, "stage_source_remove", R"({"stage":")" + stage + R"(","node":"hand_R"})");
    CHECK_FALSE(Call(session, "stage_source_add", R"({"stage":")" + stage + R"("})").ok);
    const std::string position =
        Ok(session, "stage_add", R"({"kind":"position","driven":["hand_L"],"sources":["head"]})").data.stringOf("name");
    Ok(session, "record_set", R"({"record":{"kind":"stage","stage":")" + position + R"("},"fields":{"keepOffset":true}})");
    AtMostOneStep(session, "stage_capture_offset", R"({"stage":")" + position + R"("})");
    UndoesWhole(session, "stage_ik_from_rig", "{}");
    UndoesWhole(session, "stage_remove", R"({"stage":")" + stage + R"("})");
    CHECK_FALSE(Call(session, "stage_remove", R"({"stage":"no such stage"})").ok);
}

TEST_CASE("Profiles added, activated, masked, made main and removed, each one step", "[mcp][workspaces]") {
    edit::EditSession session = Classic();
    Ok(session, "mesh_create", R"({"primitive":"box"})");
    UndoesWhole(session, "profile_add", R"({"profile":"wc3_reforged"})");
    CHECK_FALSE(Call(session, "profile_add", R"({"profile":"wc3_reforged"})").ok);
    // Made active, a profile is the file's main one too.
    UndoesWhole(session, "profile_activate", R"({"profile":"wc3_reforged"})");
    CHECK(session.Profile() == wem::ProfileId::Wc3Reforged);
    CHECK(session.Document().defaultProfile == wem::ProfileId::Wc3Reforged);
    CHECK_FALSE(Call(session, "profile_activate", R"({"profile":"wc3_reforged"})").ok);
    UndoesWhole(session, "profile_activate", R"({"profile":"wc3_classic"})");
    CHECK(session.Profile() == wem::ProfileId::Wc3Classic);
    Ok(session, "profile_activate", R"({"profile":"wc3_reforged"})");
    UndoesWhole(session, "profile_lod_export", R"({"fields":{"generate":true,"ratio2":0.5}})");
    CHECK_FALSE(Call(session, "profile_lod_export", R"({"fields":{"ratio1":2}})").ok);
    UndoesWhole(session, "profile_masks",
                R"({"profile":"wc3_classic","meshes":[")" + Mesh(session) + R"("],"on":false})");
    // The edited profile is not removed under the user.
    CHECK_FALSE(Call(session, "profile_remove", R"({"profile":"wc3_reforged"})").ok);
    UndoesWhole(session, "profile_remove", R"({"profile":"wc3_classic"})");
    CHECK_FALSE(session.Document().carries(wem::ProfileId::Wc3Classic));
}

TEST_CASE("The T-pose solved, its limbs mirrored and straightened, joints turned, locked and zeroed",
          "[mcp][workspaces]") {
    edit::EditSession session = Humanoid();
    CHECK_FALSE(Call(session, "repose_lock", R"({"nodes":["head"]})").ok);
    UndoesWhole(session, "repose_turn", R"({"node":"head","rotate":[0,0,20]})");
    UndoesWhole(session, "repose_reset", R"({"nodes":["head"]})");
    AtMostOneStep(session, "repose_lock", R"({"nodes":["head"]})");
    UndoesWhole(session, "tpose_solve", R"({"canon":"t","spine_and_head":true})");
    AtMostOneStep(session, "tpose_straighten", R"({"nodes":["forearm_L"]})");
    AtMostOneStep(session, "tpose_mirror", R"({"nodes":["upperarm_L"]})");
    AtMostOneStep(session, "repose_zero", R"({"nodes":["upperarm_L","forearm_L"]})");
    CHECK_FALSE(Call(session, "tpose_mirror", R"({"nodes":["sword"]})").ok);
}

TEST_CASE("The layer stack, shaders, copies and textures, each one step", "[mcp][workspaces]") {
    edit::EditSession session = Classic();
    const std::string mesh = Ok(session, "mesh_create", R"({"primitive":"box"})").data.stringOf("mesh");
    const std::string texture = Ok(session, "texture_add", R"({"path":"Textures\\Crate.blp"})").data.stringOf("handle");
    const std::string material =
        Ok(session, "material_add", R"({"texture":")" + texture + R"("})").data.stringOf("handle");
    Ok(session, "material_assign", R"({"material":")" + material + R"(","meshes":")" + mesh + R"("})");
    const std::string m = R"({"material":")" + material + R"(")";
    UndoesWhole(session, "material_layer_add", m + "}");
    UndoesWhole(session, "material_layer_duplicate", m + R"(,"layer":1})");
    Ok(session, "material_layer", m + R"(,"layer":2,"alpha":0.5})");
    UndoesWhole(session, "material_layer_move", m + R"(,"layer":2,"direction":"up"})");
    UndoesWhole(session, "material_layer_remove", m + R"(,"layer":2})");
    CHECK_FALSE(Call(session, "material_shader", m + R"(,"shader":"hd"})").ok);
    UndoesWhole(session, "material_texture_animation", m + R"(,"layer":0})");
    CHECK_FALSE(Call(session, "material_texture_animation", m + R"(,"layer":0})").ok);
    const commands::CommandResult copied = UndoesWhole(session, "material_copy", m + "}");
    CHECK(copied.data.stringOf("handle") != material);
    CHECK_FALSE(Call(session, "material_add_to_profile", m + R"(,"profile":"wc3_classic"})").ok);
    const std::string copy =
        UndoesWhole(session, "texture_copy", R"({"texture":")" + texture + R"("})").data.stringOf("handle");
    CHECK_FALSE(Call(session, "texture_remove", R"({"textures":")" + texture + R"("})").ok);
    UndoesWhole(session, "texture_remove", R"({"textures":")" + copy + R"("})");

    // Reforged, where an HD layer reads six slots: on one layer, in a file
    // older than v1100.
    Ok(session, "material_layer_remove", m + R"(,"layer":1})");
    UndoesWhole(session, "profile_add", R"({"profile":"wc3_reforged"})");
    Ok(session, "profile_activate", R"({"profile":"wc3_reforged"})");
    UndoesWhole(session, "material_shader", m + R"(,"shader":"hd"})");
    // An HD layer starts on the stock textures but its diffuse, the colour map.
    CHECK_FALSE(Call(session, "material_stock_slot", m + R"(,"slot":"normal"})").ok);
    UndoesWhole(session, "material_stock_slot", m + R"(,"slot":"diffuse"})");
    // The colour map lands where the layer reads it.
    const commands::CommandResult set =
        Ok(session, "material_layer", m + R"(,"texture":")" + texture + R"("})");
    CHECK(set.data.arrayOf("layers").at(0).stringOf("texture") == texture);
}

TEST_CASE("Nodes copied where they stand, one step", "[mcp][workspaces]") {
    edit::EditSession session = Humanoid();
    const commands::CommandResult copied = UndoesWhole(session, "node_copy", R"({"nodes":["head","sword"]})");
    CHECK(copied.data.arrayOf("made").size() == 2);
    CHECK_FALSE(Call(session, "node_copy", R"({"nodes":["nobody"]})").ok);
}

TEST_CASE("The skin's parts, paste, soften, mirror, test poses, envelope and Classic", "[mcp][workspaces]") {
    edit::EditSession session = Humanoid();
    const std::string mesh = Mesh(session);
    const std::string head = R"("mesh":")" + mesh + R"(","where":{"position":{"axis":"z","above":90}})";
    const commands::CommandResult part = UndoesWhole(session, "skin_new_part", R"({"parent":"head",)" + head + "}");
    CHECK(!part.data.stringOf("bone").empty());
    UndoesWhole(session, "skin_paste",
                R"({"from":{"mesh":")" + mesh + R"(","where":{"position":{"axis":"z","above":95}}},"mesh":")" + mesh +
                    R"(","where":{"position":{"axis":"z","below":8}}})");
    AtMostOneStep(session, "skin_soften",
                  R"({"bone":"thigh_L","partner":"shin_L","mesh":")" + mesh +
                      R"(","where":{"position":{"axis":"z","below":36}}})");
    AtMostOneStep(session, "skin_mirror_from", "{}");
    UndoesWhole(session, "skin_mirror_override", R"({"bone":"hand_L","other":"foot_R"})");
    UndoesWhole(session, "skin_mirror_override", R"({"bone":"hand_L"})");
    UndoesWhole(session, "skin_test_pose", R"({"action":"save","name":"Reach"})");
    UndoesWhole(session, "skin_test_pose", R"({"action":"rename","pose":"Reach","name":"Grab"})");
    UndoesWhole(session, "skin_test_pose", R"({"action":"delete","pose":"Grab"})");
    CHECK_FALSE(Call(session, "skin_clear_envelope", R"({"bone":"head"})").ok);
    CHECK_FALSE(Call(session, "skin_classic", R"({"mesh":")" + mesh + R"("})").ok);
    Ok(session, "profile_add", R"({"profile":"wc3_classic"})");
    AtMostOneStep(session, "skin_classic", R"({"mesh":")" + mesh + R"("})");
}

TEST_CASE("The scene: rescale, portrait, extents, merged and removed meshes, the lattice", "[mcp][workspaces]") {
    edit::EditSession session = Humanoid();
    UndoesWhole(session, "scene_rescale", R"({"factor":2})");
    CHECK_FALSE(Call(session, "scene_rescale", R"({"factor":1})").ok);
    UndoesWhole(session, "scene_portrait", "{}");
    AtMostOneStep(session, "model_extents", "{}");

    edit::EditSession boxes = Classic();
    const std::string a = Ok(boxes, "mesh_create", R"({"primitive":"box"})").data.stringOf("mesh");
    const std::string b = Ok(boxes, "mesh_create", R"({"primitive":"box","at":[30,0,0]})").data.stringOf("mesh");
    Ok(boxes, "mesh_create", R"({"primitive":"box","at":[-30,0,0]})");
    UndoesWhole(boxes, "mesh_lattice",
                R"({"mesh":")" + a + R"(","moves":[{"point":[3,3,3],"by":[0,0,10]},{"point":[0,0,3],"by":[-5,0,0]}]})");
    CHECK_FALSE(Call(boxes, "mesh_lattice", R"({"mesh":")" + a + R"(","moves":[{"point":[9,0,0],"by":[1,0,0]}]})").ok);
    UndoesWhole(boxes, "mesh_merge", R"({"meshes":[")" + a + R"(",")" + b + R"("]})");
    // The merge took b in: the third box is the second mesh now.
    UndoesWhole(boxes, "mesh_remove", R"({"meshes":[")" + boxes.Handles().HandleOf(edit::HandleKind::Mesh, 1) + R"("]})");
}

TEST_CASE("UVs projected, sets added and removed, each one step", "[mcp][workspaces]") {
    edit::EditSession session = Classic();
    const std::string mesh = Ok(session, "mesh_create", R"({"primitive":"box"})").data.stringOf("mesh");
    UndoesWhole(session, "uv_project",
                R"({"mesh":")" + mesh + R"(","shape":"box","size":"world","world":64,"flip_u":true})");
    UndoesWhole(session, "uv_set_add", "{}");
    UndoesWhole(session, "uv_set_remove", R"({"set":1})");
    CHECK_FALSE(Call(session, "uv_set_remove", R"({"set":0})").ok);
}

TEST_CASE("Retopology runs only from its tool, and lands as one step", "[mcp][workspaces]") {
    edit::EditSession session = Classic();
    const std::string mesh =
        Ok(session, "mesh_create", R"({"primitive":"sphere","sides":24,"segments":12})").data.stringOf("mesh");
    const commands::CommandResult refused = Call(session, "mesh_retopo", R"({"mesh":")" + mesh + R"("})");
    CHECK_FALSE(refused.ok);
    CHECK(refused.error.find("runs as a job") != std::string::npos);
    const commands::CommandResult made =
        UndoesWhole(session, "mesh_retopo", R"({"mesh":")" + mesh + R"(","quads":120})", /*curated=*/true);
    CHECK(made.data.numberOf("quads") > 0);
}

TEST_CASE("A model merged in as a group, dry run first, then placed", "[mcp][workspaces]") {
    edit::EditSession session = Humanoid();
    const edit::DonorModel donor = edit::DonorFromDocument(physics_fixture::Humanoid(), "Donor", false);
    REQUIRE(donor.ok());
    json::ParseResult dry = json::Parse(R"({"intent":"parts_only","dry_run":true,"plan":{"group":"Twin"}})");
    REQUIRE(dry.ok());
    const std::vector<u8> before = wem::ReflectBytes(session.Document());
    const commands::CommandResult plan = commands::MergeDonor(session, donor, *dry.value);
    INFO(plan.error);
    REQUIRE(plan.ok);
    CHECK(wem::ReflectBytes(session.Document()) == before);
    CHECK(plan.data.find("plan") != nullptr);
    CHECK(plan.data.arrayOf("donor_nodes").size() > 10);
    json::ParseResult run = json::Parse(R"({"intent":"parts_only","plan":{"group":"Twin"},"nodes":{"sword":{"action":"skip"}}})");
    REQUIRE(run.ok());
    session.BeginGroup("MCP: scene_merge");
    const commands::CommandResult merged = commands::MergeDonor(session, donor, *run.value);
    session.EndGroup();
    INFO(merged.error);
    REQUIRE(merged.ok);
    const std::vector<u8> after = wem::ReflectBytes(session.Document());
    CHECK(after != before);
    REQUIRE(session.Undo());
    CHECK(wem::ReflectBytes(session.Document()) == before);
    REQUIRE(session.Redo());
    const std::string group = merged.data.stringOf("group");
    REQUIRE(!group.empty());
    UndoesWhole(session, "scene_place", R"({"group":")" + group + R"(","translate":[40,0,0],"rotate":[0,0,90]})");
    CHECK_FALSE(Call(session, "scene_place", R"({"group":"nobody","translate":[1,0,0]})").ok);
}
