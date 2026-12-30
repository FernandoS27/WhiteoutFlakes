#include "io/progress.h"
#include "io/wow/client_table.h"
#include "io/wow/creature_skin_table.h"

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

// Both spellings of each table, because neither alone reaches every install.
// The path is what an extracted `dbfilesclient/` dump answers to — and what a
// CASC root answers to only through a listfile, which is a 140 MB download this
// feature has no other use for. The fileDataID is what the root is actually
// keyed by, so it works with no listfile at all.
//
// Hardcoding an id is safe here in a way hardcoding a row position is not: a
// DB2's fileDataID is assigned once and never reissued. Both below are
// unchanged between the March and August 2026 community listfiles.
constexpr const char* kModelDataPath = "dbfilesclient/creaturemodeldata.db2";
constexpr const char* kDisplayInfoPath = "dbfilesclient/creaturedisplayinfo.db2";
constexpr u32 kModelDataFileId = 1365368;
constexpr u32 kDisplayInfoFileId = 1108759;

// ---- Column positions -------------------------------------------------------
//
// Read by index rather than through a bound Schema on purpose. A Schema has to
// name *every* column to bind — WDB5 and later match one-to-one against the
// file's field list — so a build that adds one unrelated column would fail the
// bind and take the whole feature with it. Nothing here needs the other 30.
//
// Both positions have been stable since Warlords moved these tables onto
// fileDataIDs, and both are checked below against a shape only that layout has:
// CreatureModelData opens with the 6-float GeoBox, and CreatureDisplayInfo ends
// with the texture-variation array. Verified against WOWSTATIC_12_1_0_68914.
constexpr u32 kModelDataGeoBox = 0;     // float[6]
constexpr u32 kModelDataFileDataId = 2; // the `.m2` this row describes
constexpr u32 kDisplayInfoModelId = 1;  // → CreatureModelData::ID
// → ParticleColor::ID. The index the 11.x client itself reads (its
// ReplaceMonsterSkin falls back to field 9 of this table), and the only column
// whose every non-zero value resolves to a ParticleColor row — 2694 of them,
// with no exception. Both checks agree, which is what makes it safe to hardcode.
constexpr u32 kDisplayInfoParticleColorId = 9;

// Its display is the relationship key.
constexpr ClientTableRef kGeosetTable{"dbfilesclient/creaturedisplayinfogeosetdata.db2", 1720141, 1};
constexpr u32 kGeosetGroup = 0; // less one
constexpr u32 kGeosetValue = 1;

bool ParseThrough(IContentProvider& provider, const char* path, u32 knownId, db::Parser& parser,
                  std::optional<db::Table>& out) {
    auto bytes = provider.ReadFile(path);
    // The id route, which is the only one a CASC root with no listfile has.
    // Not a retry of the *same* question in another spelling: without a
    // listfile the path cannot even be turned into an id, so this reaches an
    // install the branch above cannot.
    if (!bytes || bytes->empty())
        bytes = provider.ReadFile(ContentRef::FromFileId(knownId));
    if (!bytes || bytes->empty()) {
        // Both routes are gone, so this is the install, not the naming — say
        // which id was tried so the claim can be checked against a listfile.
        std::fprintf(stderr,
                     "[wow] creature tables: '%s' unreadable by path or by id %u — monster skins "
                     "stay unresolved\n",
                     path, knownId);
        return false;
    }
    out = parser.parse(std::move(*bytes));
    if (!out) {
        std::fprintf(stderr, "[wow] creature tables: '%s' failed to parse\n", path);
        for (const auto& issue : parser.getIssues())
            std::fprintf(stderr, "[wow]   %s\n", issue.c_str());
        return false;
    }
    return true;
}

} // namespace

bool ReadDisplayGeosets(IContentProvider& provider,
                        const std::function<std::vector<u16>*(u32 displayId)>& of) {
    const auto table = ReadClientTable(provider, kGeosetTable);
    for (usize i = 0; table && i < table->rowCount(); ++i) {
        const db::Row row = table->row(i);
        const auto display = row.isEncrypted() ? std::nullopt : row.relationId();
        if (std::vector<u16>* const geosets = display ? of(*display) : nullptr)
            geosets->push_back(
                static_cast<u16>((row.getUInt(kGeosetGroup) + 1) * 100 + row.getUInt(kGeosetValue)));
    }
    return table.has_value();
}

u32 ModelDataGeosetsField(const db::Table& models) {
    // Classic lacks the two speeds before it.
    constexpr usize kWithSpeeds = 34;
    return models.fields().size() < kWithSpeeds ? 16 : 18;
}

void CreatureSkinTable::Clear() {
    loaded_ = false;
    skins_.clear();
    skins_.shrink_to_fit();
    byModelFile_.clear();
}

bool CreatureSkinTable::Load(IContentProvider& provider, ProgressMonitor* progress) {
    if (loaded_)
        return true;

    db::Parser parser;
    std::optional<db::Table> models;
    std::optional<db::Table> displays;
    if (!ParseThrough(provider, kModelDataPath, kModelDataFileId, parser, models) ||
        !ParseThrough(provider, kDisplayInfoPath, kDisplayInfoFileId, parser, displays))
        return false;

    const auto& modelFields = models->fields();
    const auto& displayFields = displays->fields();
    if (modelFields.size() <= kModelDataFileDataId ||
        modelFields[kModelDataGeoBox].arrayCount != 6) {
        std::fprintf(stderr,
                     "[wow] CreatureModelData has an unexpected layout (%zu fields) — "
                     "monster skins stay unresolved\n",
                     modelFields.size());
        return false;
    }
    // The variation array is last. Three wide on older builds, four on retail —
    // read whichever it is rather than either number, so a build on the other
    // side of that change still resolves the slots it does have.
    if (displayFields.size() <= kDisplayInfoParticleColorId ||
        displayFields.back().arrayCount < 3) {
        std::fprintf(stderr,
                     "[wow] CreatureDisplayInfo has an unexpected layout (%zu fields) — "
                     "monster skins stay unresolved\n",
                     displayFields.size());
        return false;
    }
    const u32 variationField = static_cast<u32>(displayFields.size()) - 1;
    const u32 variationCount = std::min(displayFields.back().arrayCount, kMonsterSkinSlots);

    // CreatureModelData::ID → the `.m2` it names. Every display row is one
    // lookup into this.
    struct ModelRow {
        u32 fileId = 0;
        bool picksGeosets = false;
    };
    const u32 geosetsField = ModelDataGeosetsField(*models);
    const bool knowsGeosets = modelFields.size() > geosetsField;
    std::unordered_map<u32, ModelRow> fileByModelRow;
    fileByModelRow.reserve(models->rowCount());
    for (usize i = 0; i < models->rowCount(); ++i) {
        const db::Row row = models->row(i);
        if (row.isEncrypted())
            continue;
        const u32 fileId = static_cast<u32>(row.getUInt(kModelDataFileDataId));
        if (fileId != 0)
            fileByModelRow.emplace(
                row.id(), ModelRow{fileId, knowsGeosets && row.getUInt(geosetsField) != 0});
    }
    std::unordered_map<u32, std::vector<u16>> geosetsByDisplay;
    const bool hasGeosets =
        knowsGeosets &&
        ReadDisplayGeosets(provider, [&](u32 display) { return &geosetsByDisplay[display]; });

    // Paired rather than pushed straight into `skins_`: the runs have to be
    // contiguous per model, and the table lists displays by id, not by model.
    std::vector<std::pair<u32, MonsterSkin>> pairs;
    pairs.reserve(displays->rowCount());
    for (usize i = 0; i < displays->rowCount(); ++i) {
        const db::Row row = displays->row(i);
        if (row.isEncrypted())
            continue;
        const auto model = fileByModelRow.find(static_cast<u32>(row.getUInt(kDisplayInfoModelId)));
        if (model == fileByModelRow.end())
            continue;
        MonsterSkin skin;
        skin.displayId = row.id();
        skin.particleColorId = static_cast<u32>(row.getUInt(kDisplayInfoParticleColorId));
        bool any = skin.particleColorId != 0;
        for (u32 slot = 0; slot < variationCount; ++slot) {
            skin.texture[slot] = static_cast<u32>(row.getUInt(variationField, slot));
            any = any || skin.texture[slot] != 0;
        }
        if (hasGeosets && model->second.picksGeosets) {
            skin.geosets.emplace();
            if (const auto it = geosetsByDisplay.find(skin.displayId); it != geosetsByDisplay.end()) {
                skin.geosets = std::move(it->second);
                std::sort(skin.geosets->begin(), skin.geosets->end());
                any = true;
            }
        }
        // A display that fills nothing replaces nothing — the client's loop
        // skips an empty variation rather than blanking the slot — so it is not
        // a variation a picker should be able to land on. A colour counts as
        // filling something: 155 shipped rows recolour an emitter and name no
        // texture at all, and dropping those would lose exactly those looks.
        if (any)
            pairs.emplace_back(model->second.fileId, std::move(skin));
    }

    // By model, then by display id. The id order is what makes "variation 0"
    // the plain cow rather than whichever row the table happened to list first.
    std::sort(pairs.begin(), pairs.end(), [](const auto& a, const auto& b) {
        if (a.first != b.first)
            return a.first < b.first;
        return a.second.displayId < b.second.displayId;
    });

    skins_.clear();
    skins_.reserve(pairs.size());
    byModelFile_.clear();
    for (usize i = 0; i < pairs.size();) {
        const u32 file = pairs[i].first;
        const u32 begin = static_cast<u32>(skins_.size());
        u32 count = 0;
        for (; i < pairs.size() && pairs[i].first == file; ++i, ++count)
            skins_.push_back(std::move(pairs[i].second));
        byModelFile_.emplace(file, Range{begin, count});
    }

    loaded_ = true;
    std::printf("[wow] creature tables: %zu models, %zu skins\n", byModelFile_.size(),
                skins_.size());
    return true;
}

std::span<const MonsterSkin> CreatureSkinTable::ForModel(u32 modelFileDataId) const {
    const auto it = byModelFile_.find(modelFileDataId);
    if (it == byModelFile_.end())
        return {};
    return std::span<const MonsterSkin>(skins_).subspan(it->second.begin, it->second.count);
}

} // namespace whiteout::flakes::io::wow
