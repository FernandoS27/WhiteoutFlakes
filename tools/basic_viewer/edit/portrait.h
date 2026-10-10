#pragma once

// ============================================================================
// The Workshop's Portrait Maker, device-free: the frame Warcraft III shows a
// unit's portrait in, how the game projects the model's camera into it, and
// the camera edits the tool makes.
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
// The camera step's undo and redo are inline, as `SceneImageEdit`'s are, so
// every target that links the journal need not link the tool.
// ============================================================================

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

/// The cameras in the order the `.mdx` export writes them; the portrait looks
/// through the first. Given a @p profile, only the ones its mask holds: the
/// ones its file has.
std::vector<u32> CameraNodes(const wem::NodeTree& tree, wem::ProfileId profile = wem::ProfileId::Count);

/// Where a camera stands and what it looks at, in document space.
struct CameraAim {
    Vector3f eye{0, 0, 0};
    Vector3f target{0, 0, 0};
};

CameraAim AimOf(const wem::Node& camera);

/// @p camera at @p aim. A camera is a root, and the export writes its local
/// translation as its position, so the pivot follows the local.
wem::Node Aimed(wem::Node camera, const CameraAim& aim);

/// Whether @p node's place, aim or roll is keyed: a move of it then moves
/// every key with it.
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

/// The `<name>_Portrait.mdx` (or `.mdl`) beside @p model, which the game shows
/// in the unit's portrait in place of @p model itself; empty when there is
/// none, or when @p model is a portrait model already.
std::filesystem::path PortraitSiblingOf(const std::filesystem::path& model);

/// The sequence `PrimaryAnimProp` plays: "Portrait" if the model has one,
/// else "Stand", matched by the name's words as the game's tokens are; -1
/// when it has neither.
i32 PortraitSequenceOf(std::span<const std::string> names);

/// The one `SDStartTalking` plays, "Portrait Talk"; -1 when there is none.
i32 PortraitTalkSequenceOf(std::span<const std::string> names);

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

PortraitShot DefaultPortraitShot(const wem::Model& model, wem::CoordSpace space, f32 fov);

// ---- The viewfinder's moves, in render space ------------------------------------

/// Turn the eye about the target: @p yaw about the world's up, @p pitch toward
/// it, the target's height kept, the pitch held short of straight up or down.
CameraAim OrbitAim(const CameraAim& aim, f32 yaw, f32 pitch);

/// Move the eye along the line of sight, the target staying: @p factor of the
/// distance it was, and never closer than @p minDistance.
CameraAim DollyAim(const CameraAim& aim, f32 factor, f32 minDistance);

} // namespace whiteout::flakes::edit
