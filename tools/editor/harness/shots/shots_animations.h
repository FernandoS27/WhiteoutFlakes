#pragma once

// The Animations workspace's shot scenarios (harness/shots/shots_animations.cpp,
// shots_animations_ik.cpp).

#include "whiteout/flakes/types.h"

#include <string_view>

namespace whiteout::flakes {

class AnimationTimeline;
class ViewerApp;

namespace shots {

struct ShotHost;

/// What AnimationsWorkspace and its timeline name a friend.
struct AnimationsShots {
    static bool Open(const ShotHost& host, std::string_view panel);

private:
    /// The workspace's own, with the Curve Editor's on it.
    static bool Animations(const ShotHost& host, std::string_view panel);
    /// The TVAnim Editor's (EDIT_MODE_TVANIM_PLAN.md TV2).
    static bool TvAnim(const ShotHost& host, std::string_view panel);
    /// The `edit-curves*` shots: @p stand is the clip on the timeline and @p best
    /// the node with the most transform keys in it.
    static bool Curves(const ShotHost& host, std::string_view panel, u32 stand, u32 best);
    /// The `edit-anim-ik-*` shots: a limb, a chain or the head put on IK and
    /// fitted in the clip @p stand.
    static bool Ik(ViewerApp& app, std::string_view panel, u32 stand);
    /// The `edit-anim-keys` shot (§14, A7): the first half's columns selected,
    /// and the timeline's context menu held open on the first of them.
    static void OpenKeys(AnimationTimeline& bar);
};

} // namespace shots

} // namespace whiteout::flakes
