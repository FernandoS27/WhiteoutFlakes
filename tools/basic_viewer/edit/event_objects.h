#pragma once

// ============================================================================
// What a Warcraft III event object plays, as the editor offers it: a category
// and which row of that category's game table, picked from the rows the
// mounted game data holds (`io::ListEventRows`). The node keeps a name of its
// own; the `SNDxAHEA` a file needs is written from the two
// (`wem::EventObjectName`).
//
// Device-free.
// ============================================================================

#include "edit/node_edits.h"
#include "whiteout/flakes/event_data.h"
#include "whiteout/flakes/types.h"

#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace whiteout::flakes::edit {

/// The i18n key of @p category's name.
const char* EventCategoryKey(wem::EventCategory category);

/// The table @p category's code names a row of. None for a category whose code
/// is no row: a cape morph's is a number, and `None` has no code at all.
std::optional<io::EventTable> EventTableOf(wem::EventCategory category);

/// @p table's rows as the game data mounted now holds them, read again only
/// once the tables have moved. Empty while no Warcraft III data is mounted.
/// The editor's thread only.
const std::vector<io::EventRow>& EventRows(io::EventTable table);

/// The row of @p rows that @p code names, any case, or null.
const io::EventRow* FindEventRow(std::span<const io::EventRow> rows, std::string_view code);

/// A table's name for a row with its words apart: `HumanBloodLarge0` reads
/// "Human Blood Large 0". A code with no name reads as itself.
std::string EventRowTitle(const io::EventRow& row);

/// The indices of @p rows that @p query finds, best first: every word of it is
/// somewhere in the row's code, name or file, any case. A row whose code is the
/// query leads, then the codes and names that begin with it; ties keep the
/// table's order, behind the rows @p category is for (`Footprint` takes the
/// footprints of the splat table first, `Splat` the rest). An empty query
/// finds every row.
std::vector<u32> SearchEventRows(std::span<const io::EventRow> rows, std::string_view query,
                                 wem::EventCategory category);

/// @p node's properties with its event set to @p category and @p code. A name
/// that only spelled the old event (`SPLxHBL2`) follows to the new one, keeping
/// its fourth letter; a name of the user's own is left alone.
NodeProps WithEvent(const wem::NodeTree& tree, u32 node, wem::EventCategory category, std::string code);

/// What @p node plays, for a list row beside its name: the category's three
/// letters, the code, and the game's name for that row where its table has it
/// (`SPL HBL2  Human Blood Large 2`). Empty for a node that says no category.
std::string EventBrief(const wem::Node& node);

} // namespace whiteout::flakes::edit
