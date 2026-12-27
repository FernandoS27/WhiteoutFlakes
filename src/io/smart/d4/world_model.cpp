#if WDX_ENABLE_D4

#include "io/smart/d4/world_model.h"

#include "io/smart/name_pattern.h"

#include <algorithm>
#include <initializer_list>
#include <iterator>
#include <map>
#include <optional>

namespace whiteout::flakes::io::d4::smart::world {

namespace {

constexpr auto kAnyCase = NamePattern::Letters::AnyCase;
constexpr std::string_view kPlaceholders = "Placeholders", kTerrain = "Terrain";
constexpr std::string_view kRemesh = "_remesh";
/// A place has a model when this share of its copies stands there.
constexpr double kMostly = .6;

constexpr Path kSomeObject = {kObjects, "Other objects", ""}, kSomeRoom = {kBuildings, "Ready-made scenes", ""},
               kSomePart = {kBuildings, "Bases, edges and other parts", ""},
               kSomePlant = {kNature, "Plants", "Leaves and other plants"},
               kRoof = {kBuildings, "Roofs and ceilings", ""}, kWall = {kBuildings, "Walls", ""},
               kFloor = {kBuildings, "Floors and paving", ""},
               kHouse = {kBuildings, "Houses, huts and tents", ""},
               kStatue = {kObjects, "Statues and worship", "Statues"},
               kDeadAnimal = {kNature, "Animals", "Dead animals"},
               kCaveWall = {kNature, "Rocks and ground", "Cave walls and floors"},
               kDishes = {kObjects, "Kitchen and food", "Dishes and cutlery"},
               kFlesh = {kObjects, "Monster growths", "Flesh and growths"},
               kPlayerGrave = {kObjects, "Bodies and graves", "Headstones of players"};

/// What a piece of a set is when no word of it says more.
Path KindOfKit(const Path& kit) {
    static constexpr std::pair<std::string_view, Path> kKinds[] = {
        {"Ships", {kObjects, "Carts and boats", "Boats and ships"}},
        {"Menus and character screens", kSomeRoom},
        {"Films", kSomeObject},
        {"Lava cave", {kNature, "Rocks and ground", "Water and lava"}},
        {kCaves, {kNature, "Rocks and ground", "Rocks"}}};
    for (const std::string_view name : {kit.sub, kit.folder})
        for (const auto& [known, kind] : kKinds)
            if (known == name)
                return kind;
    return {};
}

/// The word for what a gizmo of each `eActorGizmoType` is.
struct GizmoWord {
    u8 gizmo;
    std::string_view word;
};
constexpr GizmoWord kGizmos[] = {
    {1, "chest"}, {2, "portal"}, {4, "waypoint"}, {9, "shrine"}, {11, "shrine"}, {18, "headstone"}, {19, "chest"},
    {23, "container"}, {24, "altar"}, {25, "stash"}, {33, "portal"}, {47, "portal"}, {56, "door"}, {57, "switch"},
    {58, "switch"}, {59, "gate"}, {60, "trap"}, {66, "portal"}, {70, "portal"}, {75, "portal"}, {85, "portal"},
    {87, "door"}, {88, "chest"}, {94, "carryable"}, {95, "receptacle"}, {96, "capturepoint"}, {106, "chest"},
    {107, "chair"}, {108, "portal"}};
/// A place where monsters or things appear.
constexpr u8 kSpawner = 28;

/// The region a LevelArea is in, by the words of its name.
std::string_view RegionOfArea(std::string_view area) {
    static constexpr std::array<std::string_view, 2> kZones[] = {
        {"frac", kFractured}, {"scos", kScosglen}, {"scosglen", kScosglen}, {"step", kSteppes},
        {"kehj", kKehjistan}, {"hawe", kHawezar}, {"naha", kNahantu}, {"skov", kSkovos},
        {"hell", kHell}, {"jakarta", "Tristram"}};
    const std::string low = Lower(area);
    for (const std::string_view word : SplitAt(low, "_"))
        for (const auto& [zone, region] : kZones)
            if (word == zone)
                return region;
    return {};
}

bool Has(std::string_view name, std::string_view part) {
    return name.find(part) != std::string_view::npos;
}
bool HasWord(std::span<const std::string> words, std::initializer_list<std::string_view> any) {
    return std::any_of(words.begin(), words.end(),
                       [&](const std::string& word) { return std::find(any.begin(), any.end(), word) != any.end(); });
}
bool IsRemesh(std::string_view low) {
    return low.ends_with(kRemesh);
}
std::string_view WithoutEnd(std::string_view s, usize count) {
    return s.substr(0, s.size() - count);
}

/// How a row's set or place is called in few words.
std::string_view ShortName(const Path& kit, const Path& place) {
    if (place)
        return place.sub;
    return kit.sub.empty() || kit.sub.starts_with("Shared") ? kit.folder : kit.sub;
}

/// The row's place among the regions, sets and peoples; none without one.
std::optional<Spot> SpotOfOrigin(const Path& kit, const Path& place, const Path& kind) {
    const bool building = kind.top == kBuildings;
    const std::string_view group = building ? kBuildings : kind.folder;
    const std::string_view fine = building || kind.sub.empty() ? kind.folder : kind.sub;
    if (const Path& whole = place ? place : kit; !whole.sub.empty())
        return Spot{whole, std::string(building ? fine : group)};
    if (!kit)
        return std::nullopt;
    return Spot{{kit.top, kit.folder, group}, std::string(fine)};
}

bool OfAnimal(std::span<const std::string> words) {
    return HasWord(words, {"animal", "carcass", "whale"}) ||
           std::any_of(words.begin(), words.end(), [](const std::string& word) {
               return Words::Get().KindOf(word).folder == kDeadAnimal.folder;
           });
}

/// The strongest plant @p words name, among equals the last.
Path PlantOf(std::span<const std::string> words) {
    const Word* best = nullptr;
    for (const std::string& each : words)
        if (const Word* word = Words::Get().Find(each); word && word->kind.folder == kSomePlant.folder)
            if (!best || word->strength >= best->strength)
                best = word;
    return best ? best->kind : kSomePlant;
}

/// @p kind, or the one that is meant where the words of @p thing mislead.
Path Corrected(Path kind, const Thing& thing, const Path& kit, std::string_view low) {
    static const NamePattern kBuilt("brick|wood|stucco|tomb"), kOfPeople("hu_|_human_|_prop_");
    const std::span<const std::string> words = thing.words;
    if (thing.kit.folder == kCaves && (kind == kWall || kind == kFloor || kind == kRoof) && !kBuilt.In(low))
        kind = kCaveWall;
    const bool gore = kind.sub == "Gore and body parts";
    if (kind.folder == "Bodies and graves" && (gore || kind.sub == "Bones and skulls") &&
        HasWord(words, {"baal", "inarius", "champion"}))
        kind = kStatue;
    else if ((gore || kind.sub == "Corpses") && OfAnimal(words))
        kind = kDeadAnimal;
    // `foliage` is the game's own word for a plant.
    if (Has(low, "foliage")) {
        const bool other = kind.top != kNature && kind.sub != "Farming" && kind.sub != "Gore and body parts" &&
                           kind.sub != "Webs and cocoons";
        if (other || (kind.folder != kSomePlant.folder && HasWord(words, {"plant"})))
            kind = PlantOf(words);
    }
    if (Has(low, "building") && HasWord(words, {"beehive"}))
        kind = kHouse;
    if (kind.folder == "Trims, reliefs and ornaments" && HasWord(words, {"plate"}) &&
        !HasWord(words, {"metal", "deco", "ornament", "hoist"}) && kOfPeople.In(low))
        kind = kDishes;
    if (kind.sub == "Food" && kit.sub == "Carcass")
        kind = kFlesh;
    if (kind.sub == "Cliffs" && (Has(low, "roof") || Has(low, "building")))
        kind = Has(low, "roof") ? kRoof : kWall;
    return kind;
}

/// The folder of @p kind; the parts of buildings have one for each set.
Path InKind(const Path& kind, const Path& kit) {
    return kind.top == kBuildings ? Path{kind.top, kind.folder, kit.folder} : kind;
}

/// How many letters @p utf8 is long.
usize Letters(std::string_view utf8) {
    return static_cast<usize>(std::count_if(utf8.begin(), utf8.end(), [](char c) { return (c & 0xC0) != 0x80; }));
}

/// The parts of a row's key, none of which has such a byte.
std::string KeyOf(std::initializer_list<std::string_view> parts) {
    return Join(std::span(parts.begin(), parts.size()), "\x1f");
}

} // namespace

ModelPlacer::ModelPlacer(const Records& records, std::span<const i32> models)
    : records_(records), models_(models.begin(), models.end()) {}

Placed ModelPlacer::Place(i32 model, std::string_view name, std::string_view low) const {
    const auto isScene = [&](std::string_view s) { return records_.Find(SnoGroup::Scene, s) != -1; };
    const bool square = low.starts_with("sanctuary_eastern");
    if (!square && !low.starts_with("tt_") && !isScene(low) &&
        !(IsRemesh(low) && isScene(WithoutEnd(low, kRemesh.size()))))
        return PlaceThing(model, name, low);
    Placed out = square ? PlaceSquare(model, name, low) : PlaceGround(name);
    out.states = ThingOf(name).states;
    return out;
}

Placed ModelPlacer::PlaceSquare(i32 model, std::string_view name, std::string_view low) const {
    static const NamePattern kSquare(R"([NS]\d+_[EW]\d+)");
    i32 base = model;
    if (IsRemesh(low))
        if (const i32 found = records_.Find(SnoGroup::Appearance, WithoutEnd(low, kRemesh.size()));
            models_.contains(found))
            base = found;
    const auto match = kSquare.Find(name);
    std::string square(match ? (*match)[0] : name);
    std::replace(square.begin(), square.end(), '_', ' ');

    std::vector<std::string_view> titles;
    Tally<std::string_view> regions;
    for (const i32 area : records_.AreasOf(records_.Find(SnoGroup::Scene, records_.Name(base)))) {
        const std::string_view areaName = records_.Name(area);
        if (const std::string_view region = RegionOfArea(areaName); !region.empty())
            regions.Add(region);
        const std::string_view title = records_.Title("LevelArea_", areaName);
        if (!title.empty() && std::find(titles.begin(), titles.end(), title) == titles.end())
            titles.push_back(title);
    }
    Placed out;
    out.as = Placed::As::Square;
    out.key = KeyOf({"square", std::to_string(base)});
    out.spots.push_back({{kTerrain, regions.Empty() ? "Sea and unnamed land" : regions.Most(), ""}, {}});
    if (titles.empty()) {
        out.title = "Square " + square;
        return out;
    }
    constexpr usize kNamed = 4;
    out.title = titles[0];
    titles[0] = square;
    out.note = Join(std::span(titles).first(std::min(titles.size(), kNamed)), "; ");
    return out;
}

Placed ModelPlacer::PlaceGround(std::string_view name) const {
    if (name.ends_with(kRemesh))
        name.remove_suffix(kRemesh.size());
    const GroundPiece piece = GroundPieceOf(name);
    Placed out;
    out.as = Placed::As::Ground;
    out.key = KeyOf({"ground", piece.set, piece.piece});
    const bool transition = piece.set == kTransitions;
    out.title = transition ? piece.piece : piece.piece.empty() ? piece.set : piece.set + ": " + piece.piece;
    out.title = Capital(out.title);
    const Path& kit = piece.kit;
    if (kit.top == kRegions)
        out.spots.push_back({{kTerrain, kit.folder, ""}, piece.set});
    else
        out.spots.push_back(
            {{kTerrain, "Dungeon ground", kit ? kit.folder : transition ? kTransitions : "Other scenes"},
             kit ? piece.set : std::string()});
    if (kit)
        out.spots.push_back({{kit.top, kit.folder, kit.sub.empty() ? "Ground" : kit.sub}, "Ground"});
    return out;
}

Placed ModelPlacer::PlaceThing(i32 model, std::string_view name, std::string_view low) const {
    static const NamePattern kCountAtEnd(R"([_ ]*(shadow|collision|(non|un)?walkable)?[_ ]*[a-z]?\d*$)");
    /// Each of these has a name of its own in the game.
    static const NamePattern kNamedEach("^(headstone_|harvestnode)", kAnyCase);
    static const NamePattern kPeople("^npc[fm]_|^posed_|prop_npc_", kAnyCase);
    static const NamePattern kNoPlace("generic|global");

    const Thing thing = ThingOf(name);
    Placed out;
    out.states = thing.states;
    const auto hide = [&](std::string_view why, std::string key) {
        out.as = Placed::As::Hidden;
        out.key = std::move(key);
        out.spots.push_back({{kPlaceholders, "", ""}, std::string(why)});
        out.title = name;
        return out;
    };
    if (!thing.hidden.empty())
        return hide(thing.hidden, KeyOf({"hidden", thing.hidden, kCountAtEnd.Replace(low, "")}));
    const Drawn drawn = DrawnBy(model);
    if (!drawn.gizmos.empty() && std::all_of(drawn.gizmos.begin(), drawn.gizmos.end(),
                                             [](u8 gizmo) { return gizmo == kSpawner; }))
        return hide("Markers and symbols", KeyOf({"spawner", low}));

    const std::optional<std::string> inGame = NameInGame(model);
    const bool namedEach = kNamedEach.In(name);
    bool byGame = false;
    Path kind = KindOf(thing, name, low, drawn, inGame, byGame);
    if (inGame && (byGame || namedEach))
        out.title = *inGame;
    const Path kit = thing.kit || thing.place || kNoPlace.Starts(low) ? thing.kit : MostlyIn(model);
    kind = Corrected(kind, thing, kit, low);

    if (kPeople.In(name)) {
        out.spots.push_back({{}, {}, Area::Creatures});
    } else if (thing.effect) {
        out.spots.push_back({{}, {}, Area::Effects});
    } else if (namedEach) {
        out.spots.push_back({low.starts_with("head") ? kPlayerGrave : InKind(kind, kit), {}});
    } else {
        out.spots.push_back({InKind(kind, kit), std::string(ShortName(kit, thing.place))});
        if (std::optional<Spot> origin = SpotOfOrigin(kit, thing.place, kind))
            out.spots.push_back(std::move(*origin));
    }

    if (out.title.empty() && kind.folder == kSomeRoom.folder)
        out.title = "Scene: " + Lower(TitleOf(thing.words));
    if (out.title.empty())
        out.title = TitleOf(thing.words, kind);
    if (out.title.empty()) {
        std::vector<std::string> words;
        for (const std::string_view part : PartsOf(name))
            words.push_back(Lower(part));
        out.title = TitleOf(words);
    }
    out.note = ShortName(kit, thing.place);

    std::string words;
    for (const std::string& word : thing.words) {
        words += Words::Get().Shown(word);
        words += ' ';
    }
    if (thing.words.empty())
        words = KeyOf({kind.top, kind.folder, kind.sub});
    out.key = KeyOf({"thing", kit.top, kit.folder, kit.sub, thing.place.folder, thing.place.sub,
                     namedEach ? low : std::string_view(words)});
    return out;
}

ModelPlacer::Drawn ModelPlacer::DrawnBy(i32 model) const {
    Drawn out;
    for (const u32 drawer : records_.Drawers(model)) {
        const ActorFact& fact = records_.Actors()[drawer].fact;
        if (fact.type == ActorKind::Gizmo)
            out.gizmos.push_back(fact.gizmo);
        out.foliage |= fact.type == ActorKind::Foliage;
    }
    return out;
}

Path ModelPlacer::KindOf(const Thing& thing, std::string_view name, std::string_view low, const Drawn& drawn,
                         const std::optional<std::string>& inGame, bool& byGame) const {
    /// Whole rooms and corners joined into one model.
    static const NamePattern kRoom("^(paperdoll|character_select)|_staging$", kAnyCase);
    static const NamePattern kFusedRoom(
        R"((kitchen|bedroom|stairway|library|interior|_main_|_props_|_vista_small|_vista_cluster|monsterwaves|)"
        R"(eventspace)(?=.*fused))",
        kAnyCase);
    static const NamePattern kNoRoom("shrine|realmwalker|props_(candle|wall)", kAnyCase);
    /// Under these a word is not sure enough, and others are heard.
    constexpr double kForGame = 1.6, kForRoom = 3.1, kForGizmo = 1.3;
    constexpr double kClearly = .3;

    Path kind = thing.kind;
    double strength = thing.strength;
    if (strength < kForGame && inGame && !Has(low, "seal")) {
        std::string text = "x_";
        std::copy_if(inGame->begin(), inGame->end(), std::back_inserter(text), [](char c) { return c != '\''; });
        if (const Thing said = ThingOf(text); said.strength >= strength + kClearly) {
            kind = said.kind;
            strength = said.strength;
            byGame = true;
        }
    }
    if (strength < kForRoom && (kRoom.In(name) || (Has(low, "fused") && kFusedRoom.In(name))) && !kNoRoom.In(name))
        return kSomeRoom;
    if (!kind)
        if (const Path ofKit = KindOfKit(thing.kit))
            return ofKit;
    if (!kind || strength < kForGizmo)
        for (const u8 gizmo : drawn.gizmos)
            for (const GizmoWord& known : kGizmos)
                if (known.gizmo == gizmo)
                    return Words::Get().KindOf(known.word);
    if (kind)
        return kind;
    return drawn.foliage || Has(low, "foliage") ? kSomePlant : Has(low, "building") ? kSomePart : kSomeObject;
}

std::optional<std::string> ModelPlacer::NameInGame(i32 model) const {
    static const NamePattern kNoName(R"(\{|\?\?|requires|opens |increased|:|\|)", kAnyCase);
    constexpr usize kLongest = 32;
    Tally<std::string> names;
    for (const u32 drawer : records_.Drawers(model)) {
        const std::string_view text = records_.ActorTitle(records_.Actors()[drawer].id);
        if (!text.empty() && Letters(text) < kLongest && !kNoName.In(text))
            names.Add(Tidy(text));
    }
    if (names.Empty())
        return std::nullopt;
    // The actor of the model's own name knows best.
    const std::string own(records_.Title("Actor_", records_.Name(model)));
    return !own.empty() && names.Of(own) != 0 ? own : names.Most();
}

Path ModelPlacer::MostlyIn(i32 model) const {
    /// Sets of menus and films, where anything may stand.
    static const NamePattern kStage(
        "IGC|S12_SH|Character_Select|PaperDoll|Portrait|Wardrobe|Social|Store|Collection|CL_|Blizz|TT_|Test", kAnyCase);
    std::map<std::pair<PlaceKind, std::string_view>, u32> places;
    const auto add = [&](i32 id) {
        for (const smart::Place& place : records_.PlacesOf(id))
            if (place.kind == PlaceKind::Zone || place.kind == PlaceKind::Tiles)
                places[{place.kind, place.name}] += place.count;
    };
    add(model);
    for (const u32 drawer : records_.Drawers(model))
        add(records_.Actors()[drawer].id);

    Tally<Path> paths, folders;
    for (const auto& [place, count] : places) {
        const auto& [placeKind, name] = place;
        if (placeKind == PlaceKind::Zone)
            paths.Add(name == "Hell" ? Path{kDungeons, kHell, ""} : Path{kRegions, name, ""}, count);
        else if (const Path kit = kStage.Starts(name) ? Path() : Words::Get().KitOf(name).path;
                 kit && kit.top != kSeasons)
            paths.Add(kit, count);
    }
    const double enough = kMostly * paths.Total();
    if (paths.Empty())
        return {};
    if (paths.MostCount() >= enough)
        return paths.Most();
    for (const auto& [path, count] : paths.All())
        folders.Add({path.top, path.folder, ""}, count);
    return folders.MostCount() >= enough ? folders.Most() : Path();
}

} // namespace whiteout::flakes::io::d4::smart::world

#endif // WDX_ENABLE_D4
