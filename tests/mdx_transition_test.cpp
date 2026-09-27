// ============================================================================
// Warcraft III's sequence-switch blend, as MdxHierarchy folds it.
//
// The client blends each node's local T/R/S from the pose it froze at the
// switch toward the live sample, linearly (`Blend` in `TransformObjectView`),
// and a switch mid-blend freezes the blended pose. These pin the arithmetic and
// the fold's order on a one-bone rig whose sequences each hold one pose, so a
// fold run in the wrong direction gives a different number, not the same one.
//
// Device-free: `MdxHierarchy` is the renderer's own arithmetic.
// ============================================================================

#include "io/mdx_animation.h"

#include <whiteout/models/mdx/structures.h>

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <cmath>
#include <vector>

using namespace whiteout;
using namespace whiteout::flakes;
using Catch::Matchers::WithinAbs;

namespace {

template <class T>
mdx::Track<T> MakeTrack(std::vector<u32> times, std::vector<T> keys) {
    mdx::Track<T> track;
    track.isUsed = true;
    track.interpolationType = mdx::InterpolationType::Linear;
    track.keyCount = times.size();
    track.timestamps = std::move(times);
    track.keys_data = std::move(keys);
    return track;
}

constexpr f32 kQuarterTurn = 1.5707963f;

/// Stand [0,1000], Walk [2000,3000] and Attack [4000,5000], over one bone that
/// holds still in each: at x = 0, 20 and 0, turned 0, 90 and 0 degrees about Z.
mdx::Model Rig() {
    mdx::Model model;
    model.version = 800;
    for (const auto& [name, start] :
         {std::pair{"Stand", 0u}, std::pair{"Walk", 2000u}, std::pair{"Attack", 4000u}}) {
        mdx::Sequence sequence;
        sequence.name = name;
        sequence.intervalStart = start;
        sequence.intervalEnd = start + 1000;
        model.sequences.push_back(sequence);
    }
    mdx::Bone bone;
    bone.node.name = "root";
    bone.node.objectId = 0;
    bone.node.parentId = mdx::Node::NO_PARENT;
    bone.node.translationTracks = MakeTrack<Vector3f>(
        {0, 2000, 4000}, {Vector3f{0, 0, 0}, Vector3f{20, 0, 0}, Vector3f{0, 0, 0}});
    const Quaternion rest{0, 0, 0, 1};
    const Quaternion turned = Quaternion::from_axis_angle(Vector3f{0, 0, 1}, kQuarterTurn);
    bone.node.rotationTracks = MakeTrack<Quaternion>({0, 2000, 4000}, {rest, turned, rest});
    model.bones.push_back(bone);
    model.pivotPoints = {Vector3f{0, 0, 0}};
    return model;
}

io::MdxBlendClip Clip(i32 start, f32 weight) {
    return {start, start, start + 1000, weight};
}

/// The bone's matrix with @p transition in flight, its newest clip first.
Matrix44f Pose(const std::vector<io::MdxBlendClip>& transition, bool bindPose = false) {
    const mdx::Model model = Rig();
    io::MdxHierarchy hierarchy;
    hierarchy.Build(model);
    const io::MdxBlendClip& top = transition.front();
    std::vector<Matrix44f> bones, all;
    hierarchy.Evaluate(top.timeMs, top.seqStart, top.seqEnd, model.globalSequences, bones, all,
                       nullptr, -1, bindPose, {}, transition);
    REQUIRE(all.size() == 1);
    return all[0];
}

} // namespace

TEST_CASE("a switch blends the node linearly from the frozen pose", "[mdx][transition]") {
    // Walk a quarter of the way in over Stand.
    const Matrix44f m = Pose({Clip(2000, 0.25f), Clip(0, 1.0f)});
    CHECK_THAT(m.data[3][0], WithinAbs(5.0f, 1e-5f));
    // Rotation takes the slerp, not a lerp of the matrices: a quarter of a
    // quarter turn.
    CHECK_THAT(m.data[0][0], WithinAbs(std::cos(kQuarterTurn * 0.25f), 1e-5f));
}

TEST_CASE("a switch mid-blend folds from the oldest frozen pose", "[mdx][transition]") {
    // Walk halfway over Stand, frozen there, then Attack a quarter in over
    // that: 0 -> 10 -> 7.5.
    const Matrix44f m = Pose({Clip(4000, 0.25f), Clip(2000, 0.5f), Clip(0, 1.0f)});
    CHECK_THAT(m.data[3][0], WithinAbs(7.5f, 1e-5f));
    // A clip that had fully blended in hides everything under it: 20 -> 15.
    const Matrix44f covered = Pose({Clip(4000, 0.25f), Clip(2000, 1.0f), Clip(0, 1.0f)});
    CHECK_THAT(covered.data[3][0], WithinAbs(15.0f, 1e-5f));
}

TEST_CASE("a settled or lone clip is the clip itself", "[mdx][transition]") {
    CHECK_THAT(Pose({Clip(2000, 1.0f), Clip(0, 1.0f)}).data[3][0], WithinAbs(20.0f, 1e-6f));
    CHECK_THAT(Pose({Clip(2000, 1.0f)}).data[3][0], WithinAbs(20.0f, 1e-6f));
    CHECK_THAT(Pose({Clip(2000, 0.0f), Clip(0, 1.0f)}).data[3][0], WithinAbs(0.0f, 1e-6f));
}

TEST_CASE("the bind pose ignores a transition in flight", "[mdx][transition]") {
    CHECK_THAT(Pose({Clip(2000, 0.25f), Clip(0, 1.0f)}, /*bindPose=*/true).data[3][0],
               WithinAbs(0.0f, 1e-6f));
}
