// The render census (SC2_RENDER_PLAN.md Phase 0.2): for every material,
// particle and ribbon axis the plan changes, how many shipped models carry it
// and which ones first, read from StarCraft II's and Heroes' storages. The
// corpus files' witnesses come from here.
//
// Hidden. Knobs, as the rig census has them:
//   WDX_M3_RENDER_CENSUS_GAME   sc2 | heroes (default: both, one after the other)
//   WDX_M3_RENDER_CENSUS_LIMIT  models per game
//   WDX_M3_RENDER_CENSUS_FILTER a substring the path must contain
//   WDX_M3_RENDER_CENSUS_SHARD  n/m: every m-th model from the n-th
//   WDX_M3_RENDER_CENSUS_FIRST  carriers printed per predicate (default 6)
//   WDX_M3_RENDER_CENSUS_OUT    a folder; gets carriers.tsv (up to 200 a predicate)

#include "io/file_content_provider.h"
#include "io/m3/m3_model_adapter.h"
#include "io/sc2/sc2_light_data.h"
#include "renderer/profiles/sc2_heroes/sc2_light_rig.h"
#include "renderer/ribbon/ribbon_desc.h"

#include <whiteout/models/m3/parser.h>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <sstream>
#include <string>
#include <vector>

using namespace whiteout;
using namespace whiteout::flakes;

namespace {

std::string Env(const char* name) {
    const char* v = std::getenv(name);
    return v ? v : "";
}

std::string Lower(std::string s) {
    for (char& c : s)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

bool EndsWith(const std::string& s, const std::string& tail) {
    return s.size() >= tail.size() && s.compare(s.size() - tail.size(), tail.size(), tail) == 0;
}

std::string Basename(const std::string& path) {
    const auto slash = path.find_last_of("/\\");
    return slash == std::string::npos ? path : path.substr(slash + 1);
}

// The storage paths of one game, filtered and sharded.
struct Storage {
    io::FileContentProvider provider;
    std::vector<std::string> paths;
};

void OpenGame(Storage& st, bool heroes) {
    st.provider.SetGame(ProductId::Sc2);
    const std::string root = heroes ? st.provider.HotsPath() : st.provider.GamePath(ProductId::Sc2);
    REQUIRE(!root.empty());
    st.provider.SetInstallPath(root);
    st.provider.SetHotsInstallPath(root);
    REQUIRE(st.provider.HasCasc());
}

void ListModels(Storage& st, const std::string& filter, u32 shard, u32 shards, u32 limit) {
    u32 candidate = 0;
    for (const std::string& path : st.provider.ListFiles("", true)) {
        const std::string lower = Lower(path);
        if (!EndsWith(lower, ".m3") || (!filter.empty() && lower.find(filter) == std::string::npos))
            continue;
        if (candidate++ % shards == shard && st.paths.size() < limit)
            st.paths.push_back(path);
    }
}

struct Tally {
    u32 models = 0;
    std::vector<std::string> carriers; // "path  detail"
};

class Census {
public:
    explicit Census(usize keep) : keep_(keep) {}

    void Begin(const std::string& path) {
        path_ = path;
        seen_.clear();
    }
    // Once per model per predicate; the detail of the first hit is kept.
    void Note(const std::string& predicate, const std::string& detail = {}) {
        if (!seen_.insert(predicate).second)
            return;
        Tally& t = tallies_[predicate];
        ++t.models;
        if (t.carriers.size() < keep_)
            t.carriers.push_back(detail.empty() ? path_ : path_ + "  " + detail);
    }
    // The largest value seen, with its carrier.
    void Max(const std::string& predicate, u32 value, const std::string& detail) {
        auto& [best, who] = maxima_[predicate];
        if (value > best) {
            best = value;
            who = path_ + "  " + detail;
        }
    }

    void Print(const char* game, usize first) const {
        for (const auto& [name, t] : tallies_) {
            std::printf("[render-census] %s %s: %u model(s)\n", game, name.c_str(), t.models);
            for (usize i = 0; i < std::min(first, t.carriers.size()); ++i)
                std::printf("[render-census]     %s\n", t.carriers[i].c_str());
        }
        for (const auto& [name, best] : maxima_)
            std::printf("[render-census] %s %s: max %u at %s\n", game, name.c_str(), best.first,
                        best.second.c_str());
    }
    void Write(std::ofstream& out, const char* game) const {
        for (const auto& [name, t] : tallies_)
            for (const std::string& c : t.carriers)
                out << game << '\t' << name << '\t' << c << '\n';
    }

private:
    usize keep_;
    std::string path_;
    std::set<std::string> seen_;
    std::map<std::string, Tally> tallies_;
    std::map<std::string, std::pair<u32, std::string>> maxima_;
};

// Every key block an animId has, of one slot, over all containers.
template <typename T>
std::vector<const m3::AnimBlock<T>*> Blocks(const m3::Model& m, u32 animId,
                                            std::vector<m3::AnimBlock<T>> m3::SubTrackContainer::*slot,
                                            u32 slotId) {
    std::vector<const m3::AnimBlock<T>*> out;
    if (animId == 0)
        return out;
    for (const auto& stc : m.subTrackCollections) {
        for (usize k = 0; k < stc.animIds.size() && k < stc.animRefs.size(); ++k) {
            if (stc.animIds[k] != animId || (stc.animRefs[k] >> 16) != slotId)
                continue;
            const u32 idx = stc.animRefs[k] & 0xFFFFu;
            if (idx < (stc.*slot).size())
                out.push_back(&(stc.*slot)[idx]);
        }
    }
    return out;
}

// Keyed in some container: an animId alone is only a link.
bool Keyed(const std::set<u32>& keyedIds, u32 animId) {
    return animId != 0 && keyedIds.count(animId) != 0;
}

const char* TypeName(u32 type) {
    static const char* kNames[] = {"?",    "MAT_", "DIS_", "CMP_", "TER_", "VOL_", "VON_",
                                   "CREP", "HAI_", "STBM", "REF_", "LFLR", "MADD"};
    return type < 13 ? kNames[type] : "?";
}

std::string Hex(u32 v) {
    char buf[16];
    std::snprintf(buf, sizeof buf, "0x%X", v);
    return buf;
}

// The standard material's 2D layers (every layer but the environment map,
// which is a cube or is projected into one).
std::vector<std::pair<const char*, const m3::TextureLayer*>> Layers2D(const m3::StandardMaterial& mat) {
    std::vector<std::pair<const char*, const m3::TextureLayer*>> out;
    const auto add = [&](const char* name, const std::optional<m3::TextureLayer>& l) {
        if (l && io::M3LayerActive(*l))
            out.emplace_back(name, &*l);
    };
    add("diffuse", mat.diffuseLayer);
    add("decal", mat.decalLayer);
    add("specular", mat.specularLayer);
    add("gloss", mat.glossLayer);
    add("emissive1", mat.emissiveLayer1);
    add("emissive2", mat.emissiveLayer2);
    add("envMask", mat.environmentMaskLayer);
    add("alpha1", mat.alphaLayer1);
    add("alpha2", mat.alphaLayer2);
    add("normal", mat.normalLayer);
    add("height", mat.heightLayer);
    add("lightmap", mat.lightMapLayer);
    add("ao", mat.ambientOcclusionLayer);
    add("nb1mask", mat.normalBlend1MaskLayer);
    add("nb2mask", mat.normalBlend2MaskLayer);
    add("nb1", mat.normalBlend1Layer);
    add("nb2", mat.normalBlend2Layer);
    return out;
}

bool SoftRule(const m3::StandardMaterial& mat) {
    const u32 extra = static_cast<u32>(mat.additionalFlags);
    return (static_cast<u32>(mat.flags) & static_cast<u32>(m3::MaterialFlag::DisableSoft)) == 0 &&
           (extra & 3u) == 1u && static_cast<u32>(mat.blendMode) != 0;
}

// The axes one standard material carries, under @p prefix ("mat", "par", "rib").
void NoteMaterial(Census& c, const std::string& prefix, const m3::StandardMaterial& mat,
                  const std::set<u32>& keyedIds, const std::string& where) {
    const u32 blend = static_cast<u32>(mat.blendMode);
    const u32 flags = static_cast<u32>(mat.flags);
    const u32 extra = static_cast<u32>(mat.additionalFlags);
    c.Note(prefix + ".blend" + std::to_string(blend), where);
    if (SoftRule(mat))
        c.Note(prefix + ".soft", where + " falloff=" + std::to_string(mat.depthBlendFalloff));
    if (extra & 4u)
        c.Note(prefix + ".vertexColor", where);
    if (extra & 8u)
        c.Note(prefix + ".vertexAlpha", where);
    if ((extra & 8u) && blend == static_cast<u32>(m3::BlendMode::Add))
        c.Note(prefix + ".addWithVertexAlpha", where);
    if ((flags & static_cast<u32>(m3::MaterialFlag::DepthPrepass)) && blend != 0)
        c.Note(prefix + ".prepassTransparent", where);
    if (flags & static_cast<u32>(m3::MaterialFlag::ClampOutput))
        c.Note(prefix + ".clampOutput", where);
    if (mat.alphaTestThreshold != 0)
        c.Note(prefix + ".alphaTest", where + " threshold=" + std::to_string(mat.alphaTestThreshold));
    if ((flags & static_cast<u32>(m3::MaterialFlag::Unshaded)) == 0)
        c.Note(prefix + ".lit", where);
    if (mat.environmentLayer && io::M3LayerActive(*mat.environmentLayer))
        c.Note(prefix + ".env.uv" + std::to_string(static_cast<u32>(mat.environmentLayer->uvMapping)), where);

    std::set<u32> mappings;
    u32 count2D = 0;
    for (const auto& [name, l] : Layers2D(mat)) {
        ++count2D;
        const u32 lflags = static_cast<u32>(l->flags);
        const u32 uv = static_cast<u32>(l->uvMapping);
        mappings.insert(uv);
        const std::string at = where + " " + name;
        c.Note(prefix + ".uv" + std::to_string(uv), at);
        if (lflags & 0x20000u)
            c.Note(prefix + ".fresnelSaturate", at);
        if (lflags & 0x2000u)
            c.Note(prefix + ".randomUvOffset", at);
        if (Keyed(keyedIds, l->color.animId))
            c.Note(prefix + ".animColor", at);
        if (Keyed(keyedIds, l->rgbMultiply.animId))
            c.Note(prefix + ".animMultiply", at);
        if (Keyed(keyedIds, l->rgbAdd.animId))
            c.Note(prefix + ".animAdd", at);
        if (std::string(name) == "ao")
            c.Note(prefix + ".layer.ao", at);
        else if (std::string(name) == "lightmap")
            c.Note(prefix + ".layer.lightmap", at);
        else if (std::string(name) == "height")
            c.Note(prefix + ".layer.height", at);
        else if (std::string(name).rfind("nb", 0) == 0)
            c.Note(prefix + ".layer.normalBlend", at);
    }
    if (mappings.size() > 1) {
        std::string list;
        for (u32 uv : mappings)
            list += std::to_string(uv) + ",";
        c.Note(prefix + ".mixedUvMappings", where + " uv=" + list);
    }
    c.Max(prefix + ".active2DLayers", count2D, where);
}

void CensusModel(Census& c, const std::string& path, const std::vector<u8>& bytes) {
    m3::Parser parser;
    m3::Model parsed = parser.parse(std::span<const u8>(bytes.data(), bytes.size()));
    if (parsed.divisions.empty() && parsed.particleEmitters.empty() && parsed.ribbonEmitters.empty())
        return;
    io::M3ModelAdapter adapter(std::move(parsed));
    const m3::Model& m = adapter.SourceModel();
    c.Begin(path);

    std::set<u32> keyedIds;
    for (const auto& stc : m.subTrackCollections)
        keyedIds.insert(stc.animIds.begin(), stc.animIds.end());

    const auto typeOf = [&](u32 matm) -> u32 {
        return matm < m.materialMaps.size() ? static_cast<u32>(m.materialMaps[matm].materialType) : 0u;
    };

    // ---- materials a drawn batch resolves to (composites expanded) ----
    std::set<u32> drawn;
    if (!m.divisions.empty()) {
        for (const auto& b : m.divisions[0].batches) {
            drawn.insert(b.materialIndex);
            if (const auto* cmp = io::M3CompositeForMaterial(m, b.materialIndex)) {
                c.Note("mat.composite", "matm " + std::to_string(b.materialIndex) + " sections=" +
                                            std::to_string(cmp->sections.size()));
                for (const auto& s : cmp->sections)
                    drawn.insert(s.materialIndex);
            }
        }
    }
    for (u32 matm : drawn) {
        const u32 type = typeOf(matm);
        if (type != static_cast<u32>(m3::MaterialType::Standard) &&
            type != static_cast<u32>(m3::MaterialType::Composite))
            c.Note(std::string("mat.type.") + TypeName(type), "matm " + std::to_string(matm));
        if (const auto* mat = io::M3StandardForMaterial(m, matm))
            NoteMaterial(c, "mat", *mat, keyedIds, "matm " + std::to_string(matm));
    }
    for (const auto& light : m.lights)
        if (light.lightType == m3::LightType::Spot)
            c.Note("light.spot");

    // ---- particles ----
    for (usize i = 0; i < m.particleEmitters.size(); ++i) {
        const auto& p = m.particleEmitters[i];
        const std::string where = "PAR_ " + std::to_string(i) + " matm " + std::to_string(p.materialIndex);
        c.Note(std::string("par.type.") + TypeName(typeOf(p.materialIndex)), where);
        if (const auto* mat = io::M3StandardForMaterial(m, p.materialIndex))
            NoteMaterial(c, "par", *mat, keyedIds, where);
        if (p.localForcesFallback != 0 || p.worldForcesFallback != 0)
            c.Note("par.fallbackForces", where + " fb=" + Hex(p.localForcesFallback) + "/" +
                                             Hex(p.worldForcesFallback));
        if (p.localForces != 0 || p.worldForces != 0)
            c.Note("par.forces", where + " " + Hex(p.localForces) + "/" + Hex(p.worldForces));
        if (static_cast<u32>(p.flags) & static_cast<u32>(m3::ParticleFlag::ModelParticles))
            c.Note("par.modelParticles", where + " paths=" + std::to_string(p.modelPaths.size()));
        if (Keyed(keyedIds, p.colorStart.animId) || Keyed(keyedIds, p.colorMid.animId) ||
            Keyed(keyedIds, p.colorEnd.animId))
            c.Note("par.keyedColor", where);
    }

    // ---- ribbons ----
    const auto cfgs = adapter.GetSc2RibbonConfigs();
    for (usize i = 0; i < m.ribbonEmitters.size() && i < cfgs.size(); ++i) {
        const auto& r = m.ribbonEmitters[i];
        const auto& cfg = cfgs[i];
        const auto tech = renderer::ribbon::SelectSc2SimTechnique(cfg);
        const bool spline = !cfg.splines.empty();
        const bool tube = cfg.ribbonType == 2 || cfg.ribbonType == 3;
        const bool lengthMode = cfg.cullMethod == 1;
        const bool world = (cfg.additionalFlags & 0x8u) != 0;
        const std::string where = "RIB_ " + std::to_string(i) + " type=" + std::to_string(cfg.ribbonType) +
                                  " tech=" + std::to_string(static_cast<u32>(tech)) +
                                  (lengthMode ? " length" : " time") + (world ? " world" : " local");
        c.Note("rib.tech" + std::to_string(static_cast<u32>(tech)), where);
        if (spline) {
            c.Note(tube ? "rib.spline.tube" : (cfg.ribbonType == 1 ? "rib.spline.planar" : "rib.spline.billboard"),
                   where);
            if (Keyed(keyedIds, r.rotationAnimation.animId) ||
                r.rotationAnimation.initValue.x != 0.0f || r.rotationAnimation.initValue.y != 0.0f ||
                r.rotationAnimation.initValue.z != 0.0f)
                c.Note("rib.spline.rotation", where);
            if (cfg.noiseAmplitude > 0.001f)
                c.Note("rib.spline.noisy", where);
            c.Note(lengthMode ? "rib.spline.lengthMode" : "rib.spline.timeMode", where);
        } else {
            if (lengthMode && cfg.initialSpeedInit > 0.0f && cfg.maxLengthInit / cfg.initialSpeedInit > 1.0f)
                c.Note("rib.slowLengthTrail", where + " len/speed=" +
                                                  std::to_string(cfg.maxLengthInit / cfg.initialSpeedInit));
            if (world && tech == renderer::ribbon::SimTechnique::Legacy)
                c.Note("rib.worldLegacy", where);
            if (tech == renderer::ribbon::SimTechnique::Legacy &&
                (r.localForces != 0 || r.worldForces != 0 || cfg.forcesFallback != 0))
                c.Note("rib.legacyForces", where + " " + Hex(r.localForces) + "/" + Hex(r.worldForces) +
                                               " fb=" + Hex(cfg.forcesFallback));
        }
        // `active` keyed on and then off inside one clip. A u32 track; the
        // Flag slot is checked too, in case an exporter keyed it there.
        std::vector<std::vector<u32>> activeKeys;
        for (const auto* block : Blocks<u32>(m, r.active.animId, &m3::SubTrackContainer::sdu3, 10))
            activeKeys.push_back(block->keys);
        for (const auto* block : Blocks<m3::Flag>(m, r.active.animId, &m3::SubTrackContainer::sdfg, 11)) {
            activeKeys.emplace_back();
            for (const m3::Flag& f : block->keys)
                activeKeys.back().push_back(f.value);
        }
        if (!activeKeys.empty())
            c.Note("rib.activeKeyed", where);
        for (const auto& keys : activeKeys) {
            bool on = false, off = false;
            for (u32 k : keys) {
                on = on || k != 0;
                off = off || (on && k == 0);
            }
            if (off) {
                c.Note("rib.activeOnThenOff", where);
                break;
            }
        }
        if ((cfg.flags & 0x800u) != 0 && r.active.initValue == 0)
            c.Note("rib.simInitInactive", where);
        if (cfg.boneIndex >= 0 && static_cast<usize>(cfg.boneIndex) < m.bones.size()) {
            const auto& bone = m.bones[static_cast<usize>(cfg.boneIndex)];
            bool scaled = std::abs(bone.scale.initValue.x - 1.0f) > 0.01f ||
                          std::abs(bone.scale.initValue.y - 1.0f) > 0.01f ||
                          std::abs(bone.scale.initValue.z - 1.0f) > 0.01f;
            for (const auto* block : Blocks<Vector3f>(m, bone.scale.animId, &m3::SubTrackContainer::sd3v, 2))
                for (const Vector3f& k : block->keys)
                    scaled = scaled || std::abs(k.x - 1.0f) > 0.01f || std::abs(k.y - 1.0f) > 0.01f ||
                             std::abs(k.z - 1.0f) > 0.01f;
            if (scaled)
                c.Note("rib.scaledBone", where + " bone=" + bone.name);
        }
        if (const auto* mat = io::M3StandardForMaterial(m, static_cast<u32>(cfg.materialIndex))) {
            if (tube && (static_cast<u32>(mat->flags) & static_cast<u32>(m3::MaterialFlag::Unshaded)) == 0)
                c.Note("rib.litTube", where);
            if (SoftRule(*mat))
                c.Note("rib.soft", where);
            for (const auto& [name, l] : Layers2D(*mat))
                if (l->uvMapping == m3::UVMappingMode::ExplicitUV2 || l->uvMapping == m3::UVMappingMode::ExplicitUV3) {
                    c.Note("rib.uv23", where + " " + name);
                    break;
                }
        } else {
            c.Note(std::string("rib.type.") + TypeName(typeOf(static_cast<u32>(cfg.materialIndex))), where);
        }
    }
}

} // namespace

TEST_CASE("Render census over StarCraft II's and Heroes' models", "[.m3-render-census]") {
    const std::string onlyGame = Lower(Env("WDX_M3_RENDER_CENSUS_GAME"));
    const u32 limit = Env("WDX_M3_RENDER_CENSUS_LIMIT").empty()
                          ? ~0u
                          : static_cast<u32>(std::strtoul(Env("WDX_M3_RENDER_CENSUS_LIMIT").c_str(), nullptr, 10));
    const std::string filter = Lower(Env("WDX_M3_RENDER_CENSUS_FILTER"));
    const usize first = Env("WDX_M3_RENDER_CENSUS_FIRST").empty()
                            ? 6
                            : std::strtoul(Env("WDX_M3_RENDER_CENSUS_FIRST").c_str(), nullptr, 10);
    u32 shard = 0, shards = 1;
    if (const std::string named = Env("WDX_M3_RENDER_CENSUS_SHARD"); !named.empty())
        std::sscanf(named.c_str(), "%u/%u", &shard, &shards);
    shards = std::max(shards, 1u);
    std::ofstream out;
    if (const std::string dir = Env("WDX_M3_RENDER_CENSUS_OUT"); !dir.empty()) {
        std::filesystem::create_directories(dir);
        out.open(std::filesystem::path(dir) / "carriers.tsv");
    }

    for (const bool heroes : {false, true}) {
        const char* game = heroes ? "heroes" : "sc2";
        if (!onlyGame.empty() && onlyGame != game)
            continue;
        Storage st;
        OpenGame(st, heroes);
        ListModels(st, filter, shard, shards, limit);
        std::printf("[render-census] %s: %zu .m3 files\n", game, st.paths.size());
        Census census(out.is_open() ? 200 : first);
        u32 read = 0;
        for (const std::string& path : st.paths) {
            const std::optional<std::vector<u8>> bytes = st.provider.ReadFile(path);
            if (!bytes || bytes->empty())
                continue;
            CensusModel(census, path, *bytes);
            if (++read % 2000 == 0)
                std::printf("[render-census] %s: %u models\n", game, read);
        }
        std::printf("[render-census] %s: %u models read\n", game, read);
        census.Print(game, first);
        if (out.is_open())
            census.Write(out, game);
    }
}

// The storage path of each named model: WDX_M3_RENDER_CENSUS_FIND is a
// comma-separated list of file names (case-insensitive), each printed with
// every path that ends in it, in both games. WDX_M3_RENDER_CENSUS_EXTRACT
// names a folder to copy each one into (<game>/<storage path>).
TEST_CASE("Render census: storage paths by file name", "[.m3-render-census-find]") {
    std::vector<std::string> names;
    {
        std::stringstream list(Lower(Env("WDX_M3_RENDER_CENSUS_FIND")));
        for (std::string n; std::getline(list, n, ',');)
            if (!n.empty())
                names.push_back(n);
    }
    REQUIRE(!names.empty());
    const std::string extract = Env("WDX_M3_RENDER_CENSUS_EXTRACT");
    for (const bool heroes : {false, true}) {
        Storage st;
        OpenGame(st, heroes);
        for (const std::string& path : st.provider.ListFiles("", true)) {
            const std::string base = Lower(Basename(path));
            if (std::find(names.begin(), names.end(), base) == names.end())
                continue;
            std::printf("[render-census-find] %s %s\n", heroes ? "heroes" : "sc2", path.c_str());
            if (extract.empty())
                continue;
            const std::optional<std::vector<u8>> bytes = st.provider.ReadFile(path);
            if (!bytes)
                continue;
            const std::filesystem::path to = std::filesystem::path(extract) / (heroes ? "heroes" : "sc2") / path;
            std::filesystem::create_directories(to.parent_path());
            std::ofstream(to, std::ios::binary)
                .write(reinterpret_cast<const char*>(bytes->data()), static_cast<std::streamsize>(bytes->size()));
        }
    }
}

// The rigs the viewer lights with by default, resolved from each install's
// GameData (io/sc2/sc2_light_data.h), printed for the record, and the count
// of tileset lights the host can pick from.
TEST_CASE("Render census: the light rigs", "[.m3-render-census-lights]") {
    for (const bool heroes : {false, true}) {
        Storage st;
        OpenGame(st, heroes);
        const io::Sc2LightCatalog catalog = io::ReadSc2LightCatalog(st.provider, heroes);
        std::printf("[render-census-lights] %s tilesets=%zu\n", heroes ? "heroes" : "sc2",
                    catalog.Tilesets().size());
        const std::string tileset(renderer::profiles::sc2_heroes::DefaultTileset(heroes));
        for (const std::string& id : {std::string("DefaultLight"), std::string("GlueBackground"), tileset}) {
            const auto info = catalog.Resolve(id);
            if (!info) {
                std::printf("[render-census-lights] %s %s missing\n", heroes ? "heroes" : "sc2", id.c_str());
                continue;
            }
            const auto v = [](const Vector3f& c) {
                char b[64];
                std::snprintf(b, sizeof(b), "(%.6g %.6g %.6g)", c.x, c.y, c.z);
                return std::string(b);
            };
            std::printf("[render-census-lights] %s %s op=%u exposure=%g white=%g bloom=%g correctGamma=%d "
                        "shadows=%d ambient=%s key=%sx%g dir=%s spec=%sx%g fill=%sx%g dir=%s back=%sx%g dir=%s "
                        "amb*=%g diff*=%g spec*=%g emis*=%g envMap='%s' envMul=%g\n",
                        heroes ? "heroes" : "sc2", id.c_str(), info->operatorHdr, info->Param("HDRExposure"),
                        info->Param("HDRWhitePoint"), info->Param("HDRBloomThreshold"), info->correctGamma,
                        info->directionalLightShadows, v(info->ambientColor).c_str(), v(info->key.color).c_str(),
                        info->key.colorMultiplier, v(info->key.direction).c_str(),
                        v(info->key.specularColor).c_str(), info->key.specColorMultiplier,
                        v(info->fill.color).c_str(), info->fill.colorMultiplier, v(info->fill.direction).c_str(),
                        v(info->back.color).c_str(), info->back.colorMultiplier, v(info->back.direction).c_str(),
                        info->Param("HDRAmbientMultiplier"), info->Param("HDRDiffuseMultiplier"),
                        info->Param("HDRSpecMultiplier"), info->Param("HDREmisMultiplier"),
                        info->ambientEnvironmentMap.c_str(), info->ambientEnvironmentMultiplier);
        }
    }
}
