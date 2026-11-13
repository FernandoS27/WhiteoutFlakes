#pragma once

// ============================================================================
// The Skin workspace's bone palette as rows (EDIT_MODE_SKIN_UX_DESIGN.md §6):
// which nodes the list shows, in what order, how deep, and which of them are
// only there as the path to a bone. The panel's list and the bone picker draw
// these rows; the arrow keys walk the same tree.
//
// Device-free: the gate drives it with a node tree and a count per bone.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/nodes/tree.h>

#include <span>
#include <string_view>
#include <vector>

namespace whiteout::flakes::edit {

/// How the list is ordered: the hierarchy, or flat by name or by how many
/// points each bone moves.
enum class BoneOrder : u8 { Tree = 0, Name, Points };

/// One row of the list.
struct BoneRow {
    u32 node = 0;
    /// How far in: the hierarchy's depth among the rows shown, 0 when flat.
    u8 depth = 0;
    /// Shown only because a row below it needs its place in the tree — a
    /// helper a bone hangs from, or a bone Used or the filter would have
    /// hidden. Drawn faint, and not a row to act on.
    bool path = false;
    /// It has rows under it in the tree, so it can be folded.
    bool branch = false;
};

struct BoneTreeOptions {
    /// Case-insensitive; a match keeps its ancestors as path rows, and the
    /// tree is shown unfolded while there is one.
    std::string_view filter;
    /// Only bones that move at least one point.
    bool usedOnly = false;
    BoneOrder order = BoneOrder::Tree;
    /// When not empty, only these nodes can be rows (the unpaired bones, say);
    /// their ancestors still come along as the path.
    std::span<const u32> only;
    /// Per node, folded in the tree view: its descendants are not listed.
    std::span<const u8> folded;
    /// Per node, nonzero for one the drawn profile does not hold
    /// (`wem::NodePresence::Absent`): never a row. Nothing under it is held
    /// either, so it is never a path.
    std::span<const u8> absent;
};

/// Whether @p node takes weight: a Bone, or any node some vertex already names
/// (EDIT_MODE_SKIN_DESIGN.md §5.2). The list's first rule.
bool TakesWeight(const ::whiteout::models::wem::NodeTree& tree, u32 node,
                 std::span<const u32> pointsPerBone);

/// The rows of the list, top to bottom.
std::vector<BoneRow> BuildBoneRows(const ::whiteout::models::wem::NodeTree& tree,
                                   std::span<const u32> pointsPerBone, const BoneTreeOptions& options);

/// Unfold every ancestor of @p bone in @p folded, so the tree shows it: what
/// the list does when the primary bone changes from anywhere but the list.
/// @p folded grows to the tree's size.
void RevealBone(const ::whiteout::models::wem::NodeTree& tree, u32 bone, std::vector<u8>& folded);

/// Where the arrow keys go from @p bone, over the Bones alone (§6.2): Up is
/// the nearest Bone above it, Down its first Bone child, Previous and Next the
/// Bones beside it under that same parent. @p bone itself when there is no
/// such bone, and the first root Bone from nothing.
enum class BoneStep : u8 { Parent, Child, Previous, Next };
u32 WalkBone(const ::whiteout::models::wem::NodeTree& tree, u32 bone, BoneStep step);

/// The nearest Bone above @p node, over helpers, or kInvalidNode.
u32 ParentBone(const ::whiteout::models::wem::NodeTree& tree, u32 node);
/// The Bones whose nearest Bone above is @p bone, in the tree's order: a bone's
/// joint neighbours downward, which the wheel's Bones Here ▸ offers (§4.3).
std::vector<u32> ChildBones(const ::whiteout::models::wem::NodeTree& tree, u32 bone);

} // namespace whiteout::flakes::edit
