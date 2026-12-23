#pragma once

// ============================================================================
// Copy and Paste of keys in Animations (EDIT_MODE_REFINEMENT_PLAN.md §11.2): the
// picked keys and events taken off the timeline, and put back at the playhead,
// in this animation or another one, on the nodes they came from or on others,
// in this model or another. One clipboard for the program, as the nodes' is
// (edit/node_clipboard.h): the hotkeys, the key menu, `keys_copy` and
// `keys_paste` fill and read the same.
// ============================================================================

#include "edit/anim_clip_read.h"
#include "edit/anim_entries.h"
#include "edit/anim_keys.h"
#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/anim/clip.h>
#include <whiteout/models/wem/document.h>

#include <span>
#include <string>
#include <vector>

namespace whiteout::flakes::edit {

namespace wem = ::whiteout::models::wem;

class EditSession;

/// One track's copied keys.
struct ClipboardTrack {
    wem::TrackTarget target;
    wem::geom::AttrType type = wem::geom::AttrType::F32;
    /// The keys alone, with their own tangents, their times from the earliest
    /// key or event copied.
    wem::SubTrack keys;
    /// The node keyed, which a paste into another model finds by name; empty
    /// for a track that is no node's.
    std::string node;
    wem::NodeKind nodeKind = wem::NodeKind::Bone;
    /// What the track rests at there: a paste on another rest carries how far
    /// the keys stand from it.
    std::vector<u8> rest;
};

struct ClipboardEvent {
    wem::ClipEvent event; ///< Its time from the earliest key or event copied.
    std::string node;
};

/// What Copy Keys holds.
struct KeyClipboard {
    std::vector<ClipboardTrack> tracks;
    std::vector<ClipboardEvent> events;
    /// Where it came from: back in the same model a track goes on by what it
    /// names, in another by its node's name.
    u64 session = 0;
    u32 model = 0;
    wem::ProfileId profile = wem::ProfileId::Generic;
    wem::RigConvention rig{};

    bool empty() const {
        return tracks.empty() && events.empty();
    }
    /// The keys and events held.
    u32 Count() const;
};

/// The program's clipboard.
KeyClipboard& SharedKeyClipboard();

/// @p keys and @p events of @p clip, those that exist.
KeyClipboard CopyKeysToClipboard(const wem::Document& document, u32 model, u32 clip, std::span<const KeyRef> keys,
                                 std::span<const EventRef> events, u64 session);

/// What the timeline shows, for keys of one node or one layer to go on.
struct KeyPasteOn {
    u64 session = 0; ///< The document's (`EditSession::Serial`).
    std::span<const u32> nodes;
    /// The layer the track bar is on, in place of the nodes.
    std::span<const TrackLane> lanes;
    /// The layer of the clip a track it does not key yet goes into
    /// (`TimelineState::container`).
    u32 container = 0;
};

/// Why a paste wrote nothing.
enum class KeyPasteRefusal : u8 {
    None,
    Empty,   ///< Nothing is copied.
    NoClip,  ///< No animation to paste into.
    Rig,     ///< The other model stores its bones another way.
    NoTrack, ///< Nothing here has the name or the kind of what was copied.
    Clock,   ///< Every track is a global loop's, or the animations' under a loop.
    Past,    ///< Every key lands past the animation's end.
};

struct KeyPasteOutcome {
    AnimEdit edit;
    KeyPasteRefusal refusal = KeyPasteRefusal::None;
    /// The keys and events as pasted, for the selection, and the nodes they are
    /// on, each ascending.
    std::vector<KeyRef> keys;
    std::vector<EventRef> events;
    std::vector<u32> nodes;
    /// Left out: past the animation's end, or with no track here to go on.
    u32 past = 0;
    u32 unplaced = 0;

    u32 Count() const {
        return static_cast<u32>(keys.size() + events.size());
    }
};

/// @p from pasted into @p clip, its earliest key at @p ms, as one entry the
/// caller commits. A key it lands on is replaced and the ones between stay.
/// Keys of one node go on every node of @p on; those of several go back on
/// their own. A track the clip does not key takes the copied controller, and
/// one it does keeps its own, the pasted tangents converted.
KeyPasteOutcome PasteKeys(wem::Document& document, u32 model, u32 clip, u32 ms, const KeyClipboard& from,
                          const KeyPasteOn& on);

} // namespace whiteout::flakes::edit
