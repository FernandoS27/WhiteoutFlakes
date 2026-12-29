// ============================================================================
// `.m3` non-bone animated channels: bone visibility, geoset gating, lights.
//
// Visibility is the interesting one. It is not a per-bone boolean the consumer
// ANDs together later — the engine propagates it down the parent chain while
// sampling, and skips sampling a bone entirely once an ancestor is hidden
// (M3Anim_EvaluateBoneVisibility tests the parent's visible bit first). It is
// also sampled in *override* mode rather than blended, because a bone is not
// forty percent visible.
// ============================================================================

#include "io/m3/m3_model_adapter.h"
#include "m3_anim_builders.h"
#include "renderer/profiles/sc2_heroes/sc2_local_lights.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <vector>

using namespace whiteout;
using namespace whiteout::flakes;
using namespace whiteout::flakes::io;
using Catch::Approx;

namespace {

renderer::model::FrameState EvalAt(M3ModelAdapter& a, std::vector<ClipRef> clips) {
    PoseRequest req;
    req.clips = clips;
    return a.Evaluate(req);
}

ClipRef Clip(i32 seq, i32 elapsed, f32 weight = 1.0f) {
    ClipRef c;
    c.sequence = seq;
    c.timeMs = elapsed;
    c.elapsedMs = elapsed;
    c.weight = weight;
    c.loop = false;
    return c;
}

// A bone whose visibility is driven by `animId`, keyed on then off.
//
// @p slot picks which of the two four-byte key arrays holds them. Both are
// legal and shipped content uses only `SDFG` — measured over the whole corpus,
// 30617 keyed visibilities resolve there and none to `SDU3` — so a fixture
// built through `SDU3` alone exercises a path no model takes.
m3::Model VisibilityFixture(u32 animId, bool childOwnVisibility,
                            m3fix::SdSlot slot = m3fix::SdSlot::U32) {
    m3fix::ModelBuilder mb;
    m3::Bone root;
    root.name = "root";
    root.parentIndex = 0xFFFF;
    root.flags = m3::BoneFlag::Animated;
    root.position = m3fix::ConstRef(Vector3f{0, 0, 0});
    root.rotation = m3fix::ConstRef(Quaternion{0, 0, 0, 1});
    root.scale = m3fix::ConstRef(Vector3f{1, 1, 1});
    root.visibility = m3fix::Ref<u32>(animId, 1u, /*interpType*/ 0);

    m3::Bone child;
    child.name = "child";
    child.parentIndex = 0;
    child.flags = m3::BoneFlag::Animated;
    child.position = m3fix::ConstRef(Vector3f{0, 0, 0});
    child.rotation = m3fix::ConstRef(Quaternion{0, 0, 0, 1});
    child.scale = m3fix::ConstRef(Vector3f{1, 1, 1});
    // The child either claims it is visible, or has no track at all. Neither
    // may rescue it from a hidden parent.
    child.visibility = childOwnVisibility ? m3fix::ConstRef<u32>(1u) : m3fix::ConstRef<u32>(1u);

    m3fix::StcBuilder s("s", 1, false);
    if (slot == m3fix::SdSlot::Flag)
        s.Flags(animId, {0, 500}, {1u, 0u});
    else
        s.U32(animId, m3fix::Block<u32>({0, 500}, {1u, 0u}));

    m3::Model model;
    model.bones.push_back(std::move(root));
    model.bones.push_back(std::move(child));
    model.subTrackCollections.push_back(s.Build());

    m3::Sequence seq;
    seq.name = "Vis";
    seq.startFrame = 0;
    seq.endFrame = 1000;
    model.sequences.push_back(std::move(seq));
    m3::AnimationGroup g;
    g.subtrackIndices = {0};
    model.animationGroups.push_back(std::move(g));

    model.initialReference.assign(model.bones.size(), m3::InitialReference{});
    for (auto& r : model.initialReference)
        r.matrix = Matrix44f::identity();
    return model;
}

// One region hanging off `rootBone`, with a vertex blob big enough for it.
/// @brief One drawable region plus the batch that draws it.
/// @param batchBone the batch's visibility bone (`0xFFFF` = always drawn)
/// @param rootBone  the region's root bone, which is NOT a visibility gate
void AddRegion(m3::Model& model, u16 batchBone, u16 rootBone = 0) {
    m3::Region region;
    region.firstVertex = 0;
    region.vertexCount = 4;
    region.firstIndex = 0;
    region.indexCount = 3;
    region.firstBoneLookup = 0;
    region.boneLookupCount = 1;
    region.rootBone = rootBone;
    if (model.divisions.empty()) {
        m3::MeshDivision div;
        div.faces = {0, 1, 2};
        model.divisions.push_back(std::move(div));
        model.boneLookup = {0};
        model.vertices.flags = m3::VertexFormatFlag::UV1;
        model.vertices.data.assign(4 * 32, 0);
        model.vertices.initialize();
    }
    auto& div = model.divisions[0];
    m3::Batch batch;
    batch.regionIndex = static_cast<u16>(div.regions.size());
    batch.materialIndex = 0;
    batch.boneCount = batchBone;
    div.regions.push_back(region);
    div.batches.push_back(batch);
}

} // namespace

// ASCII only in the name, deliberately: `catch_discover_tests` round-trips it
// through the ctest filter, and a non-ASCII character does not survive the
// Windows console codepage — the case then matches nothing and reports as a
// failure that running the binary directly cannot reproduce.
TEST_CASE("Bone visibility is discrete - it holds, it does not fade", "[m3chan]") {
    m3::Model model = VisibilityFixture(300, true);
    AddRegion(model, 0);
    M3ModelAdapter a(std::move(model));

    // Keys are visible@0 and hidden@500. A blended channel would read as a
    // partial alpha in between; an override-sampled discrete one holds the
    // left key right up to the switch. The game steps onto a track's last key
    // a millisecond after its stamp.
    REQUIRE(EvalAt(a, {Clip(0, 250)}).geosetAlphas[0] == Approx(1.0f));
    REQUIRE(EvalAt(a, {Clip(0, 500)}).geosetAlphas[0] == Approx(1.0f));
    REQUIRE(EvalAt(a, {Clip(0, 501)}).geosetAlphas[0] == Approx(0.0f));
}

TEST_CASE("Visibility keyed in SDFG samples like visibility keyed in SDU3", "[m3chan]") {
    // The slot the corpus actually uses. `SDFG` and `SDU3` differ only in the
    // array the keys sit in — both are four bytes — and a sampler that accepts
    // one of them returns the init value for every real model, which reads as
    // an animation that simply has no visibility track rather than as a bug.
    m3::Model model = VisibilityFixture(300, true, m3fix::SdSlot::Flag);
    AddRegion(model, 0);
    M3ModelAdapter a(std::move(model));

    REQUIRE(EvalAt(a, {Clip(0, 250)}).geosetAlphas[0] == Approx(1.0f));
    REQUIRE(EvalAt(a, {Clip(0, 500)}).geosetAlphas[0] == Approx(1.0f));
    REQUIRE(EvalAt(a, {Clip(0, 501)}).geosetAlphas[0] == Approx(0.0f));
    REQUIRE(EvalAt(a, {Clip(0, 600)}).geosetAlphas[0] == Approx(0.0f));
}

TEST_CASE("A hidden parent hides its whole subtree", "[m3chan]") {
    m3::Model model = VisibilityFixture(300, /*childOwnVisibility*/ true);
    AddRegion(model, 1); // the region hangs off the CHILD
    M3ModelAdapter a(std::move(model));

    SECTION("visible while the parent's track says so") {
        const auto fs = EvalAt(a, {Clip(0, 0)});
        REQUIRE(fs.geosetAlphas.size() == 1);
        REQUIRE(fs.geosetAlphas[0] == Approx(1.0f));
    }
    SECTION("hidden once the parent's track goes to zero") {
        // The child insists it is visible; the parent overrules it, which is
        // what makes this hierarchical rather than per-bone.
        const auto fs = EvalAt(a, {Clip(0, 600)});
        REQUIRE(fs.geosetAlphas.size() == 1);
        REQUIRE(fs.geosetAlphas[0] == Approx(0.0f));
    }
}

TEST_CASE("A geoset is gated by its batch's bone", "[m3chan]") {
    // The batch names the animated bone; the region's root bone is a different
    // bone that stays visible. StarCraft II's submit loop keys on the former —
    // the Ultralisk's blood plane is a batch gated on `Plane01` inside a
    // region rooted at `Dummy09`, and a root-bone gate can never hide it.
    m3::Model model = VisibilityFixture(300, true);
    AddRegion(model, /*batchBone=*/0, /*rootBone=*/1);
    M3ModelAdapter a(std::move(model));

    const auto shown = EvalAt(a, {Clip(0, 0)});
    REQUIRE(shown.geosetAlphas[0] == Approx(1.0f));
    REQUIRE(shown.geosetHidden[0] == 0);
    // Retail skips the batch's submission outright, so it is hidden — out of
    // the draw list — not merely faded to zero.
    const auto hidden = EvalAt(a, {Clip(0, 600)});
    REQUIRE(hidden.geosetAlphas[0] == Approx(0.0f));
    REQUIRE(hidden.geosetHidden[0] == 1);
}

TEST_CASE("A region's root bone is not a visibility gate", "[m3chan]") {
    // Measured over the SC2 and HotS corpora: of the 1967 batches that name a
    // bone, only 422 name the region's root bone. Gating on the root would hide
    // geometry the game draws, and — the Ultralisk case — fail to hide
    // geometry the game hides.
    m3::Model model = VisibilityFixture(300, true);
    AddRegion(model, /*batchBone=*/0xFFFF, /*rootBone=*/0); // root is the animated bone
    M3ModelAdapter a(std::move(model));

    const auto fs = EvalAt(a, {Clip(0, 600)}); // bone 0 hidden here
    REQUIRE(fs.geosetAlphas[0] == Approx(1.0f));
    REQUIRE(fs.geosetHidden[0] == 0);
}

TEST_CASE("An unanimated visibility reference holds its init value", "[m3chan]") {
    m3fix::ModelBuilder mb;
    mb.StaticBone("root", -1);
    m3::Model model = mb.Build();
    model.bones[0].visibility = m3fix::ConstRef<u32>(0u); // authored hidden
    AddRegion(model, 0);
    M3ModelAdapter a(std::move(model));

    const auto fs = EvalAt(a, {});
    REQUIRE(fs.geosetAlphas.size() == 1);
    REQUIRE(fs.geosetAlphas[0] == Approx(0.0f));
    REQUIRE(fs.geosetHidden[0] == 1);
}

TEST_CASE("Lights sample their colour and intensity", "[m3chan]") {
    m3fix::ModelBuilder mb;
    mb.StaticBone("root", -1);
    m3fix::StcBuilder s("s", 1, false);
    s.Vec3(400, m3fix::Block<Vector3f>({0, 1000}, {{1, 0, 0}, {0, 0, 1}}));
    s.Float(401, m3fix::Block<f32>({0, 1000}, {0.0f, 4.0f}));
    const u32 idx = mb.AddStc(s.Build());
    mb.Sequence("Glow", 0, 1000, {idx});
    m3::Model model = mb.Build();

    m3::Light light;
    light.lightType = m3::LightType::Omni;
    light.boneIndex = 0;
    light.diffuseColor = m3fix::Ref<Vector3f>(400, {1, 1, 1});
    light.intensityMultiplier = m3fix::Ref<f32>(401, 1.0f);
    light.attenuationStart = m3fix::ConstRef<f32>(2.0f);
    light.decay = m3fix::ConstRef<f32>(9.0f);
    light.attenuationEnd = 4.0f; // nothing in the game reads it
    model.lights.push_back(std::move(light));

    M3ModelAdapter a(std::move(model));
    const auto fs = EvalAt(a, {Clip(0, 500)});
    REQUIRE(fs.lights.size() == 1);
    const auto& l = fs.lights[0];

    REQUIRE(l.kind == renderer::model::FrameState::LightKind::Omni);
    // Colour lerps to (0.5, 0, 0.5); intensity lerps to 2.0. The stored
    // diffuse is the product, which is what LightState documents as
    // shader-ready.
    REQUIRE(l.dirIntensity == Approx(2.0f));
    REQUIRE(l.diffuse.x == Approx(1.0f));
    REQUIRE(l.diffuse.y == Approx(0.0f));
    REQUIRE(l.diffuse.z == Approx(1.0f));
    REQUIRE(l.attenStart == Approx(2.0f));
    REQUIRE(l.attenEnd == Approx(9.0f));
}

TEST_CASE("A light rides its bone's world transform", "[m3chan]") {
    m3fix::ModelBuilder mb;
    mb.StaticBone("root", -1, {0, 0, 0});
    mb.StaticBone("arm", 0, {3, 4, 5});
    m3::Model model = mb.Build();

    m3::Light light;
    light.lightType = m3::LightType::Omni;
    light.boneIndex = 1;
    light.diffuseColor = m3fix::ConstRef(Vector3f{1, 1, 1});
    light.intensityMultiplier = m3fix::ConstRef<f32>(1.0f);
    light.attenuationStart = m3fix::ConstRef<f32>(0.0f);
    model.lights.push_back(std::move(light));

    M3ModelAdapter a(std::move(model));
    const auto fs = EvalAt(a, {});
    REQUIRE(fs.lights.size() == 1);
    REQUIRE(fs.lights[0].worldPos.x == Approx(3.0f));
    REQUIRE(fs.lights[0].worldPos.y == Approx(4.0f));
    REQUIRE(fs.lights[0].worldPos.z == Approx(5.0f));
}

// 0x10289E000 and 0x10289D9A0: `decay` and the start, times the longest axis.
TEST_CASE("A light's reach is its animated range on its bone's scale", "[m3chan]") {
    constexpr u32 kRange = 11;
    m3fix::ModelBuilder mb;
    mb.StaticBone("root", -1);
    m3fix::StcBuilder s("Stand_full");
    s.Float(kRange, m3fix::Block<f32>({0, 1000}, {2.0f, 4.0f}));
    mb.Sequence("Stand", 0, 1000, {mb.AddStc(s.Build())});
    m3::Model model = mb.Build();
    model.bones[0].scale = m3fix::ConstRef(Vector3f{1.0f, 3.0f, 2.0f});
    m3::Light light;
    light.lightType = m3::LightType::Omni;
    light.boneIndex = 0;
    light.diffuseColor = m3fix::ConstRef(Vector3f{1, 1, 1});
    light.intensityMultiplier = m3fix::ConstRef<f32>(1.0f);
    light.attenuationStart = m3fix::ConstRef<f32>(0.5f);
    light.decay = m3fix::Ref<f32>(kRange, 1.0f);
    model.lights.push_back(std::move(light));
    M3ModelAdapter a(std::move(model));

    const auto fs = EvalAt(a, {Clip(0, 500)});
    REQUIRE(fs.lights.size() == 1);
    CHECK(fs.lights[0].attenEnd == Approx(9.0f));
    CHECK(fs.lights[0].attenStart == Approx(1.5f));
}

TEST_CASE("A light's flags say what it reaches", "[m3chan]") {
    m3fix::ModelBuilder mb;
    mb.StaticBone("root", -1);
    m3::Model model = mb.Build();
    for (const u32 flags : {0x08u, 0x10u | 0x20u | 0x04u}) {
        m3::Light light;
        light.lightType = m3::LightType::Omni;
        light.boneIndex = 0;
        light.flags = static_cast<m3::LightFlag>(flags);
        light.diffuseColor = m3fix::ConstRef(Vector3f{0.25f, 0.5f, 0.75f});
        light.intensityMultiplier = m3fix::ConstRef<f32>(2.0f);
        light.attenuationStart = m3fix::ConstRef<f32>(0.0f);
        light.decay = m3fix::ConstRef<f32>(1.0f);
        model.lights.push_back(std::move(light));
    }
    M3ModelAdapter a(std::move(model));
    const auto fs = EvalAt(a, {});
    REQUIRE(fs.lights.size() == 2);
    const auto& plain = fs.lights[0];
    CHECK(plain.lightsOpaque);
    CHECK_FALSE(plain.lightsTransparent);
    CHECK_FALSE(plain.teamColored);
    CHECK_FALSE(plain.takesAo);
    CHECK(plain.diffuse.x == Approx(0.5f));
    const auto& team = fs.lights[1];
    CHECK_FALSE(team.lightsOpaque);
    CHECK(team.lightsTransparent);
    CHECK(team.takesAo);
    REQUIRE(team.teamColored);
    // The intensity alone, for the team's colour to multiply.
    CHECK(team.diffuse.x == Approx(2.0f));
    CHECK(team.diffuse.z == Approx(2.0f));
}

TEST_CASE("A transparent takes three omnis and seven spots that light transparents", "[m3chan]") {
    using namespace renderer::profiles::sc2_heroes;
    std::vector<Sc2LocalLight> lights;
    for (i32 i = 0; i < 24; ++i) {
        Sc2LocalLight l;
        l.coneCosFall = i % 2 ? 0.5f : -2.0f;
        l.transparent = i >= 4;
        l.start = static_cast<f32>(i);
        lights.push_back(l);
    }
    const auto taken = Sc2ForwardLights(lights);
    CHECK(std::ranges::count_if(taken, &Sc2LocalLight::Spot) == 7);
    REQUIRE(taken.size() == 10);
    CHECK(taken.front().start == 4.0f); // in order
}

TEST_CASE("A light on a hidden bone is disabled, not moved", "[m3chan]") {
    m3::Model model = VisibilityFixture(300, true);
    m3::Light light;
    light.lightType = m3::LightType::Directional;
    light.boneIndex = 0;
    light.diffuseColor = m3fix::ConstRef(Vector3f{1, 1, 1});
    light.intensityMultiplier = m3fix::ConstRef<f32>(1.0f);
    light.attenuationStart = m3fix::ConstRef<f32>(0.0f);
    model.lights.push_back(std::move(light));
    M3ModelAdapter a(std::move(model));

    REQUIRE(EvalAt(a, {Clip(0, 0)}).lights[0].enabled);
    REQUIRE_FALSE(EvalAt(a, {Clip(0, 600)}).lights[0].enabled);
}

TEST_CASE("Spot lights are carried as omni rather than dropped", "[m3chan]") {
    m3fix::ModelBuilder mb;
    mb.StaticBone("root", -1);
    m3::Model model = mb.Build();
    m3::Light light;
    light.lightType = m3::LightType::Spot;
    light.boneIndex = 0;
    light.diffuseColor = m3fix::ConstRef(Vector3f{1, 1, 1});
    light.intensityMultiplier = m3fix::ConstRef<f32>(1.0f);
    light.attenuationStart = m3fix::ConstRef<f32>(0.0f);
    model.lights.push_back(std::move(light));
    M3ModelAdapter a(std::move(model));

    const auto fs = EvalAt(a, {});
    REQUIRE(fs.lights.size() == 1);
    REQUIRE(fs.lights[0].kind == renderer::model::FrameState::LightKind::Omni);
    // No angles: a zero cone, which lights nothing off its axis.
    CHECK(fs.lights[0].coneCosFall == Approx(1.0f));
}

// 0x10289EF20: full cone angles, the hotspot held to 0.95 of the falloff, and
// the light shining down its node's -Z.
TEST_CASE("A spot light carries its cone", "[m3chan]") {
    m3fix::ModelBuilder mb;
    mb.StaticBone("root", -1);
    m3::Model model = mb.Build();
    m3::Light light;
    light.lightType = m3::LightType::Spot;
    light.boneIndex = 0;
    light.diffuseColor = m3fix::ConstRef(Vector3f{1, 1, 1});
    light.intensityMultiplier = m3fix::ConstRef<f32>(1.0f);
    light.attenuationStart = m3fix::ConstRef<f32>(0.0f);
    light.falloff = m3fix::ConstRef<f32>(1.0f);
    light.hotSpot = m3fix::ConstRef<f32>(2.0f);
    model.lights.push_back(std::move(light));
    m3::Light omni;
    omni.lightType = m3::LightType::Omni;
    omni.boneIndex = 0;
    omni.diffuseColor = m3fix::ConstRef(Vector3f{1, 1, 1});
    omni.intensityMultiplier = m3fix::ConstRef<f32>(1.0f);
    omni.attenuationStart = m3fix::ConstRef<f32>(0.0f);
    model.lights.push_back(std::move(omni));
    M3ModelAdapter a(std::move(model));

    const auto fs = EvalAt(a, {});
    REQUIRE(fs.lights.size() == 2);
    const auto& spot = fs.lights[0];
    CHECK(spot.coneCosFall == Approx(std::cos(0.5f)));
    CHECK(spot.coneCosHot == Approx(std::cos(0.475f)));
    CHECK(spot.worldDir.z == Approx(-1.0f));
    CHECK(fs.lights[1].coneCosFall < -1.0f);
    CHECK(fs.lights[1].worldDir.z == Approx(1.0f));
}

// m3_deferred_light.slang folds lighttypes.fx's three steps into one ratio:
// with the engine's bias -cosFall, scale 1/(1 - cosFall) and hotspot multiplier
// 1/((cosHot - 1) scale + 1), the chain is (cos - cosFall) / (cosHot - cosFall).
TEST_CASE("The folded spot term is the game's chain", "[m3chan]") {
    const f32 cosFall = std::cos(0.5f);
    const f32 cosHot = std::cos(0.475f);
    const f32 bias = -cosFall;
    const f32 scale = 1.0f / (1.0f - cosFall);
    const f32 hotspot = 1.0f / ((cosHot - 1.0f) * scale + 1.0f);
    const auto sat = [](f32 v) { return std::clamp(v, 0.0f, 1.0f); };
    for (const f32 c : {0.5f, cosFall, 0.879f, 0.885f, cosHot, 0.95f, 1.0f}) {
        const f32 game = sat(sat(sat(c + bias) * scale) * hotspot);
        const f32 folded = sat((c - cosFall) / (cosHot - cosFall));
        CHECK(folded == Approx(game).margin(1e-5));
    }
}

TEST_CASE("A camera rides its bone and samples its lens", "[m3chan]") {
    m3::Model model = VisibilityFixture(300, true);
    model.bones[1].position = m3fix::ConstRef(Vector3f{0, 0, 4});
    m3::Camera camera;
    camera.name = "Portrait";
    camera.boneIndex = 1;
    camera.fieldOfView = m3fix::Ref<f32>(41, 0.5f, 1);
    camera.nearClip = m3fix::ConstRef(0.5f);
    camera.farClip = m3fix::ConstRef(50.0f);
    camera.dofType = 0;
    camera.focusDistance = m3fix::ConstRef(3.0f);
    camera.farFocusRange = m3fix::ConstRef(1.0f);
    camera.nearFocusRange = m3fix::ConstRef(6.0f);
    camera.dofAmount = m3fix::ConstRef(1.0f);
    model.cameras.push_back(camera);
    // One on no bone is in neither list.
    camera.boneIndex = 99;
    model.cameras.push_back(camera);
    model.subTrackCollections[0] = [] {
        m3fix::StcBuilder s("s", 1, false);
        s.Float(41, m3fix::Block<f32>({0, 1000}, {0.5f, 0.9f}));
        return s.Build();
    }();
    AddRegion(model, 0xFFFF);
    M3ModelAdapter a(std::move(model));
    REQUIRE(a.GetCameraPresets().size() == 1);

    const std::vector<ClipRef> clips{Clip(0, 500)};
    PoseRequest req;
    req.clips = clips;
    req.world = Matrix44f::scaling(Vector3f{100, 100, 100});
    const auto fs = a.Evaluate(req);
    REQUIRE(fs.cameras.size() == 1);
    const auto& pose = fs.cameras[0];
    CHECK(pose.eye.z == Approx(400.0f));
    // Down the bone's -Z.
    CHECK(pose.forward.z == Approx(-1.0f));
    CHECK(pose.fov == Approx(0.7f));
    CHECK_FALSE(pose.fovIsVertical);
    // The lengths in the world's units.
    CHECK(pose.zNear == Approx(50.0f));
    CHECK(pose.zFar == Approx(5000.0f));
    CHECK(pose.focus.kind == CameraFocus::Kind::Usual);
    CHECK(pose.focus.distance == Approx(300.0f));
    CHECK(pose.focus.farStart == Approx(100.0f));
    CHECK(pose.focus.farEnd == Approx(600.0f));
    CHECK(pose.focus.nearStart == 0.0f);
    CHECK(pose.focus.amount == Approx(1.0f));
}

TEST_CASE("A model with no lights emits none", "[m3chan]") {
    m3fix::ModelBuilder mb;
    mb.StaticBone("root", -1);
    M3ModelAdapter a(mb.Build());
    REQUIRE(EvalAt(a, {}).lights.empty());
}

// A converted Warcraft III geoset fade is a solid-colour alpha mask whose map
// alpha rests at 1 and is keyed to 0 in every sequence that hides the geoset.
// Sampling only the rest drew every hidden slash of a hero across its Stand.
TEST_CASE("A driven layer map alpha is sampled, a still one is not", "[m3chan]") {
    constexpr u32 kFadeId = 7;
    constexpr u32 kStillId = 9; // named by no container

    m3fix::ModelBuilder mb;
    mb.StaticBone("root", -1);
    m3fix::StcBuilder s("Stand_full");
    s.Float(kFadeId, m3fix::Block<f32>({0, 1000}, {1.0f, 0.0f}));
    mb.Sequence("Stand", 0, 1000, {mb.AddStc(s.Build())});
    m3::Model model = mb.Build();

    m3::TextureLayer fade;
    fade.flags = m3::TextureLayerFlag::Color;
    fade.color.initValue = {255, 255, 255, 255};
    fade.mapAlpha = m3fix::Ref<f32>(kFadeId, 1.0f);
    m3::TextureLayer still = fade;
    still.mapAlpha = m3fix::Ref<f32>(kStillId, 0.5f);
    m3::StandardMaterial mat;
    mat.alphaLayer1 = fade;
    mat.alphaLayer2 = still;
    model.standardMaterials = {mat};

    M3ModelAdapter a(std::move(model));
    const auto fs = EvalAt(a, {Clip(0, 500)});
    REQUIRE(fs.layerMapAlphas.size() == 1);
    CHECK(fs.layerMapAlphas[0].layerId == M3UvTransformId(0, M3LayerSlot::AlphaMask));
    CHECK(fs.layerMapAlphas[0].alpha == Approx(0.5f));

    // Nothing playing: the driven layer holds its rest, sampled all the same.
    const auto rest = EvalAt(a, {});
    REQUIRE(rest.layerMapAlphas.size() == 1);
    CHECK(rest.layerMapAlphas[0].alpha == Approx(1.0f));
}

// The zealot's blade smoke rotates both flipbook layers by -pi and tiles one by
// 1.1; the game drops both (sub_1028BF350), so the two layers share one cell.
TEST_CASE("A flipbook-mapped layer never takes a UV transform", "[m3chan]") {
    m3fix::ModelBuilder mb;
    mb.StaticBone("root", -1);
    m3::Model model = mb.Build();

    m3::TextureLayer flip;
    flip.texturePath = "flip.dds";
    flip.uvMapping = m3::UVMappingMode::ParticleFlipbook;
    flip.uvAngle.initValue = {0.0f, 0.0f, -3.14159f};
    flip.uvTiling.initValue = {1.1f, 1.1f};
    m3::TextureLayer plain = flip;
    plain.uvMapping = m3::UVMappingMode::ExplicitUV0;
    m3::StandardMaterial mat;
    mat.emissiveLayer1 = flip;
    mat.emissiveLayer2 = plain;
    model.standardMaterials = {mat};

    M3ModelAdapter a(std::move(model));
    const auto fs = EvalAt(a, {});
    REQUIRE(fs.texAnimMatrices.size() == 1);
    CHECK(fs.texAnimMatrices[0].textureAnimId == M3UvTransformId(0, M3LayerSlot::Emissive2));
}

// A DIS_'s maps tile and slide as a standard material's do.
TEST_CASE("A distortion's maps carry their UV transforms", "[m3chan]") {
    m3fix::ModelBuilder mb;
    mb.StaticBone("root", -1);
    m3::Model model = mb.Build();
    model.standardMaterials.resize(1);
    m3::DisplacementMaterial haze;
    haze.normalMap.emplace();
    haze.normalMap->texturePath = "haze.dds";
    haze.normalMap->uvTiling.initValue = {0.5f, 0.5f};
    haze.strengthMap = haze.normalMap;
    haze.strengthMap->uvTiling.initValue = {1.0f, 1.0f};
    haze.strengthMap->uvTiling.nullValue = {1.0f, 1.0f};
    model.displacementMaterials = {haze};

    M3ModelAdapter a(std::move(model));
    const auto fs = EvalAt(a, {});
    REQUIRE(fs.texAnimMatrices.size() == 1);
    CHECK(fs.texAnimMatrices[0].textureAnimId == M3UvTransformId(1, M3LayerSlot::Normal));
    CHECK(fs.texAnimMatrices[0].row0[0] == Approx(0.5f));
}

// sub_1028AC3C0: a mesh layer's flipbook cell, row-major from the UV origin,
// in place of its offset/angle/tiling (which the game then never applies).
TEST_CASE("A LAYR flipbook picks its frame's cell instead of the UV transform", "[m3chan]") {
    m3fix::ModelBuilder mb;
    mb.StaticBone("root", -1);
    m3::Model model = mb.Build();

    m3::TextureLayer sheet;
    sheet.texturePath = "sheet.dds";
    sheet.flipbookRows = 2;
    sheet.flipbookColumns = 4;
    sheet.currentFrame.initValue = 6;
    sheet.uvTiling.initValue = {3.0f, 3.0f};
    m3::StandardMaterial mat;
    mat.diffuseLayer = sheet;
    model.standardMaterials = {mat};

    M3ModelAdapter a(std::move(model));
    const auto fs = EvalAt(a, {});
    REQUIRE(fs.texAnimMatrices.size() == 1);
    const auto& m = fs.texAnimMatrices[0];
    CHECK(m.textureAnimId == M3UvTransformId(0, M3LayerSlot::Diffuse));
    CHECK(m.row0[0] == Approx(0.25f));
    CHECK(m.row0[1] == 0.0f);
    CHECK(m.row0[3] == Approx(0.5f)); // column 6 % 4 = 2
    CHECK(m.row1[1] == Approx(0.5f));
    CHECK(m.row1[3] == Approx(0.5f)); // row 6 / 4 = 1
}

// rgbMultiply, rgbAdd and the LAYR colour are the per-draw half of a layer's
// constants (0x1028AD120): a layer any of them is driven on reports all three.
TEST_CASE("A driven layer colour is sampled, a still one is not", "[m3chan]") {
    constexpr u32 kMulId = 11;
    constexpr u32 kStillId = 12; // named by no container

    m3fix::ModelBuilder mb;
    mb.StaticBone("root", -1);
    m3fix::StcBuilder s("Stand_full");
    s.Float(kMulId, m3fix::Block<f32>({0, 1000}, {1.0f, 0.0f}));
    mb.Sequence("Stand", 0, 1000, {mb.AddStc(s.Build())});
    m3::Model model = mb.Build();

    m3::TextureLayer pulse;
    pulse.flags = m3::TextureLayerFlag::Color | m3::TextureLayerFlag::ColorAdd | m3::TextureLayerFlag::ColorMultiply;
    pulse.color.initValue = {0, 128, 255, 255}; // BGRA: red 255, green 128
    pulse.rgbMultiply = m3fix::Ref<f32>(kMulId, 1.0f);
    pulse.rgbAdd.initValue = 0.25f;
    m3::TextureLayer still = pulse;
    still.rgbMultiply = m3fix::Ref<f32>(kStillId, 0.5f);
    m3::StandardMaterial mat;
    mat.emissiveLayer1 = pulse;
    mat.emissiveLayer2 = still;
    model.standardMaterials = {mat};

    M3ModelAdapter a(std::move(model));
    const auto fs = EvalAt(a, {Clip(0, 500)});
    REQUIRE(fs.layerColors.size() == 1);
    const auto& c = fs.layerColors[0];
    CHECK(c.layerId == M3UvTransformId(0, M3LayerSlot::Emissive));
    CHECK(c.multiply == Approx(0.5f));
    CHECK(c.add == Approx(0.25f));
    CHECK(c.color[0] == Approx(1.0f));
    CHECK(c.color[1] == Approx(128.0f / 255.0f));
    CHECK(c.color[2] == Approx(0.0f));
}

TEST_CASE("A track the file states as stepped holds its key", "[m3chan]") {
    // StarCraft II's loader folds a zero `interpType` into the step flag, and
    // our exporter spells a Warcraft III DontInterp track exactly that way. A
    // model with no sequences of its own zeroes the row for another reason —
    // the exporter had no track to number — and must keep interpolating, so the
    // fold is taken only on a ref that says its own file's tracks drive it.
    const auto alphaAt = [](u16 interpType, u16 flags) {
        constexpr u32 kFadeId = 7;
        m3fix::ModelBuilder mb;
        mb.StaticBone("root", -1);
        m3fix::StcBuilder s("Stand_full");
        s.Float(kFadeId, m3fix::Block<f32>({0, 1000}, {1.0f, 0.0f}));
        mb.Sequence("Stand", 0, 1000, {mb.AddStc(s.Build())});
        m3::Model model = mb.Build();

        m3::TextureLayer fade;
        fade.flags = m3::TextureLayerFlag::Color;
        fade.color.initValue = {255, 255, 255, 255};
        fade.mapAlpha = m3fix::Ref<f32>(kFadeId, 1.0f, interpType, flags);
        m3::StandardMaterial mat;
        mat.alphaLayer1 = fade;
        model.standardMaterials = {mat};

        M3ModelAdapter a(std::move(model));
        const auto fs = EvalAt(a, {Clip(0, 500)});
        REQUIRE(fs.layerMapAlphas.size() == 1);
        return fs.layerMapAlphas[0].alpha;
    };
    CHECK(alphaAt(0, 0x6) == Approx(1.0f));  // stepped: still the first key
    CHECK(alphaAt(1, 0x6) == Approx(0.5f));  // a stated row interpolates
    CHECK(alphaAt(0, 0x2) == Approx(0.5f));  // the `.m3a`-driven spelling
    CHECK(alphaAt(0x10, 0x16) == Approx(1.0f)); // the step flag itself
}

// Every shipped DIS_ keys its strength, and a third of them rest at 0: drawn at
// the rest, they bent nothing.
TEST_CASE("A DIS_ strength is sampled per frame", "[m3chan]") {
    constexpr u32 kStrengthId = 11;
    m3fix::ModelBuilder mb;
    mb.StaticBone("root", -1);
    m3fix::StcBuilder s("Stand_full");
    s.Float(kStrengthId, m3fix::Block<f32>({0, 1000}, {0.0f, 8.0f}));
    mb.Sequence("Stand", 0, 1000, {mb.AddStc(s.Build())});
    m3::Model model = mb.Build();
    m3::DisplacementMaterial keyed;
    keyed.strength = m3fix::Ref<f32>(kStrengthId, 0.0f);
    m3::DisplacementMaterial still;
    still.strength = m3fix::ConstRef(2.5f);
    model.displacementMaterials = {keyed, still};

    M3ModelAdapter a(std::move(model));
    const auto fs = EvalAt(a, {Clip(0, 500)});
    REQUIRE(fs.displaceStrengths.size() == 2);
    CHECK(fs.displaceStrengths[0] == Approx(4.0f));
    CHECK(fs.displaceStrengths[1] == Approx(2.5f));
}
