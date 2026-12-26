#include "io/smart/wow/effects_scenes.h"

#include "io/name_filter.h" // LowerAscii

#include <algorithm>
#include <array>
#include <charconv>
#include <functional>
#include <iterator>
#include <map>
#include <set>

namespace whiteout::flakes::io::wow::smart {

namespace db = ::whiteout::database;

namespace {

constexpr std::string_view kDigits = "0123456789";

/// The zone a sky's name begins with, `8dru_`.
struct ZoneMark {
    std::string_view mark, zone;
};
constexpr ZoneMark kZoneMarks[] = {
    {"ard", "Ardenweald"},    {"arg", "Argus"},           {"at", "Arathor"},           {"can", "Zaralek Cavern"},
    {"cas", "Revendreth"},    {"des", "Vol'dun"},         {"dks", "Waking Shores"},    {"drg", "Dragon Isles"},
    {"drk", "Darkshore"},     {"dru", "Drustvar"},        {"dur", "Durotar"},          {"elw", "Elwynn"},
    {"emd", "Emerald Dream"}, {"esw", "Eversong Woods"},  {"gsl", "Ohn'ahran Plains"}, {"hgl", "Azure Span"},
    {"krs", "K'aresh"},       {"kul", "Kul Tiras"},       {"mal", "Maldraxxus"},       {"maw", "The Maw"},
    {"mxt", "Korthia"},       {"nzj", "Nazjatar"},        {"nzo", "Ny'alotha"},        {"pln", "Bastion"},
    {"riv", "Tiragarde"},     {"rtl", "Harandar"},        {"swa", "Nazmir"},           {"vdl", "Voidstorm"},
    {"wsg", "Warsong Gulch"}, {"zam", "Zul'Aman"},        {"zul", "Zuldazar"},
};

/// @brief Takes @p end off @p text when it ends so.
bool TakeEnd(std::string_view& text, std::string_view end) {
    if (!text.ends_with(end))
        return false;
    text.remove_suffix(end.size());
    return true;
}
/// The number @p text begins with, or 0.
u32 NumberOf(std::string_view text) {
    u32 number = 0;
    std::from_chars(text.data(), text.data() + text.size(), number);
    return number;
}
std::string_view WithoutNumber(std::string_view text) {
    return text.substr(0, text.find_last_not_of(kDigits) + 1);
}
bool IsNumber(std::string_view text) {
    return !text.empty() && text.find_first_not_of(kDigits) == std::string_view::npos;
}
std::string Lower(std::string_view text) {
    std::string out(text);
    for (char& c : out)
        c = static_cast<char>(LowerAscii(c));
    return out;
}

class SceneSorter {
public:
    SceneSorter(Part& part, const Vocabulary& vocabulary) : part_(part), vocabulary_(vocabulary) {}

    void Skies(std::span<const Model* const> models);
    void Interface(std::span<const Model* const> models);
    void Particle(const Model& model);
    void Camera(const Model& model);
    void Test(const Model& model);
    void Unnamed(std::span<const Model* const> models, const std::function<SpellHint(const Model&)>& hintOf);

private:
    struct Sky {
        std::string label;        ///< What its makers call it.
        std::map<u32, u32> maps; ///< With how many of a map's lights.
    };
    struct Map {
        std::string name;
        u32 expansion = 0;
    };

    NameId Own(std::string_view english) const {
        return part_.names.Own(english);
    }
    void PutPlaceholder(const Model& model, std::string_view folder, std::string_view title) const {
        part_.rows.Put({Own("Placeholders"), Own(folder)}, 0, model.Stem(), title, {}, model.file);
    }
    /// The words of a file name's part, cut where they are glued.
    std::string WordsOf(std::string_view text, std::string_view marks = "_") const {
        std::vector<std::string> words;
        for (const std::string_view part : PartsOf(text, marks))
            for (std::string& word : vocabulary_.Cut(part))
                words.push_back(std::move(word));
        return Titled(words);
    }
    void ReadSkies(std::map<u32, Sky>& skies, std::map<u32, Map>& maps) const;
    std::string SkyTitle(std::string_view stem, std::string_view label) const;
    void LoginScreen(const Model& model, std::string_view name, bool low, u32 expansion) const;
    void Mark(const Model& model) const;
    const Model* NearestNamed(const Model& model) const;

    Part& part_;
    const Vocabulary& vocabulary_;
};

/// How long the mark of an expansion and a zone is, `8dru_`; 0 for none.
usize MarkOf(std::string_view stem) {
    const usize digits = std::min(stem.find_first_not_of(kDigits), stem.size());
    const usize end = stem.find('_');
    return digits != 0 && end != std::string_view::npos && (end == digits + 2 || end == digits + 3) ? end + 1 : 0;
}

/// A file the list has only a number for.
bool IsUnnamed(const Model& model) {
    return IsNumber(model.Stem());
}

// ---- Skies -----------------------------------------------------------------

void SceneSorter::ReadSkies(std::map<u32, Sky>& skies, std::map<u32, Map>& maps) const {
    std::unordered_map<u32, std::array<u32, 2>> filesOfBox, filesOfParams;
    if (const auto table = part_.tables.Open("lightskybox", 1308501, 3))
        EachRow(*table, [&](const db::Row& row) {
            const std::array<u32, 2> files = {U(row, 2), U(row, 3)};
            filesOfBox.emplace(row.id(), files);
            for (const u32 file : files)
                if (file != 0)
                    skies[file];
            const std::string_view name = S(row, 0);
            const std::string small = Lower(name);
            if (files[0] != 0 && skies[files[0]].label.empty() && name.find_first_of("\\/") == std::string_view::npos &&
                small.find("test") == std::string::npos && small.find("temp") == std::string::npos &&
                small.find("reduced") == std::string::npos && small.find("demo") == std::string::npos)
                skies[files[0]].label = name;
        });
    if (const auto table = part_.tables.Open("lightparams", 1334669, 3))
        EachRow(*table, [&](const db::Row& row) {
            if (const auto box = filesOfBox.find(U(row, 3)); box != filesOfBox.end())
                filesOfParams.emplace(row.id(), box->second);
        });
    if (const auto table = part_.tables.Open("light", 1375579, 4))
        EachRow(*table, [&](const db::Row& row) {
            for (u32 i = 0; i < 8; ++i)
                if (const auto files = filesOfParams.find(U(row, 4, i)); files != filesOfParams.end())
                    for (const u32 file : files->second)
                        if (file != 0)
                            ++skies[file].maps[U(row, 3)];
        });
    if (const auto table = part_.tables.Open("map", 1349477, 9))
        EachRow(*table, [&](const db::Row& row) { maps[row.id()] = {std::string(S(row, 1)), U(row, 9)}; });
}

std::string SceneSorter::SkyTitle(std::string_view stem, std::string_view label) const {
    // `8dru_crimsonforest_sky01`: a label has the mark too, `08 DRU Crimson Forest`.
    const usize mark = MarkOf(stem);
    const bool marked = mark != 0;
    std::string title;
    if (marked && !label.empty()) {
        std::string_view rest = label;
        while (TakeEnd(rest, ".mdx") || TakeEnd(rest, ".m2")) {
        }
        const auto skip = [&](std::string_view of) {
            const usize count = std::min(rest.find_first_not_of(of), rest.size());
            rest.remove_prefix(count);
            return count;
        };
        const std::string_view whole = rest;
        skip(" ");
        const bool numbered = skip(kDigits) != 0;
        skip(" ");
        const usize letters = std::min(rest.find_first_of(" _"), rest.size());
        if (numbered && (letters == 2 || letters == 3)) {
            rest.remove_prefix(letters);
            skip(" _");
        } else {
            rest = whole;
        }
        // `WhirlwindStorm_Sky02` as `Whirlwind Storm Sky 2`.
        for (usize i = 0; i < rest.size(); ++i) {
            const char c = rest[i] == '_' ? ' ' : rest[i], before = title.empty() ? ' ' : title.back();
            const auto isLetter = [](char x) { return (x >= 'a' && x <= 'z') || (x >= 'A' && x <= 'Z'); };
            const bool number = c >= '0' && c <= '9';
            if ((before >= 'a' && before <= 'z' && c >= 'A' && c <= 'Z') || (isLetter(before) && number))
                title += ' ';
            if (number && c == '0' && isLetter(before) && i + 1 < rest.size() && IsNumber(rest.substr(i + 1, 1)))
                continue;
            if (c != ' ' || (before != ' ' && !title.empty()))
                title += c;
        }
        while (title.ends_with(' '))
            title.pop_back();
    }
    if (title.size() < 4) {
        std::vector<std::string> words;
        for (const std::string_view part : PartsOf(stem.substr(mark), "_"))
            for (std::string& word : vocabulary_.Cut(part))
                words.push_back(IsNumber(word) ? std::to_string(NumberOf(word)) : std::move(word));
        title = Titled(words);
    }
    // All of them are skies: a number behind the word says little.
    for (usize at = title.find("Skybox"); at != std::string::npos; at = title.find("Skybox", at))
        title.replace(at, 6, "Sky");
    if (const std::string plain(WithoutNumber(title)); plain.size() != title.size() && plain.ends_with(" Sky "))
        title = plain.substr(0, plain.size() - 1);
    if (marked)
        for (const ZoneMark& zone : kZoneMarks)
            if (stem.substr(0, mark - 1).substr(stem.find_first_not_of(kDigits)) == zone.mark &&
                Squeezed(title).find(Squeezed(zone.zone).substr(0, 5)) == std::string::npos)
                title = std::string(zone.zone) + ": " + title;
    return title;
}

void SceneSorter::Skies(std::span<const Model* const> models) {
    std::map<u32, Sky> skies;
    std::map<u32, Map> maps;
    ReadSkies(skies, maps);
    for (const Model* model : models) {
        const std::string_view stem = model->Stem();
        if (stem.find("test") != std::string_view::npos) {
            Test(*model);
            continue;
        }
        const Sky& sky = skies[model->id];
        std::vector<std::pair<u32, const Map*>> shownOn;
        for (const auto& [id, lights] : sky.maps)
            if (const auto map = maps.find(id); map != maps.end())
                shownOn.emplace_back(lights, &map->second);
        std::ranges::stable_sort(shownOn, std::greater(), [](const auto& each) { return each.first; });

        u32 expansion = ExpansionOfFile(model->id);
        constexpr u32 kFirstSkies = 210000; // Their files' ids say nothing, but their maps do.
        if (const u32 number = NumberOf(stem); number >= 6)
            expansion = std::min<u32>(number, kExpansions) - 1;
        else if (model->id <= kFirstSkies)
            for (const auto& [lights, map] : std::span(shownOn).first(std::min<usize>(shownOn.size(), 6)))
                expansion = std::min(expansion, map->expansion);
        std::string where;
        for (const auto& [lights, map] : std::span(shownOn).first(std::min<usize>(shownOn.size(), 3)))
            if (where.find(map->name) == std::string::npos)
                where += (where.empty() ? "" : ", ") + map->name;

        // `_layer01`, `_fog`: a part of the sky it is named after.
        std::string_view whole = WithoutNumber(stem), layer;
        for (const std::string_view part : {"_layer", "_fog", "_clouds"})
            if (TakeEnd(whole, part))
                layer = stem.substr(whole.size() + 1);
        if (layer.empty())
            whole = stem;
        part_.rows.Put({Own("Skies")}, Own(ExpansionName(expansion)), whole, SkyTitle(whole, sky.label), where,
                       model->file, layer);
    }
}

// ---- Interface -------------------------------------------------------------

void SceneSorter::LoginScreen(const Model& model, std::string_view name, bool low, u32 expansion) const {
    // `mainmenu_cata`, `mainmenu_cataclysm`, and a second screen of one, `mainmenu_midnight_02`.
    name.remove_prefix(std::min(name.find('_') + 1, name.size()));
    if (name == "mainmenu")
        name = {};
    const bool second = IsNumber(name.substr(name.rfind('_') + 1));
    std::string key(name == "battleforazeroth" ? "bfa" : name == "cataclysm" ? "cata" : name);
    const auto nameOf = [&](u32 of) { return std::string(part_.names.View(Own(ExpansionName(of)))); };
    const std::string title = expansion < kExpansions && !second ? nameOf(expansion)
                              : name.empty()                     ? nameOf(0)
                                                                 : WordsOf(name);
    part_.rows.Put({Own("Interface"), Own("Login screens")}, 0, key, title, {}, model.file, low ? "low detail" : "");
}

void SceneSorter::Mark(const Model& model) const {
    // `talktomequestion_important_grey`: a question mark of important quests, grey.
    static constexpr std::string_view kStates[] = {"inprogress", "trivial", "locked", "faded", "white", "grey", "gold"};
    std::string_view name = model.Stem().substr(std::string_view("talktome").size()), state;
    for (const std::string_view each : kStates)
        if (state.empty() && TakeEnd(name, each)) {
            state = each;
            TakeEnd(name, "_");
        }
    std::string words;
    if (name.starts_with("question")) {
        words = "question_";
        name.remove_prefix(std::string_view("question").size());
    }
    if (name.starts_with("mark"))
        name.remove_prefix(std::string_view("mark").size());
    words += name;
    const std::string title = words.empty() ? "Exclamation Mark" : WordsOf(words);
    part_.rows.Put({Own("Interface"), Own("Quest and talk marks")}, 0, words, title, "over a head", model.file,
                   state == "inprogress" ? "in progress" : state);
}

void SceneSorter::Interface(std::span<const Model* const> models) {
    // The screens behind a new character belong to races and classes.
    std::unordered_map<u32, std::set<std::string>> usersOf;
    std::unordered_map<u32, u32> expansionOf;
    const auto read = [&](const char* name, u32 file, u32 nameField, std::initializer_list<u32> screens) {
        if (const auto table = part_.tables.Open(name, file, *(screens.end() - 1)))
            EachRow(*table, [&](const db::Row& row) {
                for (const u32 field : screens)
                    if (const u32 screen = U(row, field))
                        usersOf[screen].emplace(S(row, nameField));
            });
    };
    read("chrraces", 1305311, 2, {20, 21, 22});
    read("chrclasses", 1361031, 0, {10, 11, 13});
    if (const auto table = part_.tables.Open("uiexpansiondisplayinfo", 1729547, 6))
        EachRow(*table, [&](const db::Row& row) {
            for (const u32 field : {5u, 6u})
                expansionOf.try_emplace(U(row, field), U(row, 3));
        });

    for (const Model* model : models) {
        const std::string_view stem = model->Stem();
        if (stem.starts_with("talktome")) {
            Mark(*model);
            continue;
        }
        if (model->path.find("/glues/") == std::string_view::npos) {
            const std::vector<std::string_view> folders = PartsOf(model->path, "/");
            part_.rows.Put({Own("Interface"), Own("Other scenes")}, 0, stem, WordsOf(stem.substr(MarkOf(stem)), "_-"),
                           folders.size() > 1 ? folders[1] : std::string_view(), model->file);
            continue;
        }
        std::string name(stem.substr(stem.starts_with("ui_") ? 3 : 0));
        bool low = false;
        for (const std::string_view word : {"_lowbandwidth", "_lowres", "_lowband"})
            if (const usize at = name.find(word); at != std::string::npos) {
                name.erase(at, word.size());
                low = true;
            }
        if (name.starts_with("mainmenu")) {
            const auto expansion = expansionOf.find(model->id);
            LoginScreen(*model, name, low, expansion == expansionOf.end() ? kExpansions : expansion->second);
            continue;
        }
        const bool warband = name.starts_with("rs_");
        const auto users = usersOf.find(model->id);
        std::string title = WordsOf(std::string_view(name).substr(warband ? 3 : 0)), note;
        if (users != usersOf.end()) {
            const std::set<std::string>& all = users->second;
            const auto same = std::find_if(all.begin(), all.end(), [&](const std::string& user) {
                return Squeezed(user).substr(0, 5) == Squeezed(name).substr(0, 5);
            });
            if (all.size() <= 2)
                title = same == all.end() ? *all.begin() : *same;
            for (const std::string& user : all)
                if (user != title)
                    note += (note.empty() ? "also " : ", ") + user;
        }
        part_.rows.Put({Own("Interface"), Own("Character screens")}, 0, name, title, warband ? "warband screen" : note,
                       model->file, low ? "low detail" : "");
    }
}

// ---- Small ones ------------------------------------------------------------

void SceneSorter::Particle(const Model& model) {
    std::string_view name = model.Stem();
    name = WithoutNumber(name);
    TakeEnd(name, "large") || TakeEnd(name, "walk");
    std::string words(name);
    for (const auto& [glued, apart] : {std::pair<std::string_view, std::string_view>{"bloodspurt", "blood_spurt_"},
                                       {"footstepspray", "footstep_spray_"},
                                       {"lootfx", "loot_sparkle_"},
                                       {"lootglow", "loot_sparkle_"}})
        if (words.starts_with(glued))
            words.replace(0, glued.size(), apart);
    part_.rows.Put({Own("Spell effects"), Own("Footsteps, blood and loot")}, 0, name, WordsOf(words), {}, model.file,
                   name == model.Stem() ? std::string_view() : model.Stem());
}

void SceneSorter::Camera(const Model& model) {
    PutPlaceholder(model, "Cameras", WordsOf(model.Stem()));
}

void SceneSorter::Test(const Model& model) {
    PutPlaceholder(model, "Effects and tests", TitledStem(model.Stem()));
}

// ---- Files without a name --------------------------------------------------

const Model* SceneSorter::NearestNamed(const Model& model) const {
    // The files of a patch are numbered by folder, so what is close by is of its kind.
    constexpr u32 kNear = 20;
    const std::span<const Model> all = part_.models.All();
    const usize at = static_cast<usize>(&model - all.data());
    const Model* best = nullptr;
    u32 distance = kNear + 1;
    const auto look = [&](const Model& other) {
        const u32 apart = other.id > model.id ? other.id - model.id : model.id - other.id;
        if (apart >= distance)
            return false;
        if (!IsUnnamed(other)) {
            best = &other;
            distance = apart;
        }
        return best != &other;
    };
    for (usize i = at; i-- > 0 && look(all[i]);) {
    }
    for (usize i = at + 1; i < all.size() && look(all[i]); ++i) {
    }
    return best;
}

void SceneSorter::Unnamed(std::span<const Model* const> models,
                          const std::function<SpellHint(const Model&)>& hintOf) {
    struct Kind {
        std::string_view path, folder;
    };
    static constexpr Kind kKinds[] = {{"item/", "Items"},          {"models/item/", "Items"},
                                      {"creature/", "Creatures"},  {"models/creature/", "Creatures"},
                                      {"spells/", "Spell effects"}, {"world/", "World objects"},
                                      {"models/world/", "World objects"}};
    std::unordered_map<u32, std::string> decor;
    if (const auto table = models.empty() ? std::nullopt : part_.tables.Open("housedecor", 5149691, 7))
        EachRow(*table, [&](const db::Row& row) { decor.try_emplace(U(row, 7), S(row, 0)); });

    for (const Model* model : models) {
        const auto put = [&](std::string_view folder, std::string_view title, std::string_view note) {
            const NameId heading = folder == "World objects" ? Own(ExpansionName(ExpansionOfFile(model->id))) : 0;
            part_.rows.Put({Own("Unnamed files"), Own(folder)}, heading, model->path, title, note, model->file);
        };
        if (const auto it = decor.find(model->id); it != decor.end() && !it->second.empty()) {
            put("Housing", it->second, "housing decor");
            continue;
        }
        const SpellHint hint = hintOf(*model);
        if (!hint.name.empty()) {
            put("Spell effects", hint.name, "spell");
            continue;
        }
        if (!IsUnnamed(*model)) { // A folder nobody knows yet.
            put("Other", WordsOf(model->Stem()), model->path.substr(0, model->path.rfind('/')));
            continue;
        }
        const Model* near = NearestNamed(*model);
        std::string_view folder = "Other";
        if (near)
            for (const Kind& kind : kKinds)
                if (near->path.starts_with(kind.path))
                    folder = kind.folder;
        if (hint.isEffect && folder != "Items")
            folder = "Spell effects";
        if (folder == "Other" || !near)
            put(folder, "File " + std::string(model->Stem()), {});
        else
            put(folder, "Near " + WordsOf(WithoutNumber(near->Stem().substr(MarkOf(near->Stem())))),
                "by its neighbour in " + std::string(near->path.substr(0, near->path.rfind('/'))));
    }
}

} // namespace

void SortScenes(Part& part, std::span<const Model* const> models, const Vocabulary& vocabulary,
                const std::function<SpellHint(const Model&)>& hintOf) {
    SceneSorter sorter(part, vocabulary);
    std::vector<const Model*> skies, screens, unnamed;
    for (const Model* model : models) {
        const std::string_view path = model->path;
        if (path.starts_with("environments/"))
            skies.push_back(model);
        else if (path.starts_with("interface/"))
            screens.push_back(model);
        else if (path.starts_with("particles/"))
            sorter.Particle(*model);
        else if (path.starts_with("cameras/"))
            sorter.Camera(*model);
        else if (path.starts_with("test/"))
            sorter.Test(*model);
        else
            unnamed.push_back(model);
    }
    sorter.Skies(skies);
    sorter.Interface(screens);
    sorter.Unnamed(unnamed, hintOf);
}

} // namespace whiteout::flakes::io::wow::smart
