#pragma once

// Smart Explore's folders: a storage's files sorted by what they are, over the
// list Raw shows by path. Everything they are made from is in the install.
//
// Names alone put StarCraft II's and Heroes' nested mods into one tree, Warcraft
// III's art tiers into another, and cut long folders up. Diablo III, Diablo IV,
// Overwatch and World of Warcraft say more, in their game data: what a model is,
// what it is called and where it belongs. Reading that takes a second or two, so
// what the names give is there first.

#include "io/smart/smart_words.h"
#include "io/storage_list.h"

#include <functional>
#include <span>
#include <string>
#include <vector>

namespace whiteout::flakes::io {

class ProgressMonitor;
class SharedCasc;

/// @brief Whether there is a Smart look at such a storage at all: not at a loose
///        folder or a single archive, whose folders are somebody's own.
bool HasSmartView(const StorageInfo& info);
/// @brief Whether the game's data says more than its names (SmartViewOfGame).
bool SmartReadsGame(const StorageInfo& info);

/// @brief The view as far as names tell. Null when there is none.
StorageViewPtr SmartViewByName(const StorageList& list, const SmartWords& words);

/// @brief The view with what @p casc says of its files. Null when that cannot be
///        read, or was cancelled: SmartViewByName is still good then.
/// @param facts What was read last time (StorageKeepPaths::facts), or empty: a
///        file that is still the same is not read again. Replaced by what is good
///        next time.
StorageViewPtr SmartViewOfGame(const StorageList& list, const SharedCasc& casc, const SmartWords& words,
                               std::vector<u8>& facts, ProgressMonitor* progress = nullptr);

/// @brief What a kept view depends on beside its list: the words, and the way it
///        is made.
std::string SmartViewStamp(const SmartWords& words);

} // namespace whiteout::flakes::io
