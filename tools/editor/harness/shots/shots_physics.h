#pragma once

// The Physics workspace's shot scenarios (harness/shots/shots_physics.cpp): a
// friend of its module and of the parts they write, and what a walked use case
// (`--ui-shot-steps`) reads back from its view.

#include "whiteout/flakes/types.h"

#include <optional>
#include <string>
#include <string_view>

struct ImVec2;

namespace whiteout::flakes {

class PhysicsWheel;

namespace shots {

struct ShotHost;

struct PhysicsShots {
    static bool Open(const ShotHost& host, std::string_view panel);
    static bool AfterSettle(const ShotHost& host, std::string_view panel);
    /// Where the middle of the bone named @p name stands in the Physics view;
    /// with @p dot, the bone's dot instead: its pivot.
    static std::optional<ImVec2> BoneScreen(const ShotHost& host, std::string_view name, bool dot);
    /// One line of what the Physics workspace holds: its mode, the tool in
    /// hand, the records and the picks.
    static std::string State(const ShotHost& host);

private:
    /// What `Open` puts up, before it waits for *In the game*.
    static bool Prepare(const ShotHost& host, std::string_view panel);
    /// The wheel open in the middle of the view, the ring the selection gives;
    /// the request stays set, for the Skin wheel's reason.
    static void HoldWheel(PhysicsWheel& wheel);
};

} // namespace shots

} // namespace whiteout::flakes
