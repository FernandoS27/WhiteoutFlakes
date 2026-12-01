#pragma once

// The Nodes workspace's shot scenarios (harness/shots/shots_nodes.cpp): a friend
// of its module, and where the selection stands on screen, which the harness
// reads back for its selection line.

#include "whiteout/flakes/types.h"

#include <optional>
#include <string>
#include <string_view>
#include <utility>

struct ImVec2;

namespace whiteout::flakes::shots {

struct ShotHost;

struct NodesShots {
    static bool Open(const ShotHost& host, std::string_view panel);
    /// `edit-nodes-repose-free-move`, `-apply` and `-clip`: the gesture, the
    /// press and the take, once the actor is on the GPU.
    static bool AfterSettle(const ShotHost& host, std::string_view panel);
    /// The primary selected node's name and where its marker stood, for the
    /// harness's selection line: a gizmo drag is read back by position.
    static std::optional<std::pair<std::string, ImVec2>> SelectionScreen(const ShotHost& host);
};

} // namespace whiteout::flakes::shots
