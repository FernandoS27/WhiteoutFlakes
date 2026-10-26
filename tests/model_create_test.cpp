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
// converter refuses it by name, and StarCraft II and Heroes, whose `.m3` keeps
// the game editor's rules (EDIT_MODE_SC2_PROFILE_PLAN.md S9). And what is then
// made in it — a box, wearing no material, on a model that may have no bone or
// animation left — is drawn, and written as each game needs a file to be.
//
// Device-free: a document is built, asked about, and converted in memory.
// ============================================================================

#include "edit/edit_scope.h"
#include "edit/model_create.h"
#include "edit/profile_edits.h"
#include "io/wem/wem_export.h"

#include <whiteout/models/m3/engine_compat.h>
#include <whiteout/models/m3/structures.h>
#include <whiteout/models/mdx/structures.h>
#include <whiteout/models/wem/converters.h>
#include <whiteout/models/wem/game_minimum.h>
#include <whiteout/models/wem/geometry/primitives.h>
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

/// The profiles the prompt offers, as a vector so a case can walk them.
std::vector<wem::ProfileId> Offered() {
    const std::span<const wem::ProfileId> offered = edit::NewModelProfiles();
    return std::vector<wem::ProfileId>(offered.begin(), offered.end());
}

/// The box the Mesh workspace's Create makes: wearing no material until one is
/// chosen, and bound whole to @p bone, or to nothing when it is invalid.
wem::Mesh NewBox(u32 bone) {
    wem::Mesh box = wem::geom::MakeBox({});
    REQUIRE_FALSE(box.sections.empty());
    for (wem::MeshSection& section : box.sections)
        section.materialSlot = wem::kInvalidIndex;
    if (bone != wem::kInvalidNode) {
        const wem::geom::Influence whole{bone, 1.0f};
        for (u32 v = 0; v < box.vertexCount(); ++v)
            box.skin.appendVertex(std::span<const wem::geom::Influence>(&whole, 1));
    }
    return box;
}

/// A new model of @p profile with that box and nothing else: no bone, no
/// animation, no material — an `.obj` read in, or New with both deleted.
wem::Document BareBox(wem::ProfileId profile) {
    edit::NewModelSpec spec;
    spec.profile = profile;
    wem::Document document = edit::NewModelDocument(spec);
    document.clips.clear();
    wem::Model& model = document.models.front();
    model.nodes.nodes.clear();
    model.meshes.push_back(NewBox(wem::kInvalidNode));
    return document;
}

} // namespace

TEST_CASE("New offers exactly the profiles the editor edits") {
    const std::vector<wem::ProfileId> offered = Offered();
    // Nothing offered that the editor would then refuse: a New that made a
    // read-only tab would be a prompt whose every answer is wrong.
    for (const wem::ProfileId profile : offered)
        CHECK(edit::EditableProfile(profile));
    // And nothing editable left off it: the two lists are one list, so widening
    // §1.2's scope widens this prompt without anybody remembering to. Only a
    // build with no `.m3` to draw StarCraft II and Heroes with leaves them off.
    for (u32 i = 0; i < static_cast<u32>(wem::ProfileId::Count); ++i) {
        const auto profile = static_cast<wem::ProfileId>(i);
        const bool listed =
            std::find(offered.begin(), offered.end(), profile) != offered.end();
#if WDX_ENABLE_M3
        CHECK(listed == edit::EditableProfile(profile));
#else
        CHECK(listed == (edit::EditableProfile(profile) && !wem::IsStarCraft(profile)));
#endif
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
        if (wem::IsStarCraft(profile))
            continue;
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

TEST_CASE("A box that wears no material is drawn, in every game") {
    for (const wem::ProfileId profile : Offered()) {
        INFO(wem::Profile(profile).displayName);
        edit::NewModelSpec spec;
        spec.profile = profile;
        wem::Document document = edit::NewModelDocument(spec);
        document.models.front().meshes.push_back(NewBox(0));

        // What the view draws a tab through, no export around it: the
        // converter's own blank is the only thing the box can draw with.
        if (wem::IsStarCraft(profile)) {
#if WDX_ENABLE_M3
            const wem::M3Converter converter;
            wem::Result<m3::Model> drawn = converter.toM3(document, profile);
            REQUIRE(drawn.ok());
            REQUIRE(drawn->divisions.size() == 1);
            REQUIRE(drawn->divisions.front().batches.size() == 1);
            const u32 entry = drawn->divisions.front().batches.front().materialIndex;
            REQUIRE(entry < drawn->materialMaps.size());
            REQUIRE(drawn->materialMaps[entry].materialType == m3::MaterialType::Standard);
            REQUIRE(drawn->materialMaps[entry].materialIndex < drawn->standardMaterials.size());
            // A white colour layer, which both engines draw as its colour.
            const m3::StandardMaterial& blank = drawn->standardMaterials[drawn->materialMaps[entry].materialIndex];
            REQUIRE(blank.diffuseLayer.has_value());
            CHECK((static_cast<u32>(blank.diffuseLayer->flags) & static_cast<u32>(m3::TextureLayerFlag::Color)) != 0);
            CHECK(blank.diffuseLayer->color.initValue.r == 255);
            CHECK((static_cast<u32>(blank.flags) & static_cast<u32>(m3::MaterialFlag::GeometryVisible)) != 0);
#endif
        } else {
            REQUIRE(edit::StageDrawnSet(document, profile));
            const wem::MdxConverter converter;
            wem::Result<mdx::Model> drawn = converter.toMdx(document, edit::DrawnProfile(profile));
            REQUIRE(drawn.ok());
            REQUIRE(drawn->geosets.size() == 1);
            REQUIRE(drawn->geosets.front().materialId < drawn->materials.size());
            CHECK(drawn->materials[drawn->geosets.front().materialId].layers.size() == 1);
        }
    }
}

TEST_CASE("An export gives a model with no bone and no animation both, in every game") {
    for (const wem::ProfileId profile : Offered()) {
        INFO(wem::Profile(profile).displayName);
        const wem::Document document = BareBox(profile);
        CHECK(wem::NeedsGameMinimum(document, profile));

        if (wem::IsStarCraft(profile)) {
#if WDX_ENABLE_M3
            io::M3ExportOptions options;
            options.profile = profile;
            const io::M3ExportResult exported = io::ConvertWemToM3(document, options);
            INFO(exported.error);
            REQUIRE(exported.model.has_value());
            const m3::Model& written = *exported.model;
            CHECK(written.bones.size() == 1);
            REQUIRE(written.sequences.size() == 1);
            CHECK(written.sequences.front().name.starts_with("Stand"));
            REQUIRE(written.divisions.size() == 1);
            REQUIRE(written.divisions.front().regions.size() == 1);
            CHECK(written.divisions.front().regions.front().boneLookupCount == 1);
            // Every vertex wholly on that bone. Weights that sum to nothing put
            // a vertex at the origin in the game.
            REQUIRE(exported.map.regionSkin.size() == 1);
            for (const std::vector<wem::WrittenInfluence>& influences : exported.map.regionSkin.front().influences) {
                REQUIRE(influences.size() == 1);
                CHECK(influences.front().byte == 255);
            }
            REQUIRE(written.divisions.front().batches.size() == 1);
            CHECK(written.divisions.front().batches.front().materialIndex < written.materialMaps.size());
            const auto engine = profile == wem::ProfileId::Heroes ? m3::Engine::HeroesOfTheStorm : m3::Engine::StarCraft2;
            for (const m3::EditorRuleFailure& failure : m3::CheckEditorRules(written, engine)) {
                CAPTURE(failure.rule, failure.message);
                CHECK(false);
            }
#endif
        } else {
            io::MdxExportOptions options;
            options.profile = edit::DrawnProfile(profile);
            const io::MdxExportResult exported = io::ConvertWemToMdx(document, options);
            INFO(exported.error);
            REQUIRE(exported.model.has_value());
            const mdx::Model& written = *exported.model;
            CHECK(written.bones.size() == 1);
            REQUIRE(written.sequences.size() == 1);
            CHECK(written.sequences.front().name == "Stand");
            REQUIRE(written.geosets.size() == 1);
            const mdx::Geoset& geoset = written.geosets.front();
            CHECK(geoset.materialId < written.materials.size());
            // Every vertex names the bone: by a matrix group in a classic file,
            // by `SKIN` in Reforged's.
            if (options.profile == wem::ProfileId::Wc3Classic) {
                CHECK(geoset.vertexGroups.size() == geoset.vertexPositions.size());
                CHECK(geoset.matrixGroups == std::vector<u32>{1});
                CHECK(geoset.matrixIndices == std::vector<u32>{0});
            } else {
                REQUIRE(geoset.skinData.size() == 8 * geoset.vertexPositions.size());
                for (std::size_t v = 0; v < geoset.vertexPositions.size(); ++v)
                    CHECK(geoset.skinData[v * 8 + 4] + geoset.skinData[v * 8 + 5] + geoset.skinData[v * 8 + 6] +
                              geoset.skinData[v * 8 + 7] ==
                          255);
            }
        }
    }
}

TEST_CASE("An export leaves a model that has a bone and an animation as it is") {
    edit::NewModelSpec spec;
    spec.profile = wem::ProfileId::Wc3Classic;
    wem::Document document = edit::NewModelDocument(spec);
    document.models.front().meshes.push_back(NewBox(0));
    CHECK_FALSE(wem::NeedsGameMinimum(document, wem::ProfileId::Wc3Classic));

    // A vertex left out of a skinned mesh takes its first bound vertex's bone,
    // as `toMdx` binds one, and no root is made beside the bone it has.
    wem::Mesh& box = document.models.front().meshes.front();
    const wem::geom::Influence none{};
    box.skin.assignVertex(3, std::span<const wem::geom::Influence>(&none, 0));
    REQUIRE(wem::NeedsGameMinimum(document, wem::ProfileId::Wc3Classic));
    wem::Diagnostics said;
    const wem::GameMinimumReport report = wem::AddGameMinimum(document, wem::ProfileId::Wc3Classic, said);
    CHECK(report.boneAdded == wem::kInvalidNode);
    CHECK(report.verticesBound == 1);
    CHECK_FALSE(report.clipAdded);
    CHECK(document.models.front().nodes.size() == 1);
    REQUIRE(box.skin.forVertex(3).size() == 1);
    CHECK(box.skin.forVertex(3).front().bone == 0u);
}

TEST_CASE("The library's own export gives a bare model a bone and an animation") {
    const wem::Document classic = BareBox(wem::ProfileId::Wc3Classic);
    const wem::Result<std::vector<u8>> mdxBytes = wem::MdxConverter{}.exportToBytes(classic, wem::ProfileId::Wc3Classic);
    REQUIRE(mdxBytes.ok());
    const auto said = [](const wem::Diagnostics& diagnostics, const std::string& what) {
        const auto& all = diagnostics.all();
        return std::any_of(all.begin(), all.end(),
                           [&](const wem::Diagnostic& d) { return d.message.find(what) != std::string::npos; });
    };
    CHECK(said(mdxBytes.diagnostics, "'Stand' added"));
    CHECK(said(mdxBytes.diagnostics, "root bone"));
#if WDX_ENABLE_M3
    const wem::Document starcraft = BareBox(wem::ProfileId::Sc2);
    const wem::Result<std::vector<u8>> m3Bytes = wem::M3Converter{}.exportToBytes(starcraft, wem::ProfileId::Sc2);
    REQUIRE(m3Bytes.ok());
    CHECK(said(m3Bytes.diagnostics, "'Stand' added"));
    CHECK(said(m3Bytes.diagnostics, "root bone"));
#endif
}

#if WDX_ENABLE_M3
TEST_CASE("A new StarCraft model stands on the rig an .m3 import gives") {
    for (const wem::ProfileId profile : {wem::ProfileId::Sc2, wem::ProfileId::Heroes}) {
        INFO(wem::Profile(profile).displayName);
        edit::NewModelSpec spec;
        spec.profile = profile;
        const wem::Document document = edit::NewModelDocument(spec);
        REQUIRE(document.models.size() == 1);
        const wem::Model& model = document.models.front();

        // IREF's row and nothing else: an inverse model-space matrix per bone,
        // which is what the export writes and the rig the entry demands.
        CHECK(model.nodes.rig == wem::RigConvention::ExplicitBind);
        REQUIRE(model.nodes.poseSchema.size() == 1);
        CHECK(model.nodes.poseSchema.front().space == wem::PoseSpace::Model);
        CHECK(model.nodes.poseSchema.front().inverse);
        CHECK(model.nodes.poseSchema.front().storage == wem::PoseStorage::Matrix);
        CHECK(model.nodes.bindFrameEntry() == wem::kInvalidIndex);

        // The root bone at the origin, bound there: its inverse bind is the
        // identity, so the first mesh made skins to it where it stands.
        REQUIRE(model.nodes.nodes.size() == 1);
        const wem::Node& bone = model.nodes.nodes.front();
        CHECK(bone.kind == wem::NodeKind::Bone);
        REQUIRE(bone.poseMatrices.size() == 1);
        const Matrix44f inverse = model.nodes.inverseBindMatrix(0);
        const Matrix44f identity = Matrix44f::identity();
        for (u32 r = 0; r < 4; ++r)
            for (u32 c = 0; c < 4; ++c)
                CHECK(inverse.data[r][c] == identity.data[r][c]);

        REQUIRE(document.clips.size() == 1);
        CHECK(document.clips.front().name == "Stand");
    }
}

TEST_CASE("A new StarCraft model exports an .m3 the game's editor loads") {
    for (const wem::ProfileId profile : {wem::ProfileId::Sc2, wem::ProfileId::Heroes}) {
        INFO(wem::Profile(profile).displayName);
        edit::NewModelSpec spec;
        spec.profile = profile;
        const wem::Document document = edit::NewModelDocument(spec);

        const wem::M3Converter converter;
        wem::Result<m3::Model> written = converter.toM3(document, profile);
        for (const wem::Diagnostic& d : written.diagnostics.all())
            INFO(wem::ToString(d.severity) << ": " << d.message);
        REQUIRE(written.ok());
        CHECK(written->bones.size() == 1);
        CHECK(written->materialMaps.empty());
        REQUIRE(written->sequences.size() == 1);
        CHECK(written->sequences.front().name.starts_with("Stand"));

        // S9's gate: the rules a model breaks to load as nothing.
        const auto engine = profile == wem::ProfileId::Heroes ? m3::Engine::HeroesOfTheStorm : m3::Engine::StarCraft2;
        for (const m3::EditorRuleFailure& failure : m3::CheckEditorRules(*written, engine)) {
            CAPTURE(failure.rule, failure.message);
            CHECK(false);
        }
    }
}
#endif
