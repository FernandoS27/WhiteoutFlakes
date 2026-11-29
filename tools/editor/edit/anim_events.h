#pragma once

// The Animations workspace (anim_edits.h): a node's events in a clip.

#include "edit/anim_entries.h"
#include "edit/anim_key_write.h"
#include "edit/anim_keys.h"

#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/document.h>

#include <optional>
#include <span>
#include <string>
#include <vector>

namespace whiteout::flakes::edit {

namespace wem = ::whiteout::models::wem;

// ---- Events (CURVE §4.11) ---------------------------------------------------------------
//
// An event is a time with no value: a `ClipEvent` at a node, which MDX writes as
// its EventObject's KEVT. It is named as a key is, by its owner and its whole
// millisecond; two at one time on one node under one name are one event, as the
// export writes them once. None of these detaches the clip: an event's time is
// the clip's own already, and it has no curve to hold at the edges. `EventRef` is
// in `edit/anim_keys.h`.

/// The times @p node fires in @p clip, in whole milliseconds, ascending, once each.
std::vector<u32> EventTimes(const wem::Document& document, u32 clip, u32 node);

/// Whether @p clip fires @p event.
bool HasEvent(const wem::Document& document, u32 clip, const EventRef& event);

/// One clock per event node, as per channel (§1.4): an EventObject has one
/// global sequence or none, so a node that fires in a global loop fires in no
/// other clip, and one that fires in the animations in no global loop.
KeyGate CanKeyEvents(const wem::Document& document, u32 model, u32 clip, u32 node);

/// An event at @p ms of @p clip for @p node, named for the node as the import
/// names it, as one entry. Empty where `CanKeyEvents` refuses or it fires there.
AnimEdit AddEvent(wem::Document& document, u32 model, u32 clip, u32 node, u32 ms);

/// @p events of @p clip moved by @p offsetMs — or, with @p copy, copied there —
/// with no journal entry: a drag's write for one frame, on the base
/// `ResetKeyDrag` restores. Clamped to `[0, duration]`; one landing on another
/// merges with it. Returns where each ended, for the selection to follow.
std::vector<EventRef> ShiftEvents(wem::Document& document, u32 clip, std::span<const EventRef> events,
                                  i32 offsetMs, bool copy);

/// @p events' times scaled by @p factor about @p pivotMs, rounded and clamped
/// as `ScaleKeyTimes` does keys', with no journal entry. Returns where each
/// ended.
std::vector<EventRef> ScaleEventTimes(wem::Document& document, u32 clip, std::span<const EventRef> events,
                                      i32 pivotMs, f32 factor);

/// @p events taken out of @p clip, with no journal entry.
void RemoveEvents(wem::Document& document, u32 clip, std::span<const EventRef> events);

/// The key bar's time field on events: `ShiftEvents` as one entry.
AnimEdit MoveEvents(wem::Document& document, u32 model, u32 clip, std::span<const EventRef> events,
                    i32 offsetMs);

/// @p events erased, as one entry.
AnimEdit EraseEvents(wem::Document& document, u32 model, u32 clip, std::span<const EventRef> events);

/// What the event form edits of a firing (EDIT_MODE_SC2_PROFILE_PLAN.md S6.5):
/// what the game hands its handler. The transform is carried as read.
struct EventFields {
    std::string name;
    std::string option; ///< An `.m3` key's option string.
    u32 value = 0;
    u32 extra = 0; ///< An `.m3` key's extra parameter.
};
/// @p event's fields: the first firing of its node at its time. None when
/// @p clip has none there. A StarCraft II event object's name and option are
/// its own, which every key of it fires.
std::optional<EventFields> EventFieldsOf(const wem::Document& document, u32 clip, const EventRef& event);
/// @p event's fields set, as one entry.
AnimEdit SetEventFields(wem::Document& document, u32 model, u32 clip, const EventRef& event,
                        const EventFields& fields);
/// @p node's payload where it is a StarCraft II event object
/// (`wem::EventPayload::sc2Event`), else null.
const wem::EventPayload* Sc2EventObject(const wem::Document& document, u32 model, u32 node);

} // namespace whiteout::flakes::edit
