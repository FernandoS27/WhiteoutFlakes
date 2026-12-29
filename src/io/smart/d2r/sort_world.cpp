#if WDX_ENABLE_D2R

// The world's models: the words of a name tell the kind, its folders the place. Each
// stands twice, by what it is and by where it is.

#include "io/smart/d2r/d2r_part.h"
#include "io/smart/d2r/world_names.h"
#include "io/smart/name_pattern.h"

#include <algorithm>
#include <array>
#include <iterator>
#include <map>
#include <set>
#include <tuple>

namespace whiteout::flakes::io::d2r::smart {

namespace {

using world_words::Path;

constexpr std::string_view kEnvironment = "data/hd/env/", kLodModel = "_lod0.model", kGround = "Rocks and ground",
                           kMenus = "Menus and character screens", kTests = "Shadow, collision and test models";

template <usize N>
bool IsAny(std::string_view word, const std::string_view (&words)[N]) {
    return std::find(std::begin(words), std::end(words), word) != std::end(words);
}

/// Another look of a thing, not another thing.
constexpr std::string_view kStates[] = {"broken", "damaged", "destroyed", "dmg",    "damage", "snowy",
                                        "bloody", "clean",   "wet",       "burnt",  "burned", "dirty",
                                        "staged", "icy",     "noskirt",   "nofloor", "webbed", "opaque",
                                        "transparency", "grounding", "frozen"};
constexpr std::string_view kMaterials[] = {
    "stone",  "wood",    "wooden",    "metal", "iron", "ornate", "ice",      "snow",     "mud",
    "rock",   "marble",  "gold",      "leather", "brick", "linden", "beech", "elm",      "maple",
    "oak",    "dead",    "palm",      "cactus", "dogwood", "hawthorn", "witchhazel", "shad", "fern",
    "banyan", "cypress", "bristlecone", "tussock", "birch", "pine", "spruce", "burlap", "thatch", "canvas"};
/// What of these stands before its material: `tree oak`.
constexpr std::string_view kMadeOf[] = {"tree", "bush", "fence", "wall",   "pillar", "column", "stair", "stairs", "gate",
                                        "door", "roof", "bridge", "bowl",  "barrel", "post",   "path",  "floor"};
/// Words of a shape alone, beside the sizes.
constexpr std::string_view kShapes[] = {"pile",   "piles",  "cluster", "clump",  "set",   "stack",  "cap",    "corner",
                                        "square", "round",  "straight", "circle", "circular", "edge", "piece",  "pieces",
                                        "center", "middle", "single",  "double", "half",  "base",   "top",    "end",
                                        "large",  "small",  "medium",  "long",   "short", "big",    "tall",   "flat",
                                        "curved", "a",      "b",       "c",      "var",   "penta",  "triangle", "plain",
                                        "front",  "back",   "side",    "segment", "structure"};
constexpr std::string_view kHeaps[] = {"pile", "piles", "cluster", "clump", "stack"};

/// Pieces the makers put together of several, by a word of their folder.
struct Staged {
    std::string_view word;
    Path kind;
    std::string_view title;
};
constexpr Staged kStaged[] = {
    {"walls", {kBuildings, "Walls", ""}, "Wall"},
    {"wall", {kBuildings, "Walls", ""}, "Wall"},
    {"stonewalls", {kBuildings, "Walls", ""}, "Wall"},
    {"cathedral", {kBuildings, "Walls", ""}, "Wall"},
    {"pillars", {kBuildings, "Pillars and columns", ""}, "Pillar"},
    {"columns", {kBuildings, "Pillars and columns", ""}, "Pillar"},
    {"stairs", {kBuildings, "Stairs, ladders and platforms", ""}, "Stairs"},
    {"fences", {kBuildings, "Fences and railings", ""}, "Fence"},
    {"fortress", {kBuildings, "Towers and strongholds", ""}, "Fortress wall"},
    {"cliffs", {kNature, kGround, "Cliffs"}, "Cliff"},
    {"hills", {kNature, kGround, "Cliffs"}, "Cliff"},
    {"ledges", {kNature, kGround, "Cliffs"}, "Cliff"},
    {"ridges", {kNature, kGround, "Cliffs"}, "Cliff"},
    {"trees", {kNature, "Plants", "Trees"}, "Tree"},
};
constexpr std::string_view kStagedNouns[] = {"wall", "walls", "pillar", "pillars", "column",
                                             "columns", "cliff", "cliffs", "stairs", "fence"};

std::string Singular(std::string_view word) {
    if (word == "stairs")
        return "stairs";
    if (word == "bodies")
        return "body";
    return std::string(word.size() > 4 && word.ends_with('s') && !word.ends_with("ss") ? word.substr(0, word.size() - 1)
                                                                                       : word);
}

/// @p words with blanks between, each written out.
std::string Plain(std::span<const std::string> words) {
    std::vector<std::string_view> out;
    for (const std::string& word : words)
        out.push_back(WrittenOut(word));
    return Join(out);
}

template <typename Test>
Strings Those(const Strings& words, Test&& test) {
    Strings out;
    std::copy_if(words.begin(), words.end(), std::back_inserter(out), test);
    return out;
}

Strings LastTwo(const Strings& words) {
    return {words.end() - static_cast<isize>(std::min<usize>(words.size(), 2)), words.end()};
}

std::string Joined(std::span<const std::string_view> path) {
    return Join(path, "/");
}

/// One model and what its name says.
struct Model {
    u32 file = kNoIndex;
    Path kind;
    Area area;
    Strings apart; ///< Its place, when it is none of the world's things.
    std::string title, tag;
    usize states = 0; ///< The plainest look comes first.
    Strings folderWords;
};

class ModelReader {
public:
    explicit ModelReader(const Records& records) : records_(records), words_(WorldWords::Get()) {}

    Model Read(u32 file) const {
        Model out;
        out.file = file;
        const std::string_view path = records_.Path(file);
        std::vector<std::string_view> folders = SplitAt(path.substr(kEnvironment.size()), "/");
        const std::string_view base = Without(Without(folders.back(), ".model"), "_lod0"), top = folders[0];
        folders.pop_back();
        folders.erase(folders.begin(), folders.begin() + (top == "foliage" ? std::min<isize>(3, std::ssize(folders)) : 1));
        out.area = top == "foliage" ? AreaOfPlant(SplitAt(path.substr(kEnvironment.size()), "/")[1], folders, base)
                                    : AreaOfFolders(folders, base);

        const std::string_view folder = folders.empty() ? std::string_view() : folders.back();
        out.folderWords = words_.Cut(Runs(folder));
        WorldWords::DropNoise(out.folderWords);
        NameParts parts = PartsOfName(std::string(base) + ".model");
        WorldWords::DropNoise(parts.thing);
        const Strings words = words_.Cut(parts.thing);
        out.apart = Apart(path, top, folders, base);

        const bool staged = folder.find("staged") != std::string_view::npos || base.find("staged") != std::string_view::npos;
        const Staged* scene = staged ? StagedOf(out.folderWords) : nullptr;
        const WorldWords::Kind byName = words_.KindOf(words), byFolder = words_.KindOf(out.folderWords);
        const bool named = byName.path && (byName.strength >= 2 || !byFolder.path);
        out.kind = scene ? scene->kind : named ? byName.path : byFolder.path;

        const auto isState = [](const std::string& word) { return IsAny(word, kStates); };
        const auto isSize = [&](std::string_view word) { return words_.Is(word, world_words::Word::kSize); };
        const auto tellsLittle = [&](const std::string& word) {
            constexpr std::string_view kEnds[] = {"end", "corner", "long", "short", "x", "v"};
            return isState(word) || isSize(word) || IsAny(word, kEnds);
        };
        Strings said = Those(words, [](const std::string& word) { return word != "staged"; });
        if (std::all_of(said.begin(), said.end(), tellsLittle)) {
            const Strings before = LastTwo(out.folderWords);
            said.insert(said.begin(), before.begin(), before.end());
        }
        Strings states = Those(said, isState);
        Strings core = Those(said, [&](const std::string& word) { return !isState(word); });
        if (core.empty())
            core = said;
        out.title = scene ? TitleOfScene(*scene, core)
                          : Retitled(out.kind && out.kind == byName.path ? TitleOf(core) : Speak(core), core,
                                     out.folderWords);
        bool dressed = staged;
        if (folder.ends_with("_flow") && out.apart.empty()) {
            out.kind = {kNature, kGround, "Water and lava"};
            const bool lava = folder.find("lava") != std::string_view::npos ||
                              folder.find("mesa") != std::string_view::npos ||
                              folder.find("diab") != std::string_view::npos;
            out.title = !out.folderWords.empty() && out.folderWords[0] == "dry" ? "Dry river bed"
                        : lava                                                  ? "Lava surface"
                                                                                : "Water surface";
            parts.which = {std::string(base)};
            states.clear();
            dressed = false;
        }
        if (Runs(Lower(out.title)).empty() || !HasWord(Lower(out.title)))
            out.title = TitleOfFolder(out, folder);
        if (folder.find("collision") != std::string_view::npos)
            out.apart = {std::string(kHidden), std::string(kTests)};
        out.states = Join(states).size();
        for (std::string& state : states)
            state = state == "damage" ? "damaged" : state == "burned" ? "burnt" : std::string(WrittenOut(state));
        std::string look = Join(states);
        if (dressed && out.title.find("dressed") == std::string::npos && out.title.find(" with ") == std::string::npos)
            look += " dressed";
        out.tag = Label(parts.which, look);
        return out;
    }

private:
    static bool HasWord(std::string_view title) {
        const Strings words = Runs(title);
        return std::any_of(words.begin(), words.end(), [](const std::string& word) { return word.size() > 1; });
    }

    static Area AreaOfPlant(std::string_view act, std::span<const std::string_view> folders, std::string_view base) {
        // Those of all acts have the act in their name, or in their folder's.
        static const NamePattern kAct("^(act\\d|expansion)");
        if (act == "global") {
            if (const auto in = kAct.Find(base))
                act = (*in)[1];
            else if (const auto in2 = kAct.Find(folders.empty() ? std::string_view() : folders.back()))
                act = (*in2)[1];
        }
        return {ActOfFolder(act), {}};
    }

    static Area AreaOfFolders(std::span<const std::string_view> folders, std::string_view base) {
        if (folders.empty())
            return {};
        if (folders[0] != "global") {
            std::string more = folders.size() > 2 ? Joined(folders.subspan(2)) + '/' : std::string();
            more += base;
            return AreaOf(folders[0], folders.size() > 1 ? folders[1] : std::string_view(), more);
        }
        static const NamePattern kAct("^(act\\d|expansion|expanion)(_|$)");
        Area out;
        for (usize i = 0; i < folders.size() && out.name.empty(); ++i)
            if (const auto act = kAct.Find(folders[i])) {
                const bool alone = !ActOfFolder(folders[i]).empty() && i + 1 < folders.size();
                out = AreaOf((*act)[1].starts_with('e') ? "expansion" : (*act)[1], alone ? folders[i + 1] : folders[i],
                             Joined(folders.subspan(i)));
            }
        return out;
    }

    static Strings Apart(std::string_view path, std::string_view top, std::span<const std::string_view> folders,
                         std::string_view base) {
        static const NamePattern kAct("act(\\d)");
        static const NamePattern kHelper("shadproxy|_shadow$|_shad\\d*$|collision|blocker|terrainmask|scaleref|_test\\d*$|"
                                         "^test_|unitcube|fade_|^\\d+_?x_?\\d+|tempgore|sjdak|invisible");
        if ((!folders.empty() && folders[0] == "ui") ||
            (top == "foliage" && path.find("frontend") != std::string_view::npos)) {
            const auto act = kAct.Find(path);
            const std::string_view name = act ? ActName((*act)[1][0]) : std::string_view();
            return {std::string(kMenus), std::string(name.empty() ? "Character screens" : name)};
        }
        if (folders.empty() || folders[0] == "tests" || folders[0] == "utility" || kHelper.In(base))
            return {std::string(kHidden), std::string(kTests)};
        return {};
    }

    static const Staged* StagedOf(const Strings& words) {
        for (const std::string& word : words)
            for (const Staged& staged : kStaged)
                if (staged.word == word)
                    return &staged;
        return nullptr;
    }

    bool IsSize(std::string_view word) const {
        return words_.Is(word, world_words::Word::kSize);
    }

    /// The thing first, its size behind it: `Pillar, large`.
    std::string TitleOf(const Strings& core) const {
        const auto behind = [&](const std::string& word) { return IsSize(word) || word == "end" || word == "corner"; };
        const Strings head = Those(core, [&](const std::string& word) { return !behind(word); });
        const Strings tail = Those(core, behind);
        return head.empty() ? Speak(core) : Speak(head) + (tail.empty() ? "" : ", " + Plain(tail));
    }

    std::string TitleOfScene(const Staged& scene, const Strings& core) const {
        constexpr std::string_view kEnds[] = {"corner", "end", "int", "ext"},
                                   kParts[] = {"corner", "end", "inside", "int", "ext", "outside", "straight"};
        const Strings with = Those(core, [&](const std::string& word) {
            return !IsSize(word) && !IsAny(word, kParts) && !IsAny(word, kStagedNouns);
        });
        const Strings size = Those(core, [&](const std::string& word) { return IsSize(word) || IsAny(word, kEnds); });
        return std::string(scene.title) + (with.empty() ? ", dressed" : " with " + Plain(with)) +
               (size.empty() ? "" : ", " + Plain(size));
    }

    /// A name that only tells the shape gets its thing from the folder; and a material
    /// comes before what is made of it.
    std::string Retitled(std::string title, const Strings& core, const Strings& folder) const {
        std::string noun;
        for (const std::string& word : folder)
            if (words_.Names(word) || word == "structures" || word == "platforms")
                noun = Singular(word);
        const bool shape = std::all_of(core.begin(), core.end(),
                                       [&](const std::string& word) { return IsAny(word, kShapes) || IsSize(word); });
        const bool told = std::any_of(core.begin(), core.end(),
                                      [&](const std::string& word) { return Singular(word) == noun; });
        if (!noun.empty() && !told && shape && !core.empty()) {
            if (!IsAny(core.back(), kHeaps))
                return Speak({noun}) + ", " + Plain(core);
            Strings all{noun};
            all.insert(all.end(), core.begin(), core.end());
            return Speak(all);
        }
        if (core.size() > 1 && IsAny(core[1], kMaterials) && !IsAny(core[0], kMaterials) && IsAny(core[0], kMadeOf)) {
            Strings all = core;
            std::swap(all[0], all[1]);
            return Speak(all);
        }
        return title;
    }

    static std::string TitleOfFolder(const Model& model, std::string_view folder) {
        if (std::string title = Speak(LastTwo(model.folderWords)); !title.empty())
            return title;
        if (model.kind)
            return std::string(model.kind.sub.empty() ? model.kind.folder : model.kind.sub);
        const Strings words = Runs(folder);
        return words.empty() ? "Unnamed" : Speak({words.back()});
    }

    const Records& records_;
    const WorldWords& words_;
};

} // namespace

std::vector<Row> SortWorld(const Records& records) {
    std::vector<u32> files;
    for (const std::string_view folder : {"foliage/", "light/", "model/"}) {
        const auto [first, last] = records.In(std::string(kEnvironment) + std::string(folder));
        for (u32 file = first; file < last; ++file)
            if (records.Path(file).ends_with(".model"))
                files.push_back(file);
    }
    std::vector<Model> models(files.size());
    const ModelReader reader(records);
    InParallel(files.size(), [&](usize i) { models[i] = reader.Read(files[i]); });

    // One row for all looks of a thing in one place.
    using Key = std::tuple<Strings, std::string_view, std::string_view, std::string_view, std::string_view,
                           std::string_view, std::string>;
    std::map<Key, usize> at;
    std::vector<std::vector<const Model*>> groups;
    for (Model& model : models) {
        if (!model.kind)
            model.kind = {kObjects, "Other objects", ""};
        model.title = Capital(model.title);
        const Path& kind = model.kind;
        const auto [it, fresh] = at.try_emplace({model.apart, kind.top, kind.folder, kind.sub, model.area.act,
                                                 model.area.name, Lower(model.title)},
                                                groups.size());
        if (fresh)
            groups.emplace_back();
        groups[it->second].push_back(&model);
    }

    std::vector<Row> out, again;
    for (std::vector<const Model*>& group : groups) {
        std::stable_sort(group.begin(), group.end(),
                         [](const Model* a, const Model* b) { return std::tie(a->states, a->file) < std::tie(b->states, b->file); });
        const Model& first = *group.front();
        const Path& kind = first.kind;
        const std::string act(first.area.act), place(first.area.name);
        Row row;
        row.area = Row::Area::World;
        row.file = first.file;
        row.title = first.title;
        const auto tagOf = [](const Model& model) { return model.tag.empty() ? std::string("Plain") : model.tag; };
        row.tag = tagOf(first);
        for (usize i = 1; i < group.size(); ++i)
            row.looks.push_back({group[i]->file, tagOf(*group[i])});
        for (const std::string_view word : {kind.top, kind.folder, kind.sub, first.area.act, first.area.name})
            AddNew(row.words, word);
        constexpr usize kMostNames = 12;
        std::set<std::string> folderWords;
        for (usize i = 0; i < group.size(); ++i) {
            if (i < kMostNames)
                AddNew(row.words, Without(Without(records.FileName(group[i]->file), kLodModel), ".model"));
            folderWords.insert(group[i]->folderWords.begin(), group[i]->folderWords.end());
        }
        for (const std::string& word : folderWords)
            AddNew(row.words, word);
        if (!first.apart.empty()) {
            row.levels = first.apart;
            out.push_back(std::move(row));
            continue;
        }
        row.act = act;
        row.place = place;
        const std::string folder(kind.folder), sub(kind.sub);
        if (!act.empty()) {
            Row& other = again.emplace_back(row);
            other.levels = {"Acts", act, place, kind.top == kBuildings ? std::string(kBuildings) : folder,
                            sub.empty() ? folder : sub};
            other.again = true;
        }
        row.note = InOneLine({place, act});
        row.levels = {std::string(kind.top), folder};
        if (!sub.empty())
            row.levels.push_back(sub);
        row.levels.push_back(act);
        row.levels.push_back(place);
        out.push_back(std::move(row));
    }
    out.insert(out.end(), std::make_move_iterator(again.begin()), std::make_move_iterator(again.end()));
    return out;
}

std::vector<Row> SortGround(const Records& records) {
    struct Preset {
        std::string_view name, level;
        usize version = 0;
    };
    std::unordered_map<std::string, Preset> presets; ///< By its map, the first.
    const Table& laid = records.Of("lvlprest");
    for (usize i = 0; i < laid.Count(); ++i)
        for (usize version = 1; version <= 6; ++version)
            if (const std::string_view map = laid.At(i)["File" + std::to_string(version)]; !map.empty() && map != "0")
                presets.try_emplace(Replaced(Lower(Replaced(map, "\\", "/")), ".ds1", ""),
                                    Preset{laid.At(i)["Name"], laid.At(i)["LevelId"], version});
    std::unordered_map<std::string_view, std::string_view> levels;
    const Table& named = records.Of("levels");
    for (usize i = 0; i < named.Count(); ++i)
        levels[named.At(i)["Id"]] = records.Name(named.At(i)["LevelName"]);

    static const NamePattern kAct("^(Act \\d|Expansion|Garden)\\s*-?\\s*"), kNumber("\\s+(\\d+[a-z]?)$");
    std::vector<Row> out;
    std::map<std::pair<Strings, std::string>, usize> at;
    for (const std::string_view kind : {"cluster/", "preset/"}) {
        const std::string root = std::string(kEnvironment) + std::string(kind);
        const auto [first, last] = records.In(root);
        for (u32 file = first; file < last; ++file) {
            const std::string_view path = records.Path(file);
            if (!path.ends_with(".model"))
                continue;
            const std::string_view map = path.substr(root.size(), path.rfind('/') - root.size());
            const std::vector<std::string_view> folders = SplitAt(map, "/");
            const std::string_view name = folders.back();
            Strings where;
            std::string title, tag = Label(Numbers(name));
            std::string_view level;
            if (folders[0] == "prop_warehouse" || folders[0] == "prop_palette" ||
                map.find("test") != std::string_view::npos) {
                where = {std::string(kHidden), "Prop shelves and test scenes"};
                title = Speak(WordsOf(name));
            } else {
                const Area area = AreaOf(folders[0], folders.size() > 1 ? folders[1] : std::string_view(),
                                         folders.size() > 2 ? Joined(std::span(folders).subspan(2)) : std::string());
                where = {"Terrain", std::string(area.act.empty() ? ActName('5') : area.act),
                         std::string(area.name.empty() ? "Colossal Summit" : area.name)};
                if (const auto preset = presets.find(std::string(map)); preset != presets.end()) {
                    title = Tidy(kAct.Replace(preset->second.name, ""));
                    tag.clear();
                    if (const auto number = kNumber.Find(title)) {
                        tag = std::string((*number)[1]);
                        title.resize(number->Begin());
                    }
                    if (preset->second.version > 1)
                        tag += (tag.empty() ? "" : " ") + ("version " + std::to_string(preset->second.version));
                    if (const auto it = levels.find(preset->second.level); it != levels.end())
                        level = it->second;
                } else {
                    title = (kind == "cluster/" ? "Patch: " : "") + Speak(WordsOf(name));
                }
                if (tag.empty())
                    tag = "First";
            }
            title = Capital(title);
            const auto [it, fresh] = at.try_emplace({where, title}, out.size());
            if (fresh) {
                Row& row = out.emplace_back();
                row.area = Row::Area::Ground;
                row.file = file;
                row.title = title;
                row.tag = tag;
                for (const std::string& each : where)
                    AddNew(row.words, each);
                row.levels = std::move(where);
            } else {
                out[it->second].looks.push_back({file, tag});
            }
            Row& row = out[it->second];
            if (row.note.empty())
                row.note = level;
            AddNew(row.words, name);
            AddNew(row.words, level);
        }
    }
    return out;
}

} // namespace whiteout::flakes::io::d2r::smart

#endif // WDX_ENABLE_D2R
