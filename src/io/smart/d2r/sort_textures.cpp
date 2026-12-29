#if WDX_ENABLE_D2R

// The textures: all maps of a material are one row, called and placed as the thing
// that wears it, or by the words of its name as the models are.

#include "io/smart/d2r/d2r_part.h"
#include "io/smart/d2r/world_names.h"
#include "io/smart/name_pattern.h"

#include <algorithm>
#include <array>
#include <map>
#include <tuple>

namespace whiteout::flakes::io::d2r::smart {

namespace {

using world_words::Path;

/// What a map is, by the end of its name.
constexpr std::array<std::string_view, 2> kMaps[] = {
    {"alb", "Color"},     {"orm", "Occlusion, roughness, metal"}, {"nrm", "Normal"},   {"sss", "Scattering"},
    {"ktint", "Tint"},    {"mask", "Mask"},                       {"thickness", "Thickness"}, {"stamp", "Stamp"},
    {"flow", "Flow"},     {"path", "Path"},                       {"mono", "Gray"},    {"hrt", "Height"},
    {"n", "Normal"},      {"msk", "Mask"},                        {"alpha", "Alpha"},   {"flowmap", "Flow"},
    {"flw", "Flow"},      {"threshold", "Threshold"},             {"b", "Backscatter"}};
/// The one a material opens as comes first.
constexpr std::string_view kMapOrder[] = {"alb", "mono", "orm", "nrm", "n"};
/// Behind a `$`: one part of a map.
constexpr std::array<std::string_view, 2> kChannels[] = {{"r", "red"},   {"g", "green"},       {"b", "blue"},
                                                         {"a", "alpha"}, {"rgb", "color alone"}, {"nrm", "normal alone"}};

constexpr std::string_view kTests = "Test pictures", kGroundLevel = "Ground";
/// The folders of the pictures of effects.
constexpr std::array<std::string_view, 2> kEffectKinds[] = {
    {"decal", "Decals"},          {"fire", "Fire and smoke"},      {"smoke", "Fire and smoke"},
    {"light", "Light and glow"},  {"noise", "Noise and masks"},    {"mask", "Noise and masks"},
    {"gradient", "Gradients"},    {"lut", "Gradients"},            {"magic", "Magic"},
    {"liquid", "Water and blood"}, {"blood", "Water and blood"},   {"water", "Water and blood"},
    {"ice", "Ice"},               {"debris", "Rocks and debris"},  {"rock", "Rocks and debris"},
    {"ui", "Interface"},          {"geo", "Shapes and surfaces"},  {"graphic", "Symbols"},
    {"animal", "Animals and bodies"}, {"common", "Shapes and surfaces"},
    {"pyro", "Fire and smoke"},   {"fluid", "Water and blood"},  {"energy", "Lightning and energy"},
    {"distortion", "Distortion"}, {"volumetric", "Smoke and mist"}, {"particulate", "Sparks and dust"}};

template <usize N>
std::string_view Known(std::string_view word, const std::array<std::string_view, 2> (&rows)[N]) {
    for (const auto& [known, name] : rows)
        if (word == known)
            return name;
    return {};
}

bool IsOneOf(std::string_view word, std::initializer_list<std::string_view> words) {
    return std::find(words.begin(), words.end(), word) != words.end();
}

/// `oak_alb$rgb` in its parts.
struct MapName {
    std::string material;
    std::string_view map, channel;
};
MapName MapOf(std::string_view name) {
    MapName out;
    name = Without(Without(name, ".texture"), ".dds");
    if (const usize mark = name.find('$'); mark != std::string_view::npos) {
        out.channel = name.substr(mark + 1);
        name = name.substr(0, mark);
    }
    out.material = name;
    const usize last = name.rfind('_');
    if (last == std::string_view::npos || last < 3)
        return out;
    std::string_view end = name.substr(last + 1);
    end = end.substr(0, end.find_last_not_of("0123456789") + 1);
    for (const auto& map : kMaps)
        if (end == map[0]) {
            out.map = map[0];
            out.material = name.substr(0, last);
        }
    return out;
}

/// All maps of one material, the one it opens as first.
struct Material {
    std::string name;
    std::vector<std::pair<u32, MapName>> maps;
};

class Sorter {
public:
    Sorter(const Records& records, const UnitPlaces& places)
        : records_(records), places_(places), words_(WorldWords::Get()) {}

    std::vector<Row> Run() {
        std::map<std::pair<std::string_view, std::string>, usize> at;
        std::vector<Material> materials;
        const auto hasColor = [&](std::string_view folder, const std::string& material) {
            return records_.Find(std::string(folder) + '/' + material + "_alb.texture") != kNoIndex;
        };
        for (u32 file = 0; file < records_.FileCount(); ++file) {
            const std::string_view path = records_.Path(file);
            if (!path.ends_with(".texture") && !path.ends_with(".dds"))
                continue;
            const std::string_view folder = path.substr(0, path.rfind('/'));
            MapName map = MapOf(records_.FileName(file));
            // `hut_b` alone is the second hut.
            if (map.map == "b" && !hasColor(folder, map.material))
                map = {map.material + "_b", {}, map.channel};
            const auto [it, fresh] = at.try_emplace({folder, map.material}, materials.size());
            if (fresh)
                materials.push_back({map.material, {}});
            materials[it->second].maps.emplace_back(file, std::move(map));
        }
        for (Material& material : materials)
            std::stable_sort(material.maps.begin(), material.maps.end(), [](const auto& a, const auto& b) {
                const auto rank = [](const MapName& map) {
                    return std::pair(!map.channel.empty(), std::find(std::begin(kMapOrder), std::end(kMapOrder), map.map) -
                                                               std::begin(kMapOrder));
                };
                return rank(a.second) < rank(b.second);
            });
        std::vector<Row> out(materials.size());
        InParallel(materials.size(), [&](usize i) { out[i] = RowOf(materials[i]); });
        return out;
    }

private:
    static std::string LabelOf(const MapName& map) {
        std::string out(map.map.empty() ? "Picture" : Known(map.map, kMaps));
        if (!map.channel.empty()) {
            const std::string_view known = Known(map.channel, kChannels);
            out += ", " + std::string(known.empty() ? map.channel : known);
        }
        return out;
    }

    /// What a material is called by its own name, and the words that says it in.
    struct Named {
        Strings words;  ///< Each as it stands, numbers too.
        std::string title;
        std::string numbers; ///< The last two.
    };
    Named NameOf(const std::string& material, const Strings& folderWords) const {
        static const NamePattern kPlace("(act\\d|expansion|exp)_"), kAct("act\\d");
        const auto silent = [](const std::string& word) { return IsOneOf(word, {"t", "fx", "map", "low"}); };
        Named out;
        Strings runs = Runs(kPlace.Replace(material, ""), true);
        WorldWords::DropNoise(runs);
        std::erase_if(runs, silent);
        for (usize i = 0; i < runs.size(); ++i) {
            const std::string& word = runs[i];
            // `trees_tree_oak`: the makers' folders say a thing twice.
            const bool twice = i + 1 < runs.size() && word.size() > 3 && !IsDigits(word) &&
                               (runs[i + 1] == word || runs[i + 1] + 's' == word || runs[i + 1] == word + 's');
            if (twice)
                continue;
            if (IsDigits(word))
                out.words.push_back(Label({word}));
            else
                records_.Unglue(word, out.words);
        }
        Strings shown;
        for (const std::string& word : out.words)
            shown.push_back(word.size() > 1 ? std::string(WrittenOut(word)) : Capital(word));
        // A letter alone tells one of several: `B` is not to be read as a word.
        out.title = SpeakAsIs(shown);
        const Strings numbers = Numbers(kAct.Replace(material, ""));
        for (usize i = numbers.size() - std::min<usize>(numbers.size(), 2); i < numbers.size(); ++i)
            out.numbers += (out.numbers.empty() ? "" : " ") + Label({numbers[i]});
        if (out.title.empty())
            out.title = folderWords.empty() ? Speak({material}) : SpeakLastTwo(folderWords);
        return out;
    }
    static std::string SpeakAsIs(const Strings& words) {
        std::vector<std::string_view> out;
        for (const std::string& word : words)
            if (!word.empty() && (out.empty() || out.back() != word))
                out.push_back(word);
        return Capital(Join(out));
    }
    static std::string SpeakLastTwo(const Strings& words) {
        return Speak(std::span(words).subspan(words.size() - std::min<usize>(words.size(), 2)));
    }

    Row RowOf(const Material& material) const {
        const u32 file = material.maps.front().first;
        std::vector<std::string_view> path = records_.Folders(file);
        path.pop_back();
        path.erase(path.begin(), path.begin() + 2); // `data/hd`

        Strings folderWords;
        if (path.size() > 3)
            folderWords = Runs(Join(std::span(path).subspan(3), "_"));
        WorldWords::DropNoise(folderWords);
        std::erase_if(folderWords, [](const std::string& word) { return word == "texture" || word == "textures"; });
        folderWords = words_.Cut(folderWords);
        const Named named = NameOf(material.name, folderWords);

        Row row;
        row.area = Row::Area::Textures;
        row.file = file;
        row.title = named.title;
        row.words = {material.name};
        const std::string_view top = path[0];
        if (top == "character" || top == "objects")
            PlaceByUnit(row, path, material.name);
        else if (top == "items")
            PlaceByItem(row, path, named);
        else if (top == "env" && path.size() > 1 && IsOneOf(path[1], {"texture", "foliage", "model"}))
            PlaceByWorld(row, path, material.name, named, folderWords);
        else
            row.levels = LevelsOf(path);
        row.title = Capital(row.title);
        for (usize i = 1; i < row.levels.size(); ++i)
            AddNew(row.words, row.levels[i]);
        for (usize i = folderWords.size() - std::min<usize>(folderWords.size(), 3); i < folderWords.size(); ++i)
            AddNew(row.words, folderWords[i]);
        for (usize i = 1; i < material.maps.size(); ++i)
            row.looks.push_back({material.maps[i].first, LabelOf(material.maps[i].second)});
        row.tag = LabelOf(material.maps.front().second);
        return row;
    }

    static Strings LevelsOf(std::span<const std::string_view> path) {
        const std::string textures(kTextures);
        const std::string_view top = path[0], in = path.size() > 1 ? path[1] : std::string_view();
        const bool hidden = std::find(path.begin(), path.end(), "debug") != path.end();
        if (top == "vfx") {
            if (hidden || IsOneOf(in, {"personal", "presets", "library"}))
                return {std::string(kHidden), std::string(kTests)};
            if (in == "meshes")
                return {textures, std::string(kEffects), "Meshes for effects"};
            if (path.size() < 3)
                return {textures, std::string(kEffects), "Other"};
            const std::string_view kind = Known(path[2], kEffectKinds);
            return {textures, std::string(kEffects),
                    kind.empty() ? Speak({std::string(path[2])}) : std::string(kind)};
        }
        if (top == "missiles")
            return {textures, std::string(kEffects), "Missiles"};
        if (top == "bvt" || top == "debug")
            return {std::string(kHidden), std::string(kTests)};
        if (top == "env" && (in == "lut" || in == "ibl"))
            return {textures, "Color grading and light"};
        if (std::find(path.begin(), path.end(), "hair") != path.end())
            return {textures, "Hair tables"};
        return {textures, "Shared"};
    }

    void PlaceByUnit(Row& row, std::span<const std::string_view> path, const std::string& material) const {
        const std::string textures(kTextures);
        const bool character = path[0] == "character";
        const std::string unit(path.size() > 2 ? path[2] : std::string_view());
        const UnitPlaces::Place* place = unit.empty() ? nullptr : places_.Find(path[0], unit);
        if (!place) {
            row.levels = character ? Strings{textures, "Monsters", "Shared"}
                                   : Strings{textures, std::string(kObjects), "Other objects"};
            return;
        }
        const Strings& levels = place->levels;
        const std::string& title = place->title;
        if (levels[0] == "Classes") {
            row.levels = {textures, levels[0], levels[1]};
        } else {
            // Those of the world are by their kind at once, as there are so many.
            row.levels = {textures};
            if (levels[0] != kObjects && levels[0] != kNature)
                row.levels.push_back(levels[0]);
            row.levels.insert(row.levels.end(), levels.begin() + 1, levels.end());
            row.levels.push_back(title);
        }
        const std::string group = path.size() > 1 ? std::string(path[1]) : std::string();
        Strings said = {unit, NoDigits(unit), Replaced(NoDigits(unit), "_", ""), title, "objects", "object", "env",
                        Replaced(group, "_", "")};
        if (!character)
            said.emplace_back(Without(group, "s"));
        const EffectName own = NameOfEffect(records_, material, said);
        row.title = title;
        if (!own.saidAll && Fold(title).find(Fold(own.title)) == std::string::npos && Fold(own.title) != Fold(unit)) {
            row.title += ": " + Lower(own.title.substr(0, 1)) + own.title.substr(1);
            if (const Strings numbers = Numbers(material);
                !numbers.empty() && unit.find(numbers.back()) == std::string::npos)
                row.title += " " + Label({numbers.back()});
        }
        AddNew(row.words, title);
    }

    void PlaceByItem(Row& row, std::span<const std::string_view> path, const Named& named) const {
        const std::string_view kind = path.size() > 1 ? path[1] : std::string_view();
        const std::string_view name = path.size() > 3 && path[3] != "_monsters" ? path[3]
                                      : path.size() > 4                         ? path[4]
                                                                                : std::string_view();
        const UnitPlaces::Place* place = places_.Find("items", name);
        if (!place)
            place = places_.Find("items", std::string(kind) + '/' + std::string(path.size() > 2 ? path[2] : ""));
        if (!place) {
            row.levels = {std::string(kTextures), "Items",
                          kind == "weapon" ? "Weapons" : kind == "armor" ? "Armor" : "Other items"};
            return;
        }
        row.levels = {std::string(kTextures)};
        row.levels.insert(row.levels.end(), place->levels.begin(), place->levels.end());
        row.levels.push_back(place->title);
        if (place->title.empty())
            return;
        const std::string title = Fold(place->title), folders = Fold(path[path.size() - 1]) + Fold(path[path.size() - 2]);
        Strings more;
        for (const std::string& word : named.words)
            if (const std::string plain = Fold(word); !IsOneOf(word, {"weapon", "armor", "misc", "monsters"}) &&
                                                      title.find(plain) == std::string::npos &&
                                                      folders.find(plain) == std::string::npos)
                more.push_back(word);
        row.title = place->title + (more.empty() ? "" : ", " + Join(more));
        AddNew(row.words, Join(named.words));
    }

    void PlaceByWorld(Row& row, std::span<const std::string_view> path, const std::string& material, const Named& named,
                      const Strings& folderWords) const {
        static const NamePattern kAct("act\\d|expansion"), kArea("(?:act\\d|expansion)_([a-z]+)");
        const std::span<const std::string_view> in = path.subspan(2);
        const auto has = [&](std::string_view folder) { return std::find(in.begin(), in.end(), folder) != in.end(); };
        std::string act;
        std::string_view next;
        for (usize i = 0; i < in.size() && act.empty(); ++i)
            if (!ActOfFolder(in[i]).empty()) {
                act = in[i];
                next = i + 1 < in.size() ? in[i + 1] : std::string_view();
            }
        if (act.empty())
            if (const auto found = kAct.Find(material))
                act = (*found)[0];
        Area area;
        if (!act.empty()) {
            area = AreaOf(act, next, Join(in, "/"));
            if (area.name.empty())
                if (const auto found = kArea.Find(material))
                    area = AreaOf(act, (*found)[1]);
        }
        const std::string textures(kTextures), its(area.act), place(area.name);
        row.note = InOneLine({place, its});
        const std::string_view first = in.empty() ? std::string_view() : in[0];
        if (has("tests") || has("debug")) {
            row.levels = {std::string(kHidden), std::string(kTests)};
        } else if (has("ui")) {
            row.levels = {textures, "Menus and character screens", its};
        } else if (first == "terrain") {
            const bool stamp = has("stamp"), noise = has("noise");
            row.levels = {textures, std::string(kGroundLevel),
                          stamp         ? "Stamps"
                          : noise       ? "Noise"
                          : its.empty() ? "Shared"
                                        : its,
                          stamp || noise ? its : place, place};
        } else if (has("decal")) {
            row.levels = {textures, "Decals", its.empty() ? "Shared by all acts" : its, place};
        } else if (has("flow")) {
            row.levels = {textures, "Flow maps", its, place};
        } else {
            Strings words = Runs(material);
            WorldWords::DropNoise(words);
            std::erase_if(words, [](const std::string& word) { return IsOneOf(word, {"t", "fx", "map", "low"}); });
            words = words_.Cut(words);
            const WorldWords::Kind byName = words_.KindOf(words), byFolder = words_.KindOf(folderWords);
            Path kind = byName.path && (byName.strength >= 2 || !byFolder.path) ? byName.path : byFolder.path;
            if (!kind)
                kind = {kObjects, "Other objects", ""};
            row.levels = {textures, std::string(kind.sub.empty() ? kind.top : kind.folder),
                          std::string(kind.sub.empty() ? kind.folder : kind.sub), its, place};
            if (std::all_of(words.begin(), words.end(), [](const std::string& word) { return word.size() < 3; }))
                row.title = SpeakLastTwo(folderWords) + " " + named.numbers;
        }
    }

    const Records& records_;
    const UnitPlaces& places_;
    const WorldWords& words_;
};

} // namespace

const UnitPlaces::Place* UnitPlaces::Find(std::string_view kind, std::string_view name) const {
    const auto it = at.find(std::string(kind) + '/' + std::string(name));
    return it == at.end() ? nullptr : &it->second;
}

std::vector<Row> SortTextures(const Records& records, const UnitPlaces& places) {
    return Sorter(records, places).Run();
}

} // namespace whiteout::flakes::io::d2r::smart

#endif // WDX_ENABLE_D2R
