#if WDX_ENABLE_D4

// The textures: most are called like the model or the effect they are for, with
// what the map is at the end. The others go by the words of their names.

#include "io/smart/d4/d4_part.h"
#include "io/smart/name_pattern.h"

#include <algorithm>
#include <optional>
#include <unordered_map>

namespace whiteout::flakes::io::d4::smart {

namespace {

using Levels = std::vector<std::string>;
constexpr auto AnyCase = NamePattern::Letters::AnyCase;

struct Word {
    std::string_view word, name;
};

constexpr Word kWeapons[] = {
    {"twohandsword", "Two-handed swords"},
    {"twohandaxe", "Two-handed axes"},
    {"twohandmace", "Two-handed maces"},
    {"crossbow", "Crossbows"},
    {"bow", "Bows"},
    {"quarterstaff", "Quarterstaves"},
    {"staff", "Staves"},
    {"scythe", "Scythes"},
    {"polearm", "Polearms"},
    {"glaive", "Glaives"},
    {"sword", "Swords"},
    {"axe", "Axes"},
    {"mace", "Maces"},
    {"dagger", "Daggers"},
    {"wand", "Wands"},
    {"shield", "Shields"},
    {"focus", "Focuses"},
    {"totem", "Totems"},
    {"flail", "Flails"},
};
constexpr Word kClassWords[] = {
    {"barbarian", "bar"}, {"druid", "dru"},  {"necro", "nec"},   {"rogue", "rog"},
    {"sorc", "sor"},      {"spirit", "spi"}, {"paladin", "pal"}, {"warlock", "war"},
};
constexpr Word kRegions[] = {
    {"frac", "Fractured Peaks"}, {"scos", "Scosglen"}, {"step", "Dry Steppes"}, {"drys", "Dry Steppes"},
    {"kehj", "Kehjistan"},       {"hawe", "Hawezar"},  {"naha", "Nahantu"},     {"tega", "Nahantu"},
    {"aska", "Skovos"},          {"skov", "Skovos"},   {"amaz", "Skovos"},
};
/// Pictures of the shop.
constexpr Word kOffers[] = {
    {"trophy", "Mounts and trophies"},
    {"mount", "Mounts and trophies"},
    {"mnt", "Mounts and trophies"},
    {"portal", "Town portals"},
    {"emote", "Emotes"},
    {"marking", "Body markings"},
    {"companion", "Pets"},
    {"cmp", "Pets"},
    {"pet", "Pets"},
    {"accessor", "Accessories"},
    {"accprest", "Accessories"},
    {"addon", "Offers and collections"},
    {"promo", "Offers and collections"},
    {"collection", "Offers and collections"},
};
constexpr Word kMasks[] = {
    {"noise", "Noise"},       {"perlin", "Noise"},       {"voronoi", "Noise"}, {"gradient", "Gradients"},
    {"ramp", "Gradients"},    {"linear", "Gradients"},   {"dissolve", "Dissolves"}, {"mask", "Masks"},
    {"trail", "Trails"},      {"streak", "Trails"},
};
constexpr Word kSlots[] = {
    {"hlm", "helm"},  {"trs", "chest armor"}, {"glv", "gloves"}, {"leg", "legs"},
    {"bts", "boots"}, {"bod", "body"},  {"hed", "head"},   {"arm", "arms"},
};

bool Has(std::string_view s, std::string_view part) {
    return s.find(part) != std::string_view::npos;
}
template <usize N>
std::string_view NameIn(const Word (&words)[N], std::string_view s) {
    const auto it = std::find_if(std::begin(words), std::end(words), [&](const Word& w) { return Has(s, w.word); });
    return it == std::end(words) ? std::string_view() : it->name;
}

/// @brief A texture's name without what map it is, and which square of several.
std::string StemOf(std::string_view name) {
    static const NamePattern square(R"(([_ ]?(1\d{3})|[_ ]+)$)");
    static const NamePattern map(
        R"([_ ]?(normal|normals|color|color2|colorandheight|basecolor|albedo|diff|diffuse|rough|roughness|ao|occlusion|metal|metalness|metallic|emissive|emissivecolor|emissivemask|mask\d?|masks|dyemask|dyeramp|furmask|translucency|colorgradient|details|detailmask|alpha|opacity|clothmask|skinmask|comb|dissolvemask|fresnelmask|flowmap|height|spec|gloss|sss|thickness|curvature|orm|background\d?|noise\d?|gradient)$)",
        AnyCase);
    static const NamePattern shortMap(R"([_ ](alb|nrm|dif|spc|msk|col|nor|rgh)$)", AnyCase);
    static const NamePattern material(R"([_ ](mat|mtl|material)$)", AnyCase);
    for (int i = 0; i < 6; ++i) {
        auto found = square.Find(name);
        if (!found)
            found = map.Find(name);
        if (!found || found->Begin() < 3)
            break;
        name = name.substr(0, found->Begin());
    }
    return material.Replace(shortMap.Replace(name, ""), "");
}
/// `_mtl`, `_fur`: what a texture's name has more than its model's.
std::string WithoutPart(std::string_view name) {
    static const NamePattern part(R"([_ ](mtl|mat|material|tex|fx|vfx|fur|bdy|stor|hd|low|high|remesh|water)$)",
                                  AnyCase);
    return part.Replace(name, "");
}

std::string_view ClassIn(std::string_view lower) {
    static const NamePattern code(R"((?:^|_)(bar|dru|nec|rog|sor|spi|pal|war)(?=[_\d]|$))");
    if (const auto found = code.Find(lower))
        return ClassOfCode((*found)[1]);
    return ClassOfCode(NameIn(kClassWords, lower));
}

/// The rows of the models and effects by the names of their files.
class Known {
public:
    Known(const Records& records, std::span<const Row> rows) : rows_(rows) {
        const auto rankOf = [&](const Row& row) {
            const std::string& top = row.levels[0];
            return top == "Regions" || top == "Dungeons" || top == "Peoples and lairs" || top == "Seasons and events" ? 2
                   : top == "Placeholders"                                                                            ? 1
                                                                                                                      : 0;
        };
        const auto put = [&](i32 id, u32 row) {
            if (const std::string_view name = records.Name(id); !name.empty())
                byName_.try_emplace(Lower(name), row);
        };
        for (int rank = 0; rank < 3; ++rank)
            for (u32 i = 0; i < rows.size(); ++i)
                if (rankOf(rows[i]) == rank) {
                    if (records.GroupOf(rows[i].id) != SnoGroup::Actor)
                        put(rows[i].id, i);
                    for (const Row::Look& look : rows[i].looks)
                        if (records.GroupOf(look.id) != SnoGroup::Actor)
                            put(look.id, i);
                }
        for (u32 i = 0; i < rows.size(); ++i)
            for (const Row::Look& look : rows[i].looks)
                if (records.GroupOf(look.id) == SnoGroup::Actor)
                    put(look.id, i);
        names_.reserve(byName_.size());
        for (const auto& [name, row] : byName_)
            names_.push_back(name);
        std::sort(names_.begin(), names_.end());
    }

    struct Hit {
        const Row* row = nullptr;
        std::string name; ///< As much of the name as is known.
    };
    /// @brief The row called @p lower, or like as much of it as there is.
    Hit Find(std::string_view lower) const {
        static const NamePattern last(R"((?<=[a-z])\d+$|[_ ][^_ ]*$)");
        std::string name(lower);
        for (;;) {
            if (const auto it = byName_.find(name); it != byName_.end())
                return {&rows_[it->second], name};
            if (name.size() >= 9 && Has(name, "_")) {
                const std::string start = name + '_';
                const auto it = std::lower_bound(names_.begin(), names_.end(), start);
                if (it != names_.end() && it->starts_with(start))
                    return {&rows_[byName_.at(std::string(*it))], name};
            }
            std::string shorter = WithoutPart(name);
            if (shorter == name)
                shorter = last.Replace(name, "");
            if (shorter == name || shorter.size() < 6 || shorter.find_first_of("_ 0123456789") == std::string::npos)
                return {};
            name = std::move(shorter);
        }
    }

private:
    std::span<const Row> rows_;
    std::unordered_map<std::string, u32> byName_;
    std::vector<std::string_view> names_; ///< In order.
};

/// Where one goes, under Textures.
struct Spot {
    std::string key; ///< Textures of one key are one row.
    Levels levels;   ///< May have empty ones.
    std::string heading;
    std::string title; ///< Of the row it is for; empty for the name.
    bool guessed = false;
};

class Sorter {
public:
    Sorter(const Records& records, const EffectNames& effects, std::span<const Row> rows)
        : known_(records, rows), effects_(effects) {}

    Spot Of(const std::string& stem) const {
        const std::string lower = Lower(stem);
        Spot out;
        out.key = lower;
        if (!ByShape(stem, lower, out) && !ByName(stem, lower, out))
            ByWords(stem, lower, out);
        Levels& levels = out.levels;
        if (levels.empty())
            levels = {"Effects", "World", "Other scenery"};
        if (Has(lower, "algae") && levels[0] == "Buildings")
            levels = {"Plants", "Moss"};
        else if (out.guessed && IsWorldEffect(levels))
            levels = {"Other textures"};
        return out;
    }

private:
    static bool IsWorldEffect(const Levels& levels) {
        return levels.size() > 1 && levels[0] == "Effects" && levels[1] == "World";
    }

    /// A place among the models as one among the textures: a level less in front.
    static Levels Shifted(Levels levels) {
        const auto from = [&](usize first) { return Levels(levels.begin() + static_cast<isize>(first), levels.end()); };
        const std::string second = levels.size() > 1 ? levels[1] : std::string();
        if (levels[0] == "Items")
            return second == "Armor" || second == "Weapons" ? from(1) : levels;
        if (levels[0] == "Nature")
            return from(1);
        if (levels[0] == "Characters" && second == "Body parts") {
            const std::string part = levels.size() > 2 ? levels[2] : std::string();
            if (std::any_of(std::begin(kRegions), std::end(kRegions), [&](const Word& w) { return w.name == part; }))
                return {"Characters", "Townspeople", part};
            return {"Characters", part == "Named people" ? "Story characters" : "Bodies"};
        }
        if (levels[0] == "Classes")
            levels[0] = "Heroes";
        return levels;
    }

    static std::optional<Levels> World(std::string_view stem) {
        static const NamePattern no(
            R"((?<![a-z])(skin|body|bod|trs|hed|leg|hlm|glv|bts|eyes?|hair|head|smoke|flame|dissolve|gradient|noise|lightning|projectile|proj|trail|impact|burst|glow|aoe|wave|beam|swipe|flipbook|core)(?![a-z]))",
            AnyCase);
        static const NamePattern goats("goat[_ ]?path", AnyCase);
        static const NamePattern texture(
            R"([_ ]?(mat|mtl|material|map|skin|scroll|scrolling|cubemap|probe|tileable|tilable|trim|sheet|atlas)(?=[_\d ]|$))",
            AnyCase);
        if (no.In(stem))
            return {};
        const WorldName is = WorldOfName(texture.Replace(goats.Replace(stem, "Path"), ""));
        if (is.hidden || is.kind.empty())
            return {};
        const std::string broad = is.place.size() > 1 ? is.place[1] : std::string();
        const auto level = [&](usize i) { return i < is.kind.size() ? is.kind[i] : std::string(); };
        if (is.kind[0] == "Buildings")
            return Levels{is.kind[0], level(1), broad};
        return Levels{is.kind[0], level(1), level(2), broad};
    }

    std::optional<Levels> Effect(std::string_view stem, bool& guessed) const {
        const EffectNames::Place place = effects_.Of(stem);
        guessed = place.guessed;
        if (place.levels.empty() || (place.levels[0] != "Effects" && place.levels[0] != "Skills"))
            return {};
        Levels levels = place.levels;
        if (!place.heading.empty())
            levels.push_back(place.heading);
        NameLevelsAsAll(levels);
        return levels;
    }

    static Levels Interface(std::string_view lower) {
        const auto has = [&](std::string_view part) { return Has(lower, part); };
        const std::string weapon(NameIn(kWeapons, lower)), of(ClassIn(lower));
        static const NamePattern pass(R"(_bp_|battle_?pass)");
        if (has("emblem") || has("heraldry"))
            return {"Interface", "Emblems"};
        if (pass.In(lower))
            return {"Shop pictures", "Battle pass", !weapon.empty() ? "Weapons" : !of.empty() ? "Armor" : ""};
        if (has("bundle") || has("webimage") || has("storeui") || has("card_back")) {
            if (const std::string_view offer = NameIn(kOffers, lower); !offer.empty())
                return {"Shop pictures", std::string(offer)};
            if (!weapon.empty())
                return {"Shop pictures", "Weapons", weapon};
            if (has("armor") || has("amor") || !of.empty())
                return {"Shop pictures", "Armor", of};
            return {"Shop pictures"};
        }
        if (lower.starts_with("2dinv"))
            return {"Interface", "Inventory pictures", of};
        if (has("loadingscreen") || has("loadscreen"))
            return {"Interface", "Loading screens"};
        if (lower.starts_with("vfx") || has("_vfx"))
            return {"Interface", "Moving parts of menus"};
        static const struct {
            NamePattern words;
            const char* name;
        } kMenus[] = {
            {NamePattern("skill|talent|paragon|power|aspect|oath|spec"), "Skills and paragon"},
            {NamePattern("season|challenge|expansion|worldtier|warfront|warplan|_rl|journey"), "Seasons and challenges"},
            {NamePattern("tutorial|quest|map|sign"), "Map, quests and signs"},
            {NamePattern("inventory|tooltip|item|craft|occultist|currency|reliquar|cube|talisman|loot|vendor|stash|"
                         "gem|wardrobe"),
             "Items and trade"},
        };
        for (const auto& menu : kMenus)
            if (menu.words.In(lower))
                return {"Interface", menu.name};
        return {"Interface", "Frames and buttons"};
    }

    /// Maps, the interface, and what is no picture: told by how the name begins.
    bool ByShape(const std::string& stem, const std::string& lower, Spot& out) const {
        static const NamePattern worldMap(R"(zmap_(.*?)_?(\d+)_(\d+)$)");
        static const NamePattern maps(R"(^(mmaps?|fow|minimap)_?)", AnyCase);
        static const NamePattern isMap("^(mmap|fow|minimap)");
        static const NamePattern interface(
            R"(^2dui|^2dinv|^ui_|icons?$|_ui_|^cursor|^storeui|^loadscreen|^loadingscreen|^heraldry|webimage)");
        static const NamePattern movement(R"(^vat[_ ]|[_ ]vat([_ ]|$)|_(pos|rot|lookup)$|^vat$)");
        static const NamePattern colors(R"([_ ]lut\d*$|colorgrad)");
        static const NamePattern shapes("^(shape_|softblob|impactring|flash|ray_|glow)");
        static const NamePattern tests(
            "^(test|rendertest|ruler|default|solid|goldenimage|crayons|000|roughness_|translucency_|omni_|procgen|"
            "jman|grayscale)");
        if (lower.starts_with("zmap")) {
            std::string map = lower;
            if (const auto found = worldMap.FindAtStart(lower)) {
                map = (*found)[1];
                out.key = "zmap " + map + " column " + std::string((*found)[2]);
            } else
                out.key = "zmap " + lower;
            std::replace(map.begin(), map.end(), '_', ' ');
            out.levels = {"Maps", "World map", map};
        } else if (isMap.In(lower))
            out.levels = MapOf(maps.Replace(stem, ""), lower.starts_with("fow"));
        else if (interface.In(lower))
            out.levels = Interface(lower);
        else if (lower.starts_with("art_credits"))
            out.levels = {"Interface", "Credits"};
        else if (lower.starts_with("cookie"))
            out.levels = {"Effects", "Light shapes"};
        else if (movement.In(lower))
            out.levels = {"Placeholders"};
        else if (colors.In(lower))
            out.levels = {"Effects", "Shared masks and noise", "Color tables"};
        else if (shapes.In(lower))
            out.levels = {"Effects", "Shared masks and noise", "Shapes and glows"};
        else if (Has(lower, "splatter") && Has(lower, "decal") && !known_.Find(lower).row)
            out.levels = {"World objects", "Bodies and graves", "Gore and body parts"};
        else if (tests.In(lower))
            out.levels = {"Placeholders"};
        else
            return false;
        return true;
    }

    Levels MapOf(const std::string& ground, bool fog) const {
        const std::string kind = fog ? "Fog of war" : "Minimap";
        const auto hit = known_.Find(Lower(ground));
        Levels at{"Terrain", ""};
        if (hit.row && hit.row->levels[0] == "Terrain")
            at = hit.row->levels;
        else if (const Levels place = GroundOfName(ground); !place.empty())
            at = place[0] == "Regions" ? Levels{"Terrain", place[1]}
                                       : Levels{"Terrain", "Dungeon ground", place[1],
                                                place[2].starts_with("Shared") ? "" : place[2]};
        const auto level = [&](usize i) { return i < at.size() ? at[i] : std::string(); };
        if (level(1) == "Dungeon ground" && !fog)
            return {"Maps", kind + " of dungeons", level(2), level(3)};
        return {"Maps", kind, level(1), level(2)};
    }

    static bool IsOfClass(std::string_view stem) {
        static const NamePattern own(R"(^(vfx_?)?(barb|barbarian|druid|dru|necro|necromancer|nec|rogue|rog|sorc|sorcerer|sor|spiritborn|spir|spi|paladin|pala|pal|warlock|wrl|war)(?=[_A-Z]))");
        return own.In(stem);
    }
    static std::optional<NamePattern::Match> Gear(std::string_view lower) {
        static const NamePattern gear(R"(^(bar|dru|nec|rog|sor|spi|pal|war)([mf])_([a-z]+\d+)_?([a-z]{3})?)");
        return gear.Find(lower);
    }

    /// With the name of a model or an effect, or one that begins like it.
    bool ByName(const std::string& stem, const std::string& lower, Spot& out) const {
        const Known::Hit hit = known_.Find(lower);
        if (!hit.row)
            return false;
        const Row& row = *hit.row;
        const Levels& at = row.levels;
        const bool whole = hit.name == lower;
        const auto gear = Gear(lower);
        if (at[0] == "Items" && at.size() > 1 && at[1] == "Armor" && gear) {
            // Both genders of one slot of an outfit.
            out.levels = Shifted(at);
            out.key = std::to_string(row.id) + '/' + std::string((*gear)[4]);
            out.heading = out.title = row.title;
            return true;
        }
        const bool ofWorld = at[0] == "World objects" || at[0] == "Buildings" || at[0] == "Nature";
        if (static_cast<double>(hit.name.size()) < static_cast<double>(lower.size()) * .55 ||
            (ofWorld && !whole && IsOfClass(stem)))
            return false;
        out.levels = Shifted(at);
        (whole ? out.title : out.heading) = row.title;
        const bool close = WithoutPart(lower) == hit.name;
        if (at[0] == "Terrain" || close)
            out.key = hit.name;
        // Its own words say more than a neighbour's.
        if (!whole && !close && (out.levels[0] == "World objects" || out.levels[0] == "Buildings"))
            if (auto place = World(stem)) {
                out.levels = Shifted(std::move(*place));
                out.heading.clear();
            }
        return true;
    }

    void ByWords(const std::string& stem, const std::string& lower, Spot& out) const {
        static const NamePattern body("^(bodymarking|makeup|tattoo|eye|hair|beard|skin|teeth|lash|jwl)");
        static const NamePattern marks("body|make|tat");
        static const NamePattern people("^(npc|lil_|kayla|magnus|taisa|yorin)");
        static const NamePattern ofPeople("body|head|hair|skin|face|eye|cloth|arm|hand|teeth|torso|leg|robe|cape|hood");
        static const NamePattern effect(
            R"(^fxkit|^fxscalar|^vfx|^weathervfx|^legendary_|^postfx|^igc.*vfx|^fx_|^vat|_vat_|^ramp|^noise|_pos$|_rot$|^g_|^gradient|^particle|^mask|^flow|^environmentvfx|^generic|^global|^smoke|^fire|^lightning|^circularlightning|^portal|^igcvfx)");
        static const NamePattern ofWorld("prop|build|terrain|decal|ground|wall|floor|rock|boat|ship|hull|grate");
        static const NamePattern ofEffect(
            "smoke|flame|fire|dissolve|gradient|noise|lightning|projectile|proj|trail|impact|burst|glow|aoe|wave|beam|"
            "swipe|core|buff|cast|warn|fx");
        Levels& levels = out.levels;
        if (const auto gear = Gear(lower)) {
            levels = {"Armor", std::string(ClassOfCode((*gear)[1]))};
            return;
        }
        if (Has(lower, "bodymarking") || body.In(lower)) {
            levels = {"Heroes", marks.In(lower)              ? "Body markings"
                                : lower.starts_with("jwl") ? "Jewelry"
                                                             : "Eyes, skin and hair"};
            return;
        }
        if (lower.starts_with("mnt_")) {
            if (Has(lower, "trophy") || Has(lower, "tpy"))
                levels = {"Items", "Mount gear", "Trophies"};
            else
                levels = {"Mounts", Has(lower, "_cat") ? "Cats" : Has(lower, "chimera") ? "Chimeras" : "Horses"};
            return;
        }
        if (people.In(lower)) {
            const auto region = std::find_if(std::begin(kRegions), std::end(kRegions),
                                             [&](const Word& w) { return Has(lower, '_' + std::string(w.word)); });
            levels = region == std::end(kRegions) ? Levels{"Characters", "Story characters"}
                                                  : Levels{"Characters", "Townspeople", std::string(region->name)};
            return;
        }
        if (lower.starts_with("igc") && ofPeople.In(lower)) {
            levels = {"Characters", "Story characters"};
            return;
        }
        bool guessed = false, byEffect = false;
        const auto take = [&](std::optional<Levels> place) {
            if (place)
                levels = std::move(*place);
            return place.has_value();
        };
        if (effect.In(lower) || IsOfClass(stem))
            byEffect = take(Effect(stem, guessed));
        if (levels.empty())
            if (const auto family = FamilyOfName(stem); !family[0].empty() && !ofWorld.In(lower))
                if (!ofEffect.In(lower) || !take(Effect(stem, guessed)))
                    levels = {"Monsters", std::string(family[1]), std::string(family[0])};
        if (levels.empty() && take(World(stem)))
            levels = Shifted(std::move(levels));
        if (levels.empty()) {
            byEffect = take(Effect(stem, guessed));
            out.guessed = !byEffect || guessed ||
                          (IsWorldEffect(levels) &&
                           (levels.size() < 3 || levels[2] == "Anywhere" || levels[2] == "Other scenery"));
        }
        if (byEffect || out.guessed)
            Masks(lower, out);
    }

    /// Pictures no one looks at by themselves: noise, ramps and masks.
    static void Masks(const std::string& lower, Spot& out) {
        static const NamePattern any(
            R"(noise|mask|gradient|ramp|flare|dissolve|uvdist|radial|linear|caustic|grunge|damage\d|fiber|swirl|trail|warp|voronoi|perlin|streak|softround|glyph|ring|circle)");
        if (!IsWorldEffect(out.levels) || !any.In(lower))
            return;
        out.levels = {"Effects", "Shared masks and noise", std::string(NameIn(kMasks, lower))};
        out.guessed = false;
    }

    Known known_;
    const EffectNames& effects_;
};

} // namespace

void SortTextures(const Records& records, const EffectNames& effects, std::span<const Row> merged,
                  std::vector<Row>& out) {
    const auto textures = records.All(SnoGroup::Texture);
    std::vector<std::string> stems(textures.size());
    InParallel(textures.size(), [&](usize i) { stems[i] = StemOf(textures[i].name); });
    std::unordered_map<std::string_view, u32> placeOf;
    std::vector<const std::string*> each;
    for (const std::string& stem : stems)
        if (placeOf.try_emplace(stem, static_cast<u32>(each.size())).second)
            each.push_back(&stem);
    const Sorter sorter(records, effects, merged);
    std::vector<Spot> places(each.size());
    InParallel(each.size(), [&](usize i) { places[i] = sorter.Of(*each[i]); });

    static const NamePattern gaps("[_ ]+"), slot("_(hlm|trs|glv|leg|bts|bod|hed|arm)$", AnyCase);
    std::unordered_map<std::string_view, u32> rowOf;
    for (usize i = 0; i < textures.size(); ++i) {
        const Spot& place = places[placeOf.at(stems[i])];
        const auto [it, fresh] = rowOf.try_emplace(place.key, static_cast<u32>(out.size()));
        if (!fresh) {
            out[it->second].looks.push_back({textures[i].snoId, {}});
            continue;
        }
        Row& row = out.emplace_back();
        row.id = textures[i].snoId;
        row.title = !place.title.empty() ? place.title : Tidy(gaps.Replace(stems[i], " "));
        if (const auto found = slot.Find(stems[i]); found && !place.title.empty())
            row.title += ", " + std::string(NameIn(kSlots, Lower((*found)[1])));
        if (place.levels[0] == "Placeholders") {
            row.levels = {"Placeholders"};
            row.heading = "Helper pictures";
            continue;
        }
        row.levels = {"Textures"};
        row.levels.insert(row.levels.end(), place.levels.begin(), place.levels.end());
        if (!place.heading.empty())
            row.levels.push_back(place.heading);
    }
}

} // namespace whiteout::flakes::io::d4::smart

#endif // WDX_ENABLE_D4
