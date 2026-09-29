#pragma once

// ============================================================================
// The Physics workspace's view half (WEM_PHYSICS_DESIGN.md §9): the model's
// bodies, joints, cloth colliders and cages drawn as a wireframe the host
// builds from the document, picked by clicking a line, moved by the gizmo, and
// a cage's pins painted with a brush. The picked joint's limits are handles to
// drag: its cone's rim, its twist's or its hinge's two ends. While the preview
// plays, a drag on a body pulls it instead, and each joint shows where its
// bone stands against its limits.
//
// The renderer's own physics overlay draws actor data, and the edit actor is
// a `toMdx` one that carries none, so this one reads the WEM buffer. Built
// after the node overlay, which clears the scene overlay every frame.
// ============================================================================

#include "camera_project.h"
#include "edit/physics_edits.h"
#include "whiteout/flakes/types.h"

#include <imgui.h>

#include <optional>
#include <span>
#include <vector>

namespace whiteout::flakes {

struct UiContext;

namespace edit {
class EditSession;
}

class PhysicsOverlay {
public:
    explicit PhysicsOverlay(UiContext& ctx);

    void Build();

    /// The left button is the workspace's while the pointer is over the view.
    bool WantsMouse() const {
        return wantsMouse_;
    }

    /// Delete: the picked records, as one entry.
    void DeletePicked();

private:
    /// A drawn line on screen, and the record it belongs to.
    struct Segment {
        u32 id = 0;
        u32 shape = 0;
        ImVec2 a;
        ImVec2 b;
    };

    void StandDown(edit::EditSession* session);
    void Draw(edit::EditSession& session);
    bool RunGizmo(edit::EditSession& session, bool blocked);
    bool RunBrush(edit::EditSession& session, bool blocked);
    bool RunGrab(edit::EditSession& session, bool blocked);
    bool RunLimits(edit::EditSession& session, bool blocked);
    void RunPick(edit::EditSession& session, bool blocked);
    void Line(const Vector3f& a, const Vector3f& b, u32 rgba, u32 id, u32 shape = 0);
    void Circle(const Vector3f& centre, const Vector3f& u, const Vector3f& v, f32 radius, u32 rgba, u32 id,
                u32 shape = 0, f32 from = 0.0f, f32 to = 6.2831853f);
    /// The picked record's gizmo frame, model space, when it has one.
    std::optional<Matrix44f> GizmoFrameOf(const edit::EditSession& session) const;

    UiContext& ctx_;
    tools::CameraProjection camera_;
    Matrix44f toRender_ = Matrix44f::identity();
    /// Every node's frame, model space: the preview's, or at rest.
    std::vector<Matrix44f> frames_;
    std::vector<Segment> segments_;
    /// Every bone's dot on screen.
    struct NodeDot {
        u32 node = 0;
        ImVec2 at;
    };
    std::vector<NodeDot> nodeDots_;
    /// The picked joint's limit handles on screen.
    struct Handle {
        enum class Limit : u8 { Lower, Upper, Cone } limit = Limit::Lower;
        u32 joint = 0;
        ImVec2 at;
    };
    std::vector<Handle> handles_;
    i32 hoveredHandle_ = -1;
    u32 hoveredNode_ = ~0u;
    u32 hovered_ = 0;
    u32 hoveredShape_ = 0;
    bool wantsMouse_ = false;
    u64 sessionSerial_ = 0;

    /// The gizmo's drag, from the grab: what the document held, and the frame.
    bool moving_ = false;
    edit::PhysicsState movingBefore_;
    Matrix44f movingFrame_ = Matrix44f::identity();

    /// A limit's drag, from the grab: the handle, what the document held, and
    /// the joint's frame at rest.
    bool limiting_ = false;
    Handle limitHandle_;
    edit::PhysicsState limitBefore_;
    Matrix44f limitFrame_ = Matrix44f::identity();

    /// The frames are the preview's: joints show their bones, not handles.
    bool live_ = false;

    /// A pin stroke in flight.
    bool stroking_ = false;
    edit::PhysicsState strokeBefore_;

    /// The preview's pull: the node, and the depth its plane stands at.
    bool grabbing_ = false;
    u32 grabNode_ = 0;
    Vector3f grabPoint_{0, 0, 0};
};

} // namespace whiteout::flakes
