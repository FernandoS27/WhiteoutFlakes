#pragma once

// ============================================================================
// The Physics workspace's Create tool (EDIT_MODE_PHYSICS_REDESIGN.md §7.3,
// §7.5), after `ui/node_create_tool`: armed with a body's kind, a click on a
// bone, a body or the skin fits one there and a press and drag draws one, the
// ghost showing what a click would make; armed with a joint's kind, a click
// on what holds and then on what it holds joins them, the held one holding
// the next; armed with a force field's kind and volume, the field is drawn a
// step at a time on the bone under the press (§25.3); armed with a cloth
// collider's shape, so is the collider (EDIT_MODE_PHYSICS_CLOTH_DESIGN.md §7).
//
// The overlay owns it and runs it while it is armed, before its own picks;
// the verbs are `edit/physics_create`'s.
// ============================================================================

#include "camera_project.h"
#include "edit/physics_click.h"
#include "edit/physics_create.h"
#include "edit/physics_forces.h"
#include "edit/physics_problems.h"
#include "whiteout/flakes/types.h"

#include <imgui.h>

#include <optional>
#include <span>
#include <string>
#include <vector>

namespace whiteout::flakes {

namespace edit {
class EditSession;
}

/// The model's Problems (R§15), found again only when the session's edits or
/// Simulate's @p recording move: what the Edit tab lists, the list window
/// filters by, and the wheel selects.
const std::vector<edit::PhysicsProblem>& PhysicsProblemsOf(const edit::EditSession& session,
                                                           const ::whiteout::models::wem::BakeRun* recording);

/// The vertices the Mesh workspace has picked, at its level, model space at
/// rest: *From mesh selection*'s and *Fit ▸ To mesh selection*'s points.
std::vector<Vector3f> MeshPickPoints(edit::EditSession& session);

/// A shape to draw dim: what a click, a drag or a plan would make, on @p node,
/// or what it would remove.
struct GhostShape {
    edit::wem::PhysicsShape shape;
    u32 node = edit::wem::kInvalidNode;
    bool removal = false;
};

class PhysicsCreateTool {
public:
    enum class Mode : u8 { None, Body, Join, Force, Collider };

    /// What the overlay hands the tool each frame.
    struct Context {
        edit::EditSession& session;
        std::span<const Matrix44f> frames;
        const tools::CameraProjection& camera;
        Matrix44f toRender;
        edit::PhysicsRay ray;          ///< The pointer's, model space.
        Vector3f forward{0, 0, 1};     ///< The view's, model space.
        std::optional<edit::PhysicsPick> under; ///< A bone's dot or a body under the pointer.
        u32 skinBone = edit::wem::kInvalidNode; ///< The skin's bone under it.
        bool blocked = false;
        /// What a click here does (EDIT_MODE_PHYSICS_MODES_REDESIGN.md §5.2):
        /// the tool makes only where it says Make.
        edit::ToolClick click;
    };

    bool Armed() const {
        return mode_ != Mode::None;
    }
    Mode ArmedMode() const {
        return mode_;
    }
    edit::wem::PhysicsShapeKind BodyKind() const {
        return kind_;
    }
    /// The Join pick's kind; none is *By role*.
    const std::optional<edit::wem::JointKind>& JointKind() const {
        return form_.jointKind;
    }
    /// Armed with @p kind, which @p view keeps as the last one (what B adds).
    void ArmBody(edit::wem::PhysicsShapeKind kind, edit::PhysicsViewOptions& view);
    /// Armed to join with @p kind, `Count` being *By role*, which @p view
    /// keeps as the last one (what J joins with).
    void ArmJoin(edit::wem::JointKind kind, edit::PhysicsViewOptions& view);
    /// The same, with @p from named as the first end: *Held by: nothing ▸
    /// Join to…*, whose next click names what joins it.
    void ArmJoinFrom(edit::wem::JointKind kind, edit::PhysicsViewOptions& view, const edit::PhysicsPick& from) {
        ArmJoin(kind, view);
        holder_ = from;
    }
    /// Armed to draw a @p kind field of @p volume, which @p view keeps.
    void ArmForce(edit::wem::ForceKind kind, edit::wem::ForceVolume volume, edit::PhysicsViewOptions& view);
    edit::wem::ForceKind ForceKind() const {
        return forceKind_;
    }
    edit::wem::ForceVolume ForceVolume() const {
        return forceVolume_;
    }
    /// Armed to draw a cloth collider of @p shape.
    void ArmCollider(edit::ColliderShape shape);
    edit::ColliderShape ColliderKind() const {
        return collider_;
    }
    /// Esc, a tab left, a workspace left: whatever is in hand goes too.
    void Disarm();
    /// A quick right click with a step under way (R§7.3): one step back, a
    /// chain ended. With none, a right click is the wheel's (§5.2).
    void StepBack();
    /// A step under way: a press held, a drawn body's points, a joint's
    /// holder named. The pointer is the tool's alone until it ends.
    bool Busy() const {
        return pressing_ || !steps_.points.empty() || Holding();
    }
    /// Joint's chain in hand, a holder named: unlike a drawing under way it
    /// leaves the handles and the gizmo their drags, and a joint's marker to
    /// the pick, which ends the chain (EDIT_MODE_PHYSICS_MODES_REDESIGN.md §5.2).
    bool Holding() const {
        return mode_ == Mode::Join && holder_.has_value();
    }
    /// No ghost this frame: the pointer is the pick's.
    void ClearGhosts() {
        ghosts_.clear();
        fieldGhost_.reset();
    }
    /// A drawn body waiting for its last step: what Enter finishes.
    bool Pending() const {
        return (mode_ == Mode::Body || mode_ == Mode::Force || mode_ == Mode::Collider) && !pressing_ &&
               !steps_.points.empty();
    }
    /// Enter (R§8.1): the step in hand taken where the pointer is, as a click.
    void Finish() {
        finish_ = true;
    }

    edit::PhysicsCreateForm& Form() {
        return form_;
    }
    /// *On bone* follows the primary bone or body, as Nodes' Parent follows
    /// the primary; the joint kind is the saved one.
    void SyncForm(const edit::EditSession& session);

    /// One frame while armed: the ghost, the hint, the clicks. True when the
    /// left button is the tool's this frame.
    bool Run(const Context& context);
    /// What to draw dim this frame.
    std::span<const GhostShape> Ghosts() const {
        return ghosts_;
    }
    /// The field being drawn, its frame in @p bone's: dim this frame.
    struct FieldGhost {
        edit::wem::ForceFieldPayload field;
        u32 bone = edit::wem::kInvalidNode;
    };
    const std::optional<FieldGhost>& ForceGhost() const {
        return fieldGhost_;
    }

private:
    /// The bone a click here names (R§7.3): a dot, a body's bone, the skin's,
    /// else the form's *On bone*.
    u32 BoneAt(const Context& context) const;
    /// @p point on the drag plane, snapped as the Transform group snaps.
    std::optional<Vector3f> OnPlane(const Context& context) const;
    /// The height step's point: along the plane's normal from the last point.
    std::optional<Vector3f> UpFrom(const Context& context) const;
    bool RunBody(const Context& context);
    bool RunJoin(const Context& context);
    bool RunForce(const Context& context);
    bool RunCollider(const Context& context);
    /// The fitted shape a click on @p bone would make, cached per bone, kind
    /// and generation: a fit reads the whole skin.
    const std::optional<edit::wem::PhysicsShape>& FittedGhost(const Context& context, u32 bone);
    /// The same under *Bone's vertices* (EDIT_MODE_PHYSICS_MODES_REDESIGN.md
    /// §5.3): the bone's own cloud fitted, none for a bone with no cloud.
    const std::optional<edit::wem::PhysicsShape>& BoneGhost(const Context& context, u32 bone);

    Mode mode_ = Mode::None;
    bool finish_ = false;
    edit::wem::PhysicsShapeKind kind_ = edit::wem::PhysicsShapeKind::Capsule;
    edit::wem::ForceKind forceKind_ = edit::wem::ForceKind::Radial;
    edit::wem::ForceVolume forceVolume_ = edit::wem::ForceVolume::Sphere;
    edit::ColliderShape collider_ = edit::ColliderShape::Capsule;
    edit::PhysicsCreateForm form_;
    u32 formPrimary_ = edit::wem::kInvalidNode;

    // A body drawn step by step: the press, the plane, the points so far.
    bool pressing_ = false;
    bool dragging_ = false;
    bool separate_ = false;
    /// This press draws the body step by step: *Free*, or a bone with no cloud.
    bool drawing_ = false;
    /// *Bone's vertices*: the fit the press took, which a drag thickens.
    std::optional<edit::wem::PhysicsShape> boneFit_;
    ImVec2 pressAt_{0, 0};
    u32 bone_ = edit::wem::kInvalidNode;
    Vector3f planeOrigin_{0, 0, 0};
    edit::PhysicsSteps steps_;

    // The Join pick's holder, when one is in hand.
    std::optional<edit::PhysicsPick> holder_;

    std::vector<GhostShape> ghosts_;
    std::optional<FieldGhost> fieldGhost_;
    struct Fitted {
        u32 bone = edit::wem::kInvalidNode;
        edit::wem::PhysicsShapeKind kind = edit::wem::PhysicsShapeKind::Capsule;
        u32 generation = ~0u;
        u64 session = 0;
        f32 influence = -1.0f;
        u32 hullPoints = 0;
        std::optional<edit::wem::PhysicsShape> shape;
    } fitted_, boneFitted_;
};

} // namespace whiteout::flakes
