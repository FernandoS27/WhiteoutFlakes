#if WDX_ENABLE_D4

#include "io/smart/d4/effects_models.h"

#include "io/smart/d4/d4_part.h"
#include "io/smart/d4/effects_rules.h"
#include "io/smart/name_pattern.h"

#include <algorithm>
#include <optional>
#include <utility>

namespace whiteout::flakes::io::d4::smart {

namespace {

constexpr auto kAnyCase = NamePattern::Letters::AnyCase;

/// Words of props that are written as one or cut short.
constexpr std::string_view kGlued[][2] = {
    {"wep", "weapon"}, {"lilithbld", "lilith bloody"}, {"amaz", "amazon"}, {"haw", "hawezar"}, {"keh", "kehjistan"},
    {"mephistoheadx", "mephisto head"}, {"fnvrock", "rock"}, {"woodplank", "wood plank"}, {"bknd", "background"},
    {"tyrantking", "tyrant king"}, {"fishingpole", "fishing pole"}, {"dinnerplate", "dinner plate"},
    {"harvestbasket", "harvest basket"}, {"jugglingballs", "juggling balls"}, {"kitchenknife", "kitchen knife"},
    {"mixingbowl", "mixing bowl"}, {"mixingrod", "mixing rod"}, {"handsaw", "hand saw"},
    {"treasurebeast", "treasure beast"}, {"redcloakedhorror", "red cloaked horror"}, {"goldenimage", "golden image"},
    {"burnttablecloth", "burnt tablecloth"}, {"donandesk", "donan desk"}, {"donanpenholder", "donan pen holder"},
    {"donanbook", "donan book"}, {"donanbookstack", "donan book stack"}, {"donancarpet", "donan carpet"},
    {"donanchair", "donan chair"}, {"donandeskcandle", "donan desk candle"}, {"donandeskbowl", "donan desk bowl"},
    {"donanscroll", "donan scroll"}, {"donancart", "donan cart"}, {"cultistdagger", "cultist dagger"},
    {"clayjug", "clay jug"}, {"tyrantpipe", "tyrant pipe"}, {"roguearrow", "rogue arrow"},
    {"lorathpolearm", "lorath polearm"}, {"lorathletter", "lorath letter"}, {"lorathamulet", "lorath amulet"},
    {"cathedralcross", "cathedral cross"}, {"lilithgate", "lilith gate"}, {"lilithstatue", "lilith statue"},
    {"lilithshieldwings", "lilith shield wings"}, {"lilithparachutewings", "lilith parachute wings"},
    {"astarothshadow", "astaroth shadow"}, {"astarothweapon", "astaroth weapon"},
    {"knightcasterstaff", "knight caster staff"}, {"hawezarserpent", "hawezar serpent"}, {"wolfhires", "wolf"},
    {"rathmastaffbroken", "rathma staff broken"}, {"rathmastaff", "rathma staff"}, {"rathmacorpse", "rathma corpse"},
    {"inariusspear", "inarius spear"}, {"vigoshield", "vigo shield"}, {"vigoswordloop", "vigo sword"},
    {"stainedglasswindow", "stained glass window"}, {"sidewindows", "side windows"}, {"belltower", "bell tower"},
    {"bookclosed", "closed book"}, {"bellrope", "bell rope"}, {"stickweapon", "stick weapon"},
    {"neccorpse", "necromancer corpse"}, {"paperfold", "folded paper"}, {"heraldofhatred", "herald of hatred"},
    {"prayingwomanstatue", "praying woman statue"}, {"desertforeground", "desert foreground"},
    {"gravepillar", "grave pillar"}, {"transitionwall", "transition wall"}, {"poptree", "tree"}, {"popcard", "card"},
    {"urivarmask", "urivar mask"}, {"urivarsword", "urivar sword"}, {"deadboatman", "dead boatman"},
    {"erustaff", "eru staff"}, {"erudagger", "eru dagger"}, {"amazonqueenspear", "amazon queen spear"},
    {"tyraeleldruin", "tyrael el'druin"}, {"bowlbroken", "broken bowl"}, {"mephistohead", "mephisto head"},
    {"mephistotentacles", "mephisto tentacles"}, {"akarathalo", "akarat halo"},
    {"banishmentbackwall", "banishment back wall"}, {"motherspromise", "mother's promise"},
    {"crowperch", "crow perch"}, {"bloodpetaldagger", "blood petal dagger"}, {"skovshipdoor", "skovos ship door"},
    {"skovship", "skovos ship"}, {"cavewingshape", "cave wing shape"}, {"candelabraa", "candelabra"},
    {"taisaneck", "taissa neck"}, {"roguef", "rogue"}, {"lilithbldhands", "lilith bloody hands"},
    {"brickfloor", "brick floor"}, {"mixingspoon", "mixing spoon"}, {"cursecandle", "curse candle"},
};

std::string_view Unglued(std::string_view low) {
    static const std::unordered_map<std::string_view, std::string_view> kKnown = [] {
        std::unordered_map<std::string_view, std::string_view> out;
        for (const auto& [word, text] : kGlued)
            out.emplace(word, text);
        return out;
    }();
    const auto it = kKnown.find(low);
    return it == kKnown.end() ? std::string_view() : it->second;
}

template <usize N>
bool HasAny(std::string_view s, const std::string_view (&marks)[N]) {
    return std::any_of(std::begin(marks), std::end(marks),
                       [&](std::string_view mark) { return s.find(mark) != std::string_view::npos; });
}

/// How something moves or breaks.
bool IsPartWord(std::string_view low) {
    static const NamePattern part(
        R"(^(client_?effects?|clienteffect|effect|client|dyn|attach\w?\d*|attached|attachment|vat\d?|sim|va|ani|anim|)"
        R"(animated|persistent|persist|death|exploded|impact|strong|frag\w*|debris\d*|chunks?|pieces?|static|)"
        R"(staticmesh|rig|squib|gizmo|zhhm|zhcn|start|state|stage\d*|multistage|npcweapon|\d+x\d+|stay|any|ragdoll|)"
        R"(cloth|clothsim|break|broken|breakable|destroyed|destruct\w*|destroy|damaged?)$)");
    return part.Starts(low);
}

/// Said of nothing but pieces of the world.
const NamePattern& SurelyWorld() {
    static const NamePattern surely(
        R"(client_?effect|_client(_|$)|(^|_)dyn(_|$)|_attach(ment)?(_|$|\d)|_vat(_|$)|building|hu_|_props?_|^prop_|)"
        R"(generic_vine|fleshflag|legtorch|spiderweb)",
        kAnyCase);
    return surely;
}
const NamePattern& CorpseName() {
    static const NamePattern corpse("victimset|^deadvampires|_corpse|severed|organs", kAnyCase);
    return corpse;
}
const NamePattern& GearName() {
    static const NamePattern gear(
        R"((weapon|wep|sword|staff|shield|scythe|axe|mace|dagger|(^|_)bow|crossbow|spear|club|cleaver|chakram|wand|)"
        R"(polearm|sickle|bola|anchor|stake|flail|scepter|mask|(^|_)hat|crutch|violin|cartridge|yoke|bracelet|jug|)"
        R"(falchoin|hammer|arrow|mast)(s|l|r)?(_?(left|right|new|base\d*|apparition|\d+|static|attach|elite|recolor|)"
        R"(rotated|monkboss|sheathed|broken|club|limbs|staff|wand|sword|weapon|_[a-z0-9]|umijastaff|s\d\d|hierophant|)"
        R"(occultist|igc|loop|frostt4boss|emptymagazine|explosivecharge|boltcartridge|arrowcartridge|blood|dump|)"
        R"(sickle|cleaver))*$)",
        kAnyCase);
    return gear;
}
const NamePattern& NoGearName() {
    static const NamePattern none(
        R"(proj|trail|vfx|(^|_)fx|attk|swipe|blur|_glow|surface|smoke|_ui|throw|mesh_weapon|frontend|campfire|statue|)"
        R"(banner|flippy|shaft|lair)",
        kAnyCase);
    return none;
}

/// A prop or a piece of a building, by the way its name is written.
bool IsWorldName(std::string_view name) {
    static const NamePattern piece(
        R"(client_?effect|(_|^)(client|dyn|attach|attachment|vat|sim|cloth|prop|props|va|ani|anim|animated|static|)"
        R"(staticmesh|breakable|banner|break|debris|clicky|ragdoll|squib|rope|flags|tarp|tarps|foliage|carpet|bed|)"
        R"(rock|rocks|door|furs|tree|cauldron|ivy|pumpkin|algae|plank|mural|statue|buildings?|bush|spindlebush|)"
        R"(spindles?|bloodtendrils?|waterwheel)(_|\d|$)|^[A-Z][A-Za-z]+HU_|banner|fleshflag|legtorch|spiderweb)",
        kAnyCase);
    // Every word with a capital: so write those who build the world.
    static const NamePattern capitals(
        R"(^(?!VFX|ENV_|FX|S\d\d_|Visions|D3|LNY)[A-Z][A-Za-z0-9]*(_[A-Z0-9][A-Za-z0-9]*)+$)");
    static const NamePattern none(
        R"(^egb_|obols|gold_|coins|tentacles|fog|particle|steam|lava_?fall|waterfall|glow|liquid|projectile|emitter|)"
        R"(heateffect|force_field|blown_sand|symbol|icons|(^|_)ui_|wings)",
        kAnyCase);
    return SurelyWorld().In(name) || (name[0] >= 'A' && name[0] <= 'Z' && piece.In(name)) ||
           (capitals.Starts(name) && !none.In(name));
}

EffectModel ModelOfScene(std::string_view low, const EffectTokens& name) {
    static constexpr std::string_view kEffects[] = {
        "blood",  "fire",      "petal", "dustpile",   "staticpile", "web",          "fxmesh", "vat_mesh",
        "gen8",   "optimized", "rbd",   "bubble_for", "alluvial",   "grounddeform", "rubble"};
    static constexpr std::string_view kLiving[] = {
        "horse",    "stag",    "crow",      "wolf",         "serpent", "amalgam", "mephisto", "lilith",
        "merchant", "boatman", "neccorpse", "rathmacorpse", "taisa",   "roguef",  "herald",   "astarothshadow"};
    static constexpr std::string_view kThings[] = {"statue", "pipe", "saddle", "gate", "perch"};
    if (GearName().In(low))
        return EffectModel::Prop;
    if (HasAny(low, kEffects))
        return EffectModel::Effect;
    for (const std::string& token : name.raw)
        for (const std::string_view word : EffectHumps(token))
            if (EffectWord::Is(Lower(word), EffectWord::kSceneEffect))
                return EffectModel::Effect;
    return HasAny(low, kLiving) && !HasAny(low, kThings) ? EffectModel::Person : EffectModel::Prop;
}

} // namespace

EffectModel EffectModelOf(std::string_view text) {
    static const NamePattern form(R"(^dru_(campfire_)?were(wolf|bear)$)");
    static const NamePattern helper(
        R"((^|_)emitter|mrhardpoint|mrhp$|^camera_rig|^reflector|^infiniteplane|projectileguide|projectileshare|)"
        R"(trailparent|sourceparent|trail_placer|_ruler|_pointer|^testbones|ropepoint|^conversationquad|actormover|)"
        R"(vista_actor_attach_tool|footage_plane|_locator|^surface_liquid_test|_animactor$)",
        kAnyCase);
    static const NamePattern sky(
        R"(skybox|sky_box|skydome|hdri|dome_sky|^moon_sky|bknd_(moon|sun)|_sky_|_sky$|skyclouds|moon_sky)", kAnyCase);
    static const NamePattern person(R"(^(npc[fmc]?|ambient|pig|cmp)(_|$))");
    static const NamePattern attached("_attach|_static");

    const EffectTokens name(text);
    const std::string low = Lower(text);
    if (name.raw.empty())
        return EffectModel::Effect;
    if (form.Starts(low))
        return EffectModel::Form;
    if (helper.In(text))
        return EffectModel::Helper;
    if (sky.In(text))
        return EffectModel::Sky;
    const std::string& first = name.low[0];
    const auto isOne = [&](std::string_view each) { return first == each; };
    if (isOne("igc") || isOne("icg") || (IsEffectShot(first) && !IsEffectClassCode(first)) ||
        (EffectWord::Is(first, EffectWord::kScene) && name.Size() > 1 && name.low[1].size() >= 4 &&
         IsDigits(std::string_view(name.low[1]).substr(0, 4))))
        return ModelOfScene(low, name);

    const auto has = [&](std::string_view word) {
        return std::find(name.low.begin(), name.low.end(), word) != name.low.end();
    };
    const bool isNoGear = NoGearName().In(text);
    if (isOne("routine") || (name.Size() > 1 && name.low[1] == "routine") || (isOne("penitent") && has("armor")))
        return EffectModel::Gear;
    if ((isOne("conv") || isOne("cine")) && !isNoGear && !has("phantom"))
        return CorpseName().In(text) ? EffectModel::Corpse : EffectModel::Prop;
    const bool isOfClass = EffectClassOf(first) >= 0;
    if (!isOfClass && CorpseName().In(text) && !SurelyWorld().In(text))
        return EffectModel::Corpse;
    const auto isOfStore = [](const std::string& token) {
        return (token[0] == 's' || token[0] == 'u' || token[0] == 'a') && EffectSeasonOf(token) < 0 &&
               IsEffectStoreCode(token);
    };
    if (!isOfClass && !isNoGear && !isOne("emote") && !isOne("emotes") && !isOne("fxkit") && !isOne("ui") &&
        !isOne("vfx") && std::none_of(name.low.begin() + 1, name.low.end(), isOfStore) && GearName().In(text) &&
        !SurelyWorld().In(attached.Replace(low, "")))
        return EffectModel::Gear;
    if (!isOne("pig") && IsWorldName(text))
        return EffectModel::Piece;
    if (low == "npc_tyrantking_pipe")
        return EffectModel::Gear;
    if (person.Starts(low) && !isNoGear && low.find("deathmesh") == std::string::npos)
        return EffectModel::Person;
    return EffectModel::Effect;
}

std::string EffectPropTitle(const EffectVocabulary& words, std::string_view name) {
    const auto isScene = [&](std::string_view code) {
        return words.IsCode(code) || EffectWord::Is(code, EffectWord::kScene);
    };
    const bool ofScene = Lower(name.substr(0, 3)) == "igc";
    std::vector<std::string> title;
    const EffectTokens tokens(name);
    for (usize i = 0; i < tokens.Size(); ++i) {
        const std::string_view low = tokens.low[i];
        if (EffectWord::Is(low, EffectWord::kNoTitle) || EffectSeasonOf(low) >= 0 || IsPartWord(low) || isScene(low))
            continue;
        std::string_view token = tokens.raw[i];
        if (ofScene && low.size() > 6 && isScene(low.substr(0, 3)))
            token.remove_prefix(3);
        for (const std::string_view word : words.Cut(token)) {
            if (IsDigits(word) || word.size() < 2)
                continue;
            const std::string_view text = Unglued(Lower(word));
            title.emplace_back(text.empty() ? word : text);
        }
    }
    std::string out = words.Title(title);
    return out.empty() ? std::string(name) : out;
}

std::vector<std::string> EffectBareName(std::string_view name) {
    const std::string low = Lower(name);
    std::vector<std::string> out;
    for (const std::string_view part : SplitAt(low, "_"))
        if (!IsPartWord(part))
            out.emplace_back(part);
    return out;
}

EffectWholes::EffectWholes(const Records& records) {
    const auto models = records.All(SnoGroup::Appearance);
    std::vector<std::string> bare(models.size());
    InParallel(models.size(), [&](usize i) {
        if (records.OwnerOf(models[i].snoId) == Area::World)
            bare[i] = Join(EffectBareName(models[i].name), "_");
    });
    // The one with the shortest name is the whole; of equals, the last.
    std::unordered_map<std::string_view, usize> best;
    for (usize i = 0; i < models.size(); ++i)
        if (!bare[i].empty())
            if (const auto [it, fresh] = best.try_emplace(bare[i], i);
                !fresh && models[i].name.size() <= models[it->second].name.size())
                it->second = i;
    for (const auto& [name, i] : best)
        known_.emplace(name, models[i].snoId);
}

i32 EffectWholes::Of(std::string_view name) const {
    // What may stand behind the name of the whole: a number, a side.
    static const NamePattern end(
        R"(^(\d+|[a-z]|left|right|top|bottom|upper|lower|mid\w*|front|back|side|base|body|hand|head|glow|lid|core|)"
        R"(sunken|snow\w*|bloody|dusty|open\w*|clos\w*|\d\w|p\d|rt|lt|[a-z]\d*)$)");
    std::vector<std::string> bare = EffectBareName(name);
    for (int cut = 0; cut < 4 && bare.size() > 1; ++cut) {
        const std::string whole = Join(bare, "_");
        for (const std::string_view first : {"", "_01", "_a", "_01_a"})
            if (const auto it = known_.find(EffectText(whole, first)); it != known_.end())
                return it->second;
        if (!end.Starts(bare.back()))
            break;
        bare.pop_back();
    }
    return -1;
}

} // namespace whiteout::flakes::io::d4::smart

#endif // WDX_ENABLE_D4
