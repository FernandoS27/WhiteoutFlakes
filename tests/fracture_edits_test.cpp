// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026 Fernando Sahmkow

// The Workshop's Fracture on a document (EDIT_MODE_FRACTURE_DESIGN.md Â§9,
// Â§17): G-F4, a wall broken by `BreakModel`, its physics built, and its clip
// recorded on the host's own physics. And the next round's start and filling
// (EDIT_MODE_FRACTURE_NEXT_DESIGN.md Â§7): G-R4, G-R5.

#include <catch2/catch_test_macros.hpp>

#include "edit/fracture_edits.h"
#include "edit/material_edits.h"
#include "edit/physics_fit.h"
#include "edit/physics_forces.h"
#include "edit/physics_game_line.h"
#include "edit/physics_problems.h"
#include "edit/physics_simulate.h"
#include "export/pose_stage_physics.h"
#include "io/wem/wem_export.h"
#include "io/wem/wem_import.h"

#include <whiteout/models/m3/engine_compat.h>
#include <whiteout/models/m3/structures.h>
#include <whiteout/models/mdx/writer.h>
#include <whiteout/models/wem/anim/animator.h>
#include <whiteout/models/wem/anim/rests.h>
#include <whiteout/models/wem/anim/track_read.h>
#include <whiteout/models/wem/converters.h>
#include <whiteout/models/wem/geometry/builder.h>
#include <whiteout/models/wem/geometry/fracture/fracture.h>
#include <whiteout/models/wem/meshes/remove.h>
#include <whiteout/models/wem/physics/bake.h>
#include <whiteout/models/wem/physics/references.h>
#include <whiteout/models/wem/physics/switches.h>
#include <whiteout/models/wem/validate.h>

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

/// How a `Break` starts (NEXT Â§4.2).
struct Start {
    edit::FracturePush push = edit::FracturePush::Blast;
    edit::FractureRelease release = edit::FractureRelease::AllAtOnce;
    f32 over = 1.0f;
    f32 timeScale = 1.0f;
};

/// The wall broken into @p pieces; its pieces whose lowest point is under 15 %
/// of its height stay.
Broken Break(u16 pieces, bool blast, bool keepWhole = true, Start start = {}) {
    Broken out;
    out.document = Wall();
    fr::FractureSpec spec;
    spec.targets.push_back({0, pieces});
    spec.seed = 3;
    spec.keepWhole = keepWhole;
    out.result = fr::BreakModel(out.document, 0, spec);
    REQUIRE(out.result.ok());
    out.physics.push = start.push;
    out.physics.release = start.release;
    out.physics.over = start.over;
    out.physics.timeScale = start.timeScale;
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
    if (!blast && out.made.field != kInvalidNode)
        edit::ClearFieldSpans(out.document, 0, out.made.clip, out.made.field);
    return out;
}

edit::SwitchRow BodyRow(u32 id) {
    edit::SwitchRow row;
    row.kind = edit::SwitchRow::Kind::Body;
    row.record = id;
    return row;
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
    // No blast: the drop alone. Touching pieces hold one another up: they
    // settle onto their hulls' contact slop, under 1 % of their size, and no
    // further. (A start at the clip's first frame hid that settle in the frame
    // a bake holds before the clip; the start is a frame later now.)
    {
        const Broken still = Break(30, false);
        const BakeRun run = Record(still.document, still.made.clip);
        REQUIRE(run.steps > 0);
        const std::vector<Vector3f> rest = Centroids(still, run, run.first);
        const std::vector<Vector3f> end = Centroids(still, run, run.first + run.steps);
        u32 moved = 0;
        for (std::size_t p = 0; p < rest.size(); ++p) {
            const f32 size = std::cbrt(std::max(still.result.pieces[p].volume, 1.0f));
            if ((end[p] - rest[p]).length() > 0.01f * size) {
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
        auto positions = outside.attributes.edit<Vector3f>(geom::names::kPosition, geom::Domain::Vertex);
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

// A break past a file's 16-bit indices is written as several geosets: the
// target's section again for each, with its tracks. Remove takes them out.
TEST_CASE("G-F5 Remove takes the sections a break added, and their tracks", "[fracture][g-f5]") {
    const auto tracks = [](const Model& model) {
        u32 count = 0;
        for (const AnimChannel& channel : model.animChannels.channels)
            count += channel.target.kind == TrackTarget::Kind::Section && channel.target.mesh == 0 ? 1 : 0;
        return count;
    };
    for (const bool keep : {true, false}) {
        INFO("keep the whole meshes: " << keep);
        Document document = Wall();
        AnimChannel fade;
        fade.id = document.models[0].animChannels.nextFreeId();
        fade.target.kind = TrackTarget::Kind::Section;
        fade.target.mesh = 0;
        fade.target.channel = Channel::Alpha;
        fade.valueType = geom::AttrType::F32;
        document.models[0].animChannels.add(fade);

        fr::FractureSpec spec;
        spec.targets.push_back({0, 16});
        spec.seed = 3;
        spec.keepWhole = keep;
        spec.mostVertices = 200;
        const fr::FractureResult result = fr::BreakModel(document, 0, spec);
        REQUIRE(result.ok());
        REQUIRE(result.sections > 0);
        REQUIRE(document.models[0].meshes[0].sections.size() == 1 + result.sections);
        CHECK(tracks(document.models[0]) == 1 + result.sections);
        // No geoset is past the limit, so no index is cut short.
        const auto geosets = MdxGeosetVertices(document, 0, ProfileId::Wc3Reforged);
        REQUIRE(geosets.size() >= 1 + result.sections);
        for (u32 g = 0; g < 1 + result.sections; ++g)
            CHECK(geosets[g].size() <= spec.mostVertices);

        edit::FracturePhysics physics;
        physics.name = "Wall";
        physics.centre = Vector3f(0.0f, -kDepth, 0.3f * kHeight);
        physics.radius = 1.5f * kWidth;
        physics.strength = 10.0f;
        physics.statics.assign(result.pieces.size(), 0);
        const edit::FracturePhysicsMade made = edit::BuildFracturePhysics(document, 0, spec, result, physics);
        const u32 rig = RigIndex(document, made.rig);
        REQUIRE(rig != kInvalidIndex);

        REQUIRE(edit::Unfracture(document, 0, rig));
        const Model& back = document.models[0];
        REQUIRE(back.meshes.size() == 1);
        CHECK(back.meshes[0].sections.size() == 1);
        CHECK(tracks(back) == 1);
        for (const u32 section : std::as_const(back.meshes[0]).faceSections())
            CHECK(section == 0);
        CHECK(PointsOf(back.meshes[0]) == PointsOf(Wall().models[0].meshes[0]));
        CHECK_FALSE(Validate(document, ValidateLevel::Manifold).hasErrors());
    }
}

// A skinned figure cannot be followed by rigid pieces: until the start, and
// in every other clip, the model draws the whole mesh, and the pieces take
// its place at the start (NEXT Â§11).
TEST_CASE("G-R6 the whole mesh draws until the start, and the pieces from it", "[fracture][g-r6]") {
    // A float track's keys, as whole milliseconds and values.
    const auto keysOf = [](const Document& document, u32 clip, u32 channel) {
        std::vector<std::pair<u32, f32>> keys;
        const SubTrack* track = FindSubTrack(document.clips[clip], channel);
        for (std::size_t k = 0; track != nullptr && k < track->times.size(); ++k) {
            f32 value = 0.0f;
            std::memcpy(&value, track->values.data() + k * sizeof(f32), sizeof value);
            keys.emplace_back(static_cast<u32>(std::lround(track->times[k] * 1000.0f)), value);
        }
        return keys;
    };
    const auto visibilityOf = [](const Model& model, u32 node) -> const AnimChannel* {
        for (const AnimChannel& channel : model.animChannels.channels)
            if (channel.target.kind == TrackTarget::Kind::Node && channel.target.node == node &&
                channel.target.channel == Channel::Visibility)
                return &channel;
        return nullptr;
    };
    const auto gateOf = [](const MeshSection& section) { return section.native.value(kSectionVisibilityNode, -1); };
    using Keys = std::vector<std::pair<u32, f32>>;

    // The wall, with a Stand before its Death and a Decay after.
    Document wall = Wall();
    Clip stand;
    stand.name = "Stand";
    stand.model = 0;
    stand.duration = 1.0f;
    stand.looping = true;
    stand.containers.emplace_back();
    wall.clips.insert(wall.clips.begin(), stand);
    Clip decay;
    decay.name = "Decay Flesh";
    decay.model = 0;
    decay.duration = 2.0f;
    decay.containers.emplace_back();
    wall.clips.push_back(decay);

    Document document = wall;
    fr::FractureSpec spec;
    spec.targets.push_back({0, 12});
    spec.seed = 3;
    const fr::FractureResult result = fr::BreakModel(document, 0, spec);
    REQUIRE(result.ok());
    REQUIRE(result.sources[0] == 1);
    edit::FracturePhysics physics;
    physics.name = "Wall";
    physics.centre = Vector3f(0.0f, -kDepth, 0.3f * kHeight);
    physics.radius = 1.5f * kWidth;
    physics.strength = 10.0f;
    physics.at = 0.5f;
    physics.statics.assign(result.pieces.size(), 0);
    physics.before = edit::FractureBefore::Whole;
    physics.wholeBefore = true;
    const edit::FracturePhysicsMade made = edit::BuildFracturePhysics(document, 0, spec, result, physics);
    const Model& model = document.models[0];

    // Two helpers at the root, each with a visibility that rests as every
    // other clip should play: the whole mesh shown, the pieces not.
    REQUIRE(made.wholeGate < model.nodes.size());
    REQUIRE(made.piecesGate < model.nodes.size());
    CHECK(model.nodes.nodes[made.wholeGate].name == "Wall_Whole");
    CHECK(model.nodes.nodes[made.piecesGate].name == "Wall_Pieces");
    CHECK(model.nodes.nodes[made.wholeGate].kind == NodeKind::Helper);
    CHECK(model.nodes.nodes[made.piecesGate].parent == kInvalidNode);
    const AnimChannel* whole = visibilityOf(model, made.wholeGate);
    const AnimChannel* pieces = visibilityOf(model, made.piecesGate);
    REQUIRE(whole != nullptr);
    REQUIRE(pieces != nullptr);
    CHECK(VisibilityRest(model, made.wholeGate) == 1.0f);
    CHECK(VisibilityRest(model, made.piecesGate) == 0.0f);

    // The whole mesh is drawn again, each behind its gate.
    REQUIRE(model.meshes.size() == 2);
    for (const MeshSection& section : model.meshes[0].sections)
        CHECK(gateOf(section) == made.piecesGate);
    for (const MeshSection& section : model.meshes[1].sections) {
        CHECK(gateOf(section) == made.wholeGate);
        CHECK(section.profiles == model.meshes[0].sections[0].profiles);
        CHECK(section.profiles != 0);
    }

    // They change hands at the start; the Decay that comes from the Death is
    // the pieces' from end to end, and Stand keys neither.
    REQUIRE(made.clip == 1);
    CHECK(document.clips[made.clip].name == "Death");
    CHECK(keysOf(document, 1, whole->id) == Keys{{0, 1.0f}, {500, 0.0f}});
    CHECK(keysOf(document, 1, pieces->id) == Keys{{0, 0.0f}, {500, 1.0f}});
    CHECK(keysOf(document, 2, whole->id) == Keys{{0, 0.0f}});
    CHECK(keysOf(document, 2, pieces->id) == Keys{{0, 1.0f}});
    CHECK(keysOf(document, 0, whole->id).empty());
    CHECK(keysOf(document, 0, pieces->id).empty());

    // In the file: a geoset each, and an alpha that says the same in every
    // sequence, Stand's from the gates' rests.
    {
        const Result<mdx::Model> written = MdxConverter().toMdx(document, ProfileId::Wc3Reforged);
        REQUIRE(written.ok());
        REQUIRE(written->geosets.size() == 2);
        REQUIRE(written->sequences.size() == 3);
        const auto alphaAt = [&](u32 geoset, u32 time) {
            for (const mdx::GeosetAnimation& animation : written->geosetAnimations) {
                if (animation.geosetId != geoset || !animation.alphaTracks.isUsed)
                    continue;
                f32 value = -1.0f;
                for (std::size_t k = 0; k < animation.alphaTracks.timestamps.size(); ++k)
                    if (animation.alphaTracks.timestamps[k] <= time)
                        value = animation.alphaTracks.keys_data[k];
                return value;
            }
            return -1.0f;
        };
        const u32 standAt = written->sequences[0].intervalStart;
        const u32 deathAt = written->sequences[1].intervalStart;
        const u32 decayAt = written->sequences[2].intervalStart;
        // Geoset 0 is the pieces, geoset 1 the whole mesh.
        CHECK(alphaAt(0, standAt) == 0.0f);
        CHECK(alphaAt(1, standAt) == 1.0f);
        CHECK(alphaAt(0, standAt + 900) == 0.0f);
        CHECK(alphaAt(0, deathAt) == 0.0f);
        CHECK(alphaAt(1, deathAt) == 1.0f);
        CHECK(alphaAt(0, deathAt + 499) == 0.0f);
        CHECK(alphaAt(1, deathAt + 499) == 1.0f);
        CHECK(alphaAt(0, deathAt + 500) == 1.0f);
        CHECK(alphaAt(1, deathAt + 500) == 0.0f);
        CHECK(alphaAt(0, decayAt) == 1.0f);
        CHECK(alphaAt(1, decayAt) == 0.0f);
    }
    // Nothing the gates added is an error: the one there is the field's kind,
    // which a Warcraft III profile never carried.
    for (const Diagnostic& said : Validate(document, ValidateLevel::Manifold).all())
        if (said.severity == Severity::Error) {
            INFO(ToString(said.code) << " " << said.message);
            CHECK((said.code == DiagCode::NodeKindNotCarried && said.where.index == made.field));
        }

    // StarCraft II has the gate itself: each batch behind its bone, whose
    // visibility rests as the gate does.
    {
        flakes::StagePhysics stage;
        const StageHooks stageHooks = stage.Hooks();
        flakes::io::M3ExportOptions options;
        options.stageHooks = &stageHooks;
        const flakes::io::M3ExportResult exported = flakes::io::ConvertWemToM3(document, options);
        REQUIRE(exported.ok());
        REQUIRE_FALSE(exported.model->divisions.empty());
        u32 behindWhole = 0;
        u32 behindPieces = 0;
        for (const auto& batch : exported.model->divisions[0].batches) {
            REQUIRE(batch.boneCount < exported.model->bones.size());
            const auto& bone = exported.model->bones[batch.boneCount];
            INFO("a batch behind " << bone.name);
            if (bone.name == "Wall_Whole") {
                ++behindWhole;
                CHECK(bone.visibility.initValue == 1u);
            } else {
                CHECK(bone.name == "Wall_Pieces");
                ++behindPieces;
                CHECK(bone.visibility.initValue == 0u);
            }
            CHECK(bone.visibility.isAnimated());
        }
        CHECK(behindWhole > 0);
        CHECK(behindPieces > 0);
    }

    // It reads back, and Remove leaves the model as it was.
    const u32 rig = RigIndex(document, made.rig);
    REQUIRE(rig != kInvalidIndex);
    CHECK(model.physics.rigs[rig].fracture->before == 1);
    CHECK(model.physics.rigs[rig].fracture->wholeGate == made.wholeGate);
    CHECK(edit::SettingsOfFracture(document, 0, rig).before == edit::FractureBefore::Whole);
    REQUIRE(edit::Unfracture(document, 0, rig));
    const Model& back = document.models[0];
    CHECK(back.nodes.size() == wall.models[0].nodes.size());
    REQUIRE(back.meshes.size() == 1);
    CHECK(back.meshes[0].name == "Wall");
    CHECK(PointsOf(back.meshes[0]) == PointsOf(wall.models[0].meshes[0]));
    REQUIRE(back.meshes[0].sections.size() == 1);
    CHECK(back.meshes[0].sections[0].native.find(kSectionVisibilityNode) == nullptr);
    CHECK(back.meshes[0].sections[0].profiles == wall.models[0].meshes[0].sections[0].profiles);
    // The gates' channels are gone; the rig's and the field's stay as a removed
    // record's do, naming nothing.
    for (const AnimChannel& left : back.animChannels.channels)
        CHECK(left.target.channel != Channel::Visibility);
    for (std::size_t c = 0; c < document.clips.size(); ++c)
        for (const SubTrackContainer& container : document.clips[c].containers)
            CHECK(container.subTracks.empty());
    CHECK_FALSE(Validate(document, ValidateLevel::Manifold).hasErrors());
}

TEST_CASE("G-R6 Auto draws the whole mesh for a mesh skinned to several bones", "[fracture][g-r6]") {
    Document document = Wall();
    edit::FractureSettings settings;
    settings.targets.push_back({0, 0});
    // The wall rides its root: its pieces follow it exactly.
    CHECK_FALSE(edit::SkinnedAcross(document.models[0].meshes[0]));
    CHECK_FALSE(edit::WholeBefore(document, 0, settings));
    settings.before = edit::FractureBefore::Whole;
    CHECK(edit::WholeBefore(document, 0, settings));

    // Bound over two bones, it bends, and rigid pieces would open.
    Node top;
    top.name = "Top";
    top.kind = NodeKind::Bone;
    top.resetPayloadForKind();
    top.parent = 0;
    document.models[0].nodes.add(top);
    Mesh& mesh = document.models[0].meshes[0];
    mesh.sections[0].rigidNode.reset();
    const auto positions = mesh.attributes.get<Vector3f>(geom::names::kPosition, geom::Domain::Vertex);
    mesh.skin.reset(static_cast<u32>(positions.size()));
    for (u32 v = 0; v < positions.size(); ++v) {
        const std::vector<geom::Influence> list = {geom::Influence{positions[v].z > 0.5f * kHeight ? 1u : 0u, 1.0f}};
        mesh.skin.assignVertex(v, list);
    }
    CHECK(edit::SkinnedAcross(mesh));
    settings.before = edit::FractureBefore::Auto;
    CHECK(edit::WholeBefore(document, 0, settings));
    settings.before = edit::FractureBefore::Pieces;
    CHECK_FALSE(edit::WholeBefore(document, 0, settings));
}

namespace {

/// The wall bound over two bones by height, the top one laid back a quarter
/// turn about the wall's middle line through the Death's first second.
Document BendingWall() {
    Document document = Wall();
    Model& model = document.models[0];
    Node top;
    top.name = "Top";
    top.kind = NodeKind::Bone;
    top.resetPayloadForKind();
    top.parent = 0;
    top.pivot = Vector3f(0, 0, 0.5f * kHeight);
    top.local.translation = top.pivot;
    model.nodes.add(top);
    Mesh& mesh = model.meshes[0];
    mesh.sections[0].rigidNode.reset();
    const auto positions = mesh.attributes.get<Vector3f>(geom::names::kPosition, geom::Domain::Vertex);
    mesh.skin.reset(static_cast<u32>(positions.size()));
    for (u32 v = 0; v < positions.size(); ++v) {
        const std::vector<geom::Influence> list = {geom::Influence{positions[v].z > 0.5f * kHeight ? 1u : 0u, 1.0f}};
        mesh.skin.assignVertex(v, list);
    }
    AnimChannel turn;
    turn.id = model.animChannels.nextFreeId();
    turn.target.kind = TrackTarget::Kind::Node;
    turn.target.node = 1;
    turn.target.channel = Channel::Rotation;
    turn.valueType = geom::AttrType::Quat;
    model.animChannels.add(turn);
    SubTrack track;
    track.channel = turn.id;
    track.interp = Interpolation::Linear;
    track.times = {0.0f, 1.0f};
    const f32 half = 3.14159265f / 4.0f;
    for (const Quaternion& q : {Quaternion{0, 0, 0, 1}, Quaternion{std::sin(half), 0, 0, std::cos(half)}}) {
        const u8* bytes = reinterpret_cast<const u8*>(&q);
        track.values.insert(track.values.end(), bytes, bytes + sizeof q);
    }
    document.clips[0].containers[0].subTracks.push_back(std::move(track));
    return document;
}

/// One plane across the wall at @p height, wide enough to cut all of it.
edit::FracturePlane AcrossWall(f32 height) {
    edit::FracturePlane plane =
        edit::PlaneAcross(Vector3f(-kWidth / 2, -kDepth / 2, 0), Vector3f(kWidth / 2, kDepth / 2, kHeight), Vector3f(0, 0, 1));
    plane.centre.z = height;
    return plane;
}

fr::FractureSpec SliceSpec(const std::vector<edit::FracturePlane>& planes) {
    fr::FractureSpec spec;
    spec.targets.push_back({0, 0});
    spec.method = fr::Method::Slices;
    spec.smallest = 0.0f;
    for (const edit::FracturePlane& plane : planes)
        spec.planes.push_back(edit::SliceOf(plane));
    return spec;
}

/// How far a body's first hull reaches along z, in its node's frame.
f32 HullHeight(const PhysicsBody& body) {
    f32 low = 1e30f;
    f32 high = -1e30f;
    for (const PhysicsShape& shape : body.shapes)
        for (const Vector3f& p : shape.points) {
            const Vector3f at = transform_point(p, shape.transform);
            low = std::min(low, at.z);
            high = std::max(high, at.z);
        }
    return high - low;
}

} // namespace

TEST_CASE("G-S1 a plane placed by hand cuts within its size, and reads back", "[fracture][g-s1]") {
    // Across the whole wall it makes two; half as wide it ends inside the
    // wall, and parts nothing.
    edit::FracturePlane plane = AcrossWall(0.4f * kHeight);
    {
        Document document = Wall();
        const fr::FractureResult whole = fr::BreakModel(document, 0, SliceSpec({plane}));
        REQUIRE(whole.ok());
        CHECK(whole.pieces.size() == 2);
        CHECK(whole.joined == 0);
    }
    edit::FracturePlane narrow = plane;
    narrow.centre.x = -kWidth / 2;
    narrow.width = kWidth / 4;
    {
        Document document = Wall();
        const fr::FractureResult none = fr::BreakModel(document, 0, SliceSpec({narrow}));
        REQUIRE(none.ok());
        CHECK(none.pieces.size() == 1);
        CHECK(none.joined == 1);
        CHECK(none.trianglesAfter == none.trianglesBefore);
    }

    // Two planes, one of them of a size of its own: the recipe keeps both as
    // they were placed, and the settings give them back.
    edit::FracturePlane second = AcrossWall(0.7f * kHeight);
    second.along = Vector3f(0, 1, 0);
    second.width = 3.0f * kDepth;
    second.height = 2.0f * kWidth;
    Broken out;
    out.document = Wall();
    const fr::FractureSpec spec = SliceSpec({plane, second});
    out.result = fr::BreakModel(out.document, 0, spec);
    REQUIRE(out.result.ok());
    CHECK(out.result.pieces.size() == 3);
    out.physics.name = "Wall";
    out.physics.radius = kWidth;
    out.physics.statics.assign(out.result.pieces.size(), 0);
    out.made = edit::BuildFracturePhysics(out.document, 0, spec, out.result, out.physics);
    const u32 rig = RigIndex(out.document, out.made.rig);
    REQUIRE(rig != kInvalidIndex);
    const FractureRecipe& recipe = *out.document.models[0].physics.rigs[rig].fracture;
    CHECK(recipe.planeNormals.size() == 2);
    CHECK(recipe.planeCentres.size() == 2);
    CHECK_FALSE(recipe.cutSkeleton);
    CHECK(recipe.bones.empty());
    edit::FractureSettings read = edit::SettingsOfFracture(out.document, 0, rig);
    CHECK(read.method == 1);
    REQUIRE(read.planes.size() == 2);
    CHECK(read.planes[0] == plane);
    CHECK(read.planes[1] == second);
    CHECK_FALSE(read.cutSkeleton);

    // A recipe from before planes had a size: each crosses all of its pieces.
    FractureRecipe& old = *out.document.models[0].physics.rigs[rig].fracture;
    old.planeCentres.clear();
    old.planeAlongs.clear();
    old.planeWidths.clear();
    old.planeHeights.clear();
    read = edit::SettingsOfFracture(out.document, 0, rig);
    REQUIRE(read.planes.size() == 2);
    for (u32 k = 0; k < 2; ++k) {
        CHECK(std::fabs(read.planes[k].normal.z - 1.0f) < 1e-5f);
        CHECK(std::fabs(read.planes[k].centre.z - (k == 0 ? plane : second).centre.z) < 1e-2f);
        CHECK(read.planes[k].width > 0.5f * kWidth);
        CHECK(read.planes[k].height > 0.5f * kWidth);
    }
    Document again = Wall();
    fr::FractureSpec respec = SliceSpec(read.planes);
    CHECK(fr::BreakModel(again, 0, respec).pieces.size() == 3);
}

TEST_CASE("G-S2 the skeleton cut: each piece on the bone that carries it, and gone with the fracture", "[fracture][g-s2]") {
    const Document whole = BendingWall();
    const u32 nodes = whole.models[0].nodes.size();
    const std::size_t channels = whole.models[0].animChannels.channels.size();
    const std::size_t tracks = whole.clips[0].containers[0].subTracks.size();

    // Bound over two bones, the wall bends: *Auto* draws it whole until the
    // start, with the skeleton cut too, whose pieces are rigid at the cut's rim.
    edit::FractureSettings settings;
    settings.targets.push_back({0, 0});
    settings.method = 1;
    settings.planes = {AcrossWall(0.5f * kHeight)};
    CHECK(edit::WholeBefore(whole, 0, settings));
    settings.cutSkeleton = true;
    CHECK(settings.SkeletonCut());
    CHECK(edit::WholeBefore(whole, 0, settings));
    settings.before = edit::FractureBefore::Pieces;
    CHECK_FALSE(edit::WholeBefore(whole, 0, settings));

    Broken out;
    out.document = whole;
    fr::FractureSpec spec = SliceSpec(settings.planes);
    spec.cutSkeleton = true;
    out.result = fr::BreakModel(out.document, 0, spec);
    REQUIRE(out.result.ok());
    REQUIRE(out.result.pieces.size() == 2);
    // The bottom half is the root's: its bone is a copy of the root, with a
    // copy of the top under it for the cut's points, which ride both. The top
    // half is the top bone's: its bone is a copy of that alone.
    for (const fr::FracturePiece& piece : out.result.pieces)
        CHECK(piece.bones.size() == (piece.centroid.z > 0.5f * kHeight ? 0u : 1u));
    CHECK(out.result.rebound > 0);
    out.physics.name = "Wall";
    out.physics.radius = kWidth;
    out.physics.push = edit::FracturePush::None;
    out.physics.at = 1.0f;
    out.physics.statics.assign(2, 0);
    out.made = edit::BuildFracturePhysics(out.document, 0, spec, out.result, out.physics);
    const Model& model = out.document.models[0];
    const u32 rig = RigIndex(out.document, out.made.rig);
    REQUIRE(rig != kInvalidIndex);
    const FractureRecipe recipe = *model.physics.rigs[rig].fracture;
    CHECK(recipe.cutSkeleton);
    CHECK(recipe.bones.size() == 1);
    CHECK(model.nodes.size() == nodes + 3);
    CHECK(edit::SettingsOfFracture(out.document, 0, rig).cutSkeleton);
    for (const u32 bone : recipe.bones)
        CHECK(edit::FractureOfNode(model, bone) == rig);

    // Each body rides its piece's own bone, a hull of the half it carries.
    REQUIRE(out.made.bodies.size() == 2);
    u32 upper = kInvalidIndex;
    for (u32 p = 0; p < 2; ++p) {
        const PhysicsBody* body = model.physics.body(out.made.bodies[p]);
        REQUIRE(body != nullptr);
        CHECK(body->node == out.result.pieces[p].node);
        INFO("piece " << p << ": hull " << HullHeight(*body));
        CHECK(HullHeight(*body) > 0.4f * kHeight);
        CHECK(HullHeight(*body) < 0.55f * kHeight);
        if (out.result.pieces[p].centroid.z > 0.5f * kHeight)
            upper = p;
    }
    REQUIRE(upper != kInvalidIndex);
    CHECK_FALSE(Validate(out.document, ValidateLevel::Manifold).hasErrors());

    // By the start the clip has laid the top half flat, a quarter turn back:
    // that is where its bone has its hull. Let go there, it falls as it lies,
    // its own bone under the physics; the bottom half stands on the grid.
    const BakeRun run = Record(out.document, out.made.clip);
    REQUIRE(run.recorded() > 0);
    // Each hull's middle, as its bone carries it at a step.
    const auto middles = [&](u32 step) {
        Pose pose;
        Mix mix;
        mix.plays.push_back(Play{run.clip, run.times[step], 1.0f, false});
        Animator(out.document, 0).evaluate(mix, pose);
        RecordedPose(out.document, run, step, pose);
        std::vector<Vector3f> at;
        for (u32 p = 0; p < 2; ++p) {
            const PhysicsBody& body = *model.physics.body(out.made.bodies[p]);
            at.push_back(transform_point(Origin(body.shapes[0].transform), pose.frame[body.node]));
        }
        return at;
    };
    const std::vector<Vector3f> first = middles(run.stepAt(1.0f));
    const std::vector<Vector3f> last = middles(std::min(run.first + run.steps, run.recorded() - 1));
    INFO("the top half's hull from z " << first[upper].z << " to " << last[upper].z);
    CHECK(std::fabs(first[upper].z - 0.5f * kHeight) < 0.1f * kHeight);
    CHECK(last[upper].z < first[upper].z - 0.2f * kHeight);
    CHECK(std::fabs(last[1 - upper].z - first[1 - upper].z) < 0.1f * kHeight);

    // Remove takes the copies and the tracks stated for them, and the wall is
    // bound to its own two bones again.
    Document removed = out.document;
    REQUIRE(edit::Unfracture(removed, 0, rig));
    const Model& back = removed.models[0];
    CHECK(back.nodes.size() == nodes);
    CHECK(removed.clips[0].containers[0].subTracks.size() == tracks);
    std::size_t transforms = 0;
    for (const AnimChannel& channel : back.animChannels.channels)
        if (channel.target.kind == TrackTarget::Kind::Node && channel.target.node < back.nodes.size() &&
            channel.target.channel == Channel::Rotation)
            ++transforms;
    CHECK(transforms == channels);
    REQUIRE(back.meshes.size() == 1);
    CHECK(PointsOf(back.meshes[0]) == PointsOf(whole.models[0].meshes[0]));
    for (u32 v = 0; v < back.meshes[0].vertexCount(); ++v)
        for (const geom::Influence& influence : back.meshes[0].skin.forVertex(v))
            CHECK(influence.bone < nodes);
}

namespace {

/// The bending wall with a ragdoll of its own, on death: a box on each bone
/// over its half of the wall, hinged where they meet.
Document RagdolledWall() {
    Document document = BendingWall();
    Model& model = document.models[0];
    const auto box = [&](u32 node, f32 low, f32 high) {
        PhysicsShape shape;
        shape.kind = PhysicsShapeKind::Box;
        shape.halfExtents = Vector3f(kWidth / 2, kDepth / 2, (high - low) / 2);
        Matrix44f at = Matrix44f::identity();
        at.data[3][2] = 0.5f * (low + high);
        shape.transform = at * AffineInverse(edit::fit::NodeFrame(model.nodes, node));
        PhysicsBody body = edit::fit::NewBody(model.physics, node, shape);
        model.physics.bodies.push_back(body);
        return body.id;
    };
    const u32 lower = box(0, 0.0f, 0.5f * kHeight);
    const u32 upper = box(1, 0.5f * kHeight, kHeight);
    PhysicsJoint hinge;
    hinge.id = model.physics.allocateId();
    hinge.bodyA = lower;
    hinge.bodyB = upper;
    hinge.kind = JointKind::Revolute;
    // It turns about the wall's long way, where the top bone does.
    const Matrix44f where =
        edit::fit::FrameAbout(Vector3f(0, 0, 0.5f * kHeight), Vector3f(1, 0, 0), Vector3f(0, 0, 1));
    edit::fit::PlaceJoint(hinge, model.nodes, where, 0, 1);
    model.physics.joints.push_back(hinge);
    PhysicsRig rig;
    rig.id = model.physics.allocateId();
    rig.name = "Ragdoll";
    rig.start = RigStart::OnDeath;
    rig.bodies = {lower, upper};
    model.physics.rigs.push_back(rig);
    return document;
}

/// The lowest and highest a body's shapes reach along z at rest, model space:
/// a box by its corners, a hull by its points.
std::pair<f32, f32> ReachOf(const Model& model, const PhysicsBody& body) {
    f32 low = 1e30f;
    f32 high = -1e30f;
    const Matrix44f node = edit::fit::NodeFrame(model.nodes, body.node);
    for (const PhysicsShape& shape : body.shapes) {
        std::vector<Vector3f> points = shape.points;
        if (shape.kind == PhysicsShapeKind::Box)
            for (u32 k = 0; k < 8; ++k)
                points.push_back(Vector3f((k & 1) ? shape.halfExtents.x : -shape.halfExtents.x,
                                          (k & 2) ? shape.halfExtents.y : -shape.halfExtents.y,
                                          (k & 4) ? shape.halfExtents.z : -shape.halfExtents.z));
        for (const Vector3f& p : points) {
            const f32 z = transform_point(p, shape.transform * node).z;
            low = std::min(low, z);
            high = std::max(high, z);
        }
    }
    return {low, high};
}

bool SameFrame(const Matrix44f& a, const Matrix44f& b) {
    return std::memcmp(&a.data, &b.data, sizeof a.data) == 0;
}

/// The ragdolled wall sliced at @p height with the skeleton cut, its physics
/// built to start @p at seconds into the Death; @p hinged false takes the
/// hinge out of the model's ragdoll first.
Broken SliceRagdoll(f32 height, bool cutRagdoll, bool fixed = false, f32 at = 0.0f, bool hinged = true) {
    Broken out;
    out.document = RagdolledWall();
    if (!hinged)
        out.document.models[0].physics.joints.clear();
    fr::FractureSpec spec = SliceSpec({AcrossWall(height)});
    spec.cutSkeleton = true;
    out.result = fr::BreakModel(out.document, 0, spec);
    REQUIRE(out.result.ok());
    REQUIRE(out.result.pieces.size() == 2);
    out.physics.name = "Wall";
    out.physics.radius = kWidth;
    out.physics.push = edit::FracturePush::None;
    out.physics.cutRagdoll = cutRagdoll;
    out.physics.at = at;
    out.physics.statics.assign(2, fixed ? 1 : 0);
    out.made = edit::BuildFracturePhysics(out.document, 0, spec, out.result, out.physics);
    return out;
}

} // namespace

TEST_CASE("G-S3 the ragdoll is cut with the skeleton: a part of it to each piece", "[fracture][g-s3]") {
    const Document whole = RagdolledWall();
    const PhysicsSet& own = whole.models[0].physics;
    const u32 lowerBody = own.bodies[0].id;
    const u32 upperBody = own.bodies[1].id;

    // Between the two bodies: each piece has the one that carried it, as it
    // was, on its own bone; no hull beside it; and the hinge between them is
    // in neither.
    {
        const Broken out = SliceRagdoll(0.5f * kHeight, true);
        const Model& model = out.document.models[0];
        CHECK(out.made.parts.size() == 2);
        CHECK(out.made.joints.empty());
        CHECK(out.made.severed == 1);
        REQUIRE(out.made.bodies.size() == 2);
        for (u32 p = 0; p < 2; ++p) {
            const PhysicsBody* part = model.physics.body(out.made.bodies[p]);
            REQUIRE(part != nullptr);
            CHECK(std::find(out.made.parts.begin(), out.made.parts.end(), part->id) != out.made.parts.end());
            CHECK(part->node == out.result.pieces[p].node);
            REQUIRE(part->shapes.size() == 1);
            CHECK(part->shapes[0].kind == PhysicsShapeKind::Box);
            CHECK(edit::BodyStateOf(*part) == edit::BodyState::Follows);
            CHECK_FALSE(part->exemptFromRagdoll);
            const bool top = out.result.pieces[p].centroid.z > 0.5f * kHeight;
            const auto [low, high] = ReachOf(model, *part);
            CHECK(std::fabs(low - (top ? 0.5f * kHeight : 0.0f)) < 1e-2f * kHeight);
            CHECK(std::fabs(high - (top ? kHeight : 0.5f * kHeight)) < 1e-2f * kHeight);
        }
        // The fracture's rig holds them; the model's own ragdoll is as it was.
        const u32 rig = RigIndex(out.document, out.made.rig);
        REQUIRE(rig != kInvalidIndex);
        CHECK(model.physics.rigs[rig].bodies.size() == 2);
        CHECK(model.physics.rigs[rig].fracture->cutRagdoll);
        CHECK(edit::SettingsOfFracture(out.document, 0, rig).cutRagdoll);
        CHECK(model.physics.bodies.size() == 4);
        CHECK(model.physics.joints.size() == 1);
        REQUIRE(model.physics.body(lowerBody) != nullptr);
        CHECK(model.physics.body(lowerBody)->node == 0u);
        CHECK(model.physics.body(upperBody)->node == 1u);
        CHECK(model.physics.rigs[0].bodies == std::vector<u32>{lowerBody, upperBody});
        CHECK_FALSE(Validate(out.document, ValidateLevel::Manifold).hasErrors());

        // Remove takes the parts with the fracture.
        Document removed = out.document;
        REQUIRE(edit::Unfracture(removed, 0, rig));
        CHECK(removed.models[0].physics.bodies.size() == 2);
        CHECK(removed.models[0].physics.joints.size() == 1);
        CHECK(removed.models[0].physics.rigs.size() == 1);
        CHECK(removed.models[0].nodes.size() == whole.models[0].nodes.size());
    }

    // Through the lower body: it is cut in two, a hull either side of the
    // plane; the upper piece has its part of it on its own bone, the upper
    // body whole on its copy of the top bone, and the hinge between the two.
    {
        const f32 cut = 0.25f * kHeight;
        Broken out = SliceRagdoll(cut, true, false, 1.0f);
        const Model& model = out.document.models[0];
        CHECK(out.made.parts.size() == 3);
        REQUIRE(out.made.joints.size() == 1);
        CHECK(out.made.severed == 0);
        const u32 upper = out.result.pieces[0].centroid.z > out.result.pieces[1].centroid.z ? 0 : 1;
        const fr::FracturePiece& top = out.result.pieces[upper];
        REQUIRE(top.bones.size() == 1);
        const PhysicsBody* below = model.physics.body(out.made.bodies[1 - upper]);
        const PhysicsBody* above = model.physics.body(out.made.bodies[upper]);
        REQUIRE(below != nullptr);
        REQUIRE(above != nullptr);
        for (const PhysicsBody* part : {below, above}) {
            REQUIRE(part->shapes.size() == 1);
            CHECK(part->shapes[0].kind == PhysicsShapeKind::ConvexHull);
            CHECK(part->shapes[0].material.density == own.bodies[0].shapes[0].material.density);
        }
        // Each keeps to its side of the plane, the engine's margin inside it.
        const f32 margin = edit::PolytopeMargin(out.document);
        CHECK(ReachOf(model, *below).first > -1e-2f * kHeight);
        CHECK(ReachOf(model, *below).second < cut);
        CHECK(ReachOf(model, *below).second > cut - 3.0f * margin);
        CHECK(ReachOf(model, *above).first > cut);
        CHECK(ReachOf(model, *above).first < cut + 3.0f * margin);
        CHECK(ReachOf(model, *above).second < 0.5f * kHeight + 1e-2f * kHeight);
        // The third part is the upper body, as it was, on the copy of its bone.
        const PhysicsBody* carried = nullptr;
        for (u32 k = 0; k < out.made.parts.size(); ++k)
            if (out.made.parts[k] != below->id && out.made.parts[k] != above->id) {
                carried = model.physics.body(out.made.parts[k]);
                CHECK(out.made.partPieces[k] == upper);
            }
        REQUIRE(carried != nullptr);
        CHECK(carried->node == top.bones[0]);
        CHECK(carried->shapes[0].kind == PhysicsShapeKind::Box);
        CHECK(SameFrame(carried->shapes[0].transform, own.bodies[1].shapes[0].transform));
        const PhysicsJoint* hinge = model.physics.joint(out.made.joints[0]);
        REQUIRE(hinge != nullptr);
        CHECK(hinge->bodyA == above->id);
        CHECK(hinge->bodyB == carried->id);
        CHECK(hinge->kind == JointKind::Revolute);
        CHECK(SameFrame(hinge->frameA, own.joints[0].frameA));
        CHECK(SameFrame(hinge->frameB, own.joints[0].frameB));
        const u32 rig = RigIndex(out.document, out.made.rig);
        REQUIRE(rig != kInvalidIndex);
        CHECK(model.physics.rigs[rig].bodies.size() == 3);

        // By the start the clip has laid the top bone flat, and the upper
        // body with it, out to one side of the hinge. Dropped there, the
        // upper piece is a ragdoll of its own: that body swings down, and the
        // hinge still holds the two together at the clip's end.
        const BakeRun run = Record(out.document, out.made.clip);
        REQUIRE(run.recorded() > 0);
        const auto posed = [&](u32 step) {
            Pose pose;
            Mix mix;
            mix.plays.push_back(Play{run.clip, run.times[step], 1.0f, false});
            Animator(out.document, 0).evaluate(mix, pose);
            RecordedPose(out.document, run, step, pose);
            return pose;
        };
        const Pose first = posed(run.stepAt(1.0f));
        const Pose last = posed(std::min(run.first + run.steps, run.recorded() - 1));
        const auto middle = [&](const Pose& pose) {
            return transform_point(Origin(carried->shapes[0].transform), pose.frame[carried->node]);
        };
        INFO("the upper body's middle from z " << middle(first).z << " to " << middle(last).z);
        CHECK(std::fabs(middle(first).z - 0.5f * kHeight) < 0.05f * kHeight);
        CHECK(middle(last).z < 0.42f * kHeight);
        const Vector3f onA = Origin(hinge->frameA * last.frame[above->node]);
        const Vector3f onB = Origin(hinge->frameB * last.frame[carried->node]);
        INFO("the hinge at " << onA.z << " on one part and " << onB.z << " on the other");
        CHECK((onA - onB).length() < 0.05f * kHeight);

        // Remove takes the parts and the joint stated for them.
        REQUIRE(edit::Unfracture(out.document, 0, rig));
        CHECK(out.document.models[0].physics.bodies.size() == 2);
        CHECK(out.document.models[0].physics.joints.size() == 1);
        CHECK(out.document.models[0].physics.joints[0].id == own.joints[0].id);
    }

    // A static piece's parts ignore the drop, as its hull would.
    {
        const Broken out = SliceRagdoll(0.25f * kHeight, true, true);
        REQUIRE(out.made.parts.size() == 3);
        for (const u32 id : out.made.parts)
            CHECK(out.document.models[0].physics.body(id)->exemptFromRagdoll);
    }

    // Left alone, each piece is one hull, and the recipe says so.
    {
        const Broken out = SliceRagdoll(0.25f * kHeight, false);
        const Model& model = out.document.models[0];
        CHECK(out.made.parts.empty());
        CHECK(out.made.joints.empty());
        CHECK(model.physics.bodies.size() == 4);
        CHECK(model.physics.joints.size() == 1);
        for (const u32 id : out.made.bodies) {
            REQUIRE(model.physics.body(id) != nullptr);
            CHECK(model.physics.body(id)->shapes[0].kind == PhysicsShapeKind::ConvexHull);
        }
        const u32 rig = RigIndex(out.document, out.made.rig);
        REQUIRE(rig != kInvalidIndex);
        CHECK_FALSE(model.physics.rigs[rig].fracture->cutRagdoll);
        CHECK_FALSE(edit::SettingsOfFracture(out.document, 0, rig).cutRagdoll);
    }
}

TEST_CASE("G-S3 a joint is where its pivot is, and a piece is what its own body holds", "[fracture][g-s3]") {
    // Through the upper body, above the hinge that holds it: the top piece's
    // skin was that body's, but what held the body is on the other side, and
    // it holds nothing itself. No part: the piece is hulled, as any is. The
    // lower piece has the lower body whole, the upper one cut at the plane,
    // and the hinge between them.
    {
        const f32 cut = 0.75f * kHeight;
        const Broken out = SliceRagdoll(cut, true);
        const Model& model = out.document.models[0];
        const u32 upper = out.result.pieces[0].centroid.z > out.result.pieces[1].centroid.z ? 0 : 1;
        CHECK(out.made.parts.size() == 2);
        CHECK(out.made.joints.size() == 1);
        CHECK(out.made.severed == 0);
        for (const u32 piece : out.made.partPieces)
            CHECK(piece == 1 - upper);
        const PhysicsBody* hull = model.physics.body(out.made.bodies[upper]);
        REQUIRE(hull != nullptr);
        CHECK(std::find(out.made.parts.begin(), out.made.parts.end(), hull->id) == out.made.parts.end());
        CHECK(hull->node == out.result.pieces[upper].node);
        CHECK(hull->shapes[0].kind == PhysicsShapeKind::ConvexHull);
        CHECK(ReachOf(model, *hull).first > cut - 1e-2f * kHeight);
        // The upper body's part in the lower piece stops at the plane.
        for (const u32 id : out.made.parts) {
            const PhysicsBody* part = model.physics.body(id);
            REQUIRE(part != nullptr);
            CHECK(ReachOf(model, *part).second < cut);
        }
    }

    // With no hinge in the model's ragdoll, the upper body's part in the top
    // piece is held to that piece's own body by nothing: it is not made, and
    // its skin rides its bone, rigid with the piece.
    {
        const Broken out = SliceRagdoll(0.25f * kHeight, true, false, 0.0f, false);
        const Model& model = out.document.models[0];
        CHECK(out.made.parts.size() == 2);
        CHECK(out.made.joints.empty());
        CHECK(out.made.severed == 0);
        for (u32 p = 0; p < 2; ++p) {
            const PhysicsBody* part = model.physics.body(out.made.bodies[p]);
            REQUIRE(part != nullptr);
            CHECK(part->node == out.result.pieces[p].node);
        }
        for (const fr::FracturePiece& piece : out.result.pieces)
            for (const u32 bone : piece.bones)
                CHECK(model.physics.firstBodyOn(bone) == nullptr);
    }
}

TEST_CASE("G-S3 a staggered release lets a ragdoll's parts go with their piece", "[fracture][g-s3]") {
    Broken out;
    out.document = RagdolledWall();
    fr::FractureSpec spec = SliceSpec({AcrossWall(0.25f * kHeight)});
    spec.cutSkeleton = true;
    out.result = fr::BreakModel(out.document, 0, spec);
    REQUIRE(out.result.ok());
    out.physics.name = "Wall";
    out.physics.radius = kWidth;
    out.physics.push = edit::FracturePush::None;
    out.physics.release = edit::FractureRelease::TopDown;
    out.physics.over = 1.0f;
    out.physics.cutRagdoll = true;
    out.physics.statics.assign(2, 0);
    out.made = edit::BuildFracturePhysics(out.document, 0, spec, out.result, out.physics);
    REQUIRE(out.made.parts.size() == 3);
    REQUIRE(out.made.releases.size() == 2);
    // Every part is keyed, at its own piece's time.
    for (u32 k = 0; k < out.made.parts.size(); ++k) {
        bool keyed = false;
        const std::vector<edit::KeyedSpan> spans =
            edit::KeyedSpans(out.document, 0, out.made.clip, BodyRow(out.made.parts[k]), &keyed);
        INFO("part " << k << " of piece " << out.made.partPieces[k]);
        REQUIRE(keyed);
        REQUIRE_FALSE(spans.empty());
        CHECK(spans.front().startMs ==
              edit::kFractureFirstMs +
                  static_cast<u32>(std::lround(out.made.releases[out.made.partPieces[k]] * 1000.0f)));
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

TEST_CASE("G-R4 with no push a stacked wall stands, and loosened it collapses", "[fracture][g-r4]") {
    // Every piece dynamic, none pushed, let go from the bottom up: how far the
    // wall has come down by its clip's end.
    const auto fallen = [](f32 loosen, f32& top) {
        Broken out;
        out.document = Wall();
        fr::FractureSpec spec;
        spec.targets.push_back({0, 40});
        spec.seed = 3;
        out.result = fr::BreakModel(out.document, 0, spec);
        REQUIRE(out.result.ok());
        out.physics.name = "Wall";
        out.physics.centre = Vector3f(0.0f, 0.0f, 0.3f * kHeight);
        out.physics.radius = 1.5f * kWidth;
        out.physics.push = edit::FracturePush::None;
        out.physics.release = edit::FractureRelease::BottomUp;
        out.physics.over = 1.0f;
        out.physics.loosen = loosen;
        out.physics.statics.assign(out.result.pieces.size(), 0);
        out.made = edit::BuildFracturePhysics(out.document, 0, spec, out.result, out.physics);
        const BakeRun run = Record(out.document, out.made.clip);
        REQUIRE(run.steps > 0);
        const std::vector<Vector3f> rest = Centroids(out, run, run.first);
        const std::vector<Vector3f> end = Centroids(out, run, run.first + run.steps);
        u32 moved = 0;
        top = 0.0f;
        for (std::size_t p = 0; p < rest.size(); ++p) {
            const f32 size = std::cbrt(std::max(out.result.pieces[p].volume, 1.0f));
            moved += (end[p] - rest[p]).length() > 0.2f * size ? 1 : 0;
            top = std::max(top, end[p].z);
        }
        std::printf("[G-R4] loosen %.0f %%: %u of %zu pieces fell, the highest at %.0f of %.0f\n",
                    static_cast<double>(loosen * 100.0f), moved, rest.size(), static_cast<double>(top),
                    static_cast<double>(kHeight));
        return moved;
    };
    // Pieces that fit one another exactly lock together: nothing falls.
    f32 top = 0.0f;
    CHECK(fallen(0.0f, top) == 0);
    CHECK(top > 0.9f * kHeight);
    // A fifth smaller, their hulls no longer lock, and the wall slumps to a heap.
    CHECK(fallen(0.2f, top) >= 30);
    CHECK(top < 0.6f * kHeight);
}

TEST_CASE("G-R4 a push of none makes no field, and reads back", "[fracture][g-r4]") {
    const Broken broken = Break(16, true, true, Start{edit::FracturePush::None});
    const Model& model = broken.document.models[0];
    CHECK(broken.made.field == kInvalidNode);
    for (const Node& node : model.nodes.nodes)
        CHECK_FALSE(std::holds_alternative<ForceFieldPayload>(node.payload));
    const u32 rig = RigIndex(broken.document, broken.made.rig);
    REQUIRE(rig != kInvalidIndex);
    const FractureRecipe& recipe = *model.physics.rigs[rig].fracture;
    CHECK(recipe.push == 2);
    CHECK(recipe.field == kInvalidNode);
    // Its clip is found by the rig's drop, and the centre kept in the recipe.
    CHECK(edit::FractureStartClip(broken.document, 0, rig) == broken.made.clip);
    const edit::FractureSettings settings = edit::SettingsOfFracture(broken.document, 0, rig);
    CHECK(settings.push == edit::FracturePush::None);
    CHECK(settings.release == edit::FractureRelease::AllAtOnce);
    CHECK(settings.clip == broken.made.clip);
    CHECK(settings.blastSet);
    CHECK((settings.blastCentre - broken.physics.centre).length() < 1e-3f);
    CHECK(std::abs(settings.blastRadius - broken.physics.radius) < 1e-3f);
    Document back = broken.document;
    REQUIRE(edit::Unfracture(back, 0, rig));
    CHECK(back.models[0].nodes.size() == Wall().models[0].nodes.size());
    CHECK(back.models[0].physics.bodies.empty());
}

TEST_CASE("G-R4 a staggered release keys each piece at its time", "[fracture][g-r4]") {
    const Broken broken = Break(30, true, true, Start{edit::FracturePush::None, edit::FractureRelease::BottomUp, 1.0f});
    const Model& model = broken.document.models[0];
    const PhysicsRig* rig = model.physics.rig(broken.made.rig);
    REQUIRE(rig != nullptr);
    // No drop of the rig: each dynamic piece's own switch instead.
    bool keyed = false;
    edit::SwitchRow row;
    row.kind = edit::SwitchRow::Kind::Rig;
    row.record = rig->id;
    edit::KeyedSpans(broken.document, 0, broken.made.clip, row, &keyed);
    CHECK_FALSE(keyed);
    REQUIRE(broken.made.releases.size() == broken.result.pieces.size());
    REQUIRE(broken.made.bodies.size() == broken.result.pieces.size());
    f32 first = 1e30f;
    f32 last = -1e30f;
    u32 dynamic = 0;
    for (u32 p = 0; p < broken.result.pieces.size(); ++p) {
        bool own = false;
        const std::vector<edit::KeyedSpan> spans =
            edit::KeyedSpans(broken.document, 0, broken.made.clip, BodyRow(broken.made.bodies[p]), &own);
        if (broken.physics.statics[p] != 0) {
            CHECK_FALSE(own);
            continue;
        }
        ++dynamic;
        REQUIRE(own);
        REQUIRE_FALSE(spans.empty());
        CHECK(spans.front().startMs ==
              edit::kFractureFirstMs + static_cast<u32>(std::lround(broken.made.releases[p] * 1000.0f)));
        first = std::min(first, broken.made.releases[p]);
        last = std::max(last, broken.made.releases[p]);
    }
    REQUIRE(dynamic > 1);
    // From the first at the start to the last after the whole time.
    CHECK(first == 0.0f);
    CHECK(std::abs(last - 1.0f) < 1e-4f);
    // A lower piece never lets go after a higher one.
    const std::vector<f32> again = edit::ReleaseTimes(broken.document, 0, broken.result, broken.physics);
    CHECK(again == broken.made.releases);

    // Until its time a piece rides its bone: it has not moved.
    const BakeRun run = Record(broken.document, broken.made.clip);
    REQUIRE(run.steps > 0);
    const std::vector<Vector3f> rest = Centroids(broken, run, run.first);
    for (u32 p = 0; p < broken.result.pieces.size(); ++p) {
        if (broken.physics.statics[p] != 0 || broken.made.releases[p] < 0.2f)
            continue;
        const u32 before = run.first + static_cast<u32>((broken.made.releases[p] - 0.05f) / run.dt);
        const std::vector<Vector3f> held = Centroids(broken, run, std::min(before, run.first + run.steps));
        CHECK((held[p] - rest[p]).length() < 1e-3f);
    }

    // The recipe keeps the release, and Remove takes the pieces' keys with them.
    const u32 index = RigIndex(broken.document, broken.made.rig);
    CHECK(edit::FractureStartClip(broken.document, 0, index) == broken.made.clip);
    const edit::FractureSettings settings = edit::SettingsOfFracture(broken.document, 0, index);
    CHECK(settings.release == edit::FractureRelease::BottomUp);
    CHECK(std::abs(settings.over - 1.0f) < 1e-4f);
    CHECK(settings.clip == broken.made.clip);
    Document back = broken.document;
    REQUIRE(edit::Unfracture(back, 0, index));
    CHECK(back.models[0].physics.bodies.empty());
    CHECK(PointsOf(back.models[0].meshes[0]) == PointsOf(Wall().models[0].meshes[0]));
}

TEST_CASE("A slow motion stretches the keys in the clip, and the pieces fly as slowly", "[fracture]") {
    // The pulse twice its length in the clip, and each release at twice its time.
    const Broken slow = Break(30, true, true, Start{edit::FracturePush::Blast, edit::FractureRelease::BottomUp, 0.5f, 0.5f});
    bool keyed = false;
    const std::vector<edit::FieldSpan> pulse =
        edit::KeyedFieldSpans(slow.document, 0, slow.made.clip, slow.made.field, &keyed);
    REQUIRE(keyed);
    REQUIRE(pulse.size() == 1);
    f32 last = 0.0f;
    for (u32 p = 0; p < slow.result.pieces.size(); ++p) {
        if (slow.physics.statics[p] != 0)
            continue;
        last = std::max(last, slow.made.releases[p]);
        bool own = false;
        const std::vector<edit::KeyedSpan> spans =
            edit::KeyedSpans(slow.document, 0, slow.made.clip, BodyRow(slow.made.bodies[p]), &own);
        REQUIRE_FALSE(spans.empty());
        CHECK(spans.front().startMs ==
              edit::kFractureFirstMs + static_cast<u32>(std::lround(slow.made.releases[p] * 2.0f * 1000.0f)));
    }
    CHECK(pulse.front().endMs == edit::kFractureFirstMs + static_cast<u32>(std::lround(last * 2.0f * 1000.0f)) +
                                     static_cast<u32>(std::lround(slow.physics.length * 2.0f * 1000.0f)));
    const edit::FractureSettings settings =
        edit::SettingsOfFracture(slow.document, 0, RigIndex(slow.document, slow.made.rig));
    CHECK(settings.timeScale == 0.5f);

    // All at once, the blast: at half speed the pieces have flown in 0.4 s of
    // the clip what they fly in 0.2 s at full speed, and less in 0.2 s.
    const Broken real = Break(30, true);
    const Broken half = Break(30, true, true, Start{edit::FracturePush::Blast, edit::FractureRelease::AllAtOnce, 1.0f, 0.5f});
    const auto flown = [](const Broken& broken, f32 seconds) {
        const BakeRun run = Record(broken.document, broken.made.clip);
        REQUIRE(run.steps > 0);
        const std::vector<Vector3f> from = Centroids(broken, run, run.first);
        const std::vector<Vector3f> to = Centroids(broken, run, run.stepAt(seconds));
        f32 sum = 0.0f;
        u32 count = 0;
        for (u32 p = 0; p < broken.result.pieces.size(); ++p)
            if (broken.physics.statics[p] == 0) {
                sum += (to[p] - from[p]).length();
                ++count;
            }
        REQUIRE(count > 0);
        return sum / static_cast<f32>(count);
    };
    const f32 realAt = flown(real, 0.2f);
    REQUIRE(realAt > 1.0f);
    CHECK(flown(half, 0.2f) < 0.7f * realAt);
    CHECK(std::abs(flown(half, 0.4f) - realAt) < 0.35f * realAt);
}

TEST_CASE("G-R4 implode pulls the pieces toward the centre", "[fracture][g-r4]") {
    const Broken pulled = Break(30, true, true, Start{edit::FracturePush::Implode});
    REQUIRE(pulled.made.field != kInvalidNode);
    const BakeRun run = Record(pulled.document, pulled.made.clip);
    REQUIRE(run.steps > 0);
    const u32 at = run.first + std::min(run.steps, static_cast<u32>(std::lround(0.2f / run.dt)));
    const std::vector<Vector3f> rest = Centroids(pulled, run, run.first);
    const std::vector<Vector3f> later = Centroids(pulled, run, at);
    u32 nearer = 0;
    u32 dynamic = 0;
    for (std::size_t p = 0; p < rest.size(); ++p) {
        if (pulled.physics.statics[p] != 0)
            continue;
        ++dynamic;
        nearer += (later[p] - pulled.physics.centre).length() < (rest[p] - pulled.physics.centre).length() ? 1 : 0;
    }
    REQUIRE(dynamic > 0);
    // The wall's own pieces stand in one another's way: most, not every one.
    CHECK(nearer * 4 >= dynamic * 3);
    // The pull reads back as its strength, and as an implode.
    const edit::FractureSettings settings =
        edit::SettingsOfFracture(pulled.document, 0, RigIndex(pulled.document, pulled.made.rig));
    CHECK(settings.push == edit::FracturePush::Implode);
    CHECK(std::abs(settings.strength - 10.0f) < 1e-3f);
}

TEST_CASE("G-R4 a staggered release goes to each game as its keys say", "[fracture][g-r4]") {
    const Broken broken = Break(16, true, true, Start{edit::FracturePush::Blast, edit::FractureRelease::Outward, 0.5f});
    const Document& document = broken.document;
    flakes::StagePhysics stage;
    const StageHooks stageHooks = stage.Hooks();
    // Warcraft III: the export's bake is the Bake button's.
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
    }
    // StarCraft II: each dynamic piece is off before its time and on after it.
    flakes::io::M3ExportOptions options;
    options.stageHooks = &stageHooks;
    options.keepStagedDocument = true;
    const flakes::io::M3ExportResult result = flakes::io::ConvertWemToM3(document, options);
    REQUIRE(result.ok());
    REQUIRE(result.staged.has_value());
    const Document& staged = *result.staged;
    u32 death = kInvalidIndex;
    for (u32 c = 0; c < staged.clips.size(); ++c)
        if (staged.clips[c].name == "Death")
            death = c;
    REQUIRE(death != kInvalidIndex);
    u32 checked = 0;
    for (u32 p = 0; p < broken.result.pieces.size(); ++p) {
        if (broken.physics.statics[p] != 0)
            continue;
        const u32 channel = FindPhysicsChannel(staged.models[0], broken.made.bodies[p], Channel::PhysicsDynamic);
        const SubTrack* track = channel != kInvalidIndex ? FindSubTrack(staged.clips[death], channel) : nullptr;
        REQUIRE(track != nullptr);
        const f32 time = broken.made.releases[p];
        CHECK(StepAt(*track, time + 0.02f) >= 0.5f);
        if (time > 0.05f)
            CHECK(StepAt(*track, time - 0.02f) < 0.5f);
        ++checked;
    }
    CHECK(checked > 0);
}

TEST_CASE("G-R5 the filling's own material is made with the fracture and goes with it", "[fracture][g-r5]") {
    Document document = Wall();
    edit::FractureSettings settings;
    settings.name = "Wall";
    settings.targets = {{0, 12}};
    settings.filling = 1;
    const u32 slot = edit::MakeFillingMaterial(document, 0, settings);
    REQUIRE(slot == 1);
    CHECK(document.models[0].materialSlots[slot] == "Wall Filling");
    // A second one is numbered, not refused.
    Document twice = document;
    const u32 second = edit::MakeFillingMaterial(twice, 0, settings);
    REQUIRE(second == 2);
    CHECK(twice.models[0].materialSlots[second] == "Wall Filling 2");

    fr::FractureSpec spec;
    spec.targets.push_back({0, 12});
    spec.inside = slot;
    spec.fillingUvs = fr::FillingUvs::Square;
    const fr::FractureResult result = fr::BreakModel(document, 0, spec);
    REQUIRE(result.ok());
    // The wall has no UV set, so there is nothing to pack: the library's G-R5
    // covers the layout.
    REQUIRE(result.made[1] != kInvalidIndex);
    edit::FracturePhysics physics;
    physics.name = "Wall";
    physics.radius = 600.0f;
    physics.fillingMade = true;
    const edit::FracturePhysicsMade made = edit::BuildFracturePhysics(document, 0, spec, result, physics);
    const u32 rig = RigIndex(document, made.rig);
    REQUIRE(rig != kInvalidIndex);
    const FractureRecipe& recipe = *document.models[0].physics.rigs[rig].fracture;
    CHECK(recipe.fillingMade);
    CHECK(recipe.inside == slot);
    CHECK(recipe.fillingUvs == 1);
    const edit::FractureSettings read = edit::SettingsOfFracture(document, 0, rig);
    CHECK(read.inside == slot);
    CHECK(read.insideMade);
    CHECK(read.filling == 0);
    CHECK(read.fillingUvs == 1);

    // An Update's base keeps it; Remove takes it out with its inside meshes.
    Document kept = document;
    REQUIRE(edit::Unfracture(kept, 0, rig, true));
    CHECK(kept.models[0].materialSlots.size() == 2);
    Document removed = document;
    REQUIRE(edit::Unfracture(removed, 0, rig));
    CHECK(removed.models[0].materialSlots == std::vector<std::string>{"Stone"});
    // Worn by something else, it stays.
    Document worn = document;
    worn.models[0].meshes[0].sections[0].materialSlot = slot;
    Mesh other = worn.models[0].meshes[0];
    other.name = "Other";
    worn.models[0].meshes.push_back(std::move(other));
    REQUIRE(edit::Unfracture(worn, 0, rig));
    CHECK(worn.models[0].materialSlots.size() == 2);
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

TEST_CASE("S8.5 a whole mesh behind its pieces is no draw of an .m3", "[fracture][sc2]") {
    // Before the start: Pieces. The whole mesh is kept for Remove, drawn in
    // no profile, and an `.m3` must not draw it over the pieces.
    const Broken broken = Break(12, true);
    REQUIRE_FALSE(broken.result.sources.empty());
    flakes::StagePhysics stage;
    const StageHooks stageHooks = stage.Hooks();
    const auto batches = [&](const Document& document) {
        flakes::io::M3ExportOptions options;
        options.stageHooks = &stageHooks;
        const flakes::io::M3ExportResult exported = flakes::io::ConvertWemToM3(document, options);
        REQUIRE(exported.ok());
        std::size_t count = 0;
        for (const auto& division : exported.model->divisions)
            count += division.batches.size();
        return count;
    };
    Document drawn = broken.document;
    Mesh& whole = drawn.models[0].meshes[broken.result.sources[0]];
    for (MeshSection& section : whole.sections)
        section.profiles = kAllProfiles;
    CHECK(batches(drawn) == batches(broken.document) + whole.sections.size());
}

TEST_CASE("S8.5 under StarCraft II all at once keys each piece itself", "[fracture][sc2]") {
    // The game switches each body by its own track: the view of its own file
    // reads no rig's drop.
    Document document = Wall();
    document.defaultProfile = ProfileId::Sc2;
    document.profiles = {ProfileId::Sc2};
    fr::FractureSpec spec;
    spec.targets.push_back({0, 12});
    spec.seed = 3;
    const fr::FractureResult result = fr::BreakModel(document, 0, spec);
    REQUIRE(result.ok());
    edit::FracturePhysics physics;
    physics.name = "Wall";
    physics.centre = Vector3f(0.0f, -kDepth, 0.3f * kHeight);
    physics.radius = 1.5f * kWidth;
    physics.strength = 10.0f;
    const edit::FracturePhysicsMade made = edit::BuildFracturePhysics(document, 0, spec, result, physics);
    const PhysicsRig* rig = document.models[0].physics.rig(made.rig);
    REQUIRE(rig != nullptr);
    bool dropped = false;
    edit::SwitchRow row;
    row.kind = edit::SwitchRow::Kind::Rig;
    row.record = rig->id;
    edit::KeyedSpans(document, 0, made.clip, row, &dropped);
    CHECK_FALSE(dropped);
    REQUIRE(made.bodies.size() == result.pieces.size());
    for (const u32 body : made.bodies) {
        bool own = false;
        const std::vector<edit::KeyedSpan> spans = edit::KeyedSpans(document, 0, made.clip, BodyRow(body), &own);
        REQUIRE(own);
        REQUIRE_FALSE(spans.empty());
        CHECK(spans.front().startMs == edit::kFractureFirstMs);
    }
    // And the file keeps the game editor's rules (S8's gate). Not shared-id:
    // its byte scan reads a small id (this wall's channels count from 1) in a
    // bone's visibility rest and parent index, where a shipped id never lands.
    flakes::StagePhysics stage;
    const StageHooks stageHooks = stage.Hooks();
    flakes::io::M3ExportOptions options;
    options.stageHooks = &stageHooks;
    const flakes::io::M3ExportResult exported = flakes::io::ConvertWemToM3(document, options);
    REQUIRE(exported.ok());
    CHECK(exported.model->rigidBodies.size() == made.bodies.size());
    for (const ::whiteout::m3::EditorRuleFailure& failure :
         ::whiteout::m3::CheckEditorRules(*exported.model, ::whiteout::m3::Engine::StarCraft2)) {
        CAPTURE(failure.rule, failure.message);
        CHECK(failure.rule == "shared-id");
    }
}

TEST_CASE("Under StarCraft II a fracture in another clip goes in it, and the game line says so", "[fracture][sc2]") {
    Document document = Wall();
    document.defaultProfile = ProfileId::Sc2;
    document.profiles = {ProfileId::Sc2};
    Clip attack;
    attack.name = "Attack";
    attack.model = 0;
    attack.duration = 2.0f;
    attack.containers.emplace_back();
    document.clips.push_back(std::move(attack));
    const u32 clip = static_cast<u32>(document.clips.size() - 1);
    fr::FractureSpec spec;
    spec.targets.push_back({0, 12});
    spec.seed = 3;
    const fr::FractureResult result = fr::BreakModel(document, 0, spec);
    REQUIRE(result.ok());
    edit::FracturePhysics physics;
    physics.name = "Wall";
    physics.centre = Vector3f(0.0f, -kDepth, 0.3f * kHeight);
    physics.radius = 1.5f * kWidth;
    physics.strength = 10.0f;
    physics.clip = clip;
    physics.at = 0.5f;
    physics.timeScale = 0.5f; // The game's own pace: no stretch.
    const edit::FracturePhysicsMade made = edit::BuildFracturePhysics(document, 0, spec, result, physics);
    REQUIRE(made.clip == clip);
    REQUIRE_FALSE(made.bodies.empty());
    for (const u32 body : made.bodies) {
        bool own = false;
        const std::vector<edit::KeyedSpan> spans = edit::KeyedSpans(document, 0, clip, BodyRow(body), &own);
        REQUIRE(own);
        REQUIRE_FALSE(spans.empty());
        CHECK(spans.front().startMs == 500);
    }
    const edit::GameLine line = edit::GameLineOf(document, 0, ProfileId::Sc2);
    CHECK(line.letGoInOther == made.bodies.size());
    CHECK(line.letGoInDeath == 0);
    CHECK(line.neverOn == 0);
}

TEST_CASE("S8.5 under StarCraft II the swap hangs under the gate the meshes had", "[fracture][sc2]") {
    // An `.m3` gates its batches on bones, and a bone's visibility hides the
    // ones below it: the pair goes under the wall's own gate, and Remove puts
    // that gate back.
    Document document = Wall();
    document.defaultProfile = ProfileId::Sc2;
    document.profiles = {ProfileId::Sc2};
    Node vis;
    vis.name = "Vis_Wall";
    vis.kind = NodeKind::Helper;
    vis.resetPayloadForKind();
    const u32 gate = document.models[0].nodes.add(vis);
    document.models[0].meshes[0].sections[0].native.set(kSectionVisibilityNode, static_cast<i64>(gate));
    fr::FractureSpec spec;
    spec.targets.push_back({0, 8});
    spec.seed = 3;
    spec.keepWhole = true;
    const fr::FractureResult result = fr::BreakModel(document, 0, spec);
    REQUIRE(result.ok());
    edit::FracturePhysics physics;
    physics.name = "Wall";
    physics.centre = Vector3f(0.0f, -kDepth, 0.3f * kHeight);
    physics.radius = 1.5f * kWidth;
    physics.strength = 10.0f;
    physics.before = edit::FractureBefore::Whole;
    physics.wholeBefore = true;
    const edit::FracturePhysicsMade made = edit::BuildFracturePhysics(document, 0, spec, result, physics);
    const Model& model = document.models[0];
    REQUIRE(made.wholeGate < model.nodes.size());
    REQUIRE(made.piecesGate < model.nodes.size());
    CHECK(model.nodes.nodes[made.wholeGate].parent == gate);
    CHECK(model.nodes.nodes[made.piecesGate].parent == gate);
    for (const MeshSection& section : model.meshes[result.sources[0]].sections)
        CHECK(section.native.value(kSectionVisibilityNode, -1) == static_cast<i64>(made.wholeGate));
    for (const MeshSection& section : model.meshes[result.made[0]].sections)
        CHECK(section.native.value(kSectionVisibilityNode, -1) == static_cast<i64>(made.piecesGate));

    Document back = document;
    REQUIRE(edit::Unfracture(back, 0, RigIndex(back, made.rig)));
    REQUIRE_FALSE(back.models[0].meshes.empty());
    CHECK(back.models[0].meshes[0].sections[0].native.value(kSectionVisibilityNode, -1) == static_cast<i64>(gate));
}
