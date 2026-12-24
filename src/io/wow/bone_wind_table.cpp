#include "io/wow/bone_wind_table.h"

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

// Path and the client's own fileDataIDs (its DB2 meta blocks carry them).
constexpr const char* kModifiersPath = "dbfilesclient/bonewindmodifiers.db2";
constexpr u32 kModifiersFileId = 1416756;
constexpr const char* kModelsPath = "dbfilesclient/bonewindmodifiermodel.db2";
constexpr u32 kModelsFileId = 1467254;

std::optional<db::Table> ReadTable(IContentProvider& provider, const char* path, u32 fileId) {
    auto bytes = provider.ReadFile(path);
    if (!bytes || bytes->empty())
        bytes = provider.ReadFile(ContentRef::FromFileId(fileId));
    if (!bytes || bytes->empty()) {
        if (FirstReportOf(path))
            std::fprintf(stderr, "[wow] bone wind: '%s' unreadable by path or by id %u\n", path, fileId);
        return std::nullopt;
    }
    db::Parser parser;
    std::optional<db::Table> table = parser.parse(std::move(*bytes));
    if (!table)
        std::fprintf(stderr, "[wow] bone wind: '%s' failed to parse\n", path);
    return table;
}

} // namespace

BoneWindParams CombineBoneWind(std::span<const BoneWindModifier> modifiers) {
    BoneWindParams out;
    // The divisor starts at 1 and becomes the period by one multiply at the
    // end (`shared[0x5AC] *= 3500`), which is the client's order of operations.
    f32 divisor = 1.0f;
    for (const BoneWindModifier& m : modifiers) {
        out.multiplier.x *= m.multiplier.x;
        out.multiplier.y *= m.multiplier.y;
        out.multiplier.z *= m.multiplier.z;
        if (m.phaseMultiplier > 0.0f && m.phaseMultiplier <= 3500.0f)
            divisor /= m.phaseMultiplier;
    }
    out.period = divisor * 3500.0f;
    return out;
}

bool BoneWindTable::Load(IContentProvider& provider) {
    if (loaded_)
        return true;
    std::optional<db::Table> modifiers = ReadTable(provider, kModifiersPath, kModifiersFileId);
    std::optional<db::Table> models = ReadTable(provider, kModelsPath, kModelsFileId);
    if (!modifiers || !models)
        return false;

    // `float Multiplier[3]`, `float PhaseMultiplier`.
    const auto& mf = modifiers->fields();
    if (mf.size() != 2 || mf[0].arrayCount != 3) {
        std::fprintf(stderr, "[wow] BoneWindModifiers has an unexpected layout (%zu fields)\n",
                     mf.size());
        return false;
    }
    modifiers_.clear();
    for (usize i = 0; i < modifiers->rowCount(); ++i) {
        const db::Row row = modifiers->row(i);
        if (row.isEncrypted())
            continue;
        BoneWindModifier m;
        m.multiplier = {row.getFloat(0, 0), row.getFloat(0, 1), row.getFloat(0, 2)};
        m.phaseMultiplier = row.getFloat(1);
        modifiers_.emplace(row.id(), m);
    }

    // `int FileDataID` (also the lookup key), `int BoneWindModifierID`. A
    // layout that keeps the FileDataID only in the relationship map reads it
    // from there.
    byModel_.clear();
    const bool inlineFile = models->fields().size() >= 2;
    for (usize i = 0; i < models->rowCount(); ++i) {
        const db::Row row = models->row(i);
        if (row.isEncrypted())
            continue;
        const std::optional<u32> relation = row.relationId();
        const u32 file = inlineFile ? static_cast<u32>(row.getInt(0)) : relation.value_or(0);
        const u32 modifier = static_cast<u32>(row.getInt(inlineFile ? 1 : 0));
        if (file != 0)
            byModel_[file].push_back(modifier);
    }

    loaded_ = true;
    std::printf("[wow] bone wind: %zu modifiers over %zu models\n", modifiers_.size(),
                byModel_.size());
    return true;
}

BoneWindParams BoneWindTable::ForModel(u32 fileDataId) const {
    std::vector<BoneWindModifier> rows;
    if (const auto it = byModel_.find(fileDataId); it != byModel_.end()) {
        for (const u32 id : it->second) {
            if (const auto m = modifiers_.find(id); m != modifiers_.end())
                rows.push_back(m->second);
        }
    }
    return CombineBoneWind(rows);
}

} // namespace whiteout::flakes::io::wow
