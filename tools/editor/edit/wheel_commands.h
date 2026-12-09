#pragma once

// ============================================================================
// The node wheel's id space, and the half of its commands that change nothing
// but the VIEW and the SELECTION (EDIT_MODE_READABILITY_DESIGN.md §11.4).
//
// That half is exactly what may preview: a sector previews when firing it
// changes only view state or the selection, and never when it writes the
// document, arms a tool, opens a window or moves the camera. A preview you
// cannot take back is not a preview, and a camera that lurched because the
// pointer crossed a wedge would be unusable.
//
// So firing and previewing run the SAME function — the wheel's `Run` on the
// session, its preview on copies — which is what makes a preview show what the
// click would do rather than what somebody remembered it doing. Device-free,
// like the rest of node_commands, so node_commands_test holds the set.
// ============================================================================

#include "edit/node_commands.h"
#include "edit/node_emphasis.h"
#include "edit/node_view.h"

#include <optional>
#include <vector>

namespace whiteout::flakes::edit {

namespace wheel {

/// What a ring sector or ring row runs.
enum Command : u32 {
    kCopyPlain,
    kCopyMirrorX,
    kCopyMirrorY,
    kCopyMirrorZ,
    kExpandChain,
    kSelectSubtree,
    kSelectInverse,
    kSelectAll,
    kSelectNone,
    kSelectList,
    kSelectParent,
    kSelectChild,
    kHide,
    kIsolate,
    kFreeze,
    kUnhideAll,
    kUnfreezeAll,
    kFrameSelection,
    kFrameAll,
    kLink,
    kUnlink,
    kDelete,
    /// Copy ▸'s Copy to Clipboard and Paste (edit/node_clipboard.h), and
    /// Paste in the empty ring.
    kCopyToClipboard,
    kPaste,
    /// See-Through on the selection, and off for every node
    /// (EDIT_MODE_NODE_GROUPS_DESIGN.md).
    kSeeThrough,
    kClearSeeThrough,
    /// Group the selection, as Group ▸ New Group does.
    kGroup,
    /// One past the last: what a test walks to, so a command added later is
    /// asked the question too.
    kCommandCount,
};

/// `Show ▸`'s rows past the eight kind filters (§11.3), which are a
/// `NodeKindGroup` in the same id space. In the order of the menu they mirror.
enum ShowRow : u32 {
    kShowDepthOcclude = static_cast<u32>(NodeKindGroup::Count),
    kShowDepthGhost,
    kShowDepthXray,
    kShowDetailFocused,
    kShowDetailAll,
    kShowHierarchy0,
    kShowDimUnrelated = kShowHierarchy0 + kMaxHierarchyRadius + 1,
    kShowFocus,
    /// The nodes' names: the viewport bar's row, here too.
    kShowNames,
    /// Bones as solids: the bar's row too.
    kShowSolidBones,
    kShowRowEnd,
};

/// `Pose ▸` (§11.2): the selection at the playhead. Nothing here previews:
/// Set Key, Paste, Delete and Mirror write the document, Create Key opens a
/// dialog, Tween hands the pointer a gesture (EDIT_MODE_ANIMATION_NEXT_PLAN.md
/// P1, P2), and Copy changes neither the view nor the selection.
enum PoseCommand : u32 {
    kPoseSetKey,
    kPoseCreateKey,
    kPoseCopy,
    kPosePaste,
    kPoseDeleteHere,
    kPoseTween,
    kPoseMirror,
    /// Hold in Place (K4): a window over the timeline's range.
    kPoseHold,
    kPoseCommandCount,
};

/// `Animate ▸` (§11.2): the posing aids, every one view state, so every one
/// previews — point at Ghost Poses: 2 and see them. Ghosts past 2, their
/// spacing (a `kGhostEveryChoices` index) and their style are list rows
/// (EDIT_MODE_ANIMATION_NEXT_PLAN.md P5).
enum AnimateCommand : u32 {
    kAnimateTrail,
    kAnimateGhosts0,
    kAnimateGhosts1,
    kAnimateGhosts2,
    kAnimateGhosts3,
    kAnimateGhosts4,
    kAnimatePips,
    kAnimateRing,
    kAnimateEvery0,
    kAnimateStyle0 = kAnimateEvery0 + std::size(kGhostEveryChoices),
    kAnimateCommandCount = kAnimateStyle0 + 3,
};
static_assert(kAnimateGhosts4 == kAnimateGhosts0 + kMaxGhostPoses);
/// `Animate ▸`'s Mirror Drag (EDIT_MODE_ANIMATION_NEXT_PLAN.md K7): the gizmo's
/// state, not the view's, so past the list that previews.
inline constexpr u32 kAnimateMirrorDrag = kAnimateCommandCount + 1;

/// `Rig ▸` (EDIT_MODE_AUTO_IK_PLAN.md A3, A4): corrections to the rig record,
/// each one `RigEdit`, and none previews — every one writes the document. The
/// three commands are sectors; a side, a role, a limb and a plant are rows,
/// numbered from their first, in the order of their enums.
enum RigCommand : u32 {
    kRigDetect,
    kRigRides,
    kRigNotRiding,
    kRigSide0,
    kRigRole0 = kRigSide0 + 3,
    kRigLimb0 = kRigRole0 + 17,
    kRigPlant0 = kRigLimb0 + 3,
    /// A Twist bone's share (K5): from the animations, none, 25/50/75/100 %.
    kRigTwist0 = kRigPlant0 + 4,
    kRigCommandCount = kRigTwist0 + 6,
};

/// `Repose ▸` (EDIT_MODE_REPOSING_DESIGN.md §6.3), offered in Nodes while
/// Reposing is armed. Each writes the pending repose; none previews.
enum ReposeCommand : u32 {
    kReposeMatch,
    kReposeMirror,
    kReposeStraighten,
    kReposeZero,
    kReposeCommandCount,
};

/// Which menu an id came from. Each has its own id space: a `Command` for the
/// ring, a `NodeKindGroup` for Select by Kind, a `NodeKindGroup` or a
/// `ShowRow` for Show, a mirror for Copy, a `CreateTool` for Create, the two
/// enums above for the Animations workspace's two, `RigCommand` for Rig and
/// `ReposeCommand` for Repose.
enum class Menu : u8 { Ring, Copy, SelectByKind, Create, Show, Pose, Animate, Rig, Repose };

} // namespace wheel

/// What the frame would look like if the hovered sector fired.
struct WheelPreview {
    /// A copy of the view, already changed.
    NodeViewOptions view;
    /// What the selection would become. Drawn as the FOCUS tier rather than
    /// set, so nothing downstream — the gizmo, the panel, the timeline's key
    /// columns — flickers while the pointer wanders the ring.
    NodeSelection selection;
};

/// One list row of a wheel's `Show ▸`: a toggle, or one value of a pick. The
/// words are catalog keys, so the caller makes the text.
struct ShowListRow {
    u32 id = 0; ///< A `wheel::ShowRow`.
    /// What the row is a value of ("Depth"), or null for a toggle.
    const char* group = nullptr;
    /// The row's own words; a printf format for @ref number when it has one.
    const char* key = nullptr;
    i32 number = -1;
    bool on = false;
};

/// `Show ▸`'s list rows under the eight kinds, in the viewport bar's order:
/// Names and Depth, which the bar's Show menu holds too, then the emphasis
/// rows. The one list every surface that shows them reads, so none can lack a
/// row another has (VIEWPORT_MENU_REDESIGN.md §9.3).
std::vector<ShowListRow> ShowRows(const NodeViewOptions& view);
/// The emphasis rows alone -- Detail, Hierarchy Highlight, Dim Unrelated and
/// Focus Selection -- which live on the wheels and nowhere else (§8.3).
/// Without @p detail for a workspace that draws bones alone, where there is
/// nothing for Detail to reduce.
std::vector<ShowListRow> EmphasisRows(const NodeViewOptions& view, bool detail = true);
/// `Animate ▸`'s list rows under its sectors: Ghost Poses 3 and 4, then the
/// ghosts' spacing and style, as the viewport bar's Show menu has them. Their
/// ids are `wheel::AnimateCommand`s.
std::vector<ShowListRow> AnimateRows(const NodeViewOptions& view);

/// Run @p id of @p menu against @p view and @p selection when it is a command
/// that changes only those two, and say whether it was one. False touches
/// nothing: the caller runs it some other way, or it previews as nothing.
bool ApplyViewCommand(const wem::NodeTree& tree, wheel::Menu menu, u32 id,
                      NodeViewOptions& view, NodeSelection& selection);

/// The same command run on copies of @p view and @p selection, or nothing
/// when it is not one @ref ApplyViewCommand takes.
std::optional<WheelPreview> PreviewCommand(const wem::NodeTree& tree, wheel::Menu menu, u32 id,
                                           const NodeViewOptions& view,
                                           const NodeSelection& selection);

} // namespace whiteout::flakes::edit
