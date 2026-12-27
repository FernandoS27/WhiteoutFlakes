#include "io/wow/light_tables.h"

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

struct TableFile {
    const char* path;
    u32 fileId;
    u32 fields;
    u32 before = 0; ///< How many it had in 12.1.0, for one that 12.1.7 changed.
};
constexpr TableFile kLight{"dbfilesclient/light.db2", 1375579, 5};
constexpr TableFile kLightParams{"dbfilesclient/lightparams.db2", 1334669, 39, 32};
constexpr TableFile kLightData{"dbfilesclient/lightdata.db2", 1375580, 63, 47};
constexpr TableFile kSsaoSettings{"dbfilesclient/ssaosettings.db2", 2056369, 8};
constexpr TableFile kZoneLight{"dbfilesclient/zonelight.db2", 1310253, 8};
constexpr TableFile kZoneLightPoint{"dbfilesclient/zonelightpoint.db2", 1310256, 2};
constexpr TableFile kMap{"dbfilesclient/map.db2", 1349477, 26, 25};
constexpr TableFile kLiquidType{"dbfilesclient/liquidtype.db2", 1371380, 21};
constexpr TableFile kLiquidMaterial{"dbfilesclient/liquidmaterial.db2", 1132538, 2};
constexpr TableFile kLiquidTypeXTexture{"dbfilesclient/liquidtypextexture.db2", 2261065, 3};
constexpr TableFile kAreaTable{"dbfilesclient/areatable.db2", 1353545, 24, 23};
constexpr TableFile kWorldShadow{"dbfilesclient/worldshadow.db2", 4680120, 4};
constexpr TableFile kLightWorldShadow{"dbfilesclient/lightworldshadow.db2", 4680119, 2};
constexpr TableFile kGroundEffectDoodad{"dbfilesclient/groundeffectdoodad.db2", 1308057, 9};
constexpr TableFile kColorGradingRamp{"dbfilesclient/terraincolorgradingramp.db2", 3501705, 4};
constexpr TableFile kWmoMaxScale{"dbfilesclient/wmomaxscale.db2", 7836461, 1};

/// @p table is as 12.1.0 had it.
bool IsBefore(const db::Table& table, const TableFile& file) {
    return file.before != 0 && table.fields().size() == file.before;
}

std::optional<db::Table> Open(IContentProvider& provider, const TableFile& file) {
    auto bytes = provider.ReadFile(file.path);
    if (!bytes || bytes->empty())
        bytes = provider.ReadFile(ContentRef::FromFileId(file.fileId));
    if (!bytes || bytes->empty()) {
        if (FirstReportOf(file.path))
            std::fprintf(stderr, "[wow] light: '%s' unreadable by path or by id %u\n", file.path,
                         file.fileId);
        return std::nullopt;
    }
    db::Parser parser;
    std::optional<db::Table> table = parser.parse(std::move(*bytes));
    if (!table || (table->fields().size() != file.fields && !IsBefore(*table, file))) {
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
        for (u32 k = 0; k < 4; ++k)
            r.waterAlpha[k] = row.getFloat(6 + k);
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
        const u32 flags = IsBefore(*maps, kMap) ? 24 : 25;
        for (usize i = 0; i < maps->rowCount(); ++i) {
            const db::Row row = maps->row(i);
            if (row.isEncrypted())
                continue;
            if ((row.getUInt(flags, 1) & (1u << 27)) == 0)
                groupedZoneMaps_.insert(static_cast<i32>(row.id()));
            if ((row.getUInt(flags, 2) & 0x2u) != 0)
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
            r.flags = row.getUInt(2);
            r.maxDarkenDepth = row.getFloat(6);
            r.fogDarken = row.getFloat(7);
            r.ambientDarken = row.getFloat(8);
            r.directDarken = row.getFloat(9);
            r.lightParamsId = static_cast<u16>(row.getUInt(10));
            // Pallet fields narrower than 32 bits carry junk above their width.
            r.materialId = static_cast<u8>(row.getUInt(14) & 0xFFu);
            for (u32 k = 0; k < 6; ++k) {
                r.textures[k] = std::string(row.getString(1, k));
                r.frameCounts[k] = static_cast<u8>(row.getUInt(16, k) & 0xFFu);
            }
            for (u32 k = 0; k < 3; ++k)
                r.colors[k] = static_cast<u32>(row.getUInt(17, k));
            for (u32 k = 0; k < 18; ++k)
                r.floats[k] = row.getFloat(18, k);
            for (u32 k = 0; k < 4; ++k) {
                r.ints[k] = static_cast<u32>(row.getUInt(19, k));
                r.coefficients[k] = row.getFloat(20, k);
            }
            liquidTypes_.emplace(r.id, r);
        }
    }
    if (std::optional<db::Table> materials = Open(provider, kLiquidMaterial)) {
        std::unordered_map<u32, std::pair<i32, i32>> byId;
        for (usize i = 0; i < materials->rowCount(); ++i) {
            const db::Row row = materials->row(i);
            if (!row.isEncrypted())
                byId.emplace(row.id(), std::pair{static_cast<i32>(row.getInt(0)), static_cast<i32>(row.getInt(1))});
        }
        for (auto& [id, r] : liquidTypes_) {
            if (const auto it = byId.find(r.materialId); it != byId.end()) {
                r.materialFlags = it->second.first;
                r.lvf = it->second.second;
            }
        }
    }
    if (std::optional<db::Table> frames = Open(provider, kLiquidTypeXTexture)) {
        struct Frame {
            i32 order;
            u32 fileId;
            i32 type;
        };
        std::unordered_map<u32, std::vector<Frame>> byType;
        for (usize i = 0; i < frames->rowCount(); ++i) {
            const db::Row row = frames->row(i);
            const std::optional<u32> type = row.relationId();
            if (row.isEncrypted() || !type)
                continue;
            byType[*type].push_back({static_cast<i32>(row.getInt(1)), static_cast<u32>(row.getInt(0)),
                                     static_cast<i8>(row.getUInt(2) & 0xFFu)});
        }
        for (auto& [id, list] : byType) {
            const auto it = liquidTypes_.find(id);
            if (it == liquidTypes_.end())
                continue;
            LiquidTypeRow& r = it->second;
            std::stable_sort(list.begin(), list.end(), [](const Frame& a, const Frame& b) { return a.order < b.order; });
            r.hasTextureRows = !list.empty();
            usize next = 0;
            for (u32 slot = 0; slot < 6 && next < list.size(); ++slot) {
                const usize n = std::max<usize>(r.frameCounts[slot], 1);
                for (usize k = 0; k < n && next < list.size(); ++k, ++next) {
                    const Frame& f = list[next];
                    // A water material's procedural row names its depth texture.
                    if ((r.materialId == 1 || r.materialId == 3) && f.type != -1)
                        r.depthTexture = f.type;
                    r.slotFiles[slot].push_back(f.fileId);
                }
            }
        }
    }
    // A type without rows names its depth texture in Texture[1].
    for (auto& [id, r] : liquidTypes_) {
        if (r.hasTextureRows)
            continue;
        const std::string& t = r.textures[1];
        r.depthTexture = t == "proceduralOceanDepthTex"  ? 0
                         : t == "proceduralRiverDepthTex" ? 1
                         : t == "proceduralWmoWaterTex"   ? 2
                                                          : -1;
    }

    // The WMO detail doodads' kinds, colour ramps and density caps.
    groundEffectDoodads_.clear();
    if (std::optional<db::Table> doodads = Open(provider, kGroundEffectDoodad)) {
        for (usize i = 0; i < doodads->rowCount(); ++i) {
            const db::Row row = doodads->row(i);
            if (row.isEncrypted())
                continue;
            GroundEffectDoodadRow r;
            r.modelFileId = static_cast<u32>(row.getUInt(0));
            r.flags = static_cast<u32>(row.getUInt(1));
            r.sway = row.getFloat(2);
            r.bend = row.getFloat(3);
            r.minScale = row.getFloat(4);
            r.maxScale = row.getFloat(5);
            r.yawMin = row.getFloat(6);
            r.yawMax = row.getFloat(7);
            r.colorRamp = static_cast<u32>(row.getUInt(8));
            groundEffectDoodads_.emplace(row.id(), r);
        }
    }
    colorRamps_.clear();
    if (std::optional<db::Table> ramps = Open(provider, kColorGradingRamp)) {
        for (usize i = 0; i < ramps->rowCount(); ++i) {
            const db::Row row = ramps->row(i);
            if (row.isEncrypted())
                continue;
            colorRamps_.emplace(row.id(), ColorGradingRampRow{static_cast<i32>(row.getInt(0)),
                                                              static_cast<i32>(row.getInt(1)),
                                                              static_cast<u32>(row.getUInt(2)),
                                                              static_cast<u32>(row.getUInt(3))});
        }
    }
    wmoMaxScales_.clear();
    if (std::optional<db::Table> scales = Open(provider, kWmoMaxScale)) {
        for (usize i = 0; i < scales->rowCount(); ++i) {
            const db::Row row = scales->row(i);
            if (!row.isEncrypted())
                wmoMaxScales_.emplace(row.id(), row.getFloat(0));
        }
    }

    areas_.clear();
    if (std::optional<db::Table> areas = Open(provider, kAreaTable)) {
        const u32 multiplier = IsBefore(*areas, kAreaTable) ? 14 : 15;
        const u32 flags = IsBefore(*areas, kAreaTable) ? 21 : 22;
        for (usize i = 0; i < areas->rowCount(); ++i) {
            const db::Row row = areas->row(i);
            if (row.isEncrypted())
                continue;
            AreaRow r;
            r.id = row.id();
            r.parentAreaId = static_cast<u16>(row.getUInt(3));
            r.ambientMultiplier = row.getFloat(multiplier);
            r.flags = static_cast<u32>(row.getUInt(flags, 0));
            areas_.emplace(r.id, r);
        }
    }

    keys_.clear();
    // 12.1.7 put the row's id before these, and 15 fields with one value in nearly
    // every row, which nothing here reads, before the three curves.
    const u32 f = IsBefore(*data, kLightData) ? 0 : 1;
    const u32 curves = IsBefore(*data, kLightData) ? 44 : 60;
    for (usize i = 0; i < data->rowCount(); ++i) {
        const db::Row row = data->row(i);
        if (row.isEncrypted())
            continue;
        LightDataRow r;
        r.id = row.id();
        r.paramsId = static_cast<u16>(row.getUInt(f + 0));
        r.time = static_cast<u16>(row.getUInt(f + 1));
        r.direct = Color(row, f + 2);
        r.ambient = Color(row, f + 3);
        r.skyFog = Color(row, f + 9);
        r.sun = Color(row, f + 10);
        r.fogEnd = row.getFloat(f + 20);
        r.fogScaler = row.getFloat(f + 21);
        r.fogDensity = row.getFloat(f + 22);
        r.fogHeight = row.getFloat(f + 23);
        r.fogHeightScaler = row.getFloat(f + 24);
        r.fogHeightDensity = row.getFloat(f + 25);
        r.fogZScalar = row.getFloat(f + 26);
        r.mainFogStartDist = row.getFloat(f + 27);
        r.mainFogEndDist = row.getFloat(f + 28);
        r.sunFogAngle = row.getFloat(f + 29);
        r.horizon = Color(row, f + 33);
        r.ground = Color(row, f + 34);
        for (u32 k = 0; k < 4; ++k)
            r.water[k] = Color(row, f + 15 + k);
        r.endFogColor = Color(row, f + 35);
        r.endFogColorDistance = row.getFloat(f + 36);
        r.fogStartOffset = row.getFloat(f + 37);
        r.sunFogColor = Color(row, f + 38);
        r.sunFogStrength = row.getFloat(f + 39);
        r.fogHeightColor = Color(row, f + 40);
        r.endFogHeightColor = Color(row, f + 41);
        r.field43 = row.getFloat(f + 43);
        r.fogHeightCoefficients = Vec4(row, curves);
        r.mainFogCoefficients = Vec4(row, curves + 1);
        r.heightDensityFogCoefficients = Vec4(row, curves + 2);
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

const GroundEffectDoodadRow* LightTables::FindGroundEffectDoodad(u32 id) const {
    const auto it = groundEffectDoodads_.find(id);
    return it != groundEffectDoodads_.end() ? &it->second : nullptr;
}

const ColorGradingRampRow* LightTables::FindColorGradingRamp(u32 id) const {
    const auto it = colorRamps_.find(id);
    return it != colorRamps_.end() ? &it->second : nullptr;
}

std::optional<f32> LightTables::WmoMaxScale(u32 wmoFileId) const {
    const auto it = wmoMaxScales_.find(wmoFileId);
    return it != wmoMaxScales_.end() ? std::optional<f32>(it->second) : std::nullopt;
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
