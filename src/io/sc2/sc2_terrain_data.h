#pragma once

// ============================================================================
// The ground and the creep a StarCraft II or Heroes map lays under its models:
// the CTerrain records of `terraindata.xml`, and the CTerrainTex ones of
// `terraintexdata.xml` its ground textures are named by.
//
// Both layer as sc2_light_data.h's do: the class default, the parent chain
// (whose `##token##`s are the record's own attributes), then the record's
// definitions in mod load order.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <array>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace whiteout::flakes::io {

class IContentProvider;

/// The textures a `TER_` or `CREP` material takes from the map.
enum class Sc2MapTexture : u8 {
    GroundDiffuse,
    GroundNormal,
    CreepBase,
    CreepSpecular,
    CreepEdge, ///< Its normal map, whose alpha thins the creep.
    CreepHeight,
    CreepNoise,
    Count,
};
using Sc2MapTextures = std::array<std::string, static_cast<usize>(Sc2MapTexture::Count)>;

/// A map texture's `TextureData::replaceableId`: past every Warcraft III one.
inline constexpr i32 kSc2MapTextureFirst = 1001;
constexpr i32 Sc2MapTextureId(Sc2MapTexture t) {
    return kSc2MapTextureFirst + static_cast<i32>(t);
}
constexpr bool IsSc2MapTexture(i32 replaceableId) {
    return replaceableId >= kSc2MapTextureFirst &&
           replaceableId < kSc2MapTextureFirst + static_cast<i32>(Sc2MapTexture::Count);
}

/// What stands in with no map chosen: Agria's dirt, the first tileset's first
/// texture, and the creep every tileset but a few keeps.
const Sc2MapTextures& Sc2StandInTextures();

/// How high a map's level ground lies (t3Terrain.xml's `standardHeight`, 8 in
/// every map), which is the viewer's zero.
inline constexpr f32 kSc2StandardHeight = 8.0f;

/// The height fog a map lays (psfog.fx ApplyFog).
struct Sc2Fog {
    bool enabled = false;
    Vector3f color{0.0f, 0.0f, 0.0f};
    f32 density = 0.0f;
    f32 falloff = 0.0f;
    f32 startHeight = 0.0f;
};

struct Sc2Terrain {
    std::string id;
    std::string lighting; ///< The CLight the map is lit by.
    Sc2MapTextures textures;
    Sc2Fog fog;
};

/// Every CTerrain and CTerrainTex of the files added.
class Sc2TerrainCatalog {
public:
    /// One terraindata.xml or terraintexdata.xml, in mod load order.
    void Add(std::string_view xml);

    /// @p id through every layer, its first BlendTextures the ground.
    std::optional<Sc2Terrain> Resolve(std::string_view id) const;

    /// Every record that has a ground, in the order the files name them.
    std::vector<Sc2Terrain> All() const;

private:
    struct Record {
        std::string parent;
        bool isDefault = false;
        std::unordered_map<std::string, std::string> values;
        std::unordered_map<std::string, std::string> tokens;
    };
    struct Class {
        std::unordered_map<std::string, Record> records;
        std::vector<std::string> order;
    };
    /// Field @p name of @p id, its tokens filled in.
    std::string Value(const Class& of, const std::string& id, const std::string& name) const;

    Class terrains_, textures_;
};

/// The base mods' files through @p provider, in load order; empty when the
/// install has none of that game's.
Sc2TerrainCatalog ReadSc2TerrainCatalog(IContentProvider& provider, bool heroes);

} // namespace whiteout::flakes::io
