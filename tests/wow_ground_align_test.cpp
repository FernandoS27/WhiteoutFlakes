// World of Warcraft 12.1's ground alignment (global 0x1/0x2, sequence flags
// 0x2/0x4/0x8, AnimationData 0x200), as its unit path runs it
// (M2_FLAGS_RE.md §3.1). Pure, apart from one corpus-guarded table case.

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "io/file_content_provider.h"
#include "io/m2/m2_model_adapter.h"
#include "io/wow/animation_data_table.h"
#include "renderer/animation/actor_eval_context.h"
#include "renderer/frame_ticker.h"
#include "renderer/model/model_instance.h"
#include "renderer/profiles/wow/wow_ground_align.h"

#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <memory>

using Catch::Approx;
using whiteout::Matrix44f;
using whiteout::Vector3f;
using whiteout::flakes::f32;
using whiteout::flakes::u32;
namespace wow = whiteout::flakes::renderer::profiles::wow;
namespace wm2 = whiteout::m2;

namespace {

constexpr f32 kPi = 3.14159265358979f;

// Ground rising toward +X at @p degrees.
Vector3f Slope(f32 degrees) {
    const f32 a = degrees * kPi / 180.0f;
    return {-std::sin(a), 0.0f, std::cos(a)};
}

Vector3f Row(const Matrix44f& m, int r) {
    return {m.data[r][0], m.data[r][1], m.data[r][2]};
}

} // namespace

TEST_CASE("0x1 pitches the model up the slope and keeps its left axis level",
          "[m2][wow][ground]") {
    // Facing +X, up a 20 degree slope.
    const Matrix44f g = wow::WowGroundMatrix(0.0f, Slope(20.0f), 1, -1.0f);
    const Vector3f forward = Row(g, 0);
    CHECK(std::atan2(forward.z, forward.x) * 180.0f / kPi == Approx(20.0f).margin(1e-3f));
    const Vector3f left = Row(g, 1);
    CHECK(left.z == Approx(0.0f).margin(1e-6f));
    CHECK(left.y == Approx(1.0f));
}

TEST_CASE("0x3 stands the model on the normal; 0 and 2 leave it level", "[m2][wow][ground]") {
    const Vector3f n = Slope(20.0f);
    const Vector3f up = Row(wow::WowGroundMatrix(0.3f, n, 3, -1.0f), 2);
    CHECK(up.x == Approx(n.x));
    CHECK(up.z == Approx(n.z));
    for (const u32 v : {0u, 2u}) {
        const Matrix44f tilt = wow::WowGroundTilt(0.3f, n, v, -1.0f);
        CHECK(Row(tilt, 2).z == Approx(1.0f));
        CHECK(Row(tilt, 0).x == Approx(1.0f));
    }
}

TEST_CASE("a 0x2 sequence ramps to full alignment over the first half of its play",
          "[m2][wow][ground]") {
    // A 1000 ms sequence at speed 1: 0 at the start, half at a quarter, full at the half.
    CHECK(wow::WowGroundRampWeight(0x2, 0.0f, 1.0f, 1000) == Approx(0.0f));
    CHECK(wow::WowGroundRampWeight(0x2, 250.0f, 1.0f, 1000) == Approx(0.5f));
    CHECK(wow::WowGroundRampWeight(0x2, 500.0f, 1.0f, 1000) == Approx(1.0f));
    CHECK(wow::WowGroundRampWeight(0x2, 900.0f, 1.0f, 1000) == Approx(1.0f));
    // 0x4 ramps out, 0x8 is full, and anything else asks for nothing.
    CHECK(wow::WowGroundRampWeight(0x4, 250.0f, 1.0f, 1000) == Approx(0.5f));
    CHECK(wow::WowGroundRampWeight(0x4, 500.0f, 1.0f, 1000) == Approx(0.0f));
    CHECK(wow::WowGroundRampWeight(0x8, 0.0f, 1.0f, 1000) == Approx(1.0f));
    CHECK(wow::WowGroundRampWeight(0x6, 250.0f, 1.0f, 1000) < 0.0f);

    // Full alignment reached through the ramp on a tilt-0 model: up is the normal.
    const Vector3f n = Slope(20.0f);
    const Vector3f up = Row(wow::WowGroundMatrix(0.0f, n, 0, 1.0f), 2);
    CHECK(up.x == Approx(n.x));
    // Half way the lerp is element-wise and not re-orthonormalised.
    const Vector3f half = Row(wow::WowGroundMatrix(0.0f, n, 0, 0.5f), 2);
    CHECK(half.x == Approx(0.5f * n.x));
    CHECK(half.z == Approx(0.5f + 0.5f * n.z));
}

TEST_CASE("the ground normal eases toward the ground and refuses a 75 degree slope",
          "[m2][wow][ground]") {
    const Vector3f level{0.0f, 0.0f, 1.0f};
    const Vector3f slope = Slope(20.0f);
    // One second leaves 0.18 % of the old normal.
    const Vector3f eased = wow::WowBlendGroundNormal(level, slope, 1.0f);
    CHECK(eased.x == Approx(slope.x + (level.x - slope.x) * 0.0018f));
    // Steeper than ~69 degrees is not ground to stand on.
    const Vector3f wall = Slope(75.0f);
    const Vector3f kept = wow::WowBlendGroundNormal(level, wall, 1.0f);
    CHECK(kept.x == level.x);
    CHECK(kept.z == level.z);
}

TEST_CASE("the adapter reports the model's bits and the clip's sequence", "[m2][wow][ground]") {
    wm2::Model m;
    wm2::Sequence seq;
    seq.id = 553;
    seq.duration = 1200;
    seq.flags = wm2::SequenceFlag::GroundAlignRampIn | wm2::SequenceFlag::KeysInFile;
    m.sequences.push_back(seq);
    wm2::Bone root;
    root.parentBoneId = -1;
    root.pivot = {0.0f, 0.0f, 0.0f};
    m.bones.push_back(root);
    m.globalFlags.value = static_cast<wm2::GlobalFlag>(0x1 | 0x10);
    const whiteout::flakes::io::M2ModelAdapter adapter(m);

    whiteout::flakes::ClipRef clip{};
    clip.sequence = 0;
    whiteout::flakes::renderer::model::GroundAlignInfo info;
    REQUIRE(adapter.GroundAlignment(clip, info));
    CHECK(info.globalBits == 1u);
    CHECK(info.sequenceBits == 0x2u);
    CHECK(info.durationMs == 1200u);
    CHECK(info.animationId == 553u);
}

TEST_CASE("AnimationData's 0x200 behaviour rows force full alignment", "[m2][wow][ground][db2]") {
    namespace stdfs = std::filesystem;
    const char* env = std::getenv("WDX_TEST_WOW_CORPUS");
    const stdfs::path root =
        env && *env ? stdfs::path(env) : stdfs::path("C:/Projects/WhiteoutLib/Corpus/WoW");
    if (!stdfs::exists(root / "dbfilesclient/animationdata.db2")) {
        WARN("WoW corpus dbfilesclient/animationdata.db2 not found - skipping");
        return;
    }
    whiteout::flakes::io::FileContentProvider provider;
    provider.SetBasePath(root);
    whiteout::flakes::io::wow::AnimationDataTable table;
    REQUIRE(table.Load(provider));
    CHECK(table.ForcesGroundAlignment(550));
    CHECK(table.ForcesGroundAlignment(731));
    CHECK_FALSE(table.ForcesGroundAlignment(0));   // Stand
    CHECK_FALSE(table.ForcesGroundAlignment(4));   // Walk
    CHECK_FALSE(table.ForcesGroundAlignment(99999));
}

TEST_CASE("the ticker tilts an actor on a slope and leaves it bit-exact on the grid",
          "[m2][wow][ground]") {
    wm2::Model m;
    wm2::Sequence seq;
    seq.duration = 1000;
    m.sequences.push_back(seq);
    wm2::Bone root;
    root.parentBoneId = -1;
    root.pivot = {0.0f, 0.0f, 0.0f};
    m.bones.push_back(root);
    m.globalFlags.value = static_cast<wm2::GlobalFlag>(0x3);

    whiteout::flakes::renderer::model::Actor actor;
    actor.animation.Bind(std::make_shared<whiteout::flakes::io::M2ModelAdapter>(m));
    whiteout::flakes::renderer::animation::ActorEvalContext ctx;
    ctx.frameDtMs = 10000; // long enough for the normal to settle
    const whiteout::flakes::io::wow::AnimationDataTable noTable;
    whiteout::flakes::ClipRef clip{};
    clip.sequence = 0;

    // Level ground: nothing to tilt, and the transform keeps its bits.
    ctx.queryGround = [](const Vector3f&, f32, f32, f32& z) {
        z = 0.0f;
        return true;
    };
    whiteout::flakes::renderer::UpdateWowGroundTilt(actor, clip, ctx, noTable);
    CHECK_FALSE(actor.groundTilted);
    CHECK(&actor.ScaledWorldTransform() == &actor.worldTransform);

    // A 20 degree slope rising toward +X: up follows the normal.
    const f32 rise = std::tan(20.0f * kPi / 180.0f);
    ctx.queryGround = [rise](const Vector3f& p, f32, f32, f32& z) {
        z = p.x * rise;
        return true;
    };
    whiteout::flakes::renderer::UpdateWowGroundTilt(actor, clip, ctx, noTable);
    REQUIRE(actor.groundTilted);
    const Vector3f up = Row(actor.ScaledWorldTransform(), 2);
    const Vector3f n = Slope(20.0f);
    CHECK(up.x == Approx(n.x).margin(1e-4f));
    CHECK(up.z == Approx(n.z).margin(1e-4f));
}
