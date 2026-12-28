#include "replaceable_resolver.h"

#include "io/slk.h"
#include "io/wc3/text_lines.h"

#include <algorithm>
#include <cctype>
#include <mutex>
#include <utility>

namespace whiteout::flakes::io {

namespace {

/// `_` and `-` are the tables' two ways to say nothing.
bool Named(std::string_view cell) {
    return !cell.empty() && cell != "_" && cell != "-";
}

std::string_view WithoutExtension(std::string_view path) {
    const auto dot = path.rfind('.');
    const auto slash = path.find_last_of("/\\:");
    if (dot == std::string_view::npos || (slash != std::string_view::npos && dot < slash))
        return path;
    return path.substr(0, dot);
}

/// A model path as the tables spell one: no mod prefix, no extension, lower
/// case, backslashes.
std::string ModelStem(std::string_view path) {
    path = WithoutExtension(path);
    // A stored path's mods end in a colon each. A drive's colon ends nothing.
    if (const auto colon = path.rfind(':'); colon != std::string_view::npos && colon > 1)
        path.remove_prefix(colon + 1);
    std::string out;
    out.reserve(path.size());
    for (const char c : path)
        out += LowerAscii(c == '/' ? '\\' : c);
    return out;
}

std::string_view WithoutTrailingDigits(std::string_view s) {
    while (!s.empty() && std::isdigit(static_cast<unsigned char>(s.back())))
        s.remove_suffix(1);
    return s;
}

std::string_view LastPart(std::string_view stem) {
    const auto slash = stem.rfind('\\');
    return slash == std::string_view::npos ? stem : stem.substr(slash + 1);
}

std::string_view ParentFolder(std::string_view stem) {
    const auto last = stem.rfind('\\');
    if (last == std::string_view::npos)
        return {};
    const auto before = stem.rfind('\\', last - (last > 0));
    return stem.substr(before == std::string_view::npos ? 0 : before + 1,
                       last - (before == std::string_view::npos ? 0 : before + 1));
}

i32 ParseId(std::string_view text) {
    i32 value = 0;
    for (const char c : text) {
        if (c < '0' || c > '9')
            return 0;
        value = value * 10 + (c - '0');
    }
    return value;
}

/// One `[section]` of a skin file, its keys lower-cased.
struct SkinSection {
    std::string id;
    std::unordered_map<std::string, std::string> values;

    /// `key:hd` or `key:sd` where the section has it, else `key`.
    std::string_view Get(std::string_view key, std::string_view tier) const {
        std::string tiered(key);
        tiered += ':';
        tiered += tier;
        if (const auto it = values.find(tiered); it != values.end())
            return it->second;
        const auto it = values.find(std::string(key));
        return it == values.end() ? std::string_view{} : std::string_view(it->second);
    }
};

std::vector<SkinSection> ParseSkin(const std::vector<u8>& bytes) {
    std::vector<SkinSection> out;
    ForEachLine(bytes, [&](std::string_view line) {
        if (line.front() == '[') {
            if (const auto close = line.find(']'); close != std::string_view::npos)
                out.push_back({std::string(line.substr(1, close - 1)), {}});
            return;
        }
        const auto eq = line.find('=');
        if (eq == std::string_view::npos || out.empty())
            return;
        std::string key;
        for (const char c : line.substr(0, eq))
            key += LowerAscii(c);
        out.back().values.insert_or_assign(std::move(key), std::string(line.substr(eq + 1)));
    });
    return out;
}

/// The stock texture of a number, for a model no table knows.
std::string_view FixedPath(i32 replaceableId) {
    switch (replaceableId) {
    case 11: return "ReplaceableTextures\\Cliff\\Cliff0";
    case 31: return "ReplaceableTextures\\LordaeronTree\\LordaeronSummerTree";
    case 32: return "ReplaceableTextures\\AshenvaleTree\\AshenTree";
    case 33: return "ReplaceableTextures\\BarrensTree\\BarrensTree";
    case 34: return "ReplaceableTextures\\NorthrendTree\\NorthTree";
    case 35: return "ReplaceableTextures\\Mushroom\\MushroomTree";
    case 36: return "ReplaceableTextures\\RuinsTree\\RuinsTree";
    case 37: return "ReplaceableTextures\\OutlandMushroomTree\\MushroomTree";
    default: return {};
    }
}

/// `TextureCreateMultiTex` (0x1401C4410): the three files of an HD layer, with
/// a flat map for a missing one, and the plain file where no diffuse is.
void AppendMap(std::vector<std::string>& files, const std::string& stem, ReplaceableMap map) {
    switch (map) {
    case ReplaceableMap::Plain: files.push_back(stem + ".blp"); return;
    case ReplaceableMap::Diffuse: files.push_back(stem + "_Diffuse.blp"); return;
    case ReplaceableMap::Normal: files.push_back(stem + "_Normal.blp"); return;
    case ReplaceableMap::Orm: files.push_back(stem + "_ORM.blp"); return;
    }
}

std::vector<std::string> FilesOf(const std::string& stem, ReplaceableMap map, bool blighted) {
    std::vector<std::string> files;
    if (blighted)
        AppendMap(files, stem + "Blight", map);
    AppendMap(files, stem, map);
    switch (map) {
    case ReplaceableMap::Plain: break;
    case ReplaceableMap::Diffuse: AppendMap(files, stem, ReplaceableMap::Plain); break;
    case ReplaceableMap::Normal: files.emplace_back("Textures\\normal.tif"); break;
    case ReplaceableMap::Orm: files.emplace_back("Textures\\ORM.tif"); break;
    }
    return files;
}

std::mutex g_tablesMu;
std::shared_ptr<const ReplaceableTables> g_tables = std::make_shared<const ReplaceableTables>();

} // namespace

char TilesetLetter(Tileset ts) {
    switch (ts) {
    case Tileset::LordaeronSummer: return 'L';
    case Tileset::Ashenvale: return 'A';
    case Tileset::Barrens: return 'B';
    case Tileset::Northrend: return 'N';
    case Tileset::Felwood: return 'C';
    case Tileset::Dungeon: return 'D';
    case Tileset::Cityscape: return 'Y';
    case Tileset::LordaeronFall: return 'F';
    case Tileset::LordaeronWinter: return 'W';
    case Tileset::Outland: return 'O';
    case Tileset::SunkenRuins: return 'Z';
    case Tileset::IcecrownGlacier: return 'I';
    case Tileset::DalaranRuins: return 'J';
    case Tileset::BlackCitadel: return 'K';
    case Tileset::Underground: return 'G';
    case Tileset::Village: return 'V';
    case Tileset::Dalaran: return 'X';
    case Tileset::VillageFall: return 'Q';
    case Tileset::CityscapeRuins: return 'P';
    case Tileset::LordaeronCapital: return 'e';
    case Tileset::LordaeronCapitalRuins: return 'R';
    case Tileset::Undercity: return 'u';
    case Tileset::Count: break;
    }
    return 'L';
}

std::optional<Tileset> TilesetOfLetter(char letter) {
    for (u8 i = 0; i < static_cast<u8>(Tileset::Count); ++i)
        if (TilesetLetter(static_cast<Tileset>(i)) == letter)
            return static_cast<Tileset>(i);
    return std::nullopt;
}

std::shared_ptr<const ReplaceableTables> ReplaceableTables::Load(const ReadFn& read) {
    auto tables = std::make_shared<ReplaceableTables>();
    tables->LoadRows(read);
    tables->NameRows(read);
    tables->LoadCliffs(read);
    tables->BuildIndex();
    return tables;
}

void ReplaceableTables::LoadRows(const ReadFn& read) {
    SlkTable slk;
    std::unordered_map<std::string, usize> slkRow;
    if (const auto data = read("Units\\DestructableData.slk"))
        slk = ParseSlk(*data);
    const i32 colId = slk.FindColumn("DestructableID");
    for (usize r = 1; colId >= 0 && r < slk.RowCount(); ++r)
        slkRow.emplace(std::string(slk.Cell(r, colId)), r);
    const i32 colTilesets = slk.FindColumn("tilesets");
    const i32 colName = slk.FindColumn("Name");

    if (const auto data = read("Units\\DestructableSkin.txt")) {
        for (const SkinSection& s : ParseSkin(*data)) {
            Row row;
            row.id = s.id;
            row.name = s.Get("name", "sd");
            const auto tiered = [&](std::string_view tier) {
                Tiered t;
                t.file = ModelStem(s.Get("file", tier));
                if (const auto portrait = s.Get("portraitmodel", tier); Named(portrait))
                    t.portrait = ModelStem(portrait);
                if (const auto texture = s.Get("texfile", tier); Named(texture))
                    t.texture = WithoutExtension(texture);
                t.replaceableId = ParseId(s.Get("texid", tier));
                return t;
            };
            row.sd = tiered("sd");
            row.hd = tiered("hd");
            if (const auto it = slkRow.find(row.id); it != slkRow.end()) {
                row.tilesets = slk.Cell(it->second, colTilesets);
                if (row.name.empty())
                    row.name = slk.Cell(it->second, colName);
            }
            rows_.push_back(std::move(row));
        }
        return;
    }

    // Before the skin files the same keys were columns of the table itself.
    const i32 colFile = slk.FindColumn("file");
    const i32 colTexId = slk.FindColumn("texID");
    const i32 colTexFile = slk.FindColumn("texFile");
    if (colFile < 0 || colTexFile < 0)
        return;
    const i32 colDir = slk.FindColumn("dir");
    for (usize r = 1; r < slk.RowCount(); ++r) {
        Row row;
        row.id = slk.Cell(r, colId);
        row.name = slk.Cell(r, colName);
        row.tilesets = slk.Cell(r, colTilesets);
        std::string file(slk.Cell(r, colFile));
        if (const auto dir = slk.Cell(r, colDir); Named(dir))
            file = std::string(dir) + '\\' + file;
        row.sd.file = ModelStem(file);
        if (const auto texture = slk.Cell(r, colTexFile); Named(texture))
            row.sd.texture = WithoutExtension(texture);
        row.sd.replaceableId = ParseId(slk.Cell(r, colTexId));
        row.hd = row.sd;
        rows_.push_back(std::move(row));
    }
}

void ReplaceableTables::NameRows(const ReadFn& read) {
    std::unordered_map<std::string, std::vector<Row*>> byKey;
    for (Row& row : rows_)
        if (row.name.starts_with("WESTRING_"))
            byKey[row.name].push_back(&row);
    if (byKey.empty())
        return;
    const auto data = read("UI\\WorldEditGameStrings.txt");
    if (!data)
        return;
    ForEachLine(*data, [&](std::string_view line) {
        const auto eq = line.find('=');
        if (eq == std::string_view::npos)
            return;
        const auto named = byKey.find(std::string(line.substr(0, eq)));
        std::string_view text = line.substr(eq + 1);
        if (text.size() > 1 && text.front() == '"' && text.back() == '"')
            text = text.substr(1, text.size() - 2);
        if (named == byKey.end() || text.empty())
            return;
        for (Row* row : named->second)
            row->name = text;
    });
}

void ReplaceableTables::LoadCliffs(const ReadFn& read) {
    const auto data = read("TerrainArt\\CliffTypes.slk");
    if (!data)
        return;
    const SlkTable slk = ParseSlk(*data);
    const i32 colId = slk.FindColumn("cliffID");
    const i32 colModel = slk.FindColumn("cliffModelDir");
    const i32 colRamp = slk.FindColumn("rampModelDir");
    const i32 colDir = slk.FindColumn("texDir");
    const i32 colFile = slk.FindColumn("texFile");
    const i32 colOverride = slk.FindColumn("overrideTexture");
    for (usize r = 1; r < slk.RowCount(); ++r) {
        Cliff cliff;
        cliff.id = slk.Cell(r, colId);
        // `CLdi`: a C, the tileset's letter, the ground the face belongs to.
        if (cliff.id.size() < 2)
            continue;
        cliff.modelDir = slk.Cell(r, colModel);
        cliff.rampDir = slk.Cell(r, colRamp);
        const auto dir = slk.Cell(r, colDir), file = slk.Cell(r, colFile);
        if (Named(dir) && Named(file))
            cliff.terrainTexture = std::string(dir) + '\\' + std::string(file);
        if (const auto texture = slk.Cell(r, colOverride); Named(texture))
            cliff.texture = texture;
        else
            cliff.texture = cliff.terrainTexture;
        if (!cliff.texture.empty())
            cliffs_.push_back(std::move(cliff));
    }
}

void ReplaceableTables::BuildIndex() {
    for (u32 i = 0; i < rows_.size(); ++i) {
        const auto put = [i](Index& index, std::string_view key) {
            auto& rows = index[std::string(key)];
            if (rows.empty() || rows.back() != i)
                rows.push_back(i);
        };
        const auto add = [&](Index& index, Index& leaf, const std::string& stem) {
            if (stem.empty())
                return;
            put(index, stem);
            put(leaf, LastPart(stem));
        };
        add(sdIndex_, sdLeaf_, rows_[i].sd.file);
        add(sdIndex_, sdLeaf_, rows_[i].sd.portrait);
        add(hdIndex_, hdLeaf_, rows_[i].hd.file);
        add(hdIndex_, hdLeaf_, rows_[i].hd.portrait);
    }
}

const std::vector<u32>* ReplaceableTables::RowsOfModel(const ReplaceableQuery& query) const {
    // `AshenTree`, `AshenTree3`, and its stump `AshenTree3S` and death `AshenTree3D`.
    // The whole name first: `RockBridgeSmall45` is a row of its own.
    const auto match = [](const Index& index, std::string_view stem) -> const std::vector<u32>* {
        const auto find = [&](std::string_view key) -> const std::vector<u32>* {
            const auto it = index.find(std::string(key));
            return it == index.end() ? nullptr : &it->second;
        };
        if (const auto* rows = find(stem))
            return rows;
        if (const auto* rows = find(WithoutTrailingDigits(stem)))
            return rows;
        if (stem.ends_with('s') || stem.ends_with('d')) {
            stem.remove_suffix(1);
            if (const auto* rows = find(stem))
                return rows;
            return find(WithoutTrailingDigits(stem));
        }
        return nullptr;
    };
    const bool classic = query.tier == Wc3ArtTier::Classic;
    const std::string stem = ModelStem(query.modelPath);
    // A model extracted to disk keeps the game's folders behind its own.
    for (std::string_view rest = stem; !rest.empty();) {
        if (const auto* rows = match(classic ? sdIndex_ : hdIndex_, rest))
            return rows;
        const auto slash = rest.find('\\');
        if (slash == std::string_view::npos)
            break;
        rest.remove_prefix(slash + 1);
    }
    const Index& leaves = classic ? sdLeaf_ : hdLeaf_;
    if (const auto* rows = match(leaves, LastPart(stem)))
        return rows;
    return match(leaves, ModelStem(query.modelName));
}

const ReplaceableTables::Cliff* ReplaceableTables::CliffFor(std::string_view modelPath, Tileset tileset) const {
    const char letter = TilesetLetter(tileset);
    const std::string stem = ModelStem(modelPath);
    std::string_view folder = ParentFolder(stem);
    const Cliff* first = nullptr;
    const Cliff* city = nullptr;
    for (const Cliff& cliff : cliffs_) {
        if (cliff.id[1] != letter)
            continue;
        if (SameNoCase(cliff.modelDir, folder) || SameNoCase(cliff.rampDir, folder))
            return &cliff;
        const bool isCity = SameNoCase(cliff.modelDir, "CityCliffs");
        if (isCity && !city)
            city = &cliff;
        if (!isCity && !first)
            first = &cliff;
    }
    // `CliffDoodad\CityCliffDoodadCave1` stands in a city's cliff.
    if (folder.starts_with("city") || !first)
        return city ? city : first;
    return first;
}

std::string ReplaceableTables::TerrainCliff(std::string_view cliffStem, Tileset tileset) const {
    const char letter = TilesetLetter(tileset);
    for (const Cliff& cliff : cliffs_) {
        if (cliff.id[1] == letter && !cliff.terrainTexture.empty() && !cliffStem.empty() &&
            cliff.terrainTexture.back() == cliffStem.back())
            return cliff.terrainTexture;
    }
    return {};
}

ReplaceableAnswer ReplaceableTables::Resolve(const ReplaceableQuery& query) const {
    ReplaceableAnswer answer;
    const std::string_view fixed = FixedPath(query.replaceableId);
    const Row* row = nullptr;

    if (query.replaceableId >= 11) {
        const auto gives = [&](const Row& r) {
            const Tiered& t = Of(r, query.tier);
            return t.replaceableId == query.replaceableId && !t.texture.empty();
        };
        const auto pick = [&](const Row& r, ReplaceableRule rule) {
            row = &r;
            answer.rule = rule;
        };
        const auto* rows = RowsOfModel(query);
        if (rows && !query.row.empty()) {
            for (const u32 i : *rows)
                if (rows_[i].id == query.row && gives(rows_[i])) {
                    pick(rows_[i], ReplaceableRule::ChosenRow);
                    break;
                }
        }
        if (rows && !row) {
            const char letter = TilesetLetter(query.tileset);
            for (const u32 i : *rows) {
                const Row& r = rows_[i];
                if (!gives(r))
                    continue;
                if (r.tilesets.find(letter) != std::string::npos || r.tilesets.find('*') != std::string::npos) {
                    pick(r, ReplaceableRule::TilesetRow);
                    break;
                }
                if (!row)
                    pick(r, ReplaceableRule::FirstRow);
            }
        }
    }

    std::string stem;
    if (row) {
        stem = Of(*row, query.tier).texture;
        answer.row = row->id;
    } else if (const Cliff* cliff = query.replaceableId == 11 ? CliffFor(query.modelPath, query.tileset) : nullptr) {
        stem = cliff->texture;
        answer.rule = ReplaceableRule::Cliff;
    } else if (!fixed.empty()) {
        stem = fixed;
        answer.rule = ReplaceableRule::FixedPath;
    } else {
        return answer;
    }

    answer.files = FilesOf(stem, query.map, query.blighted);
    // An install from before CASC keeps each tileset's cliffs in an archive of
    // its own, which nothing here opens; the terrain's copy is the same stone.
    if (query.replaceableId == 11 && query.map == ReplaceableMap::Plain &&
        ModelStem(stem).starts_with("replaceabletextures\\cliff\\")) {
        if (const std::string terrain = TerrainCliff(stem, query.tileset); !terrain.empty() && terrain != stem)
            answer.files.push_back(terrain + ".blp");
    }
    return answer;
}

std::vector<ReplaceableRow> ReplaceableTables::RowsFor(const ReplaceableQuery& query) const {
    std::vector<ReplaceableRow> out;
    const auto* rows = RowsOfModel(query);
    if (!rows)
        return out;
    for (const u32 i : *rows) {
        const Tiered& t = Of(rows_[i], query.tier);
        if (t.texture.empty() || t.replaceableId < 11 ||
            (query.replaceableId != 0 && t.replaceableId != query.replaceableId))
            continue;
        out.push_back({rows_[i].id, rows_[i].name, rows_[i].tilesets, t.texture, t.replaceableId});
    }
    return out;
}

void ReplaceableTables::ForEachRow(
    Wc3ArtTier tier, const std::function<void(const std::string&, const ReplaceableRow&)>& each) const {
    for (const Row& r : rows_) {
        const Tiered& t = Of(r, tier);
        if (!t.texture.empty() && t.replaceableId >= 11)
            each(t.file, {r.id, r.name, r.tilesets, t.texture, t.replaceableId});
    }
}

std::shared_ptr<const ReplaceableTables> CurrentReplaceableTables() {
    std::lock_guard lk(g_tablesMu);
    return g_tables;
}

void SetReplaceableTables(std::shared_ptr<const ReplaceableTables> tables) {
    std::lock_guard lk(g_tablesMu);
    g_tables = tables ? std::move(tables) : std::make_shared<const ReplaceableTables>();
}

ReplaceableAnswer ResolveReplaceable(const ReplaceableQuery& query) {
    return CurrentReplaceableTables()->Resolve(query);
}

} // namespace whiteout::flakes::io
