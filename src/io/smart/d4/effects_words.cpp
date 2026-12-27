#if WDX_ENABLE_D4

#include "io/smart/d4/effects_words.h"

#include "io/smart/d4/d4_part.h"
#include "io/smart/name_pattern.h"

#include <algorithm>
#include <iterator>
#include <utility>

namespace whiteout::flakes::io::d4::smart {

namespace {

struct FlaggedWords {
    u32 flag = 0;
    std::string_view words;
};
struct Spelling {
    std::string_view word, text;
};

constexpr FlaggedWords kFlagged[] = {
    {EffectWord::kPiece,
     "accent actor albedo arc arcs arm arms ash ashes attractor back backdrop backer background bg big billboard "
     "billboards billowy bits blade blast2 blinding blob blobs blur body bolts bones bright bubbles cape card "
     "cards caustic center centre chest child chroma chromatic chunk chunks close closeup cloud clouds clump "
     "clumps clutter cluttercut cluttercutter core crack cracks crust cut darkness debris decal decals detail "
     "detailed dirt dirty distort distortion dither drip drips droplet droplets drops dummy dust edge eg electric "
     "ember embers emissive emitter emitters envfx essence eye eyes face fadeout feather feathers feet fg fill "
     "flake flakes flame flames flare flares flash flesh flicker flickering flies flipbook fluid foam fog foot "
     "foreground fork forks fresnel front fume fumes fx game gem geo ghosting gib giblet giblets gibs gibshooter "
     "glint glints glob globs glow glowburst glows god godray godrays goo gravel grit guts hair halo2 hand2 handle "
     "haze head heat horizontal horn horns hotspot ink inner intestines inward inwards kickup leaves leg legs "
     "lensflare lensflares lib licks line2 lines linger lingering liquid local main meat mesh meshes mist mm mote "
     "motes motesburst motion motionblur mouth muscle noise normal normalonly offset organ organs outer outward "
     "overlay parallax parent particle particles pebble pebbles petal petals phys polar puff puffs pus rainbow ray "
     "rays residual ribbon ribbons ring rings rock rocks ropes scorch scorchmark shadowy shaft shape shapes shard "
     "shards sharp sheen shell shimmer shockwave shockwaves shooter shoulder shoulders silhouette sizzle skin "
     "skirt smear smoke smokes smokey snowflakes soft source spark sparkle sparkles sparks spawner speck specks "
     "specs specular speedlines sphere spine spiral splash splashes splat splats splatter splinters spots spray "
     "sprite sprites star stars static static2 store strand strands streak streaking streaks string strings swirl "
     "swirls swish swoosh symbol symbols tail tendril tendrils tile tip torso trail trails twist vein veins vert "
     "vertical vfx view volume volumes wash wave2 webs wing wings wisp wisps wispy zaps"},
    {EffectWord::kPieceFirst,
     "actor arcs ash backer big billboard billowy bits blur bright center child chunk chunks cloud clutter "
     "cluttercut core dark debris decal dirt distortion droplets drops dust edge ember embers fill flame flames "
     "flare flash fog geo gib gibs glow god goo halo heat horizontal inner large lens light mesh mist mote motes "
     "motion outer parent radial ring rock rocks shockwave small smoke soft spark sparks speed sphere splash splat "
     "static swirl vertical volume wisp wisps"},
    {EffectWord::kMixed,
     "arcane base beam blood bone bottom bubble cold dark demonic down drops2 earth falling fire floor ground holy "
     "ice lava light lightning loop looping lower orbit persistent physical pillar poison pulse rune runes shadow "
     "side sigil sky spike spikes spirit spirits top up upper wall wind"},
    {EffectWord::kVariant,
     "left right variant small smaller medium med large tiny huge mini big new old ghost lowfx test copy perf dim "
     "not for and the on in2 to2 low high short long near far snow sand water mud grass dirt surfacesnow "
     "surfacesand surfacewater surfacepicker surface stor store ingame male female sml lrg alt generic global "
     "globals template local intensity scalable optimized reduced simple dungeon scosglen kehjistan hawezar "
     "drysteppes fracturedpeaks naha ow player 2nd 1st first second third temp rescale slow fast instant white red "
     "blue green purple orange teal yellow black gold"},
    {EffectWord::kRank,
     "2h abom adult alpha ambusher apotheosis archer ballista barrager bell beta bishop bow brute butcher captain "
     "caster casteranchor champion charger crossbow dualwield eruptor exploder fingermage flyer giant grenadier "
     "grunt horror host hybrid lunatic mage melee mini mother omega priest queen range ranged sapper seeker shaman "
     "shield soldier sorcerer special spitter stomper summoner swarmer tick trapper twohand twohander vulture "
     "warrior zealot"},
    {EffectWord::kScene,
     "abi aqs bcf blb bld bli bvid che cht cki cng cov cpd dst epl eru fhk fig fym hap hds hed hlv hoc htb icg kel "
     "lsc mbv mvb mwh nbb nbk nbt nfn nfnb nku nne owcsmp pfv pop sla sld twb tyi usz"},
    {EffectWord::kRegion, "skov hawe scos naha kehj pandem hoc dgn drlg"},
    {EffectWord::kWeak,
     "affix ancient ancients anywhere area arrow big blood blowing bone boss bramble burning campaign carryable "
     "caster clone close collapse complete cool core cosmetic crucible currency dead demonic directional dregs "
     "dungeon emerging emitter escape event example falling fg fire firstborn flame fresh full gbuffer geo giga "
     "global glow happy harvest hatred haw helltide holy horadric horizontal icon interactive interface kehjistan "
     "large lava le legendary lesser look loop material meph mesh mindscape monster nahantu orb out pandemonium "
     "persistent player rnd scosglen ship single skartara skovos small smoke smp sparse spirit spot state step "
     "target tear timer traversal trigger two uber undercity vat vault volume warm wide will world"},
    {EffectWord::kSetting, "env environment fx generic global prop props vfx"},
    {EffectWord::kAffixPiece,
     "attack burst cast central damaging item knight minor outro persistent projectile spawnbolt utility"},
    {EffectWord::kLate, "apparition champion chimera guardian insect malignant scorpion serpent skeleton spider"},
    {EffectWord::kNoTitle,
     "add adjusted appearance apperance attach be cine cmp combined conv dev dx1 evnt hires hu icg ideation igc "
     "igcs lowres mipped nc npc npcc npcf npcm on prop props qst s t3 test x x1 x2"},
    {EffectWord::kSceneEffect,
     "ambienttube blood blood2 blur bood brazfire bubble cloud disintegrate dissolve drip drips dust fire firebr "
     "fires fog fx godray gradient light magic mblur paper petal petals plane rain rays ripple seal shockwave "
     "slash smoke splash spurt squib swirl tendrils tentacles tube vat vfx webs"},
};

/// Never part of a title.
constexpr std::string_view kSilent =
    "qw vfx fx fxkit egb cc reac evnt pt stor loc cs ui npc qst env environmentvfx x1 x2 teg frac om enviornment "
    "enviroment kit mrhp cmpt";

constexpr Spelling kSpellings[] = {
    {"atk", "Attack"}, {"gg", "Grigoire"}, {"characterselect", "Character Select"},
    {"wanderersrage", "Wanderer's Rage"}, {"memoryfragment", "Memory Fragment"}, {"candletableb", "Candle Table"},
    {"lakeom", "Lake of Mirrors"}, {"aoe", "AoE"}, {"attk", "Attack"}, {"attck", "Attack"}, {"proj", "Projectile"},
    {"pjt", "Projectile"}, {"dst", "DST"}, {"pbaoe", "Nova"}, {"dot", "Damage over Time"}, {"gethit", "Getting Hit"},
    {"p1", "Phase 1"}, {"p2", "Phase 2"}, {"p0", "Phase 0"}, {"mb", "Motion Blur"}, {"trs", "Chest"}, {"hlm", "Helm"},
    {"glv", "Gloves"}, {"lgs", "Legs"}, {"bts", "Boots"}, {"imbued", "Imbued"}, {"surface", "Surface"},
    {"sg", "Spirit"}, {"omni", "Omni"}, {"cone45", "Cone"}, {"levelup", "Level Up"}, {"gib", "Gibs"},
    {"fullscreen", "Full Screen"}, {"pvp", "PvP"}, {"skov", "Skovos"}, {"hawe", "Hawezar"}, {"scos", "Scosglen"},
    {"naha", "Nahantu"}, {"kehj", "Kehjistan"}, {"pandem", "Pandemonium"}, {"dgn", "Dungeon"}, {"drlg", "Dungeon"},
    {"cityof", "City of"}, {"fieldof", "Field of"}, {"rainof", "Rain of"}, {"wellof", "Well of"},
    {"ncients", "Ancients"}, {"drybrush", "Dry Brush"}, {"echoingchasam", "Echoing Chasm"},
    {"echoingchasm", "Echoing Chasm"}, {"echoingchasamvfx", "Echoing Chasm"}, {"echoingchasmvfx", "Echoing Chasm"},
    {"echoingchasmchest", "Echoing Chasm Chest"}, {"bsk", "Infernal Hordes"}, {"crawlinghatred", "Crawling Hatred"},
    {"hatetide", "Hatred Tide"}, {"consummable", "Consumable"}, {"elixer", "Elixir"}, {"lny", "Lunar New Year"},
    {"eldrich", "Eldritch"}, {"elderitch", "Eldritch"}, {"tyael", "Tyrael"}, {"barrrier", "Barrier"},
    {"convictino", "Conviction"}, {"trasnformation", "Transformation"}, {"suisice", "Suicide"},
    {"fireenchanted", "Fire Enchanted"}, {"fireenchant", "Fire Enchanted"}, {"deapth", "Death"},
    {"projecile", "Projectile"}, {"persistant", "Persistent"}, {"peristent", "Persistent"},
    {"ressurect", "Resurrect"}, {"hellportal", "Hell Portal"}, {"surfacevfx", "Surface"},
    {"butterfies", "Butterflies"}, {"devourerer", "Devourer"}, {"casteranchor", "Caster Anchor"},
    {"spawnin", "Spawning"}, {"lightningtotems", "Lightning Totems"}, {"paoe", "Nova"}, {"levelups", "Level Up"},
    {"bp", "Battle Pass"}, {"cosmentic", "Cosmetic"}, {"pedestral", "Pedestal"}, {"treausebeast", "Avarice"},
    {"bck", "Back"}, {"stf", "Staff"}, {"exp", "Experience"}, {"zak", "Zakarum"}, {"tripple", "Triple"},
    {"pullout", "Pull Out"}, {"windup", "Wind Up"}, {"lunatic", "Lunatic"}, {"gethits", "Getting Hit"},
    {"cha0s", "Chaos"}, {"witrch", "Witch"}, {"eletric", "Electric"}, {"impac", "Impact"}, {"explsion", "Explosion"},
    {"telegraph", "Telegraph"}, {"ferro", "Hatred Spikes"},
};

/// Two words of a name that are one.
constexpr std::string_view kOneWord =
    "mind scape|under city|first born|spirit born|fire ball|camp fire|sand storm|world stone|foot step|foot prints|"
    "foot print|hell fire|way point|soul stone|sun light|moon light|butter flies|head hunt|swords man|hell gate|"
    "hell tide|fire works|water spout|whirl pool|thunder storm";
/// These too, but they are written as two.
constexpr std::string_view kOneName = "hell portal|god ray";

bool IsLetter(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}
bool IsBig(char c) {
    return c >= 'A' && c <= 'Z';
}
bool IsDigit(char c) {
    return c >= '0' && c <= '9';
}

/// How the second of two words is written when both are one; empty for two.
std::string_view AsOne(std::string_view first, std::string_view second) {
    static const EffectMap<std::string> kKnown = [] {
        EffectMap<std::string> out;
        for (const std::string_view both : SplitAt(kOneWord, "|")) {
            const usize blank = both.find(' ');
            out.emplace(both, EffectText(both.substr(0, blank), both.substr(blank + 1)));
        }
        for (const std::string_view both : SplitAt(kOneName, "|"))
            out.emplace(both, both);
        return out;
    }();
    const auto it = kKnown.find(EffectText(Lower(first), " ", Lower(second)));
    return it == kKnown.end() ? std::string_view() : std::string_view(it->second);
}

/// The text for a word; null when it is written as it is.
const std::string_view* SpellingOf(std::string_view low) {
    static const std::unordered_map<std::string_view, std::string_view> kKnown = [] {
        std::unordered_map<std::string_view, std::string_view> out;
        for (const std::string_view word : SplitAt(kSilent, " "))
            out.emplace(word, std::string_view());
        for (const Spelling& each : kSpellings)
            out.emplace(each.word, each.text);
        return out;
    }();
    const auto it = kKnown.find(low);
    return it == kKnown.end() ? nullptr : &it->second;
}

/// Not in capitals inside a title.
bool IsSmallWord(std::string_view low) {
    static constexpr std::string_view kSmall[] = {"of", "the", "and", "to", "in", "on", "with", "for", "over"};
    return std::find(std::begin(kSmall), std::end(kSmall), low) != std::end(kSmall);
}

/// Put the numbers back that were cut: `3 D`, `3 rd`, `2 x 3` and `V 1`.
void AddPart(std::vector<std::string>& parts, std::string_view word) {
    if (!parts.empty()) {
        std::string& last = parts.back();
        const std::string low = Lower(word);
        const bool version = last == "v" || last == "V";
        const bool times = last.size() > 1 && (last.back() == 'x' || last.back() == 'X') &&
                           IsDigits(std::string_view(last).substr(0, last.size() - 1));
        if (IsDigits(last) && (low == "d" || low == "rd" || low == "st" || low == "nd" || low == "th" || low == "x")) {
            last += low == "x" ? low : std::string(word);
            return;
        }
        if (IsDigits(word) && (version || times)) {
            last = version ? EffectText("v", word) : EffectText(last, word);
            return;
        }
    }
    parts.emplace_back(word);
}

} // namespace

u32 EffectWord::Of(std::string_view word) {
    static const std::unordered_map<std::string_view, u32> kKnown = [] {
        std::unordered_map<std::string_view, u32> out;
        for (const FlaggedWords& row : kFlagged)
            for (const std::string_view each : SplitAt(row.words, " "))
                out[each] |= row.flag;
        return out;
    }();
    static const NamePattern version(R"(^(upgrade[a-f]?\d?|[a-flrm]|v\d+|\d+[a-z]?|var[a-z]?|no[a-z]+|[abc]\d)$)");
    const auto it = kKnown.find(word);
    const u32 flags = it == kKnown.end() ? 0 : it->second;
    return (flags & kVariant) == 0 && version.Starts(word) ? flags | kVariant : flags;
}

EffectTokens::EffectTokens(std::string_view name) {
    for (const std::string_view token : SplitAt(name, "_ -+")) {
        std::string& kept = raw.emplace_back(token);
        for (usize at = kept.find("AoE"); at != std::string::npos; at = kept.find("AoE", at)) // One word.
            kept[at + 2] = 'e';
        low.push_back(Lower(kept));
    }
}
EffectTokens::EffectTokens(std::vector<std::string> tokens) : raw(std::move(tokens)) {
    for (const std::string& token : raw)
        low.push_back(Lower(token));
}
std::string EffectTokens::Joined(usize from, usize count, std::string_view between) const {
    from = std::min(from, low.size());
    return Join(std::span<const std::string>(low).subspan(from, std::min(count, low.size() - from)), between);
}
std::vector<std::string> EffectTokens::From(usize from) const {
    return {raw.begin() + static_cast<std::ptrdiff_t>(std::min(from, raw.size())), raw.end()};
}

std::vector<std::string_view> EffectHumps(std::string_view token) {
    std::vector<std::string_view> out;
    usize at = 0;
    const auto run = [&](usize from, auto&& is) {
        while (from < token.size() && is(token[from]))
            ++from;
        return from;
    };
    const auto isSmall = [](char c) { return IsLetter(c) && !IsBig(c); };
    while (at < token.size()) {
        usize end = at + 1;
        if (IsBig(token[at])) {
            end = run(at, IsBig);
            if (end < token.size() && isSmall(token[end])) // The last capital begins the next word.
                end = end - at > 1 ? end - 1 : run(end, isSmall);
        } else if (isSmall(token[at])) {
            end = run(at, isSmall);
        } else if (IsDigit(token[at])) {
            end = run(at, IsDigit);
        } else {
            ++at;
            continue;
        }
        out.push_back(token.substr(at, end - at));
        at = end;
    }
    return out;
}

void EffectVocabulary::Learn(std::span<const sno::TocEntry> names) {
    std::vector<std::vector<std::pair<std::string, std::string>>> found(names.size());
    InParallel(names.size(), [&](usize i) {
        for (const std::string& token : EffectTokens(names[i].name).raw) {
            if (std::none_of(token.begin(), token.end(), IsBig) || std::any_of(token.begin(), token.end(), IsDigit))
                continue;
            const auto humps = EffectHumps(token);
            if (humps.size() > 1 && humps.size() < 5 &&
                std::all_of(humps.begin(), humps.end(), [](std::string_view hump) { return hump.size() > 1; }))
                found[i].emplace_back(Lower(token), Lower(Join(humps)));
        }
    });
    EffectMap<Tally<std::string>> seen;
    for (const auto& ofName : found)
        for (const auto& [token, cut] : ofName)
            seen[token].Add(cut);
    for (const auto& [token, ways] : seen)
        for (const std::string_view word : SplitAt(ways.Most(), " "))
            cuts_[token].emplace_back(word);
}

std::vector<std::string_view> EffectVocabulary::Cut(std::string_view token) const {
    auto out = EffectHumps(token);
    if (out.size() == 1)
        if (const auto it = cuts_.find(token); it != cuts_.end())
            out.assign(it->second.begin(), it->second.end());
    return out;
}
std::vector<std::string> EffectVocabulary::CutLow(std::string_view token) const {
    std::vector<std::string> out;
    for (const std::string_view word : Cut(token))
        out.push_back(Lower(word));
    return out;
}

std::string EffectVocabulary::Title(std::span<const std::string_view> words) const {
    std::vector<std::string> whole, parts;
    for (const std::string_view some : words)
        for (const std::string_view word : SplitAt(some, " ")) {
            const std::string_view both = whole.empty() ? std::string_view() : AsOne(whole.back(), word);
            if (both.empty())
                whole.emplace_back(word);
            else
                whole.back() = both;
        }
    for (const std::string& word : whole)
        AddPart(parts, word);

    std::string out, before;
    const auto put = [&](std::string word) {
        if (const std::string low = Lower(word); !out.empty() && IsSmallWord(low))
            word = low;
        if (word == before)
            return;
        if (!out.empty())
            out += ' ';
        out += word;
        before = std::move(word);
    };
    static const NamePattern counted(R"(^(v\d+|\d+x\d+|\d+[a-zA-Z]{1,2})$)");
    for (const std::string& word : parts) {
        const std::string low = Lower(word);
        if (const std::string_view* text = SpellingOf(low)) {
            for (const std::string_view each : SplitAt(*text, " "))
                put(std::string(each));
            continue;
        }
        const bool isCounted = counted.Starts(word);
        const bool isShort = word.size() < 4 && std::any_of(word.begin(), word.end(), IsBig) && !IsSmallWord(low) &&
                             std::none_of(word.begin(), word.end(), [](char c) { return IsLetter(c) && !IsBig(c); });
        if (isCounted ? word.back() == 'd' && !word.ends_with("rd") && !word.ends_with("nd")
                      : word.size() == 1 || IsCode(low) || isShort) {
            std::string big = word;
            for (char& c : big)
                if (c >= 'a' && c <= 'z')
                    c = static_cast<char>(c - ('a' - 'A'));
            put(std::move(big));
        } else {
            put(isCounted ? word : Capital(low));
        }
    }
    return out;
}
std::string EffectVocabulary::Title(std::span<const std::string> words) const {
    return Title(std::span<const std::string_view>(std::vector<std::string_view>(words.begin(), words.end())));
}
std::string EffectVocabulary::Title(std::string_view words) const {
    return Title(std::span<const std::string_view>(&words, 1));
}

} // namespace whiteout::flakes::io::d4::smart

#endif // WDX_ENABLE_D4
