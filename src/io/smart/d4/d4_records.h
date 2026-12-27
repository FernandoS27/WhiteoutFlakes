#pragma once

// What Diablo IV's Smart view reads from the game: the name of every file, the
// English texts, and the few fields of actors, items, shop products, scenes and
// powers that say what a model is and where it stands. The parts (d4_part.h)
// sort by these and touch no file themselves. specs/D4_SMART_VIEW_DESIGN.md is
// the design.
//
// Large groups are searched instead of parsed: every four bytes of a file are
// compared with the ids there are, which finds what it refers to in a hundredth
// of the time.

#include "io/storage_list.h"

#include <whiteout/sno/d4/game.h>

#include <array>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace whiteout::flakes::io {
struct SmartGame;
class ProgressMonitor;
}

namespace whiteout::flakes::io::d4::smart {

namespace sno = ::whiteout::sno;
using sno::SnoGroup;

/// The area that has the first word on a file.
enum class Area : u8 { None, Creatures, Items, World, Effects };

/// `eActorType`, as in ActorType of smart_diablo.h.
enum class ActorKind : u8 {
    Invalid,
    Monster,
    Gizmo,
    ClientEffect,
    ServerProp,
    Environment,
    Critter,
    Player,
    Item,
    AxeSymbol,
    Projectile,
    CustomBrain,
    Foliage,
    MinimapSecret,
    Mount,
};

/// What is kept of an actor from one build to the next, by its content.
struct ActorFact {
    static constexpr u8 kRead = 1;    ///< The file could be read.
    static constexpr u8 kNpc = 2;     ///< `fIsNPC`
    static constexpr u8 kDressed = 4; ///< It lists clothes of its own (ptNPCData).

    u64 key = 0;
    i32 model = -1;  ///< The Appearance it draws.
    i32 family = -1; ///< MonsterFamily
    i32 npcSet = -1; ///< NpcComponentSet
    u32 look = 0;    ///< Two actors of one model with the same number look alike.
    ActorKind type = ActorKind::Invalid;
    u8 gizmo = 0;  ///< `eActorGizmoType`; 0 also where it has none.
    u8 rarity = 0; ///< `eOverriddenMonsterRarity`
    u8 flags = 0;
    u32 zero = 0;
};
static_assert(sizeof(ActorFact) == 32);

struct Actor {
    i32 id = -1;
    ActorFact fact;

    bool Is(u8 flag) const {
        return (fact.flags & flag) != 0;
    }
};

struct Item {
    i32 id = -1;
    std::string_view name;
    i32 type = -1; ///< ItemType
    i32 actor = -1;
    i32 magic = 0;   ///< `eMagicType`; 2 and 4 are uniques.
    u32 style = 0;   ///< `dwComponentStyle`: the number in the names of its pieces.
    u32 classes = 0; ///< How many classes may wear it.
    bool transmog = false;
};

struct Product {
    i32 id = -1;
    std::string_view name;
    i32 item = -1;   ///< `snoItemTransmog`
    i32 origin = 0;  ///< `ePointOfOrigin`: 0 the shop, 1 and 3 a season.
    i32 season = -1; ///< Season
    std::vector<i32> bundled; ///< StoreProduct
};

/// A kind of place a thing stands in, by the marker files.
enum class PlaceKind : u8 {
    Area,    ///< A LevelArea, by its name.
    SubZone, ///< A SubZone, by its name.
    Tiles,   ///< A tile set of dungeons: `Cave_Ice`.
    Zone,    ///< A region, in English: `Scosglen`.
};
struct Place {
    PlaceKind kind = PlaceKind::Area;
    std::string_view name;
    u32 count = 0; ///< In how many scenes and sub zones.
};

/// A choice of the player's: hair, beard, jewellery.
struct BodyStyle {
    SnoGroup group = SnoGroup::None;
    std::string_view name;
    u32 style = 0; ///< `dwSubObjectStyle`: the number in the names of its models.
};

/// @brief @p s with its ASCII letters in lower case.
std::string Lower(std::string_view s);
/// @brief `JP` of `jajp_base\meta\Actor`; empty for what every region has.
std::string RegionOf(std::string_view path);

class Records {
public:
    /// @brief Read it all. Null when the storage lacks what this needs, or when it
    ///        was cancelled.
    static std::unique_ptr<const Records> Read(const SmartGame& game);
    ~Records();

    // --- Names. A view of one stays good as long as the records.

    /// @brief The name of the file @p id; empty for none. A name of blanks is one
    ///        the game keeps locked.
    std::string_view Name(i32 id) const;
    SnoGroup GroupOf(i32 id) const;
    /// @brief Every file of a group, in the order of the table of contents.
    std::span<const sno::TocEntry> All(SnoGroup group) const;
    /// @brief The file called @p name in any case; -1 for none.
    i32 Find(SnoGroup group, std::string_view name) const;

    // --- Texts, always in English: the rules look at them.

    /// @brief The text @p label of the list @p list, in any case, as it is shown;
    ///        empty for none. Only lists of actors, items, item types, shop
    ///        products, powers, affixes, emotes, portals, areas, territories,
    ///        hair, beards and jewellery are here.
    std::string_view Text(std::string_view list, std::string_view label = "Name") const;
    /// @brief The `Name` of the list @p prefix + @p name: `Actor_`, `Fallen_Shaman`.
    std::string_view Title(std::string_view prefix, std::string_view name) const;
    std::string_view ActorTitle(i32 actor) const {
        return Title("Actor_", Name(actor));
    }
    /// @brief The names in small letters of all lists that begin with @p prefix,
    ///        itself in small letters, in the order of the table of contents.
    std::vector<std::string_view> ListsOf(std::string_view prefix) const;
    /// @brief `Season of Witchcraft` for 7; empty for none.
    std::string_view SeasonName(u32 number) const;
    /// @brief @p english in the viewer's language, or itself.
    std::string_view Local(std::string_view english) const;

    // --- Actors and models.

    std::span<const Actor> Actors() const {
        return actors_;
    }
    /// @brief Null when @p id is no actor.
    const Actor* FindActor(i32 id) const;
    /// @brief The actors that draw the model @p appearance, as indices into Actors.
    std::span<const u32> Drawers(i32 appearance) const;
    /// @brief The area a model, a particle system, or an actor without a model
    ///        belongs to first.
    Area OwnerOf(i32 id) const;
    /// @brief Where an actor stands, or a piece of ground, by kind and name.
    std::span<const Place> PlacesOf(i32 id) const;

    // --- Items and the shop.

    std::span<const Item> Items() const {
        return items_;
    }
    std::span<const Product> Products() const {
        return products_;
    }
    std::span<const BodyStyle> BodyStyles() const {
        return bodyStyles_;
    }
    /// @brief The man and the woman of the class @p name, `Barbarian`; -1 for none.
    std::array<i32, 2> PlayerActors(std::string_view name) const;

    // --- The world.

    /// @brief The LevelAreas of a scene, each once.
    std::span<const i32> AreasOf(i32 scene) const;
    /// @brief The Territory most areas of a scene are in; -1 for none.
    i32 TerritoryOf(i32 scene) const;

    // --- Skills and effects.

    /// @brief The hash of a power's first tag, the kind of the skill; 0 for none.
    u32 SkillTagOf(i32 power) const;
    /// @brief The particle systems that draw the model or actor @p id.
    std::span<const i32> EmittersOf(i32 id) const;
    /// @brief The particle systems of an EffectGroup.
    std::span<const i32> SystemsOf(i32 effectGroup) const;

    // --- The list's files.

    /// @brief The file of @p id in the StorageList, kNoIndex for none.
    u32 FileOf(i32 id) const;
    /// What one region has in its place.
    struct Copy {
        u32 file = 0;
        std::array<char, 2> region{}; ///< `JP`
    };
    std::span<const Copy> CopiesOf(i32 id) const {
        return copies_.Of(id);
    }

private:
    Records();
    class Reader;

    /// Lists of numbers by id, one after the other.
    template <typename T>
    struct Table {
        std::unordered_map<i32, std::array<u32, 2>> at;
        std::vector<T> all;

        std::span<const T> Of(i32 id) const {
            const auto it = at.find(id);
            return it == at.end() ? std::span<const T>()
                                  : std::span<const T>(all).subspan(it->second[0], it->second[1]);
        }
        void Put(i32 id, std::span<const T> rows) {
            if (rows.empty())
                return;
            at[id] = {static_cast<u32>(all.size()), static_cast<u32>(rows.size())};
            all.insert(all.end(), rows.begin(), rows.end());
        }
    };
    struct TextList {
        std::string name; ///< In small letters.
        std::vector<std::array<std::string, 2>> texts;
    };
    struct TextHash {
        using is_transparent = void;
        usize operator()(std::string_view s) const {
            return std::hash<std::string_view>()(s);
        }
    };

    std::unique_ptr<sno::d4::Game> game_;
    std::unordered_map<std::string, i32, TextHash, std::equal_to<>> idOf_; ///< `<group>:<name>`.
    std::vector<TextList> texts_;
    std::unordered_map<std::string_view, u32> textAt_;
    std::unordered_map<std::string, std::string, TextHash, std::equal_to<>> local_;
    std::vector<Actor> actors_;
    std::unordered_map<i32, u32> actorAt_, fileOf_, skillTag_;
    std::unordered_map<i32, Area> owner_;
    std::unordered_map<i32, i32> territory_;
    std::vector<Item> items_;
    std::vector<Product> products_;
    std::vector<BodyStyle> bodyStyles_;
    std::vector<std::pair<std::string, std::array<i32, 2>>> players_; ///< By the class in small letters.
    std::vector<std::unique_ptr<std::string>> placeNames_;
    Table<u32> drawers_;
    Table<Place> places_;
    Table<i32> areas_, emitters_, systems_;
    Table<Copy> copies_;
};

} // namespace whiteout::flakes::io::d4::smart
