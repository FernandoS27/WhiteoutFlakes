// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026 Fernando Sahmkow

// The Workshop's Fracture on a document (EDIT_MODE_FRACTURE_DESIGN.md §9,
// §17): G-F4, a wall broken by `BreakModel`, its physics built, and its clip
// recorded on the host's own physics.

#include <catch2/catch_test_macros.hpp>

#include "edit/fracture_edits.h"
#include "edit/physics_forces.h"
#include "edit/physics_problems.h"
#include "edit/physics_simulate.h"
#include "export/pose_stage_physics.h"
#include "io/wem/wem_export.h"
#include "io/wem/wem_import.h"

#include <whiteout/models/m3/structures.h>
#include <whiteout/models/mdx/writer.h>
#include <whiteout/models/wem/anim/animator.h>
#include <whiteout/models/wem/geometry/builder.h>
#include <whiteout/models/wem/geometry/fracture/fracture.h>
#include <whiteout/models/wem/meshes/remove.h>
#include <whiteout/models/wem/physics/bake.h>
#include <whiteout/models/wem/physics/switches.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <vector>

using namespace whiteout;
using namespace whiteout::models::wem;
namespace fr = whiteout::models::wem::geom::fracture;
namespace edit = whiteout::flakes::edit;

namespace {

constexpr f32 kWidth = 400.0f;
constexpr f32 kDepth = 40.0f;
constexpr f32 kHeight = 300.0f;

/// A Warcraft III wall standing on the grid, rigid on its root, with a 3 s
/// Death.
Document Wall() {
    Document document;
    document.defaultProfile = ProfileId::Wc3Reforged;
    document.profiles = {ProfileId::Wc3Reforged};
    document.models.emplace_back();
    Model& model = document.models[0];
    Node root;
    root.name = "Root";
    root.kind = NodeKind::Bone;
    root.resetPayloadForKind();
    model.nodes.add(root);
    geom::MeshBuilder b;
    MeshSection section;
    section.rigidNode = 0;
    b.addSection(section);
    const Vector3f lo(-kWidth / 2, -kDepth / 2, 0.0f);
    const Vector3f hi(kWidth / 2, kDepth / 2, kHeight);
    std::vector<geom::VertexId> v;
    for (u32 i = 0; i < 8; ++i)
        v.push_back(b.addVertex(Vector3f((i & 1) ? hi.x : lo.x, (i & 2) ? hi.y : lo.y, (i & 4) ? hi.z : lo.z)));
    const u32 loops[6][4] = {{0, 4, 6, 2}, {1, 3, 7, 5}, {0, 1, 5, 4}, {2, 6, 7, 3}, {0, 2, 3, 1}, {4, 5, 7, 6}};
    for (const auto& loop : loops)
        b.addFace(std::array<geom::VertexId, 4>{v[loop[0]], v[loop[1]], v[loop[2]], v[loop[3]]}, 0);
    Mesh mesh = b.build().mesh;
    mesh.name = "Wall";
    model.meshes.push_back(std::move(mesh));
    model.materialSlots = {"Stone"};
    Clip death;
    death.name = "Death";
    death.model = 0;
    death.duration = 3.0f;
    death.containers.emplace_back();
    document.clips.push_back(std::move(death));
    return document;
}

struct Broken {
    Document document;
    fr::FractureResult result;
    edit::FracturePhysicsMade made;
    edit::FracturePhysics physics;
};

/// The wall broken into @p pieces; its pieces whose lowest point is under 15 %
/// of its height stay.
Broken Break(u16 pieces, bool blast, bool keepWhole = true) {
    Broken out;
    out.document = Wall();
    fr::FractureSpec spec;
    spec.targets.push_back({0, pieces});
    spec.seed = 3;
    spec.keepWhole = keepWhole;
    out.result = fr::BreakModel(out.document, 0, spec);
    REQUIRE(out.result.ok());
    out.physics.name = "Wall";
    out.physics.centre = Vector3f(0.0f, -kDepth, 0.3f * kHeight);
    out.physics.radius = 1.5f * kWidth;
    out.physics.strength = 10.0f;
    out.physics.at = 0.0f;
    // The bottom row stays: its lowest point under 15 % of the height.
    const Model& model = out.document.models[0];
    std::vector<f32> lowest(out.result.pieces.size(), 1e30f);
    for (const u32 mesh : out.result.made) {
        if (mesh >= model.meshes.size())
            continue;
        const Mesh& m = model.meshes[mesh];
        const auto positions = m.attributes.get<Vector3f>(geom::names::kPosition, geom::Domain::Vertex);
        for (u32 v = 0; v < positions.size(); ++v)
            for (u32 p = 0; p < out.result.pieces.size(); ++p)
                if (m.skin.forVertex(v).front().bone == out.result.pieces[p].node)
                    lowest[p] = std::min(lowest[p], positions[v].z);
    }
    for (const f32 z : lowest)
        out.physics.statics.push_back(z < 0.15f * kHeight ? 1 : 0);
    out.made = edit::BuildFracturePhysics(out.document, 0, spec, out.result, out.physics);
    if (!blast)
        edit::ClearFieldSpans(out.document, 0, out.made.clip, out.made.field);
    return out;
}

BakeRun Record(const Document& document, u32 clip) {
    flakes::StagePhysics host;
    const BakeHooks hooks = host.BakeHooks();
    return SimulateClip(document, clip, hooks);
}

Vector3f Origin(const Matrix44f& m) {
    return Vector3f(m.data[3][0], m.data[3][1], m.data[3][2]);
}

/// Each piece's centroid, standing where @p run's @p step has it.
std::vector<Vector3f> Centroids(const Broken& broken, const BakeRun& run, u32 step) {
    Pose pose;
    const Animator animator(broken.document, 0);
    Mix mix;
    mix.plays.push_back(Play{run.clip, run.times[step], 1.0f, false});
    animator.evaluate(mix, pose);
    RecordedPose(broken.document, run, step, pose);
    std::vector<Vector3f> out;
    for (const fr::FracturePiece& piece : broken.result.pieces) {
        // The bone stands at the centroid at rest; its frame carries it.
        out.push_back(Origin(pose.frame[piece.node]));
    }
    return out;
}

} // namespace

TEST_CASE("G-F4 a fracture's pieces touch without bursting, and the blast throws them", "[fracture][g-f4]") {
    // No blast: the drop alone. Touching pieces hold one another up.
    {
        const Broken still = Break(30, false);
        const BakeRun run = Record(still.document, still.made.clip);
        REQUIRE(run.steps > 0);
        const std::vector<Vector3f> rest = Centroids(still, run, run.first);
        const std::vector<Vector3f> end = Centroids(still, run, run.first + run.steps);
        u32 moved = 0;
        for (std::size_t p = 0; p < rest.size(); ++p) {
            const f32 size = std::cbrt(std::max(still.result.pieces[p].volume, 1.0f));
            if ((end[p] - rest[p]).length() > 0.005f * size) {
                ++moved;
                std::printf("[G-F4] still: piece %zu moved %.2f (size %.1f)\n", p, (end[p] - rest[p]).length(), size);
            }
        }
        CHECK(moved == 0);
    }
    // The blast: away from its centre by 0.2 s; the static pieces stay.
    const Broken thrown = Break(30, true);
    const BakeRun run = Record(thrown.document, thrown.made.clip);
    REQUIRE(run.steps > 0);
    const u32 at = run.first + std::min(run.steps, static_cast<u32>(std::lround(0.2f / run.dt)));
    const std::vector<Vector3f> rest = Centroids(thrown, run, run.first);
    const std::vector<Vector3f> later = Centroids(thrown, run, at);
    const Vector3f centre = thrown.physics.centre;
    u32 dynamic = 0;
    for (std::size_t p = 0; p < rest.size(); ++p) {
        if (thrown.physics.statics[p] != 0) {
            CHECK((later[p] - rest[p]).length() < 1e-3f);
            continue;
        }
        ++dynamic;
        CHECK((later[p] - centre).length() > (rest[p] - centre).length());
    }
    CHECK(dynamic > 0);
    // None below the floor at any step: a centroid under the grid by more than
    // the piece's own size is through it.
    for (u32 step = run.first; step <= run.first + run.steps; step += 6) {
        const std::vector<Vector3f> at = Centroids(thrown, run, step);
        for (std::size_t p = 0; p < at.size(); ++p)
            CHECK(at[p].z > -std::cbrt(std::max(thrown.result.pieces[p].volume, 1.0f)));
    }
    // Byte-identical, twice.
    const BakeRun again = Record(thrown.document, thrown.made.clip);
    REQUIRE(again.locals.size() == run.locals.size());
    CHECK(std::memcmp(again.locals.data(), run.locals.data(), run.locals.size() * sizeof(Transform)) == 0);
}

TEST_CASE("G-F4 250 pieces record three seconds in two", "[fracture][g-f4]") {
    const Broken many = Break(250, true);
    const auto start = std::chrono::steady_clock::now();
    const BakeRun run = Record(many.document, many.made.clip);
    const f64 seconds = std::chrono::duration<f64>(std::chrono::steady_clock::now() - start).count();
    std::printf("[G-F4] %zu pieces, %u steps recorded in %.3f s\n", many.result.pieces.size(), run.steps, seconds);
    CHECK(run.steps > 0);
    CHECK(seconds <= 2.0);
}

/// @p mesh's points, sorted: the mesh up to numbering.
std::vector<std::array<f32, 3>> PointsOf(const Mesh& mesh) {
    std::vector<std::array<f32, 3>> out;
    for (const Vector3f& p : mesh.attributes.get<const Vector3f>(geom::names::kPosition, geom::Domain::Vertex))
        out.push_back({p.x, p.y, p.z});
    std::sort(out.begin(), out.end());
    out.erase(std::unique(out.begin(), out.end()), out.end());
    return out;
}

u32 RigIndex(const Document& document, u32 id) {
    const std::vector<PhysicsRig>& rigs = document.models[0].physics.rigs;
    for (u32 r = 0; r < rigs.size(); ++r)
        if (rigs[r].id == id)
            return r;
    return kInvalidIndex;
}

TEST_CASE("G-F5 Remove gives the wall back, and the settings read back", "[fracture][g-f5]") {
    const Document wall = Wall();
    for (const bool keep : {true, false}) {
        INFO("keep the whole meshes: " << keep);
        const Broken broken = Break(16, true, keep);
        const u32 rig = RigIndex(broken.document, broken.made.rig);
        REQUIRE(rig != kInvalidIndex);
        const Model& made = broken.document.models[0];
        CHECK(edit::FractureOfMesh(made, 0) == rig);
        CHECK(edit::FractureOfNode(made, broken.made.field) == rig);
        CHECK(edit::FractureOfNode(made, 0) == kInvalidIndex);

        const edit::FractureSettings settings = edit::SettingsOfFracture(broken.document, 0, rig);
        REQUIRE(settings.targets.size() == 1);
        CHECK(settings.targets[0].mesh == 0);
        CHECK(settings.targets[0].pieces == 16);
        CHECK(settings.seed == 3);
        CHECK(settings.keepWhole == keep);
        CHECK(settings.blastSet);
        CHECK(std::abs(settings.blastRadius - broken.physics.radius) < 1e-3f);
        CHECK((settings.blastCentre - broken.physics.centre).length() < 1e-3f);
        CHECK(std::abs(settings.strength - 10.0f) < 1e-3f);
        CHECK(settings.clip == broken.made.clip);
        CHECK(std::abs(settings.length - broken.physics.length) < 2e-3f);
        CHECK_FALSE(settings.staticPlaces.empty());

        Document back = broken.document;
        REQUIRE(edit::Unfracture(back, 0, rig));
        const Model& m = back.models[0];
        CHECK(m.nodes.size() == wall.models[0].nodes.size());
        REQUIRE(m.meshes.size() == wall.models[0].meshes.size());
        CHECK(m.physics.rigs.empty());
        CHECK(m.physics.bodies.empty());
        CHECK(m.meshes[0].faceCount() == wall.models[0].meshes[0].faceCount());
        CHECK(PointsOf(m.meshes[0]) == PointsOf(wall.models[0].meshes[0]));
        CHECK(m.meshes[0].name == "Wall");
        bool keyed = true;
        edit::KeyedFieldSpans(back, 0, broken.made.clip, broken.made.field, &keyed);
        CHECK(back.clips[broken.made.clip].physics.has_value() == broken.document.clips[broken.made.clip].physics.has_value());
    }
}

TEST_CASE("G-F5 a hand edit is carried, and a deleted whole mesh rejoined", "[fracture][g-f5]") {
    // The whole meshes not kept: a point moved by hand comes back moved.
    {
        Broken broken = Break(16, true, false);
        Mesh& outside = broken.document.models[0].meshes[0];
        auto positions = outside.attributes.get<Vector3f>(geom::names::kPosition, geom::Domain::Vertex);
        const Vector3f corner(kWidth / 2, kDepth / 2, kHeight);
        const Vector3f moved = corner + Vector3f(25.0f, 0.0f, 0.0f);
        u32 found = 0;
        for (Vector3f& p : positions)
            if ((p - corner).length() < 1e-3f) {
                p = moved;
                ++found;
            }
        REQUIRE(found > 0);
        Document back = broken.document;
        REQUIRE(edit::Unfracture(back, 0, RigIndex(back, broken.made.rig)));
        const std::vector<std::array<f32, 3>> points = PointsOf(back.models[0].meshes[0]);
        CHECK(std::find(points.begin(), points.end(), std::array<f32, 3>{moved.x, moved.y, moved.z}) != points.end());
        CHECK(std::find(points.begin(), points.end(), std::array<f32, 3>{corner.x, corner.y, corner.z}) == points.end());
    }
    // Kept, then the whole mesh deleted by hand: the pieces are rejoined.
    {
        Broken broken = Break(16, true, true);
        const u32 rig = RigIndex(broken.document, broken.made.rig);
        const u32 whole = broken.document.models[0].physics.rigs[rig].fracture->sources[0];
        REQUIRE(whole < broken.document.models[0].meshes.size());
        std::vector<u8> drop(broken.document.models[0].meshes.size(), 0);
        drop[whole] = 1;
        Diagnostics ignored;
        RemoveMeshes(broken.document, 0, drop, ignored);
        REQUIRE(broken.document.models[0].physics.rigs[rig].fracture->sources[0] == kInvalidIndex);
        Document back = broken.document;
        REQUIRE(edit::Unfracture(back, 0, rig));
        CHECK(back.models[0].meshes.size() == 1);
        CHECK(PointsOf(back.models[0].meshes[0]) == PointsOf(Wall().models[0].meshes[0]));
    }
}

TEST_CASE("G-F5 the blast's strength reads back as edited by hand", "[fracture][g-f5]") {
    Broken broken = Break(16, true);
    Document& d = broken.document;
    const u32 field = broken.made.field;
    const u32 clip = broken.made.clip;
    const std::vector<edit::FieldSpan> spans = edit::KeyedFieldSpans(d, 0, clip, field);
    REQUIRE_FALSE(spans.empty());
    // As the Physics workspace keys it: written at a rest strength, then rest 0.
    auto& payload = std::get<ForceFieldPayload>(d.models[0].nodes.nodes[field].payload);
    payload.strength = 25.0f * edit::OneG(d);
    edit::WriteFieldSpans(d, 0, clip, field, spans);
    std::get<ForceFieldPayload>(d.models[0].nodes.nodes[field].payload).strength = 0.0f;
    const edit::FractureSettings settings = edit::SettingsOfFracture(d, 0, RigIndex(d, broken.made.rig));
    CHECK(std::abs(settings.strength - 25.0f) < 1e-3f);
}

/// @p document as Warcraft III's `.mdx`, the export baking when @p bake says,
/// written and hashed.
u64 MdxHash(const Document& document, bool bake) {
    namespace fs = std::filesystem;
    const fs::path scratch = fs::temp_directory_path() / "fracture_g6";
    fs::create_directories(scratch);
    flakes::StagePhysics stage;
    const StageHooks hooks = stage.Hooks();
    flakes::StagePhysics clips;
    const BakeHooks bakeHooks = clips.BakeHooks();
    flakes::io::MdxExportOptions options;
    options.profile = ProfileId::Wc3Reforged;
    options.stageHooks = &hooks;
    options.bakePhysics = bake;
    options.bakeHooks = &bakeHooks;
    const flakes::io::MdxExportResult result = flakes::io::ConvertWemToMdx(document, options);
    if (!result.ok())
        return 0;
    const fs::path file = scratch / "g6.mdx";
    ::whiteout::mdx::Writer().write(file.string(), *result.model);
    std::ifstream in(file, std::ios::binary);
    const std::vector<char> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    u64 hash = 1469598103934665603ull;
    for (const char c : bytes) {
        hash ^= static_cast<u8>(c);
        hash *= 1099511628211ull;
    }
    return bytes.empty() ? 0 : hash;
}

/// A step track's value at @p seconds.
f32 StepAt(const SubTrack& track, f32 seconds) {
    f32 value = 0.0f;
    for (std::size_t k = 0; k < track.times.size() && (k + 1) * sizeof(f32) <= track.values.size(); ++k) {
        if (k > 0 && track.times[k] > seconds + 1e-6f)
            break;
        std::memcpy(&value, track.values.data() + k * sizeof(f32), sizeof value);
    }
    return value;
}

TEST_CASE("G-F6 a fracture goes to each game as its rule says", "[fracture][g-f6]") {
    const Broken broken = Break(16, true);
    const Document& document = broken.document;
    flakes::StagePhysics stage;
    const StageHooks stageHooks = stage.Hooks();
    u32 dynamic = 0;
    for (const u8 s : broken.physics.statics)
        dynamic += s == 0 ? 1 : 0;
    REQUIRE(dynamic > 0);

    // Warcraft III: the export bakes the pieces' keys as the Bake button does.
    {
        Document baked = document;
        flakes::StagePhysics host;
        const BakeHooks hooks = host.BakeHooks();
        for (const u32 clip : BakeOrder(baked, UnbakedSetUpClips(baked))) {
            const BakeRun run = SimulateClip(baked, clip, hooks);
            REQUIRE(run.complete);
            REQUIRE(BakeClip(baked, run).ok);
        }
        const u64 exported = MdxHash(document, true);
        REQUIRE(exported != 0);
        CHECK(exported == MdxHash(baked, false));
        CHECK(exported != MdxHash(document, false));
    }

    // StarCraft II: the rig kept, its dynamic pieces on from the blast, and
    // the field written as a FOR_.
    {
        flakes::io::M3ExportOptions options;
        options.stageHooks = &stageHooks;
        options.keepStagedDocument = true;
        const flakes::io::M3ExportResult result = flakes::io::ConvertWemToM3(document, options);
        REQUIRE(result.ok());
        REQUIRE(result.staged.has_value());
        CHECK(result.model->forces.size() == 1);
        CHECK(result.model->rigidBodies.size() == document.models[0].physics.bodies.size());
        const Document& staged = *result.staged;
        u32 death = kInvalidIndex;
        for (u32 c = 0; c < staged.clips.size(); ++c)
            if (staged.clips[c].name == "Death")
                death = c;
        REQUIRE(death != kInvalidIndex);
        u32 on = 0;
        for (const PhysicsBody& body : staged.models[0].physics.bodies) {
            const u32 channel = FindPhysicsChannel(staged.models[0], body.id, Channel::PhysicsDynamic);
            const SubTrack* track = channel != kInvalidIndex ? FindSubTrack(staged.clips[death], channel) : nullptr;
            if (track != nullptr && !track->times.empty() && StepAt(*track, 0.05f) >= 0.5f)
                ++on;
        }
        CHECK(on == dynamic);
    }

    // World of Warcraft simulates from creation: the rig dropped, and said.
    {
        Document scratch;
        flakes::io::WemStagingOptions staging;
        const flakes::io::WemStagingResult staged =
            flakes::io::PrepareWemExport(document, ProfileId::Wow, scratch, staging, &stageHooks);
        REQUIRE(staged.ok());
        // Dropped as every rig is: its bodies gone, its record left empty.
        bool kept = false;
        for (const PhysicsRig& rig : staged.document->models[0].physics.rigs)
            kept = kept || (rig.fracture.has_value() && !rig.bodies.empty());
        CHECK_FALSE(kept);
        CHECK(staged.document->models[0].physics.bodies.empty());
        bool said = false;
        for (const Diagnostic& d : staged.diagnostics.all())
            said = said || d.message.find("fracture") != std::string::npos;
        CHECK(said);
    }
}

TEST_CASE("A fracture still moving where its clip ends is a problem", "[fracture]") {
    const auto moving = [](const Document& document, const BakeRun* run) {
        for (const edit::PhysicsProblem& row : edit::FindProblems(document, 0, run))
            if (row.kind == edit::ProblemKind::FractureMovingAtEnd)
                return true;
        return false;
    };
    // A blast clip that ends while the pieces fly.
    Broken thrown = Break(30, true);
    thrown.document.clips[thrown.made.clip].duration = 0.2f;
    const BakeRun cut = Record(thrown.document, thrown.made.clip);
    REQUIRE(cut.recorded() >= 2);
    CHECK(moving(thrown.document, &cut));
    CHECK_FALSE(moving(thrown.document, nullptr));
    // The wall with no blast has come to rest by its clip's end.
    const Broken still = Break(30, false);
    const BakeRun rest = Record(still.document, still.made.clip);
    CHECK_FALSE(moving(still.document, &rest));
}

TEST_CASE("A fracture's rig, field and keys", "[fracture]") {
    const Broken broken = Break(12, true);
    const Model& model = broken.document.models[0];
    const PhysicsRig* rig = model.physics.rig(broken.made.rig);
    REQUIRE(rig != nullptr);
    CHECK(rig->start == RigStart::Animated);
    CHECK(rig->bodies.size() == broken.result.pieces.size());
    REQUIRE(rig->fracture.has_value());
    CHECK(rig->fracture->field == broken.made.field);
    CHECK(rig->fracture->channel == broken.made.channel);
    CHECK(rig->fracture->seeds.size() == broken.result.seeds.size());
    for (const u32 id : rig->bodies) {
        const PhysicsBody* body = model.physics.body(id);
        REQUIRE(body != nullptr);
        CHECK(body->motion == BodyMotion::Kinematic);
        CHECK_FALSE(body->simulates);
        CHECK(body->forceChannels == ((1u << broken.made.channel) | (1u << 17)));
        REQUIRE(body->sc2.has_value());
        CHECK(body->sc2->stackable);
        REQUIRE(!body->shapes.empty());
        CHECK(body->shapes.front().kind == PhysicsShapeKind::ConvexHull);
    }
    // The field: a root node at the blast, pushing nothing at rest.
    REQUIRE(broken.made.field < model.nodes.size());
    const Node& field = model.nodes.nodes[broken.made.field];
    CHECK(field.parent == kInvalidNode);
    CHECK(field.name == "Wall_Blast");
    const auto& payload = std::get<ForceFieldPayload>(field.payload);
    CHECK(payload.strength == 0.0f);
    CHECK(payload.kind == ForceKind::Radial);
    CHECK(payload.falloff);
    // The clip: set up for the bake, with the rig's drop and the pulse keyed.
    const Clip& clip = broken.document.clips[broken.made.clip];
    REQUIRE(clip.physics.has_value());
    CHECK(clip.physics->plays == BakePlays::Once);
    bool keyed = false;
    edit::SwitchRow row;
    row.kind = edit::SwitchRow::Kind::Rig;
    row.record = rig->id;
    CHECK_FALSE(edit::KeyedSpans(broken.document, 0, broken.made.clip, row, &keyed).empty());
    CHECK(keyed);
    bool fieldKeyed = false;
    CHECK_FALSE(edit::KeyedFieldSpans(broken.document, 0, broken.made.clip, broken.made.field, &fieldKeyed).empty());
    CHECK(fieldKeyed);
}
