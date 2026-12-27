#if WDX_ENABLE_D4

// Who lives in the world. A row is a model, and its actors are what it is used
// as: the plainest of them names it. People share a few bare bodies, so there an
// actor is a row, and somebody of the story is one row with all his models.

#include "io/smart/d4/creatures_names.h"
#include "io/smart/d4/d4_part.h"
#include "io/smart/name_pattern.h"

#include <algorithm>
#include <iterator>
#include <set>
#include <tuple>
#include <unordered_map>
#include <utility>

namespace whiteout::flakes::io::d4::smart {

namespace {

using Levels = std::vector<std::string>;
using Looks = std::vector<Row::Look>;

/// Things by a name, in the order the names came.
template <typename T>
class Groups {
public:
    T& operator[](const std::string& key) {
        const auto [it, fresh] = at_.try_emplace(key, all_.size());
        if (fresh)
            all_.emplace_back(key, T());
        return all_[it->second].second;
    }
    const std::vector<std::pair<std::string, T>>& All() const {
        return all_;
    }

private:
    std::vector<std::pair<std::string, T>> all_;
    std::unordered_map<std::string, usize> at_;
};

struct Model {
    i32 id = -1;
    std::string_view name;
    std::string low; ///< The name in small letters.
    std::span<const u32> actors;
    Looks skins;       ///< What a season or an event lays over it.
    bool skin = false; ///< It is one of those itself.
};

/// Somebody of the story, in one of his models.
struct Person {
    const Model* model = nullptr; ///< Null where only actors are known.
    std::vector<u32> actors;
};

/// Actors with one name in one region.
struct Folk {
    bool story = false;
    std::string title;
    std::string region;
    std::vector<u32> actors;
};

std::string Trimmed(const std::string& s) {
    const usize from = s.find_first_not_of(' '), to = s.find_last_not_of(' ');
    return from == std::string::npos ? std::string() : s.substr(from, to + 1 - from);
}

bool IsAnyOf(std::string_view word, std::initializer_list<std::string_view> of) {
    return std::find(of.begin(), of.end(), word) != of.end();
}
bool StartsWithAny(std::string_view name, std::initializer_list<std::string_view> of) {
    return std::any_of(of.begin(), of.end(), [&](std::string_view start) { return name.starts_with(start); });
}
bool Has(std::string_view text, std::string_view word) {
    return text.find(word) != std::string_view::npos;
}

class Creatures {
public:
    Creatures(const Records& records, std::vector<Row>& out) : r_(records), out_(out) {}

    void Run() {
        FindModels();
        FindSkins();
        for (const Model& model : models_)
            if (!model.skin && !SetAside(model) && !ThePlayers(model))
                Sort(model);
        PutFolk();
        PutPeople();
        PutParts();
    }

private:
    const Actor& ActorAt(u32 index) const {
        return r_.Actors()[index];
    }
    std::string_view NameOf(u32 actor) const {
        return r_.Name(ActorAt(actor).id);
    }
    std::string_view TitleOf(u32 actor) const {
        return r_.ActorTitle(ActorAt(actor).id);
    }

    // --- Rows. A reference to one is good until the next is put.

    Row& Put(i32 id, Levels levels, std::string_view heading, const std::string& title, std::string_view note = {}) {
        Row& row = out_.emplace_back();
        row.area = Area::Creatures;
        row.id = id;
        row.levels = std::move(levels);
        row.heading = heading;
        row.title = Trimmed(title);
        row.note = note;
        return row;
    }
    void PutWithLooks(const Model& model, Levels levels, std::string_view heading, const std::string& title) {
        Row& row = Put(model.id, std::move(levels), heading, title);
        AddLooks(row.looks, model.actors);
        row.looks.insert(row.looks.end(), model.skins.begin(), model.skins.end());
    }
    void PutWhole(const Model& model, Levels levels, std::string_view heading, const std::string& title,
                  std::string_view note = {}) {
        PutWithLooks(model, std::move(levels), heading, title);
        out_.back().note = note;
        std::set<std::string_view> names;
        AddNames(names, model.actors);
        SetWords(out_.back(), names);
    }
    void Give(const Model& model, Area area) {
        PutWithLooks(model, {}, {}, ReadableName(model.name));
        out_.back().give = area;
    }

    /// The actors that look different, the shortest name for each look.
    void AddLooks(Looks& out, std::span<const u32> actors) const {
        std::vector<u32> sorted(actors.begin(), actors.end());
        std::sort(sorted.begin(), sorted.end(), [&](u32 a, u32 b) {
            const std::string_view x = NameOf(a), y = NameOf(b);
            return std::tuple(x.size(), x) < std::tuple(y.size(), y);
        });
        std::set<std::pair<i32, u32>> seen;
        for (const u32 i : sorted) {
            const Actor& actor = ActorAt(i);
            if (!seen.emplace(actor.fact.model, actor.fact.look).second)
                continue;
            const std::string_view title = TitleOf(i);
            out.push_back({actor.id, IsGoodTitle(title) ? std::string(title) : ReadableName(NameOf(i))});
        }
    }
    void AddNames(std::set<std::string_view>& out, std::span<const u32> actors) const {
        for (const u32 i : actors)
            if (const std::string_view title = TitleOf(i); IsGoodTitle(title))
                out.insert(title);
    }
    static void SetWords(Row& row, const std::set<std::string_view>& names) {
        for (const std::string_view name : names)
            if (name != row.title)
                row.words.emplace_back(name);
    }

    // --- Models.

    void FindModels() {
        for (const sno::TocEntry& entry : r_.All(SnoGroup::Appearance))
            if (r_.OwnerOf(entry.snoId) == Area::Creatures)
                models_.push_back({entry.snoId, entry.name, Lower(entry.name), r_.Drawers(entry.snoId), {}, false});
    }

    /// Every skin goes to the model it is laid over.
    void FindSkins() {
        static const NamePattern layer(R"(_(muscle|skeleton)$)");
        constexpr u32 kNone = 0xFFFFFFFFu;
        std::unordered_map<std::string_view, u32> at;
        for (u32 i = 0; i < models_.size(); ++i)
            if (!IsBlank(models_[i].name))
                at[models_[i].low] = i;
        std::vector<u32> base(models_.size(), kNone);
        for (u32 i = 0; i < models_.size(); ++i) {
            const std::string bare = WithoutSkin(models_[i].low), body = layer.Replace(bare, "");
            for (const std::string& name : {bare, body, body + "_male"})
                if (const auto it = at.find(name); it != at.end() && it->second != i && name != models_[i].low) {
                    base[i] = it->second;
                    break;
                }
        }
        for (u32 i = 0; i < models_.size(); ++i)
            for (int step = 0; step < 8 && base[i] != kNone && base[base[i]] != kNone && base[base[i]] != i; ++step)
                base[i] = base[base[i]];
        for (u32 i = 0; i < models_.size(); ++i)
            if (base[i] != kNone) {
                models_[i].skin = true;
                models_[base[i]].skins.push_back({models_[i].id, ReadableName(models_[i].name)});
            }
    }

    static bool IsBlank(std::string_view name) {
        return name.find_first_not_of(' ') == std::string_view::npos;
    }
    static std::optional<NamePattern::Match> PersonPart(const Model& model) {
        static const NamePattern part(R"((s\d\d_)?npc([mfch])_|npc_(bar|dru|nec|rog|sor|spi|pal|war)([mf])_)");
        return part.FindAtStart(model.low);
    }

    /// What is no creature by itself: tests, and the parts of people.
    bool SetAside(const Model& model) {
        static const NamePattern piece(R"((_\d+)?_(hed|hlm|trs|leg|head|torso|legs|hair|beard)(_\w+)?$)");
        if (IsBlank(model.name)) {
            Put(model.id, {"Placeholders"}, "Names the game keeps locked", "(locked)");
            return true;
        }
        if ((model.actors.empty() && IsTestThing(model.low)) || IsMarker(model.low)) {
            PutWithLooks(model, {"Placeholders"}, "Tests and markers", ReadableName(model.name));
            return true;
        }
        if (model.low.ends_with("_remesh")) {
            Put(model.id, {}, {}, std::string(model.name)).give = Area::World;
            return true;
        }
        if (PersonPart(model) && piece.In(model.low)) {
            parts_[piece.Replace(model.low, "")].push_back(&model);
            return true;
        }
        const bool dressed = std::any_of(model.actors.begin(), model.actors.end(),
                                         [&](u32 i) { return ActorAt(i).Is(ActorFact::kDressed); });
        if (dressed && Has(model.low, "npc")) {
            folk_.insert(folk_.end(), model.actors.begin(), model.actors.end());
            const std::string title = ReadableName(model.name);
            Put(model.id, {"Characters", "Body parts"}, "Bare bodies", title.empty() ? std::string(model.name) : title)
                .looks = model.skins;
            return true;
        }
        return false;
    }

    /// The classes, and what a player rides or takes along.
    bool ThePlayers(const Model& model) {
        static const NamePattern body(R"((bar|dru|nec|rog|sor|spi|pal|war)([mf])_base00$)");
        static const NamePattern size(R"((large|small|og)$)");
        if (body.Starts(model.low)) {
            PutWithLooks(model, {"Classes"}, {},
                         std::string(ClassOfCode(model.low.substr(0, 3))) +
                             (model.low[3] == 'f' ? ", female" : ", male"));
            return true;
        }
        const bool mount = model.low.starts_with("mnt_");
        if (!mount && !model.low.starts_with("cmp_"))
            return false;
        const std::string title(PlainTitle(model.actors, model.name));
        if (mount) {
            const std::string_view heading = Has(model.low, "horse")     ? "Horses"
                                             : Has(model.low, "cat")     ? "Cats"
                                             : Has(model.low, "chimera") ? "Chimeras"
                                             : Has(model.low, "goat")    ? "Goats"
                                                                         : "Other mounts";
            PutWhole(model, {"Mounts"}, heading, title.empty() ? ReadableName(model.name) : title);
            return true;
        }
        const std::string kind = SmallWords(model.name).back();
        const std::string_view heading = IsAnyOf(kind, {"doglarge", "dogsmall"}) ? "Dogs"
                                         : kind == "bearlarge"                   ? "Bears"
                                                                                 : "";
        PutWhole(model, {"Pets"}, heading, title.empty() ? ReadableName(kind) : title,
                 ReadableName(size.Replace(kind, "")));
        return true;
    }

    /// The name of the plain thing: that of the actor with the fewest words beyond
    /// the model's own. Not an event's, for the model of an event is named by it.
    std::string_view PlainTitle(std::span<const u32> actors, std::string_view model) const {
        const std::vector<std::string> own = SmallWords(model);
        const bool boss = IsBossName(Lower(model));
        using Key = std::tuple<usize, int, usize, usize, std::string_view>;
        std::optional<std::pair<Key, std::string_view>> best;
        for (const u32 i : actors) {
            const std::string_view title = TitleOf(i), name = NameOf(i);
            if (!IsGoodTitle(title))
                continue;
            usize extra = 0, special = 0;
            int element = -1;
            for (const std::string& word : SmallWords(name)) {
                if (const int order = ElementOf(word); order >= 0 && (element < 0 || order < element))
                    element = order;
                if (std::find(own.begin(), own.end(), word) != own.end())
                    continue;
                ++extra;
                special += IsSpecialWord(word);
            }
            const u8 rarity = ActorAt(i).fact.rarity;
            if ((rarity == 2 || rarity == 4) && !boss)
                special += 2;
            const Key key(special, element < 0 ? 1 : element, extra, name.size(), name);
            if (!best || key < best->first)
                best.emplace(key, title);
        }
        return best ? best->second : std::string_view();
    }

    // --- What lives.

    void Sort(const Model& model) {
        static const NamePattern storyName(R"((s\d\d_)?(igc|npc|npc[mfch])_)");
        static const NamePattern worldThing(
            R"((^|_)(prop|trap)(_|$)|hellportal|_dummy$|mushroomcap|orehazard|autopsy|minimapui|_flower$|targetdummy)");
        static const NamePattern effect(
            R"(demon_wall|demonic_(smash|gaze|breath)|.*hell_tornado|demon_council_member_arm|orb_|symbol)");
        static const NamePattern surelyEffect("spawner|projectile|sacks|boneshards|orb");
        const std::string& low = model.low;
        std::vector<u32> living;
        for (const u32 i : model.actors)
            if (const ActorKind kind = ActorAt(i).fact.type; kind == ActorKind::Monster || kind == ActorKind::Critter ||
                                                             kind == ActorKind::Mount || kind == ActorKind::Player)
                living.push_back(i);
        const std::string named(PlainTitle(living.empty() ? model.actors : std::span<const u32>(living), model.name));
        const std::string title = named.empty() ? ReadableName(model.name) : named;
        const Family family = FamilyOfWords(SmallWords(model.name));

        if (worldThing.In(low))
            return Give(model, Area::World);
        if (effect.Starts(low) || (IsEffectName(low) && !(family && !living.empty() && !surelyEffect.In(low))))
            return Give(model, Area::Effects);
        if (IsPropName(low) && !Has("_" + low, "_ambient_") && !Has("_" + low, "_wildlife_"))
            return Give(model, Area::World);
        if (StartsWithAny(low, {"ambient", "wildlife", "cow", "npc_camel", "npc_horse", "npc_crow", "beast"}) &&
            !IsAnyOf(family.heading, {"Wood wraiths", "Merfolk"}) && low != "beast")
            return Animal(model, family, named);
        if (Ally(model, named))
            return;
        const auto part = PersonPart(model);
        const bool story = storyName.Starts(low);
        if (story && model.actors.empty() && part)
            return Leftover(model, *part);
        if (Has(low, "affix") || Has(low, "soulstone") || (low.ends_with("head") && Has(low, "decapitated")))
            return Give(model, Area::World);
        if (story && !(family && Has(low, "knight")))
            return AddPerson(model, named);
        if (IsBoss(low, family, living)) {
            std::string families;
            for (const u32 i : living)
                families += Lower(r_.Name(ActorAt(i).fact.family)) + ' ';
            return PutWhole(model, {"Bosses"}, BossHeading(low, families), title);
        }
        if (family)
            return PutWhole(model, {"Monsters", std::string(family.folder)}, family.heading, title);
        if (model.actors.empty() && Has(low, "zhhm")) {
            Put(model.id, {}, {}, ReadableName(model.name)).give = Area::World;
            return;
        }
        const auto people =
            std::count_if(living.begin(), living.end(), [&](u32 i) { return ActorAt(i).Is(ActorFact::kNpc); });
        if (static_cast<usize>(people) * 2 > living.size())
            return AddPerson(model, named);
        if (living.empty())
            return Give(model, Area::World);
        PutWhole(model, {"Monsters", "Other monsters"}, {}, title);
    }

    void Animal(const Model& model, const Family& family, const std::string& named) {
        static const NamePattern where("^(ambient|wildlife)_", NamePattern::Letters::AnyCase);
        if (family.folder == "Insects and spiders")
            return PutWhole(model, {"Monsters", std::string(family.folder)}, family.heading,
                            named.empty() ? ReadableName(model.name) : named);
        PutWhole(model, {"Monsters", "Animals"},
                 StartsWithAny(model.low, {"ambient", "cow", "npc_"}) ? "Farm and house animals" : "Wild animals",
                 named.empty() ? ReadableName(where.Replace(model.name, "")) : named);
    }

    /// Who a hero calls or hires.
    bool Ally(const Model& model, const std::string& named) {
        static constexpr std::pair<std::string_view, std::string_view> kSummoners[] = {
            {"warlock", "Warlock"},   {"war", "Warlock"},         {"campfire", "Warlock"},
            {"tortured", "Warlock"},  {"necro", "Necromancer"},   {"legendary", "Necromancer"},
            {"druid", "Druid"},       {"sorc", "Sorcerer"},       {"rogue", "Rogue"},
            {"rogf", "Rogue"},        {"barbarian", "Barbarian"}, {"pal", "Paladin"},
            {"spi", "Spiritborn"},    {"ruler", "Spiritborn"},    {"merc", "Mercenaries"},
            {"mercs", "Mercenaries"}, {"wood", "Mercenaries"},    {"cursedchild", "Mercenaries"},
            {"emote", "Emotes"},
        };
        static const NamePattern called(
            R"((warlock|war|necro|druid|sorc|rogue|barbarian|mercs?|cursedchild|ruler|emote|)"
            R"(campfire|rogf_shadow|legendary|pal|spi)(_|$))");
        static const NamePattern caller(R"(^(warlock|war|necro|druid|sorc|rogue|rogF|legendary_necro_\d+)_)");
        if (!called.Starts(model.low) &&
            !IsAnyOf(model.low, {"tortured_decoy", "rogf_shadowclone", "wood_wraith_merc_variant"}))
            return false;
        const std::string first = SmallWords(model.name).front();
        const auto* const summoner = std::find_if(std::begin(kSummoners), std::end(kSummoners),
                                                  [&](const auto& each) { return each.first == first; });
        const std::string_view heading = summoner == std::end(kSummoners) ? std::string_view() : summoner->second;
        std::string title = !named.empty() && IsAnyOf(heading, {"Mercenaries", "Barbarian", "Emotes"})
                                ? named
                                : ReadableName(caller.Replace(model.name, ""));
        if (title.empty())
            title = ReadableName(model.name);
        PutWhole(model, {"Allies and summons"}, heading, title);
        return true;
    }

    /// A person's model that no actor draws: somebody's by the name, else a part.
    void Leftover(const Model& model, const NamePattern::Match& part) {
        static const NamePattern start(R"(^(s\d\d_)?(igc_\w{3}_)?npc[mfch]_)", NamePattern::Letters::AnyCase);
        static const NamePattern noise(
            R"((s\d\d|\d+|omni|major|minor|toxified|bloody|ghost|bts|glv|har|hed|hlm|ds|decapitated)$)",
            NamePattern::Letters::AnyCase);
        static const NamePattern number(R"(_\d+$)");
        if (!part.Has(1) && !RegionInName(model.name).empty()) {
            parts_[number.Replace(model.low, "")].push_back(&model);
            return;
        }
        const std::string rest = start.Replace(model.name, "");
        std::vector<std::string_view> words = SplitAt(rest, "_");
        std::erase_if(words, [&](std::string_view word) { return noise.Starts(word); });
        people_[WhoIs({}, ReadableName(Join(words, "_")))].push_back({&model, {}});
    }

    bool IsBoss(std::string_view low, const Family& family, std::span<const u32> living) const {
        if (IsHalfBoss(low))
            return false;
        if (IsBossName(low))
            return true;
        if (family)
            return false;
        bool any = false;
        for (const u32 i : living) {
            const ActorFact& fact = ActorAt(i).fact;
            if (fact.type != ActorKind::Monster || !IsGoodTitle(TitleOf(i)))
                continue;
            if (fact.rarity != 4 && !IsBossFamily(r_.Name(fact.family)))
                return false;
            any = true;
        }
        return any;
    }

    // --- People.

    static std::string WhoIs(const std::string& title, std::string_view name) {
        std::string person = PersonIn(name);
        return !person.empty() ? person : !title.empty() ? title : ReadableName(name);
    }
    void AddPerson(const Model& model, const std::string& title) {
        people_[WhoIs(title, model.name)].push_back({&model, {model.actors.begin(), model.actors.end()}});
    }

    /// The name of a sub zone, empty when it has none to show.
    const std::string& PlaceName(std::string_view zone) {
        const auto [it, fresh] = places_.try_emplace(std::string(zone));
        if (fresh) {
            std::string_view title = r_.Title("Territory_", zone);
            if (title.empty() && zone.starts_with("Scos_"))
                title = r_.Title("Territory_Scosglen_", zone.substr(5));
            if (title.empty())
                title = r_.Title("LevelArea_", zone);
            if (IsGoodTitle(title))
                it->second = title;
        }
        return it->second;
    }

    /// The people that wear the bare bodies.
    void PutFolk() {
        Groups<Folk> groups;
        for (const u32 i : folk_)
            AddFolk(groups, i);
        for (const sno::TocEntry& entry : r_.All(SnoGroup::SubZone))
            towns_[Lower(std::string_view(entry.name).substr(entry.name.rfind('_') + 1))] = entry.name;

        struct Townsman {
            Looks looks;
            std::string town;
            const Folk* who = nullptr;
        };
        Groups<std::vector<Townsman>> regions;
        for (const auto& [key, folk] : groups.All()) {
            if (folk.story) {
                people_[folk.title].push_back({nullptr, folk.actors});
                continue;
            }
            Townsman man{{}, TownOf(folk), &folk};
            AddLooks(man.looks, folk.actors);
            regions[folk.region].push_back(std::move(man));
        }
        for (const auto& [region, men] : regions.All()) {
            std::unordered_map<std::string, u32> counts;
            for (const Townsman& man : men)
                ++counts[man.town];
            const std::string_view rest = IsAnyOf(region, {kAnywhere, kSeasons}) ? "" : "Elsewhere";
            for (const Townsman& man : men) {
                const std::string_view trade = TradeOf(r_.Name(man.looks[0].id));
                Put(man.looks[0].id, {"Characters", "Townspeople", region},
                    counts[man.town] >= 4 ? std::string_view(man.town) : rest, man.who->title,
                    Lower(trade) == Lower(man.who->title) ? std::string_view() : trade)
                    .looks = man.looks;
            }
        }
    }

    void AddFolk(Groups<Folk>& groups, u32 index) {
        static const NamePattern ofSeason(R"(S\d\d_|LTE_|Holiday)");
        const Actor& actor = ActorAt(index);
        const std::string_view name = NameOf(index), set = r_.Name(actor.fact.npcSet);
        std::string title(TitleOf(index));
        if (IsTestThing(Lower(name))) {
            Put(actor.id, {"Placeholders"}, "Tests and markers", title.empty() ? ReadableName(name) : title);
            return;
        }
        // A monk or an oracle is what somebody is, and Akarat is sworn by.
        const std::string_view from = !PersonIn(set).empty() ? set : IsPersonName(title) ? std::string_view(title) : "";
        const std::string person = PersonIn(from);
        if (!person.empty() && (!IsAnyOf(person, {"Monk", "Oracle", "Akarat"}) || Lower(title) == "akarat")) {
            Folk& folk = groups["person " + person];
            folk.story = true;
            folk.title = person;
            folk.actors.push_back(index);
            return;
        }
        const bool season = ofSeason.Starts(name);
        std::string_view region = RegionInName(name);
        u32 most = 0;
        if (region.empty())
            for (const Place& place : r_.PlacesOf(actor.id))
                if (place.kind == PlaceKind::Zone && place.count > most) {
                    region = place.name;
                    most = place.count;
                }
        if (region.empty() && !season)
            region = RegionInName(set);
        if (region.empty())
            region = season ? kSeasons : kAnywhere;
        if (!IsGoodTitle(title))
            title = SmallWords(name).front() == "corpse" ? "Slain villager" : "Villager";
        Folk& folk = groups["folk " + title + '\n' + std::string(region)];
        folk.title = title;
        folk.region = region;
        folk.actors.push_back(index);
    }

    /// The town an actor's name says: `TWN_Kehj_GeaKul_Guard`. Empty for none.
    std::string TownInName(std::string_view actor) {
        static const NamePattern inTown(R"(^(?:S\d\d_)?TWN_([A-Za-z]+)_([A-Za-z]+))");
        static constexpr std::pair<std::string_view, std::string_view> kTowns[] = {
            {"KDocks", "Kurast Docks"},      {"Observ", "Observatory"},       {"Xand", "Xanderos"},
            {"PvPTown", "Fields of Hatred"}, {"PVPTown", "Fields of Hatred"}, {"Onyx", "The Onyx Watchtower"},
        };
        const auto match = inTown.Find(actor);
        if (!match)
            return {};
        const std::string_view code = (*match)[2];
        const std::string low = Lower(code);
        if (const auto it = towns_.find(low); it != towns_.end()) {
            const std::string& name = PlaceName(it->second);
            return name.empty() ? SpacedName(code) : name;
        }
        if (IsAnyOf(low,
                    {"ambient", "npc", "ce", "naha", "iron", "ironwe", "umbaru", "tega", "oracle", "beartribe", "vlg"}))
            return {};
        for (const auto& [known, name] : kTowns)
            if (code == known)
                return std::string(name);
        return SpacedName(code);
    }

    /// The town most of them stand in, by the names of the actors or by the map.
    std::string TownOf(const Folk& folk) {
        Tally<std::string> towns;
        for (const u32 i : folk.actors) {
            // A short one is a code nobody can read, and the place says it.
            if (const std::string town = TownInName(NameOf(i)); town.size() > 4) {
                towns.Add(town, 5);
                continue;
            }
            for (const Place& place : r_.PlacesOf(ActorAt(i).id))
                if (place.kind == PlaceKind::SubZone && RegionInName(place.name) == folk.region)
                    if (const std::string& name = PlaceName(place.name); !name.empty())
                        towns.Add(name);
        }
        return !towns.Empty() && towns.MostCount() * 2 >= towns.Total() ? towns.Most() : std::string();
    }

    void PutPeople() {
        for (const auto& [name, forms] : people_.All()) {
            Looks looks;
            std::set<std::string_view> names;
            for (const Person& form : forms) {
                if (form.model)
                    looks.push_back({form.model->id, ReadableName(form.model->name)});
                AddLooks(looks, form.actors);
                if (form.model)
                    looks.insert(looks.end(), form.model->skins.begin(), form.model->skins.end());
                AddNames(names, form.actors);
            }
            // An actor wears clothes, a model alone may be bare.
            const auto first = std::find_if(looks.begin(), looks.end(), [&](const Row::Look& look) {
                return r_.GroupOf(look.id) == SnoGroup::Actor;
            });
            if (first != looks.end())
                std::rotate(looks.begin(), first, first + 1);
            Row& row = Put(looks[0].id, {"Characters", "Story characters"}, {}, name);
            row.looks = std::move(looks);
            SetWords(row, names);
        }
    }

    /// Heads, bodies and hats, by whose they are.
    void PutParts() {
        static const NamePattern noise(
            R"((s\d\d|npc.?|npc|omni|base\d*|\d+|frac|scos|drys|kehj|hawe|umba|tega|aska|amaz|bar[mf]|dru[mf]|nec[mf]|)"
            R"(rog[mf]|sor[mf]|spi[mf]|pal[mf])$)");
        static const NamePattern build(R"(npc([mfch])_)");
        for (const auto& [name, models] : parts_.All()) {
            std::vector<std::string> words = SmallWords(name);
            std::string_view hero;
            for (const std::string& word : words)
                if (hero.empty() && word.size() >= 4 && (word[3] == 'm' || word[3] == 'f'))
                    hero = ClassOfCode(std::string_view(word).substr(0, 3));
            std::erase_if(words, [&](const std::string& word) { return noise.Starts(word); });
            const std::string role = Join(words);
            std::string title = hero.empty() ? Capital(role.empty() ? "villager" : role) : std::string(hero) + ' ';
            if (!hero.empty() && role != "villager")
                title += role;
            if (const auto match = build.Find(name)) {
                const char letter = (*match)[1][0];
                title += letter == 'm' ? ", male" : letter == 'f' ? ", female" : letter == 'c' ? ", child" : ", heavy";
            }
            std::string_view heading = RegionInName(name);
            if (heading.empty())
                heading = "Named people";
            Row& row = Put(models[0]->id, {"Characters", "Body parts"},
                           hero.empty() ? heading : std::string_view("Heroes of the classes"), title);
            for (const Model* model : models)
                row.looks.push_back({model->id, ReadableName(model->name)});
        }
    }

    static constexpr std::string_view kSeasons = "Seasons and events", kAnywhere = "Anywhere";

    const Records& r_;
    std::vector<Row>& out_;
    std::vector<Model> models_;
    std::vector<u32> folk_; ///< Actors that wear a bare body.
    Groups<std::vector<Person>> people_;
    Groups<std::vector<const Model*>> parts_;
    std::unordered_map<std::string, std::string> places_;
    std::unordered_map<std::string, std::string_view> towns_; ///< Sub zones by the last word of their name.
};

} // namespace

void SortCreatures(const Records& records, std::vector<Row>& out) {
    Creatures(records, out).Run();
}

} // namespace whiteout::flakes::io::d4::smart

#endif // WDX_ENABLE_D4
