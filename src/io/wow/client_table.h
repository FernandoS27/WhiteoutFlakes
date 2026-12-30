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

// ---- Classic's layouts ---------------------------------------------------------
//
// The Classic clients (Era 1.15.9 to Mists 5.5.4 have the same) read most of
// retail's tables, some of them in an older layout. The readers count fields as
// retail does; these say where Classic has them.

/// Finds the fields of a table counted without its id, which one client keeps
/// beside them and another among them.
class FieldsBesideId {
public:
    explicit FieldsBesideId(const ::whiteout::database::Table& table);
    u32 operator()(u32 field) const {
        return field + (field >= id_ ? 1u : 0u);
    }

private:
    u32 id_; ///< The field that is the id; past them all where none is.
};

/// ChrRaces, of which three readers take a part.
inline constexpr ClientTableRef kChrRacesTable{"dbfilesclient/chrraces.db2", 1305311, 50};
struct ChrRacesFields {
    explicit ChrRacesFields(const ::whiteout::database::Table& races);
    u32 file = 1, name = 2, order = 27, bit = 28, side = 36, otherForm = 38, defaultClass = 39;
    u32 models = 41, textures = 45; ///< Each a race and a body, a man's, then a woman's.
    u32 helmet = 49;                ///< HelmetAnimScalingRaceID
};

} // namespace whiteout::flakes::io::wow
