#pragma once

// ============================================================================
// Creating a node the way 3ds Max creates an object (EDIT_MODE_DESIGN.md
// §11.9): pick a type, click in the view to place it, then size it one step at
// a time — each step closed by a left click, the whole node taken back by a
// right one.
//
// This half is the arithmetic, and it is device-free: which types exist and
// under which category, the steps each takes, the node each starts as, and
// what a pointer ray means to each step. The clicks, the drawing and the
// journal are the viewport's (ui/services/node_create_tool.h), so node_create_test
// drives exactly what a click does.
//
// Every value here is in the DOCUMENT's space. A ray arrives there already;
// turning a pixel into one is the viewport's job, through the same
// `DocumentToRender` every marker is drawn with (§6).
// ============================================================================

#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/nodes/tree.h>
#include <whiteout/models/wem/profile.h>

#include <span>
#include <string>
#include <vector>

namespace whiteout::models::wem {
struct Model; // model.h
}

namespace whiteout::flakes::edit {

namespace wem = ::whiteout::models::wem;

/// The shape around a hit test's record (`CollisionShapeDesc::sc2`), filled
/// as the import fills it: what Create and a size handle write after the record.
void MirrorHitTest(wem::CollisionShapeDesc& shape);

/// The Create tab's groups, in the order it shows them.
enum class CreateCategory : u8 { Skeleton, InGame, Scene, Collision, Effects, Count };

/// One button on the Create tab. A type rather than a `NodeKind`: a collider
/// is three of them, and a light is one of its four kinds.
enum class CreateTool : u8 {
    Bone,
    Helper,
    Attachment,
    Event,
    OmniLight,
    SpotLight,        ///< A `LITE` of type 2: a cone down its node's -Z.
    DirectionalLight, ///< A `LITE` of type 0, down its node's -Z.
    Camera,
    Box,
    Sphere,
    Cylinder,
    Particle,  ///< `PREM`.
    Particle2, ///< `PRE2`.
    Ribbon,    ///< `RIBB`.
    Corn,      ///< `CORN`: a PopcornFX emitter.
    FaceFx,    ///< `FAFX`: the FaceFX actor the model names.
    Sc2Particle,     ///< `PAR_`: StarCraft II's particle system.
    Sc2Ribbon,       ///< `RIB_`.
    Sc2SplineRibbon, ///< `RIB_` with one `SRIB`, and the end point it bends to.
    ForceField,      ///< `FOR_`.
    VertexWarp,      ///< `WRP_`.
    HitTest,         ///< `SSGS`: a collision shape the game hits with, fuzzy.
    Projector,       ///< `PROJ`: a decal cast from its bone through a material.
    Count
};

CreateCategory CategoryOf(CreateTool tool);
wem::NodeKind KindOf(CreateTool tool);

/// Whether the Create tab offers @p tool for @p profile — `CreatableNodeKind`
/// on the kind it makes, but for StarCraft II's hit test, which is a
/// collision shape only those games make, and its spot and directional
/// lights, which only those games' files are offered with.
bool ToolOffered(wem::ProfileId profile, CreateTool tool);

/// What one step of a creation measures. Every length is in model units.
enum class CreateStep : u8 {
    Place,  ///< The node: the pointer on the construction plane.
    Base,   ///< A box's base, corner to corner in the construction plane.
    Plane,  ///< A `PRE2`'s emission area, corner to corner: length X, width Y.
    Radius, ///< A sphere's, a cylinder's, a force field's.
    Height, ///< A box's or a cylinder's, along the construction plane's normal.
    /// A ribbon's, out from its node the same either side: a Warcraft III
    /// one's height above and below, a StarCraft II one's width.
    Span,
    End, ///< A spline ribbon's end point: the pointer on the construction plane.
};

/// @p tool's steps, `Place` first. A bone has that one step, repeated: each
/// click adds a joint under the last (the viewport's chain). A StarCraft II
/// system's are its @p shape's (EDIT_MODE_SC2_EFFECTS_DESIGN.md §16.3): a
/// point a click, a sphere or disc its middle and reach, a cylinder those and
/// its height, a box a corner, the other corner and its height, a plane its
/// two corners. A hit test's are its shape's the same way (`StepsOf(draft)`;
/// here, a sphere's), a projector's a box's, a force field's a sphere's.
std::span<const CreateStep> StepsOf(CreateTool tool, wem::Sc2EmitterShape shape = wem::Sc2EmitterShape::Point);

/// "Bone01", "Collision Box02", … — the first one no node already answers to.
/// An attachment takes the first attachment point of @p profile's game nothing
/// claims yet ("Origin Ref", "Overhead Ref", …; "Ref_Origin", … under
/// StarCraft II), since the game finds one by name, and a FaceFX actor "Node",
/// which is what every shipped file calls its own. Through `UniqueNodeName`
/// (node_edits.h), which Copy uses too.
std::string DefaultNodeName(CreateTool tool, const wem::NodeTree& tree,
                            wem::ProfileId profile = wem::ProfileId::Generic);

/// The localisation key naming @p tool — the Create panel's buttons and the
/// wheel's Create ring read the same one.
const char* CreateToolNameKey(CreateTool tool);

/// The plane a creation is drawn on, through @p origin: the ground — level,
/// square to the model's Z — as 3ds Max's perspective view draws on its home
/// grid, unless the view is too level to hit the ground well; then the upright
/// plane that faces it the most, as Max's Front and Left views draw on theirs.
struct CreatePlane {
    Vector3f origin{0, 0, 0};
    u32 axis = 2; ///< The normal's model axis: 0 X, 1 Y, 2 Z.
    /// Which way along `axis` the plane faces: up off the ground, toward the
    /// eye off an upright one. A box's height grows that way.
    f32 toward = 1.0f;
};

CreatePlane FacingPlane(const Vector3f& origin, const Vector3f& viewDirection);

/// The pointer as the steps read it: a ray, and the camera it was cast from.
struct CreateRay {
    Vector3f origin{0, 0, 0};
    Vector3f direction{0, 0, 1};
    Vector3f forward{0, 0, 1}; ///< Where the camera looks.
    Vector3f up{0, 1, 0};      ///< The screen's up.
};

/// A node being made.
struct NodeDraft {
    CreateTool tool = CreateTool::Helper;
    /// Kind, name, parent and payload from the start; `local` once placed.
    wem::Node node;
    /// Follows the view until the node is placed, then stays.
    CreatePlane plane;
    u32 step = 0; ///< Into `StepsOf(tool)`.
    /// Where the node stands, in model space, once the pointer has placed it.
    /// A box or an emission plane then moves it to the middle of its base.
    Vector3f anchor{0, 0, 0};
    /// The first corner of a box's base or an emission plane: where it was placed.
    Vector3f corner{0, 0, 0};
    /// Where a height step took hold: the pointer on the base -- a box's far
    /// corner, a cylinder's rim -- when the step began, or wherever it took
    /// hold again after the camera turned past the end-on view.
    Vector3f grab{0, 0, 0};
    /// The height measured so far, along the shape's own line, and what it was
    /// when the step last took hold.
    f32 rise = 0;
    f32 held = 0;
    /// Whether the height is read along its line, on the upright plane through
    /// it (the corner under the pointer rises with it), or up the screen, as
    /// it is when the line is seen end on.
    bool upright = false;
    /// A spline ribbon's end point, in model space (`CreateStep::End`).
    Vector3f end{0, 0, 0};
    /// The last radius measured, and the way it was measured from `anchor`:
    /// the view draws the radius out to the rim that way.
    f32 radius = 0;
    Vector3f reach{1, 0, 0};
};

/// The draft's steps: its tool's, by the shape its payload holds.
std::span<const CreateStep> StepsOf(const NodeDraft& draft);
/// A StarCraft II system drafted as @p shape, the Create tab's option for it.
void SeedSc2Shape(NodeDraft& draft, wem::Sc2EmitterShape shape);
/// A hit test drafted as @p shape (a sphere, a box, a capsule or a cylinder),
/// the Create tab's option for it.
void SeedHitTestShape(NodeDraft& draft, wem::native::M3HitTestShapeType shape);
/// Whether the draft's shape stands centred on its node, as every StarCraft II
/// one does: a height of h then makes it 2h tall.
bool CentredOnNode(const NodeDraft& draft);
/// A spline ribbon draft's curve to `draft.end` as the node will draw it once
/// its end point is made, with both ends' velocity arrows: lines in model
/// space. None for any other draft.
std::vector<std::vector<Vector3f>> SplineDraftLines(const NodeDraft& draft);

/// Whether a node of @p tool is always a root: a camera, whose file gives it
/// no parent — the exporter writes its local translation as its position —
/// and a FaceFX actor, which is the model's and stands nowhere in its file.
constexpr bool RootOnly(CreateTool tool) {
    return tool == CreateTool::Camera || tool == CreateTool::FaceFx;
}

/// The parent a node of @p tool gets when @p wanted is asked for: @p wanted if
/// it exists, the root otherwise — and always the root for a `RootOnly` tool.
u32 CreateParent(CreateTool tool, const wem::NodeTree& tree, u32 wanted);

/// A draft of @p tool under `CreateParent(tool, tree, parent)`, named @p name
/// (the tool's default when empty). Its payload is one that works in the
/// preview as it stands: an emitter emits, a light lights. What it cannot have
/// without asking is left for the Edit tab — a `PRE2`'s texture and a ribbon's
/// material (the export draws with the first of each), a `PREM`'s model, an
/// event's keys, a PopcornFX emitter's effect, a FaceFX actor's file.
/// A StarCraft II type starts as the Art Tools start a new object, in `.m3`
/// units; its material and a spline ribbon's end point are made beside it
/// when it is committed (`CommitCreated`).
NodeDraft BeginDraft(CreateTool tool, const wem::NodeTree& tree, u32 parent, std::string name,
                     wem::ProfileId profile = wem::ProfileId::Generic);

/// Measure @p draft's current step from @p ray. @p snap is the grid step, zero
/// for none: a placement snaps its offset from the plane's origin, a size its
/// length.
///
/// False when the ray gives the step no answer — it runs along the plane the
/// step measures on, or away from it. The draft then keeps what it had, which
/// is what stops a grazing ray from throwing the node across the scene.
bool AimDraft(NodeDraft& draft, const wem::NodeTree& tree, const CreateRay& ray, f32 snap);

/// Whether the current step has a size to close at. A base, a plane, a radius
/// or a span of nothing makes no node, so a click there waits for the pointer
/// to move; a placement and a height (a flat box is a box) always have one,
/// but for a hit test's and a projector's, which the game does not build flat.
bool StepSized(const NodeDraft& draft);

/// Close the current step at what it last measured and open the next. True when
/// that was the last one: `draft.node` is then finished.
bool AdvanceDraft(NodeDraft& draft, const CreateRay& ray);

/// The view, in render space: what 3ds Max's "Create Camera From View" copies.
struct ViewCamera {
    Vector3f eye{0, 0, 0};
    Vector3f target{0, 0, 0};
    f32 fov = 0; ///< Diagonal, in radians: the viewer's camera and MDX measure it alike.
    f32 nearClip = 0;
    f32 farClip = 0;
};

/// A camera node in document space: a root at @p eye, looking at @p target.
/// @p fov is diagonal, in radians; a lens or a clip plane of 0 keeps what
/// Create gives a camera. Named @p name, or as Create names one. Under a
/// @p profile that aims a camera by its node (StarCraft II's), the node is
/// turned to look there, and the angle kept vertical at @p aspect, a view's
/// width over its height.
wem::Node CameraAt(const wem::NodeTree& tree, std::string name, const Vector3f& eye, const Vector3f& target,
                   f32 fov, f32 nearClip, f32 farClip, wem::ProfileId profile = wem::ProfileId::Count,
                   f32 aspect = 16.0f / 9.0f);

/// A camera for @p model's portrait (edit/portrait.h), not yet added:
/// Create's for @p profile, named as that game's own portrait cameras where
/// the name is free, sat on the subject as `DefaultPortraitShot` sits one and
/// aimed as the game aims.
wem::Node NewPortraitCamera(const wem::Model& model, wem::CoordSpace space, wem::ProfileId profile);

/// A new StarCraft II camera's `CAM_`, as the game's own rest (2,745 of
/// StarCraft II's and 527 of Heroes'): a vertical angle, shadows drawn to 20,
/// no depth of field, the bokeh at f/1 and 27.
wem::native::M3Camera Sc2CameraRecord();

/// @p view as a camera node, taken into the document through @p renderToDoc: a
/// root at the eye, looking at the view's target, seeing what the view sees.
/// Named as Create names a camera.
wem::Node CameraFromView(const wem::NodeTree& tree, const ViewCamera& view,
                         const Matrix44f& renderToDoc);

} // namespace whiteout::flakes::edit
