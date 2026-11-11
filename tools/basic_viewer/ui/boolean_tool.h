#pragma once

// ============================================================================
// Mesh ▸ Boolean's hand in the viewport (EDIT_MODE_BOOLEAN_DESIGN.md §5): the
// operands picked without touching the selection, a gizmo that moves them
// inside the gesture, the result worked out on a worker and shown, the cut
// drawn, and the caddy with the two mesh lists. The element overlay hosts it
// at the Mesh level; `edit/boolean_edits` holds the state and the commits.
// ============================================================================

#include "camera_project.h"
#include "edit/boolean_edits.h"
#include "ui/drag_select.h"
#include "ui/tool_caddy.h"

#include <future>
#include <memory>
#include <span>
#include <vector>

struct ImDrawList;

namespace whiteout::flakes {

struct UiContext;

namespace edit {
class EditSession;
}

class BooleanTool {
public:
    explicit BooleanTool(UiContext& ctx) : ctx_(ctx) {}

    /// Starts the tool on the Mesh level's selection: its primary is the
    /// target, the rest the operands. With nothing else selected it waits for
    /// the operands to be picked. The catalog key of a refusal, or null.
    const char* Start(edit::EditSession& session);
    /// Whether the tool is up, picking or previewing.
    bool IsOpen() const {
        return open_;
    }
    /// One frame: the worker, the pick, the gizmo, the drawing and the caddy.
    /// @p pickable is the Mesh level's. True while it holds the pointer.
    bool Build(edit::EditSession& session, const tools::CameraProjection& camera, std::span<const u8> pickable,
               bool blocked);
    void Apply(edit::EditSession& session);
    void Cancel(edit::EditSession& session);
    /// The session or the level went: put back what is shown and stand down.
    void StandDown(edit::EditSession* session);

private:
    void Reopen(edit::EditSession& session);
    void Resync(edit::EditSession& session);
    void Pick(edit::EditSession& session, const Matrix44f& toRender, std::span<const u8> pickable, bool blocked);
    bool RunGizmo(edit::EditSession& session, const Matrix44f& toRender, bool blocked);
    void Draw(edit::EditSession& session, const Matrix44f& toRender);
    void RunCaddy(edit::EditSession& session);
    void Close(edit::EditSession* session);

    UiContext& ctx_;
    tools::CameraProjection camera_{};
    bool open_ = false;
    /// The gesture, shared with the session's host gesture so Settle and Undo
    /// can reach it.
    std::shared_ptr<edit::BooleanGesture> state_;
    /// What the tool holds when no gesture is open yet: the targets and the
    /// operands picked so far, the operands' move.
    edit::BooleanSetup setup_;
    /// The worker. It is never dropped while it runs (a dropped `std::async`
    /// future waits for it): a result for a gesture that is gone is let land
    /// and thrown away.
    std::future<::whiteout::models::wem::geom::BooleanResult> running_;
    u32 runningSerial_ = 0;
    const void* runningFor_ = nullptr;
    bool runningValid_ = false;
    ui::DragSelect region_;
    u32 hovered_ = ~0u;
    bool dragging_ = false;
    Matrix44f moveAtGrab_ = Matrix44f::identity();
    ToolCaddy caddy_;
    bool placeCaddy_ = false;
};

} // namespace whiteout::flakes
