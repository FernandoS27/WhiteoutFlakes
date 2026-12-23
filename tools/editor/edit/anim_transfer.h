#pragma once

// ============================================================================
// The Workshop's Anim Transfer: animations of another model (the donor) played
// by this one's skeleton.
//
// Two halves, both device-free. The equivalence says which donor node drives
// each of ours — matched by name first, then by what the rig record says a
// bone IS (role, side, limb), then down a chain from a matched parent — and is
// the user's to change. The transfer then bakes every chosen clip: at each
// sample the donor is posed by the editor's own sampler, each matched bone's
// world turn away from the donor's bind is carried onto ours, and the key that
// lands it is solved the way a gizmo drag solves one (`SolveKey`), so pivot
// rigs, explicit binds and don't-inherit flags are all the sampler's problem.
// The body travels as the donor's does, and a bone the donor moves under its
// parent (a blinking eyelid, a swaying hip) moves as far under ours; both are
// scaled by the two rigs' heights.
//
// The undo step keeps the model's clip list and channel table whole, before
// and after: a transfer appends, replaces or removes many clips and adds
// channels, which no single clip step can hold. A removal moves the clip
// indices the anim sets and test poses name, so those are kept too.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/document.h>

#include <functional>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace whiteout::flakes::edit {

namespace wem = ::whiteout::models::wem;

// ---- The equivalence ---------------------------------------------------------------

/// How a node came by its donor. Drawn beside each row of the tree.
enum class NodeMatch : u8 {
    None,     ///< Nothing drives it; it holds its rest.
    Name,     ///< The same name, or the same words once sides and wrappers are read.
    Semantic, ///< The same role, side and limb in the two rig records.
    Chain,    ///< The only free child of a matched parent, below a matched one.
    Manual,   ///< Set by hand.
};

/// Per node of OUR model: the donor node that drives it, and why.
struct NodeEquivalence {
    std::vector<u32> source; ///< Donor node index, or `wem::kInvalidNode`.
    std::vector<NodeMatch> how;

    u32 matched() const;
};

/// Whether @p node takes part in a transfer at all: a bone or a helper. Every
/// other kind is drawn in the tree for its place in it, never driven.
bool TransfersNode(const wem::Node& node);

/// Our nodes against the donor's. One to one: a donor node drives at most one
/// of ours. Both models' rig records are read as they stand.
NodeEquivalence MatchNodes(const wem::Model& target, const wem::Model& source);

/// `MatchNodes`, with the hand's picks laid over it: each `{our node's name,
/// donor node}`, a donor node out of range clearing the match. The one
/// equivalence the Anim Transfer and the Scene Merger both use.
NodeEquivalence EquivalenceWithManual(const wem::Model& target, const wem::Model& source,
                                      std::span<const std::pair<std::string, u32>> manual);

/// The hand's picks @p manual, made against @p before, for the donor @p after:
/// each stays where @p after has a node of the same name -- as the picked one,
/// or for a match cleared by hand, as the one it would have had.
std::vector<std::pair<std::string, u32>> CarryManual(const wem::Model& target, const wem::Model& before,
                                                     const wem::Model& after,
                                                     std::span<const std::pair<std::string, u32>> manual);

/// The words a name reads as for matching: split at separators, case changes
/// and digit edges, lowercased, with the side as `l`/`r` and the wrappers
/// (`bone`, `bip01`, `jnt`, `mixamorig`...) dropped. Sorted, so word order does
/// not matter. Public for the test.
std::string NameKey(const std::string& name);

// ---- The transfer ------------------------------------------------------------------

enum class TransferMode : u8 {
    Add,     ///< Every clip is appended beside ours.
    Union,   ///< A clip of ours with the same name is replaced in place; the rest are appended.
    Replace, ///< As Union, and every animation of ours none was brought for is removed.
};

struct AnimTransferOptions {
    /// The donor's clips to bring, as document indices; empty brings every
    /// animation of the donor model (global loops are never brought).
    std::vector<u32> clips;
    TransferMode mode = TransferMode::Add;
    /// The body carries the donor's travel, scaled by the rigs' heights.
    bool rootMotion = true;
    /// Each bone first turned so it points where the donor's bone points at
    /// bind: a T-pose donor on an A-pose figure keeps its arms out of the body.
    bool matchBind = true;
    /// Motion measured from both models' Stand at its first frame rather than
    /// from their binds, when both have a Stand and are posed more alike there
    /// than in their binds. Two models on one skeleton share a bind. Off unless
    /// asked for: it spoils more pairs than it helps.
    bool fromStand = false;
    /// Scale keys carried as the donor's ratio to its rest.
    bool scale = true;
    /// Samples per second; every donor key time is sampled as well.
    u32 fps = 30;
    /// Keys a straight line (a slerp) between their neighbours reproduces to
    /// within this many degrees, or this share of the rig's height, are dropped.
    f32 reduceDegrees = 0.1f;
    /// Per clip of @ref clips: an existing clip of ours to write into instead
    /// of landing one as @ref mode says, sampled over its length — its name,
    /// window, events and every channel the bake does not drive stay. Or
    /// `kInvalidIndex`. Needs @ref clips.
    std::vector<u32> into;
    /// Per clip of @ref clips with a destination: whether our channels it
    /// leaves unkeyed are carried in from our same-named clip or Stand, as a
    /// landed clip's are. Off for a clip of ours that already plays.
    std::vector<u8> carryInto;
    /// Whether visibility, alpha and colour are carried with the rest.
    bool carryVisibility = true;

    bool operator==(const AnimTransferOptions&) const = default;
};

struct AnimTransferReport {
    /// Our clip index each brought clip landed at, in the order brought.
    std::vector<u32> landed;
    u32 added = 0;
    u32 replaced = 0;
    /// Our animations a Replace removed.
    u32 removed = 0;
    u32 keys = 0;
    /// The turn about +Z that faces the donor the way we face, in degrees.
    f32 facingDegrees = 0.0f;
    /// Our height over the donor's, each over its matched joints: what the
    /// body's travel and every bone's own move were scaled by.
    f32 heightRatio = 1.0f;
    /// Whether the motion was measured from both Stands (`fromStand`).
    bool fromStand = false;
    /// Why nothing was brought; null when something was.
    const char* refusal = nullptr;
    /// Stopped part way (`AnimTransferWatch::cancelled`).
    bool cancelled = false;

    bool ok() const {
        return refusal == nullptr && !cancelled;
    }
};

/// Who follows a transfer that runs behind a window.
struct AnimTransferWatch {
    /// Asked between samples and spans, from several threads: true stops, the
    /// target then left part way (a caller's copy), its refusal null and
    /// @ref AnimTransferReport::cancelled set.
    std::function<bool()> cancelled;
    /// Steps done of the steps there are, one call at a time.
    std::function<void(u32 done, u32 total)> progress;
    /// Threads the reduction may take; 0 picks the hardware's count.
    u32 threads = 0;
};

/// The donor's animations that can be brought, as document indices.
std::vector<u32> TransferableClips(const wem::Document& source, u32 sourceModel);
/// How many of the donor's @p clips have a name @p target's model @p model
/// already uses: those *Add* would bring a second time.
u32 AlreadyNamed(const wem::Document& target, u32 model, const wem::Document& source, std::span<const u32> clips);

/// Bring @p options' clips of @p source's model @p sourceModel into
/// @p target's model @p model, through @p map. Writes @p target.
AnimTransferReport TransferAnimations(wem::Document& target, u32 model, const wem::Document& source,
                                      u32 sourceModel, const NodeEquivalence& map,
                                      const AnimTransferOptions& options, const AnimTransferWatch& watch = {});

/// The journal's entry: the model's clips and channel table either side, and
/// what names a clip by index (every model's test poses, per model).
struct AnimTransferEdit {
    std::vector<wem::Clip> clipsBefore;
    std::vector<wem::Clip> clipsAfter;
    wem::AnimChannelTable channelsBefore;
    wem::AnimChannelTable channelsAfter;
    std::vector<wem::AnimSet> setsBefore;
    std::vector<wem::AnimSet> setsAfter;
    std::vector<std::vector<wem::TestPose>> posesBefore;
    std::vector<std::vector<wem::TestPose>> posesAfter;

    bool empty() const {
        return clipsBefore.empty() && clipsAfter.empty();
    }
};

/// Capture, transfer, capture: the edit `TransferAnimations` made, empty when
/// it made none. A cancelled one leaves @p target part way: hand it a copy.
AnimTransferEdit TransferAnimationsEdit(wem::Document& target, u32 model, const wem::Document& source,
                                        u32 sourceModel, const NodeEquivalence& map,
                                        const AnimTransferOptions& options, AnimTransferReport* report,
                                        const AnimTransferWatch& watch = {});

// Inline, so every target that links the journal need not link the transfer.
inline void Undo(wem::Document& document, const AnimTransferEdit& edit, u32 model) {
    if (model >= document.models.size())
        return;
    document.clips = edit.clipsBefore;
    document.models[model].animChannels = edit.channelsBefore;
    document.animSets = edit.setsBefore;
    for (usize m = 0; m < edit.posesBefore.size() && m < document.models.size(); ++m)
        document.models[m].testPoses = edit.posesBefore[m];
}
inline void Redo(wem::Document& document, const AnimTransferEdit& edit, u32 model) {
    if (model >= document.models.size())
        return;
    document.clips = edit.clipsAfter;
    document.models[model].animChannels = edit.channelsAfter;
    document.animSets = edit.setsAfter;
    for (usize m = 0; m < edit.posesAfter.size() && m < document.models.size(); ++m)
        document.models[m].testPoses = edit.posesAfter[m];
}

} // namespace whiteout::flakes::edit
