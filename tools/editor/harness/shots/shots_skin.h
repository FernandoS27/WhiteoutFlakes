#pragma once

// The Skin workspace's shot scenarios (harness/shots/shots_skin.cpp): a friend of
// its module, and the pose strip's fit, which the harness reads back.

#include "whiteout/flakes/types.h"

#include <string_view>
#include <utility>

namespace whiteout::flakes::shots {

struct ShotHost;

struct SkinShots {
    static bool Open(const ShotHost& host, std::string_view panel);
    /// The half after the model is on the GPU: the live skin's edits.
    static bool AfterSettle(const ShotHost& host, std::string_view panel);
    /// The pose strip's last control's right edge and the strip's width, for the
    /// harness's fit line (EDIT_MODE_SKIN_UX_PLAN.md G-U6).
    static std::pair<f32, f32> PoseStripFit(const ShotHost& host);
};

} // namespace whiteout::flakes::shots
