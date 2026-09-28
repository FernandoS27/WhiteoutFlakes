// ============================================================================
// The M2 global and bone flags the 12.1 client acts on (`WOW_M2_FLAGS.md`),
// through the real adapter.
//
// Pure: hand-built `wm2::Model`s, no device, no corpus. Each case sets up the
// same model with and without the flag, so what is pinned is the flag's effect
// rather than a value that would hold either way.
// ============================================================================

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "io/m2/m2_model_adapter.h"
#include "whiteout/flakes/pose_request.h"

#include <utility>
#include <vector>

using Catch::Approx;
using whiteout::Matrix44f;
using whiteout::Vector3f;
using whiteout::f32;
using whiteout::u32;
using whiteout::flakes::renderer::model::FrameState;
namespace wm2 = whiteout::m2;
namespace io = whiteout::flakes::io;

namespace {

wm2::Model OneSequence() {
    wm2::Model m;
    wm2::Sequence seq;
    seq.duration = 1000;
    m.sequences.push_back(seq);
    wm2::Bone root;
    root.parentBoneId = -1;
    m.bones.push_back(root);
    return m;
}

template <typename T>
void Key(wm2::AnimationTrack<T>& track, const T& value) {
    track.interpolationType = wm2::InterpolationType::Linear;
    track.timestamps = {{0u}};
    track.values = {{value}};
}

FrameState Evaluate(wm2::Model model) {
    io::M2ModelAdapter adapter(std::move(model));
    whiteout::flakes::ClipRef clip{};
    clip.sequence = 0;
    const whiteout::flakes::ClipRef clips[] = {clip};
    whiteout::flakes::PoseRequest req{};
    req.clips = clips;
    return adapter.Evaluate(req);
}

} // namespace

TEST_CASE("a Kinematic bone with keys animates when nothing claims it", "[m2][flags]") {
    // 12.1 replaces a bone's animation only when the file's 0x400 meets the runtime bit a live
    // dynamic body sets. Without a body the bone animates like any other, and it has keys to
    // animate with: ten such bones in `moargbrute_boss` used to be frozen at bind.
    wm2::Model m = OneSequence();
    wm2::Bone bone;
    bone.parentBoneId = 0;
    bone.flags = static_cast<u32>(wm2::BoneFlag::Transformed | wm2::BoneFlag::Kinematic);
    Key(bone.translation, Vector3f{0.0f, 0.0f, 1.0f});
    m.bones.push_back(bone);

    const FrameState fs = Evaluate(m);
    REQUIRE(fs.boneWorldMatrices.size() == 2);
    CHECK(fs.boneWorldMatrices[1].data[3][2] == Approx(1.0f));
}

TEST_CASE("point lights attenuate by the client's constants unless the model opts in",
          "[m2][flags]") {
    // Global flag 0x8000: with it a point light reads its two attenuation tracks, and an end
    // before the start is pushed a unit past it; without it the client uses 1.6666 and 5.2666602
    // times the model scale. `WOW_M2_FLAGS.md` reads the bit as a ribbon one; the 156-byte
    // record its loop walks is the light.
    wm2::Model m = OneSequence();
    wm2::Light point;
    point.type = 1;
    Key(point.attenuationStart, 2.0f);
    Key(point.attenuationEnd, 7.0f);
    m.lights.push_back(point);
    wm2::Light backwards = point;
    Key(backwards.attenuationStart, 4.0f);
    Key(backwards.attenuationEnd, 3.0f);
    m.lights.push_back(backwards);

    const FrameState constants = Evaluate(m);
    REQUIRE(constants.lights.size() == 2);
    for (const auto& light : constants.lights) {
        CHECK(light.attenStart == Approx(1.6666f));
        CHECK(light.attenEnd == Approx(5.2666602f));
    }

    m.globalFlags.value = wm2::GlobalFlag::LightAttenuationTracks;
    const FrameState tracked = Evaluate(m);
    REQUIRE(tracked.lights.size() == 2);
    CHECK(tracked.lights[0].attenStart == Approx(2.0f));
    CHECK(tracked.lights[0].attenEnd == Approx(7.0f));
    CHECK(tracked.lights[1].attenStart == Approx(4.0f));
    CHECK(tracked.lights[1].attenEnd == Approx(5.0f));
}

TEST_CASE("a ribbon takes its texture transform only from a model that asks", "[m2][flags]") {
    // Global flag 0x20000 gates the ribbon's textureTransformIndex. Without it the index is
    // ignored, and that matters: it is 0 on every corpus ribbon of such a model, and 0 names a
    // real combo. `WOW_M2_FLAGS.md` reads this one as a particle bit; the 176-byte record is the
    // ribbon.
    wm2::Model m = OneSequence();
    wm2::TextureTransform scroll;
    Key(scroll.translation, Vector3f{0.25f, 0.0f, 0.0f});
    m.textureTransforms.push_back(scroll);
    m.textureTransformCombos = {0};
    wm2::RibbonEmitter ribbon;
    ribbon.boneId = 0;
    ribbon.textureTransformIndex = 0;
    m.ribbonEmitters.push_back(ribbon);

    const FrameState plain = Evaluate(m);
    REQUIRE(plain.ribbonStates.size() == 1);
    CHECK(plain.ribbonStates[0].texAnimRow0[3] == 0.0f);

    m.globalFlags.value = wm2::GlobalFlag::RibbonTextureTransforms;
    const FrameState scrolled = Evaluate(m);
    REQUIRE(scrolled.ribbonStates.size() == 1);
    CHECK(scrolled.ribbonStates[0].texAnimRow0[3] == Approx(0.25f));
}

TEST_CASE("per-skin vertex blocks start a profile at its own base", "[m2][flags]") {
    // Global flag 0x2000: a skin's vertex indices count from its lodVertexBase. Clear, every
    // profile indexes from vertex 0 whatever the base says. Six vertices, the first three
    // fully weighted and the last three not, so both the geometry and the weights show which
    // block was read.
    wm2::Model m = OneSequence();
    for (int i = 0; i < 6; ++i) {
        wm2::Vertex v;
        v.position = {static_cast<f32>(i), 0.0f, 0.0f};
        v.boneWeights = {static_cast<whiteout::u8>(i < 3 ? 255 : 51), 0, 0, 0};
        m.vertices.push_back(v);
    }
    wm2::SkinProfile skin;
    skin.vertices = {0, 1, 2};
    skin.indices = {0, 1, 2};
    wm2::SkinSection section;
    section.vertexCount = 3;
    section.indexCount = 3;
    skin.submeshes.push_back(section);
    skin.lodVertexBase = 3;
    m.skinProfiles.push_back(skin);

    const auto read = [](wm2::Model model) {
        io::M2ModelAdapter adapter(std::move(model));
        const auto meshes = adapter.GetMeshes();
        const auto weights = adapter.GetSkinWeights();
        REQUIRE(meshes.size() == 1);
        REQUIRE(weights.size() == 1);
        REQUIRE(meshes[0].positions.size() == 3);
        REQUIRE(weights[0].influences.size() == 3);
        return std::make_pair(meshes[0].positions[0].x, weights[0].influences[0].weight[0]);
    };

    const auto [fromZero, weightFromZero] = read(m);
    CHECK(fromZero == 0.0f);
    CHECK(weightFromZero == Approx(1.0f));

    m.globalFlags.value = wm2::GlobalFlag::PerSkinVertexBlocks;
    const auto [fromBase, weightFromBase] = read(m);
    CHECK(fromBase == 3.0f);
    CHECK(weightFromBase == Approx(0.2f));
}
