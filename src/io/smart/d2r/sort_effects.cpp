#if WDX_ENABLE_D2R

// Missiles, overlays and particle systems: each goes to who uses it, by the tables
// first, by its name second, and else to where its folder says.

#include "io/smart/d2r/d2r_part.h"
#include "io/smart/d2r/effects_owners.h"
#include "io/smart/d2r/world_names.h"
#include "io/smart/name_pattern.h"

#include <algorithm>
#include <array>
#include <map>
#include <set>
#include <unordered_set>

namespace whiteout::flakes::io::d2r::smart {

namespace {

constexpr std::string_view kOtherMissiles = "Other missiles", kOtherObjects = "Other objects",
                           kPortals = "Portals and waypoints", kLights = "Lights and fires";

/// Words that every other name of an effect has.
constexpr std::string_view kSilent[] = {"vfx",     "fx",   "mesh",    "objfx",    "objectfx", "overlay", "missile",
                                        "expansion", "new", "loop",   "looping",  "objctfx",  "vis",     "obj"};

/// Folders of objects by what their effects are of, where no row tells it.
constexpr std::array<std::string_view, 2> kObjectFolders[] = {
    {"shrines_healthmana", "Shrines"}, {"shrines_other", "Shrines"},        {"braziers", kLights},
    {"wells", "Wells and fountains"},  {"fountains", "Wells and fountains"}, {"waypoint_portals", kPortals},
    {"characters", "Bodies"},          {"env_organic", kLights},             {"env_wood", kLights}};

/// What a missile nobody owns is made of; the first that fits.
constexpr std::array<std::string_view, 2> kElements[] = {
    {"Weapons and throwables",
     "axe knife dagger spear javelin pilum glaive arrow bolt warshrike potion msl caltrops bone"},
    {"Lightning", "lightning electric spark cairn"},
    {"Fire", "fire flame lava molten burn explosion inferno"},
    {"Cold", "ice cold chill freeze frost blizzard icicle snow anya"},
    {"Poison", "poison plague"},
    {"Blood", "blood guts gore puddle queen"},
    {"Rocks and debris", "rock ceiling debris chunk stone chip tower"},
    {"Smoke and mist", "smoke mist cloud vapor steam lure"},
    {"Traps", "skull spike"},
    {"Light and spirit", "light glow soul spirit nova holy orb beam hand staff sun"}};

std::string ElementOf(std::string_view name) {
    for (const auto& [element, words] : kElements)
        for (const std::string_view word : SplitAt(words, " "))
            if (name.find(word) != std::string_view::npos)
                return std::string(element);
    return {};
}

/// What stands before the extension, however it is called.
std::string_view BeforeDot(std::string_view name) {
    return name.substr(0, name.rfind('.'));
}

/// `colbarbfrenzy` as its parts: a name leaves the words of its monster out.
void AddMonsterWords(std::string_view monster, Strings& out) {
    const std::string plain = NoDigits(monster);
    std::string part;
    for (usize i = 0; i < plain.size(); ++i) {
        const bool behind = std::string_view(plain).substr(0, i).ends_with("barb");
        const bool before = std::string_view(plain).substr(0, i).ends_with("ant") &&
                            std::string_view(plain).substr(i).starts_with("barb");
        if (behind || before) {
            out.push_back(part);
            part.clear();
        }
        part += plain[i];
    }
    out.push_back(part);
    if (!plain.empty())
        out.push_back(plain.substr(0, plain.size() - 1));
    // Two are spelled another way in the names of their effects.
    if (plain == "colossal")
        out.emplace_back("colossalbarb");
    else if (plain == "ancientbarb")
        out.emplace_back("ancientbard");
    std::erase_if(out, [](const std::string& word) { return word.size() <= 3; });
}

class Sorter {
public:
    Sorter(const Records& records, const Units& units, std::span<const Skill> skills, std::span<const Row> objects)
        : records_(records), units_(units), owners_(records, units, skills) {
        const auto add = [&](u32 file, const Row& row) {
            if (records.Path(file).ends_with(".json"))
                objects_.insert_or_assign(std::string(Without(records.FileName(file), ".json")), &row.levels);
        };
        for (const Row& row : objects) {
            add(row.file, row);
            for (const Row::Look& look : row.looks)
                add(look.file, row);
        }
        const Table& overlays = records.Of("overlay");
        for (usize i = 0; i < overlays.Count(); ++i)
            for (const std::string& name :
                 std::set<std::string>{Fold(overlays.At(i)["overlay"]), Fold(overlays.At(i)["Filename"])})
                overlayNames_[name].push_back(Lower(overlays.At(i)["overlay"]));
        for (const Records::Overlay& overlay : records.Overlays())
            for (const u32 part : overlay.parts)
                shownBy_[part].push_back(overlay.name);
    }

    std::vector<Row> Run() {
        const auto [first, last] = records_.In("data/hd/missiles/");
        for (u32 file = first; file < last; ++file)
            if (records_.Path(file).ends_with(".json"))
                AddMissile(file);
        for (const std::string_view folder : {"data/hd/bvt/", "data/hd/vfx/"}) {
            const auto [from, to] = records_.In(folder);
            for (u32 file = from; file < to; ++file)
                if (IsDrawn(file) && !taken_.contains(file))
                    AddEffect(file);
        }
        for (u32 file = first; file < last; ++file)
            if (IsDrawn(file) && !taken_.contains(file)) {
                const std::string_view name = records_.FileName(file);
                Add(file, {std::string(kEffects), std::string(kOtherMissiles), ElementOf(name)},
                    NameOfEffect(records_, name, {}));
            }
        AddFloating();
        return std::move(out_);
    }

private:
    bool IsDrawn(u32 file) const {
        const std::string_view path = records_.Path(file);
        return path.ends_with(".model") || path.ends_with(".particles");
    }

    Row& Add(u32 file, Strings levels, EffectName name) {
        Row& row = out_.emplace_back();
        row.area = Row::Area::Effects;
        row.file = file;
        for (const std::string& level : levels)
            AddNew(row.words, level);
        row.levels = std::move(levels);
        row.title = std::move(name.title);
        row.tag = std::move(name.which);
        return row;
    }

    /// The files a missile draws are its variants.
    void AddMissile(u32 file) {
        const std::string unit(Without(records_.FileName(file), ".json"));
        const std::span<const Owner> owners = owners_.OfMissile(unit);
        // Of several the one it is named after, else the first.
        std::optional<Owner> owner = owners_.InName(unit);
        if (!owners.empty() && (!owner || std::find(owners.begin(), owners.end(), *owner) == owners.end()))
            owner = owners.front();
        Strings levels = owner ? owners_.LevelsOf(*owner)
                               : Strings{std::string(kEffects), std::string(kOtherMissiles), ElementOf(unit)};
        Strings said(levels.begin() + 1, levels.end());
        if (owner && owner->kind == Owner::Kind::Unit) {
            said.push_back(owner->name);
            said.push_back(NoDigits(owner->name));
        }
        const std::span<const u32> parts = records_.PartsOf(file);
        if (parts.empty())
            levels = {std::string(kHidden), "Missiles that show nothing"};
        Row& row = Add(file, std::move(levels), NameOfEffect(records_, unit, said));
        for (const u32 part : parts) {
            row.looks.push_back({part, PlainName(records_.FileName(part))});
            const std::string_view path = records_.Path(part);
            if (path.ends_with(".particles") || path.find("/vfx/") != std::string_view::npos ||
                path.find("/missiles/") != std::string_view::npos)
                taken_.insert(part);
        }
        AddNew(row.words, Replaced(unit, "_", " "));
        for (const std::string& missile : owners_.MissilesOf(unit))
            AddNew(row.words, missile);
        constexpr usize kMost = 6;
        for (usize i = 0; i < std::min(owners.size(), kMost); ++i)
            AddNew(row.words, owners_.LevelsOf(owners[i]).back());
    }

    /// What the effects of an object are of: `Shrines`, `Containers`.
    std::string KindOfObject(const std::string& object) const {
        const auto it = objects_.find(object);
        if (it == objects_.end())
            return {};
        const Strings& levels = *it->second;
        if (levels[0] == kHidden || levels.size() < 2)
            return {};
        if (levels[0] == "Characters")
            return levels[0];
        if (levels[0] == kEffects)
            return levels.size() > 2 ? levels[2] : std::string();
        return levels.size() > 2 && (levels[2] == "Shrines" || levels[2] == kPortals) ? levels[2] : levels[1];
    }

    Strings LevelsOfUnit(std::string_view unit) const {
        if (units_.Find(unit))
            return owners_.LevelsOf({Owner::Kind::Unit, std::string(unit), {}, {}});
        return {std::string(kEffects), "Monsters", {}, Speak(WordsOf(unit))};
    }

    using Path = std::vector<std::string_view>;

    /// By the folder alone, for those the game keeps by who has them. Empty for the rest.
    Strings LevelsByFolder(const Path& path) const {
        const std::string effects(kEffects);
        if (path[2] == "bvt" || path[3] == "personal" || path[3] == "presets" || path[3] == "library")
            return {std::string(kHidden), "Tests and templates of the makers"};
        if (path[3] != "particles")
            return {};
        const std::string_view kind = path[4], in = path.size() > 5 ? path[5] : std::string_view();
        if (kind == "character") {
            if (in == "enemy" || in == "npc")
                return LevelsOfUnit(path[6]);
            if (in == "player")
                return {std::string(kSkills), Capital(path[6]), {}, "Character screen"};
            return {effects, "Hits and blood"};
        }
        if (kind == "objects") {
            std::string of = KindOfObject(std::string(path.size() > 7 ? path[6] : in));
            for (const auto& [folder, name] : kObjectFolders)
                if (of.empty() && folder == in)
                    of = name;
            return {effects, std::string(kObjects), of.empty() ? std::string(kOtherObjects) : of};
        }
        if (kind == "env") {
            if (in == "ui")
                return {"Menus and character screens", effects};
            if (ActOfFolder(in).empty())
                return {effects, "World", "Anywhere"};
            const Area area = AreaOf(in, path.size() > 7 ? path[6] : std::string_view());
            return {effects, "World", std::string(area.act), std::string(area.name)};
        }
        if (kind == "ui")
            return {effects, "Interface"};
        return {};
    }

    /// The rest: by who owns the overlay it is part of, by its name, by its folders.
    Strings LevelsByOwner(u32 file, const Path& path) const {
        const std::string effects(kEffects), objects(kObjects);
        const bool model = path.back().ends_with(".model"), particles = path[3] == "particles";
        std::string_view cls;
        std::string named;
        if (particles && path[4] == "overlays") {
            named = path[5] == "necro" ? "Necromancer" : Capital(path[5]);
            for (const std::string_view code : {"ama", "sor", "nec", "pal", "bar", "dru", "ass", "war"})
                if (ClassOfCode(code) == named)
                    cls = ClassOfCode(code);
        }
        const usize from = particles ? 5 : 4;
        std::string text;
        for (usize i = from; i < path.size(); ++i)
            text += (i == from ? "" : "/") + std::string(path[i]);

        std::optional<Owner> owner;
        const auto take = [&](const std::string& overlay) {
            if (const auto owners = owners_.OfOverlay(overlay); !owner && !owners.empty())
                owner = owners.front();
        };
        if (const auto shown = shownBy_.find(file); shown != shownBy_.end())
            for (const std::string& overlay : shown->second)
                take(overlay);
        for (usize i = 5; i < path.size(); ++i)
            if (const auto known = overlayNames_.find(Fold(BeforeDot(path[i]))); known != overlayNames_.end())
                for (const std::string& overlay : known->second)
                    take(overlay);
        static const NamePattern kExpansion("(expansion|exp)_");
        if (!owner)
            owner = owners_.InName(kExpansion.Replace(text, ""), cls);
        const bool shrine = text.find("shrine") != std::string::npos;
        if (shrine || (owner && !cls.empty() && owner->kind != Owner::Kind::Unit && owner->name != cls))
            owner.reset();

        static const NamePattern kPortal("portal|waypoint"), kBlood("blood|gore|gut|bits");
        const Strings rest = {effects, model ? "Meshes for effects" : "Other effects"};
        if (owner)
            return owners_.LevelsOf(*owner);
        if (!cls.empty())
            return {std::string(kSkills), std::string(cls)};
        if (shrine)
            return {effects, objects, "Shrines"};
        if (path.size() < 6)
            return rest;
        if (path[4] == "overlays" || path[4] == "overlay")
            return {effects, "States and buffs"};
        if (kPortal.In(text))
            return {effects, objects, std::string(kPortals)};
        if (kBlood.In(text))
            return {effects, "Hits and blood"};
        if (model && path[4] == "character" && path.size() > 7)
            return units_.Find(path[6]) ? LevelsOfUnit(path[6]) : Strings{effects, "Monsters"};
        if (model && path[4] == "objects")
            return {effects, objects, std::string(kOtherObjects)};
        if (path[4] == "missiles" || path[5] == "missiles")
            return {effects, std::string(kOtherMissiles), ElementOf(path.back())};
        return rest;
    }

    void AddEffect(u32 file) {
        const Path path = records_.Folders(file);
        const std::string_view name = path.back();
        if (const auto at = std::find(path.begin(), path.end(), "levitate");
            path.size() > 8 && at != path.end() && path[2] != "bvt" && path[3] != "personal") {
            floating_[std::string(at[1])].push_back(file);
            return;
        }
        Strings levels = LevelsByFolder(path);
        if (levels.empty())
            levels = LevelsByOwner(file, path);

        const bool deep = path.size() > 6, deeper = path.size() > 7;
        Strings said;
        for (usize i = 1; i < levels.size(); ++i) {
            said.push_back(levels[i]);
            if (deep && levels[0] != kEffects)
                for (const std::string_view word : SplitAt(levels[i], " "))
                    if (word.size() > 3)
                        said.emplace_back(word);
        }
        if (deep)
            said.push_back(NoDigitsBehind(path[6]));
        if (deep && path[4] == "character") {
            Strings monster;
            AddMonsterWords(path[6], monster);
            said.insert(said.end(), monster.begin(), monster.end());
        }
        if (deeper && path[4] == "env") {
            said.emplace_back(path[6]);
            said.push_back(std::string(path[5]) + std::string(path[6]));
            said.emplace_back("icecave");
            // Two folders are spelled another way in the names of what is in them.
            if (path[6] == "catacombs")
                said.emplace_back("catacomb");
            else if (path[6] == "monastery")
                said.emplace_back("monastry");
        }
        if (deeper && path[4] == "overlays") {
            said.emplace_back(path[5]);
            said.emplace_back("warlock");
        }
        EffectName title = NameOfEffect(records_, name, said);
        if (deeper && path[4] == "objects")
            title = NameByObject(name, path[6]);
        Row& row = Add(file, std::move(levels), std::move(title));
        if (name.ends_with(".model"))
            row.note = "Mesh";
        AddNew(row.words, BeforeDot(name));
        if (path[3] == "particles" && path[4] == "objects")
            AddNew(row.words, Replaced(deeper ? path[6] : path[5], "_", " "));
    }

    /// The object first, then what its effect adds.
    EffectName NameByObject(std::string_view name, std::string_view object) const {
        const std::string glued = Replaced(object, "_", "");
        const Strings said = {glued, NoDigits(glued)};
        const std::string own = Lower(NameOfEffect(records_, name, said).title);
        std::string more;
        for (const std::string_view word : SplitAt(own, " "))
            if (object.find(word) == std::string_view::npos && word != "neutral" && word != "objects")
                more += (more.empty() ? "" : " ") + std::string(word);
        EffectName out = NameOfEffect(records_, object, {});
        if (!more.empty() && Fold(object).find(Fold(more)) == std::string::npos)
            out.title += ", " + more;
        out.which = Label(Numbers(object));
        return out;
    }

    /// The glow of each weapon the Warlock lets float: a row for a kind of weapon.
    void AddFloating() {
        const auto pieceOf = [&](u32 file) {
            return Speak(WordsOf(
                Replaced(Replaced(records_.FileName(file), "vfx_levitating_", ""), "_objectfx", "")));
        };
        for (auto& [kind, files] : floating_) {
            std::stable_partition(files.begin(), files.end(), [&](u32 file) {
                return records_.Path(file).find("unique") == std::string_view::npos;
            });
            const std::string weapon = kind == "h2h"           ? "claw"
                                       : kind == "knife"       ? "dagger"
                                       : kind == "voodoo_head" ? "shrunken head"
                                                               : Replaced(kind, "_", " ");
            Row& row = Add(files.front(), {std::string(kSkills), "Warlock", "Eldritch", "Levitation Mastery"},
                           {"Floating " + weapon, pieceOf(files.front())});
            for (usize i = 1; i < files.size(); ++i)
                row.looks.push_back({files[i], pieceOf(files[i])});
            row.words = {"levitate", kind};
        }
    }

    const Records& records_;
    const Units& units_;
    const Owners owners_;
    std::vector<Row> out_;
    std::unordered_map<std::string, const Strings*> objects_; ///< The levels of each object.
    std::unordered_map<std::string, Strings> overlayNames_;   ///< The overlays by what their files are called.
    std::unordered_map<u32, Strings> shownBy_;                ///< The overlays that name a file.
    std::unordered_set<u32> taken_;                           ///< Files of missiles.
    std::map<std::string, std::vector<u32>> floating_;
};

} // namespace

bool IsSilentInEffects(std::string_view word) {
    return std::find(std::begin(kSilent), std::end(kSilent), word) != std::end(kSilent);
}

EffectName NameOfEffect(const Records& records, std::string_view fileName, std::span<const std::string> owner) {
    static const NamePattern kAct("(?<![a-z])act_?\\d_?");
    const NameParts parts = PartsOfName(
        kAct.Replace(Replaced(Replaced(fileName, "1ht", "one handed"), "2ht", "two handed"), ""));
    // What the folders say already, the longest first.
    std::set<std::string> known;
    for (const std::string& word : owner)
        if (!word.empty())
            known.insert(Fold(word));
    std::vector<std::string_view> said(known.begin(), known.end());
    std::stable_sort(said.begin(), said.end(),
                     [](std::string_view a, std::string_view b) { return a.size() > b.size(); });

    Strings words = parts.thing;
    std::erase_if(words, IsSilentInEffects);
    if (words.empty())
        words = parts.thing;
    std::vector<bool> gone(words.size());
    for (usize i = 0; i < words.size(); ++i)
        gone[i] = known.contains(words[i]) || known.contains(NoDigits(words[i]));
    // `blood_raven` for the Blood Raven.
    for (usize i = 0; i < words.size(); ++i) {
        std::string glued = words[i];
        for (usize j = i + 1; j < words.size(); ++j) {
            glued += words[j];
            if (known.contains(glued))
                std::fill(gone.begin() + static_cast<isize>(i), gone.begin() + static_cast<isize>(j) + 1, true);
        }
    }
    Strings left;
    for (usize i = 0; i < words.size(); ++i) {
        if (gone[i])
            continue;
        // `ancientbarbdeath`: glued to the next word.
        const auto before = std::find_if(said.begin(), said.end(), [&](std::string_view each) {
            return each.size() > 3 && words[i].starts_with(each) && words[i].size() > each.size() + 2;
        });
        records.Unglue(before == said.end() ? words[i] : words[i].substr(before->size()), left);
    }
    std::erase_if(left, IsSilentInEffects);
    return {Speak(left.empty() ? words : left), Label(parts.which), left.empty()};
}

std::vector<Row> SortEffects(const Records& records, const Units& units, std::span<const Skill> skills,
                             std::span<const Row> objects) {
    return Sorter(records, units, skills, objects).Run();
}

} // namespace whiteout::flakes::io::d2r::smart

#endif // WDX_ENABLE_D2R
