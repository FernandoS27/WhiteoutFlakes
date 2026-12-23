// Numbers that follow the model (edit/index_follower.h): what a Workshop tool
// holds stays on its mesh, its clip or its node through a removal, a
// reordering, a rename, a step with no remap of its own, and the undo of each.

#include "edit/anim_clips.h"
#include "edit/anim_entries.h"
#include "edit/edit_session.h"
#include "edit/index_follower.h"
#include "edit/scene_edits.h"

#include <catch2/catch_test_macros.hpp>

#include <memory>
#include <string>
#include <vector>

namespace {

using namespace whiteout::flakes;
namespace wem = ::whiteout::models::wem;

wem::Document Fixture() {
    wem::Document document;
    wem::Model& model = document.models.emplace_back();
    wem::Node& root = model.nodes.nodes.emplace_back();
    root.kind = wem::NodeKind::Bone;
    root.name = "Root";
    root.parent = wem::kInvalidNode;
    for (const char* name : {"Body", "Shield", "Body", "Sword"})
        model.meshes.emplace_back().name = name;
    for (const char* name : {"Stand", "Walk", "Attack"}) {
        wem::Clip& clip = document.clips.emplace_back();
        clip.name = name;
        clip.model = 0;
        clip.duration = 1.0f;
    }
    return document;
}

edit::EditSession Session() {
    return edit::EditSession(Fixture(), wem::ProfileId::Wc3Reforged);
}

void DeleteMesh(edit::EditSession& session, u32 mesh) {
    session.MeshPicks().SetAll({mesh});
    REQUIRE(session.DeleteSelectedMeshes());
}

} // namespace

TEST_CASE("a held mesh follows a deletion before it, and its undo", "[workshop][follow]") {
    edit::EditSession session = Session();
    std::vector<u32> held{3, 1};
    edit::IndexFollower follower;
    CHECK(edit::FollowList(follower, session, edit::HandleKind::Mesh, held).empty());
    DeleteMesh(session, 0);
    CHECK(edit::FollowList(follower, session, edit::HandleKind::Mesh, held).empty());
    CHECK(held == std::vector<u32>{2, 0});
    REQUIRE(session.Undo());
    edit::FollowList(follower, session, edit::HandleKind::Mesh, held);
    CHECK(held == std::vector<u32>{3, 1});
}

TEST_CASE("a held mesh that is deleted leaves the list by name", "[workshop][follow]") {
    edit::EditSession session = Session();
    // The two of one name are told apart: the second is held.
    std::vector<u32> held{2, 3};
    edit::IndexFollower follower;
    edit::FollowList(follower, session, edit::HandleKind::Mesh, held);
    DeleteMesh(session, 2);
    const std::vector<std::string> gone = edit::FollowList(follower, session, edit::HandleKind::Mesh, held);
    REQUIRE(gone.size() == 1);
    CHECK(gone.front().rfind("Body", 0) == 0);
    CHECK(held == std::vector<u32>{2});
    CHECK(session.Document().models[0].meshes[held[0]].name == "Sword");
}

TEST_CASE("nothing is lost by a deletion undone before the tool looks again", "[workshop][follow]") {
    edit::EditSession session = Session();
    std::vector<u32> held{1};
    edit::IndexFollower follower;
    edit::FollowList(follower, session, edit::HandleKind::Mesh, held);
    DeleteMesh(session, 1);
    REQUIRE(session.Undo());
    CHECK(edit::FollowList(follower, session, edit::HandleKind::Mesh, held).empty());
    CHECK(held == std::vector<u32>{1});
}

TEST_CASE("a held clip follows a reorder, a removal and a rename", "[workshop][follow]") {
    edit::EditSession session = Session();
    std::vector<u32> held{2};
    edit::IndexFollower follower;
    edit::FollowList(follower, session, edit::HandleKind::Clip, held);
    const std::vector<u32> order{2, 0, 1};
    REQUIRE(session.Commit(edit::ReorderClips(session.Document(), 0, order)));
    edit::FollowList(follower, session, edit::HandleKind::Clip, held);
    REQUIRE(held.size() == 1);
    CHECK(session.Document().clips[held[0]].name == "Attack");
    // Renamed, then one before or after it taken out.
    session.Document().clips[held[0]].name = "Attack Slam";
    const u32 other = held[0] == 0 ? 1 : 0;
    REQUIRE(session.Commit(edit::RemoveClip(session.Document(), 0, other)));
    CHECK(edit::FollowList(follower, session, edit::HandleKind::Clip, held).empty());
    REQUIRE(held.size() == 1);
    CHECK(session.Document().clips[held[0]].name == "Attack Slam");
}

TEST_CASE("one picked in the frame the numbering moved is taken as it is", "[workshop][follow]") {
    edit::EditSession session = Session();
    std::vector<u32> held{3};
    edit::IndexFollower follower;
    edit::FollowList(follower, session, edit::HandleKind::Mesh, held);
    DeleteMesh(session, 0);
    held.push_back(0); // The shield, as the model now numbers it.
    edit::FollowList(follower, session, edit::HandleKind::Mesh, held);
    CHECK(held == std::vector<u32>{2, 0});
}

TEST_CASE("a step that lays the meshes out afresh is followed by name", "[workshop][follow]") {
    edit::EditSession session = Session();
    std::vector<u32> held{1, 3};
    edit::IndexFollower follower;
    edit::FollowList(follower, session, edit::HandleKind::Mesh, held);
    edit::SceneImageEdit step;
    step.addsMeshes = true;
    step.before = std::make_shared<const wem::Document>(session.Document());
    wem::Document after = session.Document();
    std::vector<wem::Mesh>& meshes = after.models[0].meshes;
    meshes.erase(meshes.begin());
    meshes.emplace_back().name = "Piece";
    step.after = std::make_shared<const wem::Document>(after);
    session.Document() = after;
    REQUIRE(session.Commit(std::move(step)));
    CHECK(edit::FollowList(follower, session, edit::HandleKind::Mesh, held).empty());
    CHECK(held == std::vector<u32>{0, 2});
    REQUIRE(session.Undo());
    edit::FollowList(follower, session, edit::HandleKind::Mesh, held);
    CHECK(held == std::vector<u32>{1, 3});
}
