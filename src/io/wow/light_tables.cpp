#include "io/wow/light_tables.h"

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

struct TableFile {
    const char* path;
    u32 fileId;
    u32 fields;
};
constexpr TableFile kLight{"dbfilesclient/light.db2", 1375579, 5};
constexpr TableFile kLightParams{"dbfilesclient/lightparams.db2", 1334669, 32};
constexpr TableFile kLightData{"dbfilesclient/lightdata.db2", 1375580, 47};
constexpr TableFile kSsaoSettings{"dbfilesclient/ssaosettings.db2", 2056369, 8};
constexpr TableFile kZoneLight{"dbfilesclient/zonelight.db2", 1310253, 8};
constexpr TableFile kZoneLightPoint{"dbfilesclient/zonelightpoint.db2", 1310256, 2};
constexpr TableFile kMap{"dbfilesclient/map.db2", 1349477, 25};
constexpr TableFile kLiquidType{"dbfilesclient/liquidtype.db2", 1371380, 21};
constexpr TableFile kAreaTable{"dbfilesclient/areatable.db2", 1353545, 23};
constexpr TableFile kWorldShadow{"dbfilesclient/worldshadow.db2", 4680120, 4};
constexpr TableFile kLightWorldShadow{"dbfilesclient/lightworldshadow.db2", 4680119, 2};

std::optional<db::Table> Open(IContentProvider& provider, const TableFile& file) {
    auto bytes = provider.ReadFile(file.path);
    if (!bytes || bytes->empty())
        bytes = provider.ReadFile(ContentRef::FromFileId(file.fileId));
    if (!bytes || bytes->empty()) {
        std::fprintf(stderr, "[wow] light: '%s' unreadable by path or by id %u\n", file.path,
                     file.fileId);
        return std::nullopt;
    }
    db::Parser parser;
    std::optional<db::Table> table = parser.parse(std::move(*bytes));
    if (!table || table->fields().size() != file.fields) {
        std::fprintf(stderr, "[wow] light: '%s' has an unexpected layout\n", file.path);
        return std::nullopt;
    }
    return table;
}

Vector3f Vec3(const db::Row& row, u32 field) {
    return {row.getFloat(field, 0), row.getFloat(field, 1), row.getFloat(field, 2)};
}

Vector4f Vec4(const db::Row& row, u32 field) {
    return {row.getFloat(field, 0), row.getFloat(field, 1), row.getFloat(field, 2),
            row.getFloat(field, 3)};
}

u32 Color(const db::Row& row, u32 field) {
    return static_cast<u32>(row.getUInt(field)) & 0xFFFFFFu;
}

} // namespace

bool LightTables::Load(IContentProvider& provider) {
    if (loaded_)
        return true;
    std::optional<db::Table> light = Open(provider, kLight);
    std::optional<db::Table> params = Open(provider, kLightParams);
    std::optional<db::Table> data = Open(provider, kLightData);
    if (!light || !params || !data)
        return false;

    lights_.clear();
    for (usize i = 0; i < light->rowCount(); ++i) {
        const db::Row row = light->row(i);
        if (row.isEncrypted())
            continue;
        LightRow r;
        r.id = row.id();
        r.gameCoords = Vec3(row, 0);
        r.falloffStart = row.getFloat(1);
        r.falloffEnd = row.getFloat(2);
        // `DayNight_LightLoad` compares it as a signed 16-bit map id.
        r.continentId = static_cast<i16>(row.getUInt(3));
        for (u32 k = 0; k < 8; ++k)
            r.paramsId[k] = static_cast<u16>(row.getUInt(4, k));
        lights_.push_back(r);
    }

    params_.clear();
    for (usize i = 0; i < params->rowCount(); ++i) {
        const db::Row row = params->row(i);
        if (row.isEncrypted())
            continue;
        LightParamsRow r;
        r.id = row.id();
        r.overrideCelestialSphere = Vec3(row, 0);
        r.overrideSunPosition = Vec3(row, 1);
        r.glow = row.getFloat(5);
        r.flags = static_cast<i32>(row.getInt(10));
        r.sunPolarDeg = row.getFloat(12);
        r.sunAzimuthDeg = row.getFloat(13);
        r.sunAttenuationStart = row.getFloat(14);
        r.sunAttenuationEnd = row.getFloat(15);
        r.ssaoSettingsId = static_cast<u32>(row.getUInt(11));
        params_.emplace(r.id, r);
    }

    ssao_.clear();
    if (std::optional<db::Table> ssao = Open(provider, kSsaoSettings)) {
        for (usize i = 0; i < ssao->rowCount(); ++i) {
            const db::Row row = ssao->row(i);
            if (row.isEncrypted())
                continue;
            SsaoSettingsRow r;
            r.id = row.id();
            r.radius = row.getFloat(3);
            r.shadowMult = row.getFloat(4);
            r.shadowPower = row.getFloat(5);
            r.shadowClamp = row.getFloat(6);
            r.k = row.getFloat(7);
            ssao_.emplace(r.id, r);
        }
    }

    zoneLights_.clear();
    std::optional<db::Table> zones = Open(provider, kZoneLight);
    std::optional<db::Table> points = zones ? Open(provider, kZoneLightPoint) : std::nullopt;
    if (zones && points) {
        std::unordered_map<u32, usize> byId;
        for (usize i = 0; i < zones->rowCount(); ++i) {
            const db::Row row = zones->row(i);
            if (row.isEncrypted())
                continue;
            ZoneLightRow r;
            r.id = row.id();
            r.mapId = static_cast<i32>(row.getInt(1));
            r.lightId = static_cast<u32>(row.getUInt(2));
            r.zMin = row.getFloat(4);
            r.zMax = row.getFloat(5);
            r.flags = static_cast<i32>(row.getInt(6));
            byId.emplace(r.id, zoneLights_.size());
            zoneLights_.push_back(std::move(r));
        }
        // Each point names its polygon through the relationship map; the ring
        // runs in PointOrder.
        std::vector<std::vector<std::pair<i64, Vector2f>>> rings(zoneLights_.size());
        for (usize i = 0; i < points->rowCount(); ++i) {
            const db::Row row = points->row(i);
            const std::optional<u32> parent = row.relationId();
            if (row.isEncrypted() || !parent)
                continue;
            const auto it = byId.find(*parent);
            if (it == byId.end())
                continue;
            rings[it->second].push_back({row.getInt(1), {row.getFloat(0, 0), row.getFloat(0, 1)}});
        }
        for (usize z = 0; z < zoneLights_.size(); ++z) {
            std::stable_sort(rings[z].begin(), rings[z].end(),
                             [](const auto& a, const auto& b) { return a.first < b.first; });
            if (rings[z].empty() || rings[z].back().first != static_cast<i64>(rings[z].size()))
                continue;
            for (const auto& [order, point] : rings[z])
                zoneLights_[z].points.push_back(point);
        }
    }

    groupedZoneMaps_.clear();
    singleUnderwaterFogMaps_.clear();
    if (std::optional<db::Table> maps = Open(provider, kMap)) {
        for (usize i = 0; i < maps->rowCount(); ++i) {
            const db::Row row = maps->row(i);
            if (row.isEncrypted())
                continue;
            if ((row.getUInt(24, 1) & (1u << 27)) == 0)
                groupedZoneMaps_.insert(static_cast<i32>(row.id()));
            if ((row.getUInt(24, 2) & 0x2u) != 0)
                singleUnderwaterFogMaps_.insert(static_cast<i32>(row.id()));
        }
    }

    liquidTypes_.clear();
    if (std::optional<db::Table> liquids = Open(provider, kLiquidType)) {
        for (usize i = 0; i < liquids->rowCount(); ++i) {
            const db::Row row = liquids->row(i);
            if (row.isEncrypted())
                continue;
            LiquidTypeRow r;
            r.id = row.id();
            r.maxDarkenDepth = row.getFloat(6);
            r.fogDarken = row.getFloat(7);
            r.ambientDarken = row.getFloat(8);
            r.directDarken = row.getFloat(9);
            r.lightParamsId = static_cast<u16>(row.getUInt(10));
            liquidTypes_.emplace(r.id, r);
        }
    }

    areas_.clear();
    if (std::optional<db::Table> areas = Open(provider, kAreaTable)) {
        for (usize i = 0; i < areas->rowCount(); ++i) {
            const db::Row row = areas->row(i);
            if (row.isEncrypted())
                continue;
            AreaRow r;
            r.id = row.id();
            r.parentAreaId = static_cast<u16>(row.getUInt(3));
            r.ambientMultiplier = row.getFloat(14);
            r.flags = static_cast<u32>(row.getUInt(21, 0));
            areas_.emplace(r.id, r);
        }
    }

    keys_.clear();
    for (usize i = 0; i < data->rowCount(); ++i) {
        const db::Row row = data->row(i);
        if (row.isEncrypted())
            continue;
        LightDataRow r;
        r.id = row.id();
        r.paramsId = static_cast<u16>(row.getUInt(0));
        r.time = static_cast<u16>(row.getUInt(1));
        r.direct = Color(row, 2);
        r.ambient = Color(row, 3);
        r.skyFog = Color(row, 9);
        r.sun = Color(row, 10);
        r.fogEnd = row.getFloat(20);
        r.fogScaler = row.getFloat(21);
        r.fogDensity = row.getFloat(22);
        r.fogHeight = row.getFloat(23);
        r.fogHeightScaler = row.getFloat(24);
        r.fogHeightDensity = row.getFloat(25);
        r.fogZScalar = row.getFloat(26);
        r.mainFogStartDist = row.getFloat(27);
        r.mainFogEndDist = row.getFloat(28);
        r.sunFogAngle = row.getFloat(29);
        r.horizon = Color(row, 33);
        r.ground = Color(row, 34);
        r.endFogColor = Color(row, 35);
        r.endFogColorDistance = row.getFloat(36);
        r.fogStartOffset = row.getFloat(37);
        r.sunFogColor = Color(row, 38);
        r.sunFogStrength = row.getFloat(39);
        r.fogHeightColor = Color(row, 40);
        r.endFogHeightColor = Color(row, 41);
        r.field43 = row.getFloat(43);
        r.fogHeightCoefficients = Vec4(row, 44);
        r.mainFogCoefficients = Vec4(row, 45);
        r.heightDensityFogCoefficients = Vec4(row, 46);
        keys_.push_back(r);
    }
    // The parent index orders a params id's keys by time (`LightData` meta +0x98);
    // no params id repeats a time.
    std::sort(keys_.begin(), keys_.end(), [](const LightDataRow& a, const LightDataRow& b) {
        return a.paramsId != b.paramsId ? a.paramsId < b.paramsId : a.time < b.time;
    });
    keyRange_.clear();
    for (usize i = 0; i < keys_.size();) {
        usize j = i;
        while (j < keys_.size() && keys_[j].paramsId == keys_[i].paramsId)
            ++j;
        keyRange_.emplace(keys_[i].paramsId, std::make_pair(i, j - i));
        i = j;
    }

    worldShadows_.clear();
    if (std::optional<db::Table> shadows = Open(provider, kWorldShadow)) {
        for (usize i = 0; i < shadows->rowCount(); ++i) {
            const db::Row row = shadows->row(i);
            if (row.isEncrypted())
                continue;
            WorldShadowRow r;
            r.id = row.id();
            r.speed = {row.getFloat(0, 0), row.getFloat(0, 1)};
            r.textureFileId = static_cast<u32>(row.getUInt(1));
            r.scale = static_cast<i32>(row.getInt(2));
            r.intensity = row.getFloat(3);
            worldShadows_.emplace(r.id, r);
        }
    }
    worldShadowKeys_.clear();
    worldShadowKeyRange_.clear();
    if (std::optional<db::Table> lws = Open(provider, kLightWorldShadow)) {
        std::unordered_map<u32, u16> keyTime;
        for (const LightDataRow& k : keys_)
            keyTime.emplace(k.id, k.time);
        std::vector<std::pair<u32, LightWorldShadowKey>> rows;
        for (usize i = 0; i < lws->rowCount(); ++i) {
            const db::Row row = lws->row(i);
            const std::optional<u32> parent = row.relationId();
            if (row.isEncrypted() || !parent)
                continue;
            LightWorldShadowKey k;
            k.worldShadowId = static_cast<u32>(row.getUInt(0));
            if (const auto it = keyTime.find(static_cast<u32>(row.getUInt(1))); it != keyTime.end())
                k.time = it->second;
            rows.emplace_back(*parent, k);
        }
        std::stable_sort(rows.begin(), rows.end(),
                         [](const auto& a, const auto& b) { return a.first < b.first; });
        for (usize i = 0; i < rows.size();) {
            usize j = i;
            while (j < rows.size() && rows[j].first == rows[i].first)
                worldShadowKeys_.push_back(rows[j++].second);
            worldShadowKeyRange_.emplace(rows[i].first, std::make_pair(i, j - i));
            i = j;
        }
    }

    loaded_ = true;
    std::printf("[wow] light: %zu lights, %zu params, %zu keys, %zu zone polygons\n", lights_.size(),
                params_.size(), keys_.size(), zoneLights_.size());
    return true;
}

const LightRow* LightTables::FindLight(u32 id) const {
    for (const LightRow& r : lights_) {
        if (r.id == id)
            return &r;
    }
    return nullptr;
}

const LightParamsRow* LightTables::FindParams(u32 id) const {
    const auto it = params_.find(id);
    return it == params_.end() ? nullptr : &it->second;
}

const SsaoSettingsRow* LightTables::FindSsao(u32 id) const {
    const auto it = ssao_.find(id);
    return it == ssao_.end() ? nullptr : &it->second;
}

std::span<const LightDataRow> LightTables::Keys(u32 paramsId) const {
    const auto it = keyRange_.find(paramsId);
    if (it == keyRange_.end())
        return {};
    return std::span<const LightDataRow>(keys_).subspan(it->second.first, it->second.second);
}

std::span<const LightWorldShadowKey> LightTables::WorldShadowKeys(u32 paramsId) const {
    const auto it = worldShadowKeyRange_.find(paramsId);
    if (it == worldShadowKeyRange_.end())
        return {};
    return std::span<const LightWorldShadowKey>(worldShadowKeys_).subspan(it->second.first, it->second.second);
}

const WorldShadowRow* LightTables::FindWorldShadow(u32 id) const {
    const auto it = worldShadows_.find(id);
    return it != worldShadows_.end() ? &it->second : nullptr;
}

const AreaRow* LightTables::FindArea(u32 id) const {
    const auto it = areas_.find(id);
    return it != areas_.end() ? &it->second : nullptr;
}

const LiquidTypeRow* LightTables::FindLiquidType(u32 id) const {
    const auto it = liquidTypes_.find(id);
    return it != liquidTypes_.end() ? &it->second : nullptr;
}

u32 LightTables::GlobalLightFor(i32 continentId) const {
    u32 global = 1;
    for (const LightRow& r : lights_) {
        if (r.continentId != continentId)
            continue;
        const Vector3f& p = r.gameCoords;
        if (p.x * p.x + p.y * p.y + p.z * p.z < 2.3841858e-7f)
            global = r.id;
    }
    return global;
}

} // namespace whiteout::flakes::io::wow
