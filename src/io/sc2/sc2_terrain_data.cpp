#include "io/sc2/sc2_terrain_data.h"

#include "io/sc2/gamedata_xml.h"
#include "whiteout/flakes/content_provider.h"

#include <cstdlib>
#include <cstring>

namespace whiteout::flakes::io {

namespace {

using gamedata::Attr;
using gamedata::NextTag;

// The fields read, by the name each class writes them under.
constexpr const char* kTerrainFields[] = {
    "Lighting",         "BlendTextures", "CreepBaseTexture", "CreepBaseSpecularMap", "CreepEdgeNormalMap",
    "CreepHeightMap",   "CreepNoiseMap", "FogEnabled",       "FogColor",             "FogDensity",
    "FogFalloff",       "FogStartingHeight"};
constexpr const char* kTextureFields[] = {"Texture", "Normalmap"};

f32 Number(const std::string& s) {
    return s.empty() ? 0.0f : std::strtof(s.c_str(), nullptr);
}

// "alpha,red,green,blue", each 0-255.
Vector3f FogColor(const std::string& s) {
    f32 v[4] = {};
    const char* p = s.c_str();
    for (f32& c : v) {
        char* end = nullptr;
        c = std::strtof(p, &end);
        if (end == p)
            return {0.0f, 0.0f, 0.0f};
        p = *end == ',' ? end + 1 : end;
    }
    return {v[1] / 255.0f, v[2] / 255.0f, v[3] / 255.0f};
}

} // namespace

const Sc2MapTextures& Sc2StandInTextures() {
    static const Sc2MapTextures kStandIn = {
        "Assets\\Textures\\Agria_Dirt.dds",        "Assets\\Textures\\Agria_DirtNormal.dds",
        "Assets\\Textures\\Creep.dds",             "Assets\\Textures\\CreepSpecularMask.dds",
        "Assets\\Textures\\CreepEdgeNormal.dds",   "Assets\\Textures\\CreepHeight.dds",
        "Assets\\Textures\\CreepNoise.dds"};
    return kStandIn;
}

void Sc2TerrainCatalog::Add(std::string_view xml) {
    usize at = 0;
    while (const auto root = NextTag(xml, at)) {
        at = root->end;
        if (root->name != "Catalog")
            continue;
        usize child = 0;
        while (const auto tag = NextTag(root->body, child)) {
            child = tag->end;
            const bool terrain = tag->name == "CTerrain";
            if (!terrain && tag->name != "CTerrainTex")
                continue;
            Class& of = terrain ? terrains_ : textures_;
            const std::string id(Attr(tag->attrs, "id").value_or(""));
            const auto [it, fresh] = of.records.try_emplace(id);
            Record& record = it->second;
            if (fresh)
                of.order.push_back(id);
            gamedata::ForEachAttr(tag->attrs, [&](std::string_view k, std::string_view v) {
                if (k == "parent")
                    record.parent = v;
                else if (k == "default")
                    record.isDefault = v == "1";
                else
                    record.tokens.insert_or_assign(std::string(k), std::string(v));
            });
            // An array's unindexed elements append, so its first is index 0's
            // until a later file writes that index.
            bool ground = false;
            usize field = 0;
            while (const auto f = NextTag(tag->body, field)) {
                field = f->end;
                const auto value = Attr(f->attrs, "value");
                const auto known = [&](const auto& names) {
                    for (const char* name : names)
                        if (f->name == name)
                            return true;
                    return false;
                };
                if (!value || !(terrain ? known(kTerrainFields) : known(kTextureFields)))
                    continue;
                if (f->name == "BlendTextures") {
                    const auto index = Attr(f->attrs, "index");
                    if (index ? *index != "0" : (ground || record.values.count("BlendTextures") != 0))
                        continue;
                    ground = true;
                }
                record.values.insert_or_assign(std::string(f->name), std::string(*value));
            }
        }
    }
}

std::string Sc2TerrainCatalog::Value(const Class& of, const std::string& id, const std::string& name) const {
    std::string out;
    std::string at = id;
    // Bounded: a record may name itself its parent.
    for (int depth = 0; depth < 16; ++depth) {
        const auto it = of.records.find(at);
        if (it == of.records.end())
            break;
        const auto value = it->second.values.find(name);
        if (value != it->second.values.end()) {
            out = value->second;
            break;
        }
        if (at.empty())
            break;
        at = it->second.parent;
    }
    const auto& tokens = of.records.at(id).tokens;
    for (usize open = out.find("##"); open != std::string::npos; open = out.find("##", open)) {
        const usize close = out.find("##", open + 2);
        if (close == std::string::npos)
            break;
        const auto token = tokens.find(out.substr(open + 2, close - open - 2));
        const std::string text = token != tokens.end() ? token->second : std::string{};
        out.replace(open, close + 2 - open, text);
        open += text.size();
    }
    return out;
}

std::optional<Sc2Terrain> Sc2TerrainCatalog::Resolve(std::string_view idView) const {
    const std::string id(idView);
    if (id.empty() || terrains_.records.find(id) == terrains_.records.end())
        return std::nullopt;
    const auto value = [&](const char* name) { return Value(terrains_, id, name); };
    Sc2Terrain out;
    out.id = id;
    out.lighting = value("Lighting");
    const auto put = [&](Sc2MapTexture t, std::string path) {
        out.textures[static_cast<usize>(t)] = std::move(path);
    };
    const std::string ground = value("BlendTextures");
    if (!ground.empty() && textures_.records.find(ground) != textures_.records.end()) {
        put(Sc2MapTexture::GroundDiffuse, Value(textures_, ground, "Texture"));
        put(Sc2MapTexture::GroundNormal, Value(textures_, ground, "Normalmap"));
    }
    put(Sc2MapTexture::CreepBase, value("CreepBaseTexture"));
    put(Sc2MapTexture::CreepSpecular, value("CreepBaseSpecularMap"));
    put(Sc2MapTexture::CreepEdge, value("CreepEdgeNormalMap"));
    put(Sc2MapTexture::CreepHeight, value("CreepHeightMap"));
    put(Sc2MapTexture::CreepNoise, value("CreepNoiseMap"));
    out.fog.enabled = Number(value("FogEnabled")) != 0.0f;
    out.fog.color = FogColor(value("FogColor"));
    out.fog.density = Number(value("FogDensity"));
    out.fog.falloff = Number(value("FogFalloff"));
    out.fog.startHeight = Number(value("FogStartingHeight"));
    return out;
}

std::vector<Sc2Terrain> Sc2TerrainCatalog::All() const {
    std::vector<Sc2Terrain> out;
    for (const std::string& id : terrains_.order) {
        if (id.empty() || terrains_.records.at(id).isDefault)
            continue;
        auto terrain = Resolve(id);
        if (terrain && !terrain->textures[0].empty())
            out.push_back(std::move(*terrain));
    }
    return out;
}

Sc2TerrainCatalog ReadSc2TerrainCatalog(IContentProvider& provider, bool heroes) {
    static constexpr const char* kSc2[] = {
        "mods/core.sc2mod/base.sc2data/gamedata/",
        "mods/liberty.sc2mod/base.sc2data/gamedata/",
        "mods/swarm.sc2mod/base.sc2data/gamedata/",
        "mods/void.sc2mod/base.sc2data/gamedata/",
    };
    static constexpr const char* kHeroes[] = {
        "mods/core.stormmod/base.stormdata/gamedata/",
        "mods/heroesdata.stormmod/base.stormdata/gamedata/",
        "mods/heroesmapmods/battlegroundmapmods/battlefieldofeternity.stormmod/base.stormdata/gamedata/",
        "mods/heroesmapmods/battlegroundmapmods/hanamura.stormmod/base.stormdata/gamedata/",
        "mods/heroesmapmods/battlegroundmapmods/hanamuradata.stormmod/base.stormdata/gamedata/",
        "mods/heroesmapmods/battlegroundmapmods/heavenhell.stormmod/base.stormdata/gamedata/",
        "mods/heroesmapmods/battlegroundmapmods/starcraft.stormmod/base.stormdata/gamedata/",
        "mods/heroesmapmods/battlegroundmapmods/tombofthespiderqueen.stormmod/base.stormdata/gamedata/",
        "mods/heroesmapmods/battlegroundmapmods/towersofdoom.stormmod/base.stormdata/gamedata/",
        "mods/heroesmapmods/battlegroundmapmods/volskayadata.stormmod/base.stormdata/gamedata/",
        "mods/heroesmapmods/battlegroundmapmods/warheadjunctiondata.stormmod/base.stormdata/gamedata/",
    };
    Sc2TerrainCatalog catalog;
    const auto read = [&](const char* folder) {
        for (const char* file : {"terraindata.xml", "terraintexdata.xml"}) {
            const auto bytes = provider.ReadFile(std::string(folder) + file);
            if (bytes && !bytes->empty())
                catalog.Add(std::string_view(reinterpret_cast<const char*>(bytes->data()), bytes->size()));
        }
    };
    if (heroes)
        for (const char* folder : kHeroes)
            read(folder);
    else
        for (const char* folder : kSc2)
            read(folder);
    return catalog;
}

} // namespace whiteout::flakes::io
