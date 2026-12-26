#include "io/smart/wow/wow_part.h"

#include "io/name_filter.h" // LowerAscii
#include "io/progress.h"
#include "io/smart/wow/word_cutter.h"
#include "io/smart/wow/world_places.h"
#include "io/smart/wow/world_tables.h"
#include "io/smart/wow/world_words.h"

#include <algorithm>
#include <charconv>
#include <deque>
#include <initializer_list>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace whiteout::flakes::io::wow::smart {

namespace {

constexpr u32 kNoExpansion = 0xFFFFFFFFu;
/// A row of more files than this is parted: thirty kinds of tile are no variants.
constexpr usize kMostLooks = 16;
/// A real name says what a row is only while the row is about one thing.
constexpr usize kNamedLooks = 4;
/// A model with more names than this is a stand-in for anything.
constexpr usize kMostNames = 20;

/// Files that are not there to be looked at, by why.
enum class Hidden : u8 { No, Deleted, Unused, Blockout, Collision, Test, Scale, Camera, Placeholder };
constexpr std::string_view kHiddenNames[] = {
    "",      "Deleted (cubes)",   "Marked as unused", "Blockouts",    "Collision and blockers",
    "Tests", "Scale and measure", "Camera shakes",    "Placeholders",
};

struct Token {
    std::string_view text;
    const KnownWord* word = nullptr;
    WordRole role = WordRole::None;

    bool IsName() const {
        return role == WordRole::None;
    }
};

/// What a folder says of all models in it.
struct Folder {
    std::vector<std::string_view> parts; ///< Outermost first, without `world`.
    std::vector<std::string_view> words; ///< Of the parts that may name a thing.
    u32 expansion = kNoExpansion;
    Hidden hidden = Hidden::No;
    u16 kind = 0, building = 0;
    bool dungeon = false, clutter = false, effects = false, housing = false, node = false, activated = false;

    bool Has(std::string_view part) const {
        return std::find(parts.begin(), parts.end(), part) != parts.end();
    }
};

struct Thing {
    const Model* model = nullptr;
    const WorldTables::Decor* decor = nullptr;
    const Place* place = nullptr;
    std::string_view stem;
    u32 expansion = 0;
    u32 firstToken = 0, tokenCount = 0;
    u16 kind = 0; ///< Of a building one of its own list.
    u8 clutter = 0;
    Hidden hidden = Hidden::No;
    bool housing = false;
    bool numbered = false; ///< The file has an id for a name.
    std::string count;     ///< What only counts: `02`, `b01`, `01-3`.
    std::string letters;   ///< Those of it.
    u64 lastNumber = 0;
    u32 states = 0, details = 0;
};

// ---- Names of files ----------------------------------------------------------

bool IsDigit(char c) {
    return c >= '0' && c <= '9';
}
bool IsLetter(char c) {
    return c >= 'a' && c <= 'z';
}
usize CountDigits(std::string_view text) {
    return std::min(text.find_first_not_of("0123456789"), text.size());
}
usize CountLetters(std::string_view text) {
    return static_cast<usize>(std::find_if_not(text.begin(), text.end(), IsLetter) - text.begin());
}
template <usize N>
bool HasAny(std::string_view text, const std::string_view (&words)[N]) {
    return std::any_of(std::begin(words), std::end(words),
                       [&](std::string_view word) { return text.find(word) != std::string_view::npos; });
}
template <usize N>
bool IsAny(std::string_view text, const std::string_view (&words)[N]) {
    return std::find(std::begin(words), std::end(words), text) != std::end(words);
}

/// `8hu_kultiras_crate01`: the code before the name, whose number is the expansion's
/// plus one. Some have a `leg_` after it.
struct CodedStem {
    std::string_view code; ///< `8hu`; empty when there is none.
    std::string_view rest;
    u32 expansion = kNoExpansion;

    explicit CodedStem(std::string_view stem) {
        rest = stem;
        const usize digits = CountDigits(stem);
        if (digits == 0 || digits > 2)
            return;
        const std::string_view after = stem.substr(digits);
        const usize letters = CountLetters(after);
        if (letters < 2 || (letters == 2 && !after.substr(2).starts_with('_')))
            return;
        u32 number = 0;
        std::from_chars(stem.data(), stem.data() + digits, number);
        if (number >= 6 && number <= kExpansions)
            expansion = number - 1;
        if (letters <= 4 && after.substr(letters).starts_with('_')) {
            code = stem.substr(0, digits + letters);
            rest = after.substr(letters + 1);
            if (rest.starts_with("leg_"))
                rest.remove_prefix(4);
        }
    }
};

/// Whether @p stem is an id, `6234562` or `unk_exp11_6234562`.
bool IsNumbered(std::string_view stem) {
    if (stem.starts_with("unk_exp"))
        stem = stem.substr(std::min(stem.rfind('_') + 1, stem.size()));
    return !stem.empty() && CountDigits(stem) == stem.size();
}

/// @brief Whether @p stem is of a thing that only stops the player, `wall_collision_box01`.
///        A `_nocollision` file is one to see, and a `_collision_center` a table.
bool IsBlocker(std::string_view stem) {
    static constexpr std::string_view kAnywhere[] = {"invisible", "pathblocker", "_invis"};
    static constexpr std::string_view kShapes[] = {"shell", "plane", "wall", "slanted"};
    if (HasAny(stem, kAnywhere) || stem.starts_with("collision"))
        return true;
    for (usize at = stem.find("_col"); at != std::string_view::npos; at = stem.find("_col", at + 1)) {
        std::string_view tail = stem.substr(at + 1);
        const bool whole = tail.starts_with("collision");
        tail.remove_prefix(whole ? 9 : 3);
        // `collisions`, but `collisionshell`.
        if (whole && tail.starts_with('s') && (tail.size() == 1 || !IsLetter(tail[1])))
            tail.remove_prefix(1);
        if (tail.find_first_not_of("0123456789x_") == std::string_view::npos)
            return !stem.substr(0, at).ends_with("no");
        if (tail.starts_with('_'))
            tail.remove_prefix(1);
        if (whole && std::any_of(std::begin(kShapes), std::end(kShapes),
                                 [&](std::string_view shape) { return tail.starts_with(shape); }))
            return true;
    }
    return false;
}

bool IsTest(std::string_view stem) {
    static constexpr std::string_view kAnywhere[] = {"testlarge", "testmedium", "testsmall", "warbandtest",
                                                     "soundroom"};
    if (HasAny(stem, kAnywhere) || stem.starts_with("test"))
        return true;
    // A word of its own; `contest` is none.
    for (usize at = stem.find("test"); at != std::string_view::npos; at = stem.find("test", at + 1)) {
        const std::string_view before = stem.substr(0, at), after = stem.substr(at + 4);
        if ((before.ends_with('_') || before == "art" || before.ends_with("_art")) &&
            (after.empty() || after.front() == '_' || IsDigit(after.front())))
            return true;
    }
    return false;
}

bool IsMeasure(std::string_view stem) {
    static constexpr std::string_view kAnywhere[] = {"scale_obj", "scaleobj", "radiusdisc"};
    if (HasAny(stem, kAnywhere) || stem.starts_with("scale"))
        return true;
    for (usize at = stem.find("yd"); at != std::string_view::npos; at = stem.find("yd", at + 1))
        if (at > 0 && IsDigit(stem[at - 1]))
            return true;
    return false;
}

Hidden HiddenByStem(std::string_view stem) {
    static constexpr std::string_view kUnused[] = {"donotuse", "dontuse"};
    static constexpr std::string_view kBlockout[] = {"blockout", "_blockin", "greybox"};
    static constexpr std::string_view kStandIn[] = {"placeholder", "encrypted"};
    if (stem.find("deleteme") != std::string_view::npos)
        return Hidden::Deleted;
    if (HasAny(stem, kUnused))
        return Hidden::Unused;
    if (HasAny(stem, kBlockout))
        return Hidden::Blockout;
    if (IsBlocker(stem))
        return Hidden::Collision;
    if (IsTest(stem))
        return Hidden::Test;
    if (IsMeasure(stem))
        return Hidden::Scale;
    if (stem.find("camerashake") != std::string_view::npos)
        return Hidden::Camera;
    if (HasAny(stem, kStandIn) || stem.ends_with("_temp"))
        return Hidden::Placeholder;
    return Hidden::No;
}

Hidden HiddenByFolder(std::string_view part) {
    if (part.starts_with("deleteme"))
        return Hidden::Deleted;
    if (part == "blockout" || part == "blockouts")
        return Hidden::Blockout;
    if (part == "test" || part == "arttest")
        return Hidden::Test;
    if (part == "collision" || part == "collisions")
        return Hidden::Collision;
    return Hidden::No;
}

/// The expansion of the continent or land a folder is called after.
u32 ExpansionOfLand(std::string_view part) {
    struct Land {
        std::string_view name;
        u32 expansion;
    };
    static constexpr Land kLands[] = {
        {"azeroth", 0},     {"kalimdor", 0},  {"khazmodan", 0},   {"lordaeron", 0},   {"lorderon", 0},
        {"outland", 1},     {"northrend", 2}, {"cataclysm", 3},   {"blackrockv2", 3}, {"blackwingv2", 3},
        {"pandaria", 4},    {"hozu", 4},      {"mantid", 4},      {"jinyu", 4},       {"draenor", 5},
        {"brokenisles", 6}, {"argus", 6},     {"zuldazar", 7},    {"kultiras", 7},    {"nazjatar", 7},
        {"solesanaksu", 8},
    };
    for (const Land& land : kLands)
        if (land.name == part)
            return land.expansion;
    return kNoExpansion;
}

// ---- Ground clutter ------------------------------------------------------------

constexpr std::string_view kClutterNames[] = {
    "",      "Grass",     "Bushes and shrubs", "Flowers",      "Rocks",
    "Mushrooms", "Bones and shells", "Water plants", "Other clutter",
};
constexpr u8 kOtherClutter = static_cast<u8>(std::size(kClutterNames) - 1);

/// The clutter is few kinds; those of the other props that it has stand for them.
u8 ClutterOfKind(std::string_view kind) {
    struct Same {
        std::string_view kind;
        u8 clutter;
    };
    static constexpr Same kSame[] = {
        {"Grass and ferns", 1}, {"Bushes", 2},    {"Vines and moss", 2}, {"Flowers", 3},      {"Rocks", 4},
        {"Crystals", 4},        {"Mushrooms", 5}, {"Bones", 6},          {"Water plants", 7}, {"Dead wood", 8},
    };
    for (const Same& same : kSame)
        if (same.kind == kind)
            return same.clutter;
    return 0;
}

/// @brief The clutter of a short name: `elwgra01`, a zone in three letters and a
///        thing in three.
u8 ClutterOfShortName(std::string_view stem) {
    struct Short {
        std::string_view thing;
        u8 clutter;
    };
    static constexpr Short kShort[] = {
        {"gra", 1}, {"grs", 1}, {"wee", 1}, {"fer", 1}, {"bus", 2}, {"bsh", 2}, {"shr", 2}, {"bra", 2}, {"tho", 2},
        {"flo", 3}, {"flw", 3}, {"roc", 4}, {"sto", 4}, {"mus", 5}, {"bon", 6}, {"she", 6}, {"shl", 6}, {"lea", 8},
    };
    stem.remove_prefix(std::min<usize>(CountDigits(stem), 2));
    const auto onlyCounts = [](std::string_view tail) {
        const usize letters = CountLetters(tail);
        const std::string_view rest = tail.substr(letters);
        const std::string_view after = rest.substr(CountDigits(rest));
        return letters <= 3 && after.size() <= 1 && CountLetters(after) == after.size();
    };
    for (usize at = 2; at <= 5 && at + 3 <= stem.size(); ++at)
        for (const Short& each : kShort)
            if (stem.substr(at, 3) == each.thing && onlyCounts(stem.substr(at + 3)))
                return each.clutter;
    return 0;
}

// ---- The sorter ------------------------------------------------------------------

/// Whether a place of this sort is meant wherever its name turns up. A zone's is
/// a common word too often.
bool IsMeantAnywhere(const Place& place) {
    return place.sort != PlaceSort::Zone && place.sort != PlaceSort::Dungeon && place.sort != PlaceSort::Nothing;
}

/// The piece of a room, by the words of its file: no table says it.
std::string_view RoomPart(std::string_view stem) {
    struct Piece {
        std::string_view word, name;
    };
    static constexpr Piece kPieces[] = {
        {"doorway", "Doorways"}, {"cosmetic", "Decoration"}, {"wall", "Walls"},     {"floor", "Floors"},
        {"ceiling", "Ceilings"}, {"stair", "Stairs"},        {"pillar", "Pillars"},
    };
    for (const Piece& piece : kPieces)
        if (stem.find(piece.word) != std::string_view::npos)
            return piece.name;
    return "Other parts";
}

void AppendTitleWord(std::string& title, std::string_view words) {
    static constexpr std::string_view kSmall[] = {"of", "the", "and", "with", "for", "in", "a"};
    while (!words.empty()) {
        const usize end = std::min(words.find(' '), words.size());
        const std::string_view word = words.substr(0, end);
        words.remove_prefix(std::min(end + 1, words.size()));
        if (word.empty())
            continue;
        if (!title.empty())
            title += ' ';
        const usize at = title.size();
        title += word;
        if (IsLetter(title[at]) && (at == 0 || !IsAny(word, kSmall)))
            title[at] = static_cast<char>(title[at] - 'a' + 'A');
    }
}

class WorldSorter {
public:
    explicit WorldSorter(Part& part) : part_(part), places_(part.journal, part.names) {}

    void Run() {
        const std::vector<const Model*> models = Mine();
        if (models.empty())
            return;
        std::unordered_set<u32> ids;
        for (const Model* model : models)
            ids.insert(model->id);
        tables_.Load(part_, ids);
        if (part_.progress.Cancelled())
            return;
        things_.reserve(models.size());
        for (const Model* model : models)
            Read(*model);
        if (part_.progress.Cancelled())
            return;
        for (std::vector<u32>& together : Together())
            Divide(std::move(together), 0);
    }

private:
    /// The models of the world that no part before this one has.
    std::vector<const Model*> Mine() const {
        static constexpr std::string_view kRoots[] = {"world/", "models/world/", "dungeons/", "housing/", "interiors/"};
        std::vector<const Model*> out;
        for (const Model& model : part_.models.All())
            if (std::any_of(std::begin(kRoots), std::end(kRoots),
                            [&](std::string_view root) { return model.path.starts_with(root); }) &&
                !IsEffectOfWorld(model) && !part_.rows.Has(model.file))
                out.push_back(&model);
        return out;
    }

    // -- Reading a name --

    const Folder& FolderOf(std::string_view path) {
        const auto [it, fresh] = folders_.try_emplace(path);
        Folder& folder = it->second;
        if (!fresh)
            return folder;
        for (usize at = path.find('/'); at != std::string_view::npos;) {
            const usize end = path.find('/', at + 1);
            folder.parts.push_back(path.substr(at + 1, end == std::string_view::npos ? end : end - at - 1));
            at = end;
        }
        for (usize i = 0; i < folder.parts.size(); ++i) {
            const std::string_view part = folder.parts[i];
            if (folder.expansion == kNoExpansion)
                folder.expansion = ExpansionOfPart(part, i);
            if (folder.hidden == Hidden::No)
                folder.hidden = HiddenByFolder(part);
            folder.dungeon |= part == "dungeon";
            folder.clutter |= part.starts_with("detail");
            folder.effects |= part == "fx";
            folder.housing |= part == "playerhousing" || part == "housing";
            folder.node |= part == "tradeskillnodes";
            folder.activated |= part == "skillactivated";
            if (i >= 2)
                ReadFolderWords(part, folder);
        }
        if (path.starts_with("world/scale"))
            folder.hidden = Hidden::Scale;
        folder.housing |= path.starts_with("housing");
        return folder;
    }

    void ReadFolderWords(std::string_view part, Folder& folder) {
        Strongest best{.kindStrength = 2, .buildingStrength = 2};
        for (const std::string_view run : RunsOf(part))
            if (!IsDigit(run.front()))
                for (const WorldWords::Piece& piece : words_.Cut(run)) {
                    folder.words.push_back(piece.text);
                    if (piece.word)
                        best.Hear(*piece.word);
                }
        if (places_.IsPlaceWord(part) || places_.IsDungeonWord(part))
            return;
        folder.kind = best.kind ? best.kind : folder.kind;
        folder.building = best.building ? best.building : folder.building;
    }

    static u32 ExpansionOfPart(std::string_view part, usize depth) {
        for (const std::string_view before : {"expansion", "unk_exp"})
            if (part.starts_with(before) && part.size() >= before.size() + 2) {
                u32 number = kNoExpansion;
                const char* digits = part.data() + before.size();
                std::from_chars(digits, digits + 2, number);
                if (number < kExpansions)
                    return number;
            }
        return depth < 3 ? ExpansionOfLand(part) : kNoExpansion;
    }

    /// Of several words the strongest says what a thing is, of equals the last: a
    /// `wall_lantern` is a lantern, a `rock_wall` a wall.
    struct Strongest {
        u16 kind = 0, building = 0;
        u8 kindStrength = 0, buildingStrength = 0;

        void Hear(const KnownWord& word) {
            if (word.kind && word.kindStrength >= kindStrength) {
                kind = word.kind;
                kindStrength = word.kindStrength;
            }
            if (word.building && word.buildingStrength >= buildingStrength) {
                building = word.building;
                buildingStrength = word.buildingStrength;
            }
        }
    };

    void Read(const Model& model) {
        Thing thing;
        thing.model = &model;
        thing.stem = model.Stem();
        thing.numbered = IsNumbered(thing.stem);
        const std::string_view path = model.path;
        const Folder& folder = FolderOf(path.substr(0, path.rfind('/')));
        if (const auto decor = tables_.decor.find(model.id); decor != tables_.decor.end())
            thing.decor = &decor->second;
        // The catalogue knows some of those without a name.
        if (thing.numbered && thing.decor && !thing.decor->name.empty())
            thing.stem = Slug(thing.decor->name);
        const CodedStem coded(thing.stem);
        const u32 expansion = coded.expansion != kNoExpansion ? coded.expansion : folder.expansion;
        thing.hidden = folder.hidden != Hidden::No ? folder.hidden
                       : thing.numbered            ? Hidden::No
                                                   : HiddenByStem(thing.stem);
        thing.housing = folder.housing;
        std::string_view rest = coded.rest;
        thing.place = PlaceOf(thing, coded, folder, expansion, rest);
        thing.expansion = expansion != kNoExpansion ? expansion : Dated(thing);
        ReadTokens(thing, rest);
        ReadKind(thing, folder);
        things_.push_back(std::move(thing));
    }

    u32 Dated(const Thing& thing) const {
        // The ids do not part the first three games, but the folders do: what the second
        // and the third brought has one of its own.
        const u32 dated = ExpansionOfFile(thing.model->id);
        const Place* place = thing.place;
        if (place && (place->sort == PlaceSort::Zone || place->sort == PlaceSort::City ||
                      place->sort == PlaceSort::Dungeon) &&
            (dated > 2 || place->expansion <= 2)) // Else the file is older than the place.
            return place->expansion;
        return dated <= 2 ? 0 : dated;
    }

    const Place* PlaceOf(const Thing& thing, const CodedStem& coded, const Folder& folder, u32 expansion,
                         std::string_view& rest) {
        const auto any = [](const Place&) { return true; };
        const bool known = expansion != kNoExpansion;
        if (coded.code.ends_with("du") && known) {
            const std::string_view word = rest.substr(0, CountLetters(rest));
            const usize second = rest.find('_', std::min(word.size() + 1, rest.size()));
            const Place* place =
                second == std::string_view::npos ? nullptr : places_.DungeonOf(rest.substr(0, second), expansion);
            for (const std::string_view each : {word, word.substr(0, word.size() - (word.ends_with('s') ? 1 : 0))})
                place = place ? place : places_.DungeonOf(each, expansion);
            if (places_.FirstDungeon(word, any)) {
                // The dungeon's name is no part of the thing's: a `darkwellraid` has no well.
                const usize end = word.size() + CountDigits(rest.substr(word.size()));
                const std::string_view tail = rest.substr(end);
                if (tail.starts_with('_') && std::any_of(tail.begin(), tail.end(), IsLetter))
                    rest.remove_prefix(end + 1);
            }
            if (place)
                return place;
        }
        if (!coded.code.empty()) {
            if (const Place* place = places_.Of(coded.code, expansion))
                return place;
        } else if (known && !thing.stem.empty() && IsDigit(thing.stem.front())) {
            // Clutter has no break after its code: `7vsgrass`.
            const usize digits = CountDigits(thing.stem);
            for (const usize letters : {usize{3}, usize{2}})
                if (CountLetters(thing.stem.substr(digits)) > letters)
                    if (const Place* place = places_.Of(thing.stem.substr(0, digits + letters), expansion)) {
                        rest = thing.stem.substr(digits + letters);
                        return place;
                    }
        }
        const auto inner = [&](auto&& find) -> const Place* {
            for (auto part = folder.parts.rbegin(); part != folder.parts.rend(); ++part)
                if (const Place* place = find(*part))
                    return place;
            return nullptr;
        };
        if (folder.dungeon)
            if (const Place* place = inner([&](std::string_view part) {
                    const Place* own = places_.DungeonOf(part, expansion);
                    return own ? own : places_.FirstDungeon(part, any);
                }))
                return place;
        if (const Place* place = inner([&](std::string_view part) { return places_.Of(part, expansion); }))
            return place;
        const auto meant = [&](const Place& place) { return !known || IsMeantAnywhere(place); };
        if (const Place* place = inner([&](std::string_view part) { return places_.First(part, meant); }))
            return place;
        if (const usize end = thing.stem.find('_'); end == 2 || end == 3) {
            const std::string_view old = thing.stem.substr(0, end + 1);
            if (const Place* place = known ? places_.Of(old, expansion) : places_.First(old, any))
                return place;
        }
        if (expansion == 4 && folder.Has("generic"))
            return places_.Of("pandaren", 4);
        return PlaceByWord(thing, folder, expansion);
    }

    const Place* PlaceByWord(const Thing& thing, const Folder& folder, u32 expansion) {
        spoken_.clear();
        for (const std::string_view run : RunsOf(thing.stem))
            if (!IsDigit(run.front()))
                for (const WorldWords::Piece& piece : words_.Cut(run))
                    spoken_.push_back(piece.text);
        spoken_.insert(spoken_.end(), folder.words.begin(), folder.words.end());
        for (const std::string_view word : spoken_)
            if (const Place* place = places_.Of(word, expansion))
                return place;
        const bool old = expansion == 0 || expansion == kNoExpansion;
        for (const std::string_view word : spoken_)
            if (const Place* place =
                    places_.First(word, [&](const Place& each) { return old || IsMeantAnywhere(each); }))
                return place;
        return nullptr;
    }

    void ReadTokens(Thing& thing, std::string_view name) {
        thing.firstToken = static_cast<u32>(tokens_.size());
        const auto count = [&](std::string_view text) {
            if (!thing.count.empty() && IsDigit(thing.count.back()) && IsDigit(text.front()))
                thing.count += '-';
            thing.count += text;
            if (IsLetter(text.front()))
                thing.letters += text;
        };
        bool named = false;
        for (const std::string_view run : RunsOf(name)) {
            if (IsDigit(run.front())) {
                count(run);
                thing.lastNumber = 0;
                std::from_chars(run.data(), run.data() + run.size(), thing.lastNumber);
                continue;
            }
            // `crate_b02`; the letter of `g_crate` counts nothing.
            if (run.size() == 1 && named) {
                count(run);
                continue;
            }
            usize length = 0;
            for (const WorldWords::Piece& piece : words_.Cut(run)) {
                tokens_.push_back({piece.text, piece.word, piece.word ? piece.word->role : WordRole::None});
                named |= tokens_.back().IsName();
                length += piece.text.size();
            }
            // `crateb02`: Cut left the letter that counts off. An `s` is a plural.
            if (length < run.size() && run.back() != 's')
                count(run.substr(run.size() - 1));
        }
        thing.tokenCount = static_cast<u32>(tokens_.size()) - thing.firstToken;
        for (Token& token : TokensOf(thing)) {
            // All of it says only how the thing is: then that is its name.
            if (!named)
                token.role = WordRole::None;
            thing.states += !token.IsName();
            thing.details += token.role == WordRole::Detail;
        }
    }

    void ReadKind(Thing& thing, const Folder& folder) {
        Strongest best;
        for (const Token& token : TokensOf(thing))
            if (token.word)
                best.Hear(*token.word);
        // A weak word gives way to what the folder says.
        if (thing.model->building) {
            thing.kind = best.buildingStrength <= 1 && folder.building ? folder.building : best.building;
            return;
        }
        thing.kind = best.kindStrength <= 1 && folder.kind ? folder.kind : best.kind;
        static constexpr std::string_view kWeapon[] = {"_1h_", "_2h_", "_offhand_", "_shield", "_helm"};
        const std::string_view name = thing.stem;
        // Artifacts laid out in the class halls: what they are called says little.
        if (name.starts_with("doodad_") && HasAny(name, kWeapon))
            thing.kind = words_.KindOf("Weapons and armour");
        const bool effect = folder.effects || CodedStem(name).code.ends_with("fx");
        if (effect && words_.KindGroup(thing.kind) != "Effects")
            thing.kind = words_.KindOf("Magic effects");
        if (folder.node || folder.activated)
            thing.kind = GatheredKind(name, folder.node, thing.kind);
        if (folder.clutter) {
            thing.clutter = ClutterOfKind(words_.KindName(thing.kind));
            thing.clutter = thing.clutter ? thing.clutter : ClutterOfShortName(name);
            thing.clutter = thing.clutter ? thing.clutter : kOtherClutter;
        }
    }

    /// Of what players gather: a plant's node is called after the plant.
    u16 GatheredKind(std::string_view name, bool node, u16 kind) const {
        static constexpr std::string_view kOre[] = {"vein", "ore", "mine", "mining", "deposit", "seam", "outcrop"};
        static constexpr std::string_view kFish[] = {"fish", "pool", "school", "bobber", "wreck"};
        const u16 fishing = words_.KindOf("Fishing"), herbs = words_.KindOf("Herbs"), ore = words_.KindOf("Ore");
        if (kind == fishing || kind == herbs || kind == ore)
            return kind;
        if (HasAny(name, kOre))
            return ore;
        if (HasAny(name, kFish))
            return fishing;
        return node ? herbs : kind;
    }

    std::span<Token> TokensOf(const Thing& thing) {
        return std::span<Token>(tokens_).subspan(thing.firstToken, thing.tokenCount);
    }

    std::string_view Slug(std::string_view name) {
        std::string out;
        for (const char each : name) {
            const char c = static_cast<char>(LowerAscii(each));
            if (IsLetter(c) || IsDigit(c))
                out += c;
            else if (!out.empty() && out.back() != '_')
                out += '_';
        }
        while (!out.empty() && out.back() == '_')
            out.pop_back();
        return slugs_.emplace_back(std::move(out));
    }

    // -- Rows --

    /// @brief The things that are one but for number, size and state, in the order
    ///        they came.
    std::vector<std::vector<u32>> Together() {
        std::vector<std::vector<u32>> out;
        std::unordered_map<std::string, u32> at;
        for (u32 i = 0; i < things_.size(); ++i) {
            const Thing& thing = things_[i];
            std::string key{static_cast<char>(thing.model->building), static_cast<char>(thing.hidden),
                            static_cast<char>(thing.expansion), static_cast<char>(thing.clutter)};
            key.append(reinterpret_cast<const char*>(&thing.place), sizeof(thing.place));
            const usize before = key.size();
            for (const Token& token : TokensOf(thing))
                if (token.IsName())
                    key += token.text;
            if (key.size() == before)
                key += thing.stem;
            const auto [it, fresh] = at.try_emplace(std::move(key), static_cast<u32>(out.size()));
            if (fresh)
                out.emplace_back();
            out[it->second].push_back(i);
        }
        return out;
    }

    /// @brief Puts @p together in one row, or parts it: by size, side and colour, then
    ///        by the letter they are counted with, then by the whole count.
    void Divide(std::vector<u32> together, u32 step) {
        if (together.size() <= kMostLooks || step == 3) {
            PutRow(together, step);
            return;
        }
        std::vector<std::vector<u32>> groups;
        std::unordered_map<std::string, usize> at;
        for (const u32 each : together) {
            const Thing& thing = things_[each];
            const std::string by = step == 0 ? LooksOf(thing) : step == 1 ? thing.letters : thing.count;
            const auto [it, fresh] = at.try_emplace(by, groups.size());
            if (fresh)
                groups.emplace_back();
            groups[it->second].push_back(each);
        }
        for (std::vector<u32>& group : groups)
            Divide(std::move(group), step + 1);
    }

    /// The words for size, side and colour, whatever their order.
    std::string LooksOf(const Thing& thing) {
        std::vector<std::string_view> words;
        for (const Token& token : TokensOf(thing))
            if (token.role >= WordRole::Size)
                words.push_back(token.text);
        std::sort(words.begin(), words.end());
        std::string out;
        for (const std::string_view word : words)
            (out += word) += ' ';
        return out;
    }

    NameId Own(std::string_view name) {
        return part_.names.Own(name);
    }
    NameId Expansion(u32 expansion) {
        return Own(ExpansionName(expansion));
    }
    NameId GroupOf(const Thing& thing) {
        return Own(thing.model->building ? "Buildings" : thing.kind ? words_.KindGroup(thing.kind) : "Other objects");
    }

    struct RowText {
        std::string key, title, note;
        std::vector<std::string> looks; ///< Beside the things; that of the first is empty.
        std::vector<std::string> names; ///< To find it by.
        bool named = false;             ///< By a table.
    };

    /// @brief @p parted times they were too many for a row.
    void PutRow(std::vector<u32>& things, u32 parted) {
        const auto order = [&](u32 i) {
            const Thing& thing = things_[i];
            return std::tuple(thing.details, thing.states, thing.lastNumber, thing.stem.size(), thing.stem);
        };
        std::sort(things.begin(), things.end(), [&](u32 a, u32 b) { return order(a) < order(b); });
        const Thing& main = things_[things.front()];
        const RowText text = Describe(things, parted);
        const NameId dated = Expansion(main.expansion);

        if (main.hidden != Hidden::No) {
            Put({Own("Placeholders"), Own(kHiddenNames[static_cast<usize>(main.hidden)])}, 0, text, things);
            return;
        }
        PutHousing(things, text);
        if (main.place && !main.clutter)
            PutPlace(*main.place, main, text, things);
        if (main.numbered && !text.named) {
            const std::string_view what = main.clutter           ? "Ground clutter"
                                          : main.model->building ? "Buildings"
                                                                 : "World objects";
            Put({Own("Unnamed files"), Own(what)}, dated, text, things);
        } else if (main.clutter) {
            Put({Own("World objects"), Own("Ground clutter"), Own(kClutterNames[main.clutter])}, dated, text, things);
        } else if (!main.model->building) {
            if (main.kind)
                Put({Own("World objects"), Own(words_.KindGroup(main.kind)), Own(words_.KindName(main.kind))}, dated,
                    text, things);
            else
                Put({Own("World objects"), Own("Other")}, dated, text, things);
        } else if (!std::all_of(things.begin(), things.end(), [&](u32 i) { return IsOfHouse(things_[i]); })) {
            const bool garrison = main.stem.find("garrison") != std::string_view::npos;
            Put({Own("Buildings"), Own(garrison ? "Garrisons" : BuildingKind(main))}, dated, text, things);
        }
    }

    std::string_view BuildingKind(const Thing& thing) const {
        return thing.kind ? words_.BuildingName(thing.kind) : "Other buildings";
    }
    bool IsOfHouse(const Thing& thing) const {
        return thing.housing || tables_.exteriors.contains(thing.model->id) || tables_.rooms.contains(thing.model->id);
    }

    void PutPlace(const Place& place, const Thing& main, const RowText& text, const std::vector<u32>& things) {
        const NameId group = GroupOf(main);
        switch (place.sort) {
        case PlaceSort::Zone:
        case PlaceSort::City:
            Put({Own("Zones and cities"), Expansion(place.expansion), place.name, group}, 0, text, things);
            break;
        case PlaceSort::Dungeon:
            Put({Own("Dungeons and raids"), Expansion(place.expansion), place.name, group}, 0, text, things);
            break;
        case PlaceSort::People: {
            const NameId kind = main.model->building ? Own(BuildingKind(main))
                                : main.kind          ? Own(words_.KindName(main.kind))
                                                     : NameId{};
            Put({Own("Peoples and factions"), place.name, group, kind}, 0, text, things);
            break;
        }
        case PlaceSort::Event:
            Put({Own("Holidays and activities"), place.name, group}, 0, text, things);
            break;
        case PlaceSort::Arena:
            Put({Own("Arenas and battlegrounds"), place.name, group}, 0, text, things);
            break;
        case PlaceSort::Housing:
        case PlaceSort::Nothing:
            break;
        }
    }

    void PutHousing(const std::vector<u32>& things, const RowText& text) {
        for (usize i = 0; i < things.size(); ++i) {
            const Thing& thing = things_[things[i]];
            const u32 id = thing.model->id;
            const bool shelved = thing.decor && !thing.decor->shelves.empty();
            const auto outside = tables_.exteriors.find(id);
            const auto room = tables_.rooms.find(id);
            if (!shelved && !IsOfHouse(thing))
                continue;
            const NameId top = Own("Player housing"), dated = Expansion(thing.expansion);
            if (shelved) // What players choose from: a row for each.
                for (const auto& shelf : thing.decor->shelves)
                    part_.rows.Put({top, shelf.category, shelf.part}, dated, "wd" + std::to_string(id),
                                   thing.decor->real ? std::string_view(thing.decor->name) : text.title,
                                   part_.names.View(dated), thing.model->file);
            if (outside != tables_.exteriors.end()) {
                const WorldTables::Exterior& piece = outside->second;
                part_.rows.Put({top, Own("House exteriors"), piece.house, piece.part}, dated, text.key + piece.name,
                               piece.name.empty() ? text.title : piece.name, text.note, thing.model->file,
                               text.looks[i]);
            } else if (room != tables_.rooms.end()) {
                part_.rows.Put({top, Own("Rooms"), Own(RoomPart(thing.stem))}, dated, text.key, text.title,
                               part_.names.View(room->second), thing.model->file, text.looks[i]);
            } else if (thing.housing && !shelved) {
                part_.rows.Put({top, Own("Not in the catalogue"), GroupOf(thing)}, dated, text.key, text.title,
                               text.note, thing.model->file, text.looks[i]);
            }
        }
    }

    void Put(std::initializer_list<NameId> levels, NameId heading, const RowText& text,
             const std::vector<u32>& things) {
        Row* row = nullptr;
        for (usize i = 0; i < things.size(); ++i)
            row = &part_.rows.Put(levels, heading, text.key, text.title, text.note, things_[things[i]].model->file,
                                  text.looks[i]);
        for (const std::string& name : text.names)
            AddWord(*row, name);
    }

    // -- What a row is called --

    RowText Describe(const std::vector<u32>& things, u32 parted) {
        const Thing& main = things_[things.front()];
        RowText text;
        text.key = "w" + std::to_string(rowCount_++);
        text.title = TitleOf(main);
        if (parted > 0)
            text.title += WhatParts(main, parted);

        std::vector<std::string_view> decor;
        for (const u32 each : things)
            if (const Thing& thing = things_[each]; thing.decor && thing.decor->real)
                if (std::find(decor.begin(), decor.end(), thing.decor->name) == decor.end())
                    decor.push_back(thing.decor->name);
        const auto name = [&](std::string_view title) {
            text.title = title;
            text.named = true;
        };
        if (decor.size() == 1 && things.size() <= kNamedLooks)
            name(decor.front());
        for (const u32 each : things)
            if (const auto it = tables_.garrison.find(things_[each].model->id); it != tables_.garrison.end()) {
                name(it->second);
                break;
            }
        if (main.numbered && !text.named)
            text.title = std::string(part_.names.View(Own("Unnamed"))) + ' ' + std::to_string(main.model->id);
        text.note = part_.names.View(main.place ? main.place->Note() : Expansion(main.expansion));

        for (const std::string_view each : decor)
            text.names.emplace_back(each);
        for (const u32 each : things) {
            const Thing& thing = things_[each];
            text.looks.push_back(&thing == &main ? std::string() : LookOf(thing, main, text.title));
            if (const auto it = tables_.creatures.find(thing.model->id);
                it != tables_.creatures.end() && it->second.size() <= kMostNames)
                text.names.insert(text.names.end(), it->second.begin(), it->second.end());
        }
        return text;
    }

    /// What tells the row of @p main from the others that Divide made: ` Small B`.
    std::string WhatParts(const Thing& main, u32 parted) {
        std::string out = " ";
        for (const Token& token : TokensOf(main))
            if (token.role >= WordRole::Size)
                AppendTitleWord(out, token.word->shown);
        if (std::string by = parted == 1 ? "" : parted == 2 ? main.letters : main.count; !by.empty()) {
            by.front() = static_cast<char>(IsLetter(by.front()) ? by.front() - 'a' + 'A' : by.front());
            (out += ' ') += by;
        }
        return out.size() > 1 ? out.substr(1) : std::string();
    }

    /// @brief The words of the file but for those that say whose it is; where they are
    ///        nothing but its name, that.
    std::string TitleOf(const Thing& thing) {
        // `elwgra01` has no word to show.
        if (thing.clutter != 0 && ClutterOfKind(words_.KindName(thing.kind)) == 0 &&
            ClutterOfShortName(thing.stem) != 0)
            return std::string(part_.names.View(Own(kClutterNames[thing.clutter])));
        std::string place;
        if (thing.place) {
            (place = thing.place->english) += ' ';
            place += part_.names.English(thing.place->finer);
            std::transform(place.begin(), place.end(), place.begin(),
                           [](char c) { return static_cast<char>(LowerAscii(c)); });
        }
        const auto placeWords = RunsOf(place);
        const bool inDungeon = thing.place && thing.place->sort == PlaceSort::Dungeon;
        std::string all, title, joined;
        bool first = true;
        for (const Token& token : TokensOf(thing)) {
            if (!token.IsName())
                continue;
            const std::string_view shown = token.word ? token.word->shown : token.text;
            // Up to three letters that are no word are a code of the old kind: `ts_barrel`.
            const bool code = first && token.text.size() <= 3 && (!token.word || places_.IsPlaceWord(token.text));
            const bool saysPlace = code || places_.IsPlaceWord(token.text) ||
                                   (inDungeon && places_.IsDungeonWord(token.text)) ||
                                   std::find(placeWords.begin(), placeWords.end(), token.text) != placeWords.end();
            first = false;
            if (code)
                continue;
            joined += token.text;
            AppendTitleWord(all, shown);
            if (!saysPlace)
                AppendTitleWord(title, shown);
        }
        // `nexuspointxenas01`, `ti_mid01`.
        if (thing.place && (joined.empty() || joined == Squeezed(thing.place->english)))
            return std::string(part_.names.View(thing.place->Note()));
        if (all.empty())
            for (const Token& token : TokensOf(thing))
                AppendTitleWord(all, token.word ? token.word->shown : token.text);
        if (all.empty()) // `50x50`
            all = thing.stem;
        return title.empty() ? all : title;
    }

    /// @brief What @p thing has that the first of its row has not: `03, broken`.
    std::string LookOf(const Thing& thing, const Thing& main, std::string_view title) {
        if (thing.decor && thing.decor->real && thing.decor->name != title)
            return std::string(thing.decor->name);
        std::vector<std::string_view> parts;
        if (!thing.count.empty() && thing.count != main.count)
            parts.push_back(thing.count);
        const std::span<const Token> mains = TokensOf(main);
        for (const Token& token : TokensOf(thing)) {
            if (token.IsName() || std::any_of(mains.begin(), mains.end(), [&](const Token& each) {
                    return !each.IsName() && each.text == token.text;
                }))
                continue;
            if (std::find(parts.begin(), parts.end(), token.word->shown) == parts.end())
                parts.push_back(token.word->shown);
        }
        std::string out;
        for (const std::string_view part : parts)
            (out += out.empty() ? "" : ", ") += part;
        if (out.empty())
            return std::string(thing.stem);
        if (IsLetter(out.front()))
            out.front() = static_cast<char>(out.front() - 'a' + 'A');
        return out;
    }

    Part& part_;
    WorldWords words_;
    WorldPlaces places_;
    WorldTables tables_;
    std::unordered_map<std::string_view, Folder> folders_;
    std::deque<std::string> slugs_;
    std::vector<Thing> things_;
    std::vector<Token> tokens_; ///< Of all things.
    std::vector<std::string_view> spoken_;
    u32 rowCount_ = 0;
};

} // namespace

void SortWorld(Part& part) {
    WorldSorter(part).Run();
}

} // namespace whiteout::flakes::io::wow::smart
