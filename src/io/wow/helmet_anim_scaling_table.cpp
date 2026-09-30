#include "io/wow/helmet_anim_scaling_table.h"

#include "whiteout/flakes/content_provider.h"

#include <whiteout/database/parser.h>
#include <whiteout/database/table.h>
#include <whiteout/models/m2/m2.h>

#include <cstdio>
#include <optional>
#include <utility>

namespace whiteout::flakes::io::wow {

namespace db = ::whiteout::database;

namespace {

constexpr const char* kHelmetPath = "dbfilesclient/helmetanimscaling.db2";
constexpr u32 kHelmetFileId = 1348283;
constexpr const char* kRacesPath = "dbfilesclient/chrraces.db2";
constexpr u32 kRacesFileId = 1305311;
/// `ChrRaces` field 49, `HelmetAnimScalingRaceID` (in-memory `+0xBF`).
constexpr u32 kHelmetRaceField = 49;

std::optional<db::Table> ReadTable(IContentProvider& provider, const char* path, u32 fileId) {
    auto bytes = provider.ReadFile(path);
    if (!bytes || bytes->empty())
        bytes = provider.ReadFile(ContentRef::FromFileId(fileId));
    if (!bytes || bytes->empty())
        return std::nullopt;
    db::Parser parser;
    return parser.parse(std::move(*bytes));
}

} // namespace

bool HelmetAnimScalingTable::Load(IContentProvider& provider) {
    if (loaded_)
        return true;
    std::optional<db::Table> helmet = ReadTable(provider, kHelmetPath, kHelmetFileId);
    if (!helmet || helmet->fields().size() < 2) {
        std::fprintf(stderr, "[wow] helmet scaling: '%s' unreadable\n", kHelmetPath);
        return false;
    }
    rows_.clear();
    for (usize i = 0; i < helmet->rowCount(); ++i) {
        const db::Row row = helmet->row(i);
        if (row.isEncrypted())
            continue;
        HelmetAnimScalingRow r;
        r.raceId = static_cast<u32>(row.getInt(0));
        r.amount = row.getFloat(1);
        r.helmetGeosetVisDataId = row.relationId().value_or(0);
        rows_.push_back(r);
    }

    // The stand-in race is optional: without ChrRaces every race is its own.
    raceStandIn_.clear();
    if (std::optional<db::Table> races = ReadTable(provider, kRacesPath, kRacesFileId);
        races && races->fields().size() > kHelmetRaceField) {
        for (usize i = 0; i < races->rowCount(); ++i) {
            const db::Row row = races->row(i);
            if (row.isEncrypted())
                continue;
            const auto standIn = static_cast<i8>(row.getInt(kHelmetRaceField));
            if (standIn != 0)
                raceStandIn_.emplace(row.id(), static_cast<u32>(standIn));
        }
    }
    loaded_ = true;
    return true;
}

u32 HelmetAnimScalingTable::LookupRace(u32 race) const {
    const auto it = raceStandIn_.find(race);
    return it != raceStandIn_.end() ? it->second : race;
}

bool ApplyHelmetAnimScaling(const HelmetAnimScalingTable& table, u32 race, u32 key,
                            const ::whiteout::m2::Model& body,
                            std::vector<f32>& blendModificators) {
    const u32 lookup = table.LookupRace(race);
    if (!hasFlag(body.globalFlags.value, ::whiteout::m2::GlobalFlag::HelmetAnimScaling))
        return false;
    for (const HelmetAnimScalingRow& row : table.Rows()) {
        if (row.helmetGeosetVisDataId != key || row.raceId != lookup)
            continue;
        // `ScaleHelmetFlaggedBones` (0x1418C53E0).
        const f32 amount = key != 0 ? row.amount : 1.0f;
        blendModificators.resize(body.bones.size(), 1.0f);
        for (usize i = 0; i < body.bones.size(); ++i) {
            if (body.bones[i].flags & static_cast<u32>(::whiteout::m2::BoneFlag::HelmetAnimScaled))
                blendModificators[i] = amount;
        }
        return true;
    }
    return false;
}

} // namespace whiteout::flakes::io::wow
