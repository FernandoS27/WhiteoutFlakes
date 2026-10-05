#pragma once

// ============================================================================
// The agent's own scene (MCP_SERVER_PLAN.md M3.2, C12): a copy of the active
// document spawned into a private scene, so a render's time, pose and weight
// view are the agent's and the user's actor never moves. The copy is whatever
// the caller staged into it (a pose sheet's clip), spawned again per call;
// the scene itself is kept, with the document scene's provider, render mode
// and art tier.
// ============================================================================

#include "whiteout/flakes/pose_request.h"
#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/document.h>

#include <memory>
#include <span>
#include <string>

namespace whiteout::flakes {
struct Document;
}
namespace whiteout::flakes::edit {
class EditSession;
}
namespace whiteout::flakes::renderer {
class RenderService;
using SceneId = u32;
} // namespace whiteout::flakes::renderer

namespace whiteout::flakes::mcp {

namespace wem = ::whiteout::models::wem;

class AgentScene {
public:
    explicit AgentScene(renderer::RenderService& service);
    ~AgentScene();
    AgentScene(const AgentScene&) = delete;
    AgentScene& operator=(const AgentScene&) = delete;

    /// @p copy spawned for @p document as @p session draws it. Main thread, in
    /// the offscreen slot. False when the spawn failed.
    bool Spawn(const Document& document, const edit::EditSession& session, wem::Document copy);
    renderer::SceneId Scene() const {
        return scene_;
    }
    u32 Actor() const {
        return actor_;
    }
    /// The copy posed @p ms into its sequence called @p sequence (clip time,
    /// not the model's timeline), its clock stopped there; at rest when the
    /// name is empty or not found. @p overrides replace nodes over that, as the
    /// pose feed does: a simulated pose (MCP_NEXT_PLAN.md 9.5).
    void Pose(const std::string& sequence, i32 ms, std::span<const NodeOverride> overrides = {});
    /// Drop the scene while the device is alive.
    void Release();

private:
    renderer::RenderService& service_;
    renderer::SceneId scene_ = 0;
    u32 actor_ = 0;
};

} // namespace whiteout::flakes::mcp
