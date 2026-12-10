#include "edit/ik_curve.h"

#include <whiteout/models/wem/anim/ik_kinds.h>
#include <whiteout/models/wem/anim/pose_stage.h>
#include <whiteout/models/wem/rigging/ik.h>

#include <algorithm>

namespace whiteout::flakes::edit {

namespace {

Vector3f OriginOf(const Matrix44f& frame) {
    return Vector3f{frame.data[3][0], frame.data[3][1], frame.data[3][2]};
}

} // namespace

bool LiesOnCurve(const wem::PoseStage& stage) {
    const wem::IkTraits* traits = wem::IkTraitsOf(stage.kind);
    return traits != nullptr && traits->maxInner > 0 && !traits->holdsJoints;
}

bool HeldToNearest(const wem::PoseStage& stage) {
    const wem::IkTraits* traits = wem::IkTraitsOf(stage.kind);
    return traits != nullptr && traits->maxInner > 0 && !traits->keepsPose;
}

std::vector<Vector3f> CurvePlaces(std::span<const Matrix44f> frames, std::span<const u32> driven, u32 inner) {
    std::vector<Vector3f> chain;
    for (const u32 joint : driven)
        chain.push_back(OriginOf(frames[joint]));
    return wem::FitSplineControls(chain, inner);
}

std::string CurveControlName(const std::string& endName, const char* goalName, usize k) {
    return endName + " " + goalName + " " + std::to_string(k + 1);
}

std::vector<Vector3f> NearestChain(const wem::NodeTree& tree, std::span<const Matrix44f> shown,
                                   const wem::PoseStage& stage) {
    const wem::IkControls at = wem::IkControlsFor(tree, shown, stage);
    if (!at.goal)
        return {};
    wem::IkAsk ask = wem::IkAskAt(tree, shown, stage);
    ask.goal.position = *at.goal;
    ask.inner = at.inner;
    const wem::IkTurns turns = wem::SolveIk(tree, shown, stage, ask);
    if (!turns.ok)
        return {};
    // A Rope that stretched says where its joints land.
    if (turns.places.size() == stage.driven.size())
        return turns.places;
    // The turns carry down the chain: each bone as the pose has it, turned by
    // every joint above its end.
    std::vector<Vector3f> out{OriginOf(shown[stage.driven.front()])};
    Quaternion carried{0, 0, 0, 1};
    for (usize j = 0; j + 1 < stage.driven.size() && j < turns.deltas.size(); ++j) {
        carried = (turns.deltas[j] * carried).normalized();
        const Vector3f bone = OriginOf(shown[stage.driven[j + 1]]) - OriginOf(shown[stage.driven[j]]);
        out.push_back(out.back() + wem::Rotate(carried, bone));
    }
    return out;
}

f32 CurveMiss(std::span<const Matrix44f> played, std::span<const Matrix44f> shown, const wem::PoseStage& stage,
              std::span<const Vector3f> nearest) {
    f32 apart = 0.0f;
    f32 floor = 0.0f;
    for (usize j = 0; j < stage.driven.size() && j < nearest.size(); ++j) {
        apart = std::max(apart, (OriginOf(played[stage.driven[j]]) - nearest[j]).length());
        floor = std::max(floor, (OriginOf(shown[stage.driven[j]]) - nearest[j]).length());
    }
    return std::max(0.0f, apart - 0.5f * floor);
}

} // namespace whiteout::flakes::edit
