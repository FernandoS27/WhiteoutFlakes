// `PHCL` -> Snowball's cloth solver, end to end.
//
// The chain is longer than the rigid-body one and fails in places that one
// cannot. `sc2_physics.cpp` maps a chunk onto a body and the body is the
// answer; here the chunk describes a *mesh*, the mesh is cooked into a record
// by a second pipeline (`snowball::CookCloth`), the record is simulated, and
// the result has to arrive back in the skinning palette as one node per
// particle. Four seams, and three of them look identical from a screenshot:
//
//   - **Which region is the cloth.** `PHCL.clothMeshCount` is a REGN *index*
//     wearing a count's name. Reading it as a count picks region 4 of a model
//     whose cloth is region 0 and quietly builds a cape out of somebody's boot.
//   - **Which vertices are pinned.** `simEnabled` bit 0 is *movable*; inverting
//     it gives a cloth pinned where it should hang and free where it should
//     hold, which settles into a plausible shape and is completely wrong.
//   - **Whether the anchors are alive.** A cloth whose bind and animated anchor
//     tables agree every frame hangs correctly and never follows the body — the
//     single most plausible-looking failure in the path, exactly as a kinematic
//     ragdoll is for `sc2_physics`.
//   - **Whether the palette rewrite lands.** The visible region is skinned to
//     particles, not bones; a rewrite that misses leaves the cape rigid while
//     every number in the simulation is right.
//
// So the cases below assert on shipped content and on motion, not on shapes:
// that the build picks the region the `PHAC` records agree on, that the pinned
// set is the authored one, that a settled cloth has moved *down* from its rest
// shape while its pinned particles have not moved at all, and that a rotated
// skeleton drags the free particles with it.

#include "io/m3/m3_model_adapter.h"
#include "renderer/profiles/sc2_heroes/sc2_cloth.h"
#include "renderer/profiles/sc2_heroes/sc2_physics.h"
#include "whiteout/flakes/pose_stage.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <whiteout/models/m3/parser.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <string>
#include <vector>

namespace fs = std::filesystem;
namespace sc2 = whiteout::flakes::renderer::profiles::sc2_heroes;

using whiteout::Matrix44f;
using whiteout::Vector3f;
using whiteout::f32;
using whiteout::flakes::io::M3ModelAdapter;
using whiteout::flakes::renderer::animation::PoseStageContext;
using whiteout::flakes::renderer::model::FrameState;
using Catch::Approx;

namespace {

fs::path CorpusRoot() {
    if (const char* v = std::getenv("WDX_TEST_SC2_CORPUS"); v && *v)
        return fs::path(v);
    return fs::path("C:/Projects/WhiteoutLib/Corpus");
}

/// Kael'thas: one cloth, 189 particles over a two-collider proxy, driven by 30
/// bones. The biggest cloth measured in the corpus and the one nearest the
/// 256-particle ceiling a `u8` vertex index imposes.
fs::path KaelPath() {
    return CorpusRoot() / "HotSM3" / "Storm_Hero_Kaelthas_Base.m3";
}

/// Leoric's cape: 169 particles, seven colliders, and — unlike Kael'thas — a
/// `PHAC` whose visible vertices are mostly single-influence, so a rewrite that
/// drops a slot shows up as geometry rather than as a soft blend.
fs::path LeoricPath() {
    return CorpusRoot() / "HotSM3" / "Storm_Hero_KingLeoric_Base.m3";
}

std::vector<whiteout::u8> ReadAll(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    return {std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
}

bool LoadModel(const fs::path& p, whiteout::m3::Model& out) {
    if (!fs::exists(p))
        return false;
    const auto bytes = ReadAll(p);
    if (bytes.empty())
        return false;
    whiteout::m3::Parser parser;
    out = parser.parse(bytes);
    return !out.bones.empty();
}

/// A model with its `_RequiredAnims.m3a` attached, which is where a hero's
/// walk lives; null when either file is missing.
std::shared_ptr<M3ModelAdapter> LoadAnimated(const std::string& model, const std::string& anims) {
    const fs::path dir = CorpusRoot() / "HotSM3";
    const auto bytes = ReadAll(dir / (model + ".m3"));
    const auto animBytes = ReadAll(dir / (anims + ".m3a"));
    if (bytes.empty() || animBytes.empty())
        return nullptr;
    auto adapter =
        M3ModelAdapter::Load(whiteout::flakes::ContentRef::FromPath(model + ".m3"), bytes);
    if (adapter)
        adapter->AttachAnimationFile(anims, animBytes);
    return adapter;
}

whiteout::i32 SequenceNamed(const M3ModelAdapter& adapter, const std::string& name,
                            whiteout::i32& durationMs) {
    const auto seqs = adapter.GetSequences();
    for (std::size_t i = 0; i < seqs.size(); ++i) {
        // Compared as C strings: a name read from the file keeps its NUL.
        if (std::strcmp(seqs[i].name.c_str(), name.c_str()) == 0) {
            durationMs = seqs[i].endMs - seqs[i].startMs;
            return static_cast<whiteout::i32>(i);
        }
    }
    return -1;
}

/// The pose an actor gets on frame 0: bind pose, no clips.
FrameState BindPose(const M3ModelAdapter& adapter) {
    whiteout::flakes::PoseRequest req;
    return const_cast<M3ModelAdapter&>(adapter).Evaluate(req);
}

PoseStageContext Ctx(const std::vector<whiteout::i32>& parents, whiteout::i32 dtMs) {
    PoseStageContext ctx;
    ctx.nodeParents = parents;
    ctx.frameDtMs = dtMs;
    return ctx;
}

Vector3f OriginOf(const Matrix44f& m) {
    return {m.data[3][0], m.data[3][1], m.data[3][2]};
}

f32 Dist(const Vector3f& a, const Vector3f& b) {
    const f32 dx = a.x - b.x, dy = a.y - b.y, dz = a.z - b.z;
    return std::sqrt(dx * dx + dy * dy + dz * dz);
}

/// How far @p p is outside a cloth collider this frame, negative inside.
/// Placed the way the solver places it, on the bone's rotation and position
/// with its scale divided out, as `M3Physics_StepCloth` hands it over; the
/// overlay's own frame keeps a scaled bone's scale. Straight capsules only,
/// which is every `PHCC`: the chunk carries one radius.
f32 ColliderClearance(const whiteout::flakes::renderer::model::ClothColliderData& c,
                      const FrameState& fs, const Vector3f& p) {
    Matrix44f frame = c.local;
    if (c.node >= 0) {
        whiteout::Quaternion q;
        Vector3f t;
        sc2::Sc2DecomposeBone(fs.boneWorldMatrices[static_cast<std::size_t>(c.node)], q, t);
        frame = c.local * sc2::Sc2ComposeBone(q, t);
    }
    const Vector3f axis{frame.data[0][0], frame.data[0][1], frame.data[0][2]};
    const Vector3f d{p.x - frame.data[3][0], p.y - frame.data[3][1], p.z - frame.data[3][2]};
    const f32 h = 0.5f * c.length;
    const f32 t = std::clamp(d.x * axis.x + d.y * axis.y + d.z * axis.z, -h, h);
    return Dist(d, {t * axis.x, t * axis.y, t * axis.z}) - c.radius0;
}

} // namespace

TEST_CASE("the cloth build agrees with the regions its PHAC records name", "[m3][cloth][corpus]") {
    whiteout::m3::Model model;
    if (!LoadModel(KaelPath(), model)) {
        SKIP("corpus model not present: " + KaelPath().string());
    }
    REQUIRE(model.clothPhysics.size() == 1);

    const sc2::Sc2ClothBuild build = sc2::Sc2BuildCloth(model);
    REQUIRE(build.pieces.size() == 1);
    const auto& piece = build.pieces[0];

    // The region the chunk names is the region the proxy names, and it is the
    // one flagged ClothSimulated. Three sources, one answer — which is the
    // check `clothMeshCount`'s name would otherwise fail.
    const auto& div = model.divisions[0];
    REQUIRE(piece.simRegion < div.regions.size());
    const auto simFlags = static_cast<whiteout::u32>(div.regions[piece.simRegion].flags);
    CHECK((simFlags & 0x4u) != 0u);
    REQUIRE(model.clothPhysics[0].proxies.size() == 1);
    CHECK(model.clothPhysics[0].proxies[0].clothIndex == piece.simRegion);

    REQUIRE(piece.influencedRegions.size() == 1);
    const auto infFlags =
        static_cast<whiteout::u32>(div.regions[piece.influencedRegions[0]].flags);
    CHECK((infFlags & 0x8u) != 0u);

    // Every simulated vertex becomes a particle: the build only drops one when
    // the mesh is degenerate, and shipped cloth is not.
    CHECK(piece.particleCount == div.regions[piece.simRegion].vertexCount);
    CHECK(piece.restPositions.size() == piece.particleCount);
    CHECK(piece.oldToNew.size() == piece.particleCount);
    CHECK(build.particleCount == piece.particleCount);

    // `simEnabled` bit 0 is *movable*, so the pinned count is the number of
    // vertices with it clear. Inverting the sense passes every other case here.
    std::size_t authoredPinned = 0;
    for (whiteout::u8 f : model.clothPhysics[0].simEnabled)
        if ((f & 1u) == 0u)
            ++authoredPinned;
    CHECK(static_cast<std::size_t>(piece.asset.firstSimulated) == authoredPinned);
    CHECK(authoredPinned > 0);
    CHECK(authoredPinned < piece.particleCount);

    // Both colliders reach the solver, each on its own bone. A wrong bone map
    // shows up as a missing collider before it shows up as cloth through the
    // body.
    REQUIRE(piece.asset.capsules.size() == model.clothPhysics[0].colliders.size());
    for (const auto& capsule : piece.asset.capsules) {
        REQUIRE(capsule.bone >= 0);
        REQUIRE(static_cast<std::size_t>(capsule.bone) < piece.asset.boneMap.size());
        CHECK(piece.asset.boneMap[static_cast<std::size_t>(capsule.bone)] >= 0);
        CHECK(capsule.radius0 > 0.005f);
    }

    // Constraints exist for both families: the mesh edges and the pairs across
    // them. A mesh that produced edges but no bends would drape as a
    // chain-mail sheet.
    CHECK(!piece.asset.phases[3].empty());
    CHECK(!piece.asset.phases[2].empty());
    CHECK(!piece.asset.triangles.empty());

    // Gravity is the world's, scaled by the chunk — not the world's alone.
    CHECK(piece.params.gravity.z == Approx(-8.8f * model.clothPhysics[0].gravity));
    // Spot checks across the tuning block's groups, enough to catch a shifted
    // transcription.
    CHECK(piece.asset.density == Approx(model.clothPhysics[0].density));
    CHECK(piece.params.stiffness3 == Approx(model.clothPhysics[0].stretchStiffness));
    CHECK(piece.params.stiffness2 == Approx(model.clothPhysics[0].bendingStiffness));
    CHECK(piece.params.drag == Approx(model.clothPhysics[0].damping));
    CHECK(piece.params.lutScale == Approx(model.clothPhysics[0].skinOffset));
}

TEST_CASE("a settled cloth hangs, and its pinned particles do not move", "[m3][cloth][corpus]") {
    whiteout::m3::Model model;
    if (!LoadModel(KaelPath(), model)) {
        SKIP("corpus model not present: " + KaelPath().string());
    }
    M3ModelAdapter adapter(model);

    const auto skeleton = adapter.GetSkeleton();
    const std::size_t boneCount = model.bones.size();
    const sc2::Sc2ClothBuild build = sc2::Sc2BuildCloth(model);
    REQUIRE(build.particleCount > 0);
    // The palette grew by exactly one node per particle, and each one's inverse
    // bind is the translation that makes the seeded frame the identity.
    REQUIRE(static_cast<std::size_t>(skeleton.nodeCount) == boneCount + build.particleCount);
    REQUIRE(skeleton.inverseBindMatrices.size() == boneCount + build.particleCount);
    REQUIRE(skeleton.nodeParents.size() == boneCount + build.particleCount);
    CHECK(skeleton.nodeParents[boneCount] == -1);

    whiteout::flakes::renderer::animation::PoseStageList stages;
    adapter.CreatePoseStages(stages);
    REQUIRE(!stages.empty());

    FrameState fs = BindPose(adapter);
    REQUIRE(fs.boneWorldMatrices.size() == boneCount + build.particleCount);

    // The seed is the rest pose: node = translate(rest), so the composed offset
    // matrix is the identity and the cape draws exactly where it was modelled.
    const auto& piece = build.pieces[0];
    for (std::size_t k = 0; k < piece.particleCount; ++k) {
        const Vector3f seeded = OriginOf(fs.boneWorldMatrices[boneCount + k]);
        CHECK(Dist(seeded, piece.restPositions[k]) < 1e-4f);
    }

    const auto ctx = Ctx(skeleton.nodeParents, 16);
    // The first Run creates the cloth and runs the 50-step warm-up, so one call
    // is already ~0.85 s of settling.
    for (auto& stage : stages)
        stage->Run(fs, ctx);

    std::size_t moved = 0;
    std::size_t pinnedMoved = 0;
    f32 lowestDrop = 0.0f;
    for (std::size_t k = 0; k < piece.particleCount; ++k) {
        const Vector3f now = OriginOf(fs.boneWorldMatrices[boneCount + k]);
        const f32 d = Dist(now, piece.restPositions[k]);
        const bool pinned = k < static_cast<std::size_t>(piece.asset.firstSimulated);
        if (pinned) {
            // A pinned particle is placed by its bones, and at bind pose those
            // put it back exactly where it was modelled. Any drift here is the
            // anchor skin disagreeing with the mesh it was built from.
            if (d > 1e-3f)
                ++pinnedMoved;
        } else {
            if (d > 1e-3f)
                ++moved;
            lowestDrop = (std::min)(lowestDrop, now.z - piece.restPositions[k].z);
        }
    }
    INFO("moved=" << moved << " pinnedMoved=" << pinnedMoved << " lowestDrop=" << lowestDrop);
    CHECK(pinnedMoved == 0);
    // Most of the free half has to have moved, and the cloth has to have fallen
    // rather than merely jittered.
    CHECK(moved * 2 > piece.particleCount - static_cast<std::size_t>(piece.asset.firstSimulated));
    CHECK(lowestDrop < -0.05f);

    // And it has to stay finite. A NaN anywhere in the solver reaches the
    // palette as a vertex at infinity, which renders as the whole model
    // vanishing rather than as a broken cape.
    for (std::size_t k = 0; k < piece.particleCount; ++k) {
        const Matrix44f& m = fs.boneWorldMatrices[boneCount + k];
        for (int r = 0; r < 4; ++r)
            for (int c = 0; c < 3; ++c)
                REQUIRE(std::isfinite(m.data[r][c]));
    }
}

TEST_CASE("the cloth follows the skeleton it is anchored to", "[m3][cloth][corpus]") {
    whiteout::m3::Model model;
    if (!LoadModel(LeoricPath(), model)) {
        SKIP("corpus model not present: " + LeoricPath().string());
    }
    M3ModelAdapter adapter(model);
    const auto skeleton = adapter.GetSkeleton();
    const std::size_t boneCount = model.bones.size();
    const sc2::Sc2ClothBuild build = sc2::Sc2BuildCloth(model);
    REQUIRE(build.pieces.size() == 1);
    const auto& piece = build.pieces[0];

    whiteout::flakes::renderer::animation::PoseStageList stages;
    adapter.CreatePoseStages(stages);
    REQUIRE(!stages.empty());

    FrameState fs = BindPose(adapter);
    const auto ctx = Ctx(skeleton.nodeParents, 16);
    for (auto& stage : stages)
        stage->Run(fs, ctx);

    std::vector<Vector3f> settled(piece.particleCount);
    for (std::size_t k = 0; k < piece.particleCount; ++k)
        settled[k] = OriginOf(fs.boneWorldMatrices[boneCount + k]);

    // Now walk the whole skeleton sideways, which is what an animation that
    // moves the character does to every anchor at once. A cloth reading a stale
    // bind table would sit exactly where it was.
    const Vector3f shift{3.0f, 0.0f, 0.0f};
    for (std::size_t b = 0; b < boneCount; ++b) {
        fs.boneWorldMatrices[b].data[3][0] += shift.x;
        fs.boneWorldMatrices[b].data[3][1] += shift.y;
        fs.boneWorldMatrices[b].data[3][2] += shift.z;
    }
    for (int frame = 0; frame < 120; ++frame)
        for (auto& stage : stages)
            stage->Run(fs, ctx);

    std::size_t followed = 0;
    for (std::size_t k = 0; k < piece.particleCount; ++k) {
        const Vector3f now = OriginOf(fs.boneWorldMatrices[boneCount + k]);
        // Two seconds is long enough for the tethers to drag every particle
        // most of the way, without asking a swinging cape to be exact.
        if (Dist(now, {settled[k].x + shift.x, settled[k].y + shift.y, settled[k].z + shift.z}) <
            1.0f) {
            ++followed;
        }
    }
    INFO("followed=" << followed << " of " << piece.particleCount);
    CHECK(followed * 4 > piece.particleCount * 3);

    // The pinned half is not "mostly": it is placed outright, every frame.
    for (std::size_t k = 0; k < static_cast<std::size_t>(piece.asset.firstSimulated); ++k) {
        const Vector3f now = OriginOf(fs.boneWorldMatrices[boneCount + k]);
        CHECK(Dist(now, {settled[k].x + shift.x, settled[k].y + shift.y, settled[k].z + shift.z}) <
              1e-3f);
    }
}

TEST_CASE("the influenced region is skinned to particles, not bones", "[m3][cloth][corpus]") {
    whiteout::m3::Model model;
    if (!LoadModel(LeoricPath(), model)) {
        SKIP("corpus model not present: " + LeoricPath().string());
    }
    M3ModelAdapter adapter(model);
    const std::size_t boneCount = model.bones.size();
    const sc2::Sc2ClothBuild build = sc2::Sc2BuildCloth(model);
    REQUIRE(build.pieces.size() == 1);
    const auto& piece = build.pieces[0];

    const auto meshes = adapter.GetMeshes();
    const auto weights = adapter.GetSkinWeights();
    REQUIRE(meshes.size() == weights.size());

    // Find the geoset the cloth drives, by the region index the build reported.
    const auto& div = model.divisions[0];
    int clothGeoset = -1;
    int proxyGeoset = -1;
    std::size_t seen = 0;
    for (std::size_t r = 0; r < div.regions.size(); ++r) {
        const auto& region = div.regions[r];
        if (region.vertexCount == 0 || region.indexCount == 0)
            continue;
        if (r == piece.influencedRegions[0])
            clothGeoset = static_cast<int>(seen);
        if (r == piece.simRegion)
            proxyGeoset = static_cast<int>(seen);
        ++seen;
    }
    REQUIRE(clothGeoset >= 0);
    REQUIRE(proxyGeoset >= 0);

    // Its palette is the particle nodes, in particle order.
    const auto& sw = weights[static_cast<std::size_t>(clothGeoset)];
    REQUIRE(sw.subsetNodeIndices.size() == piece.particleCount);
    CHECK(sw.subsetNodeIndices.front() ==
          static_cast<whiteout::i32>(boneCount + piece.firstParticle));
    CHECK(sw.subsetNodeIndices.back() ==
          static_cast<whiteout::i32>(boneCount + piece.firstParticle + piece.particleCount - 1));

    // And its vertices name slots in that palette, with the weights the `PHAC`
    // carries — not the bone indices the blob shipped with.
    const auto& mesh = meshes[static_cast<std::size_t>(clothGeoset)];
    const std::size_t stride = mesh.baked.stride;
    const std::size_t count = mesh.baked.data.size() / stride;
    REQUIRE(count == div.regions[piece.influencedRegions[0]].vertexCount);
    const auto& proxy = model.clothPhysics[piece.chunkIndex].proxies[0];
    std::size_t checked = 0;
    for (std::size_t v = 0; v < count; ++v) {
        const whiteout::u8* rec = mesh.baked.data.data() + v * stride;
        whiteout::u32 total = 0;
        for (int k = 0; k < 4; ++k) {
            const auto slot = static_cast<std::size_t>((proxy.proxyVertices[v] >> (16 * k)) &
                                                       0xFFFFu);
            const auto w = static_cast<whiteout::u8>((proxy.proxyWeights[v] >> (8 * k)) & 0xFFu);
            total += rec[12 + k];
            if (slot < piece.oldToNew.size() && piece.oldToNew[slot] >= 0) {
                CHECK(rec[16 + k] == static_cast<whiteout::u8>(piece.oldToNew[slot]));
                CHECK(rec[12 + k] == w);
                ++checked;
            } else {
                CHECK(rec[12 + k] == 0);
            }
        }
        // Whatever the rounding, a vertex has to end up somewhere.
        REQUIRE(total > 0);
    }
    // Leoric's cape averages a little over two live influences per vertex, and
    // every vertex has at least one — a rewrite that dropped a whole region
    // would leave this at zero.
    CHECK(checked >= count);

    // The proxy itself is taken out of the draw list. It is a collision shape
    // that happens to be geometry, and drawing it puts a grey sheet through the
    // cape it drives.
    const FrameState fs = BindPose(adapter);
    REQUIRE(fs.geosetHidden.size() == meshes.size());
    CHECK(fs.geosetHidden[static_cast<std::size_t>(proxyGeoset)] == 1);
    CHECK(fs.geosetHidden[static_cast<std::size_t>(clothGeoset)] == 0);
}

TEST_CASE("the example models build and settle", "[m3][cloth][corpus]") {
    // The models this feature is meant to be looked at on, asserted rather than
    // written down: each has to build, and each has to settle to a finite pose.
    // Two of them are the shapes the single-cloth cases cannot reach — Uther
    // and the Mengsk barracks carry *two* cloths each, so the second one's
    // particles start at a non-zero offset into the palette and every index
    // that is really "particle + firstParticle" gets a chance to be wrong.
    struct Example {
        const char* path;
        std::size_t cloths;
    };
    const Example examples[] = {
        {"HotSM3/Storm_Hero_Kaelthas_Base.m3", 1},   {"HotSM3/Storm_Hero_KingLeoric_Base.m3", 1},
        {"HotSM3/Storm_Hero_Artanis_Base.m3", 1},    {"HotSM3/Storm_Hero_Alexstrasza_Base.m3", 1},
        {"HotSM3/Storm_Hero_Anduin_Base.m3", 1},     {"HotSM3/Storm_Hero_Uther_Base.m3", 2},
        {"Sc2M3/Storm_Hero_Jaina_Base.m3", 1},       {"Sc2M3/Ghost_Heavens_COOP.m3", 1},
        {"Sc2M3/Barracks_Mengsk_COOP.m3", 2},
    };

    std::size_t ran = 0;
    for (const Example& ex : examples) {
        const fs::path path = CorpusRoot() / ex.path;
        whiteout::m3::Model model;
        if (!LoadModel(path, model))
            continue;
        ++ran;
        INFO(ex.path);

        M3ModelAdapter adapter(model);
        const auto skeleton = adapter.GetSkeleton();
        const std::size_t boneCount = model.bones.size();
        const sc2::Sc2ClothBuild build = sc2::Sc2BuildCloth(model);
        CHECK(build.pieces.size() == ex.cloths);
        if (build.pieces.empty())
            continue;
        CHECK(static_cast<std::size_t>(skeleton.nodeCount) == boneCount + build.particleCount);

        // The pieces tile the palette end to end, with no gap and no overlap.
        std::size_t expect = 0;
        for (const auto& piece : build.pieces) {
            CHECK(piece.firstParticle == expect);
            CHECK(piece.particleCount > 0);
            CHECK(!piece.influencedRegions.empty());
            expect += piece.particleCount;
        }
        CHECK(expect == build.particleCount);

        whiteout::flakes::renderer::animation::PoseStageList stages;
        adapter.CreatePoseStages(stages);
        REQUIRE(!stages.empty());
        FrameState fs = BindPose(adapter);
        const auto ctx = Ctx(skeleton.nodeParents, 16);
        for (int frame = 0; frame < 30; ++frame)
            for (auto& stage : stages)
                stage->Run(fs, ctx);

        std::size_t moved = 0;
        for (std::size_t k = 0; k < build.particleCount; ++k) {
            const Matrix44f& m = fs.boneWorldMatrices[boneCount + k];
            for (int r = 0; r < 4; ++r)
                for (int c = 0; c < 3; ++c)
                    REQUIRE(std::isfinite(m.data[r][c]));
            if (Dist(OriginOf(m), OriginOf(Matrix44f::identity())) > 0.0f)
                ++moved;
        }
        // Every particle sits somewhere, and something in the model hangs.
        CHECK(moved > 0);
    }
    if (ran == 0)
        SKIP("no corpus models present under " + CorpusRoot().string());
    INFO("ran " << ran << " of " << std::size(examples));
    CHECK(ran > 0);
}

TEST_CASE("PHCL's active channel gates the simulation", "[m3][cloth][corpus]") {
    // `active` is not decoration: 69 of the corpus's 216 mesh-carrying cloths
    // key it, and in StarCraft II reading zero skips the cloth's whole
    // per-vertex pass. Asserted on the flag rather than on a model that keys
    // it, because the two questions are separate: does the adapter *sample* the
    // channel (corpus), and does the stage *obey* it (here, by writing the flag
    // directly).
    whiteout::m3::Model model;
    if (!LoadModel(KaelPath(), model)) {
        SKIP("corpus model not present: " + KaelPath().string());
    }
    M3ModelAdapter adapter(model);
    const auto skeleton = adapter.GetSkeleton();
    const std::size_t boneCount = model.bones.size();
    const sc2::Sc2ClothBuild build = sc2::Sc2BuildCloth(model);
    REQUIRE(build.pieces.size() == 1);
    const auto& piece = build.pieces[0];

    // Sampled by the source, so a stage that never runs still sees the state.
    FrameState fs = BindPose(adapter);
    REQUIRE(fs.clothActive.size() == model.clothPhysics.size());
    // Kael'thas's own flag bit 1 is clear, so his cloth is on unconditionally —
    // which is what makes him a fair fixture for the *stage* half.
    CHECK(fs.clothActive[0] == 1);

    whiteout::flakes::renderer::animation::PoseStageList stages;
    adapter.CreatePoseStages(stages);
    REQUIRE(!stages.empty());
    const auto ctx = Ctx(skeleton.nodeParents, 16);
    for (auto& stage : stages)
        stage->Run(fs, ctx);

    std::vector<Vector3f> settled(piece.particleCount);
    for (std::size_t k = 0; k < piece.particleCount; ++k)
        settled[k] = OriginOf(fs.boneWorldMatrices[boneCount + k]);

    // Off: the solver stops feeding the palette and the particles' own skin
    // carries the cape instead, in its authored shape rather than the settled
    // one. The host evaluates a fresh palette every frame, so a stage that
    // wrote nothing would leave the bind seed, not the last frame.
    fs.clothActive[0] = 0;
    for (std::size_t b = 0; b < boneCount; ++b)
        fs.boneWorldMatrices[b].data[3][2] += 5.0f;
    for (int frame = 0; frame < 60; ++frame)
        for (auto& stage : stages)
            stage->Run(fs, ctx);
    for (std::size_t k = 0; k < piece.particleCount; ++k) {
        const Vector3f& rest = piece.restPositions[k];
        CHECK(Dist(OriginOf(fs.boneWorldMatrices[boneCount + k]), {rest.x, rest.y, rest.z + 5.0f}) <
              1e-3f);
    }

    // Back on: it catches up. Sixty frames is a second, which is long past the
    // point where a pinned particle is placed outright.
    fs.clothActive[0] = 1;
    for (int frame = 0; frame < 60; ++frame)
        for (auto& stage : stages)
            stage->Run(fs, ctx);
    std::size_t caught = 0;
    for (std::size_t k = 0; k < static_cast<std::size_t>(piece.asset.firstSimulated); ++k) {
        if (Dist(OriginOf(fs.boneWorldMatrices[boneCount + k]),
                 {settled[k].x, settled[k].y, settled[k].z + 5.0f}) < 1e-3f) {
            ++caught;
        }
    }
    CHECK(caught == static_cast<std::size_t>(piece.asset.firstSimulated));
}

TEST_CASE("the visible cape deforms, and stays a cape", "[m3][cloth][corpus]") {
    // The one case that runs the *whole* chain the way the GPU does: build the
    // offset matrices the shader would get (`inverseBind * node`), skin the
    // visible region's vertices through them by hand, and look at the surface.
    //
    // Everything upstream can be right and this still fail. An inverse bind
    // that is not the exact inverse of the seed collapses the cape to a point
    // at bind pose; a rotation half left in the output frame doubles it;
    // particle indices off by the region's `firstVertex` shuffle the mesh into
    // noise while every particle is in the right place. None of those change a
    // single number the other cases assert on.
    whiteout::m3::Model model;
    if (!LoadModel(LeoricPath(), model)) {
        SKIP("corpus model not present: " + LeoricPath().string());
    }
    M3ModelAdapter adapter(model);
    const auto skeleton = adapter.GetSkeleton();
    const std::size_t boneCount = model.bones.size();
    const sc2::Sc2ClothBuild build = sc2::Sc2BuildCloth(model);
    REQUIRE(build.pieces.size() == 1);

    const auto meshes = adapter.GetMeshes();
    const auto weights = adapter.GetSkinWeights();
    const auto& div = model.divisions[0];
    int clothGeoset = -1;
    std::size_t seen = 0;
    for (std::size_t r = 0; r < div.regions.size(); ++r) {
        if (div.regions[r].vertexCount == 0 || div.regions[r].indexCount == 0)
            continue;
        if (r == build.pieces[0].influencedRegions[0])
            clothGeoset = static_cast<int>(seen);
        ++seen;
    }
    REQUIRE(clothGeoset >= 0);
    const auto& mesh = meshes[static_cast<std::size_t>(clothGeoset)];
    const auto& sw = weights[static_cast<std::size_t>(clothGeoset)];
    const std::size_t stride = mesh.baked.stride;
    const std::size_t count = mesh.positions.size();

    // What the skinning shader computes, for one vertex.
    const auto Skin = [&](const FrameState& fs, std::size_t v) {
        const whiteout::u8* rec = mesh.baked.data.data() + v * stride;
        const Vector3f p = mesh.positions[v];
        Vector3f acc{0, 0, 0};
        f32 total = 0.0f;
        for (int k = 0; k < 4; ++k) {
            const f32 w = static_cast<f32>(rec[12 + k]) / 255.0f;
            if (w <= 0.0f)
                continue;
            const std::size_t slot = rec[16 + k];
            REQUIRE(slot < sw.subsetNodeIndices.size());
            const auto node = static_cast<std::size_t>(sw.subsetNodeIndices[slot]);
            REQUIRE(node < fs.boneWorldMatrices.size());
            const Matrix44f offset =
                skeleton.inverseBindMatrices[node] * fs.boneWorldMatrices[node];
            for (int c = 0; c < 3; ++c) {
                acc.data[c] += w * (p.x * offset.data[0][c] + p.y * offset.data[1][c] +
                                    p.z * offset.data[2][c] + offset.data[3][c]);
            }
            total += w;
        }
        return std::pair<Vector3f, f32>{acc, total};
    };

    FrameState fs = BindPose(adapter);
    // At the seed, the offset matrix of every particle node is the identity, so
    // the skin has to return the vertex it started from — scaled only by the
    // weight sum the exporter's u8 rounding left behind.
    for (std::size_t v = 0; v < count; ++v) {
        const auto [skinned, total] = Skin(fs, v);
        REQUIRE(total > 0.9f);
        const Vector3f expect{mesh.positions[v].x * total, mesh.positions[v].y * total,
                              mesh.positions[v].z * total};
        CHECK(Dist(skinned, expect) < 1e-3f);
    }

    whiteout::flakes::renderer::animation::PoseStageList stages;
    adapter.CreatePoseStages(stages);
    REQUIRE(!stages.empty());
    const auto ctx = Ctx(skeleton.nodeParents, 16);
    for (auto& stage : stages)
        stage->Run(fs, ctx);

    // Now the surface. Edge lengths are the test: a cape that hangs is a cape
    // whose triangles kept their size, and every way of getting the palette
    // wrong stretches or collapses them.
    f32 maxMove = 0.0f;
    f32 worstEdgeRatio = 1.0f;
    std::size_t movedVerts = 0;
    std::vector<Vector3f> now(count);
    for (std::size_t v = 0; v < count; ++v) {
        const auto [skinned, total] = Skin(fs, v);
        now[v] = {skinned.x / total, skinned.y / total, skinned.z / total};
        const f32 d = Dist(now[v], mesh.positions[v]);
        maxMove = (std::max)(maxMove, d);
        if (d > 1e-3f)
            ++movedVerts;
        for (int c = 0; c < 3; ++c)
            REQUIRE(std::isfinite(now[v].data[c]));
    }
    for (std::size_t i = 0; i + 2 < mesh.indices.size(); i += 3) {
        const std::size_t a = mesh.indices[i], b = mesh.indices[i + 1];
        const f32 rest = Dist(mesh.positions[a], mesh.positions[b]);
        if (rest < 1e-4f)
            continue;
        worstEdgeRatio = (std::max)(worstEdgeRatio, Dist(now[a], now[b]) / rest);
    }
    INFO("movedVerts=" << movedVerts << "/" << count << " maxMove=" << maxMove
                       << " worstEdgeRatio=" << worstEdgeRatio);
    // It moved, it moved by a cape's worth rather than a model's worth, and no
    // edge tore.
    CHECK(movedVerts * 2 > count);
    CHECK(maxMove > 0.05f);
    CHECK(maxMove < 5.0f);
    CHECK(worstEdgeRatio < 3.0f);
}

TEST_CASE("the cloth overlay names the nodes the solver writes", "[m3][cloth][corpus]") {
    // The overlay carries no per-frame state of its own: a particle *is* a
    // palette node, so its live position is that node's origin and all the
    // overlay holds is topology. That makes one wrong offset draw a complete,
    // plausible cloth built out of somebody else's bones — nothing about the
    // picture would say so. The check is therefore not "are the positions
    // finite" but "do the nodes the overlay names behave like particles":
    // the pinned prefix must hold still while the rest of the cloth falls.
    for (const fs::path& path : {KaelPath(), LeoricPath()}) {
        whiteout::m3::Model model;
        if (!LoadModel(path, model)) {
            WARN("corpus model not present: " + path.string());
            continue;
        }
        INFO(path.filename().string());
        M3ModelAdapter adapter(model);
        const auto overlays = adapter.GetClothOverlays();
        const sc2::Sc2ClothBuild build = sc2::Sc2BuildCloth(model);
        REQUIRE_FALSE(overlays.empty());
        REQUIRE(overlays.size() == build.pieces.size());

        const std::size_t boneCount = model.bones.size();
        const auto skeleton = adapter.GetSkeleton();
        whiteout::flakes::renderer::animation::PoseStageList stages;
        adapter.CreatePoseStages(stages);
        REQUIRE_FALSE(stages.empty());
        FrameState fs = BindPose(adapter);

        std::vector<std::vector<Vector3f>> before(overlays.size());
        for (std::size_t p = 0; p < overlays.size(); ++p) {
            for (const whiteout::i32 n : overlays[p].particleNodes) {
                REQUIRE(n >= static_cast<whiteout::i32>(boneCount));
                REQUIRE(n < static_cast<whiteout::i32>(fs.boneWorldMatrices.size()));
                before[p].push_back(OriginOf(fs.boneWorldMatrices[static_cast<std::size_t>(n)]));
            }
        }

        const auto ctx = Ctx(skeleton.nodeParents, 16);
        for (auto& stage : stages)
            stage->Run(fs, ctx);

        std::size_t colliders = 0;
        for (std::size_t p = 0; p < overlays.size(); ++p) {
            const auto& o = overlays[p];
            const auto& piece = build.pieces[p];
            INFO("piece " << p);
            REQUIRE(o.particleNodes.size() == piece.particleCount);
            CHECK(o.pinnedCount == static_cast<std::size_t>(piece.asset.firstSimulated));
            CHECK(o.activeIndex == static_cast<whiteout::i32>(piece.chunkIndex));

            // Every drawn line has to land in the point set it indexes, and a
            // cloth with no links has no picture at all.
            CHECK_FALSE(o.links.empty());
            CHECK(o.links.size() % 2 == 0);
            for (const whiteout::u16 idx : o.links)
                REQUIRE(idx < o.particleNodes.size());

            std::size_t pinnedMoved = 0, freeMoved = 0;
            for (std::size_t k = 0; k < o.particleNodes.size(); ++k) {
                const Vector3f now =
                    OriginOf(fs.boneWorldMatrices[static_cast<std::size_t>(o.particleNodes[k])]);
                const f32 d = Dist(now, before[p][k]);
                if (k < o.pinnedCount) {
                    if (d > 1e-3f)
                        ++pinnedMoved;
                } else if (d > 1e-3f) {
                    ++freeMoved;
                }
            }
            // Pinned particles are placed by their bones, and at bind pose that
            // puts them back where they were modelled. Anything else means the
            // overlay's prefix is not the solver's.
            CHECK(pinnedMoved == 0);
            CHECK(freeMoved > (o.particleNodes.size() - o.pinnedCount) / 4);

            colliders += o.colliders.size();
            for (const auto& c : o.colliders) {
                CHECK(c.node < static_cast<whiteout::i32>(boneCount));
                CHECK(c.radius0 > 0.0f);
                CHECK(c.radius1 > 0.0f);
                CHECK(c.length >= 0.0f);
                // `Sc2ComposeBone` builds a rotation, so the frame it hands the
                // overlay is one: rows of unit length. A transposed compose is
                // also orthonormal, which is why the round trip is what pins it
                // (`Sc2RoundTripBoneFrame`) and this only catches a scale.
                for (int r = 0; r < 3; ++r) {
                    const f32 len = std::sqrt(c.local.data[r][0] * c.local.data[r][0] +
                                              c.local.data[r][1] * c.local.data[r][1] +
                                              c.local.data[r][2] * c.local.data[r][2]);
                    CHECK(len == Approx(1.0f).margin(1e-3));
                }
            }
        }
        // Both fixtures drape over something — two capsules on Kael'thas, seven
        // on Leoric — and the collider is the first thing looked at when a cape
        // goes through a shoulder.
        CHECK(colliders > 0);
    }
}

TEST_CASE("Jaina's cape stays out of her legs through a walk", "[m3][cloth][corpus]") {
    // Her `PHCL.gravity` of 5 is the second heaviest cape in the corpus and her
    // thigh and knee capsules sweep up to 1.6 radii per 60 Hz frame of the walk,
    // so she is the case that puts a cape through a leg. StarCraft II's capsule
    // test lets the proxy particle pick the side the cloth is pushed to; D4's
    // default refine could end a push back inside, and did on a fifth of these
    // frames.
    const auto adapter = LoadAnimated("Storm_Hero_Jaina_Base", "Storm_Hero_Jaina_RequiredAnims");
    if (!adapter) {
        SKIP("corpus model not present: Storm_Hero_Jaina_Base");
    }
    whiteout::i32 duration = 0;
    const whiteout::i32 walk = SequenceNamed(*adapter, "Walk A", duration);
    REQUIRE(walk >= 0);
    REQUIRE(duration > 0);
    const auto overlays = adapter->GetClothOverlays();
    REQUIRE(overlays.size() == 1);
    const auto& cloth = overlays[0];
    REQUIRE(cloth.colliders.size() == 12);

    whiteout::flakes::renderer::animation::PoseStageList stages;
    adapter->CreatePoseStages(stages);
    const auto skeleton = adapter->GetSkeleton();
    const auto ctx = Ctx(skeleton.nodeParents, 16);

    int frames = 0, inside = 0;
    f32 deepest = 0.0f;
    for (int f = 0; f < 600; ++f) {
        whiteout::flakes::ClipRef clip;
        clip.sequence = walk;
        clip.elapsedMs = 16 * f;
        clip.timeMs = clip.elapsedMs % duration;
        FrameState fs = adapter->Evaluate(whiteout::flakes::PoseRequest::OneClip(clip));
        for (auto& stage : stages)
            stage->Run(fs, ctx);
        if (f < 30)
            continue; // the first half second is the cloth catching up with the walk
        ++frames;
        bool any = false;
        for (std::size_t k = cloth.pinnedCount; k < cloth.particleNodes.size(); ++k) {
            const Vector3f p =
                OriginOf(fs.boneWorldMatrices[static_cast<std::size_t>(cloth.particleNodes[k])]);
            for (const auto& c : cloth.colliders) {
                const f32 clearance = ColliderClearance(c, fs, p);
                deepest = (std::min)(deepest, clearance);
                any |= clearance < -0.01f;
            }
        }
        inside += any ? 1 : 0;
    }
    INFO(inside << " of " << frames << " frames with cloth inside a collider, deepest " << deepest);
    CHECK(inside * 100 <= frames);
}

TEST_CASE("a cloth its clip turns off still rides the body", "[m3][cloth][corpus]") {
    // Every `active` key in the corpus turns a cloth off for a ride or a hearth.
    // The solver stops feeding the cape then, and a palette nobody writes holds
    // its seeded bind pose: the cape stays on the ground while its rider sits
    // up in the saddle. The particles' own skin carries it instead, so moving
    // the whole skeleton has to move every particle node with it.
    const auto adapter =
        LoadAnimated("Storm_Hero_Tyrande_Base", "Storm_Hero_Tyrande_RequiredAnims");
    if (!adapter) {
        SKIP("corpus model not present: Storm_Hero_Tyrande_Base");
    }
    whiteout::i32 duration = 0;
    const whiteout::i32 ride = SequenceNamed(*adapter, "Walk A Ride", duration);
    REQUIRE(ride >= 0);
    const auto overlays = adapter->GetClothOverlays();
    REQUIRE(overlays.size() == 1);
    const auto& cloth = overlays[0];
    const std::size_t boneCount = adapter->SourceModel().bones.size();

    whiteout::flakes::renderer::animation::PoseStageList stages;
    adapter->CreatePoseStages(stages);
    const auto skeleton = adapter->GetSkeleton();
    const auto ctx = Ctx(skeleton.nodeParents, 16);

    whiteout::flakes::ClipRef clip;
    clip.sequence = ride;
    const FrameState posed = adapter->Evaluate(whiteout::flakes::PoseRequest::OneClip(clip));
    REQUIRE(cloth.activeIndex >= 0);
    REQUIRE(static_cast<std::size_t>(cloth.activeIndex) < posed.clothActive.size());
    REQUIRE(posed.clothActive[static_cast<std::size_t>(cloth.activeIndex)] == 0);

    FrameState fs = posed;
    for (auto& stage : stages)
        stage->Run(fs, ctx);
    std::vector<Vector3f> before;
    for (const whiteout::i32 n : cloth.particleNodes)
        before.push_back(OriginOf(fs.boneWorldMatrices[static_cast<std::size_t>(n)]));

    const Vector3f shift{3.0f, 0.0f, 0.0f};
    fs = posed;
    for (std::size_t b = 0; b < boneCount; ++b)
        fs.boneWorldMatrices[b].data[3][0] += shift.x;
    for (auto& stage : stages)
        stage->Run(fs, ctx);

    std::size_t followed = 0;
    for (std::size_t k = 0; k < cloth.particleNodes.size(); ++k) {
        const Vector3f now =
            OriginOf(fs.boneWorldMatrices[static_cast<std::size_t>(cloth.particleNodes[k])]);
        if (Dist(now, {before[k].x + shift.x, before[k].y, before[k].z}) < 1e-3f)
            ++followed;
    }
    INFO(followed << " of " << cloth.particleNodes.size() << " particle nodes followed the body");
    CHECK(followed == cloth.particleNodes.size());
}

TEST_CASE("Kael'thas's cape frames turn with the cloth and no further", "[m3][cloth][corpus]") {
    // The visible cape is skinned to each particle's whole frame, so a frame
    // that snaps round turns the surface near it. A frame's tangent points at
    // one neighbour; the lowest-numbered one could be a short edge lying nearly
    // along the normal, and at the slightest fold the projected tangent swung
    // the frame by more than 30 degrees in one 60 Hz frame on over a third of
    // this walk. SC2's authoring points it along the longest edge instead.
    const auto adapter =
        LoadAnimated("Storm_Hero_Kaelthas_Base", "Storm_Hero_Kaelthas_RequiredAnims");
    if (!adapter) {
        SKIP("corpus model not present: Storm_Hero_Kaelthas_Base");
    }
    whiteout::i32 duration = 0;
    const whiteout::i32 walk = SequenceNamed(*adapter, "Walk A", duration);
    REQUIRE(walk >= 0);
    REQUIRE(duration > 0);
    const auto overlays = adapter->GetClothOverlays();
    REQUIRE(overlays.size() == 1);
    const auto& cloth = overlays[0];

    whiteout::flakes::renderer::animation::PoseStageList stages;
    adapter->CreatePoseStages(stages);
    const auto skeleton = adapter->GetSkeleton();
    const auto ctx = Ctx(skeleton.nodeParents, 16);

    const auto normalOf = [](const Matrix44f& m) {
        const Vector3f n{m.data[2][0], m.data[2][1], m.data[2][2]};
        const f32 len = std::sqrt(n.x * n.x + n.y * n.y + n.z * n.z);
        return Vector3f{n.x / len, n.y / len, n.z / len};
    };
    std::vector<Vector3f> previous;
    int frames = 0, snapped = 0;
    for (int f = 0; f < 600; ++f) {
        whiteout::flakes::ClipRef clip;
        clip.sequence = walk;
        clip.elapsedMs = 16 * f;
        clip.timeMs = clip.elapsedMs % duration;
        FrameState fs = adapter->Evaluate(whiteout::flakes::PoseRequest::OneClip(clip));
        for (auto& stage : stages)
            stage->Run(fs, ctx);
        std::vector<Vector3f> now;
        for (std::size_t k = cloth.pinnedCount; k < cloth.particleNodes.size(); ++k)
            now.push_back(normalOf(fs.boneWorldMatrices[static_cast<std::size_t>(cloth.particleNodes[k])]));
        if (f >= 30) {
            ++frames;
            bool any = false;
            for (std::size_t k = 0; k < now.size(); ++k) {
                const f32 cosine =
                    now[k].x * previous[k].x + now[k].y * previous[k].y + now[k].z * previous[k].z;
                any |= cosine < 0.866f;
            }
            snapped += any ? 1 : 0;
        }
        previous = std::move(now);
    }
    INFO(snapped << " of " << frames << " frames turned a particle frame by more than 30 degrees");
    CHECK(snapped * 100 <= frames * 15);
}
