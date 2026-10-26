// Workshop ▸ Soft Body on a document (EDIT_MODE_SOFTBODY_DESIGN.md §18, G-S4):
// Make, Remake, a fold, a softness stroke and Remove, each one journal entry
// that undoes and redoes to the byte.
#include "edit/anim_sample.h"
#include "edit/edit_session.h"
#include "edit/extent_edits.h"
#include "edit/index_selection.h"
#include "edit/material_edits.h"
#include "edit/mesh_edits.h"
#include "edit/physics_edits.h"
#include "edit/physics_forces.h"
#include "edit/physics_problems.h"
#include "edit/physics_simulate.h"
#include "edit/pose_stage_edits.h"
#include "edit/scene_edits.h"
#include "edit/soft_edits.h"
#include "edit/soft_preview.h"
#include "export/pose_stage_physics.h"
#include "io/wem/wem_export.h"
#include "io/wem/wem_import.h"

#include "soft_figure.h"

#include <whiteout/models/m3/engine_compat.h>
#include <whiteout/models/wem/geometry/builder.h>
#include <whiteout/models/wem/physics/bake.h>
#include <whiteout/models/wem/physics/references.h>
#include <whiteout/models/wem/physics/soft_fields.h>
#include <whiteout/models/wem/physics/soft_fit.h>
#include <whiteout/models/wem/anim/animator.h>
#include <whiteout/models/wem/anim/track_read.h>
#include <whiteout/models/wem/physics/soft_run.h>
#include <whiteout/models/wem/physics/soft_step.h>
#include <whiteout/models/wem/reflect_bytes.h>
#include <whiteout/models/wem/skinning/deform.h>
#include <whiteout/models/wem/validate.h>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <optional>
#include <string>
#include <thread>
#include <vector>

using namespace whiteout;
using namespace whiteout::flakes;
namespace wem = ::whiteout::models::wem;
namespace geom = wem::geom;
using Catch::Approx;

namespace {

using soft_fixture::Figure;
using soft_fixture::Upper;

} // namespace

TEST_CASE("G-S4 Make and Remove are one entry each, and Remove leaves the document as it was", "[soft][edits]") {
    edit::EditSession session{Figure(), wem::ProfileId::Wc3Reforged};
    const wem::Document before = session.Document();
    const std::vector<wem::SoftMeshPoints> region = Upper(session.Document().models[0]);
    REQUIRE(edit::CanMakeSoft(session.Document(), 0, region) == nullptr);

    edit::SoftMakeOptions options;
    options.detail = 6;
    u32 made = 0;
    wem::SoftMakeReport report;
    edit::PhysicsEdit make =
        edit::MakeSoft(session.Document(), 0, wem::ProfileId::Wc3Reforged, region, options, &made, &report);
    REQUIRE(!make.empty());
    REQUIRE(session.Commit(std::move(make)));
    const wem::Document soft = session.Document();
    const wem::Model& model = soft.models[0];
    const wem::SoftBody* body = model.physics.softBody(made);
    REQUIRE(body != nullptr);
    CHECK(body->name == "Soft");
    CHECK(body->meshes == std::vector<u32>{0});
    CHECK(body->influences == 4u);
    // b0 is ridden from below the region and b1 has b2 under it: copies. b2 is
    // an end of the skeleton and the region's alone, but lumps of the surface
    // hang from it, and a lump has no child bone: copied too.
    CHECK(report.copies == 3u);
    CHECK(report.asTheyAre == 0u);
    CHECK(report.surface.made == 6u);
    CHECK(body->lumps.size() == 9u);
    // The blend: stiff on the border, soft a fair way in.
    const auto softness = model.meshes[0].attributes.get<f32>(geom::names::kSoftSoftness, geom::Domain::Vertex);
    const auto positions = model.meshes[0].attributes.get<Vector3f>(geom::names::kPosition, geom::Domain::Vertex);
    for (u32 v = 0; v < positions.size(); ++v) {
        if (std::abs(positions[v].z - 1.0f) < 1e-4f)
            CHECK(softness[v] == 0.0f);
        if (positions[v].z > 2.5f)
            CHECK(softness[v] == 1.0f);
    }
    wem::Diagnostics sound;
    wem::CheckPhysics(model, sound);
    CHECK(!sound.hasErrors());
    // At rest the model has not moved.
    const wem::SoftDeformer deformer(model);
    const std::vector<Matrix44f> rest(model.nodes.size(), Matrix44f::identity());
    const std::vector<Vector3f> moved = deformer.positions(0, deformer.palette(rest, {}));
    for (u32 v = 0; v < positions.size(); ++v)
        CHECK((moved[v] - positions[v]).length() < 1e-5f);

    REQUIRE(session.Undo());
    CHECK(wem::SameReflected(session.Document(), before));
    REQUIRE(session.Redo());
    CHECK(wem::SameReflected(session.Document(), soft));

    // A second body may not take its points; one beside it may be made.
    CHECK(std::string(edit::CanMakeSoft(session.Document(), 0, region)) == "soft.refused.taken");

    REQUIRE(session.Commit(edit::RemoveSoft(session.Document(), 0, made)));
    CHECK(wem::SameReflected(session.Document(), before));
    CHECK(wem::ReflectBytes(session.Document()) == wem::ReflectBytes(before));
    REQUIRE(session.Undo());
    CHECK(wem::SameReflected(session.Document(), soft));
}

TEST_CASE("G-S4 Remake keeps what was painted and renumbers the lumps as one entry", "[soft][edits]") {
    edit::EditSession session{Figure(), wem::ProfileId::Wc3Reforged};
    const wem::Document before = session.Document();
    u32 made = 0;
    REQUIRE(session.Commit(edit::MakeSoft(session.Document(), 0, wem::ProfileId::Wc3Reforged,
                                          Upper(session.Document().models[0]), {}, &made)));
    const wem::Document first = session.Document();

    // A stroke: the top ring painted half soft.
    wem::Document& document = session.Document();
    edit::PhysicsState stroke = edit::CaptureSoftStroke(document, 0, made);
    CHECK(!stroke.keepsMeshes);
    CHECK(stroke.layers.size() == 4u);
    const auto positions =
        document.models[0].meshes[0].attributes.get<Vector3f>(geom::names::kPosition, geom::Domain::Vertex);
    std::vector<u32> top;
    for (u32 v = 0; v < positions.size(); ++v)
        if (positions[v].z > 5.9f)
            top.push_back(v);
    REQUIRE(!top.empty());
    const std::vector<f32> full(top.size(), 1.0f);
    CHECK(edit::PaintSoftness(document.models[0], made, 0, top, full, edit::SoftBrushMode::Set, 0.5f) == top.size());
    edit::PhysicsEdit painted =
        edit::FinishSoftStroke(document, 0, wem::ProfileId::Wc3Reforged, made, std::move(stroke));
    REQUIRE(!painted.empty());
    // The entry is the set and four layers, never the meshes.
    CHECK(!painted.after.keepsMeshes);
    CHECK(painted.after.meshes.empty());
    CHECK(painted.after.layers.size() == 4u);
    REQUIRE(session.Commit(std::move(painted)));
    const wem::Document strokeDone = session.Document();
    const auto softness =
        strokeDone.models[0].meshes[0].attributes.get<f32>(geom::names::kSoftSoftness, geom::Domain::Vertex);
    for (const u32 v : top)
        CHECK(softness[v] == Approx(0.5f));
    REQUIRE(session.Undo());
    CHECK(wem::SameReflected(session.Document(), first));
    REQUIRE(session.Redo());
    CHECK(wem::SameReflected(session.Document(), strokeDone));

    // Remade with detail and a wider blend: the painted ring is as painted.
    wem::SoftBody settings = *session.Document().models[0].physics.softBody(made);
    settings.detail = 9;
    settings.blend = 0.4f;
    settings.copyAll = true;
    settings.name = "Belly";
    wem::SoftMakeReport report;
    REQUIRE(session.Commit(
        edit::RemakeSoft(session.Document(), 0, wem::ProfileId::Wc3Reforged, settings, &report)));
    const wem::Document remade = session.Document();
    const wem::SoftBody& body = *remade.models[0].physics.softBody(made);
    CHECK(body.name == "Belly");
    CHECK(report.copies == 3u);
    CHECK(report.surface.made == 9u);
    CHECK(body.lumps.size() == 12u);
    const auto after =
        remade.models[0].meshes[0].attributes.get<f32>(geom::names::kSoftSoftness, geom::Domain::Vertex);
    for (const u32 v : top)
        CHECK(after[v] == Approx(0.5f));
    // The wider blend reached further in.
    u32 softer = 0;
    for (u32 v = 0; v < after.size(); ++v)
        softer += after[v] < softness[v] - 1e-4f ? 1 : 0;
    CHECK(softer > 0u);
    REQUIRE(session.Undo());
    CHECK(wem::SameReflected(session.Document(), strokeDone));
    REQUIRE(session.Redo());
    CHECK(wem::SameReflected(session.Document(), remade));

    // Everything but a fold undone by Remove.
    REQUIRE(session.Commit(edit::RemoveSoft(session.Document(), 0, made)));
    CHECK(wem::ReflectBytes(session.Document()) == wem::ReflectBytes(before));
}

TEST_CASE("G-S4 a fold changes the skin, is one entry, and Remove does not undo it", "[soft][edits]") {
    wem::Document figure = Figure();
    // A trace of the far bone on every point, which a fold takes away.
    wem::Mesh& mesh = figure.models[0].meshes[0];
    for (u32 v = 0; v < mesh.vertexCount(); ++v) {
        std::vector<geom::Influence> skin(mesh.skin.forVertex(v).begin(), mesh.skin.forVertex(v).end());
        bool onFar = false;
        for (geom::Influence& influence : skin) {
            influence.weight *= 0.96f;
            onFar = onFar || influence.bone == 2;
        }
        if (!onFar) {
            skin.push_back({2, 0.04f});
            mesh.skin.assignVertex(v, skin);
        }
    }
    edit::EditSession session{figure, wem::ProfileId::Wc3Reforged};
    const wem::Document before = session.Document();
    u32 made = 0;
    REQUIRE(session.Commit(edit::MakeSoft(session.Document(), 0, wem::ProfileId::Wc3Reforged,
                                          Upper(session.Document().models[0]), {}, &made)));
    const wem::Document soft = session.Document();
    wem::SoftFoldPlan plan;
    edit::PhysicsEdit fold =
        edit::FoldSoftWeights(session.Document(), 0, wem::ProfileId::Wc3Reforged, made, 0.10f, &plan);
    REQUIRE(!fold.empty());
    CHECK(!plan.changes.empty());
    CHECK(plan.after[2] < plan.before[2]);
    REQUIRE(session.Commit(std::move(fold)));
    const wem::Document folded = session.Document();
    CHECK(!wem::SameReflected(folded.models[0].meshes[0].skin, soft.models[0].meshes[0].skin));
    wem::Diagnostics sound;
    wem::CheckPhysics(folded.models[0], sound);
    CHECK(!sound.hasErrors());
    // A second fold finds nothing.
    CHECK(edit::FoldSoftWeights(session.Document(), 0, wem::ProfileId::Wc3Reforged, made, 0.10f).empty());
    REQUIRE(session.Undo());
    CHECK(wem::SameReflected(session.Document(), soft));
    REQUIRE(session.Redo());
    CHECK(wem::SameReflected(session.Document(), folded));
    // Remove takes the body and its layers, and leaves the skin as folded.
    REQUIRE(session.Commit(edit::RemoveSoft(session.Document(), 0, made)));
    CHECK(session.Document().models[0].physics.soft.empty());
    CHECK(!session.Document().models[0].meshes[0].attributes.has(geom::names::kSoftBody, geom::Domain::Vertex));
    CHECK(wem::SameReflected(session.Document().models[0].meshes[0].skin, folded.models[0].meshes[0].skin));
    CHECK(!wem::SameReflected(session.Document(), before));
}

TEST_CASE("soft a region is chosen by mesh, by material and by bone, and refused with a reason", "[soft][edits]") {
    wem::Document document = Figure();
    wem::Model& model = document.models[0];
    const u32 both[] = {0, 1};
    const std::vector<wem::SoftMeshPoints> meshes = edit::SoftRegionOfMeshes(model, both);
    REQUIRE(meshes.size() == 2u);
    CHECK(meshes[1].vertices.size() == 8u);
    const u32 armour[] = {1};
    const std::vector<wem::SoftMeshPoints> byMaterial = edit::SoftRegionOfMaterials(model, armour);
    REQUIRE(byMaterial.size() == 1u);
    CHECK(byMaterial[0].mesh == 1u);
    CHECK(byMaterial[0].vertices.size() == 8u);
    // By bone: at least half a point's weight. b2 holds the tube from z = 3 up.
    const u32 tip[] = {2};
    const std::vector<wem::SoftMeshPoints> byBone = edit::SoftRegionOfBones(model, tip);
    REQUIRE(byBone.size() == 1u);
    const auto positions = model.meshes[0].attributes.get<Vector3f>(geom::names::kPosition, geom::Domain::Vertex);
    for (const u32 v : byBone[0].vertices)
        CHECK(positions[v].z >= 3.0f - 1e-4f);
    CHECK(byBone[0].vertices.size() == 10u * 12u);

    CHECK(std::string(edit::CanMakeSoft(document, 0, {})) == "soft.refused.empty");
    CHECK(edit::MakeSoft(document, 0, wem::ProfileId::Wc3Reforged, {}, {}, nullptr).empty());
    // A cloth's faces, and a billboard's.
    model.meshes[1].sections[0].flags = wem::SectionFlags::ClothInfluenced;
    CHECK(std::string(edit::CanMakeSoft(document, 0, byMaterial)) == "soft.refused.cloth");
    model.meshes[1].sections[0].flags = wem::SectionFlags::Billboard;
    CHECK(std::string(edit::CanMakeSoft(document, 0, byMaterial)) == "soft.refused.billboard");
    model.meshes[1].sections[0].flags = wem::SectionFlags::None;
    CHECK(edit::CanMakeSoft(document, 0, byMaterial) == nullptr);

    // Two bodies side by side: their names differ, and each is its own region.
    u32 first = 0, second = 0;
    REQUIRE(!edit::MakeSoft(document, 0, wem::ProfileId::Wc3Reforged, byBone, {}, &first).empty());
    REQUIRE(!edit::MakeSoft(document, 0, wem::ProfileId::Wc3Reforged, byMaterial, {}, &second).empty());
    CHECK(model.physics.softBody(first)->name == "Soft");
    CHECK(model.physics.softBody(second)->name == "Soft 2");
    CHECK(edit::SoftRegionOfBody(model, first)[0].vertices == byBone[0].vertices);
    CHECK(edit::SoftRegionOfBody(model, second)[0].mesh == 1u);
    // The first removed, the second keeps its id and its layers.
    REQUIRE(!edit::RemoveSoft(document, 0, first).empty());
    CHECK(model.physics.softBody(second) != nullptr);
    CHECK(model.meshes[1].attributes.has(geom::names::kSoftBody, geom::Domain::Vertex));
    CHECK(!model.meshes[0].attributes.has(geom::names::kSoftBody, geom::Domain::Vertex));
    // The classic profile solves for a group's equal shares.
    CHECK(edit::SoftTargetOf(wem::ProfileId::Wc3Classic).equalShares);
    CHECK(edit::SoftTargetOf(wem::ProfileId::Wc3Classic).cap == 8u);
    CHECK(!edit::SoftTargetOf(wem::ProfileId::Wc3Reforged).equalShares);
}

TEST_CASE("soft the panel's readouts count a body, and the proposal is the design's", "[soft][edits]") {
    wem::Document document = Figure();
    wem::Model& model = document.models[0];
    const std::vector<wem::SoftMeshPoints> region = Upper(model);
    edit::SoftMakeOptions options;
    options.detail = 6;
    // Before it is one: what Make would make, counted.
    const edit::SoftReadout chosen =
        edit::ReadSoftRegion(document, 0, wem::ProfileId::Wc3Reforged, region, options);
    CHECK(chosen.count.points == static_cast<u32>(region[0].vertices.size()));
    CHECK(chosen.modelPoints == 19u * 12u + 8u);
    CHECK(chosen.count.bones.size() == 3u);
    // The tip would be used as it is, but two of the three carry the six lumps
    // of the surface, and it is one of them: copied.
    CHECK(chosen.asTheyAre == 0u);
    CHECK(chosen.copies == 3u);
    CHECK(chosen.surface == 6u);
    CHECK(chosen.added() == 9u);
    // b0 and b1 are ridden from under the region, and b1 by the box: both are
    // copied for that, before the bone below b1 is asked about.
    CHECK(chosen.ridden == 2u);
    CHECK(chosen.below == 0u);
    u32 made = 0;
    wem::SoftMakeReport report;
    REQUIRE(!edit::MakeSoft(document, 0, wem::ProfileId::Wc3Reforged, region, options, &made, &report).empty());
    const edit::SoftReadout read = edit::ReadSoftBody(document, 0, wem::ProfileId::Wc3Reforged, made);
    // What was made is what was said.
    CHECK(read.asTheyAre == chosen.asTheyAre);
    CHECK(read.copies == chosen.copies);
    CHECK(read.surface == report.surface.made);
    CHECK(read.surfaceBones == report.surface.bones);
    CHECK(read.count.points == chosen.count.points);
    CHECK(read.lanesForProfile);
    CHECK(read.allOrNone == report.bind.allOrNone);
    CHECK(read.reach > 0.0f);
    CHECK(read.reach <= 1.0f + 1e-4f);
    // The same body read as a classic file holds it: its lanes are another target's.
    CHECK(!edit::ReadSoftBody(document, 0, wem::ProfileId::Wc3Classic, made).lanesForProfile);

    // The proposal (design 6.2): sixteen where five bones carry the bulk of a
    // region with points enough, none where many carry a little each or the
    // points are few.
    wem::SoftCount few;
    few.points = 2000;
    few.bones.resize(6);
    for (wem::SoftBoneCount& bone : few.bones)
        bone.share = 1.0f / 6.0f;
    CHECK(edit::ProposedSoftDetail(few) == 16u);
    wem::SoftCount many;
    many.points = 8000;
    many.bones.resize(89);
    for (wem::SoftBoneCount& bone : many.bones)
        bone.share = 1.0f / 89.0f;
    CHECK(edit::ProposedSoftDetail(many) == 0u);
    few.points = 258;
    CHECK(edit::ProposedSoftDetail(few) == 0u);
}

TEST_CASE("soft Problems rows name the body, and a Fix is one entry that clears its row", "[soft][edits]") {
    edit::EditSession session{Figure(), wem::ProfileId::Wc3Reforged};
    edit::SoftMakeOptions options;
    options.detail = 3;
    u32 made = 0;
    // The tube up to z = 5: its bones carry a fifth, two fifths and two fifths of it.
    wem::SoftMeshPoints lower;
    lower.mesh = 0;
    {
        const auto positions = session.Document().models[0].meshes[0].attributes.get<Vector3f>(
            geom::names::kPosition, geom::Domain::Vertex);
        for (u32 v = 0; v < positions.size(); ++v)
            if (positions[v].z <= 5.0f + 1e-4f)
                lower.vertices.push_back(v);
    }
    REQUIRE(session.Commit(edit::MakeSoft(session.Document(), 0, wem::ProfileId::Wc3Reforged, {&lower, 1}, options,
                                          &made)));
    const auto rows = [&](wem::ProfileId profile) { return edit::FindSoftProblems(session.Document(), 0, profile); };
    const auto has = [](const std::vector<edit::PhysicsProblem>& found, edit::ProblemKind kind) {
        return std::find_if(found.begin(), found.end(),
                            [&](const edit::PhysicsProblem& row) { return row.kind == kind; }) != found.end();
    };
    // As it was made: nothing a Reforged file cannot hold.
    const std::vector<edit::PhysicsProblem> own = rows(wem::ProfileId::Wc3Reforged);
    CHECK(!has(own, edit::ProblemKind::SoftLanesProfile));
    CHECK(!has(own, edit::ProblemKind::SoftPalette));
    CHECK(!has(own, edit::ProblemKind::SoftTooManyBones));
    CHECK(!has(own, edit::ProblemKind::SoftClassicShares));
    for (const edit::PhysicsProblem& row : own) {
        CHECK(row.soft == made);
        CHECK(!row.key.empty());
    }
    // Three lumps on one bone of three reach two fifths of it: the row offers
    // the six that reach over half.
    const auto reach = std::find_if(own.begin(), own.end(), [](const edit::PhysicsProblem& row) {
        return row.kind == edit::ProblemKind::SoftReach;
    });
    REQUIRE(reach != own.end());
    CHECK(reach->fix == edit::ProblemFix::SoftDetail);
    CHECK(reach->detail == 6u);
    const edit::PhysicsProblem raise = *reach;
    REQUIRE(session.Commit(edit::FixProblem(session.Document(), 0, raise)));
    CHECK(session.Document().models[0].physics.softBody(made)->detail == raise.detail);
    CHECK(!has(rows(wem::ProfileId::Wc3Reforged), edit::ProblemKind::SoftReach));
    REQUIRE(session.Undo());
    CHECK(has(rows(wem::ProfileId::Wc3Reforged), edit::ProblemKind::SoftReach));

    // Read as a classic file: the lanes are another target's, and the Fix remakes them.
    const std::vector<edit::PhysicsProblem> classic = rows(wem::ProfileId::Wc3Classic);
    CHECK(has(classic, edit::ProblemKind::SoftClassicShares));
    const auto lanes = std::find_if(classic.begin(), classic.end(), [](const edit::PhysicsProblem& row) {
        return row.kind == edit::ProblemKind::SoftLanesProfile;
    });
    REQUIRE(lanes != classic.end());
    CHECK(lanes->fix == edit::ProblemFix::SoftRemake);
    const edit::PhysicsProblem remake = *lanes;
    REQUIRE(session.Commit(edit::FixProblem(session.Document(), 0, remake)));
    CHECK(session.Document().models[0].physics.softBody(made)->equalShares);
    CHECK(!has(rows(wem::ProfileId::Wc3Classic), edit::ProblemKind::SoftLanesProfile));
    // The document's own list carries its rows too.
    REQUIRE(session.Undo());
    CHECK(has(edit::FindProblems(session.Document(), 0), edit::ProblemKind::SoftReach));
}

TEST_CASE("soft a section with a soft point is a host's to move, and no other", "[soft][edits]") {
    // What the edit actor is staged from (C12): without it the deform is fed
    // and nothing draws it. Edit Mode stages the document's own nodes; a viewed
    // file has its lumps as bones, as an export would (P10).
    const auto deformable = [](const wem::Document& document, bool editing = true) {
        io::WemDocument parsed;
        parsed.document = document;
        parsed.name = "figure";
        io::WemMdxOptions mdx;
        mdx.expandSoft = !editing;
        const io::WemSourceResult built =
            io::BuildWemSource(parsed, wem::ProfileId::Wc3Reforged, {}, nullptr, nullptr, mdx);
        INFO(built.error);
        REQUIRE(built.ok());
        std::vector<u8> out;
        for (const auto& mesh : built.source->GetMeshes())
            out.push_back(mesh.deformable ? 1 : 0);
        return out;
    };
    wem::Document document = Figure();
    const std::vector<u8> plain = deformable(document);
    REQUIRE(plain.size() == 2u);
    CHECK(plain == std::vector<u8>{0, 0});
    u32 made = 0;
    REQUIRE(!edit::MakeSoft(document, 0, wem::ProfileId::Wc3Reforged, Upper(document.models[0]), {}, &made).empty());
    // The tube holds the body's points; the box beside it holds none.
    CHECK(wem::SoftSections(document.models[0]) == std::vector<std::vector<u8>>{{1}, {0}});
    CHECK(deformable(document) == std::vector<u8>{1, 0});
    // Viewed, its lumps are bones a renderer skins by: nothing is the host's.
    CHECK(deformable(document, false) == std::vector<u8>{0, 0});
    REQUIRE(!edit::RemoveSoft(document, 0, made).empty());
    CHECK(deformable(document) == std::vector<u8>{0, 0});
}

TEST_CASE("soft a setting held shows in the document and is one entry when it is let go", "[soft][edits]") {
    edit::EditSession session{Figure(), wem::ProfileId::Wc3Reforged};
    u32 made = 0, effect = 0;
    REQUIRE(session.Commit(edit::MakeSoft(session.Document(), 0, wem::ProfileId::Wc3Reforged,
                                          Upper(session.Document().models[0]), {}, &made)));
    REQUIRE(session.Commit(edit::AddSoftEffect(session.Document(), 0, made, wem::SoftEffectKind::Inflate, &effect)));
    const auto record = [&]() -> const wem::SoftEffect& {
        return *session.Document().models[0].physics.softBody(made)->effect(effect);
    };
    const f32 was = record().amount;
    edit::SoftEffectHold hold;
    wem::SoftEffect value = record();
    // Two writes of one hold: the document shows the last, the journal neither.
    value.amount = 0.5f;
    REQUIRE(edit::TrySoftEffect(session.Document(), 0, made, value, hold));
    value.amount = 0.8f;
    REQUIRE(edit::TrySoftEffect(session.Document(), 0, made, value, hold));
    CHECK(hold.held());
    CHECK(hold.serial == 2u);
    CHECK(record().amount == 0.8f);
    CHECK(hold.before.amount == was);
    // Let go: one entry, whose undo is the value from before the hold.
    REQUIRE(session.Commit(edit::FinishSoftEffect(session.Document(), 0, hold)));
    CHECK(!hold.held());
    CHECK(record().amount == 0.8f);
    REQUIRE(session.Undo());
    CHECK(record().amount == was);
    REQUIRE(session.Redo());
    CHECK(record().amount == 0.8f);
    // Put down: what was there is back, and nothing is left to journal.
    value.amount = 0.1f;
    REQUIRE(edit::TrySoftEffect(session.Document(), 0, made, value, hold));
    edit::CancelSoftEffect(session.Document(), 0, hold);
    CHECK(record().amount == 0.8f);
    CHECK(edit::FinishSoftEffect(session.Document(), 0, hold).empty());
    // A value that is no effect of the body's, or holds another kind's settings, is refused.
    wem::SoftEffect stray = value;
    stray.id = 99;
    CHECK(!edit::TrySoftEffect(session.Document(), 0, made, stray, hold));
    wem::SoftEffect wrong = value;
    wrong.inflate.reset();
    wrong.wobble.emplace();
    CHECK(!edit::TrySoftEffect(session.Document(), 0, made, wrong, hold));
    CHECK(!hold.held());
    // Only a Bulge that travels reads its span as a progress.
    CHECK(!edit::SoftReadsProgress(record()));
    wem::SoftEffect bulge = wem::DefaultSoftEffect(wem::SoftEffectKind::Bulge);
    CHECK(!edit::SoftReadsProgress(bulge));
    bulge.bulge->travels = true;
    CHECK(edit::SoftReadsProgress(bulge));
}

TEST_CASE("soft the preview steps every body at the playhead, and again only when something moved",
          "[soft][edits]") {
    wem::Document document = Figure();
    u32 made = 0, effect = 0;
    REQUIRE(!edit::MakeSoft(document, 0, wem::ProfileId::Wc3Reforged, Upper(document.models[0]), {}, &made).empty());
    REQUIRE(!edit::AddSoftEffect(document, 0, made, wem::SoftEffectKind::Inflate, &effect).empty());
    const auto record = [&]() -> wem::SoftEffect& { return *document.models[0].physics.softBody(made)->effect(effect); };
    const usize lumps = document.models[0].physics.softBody(made)->lumps.size();
    const std::vector<Matrix44f> rest(document.models[0].nodes.size(), Matrix44f::identity());

    edit::SoftPreview preview;
    CHECK(!preview.Current(1));
    preview.Ensure(document, 0, 1);
    CHECK(preview.Current(1));
    REQUIRE(preview.StepperOf(made) != nullptr);
    CHECK(preview.StepperOf(made + 100) == nullptr);
    CHECK(preview.ResultOf(made) == nullptr);
    // Placed in no clip and not on everywhere, the effect asks nothing: every lump at rest.
    preview.Step(rest, wem::SoftClock{}, {}, 1);
    CHECK(!preview.Moved());
    REQUIRE(preview.Departures().size() == lumps);
    REQUIRE(preview.ResultOf(made) != nullptr);

    // A body whose lumps are its bones swells along them, until told otherwise.
    CHECK(record().inflate->along == wem::SoftAlong::Bones);
    record().inflate->along = wem::SoftAlong::Surface;
    // On everywhere it swells the body at rest too. Written as a slider writes
    // it, the same stamp shows what was stepped and the next one steps again.
    record().everywhere = true;
    preview.Step(rest, wem::SoftClock{}, {}, 1);
    CHECK(!preview.Moved());
    preview.Step(rest, wem::SoftClock{}, {}, 2);
    CHECK(preview.Moved());
    REQUIRE(preview.Departures().size() == lumps);
    CHECK(preview.ResultOf(made)->fit.largestMove > 0.0f);
    bool departs = false;
    for (const wem::Transform& departure : preview.Departures())
        departs = departs || departure.scale.x != 1.0f || departure.translation.length() > 1e-6f;
    CHECK(departs);

    // In a clip: the clock is the step's too, and *follows within* is measured over it.
    const wem::SoftPoseAt poseAt = [&](f32 seconds, std::vector<Matrix44f>& skin) {
        const u32 ms = wem::Milliseconds(seconds);
        skin = edit::PoseNodes(document, 0, edit::PoseTime{0, ms, static_cast<i32>(ms)}).skin;
    };
    std::vector<Matrix44f> posed;
    poseAt(0.5f, posed);
    preview.Step(posed, wem::SoftClock{0, 0.5f}, poseAt, 2);
    CHECK(preview.Moved());
    CHECK(edit::SoftPreview::FollowsSamples(1.0f) == 16u);
    CHECK(edit::SoftPreview::FollowsTime(15, 1.0f) == Approx(1.0f));
    CHECK(edit::SoftPreview::FollowsTime(40, 1.0f) == Approx(1.0f));
    bool moved = false;
    const wem::SoftFitReport fit = preview.FitAt(document, made, 0, 0.5f, poseAt, &moved);
    CHECK(moved);
    CHECK(fit.largestMove > 0.0f);
    // The worst miss of any sample over the largest move of any: a share.
    const f32 follows = preview.FollowsOver(document, made, 0, poseAt);
    CHECK(follows > 0.0f);
    CHECK(follows < 0.5f);
    // Said along the bones the lumps scale and nothing goes through the fit.
    record().inflate->along = wem::SoftAlong::Bones;
    CHECK(preview.FitAt(document, made, 0, 0.5f, poseAt, &moved).largestMove == 0.0f);
    CHECK(moved);
    // Switched off, nothing moves and there is nothing to follow.
    record().enabled = false;
    CHECK(preview.FitAt(document, made, 0, 0.5f, poseAt, &moved).largestMove == 0.0f);
    CHECK(!moved);
    CHECK(preview.FollowsOver(document, made, 0, poseAt) == 0.0f);
    preview.Step(posed, wem::SoftClock{0, 0.5f}, poseAt, 3);
    CHECK(!preview.Moved());

    preview.Reset();
    CHECK(!preview.Current(1));
    CHECK(preview.StepperOf(made) == nullptr);
    CHECK(preview.Departures().empty());
}

TEST_CASE("soft the effects' Problems rows: a place on a thin part, a wave too short, a flat patch",
          "[soft][edits]") {
    edit::EditSession session{Figure(), wem::ProfileId::Wc3Reforged};
    u32 made = 0;
    REQUIRE(session.Commit(edit::MakeSoft(session.Document(), 0, wem::ProfileId::Wc3Reforged,
                                          Upper(session.Document().models[0]), {}, &made)));
    const auto body = [&]() -> const wem::SoftBody& { return *session.Document().models[0].physics.softBody(made); };
    const auto row = [&](edit::ProblemKind kind) -> std::optional<edit::PhysicsProblem> {
        for (const edit::PhysicsProblem& found : edit::FindSoftProblems(session.Document(), 0, wem::ProfileId::Wc3Reforged))
            if (found.kind == kind)
                return found;
        return std::nullopt;
    };
    // With no effect the body's shape is asked nothing.
    CHECK(!row(edit::ProblemKind::SoftFlat));
    CHECK(!row(edit::ProblemKind::SoftThinPlace));
    CHECK(!row(edit::ProblemKind::SoftWaveDetail));

    // A Bulge on the tube's wall, three across: the far wall is two away.
    u32 bulge = 0;
    REQUIRE(session.Commit(edit::AddSoftEffect(session.Document(), 0, made, wem::SoftEffectKind::Bulge, &bulge)));
    CHECK(!row(edit::ProblemKind::SoftThinPlace)); // Along the bones, as it starts on a body with no lump spread.
    {
        wem::SoftEffect value = *body().effect(bulge);
        value.place.mesh = 0;
        value.place.face = 18; // The first strip's tenth pair, at z = 3.
        value.place.weights = Vector3f{1.0f / 3.0f, 1.0f / 3.0f, 1.0f / 3.0f};
        value.place.radius = 3.0f;
        value.bulge->along = wem::SoftAlong::Surface;
        REQUIRE(session.Commit(edit::SetSoftEffect(session.Document(), 0, made, value)));
    }
    const std::optional<edit::PhysicsProblem> thin = row(edit::ProblemKind::SoftThinPlace);
    REQUIRE(thin);
    CHECK(thin->severity == wem::Severity::Warning);
    CHECK(thin->soft == made);
    CHECK(thin->effect == bulge);
    CHECK(thin->fix == edit::ProblemFix::SoftRadius);
    CHECK(thin->radius == Approx(2.0f).margin(0.15f));
    CHECK(thin->subject.find(body().effect(bulge)->name) != std::string::npos);
    REQUIRE(session.Commit(edit::FixProblem(session.Document(), 0, *thin)));
    CHECK(body().effect(bulge)->place.radius == thin->radius);
    CHECK(!row(edit::ProblemKind::SoftThinPlace));
    REQUIRE(session.Undo());
    CHECK(row(edit::ProblemKind::SoftThinPlace));
    // Said along the bones it has no reach over the surface to speak of.
    {
        wem::SoftEffect value = *body().effect(bulge);
        value.bulge->along = wem::SoftAlong::Bones;
        REQUIRE(session.Commit(edit::SetSoftEffect(session.Document(), 0, made, value)));
    }
    CHECK(!row(edit::ProblemKind::SoftThinPlace));

    // A Roll one body long wants five lumps along it, and half a body long ten.
    u32 wobble = 0;
    REQUIRE(session.Commit(edit::AddSoftEffect(session.Document(), 0, made, wem::SoftEffectKind::Wobble, &wobble)));
    CHECK(!row(edit::ProblemKind::SoftWaveDetail)); // Jelly has no wave.
    const u32 lumps = static_cast<u32>(body().lumps.size());
    REQUIRE(lumps < 5u);
    {
        wem::SoftEffect value = *body().effect(wobble);
        value.wobble->pattern = wem::SoftWobblePattern::Roll;
        REQUIRE(session.Commit(edit::SetSoftEffect(session.Document(), 0, made, value)));
    }
    const std::optional<edit::PhysicsProblem> wave = row(edit::ProblemKind::SoftWaveDetail);
    REQUIRE(wave);
    CHECK(wave->fix == edit::ProblemFix::SoftDetail);
    CHECK(wave->detail == body().detail + (5u - lumps));
    {
        wem::SoftEffect value = *body().effect(wobble);
        value.wobble->size = 0.5f;
        REQUIRE(session.Commit(edit::SetSoftEffect(session.Document(), 0, made, value)));
    }
    REQUIRE(row(edit::ProblemKind::SoftWaveDetail));
    CHECK(row(edit::ProblemKind::SoftWaveDetail)->detail == body().detail + (10u - lumps));
    // The tube encloses a volume: nothing is flat about it.
    CHECK(!row(edit::ProblemKind::SoftFlat));
}

TEST_CASE("soft a flat patch encloses no volume, and the row says what that does to Inflate", "[soft][edits]") {
    // One strip of the tube between two of its lines: a plane.
    edit::EditSession session{Figure(), wem::ProfileId::Wc3Reforged};
    std::vector<u32> strip(36);
    for (u32 f = 0; f < strip.size(); ++f)
        strip[f] = f;
    const wem::SoftMeshPoints patch = wem::SoftPointsOfFaces(session.Document().models[0], 0, strip);
    u32 made = 0, effect = 0;
    REQUIRE(session.Commit(
        edit::MakeSoft(session.Document(), 0, wem::ProfileId::Wc3Reforged, {&patch, 1}, {}, &made)));
    const auto flat = [&] {
        for (const edit::PhysicsProblem& found : edit::FindSoftProblems(session.Document(), 0, wem::ProfileId::Wc3Reforged))
            if (found.kind == edit::ProblemKind::SoftFlat)
                return true;
        return false;
    };
    CHECK(!flat()); // Nothing reads its volume yet.
    REQUIRE(session.Commit(edit::AddSoftEffect(session.Document(), 0, made, wem::SoftEffectKind::Inflate, &effect)));
    CHECK(flat());
    for (const edit::PhysicsProblem& found : edit::FindSoftProblems(session.Document(), 0, wem::ProfileId::Wc3Reforged))
        if (found.kind == edit::ProblemKind::SoftFlat)
            CHECK(found.severity == wem::Severity::Info);
    REQUIRE(session.Undo());
    CHECK(!flat());
}

namespace {

u32 ClipNamed(const wem::Document& document, const char* name) {
    for (u32 c = 0; c < document.clips.size(); ++c)
        if (document.clips[c].name == name)
            return c;
    return wem::kInvalidIndex;
}

/// @p clips baked as the tool bakes them: on the worker, applied as one entry.
edit::BakeWorker::Outcome BakeThrough(edit::EditSession& session, std::vector<u32> clips) {
    edit::BakeWorker worker;
    worker.Start(session.Document(), session.ModelIndex(), std::move(clips), session.Serial(), nullptr);
    while (!worker.Done())
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    edit::BakeWorker::Outcome done = worker.Poll(session.Document());
    INFO((done.refused ? done.refused : "") << " " << done.error);
    REQUIRE(done.refused == nullptr);
    REQUIRE(session.Commit(std::move(done.edit)));
    return done;
}

} // namespace

TEST_CASE("G-S4 a bake, an Unbake and a Remake are one entry each, and each says where the clip stands",
          "[soft][edits][bake]") {
    edit::EditSession session{Figure(), wem::ProfileId::Wc3Reforged};
    const u32 stand = ClipNamed(session.Document(), "Stand"), walk = ClipNamed(session.Document(), "Walk");
    u32 made = 0, effect = 0;
    REQUIRE(session.Commit(edit::MakeSoft(session.Document(), 0, wem::ProfileId::Wc3Reforged,
                                          Upper(session.Document().models[0]), {}, &made)));
    REQUIRE(session.Commit(edit::AddSoftEffect(session.Document(), 0, made, wem::SoftEffectKind::Inflate, &effect)));
    const auto state = [&](u32 clip) { return edit::SoftBakeStateOf(session.Document(), 0, clip); };
    // Placed nowhere: nothing to bake.
    CHECK(!edit::SoftActsIn(session.Document(), 0, stand));
    CHECK(state(stand) == edit::SoftBakeState::None);
    CHECK(edit::SoftClipsToBake(session.Document(), 0).empty());
    const wem::SoftSpan span{0.2f, 0.8f, 0.1f, 0.1f};
    REQUIRE(session.Commit(edit::SetSoftSpansIn(session.Document(), 0, {stand}, made, effect, {&span, 1})));
    CHECK(edit::SoftActsIn(session.Document(), 0, stand));
    CHECK(!edit::SoftActsIn(session.Document(), 0, walk));
    CHECK(state(stand) == edit::SoftBakeState::Unbaked);
    CHECK(state(walk) == edit::SoftBakeState::None);
    CHECK(edit::SoftClipsToBake(session.Document(), 0) == std::vector<u32>{stand});
    // The end of the chain is used as it is: a bake keys it in place.
    CHECK(edit::SoftBonesKeyedInPlace(session.Document(), 0, made) == std::vector<u32>{2u});

    const std::vector<u8> unbaked = wem::ReflectBytes(session.Document());
    const edit::BakeWorker::Outcome done = BakeThrough(session, {stand});
    REQUIRE(done.reports.size() == 1u);
    REQUIRE(done.reports[0].soft.size() == 1u);
    CHECK(done.reports[0].soft[0].body == made);
    CHECK(done.reports[0].soft[0].keys > 0u);
    CHECK(state(stand) == edit::SoftBakeState::Baked);
    CHECK(state(walk) == edit::SoftBakeState::None);
    CHECK(edit::SoftClipsToBake(session.Document(), 0).empty());
    CHECK(wem::ClipKeysSoftLumps(session.Document(), stand));
    // A save measures every bound again, the baked keys among what it
    // measures: the clip it just baked is not out of date for it.
    REQUIRE(session.Commit(edit::RecomputeExtents(session.Document(), 0)));
    CHECK(state(stand) == edit::SoftBakeState::Baked);
    CHECK(edit::SoftClipsToBake(session.Document(), 0).empty());
    REQUIRE(session.Undo());
    const std::vector<u8> baked = wem::ReflectBytes(session.Document());
    CHECK(baked != unbaked);
    // One entry.
    REQUIRE(session.Undo());
    CHECK(wem::ReflectBytes(session.Document()) == unbaked);
    CHECK(state(stand) == edit::SoftBakeState::Unbaked);
    REQUIRE(session.Redo());
    CHECK(wem::ReflectBytes(session.Document()) == baked);

    // Its extent holds the swell: the tube is two across at rest.
    {
        const wem::Extent swollen = edit::PosedExtent(session.Document(), 0, stand);
        const wem::Extent plain = edit::PosedExtent(session.Document(), 0, walk);
        CHECK(swollen.maximum.x - swollen.minimum.x > (plain.maximum.x - plain.minimum.x) * 1.03f);
    }

    // A setting changed leaves it out of date. A softness stroke on the bone
    // used as it is makes that bone a copy, so the clip goes back to its
    // source with the stroke, in one entry.
    {
        wem::SoftEffect value = *session.Document().models[0].physics.softBody(made)->effect(effect);
        value.amount = 0.7f;
        REQUIRE(session.Commit(edit::SetSoftEffect(session.Document(), 0, made, value)));
        CHECK(state(stand) == edit::SoftBakeState::OutOfDate);
        CHECK(edit::SoftClipsToBake(session.Document(), 0) == std::vector<u32>{stand});
        REQUIRE(session.Undo());
        CHECK(state(stand) == edit::SoftBakeState::Baked);
        edit::PhysicsState stroke = edit::CaptureSoftStroke(session.Document(), 0, made);
        const u32 vertex[] = {200u};
        const f32 strength[] = {1.0f};
        edit::PaintSoftness(session.Document().models[0], made, 0, vertex, strength, edit::SoftBrushMode::Set, 0.25f);
        u32 undone = 0;
        REQUIRE(session.Commit(edit::FinishSoftStroke(session.Document(), 0, wem::ProfileId::Wc3Reforged, made,
                                                      std::move(stroke), &undone)));
        CHECK(undone == 1u);
        CHECK(state(stand) == edit::SoftBakeState::Unbaked);
        CHECK(edit::SoftBonesKeyedInPlace(session.Document(), 0, made).empty());
        REQUIRE(session.Undo());
        CHECK(state(stand) == edit::SoftBakeState::Baked);
        CHECK(wem::ReflectBytes(session.Document()) == baked);
        // Painted where it already was, no bone changes and the bake holds.
        stroke = edit::CaptureSoftStroke(session.Document(), 0, made);
        edit::PaintSoftness(session.Document().models[0], made, 0, vertex, strength, edit::SoftBrushMode::Set, 1.0f);
        REQUIRE(session.Commit(edit::FinishSoftStroke(session.Document(), 0, wem::ProfileId::Wc3Reforged, made,
                                                      std::move(stroke), &undone)));
        CHECK(undone == 0u);
        CHECK(edit::SoftBonesKeyedInPlace(session.Document(), 0, made) == std::vector<u32>{2u});
        REQUIRE(session.Undo());
        CHECK(wem::ReflectBytes(session.Document()) == baked);
    }

    // Unbake: one entry, and the keys as they were.
    REQUIRE(session.Commit(edit::UnbakeEdit(session.Document(), 0, stand)));
    CHECK(state(stand) == edit::SoftBakeState::Unbaked);
    CHECK(!wem::ClipKeysSoftLumps(session.Document(), stand));
    REQUIRE(session.Undo());
    CHECK(wem::ReflectBytes(session.Document()) == baked);

    // A remake numbers the lumps again, so the clip is unbaked and their
    // channels go; one entry with the remake.
    {
        wem::SoftBody settings = *session.Document().models[0].physics.softBody(made);
        settings.detail = 3;
        u32 undone = 0;
        REQUIRE(session.Commit(
            edit::RemakeSoft(session.Document(), 0, wem::ProfileId::Wc3Reforged, settings, nullptr, &undone)));
        CHECK(undone == 1u);
        CHECK(state(stand) == edit::SoftBakeState::Unbaked);
        for (const wem::AnimChannel& channel : session.Document().models[0].animChannels.channels)
            CHECK(!(channel.target.kind == wem::TrackTarget::Kind::Physics &&
                    channel.target.channel != wem::Channel::SoftAmount && wem::IsSoftChannel(channel.target.channel)));
        REQUIRE(session.Undo());
        CHECK(wem::ReflectBytes(session.Document()) == baked);
    }

    // Removing the body unbakes too: the bone it keyed in place has its hand
    // keys, and no soft channel is left.
    {
        REQUIRE(session.Commit(edit::RemoveSoft(session.Document(), 0, made)));
        const wem::Clip& clip = session.Document().clips[stand];
        CHECK(!(clip.physics && clip.physics->baked));
        for (const wem::AnimChannel& channel : session.Document().models[0].animChannels.channels)
            CHECK(!(channel.target.kind == wem::TrackTarget::Kind::Physics && wem::IsSoftChannel(channel.target.channel)));
        REQUIRE(session.Undo());
        CHECK(wem::ReflectBytes(session.Document()) == baked);
    }
}

TEST_CASE("soft the bake's Problems rows: not baked, bones keyed in place, lumps that miss", "[soft][edits][bake]") {
    edit::EditSession session{Figure(), wem::ProfileId::Wc3Reforged};
    const u32 stand = ClipNamed(session.Document(), "Stand");
    u32 made = 0, effect = 0;
    REQUIRE(session.Commit(edit::MakeSoft(session.Document(), 0, wem::ProfileId::Wc3Reforged,
                                          Upper(session.Document().models[0]), {}, &made)));
    const auto row = [&](edit::ProblemKind kind) -> std::optional<edit::PhysicsProblem> {
        for (const edit::PhysicsProblem& found : edit::FindSoftProblems(session.Document(), 0, wem::ProfileId::Wc3Reforged))
            if (found.kind == kind)
                return found;
        return std::nullopt;
    };
    // No effect: nothing a bake would write.
    CHECK(!row(edit::ProblemKind::SoftUnbaked));
    CHECK(!row(edit::ProblemKind::SoftKeysChanged));
    REQUIRE(session.Commit(edit::AddSoftEffect(session.Document(), 0, made, wem::SoftEffectKind::Inflate, &effect)));
    {
        // Along the surface, which three bones' lumps follow poorly.
        wem::SoftEffect value = *session.Document().models[0].physics.softBody(made)->effect(effect);
        value.inflate->along = wem::SoftAlong::Surface;
        REQUIRE(session.Commit(edit::SetSoftEffect(session.Document(), 0, made, value)));
    }
    CHECK(!row(edit::ProblemKind::SoftUnbaked)); // Placed nowhere yet.
    REQUIRE(row(edit::ProblemKind::SoftKeysChanged));
    CHECK(row(edit::ProblemKind::SoftKeysChanged)->severity == wem::Severity::Info);
    CHECK(row(edit::ProblemKind::SoftKeysChanged)->fix == edit::ProblemFix::SoftCopyAll);
    const wem::SoftSpan span{0.0f, 1.0f, 0.0f, 0.0f};
    REQUIRE(session.Commit(edit::SetSoftSpansIn(session.Document(), 0, {stand}, made, effect, {&span, 1})));
    const std::optional<edit::PhysicsProblem> unbaked = row(edit::ProblemKind::SoftUnbaked);
    REQUIRE(unbaked);
    CHECK(unbaked->severity == wem::Severity::Warning);
    CHECK(unbaked->soft == made);
    CHECK(unbaked->subject.find("1") != std::string::npos);

    BakeThrough(session, {stand});
    CHECK(!row(edit::ProblemKind::SoftUnbaked));
    // The lumps missed the swell by over a fifth: the row offers Detail.
    const std::optional<edit::PhysicsProblem> follows = row(edit::ProblemKind::SoftFollows);
    REQUIRE(follows);
    CHECK(follows->severity == wem::Severity::Warning);
    CHECK(follows->fix == edit::ProblemFix::SoftDetail);
    CHECK(follows->detail == 16u);
    CHECK(follows->subject.find("Stand") != std::string::npos);

    // *Copy every bone*: the Fix remakes the body with it, and a bake then
    // keys no bone in place.
    const edit::PhysicsProblem copy = *row(edit::ProblemKind::SoftKeysChanged);
    REQUIRE(session.Commit(edit::FixProblem(session.Document(), 0, copy)));
    CHECK(session.Document().models[0].physics.softBody(made)->copyAll);
    CHECK(!row(edit::ProblemKind::SoftKeysChanged));
    CHECK(edit::SoftBonesKeyedInPlace(session.Document(), 0, made).empty());
    // The remake unbaked the clip.
    CHECK(row(edit::ProblemKind::SoftUnbaked));
    const edit::BakeWorker::Outcome again = BakeThrough(session, {stand});
    CHECK(session.Document().clips[stand].physics->baked->softChannels.empty());
}

TEST_CASE("soft a written file has the lumps as bones, and Game preview keeps the document's nodes", "[soft][edits]") {
    wem::Document document = Figure();
    u32 made = 0;
    REQUIRE(!edit::MakeSoft(document, 0, wem::ProfileId::Wc3Reforged, Upper(document.models[0]), {}, &made).empty());
    const u32 nodes = document.models[0].nodes.size();
    const usize lumps = document.models[0].physics.softBody(made)->lumps.size();
    const usize own = static_cast<usize>(std::count_if(
        document.models[0].physics.softBody(made)->lumps.begin(), document.models[0].physics.softBody(made)->lumps.end(),
        [](const wem::SoftLump& lump) { return lump.kind == wem::SoftLumpKind::Bone; }));
    // An export's staging: a bone for every copy and surface lump, and no soft
    // body left for a writer to trip on.
    {
        wem::Document scratch;
        const io::WemStagingResult staged =
            io::PrepareWemExport(document, wem::ProfileId::Wc3Reforged, scratch, io::WemStagingOptions{}, nullptr);
        INFO(staged.error);
        REQUIRE(staged.ok());
        CHECK(staged.document->models[0].nodes.size() == nodes + (lumps - own));
        CHECK(staged.document->models[0].physics.soft.empty());
    }
    // Game preview's: the host draws the body by its deform, on the document's
    // own nodes (P10).
    {
        io::WemStagingOptions options;
        options.expandSoft = false;
        wem::Document scratch;
        const io::WemStagingResult staged =
            io::PrepareWemExport(document, wem::ProfileId::Wc3Reforged, scratch, options, nullptr);
        REQUIRE(staged.ok());
        CHECK(staged.document->models[0].nodes.size() == nodes);
        CHECK(staged.document->models[0].physics.soft.size() == 1u);
    }
    // The document itself is never touched.
    CHECK(document.models[0].nodes.size() == nodes);
    CHECK(document.models[0].physics.soft.size() == 1u);
    // Written, and read back: the bones are in the file.
    {
        const io::MdxExportResult file = io::ConvertWemToMdx(document, io::MdxExportOptions{});
        INFO(file.error);
        REQUIRE(file.model.has_value());
        wem::Result<wem::Document> back = wem::MdxConverter().fromMdx(*file.model);
        REQUIRE(back.ok());
        u32 bones = 0;
        for (const wem::Node& node : back.value->models[0].nodes.nodes)
            bones += node.kind == wem::NodeKind::Bone ? 1 : 0;
        CHECK(bones == nodes + (lumps - own));
    }
}

// ============================================================================
// S5: Jiggle in the tool.
// ============================================================================

namespace {

wem::SoftPoseAt ExactPose(const wem::Document& document, u32 clip) {
    return [&document, clip](f32 seconds, std::vector<Matrix44f>& skin) {
        const wem::Animator animator(document, 0);
        wem::Mix mix;
        mix.plays.push_back(wem::Play{clip, seconds, 1.0f, false});
        wem::Pose pose;
        animator.evaluate(mix, pose);
        skin = std::move(pose.skinning);
    };
}

bool SameDepartures(std::span<const wem::Transform> a, std::span<const wem::Transform> b) {
    if (a.size() != b.size())
        return false;
    for (usize i = 0; i < a.size(); ++i)
        if ((a[i].translation - b[i].translation).length() > 1e-7f || (a[i].scale - b[i].scale).length() > 1e-7f ||
            std::abs(a[i].rotation.dot(b[i].rotation)) < 1.0f - 1e-7f)
            return false;
    return true;
}

} // namespace

TEST_CASE("G-S3 the tool shows a Jiggle from its run over the whole clip, and a slider runs the swing alone",
          "[soft][edits][jiggle]") {
    wem::Document document = Figure();
    u32 made = 0, effect = 0;
    REQUIRE(!edit::MakeSoft(document, 0, wem::ProfileId::Wc3Reforged, Upper(document.models[0]), {}, &made).empty());
    const u32 clip = 1; // Walk.
    const std::vector<Matrix44f> rest(document.models[0].nodes.size(), Matrix44f::identity());
    const wem::SoftPoseAt poseAt = ExactPose(document, clip);

    edit::SoftPreview preview;
    preview.Ensure(document, 0, 1);
    preview.Step(rest, wem::SoftClock{clip, 0.4f}, poseAt, 1);
    // No Jiggle: nothing swings, and the playhead's step is what is shown.
    preview.Swing(document, 0, clip, poseAt, 1);
    CHECK(!preview.Swings());
    CHECK(preview.RunOf(made) == nullptr);
    CHECK(SameDepartures(preview.At(0.4f), preview.Departures()));

    // One Jiggle a body, on in every animation as it is added.
    REQUIRE(!edit::AddSoftEffect(document, 0, made, wem::SoftEffectKind::Jiggle, &effect).empty());
    CHECK(edit::AddSoftEffect(document, 0, made, wem::SoftEffectKind::Jiggle, nullptr).empty());
    const auto record = [&]() -> wem::SoftEffect& { return *document.models[0].physics.softBody(made)->effect(effect); };
    CHECK(record().everywhere);
    CHECK(edit::SoftJiggleOf(*document.models[0].physics.softBody(made)) == &record());

    preview.Ensure(document, 0, 2);
    preview.Step(rest, wem::SoftClock{clip, 0.4f}, poseAt, 2);
    // A step alone has no memory, so it does not swing.
    CHECK(!preview.Moved());
    preview.Swing(document, 0, clip, poseAt, 2);
    REQUIRE(preview.Swings());
    const wem::SoftRun* run = preview.RunOf(made);
    REQUIRE(run != nullptr);
    // By the steps a bake of the clip takes.
    f32 dt = 0.0f;
    CHECK(run->steps == wem::BakeStepsOf(document, clip, dt));
    CHECK(run->dt == Approx(dt));
    CHECK(run->swing.seam < 1e-5f);
    const std::vector<wem::Transform> shown(preview.At(0.4f).begin(), preview.At(0.4f).end());
    CHECK(!SameDepartures(shown, preview.Departures()));
    // On a step it is the run's own; between two, between them.
    const u32 at = 12;
    const std::span<const wem::Transform> onStep = preview.At(static_cast<f32>(at) * run->dt);
    CHECK(SameDepartures(onStep, std::span<const wem::Transform>(run->at(at), run->lumps)));
    const std::vector<wem::Transform> low(run->at(at), run->at(at) + run->lumps);
    const std::span<const wem::Transform> half = preview.At((static_cast<f32>(at) + 0.5f) * run->dt);
    for (u32 k = 0; k < run->lumps; ++k)
        CHECK((half[k].translation - (low[k].translation + run->at(at + 1)[k].translation) * 0.5f).length() < 1e-5f);
    // The same stamp runs nothing again.
    const wem::SoftRun* before = preview.RunOf(made);
    preview.Swing(document, 0, clip, poseAt, 2);
    CHECK(preview.RunOf(made) == before);

    // A slider of the Jiggle, held: the swing changes with it under the same key.
    const f32 was = run->at(at)[0].translation.length();
    record().jiggle->looseness = 4.0f;
    preview.Swing(document, 0, clip, poseAt, 3, true);
    REQUIRE(preview.RunOf(made) != nullptr);
    CHECK(preview.RunOf(made)->at(at)[0].translation.length() != was);
    // One that is in the body's ways of swinging leaves the swing as it
    // stands while it is held, and takes it when it is let go.
    const std::vector<wem::Transform> loose(preview.At(0.4f).begin(), preview.At(0.4f).end());
    record().jiggle->holdShape = 0.05f;
    preview.Swing(document, 0, clip, poseAt, 4, true);
    CHECK(preview.Swings());
    CHECK(SameDepartures(preview.At(0.4f), loose));
    preview.Swing(document, 0, clip, poseAt, 5, false);
    CHECK(!SameDepartures(preview.At(0.4f), loose));

    // Switched off, it stops; in a clip no span of it reaches, too.
    record().enabled = false;
    preview.Swing(document, 0, clip, poseAt, 6);
    CHECK(!preview.Swings());
    record().enabled = true;
    record().everywhere = false;
    preview.Swing(document, 0, clip, poseAt, 7);
    CHECK(!preview.Swings());
}

TEST_CASE("G-S3 the tool's run over the clip is found on a worker: the same run, a job late, under a cap",
          "[soft][edits][jiggle]") {
    wem::Document document = Figure();
    u32 made = 0, effect = 0;
    REQUIRE(!edit::MakeSoft(document, 0, wem::ProfileId::Wc3Reforged, Upper(document.models[0]), {}, &made).empty());
    REQUIRE(!edit::AddSoftEffect(document, 0, made, wem::SoftEffectKind::Jiggle, &effect).empty());
    const auto record = [&]() -> wem::SoftEffect& { return *document.models[0].physics.softBody(made)->effect(effect); };
    const u32 clip = 1; // Walk.
    const std::vector<Matrix44f> rest(document.models[0].nodes.size(), Matrix44f::identity());
    const wem::SoftPoseAt poseAt = ExactPose(document, clip);
    const auto at = [](edit::SoftPreview& preview) {
        const std::span<const wem::Transform> shown = preview.At(0.4f);
        return std::vector<wem::Transform>(shown.begin(), shown.end());
    };
    const auto begin = [&](edit::SoftPreview& preview) {
        preview.Ensure(document, 0, 1);
        preview.Step(rest, wem::SoftClock{clip, 0.4f}, poseAt, 1);
    };

    // In place, which is what the worker must come to.
    edit::SoftPreview inPlace;
    begin(inPlace);
    inPlace.Swing(document, 0, clip, poseAt, 1);
    REQUIRE(inPlace.Swings());
    const std::vector<wem::Transform> first = at(inPlace);
    CHECK(inPlace.Kept() > 0u);

    // Under a cap of nothing, what throws the swing is let go once it is found.
    edit::SoftPreview capped;
    capped.SetKeep(0);
    begin(capped);
    capped.Swing(document, 0, clip, poseAt, 1);
    CHECK(capped.Kept() == 0u);
    CHECK(SameDepartures(at(capped), first));

    // Asked of the worker, the frame is not held: the step alone until it
    // lands. The frame that first sees an edit asks nothing yet: a stroke
    // writes one a frame.
    edit::SoftPreview preview;
    begin(preview);
    preview.SwingAside(document, 0, clip, 1);
    CHECK(!preview.Solving());
    preview.SwingAside(document, 0, clip, 1);
    CHECK(preview.Solving());
    CHECK(!preview.Swings());
    CHECK(SameDepartures(at(preview), preview.Departures()));
    preview.WaitSwing(document, 0, clip, 1);
    CHECK(!preview.Solving());
    REQUIRE(preview.Swings());
    CHECK(SameDepartures(at(preview), first));
    // What throws the swing stays with the worker.
    CHECK(preview.Kept() == 0u);
    // Nothing moved: nothing is asked again.
    preview.SwingAside(document, 0, clip, 1);
    CHECK(!preview.Solving());

    // A slider of the Jiggle: the run there is is shown until the next lands.
    record().jiggle->looseness = 4.0f;
    inPlace.Swing(document, 0, clip, poseAt, 2, true);
    const std::vector<wem::Transform> loose = at(inPlace);
    REQUIRE(!SameDepartures(loose, first));
    preview.SwingAside(document, 0, clip, 2, true);
    CHECK(preview.Solving());
    CHECK(SameDepartures(at(preview), first));
    preview.WaitSwing(document, 0, clip, 2, true);
    CHECK(SameDepartures(at(preview), loose));
    // With nothing kept, the slider finds what throws the swing again.
    capped.Swing(document, 0, clip, poseAt, 2, true);
    CHECK(capped.Kept() == 0u);
    CHECK(SameDepartures(at(capped), loose));

    // Another clip: the run is not this one's, so the body is shown without.
    // And back before that job is done: it is stopped, and this clip's found.
    preview.SwingAside(document, 0, 0, 3);
    CHECK(!preview.Swings());
    preview.SwingAside(document, 0, clip, 4);
    preview.WaitSwing(document, 0, clip, 4);
    REQUIRE(preview.Swings());
    CHECK(SameDepartures(at(preview), loose));
}

TEST_CASE("G-S3 Swings is by the rig's roles at first, kept by a remake, and one entry to change",
          "[soft][edits][jiggle]") {
    wem::Document figure = Figure();
    // The tip, which the body uses as it is, said to be a hand.
    figure.models[0].nodes.nodes[2].rig.role = wem::RigRole::End;
    figure.models[0].nodes.nodes[2].rig.source = wem::RigSource::You;
    edit::EditSession session{figure, wem::ProfileId::Wc3Reforged};
    u32 made = 0;
    REQUIRE(session.Commit(edit::MakeSoft(session.Document(), 0, wem::ProfileId::Wc3Reforged,
                                          Upper(session.Document().models[0]), {}, &made)));
    const auto body = [&]() -> const wem::SoftBody& { return *session.Document().models[0].physics.softBody(made); };
    const auto tip = [&]() -> const wem::SoftLump& {
        for (const wem::SoftLump& lump : body().lumps)
            if (lump.kind == wem::SoftLumpKind::Bone)
                return lump;
        return body().lumps.front();
    };
    REQUIRE(tip().kind == wem::SoftLumpKind::Bone);
    // A hand stays with the animation; a copy always swings.
    CHECK(!tip().swings);
    for (const wem::SoftLump& lump : body().lumps)
        if (lump.kind != wem::SoftLumpKind::Bone)
            CHECK(lump.swings);
    u32 bones = 0, swinging = 0;
    edit::SoftSwingCount(body(), bones, swinging);
    CHECK(bones == 1u);
    CHECK(swinging == 0u);
    // At its default already.
    CHECK(edit::ResetSoftSwings(session.Document(), 0, made).empty());

    const u32 node = tip().node;
    const std::vector<u8> before = wem::ReflectBytes(session.Document());
    REQUIRE(session.Commit(edit::SetSoftSwings(session.Document(), 0, made, {&node, 1}, true)));
    CHECK(tip().swings);
    // One entry.
    REQUIRE(session.Undo());
    CHECK(wem::ReflectBytes(session.Document()) == before);
    REQUIRE(session.Redo());
    CHECK(tip().swings);
    // Said again, and of a bone the body copies: nothing to do.
    CHECK(edit::SetSoftSwings(session.Document(), 0, made, {&node, 1}, true).empty());
    const u32 copied = 0;
    CHECK(edit::SetSoftSwings(session.Document(), 0, made, {&copied, 1}, false).empty());
    // A remake keeps what was said; the default puts it back.
    wem::SoftBody settings = body();
    settings.blend = 0.25f;
    REQUIRE(session.Commit(edit::RemakeSoft(session.Document(), 0, wem::ProfileId::Wc3Reforged, settings)));
    REQUIRE(tip().kind == wem::SoftLumpKind::Bone);
    CHECK(tip().swings);
    REQUIRE(session.Commit(edit::ResetSoftSwings(session.Document(), 0, made)));
    CHECK(!tip().swings);
    // With lumps on the surface the tip carries some, and is copied: no bone
    // of the body is left to say it of, and a copy always swings.
    settings = body();
    settings.detail = 4;
    REQUIRE(session.Commit(edit::RemakeSoft(session.Document(), 0, wem::ProfileId::Wc3Reforged, settings)));
    for (const wem::SoftLump& lump : body().lumps) {
        CHECK(lump.kind != wem::SoftLumpKind::Bone);
        CHECK(lump.swings);
    }
    edit::SoftSwingCount(body(), bones, swinging);
    CHECK(bones == 0u);
}

TEST_CASE("G-S3 a baked Jiggle: its record, what Animations draws, and its Problems rows", "[soft][edits][jiggle][bake]") {
    edit::EditSession session{Figure(), wem::ProfileId::Wc3Reforged};
    const u32 stand = ClipNamed(session.Document(), "Stand");
    u32 made = 0, effect = 0;
    edit::SoftMakeOptions options;
    options.copyAll = true;
    REQUIRE(session.Commit(edit::MakeSoft(session.Document(), 0, wem::ProfileId::Wc3Reforged,
                                          Upper(session.Document().models[0]), options, &made)));
    REQUIRE(session.Commit(edit::AddSoftEffect(session.Document(), 0, made, wem::SoftEffectKind::Jiggle, &effect)));
    const auto row = [&](edit::ProblemKind kind) -> std::optional<edit::PhysicsProblem> {
        for (const edit::PhysicsProblem& found : edit::FindSoftProblems(session.Document(), 0, wem::ProfileId::Wc3Reforged))
            if (found.kind == kind)
                return found;
        return std::nullopt;
    };
    // On in every animation: each needs the bake.
    CHECK(edit::SoftActsIn(session.Document(), 0, stand));
    CHECK(edit::SoftBakeStateOf(session.Document(), 0, stand) == edit::SoftBakeState::Unbaked);
    REQUIRE(row(edit::ProblemKind::SoftUnbaked));
    CHECK(!row(edit::ProblemKind::SoftPushLimited));
    CHECK(!row(edit::ProblemKind::SoftMovingAtEnd));

    // What the tool shows before the bake is what the bake then keys.
    edit::SoftPreview preview;
    const wem::SoftPoseAt poseAt = ExactPose(session.Document(), stand);
    preview.Ensure(session.Document(), 0, 1);
    const std::vector<Matrix44f> rest(session.Document().models[0].nodes.size(), Matrix44f::identity());
    preview.Step(rest, wem::SoftClock{stand, 0.0f}, poseAt, 1);
    preview.Swing(session.Document(), 0, stand, poseAt, 1);
    REQUIRE(preview.RunOf(made) != nullptr);
    const wem::SoftRun shown = *preview.RunOf(made);

    const edit::BakeWorker::Outcome done = BakeThrough(session, {stand});
    REQUIRE(done.reports.size() == 1u);
    REQUIRE(done.reports[0].soft.size() == 1u);
    CHECK(done.reports[0].soft[0].keys > 0u);
    REQUIRE(wem::ClipKeysSoftLumps(session.Document(), stand));
    const wem::PhysicsBake& baked = *session.Document().clips[stand].physics->baked;
    REQUIRE(baked.softPush.size() == 1u);
    REQUIRE(baked.softAtEnd.size() == 1u);
    CHECK(baked.softPush[0] > 0.0f);
    const f32 size = wem::SoftRig(session.Document().models[0], made).points().size;
    f32 apart = 0.0f, swung = 0.0f;
    for (u32 i = 0; i <= shown.steps; ++i) {
        const std::vector<wem::Transform> keyed =
            wem::SoftDeparturesAt(session.Document(), 0, stand, static_cast<f32>(i) * shown.dt);
        for (u32 k = 0; k < shown.lumps && k < keyed.size(); ++k) {
            apart = std::max(apart, (keyed[k].translation - shown.at(i)[k].translation).length());
            swung = std::max(swung, shown.at(i)[k].translation.length());
        }
    }
    CHECK(swung > 1e-3f * size);
    CHECK(apart < 0.25f * swung);

    // The rows read the bakes' records: a push that met its ceiling, and a
    // clip played once that ends still swinging.
    {
        wem::Document& document = session.Document();
        document.clips[stand].physics->baked->softPush[0] = 1.6f;
        document.clips[stand].physics->baked->softAtEnd[0] = 0.4f;
    }
    const std::optional<edit::PhysicsProblem> limited = row(edit::ProblemKind::SoftPushLimited);
    REQUIRE(limited);
    CHECK(limited->severity == wem::Severity::Info);
    CHECK(limited->soft == made);
    // A loop has no end to be moving at.
    CHECK(!row(edit::ProblemKind::SoftMovingAtEnd));
    session.Document().clips[stand].looping = false;
    const std::optional<edit::PhysicsProblem> moving = row(edit::ProblemKind::SoftMovingAtEnd);
    REQUIRE(moving);
    CHECK(moving->severity == wem::Severity::Warning);
    for (const edit::ProblemKind kind : {edit::ProblemKind::SoftPushLimited, edit::ProblemKind::SoftMovingAtEnd,
                                         edit::ProblemKind::SoftAndSpring})
        CHECK(edit::ProblemKindKey(kind) != nullptr);
}

TEST_CASE("G-S3 a bone a Spring carries that a soft body moves as well has a row", "[soft][edits][jiggle]") {
    wem::Document document = Figure();
    u32 made = 0;
    REQUIRE(!edit::MakeSoft(document, 0, wem::ProfileId::Wc3Reforged, Upper(document.models[0]), {}, &made).empty());
    const auto sprung = [&] {
        for (const edit::PhysicsProblem& found : edit::FindSoftProblems(document, 0, wem::ProfileId::Wc3Reforged))
            if (found.kind == edit::ProblemKind::SoftAndSpring)
                return true;
        return false;
    };
    wem::PoseStage stage;
    stage.id = 1;
    stage.name = "Tail";
    stage.kind = wem::StageKind::Spring;
    stage.driven = {2};
    document.models[0].poseStages.push_back(stage);
    // With no effect the body moves nothing.
    CHECK(!sprung());
    REQUIRE(!edit::AddSoftEffect(document, 0, made, wem::SoftEffectKind::Jiggle, nullptr).empty());
    CHECK(sprung());
    // A copy is the body's own: the bone is the Spring's alone.
    document.models[0].poseStages[0].driven = {0};
    CHECK(!sprung());
}

// ============================================================================
// S6: Blobify, Melt and Ripple in the tool.
// ============================================================================

TEST_CASE("G-S2 a Melt is placed and not on everywhere, and a Ripple too short for its lumps has a row",
          "[soft][edits]") {
    edit::EditSession session{Figure(), wem::ProfileId::Wc3Reforged};
    u32 made = 0, melt = 0, ripple = 0, blob = 0;
    edit::SoftMakeOptions options;
    options.detail = 6;
    REQUIRE(session.Commit(edit::MakeSoft(session.Document(), 0, wem::ProfileId::Wc3Reforged,
                                          Upper(session.Document().models[0]), options, &made)));
    const auto body = [&]() -> const wem::SoftBody& { return *session.Document().models[0].physics.softBody(made); };
    REQUIRE(session.Commit(edit::AddSoftEffect(session.Document(), 0, made, wem::SoftEffectKind::Melt, &melt)));
    REQUIRE(session.Commit(edit::AddSoftEffect(session.Document(), 0, made, wem::SoftEffectKind::Ripple, &ripple)));
    REQUIRE(session.Commit(edit::AddSoftEffect(session.Document(), 0, made, wem::SoftEffectKind::Blobify, &blob)));
    // Its span is a progress: it has no everywhere to stand on.
    CHECK(edit::SoftReadsProgress(*body().effect(melt)));
    CHECK(!edit::SoftReadsProgress(*body().effect(ripple)));
    CHECK(!edit::SoftReadsProgress(*body().effect(blob)));
    // With lumps spread over the body, the Ripple runs along its surface.
    REQUIRE(body().effect(ripple)->ripple.has_value());
    CHECK(body().effect(ripple)->ripple->along == wem::SoftAlong::Surface);

    const auto row = [&](edit::ProblemKind kind) -> std::optional<edit::PhysicsProblem> {
        for (const edit::PhysicsProblem& found : edit::FindSoftProblems(session.Document(), 0, wem::ProfileId::Wc3Reforged))
            if (found.kind == kind)
                return found;
        return std::nullopt;
    };
    // A wavelength of a region is five lumps to the nine the body has: no row.
    CHECK(!row(edit::ProblemKind::SoftWaveDetail));
    {
        wem::SoftEffect value = *body().effect(ripple);
        value.ripple->wavelength = 0.5f;
        REQUIRE(session.Commit(edit::SetSoftEffect(session.Document(), 0, made, value)));
    }
    const std::optional<edit::PhysicsProblem> shortWave = row(edit::ProblemKind::SoftWaveDetail);
    REQUIRE(shortWave);
    CHECK(shortWave->fix == edit::ProblemFix::SoftDetail);
    CHECK(shortWave->subject.find("Ripple") != std::string::npos);
    // Along the bones it is the lumps' own scale: nothing for them to draw.
    {
        wem::SoftEffect value = *body().effect(ripple);
        value.ripple->along = wem::SoftAlong::Bones;
        REQUIRE(session.Commit(edit::SetSoftEffect(session.Document(), 0, made, value)));
    }
    CHECK(!row(edit::ProblemKind::SoftWaveDetail));

    // Placed over a clip and baked, the Melt is in the clip's keys.
    const u32 stand = ClipNamed(session.Document(), "Stand");
    const wem::SoftSpan span{0.1f, 0.9f, 0.0f, 0.0f};
    REQUIRE(session.Commit(edit::SetSoftSpansIn(session.Document(), 0, {stand}, made, melt, {&span, 1})));
    CHECK(edit::SoftActsIn(session.Document(), 0, stand));
    const edit::BakeWorker::Outcome done = BakeThrough(session, {stand});
    REQUIRE(done.reports.size() == 1u);
    REQUIRE(done.reports[0].soft.size() == 1u);
    CHECK(done.reports[0].soft[0].keys > 0u);
    CHECK(edit::SoftBakeStateOf(session.Document(), 0, stand) == edit::SoftBakeState::Baked);
}

// ============================================================================
// S8: the lumps made real bones.
// ============================================================================

TEST_CASE("G-S6 Make the lumps real bones: the model plays as the soft body drew it, as one entry",
          "[soft][edits][bake]") {
    edit::EditSession session{Figure(), wem::ProfileId::Wc3Reforged};
    const u32 stand = ClipNamed(session.Document(), "Stand"), walk = ClipNamed(session.Document(), "Walk");
    // A model with no soft body has nothing to make.
    CHECK(edit::SoftToBones(session.Document(), 0, wem::ProfileId::Wc3Reforged).empty());
    u32 made = 0, effect = 0;
    edit::SoftMakeOptions options;
    options.detail = 6;
    REQUIRE(session.Commit(edit::MakeSoft(session.Document(), 0, wem::ProfileId::Wc3Reforged,
                                          Upper(session.Document().models[0]), options, &made)));
    REQUIRE(session.Commit(edit::AddSoftEffect(session.Document(), 0, made, wem::SoftEffectKind::Inflate, &effect)));
    const wem::SoftSpan span{0.2f, 0.8f, 0.1f, 0.1f};
    REQUIRE(session.Commit(edit::SetSoftSpansIn(session.Document(), 0, {stand, walk}, made, effect, {&span, 1})));
    BakeThrough(session, {stand});

    // What the soft body draws, in the baked clip and at rest.
    const auto skinAt = [&](const wem::Document& document, u32 clip, f32 seconds) {
        const wem::Animator animator(document, 0);
        wem::Mix mix;
        mix.plays.push_back(wem::Play{clip, seconds, 1.0f, false});
        wem::Pose pose;
        animator.evaluate(mix, pose);
        return pose.skinning;
    };
    const wem::Document soft = session.Document();
    const wem::SoftDeformer deformer(soft.models[0]);
    const auto drawn = [&](f32 seconds) {
        return deformer.positions(0, deformer.palette(skinAt(soft, stand, seconds),
                                                      wem::SoftDeparturesAt(soft, 0, stand, seconds)));
    };
    const u32 nodes = soft.models[0].nodes.size();
    const wem::SoftBody& body = *soft.models[0].physics.softBody(made);
    u32 lumps = 0;
    for (const wem::SoftLump& lump : body.lumps)
        lumps += lump.kind != wem::SoftLumpKind::Bone ? 1 : 0;

    const std::vector<u8> before = wem::ReflectBytes(session.Document());
    edit::SoftBonesReport report;
    REQUIRE(session.Commit(edit::SoftToBones(session.Document(), 0, wem::ProfileId::Wc3Reforged, &report)));
    const wem::Document& bones = session.Document();
    CHECK(report.bodies == 1u);
    CHECK(report.bones == lumps);
    CHECK(report.keys > 0u);
    // Walk had the effect and no bake: said, and lost.
    CHECK(report.unbaked == 1u);
    CHECK(bones.models[0].physics.soft.empty());
    CHECK(bones.models[0].nodes.size() == nodes + lumps);
    for (const wem::AnimChannel& channel : bones.models[0].animChannels.channels)
        CHECK(!wem::IsSoftChannel(channel.target.channel));
    CHECK(bones.models[0].meshes[0].attributes.get<u32>(geom::names::kSoftBody, geom::Domain::Vertex).empty());
    // Skinned by its bones alone, it is where the soft body had it.
    f32 apart = 0.0f, swelled = 0.0f;
    for (const f32 seconds : {0.0f, 0.3f, 0.5f, 0.7f, 1.0f}) {
        const std::vector<Vector3f> was = drawn(seconds);
        const std::vector<Vector3f> now =
            wem::skinning::DeformMesh(bones.models[0].meshes[0], skinAt(bones, stand, seconds));
        const std::vector<Vector3f> plain =
            wem::skinning::DeformMesh(soft.models[0].meshes[0], skinAt(soft, stand, seconds));
        REQUIRE(was.size() == now.size());
        for (usize v = 0; v < was.size(); ++v) {
            apart = std::max(apart, (was[v] - now[v]).length());
            swelled = std::max(swelled, (was[v] - plain[v]).length());
        }
    }
    CHECK(swelled > 0.01f);
    CHECK(apart < 3e-3f);
    CHECK_FALSE(wem::Validate(bones, wem::ValidateLevel::Structural).hasErrors());

    // One entry, and one way only by Undo.
    REQUIRE(session.Undo());
    CHECK(wem::ReflectBytes(session.Document()) == before);
    REQUIRE(session.Redo());
    CHECK(session.Document().models[0].physics.soft.empty());
}

TEST_CASE("G-S6 a body's bones with no parent have a row, and its Fix links each to the bone it shares skin with",
          "[soft][edits][link]") {
    const wem::ProfileId profile = wem::ProfileId::Wc3Reforged;
    const auto loose = [&](const wem::Document& document) -> std::optional<edit::PhysicsProblem> {
        for (const edit::PhysicsProblem& found : edit::FindSoftProblems(document, 0, profile))
            if (found.kind == edit::ProblemKind::SoftParentless)
                return found;
        return std::nullopt;
    };
    const u32 tube = 0;
    u32 made = 0;
    {
        // The whole tube rides the root, which has no parent: it is the trunk, and nothing hangs loose.
        wem::Document whole = Figure();
        REQUIRE(!edit::MakeSoft(whole, 0, profile, edit::SoftRegionOfMeshes(whole.models[0], {&tube, 1}), {}, &made)
                     .empty());
        CHECK(edit::PlanSoftLinks(whole, 0, made).empty());
        CHECK(!loose(whole));
        CHECK(edit::LinkSoftParentless(whole, 0, made).empty());
    }
    CHECK(edit::ProblemKindKey(edit::ProblemKind::SoftParentless) != nullptr);

    // A flat rig: the tip hangs from the model, as the root does.
    wem::Document flat = Figure();
    flat.models[0].nodes.nodes[2].parent = wem::kInvalidNode;
    flat.models[0].nodes.nodes[2].local.translation = flat.models[0].nodes.nodes[2].pivot;
    edit::EditSession session{std::move(flat), profile};
    REQUIRE(session.Commit(edit::MakeSoft(session.Document(), 0, profile,
                                          edit::SoftRegionOfMeshes(session.Document().models[0], {&tube, 1}), {},
                                          &made)));
    // b0 and b1 carry two thirds of the tube: the trunk. b2 is loose, and shares its skin with b1.
    const std::vector<edit::SoftLinkPlan> plan = edit::PlanSoftLinks(session.Document(), 0, made);
    REQUIRE(plan.size() == 1u);
    CHECK(plan[0].bone == 2u);
    CHECK(plan[0].to == 1u);
    CHECK(plan[0].shared > 0.05f);
    CHECK(plan[0].shared < 0.5f);
    const std::optional<edit::PhysicsProblem> row = loose(session.Document());
    REQUIRE(row);
    CHECK(row->severity == wem::Severity::Info);
    CHECK(row->fix == edit::ProblemFix::SoftLink);
    CHECK(row->subject.find("1") != std::string::npos);
    CHECK(edit::StageFix(row->fix));
    // It is no physics entry's to fix.
    CHECK(edit::FixProblem(session.Document(), 0, *row).empty());

    // How the model plays, before any link.
    const auto poseAt = [&](f32 seconds) {
        const wem::Animator animator(session.Document(), 0);
        wem::Mix mix;
        mix.plays.push_back(wem::Play{0, seconds, 1.0f, false});
        wem::Pose pose;
        animator.evaluate(mix, pose);
        return pose.skinning;
    };
    const std::vector<Matrix44f> was = poseAt(0.5f);
    const std::vector<u8> unlinked = wem::ReflectBytes(session.Document());

    // The Fix: one Link stage, b2 reading b1, its source off. One entry.
    REQUIRE(session.Commit(edit::FixStageProblem(session.Document(), 0, *row, "Link")));
    const wem::Model& model = session.Document().models[0];
    REQUIRE(model.poseStages.size() == 1u);
    const wem::PoseStage& stage = model.poseStages[0];
    CHECK(stage.kind == wem::StageKind::Link);
    CHECK(stage.driven == std::vector<u32>{2});
    REQUIRE(stage.sources.size() == 1u);
    CHECK(stage.sources[0].node == 1u);
    CHECK(stage.sources[0].weight == 0.0f);
    CHECK(stage.name.rfind("Link", 0) == 0);
    // Off, it changes nothing a clip plays.
    const std::vector<Matrix44f> now = poseAt(0.5f);
    REQUIRE(now.size() == was.size());
    for (usize n = 0; n < now.size(); ++n)
        for (int r = 0; r < 4; ++r)
            for (int c = 0; c < 4; ++c)
                CHECK(now[n].data[r][c] == Approx(was[n].data[r][c]).margin(1e-6));
    // Linked, the bone is loose no longer: no row, and nothing more to link.
    CHECK(!loose(session.Document()));
    CHECK(edit::PlanSoftLinks(session.Document(), 0, made).empty());
    CHECK(edit::LinkSoftParentless(session.Document(), 0, made).empty());

    const std::vector<u8> linked = wem::ReflectBytes(session.Document());
    REQUIRE(session.Undo());
    CHECK(wem::ReflectBytes(session.Document()) == unlinked);
    CHECK(loose(session.Document()));
    REQUIRE(session.Redo());
    CHECK(wem::ReflectBytes(session.Document()) == linked);

    // Every bone loose, and the tube without the rings between z = 2 and 3.2:
    // the tip carries the most and is the trunk, and the middle shares three
    // times the skin with the root that it does with the tip. The links still
    // go from the trunk outward, the root to the middle only once the middle
    // reaches the tip, so no two bones are linked to each other.
    {
        wem::Document loosest = Figure();
        for (const u32 n : {1u, 2u}) {
            loosest.models[0].nodes.nodes[n].parent = wem::kInvalidNode;
            loosest.models[0].nodes.nodes[n].local.translation = loosest.models[0].nodes.nodes[n].pivot;
        }
        wem::SoftMeshPoints parted;
        parted.mesh = 0;
        const auto at =
            loosest.models[0].meshes[0].attributes.get<Vector3f>(geom::names::kPosition, geom::Domain::Vertex);
        for (u32 v = 0; v < at.size(); ++v)
            if (at[v].z < 2.2f || at[v].z > 3.2f)
                parted.vertices.push_back(v);
        u32 id = 0;
        REQUIRE(!edit::MakeSoft(loosest, 0, profile, {&parted, 1}, {}, &id).empty());
        const std::vector<edit::SoftLinkPlan> outward = edit::PlanSoftLinks(loosest, 0, id);
        REQUIRE(outward.size() == 2u);
        CHECK(outward[0].bone == 0u);
        CHECK(outward[0].to == 1u);
        CHECK(outward[1].bone == 1u);
        CHECK(outward[1].to == 2u);
        CHECK(outward[0].shared > 2.0f * outward[1].shared);
        u32 added = 0;
        REQUIRE(!edit::LinkSoftParentless(loosest, 0, id, "Link", &added).empty());
        CHECK(added == 2u);
        CHECK(loosest.models[0].poseStages.size() == 2u);
    }
}

TEST_CASE("G-S7 a Drip comes with its strands as one entry, builds them again, and takes them when it goes",
          "[soft][edits][drip]") {
    edit::EditSession session{Figure(), wem::ProfileId::Wc3Reforged};
    const wem::ProfileId profile = wem::ProfileId::Wc3Reforged;
    const u32 stand = ClipNamed(session.Document(), "Stand");
    u32 made = 0;
    edit::SoftMakeOptions options;
    options.detail = 6;
    REQUIRE(session.Commit(
        edit::MakeSoft(session.Document(), 0, profile, Upper(session.Document().models[0]), options, &made)));
    const auto model = [&]() -> const wem::Model& { return session.Document().models[0]; };
    const auto body = [&]() -> const wem::SoftBody& { return *model().physics.softBody(made); };
    const auto drip = [&]() -> const wem::SoftDrip& { return *edit::SoftDripOf(body())->drip; };
    const u32 nodes = model().nodes.size();
    const usize meshes = model().meshes.size();
    u32 usedBefore = 0, swingingBefore = 0;
    edit::SoftSwingCount(body(), usedBefore, swingingBefore);
    const std::vector<u8> plain = wem::ReflectBytes(session.Document());

    // A physics entry holds no bone and no mesh: the kind has its own edit.
    u32 effect = 0;
    CHECK(edit::AddSoftEffect(session.Document(), 0, made, wem::SoftEffectKind::Drip, &effect).empty());
    wem::SoftEffect asked = wem::DefaultSoftEffect(wem::SoftEffectKind::Drip);
    asked.drip->sites = 3;
    asked.drip->toGround = false;
    asked.drip->length = 0.3f;
    asked.drip->stagger = 0.0f;
    asked.drip->speed = 4.0f;
    asked.drip->sway = 0.0f;
    edit::SoftDripReport report;
    REQUIRE(session.Commit(edit::AddSoftDrip(session.Document(), 0, profile, made, &effect, &report, &asked)));
    CHECK(report.strands == 3u);
    CHECK(report.bones == 9u);
    REQUIRE(edit::SoftDripOf(body()) != nullptr);
    CHECK(edit::SoftDripOf(body())->id == effect);
    CHECK(edit::SoftDripOf(body())->name == "Drip");
    CHECK(model().nodes.size() == nodes + 9u);
    REQUIRE(model().meshes.size() == meshes + 1u);
    CHECK(body().drips == meshes);
    CHECK(model().meshes[meshes].name == body().name + " Drips");
    // One a body.
    CHECK(edit::AddSoftDrip(session.Document(), 0, profile, made, nullptr).empty());

    // A strand's bones are its Drip's to pose: none swings, none is Swings' to
    // list, and none took a lump of the body's surface.
    const auto strandLumps = [&] {
        u32 count = 0;
        for (const wem::SoftLump& lump : body().lumps) {
            if (lump.kind == wem::SoftLumpKind::Surface) {
                CHECK(!edit::SoftIsStrandBone(body(), lump.carrier));
                continue;
            }
            if (edit::SoftIsStrandBone(body(), lump.node)) {
                ++count;
                CHECK(!lump.swings);
            }
        }
        return count;
    };
    CHECK(strandLumps() == 9u);
    u32 used = 0, swinging = 0;
    edit::SoftSwingCount(body(), used, swinging);
    CHECK(used == usedBefore);
    CHECK(swinging == swingingBefore);
    const u32 strandTip = drip().strandNodes[2];
    CHECK(edit::SetSoftSwings(session.Document(), 0, made, {&strandTip, 1}, true).empty());

    // One entry.
    const std::vector<u8> dripped = wem::ReflectBytes(session.Document());
    REQUIRE(session.Undo());
    CHECK(wem::ReflectBytes(session.Document()) == plain);
    REQUIRE(session.Redo());
    CHECK(wem::ReflectBytes(session.Document()) == dripped);

    // Placed in the Stand: each strand hangs its length under its site, its swollen end past that.
    const wem::SoftSpan whole{0.0f, session.Document().clips[stand].duration, 0.0f, 0.0f};
    REQUIRE(session.Commit(edit::SetSoftSpansIn(session.Document(), 0, {stand}, made, effect, {&whole, 1})));
    {
        const wem::Document& document = session.Document();
        const wem::SoftStepper stepper(document, 0, made);
        const wem::SoftPoseAt poseAt = ExactPose(document, stand);
        std::vector<Matrix44f> skin;
        poseAt(0.5f, skin);
        wem::SoftStepResult out;
        stepper.step(skin, wem::SoftClock{stand, 0.5f}, poseAt, out);
        const wem::SoftDeformer deformer(document.models[0]);
        const std::vector<Vector3f> at = deformer.positions(body().drips, deformer.palette(skin, out.departures));
        REQUIRE(at.size() == 3u * 25u);
        f32 high = -1e9f, low = 1e9f;
        for (u32 v = 0; v < 25; ++v) {
            high = std::max(high, at[v].z);
            low = std::min(low, at[v].z);
        }
        const f32 size = stepper.rig().points().size;
        CHECK(high - low == Approx(0.3f * size + drip().strandWidth[0] * drip().tip).epsilon(0.05));
    }

    // With strands standing, neither the effect nor the body goes as a physics entry.
    CHECK(edit::RemoveSoft(session.Document(), 0, made).empty());
    CHECK(edit::RemoveSoftEffect(session.Document(), 0, made, effect).empty());

    // A Remake of the body leaves the strands wholly soft, and its Drip's.
    wem::SoftBody settings = body();
    settings.blend = 0.3f;
    settings.detail = 9;
    REQUIRE(session.Commit(edit::RemakeSoft(session.Document(), 0, profile, settings)));
    {
        const auto softness =
            model().meshes[body().drips].attributes.get<f32>(geom::names::kSoftSoftness, geom::Domain::Vertex);
        REQUIRE(!softness.empty());
        CHECK(std::all_of(softness.begin(), softness.end(), [](f32 s) { return s == 1.0f; }));
        CHECK(strandLumps() == 9u);
    }

    // A setting that shapes the strands asks for them again; one that does not, does not.
    wem::SoftEffect value = *edit::SoftDripOf(body());
    value.drip->speed = 1.0f;
    CHECK(!edit::SoftDripNeedsStrands(*edit::SoftDripOf(body()), value));
    value.drip->thickness = 2.0f * value.drip->thickness;
    CHECK(edit::SoftDripNeedsStrands(*edit::SoftDripOf(body()), value));
    const f32 width = drip().strandWidth[0];
    // What is built is not a setting: a value that names other strands is not believed.
    value.drip->strandNodes = {0, 1, 2};
    value.drip->strandAt = {Vector3f{0, 0, 0}};
    value.drip->strandWidth = {1.0f};
    REQUIRE(session.Commit(edit::SetSoftEffect(session.Document(), 0, made, value)));
    CHECK(drip().strandNodes.size() == 9u);
    CHECK(drip().strandWidth[0] == width);
    REQUIRE(session.Commit(edit::RemakeSoftDrip(session.Document(), 0, profile, made, &report)));
    CHECK(report.strands == 3u);
    CHECK(report.unbaked == 0u);
    CHECK(drip().strandWidth[0] == Approx(2.0f * width));
    CHECK(model().nodes.size() == nodes + 9u);
    CHECK(model().meshes.size() == meshes + 1u);
    CHECK(strandLumps() == 9u);
    REQUIRE(session.Undo());
    CHECK(drip().strandWidth[0] == width);
    REQUIRE(session.Redo());
    CHECK_FALSE(wem::Validate(session.Document(), wem::ValidateLevel::Structural).hasErrors());

    // *Pinch off* is a bone and a ball more a strand: turning it on or off asks
    // for the strands again; how often it lets go does not.
    const auto pinchEvery = [&](f32 seconds) {
        wem::SoftEffect next = *edit::SoftDripOf(body());
        next.drip->pinchEvery = seconds;
        const bool asks = edit::SoftDripNeedsStrands(*edit::SoftDripOf(body()), next);
        REQUIRE(session.Commit(edit::SetSoftEffect(session.Document(), 0, made, next)));
        return asks;
    };
    CHECK(pinchEvery(2.0f));
    REQUIRE(session.Commit(edit::RemakeSoftDrip(session.Document(), 0, profile, made, &report)));
    CHECK(report.strands == 3u);
    CHECK(report.bones == 12u);
    REQUIRE(drip().dropNodes.size() == 3u);
    CHECK(model().nodes.size() == nodes + 12u);
    CHECK(model().meshes[body().drips].vertexCount() == 3u * (25u + 14u));
    // A droplet's bone is its strand's fourth: the Drip's to pose, and no lump's carrier.
    CHECK(strandLumps() == 12u);
    for (const u32 node : drip().dropNodes)
        CHECK(edit::SoftIsStrandBone(body(), node));
    CHECK_FALSE(wem::Validate(session.Document(), wem::ValidateLevel::Structural).hasErrors());
    CHECK(!pinchEvery(3.0f));
    {
        // What is built is not a setting.
        wem::SoftEffect bare = *edit::SoftDripOf(body());
        bare.drip->dropNodes.clear();
        bare.drip->speed = 2.0f;
        REQUIRE(session.Commit(edit::SetSoftEffect(session.Document(), 0, made, bare)));
        CHECK(drip().dropNodes.size() == 3u);
    }
    // Off, the droplets go with a remake; on again, they are back, and stay to the end of this case.
    CHECK(pinchEvery(0.0f));
    REQUIRE(session.Commit(edit::RemakeSoftDrip(session.Document(), 0, profile, made, &report)));
    CHECK(report.bones == 9u);
    CHECK(drip().dropNodes.empty());
    CHECK(model().nodes.size() == nodes + 9u);
    CHECK(pinchEvery(2.0f));
    REQUIRE(session.Commit(edit::RemakeSoftDrip(session.Document(), 0, profile, made, &report)));
    CHECK(model().nodes.size() == nodes + 12u);

    // Baked, then built again as they stand: the same strands, so there is no
    // entry and the bake holds.
    BakeThrough(session, {stand});
    CHECK(edit::SoftBakeStateOf(session.Document(), 0, stand) == edit::SoftBakeState::Baked);
    {
        const std::vector<u8> baked = wem::ReflectBytes(session.Document());
        CHECK(edit::RemakeSoftDrip(session.Document(), 0, profile, made, &report).empty());
        CHECK(report.unbaked == 0u);
        CHECK(wem::ReflectBytes(session.Document()) == baked);
        CHECK(edit::SoftBakeStateOf(session.Document(), 0, stand) == edit::SoftBakeState::Baked);
    }
    // Built again for a setting that shapes them: the lumps are numbered
    // again, so the clip goes back to its source.
    CHECK(pinchEvery(0.0f));
    REQUIRE(session.Commit(edit::RemakeSoftDrip(session.Document(), 0, profile, made, &report)));
    CHECK(report.unbaked == 1u);
    CHECK(edit::SoftBakeStateOf(session.Document(), 0, stand) == edit::SoftBakeState::Unbaked);

    // The Drip gone: its bones, its mesh and its spans with it, as one entry.
    const std::vector<u8> standing = wem::ReflectBytes(session.Document());
    REQUIRE(session.Commit(edit::RemoveSoftDrip(session.Document(), 0, profile, made, effect)));
    CHECK(edit::SoftDripOf(body()) == nullptr);
    CHECK(model().nodes.size() == nodes);
    CHECK(model().meshes.size() == meshes);
    CHECK(body().drips == wem::kInvalidIndex);
    CHECK(wem::SoftAmountChannel(model(), made, effect) == wem::kInvalidIndex);
    for (const wem::SoftLump& lump : body().lumps)
        CHECK((lump.node == wem::kInvalidNode || lump.node < nodes));
    CHECK_FALSE(wem::Validate(session.Document(), wem::ValidateLevel::Structural).hasErrors());
    REQUIRE(session.Undo());
    CHECK(wem::ReflectBytes(session.Document()) == standing);
    REQUIRE(session.Redo());
    // And now the body goes as it always did.
    REQUIRE(session.Commit(edit::RemoveSoft(session.Document(), 0, made)));
    CHECK(model().physics.soft.empty());
}

TEST_CASE("G-S7 a Drip's sites are taken in hand where they were found, moved, added and let go, one entry each",
          "[soft][edits][drip]") {
    edit::EditSession session{Figure(), wem::ProfileId::Wc3Reforged};
    const wem::ProfileId profile = wem::ProfileId::Wc3Reforged;
    const u32 stand = ClipNamed(session.Document(), "Stand");
    u32 made = 0;
    edit::SoftMakeOptions options;
    options.detail = 6;
    REQUIRE(session.Commit(
        edit::MakeSoft(session.Document(), 0, profile, Upper(session.Document().models[0]), options, &made)));
    const auto model = [&]() -> const wem::Model& { return session.Document().models[0]; };
    const auto body = [&]() -> const wem::SoftBody& { return *model().physics.softBody(made); };
    const auto drip = [&]() -> const wem::SoftDrip& { return *edit::SoftDripOf(body())->drip; };
    const auto sitesNow = [&] { return edit::SoftSitesOf(session.Document(), 0, made); };

    // With no Drip there are no sites, and none to set.
    CHECK(sitesNow().empty());
    CHECK(edit::SetSoftSites(session.Document(), 0, profile, made, {}).empty());
    // The body's size without its strands: what a strand's width is a share of.
    const f32 size = wem::SoftRig(model(), made).points().size;
    wem::SoftEffect asked = wem::DefaultSoftEffect(wem::SoftEffectKind::Drip);
    asked.drip->sites = 3;
    u32 effect = 0;
    REQUIRE(session.Commit(edit::AddSoftDrip(session.Document(), 0, profile, made, &effect, nullptr, &asked)));
    REQUIRE(drip().strandAt.size() == 3u);
    CHECK(!drip().sitesByHand);
    const std::vector<Vector3f> foundAt = drip().strandAt;
    const std::vector<f32> foundWidth = drip().strandWidth;
    const u32 nodes = model().nodes.size();
    // A strand that hangs from the body's lowest edge reaches under it.
    CHECK(wem::SoftRig(model(), made).points().size > size);
    const std::vector<u8> found = wem::ReflectBytes(session.Document());

    // While it finds its own, its sites are where its strands were built: each
    // a place on the body's own surface, never on a strand, at its strand's width.
    const std::vector<edit::SoftSite> sites = sitesNow();
    REQUIRE(sites.size() == 3u);
    {
        const wem::SoftRig rig(model(), made);
        for (usize s = 0; s < sites.size(); ++s) {
            CHECK(sites[s].place.mesh != body().drips);
            const wem::SoftPlaceAt at = wem::ResolveSoftPlace(model(), rig, sites[s].place);
            REQUIRE(at.valid);
            CHECK((at.at - foundAt[s]).length() < 1e-4f * size);
            CHECK(sites[s].thickness * size == Approx(foundWidth[s]).epsilon(1e-3));
        }
    }

    // Taken in hand, none moves and none changes its width: one entry.
    edit::SoftDripReport report;
    REQUIRE(session.Commit(edit::SetSoftSites(session.Document(), 0, profile, made, sites, &report)));
    CHECK(drip().sitesByHand);
    CHECK(report.strands == 3u);
    CHECK(report.bones == 9u);
    REQUIRE(drip().strandAt.size() == 3u);
    for (usize s = 0; s < 3; ++s) {
        CHECK((drip().strandAt[s] - foundAt[s]).length() < 1e-4f * size);
        CHECK(drip().strandWidth[s] == Approx(foundWidth[s]).epsilon(1e-3));
    }
    CHECK(model().nodes.size() == nodes);
    {
        const std::vector<edit::SoftSite> held = sitesNow();
        REQUIRE(held.size() == 3u);
        for (usize s = 0; s < 3; ++s) {
            CHECK(held[s].place.mesh == sites[s].place.mesh);
            CHECK(held[s].place.face == sites[s].place.face);
            CHECK(held[s].thickness == sites[s].thickness);
        }
    }
    const std::vector<u8> inHand = wem::ReflectBytes(session.Document());
    REQUIRE(session.Undo());
    CHECK(wem::ReflectBytes(session.Document()) == found);
    REQUIRE(session.Redo());
    CHECK(wem::ReflectBytes(session.Document()) == inHand);

    // One moved, and given the Drip's own thickness: its strand hangs from
    // where it was put, and the others from where they were.
    std::vector<edit::SoftSite> moved = sites;
    moved[1].place = sites[0].place;
    moved[1].place.weights = Vector3f{0.2f, 0.3f, 0.5f};
    moved[1].thickness = 0.0f;
    REQUIRE(session.Commit(edit::SetSoftSites(session.Document(), 0, profile, made, moved, &report)));
    REQUIRE(drip().strandAt.size() == 3u);
    {
        const wem::SoftRig rig(model(), made);
        const wem::SoftPlaceAt put = wem::ResolveSoftPlace(model(), rig, moved[1].place);
        REQUIRE(put.valid);
        CHECK((put.at - foundAt[0]).length() > 1e-3f * size);
        CHECK((drip().strandAt[1] - put.at).length() < 1e-4f * size);
        CHECK((drip().strandAt[1] - foundAt[1]).length() > 1e-3f * size);
        CHECK((drip().strandAt[0] - foundAt[0]).length() < 1e-4f * size);
        CHECK((drip().strandAt[2] - foundAt[2]).length() < 1e-4f * size);
        CHECK(drip().strandWidth[1] == Approx(drip().thickness * size).epsilon(1e-3));
        CHECK(drip().strandWidth[0] == Approx(foundWidth[0]).epsilon(1e-3));
        // Read back, each site is where it was put, and no other's.
        const std::vector<edit::SoftSite> held = sitesNow();
        REQUIRE(held.size() == 3u);
        for (usize s = 0; s < 3; ++s) {
            CHECK(held[s].place.face == moved[s].place.face);
            CHECK(held[s].place.weights.x == moved[s].place.weights.x);
            CHECK(held[s].place.weights.y == moved[s].place.weights.y);
            CHECK(held[s].place.weights.z == moved[s].place.weights.z);
        }
    }

    // One added: a strand more, on three bones more. One on no face of the
    // body's hangs no strand, and the rest still do.
    std::vector<edit::SoftSite> more = moved;
    more.push_back(moved[2]);
    more.back().place.weights = Vector3f{0.25f, 0.5f, 0.25f};
    more.back().thickness = 0.02f;
    REQUIRE(session.Commit(edit::SetSoftSites(session.Document(), 0, profile, made, more, &report)));
    CHECK(report.strands == 4u);
    CHECK(model().nodes.size() == nodes + 3u);
    CHECK(drip().strandWidth[3] == Approx(0.02f * size).epsilon(1e-3));
    CHECK(sitesNow().size() == 4u);
    more.push_back(moved[2]);
    more.back().place.face = 1u << 30;
    REQUIRE(session.Commit(edit::SetSoftSites(session.Document(), 0, profile, made, more, &report)));
    CHECK(report.strands == 4u);
    CHECK(drip().siteMesh.size() == 5u);
    CHECK_FALSE(wem::Validate(session.Document(), wem::ValidateLevel::Structural).hasErrors());

    // Baked with the body, a clip goes back to its source when a site is set:
    // its lumps are numbered again.
    const wem::SoftSpan whole{0.0f, session.Document().clips[stand].duration, 0.0f, 0.0f};
    REQUIRE(session.Commit(edit::SetSoftSpansIn(session.Document(), 0, {stand}, made, effect, {&whole, 1})));
    BakeThrough(session, {stand});
    CHECK(edit::SoftBakeStateOf(session.Document(), 0, stand) == edit::SoftBakeState::Baked);
    REQUIRE(session.Commit(edit::SetSoftSites(session.Document(), 0, profile, made, moved, &report)));
    CHECK(report.unbaked == 1u);
    CHECK(edit::SoftBakeStateOf(session.Document(), 0, stand) == edit::SoftBakeState::Unbaked);

    // Let go, it finds its own again: the ones it found before.
    REQUIRE(session.Commit(edit::SetSoftSites(session.Document(), 0, profile, made, {}, &report)));
    CHECK(!drip().sitesByHand);
    CHECK(drip().siteMesh.empty());
    CHECK(drip().siteThickness.empty());
    REQUIRE(drip().strandAt.size() == 3u);
    for (usize s = 0; s < 3; ++s) {
        CHECK((drip().strandAt[s] - foundAt[s]).length() < 1e-4f * size);
        CHECK(drip().strandWidth[s] == Approx(foundWidth[s]).epsilon(1e-3));
    }
    CHECK(model().nodes.size() == nodes);
    CHECK_FALSE(wem::Validate(session.Document(), wem::ValidateLevel::Structural).hasErrors());
}

TEST_CASE("G-S8 a part let go takes the points that joined with it, not one the region held, painted stiff by hand",
          "[soft][edits][riders]") {
    edit::EditSession session{Figure(), wem::ProfileId::Wc3Reforged};
    const wem::ProfileId profile = wem::ProfileId::Wc3Reforged;
    u32 made = 0;
    REQUIRE(session.Commit(
        edit::MakeSoft(session.Document(), 0, profile, Upper(session.Document().models[0]), {}, &made)));
    const auto model = [&]() -> const wem::Model& { return session.Document().models[0]; };
    const auto body = [&]() -> const wem::SoftBody& { return *model().physics.softBody(made); };
    const auto bodyOf = [&] {
        const auto layer = model().meshes[0].attributes.get<u32>(geom::names::kSoftBody, geom::Domain::Vertex);
        return std::vector<u32>(layer.begin(), layer.end());
    };
    // The tube's top ring is the region's own: painted stiff by hand.
    std::vector<u32> top;
    {
        const auto positions =
            model().meshes[0].attributes.get<Vector3f>(geom::names::kPosition, geom::Domain::Vertex);
        for (u32 v = 0; v < positions.size(); ++v)
            if (positions[v].z > 5.9f)
                top.push_back(v);
    }
    REQUIRE(!top.empty());
    {
        wem::Document& document = session.Document();
        edit::PhysicsState stroke = edit::CaptureSoftStroke(document, 0, made);
        const std::vector<f32> full(top.size(), 1.0f);
        REQUIRE(edit::PaintSoftness(document.models[0], made, 0, top, full, edit::SoftBrushMode::Set, 0.0f) ==
                top.size());
        REQUIRE(session.Commit(edit::FinishSoftStroke(document, 0, profile, made, std::move(stroke))));
    }
    const std::vector<u8> painted = wem::ReflectBytes(session.Document());
    const std::vector<u32> region = bodyOf();
    for (const u32 v : top)
        REQUIRE(region[v] == made);
    REQUIRE(std::count(region.begin(), region.end(), 0u) > 0);

    // The whole tube rides: the points below the region join, and are marked.
    wem::SoftBody riding = body();
    riding.riders.push_back(wem::SoftPart{0, wem::kInvalidIndex});
    REQUIRE(session.Commit(edit::RemakeSoft(session.Document(), 0, profile, riding)));
    REQUIRE(body().riders.size() == 1u);
    {
        const auto joined = model().meshes[0].attributes.get<u8>(geom::names::kSoftJoined, geom::Domain::Vertex);
        const std::vector<u32> now = bodyOf();
        REQUIRE(joined.size() == region.size());
        for (u32 v = 0; v < region.size(); ++v) {
            CHECK(now[v] == made);
            CHECK((joined[v] != 0) == (region[v] == 0));
        }
    }

    // Let go: those leave, and the ring stays the body's, stiff as it was painted.
    wem::SoftBody letGo = body();
    letGo.riders.clear();
    REQUIRE(session.Commit(edit::RemakeSoft(session.Document(), 0, profile, letGo)));
    CHECK(bodyOf() == region);
    const auto softness = model().meshes[0].attributes.get<f32>(geom::names::kSoftSoftness, geom::Domain::Vertex);
    for (const u32 v : top)
        CHECK(softness[v] == 0.0f);
    CHECK(!model().meshes[0].attributes.has(geom::names::kSoftJoined, geom::Domain::Vertex));
    CHECK(wem::ReflectBytes(session.Document()) == painted);
}

TEST_CASE("G-S8 a part made to ride joins the body as one rigid piece, and let go it leaves as it came",
          "[soft][edits][riders]") {
    edit::EditSession session{Figure(), wem::ProfileId::Wc3Reforged};
    const wem::ProfileId profile = wem::ProfileId::Wc3Reforged;
    u32 made = 0;
    edit::SoftMakeOptions options;
    options.detail = 6;
    REQUIRE(session.Commit(
        edit::MakeSoft(session.Document(), 0, profile, Upper(session.Document().models[0]), options, &made)));
    const auto model = [&]() -> const wem::Model& { return session.Document().models[0]; };
    const auto body = [&]() -> const wem::SoftBody& { return *model().physics.softBody(made); };
    const std::vector<u8> plain = wem::ReflectBytes(session.Document());
    const usize lumpsBefore = body().lumps.size();
    const edit::SoftReadout readBefore = edit::ReadSoftBody(session.Document(), 0, profile, made);
    const wem::SoftPart box{1, wem::kInvalidIndex};
    // One part, and it is the body itself: nothing rides.
    {
        const std::vector<edit::SoftOwnPart> own = edit::SoftPartsOfBody(model(), made);
        REQUIRE(own.size() == 1u);
        CHECK(own[0].part.mesh == 0u);
        CHECK(!own[0].rides);
    }

    // The box beside the tube rides: it joins the body, one entry.
    wem::SoftBody settings = body();
    settings.riders.push_back(box);
    settings.riders.push_back(box); // Named twice: once.
    wem::SoftMakeReport report;
    REQUIRE(session.Commit(edit::RemakeSoft(session.Document(), 0, profile, settings, &report)));
    CHECK(report.riders == 1u);
    REQUIRE(body().riders.size() == 1u);
    CHECK(body().meshes == std::vector<u32>{0, 1});
    CHECK(body().lumps.size() == lumpsBefore + 1u);
    const auto riderLump = [&]() -> u32 {
        for (u32 k = 0; k < body().lumps.size(); ++k)
            if (body().lumps[k].rider != 0)
                return k;
        return ~0u;
    };
    REQUIRE(riderLump() < body().lumps.size());
    CHECK(body().lumps[riderLump()].rigid);
    CHECK(body().lumps[riderLump()].carrier == 1u);
    // Its points are the body's: stiff in their layer and painted, so they leave as they came.
    {
        const wem::Mesh& mesh = model().meshes[1];
        const auto bodyOf = mesh.attributes.get<u32>(geom::names::kSoftBody, geom::Domain::Vertex);
        const auto softness = mesh.attributes.get<f32>(geom::names::kSoftSoftness, geom::Domain::Vertex);
        const auto painted = mesh.attributes.get<u8>(geom::names::kSoftPainted, geom::Domain::Vertex);
        REQUIRE(bodyOf.size() == 8u);
        for (u32 v = 0; v < 8; ++v) {
            CHECK(bodyOf[v] == made);
            CHECK(softness[v] == 0.0f);
            CHECK(painted[v] == 1);
        }
    }
    // The readout counts it apart: the surface's own lumps are as many, on as much.
    const edit::SoftReadout read = edit::ReadSoftBody(session.Document(), 0, profile, made);
    CHECK(read.riders == 1u);
    CHECK(read.riderPoints == 8u);
    CHECK(read.surface == readBefore.surface);
    CHECK(read.added() == readBefore.added() + 1u);
    {
        const std::vector<edit::SoftOwnPart> own = edit::SoftPartsOfBody(model(), made);
        REQUIRE(own.size() == 2u);
        CHECK(!own[0].rides);
        CHECK(own[1].rides);
        CHECK(own[1].points == 8u);
    }
    wem::Diagnostics sound;
    wem::CheckPhysics(model(), sound);
    CHECK(!sound.hasErrors());

    // At rest nothing moved; under a swell the box keeps its size, and the tube does not.
    {
        const wem::SoftDeformer deformer(model());
        const std::vector<Matrix44f> rest(model().nodes.size(), Matrix44f::identity());
        const auto positions = model().meshes[1].attributes.get<Vector3f>(geom::names::kPosition, geom::Domain::Vertex);
        const std::vector<Vector3f> still = deformer.positions(1, deformer.palette(rest, {}));
        for (u32 v = 0; v < 8; ++v)
            CHECK((still[v] - positions[v]).length() < 1e-5f);
        std::vector<wem::Transform> departures(body().lumps.size());
        for (wem::Transform& departure : departures)
            departure.scale = Vector3f{1.5f, 1.5f, 1.5f};
        // A rider's lump never scales: the pass gives it none.
        departures[riderLump()].scale = Vector3f{1, 1, 1};
        departures[riderLump()].translation = Vector3f{0.5f, 0, 0};
        const std::vector<Vector3f> moved = deformer.positions(1, deformer.palette(rest, departures));
        for (u32 v = 0; v < 8; ++v)
            CHECK((moved[v] - (positions[v] + Vector3f{0.5f, 0, 0})).length() < 1e-5f);
        // The tube beside it swelled.
        const auto tube = model().meshes[0].attributes.get<Vector3f>(geom::names::kPosition, geom::Domain::Vertex);
        const std::vector<Vector3f> swollen = deformer.positions(0, deformer.palette(rest, departures));
        f32 most = 0.0f;
        for (u32 v = 0; v < tube.size(); ++v)
            most = std::max(most, (swollen[v] - tube[v]).length());
        CHECK(most > 0.1f);
    }

    const std::vector<u8> riding = wem::ReflectBytes(session.Document());
    REQUIRE(session.Undo());
    CHECK(wem::ReflectBytes(session.Document()) == plain);
    REQUIRE(session.Redo());
    CHECK(wem::ReflectBytes(session.Document()) == riding);

    // A remake keeps it: the points that joined stay stiff in their layer.
    wem::SoftBody again = body();
    again.detail = 9;
    REQUIRE(session.Commit(edit::RemakeSoft(session.Document(), 0, profile, again)));
    CHECK(body().riders.size() == 1u);
    CHECK(model().meshes[1].attributes.get<f32>(geom::names::kSoftSoftness, geom::Domain::Vertex)[0] == 0.0f);
    REQUIRE(session.Undo());

    // Let go, it leaves: the box has no soft layer, and the document is as before it rode.
    wem::SoftBody letGo = body();
    letGo.riders.clear();
    REQUIRE(session.Commit(edit::RemakeSoft(session.Document(), 0, profile, letGo)));
    CHECK(body().riders.empty());
    CHECK(body().meshes == std::vector<u32>{0});
    CHECK(!model().meshes[1].attributes.has(geom::names::kSoftBody, geom::Domain::Vertex));
    CHECK(wem::ReflectBytes(session.Document()) == plain);
    REQUIRE(session.Undo());
    CHECK(wem::ReflectBytes(session.Document()) == riding);

    // What rides is not kept clear of: asked for, the body is as it was, and
    // there is nothing to journal.
    wem::SoftBody both = body();
    both.inside.push_back(box);
    CHECK(edit::RemakeSoft(session.Document(), 0, profile, both).empty());
    CHECK(body().inside.empty());
    CHECK(wem::ReflectBytes(session.Document()) == riding);

    // Remove takes the rider's points with the rest: the document is as before any body.
    REQUIRE(session.Commit(edit::RemoveSoft(session.Document(), 0, made)));
    CHECK(model().physics.soft.empty());
    CHECK(!model().meshes[1].attributes.has(geom::names::kSoftBody, geom::Domain::Vertex));
    REQUIRE(session.Undo());

    // A part that was the body's own before it rode is soft again when let go.
    {
        edit::EditSession whole{Figure(), profile};
        const u32 meshes[] = {0, 1};
        u32 id = 0;
        edit::SoftMakeOptions all;
        all.riders.push_back(box);
        REQUIRE(whole.Commit(edit::MakeSoft(whole.Document(), 0, profile,
                                            edit::SoftRegionOfMeshes(whole.Document().models[0], meshes), all, &id)));
        const auto record = [&]() -> const wem::SoftBody& { return *whole.Document().models[0].physics.softBody(id); };
        REQUIRE(record().riders.size() == 1u);
        const auto softness = [&] {
            return whole.Document().models[0].meshes[1].attributes.get<f32>(geom::names::kSoftSoftness,
                                                                           geom::Domain::Vertex);
        };
        // A whole mesh has no border: soft throughout, by the blend.
        CHECK(softness()[0] == 1.0f);
        wem::SoftBody off = record();
        off.riders.clear();
        REQUIRE(whole.Commit(edit::RemakeSoft(whole.Document(), 0, profile, off)));
        CHECK(record().riders.empty());
        CHECK(record().meshes == std::vector<u32>{0, 1});
        CHECK(softness()[0] == 1.0f);
        for (const wem::SoftLump& lump : record().lumps)
            CHECK(lump.rider == 0);
    }

    // Another body's points cannot ride this one.
    {
        wem::SoftBody free = body();
        free.riders.clear();
        REQUIRE(session.Commit(edit::RemakeSoft(session.Document(), 0, profile, free)));
        u32 other = 0;
        const u32 boxMesh = 1;
        REQUIRE(session.Commit(edit::MakeSoft(session.Document(), 0, profile,
                                              edit::SoftRegionOfMeshes(model(), {&boxMesh, 1}), {}, &other)));
        // Refused, the body is as it was: nothing to journal.
        wem::SoftBody taken = body();
        taken.riders.assign(1, box);
        CHECK(edit::RemakeSoft(session.Document(), 0, profile, taken).empty());
        CHECK(body().riders.empty());
    }
}

TEST_CASE("G-S8 the Physics strip lists the soft bodies, each with where its effects act in the clip",
          "[soft][edits][strip]") {
    using Kind = edit::SimulateRow::Kind;
    edit::EditSession session{Figure(), wem::ProfileId::Wc3Reforged};
    const wem::ProfileId profile = wem::ProfileId::Wc3Reforged;
    const u32 stand = ClipNamed(session.Document(), "Stand");
    const u32 walk = ClipNamed(session.Document(), "Walk");
    const edit::PhysicsViewOptions view;
    const auto count = [&](Kind kind) {
        const std::vector<edit::SimulateRow> rows = edit::SimulateRows(session.Document(), 0, stand, view);
        return std::count_if(rows.begin(), rows.end(), [&](const edit::SimulateRow& r) { return r.kind == kind; });
    };
    // No soft body, no header.
    CHECK(count(Kind::SoftHeader) == 0);
    CHECK(count(Kind::Soft) == 0);

    u32 made = 0;
    REQUIRE(session.Commit(
        edit::MakeSoft(session.Document(), 0, profile, Upper(session.Document().models[0]), {}, &made)));
    CHECK(count(Kind::SoftHeader) == 1);
    REQUIRE(count(Kind::Soft) == 1);
    for (const edit::SimulateRow& row : edit::SimulateRows(session.Document(), 0, stand, view))
        if (row.kind == Kind::Soft) {
            CHECK(row.record == made);
            CHECK(row.index == 0u);
        }
    // A body with no effect acts nowhere.
    CHECK(edit::SoftRowSpans(session.Document(), 0, stand, made).empty());

    // An Inflate placed in the Stand: its span there, with its eases, and none in the Walk.
    u32 inflate = 0;
    REQUIRE(session.Commit(edit::AddSoftEffect(session.Document(), 0, made, wem::SoftEffectKind::Inflate, &inflate)));
    const wem::SoftSpan placed{0.2f, 0.8f, 0.1f, 0.2f};
    REQUIRE(session.Commit(edit::SetSoftSpansIn(session.Document(), 0, {stand}, made, inflate, {&placed, 1})));
    {
        const std::vector<edit::SoftRowSpan> spans = edit::SoftRowSpans(session.Document(), 0, stand, made);
        REQUIRE(spans.size() == 1u);
        CHECK(spans[0] == edit::SoftRowSpan{inflate, 200, 800, 100, 200, false});
        CHECK(edit::SoftRowSpans(session.Document(), 0, walk, made).empty());
    }

    // A Jiggle is on in every animation: the whole of a clip that places none of it.
    u32 jiggle = 0;
    REQUIRE(session.Commit(edit::AddSoftEffect(session.Document(), 0, made, wem::SoftEffectKind::Jiggle, &jiggle)));
    {
        const std::vector<edit::SoftRowSpan> inWalk = edit::SoftRowSpans(session.Document(), 0, walk, made);
        REQUIRE(inWalk.size() == 1u);
        CHECK(inWalk[0] == edit::SoftRowSpan{jiggle, 0, 1000, 0, 0, true});
        // In the Stand both, in the order the effects run.
        const std::vector<edit::SoftRowSpan> inStand = edit::SoftRowSpans(session.Document(), 0, stand, made);
        REQUIRE(inStand.size() == 2u);
        CHECK(inStand[0].effect == inflate);
        CHECK(inStand[1].effect == jiggle);
        CHECK(inStand[1].everywhere);
    }
    // Off, an effect has no bar.
    wem::SoftEffect off = *session.Document().models[0].physics.softBody(made)->effect(jiggle);
    off.enabled = false;
    REQUIRE(session.Commit(edit::SetSoftEffect(session.Document(), 0, made, off)));
    CHECK(edit::SoftRowSpans(session.Document(), 0, walk, made).empty());
    // No such clip, no such body: nothing.
    CHECK(edit::SoftRowSpans(session.Document(), 0, 99, made).empty());
    CHECK(edit::SoftRowSpans(session.Document(), 0, stand, made + 50).empty());
}

TEST_CASE("G-S2 the tool shows a Wobble on Random from its run over the whole clip, with no Jiggle",
          "[soft][edits][random]") {
    edit::EditSession session{Figure(), wem::ProfileId::Wc3Reforged};
    const wem::ProfileId profile = wem::ProfileId::Wc3Reforged;
    const u32 stand = ClipNamed(session.Document(), "Stand");
    u32 made = 0;
    edit::SoftMakeOptions options;
    options.detail = 6;
    REQUIRE(session.Commit(
        edit::MakeSoft(session.Document(), 0, profile, Upper(session.Document().models[0]), options, &made)));
    u32 wobble = 0;
    REQUIRE(session.Commit(edit::AddSoftEffect(session.Document(), 0, made, wem::SoftEffectKind::Wobble, &wobble)));
    wem::SoftEffect random = *session.Document().models[0].physics.softBody(made)->effect(wobble);
    random.wobble->pattern = wem::SoftWobblePattern::Random;
    random.everywhere = true;
    REQUIRE(session.Commit(edit::SetSoftEffect(session.Document(), 0, made, random)));
    const wem::Document& document = session.Document();
    CHECK(wem::SoftRunsWhole(*document.models[0].physics.softBody(made)));
    CHECK(edit::SoftActsIn(document, 0, stand));

    edit::SoftPreview preview;
    preview.Ensure(document, 0, 1);
    const wem::SoftPoseAt poseAt = ExactPose(document, stand);
    std::vector<Matrix44f> skin;
    poseAt(0.25f, skin);
    // A step alone asks for nothing of it: it is found over the clip.
    preview.Step(skin, wem::SoftClock{stand, 0.25f}, poseAt, 1);
    CHECK(!preview.Moved());
    preview.Swing(document, 0, stand, poseAt, 1, false);
    REQUIRE(preview.Swings());
    const wem::SoftRun* run = preview.RunOf(made);
    REQUIRE(run != nullptr);
    CHECK(run->moves());
    f32 far = 0.0f;
    for (const wem::Transform& departure : preview.At(0.25f))
        far = std::max(far, departure.translation.length());
    CHECK(far > 1e-3f);

    // On another pattern the step shows it, and nothing is run over the clip.
    random.wobble->pattern = wem::SoftWobblePattern::Jelly;
    REQUIRE(session.Commit(edit::SetSoftEffect(session.Document(), 0, made, random)));
    CHECK(!wem::SoftRunsWhole(*session.Document().models[0].physics.softBody(made)));
    edit::SoftPreview stepped;
    stepped.Ensure(session.Document(), 0, 2);
    stepped.Swing(session.Document(), 0, stand, ExactPose(session.Document(), stand), 2, false);
    CHECK(!stepped.Swings());
}

TEST_CASE("G-S3 a Jiggle's kicks are its own, with their marks, and a body meets the model's colliders",
          "[soft][edits][jiggle][kicks]") {
    edit::EditSession session{Figure(), wem::ProfileId::Wc3Reforged};
    const wem::ProfileId profile = wem::ProfileId::Wc3Reforged;
    const u32 stand = ClipNamed(session.Document(), "Stand");
    const auto model = [&]() -> const wem::Model& { return session.Document().models[0]; };
    // A collider the model has before the body is made: the body meets it, as a cloth made here would.
    std::vector<u32> first;
    const u32 upper = 2, middle = 1;
    REQUIRE(session.Commit(edit::AddColliders(session.Document(), 0, {&upper, 1}, &first)));
    REQUIRE(first.size() == 1u);
    u32 made = 0;
    edit::SoftMakeOptions options;
    options.detail = 8;
    REQUIRE(session.Commit(edit::MakeSoft(session.Document(), 0, profile, Upper(model()), options, &made)));
    const auto body = [&]() -> const wem::SoftBody& { return *model().physics.softBody(made); };
    CHECK(body().colliders == first);
    // One made later joins it; one removed from the model leaves it.
    std::vector<u32> second;
    REQUIRE(session.Commit(edit::AddColliders(session.Document(), 0, {&middle, 1}, &second)));
    REQUIRE(second.size() == 1u);
    CHECK(body().colliders == std::vector<u32>{first[0], second[0]});
    REQUIRE(session.Commit(edit::RemoveRecords(session.Document(), 0, first)));
    CHECK(body().colliders == second);
    CHECK_FALSE(wem::Validate(session.Document(), wem::ValidateLevel::Structural).hasErrors());
    REQUIRE(session.Undo());
    CHECK(body().colliders.size() == 2u);
    // Set by hand, one entry: none, then back. One the model lacks is refused, and nothing is no edit.
    CHECK(edit::SetSoftColliders(session.Document(), 0, made, {9999u}).empty());
    CHECK(edit::SetSoftColliders(session.Document(), 0, made, body().colliders).empty());
    REQUIRE(session.Commit(edit::SetSoftColliders(session.Document(), 0, made, {})));
    CHECK(body().colliders.empty());
    REQUIRE(session.Undo());
    CHECK(body().colliders.size() == 2u);
    REQUIRE(session.Commit(edit::SetSoftColliders(session.Document(), 0, made, {second[0], second[0]})));
    CHECK(body().colliders == second);

    // A kick is its Jiggle's: with none, there is nothing to add it to.
    edit::SoftKick kick;
    kick.place.mesh = 0;
    kick.place.face = 18; // The first strip's tenth pair: on the tube's wall at z = 3.
    kick.place.weights = Vector3f{1, 0, 0};
    kick.strength = 3.0f;
    u32 one = 0;
    CHECK(edit::AddSoftKick(session.Document(), 0, made, kick, &one).empty());
    CHECK(edit::SoftKicksOf(body()).empty());
    u32 jiggle = 0;
    REQUIRE(session.Commit(edit::AddSoftEffect(session.Document(), 0, made, wem::SoftEffectKind::Jiggle, &jiggle)));
    const std::vector<u8> bare = wem::ReflectBytes(session.Document());
    REQUIRE(session.Commit(edit::AddSoftKick(session.Document(), 0, made, kick, &one)));
    CHECK(one != 0u);
    CHECK(one != jiggle);
    REQUIRE(edit::SoftKicksOf(body()).size() == 1u);
    CHECK(edit::SoftKicksOf(body())[0].id == one);
    CHECK(edit::SoftKicksOf(body())[0].strength == 3.0f);
    CHECK(edit::SoftKicksOf(body())[0].place.face == kick.place.face);
    CHECK(edit::SoftIsKick(body(), one));
    CHECK(!edit::SoftIsKick(body(), jiggle));
    CHECK(!edit::SoftIsKick(body(), 0));
    // One entry.
    REQUIRE(session.Undo());
    CHECK(wem::ReflectBytes(session.Document()) == bare);
    REQUIRE(session.Redo());
    // Changed, one entry; as it is, none; one that is not there, none.
    kick.id = one;
    kick.strength = 5.0f;
    kick.direction = Vector3f{1, 0, 0};
    REQUIRE(session.Commit(edit::SetSoftKick(session.Document(), 0, made, kick)));
    CHECK(edit::SoftKicksOf(body())[0].strength == 5.0f);
    CHECK(edit::SoftKicksOf(body())[0].direction.x == 1.0f);
    CHECK(edit::SetSoftKick(session.Document(), 0, made, kick).empty());
    {
        edit::SoftKick other = kick;
        other.id = 9999;
        CHECK(edit::SetSoftKick(session.Document(), 0, made, other).empty());
    }

    // Its marks: when it lands in an animation. Kept in order, as spans of its own id.
    const f32 marks[] = {0.4f, 0.1f};
    REQUIRE(session.Commit(edit::SetSoftKickMarks(session.Document(), 0, stand, made, one, marks)));
    {
        const std::vector<f32> read = edit::SoftKickMarks(session.Document(), 0, stand, made, one);
        REQUIRE(read.size() == 2u);
        CHECK(read[0] == Approx(0.1f).margin(2e-3));
        CHECK(read[1] == Approx(0.4f).margin(2e-3));
    }
    CHECK_FALSE(wem::Validate(session.Document(), wem::ValidateLevel::Structural).hasErrors());
    // The strip writes a kick's row as an effect's: by its id. An id that is neither is refused.
    {
        const wem::SoftSpan span{0.6f, 0.65f, 0.0f, 0.0f};
        CHECK(edit::SetSoftSpansIn(session.Document(), 0, {stand}, made, 9999, {&span, 1}).empty());
        REQUIRE(session.Commit(edit::SetSoftSpansIn(session.Document(), 0, {stand}, made, one, {&span, 1})));
        CHECK(edit::SoftKickMarks(session.Document(), 0, stand, made, one).size() == 1u);
        REQUIRE(session.Undo());
        CHECK(edit::SoftKickMarks(session.Document(), 0, stand, made, one).size() == 2u);
    }
    // And the run over the clip is thrown by it, on the steps its marks are in.
    {
        const wem::Document& document = session.Document();
        const u32 steps = 30;
        const f32 dt = document.clips[stand].duration / static_cast<f32>(steps);
        const wem::SoftGoalRun goal = wem::RunSoftGoal(document, 0, made, stand, steps, dt, ExactPose(document, stand));
        const wem::SoftRig rig(document.models[0], made);
        REQUIRE(goal.drive.pushed.size() == static_cast<usize>(steps + 1) * rig.pointCount());
        u32 landed = 0;
        for (u32 i = 0; i <= steps; ++i) {
            f32 most = 0.0f;
            for (u32 p = 0; p < rig.pointCount(); ++p)
                most = std::max(most, goal.drive.pushed[i * rig.pointCount() + p].x);
            landed += most > 0.0f ? 1 : 0;
        }
        CHECK(landed == 2u);
    }
    // A second kick; the first removed takes its marks in every clip, and leaves the second's.
    u32 two = 0;
    kick.direction = Vector3f{0, 0, 0};
    REQUIRE(session.Commit(edit::AddSoftKick(session.Document(), 0, made, kick, &two)));
    CHECK(two != one);
    const f32 later[] = {0.2f};
    REQUIRE(session.Commit(edit::SetSoftKickMarks(session.Document(), 0, stand, made, two, later)));
    const std::vector<u8> both = wem::ReflectBytes(session.Document());
    REQUIRE(session.Commit(edit::RemoveSoftKick(session.Document(), 0, made, one)));
    REQUIRE(edit::SoftKicksOf(body()).size() == 1u);
    CHECK(edit::SoftKicksOf(body())[0].id == two);
    CHECK(wem::SoftAmountChannel(model(), made, one) == wem::kInvalidIndex);
    CHECK(edit::SoftKickMarks(session.Document(), 0, stand, made, two).size() == 1u);
    CHECK(edit::RemoveSoftKick(session.Document(), 0, made, one).empty());
    CHECK_FALSE(wem::Validate(session.Document(), wem::ValidateLevel::Structural).hasErrors());
    REQUIRE(session.Undo());
    CHECK(wem::ReflectBytes(session.Document()) == both);
    REQUIRE(session.Redo());
    // The Jiggle gone, its kicks' marks go with it.
    REQUIRE(session.Commit(edit::RemoveSoftEffect(session.Document(), 0, made, jiggle)));
    CHECK(wem::SoftAmountChannel(model(), made, two) == wem::kInvalidIndex);
    CHECK(edit::SoftKicksOf(body()).empty());
    CHECK_FALSE(wem::Validate(session.Document(), wem::ValidateLevel::Structural).hasErrors());
}

TEST_CASE("soft a kick given no place lands on the body's front, hard enough to see, and a swing says how far it goes",
          "[soft][edits][jiggle][kicks]") {
    edit::EditSession session{Figure(), wem::ProfileId::Wc3Reforged};
    const u32 stand = ClipNamed(session.Document(), "Stand");
    const auto model = [&]() -> const wem::Model& { return session.Document().models[0]; };
    u32 made = 0;
    edit::SoftMakeOptions options;
    options.detail = 8;
    REQUIRE(session.Commit(
        edit::MakeSoft(session.Document(), 0, wem::ProfileId::Wc3Reforged, Upper(model()), options, &made)));
    const auto body = [&]() -> const wem::SoftBody& { return *model().physics.softBody(made); };
    u32 jiggle = 0;
    REQUIRE(session.Commit(edit::AddSoftEffect(session.Document(), 0, made, wem::SoftEffectKind::Jiggle, &jiggle)));
    // How far the Jiggle swings over the Stand, as its run measures it.
    const auto reach = [&] {
        const wem::Document& document = session.Document();
        const u32 steps = 30;
        const f32 dt = document.clips[stand].duration / static_cast<f32>(steps);
        const wem::SoftGoalRun goal = wem::RunSoftGoal(document, 0, made, stand, steps, dt, ExactPose(document, stand));
        return edit::SoftSwingReach(*body().effect(jiggle), wem::SwingSoft(document, 0, made, goal, nullptr).swing.over);
    };
    const f32 still = reach();

    // A kick as the panel adds one: no place said. It is put on the body's front.
    u32 kick = 0;
    REQUIRE(session.Commit(edit::AddSoftKick(session.Document(), 0, made, edit::SoftKick{}, &kick)));
    const edit::SoftKick placed = edit::SoftKicksOf(body()).back();
    CHECK(placed.id == kick);
    REQUIRE(placed.place.mesh != wem::kInvalidIndex);
    const wem::SoftPlace front = edit::SoftDefaultPlace(session.Document(), 0, made, wem::SoftEffectKind::Bulge);
    CHECK(placed.place.mesh == front.mesh);
    CHECK(placed.place.face == front.face);
    {
        const wem::SoftRig rig(model(), made);
        CHECK(wem::ResolveSoftPlace(model(), rig, placed.place).valid);
    }
    // Marked nowhere it lands nowhere. Marked, it throws the swing far enough to see.
    CHECK(reach() == Approx(still));
    const f32 mark[] = {0.1f};
    REQUIRE(session.Commit(edit::SetSoftKickMarks(session.Document(), 0, stand, made, kick, mark)));
    const f32 kicked = reach();
    CHECK(kicked > still);
    CHECK(kicked >= edit::kSoftSwingSeen);

    // The reach is the push, held to the Limit, by the Amount.
    wem::SoftEffect value = *body().effect(jiggle);
    CHECK(edit::SoftSwingReach(value, 0.5f) == Approx(0.5f * value.jiggle->limit * value.amount));
    CHECK(edit::SoftSwingReach(value, 7.0f) == Approx(value.jiggle->limit * value.amount));
    value.amount = 0.0f;
    CHECK(edit::SoftSwingReach(value, 7.0f) == 0.0f);
}

TEST_CASE("G-S2 a Bulge from contact has a row with nothing to meet, and one for too few lumps to show it",
          "[soft][edits][contact]") {
    edit::EditSession session{Figure(), wem::ProfileId::Wc3Reforged};
    const wem::ProfileId profile = wem::ProfileId::Wc3Reforged;
    u32 made = 0;
    edit::SoftMakeOptions options;
    options.detail = 8;
    REQUIRE(session.Commit(
        edit::MakeSoft(session.Document(), 0, profile, Upper(session.Document().models[0]), options, &made)));
    const auto body = [&]() -> const wem::SoftBody& { return *session.Document().models[0].physics.softBody(made); };
    const auto row = [&](edit::ProblemKind kind) -> std::optional<edit::PhysicsProblem> {
        for (const edit::PhysicsProblem& found : edit::FindSoftProblems(session.Document(), 0, profile))
            if (found.kind == kind)
                return found;
        return std::nullopt;
    };
    u32 bulge = 0;
    REQUIRE(session.Commit(edit::AddSoftEffect(session.Document(), 0, made, wem::SoftEffectKind::Bulge, &bulge)));
    // From its spans, it asks nothing of colliders.
    CHECK(!row(edit::ProblemKind::SoftContactNone));
    CHECK(!row(edit::ProblemKind::SoftContactDetail));
    {
        wem::SoftEffect value = *body().effect(bulge);
        value.bulge->from = wem::SoftComesFrom::Contact;
        value.bulge->along = wem::SoftAlong::Surface;
        REQUIRE(session.Commit(edit::SetSoftEffect(session.Document(), 0, made, value)));
    }
    // The body meets nothing: the Bulge does nothing, and the row says so.
    const std::optional<edit::PhysicsProblem> none = row(edit::ProblemKind::SoftContactNone);
    REQUIRE(none);
    CHECK(none->severity == wem::Severity::Warning);
    CHECK(none->soft == made);
    CHECK(none->effect == bulge);
    CHECK(none->fix == edit::ProblemFix::None);
    CHECK(!row(edit::ProblemKind::SoftContactDetail));
    // With a collider to meet, it wants lumps spread over the body: Detail 32, by its Fix.
    std::vector<u32> colliders;
    const u32 bone = 2;
    REQUIRE(session.Commit(edit::AddColliders(session.Document(), 0, {&bone, 1}, &colliders)));
    REQUIRE(body().colliders == colliders);
    CHECK(!row(edit::ProblemKind::SoftContactNone));
    const std::optional<edit::PhysicsProblem> few = row(edit::ProblemKind::SoftContactDetail);
    REQUIRE(few);
    CHECK(few->severity == wem::Severity::Info);
    CHECK(few->fix == edit::ProblemFix::SoftDetail);
    CHECK(few->detail == 32u);
    REQUIRE(session.Commit(edit::FixProblem(session.Document(), 0, *few)));
    CHECK(body().detail == 32u);
    CHECK(!row(edit::ProblemKind::SoftContactDetail));
    // Switched off, it asks nothing.
    REQUIRE(session.Undo());
    {
        wem::SoftEffect value = *body().effect(bulge);
        value.enabled = false;
        REQUIRE(session.Commit(edit::SetSoftEffect(session.Document(), 0, made, value)));
    }
    CHECK(!row(edit::ProblemKind::SoftContactDetail));
    // And the tool's step shows the dent where the collider presses.
    {
        wem::SoftEffect value = *body().effect(bulge);
        value.enabled = true;
        value.everywhere = true;
        value.amount = 1.0f;
        REQUIRE(session.Commit(edit::SetSoftEffect(session.Document(), 0, made, value)));
        // The collider moved to stand a third of its width into the tube's wall.
        wem::ClothCollider moved = *session.Document().models[0].physics.collider(colliders[0]);
        moved.transform = Matrix44f::identity();
        moved.transform.data[3][0] = 1.3f;
        moved.radius = 0.6f;
        moved.length = 0.0f;
        REQUIRE(session.Commit(edit::SetCollider(session.Document(), 0, moved)));
        const wem::Document& document = session.Document();
        const wem::SoftStepper stepper(document, 0, made);
        const std::vector<Matrix44f> skin(document.models[0].nodes.size(), Matrix44f::identity());
        wem::SoftStepResult out;
        stepper.step(skin, wem::SoftClock{}, wem::SoftPoseAt{}, out);
        REQUIRE(out.moved);
        // The bone's pivot is (0, 0, 4): the ball's middle is at (1.3, 0, 4).
        const Vector3f centre{1.3f, 0.0f, 4.0f};
        u32 pressed = 0;
        for (u32 p = 0; p < stepper.rig().pointCount(); ++p) {
            if ((out.carried[p] - centre).length() < 0.6f) {
                ++pressed;
                CHECK((out.goal[p] - centre).length() == Approx(0.6f).margin(1e-3));
            }
        }
        CHECK(pressed > 0u);
    }
}

TEST_CASE("G-S2 a placed Bulge claims seven lumps of its own, made again with its place, and a row says where it has none",
          "[soft][edits][claims]") {
    edit::EditSession session{Figure(), wem::ProfileId::Wc3Reforged};
    const wem::ProfileId profile = wem::ProfileId::Wc3Reforged;
    const u32 stand = ClipNamed(session.Document(), "Stand");
    u32 made = 0;
    REQUIRE(session.Commit(
        edit::MakeSoft(session.Document(), 0, profile, Upper(session.Document().models[0]), {}, &made)));
    const auto body = [&]() -> const wem::SoftBody& { return *session.Document().models[0].physics.softBody(made); };
    const auto row = [&](edit::ProblemKind kind) -> std::optional<edit::PhysicsProblem> {
        for (const edit::PhysicsProblem& found : edit::FindSoftProblems(session.Document(), 0, profile))
            if (found.kind == kind)
                return found;
        return std::nullopt;
    };
    const auto claimed = [&] {
        return edit::ReadSoftBody(session.Document(), 0, profile, made).claimed;
    };
    const usize before = body().lumps.size();
    u32 bulge = 0;
    REQUIRE(session.Commit(edit::AddSoftEffect(session.Document(), 0, made, wem::SoftEffectKind::Bulge, &bulge)));
    CHECK(body().lumps.size() == before);
    // A place on the tube's top third, which rides the last bone alone: there
    // its lumps hang from one bone and every point has slots to spare.
    const auto place = [&](u32 face, f32 radius, wem::SoftAlong along) {
        wem::SoftEffect value = *body().effect(bulge);
        value.place.mesh = 0;
        value.place.face = face;
        value.place.weights = Vector3f{1, 0, 0};
        value.place.radius = radius;
        value.bulge->along = along;
        return edit::SetSoftEffect(session.Document(), 0, made, value);
    };
    const std::vector<u8> bare = wem::ReflectBytes(session.Document());
    REQUIRE(session.Commit(place(30, 0.8f, wem::SoftAlong::Surface))); // The first strip's sixteenth pair, at z = 5.
    REQUIRE(body().lumps.size() == before + wem::kSoftPlaceLumps);
    CHECK(claimed() == wem::kSoftPlaceLumps);
    for (usize k = before; k < body().lumps.size(); ++k) {
        CHECK(body().lumps[k].effect == bulge);
        CHECK(body().lumps[k].kind == wem::SoftLumpKind::Surface);
        CHECK(body().lumps[k].carrier == 2u);
    }
    CHECK((body().lumps[before].anchor - Vector3f{1, 0, 5}).length() < 1e-4f);
    CHECK(!row(edit::ProblemKind::SoftPlaceShared));
    CHECK_FALSE(wem::Validate(session.Document(), wem::ValidateLevel::Structural).hasErrors());
    // One entry, the lanes with it.
    const std::vector<u8> placed = wem::ReflectBytes(session.Document());
    REQUIRE(session.Undo());
    CHECK(wem::ReflectBytes(session.Document()) == bare);
    REQUIRE(session.Redo());
    CHECK(wem::ReflectBytes(session.Document()) == placed);
    // Its points ride them: a point at the place has all of its weight on the hub.
    {
        wem::SoftSkinner skinner(session.Document().models[0], body());
        const auto positions = session.Document().models[0].meshes[0].attributes.get<Vector3f>(
            geom::names::kPosition, geom::Domain::Vertex);
        u32 onHub = 0;
        for (u32 v = 0; v < positions.size(); ++v) {
            if ((positions[v] - Vector3f{1, 0, 5}).length() > 1e-4f)
                continue;
            const auto influences = skinner.of(0, v);
            REQUIRE(influences.size() == 1u);
            CHECK(influences[0].bone == skinner.lumpBase() + before);
            ++onHub;
        }
        CHECK(onHub == 1u);
    }
    // A setting that is not its place leaves every lump as it is.
    {
        const std::vector<wem::SoftLump> lumps = body().lumps;
        wem::SoftEffect value = *body().effect(bulge);
        value.amount = 0.7f;
        REQUIRE(session.Commit(edit::SetSoftEffect(session.Document(), 0, made, value)));
        REQUIRE(body().lumps.size() == lumps.size());
        for (usize k = 0; k < lumps.size(); ++k) {
            CHECK((body().lumps[k].anchor - lumps[k].anchor).length() == 0.0f);
            CHECK((body().lumps[k].rest - lumps[k].rest).length() == 0.0f);
        }
    }
    // Baked, then moved: the clip holds tracks of lumps that are no more, so it goes back to its source.
    const wem::SoftSpan whole{0.0f, session.Document().clips[stand].duration, 0.0f, 0.0f};
    REQUIRE(session.Commit(edit::SetSoftSpansIn(session.Document(), 0, {stand}, made, bulge, {&whole, 1})));
    BakeThrough(session, {stand});
    REQUIRE(edit::SoftBakeStateOf(session.Document(), 0, stand) == edit::SoftBakeState::Baked);
    {
        const std::vector<wem::SoftLump> lumps = body().lumps;
        REQUIRE(session.Commit(place(32, 0.8f, wem::SoftAlong::Surface))); // One pair up: z = 5.33.
        CHECK(edit::SoftBakeStateOf(session.Document(), 0, stand) == edit::SoftBakeState::Unbaked);
        REQUIRE(body().lumps.size() == lumps.size());
        // The seven moved; the lumps before them kept their numbers and their places.
        for (usize k = 0; k < before; ++k) {
            CHECK(body().lumps[k].kind == lumps[k].kind);
            CHECK(body().lumps[k].node == lumps[k].node);
            CHECK((body().lumps[k].anchor - lumps[k].anchor).length() == 0.0f);
        }
        CHECK((body().lumps[before].anchor - lumps[before].anchor).length() > 0.2f);
        // A change that is no change of its claim leaves a bake to go out of date, not undone.
        BakeThrough(session, {stand});
        wem::SoftEffect value = *body().effect(bulge);
        value.amount = 0.5f;
        REQUIRE(session.Commit(edit::SetSoftEffect(session.Document(), 0, made, value)));
        CHECK(edit::SoftBakeStateOf(session.Document(), 0, stand) == edit::SoftBakeState::OutOfDate);
    }
    // In the blend at the region's edge every point is partly soft on two
    // bones and has no slot to spare: no lumps, and a row.
    REQUIRE(session.Commit(place(8, 0.4f, wem::SoftAlong::Surface))); // The fifth pair, at z = 1.33.
    CHECK(body().lumps.size() == before);
    CHECK(claimed() == 0u);
    {
        const std::optional<edit::PhysicsProblem> shared = row(edit::ProblemKind::SoftPlaceShared);
        REQUIRE(shared);
        CHECK(shared->severity == wem::Severity::Info);
        CHECK(shared->soft == made);
        CHECK(shared->effect == bulge);
        CHECK(shared->fix == edit::ProblemFix::None);
    }
    // Said along the bones it asks for none, and the row goes.
    REQUIRE(session.Commit(place(8, 0.4f, wem::SoftAlong::Bones)));
    CHECK(!row(edit::ProblemKind::SoftPlaceShared));
    CHECK(body().lumps.size() == before);
    // Back where they pay; then the effect removed takes them, as one entry.
    REQUIRE(session.Commit(place(30, 0.8f, wem::SoftAlong::Surface)));
    REQUIRE(body().lumps.size() == before + wem::kSoftPlaceLumps);
    const std::vector<u8> standing = wem::ReflectBytes(session.Document());
    REQUIRE(session.Commit(edit::RemoveSoftEffect(session.Document(), 0, made, bulge)));
    CHECK(body().lumps.size() == before);
    CHECK(claimed() == 0u);
    CHECK_FALSE(wem::Validate(session.Document(), wem::ValidateLevel::Structural).hasErrors());
    {
        // No lane is left that names a lump that went.
        wem::SoftSkinner skinner(session.Document().models[0], body());
        const u32 vertices = session.Document().models[0].meshes[0].vertexCount();
        for (u32 v = 0; v < vertices; ++v)
            for (const geom::Influence& influence : skinner.of(0, v))
                CHECK(influence.bone < skinner.lumpBase() + before);
    }
    REQUIRE(session.Undo());
    CHECK(wem::ReflectBytes(session.Document()) == standing);
    // A Remake keeps the claim: the seven are made again, last.
    wem::SoftBody settings = body();
    settings.detail = 6;
    REQUIRE(session.Commit(edit::RemakeSoft(session.Document(), 0, profile, settings)));
    CHECK(claimed() == wem::kSoftPlaceLumps);
    CHECK(body().lumps.back().effect == bulge);
}

TEST_CASE("G-S2 Split the region into its own section: its faces, with the section's material and keys, as one entry",
          "[soft][edits][split]") {
    wem::Document figure = Figure();
    {
        // The tube fades: its section's alpha is keyed in Stand.
        wem::AnimChannel fade;
        fade.id = figure.models[0].animChannels.nextFreeId();
        fade.target.kind = wem::TrackTarget::Kind::Section;
        fade.target.mesh = 0;
        fade.target.sub = 0;
        fade.target.channel = wem::Channel::Alpha;
        fade.valueType = geom::AttrType::F32;
        const u32 channel = figure.models[0].animChannels.add(fade);
        wem::SubTrack track;
        track.channel = channel;
        track.interp = wem::Interpolation::Linear;
        track.times = {0.0f, 1.0f};
        for (const f32 alpha : {1.0f, 0.25f}) {
            const u8* at = reinterpret_cast<const u8*>(&alpha);
            track.values.insert(track.values.end(), at, at + sizeof alpha);
        }
        figure.clips[0].containers.front().subTracks.push_back(std::move(track));
    }
    edit::EditSession session{std::move(figure), wem::ProfileId::Wc3Reforged};
    const wem::ProfileId profile = wem::ProfileId::Wc3Reforged;
    u32 made = 0;
    REQUIRE(session.Commit(
        edit::MakeSoft(session.Document(), 0, profile, Upper(session.Document().models[0]), {}, &made)));
    const auto mesh = [&]() -> const wem::Mesh& { return session.Document().models[0].meshes[0]; };
    const auto sectionKeys = [&](u32 section) {
        u32 keys = 0;
        const wem::Document& document = session.Document();
        for (const wem::AnimChannel& channel : document.models[0].animChannels.channels)
            if (channel.target.kind == wem::TrackTarget::Kind::Section && channel.target.mesh == 0 &&
                channel.target.sub == section)
                for (const wem::SubTrack& track : document.clips[0].containers.front().subTracks)
                    keys += track.channel == channel.id ? static_cast<u32>(track.times.size()) : 0;
        return keys;
    };
    // Which faces have a point of the body, and which section each is in.
    const auto held = [&](u32 face) {
        const auto bodyOf = mesh().attributes.get<u32>(geom::names::kSoftBody, geom::Domain::Vertex);
        const geom::FaceSet& faces = mesh().faceSet();
        usize corner = 0;
        for (u32 f = 0; f < face; ++f)
            corner += faces.faceValence[f];
        bool any = false;
        for (u32 k = 0; k < faces.faceValence[face]; ++k)
            any = any || bodyOf[faces.cornerVertex[corner + k]] == made;
        return any;
    };
    REQUIRE(mesh().sections.size() == 1u);
    CHECK(sectionKeys(0) == 2u);
    // One section draws the body's points beside faces that have none: the tube's. The box is no part of it.
    CHECK(edit::SoftSplitSections(session.Document(), 0, made) == 1u);
    CHECK(edit::SoftSplitSections(session.Document(), 0, made + 100) == 0u);
    const edit::SoftCrowding crowded = edit::SoftCrowdingOf(session.Document(), 0, made, false);
    const edit::SoftCrowding grouped = edit::SoftCrowdingOf(session.Document(), 0, made, true);
    CHECK(crowded.slots >= crowded.splitSlots);
    CHECK(crowded.splitSlots > 0u);

    const std::vector<u8> whole = wem::ReflectBytes(session.Document());
    u32 count = 0;
    REQUIRE(session.Commit(edit::SplitSoftRegion(session.Document(), 0, made, &count)));
    CHECK(count == 1u);
    REQUIRE(mesh().sections.size() == 2u);
    // Its faces are in the new section and no other is; the material and the flags came with them.
    {
        const std::span<const u32> sectionOf = mesh().faceSections();
        u32 inside = 0, outside = 0;
        for (u32 f = 0; f < mesh().faceCount(); ++f) {
            CHECK(sectionOf[f] == (held(f) ? 1u : 0u));
            ++(held(f) ? inside : outside);
        }
        CHECK(inside > 0u);
        CHECK(outside > 0u);
        CHECK(mesh().sections[1].materialSlot == mesh().sections[0].materialSlot);
        CHECK(mesh().sections[1].flags == mesh().sections[0].flags);
        CHECK(mesh().sections[1].name == mesh().sections[0].name + " (soft)");
    }
    // The section's keys play on both.
    CHECK(sectionKeys(0) == 2u);
    CHECK(sectionKeys(1) == 2u);
    CHECK_FALSE(wem::Validate(session.Document(), wem::ValidateLevel::Structural).hasErrors());
    // What the split was said to leave is what it left: the worst geoset now is the worse of the two halves.
    CHECK(edit::SoftCrowdingOf(session.Document(), 0, made, false).slots == crowded.splitSlots);
    CHECK(edit::SoftCrowdingOf(session.Document(), 0, made, true).groups == grouped.splitGroups);
    // The body is as it was: the same lumps, and the model at rest its own skin.
    {
        const wem::SoftBody& body = *session.Document().models[0].physics.softBody(made);
        const wem::SoftRig rig(session.Document().models[0], made);
        REQUIRE(rig.lumpCount() == body.lumps.size());
        std::vector<Vector3f> posed;
        rig.pose(std::vector<Matrix44f>(session.Document().models[0].nodes.size(), Matrix44f::identity()), {}, posed);
        for (u32 p = 0; p < rig.pointCount(); ++p)
            CHECK((posed[p] - rig.points().points[p].at).length() < 1e-5f);
    }
    // Nothing more to split; one entry, undone to the byte.
    CHECK(edit::SoftSplitSections(session.Document(), 0, made) == 0u);
    CHECK(edit::SplitSoftRegion(session.Document(), 0, made).empty());
    const std::vector<u8> split = wem::ReflectBytes(session.Document());
    REQUIRE(session.Undo());
    CHECK(wem::ReflectBytes(session.Document()) == whole);
    REQUIRE(session.Redo());
    CHECK(wem::ReflectBytes(session.Document()) == split);
    // A row's Fix is the same edit.
    REQUIRE(session.Undo());
    edit::PhysicsProblem row;
    row.fix = edit::ProblemFix::SoftSplit;
    row.soft = made;
    row.profile = profile;
    REQUIRE(session.Commit(edit::FixProblem(session.Document(), 0, row)));
    CHECK(wem::ReflectBytes(session.Document()) == split);
    CHECK(!edit::FixesTogether(edit::ProblemFix::SoftSplit));
}

TEST_CASE("G-S4 Simulate runs the soft pass over its recording, and shows what a bake then writes",
          "[soft][edits][simulate]") {
    edit::EditSession session{Figure(), wem::ProfileId::Wc3Reforged};
    const wem::ProfileId profile = wem::ProfileId::Wc3Reforged;
    const u32 stand = ClipNamed(session.Document(), "Stand");
    u32 made = 0;
    REQUIRE(session.Commit(
        edit::MakeSoft(session.Document(), 0, profile, Upper(session.Document().models[0]), {}, &made)));
    const auto body = [&]() -> const wem::SoftBody& { return *session.Document().models[0].physics.softBody(made); };
    // A bone used as it is among its lumps: a bake keys that one in place.
    REQUIRE(std::any_of(body().lumps.begin(), body().lumps.end(),
                        [](const wem::SoftLump& lump) { return lump.kind == wem::SoftLumpKind::Bone; }));
    u32 inflate = 0;
    REQUIRE(session.Commit(edit::AddSoftEffect(session.Document(), 0, made, wem::SoftEffectKind::Inflate, &inflate)));
    // It swells over the clip's first six tenths: each step has a swell of its own.
    const wem::SoftSpan whole{0.0f, session.Document().clips[stand].duration, 0.6f, 0.0f};
    REQUIRE(session.Commit(edit::SetSoftSpansIn(session.Document(), 0, {stand}, made, inflate, {&whole, 1})));

    edit::SimulateRecorder recorder;
    // Asked for without its soft bodies, a recording carries none.
    recorder.Want(session.Document(), 0, stand, session.Serial());
    recorder.Wait();
    REQUIRE(recorder.Recording() != nullptr);
    CHECK(recorder.SoftDepartures(session.Document(), 0, recorder.Recording()->first).empty());
    recorder.Want(session.Document(), 0, stand, session.Serial(), true);
    recorder.Wait();
    REQUIRE(recorder.Recording() != nullptr);
    const wem::BakeRun& run = *recorder.Recording();
    REQUIRE(run.complete);

    // The tube as Simulate draws it at a step: the step's pose, and the lumps
    // where the pass left them there.
    const auto shown = [&](f32 seconds, bool soft) {
        const wem::Document& document = session.Document();
        const wem::SoftDeformer deformer(document.models[0]);
        const wem::Animator animator(document, 0);
        const u32 step = run.stepAt(seconds);
        wem::Pose pose;
        edit::RecordedStepPose(document, 0, animator, run, step, pose);
        const std::vector<wem::Transform> departures =
            soft ? recorder.SoftDepartures(document, 0, step) : std::vector<wem::Transform>{};
        return deformer.positions(0, deformer.palette(pose.skinning, departures));
    };
    const auto apart = [](const std::vector<Vector3f>& a, const std::vector<Vector3f>& b) {
        REQUIRE(a.size() == b.size());
        f32 worst = 0.0f;
        for (usize v = 0; v < a.size(); ++v)
            worst = std::max(worst, (a[v] - b[v]).length());
        return worst;
    };
    const f32 times[3] = {0.25f, 0.5f, 0.75f};
    std::vector<std::vector<Vector3f>> recorded;
    for (const f32 seconds : times) {
        // A departure a lump, and the swell is there: the body is not where its skin alone has it.
        CHECK(recorder.SoftDepartures(session.Document(), 0, run.stepAt(seconds)).size() == body().lumps.size());
        recorded.push_back(shown(seconds, true));
        CHECK(apart(recorded.back(), shown(seconds, false)) > 0.05f);
    }
    // Two moments are two poses: each step is posed by its own bones.
    CHECK(apart(recorded[0], recorded[1]) > 0.05f);

    // What a bake then writes plays the same, within its accuracy.
    BakeThrough(session, {stand});
    REQUIRE(edit::SoftBakeStateOf(session.Document(), 0, stand) == edit::SoftBakeState::Baked);
    f32 off = 0.0f;
    for (usize k = 0; k < 3; ++k) {
        const wem::Document& document = session.Document();
        const wem::SoftDeformer deformer(document.models[0]);
        const wem::Animator animator(document, 0);
        wem::Mix mix;
        mix.plays.push_back(wem::Play{stand, times[k], 1.0f, false});
        wem::Pose pose;
        animator.evaluate(mix, pose);
        const std::vector<wem::Transform> departures = wem::SoftDeparturesAt(document, 0, stand, times[k]);
        off = std::max(off, apart(deformer.positions(0, deformer.palette(pose.skinning, departures)), recorded[k]));
    }
    WARN("Simulate's soft pass and the bake's keys are " << off << " apart at most");
    CHECK(off < 0.03f);
    // And baked, the recording shows what it showed: a bone the bake keyed in
    // place plays its source there, not the bake's keys with the pass on top.
    for (usize k = 0; k < 3; ++k)
        CHECK(apart(shown(times[k], true), recorded[k]) < 1e-4f);

    // A body whose lumps are not the ones the pass ran on is at rest until it is recorded again.
    {
        std::vector<wem::SoftRun> stale(1);
        stale[0].body = made;
        stale[0].lumps = static_cast<u32>(body().lumps.size()) + 1;
        stale[0].steps = run.steps;
        stale[0].departures.assign(static_cast<usize>(run.steps + 1) * stale[0].lumps, wem::Transform{});
        CHECK(edit::SoftRecordedDepartures(session.Document(), 0, run, stale, run.first).empty());
        stale[0].lumps = static_cast<u32>(body().lumps.size());
        CHECK(edit::SoftRecordedDepartures(session.Document(), 0, run, stale, run.first).size() == body().lumps.size());
        stale[0].body = made + 100;
        CHECK(edit::SoftRecordedDepartures(session.Document(), 0, run, stale, run.first).empty());
    }
}

TEST_CASE("G-S2 a Bulge that travels claims rows of lumps along its line, made again with it", "[soft][edits][claims]") {
    edit::EditSession session{Figure(), wem::ProfileId::Wc3Reforged};
    const wem::ProfileId profile = wem::ProfileId::Wc3Reforged;
    const u32 stand = ClipNamed(session.Document(), "Stand");
    u32 made = 0;
    REQUIRE(session.Commit(
        edit::MakeSoft(session.Document(), 0, profile, Upper(session.Document().models[0]), {}, &made)));
    const auto body = [&]() -> const wem::SoftBody& { return *session.Document().models[0].physics.softBody(made); };
    const auto claimed = [&] {
        return edit::ReadSoftBody(session.Document(), 0, profile, made).claimed;
    };
    const usize before = body().lumps.size();
    u32 bulge = 0;
    REQUIRE(session.Commit(edit::AddSoftEffect(session.Document(), 0, made, wem::SoftEffectKind::Bulge, &bulge)));
    const auto run = [&](bool travels, std::vector<u32> chain, std::vector<Vector3f> line) {
        wem::SoftEffect value = *body().effect(bulge);
        // With no place of its own: the one it started with is let go.
        value.place = wem::SoftPlace{};
        value.place.radius = 1.0f;
        value.bulge->along = wem::SoftAlong::Surface;
        value.bulge->travels = travels;
        value.bulge->chain = std::move(chain);
        value.bulge->line = std::move(line);
        return edit::SetSoftEffect(session.Document(), 0, made, value);
    };
    // Said to travel with no line to run: nothing is claimed yet.
    REQUIRE(session.Commit(run(true, {}, {})));
    CHECK(body().lumps.size() == before);
    const std::vector<u8> unlined = wem::ReflectBytes(session.Document());
    // Down the chain: rows on its axis, the effect's own, as one entry with the lanes.
    REQUIRE(session.Commit(run(true, {0, 1, 2}, {})));
    const usize rows = body().lumps.size() - before;
    CHECK(rows >= 4u);
    CHECK(rows <= wem::kSoftRowLumps);
    CHECK(claimed() == rows);
    for (usize k = before; k < body().lumps.size(); ++k) {
        const wem::SoftLump& lump = body().lumps[k];
        CHECK(lump.effect == bulge);
        CHECK(lump.kind == wem::SoftLumpKind::Surface);
        CHECK(std::abs(lump.anchor.x) + std::abs(lump.anchor.y) < 1e-5f);
        CHECK(lump.anchor.z >= 0.0f);
        CHECK(lump.anchor.z <= 4.0f + 1e-4f);
    }
    CHECK_FALSE(wem::Validate(session.Document(), wem::ValidateLevel::Structural).hasErrors());
    {
        // Its points ride them.
        wem::SoftSkinner skinner(session.Document().models[0], body());
        const u32 vertices = session.Document().models[0].meshes[0].vertexCount();
        u32 riding = 0;
        for (u32 v = 0; v < vertices; ++v)
            for (const geom::Influence& influence : skinner.of(0, v))
                riding += influence.bone >= skinner.lumpBase() + before ? 1 : 0;
        CHECK(riding > 50u);
    }
    const std::vector<u8> lined = wem::ReflectBytes(session.Document());
    REQUIRE(session.Undo());
    CHECK(wem::ReflectBytes(session.Document()) == unlined);
    REQUIRE(session.Redo());
    CHECK(wem::ReflectBytes(session.Document()) == lined);
    // Its height is no change of its rows: every lump stays, and a bake only goes out of date.
    const wem::SoftSpan whole{0.0f, session.Document().clips[stand].duration, 0.0f, 0.0f};
    REQUIRE(session.Commit(edit::SetSoftSpansIn(session.Document(), 0, {stand}, made, bulge, {&whole, 1})));
    BakeThrough(session, {stand});
    REQUIRE(edit::SoftBakeStateOf(session.Document(), 0, stand) == edit::SoftBakeState::Baked);
    {
        const std::vector<wem::SoftLump> lumps = body().lumps;
        wem::SoftEffect value = *body().effect(bulge);
        value.amount = 0.7f;
        REQUIRE(session.Commit(edit::SetSoftEffect(session.Document(), 0, made, value)));
        CHECK(edit::SoftBakeStateOf(session.Document(), 0, stand) == edit::SoftBakeState::OutOfDate);
        REQUIRE(body().lumps.size() == lumps.size());
        for (usize k = 0; k < lumps.size(); ++k)
            CHECK((body().lumps[k].rest - lumps[k].rest).length() == 0.0f);
    }
    // A shorter chain is another line: the rows are made again, the lumps
    // before them keep their numbers, and the clip goes back to its source.
    BakeThrough(session, {stand});
    {
        const std::vector<wem::SoftLump> lumps = body().lumps;
        REQUIRE(session.Commit(run(true, {1, 2}, {})));
        CHECK(edit::SoftBakeStateOf(session.Document(), 0, stand) == edit::SoftBakeState::Unbaked);
        for (usize k = 0; k < before; ++k) {
            CHECK(body().lumps[k].kind == lumps[k].kind);
            CHECK(body().lumps[k].node == lumps[k].node);
        }
        for (usize k = before; k < body().lumps.size(); ++k)
            CHECK(body().lumps[k].anchor.z >= 2.0f - 1e-4f);
    }
    // A line drawn up the tube's side takes the chain's place: rows on that line.
    REQUIRE(session.Commit(run(true, {}, {Vector3f{1, 0, 2}, Vector3f{1, 0, 5}})));
    CHECK(body().lumps.size() > before);
    for (usize k = before; k < body().lumps.size(); ++k)
        CHECK(body().lumps[k].anchor.x == Approx(1.0f).margin(1e-5));
    // Said to stay, it has no rows; and with nowhere set it claims no disc either.
    REQUIRE(session.Commit(run(false, {}, {Vector3f{1, 0, 2}, Vector3f{1, 0, 5}})));
    CHECK(body().lumps.size() == before);
    CHECK(claimed() == 0u);
    // Travelling again, then removed: its rows go with it.
    REQUIRE(session.Commit(run(true, {0, 1, 2}, {})));
    REQUIRE(body().lumps.size() == before + rows);
    REQUIRE(session.Commit(edit::RemoveSoftEffect(session.Document(), 0, made, bulge)));
    CHECK(body().lumps.size() == before);
    CHECK_FALSE(wem::Validate(session.Document(), wem::ValidateLevel::Structural).hasErrors());
}

// ---- What a read of the whole found (the plan's review round) -----------------

TEST_CASE("soft a remake that changes nothing is no entry, and a fold after a bake sends the clip back",
          "[soft][edits][bake]") {
    wem::Document figure = Figure();
    // A trace of the far bone on every point, which a fold takes away.
    {
        wem::Mesh& mesh = figure.models[0].meshes[0];
        for (u32 v = 0; v < mesh.vertexCount(); ++v) {
            std::vector<geom::Influence> skin(mesh.skin.forVertex(v).begin(), mesh.skin.forVertex(v).end());
            bool onFar = false;
            for (geom::Influence& influence : skin) {
                influence.weight *= 0.96f;
                onFar = onFar || influence.bone == 2;
            }
            if (!onFar) {
                skin.push_back({2, 0.04f});
                mesh.skin.assignVertex(v, skin);
            }
        }
    }
    edit::EditSession session{figure, wem::ProfileId::Wc3Reforged};
    const u32 stand = ClipNamed(session.Document(), "Stand");
    u32 made = 0, effect = 0;
    edit::SoftMakeOptions options;
    options.detail = 6;
    REQUIRE(session.Commit(edit::MakeSoft(session.Document(), 0, wem::ProfileId::Wc3Reforged,
                                          Upper(session.Document().models[0]), options, &made)));
    const auto body = [&]() -> const wem::SoftBody& { return *session.Document().models[0].physics.softBody(made); };
    // A lump has no child bone: the tip carries lumps of the surface, so it is
    // copied, and a bake keys no bone of the body in place.
    for (const wem::SoftLump& lump : body().lumps)
        for (const wem::SoftLump& other : body().lumps)
            CHECK(!(lump.kind == wem::SoftLumpKind::Surface && other.kind == wem::SoftLumpKind::Bone &&
                    other.node == lump.carrier));
    REQUIRE(session.Commit(edit::AddSoftEffect(session.Document(), 0, made, wem::SoftEffectKind::Inflate, &effect)));
    const wem::SoftSpan span{0.2f, 0.8f, 0.1f, 0.1f};
    REQUIRE(session.Commit(edit::SetSoftSpansIn(session.Document(), 0, {stand}, made, effect, {&span, 1})));
    BakeThrough(session, {stand});
    const auto state = [&] { return edit::SoftBakeStateOf(session.Document(), 0, stand); };
    REQUIRE(state() == edit::SoftBakeState::Baked);
    const std::vector<u8> baked = wem::ReflectBytes(session.Document());

    // Remade as it stands: nothing to journal, and the bake holds.
    {
        const wem::SoftBody settings = body();
        u32 undone = 7;
        CHECK(edit::RemakeSoft(session.Document(), 0, wem::ProfileId::Wc3Reforged, settings, nullptr, &undone).empty());
        CHECK(undone == 0u);
        CHECK(wem::ReflectBytes(session.Document()) == baked);
        CHECK(state() == edit::SoftBakeState::Baked);
    }
    // A fold changes the skin, so the lumps are made again from other weights:
    // the clip's tracks are of the lumps as they were, and it goes back to its
    // source in the fold's one entry.
    {
        const std::vector<u8> lumps = wem::ReflectBytes(body().lumps);
        u32 undone = 0;
        wem::SoftFoldPlan plan;
        edit::PhysicsEdit fold =
            edit::FoldSoftWeights(session.Document(), 0, wem::ProfileId::Wc3Reforged, made, 0.10f, &plan, &undone);
        REQUIRE(!fold.empty());
        REQUIRE(!plan.changes.empty());
        REQUIRE(session.Commit(std::move(fold)));
        REQUIRE(wem::ReflectBytes(body().lumps) != lumps);
        CHECK(undone == 1u);
        CHECK(state() == edit::SoftBakeState::Unbaked);
        CHECK(!wem::ClipKeysSoftLumps(session.Document(), stand));
        for (const wem::AnimChannel& channel : session.Document().models[0].animChannels.channels)
            CHECK(!(channel.target.kind == wem::TrackTarget::Kind::Physics &&
                    channel.target.channel != wem::Channel::SoftAmount && wem::IsSoftChannel(channel.target.channel)));
        wem::Diagnostics sound;
        wem::CheckPhysics(session.Document().models[0], sound);
        CHECK(!sound.hasErrors());
        REQUIRE(session.Undo());
        CHECK(wem::ReflectBytes(session.Document()) == baked);
    }
    // Unbaked by hand, the lumps' channels stay declared: a remake that numbers
    // the lumps again takes them, so none names a lump that is no more.
    {
        REQUIRE(session.Commit(edit::UnbakeEdit(session.Document(), 0, stand)));
        wem::SoftBody settings = body();
        settings.detail = 3;
        REQUIRE(session.Commit(edit::RemakeSoft(session.Document(), 0, wem::ProfileId::Wc3Reforged, settings)));
        for (const wem::AnimChannel& channel : session.Document().models[0].animChannels.channels)
            CHECK(!(channel.target.kind == wem::TrackTarget::Kind::Physics &&
                    channel.target.channel != wem::Channel::SoftAmount && wem::IsSoftChannel(channel.target.channel)));
        wem::Diagnostics sound;
        wem::CheckPhysics(session.Document().models[0], sound);
        CHECK(!sound.hasErrors());
    }
}

TEST_CASE("soft a merge keeps a body with its points and its place, and its undo gives the document back",
          "[soft][edits][mesh]") {
    edit::EditSession session{Figure(), wem::ProfileId::Wc3Reforged};
    u32 made = 0, effect = 0;
    REQUIRE(session.Commit(edit::MakeSoft(session.Document(), 0, wem::ProfileId::Wc3Reforged,
                                          Upper(session.Document().models[0]), {}, &made)));
    REQUIRE(session.Commit(edit::AddSoftEffect(session.Document(), 0, made, wem::SoftEffectKind::Bulge, &effect)));
    const auto body = [&]() -> const wem::SoftBody* { return session.Document().models[0].physics.softBody(made); };
    // A place on the tube, well inside the region.
    const u32 face = static_cast<u32>(session.Document().models[0].meshes[0].faceCount()) - 5;
    {
        wem::SoftEffect value = *body()->effect(effect);
        value.place.mesh = 0;
        value.place.face = face;
        value.place.weights = Vector3f{0.34f, 0.33f, 0.33f};
        REQUIRE(session.Commit(edit::SetSoftEffect(session.Document(), 0, made, value)));
    }
    const auto placed = [&] {
        const wem::Model& model = session.Document().models[0];
        const wem::SoftRig rig(model, made);
        return wem::ResolveSoftPlace(model, rig, body()->effect(effect)->place);
    };
    const wem::SoftPlaceAt at = placed();
    REQUIRE(at.valid);
    const u32 points = wem::GatherSoftPoints(session.Document().models[0], made, 4).points.size();
    const std::vector<u8> before = wem::ReflectBytes(session.Document());

    // The tube into the box: the body's own mesh is the one absorbed.
    const u32 boxFaces = static_cast<u32>(session.Document().models[0].meshes[1].faceCount());
    edit::IndexSelection both;
    both.Set(0);
    both.Add(1);
    REQUIRE(both.Primary() == 1u);
    edit::MeshMergeEdit merged = edit::MergeMeshes(session.Document(), 0, both);
    REQUIRE_FALSE(merged.empty());
    REQUIRE(session.Commit(std::move(merged)));
    REQUIRE(session.Document().models[0].meshes.size() == 1u);
    REQUIRE(body() != nullptr);
    CHECK(body()->meshes == std::vector<u32>{0});
    CHECK(wem::GatherSoftPoints(session.Document().models[0], made, 4).points.size() == points);
    // Its place is where it was, on the face that is its own after the box's.
    CHECK(body()->effect(effect)->place.mesh == 0u);
    CHECK(body()->effect(effect)->place.face == boxFaces + face);
    const wem::SoftPlaceAt after = placed();
    REQUIRE(after.valid);
    CHECK((after.at - at.at).length() < 1e-5f);
    wem::Diagnostics sound;
    wem::CheckPhysics(session.Document().models[0], sound);
    CHECK(!sound.hasErrors());

    REQUIRE(session.Undo());
    CHECK(wem::ReflectBytes(session.Document()) == before);

    // A mesh deleted takes a body that held no other, and the undo gives it back.
    {
        edit::MeshRemoveEdit removed = edit::RemoveMeshes(session.Document(), 0, {0});
        REQUIRE_FALSE(removed.empty());
        REQUIRE(session.Commit(std::move(removed)));
        CHECK(body() == nullptr);
        REQUIRE(session.Undo());
        CHECK(wem::ReflectBytes(session.Document()) == before);
    }
}

TEST_CASE("soft cloth is not made over a body's points, and an effect on everywhere is the export's to bake",
          "[soft][edits]") {
    edit::EditSession session{Figure(), wem::ProfileId::Wc3Reforged};
    const u32 stand = ClipNamed(session.Document(), "Stand"), walk = ClipNamed(session.Document(), "Walk");
    CHECK(edit::CanMakeCloth(session.Document(), 0, 0, 0) == nullptr);
    u32 made = 0, effect = 0;
    REQUIRE(session.Commit(edit::MakeSoft(session.Document(), 0, wem::ProfileId::Wc3Reforged,
                                          Upper(session.Document().models[0]), {}, &made)));
    // The tube's one section draws the body's points: no cloth of it. The box's may be.
    REQUIRE(edit::CanMakeCloth(session.Document(), 0, 0, 0) != nullptr);
    CHECK(std::string(edit::CanMakeCloth(session.Document(), 0, 0, 0)) == "physics.refused.soft_section");
    CHECK(edit::CanMakeCloth(session.Document(), 0, 1, 0) == nullptr);

    // No clip is set up for a bake, and none has anything to bake.
    CHECK(wem::UnbakedSetUpClips(session.Document()).empty());
    // A Jiggle is on in every animation as it is added: each clip is the
    // export's to bake, with no span placed and no physics set up.
    REQUIRE(session.Commit(edit::AddSoftEffect(session.Document(), 0, made, wem::SoftEffectKind::Jiggle, &effect)));
    REQUIRE(session.Document().models[0].physics.softBody(made)->effect(effect)->everywhere);
    CHECK(!session.Document().clips[stand].physics.has_value());
    CHECK(wem::UnbakedSetUpClips(session.Document()) == (std::vector<u32>{stand, walk}));
    CHECK(wem::UnbakedSoftClips(session.Document()) == (std::vector<u32>{stand, walk}));
    // Baked, a clip is no longer one of them.
    BakeThrough(session, {stand});
    CHECK(wem::UnbakedSetUpClips(session.Document()) == std::vector<u32>{walk});
}

TEST_CASE("soft a recording asked for without its soft bodies is still the recording of the document",
          "[soft][edits][simulate]") {
    edit::EditSession session{Figure(), wem::ProfileId::Wc3Reforged};
    const u32 stand = ClipNamed(session.Document(), "Stand");
    u32 made = 0;
    REQUIRE(session.Commit(edit::MakeSoft(session.Document(), 0, wem::ProfileId::Wc3Reforged,
                                          Upper(session.Document().models[0]), {}, &made)));
    // The Fracture's recorder asks so: its copy has the body's meshes emptied,
    // which the run reads none of.
    edit::SimulateRecorder recorder;
    recorder.Want(session.Document(), 0, stand, session.Serial());
    recorder.Wait();
    REQUIRE(recorder.Recording() != nullptr);
    CHECK(!recorder.OutOfDate());
    CHECK(recorder.Recording()->inputs == wem::BakeInputs(session.Document(), stand));
}

// ---- What the second read of the whole found (the plan's second review) ---------

TEST_CASE("soft a bake of a clip nothing set up leaves it so, and its Unbake leaves no settings",
          "[soft][edits][bake]") {
    edit::EditSession session{Figure(), wem::ProfileId::Wc3Reforged};
    const u32 stand = ClipNamed(session.Document(), "Stand"), walk = ClipNamed(session.Document(), "Walk");
    u32 made = 0, jiggle = 0, inflate = 0;
    REQUIRE(session.Commit(edit::MakeSoft(session.Document(), 0, wem::ProfileId::Wc3Reforged,
                                          Upper(session.Document().models[0]), {}, &made)));
    REQUIRE(session.Commit(edit::AddSoftEffect(session.Document(), 0, made, wem::SoftEffectKind::Jiggle, &jiggle)));
    REQUIRE(!session.Document().clips[stand].physics.has_value());
    const std::vector<u8> before = wem::ReflectBytes(session.Document().clips[stand]);
    BakeThrough(session, {stand});
    {
        // The record stands in settings the bake added. They are not the
        // clip's: it is no more set up than it was, and in date.
        const wem::Clip& clip = session.Document().clips[stand];
        REQUIRE(clip.physics.has_value());
        CHECK(!wem::IsSetUp(clip));
        CHECK(edit::SoftBakeStateOf(session.Document(), 0, stand) == edit::SoftBakeState::Baked);
    }
    // Unbaked by hand it has no settings again, and its keys are its own.
    REQUIRE(session.Commit(edit::UnbakeEdit(session.Document(), 0, stand)));
    CHECK(!session.Document().clips[stand].physics.has_value());
    CHECK(wem::ReflectBytes(session.Document().clips[stand]) == before);
    REQUIRE(session.Undo());
    CHECK(session.Document().clips[stand].physics.has_value());
    // A setting changed by hand is the clip set up: the bake reads another
    // clip, and its Unbake keeps what was set.
    {
        wem::ClipPhysics settings = *session.Document().clips[stand].physics;
        settings.keyRate = 30;
        REQUIRE(session.Commit(edit::SetClipPhysics(session.Document(), 0, stand, settings)));
        CHECK(wem::IsSetUp(session.Document().clips[stand]));
        CHECK(edit::SoftBakeStateOf(session.Document(), 0, stand) == edit::SoftBakeState::OutOfDate);
        REQUIRE(session.Commit(edit::UnbakeEdit(session.Document(), 0, stand)));
        REQUIRE(session.Document().clips[stand].physics.has_value());
        CHECK(session.Document().clips[stand].physics->keyRate == 30);
    }
    // Spans that are not there, cleared: no entry, and no clip set up by it.
    REQUIRE(session.Commit(edit::AddSoftEffect(session.Document(), 0, made, wem::SoftEffectKind::Inflate, &inflate)));
    CHECK(edit::SetSoftSpansIn(session.Document(), 0, {stand, walk}, made, inflate, {}).empty());
    CHECK(!session.Document().clips[walk].physics.has_value());
    // The same span placed twice is one entry.
    const wem::SoftSpan span{0.25f, 0.75f, 0.0f, 0.0f};
    REQUIRE(session.Commit(edit::SetSoftSpansIn(session.Document(), 0, {walk}, made, inflate, {&span, 1})));
    CHECK(wem::IsSetUp(session.Document().clips[walk]));
    CHECK(edit::SetSoftSpansIn(session.Document(), 0, {walk}, made, inflate,
                               wem::SoftSpansOf(session.Document(), 0, walk, made, inflate))
              .empty());
}

TEST_CASE("soft an undo of a material slot's delete gives the bodies' parts back", "[soft][edits][material]") {
    edit::EditSession session{Figure(), wem::ProfileId::Wc3Reforged};
    u32 made = 0;
    edit::SoftMakeOptions options;
    // The box's armour is kept clear of, by its material.
    options.inside = {wem::SoftPart{1, 1}};
    REQUIRE(session.Commit(edit::MakeSoft(session.Document(), 0, wem::ProfileId::Wc3Reforged,
                                          Upper(session.Document().models[0]), options, &made)));
    const auto body = [&]() -> const wem::SoftBody& { return *session.Document().models[0].physics.softBody(made); };
    REQUIRE(body().inside.size() == 1u);
    REQUIRE(body().inside[0].material == 1u);
    const std::vector<u8> before = wem::ReflectBytes(session.Document());
    std::string why;
    edit::MaterialRemoveEdit removed = edit::RemoveMaterialSlots(session.Document(), 0, {1}, 0, &why);
    INFO(why);
    REQUIRE_FALSE(removed.empty());
    REQUIRE(session.Commit(std::move(removed)));
    // The part follows its faces to the replacement.
    REQUIRE(body().inside.size() == 1u);
    CHECK(body().inside[0].material == 0u);
    REQUIRE(session.Undo());
    CHECK(wem::ReflectBytes(session.Document()) == before);
    REQUIRE(session.Redo());
    CHECK(body().inside[0].material == 0u);
}

TEST_CASE("soft made bones leave a clip that goes to a later clip in date", "[soft][edits][bake]") {
    wem::Document figure = Figure();
    // Stand plays once, into Walk, which stands after it.
    figure.clips[0].looping = false;
    edit::EditSession session{figure, wem::ProfileId::Wc3Reforged};
    const u32 stand = ClipNamed(session.Document(), "Stand"), walk = ClipNamed(session.Document(), "Walk");
    REQUIRE(stand < walk);
    u32 made = 0, jiggle = 0;
    REQUIRE(session.Commit(edit::MakeSoft(session.Document(), 0, wem::ProfileId::Wc3Reforged,
                                          Upper(session.Document().models[0]), {}, &made)));
    REQUIRE(session.Commit(edit::AddSoftEffect(session.Document(), 0, made, wem::SoftEffectKind::Jiggle, &jiggle)));
    {
        wem::ClipPhysics settings;
        settings.plays = wem::BakePlays::Once;
        settings.goesTo = wem::BakeTo::Clip;
        settings.goesToClip = "Walk";
        REQUIRE(session.Commit(edit::SetClipPhysics(session.Document(), 0, stand, settings)));
    }
    BakeThrough(session, {stand, walk});
    REQUIRE(wem::OutOfDateBakes(session.Document()).empty());
    // Each record is stamped once the one it reads is as it will stand.
    REQUIRE(session.Commit(edit::SoftToBones(session.Document(), 0, wem::ProfileId::Wc3Reforged)));
    CHECK(session.Document().models[0].physics.soft.empty());
    CHECK(wem::OutOfDateBakes(session.Document()).empty());
}

TEST_CASE("soft made bones take with them a bake's record that is left holding nothing", "[soft][edits][bake]") {
    edit::EditSession session{Figure(), wem::ProfileId::Wc3Reforged};
    const u32 stand = ClipNamed(session.Document(), "Stand");
    u32 made = 0, effect = 0;
    // *Copy every bone*: a bake keys the lumps' own tracks, and none of the
    // model's bones in place.
    edit::SoftMakeOptions options;
    options.detail = 6;
    options.copyAll = true;
    REQUIRE(session.Commit(edit::MakeSoft(session.Document(), 0, wem::ProfileId::Wc3Reforged,
                                          Upper(session.Document().models[0]), options, &made)));
    REQUIRE(session.Commit(edit::AddSoftEffect(session.Document(), 0, made, wem::SoftEffectKind::Inflate, &effect)));
    const wem::SoftSpan span{0.2f, 0.8f, 0.1f, 0.1f};
    REQUIRE(session.Commit(edit::SetSoftSpansIn(session.Document(), 0, {stand}, made, effect, {&span, 1})));
    BakeThrough(session, {stand});
    REQUIRE(edit::SoftBonesKeyedInPlace(session.Document(), 0, made).empty());
    REQUIRE(session.Document().clips[stand].physics);
    REQUIRE(session.Document().clips[stand].physics->baked);
    // The span set the clip up, and no one has set its settings since.
    CHECK(!session.Document().clips[stand].physics->baked->madeSettings);
    REQUIRE(session.Document().models[0].physics.bodies.empty());

    REQUIRE(session.Commit(edit::SoftToBones(session.Document(), 0, wem::ProfileId::Wc3Reforged)));
    // The record held the lumps' tracks alone, and those are the made bones'
    // keys now: it went with the bodies, and the settings that said nothing
    // went with it.
    CHECK(!session.Document().clips[stand].physics.has_value());
    // So the hand edit the bones were made for leaves no animation "baked,
    // but out of date" with a fix that would bake nothing, nor one "set up
    // for the bake" of a model with nothing to bake.
    const auto asked = [&] {
        u32 rows = 0;
        for (const edit::PhysicsProblem& row : edit::FindProblems(session.Document(), 0))
            rows += row.fix == edit::ProblemFix::Rebake || row.fix == edit::ProblemFix::Bake ? 1 : 0;
        return rows;
    };
    session.Document().models[0].nodes.nodes[0].name += " renamed";
    CHECK(wem::OutOfDateBakes(session.Document()).empty());
    CHECK(asked() == 0u);
    // One entry still: Undo has the record back.
    REQUIRE(session.Undo());
    REQUIRE(session.Document().clips[stand].physics);
    CHECK(session.Document().clips[stand].physics->baked.has_value());
    REQUIRE(session.Redo());

    // Settings the user has set stay, and still ask for nothing.
    {
        wem::ClipPhysics set;
        set.preheat = 5;
        REQUIRE(session.Commit(edit::SetClipPhysics(session.Document(), 0, stand, set)));
    }
    CHECK(asked() == 0u);
}

TEST_CASE("soft made bones whose bake keyed bones in place keep its record, and it asks for no bake again",
          "[soft][edits][bake]") {
    edit::EditSession session{Figure(), wem::ProfileId::Wc3Reforged};
    const u32 stand = ClipNamed(session.Document(), "Stand");
    u32 made = 0, effect = 0;
    // The tube's tip is used as it is: a bake keys it in place.
    REQUIRE(session.Commit(edit::MakeSoft(session.Document(), 0, wem::ProfileId::Wc3Reforged,
                                          Upper(session.Document().models[0]), {}, &made)));
    REQUIRE(session.Commit(edit::AddSoftEffect(session.Document(), 0, made, wem::SoftEffectKind::Inflate, &effect)));
    const wem::SoftSpan span{0.2f, 0.8f, 0.1f, 0.1f};
    REQUIRE(session.Commit(edit::SetSoftSpansIn(session.Document(), 0, {stand}, made, effect, {&span, 1})));
    BakeThrough(session, {stand});
    REQUIRE(!edit::SoftBonesKeyedInPlace(session.Document(), 0, made).empty());
    REQUIRE(session.Commit(edit::SoftToBones(session.Document(), 0, wem::ProfileId::Wc3Reforged)));
    // Its record holds the keys an Unbake hands back.
    REQUIRE(session.Document().clips[stand].physics);
    REQUIRE(session.Document().clips[stand].physics->baked);
    // An edit puts its stamp out of date, and no row offers the bake again:
    // with the bodies gone it could only take what they keyed away.
    session.Document().models[0].nodes.nodes[0].name += " renamed";
    for (const edit::PhysicsProblem& row : edit::FindProblems(session.Document(), 0))
        CHECK(row.fix != edit::ProblemFix::Rebake);
}

TEST_CASE("soft a remake at more Detail is tried before the row that offers it is shown", "[soft][edits][bake]") {
    edit::EditSession session{Figure(), wem::ProfileId::Wc3Reforged};
    const wem::ProfileId profile = wem::ProfileId::Wc3Reforged;
    const u32 stand = ClipNamed(session.Document(), "Stand");
    u32 made = 0, effect = 0;
    REQUIRE(session.Commit(edit::MakeSoft(session.Document(), 0, profile, Upper(session.Document().models[0]), {}, &made)));
    REQUIRE(session.Commit(edit::AddSoftEffect(session.Document(), 0, made, wem::SoftEffectKind::Inflate, &effect)));
    {
        // Along the surface, which three bones' lumps follow poorly.
        wem::SoftEffect value = *session.Document().models[0].physics.softBody(made)->effect(effect);
        value.inflate->along = wem::SoftAlong::Surface;
        value.everywhere = true;
        REQUIRE(session.Commit(edit::SetSoftEffect(session.Document(), 0, made, value)));
    }
    const auto follows = [&]() -> std::optional<edit::PhysicsProblem> {
        for (const edit::PhysicsProblem& found : edit::FindSoftProblems(session.Document(), 0, profile))
            if (found.kind == edit::ProblemKind::SoftFollows)
                return found;
        return std::nullopt;
    };
    // Lumps on the surface are what a swell along it wants: the trial says
    // so, and writes nothing.
    const std::vector<u8> before = wem::ReflectBytes(session.Document());
    const edit::SoftDetailTrial helps = edit::TrySoftDetail(session.Document(), 0, profile, made, stand, 16);
    CHECK(wem::ReflectBytes(session.Document()) == before);
    INFO("as it is " << helps.now << " (a point " << helps.worst << "), remade at 16 " << helps.remade);
    CHECK(helps.worst > 0.2f);
    CHECK(helps.now < helps.worst);
    CHECK(helps.remade < 0.75f * helps.now);
    // At the Detail it has, the copy is the body: the two measures agree.
    const edit::SoftDetailTrial same = edit::TrySoftDetail(session.Document(), 0, profile, made, stand, 0);
    CHECK(same.remade == Approx(same.now).epsilon(1e-4));
    BakeThrough(session, {stand});
    const std::optional<edit::PhysicsProblem> offered = follows();
    REQUIRE(offered);
    CHECK(offered->fix == edit::ProblemFix::SoftDetail);
    CHECK(offered->detail == 16u);

    // The same swell said along the bones is the lumps' own scale: nothing
    // for a remake to bring down, and no row.
    {
        wem::SoftEffect value = *session.Document().models[0].physics.softBody(made)->effect(effect);
        value.inflate->along = wem::SoftAlong::Bones;
        REQUIRE(session.Commit(edit::SetSoftEffect(session.Document(), 0, made, value)));
    }
    BakeThrough(session, {stand});
    CHECK(!follows());

    // A wave far shorter than the body is lost to sixteen lumps, and to twice
    // as many: the row offers 32, the trial finds the miss as it was, and the
    // row that could only cost the bakes is not shown. (Three times as many
    // again begin to follow it: 96 lumps bring the miss down by four tenths.)
    {
        wem::SoftEffect value = *session.Document().models[0].physics.softBody(made)->effect(effect);
        value.enabled = false;
        REQUIRE(session.Commit(edit::SetSoftEffect(session.Document(), 0, made, value)));
    }
    wem::SoftBody settings = *session.Document().models[0].physics.softBody(made);
    settings.detail = 16;
    REQUIRE(session.Commit(edit::RemakeSoft(session.Document(), 0, profile, settings)));
    u32 ripple = 0;
    REQUIRE(session.Commit(edit::AddSoftEffect(session.Document(), 0, made, wem::SoftEffectKind::Ripple, &ripple)));
    {
        wem::SoftEffect value = *session.Document().models[0].physics.softBody(made)->effect(ripple);
        value.everywhere = true;
        value.ripple->along = wem::SoftAlong::Surface;
        value.ripple->wavelength = 0.1f;
        REQUIRE(session.Commit(edit::SetSoftEffect(session.Document(), 0, made, value)));
    }
    BakeThrough(session, {stand});
    const wem::PhysicsBake& record = *session.Document().clips[stand].physics->baked;
    REQUIRE(record.softFollows.size() == 1u);
    const edit::SoftDetailTrial lost = edit::TrySoftDetail(session.Document(), 0, profile, made, stand, 32);
    INFO("a short wave: follows within " << record.softFollows[0] << "; as it is " << lost.now << " (a point "
                                         << lost.worst << "), remade at 32 " << lost.remade);
    // What the record holds is the mean, as the trial reads it.
    CHECK(record.softFollows[0] == Approx(lost.now).epsilon(0.2));
    CHECK(lost.worst > 0.2f);
    CHECK(lost.remade > 0.75f * lost.now);
    CHECK(!follows());
}

TEST_CASE("soft a lump of the surface left on a bone used as it is has a row, and its Fix remakes the body",
          "[soft][edits]") {
    edit::EditSession session{Figure(), wem::ProfileId::Wc3Reforged};
    u32 made = 0;
    // The whole tube with no lump on its surface: its tip is used as it is.
    const u32 tube[] = {0};
    const std::vector<wem::SoftMeshPoints> whole = edit::SoftRegionOfMeshes(session.Document().models[0], tube);
    REQUIRE(session.Commit(edit::MakeSoft(session.Document(), 0, wem::ProfileId::Wc3Reforged, whole, {}, &made)));
    const auto body = [&]() -> wem::SoftBody& { return *session.Document().models[0].physics.softBody(made); };
    const auto row = [&]() -> std::optional<edit::PhysicsProblem> {
        for (const edit::PhysicsProblem& each : edit::FindSoftProblems(session.Document(), 0, wem::ProfileId::Wc3Reforged))
            if (each.kind == edit::ProblemKind::SoftLumpOnBone)
                return each;
        return std::nullopt;
    };
    u32 own = wem::kInvalidNode;
    for (const wem::SoftLump& lump : body().lumps)
        if (lump.kind == wem::SoftLumpKind::Bone)
            own = lump.node;
    REQUIRE(own != wem::kInvalidNode);
    CHECK(!row());
    // What a bone deleted under a lump leaves: the lump on its heir.
    wem::SoftLump hung;
    hung.kind = wem::SoftLumpKind::Surface;
    hung.carrier = own;
    body().lumps.push_back(hung);
    const std::optional<edit::PhysicsProblem> found = row();
    REQUIRE(found);
    CHECK(found->fix == edit::ProblemFix::SoftRemake);
    CHECK(found->soft == made);
    REQUIRE(session.Commit(edit::FixProblem(session.Document(), 0, *found)));
    CHECK(!row());
    for (const wem::SoftLump& lump : body().lumps)
        for (const wem::SoftLump& other : body().lumps)
            CHECK(!(lump.kind == wem::SoftLumpKind::Surface && other.kind == wem::SoftLumpKind::Bone &&
                    other.node == lump.carrier));
}

TEST_CASE("soft a bone used as it is that a stage places or reads has a row, and its Fix copies the bone",
          "[soft][edits]") {
    edit::EditSession session{Figure(), wem::ProfileId::Wc3Reforged};
    u32 made = 0;
    // The whole tube with no lump on its surface: its tip is used as it is.
    const u32 tube[] = {0};
    const std::vector<wem::SoftMeshPoints> whole = edit::SoftRegionOfMeshes(session.Document().models[0], tube);
    REQUIRE(session.Commit(edit::MakeSoft(session.Document(), 0, wem::ProfileId::Wc3Reforged, whole, {}, &made)));
    const auto body = [&]() -> wem::SoftBody& { return *session.Document().models[0].physics.softBody(made); };
    const auto row = [&]() -> std::optional<edit::PhysicsProblem> {
        for (const edit::PhysicsProblem& each : edit::FindSoftProblems(session.Document(), 0, wem::ProfileId::Wc3Reforged))
            if (each.kind == edit::ProblemKind::SoftBoneStaged)
                return each;
        return std::nullopt;
    };
    const auto kindOf = [&](u32 node) {
        for (const wem::SoftLump& lump : body().lumps)
            if (lump.kind != wem::SoftLumpKind::Surface && lump.node == node)
                return lump.kind;
        return wem::SoftLumpKind::Surface;
    };
    u32 own = wem::kInvalidNode, other = wem::kInvalidNode;
    for (const wem::SoftLump& lump : body().lumps)
        (lump.kind == wem::SoftLumpKind::Bone ? own : other) = lump.node;
    REQUIRE(own != wem::kInvalidNode);
    REQUIRE(other != wem::kInvalidNode);
    CHECK(!row());
    // A Link of the bone's own carries it with its keys: no row.
    wem::PoseStage stage;
    stage.id = 1;
    stage.kind = wem::StageKind::Link;
    stage.enabled = false;
    stage.driven = {own};
    stage.sources.push_back(wem::StageSource{1, other, 1.0f});
    session.Document().models[0].poseStages.push_back(stage);
    CHECK(!row());
    // A stage made since the body that turns the bone: what a bake keys on it
    // is written over, whether the stage is on today or not.
    session.Document().models[0].poseStages[0].kind = wem::StageKind::Orientation;
    const std::optional<edit::PhysicsProblem> found = row();
    REQUIRE(found);
    // And the panel's line of why bones are copied counts it.
    CHECK(edit::ReadSoftBody(session.Document(), 0, wem::ProfileId::Wc3Reforged, made).staged == 1u);
    CHECK(found->severity == wem::Severity::Warning);
    CHECK(found->fix == edit::ProblemFix::SoftRemake);
    CHECK(found->soft == made);
    REQUIRE(session.Commit(edit::FixProblem(session.Document(), 0, *found)));
    CHECK(!row());
    CHECK(kindOf(own) == wem::SoftLumpKind::Copy);
    // And one that reads it: the bone a Link rides.
    REQUIRE(session.Undo());
    CHECK(kindOf(own) == wem::SoftLumpKind::Bone);
    wem::PoseStage& link = session.Document().models[0].poseStages[0];
    link.kind = wem::StageKind::Link;
    link.driven = {other};
    link.sources[0].node = own;
    REQUIRE(row());
    REQUIRE(session.Commit(edit::FixProblem(session.Document(), 0, *row())));
    CHECK(!row());
    CHECK(kindOf(own) == wem::SoftLumpKind::Copy);
}

TEST_CASE("soft an effect that acts from a place starts with one: a Ripple at the base, a Bulge on the front",
          "[soft][edits][place]") {
    edit::EditSession session{Figure(), wem::ProfileId::Wc3Reforged};
    edit::SoftMakeOptions options;
    options.detail = 6;
    u32 made = 0;
    REQUIRE(session.Commit(edit::MakeSoft(session.Document(), 0, wem::ProfileId::Wc3Reforged,
                                          Upper(session.Document().models[0]), options, &made)));
    const auto body = [&]() -> const wem::SoftBody& { return *session.Document().models[0].physics.softBody(made); };
    // A face's middle at the bind, and whether the body holds it whole.
    const auto faceOf = [&](u32 mesh, u32 face, bool& whole) {
        const wem::Mesh& of = session.Document().models[0].meshes[mesh];
        const auto positions = of.attributes.get<Vector3f>(geom::names::kPosition, geom::Domain::Vertex);
        const auto bodyOf = of.attributes.get<u32>(geom::names::kSoftBody, geom::Domain::Vertex);
        const geom::FaceSet& faces = of.faceSet();
        usize corner = 0;
        for (u32 f = 0; f < face; ++f)
            corner += faces.faceValence[f];
        Vector3f sum{0, 0, 0};
        whole = true;
        for (u32 k = 0; k < faces.faceValence[face]; ++k) {
            const u32 vertex = faces.cornerVertex[corner + k];
            whole = whole && bodyOf[vertex] == made;
            sum = sum + positions[vertex];
        }
        return sum * (1.0f / static_cast<f32>(faces.faceValence[face]));
    };
    f32 lowest = 1e9f;
    for (u32 f = 0; f < session.Document().models[0].meshes[0].faceSet().faceCount(); ++f) {
        bool whole = false;
        const Vector3f at = faceOf(0, f, whole);
        lowest = whole ? std::min(lowest, at.z) : lowest;
    }

    const wem::Document before = session.Document();
    u32 ripple = 0, bulge = 0, inflate = 0, unbaked = 7;
    REQUIRE(session.Commit(edit::AddSoftEffect(session.Document(), 0, made, wem::SoftEffectKind::Ripple, &ripple)));
    const wem::Document rippled = session.Document();
    REQUIRE(session.Commit(
        edit::AddSoftEffect(session.Document(), 0, made, wem::SoftEffectKind::Bulge, &bulge, {}, &unbaked)));
    REQUIRE(session.Commit(edit::AddSoftEffect(session.Document(), 0, made, wem::SoftEffectKind::Inflate, &inflate)));
    // No clip is baked with the body, so none went back.
    CHECK(unbaked == 0u);

    // The Ripple starts at the body's lowest face, wave after wave.
    bool whole = false;
    const wem::SoftPlace base = body().effect(ripple)->place;
    REQUIRE(base.mesh == 0u);
    CHECK(faceOf(base.mesh, base.face, whole).z == Approx(lowest));
    CHECK(whole);
    CHECK(body().effect(ripple)->ripple->plays == wem::SoftRipplePlays::Loops);
    // The Bulge on the side that looks along +x, level with the middle of the surface.
    const wem::SoftPlace front = body().effect(bulge)->place;
    REQUIRE(front.mesh == 0u);
    const Vector3f at = faceOf(front.mesh, front.face, whole);
    CHECK(whole);
    CHECK(at.x > 0.8f);
    CHECK(at.z == Approx(3.5f).margin(0.4f));
    // Said along the surface on a body with lumps spread over it, it claims lumps of its own there.
    CHECK(body().effect(bulge)->bulge->along == wem::SoftAlong::Surface);
    CHECK(std::any_of(body().lumps.begin(), body().lumps.end(),
                      [&](const wem::SoftLump& lump) { return lump.effect == bulge; }));
    // An effect that acts over the whole body has none.
    CHECK(body().effect(inflate)->place.mesh == wem::kInvalidIndex);
    CHECK(edit::SoftDefaultPlace(session.Document(), 0, made, wem::SoftEffectKind::Wobble).mesh == wem::kInvalidIndex);
    CHECK(edit::SoftDefaultPlace(session.Document(), 0, made + 7, wem::SoftEffectKind::Ripple).mesh ==
          wem::kInvalidIndex);

    // One entry each: the Bulge's takes its lumps and their lanes back with it.
    REQUIRE(session.Undo());
    REQUIRE(session.Undo());
    CHECK(wem::ReflectBytes(session.Document()) == wem::ReflectBytes(rippled));
    REQUIRE(session.Undo());
    CHECK(wem::ReflectBytes(session.Document()) == wem::ReflectBytes(before));
}

TEST_CASE("soft the strip goes to an animation the body's effects are placed in", "[soft][edits]") {
    edit::EditSession session{Figure(), wem::ProfileId::Wc3Reforged};
    u32 made = 0;
    REQUIRE(session.Commit(edit::MakeSoft(session.Document(), 0, wem::ProfileId::Wc3Reforged,
                                          Upper(session.Document().models[0]), {}, &made)));
    const wem::Document& document = session.Document();
    // Nothing placed: the one asked for, and with none the Stand.
    CHECK(edit::SoftClipToShow(document, 0, made, wem::kInvalidIndex) == 0u);
    CHECK(edit::SoftClipToShow(document, 0, made, 1) == 1u);
    u32 inflate = 0;
    REQUIRE(session.Commit(edit::AddSoftEffect(session.Document(), 0, made, wem::SoftEffectKind::Inflate, &inflate)));
    const wem::SoftSpan all{0.0f, 1.0f, 0.0f, 0.0f};
    REQUIRE(session.Commit(edit::SetSoftSpansIn(session.Document(), 0, {1}, made, inflate, {&all, 1})));
    // Placed in the Walk alone: there, whatever was asked for.
    CHECK(edit::SoftClipToShow(document, 0, made, wem::kInvalidIndex) == 1u);
    CHECK(edit::SoftClipToShow(document, 0, made, 0) == 1u);
    REQUIRE(session.Commit(edit::SetSoftSpansIn(session.Document(), 0, {0}, made, inflate, {&all, 1})));
    // In both: the one asked for, and with none the first.
    CHECK(edit::SoftClipToShow(document, 0, made, 1) == 1u);
    CHECK(edit::SoftClipToShow(document, 0, made, wem::kInvalidIndex) == 0u);
    // A model with no animation has none to go to.
    wem::Document bare = document;
    bare.clips.clear();
    CHECK(edit::SoftClipToShow(bare, 0, made, 0) == wem::kInvalidIndex);
}

TEST_CASE("soft a made body takes a mesh in and lets one go as one entry each, its effects and spans kept",
          "[soft][edits][region]") {
    const wem::ProfileId profile = wem::ProfileId::Wc3Reforged;
    const u32 tube = 0, box = 1;
    edit::SoftMakeOptions options;
    options.detail = 6;
    edit::EditSession session{Figure(), profile};
    const auto model = [&]() -> const wem::Model& { return session.Document().models[0]; };
    const std::vector<wem::SoftMeshPoints> tubePoints = edit::SoftRegionOfMeshes(model(), {&tube, 1});
    const std::vector<wem::SoftMeshPoints> boxPoints = edit::SoftRegionOfMeshes(model(), {&box, 1});
    u32 made = 0;
    REQUIRE(session.Commit(edit::MakeSoft(session.Document(), 0, profile, tubePoints, options, &made)));
    const auto body = [&]() -> const wem::SoftBody& { return *model().physics.softBody(made); };
    const std::vector<u8> bare = wem::ReflectBytes(session.Document());

    // The list: the tube is the body's whole, the box is free to take.
    {
        const std::vector<edit::SoftMeshRow> rows = edit::SoftMeshRows(session.Document(), 0, made);
        REQUIRE(rows.size() == 2u);
        CHECK(rows[0].held == rows[0].points);
        CHECK(rows[0].free == 0u);
        CHECK(rows[1].points == 8u);
        CHECK(rows[1].free == 8u);
        CHECK(rows[1].held == 0u);
        CHECK(rows[1].other == 0u);
        CHECK(rows[1].refusal == nullptr);
    }

    // In, with nothing else on the body: as a body made of both.
    {
        REQUIRE(session.Commit(edit::ChangeSoftRegion(session.Document(), 0, profile, made, boxPoints, {})));
        const u32 both[] = {tube, box};
        edit::EditSession whole{Figure(), profile};
        REQUIRE(whole.Commit(edit::MakeSoft(whole.Document(), 0, profile,
                                            edit::SoftRegionOfMeshes(whole.Document().models[0], both), options,
                                            nullptr)));
        CHECK(wem::ReflectBytes(session.Document()) == wem::ReflectBytes(whole.Document()));
        // And out again: as it was made.
        REQUIRE(session.Commit(edit::ChangeSoftRegion(session.Document(), 0, profile, made, {}, boxPoints)));
        CHECK(wem::ReflectBytes(session.Document()) == bare);
        REQUIRE(session.Undo());
        REQUIRE(session.Undo());
        CHECK(wem::ReflectBytes(session.Document()) == bare);
    }

    // Two effects, one placed over Stand; the Bulge starts on the tube.
    u32 inflate = 0, bulge = 0;
    REQUIRE(session.Commit(
        edit::AddSoftEffect(session.Document(), 0, made, wem::SoftEffectKind::Inflate, &inflate)));
    REQUIRE(
        session.Commit(edit::AddSoftEffect(session.Document(), 0, made, wem::SoftEffectKind::Bulge, &bulge)));
    const wem::SoftSpan span{0.0f, 1.0f, 0.0f, 0.0f};
    REQUIRE(session.Commit(edit::SetSoftSpansIn(session.Document(), 0, {0}, made, inflate, {&span, 1})));
    REQUIRE(body().effect(bulge)->place.mesh == tube);
    const std::vector<u8> one = wem::ReflectBytes(session.Document());

    REQUIRE(edit::CanChangeSoftRegion(session.Document(), 0, made, boxPoints, {}) == nullptr);
    wem::SoftMakeReport report;
    u32 unbaked = 7;
    REQUIRE(session.Commit(
        edit::ChangeSoftRegion(session.Document(), 0, profile, made, boxPoints, {}, &report, &unbaked)));
    CHECK(unbaked == 0u);
    CHECK(report.bind.points == 19u * 12u + 8u);
    CHECK(body().meshes == std::vector<u32>{tube, box});
    {
        const wem::Mesh& mesh = model().meshes[box];
        const auto bodyOf = mesh.attributes.get<u32>(geom::names::kSoftBody, geom::Domain::Vertex);
        const auto softness = mesh.attributes.get<f32>(geom::names::kSoftSoftness, geom::Domain::Vertex);
        const auto painted = mesh.attributes.get<u8>(geom::names::kSoftPainted, geom::Domain::Vertex);
        REQUIRE(bodyOf.size() == 8u);
        for (u32 v = 0; v < 8; ++v) {
            CHECK(bodyOf[v] == made);
            // A whole mesh has no border: soft throughout, by the blend.
            CHECK(softness[v] == 1.0f);
            CHECK(painted[v] == 0);
        }
    }
    // What it had, it has: the effects, the place, the span.
    REQUIRE(body().effects.size() == 2u);
    CHECK(body().effect(bulge)->place.mesh == tube);
    CHECK(wem::SoftSpansOf(session.Document(), 0, 0, made, inflate).size() == 1u);
    CHECK(edit::SoftMeshRows(session.Document(), 0, made)[1].held == 8u);
    {
        wem::Diagnostics sound;
        wem::CheckPhysics(model(), sound);
        CHECK(!sound.hasErrors());
    }
    const std::vector<u8> two = wem::ReflectBytes(session.Document());
    REQUIRE(session.Undo());
    CHECK(wem::ReflectBytes(session.Document()) == one);
    REQUIRE(session.Redo());
    CHECK(wem::ReflectBytes(session.Document()) == two);
    // What it holds already is nothing to take.
    CHECK(edit::ChangeSoftRegion(session.Document(), 0, profile, made, boxPoints, {}).empty());

    // Out: the tube leaves, and the Bulge that stood on it starts again on the box.
    REQUIRE(session.Commit(edit::ChangeSoftRegion(session.Document(), 0, profile, made, {}, tubePoints)));
    CHECK(body().meshes == std::vector<u32>{box});
    CHECK(!model().meshes[tube].attributes.has(geom::names::kSoftBody, geom::Domain::Vertex));
    REQUIRE(body().effects.size() == 2u);
    CHECK(body().effect(bulge)->place.mesh == box);
    CHECK(wem::SoftSpansOf(session.Document(), 0, 0, made, inflate).size() == 1u);
    {
        wem::Diagnostics sound;
        wem::CheckPhysics(model(), sound);
        CHECK(!sound.hasErrors());
    }
    // Its last mesh cannot leave it: that is Remove.
    CHECK(std::string(edit::CanChangeSoftRegion(session.Document(), 0, made, {}, boxPoints)) == "soft.refused.last");
    CHECK(edit::ChangeSoftRegion(session.Document(), 0, profile, made, {}, boxPoints).empty());
    REQUIRE(session.Undo());
    CHECK(wem::ReflectBytes(session.Document()) == two);

    // Another body's points are not this one's to take.
    {
        edit::EditSession pair{Figure(), profile};
        u32 first = 0, second = 0;
        REQUIRE(pair.Commit(edit::MakeSoft(pair.Document(), 0, profile, tubePoints, options, &first)));
        REQUIRE(pair.Commit(edit::MakeSoft(pair.Document(), 0, profile, boxPoints, {}, &second)));
        CHECK(std::string(edit::CanChangeSoftRegion(pair.Document(), 0, first, boxPoints, {})) ==
              "soft.refused.taken");
        CHECK(edit::ChangeSoftRegion(pair.Document(), 0, profile, first, boxPoints, {}).empty());
        const std::vector<edit::SoftMeshRow> rows = edit::SoftMeshRows(pair.Document(), 0, first);
        REQUIRE(rows.size() == 2u);
        CHECK(rows[1].other == second);
        CHECK(rows[1].free == 0u);
    }

    // A part that rode rigidly is soft as the rest once the region names it.
    {
        edit::EditSession riding{Figure(), profile};
        edit::SoftMakeOptions ridden = options;
        ridden.riders.push_back(wem::SoftPart{box, wem::kInvalidIndex});
        u32 id = 0;
        REQUIRE(riding.Commit(edit::MakeSoft(riding.Document(), 0, profile, tubePoints, ridden, &id)));
        const auto record = [&]() -> const wem::SoftBody& { return *riding.Document().models[0].physics.softBody(id); };
        REQUIRE(record().riders.size() == 1u);
        {
            const std::vector<edit::SoftMeshRow> rows = edit::SoftMeshRows(riding.Document(), 0, id);
            CHECK(rows[1].rides == 8u);
            CHECK(rows[1].held == 0u);
        }
        REQUIRE(riding.Commit(edit::ChangeSoftRegion(riding.Document(), 0, profile, id, boxPoints, {})));
        CHECK(record().riders.empty());
        for (const wem::SoftLump& lump : record().lumps)
            CHECK(lump.rider == 0);
        const wem::Mesh& mesh = riding.Document().models[0].meshes[box];
        CHECK(!mesh.attributes.has(geom::names::kSoftJoined, geom::Domain::Vertex));
        CHECK(mesh.attributes.get<f32>(geom::names::kSoftSoftness, geom::Domain::Vertex)[0] == 1.0f);
        CHECK(edit::SoftMeshRows(riding.Document(), 0, id)[1].held == 8u);
        // Out again, it has left: nothing of it rides.
        REQUIRE(riding.Commit(edit::ChangeSoftRegion(riding.Document(), 0, profile, id, {}, boxPoints)));
        CHECK(record().riders.empty());
        CHECK(record().meshes == std::vector<u32>{tube});
        CHECK(!mesh.attributes.has(geom::names::kSoftBody, geom::Domain::Vertex));
    }
}

TEST_CASE("soft a region changed under a bake sends the clip back to its source", "[soft][edits][region][bake]") {
    const wem::ProfileId profile = wem::ProfileId::Wc3Reforged;
    const u32 tube = 0, box = 1;
    edit::EditSession session{Figure(), profile};
    const auto model = [&]() -> const wem::Model& { return session.Document().models[0]; };
    edit::SoftMakeOptions options;
    options.detail = 6;
    u32 made = 0;
    REQUIRE(session.Commit(
        edit::MakeSoft(session.Document(), 0, profile, edit::SoftRegionOfMeshes(model(), {&tube, 1}), options, &made)));
    u32 inflate = 0;
    REQUIRE(session.Commit(
        edit::AddSoftEffect(session.Document(), 0, made, wem::SoftEffectKind::Inflate, &inflate)));
    const wem::SoftSpan span{0.0f, 1.0f, 0.0f, 0.0f};
    REQUIRE(session.Commit(edit::SetSoftSpansIn(session.Document(), 0, {0}, made, inflate, {&span, 1})));
    REQUIRE(BakeThrough(session, {0}).reports.size() == 1u);
    REQUIRE(edit::SoftBakeStateOf(session.Document(), 0, 0) == edit::SoftBakeState::Baked);
    const std::vector<u8> baked = wem::ReflectBytes(session.Document());

    u32 unbaked = 0;
    REQUIRE(session.Commit(edit::ChangeSoftRegion(session.Document(), 0, profile, made,
                                                  edit::SoftRegionOfMeshes(model(), {&box, 1}), {}, nullptr,
                                                  &unbaked)));
    CHECK(unbaked == 1u);
    CHECK(edit::SoftBakeStateOf(session.Document(), 0, 0) == edit::SoftBakeState::Unbaked);
    REQUIRE(session.Undo());
    CHECK(wem::ReflectBytes(session.Document()) == baked);
}

TEST_CASE("soft an .m3 export bakes the clips a soft body moves in, as asked", "[soft][edits][sc2]") {
    // StarCraft II runs its own bodies and cloth but no soft body: the export
    // bakes the soft clips when asked, and keeps the game editor's rules.
    edit::EditSession session{Figure(), wem::ProfileId::Wc3Reforged};
    u32 made = 0, effect = 0;
    REQUIRE(session.Commit(edit::MakeSoft(session.Document(), 0, wem::ProfileId::Wc3Reforged,
                                          Upper(session.Document().models[0]), {}, &made)));
    REQUIRE(session.Commit(edit::AddSoftEffect(session.Document(), 0, made, wem::SoftEffectKind::Jiggle, &effect)));
    REQUIRE_FALSE(wem::UnbakedSoftClips(session.Document()).empty());
    StagePhysics stage;
    const wem::StageHooks stageHooks = stage.Hooks();
    const auto exported = [&](bool bake) {
        io::M3ExportOptions options;
        options.stageHooks = &stageHooks;
        options.bakePhysics = bake;
        options.bakeHooksFor = &StagePhysics::OwnBakeHooks;
        return io::ConvertWemToM3(session.Document(), options);
    };
    const io::M3ExportResult still = exported(false);
    REQUIRE(still.ok());
    CHECK(still.diagnostics.countOf(wem::DiagCode::AnimStageBaked) == 0);
    const io::M3ExportResult baked = exported(true);
    REQUIRE(baked.ok());
    CHECK(baked.diagnostics.countOf(wem::DiagCode::AnimStageBaked) > 0);
    // Not shared-id: its byte scan reads this figure's small ids in bones'
    // visibility rests and parent indices, where a shipped id never lands.
    for (const ::whiteout::m3::EditorRuleFailure& failure :
         ::whiteout::m3::CheckEditorRules(*baked.model, ::whiteout::m3::Engine::StarCraft2)) {
        CAPTURE(failure.rule, failure.message);
        CHECK(failure.rule == "shared-id");
    }
}
