#pragma once

// ============================================================================
// The Physics workspace's view half (WEM_PHYSICS_DESIGN.md §9,
// EDIT_MODE_PHYSICS_REDESIGN.md §5.2, §12, §25.3): the model's bodies, joints,
// cloth colliders, cages and force fields drawn as a wireframe the host builds
// from the document,
// moved by the gizmo, and a cage's pins painted with a brush. The picked
// joint's limits are handles to drag: its cone's rim, its twist's or its
// hinge's two ends. While the preview plays, a drag on a body pulls it
// instead, and each joint shows where its bone stands against its limits.
//
// What the pointer is over is decided in one order: a handle, a joint's
// diamond, a force field's ring, the nearest solid the ray meets, a bone's dot. A second click in
// place takes the next thing under the pointer; a drag on empty space is the
// editor's marquee; a double-click takes a chain. Every one goes through
// `CombineOf` into the session's one `PhysicsSelection`.
//
// The renderer's own physics overlay draws actor data, and the edit actor is
// a `toMdx` one that carries none, so this one reads the WEM buffer, onto the
// scene's lines, which the frame clears before the views (ui/viewer_frame.cpp).
// ============================================================================

#include "camera_project.h"
#include "edit/physics_create.h"
#include "edit/physics_edits.h"
#include "edit/physics_handles.h"
#include "edit/physics_wire.h"
#include "ui/drag_select.h"
#include "ui/services/physics_cloth_tool.h"
#include "ui/workspaces/physics/physics_create_tool.h"
#include "whiteout/flakes/types.h"

#include <imgui.h>

#include <optional>
#include <span>
#include <vector>

namespace whiteout::flakes {

struct UiContext;
class ElementOverlay;

namespace edit {
class EditSession;
}
namespace shots {
struct PhysicsShots;
}

class PhysicsOverlay {
public:
    PhysicsOverlay(UiContext& ctx, ElementOverlay& elements);

    void Build();
    /// Every frame Physics is not shown: the frame `Build` would have taken,
    /// and nothing in flight outliving the workspace.
    void StandDown();
    /// The status line at the view's foot, in Rig, Cloth and Test
    /// (EDIT_MODE_PHYSICS_MODES_REDESIGN.md §4): what a click, a drag and Enter
    /// do now -- the pointer's hint where there is one. After `Build`.
    void BuildStatus();

    /// The left button is the workspace's while the pointer is over the view.
    bool WantsMouse() const {
        return wantsMouse_;
    }
    /// A left drag of the overlay's own is in flight: the gizmo, a limit, a
    /// marquee, a pull or a pin stroke. The wheel waits for it (R§9.1).
    bool Dragging() const;
    /// What the pointer is over this frame, when anything.
    const std::optional<edit::PhysicsPick>& Hovered() const {
        return hovered_;
    }
    /// This frame's quick right click was the Create tool's step back, so it
    /// opens no wheel (R§9.1's third rule).
    bool TookRightClick() const {
        return tookRightClick_;
    }
    /// The overlay keeps its hands off the next click: the one that closed a
    /// wheel must not also pick.
    void BlockForFrame() {
        blocked_ = true;
    }

    /// The Create tab's tool, which the overlay runs while it is armed.
    PhysicsCreateTool& Create() {
        return create_;
    }
    const PhysicsCreateTool& Create() const {
        return create_;
    }
    /// Create ▸ Cloth's *Choose faces*, which the overlay runs while it is
    /// armed (EDIT_MODE_PHYSICS_CLOTH_DESIGN.md §4.2).
    ClothFaceTool& Faces() {
        return faces_;
    }
    /// What a plan would make or remove, drawn dim until it changes (R§8.1).
    void SetGhosts(std::vector<GhostShape> ghosts) {
        ghosts_ = std::move(ghosts);
    }

    /// This frame the points are bones (R§8.1): every bone and helper has a
    /// dot, and a click on a body picks its bone. Called before the overlay
    /// builds, every frame the Ragdoll tab shows.
    void PickPoints() {
        pointsAsked_ = true;
    }
    /// A list's row under the pointer, painted as a hover in the view this
    /// frame (R§6.5). Called before the overlay builds; each frame forgets it.
    void SetListHover(const edit::PhysicsPick& pick) {
        listHover_ = pick;
    }

    /// Delete: the picked records, as one entry.
    void DeletePicked();
    /// Z: the camera onto the selection, else onto every record.
    void FrameSelection();
    /// The camera onto @p picks' bones and records.
    void FramePicks(const edit::PhysicsSelection& picks);

private:
    /// Its shot scenarios (harness/shots/shots_physics.cpp), which read where
    /// a bone stood as the overlay last drew it.
    friend struct shots::PhysicsShots;

    /// A joint's diamond on screen (R§12.2).
    struct Diamond {
        u32 joint = 0;
        ImVec2 at;
    };
    /// One thing under the pointer, in the order R§5.2 ranks them.
    struct Candidate {
        edit::PhysicsPick pick;
        u32 shape = 0;
    };

    /// The frame's one-frame flags taken, and a gesture of another tab's
    /// dropped: first in every frame, shown or not.
    void StartFrame(const edit::EditSession* session);
    void StandDown(edit::EditSession* session);
    void Draw(edit::EditSession& session);
    bool RunGizmo(edit::EditSession& session, bool blocked);
    bool RunBrush(edit::EditSession& session, bool blocked);
    bool RunGrab(edit::EditSession& session, bool blocked);
    bool RunLimits(edit::EditSession& session, bool blocked);
    /// The primary shape's handles (R§12.4): its ends, its radius, a box's
    /// faces. A drag is one entry, and locks the body.
    bool RunShapes(edit::EditSession& session, bool blocked);
    void RunPick(edit::EditSession& session, bool blocked);
    /// The Create tool's frame, in place of the picks while it is armed.
    /// The Create tool, where it has the pointer: a step under way, or a
    /// click that `ClickWithTool` says makes. False leaves it to the pick.
    bool RunCreate(edit::EditSession& session, bool blocked);
    /// What a click with a tool lit would land on, for `ClickWithTool`.
    edit::ToolClickHits ToolHits(const edit::EditSession& session, ImVec2 mouse, u32 skinBone) const;
    /// *Choose faces*'s frame: its picks, and the pins and hang line the
    /// chosen faces would make.
    void RunChooseFaces(edit::EditSession& session, bool blocked);
    /// Faces' *By bone* (EDIT_MODE_PHYSICS_MODES_REDESIGN.md §6.4): with Alt
    /// down or *By bone* armed, a press on a bone or its skin that does not
    /// travel takes the faces it drives; a double-click its chain's. True
    /// while it has the button. A press that travels stays the camera's.
    bool RunFacesByBone(edit::EditSession& session, bool blocked);
    /// Collide's armed clicks (§6.4): *Fit on click* fits a capsule on a bone,
    /// *From bodies* makes a body's capsule or sphere a collider. A collider
    /// under the pointer stays the pick's. True when it has the pointer.
    bool RunClothCollide(edit::EditSession& session, bool blocked);
    /// The bone a click at @p mouse names: its dot, else the skin at rest.
    u32 BoneAt(edit::EditSession& session, ImVec2 mouse);
    /// The skin at rest, made again when the document moves.
    void RefreshSkin(const edit::EditSession& session);
    /// `clouds_`, counted again when the document or Influence moves.
    void RefreshClouds(const edit::EditSession& session);
    /// Body is lit under *Bone's vertices*: a dot shows only where a click
    /// has vertices to fit (§5.3).
    bool FitsBoneVertices(const edit::EditSession& session) const;
    /// A dot under the pointer that a lit tool, or *Fit on click*, makes on:
    /// it comes before the picked record's handles and gizmo, as a dot comes
    /// before a body it stands in (§5.2). The next bone's dot sits on the
    /// last body's handle or arrow as often as not.
    bool DotTakes(const edit::EditSession& session) const;
    /// Everything under @p mouse, best first: diamonds, then the solids the
    /// ray meets, then dots, each as the filter lets through. Dots on one spot
    /// put the bone nearer the root first, then the one moving more vertices.
    std::vector<Candidate> CandidatesAt(const edit::EditSession& session, ImVec2 mouse) const;
    /// What the marquee @p polygon (pixels) takes: a joint by its pivot, a
    /// bone by its dot, a body by any of its shapes' middles.
    std::vector<edit::PhysicsPick> InMarquee(const edit::EditSession& session, std::span<const ImVec2> polygon) const;
    /// The pointer's ray, model space.
    edit::PhysicsRay RayAt(ImVec2 mouse) const;
    void Line(const Vector3f& a, const Vector3f& b, u32 rgba);
    /// `Line`, as the wireframe's sink (edit/physics_wire).
    edit::wire::Sink Sink();
    /// A capsule from @p a to @p b, model space.
    void DrawCapsule(const Vector3f& a, const Vector3f& b, f32 radius, u32 rgba);
    /// @p shape on a node at @p node, model space.
    void DrawShape(const edit::wem::PhysicsShape& shape, const Matrix44f& node, u32 rgba);
    /// @p field's volume at @p frame (model space), and arrows for its push.
    void DrawField(const edit::wem::ForceFieldPayload& field, const Matrix44f& frame, u32 rgba);
    /// A line from @p a to @p b with a head at @p b.
    void Arrow(const Vector3f& a, const Vector3f& b, u32 rgba);
    void Circle(const Vector3f& centre, const Vector3f& u, const Vector3f& v, f32 radius, u32 rgba, f32 from = 0.0f,
                f32 to = 6.2831853f);
    /// The picked record's gizmo frame, model space, when it has one.
    std::optional<Matrix44f> GizmoFrameOf(const edit::EditSession& session) const;

    UiContext& ctx_;
    bool tookRightClick_ = false;
    bool pointsAsked_ = false;
    bool points_ = false;
    tools::CameraProjection camera_;
    Matrix44f toRender_ = Matrix44f::identity();
    /// Every node's frame, model space: the preview's, or at rest.
    std::vector<Matrix44f> frames_;
    /// Every drawn bone's dot on screen.
    struct NodeDot {
        u32 node = 0;
        ImVec2 at;
    };
    std::vector<NodeDot> nodeDots_;
    std::vector<Diamond> diamonds_;
    /// Every force field's ring on screen, by its node.
    struct FieldMark {
        u32 node = 0;
        ImVec2 at;
    };
    std::vector<FieldMark> fieldMarks_;
    /// The primary joint's limit handles on screen.
    struct Handle {
        enum class Limit : u8 { Lower, Upper, Cone } limit = Limit::Lower;
        u32 joint = 0;
        ImVec2 at;
    };
    std::vector<Handle> handles_;
    i32 hoveredHandle_ = -1;
    std::optional<edit::PhysicsPick> hovered_;
    std::optional<edit::PhysicsPick> listHover_;
    bool wantsMouse_ = false;
    bool blocked_ = false;
    u64 sessionSerial_ = 0;

    /// A click in place of the last one takes the next of what was under it.
    ImVec2 lastClick_{-1e9f, -1e9f};
    std::vector<Candidate> cycle_;
    usize cycleAt_ = 0;
    /// The marquee, from a press on empty space.
    ui::DragSelect drag_;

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

    /// A handle of the primary shape (`edit::ShapeHandleSpots`), on screen.
    struct ShapeHandle : edit::ShapeHandleSpot {
        ImVec2 screen{0, 0};
    };
    /// Which handle the pointer is on, of the shape's and the limits' alike
    /// (`edit::HandleAt`).
    edit::HandleHit HandleUnder(bool blocked) const;
    std::vector<ShapeHandle> shapeHandles_;
    i32 hoveredShape_ = -1;
    bool shaping_ = false;
    ShapeHandle shapeHandle_;
    edit::PhysicsState shapeBefore_;
    edit::wem::PhysicsShape shapeStart_;
    u32 shapeBody_ = 0;
    u32 shapeIndex_ = 0;

    /// The Test or Simulate posed the frames: joints show their bones, not
    /// handles, and nothing is edited.
    bool live_ = false;

    PhysicsCreateTool create_;
    ClothFaceTool faces_;
    std::vector<GhostShape> ghosts_;
    /// The skin at rest, for the Create tool's pick, per edit generation.
    edit::RestSkin skin_;
    u32 skinGeneration_ = ~0u;
    u64 skinSession_ = 0;
    /// Each node's `CloudSizes` at the view's Influence, per edit generation:
    /// which dots *Bone's vertices* shows, and which of two on one spot leads.
    std::vector<u32> clouds_;
    u32 cloudGeneration_ = ~0u;
    u64 cloudSession_ = 0;
    f32 cloudInfluence_ = -1.0f;

    /// A by-bone press in flight: where, on which bone, and whether it was a
    /// double-click's.
    bool bonePress_ = false;
    ImVec2 bonePressAt_{0, 0};
    u32 bonePressed_ = 0;
    bool boneTwice_ = false;

    /// A pin stroke in flight.
    bool stroking_ = false;
    edit::PhysicsState strokeBefore_;

    /// The preview's pull: the node, and the depth its plane stands at.
    bool grabbing_ = false;
    u32 grabNode_ = 0;
    Vector3f grabPoint_{0, 0, 0};
};

} // namespace whiteout::flakes
