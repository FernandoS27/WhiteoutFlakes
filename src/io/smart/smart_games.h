#pragma once

// The games whose own data sorts their files (SmartViewOfGame), one file each.

#include "io/smart/smart_words.h"
#include "io/storage_list.h"

#include <vector>

namespace whiteout::flakes::io {

class ProgressMonitor;
class SharedCasc;

/// What each has to work with: SmartViewOfGame's own.
struct SmartGame {
    const StorageList& list;
    const SharedCasc& casc;
    const SmartWords& words;
    std::vector<u8>& facts;
    ProgressMonitor& progress;
};

/// Null when the storage lacks what they read, or when cancelled.
StorageViewPtr SmartViewOfDiablo2(const SmartGame& game);
StorageViewPtr SmartViewOfDiablo3(const SmartGame& game);
StorageViewPtr SmartViewOfDiablo4(const SmartGame& game);
StorageViewPtr SmartViewOfOverwatch(const SmartGame& game);
StorageViewPtr SmartViewOfWow(const SmartGame& game);

} // namespace whiteout::flakes::io
