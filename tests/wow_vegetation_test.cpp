// World of Warcraft 12.1's vegetation phantom (PHYT 2, bone 0x200000):
// PhysicsPhantom_Update's push, relax and sway, the stage around it, and the
// adapter's `palette = local + offset` (M2_FLAGS_RE.md §4.8a). Pure.

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "io/m2/m2_model_adapter.h"
#include "renderer/profiles/wow/wow_vegetation.h"
#include "whiteout/flakes/pose_request.h"

#include <algorithm>
#include <cmath>
#include <vector>

using Catch::Approx;
using whiteout::Matrix44f;
using whiteout::Vector3f;
using whiteout::flakes::f32;
using whiteout::flakes::u32;
namespace wow = whiteout::flakes::renderer::profiles::wow;
namespace wm2 = whiteout::m2;
namespace anim = whiteout::flakes::renderer::animation;

namespace {

constexpr f32 kPi = 3.14159265358979f;

// A bone standing a yard along +X from the model origin, axis-aligned.
Matrix44f BoneAt(f32 x) {
    Matrix44f b = Matrix44f::identity();
    b.data[3][0] = x;
    return b;
}

wow::VegetationTuning Tuning() {
    wow::VegetationTuning t;
    t.minPushDist = 4.0f;
    return t;
}

// A pusher half a yard behind the origin, walking toward the bone.
wow::VegetationPush Walking() {
    wow::VegetationPush p;
    p.meanPosition = {-0.5f, 0.0f, 0.0f};
    p.count = 1;
    p.velocity = {1.0f, 0.0f, 0.0f};
    return p;
}

} // namespace

TEST_CASE("with no pusher a vegetation bone stays at rest", "[m2][wow][vegetation]") {
    wow::VegetationBone bone;
    for (int i = 0; i < 30; ++i)
        wow::StepVegetationBone(bone, Tuning(), {}, BoneAt(1.0f), {0, 0, 0}, 1.0f / 60.0f);
    CHECK(bone.state == 0u);
    CHECK(bone.offset.x == 0.0f);
}

TEST_CASE("a pusher walking into the bone pushes it away, a fixed fraction per frame",
          "[m2][wow][vegetation]") {
    const wow::VegetationTuning t = Tuning();
    // First contact only picks the direction: away from the pusher.
    wow::VegetationBone a;
    wow::StepVegetationBone(a, t, Walking(), BoneAt(1.0f), {0, 0, 0}, 1.0f / 60.0f);
    CHECK(a.state == 1u);
    CHECK(a.dir.x == Approx(1.0f));
    CHECK(a.offset.x == 0.0f);

    // Then a quarter of the target each frame, whatever the frame's length.
    wow::VegetationBone b = a;
    wow::StepVegetationBone(a, t, Walking(), BoneAt(1.0f), {0, 0, 0}, 1.0f / 60.0f);
    wow::StepVegetationBone(b, t, Walking(), BoneAt(1.0f), {0, 0, 0}, 1.0f / 30.0f);
    const f32 target = (4.0f - 0.25f) / 4.0f * t.posMaxPush;
    CHECK(a.amount == Approx(target * t.posPushAmt));
    CHECK(b.amount == Approx(a.amount));
    CHECK(a.offset.x == Approx(a.amount)); // the sway starts at sin(0) = 0

    // Held there, it reaches the target and never passes posMaxPush.
    for (int i = 0; i < 60; ++i)
        wow::StepVegetationBone(a, t, Walking(), BoneAt(1.0f), {0, 0, 0}, 1.0f / 60.0f);
    CHECK(a.amount == Approx(target));
    CHECK(a.amount <= t.posMaxPush);
}

TEST_CASE("when the pusher leaves the bone relaxes in 2.5pi/posRelaxSpeed, overshooting past -2/3",
          "[m2][wow][vegetation]") {
    const wow::VegetationTuning t = Tuning();
    wow::VegetationBone bone;
    for (int i = 0; i < 60; ++i)
        wow::StepVegetationBone(bone, t, Walking(), BoneAt(1.0f), {0, 0, 0}, 1.0f / 60.0f);
    const f32 held = bone.amount;

    // Gone: the phantom has no contacts.
    const f32 dt = 1.0f / 600.0f;
    wow::StepVegetationBone(bone, t, {}, BoneAt(1.0f), {0, 0, 0}, dt);
    REQUIRE(bone.state == 2u);
    f32 lowest = 0.0f;
    int frames = 0;
    while (bone.state == 2u && frames < 100000) {
        wow::StepVegetationBone(bone, t, {}, BoneAt(1.0f), {0, 0, 0}, dt);
        lowest = (std::min)(lowest, bone.offset.x);
        ++frames;
    }
    CHECK(bone.state == 0u);
    CHECK(bone.offset.x == 0.0f);
    CHECK(static_cast<f32>(frames) * dt == Approx(2.5f * kPi / t.posRelaxSpeed).margin(2.0f * dt));
    // The curve passes -2/3 at 3pi/2, and bottoms out just before it.
    f32 curveMin = 0.0f;
    for (f32 rp = kPi / 2.0f; rp < 3.0f * kPi; rp += 1e-4f)
        curveMin = (std::min)(curveMin, std::sin(rp) * (3.5f * kPi - rp) / (3.0f * kPi));
    CHECK(curveMin < -2.0f / 3.0f);
    CHECK(lowest == Approx(curveMin * held).margin(1e-3f));
}

TEST_CASE("the stage pushes inside the box, stops beyond 133 yards, and claims offsets",
          "[m2][wow][vegetation]") {
    wm2::Model m;
    wm2::Bone root;
    root.parentBoneId = -1;
    root.pivot = {0.0f, 0.0f, 0.0f};
    m.bones.push_back(root);
    wm2::Bone leaf = root;
    leaf.parentBoneId = 0;
    leaf.pivot = {1.0f, 0.0f, 0.0f};
    m.bones.push_back(leaf);
    m.bounding.minimum = {-2.0f, -2.0f, 0.0f};
    m.bounding.maximum = {2.0f, 2.0f, 2.0f};
    m.globalFlags.value = wm2::GlobalFlag::CreatePhysics;
    wm2::PhysicsData phys;
    phys.phyt = static_cast<u32>(wm2::PhysicsObjectKind::VegetationPhantom);
    phys.tuning.push_back({});
    phys.tuning.back().minPushDist = 4.0f;
    m.physics = phys;

    auto stage = wow::CreateWowVegetationStage(m);
    REQUIRE(stage);
    whiteout::flakes::renderer::model::FrameState fs;
    fs.boneWorldMatrices.assign(2, Matrix44f::identity());
    anim::PoseStageContext ctx;
    ctx.frameDtMs = 16;
    // Outside the phantom's box, a pusher is no contact.
    const anim::VegetationPusher outside[] = {{7u, {-0.5f, 3.0f, 0.0f}, {1.0f, 0.0f, 0.0f}}};
    ctx.pushers = outside;
    for (int i = 0; i < 3; ++i)
        stage->Run(fs, ctx);
    CHECK(stage->Claims()[0].transform.data[3][0] == 0.0f);

    const anim::VegetationPusher pushers[] = {{7u, {-0.5f, 0.0f, 0.0f}, {1.0f, 0.0f, 0.0f}}};
    ctx.pushers = pushers;
    for (int i = 0; i < 3; ++i)
        stage->Run(fs, ctx);
    auto claims = stage->Claims();
    REQUIRE(claims.size() == 1);
    CHECK(claims[0].node == 1);
    CHECK(claims[0].offset);
    CHECK(claims[0].transform.data[3][0] > 0.0f);

    // Far away the phantom is skipped: the offsets hold.
    const f32 held = claims[0].transform.data[3][0];
    ctx.cameraPos = {200.0f, 0.0f, 0.0f};
    const anim::VegetationPusher gone[] = {{7u, {-50.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f}}};
    ctx.pushers = gone;
    stage->Run(fs, ctx);
    CHECK(stage->Claims()[0].transform.data[3][0] == held);

    // Without 0x20 or a PHYV there is no stage.
    m.globalFlags.value = wm2::GlobalFlag::None;
    CHECK_FALSE(wow::CreateWowVegetationStage(m));
    m.globalFlags.value = wm2::GlobalFlag::CreatePhysics;
    m.physics->tuning.clear();
    CHECK_FALSE(wow::CreateWowVegetationStage(m));
}

TEST_CASE("a pushed bone is its local transform plus the offset, its parent dropped",
          "[m2][wow][vegetation]") {
    wm2::Model m;
    m.sequences.emplace_back().duration = 1000;
    wm2::Bone root;
    root.parentBoneId = -1;
    root.pivot = {0.0f, 0.0f, 0.0f};
    root.flags = static_cast<u32>(wm2::BoneFlag::Transformed);
    root.translation.interpolationType = wm2::InterpolationType::Linear;
    root.translation.timestamps = {{0u}};
    root.translation.values = {{Vector3f{0.0f, 0.0f, 5.0f}}};
    m.bones.push_back(root);
    wm2::Bone leaf;
    leaf.parentBoneId = 0;
    leaf.pivot = {1.0f, 0.0f, 0.0f};
    m.bones.push_back(leaf);
    const whiteout::flakes::io::M2ModelAdapter adapter(m);

    whiteout::flakes::ClipRef clip{};
    clip.sequence = 0;
    const whiteout::flakes::ClipRef clips[] = {clip};
    whiteout::flakes::PoseRequest req{};
    req.clips = clips;
    // Unpushed, the leaf rides its parent five up.
    CHECK(adapter.Evaluate(req).boneWorldMatrices[1].data[3][2] == Approx(5.0f));

    whiteout::flakes::NodeOverride push;
    push.node = 1;
    push.m.data[3][0] = 0.25f;
    push.space = whiteout::flakes::NodeOverride::Space::Offset;
    const whiteout::flakes::NodeOverride overrides[] = {push};
    req.overrides = overrides;
    const auto fs = adapter.Evaluate(req);
    CHECK(fs.boneWorldMatrices[1].data[3][0] == Approx(0.25f));
    CHECK(fs.boneWorldMatrices[1].data[3][2] == Approx(0.0f));
}
