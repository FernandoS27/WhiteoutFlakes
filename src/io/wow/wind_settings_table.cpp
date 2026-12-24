#include "io/wow/wind_settings_table.h"

#include "io/wow/unreadable_table.h"
#include "whiteout/flakes/content_provider.h"

#include <whiteout/database/parser.h>
#include <whiteout/database/table.h>

#include <algorithm>
#include <cstdio>
#include <optional>
#include <utility>

namespace whiteout::flakes::io::wow {

namespace db = ::whiteout::database;

namespace {

constexpr const char* kWindSettingsPath = "dbfilesclient/windsettings.db2";
constexpr u32 kWindSettingsFileId = 943871;

// Field order of the client's meta.
constexpr u32 kBaseDir = 0;
constexpr u32 kVarianceDir = 1;
constexpr u32 kMaxStepDir = 2;
constexpr u32 kBaseMag = 3;
constexpr u32 kVarianceMagOver = 4;
constexpr u32 kVarianceMagUnder = 5;
constexpr u32 kMaxStepMag = 6;
constexpr u32 kFlags = 9;
constexpr u32 kFields = 10;

Vector3f Vec(const db::Row& row, u32 field) {
    return {row.getFloat(field, 0), row.getFloat(field, 1), row.getFloat(field, 2)};
}

} // namespace

bool WindSettingsTable::Load(IContentProvider& provider) {
    if (loaded_)
        return true;
    auto bytes = provider.ReadFile(kWindSettingsPath);
    if (!bytes || bytes->empty())
        bytes = provider.ReadFile(ContentRef::FromFileId(kWindSettingsFileId));
    if (!bytes || bytes->empty()) {
        if (FirstReportOf(kWindSettingsPath))
            std::fprintf(stderr, "[wow] wind settings: '%s' unreadable by path or by id %u\n",
                         kWindSettingsPath, kWindSettingsFileId);
        return false;
    }
    db::Parser parser;
    std::optional<db::Table> table = parser.parse(std::move(*bytes));
    if (!table || table->fields().size() != kFields || table->fields()[kBaseDir].arrayCount != 3) {
        std::fprintf(stderr, "[wow] wind settings: '%s' has an unexpected layout\n",
                     kWindSettingsPath);
        return false;
    }

    rows_.clear();
    for (usize i = 0; i < table->rowCount(); ++i) {
        const db::Row row = table->row(i);
        if (row.isEncrypted())
            continue;
        WindSettingsRow r;
        r.id = row.id();
        r.baseDir = Vec(row, kBaseDir);
        r.varianceDir = Vec(row, kVarianceDir);
        r.maxStepDir = Vec(row, kMaxStepDir);
        r.baseMag = row.getFloat(kBaseMag);
        r.varianceMagOver = row.getFloat(kVarianceMagOver);
        r.varianceMagUnder = row.getFloat(kVarianceMagUnder);
        // `sub_141AECC40` caps the step at load.
        r.maxStepMag = std::min(row.getFloat(kMaxStepMag), 0.5f);
        r.flags = static_cast<i32>(row.getInt(kFlags));
        rows_.push_back(r);
    }
    loaded_ = true;
    std::printf("[wow] wind settings: %zu rows\n", rows_.size());
    return true;
}

const WindSettingsRow* WindSettingsTable::Find(u32 id) const {
    for (const WindSettingsRow& r : rows_) {
        if (r.id == id)
            return &r;
    }
    return nullptr;
}

} // namespace whiteout::flakes::io::wow
