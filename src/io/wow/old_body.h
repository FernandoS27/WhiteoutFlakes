#pragma once

// ============================================================================
// The bodies characters had before Warlords of Draenor: `humanmale.m2` beside
// today's `humanmale_hd.m2`. The game still ships them, but no ChrModel names
// one, and CharSections, which said what goes on them, went with Shadowlands.
// What is left says nearly all of it again:
//
//   the pictures' own names     `humanmalefacelower03_07`: face 3 on skin 7
//   CharHairGeosets             the submesh of each hair style
//   CharacterFacialHairStyles   those of a beard, of tusks or of earrings
//   today's body of the race    what the options are called, their swatches and
//                               who may have which: its first choices are the
//                               old ones, in the old order
//   layout 153                  the old 512x512 sheet, which a few bodies of the
//                               game's own characters still have
//
// What nothing says any more is which painted scalp goes under which hair, and
// which of two pictures the hair has. Those few numbers are kept in old_body.cpp,
// from 8.3.7's CharSections, which the rest was checked against.
//
// Some of the files are not whole any more. The human man's has lost its hair,
// and those of orcs, tauren, troll women and draenei women most of the body.
// ============================================================================

#include "io/wow/chr_customization_table.h"
#include "whiteout/flakes/types.h"

#include <functional>
#include <utility>
#include <vector>

namespace whiteout::flakes::io {
class IContentProvider;
}

namespace whiteout::flakes::io::wow {

struct OldBody {
    ChrModelInfo info; ///< But for what goes by its layout.
    std::vector<std::pair<u32, ChoiceElement>> elements; ///< By choice.
};

/// Those the install has. They go by name, so one without a listfile has none.
/// @p tables are those of today's bodies; @p listed says whether the game knows
/// a file for a texture, as it does not a few it ships.
std::vector<OldBody> ReadOldBodies(IContentProvider& provider, const ChrCustomizationTable& tables,
                                   const std::function<bool(u32 fileId)>& listed);

} // namespace whiteout::flakes::io::wow
