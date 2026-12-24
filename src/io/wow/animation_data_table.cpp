#include "io/wow/animation_data_table.h"

#include "io/wow/unreadable_table.h"
#include "whiteout/flakes/content_provider.h"

#include <whiteout/database/parser.h>
#include <whiteout/database/table.h>

#include <cstdio>
#include <optional>
#include <utility>

namespace whiteout::flakes::io::wow {

namespace db = ::whiteout::database;

namespace {

constexpr const char* kAnimationDataPath = "dbfilesclient/animationdata.db2";
constexpr u32 kAnimationDataFileId = 1375431;

constexpr u32 kBehaviorId = 2;
constexpr u32 kFlags = 3;
constexpr u32 kFields = 4;

/// `Flags[0]` bit the unit path forces full alignment on.
constexpr u32 kForcesGroundAlignment = 0x200;

} // namespace

bool AnimationDataTable::Load(IContentProvider& provider) {
    if (loaded_)
        return true;
    auto bytes = provider.ReadFile(kAnimationDataPath);
    if (!bytes || bytes->empty())
        bytes = provider.ReadFile(ContentRef::FromFileId(kAnimationDataFileId));
    if (!bytes || bytes->empty()) {
        if (FirstReportOf(kAnimationDataPath))
            std::fprintf(stderr, "[wow] animation data: '%s' unreadable by path or by id %u\n",
                         kAnimationDataPath, kAnimationDataFileId);
        return false;
    }
    db::Parser parser;
    std::optional<db::Table> table = parser.parse(std::move(*bytes));
    if (!table || table->fields().size() != kFields) {
        std::fprintf(stderr, "[wow] animation data: '%s' has an unexpected layout\n",
                     kAnimationDataPath);
        return false;
    }
    rows_.clear();
    for (usize i = 0; i < table->rowCount(); ++i) {
        const db::Row row = table->row(i);
        if (row.isEncrypted())
            continue;
        rows_[row.id()] = {static_cast<u32>(row.getInt(kBehaviorId)),
                           static_cast<u32>(row.getInt(kFlags, 0))};
    }
    loaded_ = true;
    return true;
}

bool AnimationDataTable::ForcesGroundAlignment(u32 animationId) const {
    const auto row = rows_.find(animationId);
    if (row == rows_.end())
        return false;
    const auto behavior = rows_.find(row->second.behaviorId);
    return behavior != rows_.end() && (behavior->second.flags0 & kForcesGroundAlignment) != 0;
}

} // namespace whiteout::flakes::io::wow
