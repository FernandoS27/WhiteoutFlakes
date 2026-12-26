#pragma once

#include "whiteout/flakes/types.h"

#include <whiteout/database/table.h>

#include <optional>
#include <vector>

namespace whiteout::flakes::io {
class IContentProvider;
}

namespace whiteout::flakes::io::wow {

/// Where a client table is: its path for an extracted dump or a root with a
/// listfile, its fileDataID (assigned once, never reissued) for one without.
struct ClientTableRef {
    const char* path = nullptr;
    u32 fileId = 0;
    /// The highest field index the caller reads. A build whose table is
    /// narrower is refused, which turns the feature off rather than reading
    /// another column.
    u32 lastField = 0;
};

/// Read and parse @p ref. Empty, and said once on stderr, when the table is
/// missing, does not parse or is too narrow.
std::optional<::whiteout::database::Table> ReadClientTable(IContentProvider& provider,
                                                           const ClientTableRef& ref);

/// The same for the bytes of @p ref, which somebody else has read.
std::optional<::whiteout::database::Table> ParseClientTable(std::optional<std::vector<u8>> bytes,
                                                            const ClientTableRef& ref);

} // namespace whiteout::flakes::io::wow
