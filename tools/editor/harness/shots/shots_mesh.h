#pragma once

// The Mesh workspace's shot scenarios (harness/shots/shots_mesh.cpp,
// shots_mesh_tools.cpp).

#include "whiteout/flakes/types.h"

#include <string_view>
#include <vector>

namespace whiteout::flakes {

class MeshWorkspace;
class ViewerApp;

namespace shots {

struct ShotHost;

/// What MeshWorkspace and its panel name a friend.
struct MeshShots {
    static bool Open(const ShotHost& host, std::string_view panel);
    static bool AfterSettle(const ShotHost& host, std::string_view panel);

private:
    /// The tools' shots, each on @p drawn's first mesh. False when @p panel is
    /// none of them.
    static bool OpenTool(ViewerApp& app, MeshWorkspace& ws, std::string_view panel, const std::vector<u32>& drawn);
};

} // namespace shots

} // namespace whiteout::flakes
