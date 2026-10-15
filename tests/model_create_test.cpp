// ============================================================================
// File ▸ New — a model made from nothing (EDIT_MODE_DESIGN.md §1.3).
//
// The claim New rests on is not that it produces a `wem::Document`; it is that
// the document it produces is one the EDITOR OPENS. Every other document in
// this viewer arrives as a file and is measured against §1.1's predicate on the
// way in; a model authored here has to satisfy the same predicate, in the same
// function, or New would make tabs that open read-only and say why.
//
// So the gates are: the profiles offered are the editable ones and nothing
// else, each one's document passes `EditRefusalFor`, validates, and converts —
// including `Generic`, whose picture is a derive (`StageDrawnSet`) and whose
// converter refuses it by name.
//
// Device-free: a document is built, asked about, and converted in memory.
// ============================================================================

#include "edit/edit_scope.h"
#include "edit/model_create.h"
#include "edit/profile_edits.h"

#include <whiteout/models/mdx/structures.h>
#include <whiteout/models/wem/converters.h>
#include <whiteout/models/wem/validate.h>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <span>
#include <string>
#include <vector>

using namespace whiteout;
using namespace whiteout::flakes;
namespace wem = ::whiteout::models::wem;

namespace {

/// The three the prompt offers, as a vector so a case can walk them.
std::vector<wem::ProfileId> Offered() {
    const std::span<const wem::ProfileId> offered = edit::NewModelProfiles();
    return std::vector<wem::ProfileId>(offered.begin(), offered.end());
}

} // namespace

TEST_CASE("New offers exactly the profiles the editor edits") {
    const std::vector<wem::ProfileId> offered = Offered();
    // Nothing offered that the editor would then refuse: a New that made a
    // read-only tab would be a prompt whose every answer is wrong.
    for (const wem::ProfileId profile : offered)
        CHECK(edit::EditableProfile(profile));
    // And nothing editable left off it: the two lists are one list, so widening
    // §1.2's scope widens this prompt without anybody remembering to. StarCraft
    // II and Heroes are edited from a file until a new model can take their
    // rig (EDIT_MODE_SC2_PROFILE_PLAN.md S9).
    for (u32 i = 0; i < static_cast<u32>(wem::ProfileId::Count); ++i) {
        const auto profile = static_cast<wem::ProfileId>(i);
        const bool listed =
            std::find(offered.begin(), offered.end(), profile) != offered.end();
        CHECK(listed == (edit::EditableProfile(profile) && !wem::IsStarCraft(profile)));
    }
}

TEST_CASE("A new model is a model the editor opens") {
    for (const wem::ProfileId profile : Offered()) {
        INFO(wem::Profile(profile).displayName);
        edit::NewModelSpec spec;
        spec.profile = profile;
        const wem::Document document = edit::NewModelDocument(spec);

        // §1.1's three conditions, asked by the one function the Edit button,
        // its tooltip and the entry all ask. This is the whole point.
        CHECK(edit::EditRefusalFor(document, profile) == edit::EditRefusal::None);

        // And the same profile the entry would pick, from what the tab shows:
        // a new tab is drawn as `DrawnProfile`, which for Generic is Reforged.
        CHECK(edit::EntryProfile(document, edit::DrawnProfile(profile),
                                 profile == wem::ProfileId::Wc3Reforged) == profile);

        const wem::Diagnostics diagnostics = wem::Validate(document, wem::ValidateLevel::Profile);
        for (const wem::Diagnostic& d : diagnostics.all())
            INFO(wem::ToString(d.severity) << ": " << d.message);
        CHECK_FALSE(diagnostics.hasErrors());
    }
}

TEST_CASE("A new model holds one model, one bone and one animation") {
    edit::NewModelSpec spec;
    spec.profile = wem::ProfileId::Wc3Classic;
    const wem::Document document = edit::NewModelDocument(spec);

    // The profile it was asked for, declared and default, so a saved `.wem`
    // reopens as what was authored.
    REQUIRE(document.profiles.size() == 1);
    CHECK(document.profiles.front() == wem::ProfileId::Wc3Classic);
    CHECK(document.defaultProfile == wem::ProfileId::Wc3Classic);
    CHECK(document.carries(wem::ProfileId::Wc3Classic));
    CHECK(document.space == wem::CoordSpace::Blizzard);

    REQUIRE(document.models.size() == 1);
    const wem::Model& model = document.models.front();

    // Nothing to draw and nothing bound: a mesh, a slot and a texture are what
    // the workspaces make, and no material at all is a state (§6.1).
    CHECK(model.meshes.empty());
    CHECK(model.materialSlots.empty());
    CHECK(document.textures.empty());

    // The set is PRESENT and empty. A declared profile carrying no set is the
    // hole the coverage rule reports.
    REQUIRE(model.profileSets.size() == 1);
    const wem::ProfileMaterialSet& set = model.profileSets.front();
    CHECK(set.profile == wem::ProfileId::Wc3Classic);
    CHECK(set.looks.size() == 1);
    CHECK(set.materials.empty());
    CHECK(set.slotBindings.empty());

    // The rig the editor's gate names, and the bind-pose schema an HD Warcraft
    // III import produces: the row it is bound at, and the bind frame row
    // (`BPOS`), which a turn writes (EDIT_MODE_BIND_ORIENTATION_PLAN.md BO4).
    CHECK(model.nodes.rig == wem::RigConvention::PivotRelative);
    REQUIRE(model.nodes.poseSchema.size() == 2);
    CHECK(model.nodes.bindFrameEntry() == 1);
    CHECK(model.nodes.authoritativePose == 0);

    // One bone, at the root, at the origin — and the first mesh the Mesh
    // workspace makes binds every vertex to it.
    REQUIRE(model.nodes.nodes.size() == 1);
    const wem::Node& bone = model.nodes.nodes.front();
    CHECK(bone.kind == wem::NodeKind::Bone);
    CHECK(bone.parent == wem::kInvalidNode);
    CHECK(bone.pivot.x == 0.0f);
    CHECK(bone.pivot.y == 0.0f);
    CHECK(bone.pivot.z == 0.0f);
    CHECK(bone.poses.size() == model.nodes.poseSchema.size());
    CHECK_FALSE(bone.name.empty());

    // One animation, in the shape `AddClip` gives one: an idle, looping, one
    // container, no keys.
    REQUIRE(document.clips.size() == 1);
    const wem::Clip& clip = document.clips.front();
    CHECK(clip.name == "Stand");
    CHECK(clip.model == 0u);
    CHECK(clip.looping);
    CHECK(clip.duration > 0.0f);
    REQUIRE(clip.containers.size() == 1);
    CHECK(clip.containers.front().subTracks.empty());
}

TEST_CASE("A new model is named once, and everything answers to that name") {
    edit::NewModelSpec named;
    named.name = "footman";
    const wem::Document document = edit::NewModelDocument(named);
    CHECK(document.name == "footman");
    REQUIRE(document.models.size() == 1);
    CHECK(document.models.front().name == "footman");

    // Blank takes the default rather than leaving a document with no name at
    // all: the tab, the `.mdx` model header and the `.wem` all read it.
    const wem::Document unnamed = edit::NewModelDocument(edit::NewModelSpec{});
    CHECK(unnamed.name == std::string(edit::kDefaultName));
    CHECK(unnamed.models.front().name == std::string(edit::kDefaultName));
}

TEST_CASE("A new model converts as the file it is drawn as") {
    for (const wem::ProfileId profile : Offered()) {
        INFO(wem::Profile(profile).displayName);
        edit::NewModelSpec spec;
        spec.profile = profile;

        // What the rebuild does: a scratch COPY, staged so `Generic` is drawn
        // as its own set derived to Reforged, then converted. The buffer is
        // never touched by either (§1.1).
        wem::Document staged = edit::NewModelDocument(spec);
        REQUIRE(edit::StageDrawnSet(staged, profile));

        const wem::MdxConverter converter;
        wem::Result<mdx::Model> written = converter.toMdx(staged, edit::DrawnProfile(profile));
        REQUIRE(written.ok());
        // The bone is what makes this a model and not a header: a geoset made
        // later names it, and a file with no bone has no palette to write.
        CHECK(written->bones.size() == 1);
        CHECK(written->pivotPoints.size() == 1);
        // Nothing drawn yet, and one sequence, because a Warcraft III model
        // with none is not one the game can use.
        CHECK(written->geosets.empty());
        CHECK(written->materials.empty());
        REQUIRE(written->sequences.size() == 1);
        CHECK(written->sequences.front().name == "Stand");
    }
}
