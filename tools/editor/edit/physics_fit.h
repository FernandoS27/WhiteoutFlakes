#pragma once

// ============================================================================
// How the Physics workspace fits a body to the skin and a joint to the rig
// (WEM_PHYSICS_DESIGN.md §9.1, EDIT_MODE_PHYSICS_REDESIGN.md §8.8): the figure
// the rig describes, the skin each link covers, the shape over it, and the
// kind, frame and range a joint between two links takes.
//
// Every verb that makes or refits a body reads this, so there is one fit.
// Device-free, as physics_edits.h is.
// ============================================================================

#include "edit/physics_edits.h"
#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/document.h>
#include <whiteout/models/wem/physics/physics.h>

#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace whiteout::flakes::edit::fit {

// ---- Frames ------------------------------------------------------------------

Vector3f Origin(const Matrix44f& m);
/// @p p through the row-vector matrix @p m.
Vector3f Through(const Matrix44f& m, const Vector3f& p);
bool Live(const wem::NodeTree& tree, u32 node);
Matrix44f NodeFrame(const wem::NodeTree& tree, u32 node);
/// @p v turned by @p m, its translation left out.
Vector3f TurnOf(const Matrix44f& m, const Vector3f& v);
/// A frame at @p origin whose +Z runs along @p along: the axis a cone-twist
/// twists about and a capsule lies along.
Matrix44f FrameAlong(const Vector3f& origin, const Vector3f& along);
/// A frame at @p origin whose +Z is @p z and whose +X is @p toward made square
/// to it: a hinge's, with its angle 0 along the bone.
Matrix44f FrameAbout(const Vector3f& origin, const Vector3f& z, const Vector3f& toward);
/// The mean of @p frame's row lengths: how much its node scales a radius.
f32 ScaleOf(const Matrix44f& frame);
/// Where @p node stands at rest, model space.
Vector3f PivotOf(const wem::NodeTree& tree, u32 node);
/// How many parents stand above @p node.
u32 DepthOf(const wem::NodeTree& tree, u32 node);
/// @p nodes ordered parents first.
std::vector<u32> ParentsFirst(const wem::NodeTree& tree, std::vector<u32> nodes);
/// @p node's first live child's origin, when it has one away from its own.
std::optional<Vector3f> ChildOrigin(const wem::NodeTree& tree, u32 node);
/// The direction @p points spread furthest along, by power iteration on their
/// scatter.
Vector3f PrincipalAxis(std::span<const Vector3f> points);
Vector3f MeanOf(std::span<const Vector3f> points);

// ---- The figure --------------------------------------------------------------

/// Whether a node of @p role is part of a ragdoll's chain. A clavicle is, but
/// folds into the chest (§9.1).
bool RagdollRole(wem::RigRole role);
/// How well a node of @p child's role continues a chain at one of @p
/// parent's: 0 best, -1 not at all.
int ChainRank(wem::RigRole parent, wem::RigRole child);

/// Each vertex's heaviest bone, with its model-space position.
struct SkinPoint {
    u32 bone = wem::kInvalidNode;
    Vector3f at{0, 0, 0};
};

std::vector<SkinPoint> SkinPoints(const wem::Model& model);

/// A passenger's limb: its nearest ancestor that is no passenger. A passenger
/// is a Twist or Pad bone, or a classic model's mesh piece -- a bone with no
/// role and no bone under it, hung from a helper the rig names, as the classic
/// Footman's skeleton of helpers carries its skin. Any other bone is its own.
u32 LimbBoneOf(const wem::NodeTree& tree, u32 node);
/// Every node's limb as the skin reads it: `LimbBoneOf`, and an offset joint's.
/// A bone the rig names that is no vertex's heaviest, with one bone or helper
/// under it and that of no role, has its skin carried by it (a Reforged head:
/// bone_head over hd_anim_bind_jnt). A head with skin of its own and a
/// ponytail as its only child keeps the ponytail apart.
std::vector<u32> LimbBones(const wem::Model& model);
/// The rest positions of the vertices drawn at rest that take at least
/// @p influence of their weight from @p bone and the nodes whose limb it is
/// (`LimbBones`; EDIT_MODE_PHYSICS_MODES_REDESIGN.md §5.3): the bone's own
/// cloud, which no other body changes. A share counts from @p influence less
/// a rounding's worth, so a classic model's quarter shares count at a quarter.
std::vector<Vector3f> BoneCloud(const wem::Model& model, u32 bone, f32 influence);
/// `BoneCloud(model, n, influence).size()` for every node, in one pass: where
/// a click under *Bone's vertices* has a body to fit, a passenger's none.
std::vector<u32> CloudSizes(const wem::Model& model, f32 influence);

/// The figure a model's rig describes (§9.1), worked out once per verb.
struct Figure {
    explicit Figure(const wem::Model& source);

    wem::RigRole Role(u32 node) const {
        return tree.nodes[node].rig.role;
    }
    /// The node that continues @p node's chain: the best-ranked figure node
    /// first met below it, twist bones and pads passed through.
    u32 ChainChild(u32 node) const;
    /// Where @p node's bone points to: its chain child, else its first child.
    std::optional<Vector3f> Toward(u32 node) const;

    const wem::Model& model;
    const wem::NodeTree& tree;
    std::vector<SkinPoint> skin;
    /// Per node, whether it is part of the figure: a chain role, and skin of
    /// its own or a figure node below. A marker the detector gave a limb's
    /// role (a knee reference, another game's physics bone) is not.
    std::vector<u8> figure;
    /// Per node, the nearest figure node above it, or `kInvalidNode`.
    std::vector<u32> above;
    /// The figure's largest extent: what a short link is short of.
    f32 height = 1.0f;
};

/// Per node, whose body its skin goes to (§9.1): the nearest node at or above
/// it that @p linked marks. A Prop met first, or no such node at all, leaves
/// the skin to `stray`: that Prop, or the root the walk reached. A Pad's is
/// no one's: a pauldron would make a ball of the chest.
struct Owners {
    std::vector<u32> link;
    std::vector<u32> stray;
};

Owners OwnersOf(const wem::NodeTree& tree, std::span<const u8> linked);
/// Per node, the vertices whose heaviest bone @p owner hands to it.
std::vector<std::vector<Vector3f>> CloudsOf(const Figure& figure, std::span<const u32> owner);
/// The nodes that carry a body, one byte each, and @p more beside them.
std::vector<u8> Bodied(const wem::Model& model, std::span<const u32> more);

// ---- Bodies ------------------------------------------------------------------

/// A capsule in model space: its two cap centres and its radius.
struct Capsule {
    Vector3f a;
    Vector3f b;
    f32 radius = 0.0f;
};

/// The capsule over @p cloud: along the bone from @p origin to @p toward, or
/// the way the cloud spreads, through the cloud's middle and as thick as
/// @p tightness of it lies, so a pauldron or a plume does not blow it up; then
/// @p thickness times that. A flat cloud -- a wing's membrane -- is as thick
/// as its thin side, not as wide as it spreads. With no cloud, the bone's
/// length at three twentieths of it thick. @p unit is a Warcraft III unit in
/// the document's (`EditSize`): what its floors and fallback are stated in.
Capsule FitCapsule(const Vector3f& origin, std::span<const Vector3f> cloud, std::optional<Vector3f> toward,
                   f32 tightness = 0.75f, f32 thickness = 1.0f, f32 unit = 1.0f);
/// @p capsule on @p node, stated by its ends in the node's frame.
wem::PhysicsShape CapsuleShape(const wem::NodeTree& tree, u32 node, const Capsule& capsule);

/// How tightly a fit hugs its cloud (§8.8, a ragdoll's recipe).
struct FitParams {
    f32 tightness = 0.75f; ///< The share of the cloud a fit covers.
    f32 thickness = 1.0f;  ///< Scales every radius and cross-section.
    u32 hullPoints = 8;    ///< A hull's budget.
    f32 unit = 1.0f;       ///< A Warcraft III unit in the document's (`EditSize`).
};

/// A @p kind shape over @p cloud on @p node (§8.8), in the node's frame, as
/// `FitCapsule` runs: a capsule is `FitCapsule`'s; a sphere sits at its middle
/// as far out as the tightness share of the cloud; a box runs along the bone
/// with the cloud's principal axes across it (`geom::FitOrientedBox`); a
/// cylinder is the capsule's axis and radius over the whole cloud; a hull the
/// cloud's within its budget (`geom::HullWithin`); a mesh that hull's faces.
wem::PhysicsShape FitShape(wem::PhysicsShapeKind kind, const wem::NodeTree& tree, u32 node,
                           std::span<const Vector3f> cloud, std::optional<Vector3f> toward, const FitParams& params);

/// @p shape made a @p kind where it stands (§13.2): its centre and axis kept,
/// and roughly its size -- a capsule's radius as a cylinder's, the cylinder as
/// long as the capsule and its caps; a sphere as wide as the largest
/// half-size; a box over the old shape; a hull or a mesh over its surface,
/// within @p hullPoints. Material and flags stay.
wem::PhysicsShape ChangeShapeKind(const wem::PhysicsShape& shape, wem::PhysicsShapeKind kind, u32 hullPoints = 8);

/// @p shape's own frame, in its node's frame, and its half-size along each
/// of that frame's axes: what *Change to* and the gizmo read a shape by.
std::pair<Matrix44f, Vector3f> ShapeFrame(const wem::PhysicsShape& shape);

/// @p body's mass at rest: each shape's volume by its density. A mesh has
/// none: no game weighs one.
f32 MassOf(const wem::NodeTree& tree, const wem::PhysicsBody& body);
/// @p shape's volume on @p node at rest, as `MassOf` weighs it.
f32 VolumeOf(const wem::NodeTree& tree, u32 node, const wem::PhysicsShape& shape);
/// Whether @p point (model space) lies inside shape @p shape of @p body at
/// rest, by its kind; a hull or a mesh by its box (`ShapeFrame`).
bool ShapeContains(const wem::Model& model, const wem::PhysicsBody& body, u32 shape, const Vector3f& point);
wem::PhysicsBody NewBody(wem::PhysicsSet& physics, u32 node, wem::PhysicsShape shape);
/// The body on the nearest ancestor of @p node that carries one.
const wem::PhysicsBody* AncestorBody(const wem::Model& model, u32 node);

// ---- Joints ------------------------------------------------------------------

bool Joined(const wem::PhysicsSet& physics, u32 a, u32 b);
/// @p frame restated in @p a's and @p b's node frames: the joint's two
/// frames, which meet at rest.
void PlaceJoint(wem::PhysicsJoint& joint, const wem::NodeTree& tree, const Matrix44f& frame, u32 a, u32 b);
/// The way @p body's first capsule runs in model space, else @p node's bone.
Vector3f AlongBody(const wem::Model& model, const wem::PhysicsBody& body);
/// Where @p child's bone runs from its joint: to its chain child, else along
/// its body, turned away from @p parent's.
Vector3f BoneOut(const Figure& figure, const wem::PhysicsBody& parent, const wem::PhysicsBody& child);

constexpr f32 kDegree = 0.017453293f;

/// A hinge at @p child's joint: its axis and its range, radians from rest.
struct Hinge {
    Vector3f axis{0, 0, 1};
    f32 lower = 0.0f;
    f32 upper = 0.0f;
};

/// The hinge a knee or an elbow bends about (§9.1). A bone's skin joint names
/// it when it bends; else the rest pose's bend, which the animation bends
/// further; else a leg's lower bone swings back and an arm's forward (+X is
/// the figure's front). It opens as far as straight and closes to 150°.
Hinge HingeOf(const Figure& figure, u32 parentNode, u32 childNode, const Vector3f& out);
/// How far @p childNode's bone is bent at rest off @p parentNode's, radians:
/// what a hinge's range counts from straight by. 0 under 8° and where the
/// bone's skin joint names the hinge itself.
f32 RestBend(const Figure& figure, u32 parentNode, u32 childNode, const Vector3f& out);
/// A cone-twist's swing and twist for a joint whose child has @p role.
std::pair<f32, f32> ConeTwistFor(wem::RigRole role, wem::RigLimb limb);
/// @p joint's kind, frame and range as the rig says a figure moves (§9.1),
/// at @p at (model space): a knee or an elbow a hinge, everything else a
/// cone-twist along the bone, a prop welded. Its id, bodies, friction and
/// motor stay.
void ShapeJoint(wem::PhysicsJoint& joint, const Figure& figure, const wem::PhysicsBody& parent,
                const wem::PhysicsBody& child, wem::JointKind kind, const Vector3f& at);
/// The kind the rig gives the joint above a node of @p role.
wem::JointKind KindFor(wem::RigRole role);
/// A new joint hanging @p child from @p parent at the child's node, shaped as
/// the rig says.
wem::PhysicsJoint JointFor(wem::PhysicsSet& physics, const Figure& figure, const wem::PhysicsBody& parent,
                           const wem::PhysicsBody& child);
/// Where @p joint stands at rest, model space.
Vector3f JointOrigin(const wem::Model& model, const wem::PhysicsJoint& joint);

/// The closest points of segments @p p0 - @p p1 and @p q0 - @p q1.
std::pair<Vector3f, Vector3f> Closest(const Vector3f& p0, const Vector3f& p1, const Vector3f& q0, const Vector3f& q1);
/// @p body's first shape as a segment, model space at rest: a capsule's ends,
/// else its middle twice.
std::pair<Vector3f, Vector3f> AxisOf(const wem::Model& model, const wem::PhysicsBody& body);
/// The point midway between the closest points of @p a's and @p b's first
/// shapes, model space at rest: *Pivot at contact*.
Vector3f ContactPoint(const wem::Model& model, const wem::PhysicsBody& a, const wem::PhysicsBody& b);

} // namespace whiteout::flakes::edit::fit
