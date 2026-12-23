#pragma once

// The Workshop workspace's shot scenarios (harness/shots/shots_workshop.cpp,
// shots_workshop_soft.cpp).

#include <string_view>

namespace whiteout::flakes {

class ViewerApp;
class WorkshopWorkspace;

namespace shots {

struct ShotHost;

/// What WorkshopWorkspace names a friend.
struct WorkshopShots {
    static bool Open(const ShotHost& host, std::string_view panel);
    static bool AfterSettle(const ShotHost& host, std::string_view panel);

private:
    /// The `edit-workshop-soft*` shots.
    static bool SoftBody(ViewerApp& app, WorkshopWorkspace& workshop, std::string_view panel);
};

} // namespace shots

} // namespace whiteout::flakes
