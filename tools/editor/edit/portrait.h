#pragma once

// ============================================================================
// The Workshop's Portrait Maker, device-free: the frame each game shows a
// unit's portrait in, how it projects the model's camera into it, and the
// camera edits the tool makes.
//
// Measured in the 3.0 client:
//  * `CGameUI` sizes the console portrait from `s_PortraitButtonPlacements`:
//    0.08 x 0.0856 UI units (the 0.8 x 0.6 screen). A wide screen narrows the
//    stretched width by 4:3 / aspect, so the pixels keep this shape.
//  * `CSpriteFrame::OnLayerUpdate` looks through the sprite's first camera,
//    and `CCamera::SetupWorldProjection` hands its stored field of view to
//    `GxuXformCreateProjection`, which scales it by 1 / sqrt(1 + aspect^2) as
//    an ANGLE: the stored value is a diagonal one only approximately.
//  * `CPortraitButton` lights through its own rig, DNCLordaeronPortrait at
//    Stand, and `PortraitEnvironmentMap`; `PrimaryAnimProp` plays "Portrait",
//    or "Stand" when the model has none.
//
// Measured in the StarCraft II 4.8 client and its data:
//  * The console's `PortraitPanel` is 152 x 232 layout pixels
//    (core ConsolePanel.SC2Layout); Heroes' hero portrait is its template's
//    246 x 216 inset by 25 and 15 (PortraitPanel.StormLayout).
//  * The portrait looks through the model camera a trigger names
//    (`PortraitSetCamera`), else the model's first `CAM_`, else the
//    "CameraPortrait" camera data entry. That camera is its bone's: the view
//    runs down the bone's -Z, +Y up, as its keys pose it, and its angle is
//    vertical or across the frame as `useVerticalFOV` says (`CModelCamera`).
//  * It lights through the light named as the model's data is
//    (`<Lighting value="##id##"/>`).
//
// The camera step's undo and redo are inline, as `SceneImageEdit`'s are, so
// every target that links the journal need not link the tool.
// ============================================================================

#include "edit/edit_scope.h"
#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/document.h>
#include <whiteout/models/wem/nodes/tree.h>

#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace whiteout::flakes::edit {

namespace wem = ::whiteout::models::wem;

inline constexpr f32 kPortraitWidth = 0.08f;
inline constexpr f32 kPortraitHeight = 0.0856f;
inline constexpr f32 kPortraitAspect = kPortraitWidth / kPortraitHeight;

/// The vertical field of view the portrait shows through a camera storing
/// @p fov.
f32 PortraitVerticalFov(f32 fov);

/// A game's portrait frame, in that game's own measure: Warcraft III's UI
/// units, StarCraft's layout pixels.
struct PortraitFrame {
    f32 width = kPortraitWidth;
    f32 height = kPortraitHeight;
    /// Warcraft III's projection scales the stored angle by the frame's shape
    /// (`PortraitVerticalFov`); StarCraft's takes it as its `CAM_` measures it.
    bool scalesAngle = true;

    f32 Aspect() const {
        return width / height;
    }
};

PortraitFrame PortraitFrameOf(wem::ProfileId profile);

/// The vertical angle @p profile's portrait shows through @p camera storing
/// @p fov, and the stored angle that shows @p vertical.
f32 FrameVerticalFov(wem::ProfileId profile, const wem::CameraPayload& camera, f32 fov);
f32 FrameStoredFov(wem::ProfileId profile, const wem::CameraPayload& camera, f32 vertical);

/// `FocalLengthOf` and `FovOfFocalLength` across @p profile's frame.
f32 FrameFocalLength(wem::ProfileId profile, const wem::CameraPayload& camera, f32 fov);
f32 FrameFovOfFocalLength(wem::ProfileId profile, const wem::CameraPayload& camera, f32 millimetres);

/// The vertical field of view a view needs so that a frame centred on it,
/// @p share of its height, shows @p frameVerticalFov.
f32 ViewVerticalFov(f32 frameVerticalFov, f32 share);

/// The stored field of view whose portrait shows what a frame of @p share of
/// a view's height shows, the view's being @p viewVerticalFov.
f32 CameraFovForFrame(f32 viewVerticalFov, f32 share);

/// The 35 mm-equivalent focal length of the portrait through @p fov (the
/// picture's true diagonal against the 43.3 mm of a full frame), and back.
f32 FocalLengthOf(f32 fov);
f32 FovOfFocalLength(f32 millimetres);

/// The cameras in the order @p profile's export writes them, the portrait
/// looking through the first: node order for the `.mdx`, the order the file
/// had them in for the `.m3`, a new one after (`kNodeM3Place`). Given a
/// @p profile, only the ones its mask holds: the ones its file has.
std::vector<u32> CameraNodes(const wem::NodeTree& tree, wem::ProfileId profile = wem::ProfileId::Count);

/// Where a camera stands and what it looks at, in document space.
struct CameraAim {
    Vector3f eye{0, 0, 0};
    Vector3f target{0, 0, 0};
    /// Aimed by its node: how the view turns about its line of sight, as
    /// `renderer::Camera` rolls.
    f32 roll = 0.0f;
};

CameraAim AimOf(const wem::Node& camera);

/// @p camera at @p aim. A camera is a root, and the export writes its local
/// translation as its position, so the pivot follows the local.
wem::Node Aimed(wem::Node camera, const CameraAim& aim);

/// The same, as @p profile's game aims a camera. StarCraft's looks down its
/// node, so its target is the point on that line nearest @p subject, and it
/// is aimed by turning the node, its roll kept.
CameraAim AimOf(const wem::Node& camera, wem::ProfileId profile, const Vector3f& subject);
wem::Node Aimed(wem::Node camera, const CameraAim& aim, wem::ProfileId profile);

/// @p shown, the tool's copy of @p node, standing where the model stands it at
/// rest: as it is for a camera the tool may place, a root, and at its bind in
/// the model for one that hangs from a node, which the tool only looks through.
wem::Node InModel(const wem::NodeTree& tree, u32 node, const wem::Node& shown);

/// Whether @p node's place, aim, turn or roll is keyed. On Warcraft III's a
/// move of it then moves every key with it; StarCraft's keys are where it
/// stands while a clip plays, whatever its rest.
bool CameraAnimated(const wem::Model& model, u32 node);

/// Whether the tool may replace @p node whole: a live camera that is a root
/// with nothing hanging from it.
bool PlaceableCamera(const wem::NodeTree& tree, u32 node);

/// One camera replaced whole: its place, its aim, its lens, its name.
struct PortraitCameraEdit {
    u32 node = wem::kInvalidNode;
    wem::Node before;
    wem::Node after;

    bool empty() const {
        return node == wem::kInvalidNode;
    }
};

/// Write @p value over @p node. Empty when @p node is not `PlaceableCamera` or
/// nothing the tool sets changed.
PortraitCameraEdit SetCamera(wem::NodeTree& tree, u32 node, wem::Node value);

inline void Undo(wem::NodeTree& tree, const PortraitCameraEdit& edit) {
    if (edit.node < tree.size())
        tree.nodes[edit.node] = edit.before;
}

inline void Redo(wem::NodeTree& tree, const PortraitCameraEdit& edit) {
    if (edit.node < tree.size())
        tree.nodes[edit.node] = edit.after;
}

inline void Undo(wem::Document& document, const PortraitCameraEdit& edit, u32 model) {
    if (model < document.models.size())
        Undo(document.models[model].nodes, edit);
}

inline void Redo(wem::Document& document, const PortraitCameraEdit& edit, u32 model) {
    if (model < document.models.size())
        Redo(document.models[model].nodes, edit);
}

/// The session's revision as the last step that was not a camera's left it,
/// in a session slot (`EditSession::State`). An actor built at or past it is
/// behind by cameras alone, and is handed them with no rebuild: a camera is
/// nothing the model draws, so nothing playing restarts for one.
struct DrawnRevision {
    u32 at = 0;
};

/// Swap @p node into the first camera's place, so the portrait looks through
/// it: the two nodes trade indices and every referencer follows. The first of
/// the cameras @p profile's file holds, given one (`CameraNodes`). False when
/// @p node is not a placeable camera, or already first.
bool MakePortraitCamera(wem::Document& document, u32 model, u32 node,
                        wem::ProfileId profile = wem::ProfileId::Count);

/// Whether @p model is a `<name>_Portrait`, by its file's name.
bool IsPortraitModel(const std::filesystem::path& model);

/// The `<name>_Portrait.mdx` (or `.mdl`) beside @p model, which the game shows
/// in the unit's portrait in place of @p model itself; empty when there is
/// none, or when @p model is a portrait model already.
std::filesystem::path PortraitSiblingOf(const std::filesystem::path& model);

/// The sequence `PrimaryAnimProp` plays: "Portrait" if the model has one,
/// else "Stand", matched by the name's words as the game's tokens are; -1
/// when it has neither. StarCraft's portrait stands: "Stand", else a
/// "Portrait Stand", else any stand.
i32 PortraitSequenceOf(std::span<const std::string> names, wem::ProfileId profile = wem::ProfileId::Count);

/// The one `SDStartTalking` plays, "Portrait Talk"; -1 when there is none.
/// StarCraft's talking portrait plays "Talk", or a "Portrait Talk".
i32 PortraitTalkSequenceOf(std::span<const std::string> names, wem::ProfileId profile = wem::ProfileId::Count);

/// What a portrait looks at: the head's middle where its vertices say, else
/// the head (`SubjectOf`).
Vector3f PortraitLookPoint(const wem::Model& model);

/// The way a model faces in @p space: +X for Warcraft III, -Y for StarCraft II.
Vector3f FrontOf(wem::CoordSpace space);

/// What a portrait looks at: the head when the model names one (an attachment
/// "Head Ref", else a node called "Head" or "Bone_Head", else any node naming a
/// head), the box of the rest vertices that bone mostly moves, and the top of
/// the rest meshes either way.
struct PortraitSubject {
    Vector3f head{0, 0, 0};
    bool named = false; ///< `head` is a node's pivot.
    /// The head's own vertices: what a portrait frames, where a backdrop or a
    /// floor in the file would throw the meshes' box off. 0 high when none.
    Vector3f headCentre{0, 0, 0};
    f32 headHeight = 0.0f;
    f32 top = 0.0f;
    f32 height = 0.0f; ///< Of the rest meshes; 0 when there are none.
};

PortraitSubject SubjectOf(const wem::Model& model);

/// A new portrait camera, as the game's own sit: level with the head, straight
/// ahead of it, the head half the frame's height.
struct PortraitShot {
    CameraAim aim;
    f32 fov = 0.0f;
    f32 nearClip = 0.0f;
    f32 farClip = 0.0f;
};

/// @p vertical, when above 0, is the angle the frame shows, where Warcraft
/// III's is `PortraitVerticalFov(fov)`; @p unit is a model unit's length in
/// Warcraft III's, which the clips scale by.
PortraitShot DefaultPortraitShot(const wem::Model& model, wem::CoordSpace space, f32 fov, f32 vertical = 0.0f,
                                 f32 unit = 1.0f);

/// The name StarCraft II and Heroes give their portrait cameras most:
/// "CameraPortrait" (533 of 1,117 shipped portraits) and "Portrait_Camera".
const char* PortraitCameraName(wem::ProfileId profile);


// ---- The viewfinder's moves, in render space ------------------------------------

/// Turn the eye about the target: @p yaw about the world's up, @p pitch toward
/// it, the target's height kept, the pitch held short of straight up or down.
CameraAim OrbitAim(const CameraAim& aim, f32 yaw, f32 pitch);

/// Move the eye along the line of sight, the target staying: @p factor of the
/// distance it was, and never closer than @p minDistance.
CameraAim DollyAim(const CameraAim& aim, f32 factor, f32 minDistance);

} // namespace whiteout::flakes::edit
