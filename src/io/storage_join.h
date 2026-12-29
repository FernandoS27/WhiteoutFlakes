#pragma once

// The builds of one install shown together: a game and its test realm share a
// directory and most of their files' names, so each build but the first has a
// folder of its own at the top, in either look, with all that it has below.
//
// What comes out is one StorageList and one StorageView like any other. Which
// build a file is of is StorageList::BuildOf, and it is read by its ArchivePath
// through a provider of that build.

#include "io/storage_list.h"

#include <span>
#include <string>

namespace whiteout::flakes::io {

struct StorageBuildPart {
    std::string product; ///< StorageBuild::product.
    std::string name;    ///< The folder it gets. Not used of the first.
    StorageListPtr list; ///< Null for a first that is not shown.
    StorageViewPtr smart;
};

struct JoinedStorage {
    StorageListPtr list;
    StorageViewPtr smart; ///< Null when no part has one.
};

/// @brief Join @p parts: what is at the root, then the builds in folders. At least
///        one has a list.
JoinedStorage JoinBuilds(std::span<const StorageBuildPart> parts);

} // namespace whiteout::flakes::io
