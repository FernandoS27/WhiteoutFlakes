#pragma once

// Opening a storage and listing what it holds, on any thread: nothing here is
// shown, or shared with what is. StorageBrowser runs it whole; a host that must
// not wait has a StorageLoader do it (storage_loader.h).

#include "io/storage/casc_registry.h"
#include "io/storage_list.h"

#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace whiteout::flakes::io {

class ProgressMonitor;

// Which kind `path` should be READ as, decided by what is actually on disk.
// Anything that is not a directory is a single archive; a directory is one of
// the three directory kinds. Split out so a caller that must make the same
// decision without opening anything — an extractor choosing which storage to ask
// first — agrees with the browser by construction.
//
// The subtle case is Warcraft III, where the two generations are not exclusive
// on disk. A Battle.net-managed classic install ("Warcraft III Legacy") is a
// Reforged install with the 1.2x game laid back over it: it keeps the Data/
// tree and the .build.info of what it replaced, while every model and texture
// it can actually show lives in root-level War3.mpq / War3x.mpq /
// War3Local.mpq / War3xLocal.mpq / Deprecated.mpq. Letting the marker decide
// opens that as CASC, succeeds, and enumerates nothing — which reads as a
// broken browser rather than as the wrong storage.
//
// So the rule is not "archives win": it is War3LegacyInstaller, the one file
// that marks the downgrade, that decides. A real Reforged install owns its
// content through CASC, and any .mpq sitting beside it is a leftover of an
// older patch holding nothing the CASC has not got a newer copy of — there,
// archives are ignored.
StorageKind ClassifyStorage(const std::string& path);

/// What to open, and with which names and keys.
struct StorageRequest {
    std::string root;
    std::optional<StorageKind> kind; ///< Unset: as ClassifyStorage says.
    /// See OpenWithArchives: in place of a directory's own archives, over a CASC,
    /// and nothing to a single archive or a folder.
    std::vector<std::string> archives;
    std::string productCode;  ///< Which build of the install: CascOpenKey::productCode.
    std::string listfilePath; ///< World of Warcraft's names, or Overwatch's.
    std::string tactKeyPath;
};

/// @brief The CASC of @p request, through the registry: browsing an install a
///        scene is already reading costs nothing and shows what that scene sees.
///        Null with @p error said.
std::shared_ptr<const SharedCasc> OpenStorageCasc(const StorageRequest& request, std::string& error,
                                                  ProgressMonitor* progress = nullptr);

/// @brief Every browsable file of an opened CASC, with the request's archives
///        over it. Null when @p progress was cancelled. A CASC already listed
///        for someone else, under the same names, is not walked again.
/// @param before The list kept of it from last time, or null.
StorageListPtr ListCasc(const std::shared_ptr<const SharedCasc>& casc, const StorageRequest& request,
                        const StorageList* before = nullptr, ProgressMonitor* progress = nullptr);

/// @brief The same of anything else @p kind says @p request is.
StorageListPtr ListFiles(const StorageRequest& request, StorageKind kind, std::string& error);

/// @brief @p base with more archives over it: what it names stays where both have
///        a file. An archive that will not open is skipped with a log line.
/// @param added How many entries the archives had.
StorageListPtr ListWithArchives(const StorageList& base, const std::vector<std::string>& archives, usize& added);

/// @brief One pointer for all lists that hold the same: a list equal to one
///        somebody still shows is dropped for that one.
StorageListPtr ShareStorageList(StorageListPtr list);

} // namespace whiteout::flakes::io
