#pragma once

// ============================================================================
// The dope sheet's rows (EDIT_MODE_ANIMATION_NEXT_PLAN.md T3): a summary, then
// one row a node, each folding out into its tracks from the track table
// (`edit/anim_channels.h`). A row is a set of channels, so its key at a time is
// every key those channels hold there, and the key selection stays the
// timeline's own (`TimelineState::keys`): the bar, the menu and Delete act on
// it unchanged. Device-free.
// ============================================================================

#include "edit/anim_keys.h"
#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/fwd.h>

#include <span>
#include <vector>

namespace whiteout::flakes::edit {

namespace wem = ::whiteout::models::wem;

struct DopeRow {
    /// `Events` is a node's firings, folded out under it as a track is.
    enum class Kind : u8 { Summary, Node, Track, Events };
    Kind kind = Kind::Node;
    /// The node a node, track or events row is of.
    u32 node = ~0u;
    /// The channels it holds, ascending: a track's one, a node's every keyed
    /// track, the summary every node row's.
    std::vector<u32> channels;
    /// A node row folded out into its tracks.
    bool open = false;
    /// The event nodes whose firings it holds, ascending: an events row's and
    /// a node row's own node where it fires, the summary every node row's.
    std::vector<u32> events;
};

/// @p clip's rows: the summary, then a row for each node of @p selection, or
/// with none every node a channel keys or that fires in @p clip, in tree order;
/// a node in @p open followed by a row for each of its tracks @p clip keys and
/// one for its events. A transform track is a row only where @p filter's
/// T, R or S bit is on; other tracks have no such toggle. A node row holds only
/// what @p clip keys or fires; one holding none is still listed for a selected
/// node, so the selection reads as the rows.
std::vector<DopeRow> DopeRowsOf(const wem::Document& document, u32 model, u32 clip, std::span<const u32> selection,
                                std::span<const u32> open, u8 filter = kTrsAll);

/// @p row's key and event times in @p clip, ascending, once each.
std::vector<u32> RowKeyTimes(const wem::Document& document, u32 clip, const DopeRow& row);

/// The keys @p row holds at @p ms in @p clip: a node row's key is every key of
/// that node there, the summary's every key shown there.
std::vector<KeyRef> RowKeysAt(const wem::Document& document, u32 clip, const DopeRow& row, std::span<const u32> ms);

/// The events @p row holds at @p ms in @p clip, as `RowKeysAt` the keys.
std::vector<EventRef> RowEventsAt(const wem::Document& document, u32 clip, const DopeRow& row,
                                  std::span<const u32> ms);

/// The keys of rows @p first to @p last (inclusive) of @p rows between
/// @p fromMs and @p toMs (either order): a marquee across rows and time.
std::vector<KeyRef> KeysInBox(const wem::Document& document, u32 clip, std::span<const DopeRow> rows, u32 first,
                              u32 last, f32 fromMs, f32 toMs);
/// The events the same marquee takes.
std::vector<EventRef> EventsInBox(const wem::Document& document, u32 clip, std::span<const DopeRow> rows, u32 first,
                                  u32 last, f32 fromMs, f32 toMs);

} // namespace whiteout::flakes::edit
