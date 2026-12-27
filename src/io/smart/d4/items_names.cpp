#if WDX_ENABLE_D4

#include "io/smart/d4/items_names.h"

#include "io/smart/name_pattern.h"

#include <algorithm>
#include <iterator>
#include <unordered_set>
#include <utility>

namespace whiteout::flakes::io::d4::smart {

namespace {

using Letters = NamePattern::Letters;

/// Words with a space between them, and what they mean. The first row that fits
/// is the one, so the order counts.
struct Meaning {
    std::string_view meaning;
    std::string_view words;
};

/// What a part of a weapon's name begins with.
constexpr Meaning kWeapons[] = {
    {"Two-handed swords", "twohandsword"},
    {"Two-handed axes", "twohandaxe"},
    {"Two-handed maces", "twohandmace"},
    {"Polearms", "twohandpolearm"},
    {"Scythes", "twohandscythe"},
    {"Crossbows", "twohandcrossbow"},
    {"Bows", "twohandbow"},
    {"Glaives", "twohandglaive 2hglaive"},
    {"Quarterstaves", "twohandquarterstaff 2hquarterstaff"},
    {"Staves", "twohandsorcstaff twohanddruidstaff twohandstaff"},
    {"Totems", "offhandsdruid offhandtotem"},
    {"Focuses", "offhand"},
    {"Swords", "shortsword 1hsword sword"},
    {"Axes", "axes axe"},
    {"Maces", "mace"},
    {"Daggers", "dagger"},
    {"Wands", "wand"},
    {"Flails", "flail"},
    {"Scythes", "scythe"},
    {"Shields", "shield"},
    {"Polearms", "polearm spear trident"},
    {"Crossbows", "crossbow xbow"},
    {"Bows", "bow"},
    {"Glaives", "glaive"},
    {"Quarterstaves", "quarterstaff"},
    {"Staves", "staff"},
};
constexpr Meaning kWeaponTypes[] = {
    {"Swords", "Sword"},
    {"Two-handed swords", "Sword2H"},
    {"Axes", "Axe"},
    {"Two-handed axes", "Axe2H"},
    {"Maces", "Mace"},
    {"Two-handed maces", "Mace2H Mace2HDruid"},
    {"Daggers", "Dagger DaggerOffHand"},
    {"Polearms", "Polearm Amazon_Spear"},
    {"Staves", "Staff StaffSorcerer StaffDruid"},
    {"Scythes", "Scythe Scythe2H"},
    {"Wands", "Wand"},
    {"Bows", "Bow"},
    {"Crossbows", "Crossbow2H Crossbow"},
    {"Focuses", "Focus FocusBookOffHand"},
    {"Totems", "OffHandTotem"},
    {"Shields", "Shield Amazon_Shield ShieldHTH"},
    {"Glaives", "Glaive"},
    {"Quarterstaves", "Quarterstaff"},
    {"Flails", "Flail"},
};

/// The makers' own seven kinds of quest items come first.
constexpr Meaning kSmallWords[] = {
    {"Body parts", "corpse"},
    {"Trinkets and relics", "trinkets"},
    {"Tools and armor", "tools"},
    {"Books and papers", "paper"},
    {"Plants and stones", "nature"},
    {"Keys and sigils", "keys"},
    {"Crafting materials", "scraps"},
    {"Gems", "gemstone gem"},
    {"Runes and charms", "rune charm"},
    {"Crafting materials", "runeshards"},
    {"Trinkets and relics", "runestone"},
    {"Keys and sigils", "sigil key compass"},
    {"Body parts", "skull head heart finger hand arm eye eyeball horn tongue brain flesh husk ichor ear claw"},
    {"Books and papers", "book books scroll letter lore papers"},
    {"Plants and stones", "herb lotus blossom fungus firewood daisy rose offering"},
    {"Potions and elixirs", "potion elixir pot incense"},
    {"Gold and currencies", "currency gold coins coin obols seeds hatredshard hatred"},
    {"Caches and bags", "cache pouch bag"},
    {"Crafting materials", "craftingmaterials craftingmaterial crafting scrap ore leather dust"},
    {"Tools and armor", "crude helmet"},
    {"Trinkets and relics", "amulet ring"},
    {"Season items", "splinter evil"},
};
constexpr Meaning kSmallTypes[] = {
    {"Gems", "Gem SeasonalSocketable"},
    {"Runes and charms", "ConditionRune EffectRune Rune Charm ParagonGlyph HoradricSeal"},
    {"Keys and sigils", "DungeonKey DungeonKey_Bloodied DungeonKey_Slaughterhouse DungeonKey_DungeonEscalation "
                        "BossSummoning"},
    {"Books and papers", "Lorebook CraftingRecipe TemperManual Tome ExperienceTome Scroll"},
    {"Potions and elixirs", "HealthPotion Elixir Consumable Incense Anointment"},
    {"Gold and currencies", "Gold Currency HeroBody InventoryPlaceholder_Currency"},
    {"Crafting materials", "CraftingReagent"},
    {"Season items", "EventReagent"},
    {"Trinkets and relics", "Quest InstanceQuest"},
};

constexpr Meaning kClassWords[] = {
    {"bar", "barb barbarian bar"}, {"dru", "druid dru"},         {"nec", "necro necromancer nec"},
    {"rog", "rogue rog"},          {"sor", "sorc sorcerer sor"}, {"spi", "spirit spiritborn spi"},
    {"pal", "paladin pala pal"},   {"war", "warlock war"},
};

/// @brief Whether @p fits any of the words of @p list.
template <typename F>
bool AnyWord(std::string_view list, F&& fits) {
    while (!list.empty()) {
        const usize end = std::min(list.find(' '), list.size());
        if (fits(list.substr(0, end)))
            return true;
        list.remove_prefix(std::min(end + 1, list.size()));
    }
    return false;
}
template <typename F>
std::string_view MeaningOf(std::span<const Meaning> table, F&& fits) {
    for (const Meaning& row : table)
        if (AnyWord(row.words, fits))
            return row.meaning;
    return {};
}
std::string_view MeaningOfWord(std::span<const Meaning> table, std::string_view word) {
    return MeaningOf(table, [&](std::string_view known) { return known == word; });
}

using WordSet = std::unordered_set<std::string_view>;
WordSet SetOf(std::string_view list) {
    WordSet out;
    AnyWord(list, [&](std::string_view word) {
        out.insert(word);
        return false;
    });
    return out;
}

const NamePattern& Season() {
    static const NamePattern season(R"((?:^|_)[Ss](\d\d?)(?=_))");
    return season;
}

} // namespace

std::string PlainText(std::string_view text) {
    static const NamePattern marks(R"(\{[^}]*\}|\[[^\]]*\]|^Crafting Materials: )");
    static const NamePattern quoted("^(?:\"|\u201c)(.+?)(?:\"|\u201d)"),
        quotes("^(?:\"|\u201c|\u201d)+|(?:\"|\u201c|\u201d)+$");
    static const NamePattern blanks("(?:\\s|\u00a0|\u202f)+");
    static const NamePattern bad(
        R"(\((ph|dns)\)|\[ph\]|^new item$|^unused|do not use|^\s*$|^foo$|icon item|dummy|catalog|vfx test|temporary)",
        Letters::AnyCase);
    static const NamePattern ofFile("_|[a-z]{2}[A-Z]");
    if (text.empty())
        return {};
    std::string s = marks.Replace(text, "");
    s.erase(0, std::min(s.find_first_not_of(" |"), s.size()));
    s.erase(s.find_last_not_of(" |") + 1);
    // A thing's own name comes in quotes: `"The Black Smoke" Barbarian Equipment`.
    if (const auto match = quoted.FindAtStart(s))
        s = std::string((*match)[1]);
    else
        s = quotes.Replace(s, "");
    s = blanks.Replace(s, " ");
    return s.empty() || bad.In(s) || ofFile.In(s) ? std::string() : s;
}

std::vector<std::string> LongWords(std::string_view text) {
    static const NamePattern between(R"([^\w']+|'s?\b)");
    std::vector<std::string> out;
    std::string letters;
    // The signs of Latin-1 and General Punctuation part words, like those of ASCII.
    for (usize i = 0; i < text.size();) {
        const u8 c = static_cast<u8>(text[i]);
        const usize bytes = c < 0x80 ? 1 : c < 0xE0 ? 2 : c < 0xF0 ? 3 : 4;
        if (c == 0xC2 || c == 0xE2)
            letters += ' ';
        else
            letters += text.substr(i, bytes);
        i += bytes;
    }
    for (const std::string_view word : between.Split(letters))
        if (LettersIn(word) > 2)
            out.push_back(Lower(word));
    return out;
}

usize LettersIn(std::string_view text) {
    return static_cast<usize>(std::count_if(text.begin(), text.end(), [](char c) { return (c & 0xC0) != 0x80; }));
}

std::vector<std::string_view> NameWords(std::string_view name) {
    enum class Kind { Blank, Small, Capital, Digit, Other };
    const auto kindOf = [](char c) {
        return c == '_' || c == ' '   ? Kind::Blank
               : c >= 'a' && c <= 'z' ? Kind::Small
               : c >= 'A' && c <= 'Z' ? Kind::Capital
               : c >= '0' && c <= '9' ? Kind::Digit
                                      : Kind::Other;
    };
    std::vector<std::string_view> out;
    usize from = 0;
    Kind before = Kind::Blank;
    for (usize i = 0; i <= name.size(); ++i) {
        const Kind kind = i < name.size() ? kindOf(name[i]) : Kind::Blank;
        const bool parts = kind == Kind::Blank || (before == Kind::Small && kind == Kind::Capital) ||
                           ((before == Kind::Small || before == Kind::Capital) && kind == Kind::Digit);
        if (parts) {
            if (i > from)
                out.push_back(name.substr(from, i - from));
            from = kind == Kind::Blank ? i + 1 : i;
        }
        before = kind;
    }
    return out;
}

std::vector<std::string> SmallNameWords(std::string_view name) {
    std::vector<std::string> out;
    for (const std::string_view word : NameWords(name))
        out.push_back(Lower(word));
    return out;
}

u32 NumberIn(std::string_view s) {
    u32 number = 0;
    for (const char c : s)
        if (c >= '0' && c <= '9')
            number = number * 10 + static_cast<u32>(c - '0');
    return number;
}

std::string_view SeasonCode(std::string_view name) {
    const auto match = Season().Find(name);
    return match ? (*match)[1] : std::string_view();
}

std::string WithoutAge(std::string_view name) {
    static const NamePattern expansion(R"((^|_)[xX]\d(?=_))");
    return expansion.Replace(Season().Replace(name, "_"), "_");
}

std::string TitleOfFile(std::string_view name) {
    static const NamePattern emote(R"(^emote_(stor_)?([a-z]{3}\d+|s\d+_\d+)_)");
    static const NamePattern kind(
        R"(^((?:Item_|Flippy_|Icons_)?)Crafting_?Mat(erial)?s?(?=_|[A-Z])|)"
        R"((?<=_)(Misc_?Trinkets|Corpse_?Parts|Crude_?Tools|Campaign|MonsterDrop|Salvage)(?=_))",
        Letters::AnyCase);
    static const NamePattern letters("[A-Za-z]{3}"), number(R"([sS]?\d+)");
    std::string rest = emote.Replace(name, "");
    if (std::string bare = kind.Replace(rest, ""); letters.In(bare))
        rest = std::move(bare);
    rest = WithoutAge(rest);
    std::string out, before;
    for (const std::string_view word : NameWords(rest)) {
        std::string low = Lower(word);
        if (IsJunkWord(low) || number.Whole(word))
            continue;
        if (low != before) {
            if (!out.empty())
                out += ' ';
            out += Capital(word);
        }
        before = std::move(low);
    }
    return out.empty() ? rest : out;
}

std::string CoreName(std::string_view name) {
    static const NamePattern noise(R"(_(item|appearance|flippy)(?=_|$)|^(item|icons)_)");
    return noise.Replace(Lower(name), "");
}

std::string_view ClassInWords(std::span<const std::string_view> words) {
    for (const std::string_view word : words)
        if (const std::string_view code = MeaningOfWord(kClassWords, Lower(word)); !code.empty())
            return code;
    return {};
}

bool IsGrade(std::string_view low) {
    static const WordSet words =
        SetOf("green yellow purple fix vat small medium large chipped crude flawless imperial magnificent none perfect "
              "royal black blue orange pink red va end flippy dyn static");
    return words.contains(low);
}

bool IsJunkWord(std::string_view low) {
    static const WordSet words =
        SetOf("item itm items flippy flippies dyn static qst template appearance icons prop generic global x2 wep wpn "
              "temp hu lte dgn va end drlg bsk stor quest updated fix vat herb rare harvest node frac scos hawe kehj "
              "step naha skov misc trinkets parts craftingmaterials craftingmaterial npc npcm npcf igc m f rigged");
    return words.contains(low);
}

std::string_view WeaponOfName(std::string_view name) {
    std::vector<std::string> parts;
    for (const std::string_view part : SplitAt(name, "_"))
        parts.push_back(Lower(part));
    const std::vector<std::string> words = SmallNameWords(name);
    return MeaningOf(kWeapons, [&](std::string_view known) {
        return std::any_of(parts.begin(), parts.end(),
                           [&](const std::string& part) { return part.starts_with(known); }) ||
               std::find(words.begin(), words.end(), known) != words.end();
    });
}

std::string_view WeaponOfType(std::string_view type) {
    return MeaningOfWord(kWeaponTypes, type);
}

std::string_view HeadingOfWords(std::span<const std::string> words) {
    return MeaningOf(kSmallWords, [&](std::string_view known) {
        return std::find(words.begin(), words.end(), known) != words.end();
    });
}

std::string_view HeadingOfType(std::string_view type) {
    return MeaningOfWord(kSmallTypes, type);
}

bool IsQuestHeading(std::string_view heading) {
    static constexpr std::string_view kQuest[] = {"Body parts",       "Books and papers",    "Plants and stones",
                                                  "Tools and armor", "Trinkets and relics", "Emote props"};
    return std::find(std::begin(kQuest), std::end(kQuest), heading) != std::end(kQuest);
}

bool IsGroundType(std::string_view type) {
    return AnyWord("Helm ChestArmor Legs Boots Gloves Ring Amulet MountItem",
                   [&](std::string_view known) { return known == type; });
}

bool IsSeasonType(std::string_view type) {
    static const NamePattern season(R"(^(S\d\d_|CollectiblePower|Seasonal|MalignantCage|Mercenary|Merc_|Halo|)"
                                    R"(HeadRotten|Ear$|PowerUp|Collectible$))");
    return season.Starts(type);
}

bool IsTestModel(std::string_view name) {
    static const NamePattern test(
        R"((^|_)(fake|test|prototype|styletest\w*|temp|placeholder|base9\d|base99\d|stor999|newmodel)(_|$)|base999|)"
        R"(test999|^test)",
        Letters::AnyCase);
    return test.In(name) && !name.starts_with("Template_") && !name.starts_with("Temp_shoulder") &&
           name.find("QST") == std::string_view::npos;
}

bool IsEffectModel(std::string_view name) {
    static const NamePattern effect(
        R"(^(vfx|rogue_dance|pal_|necro_bloodorb|uberkit|s02_bloodseals|s16_boss|vanquished_shared|out_|emote_dru004)|)"
        R"(psytheattk)",
        Letters::AnyCase);
    return effect.In(name);
}

bool IsPropModel(std::string_view name) {
    static const NamePattern prop(
        R"(^(\w*HU_|Generic_|Global_Human|Global_Prop|Cultist_|Goatman_|Kehji_|Kurast_|Skov_|Hawe_|RedChurch_|)"
        R"(ProtoDun_|Coral_|Crypt_|Amazon_Prop|Dregs_|Ubuntu_|Zakarum_|Pirates_Prop|Firstborn_|PaleKnight_|Drown_|)"
        R"(CaveBug|Lacuni_Prop|Harmony_Prop|igc_nec))",
        Letters::AnyCase);
    return prop.In(name);
}

bool IsSomebodys(std::string_view name) {
    static const NamePattern who(
        R"((^|_)(npc|npcf|npcm|merc|boss|barb_ancient|burnt|amazon|monsterghost|ah_bulan|bigdemon|skeleton|lacuni|)"
        R"(wildlife|pirate|bandit|campfire|emote|taunt|hellknight|summoner|knight|urivar|dreg|shieldbearer)(_|$)|)"
        R"(^itm_wpn|_amazon|hawehu|shieldbearer|tauntf)",
        Letters::AnyCase);
    return who.In(name);
}

bool IsStandInItem(std::string_view name) {
    static const NamePattern standIn(
        R"(^(zz|npc_|qa_|test_|s10_\w+_(chests?|gloves|helm|boots|legs|pants)(_v\d)?$|s12_\dh\w+_unique|)"
        R"(merc_bartering|s16_vendor|talisman_|rarespawn|random)|gambling|_mythic_ui|testlegendary|lewistest|bad data|)"
        R"(_template$|^currency_|^bountyreward|_icon_|vendor|^cache|wotd_|^runeword_|testing)",
        Letters::AnyCase);
    return standIn.In(name);
}

} // namespace whiteout::flakes::io::d4::smart

#endif // WDX_ENABLE_D4
