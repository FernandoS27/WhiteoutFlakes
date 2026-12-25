#pragma once

// Storage lists kept on disk between runs, so that a game's folders show before
// its storage is open: reading a list back takes 1 to 25 ms, opening the storage
// up to 4 s. What is read back is only ever shown, never trusted: whoever shows
// it lists the opened storage again and takes the new list where they differ.
//
// A file is written under another name and moved into place, and it is refused
// when it is damaged, cut short or of another version of this program. Files not
// used for 90 days are deleted. They stay on this computer.

#include "io/storage_list.h"

#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace whiteout::flakes::io {

/// @brief Where the lists are kept, for the whole program; empty, as at first,
///        for nowhere. Before the first open.
void SetStorageKeepFolder(std::filesystem::path folder);
std::filesystem::path StorageKeepFolder();

/// The files kept for one build of one install.
struct StorageKeepPaths {
    std::filesystem::path list;  ///< The files and the folders the storage has.
    std::filesystem::path smart; ///< Smart Explore's folders over that list.
    std::filesystem::path facts; ///< What was read from the game to make those.
};
/// @brief For the storage at @p root, of the build with @p productCode. Empty
///        when nothing is kept.
StorageKeepPaths StorageKeepPathsOf(const std::string& root, std::string_view productCode);

/// @brief Write @p list to @p file. False when it cannot.
bool KeepStorageList(const std::filesystem::path& file, const StorageList& list);
/// @brief The list kept in @p file; null when there is none to be had.
StorageListPtr LoadStorageList(const std::filesystem::path& file);

/// @brief The same for folders made over the list of hash @p listHash, as of
///        @p stamp: whatever else they depend on. Another's are refused.
bool KeepStorageView(const std::filesystem::path& file, const StorageView& view, u64 listHash,
                     std::string_view stamp);
StorageViewPtr LoadStorageView(const std::filesystem::path& file, u64 listHash, std::string_view stamp);

/// @brief The same for any bytes.
bool KeepStorageFacts(const std::filesystem::path& file, std::span<const u8> facts, std::string_view stamp);
std::vector<u8> LoadStorageFacts(const std::filesystem::path& file, std::string_view stamp);

/// @brief Delete the kept files nobody used for 90 days. Once a run is enough.
void DropOldStorageKeeps();

} // namespace whiteout::flakes::io
