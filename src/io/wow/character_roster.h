#pragma once

// ============================================================================
// CharacterRoster — who a player can be, in the game's names and pictures:
// races, classes, the groups its character screen sorts options into, and the
// pieces of its interface atlases a picker draws with.
//
//   ChrRaces                    name, side, the body it has out of its form
//   ChrClasses                  name, icon, armour, colour
//   ChrCustomizationCategory    "Face", "Hair", with an icon and an order
//   UiTextureAtlasMember, UiTextureAtlas
//                               a named rect of a `.blp`
//   PaperDollItemFrame          what an empty place of the character's window
//                               shows, for a client without the wardrobe's signs
//
// Names are in the install's language, the only one its tables carry.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <array>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace whiteout::flakes::io {
class IContentProvider;
}

namespace whiteout::flakes::io::wow {

/// A rect of an interface atlas.
struct AtlasPiece {
    u32 file = 0; ///< The `.blp`'s fileDataID; 0 where there is no such piece.
    u16 x = 0, y = 0, width = 0, height = 0;
};

struct RosterRace {
    u32 id = 0;
    std::string name;
    std::string file; ///< What the game's files call it: "Scourge".
    i32 order = 0;
    bool playable = false;
    i32 bit = -1; ///< Its place in a ChoiceRequirement::raceMask; -1 for none.
    u8 side = 2; ///< 0 Alliance, 1 Horde, 2 neither.
    /// The race whose body it has out of its form: a Worgen's human one.
    u32 otherForm = 0;
    u32 defaultClass = 0;
};

struct RosterClass {
    u32 id = 0;
    std::string name;
    std::string file; ///< "DEATHKNIGHT"
    u32 icon = 0;     ///< A `.blp`'s fileDataID.
    u8 armour = 0;    ///< The armour subclass it wears: 1 cloth to 4 plate.
};

struct RosterGroup {
    u32 id = 0;
    std::string name; ///< As the table has it: "Face (Undead)", "Mirror".
    i32 order = 0;
    u32 form = 0; ///< SpellShapeshiftForm id, for a druid's animals.
    AtlasPiece icon, iconChosen;
};

class CharacterRoster {
public:
    /// False when the races or the classes cannot be read. Without the atlas
    /// tables there are no pictures.
    bool Load(IContentProvider& provider);
    bool Loaded() const noexcept {
        return !races.empty();
    }

    const RosterRace* Race(u32 id) const;
    const RosterClass* Class(u32 id) const;
    const RosterGroup* Group(u32 id) const;
    /// The piece of name @p name, in any case.
    AtlasPiece Piece(std::string_view name) const;
    /// The portrait of a body, by its race's file name; a Dracthyr's Visage has
    /// one by "DracthyrVisage".
    AtlasPiece Portrait(std::string_view raceFile, u32 sex) const;
    /// The sign the character creator has for a body, @p chosen or not.
    AtlasPiece BodySign(u32 sex, bool chosen) const;
    /// The wardrobe's sign for an empty place, by its word there: "head", "mainhand".
    AtlasPiece PlaceSign(std::string_view place) const;
    /// The `.blp` of a place without such a sign, as Classic's are; 0 for none.
    u32 PlacePicture(std::string_view place) const;
    bool IsPlacePicture(u32 file) const;

    std::vector<RosterRace> races; ///< All of them, in the game's order.
    std::vector<RosterClass> classes; ///< The 13 a player has, by id.
    std::vector<RosterGroup> groups;

private:
    std::unordered_map<std::string, AtlasPiece> pieces_;
    std::unordered_map<std::string, u32> places_; ///< By PaperDollItemFrame's name.
};

} // namespace whiteout::flakes::io::wow
