#pragma once

// The Animations workspace (anim_edits.h): what a model's timeline lists and where its nodes'
// transform keys are.

#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/anim/clip.h>
#include <whiteout/models/wem/anim/track_read.h>
#include <whiteout/models/wem/document.h>

#include <span>
#include <vector>

namespace whiteout::flakes::edit {

namespace wem = ::whiteout::models::wem;

// ---- Time -------------------------------------------------------------------

/// @p seconds as the whole millisecond `toMdx` writes (§1.2), rounded and
/// never below zero, and a clip's duration so (`wem/anim/track_read.h`).
using wem::ClipMs;
using wem::Milliseconds;

// ---- Clips --------------------------------------------------------------------

/// A global loop: an auto-play clip on a clock of its own, what Warcraft III
/// calls a global sequence (§1.1).
using wem::IsGlobalLoop;

/// The clips of @p model the way the timeline's combo and the dialog list them
/// (§6.1, §7.2): its animations in document order, then its global loops.
struct TimelineClips {
    std::vector<u32> animations;
    std::vector<u32> globalLoops;

    bool empty() const {
        return animations.empty() && globalLoops.empty();
    }
    /// Both, in the order listed.
    std::vector<u32> all() const {
        std::vector<u32> clips = animations;
        clips.insert(clips.end(), globalLoops.begin(), globalLoops.end());
        return clips;
    }
};
TimelineClips ListTimelineClips(const wem::Document& document, u32 model);

/// Whether @p clip names one of @p model's clips.
bool IsModelClip(const wem::Document& document, u32 model, u32 clip);

/// The clip that plays as the renderer's sequence @p sequence, through the
/// export's own map (`MdxExportMap::clipSequence`); `kInvalidIndex` for none.
u32 ClipOfSequence(std::span<const u32> clipSequence, i32 sequence);

// ---- Transform keys -------------------------------------------------------------

/// The bit of @p channel's target, or 0 for a channel that is not a node's
/// translation, rotation or scale.
u8 TrsBit(const wem::AnimChannel& channel);

/// The sub-track driving @p channelId in @p clip, or null. Every container is
/// read; a Warcraft III clip has exactly one (§1.1).
using wem::FindSubTrack;

/// How many transform keys @p clip holds inside `[0, duration]` — its own keys,
/// not the bracket keys it carries of its neighbours' (§1.5).
u32 TrsKeyCount(const wem::Document& document, u32 model, u32 clip);

/// One node's share of a column: which of its channels key that time.
struct ColumnHolder {
    u32 node = wem::kInvalidNode;
    u8 kinds = 0;
};

/// One mark on the track bar (§6.3): every key of the counted channels at one
/// millisecond.
struct TrackColumn {
    u32 ms = 0;
    u8 kinds = 0; ///< The union of `holders`' kinds.
    std::vector<ColumnHolder> holders;
};

/// The track bar's columns: the keys inside `[0, duration]` of @p clip that the
/// channels of @p nodes the @p filter lets through hold, ascending by time.
std::vector<TrackColumn> BuildTrackColumns(const wem::Document& document, u32 model, u32 clip,
                                           std::span<const u32> nodes, u8 filter);

/// One track on the bar when its subject is not the selected nodes
/// (EDIT_MODE_TVANIM_DESIGN.md §6.3): the track, and the lane it draws in, a
/// `kTrs` bit. A layer's texture animation is three of them, which is the
/// bar's own shape.
struct TrackLane {
    wem::TrackTarget target;
    u8 kind = 0;
};
/// The same columns over @p lanes. A column has no holders: there is no node
/// to name. Named apart from the node forms, here and below, so that a `{}`
/// for the nodes stays unambiguous.
std::vector<TrackColumn> BuildLaneColumns(const wem::Document& document, u32 model, u32 clip,
                                          std::span<const TrackLane> lanes, u8 filter);

// The overlay's two marks (EDIT_MODE_READABILITY_DESIGN.md §10.5) are folded
// from the columns above rather than read off the channel table again. That is
// not thrift: the pips, the ring and the track bar then cannot disagree about
// what moves in this clip, because there is one answer and three readers of it.

/// Which of T, R and S each node index below @p nodes is keyed on ANYWHERE in
/// @p columns — the channel pips. A node with a channel the clip never keys
/// reads as still here, which is the question the pips are asked.
std::vector<u8> TrsChannelMasks(std::span<const TrackColumn> columns, u32 nodes);

/// Which nodes hold a key at exactly @p ms — the keyed ring. 1 or 0 per node
/// index, so the marker draw can ask by index and not search.
std::vector<u8> KeyedAt(std::span<const TrackColumn> columns, u32 nodes, u32 ms);

/// A selected node's channel whose keys live in a global loop that is not the
/// timeline's clip (§6.3), which is why it turns with an empty track bar.
struct GlobalLoopNote {
    u32 node = wem::kInvalidNode;
    u8 kind = 0;
    u32 loop = wem::kInvalidIndex;
};
std::vector<GlobalLoopNote> GlobalLoopNotes(const wem::Document& document, u32 model, u32 clip,
                                            std::span<const u32> nodes, u8 filter);
/// The same over @p lanes; a note's node is `kInvalidNode`.
std::vector<GlobalLoopNote> LaneLoopNotes(const wem::Document& document, u32 model, u32 clip,
                                          std::span<const TrackLane> lanes, u8 filter);

} // namespace whiteout::flakes::edit
