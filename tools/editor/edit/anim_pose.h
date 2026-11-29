#pragma once

// ============================================================================
// Create Key (EDIT_MODE_READABILITY_DESIGN.md §10.7): the pose the selection has
// at some other time — in this clip or another, animation or global loop —
// keyed here, optionally onto each node's mirror. Multicopy Keys, which is that
// at any number of times of any number of clips at once. And its quick path,
// Copy Pose / Paste Pose, which is the same write with a clipboard standing in
// for the source.
//
// Its own file rather than a corner of anim_edits because the mirror is
// node_edits' reflection and WhiteoutLib's pairing, and neither belongs in
// every target that only reads a track.
// ============================================================================

#include "edit/anim_clips.h"
#include "edit/anim_entries.h"
#include "edit/anim_sample.h"
#include "edit/node_edits.h"

#include <compare>
#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace whiteout::flakes::edit {

/// Whether @p clip poses every node: one of @p model's ANIMATIONS, which is
/// what a new animation can start from (§10.8). A global loop poses only the
/// channels it runs (`PosesChannel`).
bool IsPoseSource(const wem::Document& document, u32 model, u32 clip);

/// Whether @p clip poses @p node's @p kind, one clock per channel (A§1.4): a
/// global loop the channels that run on it, an animation every other one the
/// node animates. What Create Key copies out of @p clip.
bool PosesChannel(const wem::Document& document, u32 model, u32 clip, u32 node, u8 kind);

/// The moment Create Key reads @p clip at @p ms: its own clock there, and the
/// other where @p playhead has it, so the ghost of the pose stands in the
/// picture on screen. Nothing on the other clock is written.
PoseTime SourceTime(const wem::Document& document, u32 model, u32 clip, u32 ms, PoseTime playhead = {});

/// §10.7. @p nodes' pose in @p source keyed at @p dstMs of @p dstClip — with
/// @p mirror, each node's pose reflected and written onto its MIRROR instead,
/// and nothing for a node that has none.
///
/// Two deliberate differences from `SetKeys`, each a bug if missed:
/// - a new key goes in SMOOTH, not by the exact split: a paste is meant to
///   move the curve, where Set Key is meant not to;
/// - "before" comes from @p destinationNow, what the destination shows there
///   before the paste, because that is what A§5.3's key at 0 holds.
///
/// Only the channels the SOURCE node animates are written: where it has none
/// its value is its rest, and writing that would be a key that changes nothing
/// and a channel appended for it. So an unmirrored paste never appends one. A
/// mirrored paste may need its pair's, which the returned entry carries and
/// undoes like any other append. One entry.
///
/// @p sourceClip is the clip @p source was read in (`SourceTime`), and narrows
/// that to the channels it poses (`PosesChannel`): its time says nothing of a
/// channel on the other clock. A clipboard names none: a pose taken at the
/// playhead has both clocks in it.
AnimEdit CreateKeys(wem::Document& document, u32 model, u32 dstClip, std::span<const u32> nodes,
                    u8 filter, u32 dstMs, const NodePose& source, const NodePose& destinationNow,
                    std::optional<MirrorAxis> mirror = std::nullopt, u32 sourceClip = wem::kInvalidIndex);

/// A time of a clip a key is copied to.
struct KeyPlace {
    u32 clip = wem::kInvalidIndex;
    u32 ms = 0;
    friend auto operator<=>(const KeyPlace&, const KeyPlace&) = default;
};

/// Multicopy Keys (§10.7): `CreateKeys` at every one of @p places, of any
/// number of clips, in one entry. A place past its clip's end is the end, and
/// one named twice is written once. What a place shows before its write is
/// read as its turn comes.
AnimEdit CopyKeysTo(wem::Document& document, u32 model, std::span<const KeyPlace> places,
                    std::span<const u32> nodes, u8 filter, const NodePose& source,
                    std::optional<MirrorAxis> mirror = std::nullopt, u32 sourceClip = wem::kInvalidIndex);

/// What a mirrored Create Key will do, said before it is done: each node and
/// the one it writes onto, and the nodes it will skip. The pairing is the
/// Skin workspace's (`BuildBoneMirror`: an override, then the name, then the
/// position), so the two cannot disagree about which bone is the other arm.
struct MirrorPlan {
    std::vector<std::pair<u32, u32>> pairs;
    std::vector<u32> unmatched;
};
MirrorPlan PlanMirror(const wem::NodeTree& tree, std::span<const u32> nodes, MirrorAxis axis);

/// §10.8's "Start from pose of": a new animation, per @p spec, whose clip
/// already holds @p sourceClip's pose at @p sourceMs keyed at 0 over every node
/// — `AddClip` with `CreateKeys` folded in BEFORE it is returned, so the press
/// is one `ClipAddEdit` and one undo takes the animation and its pose together.
///
/// That undo is only whole because no channel is appended: a `ClipAddEdit`
/// drops a clip and nothing else. `CreateKeys` guarantees it for an unmirrored
/// paste, and this checks it rather than assuming it — an append undoes the
/// keys and hands back the empty animation instead.
///
/// Empty for a global loop, either way round: a loop is not a pose to start
/// from, and one seeded with a pose would put a second clock under channels
/// that already have one.
ClipAddEdit AddClipFromPose(wem::Document& document, u32 model, const NewClip& spec, u32 sourceClip,
                            u32 sourceMs);

/// Copy Pose (§11.2): a pose and the nodes it was taken for. Not journalled —
/// a clipboard is not an edit.
struct PoseCopy {
    NodePose pose;
    std::vector<u32> nodes;
    bool empty() const {
        return nodes.empty();
    }
};

} // namespace whiteout::flakes::edit
