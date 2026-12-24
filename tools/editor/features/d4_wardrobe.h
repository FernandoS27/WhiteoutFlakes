#pragma once

// ============================================================================
// Preview's Diablo IV wardrobe (D4_WARDROBE_MODE_DESIGN.md): who the player on
// screen is and what they wear, and every look, colour and pose the install
// offers them. It answers with rows of plain values, in the game's names and
// the interface's language where the install has it, for the panels and the
// tools to show.
//
// The outfit is the tab's (D4WardrobeState). A change reads the model in it and
// puts it on screen once its textures arrived, in place of the old one: the
// camera, the clip and its time stay. Addressed through the focus actor.
// Abstract so a build without Diablo IV has no implementation to link:
// MakeD4Wardrobe returns null there.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <array>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace whiteout::flakes::io {
class LoadTaskRunner;
struct D4PlayerDesc;
} // namespace whiteout::flakes::io
namespace whiteout::flakes::renderer {
class RenderService;
}

namespace whiteout::flakes {

class DocumentLoader;
class DocumentManager;
class PlaybackController;

class D4Wardrobe {
public:
    virtual ~D4Wardrobe() = default;

    // ---- The frame ----

    /// Put the active tab's next outfit on screen once it is ready. Outside the
    /// interface's frame: the actor is replaced.
    virtual void Update() = 0;
    /// The same at once, ready or not: a script's or a tool's, which looks at
    /// the model next.
    virtual void Settle() = 0;

    // ---- Who ----

    enum class Kind : u8 { None, Npc, Mount, Player };
    /// What the focus actor is to a wardrobe.
    virtual Kind Who() const = 0;
    /// The player class's number, -1 for anything else.
    virtual i32 Class() const = 0;
    virtual bool Female() const = 0;
    struct ClassRow {
        i32 id = -1;
        std::string name;
        std::string file; ///< Its SNO's name
        u32 crest = 0;    ///< An icon's handle
    };
    /// Those of the install, by name.
    virtual std::vector<ClassRow> Classes() = 0;
    /// Another class or gender, in this tab. The outfit goes along to the other
    /// gender, on this camera; another class starts from its first iconic look
    /// and is framed.
    virtual void Become(i32 playerClass, bool female) = 0;

    // ---- What the install offers ----

    enum class Stage : u8 { Reading, Ready, Failed };
    struct Catalogue {
        Stage stage = Stage::Failed;
        /// How far the read is, 0-1; below 0 when it does not say.
        f32 fraction = -1.0f;
    };
    /// Reads it on the first ask. Until it is ready every list below is empty,
    /// and a slot's cell goes by its file.
    virtual Catalogue Read() = 0;
    /// The same, waiting for it: a tool's, which lists something next. False
    /// when it did not read.
    virtual bool ReadNow() = 0;

    /// Where a look comes from, as the game files its products.
    enum class Origin : u8 { Found, Shop, Season, Reliquary, Expansion, Achievement };
    static constexpr usize kOrigins = 6;
    static constexpr u32 kAllOrigins = (1u << kOrigins) - 1;

    /// One thing to choose.
    struct Cell {
        i32 id = -1;      ///< Its SNO; a skin's place. -1 for none
        std::string name; ///< The game's; empty where it has none
        std::string set;  ///< The set a look is of
        std::string file; ///< Its SNO's name
        u32 icon = 0;     ///< An icon's handle
        i32 quality = 0;  ///< 1 legendary, 2 unique, 3 set, 4 mythic
        Origin origin = Origin::Found;
        u8 swatches = 0; ///< How many of @ref swatch are its colours
        std::array<std::array<u8, 4>, 4> swatch{}; ///< sRGB
    };
    /// Whether @p cell is what @p search is after, as @ref Looks takes it.
    virtual bool Matches(const Cell& cell, std::string_view search) const = 0;

    // ---- Slots ----

    /// A slot's id is the game's body slot.
    static constexpr i32 kHelm = 7, kChest = 8, kOffHand = 9, kMainHand = 10;
    static constexpr i32 kBludgeoning = 11, kSlashing = 12, kRanged = 13, kDualMain = 14, kDualOff = 15;
    static constexpr i32 kGloves = 16, kLegs = 17, kBoots = 18, kBack = 22, kBarding = 30, kTrophy = 31;
    struct Slot {
        i32 id = 0;
        std::string word;    ///< What an outfit's words call it
        Cell worn;           ///< id -1 when it is empty
        i32 look = -1;       ///< The id of the cell of @ref Looks that stands for it
        Cell dye;            ///< id -1 for the item's own colours
        bool dyed = false;   ///< Whether it takes one (armour does, weapons do not)
        bool weapon = false;
        bool drawn = false;  ///< Its weapon is of the set in hand
        u32 glyph = 0;       ///< The game's icon for it empty
    };
    /// Head to foot, then the hands and the back; a mount's barding and trophy.
    /// Empty for anything not dressed.
    virtual std::vector<Slot> Slots() const = 0;
    /// The looks @p slot has for the focus actor, those that match @p search
    /// (its name, its set's or its file's, case ignored) and come from one of
    /// @p origins (a bit each). The same list until something asked changes.
    virtual const std::vector<Cell>& Looks(i32 slot, std::string_view search = {}, u32 origins = kAllOrigins) = 0;
    /// The dyes a player has.
    virtual const std::vector<Cell>& Pigments() = 0;
    /// Wear @p id, -1 for nothing. A two-hander empties the other hand, and a
    /// weapon is taken in hand.
    virtual void SetItem(i32 slot, i32 id) = 0;
    virtual void SetDye(i32 slot, i32 id) = 0;
    /// On every slot that wears something and takes a dye.
    virtual void DyeAll(i32 id) = 0;
    /// Take the set of weapons @p slot is of in hand.
    virtual void Draw(i32 slot) = 0;
    struct SetRow {
        std::string name;
        i32 worn = 0; ///< Of its pieces
        i32 count = 0;
    };
    /// The set what @p slot wears is of.
    virtual std::optional<SetRow> SetOf(i32 slot) const = 0;
    virtual void WearSet(i32 slot) = 0;

    virtual bool Sheathed() const = 0;
    virtual void SetSheathed(bool sheathed) = 0;
    virtual bool HideHelm() const = 0;
    virtual void SetHideHelm(bool hide) = 0;

    // ---- The body ----

    enum class Body : u8 { Face, Skin, Hair, HairColor, Eyes, Beard, Marking, MarkingColor, Makeup, Jewelry };
    static constexpr usize kBodies = 10;
    /// What the class may be; empty for a mount and an NPC. A face and a skin
    /// have no names: their file is theirs, and their number their place.
    virtual const std::vector<Cell>& Choices(Body body) = 0;
    /// The chosen one's id, -1 for none.
    virtual i32 Chosen(Body body) const = 0;
    virtual void SetBody(Body body, i32 id) = 0;
    /// Whether @p body may be none. A colour that is none is the game's own
    /// fallback.
    static constexpr bool Optional(Body body) {
        return body != Body::Face && body != Body::Hair;
    }
    /// Whether the shading in use draws a body's colours: the simplified one
    /// knows no skin, hair colour, eyes, marking or makeup.
    virtual bool DrawsColours() const = 0;

    /// A druid's form, io::D4Form's number (0 human, 1 werebear, 2 werewolf);
    /// -1 for any other actor.
    virtual i32 Form() const = 0;
    /// Kept when another outfit is worn.
    virtual void SetForm(i32 form) = 0;

    // ---- Whole characters ----

    /// The class's looks made by the game's artists, body and outfit, those of
    /// this gender. A cell's id is @ref WearIconic's, its picture their hair's,
    /// its two colours their hair's and their skin's.
    virtual const std::vector<Cell>& Iconic() = 0;
    virtual void WearIconic(i32 look) = 0;
    /// Another body, a set or a mix of one, and a weapon, all of them the
    /// class's and gender's.
    virtual void Randomize() = 0;
    /// How many ready-made outfits (`arItemTiers`) the class has; 0 for a mount.
    virtual usize TierCount() const = 0;
    virtual void WearTier(usize tier) = 0;
    /// Every slot empty. The body stays.
    virtual void Undress() = 0;

    /// Whole characters by name in `d4_outfits.ini` beside the viewer
    /// settings: those of this class, or a mount's. A cell's icon is its
    /// chest's.
    virtual const std::vector<Cell>& Presets() = 0;
    virtual bool SavePreset(std::string_view name) = 0;
    /// Unknown names in it are skipped. False when there is no such preset.
    virtual bool LoadPreset(std::string_view name) = 0;
    virtual bool RemovePreset(std::string_view name) = 0;
    /// False when @p to is taken.
    virtual bool RenamePreset(std::string_view from, std::string_view to) = 0;

    /// The outfits before this one, and those undone. A step takes the class
    /// and the gender back too.
    virtual bool CanUndo() const = 0;
    virtual bool CanRedo() const = 0;
    virtual void Undo() = 0;
    virtual void Redo() = 0;

    // ---- An NPC ----

    /// An NPC's generated looks (unnamed: the game keeps their names as
    /// hashes); 0 for anything else.
    virtual usize NpcLookCount() const = 0;
    virtual i32 NpcLook() const = 0;
    virtual void SetNpcLook(i32 look) = 0;

    // ---- What is shown ----

    /// The game's "missing component(s)" lines for what the model wears.
    virtual std::vector<std::string> Missing() const = 0;
    /// Stand the actor in the idle of the game's own wardrobe, where it plays
    /// nothing but its rest clip. It follows the weapon in hand until another
    /// clip is chosen.
    virtual void Stand() = 0;
    /// A choice that is of no one place.
    static constexpr i32 kNoSlot = -2;
    /// Where on screen's model @p slot is worn, or the head for -1, in world
    /// units as it stands now; false when nothing is.
    virtual bool Bounds(i32 slot, Vector3f& lo, Vector3f& hi) const = 0;

    struct IconImage {
        u32 handle = 0;
        i32 width = 0, height = 0; ///< 0 when there is no such image
        std::vector<u8> pixels;    ///< RGBA, sRGB
    };
    /// The icons on screen that are not there yet, the first ones first; it
    /// replaces the last ask. They are cut off this thread.
    virtual void WantIcons(std::span<const u32> handles) = 0;
    /// Those cut since the last call, each once.
    virtual std::vector<IconImage> TakeIcons() = 0;
    /// The glyph of "none", an icon's handle.
    static constexpr u32 kNoneIcon = 2107336544;

    // ---- As text ----

    /// What the focus actor wears, as io::D4PlayerDesc::Parse reads it.
    virtual std::string Words() const = 0;
    /// Change it by @p words. What names nothing is @p issues.
    virtual void SetWords(std::string_view words, std::vector<std::string>& issues) = 0;
    /// An outfit for the actor at @p path (a storage path or its name), from
    /// text: what DocumentLoader::LoadModel opens it in. Null when no actor of
    /// the open install has that name.
    virtual std::shared_ptr<const io::D4PlayerDesc> ParseOutfit(std::string_view path, std::string_view outfit,
                                                                std::vector<std::string>& issues) = 0;
};

/// Null without Diablo IV support.
std::unique_ptr<D4Wardrobe> MakeD4Wardrobe(renderer::RenderService& service, io::LoadTaskRunner& tasks,
                                           DocumentManager& documents, PlaybackController& playback,
                                           DocumentLoader& loader);

} // namespace whiteout::flakes
