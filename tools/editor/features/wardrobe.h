#pragma once

// ============================================================================
// Preview's wardrobe, for the games whose characters have one (Diablo II
// Resurrected, III and IV, World of Warcraft): who the player on screen is and
// what they wear, and
// every look, colour and pose the install offers them. It answers with rows of
// plain values, in the game's names and the interface's language where the
// install has it, for one panel (ui/workspaces/preview/inventory_panel.h) and
// one tool (mcp/tools_wardrobe.cpp) to show.
//
// The outfit is the tab's. A change goes on in place: the camera, the clip and
// its time stay. Addressed through the focus actor. Abstract so a build without
// a game has no implementation of its to link.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <array>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace whiteout::flakes {

class Wardrobe {
public:
    virtual ~Wardrobe() = default;

    /// What this game's wardrobe has, and the catalog keys it is said with: a
    /// null one is a thing it has not.
    struct Traits {
        const char* tip = nullptr; ///< The ribbon button's
        /// The slots' tabs, in their order; none when all stand in one row.
        std::array<const char*, 3> tabs{};
        /// What a look may be, a bit each in @ref Looks. Its tooltip leaves the
        /// first out.
        std::span<const char* const> kinds;
        u32 kindsAtFirst = ~0u;
        const char* kindsKey = nullptr;
        const char* kindsTip = nullptr;
        /// Whether a look's kind stands beside its name where it is worn.
        bool saysKind = false;
        const char* bundles = nullptr;
        const char* bundlesTip = nullptr;
        /// What an outfit's word for one starts with; its name follows, or its
        /// place in the list.
        const char* bundleWord = nullptr;
        bool bundleByName = true;
        const char* undressTip = nullptr;
        const char* saveTip = nullptr;
        const char* colour = nullptr;
        /// Null where one colour never goes on everything at once.
        const char* colourAllTip = nullptr;
        /// What a list of the colours is called to a tool, and what an outfit's
        /// word for one starts with.
        const char* colourList = "dye";
        const char* colourWord = "dye:";
        /// A colour is a thing of its own, with a cell beside its slot's.
        bool colourSlots = false;
        const char* weaponUncoloured = nullptr;
        const char* classTip = nullptr;
        bool genders = true;
        /// The class menu is the inventory's: no other panel has it.
        bool who = false;
        /// Several sets of weapons are worn; one is in hand.
        bool arms = false;
        bool hideHelm = false;
        u32 noneIcon = 0; ///< "None"'s, an icon's handle; 0 for the interface's own
        i32 firstSlot = 0;
        /// The tab after @ref tabs with a list of whole sets (@ref Sets), and
        /// the box that keeps the weapons on when one is worn.
        const char* setsTab = nullptr;
        const char* setsLeave = nullptr;
        /// The game's icons are square, and smaller for it.
        bool squareLooks = false;
        /// What is worn is told in full under the list: where it comes from,
        /// what else looks like it, its versions.
        bool told = false;
        /// An outfit goes to and from the game as text (@ref GameText).
        const char* copyTip = nullptr;
        const char* pasteTip = nullptr;
    };
    virtual const Traits& Has() const = 0;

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
    /// Whether it has an inventory to choose from.
    bool Dresses() const {
        const Kind who = Who();
        return who == Kind::Player || who == Kind::Mount;
    }
    /// The player class's number, -1 for anything else.
    virtual i32 Class() const = 0;
    virtual bool Female() const = 0;
    struct ClassRow {
        i32 id = -1;
        std::string name;
        std::string file; ///< What the game's files call it
        u32 crest = 0;    ///< An icon's handle
    };
    /// Those of the install, by name.
    virtual std::vector<ClassRow> Classes() = 0;
    /// Another class or gender, in this tab. The outfit goes along to the other
    /// gender, on this camera; another class starts afresh and is framed.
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

    /// One thing to choose.
    struct Cell {
        i32 id = -1;      ///< The game's or the catalogue's number; -1 for none
        std::string name; ///< The game's; empty where it has none
        std::string set;  ///< The set a look is of
        std::string file; ///< What a mod or another tool calls it
        std::string note; ///< What else there is to say of it, in a word or two
        std::vector<std::string> also; ///< The other things that look like it
        std::vector<std::string> facts; ///< A line each of what the game says of it
        std::string word; ///< What an outfit's words call it; empty for @ref file
        u32 icon = 0;     ///< An icon's handle
        /// 1 legendary, 2 unique, 3 set, 4 mythic; from 10 World of Warcraft's
        /// own numbers, 10 poor to 17 heirloom.
        i32 quality = 0;
        u32 versions = 0;              ///< How many looks it stands for, from two on
        u8 kind = 0;                   ///< Of @ref Traits::kinds
        u8 swatches = 0;               ///< How many of @ref swatch are its colours
        std::array<std::array<u8, 4>, 4> swatch{}; ///< sRGB
    };
    /// Whether @p cell is what @p search is after, as @ref Looks takes it.
    virtual bool Matches(const Cell& cell, std::string_view search) const = 0;
    /// @p cell with all there is to say of it: a long list's has what it shows.
    virtual Cell Told(const Cell& cell) const {
        return cell;
    }

    // ---- Slots ----

    struct Slot {
        i32 id = 0;
        const char* key = ""; ///< The catalog key of its name
        std::string word;     ///< What an outfit's words call it
        i32 tab = 0;          ///< Of @ref Traits::tabs
        Cell worn;            ///< id -1 when it is empty
        i32 look = -1;        ///< The id of the cell of @ref Looks that stands for it
        Cell dye;             ///< id -1 for the item's own colours
        bool dyed = false;    ///< Whether it takes one
        bool weapon = false;
        bool inSets = true; ///< Whether the game's sets have pieces for it
        bool kinds = true;  ///< Whether its looks are of several of @ref Traits::kinds
        bool drawn = false; ///< Its weapon is of the set in hand
        u32 glyph = 0;      ///< The game's icon for it empty
        u32 dyeGlyph = 0;   ///< And for its colour's own cell (@ref Traits::colourSlots)
    };
    /// Head to foot, then the hands. Empty for anything not dressed.
    virtual std::vector<Slot> Slots() const = 0;
    static constexpr u32 kAllKinds = ~0u;
    /// The looks @p slot has for the focus actor, those that match @p search
    /// (a name, its set's or its file's, case ignored) and are one of @p kinds
    /// (a bit each). The same list until something asked changes.
    virtual const std::vector<Cell>& Looks(i32 slot, std::string_view search = {}, u32 kinds = kAllKinds) = 0;
    /// A menu that narrows what @p slot, or @ref kSets, lists.
    struct Filter {
        i32 id = 0;
        const char* tip = nullptr; ///< A catalog key
        std::vector<std::string> names;
        i32 now = 0;
    };
    static constexpr i32 kSets = -3;
    virtual std::vector<Filter> Filters(i32) const {
        return {};
    }
    virtual void SetFilter(i32 /*slot*/, i32 /*filter*/, i32 /*value*/) {}
    /// The looks of the shape @p slot wears, itself among them (@ref SetItem
    /// wears one). A cell's icon is a strip of its colours.
    virtual const std::vector<Cell>& Versions(i32) {
        static const std::vector<Cell> none;
        return none;
    }
    /// The colours what @p slot wears may be given.
    virtual const std::vector<Cell>& Colours(i32 slot) = 0;
    /// Wear @p id, -1 for nothing. A two-hander empties the other hand.
    virtual void SetItem(i32 slot, i32 id) = 0;
    virtual void SetDye(i32 slot, i32 id) = 0;
    /// On every slot that wears something and takes a dye.
    virtual void DyeAll(i32 id) = 0;
    struct SetRow {
        std::string name;
        i32 worn = 0; ///< Of its pieces
        i32 count = 0;
    };
    /// The set what @p slot wears is of.
    virtual std::optional<SetRow> SetOf(i32 slot) const = 0;
    virtual void WearSet(i32 slot) = 0;

    /// A set of the game's, in the versions it comes in.
    struct SetEntry {
        i32 id = -1;
        std::string heading; ///< What it is listed under
        std::string name;
        std::string place;
        u32 icon = 0;
        /// Their ids are @ref SetPieces' and @ref WearSetWhole's, their icons
        /// strips of their colours.
        std::vector<Cell> versions;
    };
    /// The same list until something asked changes; those of one heading stand
    /// together.
    virtual const std::vector<SetEntry>& Sets(std::string_view = {}) {
        static const std::vector<SetEntry> none;
        return none;
    }
    struct SetPiece {
        i32 slot = 0;
        const char* key = ""; ///< The catalog key of the slot's name
        Cell cell;
        bool worn = false;
    };
    /// What version @p set of one puts on.
    virtual std::vector<SetPiece> SetPieces(i32 /*set*/) const {
        return {};
    }
    /// All of it; @p leaveOthers keeps the weapons, and what else is no armour.
    virtual void WearSetWhole(i32 /*set*/, bool /*leaveOthers*/) {}

    /// Take the set of weapons @p slot is of in hand (@ref Traits::arms).
    virtual void Draw(i32) {}
    virtual bool Sheathed() const {
        return false;
    }
    virtual void SetSheathed(bool) {}
    virtual bool HideHelm() const {
        return false;
    }
    virtual void SetHideHelm(bool) {}

    // ---- What goes with the outfit ----

    /// A choice of the game's own that is of no slot: the stance, the hair.
    struct Option {
        i32 id = 0;
        std::string label;
        std::string tip;
        std::vector<std::string> names; ///< What it may be; none for on or off
        i32 now = 0;
        u32 slots = ~0u;    ///< A bit per slot it is said under
        bool beside = false; ///< @ref names stand side by side: they are few
        u32 offered = ~0u;   ///< A bit per name that would change something, of those
        bool more = false; ///< One few people need: of a folded section
        /// What an outfit's words call it, and each of @ref names (off and on
        /// where there are none); empty for one they do not say.
        std::string word;
        std::vector<std::string> values;
    };
    virtual std::vector<Option> Options() const {
        return {};
    }
    virtual void SetOption(i32, i32) {}

    // ---- Whole outfits ----

    /// The game's own (@ref Traits::bundles), by name.
    virtual std::vector<std::string> Bundles() = 0;
    virtual void WearBundle(usize bundle) = 0;
    /// Every slot empty.
    virtual void Undress() = 0;

    /// The user's, by name in a file beside the viewer settings: those of this
    /// class, or a mount's. A cell's icon is its chest's.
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

    // ---- What is shown ----

    /// What the game's data lacks of what the model wears, a line each.
    virtual std::vector<std::string> Missing() const {
        return {};
    }
    /// The mode opened: stand the actor as the game's wardrobe does.
    virtual void Stand() {}
    /// A choice that is of no one place.
    static constexpr i32 kNoSlot = -2;
    /// Where on screen's model @p slot is worn, or the head for -1 and for a
    /// bare one, in world units as it stands now; false when nothing is.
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

    // ---- As text ----

    /// The outfit as its game copies one (@ref Traits::copyTip).
    virtual std::string GameText() const {
        return {};
    }
    /// Wear the outfit in @p text. False when there is none in it.
    virtual bool SetGameText(std::string_view /*text*/, std::vector<std::string>& /*issues*/) {
        return false;
    }

    /// What the focus actor wears, as @ref SetWords reads it: `<slot>:<item>`,
    /// `<slot>_dye:<colour>`, `dye:<colour>`, `bare` and each game's own.
    virtual std::string Words() const = 0;
    /// Change it by @p words. What names nothing is @p issues.
    virtual void SetWords(std::string_view words, std::vector<std::string>& issues) = 0;
};

} // namespace whiteout::flakes
