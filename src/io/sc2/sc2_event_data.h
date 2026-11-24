#pragma once

// ============================================================================
// What a StarCraft II or Heroes event's option can name, as the installed game
// lists it, for the editor's pickers: the sounds (`Evt_Sound`) and lights
// (`Evt_Light`) of every mod's and campaign's GameData, and the splat models
// under `Assets/Splats/` (`Evt_Splat`). A map's own data is its alone, so no
// map is read.
// ============================================================================

#include "whiteout/flakes/event_data.h"
#include "whiteout/flakes/types.h"

#include <string>
#include <string_view>
#include <vector>

namespace whiteout::flakes::io {

class IContentProvider;
class ProgressMonitor;

enum class Sc2EventList : u8 { Sounds, Lights, Splats, Count };

/// Each list once by its option (`EventRow::code`), sorted any case, with the
/// mod or campaign that adds it as `asset`.
struct Sc2EventLists {
    std::vector<EventRow> rows[static_cast<usize>(Sc2EventList::Count)];

    const std::vector<EventRow>& Of(Sc2EventList list) const {
        return rows[static_cast<usize>(list)];
    }
};

/// The ids of @p xml's @p element records, in the file's order (`<CSound
/// id="…">`): not a class default (`default="1"`), which only the data's own
/// records inherit from, nor a `##id##` template.
std::vector<std::string> GameDataIds(std::string_view xml, std::string_view element);

/// The lists @p provider's install holds: StarCraft II's folders, or Heroes'
/// when @p heroes. Lists the whole storage, so it belongs on a task.
Sc2EventLists ReadSc2EventLists(IContentProvider& provider, bool heroes, ProgressMonitor* progress);

} // namespace whiteout::flakes::io
