// Physics ▸ Cloth (EDIT_MODE_PHYSICS_CLOTH_DESIGN.md): the cloth made from the
// faces of a mesh, its cage, the Test's host and the bake, judged gate by gate
// (§15) on a figure whose cape is skinned to a bone chain of its own.
#include "edit/edit_session.h"
#include "edit/physics_cloth.h"
#include "edit/physics_edits.h"
#include "edit/physics_forces.h"
#include "edit/physics_problems.h"
#include "edit/physics_simulate.h"
#include "export/cloth_host.h"
#include "export/pose_stage_physics.h"
#include "io/wem/wem_export.h"

#include <whiteout/models/wem/anim/stage_bake.h>
#include <whiteout/models/wem/anim/stages.h>
#include <whiteout/models/wem/converters.h>
#include <whiteout/models/wem/geometry/builder.h>
#include <whiteout/models/wem/parser.h>
#include <whiteout/models/wem/physics/cloth_bake.h>
#include <whiteout/models/wem/physics/bake.h>
#include <whiteout/models/wem/physics/cloth_cage.h>
#include <whiteout/models/wem/physics/crossing.h>
#include <whiteout/models/wem/physics/materials.h>
#include <whiteout/models/wem/physics/references.h>
#include <whiteout/models/wem/reflect_bytes.h>
#include <whiteout/models/wem/writer.h>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>
#include <set>
#include <sstream>
#include <vector>

using namespace whiteout;
using namespace whiteout::flakes;
namespace wem = ::whiteout::models::wem;
namespace geom = wem::geom;

namespace {

constexpr u32 kRoot = 0, kSpine = 1, kCape1 = 3, kCape2 = 4, kCape3 = 5;
constexpr u32 kCapeColumns = 7, kCapeRows = 9;

/// A figure: a root, a spine with a head, and a cape chain of three bones hung
/// from the spine at its shoulders. Mesh 0 is a tube of radius 5 round the
/// spine from 0 to 50, skinned to it, and a cape behind it, 30 wide and 40
/// long from the shoulders down: its top row on the spine alone, the rest on
/// the cape bone over it, blended into the next. With @p capeOwnSection the
/// cape is section 1; otherwise it lies inside the body's one section, as a
/// Warcraft III cape does.
wem::Document CapeFigure(bool capeOwnSection) {
    wem::Document document;
    document.declare(wem::ProfileId::Wc3Reforged);
    document.defaultProfile = wem::ProfileId::Wc3Reforged;
    wem::Model& model = document.models.emplace_back();
    const auto node = [&](const char* name, u32 parent, Vector3f pivot) {
        wem::Node made;
        made.name = name;
        made.parent = parent;
        made.kind = wem::NodeKind::Bone;
        made.pivot = pivot;
        // As `fromMdx` states one: the pivot difference, nothing turned.
        made.local = wem::Transform::identity();
        made.local.translation = pivot - (parent < model.nodes.size() ? model.nodes.nodes[parent].pivot : Vector3f{0, 0, 0});
        return model.nodes.add(made);
    };
    const u32 root = node("Root", wem::kInvalidNode, {0, 0, 0});
    const u32 spine = node("Spine", root, {0, 0, 10});
    node("Head", spine, {0, 0, 50});
    const u32 cape1 = node("Cape1", spine, {-7, 0, 45});
    const u32 cape2 = node("Cape2", cape1, {-7, 0, 32});
    const u32 cape3 = node("Cape3", cape2, {-7, 0, 18});

    geom::MeshBuilder builder;
    builder.addSection(wem::MeshSection{"Body"});
    const u32 capeSection = capeOwnSection ? builder.addSection(wem::MeshSection{"Cape"}) : 0u;
    constexpr u32 kAround = 8, kRings = 6;
    for (u32 ring = 0; ring < kRings; ++ring) {
        for (u32 k = 0; k < kAround; ++k) {
            const f32 a = 6.2831853f * static_cast<f32>(k) / kAround;
            const geom::VertexId v =
                builder.addVertex(Vector3f{5.0f * std::cos(a), 5.0f * std::sin(a), 10.0f * static_cast<f32>(ring)});
            builder.addInfluence(v, spine, 1.0f);
        }
    }
    for (u32 ring = 0; ring + 1 < kRings; ++ring) {
        for (u32 k = 0; k < kAround; ++k) {
            const u32 a = ring * kAround + k, b = ring * kAround + (k + 1) % kAround;
            builder.addTriangle(geom::VertexId(a), geom::VertexId(b), geom::VertexId(a + kAround));
            builder.addTriangle(geom::VertexId(b), geom::VertexId(b + kAround), geom::VertexId(a + kAround));
        }
    }
    const u32 first = builder.vertexCount();
    for (u32 row = 0; row < kCapeRows; ++row) {
        const f32 z = 45.0f - 5.0f * static_cast<f32>(row);
        for (u32 column = 0; column < kCapeColumns; ++column) {
            const geom::VertexId v =
                builder.addVertex(Vector3f{-7.0f, -15.0f + 5.0f * static_cast<f32>(column), z});
            if (row == 0) {
                builder.addInfluence(v, spine, 1.0f);
                continue;
            }
            // Down the chain: each bone owns its third, blended into the next.
            const f32 along = static_cast<f32>(row) / static_cast<f32>(kCapeRows - 1) * 3.0f;
            const u32 bone = along < 1.0f ? cape1 : along < 2.0f ? cape2 : cape3;
            const f32 into = along - std::floor(along);
            if (bone != cape3 && into > 0.5f) {
                builder.addInfluence(v, bone, 1.5f - into);
                builder.addInfluence(v, bone == cape1 ? cape2 : cape3, into - 0.5f);
            } else {
                builder.addInfluence(v, bone, 1.0f);
            }
        }
    }
    for (u32 row = 0; row + 1 < kCapeRows; ++row) {
        for (u32 column = 0; column + 1 < kCapeColumns; ++column) {
            const u32 a = first + row * kCapeColumns + column;
            builder.addTriangle(geom::VertexId(a), geom::VertexId(a + kCapeColumns), geom::VertexId(a + 1),
                                capeSection);
            builder.addTriangle(geom::VertexId(a + 1), geom::VertexId(a + kCapeColumns),
                                geom::VertexId(a + kCapeColumns + 1), capeSection);
        }
    }
    model.meshes.push_back(builder.build().mesh);
    (void)kRoot;
    (void)kSpine;
    (void)kCape1;
    (void)kCape2;
    (void)kCape3;
    return document;
}

/// A head with a ponytail: a tube of radius 1.5, eight round, fifteen rings
/// from z 48 down to 20, round a chain of three tail bones hung from the head;
/// its top ring on the head alone, the rest on the tail bone over it.
wem::Document TailFigure() {
    wem::Document document;
    document.declare(wem::ProfileId::Wc3Reforged);
    document.defaultProfile = wem::ProfileId::Wc3Reforged;
    wem::Model& model = document.models.emplace_back();
    const auto node = [&](const char* name, u32 parent, Vector3f pivot) {
        wem::Node made;
        made.name = name;
        made.parent = parent;
        made.kind = wem::NodeKind::Bone;
        made.pivot = pivot;
        // As `fromMdx` states one: the pivot difference, nothing turned.
        made.local = wem::Transform::identity();
        made.local.translation = pivot - (parent < model.nodes.size() ? model.nodes.nodes[parent].pivot : Vector3f{0, 0, 0});
        return model.nodes.add(made);
    };
    const u32 root = node("Root", wem::kInvalidNode, {0, 0, 0});
    const u32 head = node("Head", root, {0, 0, 50});
    const u32 tail1 = node("Tail1", head, {0, -5, 48});
    const u32 tail2 = node("Tail2", tail1, {0, -5, 38});
    const u32 tail3 = node("Tail3", tail2, {0, -5, 29});
    geom::MeshBuilder builder;
    builder.addSection(wem::MeshSection{"Hair"});
    constexpr u32 kAround = 8, kRings = 15;
    for (u32 ring = 0; ring < kRings; ++ring) {
        const f32 z = 48.0f - 2.0f * static_cast<f32>(ring);
        const u32 bone = ring == 0 ? head : z > 38.0f ? tail1 : z > 29.0f ? tail2 : tail3;
        for (u32 k = 0; k < kAround; ++k) {
            const f32 a = 6.2831853f * static_cast<f32>(k) / kAround;
            const geom::VertexId v = builder.addVertex(Vector3f{1.5f * std::cos(a), -5.0f + 1.5f * std::sin(a), z});
            builder.addInfluence(v, bone, 1.0f);
        }
    }
    for (u32 ring = 0; ring + 1 < kRings; ++ring) {
        for (u32 k = 0; k < kAround; ++k) {
            const u32 a = ring * kAround + k, b = ring * kAround + (k + 1) % kAround;
            builder.addTriangle(geom::VertexId(a), geom::VertexId(a + kAround), geom::VertexId(b));
            builder.addTriangle(geom::VertexId(b), geom::VertexId(a + kAround), geom::VertexId(b + kAround));
        }
    }
    // A triangle on the head, so the head skins more than the hair.
    std::array<geom::VertexId, 3> face;
    for (u32 k = 0; k < 3; ++k) {
        face[k] = builder.addVertex(Vector3f{static_cast<f32>(k) - 1.0f, 2.0f, k == 1 ? 53.0f : 51.0f});
        builder.addInfluence(face[k], head, 1.0f);
    }
    builder.addTriangle(face[0], face[1], face[2]);
    model.meshes.push_back(builder.build().mesh);
    return document;
}

/// @p document's cape with a lining one unit behind it, facing the other way,
/// skinned as it is, in the cape's own section. When @p closed, a rim joins
/// the two along the sides and the hem: a cape modelled with thickness.
void AddLining(wem::Document& document, bool closed = false) {
    wem::Mesh& mesh = document.models[0].meshes[0];
    geom::MeshBuilder builder;
    builder.addSection(mesh.sections[0]);
    builder.addSection(mesh.sections[1]);
    const auto positions = mesh.attributes.get<Vector3f>(geom::names::kPosition, geom::Domain::Vertex);
    for (u32 v = 0; v < positions.size(); ++v) {
        const geom::VertexId made = builder.addVertex(positions[v]);
        for (const geom::Influence& influence : mesh.skin.forVertex(v))
            builder.addInfluence(made, influence.bone, influence.weight);
    }
    const geom::FaceSet& set = mesh.faceSet();
    const auto sections = mesh.faceSections();
    for (std::size_t f = 0, corner = 0; f < set.faceValence.size(); corner += set.faceValence[f], ++f)
        builder.addTriangle(geom::VertexId(set.cornerVertex[corner]), geom::VertexId(set.cornerVertex[corner + 1]),
                            geom::VertexId(set.cornerVertex[corner + 2]), sections[f]);
    // The lining: the cape's points one unit further back, wound the other way.
    const u32 first = builder.vertexCount();
    std::vector<u32> cape;
    for (const u32 f : wem::SectionFaces(mesh, 1))
        for (u32 k = 0; k < 3; ++k)
            cape.push_back(set.cornerVertex[f * 3 + k]);
    std::sort(cape.begin(), cape.end());
    cape.erase(std::unique(cape.begin(), cape.end()), cape.end());
    std::vector<u32> liningOf(positions.size(), ~0u);
    for (const u32 v : cape) {
        liningOf[v] = builder.vertexCount();
        const geom::VertexId made = builder.addVertex(positions[v] - Vector3f{1.0f, 0.0f, 0.0f});
        for (const geom::Influence& influence : mesh.skin.forVertex(v))
            builder.addInfluence(made, influence.bone, influence.weight);
    }
    (void)first;
    for (const u32 f : wem::SectionFaces(mesh, 1))
        builder.addTriangle(geom::VertexId(liningOf[set.cornerVertex[f * 3]]),
                            geom::VertexId(liningOf[set.cornerVertex[f * 3 + 2]]),
                            geom::VertexId(liningOf[set.cornerVertex[f * 3 + 1]]), 1);
    if (closed) {
        // The cape's points are its grid, row by row, from the first.
        const auto at = [&](u32 row, u32 column) { return cape.front() + row * kCapeColumns + column; };
        std::vector<std::pair<u32, u32>> rim;
        for (u32 row = 0; row + 1 < kCapeRows; ++row) {
            rim.emplace_back(at(row, 0), at(row + 1, 0));
            rim.emplace_back(at(row, kCapeColumns - 1), at(row + 1, kCapeColumns - 1));
        }
        for (u32 column = 0; column + 1 < kCapeColumns; ++column)
            rim.emplace_back(at(kCapeRows - 1, column), at(kCapeRows - 1, column + 1));
        // Each quad wound to face out of the cape's middle.
        const Vector3f middle{-7.5f, 0.0f, 25.0f};
        for (auto [a, b] : rim) {
            const Vector3f n = cross(positions[b] - positions[a], Vector3f{-1.0f, 0.0f, 0.0f});
            if (n.dot((positions[a] + positions[b]) * 0.5f - middle) < 0.0f)
                std::swap(a, b);
            builder.addTriangle(geom::VertexId(a), geom::VertexId(b), geom::VertexId(liningOf[a]), 1);
            builder.addTriangle(geom::VertexId(b), geom::VertexId(liningOf[b]), geom::VertexId(liningOf[a]), 1);
        }
    }
    mesh = builder.build().mesh;
}

/// @p document's mesh with a coarse sheet of the user's own a fifth of a unit
/// in front of the cape, four by five points and unskinned, in the body's
/// section: a cage modelled by hand. Returns its faces.
std::vector<u32> AddOwnCage(wem::Document& document) {
    wem::Mesh& mesh = document.models[0].meshes[0];
    geom::MeshBuilder builder;
    for (const wem::MeshSection& section : mesh.sections)
        builder.addSection(section);
    const auto positions = mesh.attributes.get<Vector3f>(geom::names::kPosition, geom::Domain::Vertex);
    for (u32 v = 0; v < positions.size(); ++v) {
        const geom::VertexId made = builder.addVertex(positions[v]);
        for (const geom::Influence& influence : mesh.skin.forVertex(v))
            builder.addInfluence(made, influence.bone, influence.weight);
    }
    const geom::FaceSet& set = mesh.faceSet();
    const auto sections = mesh.faceSections();
    for (std::size_t f = 0; f < set.faceValence.size(); ++f)
        builder.addTriangle(geom::VertexId(set.cornerVertex[f * 3]), geom::VertexId(set.cornerVertex[f * 3 + 1]),
                            geom::VertexId(set.cornerVertex[f * 3 + 2]), sections[f]);
    const u32 first = builder.vertexCount();
    for (u32 row = 0; row < 5; ++row)
        for (u32 column = 0; column < 4; ++column)
            builder.addVertex(Vector3f{-6.8f, -15.0f + 10.0f * static_cast<f32>(column), 45.0f - 10.0f * static_cast<f32>(row)});
    std::vector<u32> faces;
    u32 face = static_cast<u32>(set.faceValence.size());
    for (u32 row = 0; row + 1 < 5; ++row)
        for (u32 column = 0; column + 1 < 4; ++column) {
            const u32 a = first + row * 4 + column;
            builder.addTriangle(geom::VertexId(a), geom::VertexId(a + 4), geom::VertexId(a + 1), 0);
            builder.addTriangle(geom::VertexId(a + 1), geom::VertexId(a + 4), geom::VertexId(a + 5), 0);
            faces.push_back(face++);
            faces.push_back(face++);
        }
    mesh = builder.build().mesh;
    return faces;
}

bool NoPhysicsErrors(const wem::Model& model) {
    wem::Diagnostics out;
    wem::CheckPhysics(model, out);
    for (const wem::Diagnostic& d : out.all())
        if (d.severity == wem::Severity::Error)
            UNSCOPED_INFO(d.message);
    return !out.hasErrors();
}

const std::vector<u32> kCapeBones{kCape1, kCape2, kCape3};

/// The cape's faces, chosen by its bones as *By bone* chooses them.
std::vector<u32> CapeFaces(const wem::Document& document) {
    return wem::FacesByBone(document.models[0].meshes[0], kCapeBones);
}

/// Per vertex of @p mesh, whether a face of @p section uses it.
std::vector<u8> SectionVertices(const wem::Mesh& mesh, u32 section) {
    std::vector<u8> used(mesh.vertexCount(), 0);
    const geom::FaceSet& set = mesh.faceSet();
    const auto sections = mesh.faceSections();
    for (std::size_t f = 0, corner = 0; f < set.faceValence.size(); corner += set.faceValence[f], ++f)
        for (u32 k = 0; k < set.faceValence[f]; ++k)
            if (sections[f] == section)
                used[set.cornerVertex[corner + k]] = 1;
    return used;
}

bool Reported(const wem::Diagnostics& diagnostics, wem::DiagCode code) {
    return !diagnostics.byCode(code).empty();
}

} // namespace

// ============================================================================
// G-C0: the cage leaves the files of games that run no cloth
// ============================================================================

TEST_CASE("G-C0 a Warcraft III file goes without the cloth's cage", "[cloth][g-c0]") {
    wem::Document document = CapeFigure(true);
    REQUIRE(edit::MakeCloth(document, 0, 0, 1, nullptr).changed);
    REQUIRE(document.models[0].meshes[0].sections.size() == 3u);

    // The viewport's view: one geoset per section, the cage hidden at alpha 0.
    const wem::Result<mdx::Model> drawn = wem::MdxConverter{}.toMdx(document, wem::ProfileId::Wc3Reforged, 1000);
    REQUIRE(drawn.ok());
    CHECK(drawn.value->geosets.size() == 3u);

    io::MdxExportOptions options;
    options.rescale = false;
    const io::MdxExportResult file = io::ConvertWemToMdx(document, options);
    REQUIRE(file.ok());
    REQUIRE(file.model->geosets.size() == 2u);
    // The cape keeps its faces and its own skin; nothing is hidden.
    CHECK(file.model->geosets[1].faces.size() == (kCapeColumns - 1) * (kCapeRows - 1) * 2 * 3);
    for (const mdx::GeosetAnimation& animation : file.model->geosetAnimations)
        CHECK(animation.alpha != 0.0f);
    CHECK(Reported(file.diagnostics, wem::DiagCode::PhysicsUnsupported));
    // The document is untouched.
    CHECK(document.models[0].physics.cloths.size() == 1u);
}

TEST_CASE("G-C0 a document with no cloth exports as before", "[cloth][g-c0]") {
    const wem::Document document = CapeFigure(true);
    io::MdxExportOptions options;
    options.rescale = false;
    const io::MdxExportResult file = io::ConvertWemToMdx(document, options);
    REQUIRE(file.ok());
    CHECK(file.model->geosets.size() == 2u);
    wem::Document dropped = document;
    wem::Diagnostics ignored;
    CHECK(wem::DropClothForProfile(dropped, wem::ProfileId::Wc3Reforged, ignored) == 0u);
}

TEST_CASE("G-C0 World of Warcraft never draws a cage", "[cloth][g-c0]") {
    wem::Document document = CapeFigure(true);
    document.declare(wem::ProfileId::Wow);
    REQUIRE(edit::MakeCloth(document, 0, 0, 1, nullptr).changed);
    const wem::Result<m2::Model> converted = wem::M2Converter{}.toM2(document, wem::ProfileId::Wow);
    REQUIRE(converted.ok());
    REQUIRE(converted.value->skinProfiles.size() == 1u);
    CHECK(converted.value->skinProfiles[0].submeshes.size() == 2u);
}

TEST_CASE("G-C0 a bake reports a Cloth stage its host cannot step", "[cloth][g-c0]") {
    wem::Document document = CapeFigure(true);
    wem::Model& model = document.models[0];
    wem::PoseStage stage;
    stage.id = 1;
    stage.name = "Cape";
    stage.kind = wem::StageKind::Cloth;
    stage.driven = {kCape1, kCape2, kCape3};
    model.poseStages.push_back(stage);
    wem::Clip clip;
    clip.name = "Stand";
    clip.model = 0;
    clip.duration = 1.0f;
    clip.containers.emplace_back();
    document.clips.push_back(clip);

    bool stepped = false;
    wem::StageHooks hooks;
    hooks.step = [&](const wem::Document&, u32, const wem::PoseStage&, wem::Pose&, f32) {
        stepped = true;
        return true;
    };
    hooks.steps = [](wem::StageKind kind) { return kind == wem::StageKind::Ragdoll; };
    wem::Diagnostics diagnostics;
    wem::BakeStages(document, wem::ProfileId::Wc3Reforged, &hooks, diagnostics);
    CHECK_FALSE(stepped);
    CHECK(Reported(diagnostics, wem::DiagCode::AnimStageNotBaked));
    // Nothing keyed the cape's bones where the animation left them.
    for (const wem::SubTrackContainer& container : document.clips[0].containers)
        CHECK(container.subTracks.empty());
}

// ============================================================================
// G-C1: faces chosen by bone, made a cloth, deleted back to the byte
// ============================================================================

TEST_CASE("G-C1 by bone chooses the cape inside the body", "[cloth][g-c1]") {
    const wem::Document document = CapeFigure(false);
    const std::vector<u32> faces = CapeFaces(document);
    // The tube is the spine's and stays out; the cape's rows below its top
    // are in, and so is half the band its top row hangs from.
    CHECK(faces.size() == (kCapeColumns - 1) * (kCapeRows - 2) * 2 + (kCapeColumns - 1));
    const std::vector<u32> proposed = wem::ProposeClothBones(document.models[0], 0, faces);
    CHECK(proposed == kCapeBones);
    const wem::ClothRecipe recipe = wem::DefaultClothRecipe(document.models[0], 0, faces);
    CHECK(recipe.name == "Cloth01");
    CHECK(recipe.bones == kCapeBones);
    CHECK(recipe.bakeInto == wem::ClothBakeInto::Bones);
}

TEST_CASE("G-C1 make cloth splits the faces out and pins the hang line", "[cloth][g-c1]") {
    wem::Document document = CapeFigure(false);
    const std::vector<u32> faces = CapeFaces(document);
    const wem::Mesh before = document.models[0].meshes[0];
    const wem::ClothRecipe recipe = wem::DefaultClothRecipe(document.models[0], 0, faces);
    const wem::ClothPreview preview = wem::PreviewCloth(document.models[0], 0, faces, recipe);
    CHECK(preview.faces == faces.size());
    CHECK(preview.kind == wem::ClothCageKind::AsModelled);
    CHECK(preview.pinned > 0u);
    CHECK_FALSE(preview.hangLine.empty());

    wem::Diagnostics diagnostics;
    const u32 id = wem::MakeClothFromFaces(document, 0, 0, faces, recipe, diagnostics);
    REQUIRE(id != 0u);
    const wem::Model& model = document.models[0];
    const wem::Mesh& mesh = model.meshes[0];
    const wem::Cloth& cloth = *model.physics.cloth(id);
    REQUIRE(mesh.sections.size() == 3u);
    CHECK(mesh.sections[1].name == "Body (cloth)");
    CHECK(wem::hasFlag(mesh.sections[1].flags, wem::SectionFlags::ClothInfluenced));
    CHECK(mesh.sections[2].name == "Cloth01 cage");
    CHECK(wem::hasFlag(mesh.sections[2].flags, wem::SectionFlags::ClothSimulated));
    CHECK(wem::hasFlag(mesh.sections[2].flags, wem::SectionFlags::Hidden));
    CHECK(cloth.cage == (wem::SectionRef{0, 2}));
    REQUIRE(cloth.bindings.size() == 1u);
    CHECK(cloth.bindings[0].section == (wem::SectionRef{0, 1}));
    REQUIRE(cloth.recipe.has_value());
    CHECK(cloth.recipe->from == std::vector<u32>{0});
    CHECK(wem::MatchClothPreset(cloth) == wem::kClothMedium);
    CHECK(wem::SectionFaces(mesh, 1).size() == faces.size());
    CHECK(wem::SectionFaces(mesh, 0).size() == wem::SectionFaces(before, 0).size() - faces.size());

    // The pins hang from the shoulders, off the cape's bones; every other
    // particle moves.
    const auto positions = mesh.attributes.get<Vector3f>(geom::names::kPosition, geom::Domain::Vertex);
    const auto movable = mesh.attributes.get<u8>(geom::names::kClothMovable, geom::Domain::Vertex);
    const std::vector<f32> share = wem::BoneShare(mesh, kCapeBones);
    const std::vector<u8> particle = SectionVertices(mesh, 2);
    u32 pinned = 0, free = 0;
    for (u32 v = 0; v < particle.size(); ++v) {
        if (particle[v] == 0)
            continue;
        if (movable[v] == 0) {
            ++pinned;
            CHECK(positions[v].z >= 40.0f);
            CHECK(share[v] == 0.0f);
        } else {
            ++free;
            CHECK(share[v] >= recipe.threshold);
        }
    }
    CHECK(pinned == preview.pinned);
    CHECK(pinned + free == preview.particles);
    // Every drawn point of the cape follows the cage.
    const auto lanes = mesh.attributes.get<std::array<u32, 4>>(geom::names::kClothBindVertex, geom::Domain::Vertex);
    const std::vector<u8> drawn = SectionVertices(mesh, 1);
    for (u32 v = 0; v < drawn.size(); ++v) {
        if (drawn[v] == 0)
            continue;
        CHECK(lanes[v][0] != geom::kInvalidId);
        for (const u32 lane : lanes[v])
            if (lane != geom::kInvalidId)
                CHECK(particle[lane] == 1);
    }
    CHECK(NoPhysicsErrors(model));
}

TEST_CASE("G-C1 delete cloth gives the mesh back to the byte", "[cloth][g-c1]") {
    wem::Document document = CapeFigure(false);
    const std::vector<u32> faces = CapeFaces(document);
    const wem::Mesh before = document.models[0].meshes[0];
    wem::Diagnostics diagnostics;
    const u32 id = wem::MakeClothFromFaces(document, 0, 0, faces,
                                           wem::DefaultClothRecipe(document.models[0], 0, faces), diagnostics);
    REQUIRE(id != 0u);
    REQUIRE(wem::DeleteCloth(document, 0, id, diagnostics));
    CHECK(document.models[0].physics.cloths.empty());
    CHECK(wem::SameReflected(document.models[0].meshes[0], before));
}

TEST_CASE("G-C1 an even cage has the particles asked for, pinned at the top", "[cloth][g-c1]") {
    wem::Document document = CapeFigure(false);
    const std::vector<u32> faces = CapeFaces(document);
    wem::ClothRecipe recipe = wem::DefaultClothRecipe(document.models[0], 0, faces);
    recipe.particles = 24;
    recipe.cage = wem::ClothCageKind::Reduced;
    const wem::ClothPreview preview = wem::PreviewCloth(document.models[0], 0, faces, recipe);
    CHECK(preview.kind == wem::ClothCageKind::Reduced);
    CHECK(preview.particles == 24u);
    CHECK(preview.cage.points.size() == 24u);
    wem::Diagnostics diagnostics;
    const u32 id = wem::MakeClothFromFaces(document, 0, 0, faces, recipe, diagnostics);
    REQUIRE(id != 0u);
    const wem::Model& model = document.models[0];
    const wem::Mesh& mesh = model.meshes[0];
    const auto positions = mesh.attributes.get<Vector3f>(geom::names::kPosition, geom::Domain::Vertex);
    const auto movable = mesh.attributes.get<u8>(geom::names::kClothMovable, geom::Domain::Vertex);
    const std::vector<u8> particle = SectionVertices(mesh, model.physics.cloth(id)->cage.section);
    u32 pinned = 0, particles = 0;
    for (u32 v = 0; v < particle.size(); ++v) {
        particles += particle[v];
        if (particle[v] != 0 && movable[v] == 0) {
            ++pinned;
            // Where the rule pins: the top row, on the spine alone.
            CHECK(positions[v].z >= 40.0f);
        }
    }
    CHECK(pinned > 0u);
    CHECK(particles == preview.particles);
    CHECK(NoPhysicsErrors(model));
}

TEST_CASE("G-C1 a remake keeps the cloth and its id", "[cloth][g-c1]") {
    wem::Document document = CapeFigure(false);
    const std::vector<u32> faces = CapeFaces(document);
    wem::ClothRecipe recipe = wem::DefaultClothRecipe(document.models[0], 0, faces);
    wem::Diagnostics diagnostics;
    const u32 id = wem::MakeClothFromFaces(document, 0, 0, faces, recipe, diagnostics);
    REQUIRE(id != 0u);
    document.models[0].physics.cloths[0].damping = 7.0f;
    recipe.particles = 20;
    const std::vector<u32> own = wem::ClothFaces(document.models[0], *document.models[0].physics.cloth(id));
    REQUIRE(wem::RemakeCloth(document, 0, id, own, recipe, diagnostics));
    const wem::Model& model = document.models[0];
    REQUIRE(model.physics.cloths.size() == 1u);
    CHECK(model.physics.cloths[0].id == id);
    CHECK(model.physics.cloths[0].damping == 7.0f);
    CHECK(model.physics.cloths[0].recipe->particles == 20u);
    CHECK(model.meshes[0].sections.size() == 3u);
    CHECK(NoPhysicsErrors(model));
}

TEST_CASE("G-C1 make cloth and delete cloth undo to the byte", "[cloth][g-c1]") {
    edit::EditSession session{CapeFigure(false), wem::ProfileId::Wc3Reforged};
    edit::ChosenFaces chosen;
    chosen.mesh = 0;
    chosen.faces = CapeFaces(session.Document());
    REQUIRE(edit::CanMakeClothFrom(session.Document(), 0, chosen) == nullptr);
    const wem::ClothRecipe recipe = wem::DefaultClothRecipe(session.Document().models[0], 0, chosen.faces);

    const wem::Document before = session.Document();
    std::vector<u32> made;
    edit::PhysicsEdit make = edit::MakeClothFrom(session.Document(), 0, chosen, recipe, &made);
    REQUIRE_FALSE(make.empty());
    REQUIRE(made.size() == 1u);
    REQUIRE(session.Commit(std::move(make)));
    const wem::Document cloth = session.Document();
    REQUIRE(session.Undo());
    CHECK(wem::SameReflected(session.Document(), before));
    REQUIRE(session.Redo());
    CHECK(wem::SameReflected(session.Document(), cloth));
    // Chosen again, the same faces are refused: they are cloth already.
    CHECK(edit::CanMakeClothFrom(session.Document(), 0, chosen) != nullptr);

    REQUIRE(session.Commit(edit::DeleteCloth(session.Document(), 0, made[0])));
    CHECK(wem::SameReflected(session.Document().models[0].meshes, before.models[0].meshes));
    REQUIRE(session.Undo());
    CHECK(wem::SameReflected(session.Document(), cloth));
}

TEST_CASE("G-C1 a split carries its section's channels and keys", "[cloth][g-c1]") {
    wem::Document document = CapeFigure(false);
    wem::Model& model = document.models[0];
    wem::AnimChannel alpha;
    alpha.id = model.animChannels.nextFreeId();
    alpha.target.kind = wem::TrackTarget::Kind::Section;
    alpha.target.mesh = 0;
    alpha.target.sub = 0;
    alpha.target.channel = wem::Channel::Alpha;
    alpha.valueType = geom::AttrType::F32;
    model.animChannels.add(alpha);
    wem::Clip clip;
    clip.name = "Death";
    clip.model = 0;
    clip.duration = 1.0f;
    wem::SubTrack track;
    track.channel = alpha.id;
    track.times = {0.0f, 1.0f};
    const f32 values[] = {1.0f, 0.0f};
    track.values.resize(sizeof values);
    std::memcpy(track.values.data(), values, sizeof values);
    clip.containers.emplace_back().subTracks.push_back(track);
    document.clips.push_back(clip);

    edit::EditSession session{document, wem::ProfileId::Wc3Reforged};
    edit::ChosenFaces chosen;
    chosen.mesh = 0;
    chosen.faces = CapeFaces(session.Document());
    const wem::Document before = session.Document();
    REQUIRE(session.Commit(edit::MakeClothFrom(
        session.Document(), 0, chosen, wem::DefaultClothRecipe(session.Document().models[0], 0, chosen.faces),
        nullptr)));
    // The cloth's section fades as the body does.
    u32 sections = 0;
    for (const wem::AnimChannel& channel : session.Document().models[0].animChannels.channels)
        sections += channel.target.kind == wem::TrackTarget::Kind::Section ? 1u : 0u;
    CHECK(sections == 2u);
    CHECK(session.Document().clips[0].containers[0].subTracks.size() == 2u);
    REQUIRE(session.Undo());
    CHECK(wem::SameReflected(session.Document(), before));
}

// ============================================================================
// G-C2: the cages the editor builds
// ============================================================================

TEST_CASE("G-C2 a grid flows down from the hang line", "[cloth][g-c2]") {
    const wem::Document document = CapeFigure(true);
    const std::vector<u32> faces = wem::SectionFaces(document.models[0].meshes[0], 1);
    wem::ClothRecipe recipe = wem::DefaultClothRecipe(document.models[0], 0, faces);
    recipe.particles = 24;
    recipe.cage = wem::ClothCageKind::Grid;
    const wem::ClothSource source = wem::GatherClothSource(document.models[0].meshes[0], 0, faces, recipe.bones);
    const std::vector<u8> pinned = wem::PinPoints(document.models[0].nodes, source, recipe.bones, recipe.threshold);
    const wem::ClothCage cage = wem::BuildCage(document.models[0].nodes, source, pinned, recipe);
    REQUIRE(cage.kind == wem::ClothCageKind::Grid);
    // h = sqrt(1200 / 24): the hang line, 30 long, in four cells; the cape,
    // 40 long, in rows of that.
    const f32 h = std::sqrt(30.0f * 40.0f / 24.0f);
    u32 pinnedRow = 0;
    for (u32 p = 0; p < cage.points.size(); ++p) {
        if (cage.movable[p] == 0) {
            ++pinnedRow;
            CHECK(cage.points[p].z == Catch::Approx(45.0f).margin(0.01f));
        }
    }
    CHECK(pinnedRow == 5u);
    // Every edge within a quarter of h; rows level with the hang line (along
    // y), columns down the fall (along z).
    std::set<std::pair<u32, u32>> edges;
    for (const auto& tri : cage.triangles)
        for (u32 k = 0; k < 3; ++k)
            edges.insert({std::min(tri[k], tri[(k + 1) % 3]), std::max(tri[k], tri[(k + 1) % 3])});
    u32 rows = 0, columns = 0;
    for (const auto& [a, b] : edges) {
        const Vector3f d = cage.points[b] - cage.points[a];
        const f32 length = d.length();
        const f32 fromLevel = std::atan2(std::abs(d.z), std::abs(d.y)) * 57.29578f;
        if (fromLevel < 10.0f) {
            ++rows;
            CHECK(length == Catch::Approx(7.5f).margin(h * 0.25f));
        } else if (fromLevel > 80.0f) {
            ++columns;
            CHECK(length <= h * 1.25f);
        } else {
            // A cell's diagonal.
            CHECK(fromLevel > 25.0f);
            CHECK(fromLevel < 65.0f);
            CHECK(length <= h * 1.25f * 1.4143f);
        }
    }
    CHECK(rows > 0u);
    CHECK(columns > 0u);
    // The hem keeps its outline: the last row on the cape's bottom border.
    f32 lowest = 1e9f;
    for (const Vector3f& p : cage.points)
        lowest = std::min(lowest, p.z);
    CHECK(lowest == Catch::Approx(5.0f).margin(0.05f));
    // The sides on the cape's own sides.
    f32 left = 1e9f, right = -1e9f;
    for (const Vector3f& p : cage.points) {
        left = std::min(left, p.y);
        right = std::max(right, p.y);
    }
    CHECK(left == Catch::Approx(-15.0f).margin(0.05f));
    CHECK(right == Catch::Approx(15.0f).margin(0.05f));
    // Every drawn point within reach of it.
    for (const Vector3f& p : source.points)
        CHECK(wem::BindToCage(cage, p, recipe.reach * source.size()).lanes[0] != wem::kInvalidIndex);
}

namespace {

/// How evenly @p cage spreads: its shortest and longest edge, and its largest
/// face, each over the median.
struct CageSpread {
    f32 shortest = 0.0f, longest = 0.0f, largest = 0.0f;
};
CageSpread SpreadOf(const wem::ClothCage& cage) {
    std::set<std::pair<u32, u32>> edges;
    std::vector<f32> lengths, areas;
    for (const auto& tri : cage.triangles) {
        for (u32 k = 0; k < 3; ++k)
            edges.insert({std::min(tri[k], tri[(k + 1) % 3]), std::max(tri[k], tri[(k + 1) % 3])});
        areas.push_back(
            cross(cage.points[tri[1]] - cage.points[tri[0]], cage.points[tri[2]] - cage.points[tri[0]]).length() * 0.5f);
    }
    for (const auto& [a, b] : edges)
        lengths.push_back((cage.points[b] - cage.points[a]).length());
    if (lengths.empty() || areas.empty())
        return {};
    std::sort(lengths.begin(), lengths.end());
    std::sort(areas.begin(), areas.end());
    const f32 edge = lengths[lengths.size() / 2], area = areas[areas.size() / 2];
    return {lengths.front() / edge, lengths.back() / edge, areas.back() / area};
}

} // namespace

TEST_CASE("G-C2 Auto lays an even cage over more faces than particles", "[cloth][g-c2]") {
    const wem::Document document = CapeFigure(true);
    const std::vector<u32> faces = wem::SectionFaces(document.models[0].meshes[0], 1);
    wem::ClothRecipe recipe = wem::DefaultClothRecipe(document.models[0], 0, faces);
    recipe.particles = 40;
    const wem::ClothSource source = wem::GatherClothSource(document.models[0].meshes[0], 0, faces, recipe.bones);
    const std::vector<u8> pinned = wem::PinPoints(document.models[0].nodes, source, recipe.bones, recipe.threshold);
    const wem::ClothCage cage = wem::BuildCage(document.models[0].nodes, source, pinned, recipe);
    REQUIRE(cage.kind == wem::ClothCageKind::Reduced);
    CHECK(cage.points.size() == 40u);
    // Every edge near one length; no face much larger than the rest.
    const CageSpread spread = SpreadOf(cage);
    CHECK(spread.shortest >= 0.35f);
    CHECK(spread.longest <= 1.8f);
    CHECK(spread.largest <= 2.5f);
    // Its outline on the cape's, the corners kept.
    f32 left = 1e9f, right = -1e9f, low = 1e9f, high = -1e9f;
    for (const Vector3f& p : cage.points) {
        CHECK(p.x == Catch::Approx(-7.0f).margin(1e-3f));
        left = std::min(left, p.y);
        right = std::max(right, p.y);
        low = std::min(low, p.z);
        high = std::max(high, p.z);
    }
    CHECK(left == Catch::Approx(-15.0f).margin(0.05f));
    CHECK(right == Catch::Approx(15.0f).margin(0.05f));
    CHECK(low == Catch::Approx(5.0f).margin(0.05f));
    CHECK(high == Catch::Approx(45.0f).margin(0.05f));
    // Pinned where the rule pins, the top row.
    u32 pins = 0;
    for (u32 p = 0; p < cage.points.size(); ++p)
        if (cage.movable[p] == 0) {
            ++pins;
            CHECK(cage.points[p].z >= 40.0f);
        }
    CHECK(pins > 0u);
    for (const Vector3f& p : source.points)
        CHECK(wem::BindToCage(cage, p, recipe.reach * source.size()).lanes[0] != wem::kInvalidIndex);
}

TEST_CASE("G-C2 a cape modelled with thickness is one even cage inside it", "[cloth][g-c2]") {
    wem::Document document = CapeFigure(true);
    AddLining(document, true);
    const std::vector<u32> faces = wem::SectionFaces(document.models[0].meshes[0], 1);
    wem::ClothRecipe recipe = wem::DefaultClothRecipe(document.models[0], 0, faces);
    recipe.particles = 40;
    const wem::ClothSource source = wem::GatherClothSource(document.models[0].meshes[0], 0, faces, recipe.bones);
    const std::vector<u8> pinned = wem::PinPoints(document.models[0].nodes, source, recipe.bones, recipe.threshold);
    const wem::ClothCage cage = wem::BuildCage(document.models[0].nodes, source, pinned, recipe);
    REQUIRE(cage.kind == wem::ClothCageKind::Reduced);
    CHECK(cage.layers == 2u);
    CHECK(cage.points.size() == 40u);
    // Halfway between the two sides, as even as on one.
    for (const Vector3f& p : cage.points)
        CHECK(p.x == Catch::Approx(-7.5f).margin(1e-3f));
    const CageSpread spread = SpreadOf(cage);
    CHECK(spread.shortest >= 0.35f);
    CHECK(spread.longest <= 1.8f);
    CHECK(spread.largest <= 2.5f);
    // Both sides and the rim follow it.
    const f32 reach = std::max(recipe.reach * source.size(), cage.layerGap * 1.5f);
    for (const Vector3f& p : source.points)
        CHECK(wem::BindToCage(cage, p, reach).lanes[0] != wem::kInvalidIndex);
    wem::Diagnostics diagnostics;
    REQUIRE(wem::MakeClothFromFaces(document, 0, 0, faces, recipe, diagnostics) != 0u);
    CHECK(diagnostics.byCode(wem::DiagCode::ClothTopologyInvalid).empty());
    CHECK(NoPhysicsErrors(document.models[0]));
}

TEST_CASE("G-C2 a strip runs one quad wide down the chain", "[cloth][g-c2]") {
    wem::Document document = TailFigure();
    std::vector<u32> faces = wem::SectionFaces(document.models[0].meshes[0], 0);
    faces.pop_back();
    wem::ClothRecipe recipe = wem::DefaultClothRecipe(document.models[0], 0, faces);
    REQUIRE(recipe.bones.size() == 3u);
    recipe.particles = 16;
    const wem::ClothPreview preview = wem::PreviewCloth(document.models[0], 0, faces, recipe);
    CHECK(preview.kind == wem::ClothCageKind::Strip);
    CHECK(preview.particles == 16u);
    const wem::ClothSource source = wem::GatherClothSource(document.models[0].meshes[0], 0, faces, recipe.bones);
    const std::vector<u8> pinned = wem::PinPoints(document.models[0].nodes, source, recipe.bones, recipe.threshold);
    const wem::ClothCage cage = wem::BuildCage(document.models[0].nodes, source, pinned, recipe);
    REQUIRE(cage.points.size() == 16u);
    // Each station a pair across the tube's middle, half its width apart, the
    // stations falling down the chain.
    for (u32 s = 0; s < 8; ++s) {
        const Vector3f& l = cage.points[s * 2];
        const Vector3f& r = cage.points[s * 2 + 1];
        CHECK(((l + r) * 0.5f - Vector3f{0, -5, (l.z + r.z) * 0.5f}).length() < 0.2f);
        CHECK((r - l).length() == Catch::Approx(1.5f).margin(0.2f));
        if (s > 0)
            CHECK(l.z < cage.points[(s - 1) * 2].z);
        CHECK((cage.movable[s * 2] == 0) == (s == 0));
    }
    CHECK(cage.triangles.size() == 14u);
    // The tube binds to it: its points are the hair round the strip.
    for (const Vector3f& p : source.points)
        CHECK(wem::BindToCage(cage, p, recipe.reach * source.size() + 1.5f).lanes[0] != wem::kInvalidIndex);
}

TEST_CASE("G-C2 a lining and its cape are one cage between them", "[cloth][g-c2]") {
    wem::Document document = CapeFigure(true);
    AddLining(document);
    const std::vector<u32> faces = wem::SectionFaces(document.models[0].meshes[0], 1);
    wem::ClothRecipe recipe = wem::DefaultClothRecipe(document.models[0], 0, faces);
    recipe.cage = wem::ClothCageKind::AsModelled;
    const wem::ClothSource source = wem::GatherClothSource(document.models[0].meshes[0], 0, faces, recipe.bones);
    const std::vector<u8> pinned = wem::PinPoints(document.models[0].nodes, source, recipe.bones, recipe.threshold);
    const wem::ClothCage cage = wem::BuildCage(document.models[0].nodes, source, pinned, recipe);
    CHECK(cage.layers == 2u);
    CHECK(cage.points.size() == kCapeColumns * kCapeRows);
    // Halfway between the two sheets.
    for (const Vector3f& p : cage.points)
        CHECK(p.x == Catch::Approx(-7.5f).margin(1e-3f));
    wem::Diagnostics diagnostics;
    REQUIRE(wem::MakeClothFromFaces(document, 0, 0, faces, recipe, diagnostics) != 0u);
    // Both sheets follow it: no drawn point left out of reach.
    CHECK(diagnostics.byCode(wem::DiagCode::ClothTopologyInvalid).empty());
    CHECK(NoPhysicsErrors(document.models[0]));
}

TEST_CASE("G-C2 a cage of the user's own is the cage as modelled", "[cloth][g-c2]") {
    wem::Document document = CapeFigure(true);
    const std::vector<u32> cageFaces = AddOwnCage(document);
    const std::vector<u32> faces = wem::SectionFaces(document.models[0].meshes[0], 1);
    const wem::Mesh before = document.models[0].meshes[0];
    wem::ClothRecipe recipe = wem::DefaultClothRecipe(document.models[0], 0, faces);
    recipe.cage = wem::ClothCageKind::FromFaces;
    REQUIRE(wem::CanUseCageFaces(document, 0, 0, faces, cageFaces) == nullptr);
    CHECK(wem::CanUseCageFaces(document, 0, 0, faces, faces) != nullptr);
    wem::Diagnostics diagnostics;
    const u32 id = wem::MakeClothFromFaces(document, 0, 0, faces, recipe, diagnostics, cageFaces);
    REQUIRE(id != 0u);
    const wem::Model& model = document.models[0];
    const wem::Mesh& mesh = model.meshes[0];
    const wem::Cloth& cloth = *model.physics.cloth(id);
    REQUIRE(cloth.recipe.has_value());
    CHECK(cloth.recipe->cageFrom == 0u);
    // The user's faces are the cage, not a copy of anything.
    CHECK(wem::SectionFaces(mesh, cloth.cage.section) == cageFaces);
    CHECK(mesh.faceSet().faceValence.size() == before.faceSet().faceValence.size());
    // Its top row pinned off the cape's bones; every particle anchored.
    const std::vector<u8> particle = SectionVertices(mesh, cloth.cage.section);
    const auto movable = mesh.attributes.get<u8>(geom::names::kClothMovable, geom::Domain::Vertex);
    const auto positions = mesh.attributes.get<Vector3f>(geom::names::kPosition, geom::Domain::Vertex);
    u32 pinned = 0;
    for (u32 v = 0; v < particle.size(); ++v) {
        if (particle[v] == 0)
            continue;
        CHECK_FALSE(mesh.skin.forVertex(v).empty());
        pinned += movable[v] == 0 ? 1u : 0u;
        if (movable[v] == 0)
            CHECK(positions[v].z == 45.0f);
    }
    CHECK(pinned == 4u);
    CHECK(diagnostics.byCode(wem::DiagCode::ClothTopologyInvalid).empty());
    CHECK(NoPhysicsErrors(model));

    // A remake keeps it.
    recipe.particles = 20;
    REQUIRE(wem::RemakeCloth(document, 0, id, wem::ClothFaces(document.models[0], *document.models[0].physics.cloth(id)),
                             recipe, diagnostics));
    CHECK(wem::SectionFaces(document.models[0].meshes[0], document.models[0].physics.cloth(id)->cage.section) ==
          cageFaces);
    // Delete gives the user's faces back to their section, drawn again.
    REQUIRE(wem::DeleteCloth(document, 0, id, diagnostics));
    const wem::Mesh& after = document.models[0].meshes[0];
    CHECK(after.sections.size() == before.sections.size());
    for (const u32 f : cageFaces)
        CHECK(after.faceSections()[f] == 0u);
    CHECK_FALSE(wem::hasFlag(after.sections[0].flags, wem::SectionFlags::Hidden));
}

// ============================================================================
// C4: the host the Test runs the cloths on
// ============================================================================

namespace {

/// Every node of @p document's model at rest: what a host steps a still pose on.
std::vector<Matrix44f> RestFrames(const wem::Document& document) {
    std::vector<Matrix44f> frames;
    for (u32 n = 0; n < document.models[0].nodes.size(); ++n)
        frames.push_back(edit::RestFrame(document.models[0].nodes, n));
    return frames;
}

/// The cape of CapeFigure(true) made a cloth, by the Medium preset.
wem::Document CapeCloth() {
    wem::Document document = CapeFigure(true);
    const std::vector<u32> faces = wem::SectionFaces(document.models[0].meshes[0], 1);
    wem::Diagnostics diagnostics;
    REQUIRE(wem::MakeClothFromFaces(document, 0, 0, faces, wem::DefaultClothRecipe(document.models[0], 0, faces),
                                    diagnostics) != 0u);
    return document;
}

Vector3f Origin(const Matrix44f& m) {
    return {m.data[3][0], m.data[3][1], m.data[3][2]};
}

} // namespace

TEST_CASE("C4 the host hangs a cloth from its pins and carries them with their bone", "[cloth][c4]") {
    const wem::Document document = CapeCloth();
    const wem::Mesh& mesh = document.models[0].meshes[0];
    const auto movable = mesh.attributes.get<u8>(geom::names::kClothMovable, geom::Domain::Vertex);
    ClothHost host;
    REQUIRE(host.Build(document, 0));
    std::vector<Matrix44f> frames = RestFrames(document);
    for (u32 s = 0; s < 120; ++s)
        host.Step(frames, 1.0f / 60.0f, {});
    REQUIRE(host.States().size() == 1u);
    const ClothState& state = host.States()[0];
    REQUIRE(state.frames.size() == state.vertex.size());
    u32 pinned = 0;
    for (usize k = 0; k < state.vertex.size(); ++k) {
        const Vector3f at = Origin(state.frames[k]);
        CHECK(std::isfinite(at.x));
        CHECK(std::isfinite(at.z));
        if (movable[state.vertex[k]] == 0) {
            ++pinned;
            CHECK((at - state.rest[k]).length() < 1e-3f);
        } else {
            // Hanging: nothing rises above where it was modelled.
            CHECK(at.z <= state.rest[k].z + 0.05f);
        }
    }
    CHECK(pinned > 0u);

    // The spine carried ten across, and every bone with it: the pins follow.
    for (u32 n = 1; n < frames.size(); ++n)
        frames[n].data[3][1] += 10.0f;
    for (u32 s = 0; s < 60; ++s)
        host.Step(frames, 1.0f / 60.0f, {});
    const ClothState& moved = host.States()[0];
    for (usize k = 0; k < moved.vertex.size(); ++k)
        if (movable[moved.vertex[k]] == 0)
            CHECK((Origin(moved.frames[k]) - (moved.rest[k] + Vector3f{0, 10, 0})).length() < 1e-3f);

    // The drawn cape follows: its top row, bound to pinned particles, exactly.
    const std::vector<ClothHost::Skinned> skinned = host.Skin(document, 0);
    REQUIRE(skinned.size() == 1u);
    const auto positions = mesh.attributes.get<Vector3f>(geom::names::kPosition, geom::Domain::Vertex);
    u32 top = 0;
    for (usize k = 0; k < skinned[0].vertices.size(); ++k) {
        const u32 v = skinned[0].vertices[k];
        if (positions[v].z == 45.0f) {
            ++top;
            CHECK((skinned[0].positions[k] - (positions[v] + Vector3f{0, 10, 0})).length() < 1e-3f);
        }
    }
    CHECK(top == kCapeColumns);
}

TEST_CASE("C4 the floor holds the cloth up", "[cloth][c4]") {
    const wem::Document document = CapeCloth();
    ClothHost host;
    REQUIRE(host.Build(document, 0));
    const std::vector<Matrix44f> frames = RestFrames(document);
    ClothWorld world;
    world.floor = 30.0f;
    for (u32 s = 0; s < 180; ++s)
        host.Step(frames, 1.0f / 60.0f, world);
    f32 lowest = 1e9f;
    for (const Matrix44f& frame : host.States()[0].frames)
        lowest = std::min(lowest, Origin(frame).z);
    CHECK(lowest >= 29.5f);
}

TEST_CASE("C4 the wind blows the cloth", "[cloth][c4]") {
    const wem::Document document = CapeCloth();
    ClothHost calm, windy;
    REQUIRE(calm.Build(document, 0));
    REQUIRE(windy.Build(document, 0));
    const std::vector<Matrix44f> frames = RestFrames(document);
    // Across the sheet, which faces along x: air along it pushes nothing.
    ClothWorld world;
    world.wind = {-60, 0, 0};
    for (u32 s = 0; s < 120; ++s) {
        calm.Step(frames, 1.0f / 60.0f, {});
        windy.Step(frames, 1.0f / 60.0f, world);
    }
    f32 calmX = 0.0f, windyX = 0.0f;
    for (usize k = 0; k < calm.States()[0].frames.size(); ++k) {
        calmX += Origin(calm.States()[0].frames[k]).x;
        windyX += Origin(windy.States()[0].frames[k]).x;
    }
    CHECK(windyX < calmX - 1.0f);
}

namespace {

/// CapeCloth() with a body on the spine: a box, then a capsule 6 round and 30
/// long standing up the spine from its pivot.
wem::Document CapeWithBody(u32* bodyId) {
    wem::Document document = CapeCloth();
    wem::PhysicsSet& physics = document.models[0].physics;
    wem::PhysicsBody body;
    body.id = physics.allocateId();
    body.node = kSpine;
    wem::PhysicsShape box;
    box.kind = wem::PhysicsShapeKind::Box;
    box.halfExtents = {2, 2, 2};
    wem::PhysicsShape capsule;
    capsule.kind = wem::PhysicsShapeKind::Capsule;
    capsule.radius = 6.0f;
    capsule.length = 30.0f;
    capsule.transform.data[3][2] = 15.0f;
    body.shapes = {box, capsule};
    physics.bodies.push_back(body);
    *bodyId = body.id;
    return document;
}

} // namespace

TEST_CASE("C4 a shape's cloth collider follows the shape and goes with it", "[cloth][c4]") {
    u32 body = 0;
    edit::EditSession session{CapeWithBody(&body), wem::ProfileId::Wc3Reforged};
    wem::Document& document = session.Document();
    const wem::PhysicsSet& physics = document.models[0].physics;
    // A box is no collider; the capsule is, once.
    CHECK(edit::SetShapeCollider(document, 0, body, 0, true).empty());
    const wem::Document before = session.Document();
    REQUIRE(session.Commit(edit::SetShapeCollider(document, 0, body, 1, true)));
    CHECK(edit::SetShapeCollider(document, 0, body, 1, true).empty());
    REQUIRE(physics.colliders.size() == 1u);
    const wem::ClothCollider made = physics.colliders[0];
    CHECK(made.body == body);
    CHECK(made.shape == 1u);
    CHECK(made.node == kSpine);
    CHECK(made.kind == wem::ClothColliderKind::Capsule);
    CHECK(made.radius == Catch::Approx(6.0f));
    CHECK(made.length == Catch::Approx(30.0f));
    CHECK(made.transform.data[3][2] == Catch::Approx(15.0f));
    // Offered to the cloth, as a new collider is.
    CHECK(std::find(physics.cloths[0].colliders.begin(), physics.cloths[0].colliders.end(), made.id) !=
          physics.cloths[0].colliders.end());
    CHECK(wem::ShapeCollider(physics, body, 1) != nullptr);

    // The shape edited, the collider follows.
    wem::PhysicsBody wider = *physics.body(body);
    wider.shapes[1].radius = 8.0f;
    REQUIRE(session.Commit(edit::SetBody(document, 0, wider)));
    REQUIRE(physics.colliders.size() == 1u);
    CHECK(physics.colliders[0].radius == Catch::Approx(8.0f));
    CHECK(physics.colliders[0].id == made.id);

    // A sphere is a capsule of length 0, centred where the sphere is.
    wem::PhysicsBody round = *physics.body(body);
    round.shapes[1].kind = wem::PhysicsShapeKind::Sphere;
    REQUIRE(session.Commit(edit::SetBody(document, 0, round)));
    REQUIRE(physics.colliders.size() == 1u);
    CHECK(physics.colliders[0].length == 0.0f);
    CHECK(physics.colliders[0].transform.data[3][2] == Catch::Approx(15.0f));

    // Made a box, it is no collider any more: gone, and from the cloth.
    wem::PhysicsBody boxed = *physics.body(body);
    boxed.shapes[1].kind = wem::PhysicsShapeKind::Box;
    REQUIRE(session.Commit(edit::SetBody(document, 0, boxed)));
    CHECK(physics.colliders.empty());
    CHECK(physics.cloths[0].colliders.empty());
    REQUIRE(session.Undo());
    REQUIRE(physics.colliders.size() == 1u);

    // Unticked, it goes; undone, it is back to the byte.
    const wem::Document ticked = session.Document();
    REQUIRE(session.Commit(edit::SetShapeCollider(document, 0, body, 1, false)));
    CHECK(physics.colliders.empty());
    CHECK(physics.cloths[0].colliders.empty());
    REQUIRE(session.Undo());
    CHECK(wem::SameReflected(session.Document(), ticked));
    REQUIRE(session.Undo());
    REQUIRE(session.Undo());
    REQUIRE(session.Undo());
    CHECK(wem::SameReflected(session.Document(), before));
}

TEST_CASE("C4 an erased shape takes its collider and moves the ones above it", "[cloth][c4]") {
    u32 body = 0;
    wem::Document document = CapeWithBody(&body);
    wem::PhysicsSet& physics = document.models[0].physics;
    wem::ClothCollider follower = wem::ColliderOfShape(*physics.body(body), 1);
    follower.id = physics.allocateId();
    physics.colliders.push_back(follower);
    // The box below it goes: it follows the capsule down a place.
    physics.body(body)->shapes.erase(physics.body(body)->shapes.begin());
    wem::ShapeErased(physics, body, 0);
    CHECK_FALSE(wem::FollowShapes(physics));
    REQUIRE(physics.colliders.size() == 1u);
    CHECK(physics.colliders[0].shape == 0u);
    CHECK(physics.colliders[0].radius == 6.0f);

    // It carries its link through the file (PCOL v2).
    wem::Writer writer;
    const std::vector<u8> bytes = writer.write(document);
    wem::Parser parser;
    const std::optional<wem::Document> reread = parser.parse(std::span<const u8>(bytes));
    REQUIRE(reread.has_value());
    REQUIRE(reread->models[0].physics.colliders.size() == 1u);
    CHECK(reread->models[0].physics.colliders[0].body == body);
    CHECK(reread->models[0].physics.colliders[0].shape == 0u);

    // Its own shape goes: so does it.
    physics.body(body)->shapes.erase(physics.body(body)->shapes.begin());
    wem::ShapeErased(physics, body, 0);
    CHECK(wem::FollowShapes(physics));
    CHECK(physics.colliders.empty());
}

// ============================================================================
// C5: Simulate's recording, and Active
// ============================================================================

namespace {

/// CapeCloth() with a still clip of a second.
wem::Document CapeWithClip(u32* clip) {
    wem::Document document = CapeCloth();
    wem::Clip made;
    made.name = "Stand";
    made.model = 0;
    made.duration = 1.0f;
    document.clips.push_back(made);
    *clip = static_cast<u32>(document.clips.size() - 1);
    return document;
}

} // namespace

TEST_CASE("C5 Simulate records each particle every step", "[cloth][c5]") {
    u32 clip = 0;
    const wem::Document document = CapeWithClip(&clip);
    StagePhysics physics;
    const wem::BakeRun run = wem::SimulateClip(document, clip, physics.BakeHooks());
    REQUIRE(run.complete);
    REQUIRE(run.cloths.size() == 1u);
    CHECK(run.cloths[0] == document.models[0].physics.cloths[0].id);
    REQUIRE(run.clothParticles.size() == 1u);
    REQUIRE(run.particles == run.clothParticles[0]);
    REQUIRE(run.particles > 0u);
    CHECK(run.clothFrames.size() == static_cast<usize>(run.recorded()) * run.particles);

    // Pinned particles hold where they were modelled; the cape hangs.
    ClothHost host;
    REQUIRE(host.Build(document, 0));
    const ClothState& state = host.States()[0];
    REQUIRE(state.vertex.size() == run.particles);
    const auto movable =
        document.models[0].meshes[0].attributes.get<u8>(geom::names::kClothMovable, geom::Domain::Vertex);
    const u32 last = run.recorded() - 1;
    const wem::ClothParticleFrame* frames = run.clothFramesAt(last);
    REQUIRE(frames != nullptr);
    f32 fell = 0.0f;
    for (usize k = 0; k < state.vertex.size(); ++k) {
        if (movable[state.vertex[k]] == 0)
            CHECK((frames[k].position - state.rest[k]).length() < 1e-3f);
        else
            fell = std::max(fell, state.rest[k].z - frames[k].position.z);
    }
    CHECK(fell >= 0.0f);

    // Read back, the host draws what was recorded.
    REQUIRE(host.Load(run, last));
    for (usize k = 0; k < state.vertex.size(); ++k)
        CHECK((Origin(host.States()[0].frames[k]) - frames[k].position).length() < 1e-4f);
    CHECK(host.Skin(document, 0).size() == 1u);
}

TEST_CASE("C5 Active keys turn the cloth's drawing off and on", "[cloth][c5]") {
    u32 clip = 0;
    wem::Document document = CapeWithClip(&clip);
    const u32 id = document.models[0].physics.cloths[0].id;
    const edit::SwitchRow row{edit::SwitchRow::Kind::Cloth, id};
    REQUIRE(edit::Keyable(document.models[0], row));
    const std::vector<edit::SimulateRow> rows = edit::SimulateRows(document, 0, clip, edit::PhysicsViewOptions{});
    CHECK(std::any_of(rows.begin(), rows.end(), [&](const edit::SimulateRow& r) {
        return r.kind == edit::SimulateRow::Kind::Cloth && r.record == id;
    }));

    // Unkeyed, its own Active over the whole clip.
    bool keyed = true;
    CHECK(edit::KeyedSpans(document, 0, clip, row, &keyed) == std::vector<edit::KeyedSpan>{{0, 1000, 1000}});
    CHECK_FALSE(keyed);

    // Off from half way: no blend, since its faces go straight to their skin.
    edit::WriteSpans(document, 0, clip, row, edit::OffFrom(edit::KeyedSpans(document, 0, clip, row), 500, 250));
    {
        const wem::SwitchReader reader(document, 0, clip, wem::SwitchScope::Simulate);
        CHECK(reader.keysCloth(0));
        CHECK(reader.clothActive(0, 0.25f));
        CHECK_FALSE(reader.clothActive(0, 0.75f));
    }
    CHECK(wem::FindPhysicsChannel(document.models[0], id, wem::Channel::PhysicsBlend) == wem::kInvalidIndex);
    CHECK(edit::WholeClipOf(document, 0, clip, row) == edit::WholeClip::Part);

    // Cleared, its own plays again; K on a picked cloth keys it.
    edit::ClearSpans(document, 0, clip, row);
    CHECK(wem::SwitchReader(document, 0, clip, wem::SwitchScope::Simulate).clothActive(0, 0.75f));
    edit::PhysicsSelection picks;
    picks.Set({edit::PhysicsPick::Kind::Cloth, id});
    CHECK_FALSE(edit::SwitchPicks(document, 0, clip, picks, 500, edit::SwitchVerb::Off).empty());
    CHECK_FALSE(wem::SwitchReader(document, 0, clip, wem::SwitchScope::Simulate).clothActive(0, 0.75f));
}

// ============================================================================
// C6: into its bones
// ============================================================================

TEST_CASE("C6 a rigid fit finds the motion it is given", "[cloth][c6]") {
    const std::vector<Vector3f> from = {{0, 0, 0}, {1, 0, 0}, {0, 2, 0}, {0, 0, 3}, {1, 1, 1}};
    wem::Transform truth;
    truth.rotation = Quaternion::from_axis_angle(Vector3f{1, 2, 3}.normalized(), 0.7f);
    truth.translation = Vector3f{4, -2, 7};
    std::vector<Vector3f> to;
    for (const Vector3f& p : from)
        to.push_back(truth.rotation.rotate_vector(p) + truth.translation);
    const std::vector<f32> weights(from.size(), 1.0f);
    wem::Transform fitted;
    REQUIRE(wem::FitRigid(from, to, weights, fitted));
    for (usize i = 0; i < from.size(); ++i) {
        CHECK((fitted.rotation.rotate_vector(from[i]) + fitted.translation - to[i]).length() < 1e-4f);
        CHECK((transform_point(from[i], wem::ToMatrix(fitted)) - to[i]).length() < 1e-4f);
    }
    // Two points are not enough.
    CHECK_FALSE(wem::FitRigid(std::span(from).first(2), std::span(to).first(2), std::span(weights).first(2), fitted));
}

namespace {

u32 NodeChannelOf(wem::Model& model, u32 node, wem::Channel channel) {
    for (const wem::AnimChannel& entry : model.animChannels.channels)
        if (entry.target.kind == wem::TrackTarget::Kind::Node && entry.target.node == node &&
            entry.target.channel == channel)
            return entry.id;
    wem::AnimChannel made;
    made.id = model.animChannels.nextFreeId();
    made.target.kind = wem::TrackTarget::Kind::Node;
    made.target.node = node;
    made.target.channel = channel;
    made.valueType = geom::AttrType::Quat;
    return model.animChannels.add(made);
}

/// The cape made a cloth baked into its three bones, and a looping walk of a
/// second: the spine leaning 0.5 radians about Y and back, across the cape,
/// which hangs where its bones lean.
wem::Document WalkingCape(u32* clip) {
    wem::Document document = CapeFigure(true);
    wem::Model& model = document.models[0];
    const std::vector<u32> faces = wem::SectionFaces(model.meshes[0], 1);
    wem::ClothRecipe recipe = wem::DefaultClothRecipe(model, 0, faces);
    recipe.bones = {kCape1, kCape2, kCape3};
    recipe.bakeInto = wem::ClothBakeInto::Bones;
    wem::Diagnostics diagnostics;
    REQUIRE(wem::MakeClothFromFaces(document, 0, 0, faces, recipe, diagnostics) != 0u);
    wem::Clip walk;
    walk.name = "Walk";
    walk.model = 0;
    walk.duration = 1.0f;
    walk.looping = true;
    walk.containers.emplace_back();
    walk.physics.emplace();
    wem::SubTrack sway;
    sway.channel = NodeChannelOf(document.models[0], kSpine, wem::Channel::Rotation);
    sway.interp = wem::Interpolation::Slerp;
    sway.times = {0.0f, 0.5f, 1.0f};
    for (const f32 angle : {-0.5f, 0.5f, -0.5f}) {
        const Quaternion q = Quaternion::from_axis_angle(Vector3f{0, 1, 0}, angle);
        const u8* bytes = reinterpret_cast<const u8*>(&q);
        sway.values.insert(sway.values.end(), bytes, bytes + sizeof q);
    }
    walk.containers.front().subTracks.push_back(sway);
    document.clips.push_back(walk);
    *clip = static_cast<u32>(document.clips.size() - 1);
    return document;
}

/// @p clip's local transforms at @p seconds, as its keys play.
std::vector<wem::Transform> LocalsAt(const wem::Document& document, u32 clip, f32 seconds) {
    wem::Mix mix;
    mix.plays.push_back(wem::Play{clip, seconds, 1.0f, false});
    wem::Pose pose;
    wem::Animator(document, 0).sample(mix, pose, true);
    return pose.local;
}

} // namespace

TEST_CASE("C5 Simulate draws the switch into a clip as the run felt it", "[cloth][c5]") {
    // A once-played Attack, coming from a still Stand, turns the spine a
    // quarter round from its first frame. Warcraft III's switch freezes Stand
    // and ramps Attack in, and the pins rode that blend: drawn as Attack alone,
    // the body would leap round while the cape still hung where Stand left it.
    wem::Document document = CapeCloth();
    wem::Clip stand;
    stand.name = "Stand";
    stand.model = 0;
    stand.duration = 1.0f;
    stand.looping = true;
    document.clips.push_back(stand);
    wem::Clip attack;
    attack.name = "Attack";
    attack.model = 0;
    attack.duration = 1.0f;
    attack.looping = false;
    attack.containers.emplace_back();
    wem::SubTrack turn;
    turn.channel = NodeChannelOf(document.models[0], kSpine, wem::Channel::Rotation);
    turn.interp = wem::Interpolation::Slerp;
    turn.times = {0.0f, 1.0f};
    const Quaternion q = Quaternion::from_axis_angle(Vector3f{0, 0, 1}, 1.5707963f);
    for (int k = 0; k < 2; ++k) {
        const u8* bytes = reinterpret_cast<const u8*>(&q);
        turn.values.insert(turn.values.end(), bytes, bytes + sizeof q);
    }
    attack.containers.front().subTracks.push_back(turn);
    document.clips.push_back(attack);
    const u32 clip = static_cast<u32>(document.clips.size() - 1);

    StagePhysics physics;
    const wem::BakeRun run = wem::SimulateClip(document, clip, physics.BakeHooks());
    REQUIRE(run.complete);
    REQUIRE(run.first > 0u);
    REQUIRE(run.blendAt(run.first) != nullptr);
    CHECK(run.blendAt(run.first)->weight < 0.01f);
    CHECK(run.blendAt(run.first - 1) == nullptr);
    CHECK(run.blends.size() < 20u);

    // Each pin sits on its anchors as Simulate draws the step, through the blend.
    ClothHost host;
    REQUIRE(host.Build(document, 0));
    const ClothState& state = host.States()[0];
    const wem::Model& model = document.models[0];
    const wem::Mesh& cage = model.meshes[model.physics.cloths[0].cage.mesh];
    const auto positions = cage.attributes.get<Vector3f>(geom::names::kPosition, geom::Domain::Vertex);
    const auto movable = cage.attributes.get<u8>(geom::names::kClothMovable, geom::Domain::Vertex);
    const wem::Animator animator(document, 0);
    f32 worst = 0.0f;
    u32 pins = 0;
    for (u32 step = run.first - 3; step < run.first + 15; ++step) {
        wem::Pose pose;
        edit::RecordedStepPose(document, 0, animator, run, step, pose);
        const wem::ClothParticleFrame* frames = run.clothFramesAt(step);
        REQUIRE(frames != nullptr);
        for (usize k = 0; k < state.vertex.size(); ++k) {
            const u32 v = state.vertex[k];
            if (movable[v] != 0)
                continue;
            Vector3f at{0, 0, 0};
            f32 weight = 0.0f;
            for (const geom::Influence& influence : cage.skin.forVertex(v)) {
                at = at + transform_point(positions[v], pose.skinning[influence.bone]) * influence.weight;
                weight += influence.weight;
            }
            REQUIRE(weight > 0.0f);
            worst = std::max(worst, (frames[k].position - at / weight).length());
            ++pins;
        }
    }
    CHECK(pins > 0u);
    CHECK(worst < 1e-2f);
}

TEST_CASE("G-C4 into its bones keys the cloth bones alone and fits within its bound", "[cloth][c6][g-c4]") {
    u32 clip = 0;
    wem::Document document = WalkingCape(&clip);
    const u32 id = document.models[0].physics.cloths[0].id;
    // Off for the last fifth: its bones play their own there.
    edit::WriteSpans(document, 0, clip, {edit::SwitchRow::Kind::Cloth, id}, {edit::KeyedSpan{0, 800, 800}});
    const wem::Document keyed = document;

    StagePhysics physics;
    const wem::BakeRun run = wem::SimulateClip(document, clip, physics.BakeHooks());
    REQUIRE(run.complete);
    REQUIRE(run.clothBones.size() == 1u);
    CHECK(run.clothBones[0] == std::vector<u32>{kCape1, kCape2, kCape3});
    REQUIRE(run.clothSize[0] > 0.0f);
    CHECK(run.clothFit[0] > 0.0f);

    // The fit's error, measured again: the host's own skin of the recorded
    // particles against the recorded bones' skin of the drawn points.
    const wem::Model& owner = document.models[0];
    const wem::Mesh& mesh = owner.meshes[0];
    const auto positions = mesh.attributes.get<Vector3f>(geom::names::kPosition, geom::Domain::Vertex);
    ClothHost host;
    REQUIRE(host.Build(document, 0));
    f32 worst = 0.0f;
    u32 measured = 0;
    for (u32 i = 0; i <= run.steps; ++i) {
        const u32 step = run.first + i;
        if (!run.clothActiveAt(step, 0))
            continue;
        REQUIRE(host.Load(run, step));
        const std::vector<ClothHost::Skinned> skinned = host.Skin(document, 0);
        REQUIRE(skinned.size() == 1u);
        wem::Mix mix;
        mix.plays.push_back(wem::Play{clip, run.localTimes[step], 1.0f, false});
        mix.globals = false;
        wem::Pose pose;
        wem::Animator(document, 0).evaluate(mix, pose);
        wem::RecordedPose(document, run, step, pose);
        for (usize k = 0; k < skinned[0].vertices.size(); ++k) {
            const u32 v = skinned[0].vertices[k];
            Vector3f at{0, 0, 0};
            f32 total = 0.0f;
            for (const geom::Influence& influence : mesh.skin.forVertex(v)) {
                at = at + transform_point(positions[v], pose.skinning[influence.bone]) * influence.weight;
                total += influence.weight;
            }
            worst = std::max(worst, (at / total - skinned[0].positions[k]).length());
        }
        ++measured;
    }
    CHECK(measured > 0u);
    CHECK(worst <= run.clothFit[0] + 1e-3f);
    WARN("three cape bones fit within " << run.clothFit[0] << " of a cape " << run.clothSize[0] << " across");

    // Baked: keys on the three cape bones and nothing else.
    const wem::BakeReport report = wem::BakeClip(document, run);
    REQUIRE(report.ok);
    REQUIRE(report.cloths.size() == 1u);
    CHECK(report.cloths[0].cloth == id);
    CHECK(report.cloths[0].bones == 3u);
    CHECK(report.cloths[0].fit == run.clothFit[0]);
    std::map<u32, std::vector<u8>> was, now;
    for (const wem::SubTrackContainer& container : keyed.clips[clip].containers)
        for (const wem::SubTrack& track : container.subTracks)
            was[track.channel] = wem::ReflectBytes(track);
    for (const wem::SubTrackContainer& container : document.clips[clip].containers)
        for (const wem::SubTrack& track : container.subTracks)
            now[track.channel] = wem::ReflectBytes(track);
    u32 changed = 0;
    for (const auto& [channel, bytes] : now) {
        const auto old = was.find(channel);
        if (old != was.end() && old->second == bytes)
            continue;
        const wem::AnimChannel* target = document.models[0].animChannels.find(channel);
        REQUIRE(target != nullptr);
        CHECK(target->target.kind == wem::TrackTarget::Kind::Node);
        CHECK((target->target.node == kCape1 || target->target.node == kCape2 || target->target.node == kCape3));
        ++changed;
    }
    CHECK(changed > 0u);

    // Inside the span: swung by the cloth at 0.4 s, the source's own at 0.95 s.
    const std::vector<wem::Transform> swung = LocalsAt(document, clip, 0.4f);
    const std::vector<wem::Transform> source = LocalsAt(keyed, clip, 0.4f);
    f32 apart = 0.0f;
    for (const u32 bone : {kCape1, kCape2, kCape3})
        apart = std::max(apart, (Vector3f{swung[bone].rotation.x, swung[bone].rotation.y, swung[bone].rotation.z} -
                                 Vector3f{source[bone].rotation.x, source[bone].rotation.y, source[bone].rotation.z})
                                    .length());
    CHECK(apart > 1e-3f);
    const std::vector<wem::Transform> after = LocalsAt(document, clip, 0.95f);
    const std::vector<wem::Transform> own = LocalsAt(keyed, clip, 0.95f);
    for (const u32 bone : {kCape1, kCape2, kCape3})
        CHECK(std::abs(std::abs(after[bone].rotation.dot(own[bone].rotation)) - 1.0f) < 1e-4f);

    // Unbaked, the clip and the channels are what they were, to the byte.
    wem::UnbakeClip(document, clip);
    CHECK(wem::ReflectBytes(document.clips[clip].containers) == wem::ReflectBytes(keyed.clips[clip].containers));
    CHECK(wem::ReflectBytes(document.models[0].animChannels) == wem::ReflectBytes(keyed.models[0].animChannels));
}

// ============================================================================
// C7: full detail
// ============================================================================

namespace {

/// Every vertex of @p document's first model at @p seconds of the clip named
/// @p name: its rest position and where its skin puts it.
std::vector<std::pair<Vector3f, Vector3f>> SkinnedPoints(const wem::Document& document, const std::string& name,
                                                         f32 seconds) {
    std::vector<std::pair<Vector3f, Vector3f>> out;
    u32 clip = wem::kInvalidIndex;
    for (u32 c = 0; c < document.clips.size(); ++c)
        if (document.clips[c].name == name && document.clips[c].model == 0)
            clip = c;
    if (clip == wem::kInvalidIndex)
        return out;
    wem::Mix mix;
    mix.plays.push_back(wem::Play{clip, seconds, 1.0f, false});
    mix.globals = false;
    wem::Pose pose;
    wem::Animator(document, 0).evaluate(mix, pose);
    for (const wem::Mesh& mesh : document.models[0].meshes) {
        const auto positions = mesh.attributes.get<Vector3f>(geom::names::kPosition, geom::Domain::Vertex);
        for (u32 v = 0; v < positions.size(); ++v) {
            Vector3f at{0, 0, 0};
            f32 total = 0.0f;
            if (v < mesh.skin.vertexCount())
                for (const geom::Influence& influence : mesh.skin.forVertex(v))
                    if (influence.bone < pose.skinning.size()) {
                        at = at + transform_point(positions[v], pose.skinning[influence.bone]) * influence.weight;
                        total += influence.weight;
                    }
            out.emplace_back(positions[v], total > 0.0f ? at / total : positions[v]);
        }
    }
    return out;
}

/// The farthest any point of @p skinned standing at a rest in @p targets is
/// from that target, and how many it matched.
f32 Missed(const std::vector<std::pair<Vector3f, Vector3f>>& skinned,
           const std::vector<std::pair<Vector3f, Vector3f>>& targets, u32* matched) {
    f32 worst = 0.0f;
    *matched = 0;
    for (const auto& [rest, at] : skinned)
        for (const auto& [want, to] : targets)
            if ((rest - want).length() < 1e-3f) {
                worst = std::max(worst, (at - to).length());
                ++*matched;
            }
    return worst;
}

} // namespace

TEST_CASE("G-C5 full detail goes out as bones that draw the recording", "[cloth][c7][g-c5]") {
    u32 clip = 0;
    wem::Document document = WalkingCape(&clip);
    document.models[0].physics.cloths[0].recipe->bakeInto = wem::ClothBakeInto::FullDetail;
    StagePhysics physics;
    const wem::BakeRun run = wem::SimulateClip(document, clip, physics.BakeHooks());
    REQUIRE(run.complete);
    const u32 nodes = document.models[0].nodes.size();
    const wem::Document unbaked = document;
    const wem::BakeReport report = wem::BakeClip(document, run);
    REQUIRE(report.ok);
    // No node in the document; a driver per free particle, under the spine.
    CHECK(document.models[0].nodes.size() == nodes);
    const wem::Cloth& cloth = document.models[0].physics.cloths[0];
    const wem::ClothDrivers drivers = wem::ClothDriversOf(document.models[0], cloth);
    CHECK(drivers.holder == kSpine);
    REQUIRE(report.cloths.size() == 1u);
    CHECK(report.cloths[0].bones == drivers.vertices.size());
    wem::Diagnostics check;
    wem::CheckPhysics(document.models[0], check);
    CHECK_FALSE(check.hasErrors());

    // What the recording draws at a few steps, by rest position.
    ClothHost host;
    REQUIRE(host.Build(document, 0));
    const auto positions =
        document.models[0].meshes[0].attributes.get<Vector3f>(geom::names::kPosition, geom::Domain::Vertex);
    const f32 size = run.clothSize.empty() || run.clothSize[0] <= 0.0f ? 50.0f : run.clothSize[0];
    std::vector<std::pair<f32, std::vector<std::pair<Vector3f, Vector3f>>>> wanted;
    for (const u32 i : {run.steps / 4, run.steps / 2, (3 * run.steps) / 4}) {
        REQUIRE(host.Load(run, run.first + i));
        const std::vector<ClothHost::Skinned> skinned = host.Skin(document, 0);
        REQUIRE(skinned.size() == 1u);
        std::vector<std::pair<Vector3f, Vector3f>> targets;
        for (usize k = 0; k < skinned[0].vertices.size(); ++k)
            targets.emplace_back(positions[skinned[0].vertices[k]], skinned[0].positions[k]);
        wanted.emplace_back(static_cast<f32>(i) * run.dt, std::move(targets));
    }

    // Played in the editor through its drivers: what the recording drew.
    for (const auto& [seconds, targets] : wanted) {
        wem::Mix mix;
        mix.plays.push_back(wem::Play{clip, seconds, 1.0f, false});
        mix.globals = false;
        wem::Pose pose;
        wem::Animator(document, 0).evaluate(mix, pose);
        std::vector<u32> particles;
        std::vector<Matrix44f> frames;
        REQUIRE(wem::DriverParticlesAt(document, 0, cloth, clip, seconds, pose, particles, frames));
        const wem::ClothDrawn drawn = wem::SkinClothDrawn(document.models[0], cloth, particles, frames);
        REQUIRE(drawn.vertices.size() == targets.size());
        std::vector<std::pair<Vector3f, Vector3f>> played;
        for (usize k = 0; k < drawn.vertices.size(); ++k)
            played.emplace_back(positions[drawn.vertices[k]], drawn.positions[k]);
        u32 matched = 0;
        CHECK(Missed(played, targets, &matched) < size * 0.01f);
    }

    // A tier fits fewer bones to the same faces (BONE_REDUCTION_RESEARCH.md
    // §7.4): Low's two dozen, the worst point within a few hundredths.
    {
        REQUIRE(drivers.vertices.size() > 24);
        wem::Document fewer = document;
        wem::Diagnostics said;
        wem::ClothBoneOptions low;
        low.detail = wem::ClothDetail::Low;
        const u32 made = wem::ExpandClothToBones(fewer, wem::ProfileId::Wc3Reforged, said, low);
        CHECK(made > 0);
        CHECK(made <= 24);
        CHECK(fewer.models[0].nodes.size() == nodes + made);
        wem::DropClothForProfile(fewer, wem::ProfileId::Wc3Reforged, said);
        for (const auto& [seconds, targets] : wanted) {
            u32 matched = 0;
            const f32 missed = Missed(SkinnedPoints(fewer, "Walk", seconds), targets, &matched);
            CHECK(matched >= targets.size());
            CHECK(missed < size * 0.05f);
            WARN("Low, " << made << " bones, at " << seconds << " s: missed " << missed << " of a cape " << size);
        }
    }

    // Expanded on a copy, as an export does: bones that draw it.
    wem::Document out = document;
    wem::Diagnostics diagnostics;
    CHECK(wem::ExpandClothToBones(out, wem::ProfileId::Wc3Reforged, diagnostics) == drivers.vertices.size());
    CHECK(out.models[0].nodes.size() == nodes + drivers.vertices.size());
    // Measured once the cage is gone: an as-modelled cage stands where the
    // faces it draws do.
    wem::DropClothForProfile(out, wem::ProfileId::Wc3Reforged, diagnostics);
    CHECK(out.models[0].physics.cloths.empty());
    for (const auto& [seconds, targets] : wanted) {
        u32 matched = 0;
        const f32 missed = Missed(SkinnedPoints(out, "Walk", seconds), targets, &matched);
        CHECK(matched >= targets.size());
        CHECK(missed < size * 0.01f);
    }

    // Through each target and back, sampled: within a hundredth of the cloth
    // (v800's matrix groups, within a tenth).
    const auto through = [&](const char* what, const wem::Result<wem::Document>& back, f32 bound) {
        INFO(what);
        REQUIRE(back.ok());
        for (const auto& [seconds, targets] : wanted) {
            u32 matched = 0;
            const f32 missed = Missed(SkinnedPoints(*back.value, "Walk", seconds), targets, &matched);
            CHECK(matched >= targets.size());
            CHECK(missed < size * bound);
            WARN(what << " at " << seconds << " s: missed " << missed << " of a cape " << size);
        }
    };
    {
        const wem::MdxConverter mdx;
        auto written = mdx.toMdx(out, wem::ProfileId::Wc3Reforged, 1000);
        REQUIRE(written.ok());
        through(".mdx v1000", mdx.fromMdx(*written.value), 0.01f);
        wem::Document sd = out;
        sd.declare(wem::ProfileId::Wc3Classic);
        auto classic = mdx.toMdx(sd, wem::ProfileId::Wc3Classic, 800);
        if (!classic.ok())
            for (const wem::Diagnostic& d : classic.diagnostics.all())
                if (d.severity == wem::Severity::Error)
                    WARN(d.message);
        REQUIRE(classic.ok());
        through(".mdx v800", mdx.fromMdx(*classic.value), 0.1f);
    }
    {
        const wem::M2Converter m2;
        wem::Document wow = out;
        wow.declare(wem::ProfileId::Wow);
        auto written = m2.toM2(wow, wem::ProfileId::Wow);
        if (!written.ok())
            for (const wem::Diagnostic& d : written.diagnostics.all())
                if (d.severity == wem::Severity::Error)
                    WARN(d.message);
        REQUIRE(written.ok());
        // A clip name WoW has no animation for comes back as its first: the
        // one clip, whatever it is called now.
        wem::Result<wem::Document> back = m2.fromM2(*written.value);
        REQUIRE(back.ok());
        REQUIRE(back.value->clips.size() == 1u);
        back.value->clips[0].name = "Walk";
        through(".m2", back, 0.01f);
    }
    {
        wem::Document generic = unbaked;
        generic.declare(wem::ProfileId::Generic);
        wem::Diagnostics ignored;
        REQUIRE(wem::BakeClip(generic, run).ok);
        wem::ExpandClothToBones(generic, wem::ProfileId::Generic, ignored);
        wem::DropClothForProfile(generic, wem::ProfileId::Generic, ignored);
        const wem::GltfConverter gltf;
        auto written = gltf.toGltf(generic, wem::ProfileId::Generic);
        if (!written.ok())
            for (const wem::Diagnostic& d : written.diagnostics.all())
                if (d.severity == wem::Severity::Error)
                    WARN(d.message);
        REQUIRE(written.ok());
        through("glTF", gltf.fromGltf(*written.value), 0.01f);
    }
}

TEST_CASE("G-C6 a clip not baked goes out as authored", "[cloth][c7][g-c6]") {
    u32 clip = 0;
    wem::Document document = WalkingCape(&clip);
    document.models[0].physics.cloths[0].recipe->bakeInto = wem::ClothBakeInto::FullDetail;
    const wem::Model& model = document.models[0];
    const wem::Cloth& cloth = model.physics.cloths[0];
    const wem::Mesh& mesh = model.meshes[0];
    const auto positions = mesh.attributes.get<Vector3f>(geom::names::kPosition, geom::Domain::Vertex);
    const auto lanes = mesh.attributes.get<std::array<u32, 4>>(geom::names::kClothBindVertex, geom::Domain::Vertex);
    // The drawn points whose particles all hang from one bone, and that bone.
    std::vector<u32> single;
    for (const u32 v : wem::ClothDrawnVertices(model, cloth)) {
        std::set<u32> bones;
        for (const u32 lane : lanes[v])
            if (lane != geom::kInvalidId)
                for (const geom::Influence& influence : mesh.skin.forVertex(lane))
                    if (influence.weight > 0.0f)
                        bones.insert(influence.bone);
        for (const geom::Influence& influence : mesh.skin.forVertex(v))
            if (influence.weight > 0.0f)
                bones.insert(influence.bone);
        if (bones.size() == 1)
            single.push_back(v);
    }
    REQUIRE_FALSE(single.empty());
    wem::Document out = document;
    wem::Diagnostics diagnostics;
    REQUIRE(wem::ExpandClothToBones(out, wem::ProfileId::Wc3Reforged, diagnostics) > 0u);
    for (const f32 seconds : {0.0f, 0.3f, 0.6f, 0.9f}) {
        const std::vector<std::pair<Vector3f, Vector3f>> authored = SkinnedPoints(document, "Walk", seconds);
        const std::vector<std::pair<Vector3f, Vector3f>> exported = SkinnedPoints(out, "Walk", seconds);
        for (const u32 v : single) {
            REQUIRE(v < authored.size());
            CHECK((exported[v].second - authored[v].second).length() < 1e-3f);
        }
    }
}

TEST_CASE("an imported cloth bakes in full detail at export, and unbaked keeps its faces' skin",
          "[cloth][c7][export]") {
    u32 clip = 0;
    wem::Document document = WalkingCape(&clip);
    // As a StarCraft II or Diablo III import has it: no recipe, no clip set up.
    document.models[0].physics.cloths[0].recipe.reset();
    document.clips[clip].physics.reset();
    const wem::Cloth cloth = document.models[0].physics.cloths[0];
    CHECK(wem::BakesFullDetail(cloth));
    // The export bakes every clip it draws in, and none that keys it off.
    CHECK(wem::UnbakedPhysicsClips(document) == std::vector<u32>{clip});
    {
        wem::Document off = document;
        edit::PhysicsSelection picks;
        picks.Set({edit::PhysicsPick::Kind::Cloth, cloth.id});
        REQUIRE_FALSE(edit::SwitchPicks(off, 0, clip, picks, 0, edit::SwitchVerb::Off).empty());
        // Keyed as the game's file keys it, not set up by the edit.
        off.clips[clip].physics.reset();
        CHECK(wem::UnbakedPhysicsClips(off).empty());
    }
    // No bake keyed it: an export leaves its faces to their own skin.
    {
        wem::Document out = document;
        wem::Diagnostics diagnostics;
        CHECK(wem::ExpandClothToBones(out, wem::ProfileId::Wc3Reforged, diagnostics) == 0u);
    }

    // What the recording draws at a few steps, by rest position.
    StagePhysics physics;
    const wem::BakeRun run = wem::SimulateClip(document, clip, physics.BakeHooks());
    REQUIRE(run.complete);
    ClothHost host;
    REQUIRE(host.Build(document, 0));
    const auto positions =
        document.models[0].meshes[0].attributes.get<Vector3f>(geom::names::kPosition, geom::Domain::Vertex);
    const f32 size = run.clothSize.empty() || run.clothSize[0] <= 0.0f ? 50.0f : run.clothSize[0];
    std::vector<std::pair<f32, std::vector<std::pair<Vector3f, Vector3f>>>> wanted;
    for (const u32 i : {run.steps / 4, run.steps / 2, (3 * run.steps) / 4}) {
        REQUIRE(host.Load(run, run.first + i));
        const std::vector<ClothHost::Skinned> skinned = host.Skin(document, 0);
        REQUIRE(skinned.size() == 1u);
        std::vector<std::pair<Vector3f, Vector3f>> targets;
        for (usize k = 0; k < skinned[0].vertices.size(); ++k)
            targets.emplace_back(positions[skinned[0].vertices[k]], skinned[0].positions[k]);
        wanted.emplace_back(static_cast<f32>(i) * run.dt, std::move(targets));
    }

    // Exported to Warcraft III with Bake physics on, in Full detail: a bone per
    // driver, named after the faces it draws, that draws the recording.
    StagePhysics stages;
    const wem::StageHooks hooks = stages.Hooks();
    io::MdxExportOptions options;
    options.profile = wem::ProfileId::Wc3Reforged;
    options.stageHooks = &hooks;
    options.bakePhysics = true;
    options.bakeHooksFor = &StagePhysics::OwnBakeHooks;
    options.clothDetail = wem::ClothDetail::Full;
    const io::MdxExportResult result = io::ConvertWemToMdx(document, options);
    REQUIRE(result.ok());
    const usize drivers = wem::ClothDriversOf(document.models[0], cloth).vertices.size();
    REQUIRE(drivers > 0u);
    const wem::Result<wem::Document> back = wem::MdxConverter().fromMdx(*result.model);
    REQUIRE(back.ok());
    const std::string& section = document.models[0].meshes[0].sections[cloth.bindings.front().section.section].name;
    usize named = 0;
    for (const wem::Node& node : back.value->models[0].nodes.nodes)
        named += node.name.rfind(section.empty() ? "Cloth" : section, 0) == 0 ? 1u : 0u;
    CHECK(named >= drivers);
    for (const auto& [seconds, targets] : wanted) {
        u32 matched = 0;
        const f32 missed = Missed(SkinnedPoints(*back.value, "Walk", seconds), targets, &matched);
        CHECK(matched >= targets.size());
        CHECK(missed < size * 0.01f);
    }
    // FBX, glTF and OBJ stage the same bake for `Generic`.
    wem::Document generic = document;
    wem::Diagnostics ignored;
    REQUIRE(wem::BakeForExport(generic, &StagePhysics::OwnBakeHooks, {}, ignored) == 1u);
    CHECK(wem::ExpandClothToBones(generic, wem::ProfileId::Generic, ignored) == drivers);
}

namespace {

/// The rows of @p kind in @p document's model.
std::vector<edit::PhysicsProblem> RowsOf(const wem::Document& document, edit::ProblemKind kind) {
    std::vector<edit::PhysicsProblem> rows;
    for (const edit::PhysicsProblem& row : edit::FindProblems(document, 0))
        if (row.kind == kind)
            rows.push_back(row);
    return rows;
}

} // namespace

TEST_CASE("C7 the cloth Problems rows say what is wrong and their Fixes mend it", "[cloth][c7]") {
    // A cage no pin holds: pinned along its top.
    {
        wem::Document document = CapeCloth();
        wem::Model& model = document.models[0];
        const std::vector<u8> cage = edit::CageVertices(model, model.physics.cloths[0]);
        std::vector<u32> all;
        for (u32 v = 0; v < cage.size(); ++v)
            if (cage[v] != 0)
                all.push_back(v);
        edit::WritePins(model, 0, all, true);
        const std::vector<edit::PhysicsProblem> rows = RowsOf(document, edit::ProblemKind::ClothUnpinned);
        REQUIRE(rows.size() == 1u);
        CHECK(rows[0].fix == edit::ProblemFix::PinTopRow);
        // Counted on the Cloth mode's button, not Rig's (EDIT_MODE_PHYSICS_MODES_PLAN.md G-M0).
        CHECK(edit::CountIn(rows, edit::ProblemArea::Cloth) == 1);
        CHECK(edit::CountIn(rows, edit::ProblemArea::Rigid) == 0);
        CHECK_FALSE(edit::FixProblem(document, 0, rows[0]).empty());
        CHECK(RowsOf(document, edit::ProblemKind::ClothUnpinned).empty());
    }
    // A drawn point out of Reach: Reach raised and the cloth made again.
    {
        wem::Document document = CapeCloth();
        wem::Mesh& mesh = document.models[0].meshes[0];
        const u32 v = wem::ClothDrawnVertices(document.models[0], document.models[0].physics.cloths[0]).front();
        auto lanes = mesh.attributes.edit<std::array<u32, 4>>(geom::names::kClothBindVertex, geom::Domain::Vertex);
        lanes[v] = {geom::kInvalidId, geom::kInvalidId, geom::kInvalidId, geom::kInvalidId};
        const std::vector<edit::PhysicsProblem> rows = RowsOf(document, edit::ProblemKind::ClothOutOfReach);
        REQUIRE(rows.size() == 1u);
        CHECK(rows[0].fix == edit::ProblemFix::RaiseReach);
        const f32 reach = document.models[0].physics.cloths[0].recipe->reach;
        CHECK_FALSE(edit::FixProblem(document, 0, rows[0]).empty());
        CHECK(document.models[0].physics.cloths[0].recipe->reach > reach);
        CHECK(RowsOf(document, edit::ProblemKind::ClothOutOfReach).empty());
    }
    // A collider the cage starts inside, named by the collider.
    {
        wem::Document document = CapeCloth();
        wem::PhysicsSet& physics = document.models[0].physics;
        wem::ClothCollider collider;
        collider.id = physics.allocateId();
        collider.node = kSpine;
        collider.radius = 6.0f;
        collider.length = 10.0f;
        // Round the cape's middle, the spine's pivot at (0, 0, 10).
        collider.transform.data[3][0] = -7.0f;
        collider.transform.data[3][2] = 20.0f;
        physics.colliders.push_back(collider);
        physics.cloths[0].colliders.push_back(collider.id);
        const std::vector<edit::PhysicsProblem> rows = RowsOf(document, edit::ProblemKind::ColliderInCage);
        REQUIRE(rows.size() == 1u);
        REQUIRE(rows[0].picks.size() == 1u);
        CHECK(rows[0].picks[0].kind == edit::PhysicsPick::Kind::Collider);
    }
    // A cloth bone that also skins the body: taken out of the cloth bones.
    {
        wem::Document document = CapeCloth();
        wem::Model& model = document.models[0];
        model.physics.cloths[0].recipe->bones = {kCape1};
        const geom::Influence onCape{kCape1, 1.0f};
        model.meshes[0].skin.assignVertex(0, std::span<const geom::Influence>(&onCape, 1));
        const std::vector<edit::PhysicsProblem> rows = RowsOf(document, edit::ProblemKind::ClothBoneOutside);
        REQUIRE(rows.size() == 1u);
        CHECK(rows[0].node == kCape1);
        CHECK_FALSE(edit::FixProblem(document, 0, rows[0]).empty());
        CHECK(model.physics.cloths[0].recipe->bones.empty());
    }
    // Its bones miss a baked clip by more than 2%: Full detail offered.
    {
        u32 clip = 0;
        wem::Document document = WalkingCape(&clip);
        StagePhysics physics;
        const wem::BakeRun run = wem::SimulateClip(document, clip, physics.BakeHooks());
        REQUIRE(wem::BakeClip(document, run).ok);
        const std::vector<edit::PhysicsProblem> rows = RowsOf(document, edit::ProblemKind::ClothFitsWorse);
        REQUIRE(rows.size() == 1u);
        CHECK(rows[0].fix == edit::ProblemFix::FullDetail);
        CHECK_FALSE(edit::FixProblem(document, 0, rows[0]).empty());
        CHECK(document.models[0].physics.cloths[0].recipe->bakeInto == wem::ClothBakeInto::FullDetail);
    }
    // StarCraft II, told its cloth meets the floor only here.
    {
        wem::Document document = CapeCloth();
        document.declare(wem::ProfileId::Sc2);
        CHECK(RowsOf(document, edit::ProblemKind::ClothFloorSc2).size() == 1u);
    }
}

// ---- G-M3b (EDIT_MODE_PHYSICS_MODES_PLAN.md §7): the rule again, the name, the rows ----

TEST_CASE("G-M3b pins by the rule take back a stroke, and the name changes with its recipe", "[cloth][modes]") {
    flakes::edit::EditSession session(CapeCloth(), wem::ProfileId::Wc3Reforged);
    wem::Model& model = session.Document().models[0];
    const u32 cloth = model.physics.cloths[0].id;
    const auto movable = [&] {
        const auto lane = session.Document().models[0].meshes[0].attributes.get<u8>(geom::names::kClothMovable,
                                                                                      geom::Domain::Vertex);
        return std::vector<u8>(lane.begin(), lane.end());
    };
    const std::vector<u8> ruled = movable();
    // A stroke of the pin brush: every cage vertex pinned, the recipe told so.
    const std::vector<u8> cage = flakes::edit::CageVertices(model, model.physics.cloths[0]);
    std::vector<u32> all;
    for (u32 v = 0; v < cage.size(); ++v)
        if (cage[v] != 0)
            all.push_back(v);
    flakes::edit::PhysicsState before = flakes::edit::CapturePhysics(session.Document(), 0);
    flakes::edit::WritePins(model, 0, all, false);
    model.physics.cloths[0].recipe->pinsByHand = true;
    REQUIRE(session.Commit(flakes::edit::FinishPhysics(session.Document(), 0, std::move(before))));
    REQUIRE(movable() != ruled);
    REQUIRE(session.Commit(flakes::edit::PinsByRule(session.Document(), 0, cloth)));
    CHECK(movable() == ruled);
    CHECK_FALSE(session.Document().models[0].physics.cloths[0].recipe->pinsByHand);
    // Rename: the recipe's name, once; the same name again changes nothing.
    REQUIRE(session.Commit(flakes::edit::RenameCloth(session.Document(), 0, cloth, "Cape")));
    CHECK(session.Document().models[0].physics.cloths[0].recipe->name == "Cape");
    CHECK(flakes::edit::RenameCloth(session.Document(), 0, cloth, "Cape").empty());
    CHECK(flakes::edit::RenameCloth(session.Document(), 0, cloth, "").empty());
    // Every recipe row is there for a cloth made here, none for one from a file.
    const flakes::edit::ClothRows made = flakes::edit::ClothRowsOf(session.Document().models[0].physics.cloths[0]);
    CHECK((made.threshold && made.bones && made.pinsByRule && made.bakeInto && made.simulationMesh && made.remake &&
           made.update && made.rename));
    wem::Cloth shipped = session.Document().models[0].physics.cloths[0];
    shipped.recipe.reset();
    const flakes::edit::ClothRows file = flakes::edit::ClothRowsOf(shipped);
    CHECK_FALSE((file.threshold || file.bones || file.pinsByRule || file.bakeInto || file.simulationMesh ||
                 file.remake || file.update || file.rename));
}

TEST_CASE("G-M3b a renamed cloth's bones go out to Warcraft III under its new name", "[cloth][modes]") {
    u32 clip = 0;
    wem::Document document = WalkingCape(&clip);
    document.models[0].physics.cloths[0].recipe->bakeInto = wem::ClothBakeInto::FullDetail;
    const std::string before = document.models[0].physics.cloths[0].recipe->name;
    REQUIRE(before == "Cloth01");
    REQUIRE_FALSE(edit::RenameCloth(document, 0, document.models[0].physics.cloths[0].id, "Mantle").empty());
    StagePhysics physics;
    const wem::BakeRun run = wem::SimulateClip(document, clip, physics.BakeHooks());
    REQUIRE(run.complete);
    REQUIRE(wem::BakeClip(document, run).ok);
    io::MdxExportOptions options;
    options.profile = wem::ProfileId::Wc3Reforged;
    options.rescale = false;
    options.clothDetail = wem::ClothDetail::Low;
    const io::MdxExportResult result = io::ConvertWemToMdx(document, options);
    REQUIRE(result.ok());
    const wem::Result<wem::Document> back = wem::MdxConverter().fromMdx(*result.model);
    REQUIRE(back.ok());
    usize named = 0, stale = 0;
    for (const wem::Node& node : back.value->models[0].nodes.nodes) {
        named += node.name.rfind("Mantle_", 0) == 0 ? 1u : 0u;
        stale += node.name.rfind(before, 0) == 0 ? 1u : 0u;
    }
    CHECK(named > 0u);
    CHECK(stale == 0u);
}

TEST_CASE("G-M3b by bone chooses in one mesh: the one its bones carry most, or the one already chosen",
          "[cloth][modes]") {
    // Kael'thas's side cape: its bones also carry a strip of another mesh, and
    // a cloth is one mesh's.
    wem::Document document = CapeFigure(false);
    wem::Model& model = document.models[0];
    const std::vector<u32> cape = CapeFaces(document);
    geom::MeshBuilder builder;
    builder.addSection(wem::MeshSection{});
    const geom::VertexId a = builder.addVertex(Vector3f{0, -10, 60});
    const geom::VertexId b = builder.addVertex(Vector3f{0, -14, 60});
    const geom::VertexId c = builder.addVertex(Vector3f{0, -12, 55});
    for (const geom::VertexId v : {a, b, c})
        builder.addInfluence(v, kCape1, 1.0f);
    builder.addTriangle(a, b, c);
    // The strip first: the first mesh the bones carry anything of is not the
    // one they carry most.
    model.meshes.insert(model.meshes.begin(), builder.build().mesh);
    const std::vector<u32> chain = flakes::edit::BonesOfClick(model, kCape1, true);
    REQUIRE_FALSE(wem::FacesByBone(model.meshes[0], chain).empty());
    const flakes::edit::BoneFaces most = flakes::edit::FacesOfBones(model, chain);
    CHECK(most.mesh == 1u);
    CHECK(most.faces == cape);
    // Adding to the strip already chosen stays in its mesh.
    const flakes::edit::BoneFaces within = flakes::edit::FacesOfBones(model, chain, 0);
    CHECK(within.mesh == 0u);
    CHECK(within.faces.size() == 1u);
    CHECK(flakes::edit::FacesOfBones(model, {}).mesh == wem::kInvalidIndex);
}

TEST_CASE("G-M3b by bone takes a bone's faces and a double-click its chain's; the steps count a cloth",
          "[cloth][modes]") {
    const wem::Document document = CapeFigure(false);
    const wem::Model& model = document.models[0];
    // An Alt+click names the bone; a double-click its chain, as ChainOf walks it.
    CHECK(flakes::edit::BonesOfClick(model, kCape1, false) == std::vector<u32>{kCape1});
    const std::vector<u32> chain = flakes::edit::BonesOfClick(model, kCape1, true);
    CHECK(chain == kCapeBones);
    CHECK(wem::FacesByBone(model.meshes[0], chain) == CapeFaces(document));
    // One bone's faces are some of its chain's.
    const std::vector<u32> one = wem::FacesByBone(model.meshes[0], flakes::edit::BonesOfClick(model, kCape1, false));
    const std::vector<u32> all = CapeFaces(document);
    CHECK_FALSE(one.empty());
    CHECK(one.size() < all.size());
    for (const u32 face : one)
        CHECK(std::find(all.begin(), all.end(), face) != all.end());
    // What Cloth's closed steps say of a cloth: its faces, its pins, and the
    // bone it hangs from.
    const wem::Document made = CapeCloth();
    const wem::Cloth& cloth = made.models[0].physics.cloths[0];
    const flakes::edit::ClothCounts counts = flakes::edit::ClothCountsOf(made.models[0], cloth);
    CHECK(counts.faces == wem::ClothFaces(made.models[0], cloth).size());
    CHECK(counts.pinned > 0);
    CHECK(counts.pinned < counts.particles);
    CHECK(counts.hangsFrom == kSpine);
    // The list's row says in how many animations keys switch its Active.
    u32 clip = 0;
    wem::Document keyed = CapeWithClip(&clip);
    const u32 id = keyed.models[0].physics.cloths[0].id;
    CHECK(flakes::edit::ClipsKeyingActive(keyed, 0, id).empty());
    const flakes::edit::SwitchRow row{flakes::edit::SwitchRow::Kind::Cloth, id};
    flakes::edit::WriteSpans(keyed, 0, clip, row,
                             flakes::edit::OffFrom(flakes::edit::KeyedSpans(keyed, 0, clip, row), 500, 250));
    CHECK(flakes::edit::ClipsKeyingActive(keyed, 0, id) == std::vector<u32>{clip});
}

TEST_CASE("a field changed on one of two picked cloths goes to both, and only it", "[cloth][pick]") {
    wem::Document document = CapeFigure(false);
    wem::PhysicsSet& physics = document.models[0].physics;
    wem::Cloth first, second;
    first.id = 1;
    second.id = 2;
    first.density = 1.0f;
    second.density = 2.0f;
    first.damping = 0.1f;
    second.damping = 0.4f;
    first.wind = {1, 2, 3};
    second.wind = {4, 5, 6};
    first.colliders = {10, 11};
    second.colliders = {11, 12};
    first.sc2 = wem::Sc2ClothParams{};
    first.recipe = wem::ClothRecipe{};
    second.recipe = wem::ClothRecipe{};
    first.recipe->bones = {3, 4};
    second.recipe->bones = {4, 5};
    second.recipe->threshold = 0.6f;
    physics.cloths = {first, second};

    wem::Cloth edited = first;
    edited.density = 5.0f;
    edited.wind.y = 9.0f;
    edited.colliders = {11, 13};
    edited.sc2->liftFactor = 0.9f;
    edited.recipe->bones = {4};
    const std::vector<u32> both{1, 2};
    const wem::Document before = document;
    edit::PhysicsEdit step = edit::SetCloths(document, 0, edit::SpreadCloth(document, 0, both, edited));
    REQUIRE_FALSE(step.empty());
    const wem::Cloth& one = *document.models[0].physics.cloth(1);
    const wem::Cloth& two = *document.models[0].physics.cloth(2);
    CHECK(one.density == 5.0f);
    CHECK(two.density == 5.0f);
    CHECK(two.damping == 0.4f); // Not touched, and not the first's.
    CHECK(two.wind.x == 4.0f);
    CHECK(two.wind.y == 9.0f);
    CHECK(two.colliders == std::vector<u32>{11, 12, 13}); // 10 was never its.
    CHECK(two.recipe->bones == std::vector<u32>{4, 5});
    CHECK(two.recipe->threshold == 0.6f);
    CHECK_FALSE(two.sc2.has_value());
    // One entry: undone, both are as they were.
    edit::WritePhysics(document, step.before, 0);
    CHECK(document.models[0].physics.cloth(2)->density == 2.0f);
    CHECK(document.models[0].physics.cloth(1)->density == 1.0f);
}

TEST_CASE("a field changed on one of the picked colliders leaves one that follows a shape", "[cloth][pick]") {
    wem::Document document = CapeFigure(false);
    wem::PhysicsSet& physics = document.models[0].physics;
    wem::ClothCollider first, second, shaped;
    first.id = 1;
    second.id = 2;
    shaped.id = 3;
    shaped.body = 7;
    first.radius = second.radius = shaped.radius = 1.0f;
    first.length = 3.0f;
    second.length = 8.0f;
    physics.colliders = {first, second, shaped};
    wem::ClothCollider edited = first;
    edited.radius = 2.5f;
    const std::vector<wem::ClothCollider> now = edit::SpreadCollider(document, 0, std::vector<u32>{1, 2, 3}, edited);
    REQUIRE(now.size() == 2);
    CHECK(now[1].id == 2);
    CHECK(now[1].radius == 2.5f);
    CHECK(now[1].length == 8.0f);
}
