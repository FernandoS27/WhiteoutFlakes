#pragma once

// The Animations workspace (anim_edits.h): the journal's entries for clips and keys, and the
// detach that rides along with them.

#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/anim/clip.h>
#include <whiteout/models/wem/document.h>

#include <optional>
#include <vector>

namespace whiteout::flakes::edit {

namespace wem = ::whiteout::models::wem;

// ---- The journal's entries (§8.1) -------------------------------------------------

/// A gesture's "before": the clips it may touch, and how long the channel table
/// was — captured on the press, before the first write (§5.4).
struct AnimCapture {
    std::vector<u32> clips;
    std::vector<wem::Clip> before;
    u32 channels = 0;
};
AnimCapture CaptureClips(const wem::Document& document, u32 model, std::vector<u32> clips);

/// One container an edit changed: its channel order before and after, and only
/// the sub-tracks that differ. Undoing rebuilds the list in the old order,
/// taking the unchanged sub-tracks from where they are.
struct ContainerChange {
    u32 container = 0;
    std::vector<u32> orderBefore;
    std::vector<u32> orderAfter;
    std::vector<wem::SubTrack> before;
    std::vector<wem::SubTrack> after;
};

/// One clip an edit changed: each container that differs, and the clip's own
/// fields whole, containers left out, when any of them changed.
struct ClipChange {
    u32 clip = wem::kInvalidIndex;
    std::vector<ContainerChange> containers;
    std::optional<wem::Clip> fieldsBefore;
    std::optional<wem::Clip> fieldsAfter;
};

/// A key a move or copy took from one time to another, which the key selection
/// follows (§6.4).
struct KeyMove {
    u32 channel = 0;
    u32 fromMs = 0;
    u32 toMs = 0;
};

/// Every key edit, in one shape (§8.1): these sub-tracks were this and are now
/// that; these clip fields were this and are now that; these channels were
/// appended. A drag, a key move, an erase, Set Key, a controller change, a
/// duration change, and the detach that rides along with the first of them.
struct AnimEdit {
    std::vector<ClipChange> clips;
    /// Channels the edit appended to the table: dropped on undo, which frees
    /// their ids, and re-appended with the same ids on redo.
    std::vector<wem::AnimChannel> appended;
    std::vector<KeyMove> moved;
    /// Only how switches blend into and out of the clips changed, which the
    /// host hands the actor it has: no rebuild (`BlendsOnly`).
    bool blendsOnly = false;

    bool empty() const {
        return clips.empty() && appended.empty();
    }
};

/// Pairs @p capture with what the document holds now. Nothing is recorded for a
/// clip that ended where it began.
AnimEdit DiffClips(const wem::Document& document, u32 model, const AnimCapture& capture);
void Undo(wem::Document& document, const AnimEdit& edit, u32 model);
void Redo(wem::Document& document, const AnimEdit& edit, u32 model);

/// A clip appended (§7.3, §7.4). Undone by dropping the last clip, as Nodes'
/// `NodeAddEdit` drops the last node. A refused add carries no clip.
struct ClipAddEdit {
    wem::Clip clip;
    bool empty() const {
        return clip.model == wem::kInvalidIndex;
    }
};
void Undo(wem::Document& document, const ClipAddEdit& edit, u32 model);
void Redo(wem::Document& document, const ClipAddEdit& edit, u32 model);

/// A clip removed (§7.6): the clip, where it was, and the referencer rows the
/// removal rewrote — `AnimSet::byTag`, the only clip referencer WEM has.
struct ClipRemoveEdit {
    u32 index = wem::kInvalidIndex;
    wem::Clip clip;
    std::vector<wem::AnimSet> setsBefore;
    std::vector<wem::AnimSet> setsAfter;
    /// The model's saved test poses on either side: each names its base as a
    /// clip index, so a removal renumbers them and a pose whose clip went falls
    /// back to rest (EDIT_MODE_SKIN_DESIGN.md §11.5, C12). Captured whole, as
    /// the sets are, because the list is short and a field-by-field diff of it
    /// would be more code than the list.
    /// One list per model of the document: the clips are the document's, so a
    /// removal renumbers every model's poses past it, not only the edited one's.
    std::vector<std::vector<wem::TestPose>> posesBefore;
    std::vector<std::vector<wem::TestPose>> posesAfter;
    bool empty() const {
        return index == wem::kInvalidIndex;
    }
};
void Undo(wem::Document& document, const ClipRemoveEdit& edit, u32 model);
void Redo(wem::Document& document, const ClipRemoveEdit& edit, u32 model);

// ---- The first edit takes an animation off the MDX timeline (§1.5) ----------------

/// Whether @p clip still sits on the window it was imported with.
bool OnImportedTimeline(const wem::Clip& clip);

/// Detach @p clip, if it still has a window: every sub-track with a key inside
/// `[0, duration]` gets one at each edge it does not key, holding what the
/// renderer shows there — its wrap from the last key round to the first, split
/// exactly for a Hermite or Bezier stream — and the keys outside go, bracket
/// keys included; a sub-track with no key inside goes whole; and the window is
/// erased from the native bag. Writes the document; the caller's `AnimEdit`
/// journals it with the edit it rides along with. Global loops are never
/// detached.
void Detach(wem::Document& document, u32 model, u32 clip);

/// The model's clips put in a new order (§7.10): what the Sequences window
/// lists, and so what every export writes — the `.mdx` and `.mdl` SEQS and
/// global sequences, the `.m3` SEQS, the `.m2`, glTF and FBX animations. A
/// permutation of `Document::clips`, undone by its inverse: each clip keeps
/// its keys, and what names a clip by index (an animation set's tag, a test
/// pose) follows it.
struct ClipOrderEdit {
    /// Old index -> new, over every clip of the document.
    std::vector<u32> remap;
    bool empty() const {
        return remap.empty();
    }
};
void Undo(wem::Document& document, const ClipOrderEdit& edit, u32 model);
void Redo(wem::Document& document, const ClipOrderEdit& edit, u32 model);

} // namespace whiteout::flakes::edit
