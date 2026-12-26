// The effects of spells, and what no other part takes: skies, the interface, camera
// paths, tests and files without a name. The file name says whose an effect is, what
// it is made of and what it does; the spells that show it say how it is called.

#include "io/name_filter.h" // LowerAscii
#include "io/progress.h"
#include "io/smart/wow/effects_name.h"
#include "io/smart/wow/effects_places.h"
#include "io/smart/wow/effects_scenes.h"
#include "io/smart/wow/effects_spells.h"
#include "io/smart/wow/effects_words.h"
#include "io/smart/wow/wow_part.h"

#include <algorithm>
#include <array>
#include <iterator>
#include <map>
#include <optional>
#include <tuple>
#include <utility>

namespace whiteout::flakes::io::wow::smart {

namespace db = ::whiteout::database;

namespace {

/// Names of more spells than this say nothing of an effect: one teleport's has 2,000.
constexpr usize kNamesOfEffect = 20;

/// Whose an effect is.
struct Owner {
    enum class Kind : u32 { None, Hits, Enchants, Covenant, Class, Place, Item };
    Kind kind = Kind::None;
    std::string_view covenant;
    u32 forClass = 0; ///< In ChrClasses.
    EffectPlace place;
    u32 item = 0;
    bool toy = false;
};

struct Effect {
    const Model* model = nullptr;
    EffectName name;
    u32 expansion = 0;
    Owner owner;
    std::vector<std::string_view> core; ///< Without its owner's words.
    std::string title;
    u32 spelling = 0;    ///< Of the spell that gave the title.
    bool dull = false;   ///< Its words say nothing, so it shares no row.
    Element element = Element::None;
};

bool HasPrefix(std::string_view path, std::span<const std::string_view> folders) {
    return std::any_of(folders.begin(), folders.end(),
                       [&](std::string_view folder) { return path.starts_with(folder); });
}

/// Whether another part has it.
bool IsOfOthers(const Model& model) {
    static constexpr std::string_view kFolders[] = {
        "item/",        "creature/",   "character/",       "world/",    "dungeons/",
        "models/world/", "models/item/", "models/creature/", "housing/", "interiors/",
    };
    return HasPrefix(model.path, kFolders) && !IsEffectOfWorld(model);
}
bool IsSpellEffect(const Model& model) {
    static constexpr std::string_view kFolders[] = {"spells/", "spell/", "world/"};
    return HasPrefix(model.path, kFolders);
}

/// Says nothing of its own: a title takes the main spell's name instead.
bool IsDullWord(std::string_view word) {
    static constexpr std::string_view kDull[] = {
        "spell",       "state",         "base",     "visual",  "test",    "custom",
        "effect",      "areavisual",    "areavisuals", "cosmetic", "spellvisualplaceholder", "fxtestspell",
        "donotuse",    "cinematic",
    };
    return word.size() <= 2 || (word.starts_with("generic") && word.size() <= 11) ||
           std::find(std::begin(kDull), std::end(kDull), word) != std::end(kDull);
}

/// How well a spell's name fits the words of a file; 0 for not at all.
double Fit(std::string_view name, std::string_view core) {
    if (name == core)
        return 3.0 + static_cast<double>(name.size()) / 100.0;
    if (name.size() >= 5 && core.find(name) != std::string_view::npos)
        return 1.5 + 1.4 * static_cast<double>(name.size()) / static_cast<double>(core.size());
    if (core.size() >= 5 && core.size() * 2 >= name.size() && name.find(core) != std::string_view::npos)
        return 1.0 + static_cast<double>(core.size()) / static_cast<double>(name.size());
    if (core.size() >= 8 && name.size() >= 8) { // They begin alike, and differ by an ending.
        const auto same = std::mismatch(name.begin(), name.end(), core.begin(), core.end()).first - name.begin();
        const double part = static_cast<double>(same) / static_cast<double>(std::max(name.size(), core.size()));
        return part >= 0.75 ? 1.2 + part / 2.0 : 0.0;
    }
    return 0.0;
}

std::string Joined(std::span<const std::string_view> words, std::string_view between) {
    std::string out;
    for (const std::string_view word : words) {
        if (!out.empty())
            out += between;
        out += word;
    }
    return out;
}

class EffectSorter {
public:
    explicit EffectSorter(Part& part) : part_(part) {}

    void Run() {
        std::vector<const Model*> rest;
        std::unordered_map<u32, u32> effects;
        for (const Model& model : part_.models.All()) {
            if (part_.rows.Has(model.file) || IsOfOthers(model))
                continue;
            if (IsSpellEffect(model)) {
                Effect& effect = effects_.emplace_back();
                effect.model = &model;
                effect.name = ReadEffectName(model.Stem());
                effect.expansion = effect.name.expansion != 0 ? effect.name.expansion : ExpansionOfFile(model.id);
            } else {
                rest.push_back(&model);
            }
        }
        // Files without a name may be a spell's too.
        for (const Effect& effect : effects_)
            effects.emplace(effect.model->id, static_cast<u32>(effects.size()));
        for (const Model* model : rest)
            effects.emplace(model->id, static_cast<u32>(effects.size()));

        const SpellBook spells(part_.tables, effects, part_.progress);
        if (part_.progress.Cancelled())
            return;
        spells_ = &spells;
        LearnWords();
        ReadToys();
        FindOwners();
        if (part_.progress.Cancelled())
            return;
        for (u32 i = 0; i < effects_.size(); ++i) {
            const std::span<const NameCount> names = spells_->NamesOf(i);
            GiveTitle(i, names);
            FindLateOwner(i, names);
            FindElement(i);
            FindRole(i);
        }
        ReadItemNames();
        if (part_.progress.Cancelled())
            return;
        MakeRows();
        SortScenes(part_, rest, vocabulary_, [&](const Model& model) {
            const std::span<const NameCount> names = spells_->NamesOf(effects.at(model.id));
            const u32 most = MostUsed(names, 0, true);
            return SpellHint{most == 0 ? std::string() : CleanSpellName(spells_->At(most).text),
                             spells_->IsListed(effects.at(model.id))};
        });
    }

private:
    void LearnWords() {
        for (const Spelling& spelling : spells_->Spellings())
            vocabulary_.Learn(spelling.text);
        for (const Journal::Instance& instance : part_.journal.instances)
            vocabulary_.Learn(instance.name);
        for (const Journal::Encounter& encounter : part_.journal.encounters)
            vocabulary_.Learn(encounter.name);
        const auto learn = [&](const char* table, u32 file, u32 field) {
            if (const auto read = part_.tables.Open(table, file, field))
                EachRow(*read, [&](const db::Row& row) { vocabulary_.Learn(S(row, field)); });
        };
        learn("creature", 841631, 0);
        learn("areatable", 1353545, 1);
        vocabulary_.Close();
    }

    void ReadToys() {
        if (const auto table = part_.tables.Open("toy", 988200, 2))
            EachRow(*table, [&](const db::Row& row) { toys_.At(U(row, 2)) = 1; });
    }

    // ---- Whose it is ---------------------------------------------------------

    void FindOwners() {
        EffectPlaces places(part_.journal, *spells_, vocabulary_);
        for (u32 i = 0; i < effects_.size(); ++i)
            if (effects_[i].name.forClass == 0)
                places.Hear(effects_[i].name, effects_[i].expansion, spells_->UsersOf(i));
        places.Close();
        for (Effect& effect : effects_) {
            effect.owner = OwnerOf(effect, places);
            effect.core = CoreOf(effect);
        }
        places_.emplace(std::move(places));
    }

    static Owner OwnerOf(const Effect& effect, const EffectPlaces& places) {
        static constexpr std::string_view kEnchants[] = {"enchant", "weaponenchant", "cosmeticweaponenchant",
                                                         "valanry", "valanyr"};
        const EffectName& name = effect.name;
        Owner out;
        const auto kind = [&](Owner::Kind is) {
            out.kind = is;
            return out;
        };
        if (name.ofHits || effect.model->path.find("/hitimpacts/") != std::string_view::npos)
            return kind(Owner::Kind::Hits);
        const usize front = std::min<usize>(name.core.size(), 2);
        if (effect.model->path.find("/enchantments/") != std::string_view::npos ||
            std::find_first_of(name.core.begin(), name.core.begin() + front, std::begin(kEnchants),
                               std::end(kEnchants)) != name.core.begin() + front)
            return kind(Owner::Kind::Enchants);
        if (!name.core.empty())
            out.covenant = CovenantOfWord(name.core[0]);
        if (!out.covenant.empty())
            return kind(Owner::Kind::Covenant);
        out.forClass = name.forClass;
        if (out.forClass != 0)
            return kind(Owner::Kind::Class);
        out.place = places.Of(name, effect.expansion);
        return kind(out.place ? Owner::Kind::Place : Owner::Kind::None);
    }

    /// What it is called, without the words that said whose it is.
    std::vector<std::string_view> CoreOf(const Effect& effect) const {
        static constexpr std::string_view kFront[] = {"generic", "spell", "target", "creature", "raid", "dungeon"};
        static constexpr std::string_view kBack[] = {"fx", "heal", "spell"};
        const auto isIn = [](std::span<const std::string_view> words, std::string_view word) {
            return std::find(words.begin(), words.end(), word) != words.end();
        };
        std::vector<std::string_view> out = effect.name.core;
        const Owner& owner = effect.owner;
        if (owner.kind == Owner::Kind::Covenant && out.size() > 1)
            out.erase(out.begin());
        if (effect.name.forClass != 0 && !out.empty() && ClassOfWord(out[0]) != 0) {
            out.erase(out.begin());
        } else if (owner.kind == Owner::Kind::Place && out.size() > 1) {
            out.erase(out.begin());
            if (const Journal::Encounter* boss = part_.journal.FindEncounter(owner.place.encounter)) {
                const std::string name = Squeezed(boss->name);
                while (out.size() > 1 && out[0].size() > 4 && name.find(out[0]) != std::string::npos)
                    out.erase(out.begin());
            }
        }
        if (out.size() > 1 && isIn(kFront, out[0]))
            out.erase(out.begin());
        if (out.size() > 1 && out.back() == "generic")
            out.pop_back();
        if (out.size() > 1 && isIn(kBack, out.back()))
            out.pop_back();
        return out;
    }

    /// Told by the spell that gave the title: a class's skill, a boss's, an item's.
    void FindLateOwner(u32 index, std::span<const NameCount> names) {
        Effect& effect = effects_[index];
        if (effect.owner.kind != Owner::Kind::None)
            return;
        if (effect.spelling != 0 && !effect.dull) {
            const SpellKey& key = spells_->KeyOf(effect.spelling);
            const bool one = key.classes != 0 && (key.classes & (key.classes - 1)) == 0;
            if (one && key.spellings <= 3 && Squeezed(effect.title) == Joined(effect.core, {}) &&
                (key.text.size() >= 7 || effect.expansion < 7)) {
                effect.owner.kind = Owner::Kind::Class;
                while (key.classes >> effect.owner.forClass != 0)
                    ++effect.owner.forClass;
                return;
            }
            effect.owner.place = places_->OfSpell(effect.spelling, effect.expansion, spells_->UsersOf(index));
            if (effect.owner.place) {
                effect.owner.kind = Owner::Kind::Place;
                return;
            }
        }
        // An item's, when half of its spells are items', or the one it is called after.
        constexpr u32 kSpellsOfItem = 12;
        u32 spells = 0, ofItems = 0, best = 0;
        bool named = false;
        for (const NameCount& name : names)
            if (spells_->At(name.spelling).text.find("[DNT") == std::string_view::npos)
                spells += name.spells;
        if (spells == 0 || spells > kSpellsOfItem)
            return;
        for (const SpellUse& use : spells_->UsersOf(index)) {
            const u32 spelling = spells_->SpellingOf(use.spell);
            if (spells_->ItemsOf(use.spell).empty() || spelling == 0 ||
                spells_->At(spelling).text.find("[DNT") != std::string_view::npos)
                continue;
            ++ofItems;
            const bool here = spelling == effect.spelling;
            if (best == 0 || (here && !named))
                best = use.spell;
            named |= here;
        }
        if (best == 0 || (!named && ofItems * 2 < spells))
            return;
        effect.owner.kind = Owner::Kind::Item;
        const std::span<const u32> items = spells_->ItemsOf(best);
        effect.owner.item = items[0];
        for (const u32 item : items)
            if (toys_.Of(item) != 0) {
                effect.owner.toy = true;
                effect.owner.item = item;
            }
        itemNames_.emplace(effect.owner.item, std::string());
    }

    // ---- How it is called ----------------------------------------------------

    /// The name of the most of its spells, or 0; one of the class before any other.
    /// @p evenRough: a test's, before none.
    u32 MostUsed(std::span<const NameCount> names, u32 classBit, bool evenRough) const {
        std::tuple<bool, bool, u32> best;
        u32 out = 0;
        for (const NameCount& name : names) {
            const bool plain = !spells_->At(name.spelling).isRough;
            if (!plain && !evenRough)
                continue;
            const std::tuple rank(plain, (spells_->KeyOf(name.spelling).classes & classBit) != 0, name.spells);
            if (out == 0 || rank >= best) {
                best = rank;
                out = name.spelling;
            }
        }
        return out;
    }

    std::string OwnerTitle(const Owner& owner) const {
        const auto general = [](std::string_view name) { return std::string(name) + " (general)"; };
        if (owner.kind == Owner::Kind::Class)
            return general(ClassName(owner.forClass));
        if (owner.kind == Owner::Kind::Covenant)
            return general(OwnText(owner.covenant));
        return owner.kind == Owner::Kind::Place ? general(PlaceName(owner.place)) : std::string();
    }

    /// `explosivetimer` of `[DNT] Explosive Timer`.
    std::string_view CleanLetters(u32 spelling) {
        const auto [it, fresh] = cleanLetters_.try_emplace(spelling);
        if (fresh)
            it->second = Squeezed(CleanSpellName(spells_->At(spelling).text));
        return it->second;
    }

    void GiveTitle(u32 index, std::span<const NameCount> names) {
        Effect& effect = effects_[index];
        const std::string core = Joined(effect.core, {});
        const u32 classBit = effect.name.forClass == 0 ? 0 : 1u << (effect.name.forClass - 1);
        const bool ofCovenant = effect.owner.kind == Owner::Kind::Covenant;
        effect.dull = std::all_of(effect.core.begin(), effect.core.end(), IsDullWord) ||
                      (ofCovenant && !names.empty() && IsPlainPower(effect.core));
        if (effect.dull) {
            const u32 most = MostUsed(names, classBit, false);
            if (!(ofCovenant && most != 0))
                effect.title = OwnerTitle(effect.owner);
            if (effect.title.empty() && most != 0)
                Call(effect, most, false);
            else if (effect.title.empty())
                effect.title = CutTitle(effect.name);
            return;
        }

        // One of its own spells, whose name fits the words.
        double best = 0.0;
        NameCount own;
        for (const NameCount& name : names) {
            const SpellKey& key = spells_->KeyOf(name.spelling);
            const bool rough = spells_->At(name.spelling).isRough;
            const std::string_view letters = rough ? CleanLetters(name.spelling) : key.text;
            double fit = letters.size() < 3 ? 0.0 : Fit(letters, core);
            if (fit == 0.0)
                continue;
            if ((key.classes & classBit) != 0)
                fit += 0.3;
            if (rough)
                fit -= 0.2;
            if (fit > best || (fit == best && name.spells >= own.spells)) {
                best = fit;
                own = name;
            }
        }
        if (best >= 1.5)
            return Call(effect, own.spelling, true);
        // Any spell with just these words, or a class's with some of them.
        if (const SpellKey* key = core.size() >= 5 ? spells_->FindKey(core) : nullptr)
            return Call(effect, spells_->BestSpelling(*key), true);
        if (const SpellKey* key = classBit != 0 ? SkillIn(effect.core, classBit) : nullptr)
            return Call(effect, spells_->BestSpelling(*key), false);
        if (best >= 1.0)
            return Call(effect, own.spelling, true);
        std::vector<std::string> words;
        for (const std::string_view word : effect.core)
            for (std::string& piece : vocabulary_.Cut(word))
                words.push_back(std::move(piece));
        effect.title = Titled(words);
    }

    void Call(Effect& effect, u32 spelling, bool clean) const {
        effect.spelling = spelling;
        const std::string_view text = spells_->At(spelling).text;
        if (text.find('_') == std::string_view::npos) {
            effect.title = clean ? CleanSpellName(text) : std::string(text);
            return;
        }
        std::string small(text); // `10GFX_VoidCosmic_Shader`: a file's name.
        std::ranges::transform(small, small.begin(), [](char c) { return static_cast<char>(LowerAscii(c)); });
        effect.title = CutTitle(ReadEffectName(small));
    }
    std::string CutTitle(const EffectName& name) const {
        std::vector<std::string> words;
        for (const std::string_view part : PartsOf(name.plain, "_- "))
            for (std::string& piece : vocabulary_.Cut(part))
                words.push_back(std::move(piece));
        return Titled(words);
    }

    /// `kyrian_damage`, `kyrian_fire`: which of its powers it is, only a spell says.
    static bool IsPlainPower(std::span<const std::string_view> core) {
        static constexpr std::string_view kPlain[] = {"damage", "nova", "heal", "trap", "debuff", "shield"};
        if (core.size() != 1)
            return false;
        const std::string word(core[0]);
        return ElementOfWords({&word, 1}) != Element::None ||
               std::find(std::begin(kPlain), std::end(kPlain), core[0]) != std::end(kPlain);
    }

    /// The longest run of @p core that is a skill of the class.
    const SpellKey* SkillIn(std::span<const std::string_view> core, u32 classBit) const {
        const SpellKey* best = nullptr;
        for (usize from = 0; from < core.size(); ++from)
            for (usize count = 1; from + count <= core.size(); ++count) {
                const std::string run = Joined(core.subspan(from, count), {});
                if (run.size() < 5 || ClassOfWord(run) != 0 || (best && run.size() <= best->text.size()))
                    continue;
                if (const SpellKey* key = spells_->FindKey(run);
                    key && (key->classes & classBit) != 0)
                    best = key;
            }
        return best;
    }

    // ---- What it is made of and does -----------------------------------------

    std::vector<std::string> WordsOf(std::span<const std::string_view> core) const {
        std::vector<std::string> out;
        for (const std::string_view word : core) {
            out.emplace_back(word);
            if (std::vector<std::string> pieces = vocabulary_.Cut(word); pieces.size() > 1)
                std::move(pieces.begin(), pieces.end(), std::back_inserter(out));
        }
        return out;
    }

    void FindElement(u32 index) {
        Effect& effect = effects_[index];
        effect.element = ElementOfWords(WordsOf(effect.core));
        if (effect.element == Element::None && effect.spelling != 0)
            effect.element = ElementOfWords(LettersIn(effect.title));
        if (effect.element == Element::None)
            effect.element = ElementOfSpells(effect, spells_->UsersOf(index));
        if (effect.element == Element::None)
            effect.element = ElementOfWords(WordsOf(effect.name.core));
    }

    /// The school of the spell an effect is called after, else the one most of its spells have.
    Element ElementOfSpells(const Effect& effect, std::span<const SpellUse> users) const {
        std::array<u32, static_cast<usize>(Element::Count)> named{}, all{};
        u32 counted = 0;
        for (const SpellUse& use : users) {
            const Element element = ElementOfSchools(spells_->SchoolsOf(use.spell));
            ++all[static_cast<usize>(element)];
            counted += element != Element::None;
            if (effect.spelling != 0 && spells_->SpellingOf(use.spell) == effect.spelling)
                ++named[static_cast<usize>(element)];
        }
        if (const auto most = std::ranges::max_element(named); most != named.begin())
            return static_cast<Element>(most - named.begin());
        all[0] = 0;
        const auto most = std::ranges::max_element(all);
        return *most * 10 >= counted * 6 && counted * 4 >= users.size() ? static_cast<Element>(most - all.begin())
                                                                        : Element::None;
    }

    static std::vector<std::string> LettersIn(std::string_view text) {
        std::vector<std::string> out(1);
        for (const char each : text) {
            const char c = each >= 'A' && each <= 'Z' ? static_cast<char>(each - 'A' + 'a') : each;
            if (c >= 'a' && c <= 'z')
                out.back().push_back(c);
            else if (!out.back().empty())
                out.emplace_back();
        }
        return out;
    }

    void FindRole(u32 index) {
        Effect& effect = effects_[index];
        if (effect.name.role != EffectRole::None)
            return;
        // As often as another it is the one that is seen for longest.
        static constexpr EffectRole kByLength[] = {EffectRole::Aura,    EffectRole::Area,   EffectRole::Channel,
                                                   EffectRole::Missile, EffectRole::Impact, EffectRole::Cast};
        const std::span<const SpellUse> users = spells_->UsersOf(index);
        isize most = 0;
        for (const EffectRole role : kByLength) {
            const isize count = std::count_if(users.begin(), users.end(), [&](const SpellUse& use) {
                return (use.roles >> static_cast<u32>(role) & 1) != 0;
            });
            if (count > most) {
                most = count;
                effect.name.role = role;
            }
        }
    }

    // ---- Rows ----------------------------------------------------------------

    std::string_view OwnText(std::string_view english) const {
        return part_.names.View(part_.names.Own(english));
    }
    static std::string_view ClassEnglish(u32 forClass) {
        static constexpr std::string_view kClasses[] = {"",       "Warrior",      "Paladin", "Hunter", "Rogue",
                                                        "Priest", "Death Knight", "Shaman",  "Mage",   "Warlock",
                                                        "Monk",   "Druid",        "Demon Hunter", "Evoker"};
        return forClass < std::size(kClasses) ? kClasses[forClass] : std::string_view();
    }
    std::string_view ClassName(u32 forClass) const {
        return OwnText(ClassEnglish(forClass));
    }
    /// @brief A boss, else its raid, else a zone.
    std::string_view PlaceName(const EffectPlace& place) const {
        if (place.zone)
            return OwnText(place.zone->name);
        if (const Journal::Encounter* boss = part_.journal.FindEncounter(place.encounter))
            return boss->name;
        const Journal::Instance* instance = part_.journal.FindInstance(place.instance);
        return instance ? std::string_view(instance->name) : std::string_view();
    }
    static std::string_view EraName(u32 expansion) {
        return expansion <= 2 ? "Classic to Wrath" : ExpansionName(expansion);
    }

    std::string ItemNote(const Effect& effect) const {
        const std::string& name = itemNames_.at(effect.owner.item);
        const std::string kind = effect.owner.toy ? "toy" : "item";
        return name.empty() || Squeezed(name) == Squeezed(effect.title) ? kind : kind + ": " + name;
    }
    std::string OwnerNote(const Effect& effect) const {
        switch (effect.owner.kind) {
        case Owner::Kind::Class:
            return std::string(ClassName(effect.owner.forClass));
        case Owner::Kind::Covenant:
            return std::string(OwnText(effect.owner.covenant));
        case Owner::Kind::Place:
            return std::string(PlaceName(effect.owner.place));
        case Owner::Kind::Item:
            return ItemNote(effect);
        default:
            return std::string(OwnText(EraName(effect.expansion)));
        }
    }

    void ReadItemNames() {
        if (itemNames_.empty())
            return;
        if (const auto table = part_.tables.Open("itemsearchname", 1273408, 0))
            for (auto& [item, name] : itemNames_)
                if (const auto row = table->findById(item); row && !row->isEncrypted())
                    name = S(*row, 0);
    }

    struct Wanted {
        std::vector<NameId> levels;
        NameId heading = 0;
        std::string key;
        bool ofOwner = false;
        std::vector<u32> effects;
    };
    void Want(std::initializer_list<std::string_view> levels, std::string key, bool ofOwner, u32 effect,
              std::string_view heading = {}) {
        std::vector<NameId> ids;
        for (const std::string_view level : levels)
            ids.push_back(part_.names.Own(level));
        WantIn(std::move(ids), std::move(key), ofOwner, effect, part_.names.Own(heading));
    }
    void WantIn(std::vector<NameId> levels, std::string key, bool ofOwner, u32 effect, NameId heading = 0) {
        std::string whole(reinterpret_cast<const char*>(levels.data()), levels.size() * sizeof(NameId));
        whole += key;
        const auto [it, fresh] = wantedAt_.try_emplace(std::move(whole), static_cast<u32>(wanted_.size()));
        if (fresh)
            wanted_.push_back({std::move(levels), heading, std::move(key), ofOwner, {}});
        wanted_[it->second].effects.push_back(effect);
    }

    void MakeRows() {
        for (u32 i = 0; i < effects_.size(); ++i) {
            const Effect& effect = effects_[i];
            if (effect.name.isTest) {
                Want({"Placeholders", "Effects and tests"}, std::string(effect.name.stem), false, i);
                continue;
            }
            WantByElement(i);
            WantByOwner(i);
        }
        for (Wanted& wanted : wanted_)
            Write(wanted);
    }

    void WantByElement(u32 index) {
        const Effect& effect = effects_[index];
        const Owner& owner = effect.owner;
        std::string key = Joined(effect.core, "_") + '|';
        if (effect.dull)
            key += std::to_string(effect.model->id);
        if (owner.kind == Owner::Kind::Place)
            key += '|' + std::string(owner.place.zone ? owner.place.zone->name : std::string_view()) +
                   std::to_string(owner.place.instance);
        else if (owner.kind == Owner::Kind::Class)
            key += '|' + std::to_string(owner.forClass);
        Want({"Spell effects", ElementName(effect.element), RoleFolder(effect.name.role)}, std::move(key), false,
             index);
    }

    void WantByOwner(u32 index) {
        const Effect& effect = effects_[index];
        const Owner& owner = effect.owner;
        std::string key = Squeezed(effect.title);
        if (effect.dull)
            key += std::to_string(effect.model->id);
        switch (owner.kind) {
        case Owner::Kind::None:
            break;
        case Owner::Kind::Hits:
            Want({"Spell effects", "Hit impacts"},
                 Joined(effect.core, "_") + '|' + std::string(RoleWord(effect.name.role)), true, index);
            break;
        case Owner::Kind::Enchants:
            Want({"Spell effects", "Weapon enchants"}, std::move(key), true, index);
            break;
        case Owner::Kind::Covenant:
            if (effect.name.forClass != 0)
                Want({"Class spells", ClassEnglish(effect.name.forClass)}, key, true, index);
            key += ClassEnglish(effect.name.forClass);
            Want({"Class spells", "Covenants and Azerite", owner.covenant}, std::move(key), true, index);
            break;
        case Owner::Kind::Class:
            Want({"Class spells", ClassEnglish(owner.forClass)}, std::move(key), true, index);
            break;
        case Owner::Kind::Place:
            key += '|' + std::to_string(owner.place.encounter);
            WantIn(PlaceLevels(owner.place), std::move(key), true, index);
            break;
        case Owner::Kind::Item:
            Want({"Spell effects", "Items and toys"}, std::string(EraName(effect.expansion)) + key, true, index,
                 EraName(effect.expansion));
            break;
        }
    }

    std::vector<NameId> PlaceLevels(const EffectPlace& place) const {
        Names& names = part_.names;
        const Journal::Instance* instance = part_.journal.FindInstance(place.instance);
        const bool zone = instance ? instance->world : !place.zone->activity;
        const u32 expansion = instance ? instance->expansion : place.zone->expansion;
        return {names.Own(zone ? "Zones and cities" : "Dungeons and raids"),
                names.Own(ExpansionName(expansion == Journal::kNone ? 0 : expansion)),
                !instance         ? names.Own(place.zone->name)
                : instance->world ? names.Own("World bosses")
                                  : Journal::Place(*instance, names),
                names.Own("Spell effects")};
    }

    void Write(Wanted& wanted) {
        std::stable_sort(wanted.effects.begin(), wanted.effects.end(), [&](u32 a, u32 b) {
            return effects_[a].name.PlainerThan(effects_[b].name);
        });
        const Effect& first = effects_[wanted.effects[0]];
        std::string note;
        const auto add = [&](std::string_view word) {
            if (!word.empty())
                note += (note.empty() ? "" : ", ") + std::string(word);
        };
        if (wanted.ofOwner) {
            if (first.owner.kind == Owner::Kind::Place && first.owner.place.encounter != 0)
                add(PlaceName(first.owner.place));
            else if (first.owner.kind == Owner::Kind::Class)
                add(OwnText(EraName(first.expansion)));
            else if (first.owner.kind == Owner::Kind::Item)
                add(ItemNote(first));
            if (wanted.effects.size() == 1)
                add(first.name.Variant(true));
        } else if (!first.name.isTest) {
            add(OwnerNote(first)); // What it does is its folder.
        }
        std::vector<std::string> looks;
        for (const u32 index : wanted.effects) {
            const Effect& effect = effects_[index];
            std::string look;
            if (&effect != &first) {
                const auto isTaken = [&] { return std::ranges::find(looks, look) != looks.end(); };
                look = effect.name.Variant(wanted.ofOwner || effect.name.role != first.name.role);
                if (look.empty())
                    look = CutTitle(effect.name);
                else if (isTaken())
                    look += " (" + CutTitle(effect.name) + ")";
                const std::string base = look;
                for (u32 number = 2; isTaken(); ++number)
                    look = base + ", " + std::to_string(number);
                looks.push_back(look);
            }
            Row& row = part_.rows.Put(wanted.levels, wanted.heading, wanted.key, first.title, note, effect.model->file,
                                      look);
            const std::span<const NameCount> names = spells_->NamesOf(index);
            if (names.size() <= kNamesOfEffect && !first.name.isTest)
                for (const NameCount& name : names)
                    if (const Spelling& spelling = spells_->At(name.spelling); !spelling.isRough)
                        AddWord(row, spelling.text);
        }
    }

    Part& part_;
    const SpellBook* spells_ = nullptr;
    std::vector<Effect> effects_;
    Vocabulary vocabulary_;
    std::optional<EffectPlaces> places_;
    ById<u8> toys_;
    std::map<u32, std::string> itemNames_;
    std::unordered_map<u32, std::string> cleanLetters_; ///< By spelling.
    std::vector<Wanted> wanted_;
    std::unordered_map<std::string, u32> wantedAt_;
};

} // namespace

void SortEffects(Part& part) {
    EffectSorter(part).Run();
}

} // namespace whiteout::flakes::io::wow::smart
