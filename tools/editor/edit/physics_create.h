#pragma once

// ============================================================================
// The Physics workspace's Create tab (EDIT_MODE_PHYSICS_REDESIGN.md §7): a
// body of any of the six kinds, fitted to a bone's skin by a click or drawn by
// a drag; a second shape on a body; a joint between two picks; *Join the N
// selected*; and the six setups. Each verb is one journal entry.
//
// Device-free: the clicks, the ghost and the rubber band are the view's
// (ui/physics_create_tool), and physics_create_test drives exactly what they
// call.
// ============================================================================

#include "edit/physics_edits.h"
#include "edit/physics_select.h"
#include "edit/physics_tune.h"
#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/geometry/bvh.h>

#include <array>
#include <optional>
#include <string>
#include <span>
#include <vector>

namespace whiteout::flakes::edit {

/// Where a joint the Create tab makes stands (§7.4).
enum class JoinPivot : u8 { Child, Parent, Contact, Count };

/// The row's start on model @p model: a new ragdoll starting on death where
/// there are no bodies; the On-death ragdoll where there is one, as the rule
/// before the row chose; else a new one starting on death.
PhysicsJoinTarget DefaultJoinTarget(const wem::Document& document, u32 model);
/// What the row shows: @p chosen, while the ragdoll it names is there; else
/// the row's start.
PhysicsJoinTarget JoinTargetOf(const wem::Document& document, u32 model,
                               const std::optional<PhysicsJoinTarget>& chosen);
/// After an entry under *New ragdoll*: the row names the ragdoll @p made
/// holds, so the next body goes in it too.
void NoteMadeRig(const wem::Document& document, u32 model, std::span<const u32> made,
                 std::optional<PhysicsJoinTarget>& chosen);

/// The Create tab's form (§7.2, §7.4): what a new body starts as and how it
/// joins.
struct PhysicsCreateForm {
    /// *On bone*: where a click that names no bone puts the body.
    u32 bone = wem::kInvalidNode;
    u32 material = 4; ///< A StarCraft II preset: Flesh.
    BodyState state = BodyState::Dynamic;
    /// *Join to the body above*, and as what: none is *By role*.
    bool join = true;
    std::optional<wem::JointKind> jointKind;
    u32 hullPoints = 8;
    RangePreset range = RangePreset::Normal;
    JoinPivot pivot = JoinPivot::Child;
    bool collide = false;
    /// What a ragdoll a join starts is named (§7.5).
    std::string rigName = "Ragdoll";
    /// A join on a bone with no body fits it one (*Fit to the skin*); off, as
    /// when drawing by hand, such a bone is refused (§24.3).
    bool fitBare = true;
    /// Which ragdoll what is made goes in. A verb that makes a new one names
    /// it here as it does, so the rest of that entry goes in the same one.
    PhysicsJoinTarget target;
};

/// What one step of a drawn body measures (§7.3), in the order they come.
enum class PhysicsStep : u8 {
    Centre, ///< A sphere's or a cylinder's middle: the press.
    End,    ///< One end of a capsule's axis.
    Corner, ///< A box's base, one corner: the press; the next is the other.
    Radius, ///< Out from the centre, or the capsule's axis.
    Height, ///< Up from the base, along the drag plane's normal.
};

/// @p kind's steps; none for a mesh, which a click alone fits. A hull is
/// drawn as a box is, and shaped by its points after.
std::span<const PhysicsStep> StepsOf(wem::PhysicsShapeKind kind);

/// A drawn body's points, model space, one per step so far, and the drag
/// plane's normal they were measured against.
struct PhysicsSteps {
    std::vector<Vector3f> points;
    Vector3f normal{0, 0, 1};
};

/// The shape @p steps draw on @p bone: a sphere from its centre out to the
/// second point, a capsule from end to end as thick as the third point stands
/// off it, a box over its base corners as high as the third point stands up,
/// a cylinder round its centre as tall, a hull the box's eight corners. Empty
/// when @p steps is short. No size is under a hundredth of @p unit, a Warcraft
/// III unit in the document's (`EditSize`).
std::optional<wem::PhysicsShape> ShapeFromSteps(const wem::NodeTree& tree, u32 bone, wem::PhysicsShapeKind kind,
                                                const PhysicsSteps& steps, f32 unit = 1.0f);

/// What Create ▸ Collider draws (EDIT_MODE_PHYSICS_CLOTH_DESIGN.md §7).
enum class ColliderShape : u8 { Capsule, Sphere, Plane };

/// @p shape's steps: a capsule's and a sphere's are a body's; a plane is its
/// middle, then the point it faces.
std::span<const PhysicsStep> StepsOf(ColliderShape shape);
/// @p shape's catalog key: the word the panel and the pointer's hint use.
const char* ColliderShapeKey(ColliderShape shape);

/// The cloth collider @p steps draw on @p bone (the model root when none), in
/// its frame. Empty when @p steps is short. @p unit as `ShapeFromSteps`'s.
std::optional<wem::ClothCollider> ColliderFromSteps(const wem::NodeTree& tree, u32 bone, ColliderShape shape,
                                                    const PhysicsSteps& steps, f32 unit = 1.0f);

/// Create ▸ Collider: @p collider added, and offered to every cloth as a new
/// collider is. @p made receives its id.
PhysicsEdit AddCollider(wem::Document& document, u32 model, const wem::ClothCollider& collider,
                        std::vector<u32>* made);

/// The shape *Add body* fits on @p bone: its share of the skin, as the bone
/// would have it with a body of its own. What the Create tool's ghost shows.
wem::PhysicsShape FittedShape(const wem::Model& model, u32 bone, wem::PhysicsShapeKind kind, u32 hullPoints);

/// A @p kind body on @p bone fitted to its skin (§7.3): a shape added to the
/// bone's body when it has one and @p separate is off, else a new body with
/// the form's material and state, joined to the body above when the form says
/// so. @p made receives the new records' ids, the body's first.
PhysicsEdit AddBody(wem::Document& document, u32 model, u32 bone, wem::PhysicsShapeKind kind,
                    const PhysicsCreateForm& form, bool separate, std::vector<u32>* made);
/// The same, with the shape @p steps drew.
PhysicsEdit BodyFromSteps(wem::Document& document, u32 model, u32 bone, wem::PhysicsShapeKind kind,
                          const PhysicsSteps& steps, const PhysicsCreateForm& form, bool separate,
                          std::vector<u32>* made);
/// The same, fitted to @p vertices (model space): *From mesh selection*.
PhysicsEdit BodyFromMesh(wem::Document& document, u32 model, u32 bone, wem::PhysicsShapeKind kind,
                         std::span<const Vector3f> vertices, const PhysicsCreateForm& form, bool separate,
                         std::vector<u32>* made);
/// The same, with @p shape (in @p bone's frame) as given: a body made by hand,
/// to the number, as an agent states one.
PhysicsEdit BodyFromShape(wem::Document& document, u32 model, u32 bone, wem::PhysicsShape shape,
                          const PhysicsCreateForm& form, bool separate, std::vector<u32>* made);
/// How much of @p body's bone's skin -- shared out as *Add body* shares it --
/// lies inside its shapes at rest, 0 to 1; @p points receives how many points
/// that is a share of.
f32 SkinShare(const wem::Model& model, const wem::PhysicsBody& body, u32* points = nullptr);
/// A @p kind body on each of @p bones that has none, parents first, each
/// joined as the form says: *Add body* on a selection, one entry.
PhysicsEdit AddBodiesAs(wem::Document& document, u32 model, std::span<const u32> bones, wem::PhysicsShapeKind kind,
                        const PhysicsCreateForm& form, std::vector<u32>* made);
/// Point @p point of body @p body's hull @p shape taken out (§24.2). Refused
/// below four points, which a hull needs.
PhysicsEdit RemoveHullPoint(wem::Document& document, u32 model, u32 body, u32 shape, u32 point);
/// *Add mesh selection* (§7.2): @p vertices (model space) added to body
/// @p body's hull or mesh @p shape, the hull taken again within @p hullPoints.
PhysicsEdit AddMeshPoints(wem::Document& document, u32 model, u32 body, u32 shape,
                          std::span<const Vector3f> vertices, u32 hullPoints);
/// A fitted @p kind shape added to body @p body: *Add shape*.
PhysicsEdit AddShape(wem::Document& document, u32 model, u32 body, wem::PhysicsShapeKind kind, u32 hullPoints = 8);
/// Shape @p shape of body @p body made a @p kind where it stands, roughly its
/// size: *Change to* (§13.2).
PhysicsEdit ChangeShape(wem::Document& document, u32 model, u32 body, u32 shape, wem::PhysicsShapeKind kind,
                        u32 hullPoints = 8);
/// Shape @p shape taken off body @p body; a body keeps its last one.
PhysicsEdit RemoveShape(wem::Document& document, u32 model, u32 body, u32 shape);
/// Shape @p shape of body @p body fitted again to its bone's skin in its own
/// kind, the others left: *Fit* on one shape. The body goes back to the
/// fitter, unlocked (§8.7).
PhysicsEdit RefitShape(wem::Document& document, u32 model, u32 body, u32 shape, u32 hullPoints = 8);
/// The shape @p kind fitted to @p bone's own cloud (`BoneCloud`): what the
/// Body tool places under *Bone's vertices*, and its ghost. Empty for a bone
/// with no cloud at @p influence.
std::optional<wem::PhysicsShape> BoneShape(const wem::Model& model, u32 bone, wem::PhysicsShapeKind kind,
                                           f32 influence, u32 hullPoints = 8);
/// *Fit ▸ To the bone's vertices* (EDIT_MODE_PHYSICS_MODES_REDESIGN.md §5.3):
/// each shape of each of @p bodies fitted again in its own kind to its bone's
/// cloud, joints left alone. A body with no cloud is left as it is.
PhysicsEdit RefitToBones(wem::Document& document, u32 model, std::span<const u32> bodies, f32 influence,
                         u32 hullPoints = 8);
/// @p shape as thick as @p thickness, in its own units: a capsule's, a
/// cylinder's and a sphere's radius, a box's two shorter half-widths. A hull
/// and a mesh have no thickness to set.
wem::PhysicsShape WithThickness(wem::PhysicsShape shape, f32 thickness);
/// *Bone's vertices* (§5.3): a @p kind body on each of @p bones that has none,
/// fitted to its own cloud, @p thickness setting it where above 0; parents
/// first, each joined and put in a ragdoll as @p form says. One entry; a bone
/// with no cloud at @p influence is left.
PhysicsEdit AddBoneBodies(wem::Document& document, u32 model, std::span<const u32> bones, wem::PhysicsShapeKind kind,
                          f32 influence, f32 thickness, const PhysicsCreateForm& form, std::vector<u32>* made);
// Each of the three before *Fit* is a hand edit, and locks the body.

/// How many of @p picks *Join the N selected* takes: its bones and bodies.
u32 JoinableCount(std::span<const PhysicsPick> picks);
/// Why @p a and @p b cannot be joined, as a catalog key; null when they can.
const char* CanJoin(const wem::Document& document, u32 model, const PhysicsPick& a, const PhysicsPick& b,
                    bool fitBare = true);
/// A joint between @p a and @p b (§7.5), each a bone or a body; a bone with no
/// body gets a fitted one in the same entry. The one higher in the tree
/// holds; when neither is above the other, @p a does. A pair already joined
/// takes the form's kind. Its pivot, range and collision are the form's.
///
/// Every joint made by hand here -- this, *Join the N selected*, and a body
/// the form joins to the one above -- also puts the pair in a ragdoll: the
/// one either is in, else the one the form's target names (`PhysicsJoinTarget`;
/// under Auto the model's On-death one, else a new one named as the form says,
/// starting on death). So a ragdoll built a bone at a time is one the Ragdoll
/// tab and every export see.
PhysicsEdit JoinBodies(wem::Document& document, u32 model, const PhysicsPick& a, const PhysicsPick& b,
                       const PhysicsCreateForm& form, std::vector<u32>* made);
/// *Join the N selected* (§7.4): the selected bones and bodies in tree order,
/// each joined to its nearest selected ancestor, else to its nearest bodied
/// one; a bone with no body fitted one first; a pair already joined retyped.
PhysicsEdit JoinSelected(wem::Document& document, u32 model, std::span<const PhysicsPick> picks,
                         const PhysicsCreateForm& form, std::vector<u32>* made);

/// The Create tab's kinds in its order (§7.2, §7.4), which the wheel keeps.
inline constexpr std::array<wem::PhysicsShapeKind, 6> kCreateBodyKinds = {
    wem::PhysicsShapeKind::Sphere,   wem::PhysicsShapeKind::Capsule,    wem::PhysicsShapeKind::Box,
    wem::PhysicsShapeKind::Cylinder, wem::PhysicsShapeKind::ConvexHull, wem::PhysicsShapeKind::TriangleMesh,
};
inline constexpr std::array<wem::JointKind, 6> kCreateJointKinds = {
    wem::JointKind::ConeTwist, wem::JointKind::Revolute,  wem::JointKind::Spherical,
    wem::JointKind::Weld,      wem::JointKind::Prismatic, wem::JointKind::Distance,
};

/// §7.6's setups.
enum class SetupKind : u8 { HingedPart, HangingChain, SwingingProp, WeldedProp, Debris, StaticCollider, Count };

/// @p kind's name key, which is also the rig a setup of its own is named;
/// `<key>.tip` says what it makes.
inline const char* SetupKindKey(SetupKind kind) {
    switch (kind) {
    case SetupKind::HingedPart:
        return "physics.setup.hinged_part";
    case SetupKind::HangingChain:
        return "physics.setup.hanging_chain";
    case SetupKind::SwingingProp:
        return "physics.setup.swinging_prop";
    case SetupKind::WeldedProp:
        return "physics.setup.welded_prop";
    case SetupKind::Debris:
        return "physics.setup.debris";
    default:
        return "physics.setup.static_collider";
    }
}

/// @p kind over @p bones, one entry. A chain or a hinged part with nothing
/// above to hang from hangs from an anchor: a small sphere that follows the
/// animation, on the parent bone. Under a ragdoll the form's target names, the
/// bodies go in that one and hang only from a holder in it; under Auto they
/// join the ragdoll their holder is in, else an On-death setup the On-death
/// rig, else a new rig named @p rigName. A static collider joins none.
PhysicsEdit MakeSetup(wem::Document& document, u32 model, std::span<const u32> bones, SetupKind kind,
                      const PhysicsCreateForm& form, const char* rigName, std::vector<u32>* made);

/// The bone body @p body would hang from by an anchor
/// (EDIT_MODE_PHYSICS_MODES_REDESIGN.md §5.5), or `kInvalidNode` when it needs
/// none: one is needed where the body simulates all the time (its ragdoll
/// starts Always), nothing holds it, no bone above it has a body in its
/// ragdoll, and its bone has a parent.
u32 NeedsAnchor(const wem::Document& document, u32 model, u32 body);
/// Body @p body hung from an anchor, one entry: what the Hanging chain setup
/// hangs its first link from -- a small sphere on the parent bone that follows
/// the animation, reused when the parent already carries one -- and a
/// cone-twist to it, ranged and colliding as @p form says. Nothing where
/// `NeedsAnchor` says none.
PhysicsEdit AnchorBody(wem::Document& document, u32 model, u32 body, const PhysicsCreateForm& form,
                       std::vector<u32>* made);

/// The model's skin at rest as one triangle tree: what a click on the skin
/// names a bone by (§7.3). Built once per edit generation by its owner.
class RestSkin {
public:
    void Build(const wem::Model& model);
    bool Empty() const {
        return bvh_.empty();
    }
    /// The bone @p ray names on the skin: the heaviest bone of the corner
    /// nearest where it hits, a Twist or Pad bone taken to its limb
    /// (`LimbBones`), so a tail's skin names the tail
    /// (EDIT_MODE_PHYSICS_MODES_PLAN.md P7). `kInvalidNode` for a miss. @p at
    /// receives where it hit, model space.
    u32 BoneAt(const PhysicsRay& ray, Vector3f* at = nullptr) const;

private:
    wem::geom::TriangleBvh bvh_;
    std::vector<Vector3f> positions_;
    std::vector<u32> indices_;
    /// Per position, the bone it names, already taken to its limb.
    std::vector<u32> bones_;
};


} // namespace whiteout::flakes::edit
